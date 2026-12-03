#pragma once


#include "common/BlockUpdateQueue.hpp"

// Re-checks whether the local player is standing on the pressure plate at
// block_pos. Presses/unpresses it via PlayerBlockPlacedEvent and reschedules
// itself while occupied, so the plate releases shortly after the player
// steps off.
class PressurePlateEvent : public BlockUpdateEvent {
  public:
    PressurePlateEvent( long tick_number, const glm::ivec3 &pos );
    // Presser-simulated: only the local player's feet can stand on a plate
    // (the detection reads state.camera), so the check chain is player
    // intent and always runs — the base-class sim_allowed returns true.
    void performAction( RepGameState &repGameState ) override;
    bool capture_timer( TimerFileRecord &record ) const override;
    const glm::ivec3 &pos( ) const {
        return this->block_pos;
    }

  private:
    glm::ivec3 block_pos;
};
