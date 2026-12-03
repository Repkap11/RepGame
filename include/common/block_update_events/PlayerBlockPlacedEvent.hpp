#pragma once


#include "common/BlockUpdateQueue.hpp"

// Queues BlockNextToChangeEvents for the 6 face neighbors of `pos`, plus the
// extended offsets dust needs for vertical connections (dust over/under solid
// and non-solid neighbors). Always wakes on the physics clock with delay 0,
// whichever queue the write came from. Shared with PistonEvent, which moves
// several blocks per action.
void queue_neighbor_block_updates( RepGameState &state, const glm::ivec3 &pos );

// Mirrors the rejection checks PlayerBlockPlacedEvent::performAction applies
// to a non-state_update, non-AIR placement, so a caller can tell up front
// whether placing blockState at pos would be silently dropped.
bool player_placement_valid( World &world, const glm::ivec3 &pos, const BlockState &blockState );

// Converts one loaded block into another in place — hoe tilling, farmland
// trampling, bonemeal crop growth — where a block is replaced by a related
// block and PlayerBlockPlacedEvent's replaceable-cell rule would reject the
// write. Mirrors the event's effects: world write, multiplayer diff, and
// neighbour updates (a crop whose farmland reverts pops through the support
// check). No debris: nothing broke.
void repgame_convert_block( RepGameState &state, const glm::ivec3 &pos, BlockID new_id );

// Same conversion for mob-driven writes (grazing, trampling): a natural
// world change, not a player edit — goes through set_loaded_block_natural
// so the chunk's player_edited flag (and with it the natural-mob pen rule)
// isn't tripped by a sheep eating grass.
void repgame_convert_block_natural( RepGameState &state, const glm::ivec3 &pos, BlockID new_id );

// Whether a removal performed by this event spawns the broken block's drops:
// None never; Survival only in survival mode; Always in both game modes
// (natural causes like leaf decay don't care who removed the support).
enum class BreakDrops : uint8_t { None, Survival, Always };

// Whether the block change spawns break debris: Spawn always; None never —
// eating the last cake slice consumes the block, so debris would read as a
// mining break. Remote clients still debris on the packet replay.
enum class BreakDebris : uint8_t { Spawn, None };

class PlayerBlockPlacedEvent : public BlockUpdateEvent {
  public:
    // `intent`: the write is the player's own action (or a fixed follow-up
    // of one — a button's release, a scripted setblock) — it applies
    // locally regardless of chunk ownership (docs/multiplayer.md
    // "Simulation authority"). Side effects still gate on ownership.
    PlayerBlockPlacedEvent( long tick_number, const glm::ivec3 &block, BlockState blockState, bool state_update, BreakDrops drops = BreakDrops::None,
                            BreakDebris debris = BreakDebris::Spawn, bool intent = false );
    void performAction( RepGameState &repGameState ) override;
    bool sim_allowed( const RepGameState &state ) const override;
    void on_sim_dropped( RepGameState &state ) override;
    bool capture_timer( TimerFileRecord &record ) const override;

    // Persistence-scan accessors (redstone_persist copies in-flight events
    // into chunk timer records).
    const glm::ivec3 &pos( ) const {
        return this->block_pos;
    }
    const BlockState &state( ) const {
        return this->blockState;
    }
    bool is_state_update( ) const {
        return this->state_update;
    }
    BreakDrops drop_mode( ) const {
        return this->drops;
    }
    BreakDebris debris_mode( ) const {
        return this->debris;
    }

  private:
    glm::ivec3 block_pos;
    BlockState blockState;
    bool state_update;
    BreakDrops drops;
    BreakDebris debris;
    bool intent;
};