#pragma once

// ---------------------------------------------------------------------------
// weather.hpp — table-driven weather state and blended effects.
//
// One row per WeatherKind; every effect is read from one blended
// WeatherEffects struct. Adding a kind = adding a table row; adding an
// effect = adding a column plus one consumer.
//
// Effect -> consumer index:
//   cloud_cover      -> sky_resolve/sky_glsl (cloud-plane coverage + veil)
//   sky_desaturate   -> sky_resolve/sky_glsl (u_SkyGrade.x)
//   sky_brightness   -> sky_resolve/sky_glsl (u_SkyGrade.y)
//   sun_visibility   -> sky_resolve/sky_glsl (u_SunParams.z: disc, glow, moon)
//   daylight_scale   -> render_daylight (render only — mobs read
//                       mob_daylight_scale instead)
//   fog_range_scale  -> weather_fog_band in World::draw
//   fog_max_frac     -> weather_fog_band in World::draw
//   precipitation    -> Precipitation renderer + rain ambience
//   mob_daylight_scale -> mobs_ai daylight-burn check (rain hides the sun)
//   thunder          -> weather_lightning_at/flash schedule + thunder SFX
//   wind             -> sky_resolve/sky_glsl (calm->storm cloud drift blend)
// ---------------------------------------------------------------------------

#include <stdint.h>

#include "common/constants_sim.hpp" // UPS_RATE
#include "common/dimension.hpp"

// Wire/disk-stable ids (WEATHER packet, world.dat/player.dat in the
// multiplayer/persistence phase) — never renumbered.
enum WeatherKind : uint8_t {
    WEATHER_CLEAR = 0,
    WEATHER_OVERCAST = 1,
    WEATHER_CLOUDY = 2,
    WEATHER_RAIN = 3,
    WEATHER_THUNDERSTORM = 4,
    WEATHER_COUNT,
};

typedef struct {
    const char *name;
    // Player-facing line shown in chat when /weather changes to this
    // kind — natural rolls are silent. Plain language, no technical
    // wording.
    const char *arrive_msg;
    // Scheduling (authority roll): relative pick weight, state duration
    // range, and blend length — all in ticks (UPS_RATE per second).
    int roll_weight;
    uint32_t min_ticks;
    uint32_t max_ticks;
    uint32_t transition_ticks;
    // Effects (see the consumer index above).
    float cloud_cover;
    float sky_desaturate;
    float sky_brightness;
    float sun_visibility;
    float daylight_scale;
    float fog_range_scale;
    float fog_max_frac;
    float precipitation;      // 0..1 falling-precipitation strength
    float mob_daylight_scale; // scales the daylight undead burn in
    float thunder;            // 0..1 storm/lightning activity
    float wind;               // 0..1 cloud drift: calm layer set -> storm set
} WeatherProfile;

// The effect columns of a WeatherProfile, blended between rows during a
// transition. All weather-sensitive rendering reads this one struct.
typedef struct {
    float cloud_cover;
    float sky_desaturate;
    float sky_brightness;
    float sun_visibility;
    float daylight_scale;
    float fog_range_scale;
    float fog_max_frac;
    float precipitation;
    float mob_daylight_scale;
    float thunder;
    float wind;
} WeatherEffects;

// Counts down in ticks on its own clock, separate from world_time, so
// /time set never disturbs a transition.
struct WeatherState {
    WeatherKind kind = WEATHER_CLEAR; // blend target / current
    WeatherKind prev = WEATHER_CLEAR; // row the transition started from
    uint32_t transition_elapsed = 0;  // ticks into the prev->kind blend
    // Length of the current transition in ticks, captured when it began
    // (profile transition_ticks for rolls, shorter for commands). 0 = no
    // transition in progress / already arrived (progress is 1).
    uint32_t transition_ticks = 0;
    uint32_t remaining = 0;           // ticks left in `kind` before a re-roll
};

// Fade length for command-driven sets (/weather, dbgcmd, mp_test ctl) —
// natural rolls keep the profile's transition_ticks. The server clamps a
// requested fade to <= the profile's transition_ticks.
#define WEATHER_COMMAND_FADE_TICKS ( 5 * UPS_RATE )

// Table lookup; invalid kinds clamp to CLEAR.
const WeatherProfile *weather_profile( WeatherKind kind );
// "<kind>" -> WeatherKind, or WEATHER_COUNT on no match (env var, /weather).
WeatherKind weather_kind_from_name( const char *name );
// True for kinds that precipitate (rain/thunderstorm) — the overcast
// bracketing rule and the sleep-clears-weather check share it.
bool weather_kind_is_wet( WeatherKind kind );
// "clear|overcast|..." in table order for usage/completion strings.
const char *weather_kinds_list( );

// Authority tick (singleplayer client or server): advances the transition,
// counts `remaining` down and, at 0, rolls the next kind by weight.
// rng_state is a caller-owned xorshift32 state (0 is reseeded).
void weather_tick( WeatherState &weather, uint32_t &rng_state );
// Non-authority advance (multiplayer client between server syncs): the
// transition and remaining count down, but no roll ever happens.
void weather_count_down( WeatherState &weather );
// Force a kind (chat command / ImGui): starts a transition from the current
// kind. duration_ticks 0 = the new profile's min_ticks; transition_ticks 0 =
// the new profile's transition_ticks (commands pass a shorter fade).
void weather_set( WeatherState &weather, WeatherKind kind, uint32_t duration_ticks, uint32_t transition_ticks = 0 );

// Blended effects: smoothstep of the transition progress lerps the prev row
// into the kind row; progress 0 is exactly prev's row, 1 exactly kind's.
// Dimensions whose profile has has_weather == 0 always get the CLEAR row.
WeatherEffects weather_effects( const WeatherState &weather, DimensionId dim );

struct WeatherStrike {
    uint32_t variant = 0;     // 0..3 flicker shape
    float distance = 0.0f;    // blocks (~metres) from the listener
};
// Distance shape, shared by flash + thunder (WEATHER_LIGHTNING_* in weather.cpp).
float weather_lightning_flash_peak( float distance );   // 1 near -> ~0.19 far
float weather_lightning_thunder_gain( float distance ); // 1 near -> ~0.1 far
float weather_lightning_thunder_delay_s( float distance ); // 0.1 s near -> 2 s far, linear
const char *weather_lightning_thunder_sfx( float distance ); // SFX pool: near / mid / far clip
// Lightning schedule: a deterministic pure function of the world clock, so
// every client flashes/thunders in sync without extra wire state. True on
// the tick a strike starts; `strike` (nullptr allowed) gets the flicker
// variant and the per-strike distance that shapes flash peak, thunder
// delay and thunder gain.
bool weather_lightning_at( long world_time_tick, float thunder, WeatherStrike *strike );
// 0..1 flash intensity at the interpolated instant (sharp attack, ~0.25 s
// decay, variant-dependent second flicker, peak dimmed by distance).
// 0 when thunder is 0.
float weather_lightning_flash( long world_time, float alpha, float thunder );

// The distance-fog band, shared by every dimension: fog_far sits at the
// render edge, fog_near starts `base_range * fog_range_scale` blocks earlier
// (capped at `fog_max_frac` of the render distance). CLEAR reproduces the
// historical 0.38-capped band exactly.
void weather_fog_band( float render_distance, float base_range_blocks, const WeatherEffects &fx, float &fog_near, float &fog_far );
