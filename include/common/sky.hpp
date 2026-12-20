#pragma once

// ---------------------------------------------------------------------------
// sky.hpp — procedural sky dome parameter resolution.
//
// sky_resolve() maps (world_time, weather, dimension) to one SkyParams that
// every sky consumer reads: the shaders get it through sky_apply_uniforms
// (sky_glsl.hpp declares the matching uniforms), the fog band reads fx, and
// the fog blend target reads fog_color. The palette lives in a static table
// in sky.cpp — tweak it there or live through the ImGui "Sky / Weather"
// override sliders.
// ---------------------------------------------------------------------------

#include <glm/glm.hpp>

#include "common/dimension.hpp"
#include "common/weather.hpp"

class Shader;

// Cloud-plane scroll offsets (u_CloudOffsetCalm/Storm, u_CloudBank), in
// sky_clouds texture tiles, already fract()ed: base (R) + detail (G) layer
// per wind set, plus the slow bank (B) field. See sky_cloud_offsets.
struct SkyCloudOffsets {
    glm::vec2 calm_base, calm_detail, calm_bank;
    glm::vec2 storm_base, storm_detail, storm_bank;
};

struct SkyParams {
    int style;                       // SKY_* from dimension_profile.hpp
    // On the 45°-latitude celestial equator (sky_sun_dir): rises due
    // east, transits due south at 45° at noon, sets due west.
    glm::vec3 sun_dir;
    // Time-of-day height sin(day angle) = sun_dir.y / cos45°: 1 at noon,
    // 0 at sunrise/sunset, -1 at midnight. The day/night timing input —
    // palette weights, star gates, sky-light factor — NOT the geometric
    // elevation; keyed to light_daylight_factor's sin(ang) so twilight
    // matches the terrain light. u_SunHeight in the shader.
    float sun_height;
    // Exactly opposite the sun on the same 45° equator track: rises due
    // east at sunset, transits due south at 45° at midnight, sets due
    // west at sunrise.
    glm::vec3 moon_dir;
    glm::vec3 zenith;                // straight-up gradient color (ungraded)
    glm::vec3 horizon;               // horizon gradient color toward the sun (ungraded)
    // Horizon colour opposite the sun's azimuth — dusky blue-violet at
    // twilight; == horizon for DAY/NIGHT palettes so noon/midnight are
    // azimuth-uniform.
    glm::vec3 horizon_away;
    glm::vec3 ground;                // below-horizon dome color (ungraded)
    glm::vec3 sun_color;             // disc/scatter/glow tint (ungraded)
    float sun_size;                  // dot(dir,sun) threshold of the disc edge
    float sun_glow;                  // glow lobe strength
    float sun_visibility;            // weather fade on disc/glow/moon (0-1)
    float moon_phase;                // 0 new, 0.25 first quarter, 0.5 full, 0.75 last
    float moon_illumination;         // lit fraction of the disc (0 new .. 1 full)
    float star_alpha;                // weather/day gate on the star layer
    // Faintest star magnitude drawn (u_StarLimit): -0.02 at daylight up to
    // 1 at full darkness, dropped by moonlight — dim stars fade out first
    // under a full moon and near twilight.
    float star_limit;
    // Celestial frame the star field is drawn in: the rotating equatorial
    // axes share the moon's hour angle, and the pole is fixed 45° above
    // the northern horizon (world -z). star_axis_x is the moon's
    // direction — the moon's frame coordinate is (1, 0, 0), the sun's
    // (-1, 0, 0), both locked to the stars.
    glm::vec3 star_axis_x;
    glm::vec3 star_axis_y;
    glm::vec3 sky_pole;
    float cloud_cover;               // cloud-plane coverage threshold drop + veil
    // Cloud drift: per-layer offsets for the calm and storm wind sets, and
    // the weather wind (0 calm .. 1 storm) the shader crossfades them by.
    SkyCloudOffsets clouds;
    float cloud_wind;
    // Thunderstorm strength (fx.thunder): fully closes and darkens the deck.
    float cloud_storm;
    float desaturate;                // u_SkyGrade.x
    float brightness;                // u_SkyGrade.y
    glm::vec3 fog_color;             // horizon-weighted, graded fog target
    // Skylight hue for terrain/mobs (u_SkyLightTint): warm twilight, cool
    // moonlight, desaturated toward neutral by weather. Luminance is 1 —
    // hue only, no brightness change. vec3(1) for non-procedural styles.
    glm::vec3 sky_light_tint;
    WeatherEffects fx;               // the blended weather row this resolved from
};

// Resolve the sky for a frame. world_time drives the sun/moon phase (the
// same frac as light_daylight_factor: 0 sunrise, 0.25 noon); alpha slides
// the sun smoothly between ticks.
SkyParams sky_resolve( long world_time, float alpha, DimensionId dim, const WeatherEffects &fx, float lightning_flash = 0.0f );

// Lunar phase from the world clock: continuous in (world_time, alpha) so it
// never pops at a day boundary, identical on every client since world_time
// is synced. 0 = new, 0.5 = full; midnight of day 0 is a full moon.
float sky_moon_phase( long world_time, float alpha );

// Lit fraction of the disc for a phase (0 new .. 1 full) — the shader's
// halo/ring scale and the ImGui phase override both derive it from this.
float sky_moon_illumination( float phase );

// Sun direction on the tilted celestial equator for a world clock —
// sky_resolve uses it (the sun's declination is always 0).
glm::vec3 sky_sun_dir( long world_time, float alpha );

// Period of sky_cloud_offsets: 8 in-game days (the lunar cycle length).
#define SKY_CLOUD_PERIOD_TICKS ( 8L * DAY_LENGTH_TICKS )

// Cloud-plane offsets from the world clock: a pure, periodic function
// (SKY_CLOUD_PERIOD_TICKS, integer tile drift per period) so the wrap
// never pops and every client draws the same clouds — /time set jumps them.
// Each wind set's layers move as one rigid deck (shared drift + heading
// wobble) with small relative nudges, so shapes evolve slowly; the heading
// veers without ever reversing.
SkyCloudOffsets sky_cloud_offsets( long world_time, float alpha );

// The fixed celestial pole direction (45° above the northern horizon) —
// shared by sky_resolve's star frame and the shader's moon disc frame.
glm::vec3 sky_pole_dir( );

// Faintest star magnitude visible for a sun elevation and moon state —
// sky_resolve uses it, and game_render reruns it when the ImGui moon-phase
// dial overrides moon_illumination.
float sky_star_limit( float sun_y, float moon_illumination, float moon_y );

// Uploads u_SkyStyle/u_SunDir/u_SunHeight/u_MoonDir/u_SkyZenith/u_SkyHorizon/u_SkyGround/
// u_SunColor/u_SunParams/u_MoonParams/u_StarAlpha/u_StarLimit/u_StarAxisX/
// u_StarAxisY/u_SkyPole/u_CloudCover/u_CloudOffsetCalm/u_CloudOffsetStorm/
// u_CloudBank/u_CloudWind/u_CloudStorm/u_SkyGrade (declared in
// sky_glsl.hpp). Call on the programs that run sky_color — the object (sky
// dome) and chunk (LOW-tier fog) shaders.
void sky_apply_uniforms( Shader &shader, const SkyParams &params );

// The render-daylight factor: sky-light scale for terrain/mobs. Weather's
// daylight_scale dims it (render only — mob sun reactions keep the raw
// light_daylight_factor until they get their own consumer).
float render_daylight( long world_time, float night_ambient, const WeatherEffects &fx, float lightning_flash = 0.0f );
