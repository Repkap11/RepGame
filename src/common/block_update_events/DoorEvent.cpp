#include "common/block_update_events/DoorEvent.hpp"
#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/multiplayer.hpp"
#include "common/block.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/sim_authority.hpp"
#include "common/utils/map_storage.hpp"

DoorEvent::DoorEvent( long tick_number, const glm::ivec3 &pos, Mode mode ) : BlockUpdateEvent( tick_number ), block_pos( pos ), mode( mode ) {
    this->name = "DoorEvent";
}

bool DoorEvent::sim_allowed( const RepGameState &state ) const {
    // A right-click TOGGLE is player intent — it applies locally even on a
    // foreign cell; SYNC_POWER follows redstone and belongs to the owner.
    return this->mode == TOGGLE || sim_owns_cell( state, this->block_pos );
}

void DoorEvent::on_sim_dropped( RepGameState & ) {
    // No dedupe slot.
}

bool DoorEvent::capture_timer( TimerFileRecord &record ) const {
    record.type = TIMER_EVENT_DOOR;
    record.x = this->block_pos.x;
    record.y = this->block_pos.y;
    record.z = this->block_pos.z;
    record.door_mode = static_cast<uint8_t>( this->mode );
    return true;
}

void DoorEvent::performAction( RepGameState &repGameState ) {
    World &world = repGameState.world;

    // Resolve the lower half: the event may have been queued on either cell.
    glm::ivec3 lower_pos = this->block_pos;
    BlockState lower_state = world.get_loaded_block( lower_pos );
    if ( lower_state.id == LAST_BLOCK_ID ) {
        return;
    }
    if ( block_definition_get_definition( lower_state.id )->is_door_upper ) {
        lower_pos.y -= 1;
        lower_state = world.get_loaded_block( lower_pos );
        if ( lower_state.id == LAST_BLOCK_ID ) {
            return;
        }
    }
    const Block *lower = block_definition_get_definition( lower_state.id );
    if ( !lower->is_door || lower->is_door_upper ) {
        return;
    }
    const glm::ivec3 upper_pos = lower_pos + glm::ivec3( 0, 1, 0 );
    BlockState upper_state = world.get_loaded_block( upper_pos );
    if ( upper_state.id != lower->door_partner ) {
        return; // orphaned half — the survive check will pop it
    }

    const unsigned char facing = door_facing( lower_state.rotation, upper_state.rotation );
    const bool hinge_right = ( upper_state.rotation & BLOCK_ROTATE_DOOR_FLAG ) != 0;
    const bool open = this->mode == TOGGLE ? ( lower_state.rotation & BLOCK_ROTATE_DOOR_FLAG ) == 0
                                           : lower_state.current_redstone_power > 0 || upper_state.current_redstone_power > 0;
    const unsigned char old_lower_rot = lower_state.rotation;
    const unsigned char old_upper_rot = upper_state.rotation;
    door_rotations( facing, open, hinge_right, lower_state.rotation, upper_state.rotation );
    if ( lower_state.rotation == old_lower_rot && upper_state.rotation == old_upper_rot ) {
        return;
    }
    // door_redstone_only marks iron doors; everything else gets the wooden
    // swing. Covers both click-toggles (TOGGLE) and redstone flips.
    const float gain = audio_distance_gain( glm::distance( repGameState.camera.pos, glm::dvec3( lower_pos ) + 0.5 ) );
    audio_play_sfx_gain( lower->door_redstone_only ? ( open ? "door_iron_open" : "door_iron_close" )
                                                   : ( open ? "door_wood_open" : "door_wood_close" ),
                         gain );
    const SimWrite lower_authority = this->mode == TOGGLE ? SimWrite::Intent : SimWrite::Owner;
    sim_write_block( repGameState, lower_pos, lower_state, lower_authority, NET_BU_FLAG_NO_DEBRIS );
    // The upper half is the pair's inseparable partner — never split.
    sim_write_block( repGameState, upper_pos, upper_state, this->mode == TOGGLE ? SimWrite::Intent : SimWrite::Structure, NET_BU_FLAG_NO_DEBRIS );
    queue_neighbor_block_updates( repGameState, lower_pos );
    queue_neighbor_block_updates( repGameState, upper_pos );
}
