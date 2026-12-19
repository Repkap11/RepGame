#include "common/sky.hpp"

#include <cmath>

#include <glm/gtc/constants.hpp>

#include "common/constants_sim.hpp"
#include "common/dimension_profile.hpp"
#include "common/light.hpp"
#include "common/renderer/shader.hpp"

// Palette keyframes, blended by sun elevation: NIGHT is the deep-night row,
// DAWN/DUSK the horizon key (picked by which side of the sky the sun is on),
// DAY the high-sun row. Colors are ungraded — the weather desaturation and
// brightness scale happen in the shader (u_SkyGrade) so they cover the sun
// disc, stars and clouds too; the CPU-side fog_color applies the same grade
// by hand.
typedef struct {
    glm::vec3 zenith;
    glm::vec3 horizon;
    // Horizon colour on the anti-sun side (twilight is directional — the
    // warm key only fills the sky toward the sun). == horizon for DAY and
    // NIGHT so noon/midnight are unchanged.
    glm::vec3 horizon_away;
    glm::vec3 ground;
    glm::vec3 sun_color;
    float sun_size; // dot(dir,sun) threshold: ~0.999 = small disc
    float sun_glow;
    glm::vec3 light; // skylight hue on terrain/mobs (normalized to lum 1 below)
} SkyKey;

static const SkyKey SKY_KEY_NIGHT = {
    { 0.010f, 0.016f, 0.045f }, // zenith: near-black navy
    { 0.030f, 0.040f, 0.080f }, // horizon: faint blue lift
    { 0.030f, 0.040f, 0.080f }, // horizon_away: == horizon (no twilight direction)
    { 0.004f, 0.004f, 0.010f }, // ground
    { 0.45f, 0.40f, 0.32f },    // sun color (below horizon, only feeds scatter)
    0.9990f, 0.10f,
    { 0.70f, 0.80f, 1.00f },    // light: cool blue moonlight
};
static const SkyKey SKY_KEY_DAWN = {
    { 0.12f, 0.20f, 0.46f },
    { 0.99f, 0.55f, 0.30f }, // orange-pink sunrise horizon (sun side)
    { 0.40f, 0.45f, 0.66f },    // horizon_away: cool dusky blue-violet
    { 0.10f, 0.08f, 0.09f },
    { 1.00f, 0.55f, 0.25f },
    0.9986f, 0.60f,
    { 1.00f, 0.80f, 0.62f },    // light: warm sunrise
};
static const SkyKey SKY_KEY_DUSK = {
    { 0.10f, 0.14f, 0.38f },
    { 0.94f, 0.42f, 0.26f }, // deeper red-orange than dawn (sun side)
    { 0.36f, 0.37f, 0.60f },   // horizon_away: cool dusky blue-violet
    { 0.08f, 0.06f, 0.08f },
    { 1.00f, 0.45f, 0.20f },
    0.9986f, 0.60f,
    { 1.00f, 0.72f, 0.55f },    // light: deeper warm sunset
};
static const SkyKey SKY_KEY_DAY = {
    { 0.19f, 0.40f, 0.85f }, // deep blue zenith
    { 0.62f, 0.76f, 0.94f }, // pale horizon
    { 0.62f, 0.76f, 0.94f }, // horizon_away: == horizon (noon unchanged)
    { 0.28f, 0.27f, 0.25f },
    { 1.00f, 0.97f, 0.88f },
    0.9993f, 0.40f,
    { 1.00f, 0.98f, 0.94f },    // light: near-neutral, very slightly warm
};

static glm::vec3 sky_key_mix3( const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, float wa, float wb, float wc ) {
    return a * wa + b * wb + c * wc;
}

// Sky-lit factor shared with sky_glsl.hpp's cloud/veil dimming — keep the
// constants and formula in sync (the GLSL side reads them from SKY_LIGHT_*).
#define SKY_LIGHT_FLOOR 0.06f
#define SKY_VEIL_GREY 0.42f, 0.44f, 0.47f
#define SKY_VEIL_MIX 0.45f

static float sky_light_factor( const float sun_y ) {
    return glm::mix( SKY_LIGHT_FLOOR, 1.0f, glm::smoothstep( -0.25f, 0.25f, sun_y ) );
}

// Lunar cycle: 8 days. The offset puts midnight of day 0 (a fresh world) at
// full moon and midnight of day 4 at new.
#define MOON_CYCLE_DAYS 8
#define MOON_PHASE_OFFSET ( 0.5f - 0.75f / MOON_CYCLE_DAYS )

float sky_moon_phase( const long world_time, const float alpha ) {
    const long cycle = MOON_CYCLE_DAYS * DAY_LENGTH_TICKS;
    // Modulo in long first so large clocks keep float precision.
    long t = world_time % cycle;
    if ( t < 0 ) {
        t += cycle;
    }
    float phase = fmodf( ( static_cast<float>( t ) + alpha ) / static_cast<float>( cycle ) + MOON_PHASE_OFFSET, 1.0f );
    if ( phase < 0.0f ) {
        phase += 1.0f;
    }
    return phase;
}

float sky_moon_illumination( const float phase ) {
    return 0.5f * ( 1.0f - cosf( 2.0f * glm::pi<float>( ) * phase ) );
}

// Celestial sphere tilted to a 45° latitude: the pole sits 45° above the
// northern (-z) horizon so the moon and stars arc through the southern
// (+z) sky. World axes: +x east, -z north, +y up.
#define SKY_LATITUDE_DEG 45.0f
#define MOON_DECL_SWING_DEG 15.0f

// Fixed celestial pole and the equator point due south on the meridian —
// the rotating equatorial frame (X_h/Y_h in sky_resolve) spins around P.
glm::vec3 sky_pole_dir( ) {
    const float lat = glm::radians( SKY_LATITUDE_DEG );
    return glm::vec3( 0.0f, sinf( lat ), -cosf( lat ) );
}

// Day fraction shared by sun/moon placement (0 = sunrise, 0.25 = noon,
// 0.5 = sunset, 0.75 = midnight), slid by alpha for sub-tick motion.
static float sky_day_frac( const long world_time, const float alpha ) {
    long t = world_time % DAY_LENGTH_TICKS;
    if ( t < 0 ) {
        t += DAY_LENGTH_TICKS;
    }
    return ( static_cast<float>( t ) + alpha ) / static_cast<float>( DAY_LENGTH_TICKS );
}

// Equatorial point at hour angle h and declination dec on the tilted
// sphere: cos(dec) times the rotating axis X_h = cos(h)·E + sin(h)·S plus
// sin(dec) times the pole. Shared by the sun, the moon and the star
// frame's rotating axes (Y_h is the same point at h + PI/2).
static glm::vec3 sky_equatorial( const float h, const float dec ) {
    const float lat = glm::radians( SKY_LATITUDE_DEG );
    const glm::vec3 south( 0.0f, cosf( lat ), sinf( lat ) );
    const glm::vec3 x_h = cosf( h ) * glm::vec3( 1.0f, 0.0f, 0.0f ) + sinf( h ) * south;
    return cosf( dec ) * x_h + sinf( dec ) * sky_pole_dir( );
}

glm::vec3 sky_sun_dir( const long world_time, const float alpha ) {
    // Hour angle ang: rises due east at frac 0, transits due south at 45°
    // at noon, sets due west at frac 0.5.
    return sky_equatorial( 2.0f * glm::pi<float>( ) * sky_day_frac( world_time, alpha ), 0.0f );
}

glm::vec3 sky_moon_dir( const long world_time, const float alpha, const float phase ) {
    const float frac = sky_day_frac( world_time, alpha );
    // Hour angle h = ang + PI keeps the old anti-sun timing: the moon
    // rises in +x at sunset, transits (due south) at midnight, sets at -x
    // at sunrise.
    const float h = 2.0f * glm::pi<float>( ) * frac + glm::pi<float>( );
    // Declination swings +-15° with the phase: +15 at full (transit 60°
    // up), -15 at new (30°), 0 at the quarters (45°). Phase is
    // continuous, so the declination never pops.
    const float dec = -glm::radians( MOON_DECL_SWING_DEG ) * cosf( 2.0f * glm::pi<float>( ) * phase );
    return sky_equatorial( h, dec );
}

float sky_star_limit( const float sun_y, const float moon_illumination, const float moon_y ) {
    // Darkness ramps over civil->astronomical twilight (only the brightest
    // stars at dusk, dim ones arrive late; dim ones go first before
    // sunrise), and a bright high moon washes out the faint end — under a
    // full moon the limit drops to ~0.6, hiding the red/orange dim band.
    const float darkness = 1.0f - glm::smoothstep( -0.30f, -0.02f, sun_y );
    return glm::mix( -0.02f, 1.0f, darkness ) -
           0.40f * moon_illumination * glm::smoothstep( -0.05f, 0.15f, moon_y );
}

SkyParams sky_resolve( const long world_time, const float alpha, const DimensionId dim, const WeatherEffects &fx, const float lightning_flash ) {
    SkyParams p;
    p.style = dimension_profile( dim )->sky_style;
    p.fx = fx;

    // Same frac as light_daylight_factor (0 = sunrise, 0.25 = noon, 0.5 =
    // sunset, 0.75 = midnight), slid by alpha for sub-tick sun motion.
    const float frac = sky_day_frac( world_time, alpha );
    // The sun rides the same 45° celestial sphere on the equator
    // (dec 0, hour angle ang): rises due east, transits due south at 45°
    // at noon, sets due west. The moon shares the frame at h = ang + PI
    // (sky_moon_dir), the star grid at the same h.
    const float ang = 2.0f * glm::pi<float>( ) * frac;
    p.sun_dir = sky_equatorial( ang, 0.0f );
    // sun_height is the time-of-day height sin(ang) = sun_dir.y / cos45°:
    // 1 at noon, 0 at sunrise/sunset, -1 at midnight — NOT the geometric
    // elevation (which tops out at 45°). All day/night timing below keys
    // on it so twilight stays in sync with light_daylight_factor's
    // sin(ang) terrain light and the mob sun reactions.
    p.sun_height = sinf( ang );

    // Rotating equatorial frame the star grid is drawn in (star_q in the
    // shader projects dir onto these axes). The moon sits at the fixed
    // frame coordinate (cos dec, 0, sin dec), locked to the stars apart
    // from its declination swing; the sun sits at (1, 0, 0).
    const float h = ang + glm::pi<float>( );
    p.sky_pole = sky_pole_dir( );
    p.star_axis_x = sky_equatorial( h, 0.0f );
    p.star_axis_y = sky_equatorial( h + glm::half_pi<float>( ), 0.0f );

    // Elevation weights: DAY fades in over the morning, NIGHT owns the deep
    // negative heights, and the remainder is the twilight band (dawn on
    // the +x side, dusk on -x). elev is sun_height (time-of-day), not the
    // geometric sun_dir.y — see the sun_height comment above.
    const float elev = p.sun_height;
    const float w_day = glm::smoothstep( 0.04f, 0.32f, elev );
    const float w_night = 1.0f - glm::smoothstep( -0.55f, -0.08f, elev );
    const float w_twilight = glm::clamp( 1.0f - w_day - w_night, 0.0f, 1.0f );
    const SkyKey &tw = p.sun_dir.x >= 0.0f ? SKY_KEY_DAWN : SKY_KEY_DUSK;

    p.zenith = sky_key_mix3( SKY_KEY_NIGHT.zenith, tw.zenith, SKY_KEY_DAY.zenith, w_night, w_twilight, w_day );
    p.horizon = sky_key_mix3( SKY_KEY_NIGHT.horizon, tw.horizon, SKY_KEY_DAY.horizon, w_night, w_twilight, w_day );
    p.horizon_away = sky_key_mix3( SKY_KEY_NIGHT.horizon_away, tw.horizon_away, SKY_KEY_DAY.horizon_away, w_night, w_twilight, w_day );
    p.ground = sky_key_mix3( SKY_KEY_NIGHT.ground, tw.ground, SKY_KEY_DAY.ground, w_night, w_twilight, w_day );
    p.sun_color = sky_key_mix3( SKY_KEY_NIGHT.sun_color, tw.sun_color, SKY_KEY_DAY.sun_color, w_night, w_twilight, w_day );
    p.sun_size = SKY_KEY_NIGHT.sun_size * w_night + tw.sun_size * w_twilight + SKY_KEY_DAY.sun_size * w_day;
    p.sun_glow = SKY_KEY_NIGHT.sun_glow * w_night + tw.sun_glow * w_twilight + SKY_KEY_DAY.sun_glow * w_day;
    p.moon_phase = sky_moon_phase( world_time, alpha );
    p.moon_illumination = sky_moon_illumination( p.moon_phase );
    p.moon_dir = sky_moon_dir( world_time, alpha, p.moon_phase );

    // Stars: alpha is only the weather/day gate — cloud cover and the last
    // sliver of twilight kill the whole layer. The per-star fade lives in
    // star_limit below.
    p.star_alpha = glm::clamp( 1.0f - fx.cloud_cover * 1.2f, 0.0f, 1.0f ) *
                   ( 1.0f - glm::smoothstep( -0.02f, 0.06f, elev ) );
    // star_limit is the faintest magnitude the shader draws; star_axis_x/
    // star_axis_y/sky_pole (set above) are the celestial frame the star
    // grid turns in, sharing the moon's hour-angle motion.
    p.star_limit = sky_star_limit( elev, p.moon_illumination, p.moon_dir.y );

    p.sun_visibility = fx.sun_visibility;
    p.cloud_cover = fx.cloud_cover;
    p.desaturate = fx.sky_desaturate;
    p.brightness = fx.sky_brightness;

    // Fog target: horizon-weighted gradient average, mirroring the shader's
    // overcast veil mix (same SKY_VEIL_* constants + sky-light factor) so
    // fogged terrain converges to what the veiled dome actually shows. Then
    // the weather grade, applied on the CPU since fog_color bypasses the
    // shader's grade step. (Replaces the old hardcoded sky4 average.)
    // The dome's horizon is directional at twilight; the CPU fog_color is
    // the azimuth average (the shader's per-direction fog target lives in
    // sky_glsl.hpp's sky_fog_color).
    glm::vec3 fog_ungraded = glm::mix( glm::mix( p.horizon_away, p.horizon, 0.4f ), p.zenith, 0.25f );
    fog_ungraded = glm::mix( fog_ungraded, glm::vec3( SKY_VEIL_GREY ) * sky_light_factor( p.sun_height ), fx.cloud_cover * SKY_VEIL_MIX );
    const float lum = 0.2126f * fog_ungraded.r + 0.7152f * fog_ungraded.g + 0.0722f * fog_ungraded.b;
    p.fog_color = glm::mix( fog_ungraded, glm::vec3( lum ), fx.sky_desaturate ) * fx.sky_brightness;

    // Skylight hue (u_SkyLightTint): same palette blend as the dome,
    // normalized to Rec.709 luminance 1 — hue only, so terrain/mob
    // brightness is unchanged. Overcast pulls it neutral; non-procedural
    // styles are exactly white.
    if ( p.style == SKY_PROCEDURAL ) {
        glm::vec3 tint = sky_key_mix3( SKY_KEY_NIGHT.light, tw.light, SKY_KEY_DAY.light, w_night, w_twilight, w_day );
        const float tlum = 0.2126f * tint.r + 0.7152f * tint.g + 0.0722f * tint.b;
        tint /= tlum;
        p.sky_light_tint = glm::mix( tint, glm::vec3( 1.0f ), fx.sky_desaturate );
    } else {
        p.sky_light_tint = glm::vec3( 1.0f );
    }

    // Lightning flash: the whole dome jumps toward a cool white for the
    // strike's decay window (weather_lightning_flash). Applied last, after
    // every palette/weather blend, and only on the procedural dome.
    if ( lightning_flash > 0.0f && p.style == SKY_PROCEDURAL ) {
        const float f = glm::clamp( lightning_flash, 0.0f, 1.0f );
        const glm::vec3 flash_col( 0.85f, 0.9f, 1.0f );
        p.zenith = glm::mix( p.zenith, flash_col, f * 0.8f );
        p.horizon = glm::mix( p.horizon, flash_col, f * 0.8f );
        p.horizon_away = glm::mix( p.horizon_away, flash_col, f * 0.8f );
        p.ground = glm::mix( p.ground, flash_col, f * 0.5f );
        p.brightness = glm::mix( p.brightness, 1.6f, f );
        p.fog_color = glm::mix( p.fog_color, flash_col, f * 0.7f );
        p.sky_light_tint = glm::mix( p.sky_light_tint, glm::vec3( 1.0f ), f * 0.5f );
    }

    return p;
}

void sky_apply_uniforms( Shader &shader, const SkyParams &p ) {
    shader.set_uniform1i( "u_SkyStyle", p.style );
    shader.set_uniform3f( "u_SunDir", p.sun_dir.x, p.sun_dir.y, p.sun_dir.z );
    shader.set_uniform1f( "u_SunHeight", p.sun_height );
    shader.set_uniform3f( "u_MoonDir", p.moon_dir.x, p.moon_dir.y, p.moon_dir.z );
    shader.set_uniform3f( "u_SkyZenith", p.zenith.r, p.zenith.g, p.zenith.b );
    shader.set_uniform3f( "u_SkyHorizon", p.horizon.r, p.horizon.g, p.horizon.b );
    shader.set_uniform3f( "u_SkyHorizonAway", p.horizon_away.r, p.horizon_away.g, p.horizon_away.b );
    shader.set_uniform3f( "u_SkyGround", p.ground.r, p.ground.g, p.ground.b );
    shader.set_uniform3f( "u_SunColor", p.sun_color.r, p.sun_color.g, p.sun_color.b );
    shader.set_uniform3f( "u_SunParams", p.sun_size, p.sun_glow, p.sun_visibility );
    shader.set_uniform2f( "u_MoonParams", p.moon_phase, p.moon_illumination );
    shader.set_uniform1f( "u_StarAlpha", p.star_alpha );
    shader.set_uniform1f( "u_StarLimit", p.star_limit );
    shader.set_uniform3f( "u_StarAxisX", p.star_axis_x.x, p.star_axis_x.y, p.star_axis_x.z );
    shader.set_uniform3f( "u_StarAxisY", p.star_axis_y.x, p.star_axis_y.y, p.star_axis_y.z );
    shader.set_uniform3f( "u_SkyPole", p.sky_pole.x, p.sky_pole.y, p.sky_pole.z );
    shader.set_uniform1f( "u_CloudCover", p.cloud_cover );
    shader.set_uniform2f( "u_SkyGrade", p.desaturate, p.brightness );
}

float render_daylight( const long world_time, const float night_ambient, const WeatherEffects &fx, const float lightning_flash ) {
    const float base = glm::max( light_daylight_factor( world_time ) * fx.daylight_scale, night_ambient );
    // A flash briefly reads as near-full daylight on lit surfaces.
    return glm::min( base + glm::clamp( lightning_flash, 0.0f, 1.0f ) * 0.8f, 1.0f );
}
