#include "common/multiplayer_avatars.hpp"
#include "common/RepGame.hpp"

#include <string.h>

#include "common/dimension.hpp"
#include "common/vehicles.hpp"
#include "common/constants_net.hpp"

void MultiplayerAvatars::init( MobManager *mob_manager ) {
    this->mobs = mob_manager;
    memset( this->uid_map, 0, sizeof( this->uid_map ) );
    memset( this->flags_map, 0, sizeof( this->flags_map ) );
    memset( this->riding_vehicle_map, 0, sizeof( this->riding_vehicle_map ) );
    for ( float &h : this->health_map ) {
        h = -1.0f;
    }
}

void MultiplayerAvatars::add( const unsigned int player_id ) {
    // A second add for a live id would orphan the old mob (rendered forever
    // at its last position) — remove it first.
    this->remove( player_id );
    this->uid_map[ player_id ] = this->mobs->spawn_remote( MOB_PLAYER );
    this->health_map[ player_id ] = -1.0f;
}

void MultiplayerAvatars::update_position( const int player_id, const float x, const float y, const float z, const glm::mat4 &rotation, const float eye_height, const uint8_t flags, const float health, const ItemID held_item, const glm::dvec3 &listener_pos, const uint64_t riding_vehicle, const ItemID armor[ 4 ] ) {
    this->flags_map[ player_id ] = flags;
    this->eye_pos_map[ player_id ] = glm::dvec3( x, y, z );
    this->eye_height_map[ player_id ] = eye_height;
    this->riding_vehicle_map[ player_id ] = riding_vehicle;
    // Health is client-authoritative: a drop means the remote player just
    // took damage — flash their avatar red + hurt sound. -1 (unknown)
    // never triggers, so a joiner's first packet can't spuriously flash.
    const float prev_health = this->health_map[ player_id ];
    this->health_map[ player_id ] = health;
    // Avatars in another dimension are hidden: despawn their mob until a
    // packet lands in the listener's dimension again. Their streamed
    // positions still update eye_pos_map, so /tp <player> keeps working.
    if ( dimension_of_pos( glm::dvec3( x, y, z ) ) != dimension_of_pos( listener_pos ) ) {
        this->remove( player_id );
        return;
    }
    uint32_t uid = this->uid_map[ player_id ];
    if ( uid == 0 ) {
        // Re-entering the listener's dimension: respawn the avatar mob.
        uid = this->mobs->spawn_remote( MOB_PLAYER );
        this->uid_map[ player_id ] = uid;
    }
    if ( health >= 0.0f && prev_health >= 0.0f && health < prev_health ) {
        this->mobs->flash_remote_hurt( uid, listener_pos );
    }
    // The packet's (x,y,z) is the eye position; the rotation carries the
    // sender's camera angles (see mob_look_from_camera_rotation).
    float yaw = 0.0f, pitch = 0.0f;
    mob_look_from_camera_rotation( rotation, &yaw, &pitch );
    this->mobs->set_remote_pose( uid, glm::dvec3( x, y, z ), yaw, pitch, eye_height );
    this->mobs->set_remote_crowd_collides( uid, ( flags & NET_PLAYER_FLAG_NO_CLIP ) == 0 && health != 0.0f );
    this->mobs->set_remote_swinging( uid, ( flags & NET_PLAYER_FLAG_SWINGING ) != 0 );
    this->mobs->set_remote_flying( uid, ( flags & NET_PLAYER_FLAG_FLYING ) != 0 );
    this->mobs->set_remote_held_item( uid, held_item );
    if ( armor != nullptr ) {
        this->mobs->set_remote_armor( uid, armor );
    }
}

bool MultiplayerAvatars::position_of( const int player_id, glm::dvec3 &feet ) const {
    // No uid requirement — an avatar hidden in another dimension (uid 0)
    // still has a streamed position /tp can jump to.
    if ( player_id < 0 || player_id >= MAX_CLIENT_FDS || this->eye_height_map[ player_id ] <= 0.0f ) {
        return false;
    }
    feet = this->eye_pos_map[ player_id ];
    feet.y -= this->eye_height_map[ player_id ];
    return true;
}

bool MultiplayerAvatars::targetable( const int player_id ) const {
    return ( this->flags_map[ player_id ] & NET_PLAYER_FLAG_TARGETABLE ) != 0;
}

void MultiplayerAvatars::fill_remote_targets( std::vector<MobRemoteTarget> &out ) const {
    for ( int fd = 0; fd < MAX_CLIENT_FDS; fd++ ) {
        if ( this->uid_map[ fd ] == 0 ) {
            continue;
        }
        out.push_back( { fd, this->eye_pos_map[ fd ], this->eye_height_map[ fd ], this->targetable( fd ) } );
    }
}

// Remote players in other dimensions are never valid targets or pushers —
// hostile AI and cart shoving only consider eye_pos_map entries in `dim`.
void MultiplayerAvatars::fill_remote_targets( std::vector<MobRemoteTarget> &out, const DimensionId dim ) const {
    for ( int fd = 0; fd < MAX_CLIENT_FDS; fd++ ) {
        if ( this->uid_map[ fd ] == 0 || dimension_of_pos( this->eye_pos_map[ fd ] ) != dim ) {
            continue;
        }
        out.push_back( { fd, this->eye_pos_map[ fd ], this->eye_height_map[ fd ], this->targetable( fd ) } );
    }
}

void MultiplayerAvatars::fill_remote_feet( std::vector<glm::dvec3> &out ) const {
    for ( int fd = 0; fd < MAX_CLIENT_FDS; fd++ ) {
        if ( this->riding_vehicle_map[ fd ] != 0 ) {
            continue; // riders can't shove vehicles
        }
        glm::dvec3 feet;
        if ( this->position_of( fd, feet ) ) {
            out.push_back( feet );
        }
    }
}

void MultiplayerAvatars::fill_remote_feet( std::vector<glm::dvec3> &out, const DimensionId dim ) const {
    for ( int fd = 0; fd < MAX_CLIENT_FDS; fd++ ) {
        if ( this->riding_vehicle_map[ fd ] != 0 ) {
            continue; // riders can't shove vehicles
        }
        glm::dvec3 feet;
        if ( this->position_of( fd, feet ) && dimension_of_pos( feet ) == dim ) {
            out.push_back( feet );
        }
    }
}

void MultiplayerAvatars::apply_vehicle_seats( const Vehicles &vehicles ) {
    for ( int fd = 0; fd < MAX_CLIENT_FDS; fd++ ) {
        const uint32_t uid = this->uid_map[ fd ];
        if ( uid == 0 ) {
            continue;
        }
        const Vehicles::Vehicle *cart = this->riding_vehicle_map[ fd ] != 0 ? vehicles.find_by_net_id( this->riding_vehicle_map[ fd ] ) : nullptr;
        if ( cart != nullptr ) {
            this->mobs->set_remote_seated( uid, Vehicles::seat_pos( *cart ), Vehicles::rider_yaw( *cart ) );
        } else {
            this->mobs->set_remote_seated( uid, glm::dvec3( 0.0 ), 0.0f, false );
        }
    }
}

void MultiplayerAvatars::remove( const unsigned int player_id ) {
    const uint32_t uid = this->uid_map[ player_id ];
    if ( uid == 0 ) {
        return;
    }
    this->mobs->remove_remote( uid );
    this->uid_map[ player_id ] = 0;
    this->health_map[ player_id ] = -1.0f;
    this->riding_vehicle_map[ player_id ] = 0;
}

void MultiplayerAvatars::cleanup( ) {
    // Zeroing uid_map without remove() would orphan the spawned remote mobs
    // (and their held-item instances) in the MobManager forever.
    for ( unsigned int player_id = 0; player_id < MAX_CLIENT_FDS; player_id++ ) {
        this->remove( player_id );
    }
    memset( this->flags_map, 0, sizeof( this->flags_map ) );
    for ( float &h : this->health_map ) {
        h = -1.0f;
    }
}
