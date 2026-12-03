#pragma once

// Load-time gate revival and timer-event persistence for redstone
// (docs/redstone.md). Two cooperating pieces:
//
// - Revival scan: when a chunk finalizes (or its CHUNK_ROLE grant makes
//   this client the owner), its edited gate cells — torches and
//   repeaters, the only cells whose transitions live on the event queue
//   — are recorded as candidates. A per-tick pass then re-evaluates each
//   candidate whose cell is unchanged, fully loaded and locally owned:
//   in multiplayer a candidate must first survive the
//   REDSTONE_REVIVAL_CONFIRM_GT window untouched (a clock another client
//   simulates changes state within it via relayed writes), so only a
//   truly frozen gate is restarted. Wire is never reseeded — power levels
//   persist on the cells and the wire layer is already a fixed point.
//
// - Timer sidecar: the genuinely timing-bearing redstone-clock events
//   (repeater pulses, button releases, door syncs, plate rechecks,
//   torch delay writes) are captured into a per-chunk `timers` record
//   when their target cell is unloaded, and re-scheduled with their
//   remaining delay when the chunk revives. In singleplayer the capture
//   lands in the local `timers` sidecar; in multiplayer the same capture
//   becomes a TIMER_HANDOFF upload — the server holds the records (in
//   memory and the timers_* sidecar) and hands them to the next owner,
//   so pending timing survives ownership flips and the last logout.
//   Revival stays as the crash fallback: an owner lost without handoff
//   (SIGKILL, timeout) leaves only the confirm-window gate scan.
//
// Include from .cpp files only.

#include <vector>

#include <glm/glm.hpp>

#include "common/utils/map_storage.hpp" // TimerFileRecord

struct RepGameState;
class Chunk;

// Re-schedule a live chunk's restored timer events and record its edited
// gate cells as revival candidates. Called for just-finalized chunks from
// the tick-level drain (tests may call it directly).
void redstone_revive_chunk( RepGameState &state, Chunk &chunk );

// Record a live chunk's edited gate cells as revival candidates —
// the half of redstone_revive_chunk that also runs on a CHUNK_ROLE owner
// grant in multiplayer (NetEntities::apply_chunk_role).
void redstone_revive_gates( RepGameState &state, Chunk &chunk );

// The tick-level half: drains the finalized-chunk revival list, advances
// the revival candidates (confirmation window, ownership and frontier
// checks), and runs the capture scan that diverts in-flight timer events
// targeting unloaded cells into their chunk's timers record. Called at
// the top of repgame_drain_block_updates, before either queue drain —
// the scan must capture an event before the drain that would fire
// (and lose) it.
void redstone_persist_tick( RepGameState &state );

// The shutdown half: captures everything still in flight on the redstone
// queue, before the loader teardown.
void redstone_persist_all( RepGameState &state );

// Take one chunk's in-flight timer events off the redstone queue: capture
// every persistable event targeting `chunk_pos` into records (remaining_gt
// frozen at now), remove the events from the queue, and drop the chunk's
// revival candidates — the records now own that chunk's pending timing.
std::vector<TimerFileRecord> redstone_take_chunk_timers( RepGameState &state, const glm::ivec3 &chunk_pos );

// Re-schedule one restored timer record against the current clock
// (dedupe sets re-armed like the original scheduling paths).
void redstone_restore_timer( RepGameState &state, const TimerFileRecord &record );

// The multiplayer shutdown half: take every chunk's in-flight timers and
// send each set to the server as TIMER_HANDOFF. Must run while the socket
// is still open (before Multiplayer::cleanup).
void redstone_handoff_all( RepGameState &state );
