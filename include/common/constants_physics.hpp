#pragma once

// Shared movement physics and collision constants.

#define TERMINAL_VELOCITY 0.5f
#define JUMP_STRENGTH 0.07f
#define GRAVITY_STRENGTH 0.002f

// Gravity is much weaker in water and vertical velocity decays each tick, so
// idle players sink gently and fall momentum from above dies quickly.
#define WATER_GRAVITY_STRENGTH 0.0004f
#define WATER_VERTICAL_DRAG 0.9f
#define SWIM_TERMINAL_VELOCITY 0.15f

// Collision: max distance the player may move on a single axis per collision
// substep. Must stay below the smallest player AABB half-dimension (PLAYER_WIDTH/2
// = 0.3) so a single substep can never tunnel through a 1-block-thick wall.
#define COLLISION_MAX_SUBSTEP 0.27f
// Collision: how high the player can step up without jumping. Covers slabs
// (0.5) and snow layers; full blocks (1.0) still require a jump. Set slightly
// above 0.5 so floating-point error doesn't prevent stepping a half slab.
#define STEP_HEIGHT 0.6f
