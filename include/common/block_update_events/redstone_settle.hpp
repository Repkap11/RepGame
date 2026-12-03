#pragma once

#include <glm/glm.hpp>

#include "common/block_types.hpp"

class World;
struct RepGameState;

// The synchronous redstone settle: dust power/shape, weak/hard power in
// solids and mechanism activation are pure functions of the connection
// graph plus the hard power sources (torches/repeaters/levers/buttons/
// plates — all invariant mid-drain, since they only change through delayed
// queued writes). Rather than rippling one hop per tick through queued
// events, the settle recomputes that layer to its fixed point at the end
// of the drain the triggering write landed in — MC's computational shape:
// wire is instant, gates (torch 2 gt, repeater, piston, door, button)
// keep their delays on the event queues.
//
// Every power-affecting write already funnels through
// queue_neighbor_block_updates, which seeds the written cell via
// redstone_note_write; repgame_drain_block_updates runs redstone_settle
// after both queue drains. The settle spreads from each changed cell
// across the same wake-neighbor set the queued path uses, recomputing
// each cell through recompute_cell_redstone_state — the exact function
// perform_checks uses — so the two paths can never disagree about what a
// cell's state should be. Termination is change-driven: a cell only
// re-spreads when its state actually changed, and cells past the power-15
// frontier never change, so no distance cap is needed (a hard iteration
// cap logs and bails as a pathology backstop).

// The neighbor cells a write at `pos` must wake for redstone purposes:
// the 6 face neighbors plus the corner-gated diagonal dust cells (same
// gating queue_neighbor_block_updates uses — extracted so the queued
// wakes and the settle spread never diverge). Writes up to 14 offsets
// into `out` (pos-relative) and returns the count.
int redstone_wake_offsets( World &world, const glm::ivec3 &pos, glm::ivec3 *out );

// Seed a just-written cell for the drain-end settle. Called from
// queue_neighbor_block_updates — every power-affecting write goes through
// it, including piston landing writes, TNT ignition removal and the
// settle's own cascade writes.
void redstone_note_write( RepGameState &state, const glm::ivec3 &pos );

// Run the settle pass over all seeded cells until the network reaches its
// fixed point or the iteration cap trips. Runs once at the end of
// repgame_drain_block_updates, never recursively.
void redstone_settle( RepGameState &state );

// The mechanism edge triggers that run inline after a power-state write:
// door SYNC_POWER scheduling on a combined-power edge, piston_update on
// any edge, TNT ignition on a rising edge. Extracted from
// PlayerBlockPlacedEvent::performAction so the settle's cascade writes
// trigger mechanisms exactly like queued writes do — same ordering
// (write first, triggers inline after), same pre/post power comparison.
// `state_update` carries the write's id-preserving semantics (settle
// writes always preserve the id, so they pass true).
void repgame_redstone_edge_triggers( RepGameState &state, const glm::ivec3 &pos, //
                                     const BlockState &prev_state, const BlockState &written_state, bool state_update );
