#include "common/observer.hpp"
#include "common/block.hpp"
#include "common/world.hpp"
#include "common/repeater.hpp"
#include "common/constants_redstone.hpp"
#include "common/block_update_events/ObserverEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/sim_authority.hpp"

glm::ivec3 observer_output_dir( unsigned char rot ) {
    return piston_facing_dir( rot );
}

glm::ivec3 observer_front_pos( const glm::ivec3 &pos, const BlockState &s ) {
    return pos - observer_output_dir( s.rotation );
}

bool observer_points_into( const BlockState &obs, const glm::ivec3 &obs_pos, const glm::ivec3 &target ) {
    return block_definition_get_definition( obs.id )->is_observer && obs.current_redstone_power > 0 &&
           obs_pos + observer_output_dir( obs.rotation ) == target;
}

bool diode_points_into( const BlockState &cell, const glm::ivec3 &cell_pos, const glm::ivec3 &target ) {
    return repeater_points_into( cell, cell_pos, target ) || observer_points_into( cell, cell_pos, target );
}

void observer_notify_change( RepGameState &state, const glm::ivec3 &changed_pos ) {
    static const glm::ivec3 dirs[ 6 ] = {
        glm::ivec3( 0, 1, 0 ),  //
        glm::ivec3( 0, -1, 0 ), //
        glm::ivec3( 1, 0, 0 ),  //
        glm::ivec3( -1, 0, 0 ), //
        glm::ivec3( 0, 0, 1 ),  //
        glm::ivec3( 0, 0, -1 ), //
    };
    for ( const glm::ivec3 &dir : dirs ) {
        const glm::ivec3 watch_pos = changed_pos + dir;
        const BlockState cell = state.world.get_loaded_block( watch_pos );
        if ( cell.id == LAST_BLOCK_ID || !block_definition_get_definition( cell.id )->is_observer ) {
            continue;
        }
        if ( observer_front_pos( watch_pos, cell ) == changed_pos ) {
            observer_schedule_pulse( state, watch_pos );
        }
    }
}

void observer_schedule_pulse( RepGameState &state, const glm::ivec3 &pos ) {
    // Only the cell's owner simulates its observer — foreign cells' pulses
    // reach the owner through the notify on the relayed write.
    if ( !sim_owns_cell( state, pos ) ) {
        return;
    }
    const BlockState cell = state.world.get_loaded_block( pos );
    if ( cell.id == LAST_BLOCK_ID || !block_definition_get_definition( cell.id )->is_observer ) {
        return;
    }
    // MC's trigger: only an unpowered observer with no tick pending arms —
    // a change landing mid-pulse is ignored, not stacked.
    if ( cell.current_redstone_power > 0 ) {
        return;
    }
    if ( !state.pending_observer_ticks.insert( pos ).second ) {
        return;
    }
    schedule_redstone_update<ObserverEvent>( state, OBSERVER_DELAY_GT, pos );
}
