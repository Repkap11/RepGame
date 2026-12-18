// camera_view.cpp: the third-person camera — effective mode selection, the
// collision-probed boom position, and the local player's self avatar (a
// MOB_PLAYER remote mob posed exactly at the camera each tick so the avatar
// never lags). See docs/player.md and docs/mobs.md.

#include <cmath>

#include "common/RepGame.hpp"
#include "common/constants_player.hpp"
#include "common/utils/angles.hpp"
#include "common/utils/collision.hpp"
#include "common/harness/run_policy.hpp"
#include "common/vehicles.hpp"
#include "common/world.hpp"

CameraMode RepGame::effective_camera_mode( const RepGameState &state ) {
    if ( state.vr.active ) {
        return CAMERA_FIRST;
    }
    if ( run_policy( ).capture.enabled ) {
        return run_policy( ).capture.camera;
    }
    return state.input.camera_mode;
}

glm::dvec3 RepGame::third_person_camera_pos( World &world, const glm::dvec3 &eye, const glm::dvec3 &dir, double dist ) {
    // March the probe box along the eye-dir ray in 0.1-block steps and keep
    // the last clear t; the camera sits there. Unloaded cells collide, so
    // the boom can hug a chunk frontier but never see past it.
    const glm::dvec3 h( THIRD_PERSON_PROBE );
    double t = 0.0;
    const int steps = static_cast<int>( std::floor( dist / 0.1 ) );
    for ( int i = 1; i <= steps; i++ ) {
        const double step = i * 0.1;
        const glm::dvec3 p = eye + dir * step;
        if ( Collision::box_collides( world, p - h, p + h ) ) {
            break;
        }
        t = step;
    }
    return eye + dir * t;
}

bool RepGame::player_gait_flying( const RepGameState &state ) {
    return state.input.player_flying && !state.camera.standing_on_solid && state.camera.riding_vehicle == 0;
}

void repgame_sync_self_avatar( RepGameState &gs ) {
    const CameraMode mode = RepGame::effective_camera_mode( gs );
    const bool wanted = mode != CAMERA_FIRST && !gs.vitals.dead && !gs.spawn_pending;
    if ( !wanted ) {
        if ( gs.camera.self_avatar_uid != 0 ) {
            gs.world.mobs.remove_remote( gs.camera.self_avatar_uid );
            gs.camera.self_avatar_uid = 0;
        }
        return;
    }
    if ( gs.camera.self_avatar_uid == 0 || !gs.world.mobs.has_remote( gs.camera.self_avatar_uid ) ) {
        gs.camera.self_avatar_uid = gs.world.mobs.spawn_self_avatar( );
    }
    const uint32_t uid = gs.camera.self_avatar_uid;
    const glm::dvec3 feet = gs.camera.pos - glm::dvec3( 0.0, gs.camera.eye_height, 0.0 );
    gs.world.mobs.set_remote_exact_pose( uid, feet, gs.camera.angle_H, gs.camera.angle_V, static_cast<float>( gs.camera.eye_height ) );
    gs.world.mobs.set_remote_held_item( uid, gs.hotbar.getSelectedItem( ) );
    gs.world.mobs.set_remote_swinging( uid, gs.held_swing.held );
    gs.world.mobs.set_remote_flying( uid, RepGame::player_gait_flying( gs ) );
    ItemID armor_ids[ ARMOR_SLOT_COUNT ];
    for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
        armor_ids[ i ] = static_cast<ItemID>( gs.armor[ i ].item_id );
    }
    gs.world.mobs.set_remote_armor( uid, armor_ids );
    // The avatar is a uid != 0 remote mob, so remote_count /
    // population().players count it as one extra "player" while third person
    // is active.
    Vehicles::Vehicle *cart = gs.camera.riding_vehicle != 0 ? gs.world.vehicles.find( gs.camera.riding_vehicle ) : nullptr;
    if ( cart != nullptr ) {
        gs.world.mobs.set_remote_seated( uid, Vehicles::seat_pos( *cart ), Vehicles::rider_yaw( *cart ) );
    } else {
        gs.world.mobs.set_remote_seated( uid, glm::dvec3( 0.0 ), 0.0f, false );
    }
}
