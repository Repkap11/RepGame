#pragma once

// Player input, movement, body, vitality, and interaction constants.

#include "common/constants_sim.hpp"

#define MOUSE_SENSITIVITY 0.18f
// Camera pitch clamp: kept just inside +/-90 so the look vector never
// degenerates exactly straight up/down.
#define CAMERA_PITCH_UP_LIMIT ( 90.0f - 0.001f )
#define CAMERA_PITCH_DOWN_LIMIT ( -90.0f + 0.001f )
// Time constant (ms) of the exponential look smoothing, tuned by feel (10 ms
// would match the old 0.5-per-tick EMA at 144 Hz); 0 disables.
#define MOUSE_SMOOTHING_MS 20.0f
#define MOVEMENT_SENSITIVITY_WALKING 0.0326f
#define MOVEMENT_SENSITIVITY_SPRINTING 0.125f
#define MOVEMENT_SENSITIVITY_FLYING 0.3f
#define MOVEMENT_SENSITIVITY_FLYING_SPRINTING 2.0f
// Vertical fly speed (blocks/tick) when ascending/descending with jump/sneak.
#define FLY_VERTICAL_SPEED 0.5f
#define FLY_SPRINT_VERTICAL_SPEED 2.0f

#define REACH_DISTANCE 7

// Third-person camera boom (camera_view.cpp): nominal eye-to-camera distance
// and the probe box half-extent (must clear the 0.1 near plane).
#define THIRD_PERSON_DIST 6.0
#define THIRD_PERSON_PROBE 0.2

// Swimming: active while the player's body (not just feet) is in a liquid.
// Movement is walking-like — WASD moves on the yaw plane at reduced speed,
// jump swims up and sneak sinks; gravity is weak and vertical speed drags
// to rest when neither is held.
#define MOVEMENT_SENSITIVITY_SWIMMING 0.016f
#define MOVEMENT_SENSITIVITY_SWIMMING_SPRINTING 0.05f
// Feet in water but body above the surface: slowed walk, normal jump.
#define MOVEMENT_SENSITIVITY_WADING 0.022f
#define MOVEMENT_SENSITIVITY_WADING_SPRINTING 0.06f
#define SWIM_VERTICAL_SPEED 0.045f
#define SWIM_SINK_SPEED 0.06f

#define PLAYER_WATER_ACCEL 0.05f
#define PLAYER_WATER_FRICTION 0.04f

// Climbing (blocks flagged "climbable" — ladders): while the body AABB
// overlaps a climbable cell, pressing forward into a blocked wall or
// jumping ascends at CLIMB_VERTICAL_SPEED, sneak hangs in place, and with
// no input gravity keeps pulling but the descent is capped at
// CLIMB_SLIDE_SPEED.
#define CLIMB_VERTICAL_SPEED 0.02f
#define CLIMB_SLIDE_SPEED 0.025f

// Movement feel: horizontal velocity is accelerated toward a target velocity
// derived from input and decelerated by friction when no input is held. All
// values are in blocks/tick. Ground accel is high so walking still feels
// responsive; air accel is lower for some in-air control; friction brings the
// player to rest quickly on the ground. Flying uses a much higher accel so it
// stays snappy.
#define PLAYER_GROUND_ACCEL 0.4f
#define PLAYER_AIR_ACCEL 0.08f
#define PLAYER_GROUND_FRICTION 0.25f
#define PLAYER_AIR_FRICTION 0.02f
#define PLAYER_FLY_ACCEL 1.0f

#define PLAYER_HEIGHT 1.85f
#define PLAYER_WIDTH 0.6f
#define PLAYER_EYE_HEIGHT 1.62f

// Sneaking pose (Minecraft-like): shorter body, lower eye. The 0.23 gap
// between eye and head stays the same as standing, so only the feet-to-eye
// distance changes.
#define PLAYER_SNEAK_HEIGHT 1.5f
#define PLAYER_SNEAK_EYE_HEIGHT 1.27f
#define PLAYER_SNEAK_EYE_DROP ( PLAYER_EYE_HEIGHT - PLAYER_SNEAK_EYE_HEIGHT )
// Sneaking walks at half normal speed; sprint-sneaking is faster but still
// well below a full sprint.
#define MOVEMENT_SENSITIVITY_SNEAKING ( MOVEMENT_SENSITIVITY_WALKING * 0.5f )
#define MOVEMENT_SENSITIVITY_SNEAKING_SPRINTING ( MOVEMENT_SENSITIVITY_WALKING * 1.5f )

// Player health: 20 half-hearts (10 hearts on the HUD). Damage below
// applies in survival only (creative is invulnerable). HURT_COOLDOWN is the
// post-hit invulnerability window that also paces periodic sources
// (lava, fire, drowning) — all of them strike at most once per cooldown.
#define PLAYER_MAX_HEALTH 20.0f
#define PLAYER_HURT_COOLDOWN_TICKS ( UPS_RATE / 2 )
// Breath meter: ~15 s of air shown as 10 bubbles (1.5 s each), then
// drowning damage per hurt cooldown.
#define PLAYER_AIR_MAX_TICKS ( 15 * UPS_RATE )
#define PLAYER_DROWN_DAMAGE 2.0f
// Per-tick fall distance (blocks) above which a landing damages; MC's
// rule: floor(distance) - 3 hp.
#define PLAYER_FALL_SAFE_DISTANCE 3.0
// Standing in lava burns fast; standing in fire burns slowly — both paced
// by the hurt cooldown (~0.5 s), so these are ~2x per second.
#define PLAYER_LAVA_DAMAGE 4.0f
#define PLAYER_FIRE_DAMAGE 1.0f
// Standing on magma burns like open fire; MC exempts sneaking.
#define PLAYER_MAGMA_DAMAGE 1.0f
// Explosion damage falls off linearly from EXPLOSION_MAX_DAMAGE at the
// center to 0 at this radius (same reach as the entity impulse).
#define PLAYER_EXPLOSION_MAX_DAMAGE 16.0f
// Peaceful regeneration: +1 hp per interval while the "Mobs" toggle is
// peaceful, survival, alive and hurt.
#define PLAYER_PEACEFUL_REGEN_TICKS ( 4 * UPS_RATE )
// Bed sleeping ("monsters nearby"): a live hostile mob within this
// distance of the player blocks the sleep (MC's 8-block check).
#define SLEEP_MONSTER_RADIUS 8.0
// Sleep lands this long past the dawn boundary: the daylight factor is
// still sunrise-dim at exact dawn (~0.71) and ~0.98 here — reads as
// morning instead of twilight (light.cpp light_daylight_factor).
#define SLEEP_WAKE_OFFSET ( 30 * UPS_RATE )
// Right-click eat also sets the standard click cadence (30 ticks) — same
// as the bow, so holding the button eats at ~5/s.

// #define EYE_POSITION_OFFSET 0.1f
#define EYE_POSITION_OFFSET ( PLAYER_EYE_HEIGHT - ( PLAYER_HEIGHT / 2.0f ) )
