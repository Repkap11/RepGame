// ---------------------------------------------------------------------------
// sky_glsl.hpp — shared GLSL for the procedural sky dome (SKY_PROCEDURAL).
// Included (cpp preprocessing) by object_fragment.glsl (the sky pass) and
// chunk_fragment.glsl (the LOW-tier fog target), right after
// end_sky_glsl.hpp whose end_sky_cube_uv the star hash reuses.
//
// sky_color(dir, clouds) builds the dome in seven steps: horizon/zenith/
// ground gradient, warm sun scattering, sun disc+glow, moon disc+halo,
// stars, the interim sky4 cloud layer (u_CloudCover lowers its threshold;
// deleted when 3D clouds land), then the weather desaturate/brightness
// grade. The CPU mirror of the palette lives in sky.cpp's SkyKey table.
//
// The SKY_* ids mirror dimension_profile.hpp's sky_style values.
// ---------------------------------------------------------------------------
#ifndef REPGAME_SKY_GLSL_HPP
#define REPGAME_SKY_GLSL_HPP

// This header is cpp-included near the top of the fragment shaders, before
// their own precision statements — float precision must be pinned here or
// ES rejects the vec types below. Redeclaring it later is legal.
precision highp float;
precision lowp sampler2DArray;

#define SKY_PROCEDURAL 0
#define SKY_END_NOISE 1
#define SKY_FOG_VOID 2

// Shared with sky.cpp (CPU fog_color mirrors the veil mix + light factor):
// keep the three constants and the mix( FLOOR, 1, smoothstep(-0.25,0.25,y) )
// formula in sync between the files.
#define SKY_LIGHT_FLOOR 0.06f
#define SKY_VEIL_COLOR vec3( 0.42f, 0.44f, 0.47f )
#define SKY_VEIL_MIX 0.45f

uniform int u_SkyStyle;
uniform vec3 u_SunDir;
uniform vec3 u_MoonDir;
uniform vec3 u_SkyZenith;
uniform vec3 u_SkyHorizon;
// Horizon colour on the anti-sun side (== u_SkyHorizon outside twilight,
// so the dome stays azimuth-uniform at noon/midnight).
uniform vec3 u_SkyHorizonAway;
uniform vec3 u_SkyGround;
uniform vec3 u_SunColor;
// x: disc edge (dot threshold), y: glow strength, z: weather visibility.
uniform vec3 u_SunParams;
uniform float u_StarAlpha;
uniform float u_CloudCover;
// x: desaturate toward luminance, y: brightness scale.
uniform vec2 u_SkyGrade;
// Skylight hue on terrain/mobs (luminance 1 — hue only): warm twilight,
// cool moonlight, neutral under overcast, exactly white for
// non-procedural styles. Multiplies the sky-light channel wherever
// u_Daylight does.
uniform vec3 u_SkyLightTint;

// Star field: hash cells of the cube-mapped direction (same mapping the End
// sky uses — its face seams don't matter for uncorrelated points). All math
// stays highp (hash precision).
float sky_star_hash( vec2 p ) {
    return fract( sin( dot( p, vec2( 127.1, 311.7 ) ) ) * 43758.5453123 );
}

// Horizon colour at a view direction's azimuth: the warm key
// concentrates within roughly ±45-70° of the sun's azimuth (the pow()
// sharpens the blend) while u_SkyHorizonAway fills the rest of the sky.
float sky_horizon_sunward( vec3 dir ) {
    vec2 d_xz = dir.xz;
    vec2 s_xz = u_SunDir.xz;
    float d_len = length( d_xz );
    float s_len = length( s_xz );
    // Degenerate azimuths (view straight up/down, or a vertical sun) take
    // the anti-sun side rather than noise.
    float toward = ( d_len > 1e-4f && s_len > 1e-4f ) ? dot( d_xz, s_xz ) / ( d_len * s_len ) : 0.0f;
    // Clamp the base: a hair past -1 on the anti-sun meridian feeds pow()
    // a negative and NaNs a column of black pixels.
    return pow( clamp( 0.5f + 0.5f * toward, 0.0f, 1.0f ), 4.0f );
}

vec3 sky_horizon_at( vec3 dir ) {
    return mix( u_SkyHorizonAway, u_SkyHorizon, sky_horizon_sunward( dir ) );
}

// Directional fog target — the CPU fog_color formula (sky.cpp, azimuth
// average) evaluated at this fragment's horizon so distant terrain fades
// into the dome colour it's actually in front of. Same veil + grade.

// Steps 1-2 of sky_color — the smooth dome without the sun disc, moon,
// stars or clouds. Shared with sky_fog_color so the fog target is the
// actual sky behind each fragment, including the dark below-horizon
// ground seen from altitude.
vec3 sky_gradient( vec3 dir ) {
    // 1. Gradient: horizon->zenith curve above, a soft haze fade to ground
    // below (a hard step here reads as a seam line at the horizon). The
    // horizon colour is directional (twilight's warmth hugs the sun's
    // azimuth) and the zenith takes over faster on the sun side so the
    // warm band stays low. When horizon == horizon_away (day/night) both
    // touches are no-ops and the old uniform dome comes back.
    float up = clamp( dir.y, -1.0f, 1.0f );
    float sunward = sky_horizon_sunward( dir );
    // Low sun: 1 while the sun sits near/below the horizon, 0 by mid-morning.
    float low_sun = 1.0f - smoothstep( 0.0f, 0.45f, u_SunDir.y );
    // On the sun side the warm band is centred on the sun's elevation, not
    // the horizon: everything between the horizon and the sun keeps the full
    // horizon colour and the zenith gradient starts above the sun. Faded out
    // by the time the DAY key owns the palette so noon stays unchanged.
    float sun_h = max( u_SunDir.y, 0.0f ) * sunward * ( 1.0f - smoothstep( 0.22f, 0.40f, u_SunDir.y ) );
    float rel_up = clamp( ( up - sun_h ) / ( 1.0f - sun_h ), 0.0f, 1.0f );
    vec3 col = mix( u_SkyZenith, mix( u_SkyHorizonAway, u_SkyHorizon, sunward ),
                    pow( 1.0f - rel_up, mix( 1.6f, 2.3f, sunward ) ) );
    // Twilight glow: a broad lobe of the warm horizon key around the sun
    // itself so the sunset colour surrounds the disc instead of only lining
    // the horizon. Gated by low_sun (u_SkyHorizon is the pale day horizon
    // otherwise) and faded out just below the horizon into the ground haze.
    float glow_d = max( dot( dir, u_SunDir ), 0.0f );
    float twilight_glow = pow( glow_d, 10.0f ) * low_sun * 0.75f;
    col = mix( col, u_SkyHorizon, clamp( twilight_glow, 0.0f, 1.0f ) * smoothstep( -0.08f, 0.0f, up ) );
    col = mix( col, u_SkyGround, smoothstep( 0.0f, 0.30f, -up ) );

    // 2. Sun scattering: a golden lobe around the sun. Narrow, and the
    // horizon boost only grows as the sun drops (low_sun) — a high
    // afternoon sun gives a tight halo instead of washing the sky out to
    // white. Blending toward the scatter colour acts as a soft shoulder:
    // channels approach but never hard-clip, so only the step-3 disc and
    // its glow reach white.
    float sun_d = dot( dir, u_SunDir );
    float scatter = pow( max( sun_d, 0.0f ), 12.0f ) * ( 0.35f + 2.4f * low_sun * exp( -abs( dir.y ) * 5.0f ) );
    vec3 scatter_col = u_SunColor * vec3( 1.0f, 0.84f, 0.62f );
    col = mix( col, scatter_col, clamp( scatter * 0.55f, 0.0f, 1.0f ) );

    return col;
}

// Fog target: the sky gradient behind the fragment with the same overcast
// veil and weather grade sky_color applies (no sun disc/stars/clouds, so
// distant terrain never gets them stamped onto it).
vec3 sky_fog_color( vec3 dir ) {
    dir = normalize( dir );
    float sky_light = mix( SKY_LIGHT_FLOOR, 1.0f, smoothstep( -0.25f, 0.25f, u_SunDir.y ) );
    vec3 fog = sky_gradient( dir );
    fog = mix( fog, SKY_VEIL_COLOR * sky_light, u_CloudCover * SKY_VEIL_MIX );
    float lum = 0.2126f * fog.r + 0.7152f * fog.g + 0.0722f * fog.b;
    return mix( fog, vec3( lum ), u_SkyGrade.x ) * u_SkyGrade.y;
}

vec3 sky_color( vec3 dir, sampler2DArray clouds ) {
    dir = normalize( dir );

    // Sky-light factor: how day-lit the dome is (faint moonlit floor at
    // night). Dims the cloud layer and the overcast veil so neither glows
    // at midnight. Keep the constants in sync with sky.cpp's
    // sky_light_factor (CPU fog_color needs the same value).
    float sky_light = mix( SKY_LIGHT_FLOOR, 1.0f, smoothstep( -0.25f, 0.25f, u_SunDir.y ) );

    vec3 col = sky_gradient( dir );
    float sun_d = dot( dir, u_SunDir );

    // 3. Sun disc with limb darkening + exponential glow, weather-faded.
    float edge = u_SunParams.x;
    float disc = smoothstep( edge, edge + 0.0006f, sun_d );
    disc *= 0.72f + 0.28f * smoothstep( edge, 1.0f, sun_d );
    float glow = pow( max( sun_d, 0.0f ), 600.0f ) * u_SunParams.y;
    col += u_SunColor * ( disc * 1.6f + glow ) * u_SunParams.z;

    // 4. Moon disc with a soft edge and a faint halo (same visibility fade).
    float moon_d = dot( dir, u_MoonDir );
    float moon_disc = smoothstep( 0.9993f, 0.9997f, moon_d );
    // Simple crater shading: darken the disc's anti-center limb a touch.
    moon_disc *= 0.80f + 0.20f * smoothstep( 0.9993f, 1.0f, moon_d );
    float moon_halo = pow( max( moon_d, 0.0f ), 900.0f ) * 0.12f;
    col += vec3( 0.86f, 0.89f, 0.98f ) * ( moon_disc * 0.85f + moon_halo ) * u_SunParams.z;

    // 5. Stars: sparse hashed cells, faded by u_StarAlpha and the horizon.
    if ( u_StarAlpha > 0.001f ) {
        vec2 star_uv = end_sky_cube_uv( dir ) * 4.0f;
        vec2 cell = floor( star_uv );
        vec2 f = fract( star_uv );
        float h = sky_star_hash( cell );
        float star = step( 0.993f, h );
        vec2 star_pos = vec2( sky_star_hash( cell + 13.7f ), sky_star_hash( cell + 71.3f ) ) * 0.6f + 0.2f;
        float star_d = length( f - star_pos );
        float twinkle = 0.75f + 0.25f * sky_star_hash( cell + 31.7f );
        col += vec3( 1.0f ) * star * smoothstep( 0.07f, 0.0f, star_d ) * twinkle * u_StarAlpha * smoothstep( -0.05f, 0.12f, dir.y );
    }

    // 6. Interim clouds: sample sky4's painted clouds (layer 0) with the
    // equirect UV the LOW fog path uses, including the seam-safe gradient
    // fix. The mask keys off "whiteness vs blue"; u_CloudCover lowers the
    // threshold so overcast fills the sky, then a grey veil thickens it.
    if ( u_SkyStyle == SKY_PROCEDURAL ) {
        vec2 skyUV = vec2( fract( atan( dir.z, dir.x ) / 6.2831853f ),
                           acos( clamp( -dir.y, -1.0f, 1.0f ) ) / 3.14159265f );
        vec2 skyUVdx = dFdx( skyUV );
        vec2 skyUVdy = dFdy( skyUV );
        skyUVdx.x -= floor( skyUVdx.x + 0.5f );
        skyUVdy.x -= floor( skyUVdy.x + 0.5f );
        // Pole pinch: every azimuth converges at the zenith, so du/dpixel
        // explodes there and textureGrad picked the coarsest mip — whose
        // average includes sky4's warm-white lower half, drawing a bright
        // dot straight overhead. Scale the u footprint by the ring radius
        // (sin(polar angle)) so it measures real arc length on the dome.
        float ring = length( dir.xz );
        skyUVdx.x *= ring;
        skyUVdy.x *= ring;
        // ...and keep v half a texel inside the zenith edge: with REPEAT
        // wrap, bilinear filtering at v=1 blends in the opposite (ground
        // haze) edge row, which left one warm pixel dead center.
        skyUV.y = min( skyUV.y, 1.0f - 0.5f / float( textureSize( clouds, 0 ).y ) );
        vec3 tex = textureGrad( clouds, vec3( skyUV, 0.0 ), skyUVdx, skyUVdy ).rgb;
        float white = 1.0f - ( tex.b - tex.r );
        float mask = smoothstep( 0.82f - u_CloudCover * 0.5f, 0.92f - u_CloudCover * 0.4f, white );
        // Clouds are sky-lit too: scale by sky_light so they read as faint
        // moonlit shapes at night instead of glowing near-white.
        vec3 cloud_col = mix( tex.rgb, u_SunColor * 0.9f + 0.35f, 0.30f ) * sky_light;
        // sky4's painted horizon haze (the last ~1.5 deg above the horizon)
        // is near-white and passes the cloud mask, which drew a white band
        // by day (black at night) — fade the layer out well above it.
        col = mix( col, cloud_col, mask * smoothstep( 0.03f, 0.10f, dir.y ) );
        // Overcast veil: sky-lit grey (the step-7 grade applies the
        // brightness scale — don't double it here). Keep SKY_VEIL_* in sync
        // with sky.cpp's fog_color veil mix.
        col = mix( col, SKY_VEIL_COLOR * sky_light, u_CloudCover * SKY_VEIL_MIX );
    }

    // 7. Weather grade: desaturate toward luminance, scale brightness.
    float lum = dot( col, vec3( 0.2126f, 0.7152f, 0.0722f ) );
    col = mix( col, vec3( lum ), u_SkyGrade.x ) * u_SkyGrade.y;
    return col;
}

#endif
