#pragma once

#include "common/BlockUpdateQueue.hpp"

// One observer cell's pulse tick, scheduled by observer_schedule_pulse
// OBSERVER_DELAY_GT out when the watched cell changed. On firing it
// re-reads the cell (a broken or swapped block just returns) and applies
// MC's ObserverBlock.tick semantics through PlayerBlockPlacedEvent state
// updates: an unpowered observer turns on and re-arms for another
// OBSERVER_DELAY_GT (which then turns it back off — a change at T pulses
// the output for [T+2, T+4)); a powered one turns off.
class ObserverEvent : public BlockUpdateEvent {
  public:
    ObserverEvent( long tick_number, const glm::ivec3 &pos );
    void performAction( RepGameState &repGameState ) override;
    bool sim_allowed( const RepGameState &state ) const override;
    void on_sim_dropped( RepGameState &state ) override;
    bool capture_timer( TimerFileRecord &record ) const override;
    const glm::ivec3 &pos( ) const {
        return this->block_pos;
    }

  private:
    glm::ivec3 block_pos;
};
