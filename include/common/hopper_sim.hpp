#pragma once

// The per-game-tick container simulation: furnaces (kept for test_furnace
// through World::tick_furnaces) plus hopper push/pull/suction on the
// redstone clock. Lives in hopper_sim.cpp.

#include <glm/glm.hpp>

struct RepGameState;
struct HopperContents;

// May this client simulate the container at `pos`? Always true in
// singleplayer; in multiplayer it means this client holds the chunk's
// container lease (docs/multiplayer.md "Containers").
bool container_authority( RepGameState &state, const glm::ivec3 &pos );

// Replaces the bare tick_furnaces call in RepGame::tick: furnaces every
// physics tick under authority, hoppers once per new redstone tick.
void repgame_tick_containers( RepGameState &state );

// Advances every authoritative hopper one game tick (delegates to
// World::tick_hoppers, which needs private Chunk access).
void repgame_tick_hoppers( RepGameState &state );

// One hopper's game tick: cooldown decrement, then push-then-pull (plus
// item-entity suction) when the cooldown reaches 0. Returns true when the
// stored contents changed. Called by World::tick_hoppers; also for tests.
bool hopper_tick_one( RepGameState &state, const glm::ivec3 &pos, HopperContents &h );
