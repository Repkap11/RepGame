#pragma once


#include "common/BlockUpdateQueue.hpp"

// Returns false if a block with the given state couldn't survive at block_pos
// (no required solid face/attachment).
bool block_can_survive_at( World &world, const glm::ivec3 &block_pos, const BlockState &block_state );
// The generic needs_place_on_any_solid part of block_can_survive_at —
// exported for the tall-plant lower placement test (partner not yet placed).
bool block_supports_present( World &world, const glm::ivec3 &block_pos, const BlockState &block_state );
// The piston base a head at block_pos is attached to — the cell behind it
// holds a piston still pointing at the head — or block_pos itself for an
// orphaned head. Shared by the survive check and the pick/mine retarget.
glm::ivec3 piston_head_base( World &world, const glm::ivec3 &block_pos, const BlockState &block_state );

// The power a mechanism cell at `pos` draws directly from its
// neighbourhood: hard sources (a redstone block, a torch below, an
// attached pressed button/plate), soft sources (powered dust pointing in,
// a torch's side) and adjacent emitting blocks — the same scans
// perform_checks runs for is_redstone_mechanism cells. Never reads the
// cell's own stored power; powered_rail_chain_powered uses it so a powered
// rail loop can't hold itself on.
int mechanism_direct_power( World &world, const glm::ivec3 &pos );

// MC's PistonBaseBlock.getNeighborSignal: mechanism activation of the piston
// cell at `pos` (whose base state is `base_state`) with the front-face cell
// excluded, falling back to quasi-connectivity — the cell above scanned as
// a mechanism, skipping only the piston itself. The latched/BUD semantics
// come free from the settle's change-driven reachability.
int piston_activation_power( World &world, const glm::ivec3 &pos, const BlockState &base_state );

// Returns true if the given dust display_id points toward the given
// horizontal direction, i.e. the dust would weakly power a solid block in
// that direction. dir_from_dust points from the dust toward the block
// being powered; a dot points nowhere horizontally.
bool dust_points_toward( BlockID display_id, const glm::ivec3 &dir_from_dust );

// The merged display+power state the cell at `pos` (currently holding
// `cur`) should have, recomputed from scratch against live neighbors —
// dust connection shapes, rail shape resolution, and every power rule.
// Extracted from perform_checks: the queued wake path schedules torch
// writes from it, and the drain-end settle (redstone_settle.cpp)
// recomputes cascade cells through the exact same rules.
BlockState recompute_cell_redstone_state( World &world, const glm::ivec3 &pos, const BlockState &cur );

class BlockNextToChangeEvent : public BlockUpdateEvent {
  public:
    BlockNextToChangeEvent( long tick_number, const glm::ivec3 &pos, const glm::ivec3 &offset );
    void performAction( RepGameState &repGameState ) override;
    // A wake between two cells runs while this client owns either cell —
    // the boundary case (an owned cell next to a foreign write). Each
    // individual effect inside perform_checks still gates on the cell it
    // would write or schedule for.
    bool sim_allowed( const RepGameState &state ) const override;
    void on_sim_dropped( RepGameState &state ) override;
    bool capture_timer( TimerFileRecord &record ) const override;

  private:
    glm::ivec3 block_pos;
    glm::ivec3 affecting_block_pos;
};