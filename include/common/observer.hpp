#pragma once

// Observer (OBSERVER) facing and trigger logic — MC's ObserverBlock. Pure
// functions over World::get_loaded_block so the unit tests can drive them
// — the same style as common/repeater.hpp. Used by ObserverEvent (the
// scheduled pulse tick), the power reads in BlockNextToChangeEvent, the
// dust connection rule and the change-detection sites.
//
// Encoding: rotation is the piston scheme (0-3 yaw in the shared order,
// PISTON_ROTATE_UP/DOWN for the vertical pair), and piston_facing_dir is
// the output direction — the observer's output tile sits in the def's
// front slot, which the placement yaw aims at the player. The watched
// cell is the opposite face: pos - output_dir.
// current_redstone_power is the pulse output: 0 or REDSTONE_SOURCE_POWER,
// owned exclusively by ObserverEvent.

#include <glm/glm.hpp>

#include "common/block_types.hpp"

class World;
struct RepGameState;

// The unit vector the observer at rotation `rot` outputs toward — its
// back face, the direction it was pushed away from the player.
glm::ivec3 observer_output_dir( unsigned char rot );

// The cell the observer at `pos` watches — the face opposite the output.
glm::ivec3 observer_front_pos( const glm::ivec3 &pos, const BlockState &s );

// Whether `obs` is a powered observer whose output cell is `target` —
// the only direction an observer feeds.
bool observer_points_into( const BlockState &obs, const glm::ivec3 &obs_pos, const glm::ivec3 &target );

// Repeater or observer — the two one-way sources. For the reads that
// treat both identically (dust feeds, mechanism scan, torch attachment).
bool diode_points_into( const BlockState &cell, const glm::ivec3 &cell_pos, const glm::ivec3 &target );

// A cell's contents changed: schedule a pulse on every face-adjacent
// observer watching it. Called from queue_neighbor_block_updates (which
// funnels every ordinary write) and explicitly after the owner-side
// natural writes that skip the neighbour queue (crop growth, grass
// death/spread, tree growth).
void observer_notify_change( RepGameState &state, const glm::ivec3 &changed_pos );

// Queue an ObserverEvent for `pos` OBSERVER_DELAY_GT out. No-ops on
// foreign cells, non-observers, already-powered cells and cells with a
// tick pending (state.pending_observer_ticks dedupes).
void observer_schedule_pulse( RepGameState &state, const glm::ivec3 &pos );
