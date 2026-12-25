// ---------------------------------------------------------------------------
// sky_glsl.hpp — shared GLSL for the procedural sky dome (SKY_PROCEDURAL).
// Included (cpp preprocessing) by object_fragment.glsl (the sky pass) and
// chunk_fragment.glsl (the LOW-tier fog target), right after
// end_sky_glsl.hpp.
//
// sky_color(dir, clouds) builds the dome in seven steps: horizon/zenith/
// ground gradient, warm sun scattering, sun disc+glow, moon disc (8-day
// phase cycle, circle-spot surface, earthshine) + halo + 22deg ring,
// stars (hashed cube cells, per-star magnitude vs u_StarLimit, occluded
// by the moon disc), the 2D cloud plane (tiling sky_clouds noise
// projected onto a curved virtual plane, drifting on CPU-resolved wind
// offsets; u_CloudCover sets coverage), then the weather
// desaturate/brightness grade. The CPU mirror of the palette
// lives in sky.cpp's SkyKey table. The sky pass applies a static
// screen-space dither (dither_glsl.hpp) to the result before the RGBA8
// attachment quantizes it — see docs/rendering.md.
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
// keep the constants and the mix( FLOOR, 1, smoothstep(LO,HI,y) ) formula
// in sync between the files. The LO..HI ramp tracks the palette's
// twilight->night handoff (sky.cpp w_night, -0.55..-0.08): an earlier
// ramp blacked the clouds out while the dusk/dawn dome was still bright.
#define SKY_LIGHT_FLOOR 0.06f
#define SKY_LIGHT_LO -0.50f
#define SKY_LIGHT_HI 0.0f
#define SKY_VEIL_COLOR vec3( 0.42f, 0.44f, 0.47f )
#define SKY_VEIL_MIX 0.45f
// Sun/moon below-horizon cutoff on the body's elevation (u_SunDir.y /
// u_MoonDir.y), so the whole disc fades together: fully
// drawn down to HI so a just-set disc still shows over distant terrain from
// a mountain top, gone by LO so a deep-set body never appears through
// not-yet-loaded chunks seen from underground.
#define SKY_BODY_SET_LO -0.16f
#define SKY_BODY_SET_HI -0.08f

uniform int u_SkyStyle;
uniform vec3 u_SunDir;
// Time-of-day height sin(day angle): 1 noon, 0 sunrise/sunset, -1
// midnight — the timing input for twilight/sky-light ramps, distinct
// from the geometric u_SunDir.y (which tops out at sin45° on the tilted
// celestial sphere). Matches the CPU's SkyParams::sun_height.
uniform float u_SunHeight;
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
// x: phase (0 new .. 0.5 full), y: illumination (0 new .. 1 full) —
// phases the terminator and scales the halo/ring.
uniform vec2 u_MoonParams;
uniform float u_StarAlpha;
// Faintest star magnitude currently visible (CPU-resolved from sun
// elevation and moon illumination; the shader lowers it locally for moon
// glare and horizon extinction). < -0.1 hides every star.
uniform float u_StarLimit;
// Celestial frame the star grid is drawn in: star_q = dir projected onto
// these axes. u_StarAxisX/u_StarAxisY rotate with the moon's hour angle;
// u_SkyPole is the fixed celestial pole 45° above the northern horizon —
// stars wheel around it through the night and the moon's q is fixed.
uniform vec3 u_StarAxisX;
uniform vec3 u_StarAxisY;
uniform vec3 u_SkyPole;
uniform float u_CloudCover;
// Cloud-plane scroll offsets in sky_clouds tiles (sky.cpp
// sky_cloud_offsets, a pure function of the synced world clock): xy = base
// (R) layer, zw = detail (G) layer, for the calm and storm wind sets.
// u_CloudBank: calm bank (B) offset in xy, storm in zw. u_CloudWind (0..1,
// weather `wind`) crossfades the calm set into the storm set.
uniform vec4 u_CloudOffsetCalm;
uniform vec4 u_CloudOffsetStorm;
uniform vec4 u_CloudBank;
uniform float u_CloudWind;
// Thunderstorm strength (weather `thunder`, 0..1, blended through
// transitions): closes the deck completely — no blue gaps, down to the
// horizon — and darkens it past plain overcast/rain.
uniform float u_CloudStorm;
// x: desaturate toward luminance, y: brightness scale.
uniform vec2 u_SkyGrade;
// Skylight hue on terrain/mobs (luminance 1 — hue only): warm twilight,
// cool moonlight, neutral under overcast, exactly white for
// non-procedural styles. Multiplies the sky-light channel wherever
// u_Daylight does.
uniform vec3 u_SkyLightTint;

// Star field: cells of a cube-mapped direction grid (its own dominant-axis
// helper — the End sky's end_sky_cube_uv is untouched since it doesn't
// report the face). Each cell is hashed by (face, ix, iy) with a
// highp-uint mix (same idiom as chunk_fragment's alpha dither); a cell is
// a star with probability scaled by its solid angle so face corners don't
// crowd, and each star is a Gaussian in direction space sized by
// fwidth(dir), staying an antialiased 1-2px dot at any FOV or resolution.
// All hash math stays highp — see the chunk_fragment dither comment for
// the Mesa/mediump failure mode.
#define SKY_STAR_HALF 64.0f
#define SKY_STAR_P_CENTER 0.07f

// Dominant-axis map: uv in [-1,1] on the face, face index 0..5 (axis*2 +
// negative half).
vec2 sky_star_cube_uv( vec3 dir, out int face ) {
    vec3 a = abs( dir );
    if ( a.x >= a.y && a.x >= a.z ) {
        face = dir.x < 0.0f ? 1 : 0;
        return dir.zy / a.x;
    } else if ( a.y >= a.z ) {
        face = dir.y < 0.0f ? 3 : 2;
        return dir.xz / a.y;
    }
    face = dir.z < 0.0f ? 5 : 4;
    return dir.xy / a.z;
}

// Inverse of sky_star_cube_uv: face uv back to a unit direction.
vec3 sky_star_cube_dir( int face, vec2 uv ) {
    switch ( face ) {
    case 0:
        return normalize( vec3( 1.0f, uv.y, uv.x ) );
    case 1:
        return normalize( vec3( -1.0f, uv.y, uv.x ) );
    case 2:
        return normalize( vec3( uv.x, 1.0f, uv.y ) );
    case 3:
        return normalize( vec3( uv.x, -1.0f, uv.y ) );
    case 4:
        return normalize( vec3( uv.x, uv.y, 1.0f ) );
    default:
        return normalize( vec3( uv.x, uv.y, -1.0f ) );
    }
}

highp uint sky_star_hash( highp uint h ) {
    h ^= h >> 15u;
    h *= 747796405u;
    h ^= h >> 16u;
    return h;
}

// Independent stream off the cell seed (the chunk h2 re-mix).
highp uint sky_star_rehash( highp uint h ) {
    h *= 2246822519u;
    h ^= h >> 13u;
    h *= 3266489917u;
    h ^= h >> 16u;
    return h;
}

float sky_star_u2f( highp uint h ) {
    return float( h ) * ( 1.0f / 4294967296.0f );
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
    // Low sun: 1 while the sun sits near/below the horizon, 0 by
    // mid-morning. Timing (u_SunHeight), not geometric elevation.
    float low_sun = 1.0f - smoothstep( 0.0f, 0.45f, u_SunHeight );
    // On the sun side the warm band is centred on the sun's elevation, not
    // the horizon: everything between the horizon and the sun keeps the full
    // horizon colour and the zenith gradient starts above the sun. Faded out
    // by the time the DAY key owns the palette so noon stays unchanged.
    float sun_h = max( u_SunDir.y, 0.0f ) * sunward * ( 1.0f - smoothstep( 0.22f, 0.40f, u_SunHeight ) );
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
    float sky_light = mix( SKY_LIGHT_FLOOR, 1.0f, smoothstep( SKY_LIGHT_LO, SKY_LIGHT_HI, u_SunHeight ) );
    vec3 fog = sky_gradient( dir );
    fog = mix( fog, SKY_VEIL_COLOR * sky_light, u_CloudCover * SKY_VEIL_MIX );
    float lum = 0.2126f * fog.r + 0.7152f * fog.g + 0.0722f * fog.b;
    return mix( fog, vec3( lum ), u_SkyGrade.x ) * u_SkyGrade.y;
}

// Moon disc geometry: MOON_EDGE is the dot() edge threshold (same as the
// old disc); MOON_R is the disc's angular radius as sin(theta) — the scale
// of the disc-local frame the spot table is authored in (~0.0374, a ~2.1deg
// radius).
#define MOON_EDGE 0.9993f
#define MOON_R 0.03742f
#define MOON_EARTHSHINE 0.06f
// Paler, cooler grey than the sun-tinted white of the old disc.
#define MOON_COLOR vec3( 0.80f, 0.84f, 0.92f )
// (cx, cy, radius, darkness): (cx,cy) is the spot centre as projected on
// the disc, lifted onto the sphere in the albedo loop; radius and the
// ~0.03 edge softness are measured on the sphere surface, so spots
// foreshorten toward the limb (sphere units match disc units near the
// centre). Entries with radius >=
// 0.15 are soft maria — two seas: the west is 5 overlapping circles, the
// east 6 reaching the limb where the sphere projection foreshortens it,
// each reading as one irregular blob; smaller entries are craters and
// get a lighter rim ring in the albedo loop.
const vec4 MOON_SPOTS[] = vec4[](
    vec4( -0.38f, 0.38f, 0.32f, 0.30f ),  // west sea (5 circles)
    vec4( -0.62f, 0.08f, 0.15f, 0.27f ),
    vec4( -0.15f, 0.58f, 0.15f, 0.27f ),
    vec4( -0.45f, -0.12f, 0.20f, 0.26f ),
    vec4( -0.18f, 0.22f, 0.17f, 0.28f ),
    vec4( 0.28f, 0.40f, 0.22f, 0.27f ),   // east sea (6 circles, out to the limb)
    vec4( 0.52f, 0.30f, 0.15f, 0.27f ),
    vec4( 0.72f, 0.18f, 0.26f, 0.26f ),
    vec4( 0.90f, 0.00f, 0.15f, 0.26f ),
    vec4( 0.84f, -0.28f, 0.20f, 0.25f ),
    vec4( 0.66f, -0.26f, 0.15f, 0.25f ),
    vec4( 0.05f, -0.50f, 0.13f, 0.28f ),  // craters (r < 0.15 -> rim ring)
    vec4( -0.30f, -0.55f, 0.08f, 0.25f ),
    vec4( 0.45f, -0.45f, 0.07f, 0.22f ),
    vec4( -0.05f, -0.10f, 0.09f, 0.20f ),
    vec4( 0.30f, -0.15f, 0.04f, 0.18f ),
    vec4( -0.78f, 0.40f, 0.05f, 0.15f ),
    vec4( 0.10f, 0.80f, 0.06f, 0.16f ) );

// Cloud plane: CURVE keeps the horizon finite (dir.y -> 0 lands at
// |p| ~ SCALE / CURVE tiles) and SCALE sets tiles per unit of projected
// xz — overhead one texture tile spans ~(1 + CURVE) / SCALE radians.
#define SKY_CLOUD_CURVE 0.1f
#define SKY_CLOUD_SCALE 0.5f
#define SKY_CLOUD_DETAIL_SCALE 1.5f
#define SKY_CLOUD_BANK_SCALE 0.1f

// One wind set's cloud noise (~0..1): base shapes + detail (weight w.x,
// base gets the rest) + the bank field's regional coverage shift (weight
// w.y — the bank's ~10-tile period spans the whole visible sky, so it
// splits it into clearer and cloudier regions). off.xy/off.zw are the
// base/detail offsets, bank the bank offset (tiles; the texture wraps with
// REPEAT). w.z widens the detail fetch's footprint (>1 drops its finest
// octaves via the mip chain). Returns (coverage noise, raw detail) — the
// detail also mottles the shading of thick decks.
vec2 sky_cloud_noise( sampler2DArray clouds, vec2 p, vec2 dx, vec2 dy, vec4 off, vec2 bank, vec3 w ) {
    float base = textureGrad( clouds, vec3( p + off.xy, 0.0f ), dx, dy ).r;
    float detail = textureGrad( clouds, vec3( p * SKY_CLOUD_DETAIL_SCALE + off.zw, 0.0f ),
                                dx * ( SKY_CLOUD_DETAIL_SCALE * w.z ), dy * ( SKY_CLOUD_DETAIL_SCALE * w.z ) ).g;
    float bank_n = textureGrad( clouds, vec3( p * SKY_CLOUD_BANK_SCALE + bank, 0.0f ),
                                dx * SKY_CLOUD_BANK_SCALE, dy * SKY_CLOUD_BANK_SCALE ).b;
    return vec2( mix( base, detail, w.x ) + w.y * ( bank_n - 0.5f ), detail );
}

vec3 sky_color( vec3 dir, sampler2DArray clouds ) {
    dir = normalize( dir );

    // Sky-light factor: how day-lit the dome is (faint moonlit floor at
    // night). Dims the cloud layer and the overcast veil so neither glows
    // at midnight. Keep the constants in sync with sky.cpp's
    // sky_light_factor (CPU fog_color needs the same value).
    float sky_light = mix( SKY_LIGHT_FLOOR, 1.0f, smoothstep( SKY_LIGHT_LO, SKY_LIGHT_HI, u_SunHeight ) );

    vec3 col = sky_gradient( dir );
    float sun_d = dot( dir, u_SunDir );

    // 3. Sun disc with limb darkening + exponential glow, weather-faded.
    float edge = u_SunParams.x;
    float disc = smoothstep( edge, edge + 0.0006f, sun_d );
    disc *= 0.72f + 0.28f * smoothstep( edge, 1.0f, sun_d );
    float glow = pow( max( sun_d, 0.0f ), 600.0f ) * u_SunParams.y;
    float sun_set = smoothstep( SKY_BODY_SET_LO, SKY_BODY_SET_HI, u_SunDir.y );
    col += u_SunColor * ( disc * 1.6f + glow ) * u_SunParams.z * sun_set;

    // 4. Moon disc: an 8-day phase cycle (u_MoonParams.x, resolved on the
    // CPU from world_time so every client agrees) drives a terminator
    // across a sphere-shaded disc; the surface is a table of soft circles
    // (maria + rimmed craters) under that lighting, with a faint
    // earthshine lift on the dark side. Halo scales with illumination so
    // it vanishes at new moon; a 22deg halo ring is gated by cloud cover.
    float moon_d = dot( dir, u_MoonDir );
    float moon_mask = smoothstep( MOON_EDGE, MOON_EDGE + 0.0004f, moon_d );
    float moon_set = smoothstep( SKY_BODY_SET_LO, SKY_BODY_SET_HI, u_MoonDir.y );
    // Disc-local frame pole-locked to the celestial sphere: right is
    // perpendicular to the moon's hour circle (west at meridian, so the
    // east-sea maria land on the viewer's right like Mare Crisium), up is
    // toward the projected pole. The moon stays on the celestial equator
    // (45° from the pole), so the cross product never degenerates. With
    // this frame a
    // waxing phase lights the west limb (viewer's right facing south) and
    // waning the east limb. p is the view dir in disc units — |p| < 1 is
    // on the disc, n is the sphere normal.
    vec3 moon_right = normalize( cross( u_MoonDir, u_SkyPole ) );
    vec3 moon_up = cross( moon_right, u_MoonDir );
    vec2 moon_p = vec2( dot( dir, moon_right ), dot( dir, moon_up ) ) / MOON_R;
    float moon_r2 = dot( moon_p, moon_p );
    float moon_nz = sqrt( max( 1.0f - moon_r2, 0.0f ) );
    // Sphere point on the disc — shared by the spot lookup and the
    // terminator dot.
    vec3 moon_n = vec3( moon_p, moon_nz );
    // Surface albedo: large soft maria clustered upper-left like the real
    // near side — the silhouette is the union (max of coverages) while the
    // darkness is a smooth Gaussian-weighted blend, so maria of different
    // darkness overlap with no tone step — and small craters with a dark
    // floor and a thin lighter rim.
    // The spot table only affects pixels inside the moon disc, but it is
    // expensive enough to dominate the whole procedural sky on mobile.
    // Keep it out of the overwhelming majority of sky directions (and out
    // entirely while the moon is below the horizon); moon_mask exactly zero
    // multiplies the result away in any case.
    float moon_bright = 0.0f;
    if ( moon_mask > 0.0f && moon_set > 0.0f ) {
        float moon_maria_cov = 0.0f;
        float moon_maria_tone_num = 0.0f;
        float moon_maria_tone_den = 0.0f;
        float moon_craters = 0.0f;
        for ( int i = 0; i < MOON_SPOTS.length( ); i++ ) {
            vec4 s = MOON_SPOTS[ i ];
            // Lift the table centre onto the visible hemisphere and measure
            // the chord distance on the sphere, so spots foreshorten/stretch
            // toward the limb like paint on a ball.
            vec3 c = vec3( s.xy, sqrt( max( 1.0f - dot( s.xy, s.xy ), 0.0f ) ) );
            float sd = length( moon_n - c );
            if ( s.z < 0.15f ) {
                moon_craters -= s.w * ( 1.0f - smoothstep( s.z - 0.03f, s.z + 0.03f, sd ) );
                // Crater rim: a thin bright ring just outside the floor.
                moon_craters += s.w * 0.5f * smoothstep( s.z, s.z + 0.03f, sd ) * ( 1.0f - smoothstep( s.z + 0.03f, s.z + 0.09f, sd ) );
            } else {
                moon_maria_cov = max( moon_maria_cov, 1.0f - smoothstep( s.z - 0.03f, s.z + 0.03f, sd ) );
                float k = exp( -pow( sd / s.z, 2.0f ) );
                moon_maria_tone_num += s.w * k;
                moon_maria_tone_den += k;
            }
        }
        float moon_maria = moon_maria_cov * moon_maria_tone_num / max( moon_maria_tone_den, 1e-4f );
        float moon_albedo = clamp( 1.0f - moon_maria + moon_craters, 0.0f, 1.0f );
        // Terminator: theta = 2*pi*phase; L = (sin th, 0, -cos th) in the
        // (right, up, toward-viewer) frame — phase 0 lit from behind (new),
        // 0.5 lit from the front (full).
        float moon_theta = 6.2831853f * u_MoonParams.x;
        vec3 moon_L = vec3( sin( moon_theta ), 0.0f, -cos( moon_theta ) );
        float moon_lit = smoothstep( -0.06f, 0.06f, dot( moon_n, moon_L ) );
        // The flat-ish limb (0.85 + 0.15*nz) is deliberate: the real full moon
        // is nearly uniform. EARTHSHINE keeps the unlit side faintly visible.
        moon_bright = moon_albedo * ( moon_lit * ( 0.85f + 0.15f * moon_nz ) + MOON_EARTHSHINE * ( 1.0f - moon_lit ) );
    }
    float moon_halo = pow( max( moon_d, 0.0f ), 900.0f ) * 0.12f * u_MoonParams.y;
    col += MOON_COLOR * ( moon_bright * moon_mask * 0.85f + moon_halo ) * u_SunParams.z * moon_set;

    // 5. Stars: hashed cube-face cells in the celestial frame — star_q is
    // dir projected onto the rotating equatorial axes, so the grid turns
    // about u_SkyPole (45° above the northern horizon) with the moon and
    // stars wheel around the pole through the night. Per-star magnitude
    // fades against u_StarLimit (dim stars
    // die first at dusk/dawn and under the moon); the limit is lowered
    // locally by moon glare and horizon extinction. Occluded by the moon
    // disc so none shine through the dark limb.
    if ( u_StarAlpha > 0.001f && u_StarLimit > -0.1f ) {
        vec3 star_q = vec3( dot( dir, u_StarAxisX ), dot( dir, u_StarAxisY ), dot( dir, u_SkyPole ) );
        int star_face;
        vec2 star_uv = sky_star_cube_uv( star_q, star_face ) * SKY_STAR_HALF;
        vec2 cell = floor( star_uv );
        vec2 cell_c = ( cell + 0.5f ) / SKY_STAR_HALF;
        // fwidth inside the per-cell branch below is undefined (non-uniform
        // control flow) — measure the pixel footprint up here where the
        // only guard is the uniform u_StarAlpha/u_StarLimit gate.
        float px = length( fwidth( dir ) );
        highp uint h = ( uint( star_face ) * 2654435761u ) ^ ( uint( int( cell.x ) ) * 747796405u ) ^
                       ( uint( int( cell.y ) ) * 2891336453u );
        h = sky_star_hash( h );
        // Cell solid angle ~ (1+u^2+v^2)^-1.5 on a cube map: presence
        // scales by it so all sky directions share one density.
        float p_star = SKY_STAR_P_CENTER * pow( 1.0f + dot( cell_c, cell_c ), -1.5f );
        if ( sky_star_u2f( h ) < p_star ) {
            highp uint h2 = sky_star_rehash( h );
            highp uint h3 = sky_star_rehash( h2 );
            highp uint h4 = sky_star_rehash( h3 );
            highp uint h5 = sky_star_rehash( h4 );
            vec2 jitter = vec2( sky_star_u2f( h2 ), sky_star_u2f( h3 ) ) * 0.8f + 0.1f;
            vec2 star_p = ( cell + jitter ) / SKY_STAR_HALF;
            vec3 sdir = sky_star_cube_dir( star_face, star_p );
            float star_d = length( star_q - sdir );
            // 0 is brightest: pow keeps faint stars dominant (~5% m<0.3).
            float mag = pow( sky_star_u2f( h4 ), 0.4f );
            float intensity = 1.3f * exp2( -3.5f * mag );
            float sigma = mix( 0.9f, 0.55f, mag ) * px;
            float gauss = exp( -star_d * star_d / ( 2.0f * sigma * sigma ) );
            // Blue-white to warm white; ~30% of the dim band (m>0.55) go
            // orange or red — a few dim red/orange stars overall.
            vec3 star_col = mix( vec3( 0.80f, 0.88f, 1.0f ), vec3( 1.0f, 0.95f, 0.86f ), sky_star_u2f( h5 ) );
            if ( mag > 0.55f && sky_star_u2f( sky_star_rehash( h5 ) ) < 0.3f ) {
                star_col = mix( vec3( 1.0f, 0.66f, 0.42f ), vec3( 1.0f, 0.50f, 0.36f ), step( 0.5f, sky_star_u2f( h5 ) ) );
            }
            // Local limit: halo glare near the moon, horizon extinction.
            float limit = u_StarLimit - 0.5f * u_MoonParams.y * pow( max( moon_d, 0.0f ), 60.0f ) -
                          0.45f * ( 1.0f - smoothstep( 0.0f, 0.35f, dir.y ) );
            float vis = 1.0f - smoothstep( limit - 0.12f, limit, mag );
            col += star_col * intensity * gauss * vis * u_StarAlpha * smoothstep( -0.05f, 0.12f, dir.y ) * ( 1.0f - moon_mask );
        }
    }

    // 5b. 22deg moon ring: a faint Gaussian band at acos(moon_d) ~ 22deg
    // (~3deg wide), an ice-halo effect that needs thin cloud — gated to
    // peak around "cloudy" and die by overcast. Added before the cloud
    // layer so clouds draw over it; scaled by illumination and weather.
    if ( moon_set > 0.0f && u_MoonParams.y > 0.0f && u_SunParams.z > 0.0f && u_CloudCover > 0.15f && u_CloudCover < 0.85f ) {
        float ring_ang = acos( clamp( moon_d, -1.0f, 1.0f ) );
        float ring_band = exp( -pow( ( ring_ang - 0.38397f ) / 0.05236f, 2.0f ) );
        float cc = u_CloudCover;
        float ring_gate = smoothstep( 0.15f, 0.35f, cc ) * ( 1.0f - smoothstep( 0.6f, 0.85f, cc ) );
        col += MOON_COLOR * ring_band * ring_gate * 0.03f * u_MoonParams.y * u_SunParams.z * moon_set;
    }

    // 6. Clouds: the tiling sky_clouds noise projected onto a curved
    // virtual plane above the camera (dir.xz / (dir.y + CURVE)), so clouds
    // foreshorten toward the horizon and pass straight overhead with no
    // pole pinch or seam. Three layers per wind set — base shapes (R),
    // faster detail (G) at 1.5x scale, slow bank field (B) at 0.1x that
    // thickens/thins whole regions of sky — each drifting at its own CPU-resolved
    // offset so shapes morph as they move. u_CloudWind crossfades the calm
    // and storm sets' noise values (3 fetches, 6 mid-transition).
    // u_CloudCover drops the coverage threshold (clear: scattered puffs,
    // cloudy: broken, overcast/rain: solid) and darkens the base for storms.
    if ( u_SkyStyle == SKY_PROCEDURAL ) {
        vec2 cp = dir.xz / ( max( dir.y, 0.0f ) + SKY_CLOUD_CURVE ) * SKY_CLOUD_SCALE;
        // Derivatives in uniform control flow (the branch is on a uniform).
        vec2 cdx = dFdx( cp );
        vec2 cdy = dFdy( cp );
        float cover = u_CloudCover;
        // Weights: bank variation fades as cover saturates so rain/storm
        // decks stay solid instead of opening clear regions, and the fine
        // detail fades from overcast up so a thick deck reads smooth
        // instead of speckled with small holes.
        // Thick-deck factor: 0 through cloudy, 1 from overcast up.
        float deck = smoothstep( 0.45f, 0.85f, cover );
        // z: thick decks blur the detail fetch (4x footprint) so its
        // mottling reads as soft patches rather than grain.
        float storm = u_CloudStorm;
        vec3 cloud_w = vec3( mix( 0.22f, 0.06f, deck ), mix( 0.8f, 0.3f, smoothstep( 0.8f, 1.0f, cover ) ) * ( 1.0f - storm ),
                             mix( 1.0f, 4.0f, deck ) );
        // Fade out near the horizon, where the plane's far field (bounded
        // at |cp| ~ SCALE / CURVE by the curve) is mip-averaged mush, into
        // the haze. Storm decks run farther down into the horizon haze.
        // Below that ramp the cloud contribution is exactly zero, so skip
        // the three/six noise fetches — important because the LOW forward
        // path evaluates this dome full-screen before terrain covers most
        // of the lower hemisphere.
        float fade = mix( smoothstep( 0.02f, 0.12f, dir.y ), smoothstep( -0.06f, 0.02f, dir.y ), storm );
        if ( fade > 0.0f ) {
            vec2 n;
            if ( u_CloudWind <= 0.0f ) {
                n = sky_cloud_noise( clouds, cp, cdx, cdy, u_CloudOffsetCalm, u_CloudBank.xy, cloud_w );
            } else if ( u_CloudWind >= 1.0f ) {
                n = sky_cloud_noise( clouds, cp, cdx, cdy, u_CloudOffsetStorm, u_CloudBank.zw, cloud_w );
            } else {
                n = mix( sky_cloud_noise( clouds, cp, cdx, cdy, u_CloudOffsetCalm, u_CloudBank.xy, cloud_w ),
                         sky_cloud_noise( clouds, cp, cdx, cdy, u_CloudOffsetStorm, u_CloudBank.zw, cloud_w ), u_CloudWind );
            }
            // Coverage threshold falls faster near full cover (smoothstep) so
            // overcast and up are a thick, nearly solid deck.
            float thr = mix( 0.62f, 0.08f, smoothstep( 0.0f, 1.0f, cover ) );
            // Storms close every gap.
            float density = mix( smoothstep( thr, thr + mix( 0.22f, 0.34f, cover ), n.x ), 1.0f, storm );
            // Deck shading: thickness keeps building past full coverage, so the
            // big shapes still shade a solid deck (darker cores, lighter thin
            // areas), and the detail mottles it with darker/lighter patches
            // instead of punching holes. `shade` brings both in gently — a hint
            // (~0.3) by cloudy, full from overcast — so the transition is
            // gradual; clear shades by plain density.
            float shade = 0.3f * smoothstep( 0.15f, 0.45f, cover ) + 0.7f * deck;
            float thick = mix( density, smoothstep( thr, thr + 0.55f, n.x ), shade );
            float mottle = shade * ( n.y - 0.5f );
            // Sun-tinted white, greyer where thick (more so as cover rises) and
            // mottled by the detail layer; storms go slate grey.
            // Low sun: clouds pick up the directional twilight horizon colour
            // (warm toward the sun, dusky away) so dawn/dusk decks glow
            // instead of reading as pale grey against an orange sky.
            vec3 lit = mix( vec3( 1.0f ), u_SunColor, 0.35f );
            float cloud_low_sun = 1.0f - smoothstep( 0.0f, 0.45f, u_SunHeight );
            lit = mix( lit, sky_horizon_at( dir ) * 1.15f + u_SunColor * 0.1f, cloud_low_sun * 0.65f );
            vec3 cloud_col = lit * mix( 1.0f, mix( 0.86f, 0.72f, cover ), thick * thick ) * ( 1.0f - 0.25f * mottle ) *
                             mix( 1.0f, 0.75f, smoothstep( 0.8f, 1.0f, cover ) ) * mix( 1.0f, 0.6f, storm );
            // Silver lining: thin edges near the sun glow.
            cloud_col += u_SunColor * pow( max( sun_d, 0.0f ), 8.0f ) * density * ( 1.0f - density ) * 1.5f * u_SunParams.z;
            // Sky-lit: faint moonlit shapes at night instead of glowing white.
            cloud_col *= sky_light;
            col = mix( col, cloud_col, density * fade );
        }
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
