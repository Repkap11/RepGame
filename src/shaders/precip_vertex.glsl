#version 300 es

// Instanced precipitation: a PRECIP_GRID_RADIUS-cell grid of columns around
// the camera, PRECIP_DROPS_PER_COLUMN drops per column. Everything is
// animated here on u_Time; the CPU only feeds uniforms + the occlusion map
// (u_OccMap: r = top rain-blocker y as offset from map base + 128, 0 = open;
// g = snow fraction; b = dry factor). Drops below a column's blocker
// (roofs, leaves) collapse; hash < snow makes a flake instead of a streak;
// on dry (desert) columns an independent hash < dry kills rain drops
// outright — flakes are untouched, so a cold desert still snows.

uniform mat4 u_MVP;
uniform vec3 u_Origin;
uniform vec3 u_CameraPos;   // camera position, rebased by u_Origin
uniform vec3 u_MapCenter;   // (map origin cell x, map origin cell z, window base y)
uniform float u_Time;
uniform float u_Precipitation;
uniform float u_SnowOverride;   // < 0 = per-column map value
uniform float u_Daylight;
uniform vec3 u_SkyLightTint;
uniform vec2 u_FogBand;
uniform sampler2D u_OccMap;

layout( location = 0 ) in vec2 quad;

out vec2 v_uv;
out vec3 v_color;
out float v_alpha;
out float v_snow;

#define GRID_W 48
#define MAP_W 64
#define DROPS 12
#define WIN_H 48.0

float phash( vec2 p ) {
    return fract( sin( dot( p, vec2( 12.9898, 78.233 ) ) ) * 43758.5453123 );
}

void main( ) {
    int col = gl_InstanceID % GRID_W;
    int row = ( gl_InstanceID / GRID_W ) % GRID_W;
    int di = gl_InstanceID / ( GRID_W * GRID_W );
    vec2 rel = vec2( float( col ) - 24.0, float( row ) - 24.0 );
    // Map centre is the world camera cell; everything else in this shader
    // works in world space (u_Origin subtracted at the end, like chunk_vertex).
    vec2 cam_cell = floor( u_MapCenter.xy ) + 32.0;
    vec2 cell = cam_cell + rel;

    // Occlusion texel; cells outside the map read as open/unbuilt.
    vec2 mt = cell - u_MapCenter.xy;
    float blocker_top = u_MapCenter.z - 1.0;
    float snow = 0.0;
    float dry = 0.0;
    if ( mt.x >= 0.0 && mt.x < float( MAP_W ) && mt.y >= 0.0 && mt.y < float( MAP_W ) ) {
        vec4 occ = texelFetch( u_OccMap, ivec2( mt ), 0 );
        if ( occ.r > 0.004 ) {
            blocker_top = u_MapCenter.z + ( occ.r * 255.0 - 128.0 ) + 1.0;
        }
        snow = occ.g;
        dry = occ.b;
    }
    if ( u_SnowOverride >= 0.0 ) {
        snow = u_SnowOverride;
    }

    vec2 seed = cell + vec2( float( di ) * 17.31, float( di ) * 9.17 );
    float h0 = phash( seed );
    float h1 = phash( seed + 3.7 );
    float h2 = phash( seed + 7.3 );
    float h3 = phash( seed + 11.9 );
    float h4 = phash( seed + 15.7 );

    bool snowflake = h1 < snow;
    float speed = snowflake ? mix( 1.0, 2.0, h2 ) : mix( 9.0, 13.0, h2 );
    vec2 in_cell = vec2( phash( seed + 1.3 ), phash( seed + 5.1 ) );

    // Drops are fixed in world space: the phase sweeps a world-anchored
    // offset that only wraps at the window ends (mod, not the window
    // base), so a base_y change doesn't teleport every drop.
    float ft = fract( u_Time * speed / WIN_H + h0 );
    float yw = WIN_H * ( 1.0 - ft );
    float y = u_MapCenter.z + mod( yw - u_MapCenter.z, WIN_H );

    vec3 pos = vec3( cell.x + in_cell.x, y, cell.y + in_cell.y );
    if ( snowflake ) {
        pos.x += sin( u_Time * 1.7 + h0 * 6.2832 ) * 0.35;
        pos.z += cos( u_Time * 1.3 + h2 * 6.2832 ) * 0.2;
    }

    // Rain streaks are Y-facing billboards (rotate about Y only, toward the
    // camera); snowflakes fully face the camera, even from above or below.
    vec3 to_cam3 = ( u_CameraPos + u_Origin ) - pos;
    vec2 to_cam = to_cam3.xz;
    float tl = length( to_cam );
    vec2 right2 = tl > 0.001 ? vec2( to_cam.y, -to_cam.x ) / tl : vec2( 1.0, 0.0 );
    float half_w = snowflake ? 0.055 : 0.022;
    float len = snowflake ? 0.11 : 0.85;
    if ( snowflake ) {
        // Spherical billboard: right stays horizontal (from right2, which
        // also covers the camera-directly-above case), up = view dir x right.
        vec3 right3 = vec3( right2.x, 0.0, right2.y );
        float dl = length( to_cam3 );
        vec3 up3 = dl > 0.001 ? normalize( cross( to_cam3 / dl, right3 ) ) : vec3( 0.0, 1.0, 0.0 );
        pos += right3 * ( quad.x * half_w ) + up3 * ( ( quad.y - 0.5 ) * len );
    } else {
        pos.xz += right2 * quad.x * half_w;
        // Slight wind tilt for rain streaks.
        pos.x += quad.y * len * 0.10;
        pos.z += quad.y * len * 0.03;
        pos.y += quad.y * len;
    }

    // Density gates on the alive drop fraction (the CPU applies the
    // precipitation^PRECIP_DENSITY_EXP curve before upload) so the field
    // thins/thickens with the weather transition.
    bool dead = h3 > u_Precipitation || y < blocker_top || ( !snowflake && h4 < dry );

    // Fade drops near the grid edge and near the fog band.
    float edge = max( abs( rel.x ), abs( rel.y ) );
    float a = 1.0 - smoothstep( 20.0, 24.0, edge );
    a *= 1.0 - smoothstep( u_FogBand.x * 0.55, u_FogBand.y * 0.55, tl );
    a *= snowflake ? 0.9 : 0.5;
    // Right at the camera a drop fills the screen — fade the closest ring.
    a *= smoothstep( 0.6, 2.0, tl );
    // Fade near the window's vertical ends so wrapping drops don't pop.
    a *= smoothstep( 0.0, 3.0, y - u_MapCenter.z ) * ( 1.0 - smoothstep( WIN_H - 3.0, WIN_H, y - u_MapCenter.z ) );

    v_color = ( snowflake ? vec3( 1.0 ) : vec3( 0.68, 0.76, 0.9 ) ) * u_Daylight * u_SkyLightTint;
    v_alpha = a;
    v_snow = snowflake ? 1.0 : 0.0;
    v_uv = vec2( quad.x, quad.y );

    gl_Position = dead ? vec4( 0.0, 0.0, -3.0, 1.0 ) : u_MVP * vec4( pos - u_Origin, 1.0 );
}
