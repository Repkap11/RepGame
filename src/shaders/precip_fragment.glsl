#version 300 es

precision highp float;

in vec2 v_uv;
in vec3 v_color;
in float v_alpha;
in float v_snow;

layout( location = 0 ) out vec4 color;
layout( location = 1 ) out vec4 reflection;
layout( location = 2 ) out vec4 fogFactor;
layout( location = 3 ) out vec4 skyColor;

void main( ) {
    // Streaks get soft horizontal edges; flakes get a soft radial falloff.
    // Drops are alpha-blended into the color AND sky-color attachments
    // (reflection/fog stay masked): the MEDIUM+ composite mixes color
    // toward the sky layer by the fog factor, so a drop painted on both
    // layers survives at any fog level — including fog=1 open sky.
    float a;
    if ( v_snow > 0.5 ) {
        a = v_alpha * smoothstep( 1.0, 0.35, length( vec2( v_uv.x, v_uv.y * 2.0 - 1.0 ) ) );
    } else {
        a = v_alpha * smoothstep( 0.0, 0.5, 1.0 - abs( v_uv.x ) ) * smoothstep( 0.0, 0.12, v_uv.y );
    }
    if ( a <= 0.002 ) {
        discard;
    }
    color = vec4( v_color, a );
    reflection = vec4( 0.0, 0.0, 0.0, 0.0 );
    fogFactor = vec4( 0.0, 0.0, 0.0, 0.0 );
    skyColor = vec4( v_color, a );
}
