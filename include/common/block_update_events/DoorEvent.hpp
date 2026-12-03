#pragma once


#include "common/BlockUpdateQueue.hpp"

// Toggles a door pair open/closed (right-click) or syncs it to its combined
// redstone power (a power edge queued by PlayerBlockPlacedEvent). The event
// resolves the lower half from either cell, validates the pair, and rewrites
// both halves' rotations so a stale event is a harmless no-op.
class DoorEvent : public BlockUpdateEvent {
  public:
    typedef enum {
        TOGGLE,
        SYNC_POWER,
    } Mode;
    DoorEvent( long tick_number, const glm::ivec3 &pos, Mode mode );
    void performAction( RepGameState &repGameState ) override;
    // TOGGLE is player intent (always runs); SYNC_POWER is owner work.
    bool sim_allowed( const RepGameState &state ) const override;
    void on_sim_dropped( RepGameState &state ) override;
    bool capture_timer( TimerFileRecord &record ) const override;
    const glm::ivec3 &pos( ) const {
        return this->block_pos;
    }
    Mode get_mode( ) const {
        return this->mode;
    }

  private:
    glm::ivec3 block_pos;
    Mode mode;
};
