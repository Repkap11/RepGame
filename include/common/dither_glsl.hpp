// ---------------------------------------------------------------------------
// dither_glsl.hpp — static screen-space dither before 8-bit quantization.
// Included (cpp preprocessing) by object_fragment.glsl (the sky pass) and
// full_screen_quad_fragment.glsl (the composite).
//
// The sky pass writes sky_color() into RGBA8 MSAA attachments and the
// composite writes the 8-bit display, so slow gradients (dusk/clear day/
// night) quantize into wide visible bands. dither_rgb8 adds a per-pixel
// triangular noise of +/-1 LSB before quantization so the bands break up.
// The noise is static (gl_FragCoord only, no time input) so captures stay
// deterministic, and monochrome (same offset on all three channels) so it
// can't introduce chroma speckle. All hash math stays highp — see the
// sky_glsl.hpp star comment for the Mesa/mediump failure mode.
// ---------------------------------------------------------------------------
#ifndef REPGAME_DITHER_GLSL_HPP
#define REPGAME_DITHER_GLSL_HPP

// Cpp-included before the shaders' own precision statements (ES has no
// default float precision in fragment shaders) — pin it here like
// sky_glsl.hpp does.
precision highp float;

highp uint dither_hash( highp uint h ) {
    h ^= h >> 15u;
    h *= 747796405u;
    h ^= h >> 16u;
    return h;
}

highp uint dither_rehash( highp uint h ) {
    h *= 2246822519u;
    h ^= h >> 13u;
    h *= 3266489917u;
    h ^= h >> 16u;
    return h;
}

vec3 dither_rgb8( vec3 c ) {
    highp uvec2 p = uvec2( gl_FragCoord.xy );
    highp uint h = ( p.x * 2654435761u ) ^ ( p.y * 374761393u );
    h = dither_hash( h );
    highp uint h2 = dither_rehash( h );
    // Two independent uniforms in [0,1]; their difference is triangular
    // noise over +/-1 LSB of the 8-bit output.
    float a = float( h & 0xFFFFu ) * ( 1.0f / 65535.0f );
    float b = float( h2 & 0xFFFFu ) * ( 1.0f / 65535.0f );
    float n = ( a - b ) / 255.0f;
    return clamp( c + vec3( n ), 0.0f, 1.0f );
}

#endif // REPGAME_DITHER_GLSL_HPP
