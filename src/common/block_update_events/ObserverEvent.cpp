#include "common/block_update_events/ObserverEvent.hpp"
#include "common/RepGame.hpp"
#include "common/observer.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/constants_redstone.hpp"
#include "common/sim_authority.hpp"
#include "common/utils/map_storage.hpp"

ObserverEvent::ObserverEvent( long tick_number, const glm::ivec3 &pos ) : BlockUpdateEvent( tick_number ), block_pos( pos ) {
    this->name = "ObserverEvent";
}

bool ObserverEvent::sim_allowed( const RepGameState &state ) const {
    return sim_owns_cell( state, this->block_pos );
}

void ObserverEvent::on_sim_dropped( RepGameState &state ) {
    state.pending_observer_ticks.erase( this->block_pos );
}

bool ObserverEvent::capture_timer( TimerFileRecord &record ) const {
    record.type = TIMER_EVENT_OBSERVER;
    record.x = this->block_pos.x;
    record.y = this->block_pos.y;
    record.z = this->block_pos.z;
    return true;
}

void ObserverEvent::performAction( RepGameState &repGameState ) {
    repGameState.pending_observer_ticks.erase( this->block_pos );
    World &world = repGameState.world;
    const BlockState cell = world.get_loaded_block( this->block_pos );
    if ( cell.id == LAST_BLOCK_ID || !block_definition_get_definition( cell.id )->is_observer ) {
        return;
    }
    if ( cell.current_redstone_power > 0 ) {
        BlockState off_state = cell;
        off_state.current_redstone_power = 0;
        schedule_redstone_update<PlayerBlockPlacedEvent>( repGameState, 0, this->block_pos, off_state, true );
    } else {
        BlockState on_state = cell;
        on_state.current_redstone_power = REDSTONE_SOURCE_POWER;
        schedule_redstone_update<PlayerBlockPlacedEvent>( repGameState, 0, this->block_pos, on_state, true );
        repGameState.pending_observer_ticks.insert( this->block_pos );
        schedule_redstone_update<ObserverEvent>( repGameState, OBSERVER_DELAY_GT, this->block_pos );
    }
}
