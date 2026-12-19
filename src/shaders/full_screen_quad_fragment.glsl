#ifdef REPGAME_GLES
#version 310 es
#else
#version 400
#endif
#include "common/fluid_render.hpp"
#include "common/dither_glsl.hpp"

precision highp float;
#ifdef REPGAME_GLES
precision highp sampler2DMS;
precision highp usampler2DMS;
#endif

layout(location = 0) out vec4 color;

uniform float u_ExtraAlpha;
uniform int u_Blur;
uniform int u_FogBlend;
uniform int u_DiscardZeroAlpha;
uniform sampler2DMS u_FogTexture;
uniform sampler2DMS u_SkyColorTexture;

in vec2 TexCoords;

uniform sampler2DMS u_Texture;
uniform usampler2DMS u_Stencil;
uniform int u_TextureSamples;
uniform int u_IgnoreStencil;
uniform int u_Underwater;
uniform vec3 u_WaterFogColor;

// Water composite (X_HIGH) uniforms.
uniform sampler2DMS u_ReflectionTex;
uniform sampler2DMS u_DepthTexture;
uniform int u_WaterPass;
uniform int u_Ripple;
uniform float u_Time;
uniform mat4 u_MVP;
uniform mat4 u_InvMVP;
uniform float u_OriginY;
uniform vec2 u_OriginXZ;
uniform vec3 u_CameraPos;
// Chunk-shader fog color (sky average, daylight-scaled) for the reflection's
// first fog stage.
uniform vec3 u_FogColor;

// Sea-level water surface of the camera's dimension in absolute world Y:
// WATER_HEIGHT - 1 at sea level 0 (overworld), repheim's at its band seam.
uniform float u_SeaSurfaceY;



vec4 textureMultisample(ivec2 coord) {
    vec4 colorMS = vec4(0.0);
    for(int i = 0; i < u_TextureSamples; i++) {
        colorMS += texelFetch(u_Texture, coord, i);
    }
    colorMS /= float(u_TextureSamples);
    return colorMS;
}

vec4 textureSample(ivec2 coord) {
    return texelFetch(u_Texture, coord, 0);
}

uint stecilSample(ivec2 coord) {
    return texelFetch(u_Stencil, coord, 0).r;
}

uint stencilMultisample(ivec2 coord) {
    float colorMS = 0.0;
    for(int i = 0; i < u_TextureSamples; i++) colorMS += float(texelFetch(u_Stencil, coord, i).r);
    colorMS /= float(u_TextureSamples);
    return uint(colorMS);
}

ivec2 tex_to_multisaple(vec2 texCoord) {
    ivec2 vpCoords = textureSize(u_Texture);

    ivec2 texCoordMS;
    texCoordMS.x = int(float(vpCoords.x) * texCoord.x);
    texCoordMS.y = int(float(vpCoords.y) * texCoord.y);
    return texCoordMS;
}

vec3 skyColorMultisample(ivec2 coord) {
    vec3 skyMS = vec3(0.0);
    for(int i = 0; i < u_TextureSamples; i++) {
        skyMS += texelFetch(u_SkyColorTexture, coord, i).rgb;
    }
    skyMS /= float(u_TextureSamples);
    return skyMS;
}

float fogFactorMultisample(ivec2 coord) {
    float fogMS = 0.0;
    for(int i = 0; i < u_TextureSamples; i++) {
        fogMS += texelFetch(u_FogTexture, coord, i).a;
    }
    fogMS /= float(u_TextureSamples);
    return fogMS;
}

float colorFogMultisample(ivec2 coord) {
    float fogMS = 0.0;
    for(int i = 0; i < u_TextureSamples; i++) {
        fogMS += texelFetch(u_FogTexture, coord, i).r;
    }
    fogMS /= float(u_TextureSamples);
    return fogMS;
}

// Fog attachment B = water share: how much of the fragment's fog came from
// the submerged leg of the view ray. Picks the composite's blend target —
// sky for air-fogged pixels, water murk for water-fogged ones.
float waterShareMultisample(ivec2 coord) {
    float m = 0.0;
    for(int i = 0; i < u_TextureSamples; i++) {
        m += texelFetch(u_FogTexture, coord, i).b;
    }
    m /= float(u_TextureSamples);
    return m;
}

// The chunk shader writes 1.0 into the fog attachment's G channel for lava
// fragments — the stencil can't tell lava from water.
float lavaMaskMultisample(ivec2 coord) {
    float m = 0.0;
    for(int i = 0; i < u_TextureSamples; i++) {
        m += texelFetch(u_FogTexture, coord, i).g;
    }
    m /= float(u_TextureSamples);
    return m;
}

vec4 reflectionMultisample(ivec2 coord) {
    vec4 reflMS = vec4(0.0);
    for(int i = 0; i < u_TextureSamples; i++) {
        reflMS += texelFetch(u_ReflectionTex, coord, i);
    }
    reflMS /= float(u_TextureSamples);
    return reflMS;
}

float depthMultisample(ivec2 coord) {
    float depthMS = 0.0;
    for(int i = 0; i < u_TextureSamples; i++) {
        depthMS += texelFetch(u_DepthTexture, coord, i).r;
    }
    depthMS /= float(u_TextureSamples);
    return depthMS;
}

// Animated pixel-space ripple in screen space. scale is the peak offset in
// pixels; two crossed sine frequencies keep it from looking like a slide.
vec2 rippleOffset(ivec2 coord, float scale) {
    float x = float(coord.x);
    float y = float(coord.y);
    return scale * vec2(sin(y * 0.041 + u_Time * 1.9) + sin((x + y) * 0.023 + u_Time * 1.3),
                        sin(x * 0.037 + u_Time * 1.6) + sin((x - y) * 0.029 + u_Time * 1.1));
}

// World-space ripple: the phase comes from the surface's absolute XZ so the
// wave pattern is anchored in the world and doesn't swim when the camera
// moves. scale is still the peak pixel offset.
vec2 ripplePhaseOffset(vec2 worldXZ, float scale) {
    float x = worldXZ.x;
    float y = worldXZ.y;
    return scale * vec2(sin(y * 0.75 + u_Time * 1.9) + sin((x + y) * 0.42 + u_Time * 1.3),
                        sin(x * 0.68 + u_Time * 1.6) + sin((x - y) * 0.5 + u_Time * 1.1));
}

// Screen-space reflection for fluids whose surface is NOT at sea level: the
// planar reflection texture is mirrored about the sea plane only, so elevated
// ponds/streams/lava ray-march the already-rendered scene instead. Water
// pixels (stencil != 0) are skipped so the ray sees past other fluid surfaces.
vec3 ssrReflection(vec3 waterPos, vec3 rayDir) {
    vec3 reflDir = normalize(rayDir * vec3(1.0, -1.0, 1.0));
    vec2 tsize = vec2(textureSize(u_DepthTexture));
    const int MAX_STEPS = 80;
    const float STEP = 0.45;
    // Depth is hyperbolic (near=0.1, far=CAMERA_FAR_PLANE): one march step changes rayD by
    // only ~4e-4 near geometry, so a fixed positive bias swallows every hit.
    // Allow a small under-shoot instead; the binary refine resolves the real
    // crossing point before sampling.
    const float HIT_EPS = 0.0008;
    vec3 pos = waterPos + reflDir * 0.2;
    vec2 lastUV = TexCoords;
    for(int i = 0; i < MAX_STEPS; i++) {
        pos += reflDir * STEP;
        vec4 clip = u_MVP * vec4(pos, 1.0);
        if(clip.w <= 0.0) {
            break;
        }
        vec3 nd = clip.xyz / clip.w;
        vec2 uv = nd.xy * 0.5 + 0.5;
        if(uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
            break;
        }
        lastUV = uv;
        ivec2 ic = ivec2(uv * tsize);
        if(stecilSample(ic) != 0u) {
            continue;
        }
        float sceneD = depthMultisample(ic);
        float rayD = nd.z * 0.5 + 0.5;
        if(rayD > sceneD - HIT_EPS && sceneD < 0.9999) {
            // Binary refine between the last free point and the hit point.
            vec3 lo = pos - reflDir * STEP;
            vec3 hi = pos;
            for(int j = 0; j < 4; j++) {
                vec3 mid = (lo + hi) * 0.5;
                vec4 mc = u_MVP * vec4(mid, 1.0);
                vec3 mn = mc.xyz / mc.w;
                vec2 muv = mn.xy * 0.5 + 0.5;
                ivec2 mic = ivec2(clamp(muv, vec2(0.0), vec2(1.0)) * tsize);
                float md = depthMultisample(mic);
                if(mn.z * 0.5 + 0.5 > md) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            vec4 fc = u_MVP * vec4(hi, 1.0);
            vec2 fuv = (fc.xyz / fc.w).xy * 0.5 + 0.5;
            ivec2 fic = ivec2(clamp(fuv, vec2(0.0), vec2(1.0)) * tsize);
            return textureMultisample(fic).rgb;
        }
    }
    // Miss: the reflected ray left the frame (or hit nothing within range) —
    // use the rendered sky at the exit point, a good approximation of the sky
    // in the reflected direction.
    ivec2 sc = ivec2(clamp(lastUV, vec2(0.0), vec2(1.0)) * tsize);
    return skyColorMultisample(sc);
}

// Water composite: runs only on stencil==1 (fluid) pixels over the
// already-composited scene. Adds a fresnel-weighted reflection (rippled at
// X_HIGH); output alpha blends it over the scene beneath.
void waterMain(ivec2 multiCoords) {
    // Lava is stencil-marked with the fluid pass but isn't water: no mirror,
    // no ripple. Alpha 0 blends nothing over the lava pixel.
    if(lavaMaskMultisample(multiCoords) > 0.5) {
        color = vec4(0.0);
        return;
    }

    vec2 ndc = TexCoords * 2.0 - 1.0;

    // View ray in the rebased world frame (matches v_world_coords space).
    vec4 w0 = u_InvMVP * vec4(ndc, -1.0, 1.0);
    vec4 w1 = u_InvMVP * vec4(ndc, 1.0, 1.0);
    vec3 rayDir = normalize(w1.xyz / w1.w - w0.xyz / w0.w);

    // Fresnel against the horizontal surface; abs() covers underwater views too.
    // The base/exponent are tuned up from physical values — real water's 0.02
    // Schlick F0 reads as fully transparent at this game's scale.
    float fresnel = 0.18 + 0.82 * pow(1.0 - clamp(abs(rayDir.y), 0.0, 1.0), 3.0);

    // The water pass writes depth, so the stored depth here is the fluid
    // surface itself. Unproject it to recover the surface point + its height.
    float surfDepth = depthMultisample(multiCoords);
    vec4 wp = u_InvMVP * vec4(ndc, surfDepth * 2.0 - 1.0, 1.0);
    vec3 waterPos = wp.xyz / wp.w;
    float waterY = waterPos.y + u_OriginY;

    // Ripple attenuates with surface distance so far water doesn't shimmer.
    // HIGH keeps a still mirror — u_Ripple distinguishes it from X_HIGH.
    float surfDist = length(waterPos - u_CameraPos);
    ivec2 rip = (u_Ripple != 0) ? ivec2(ripplePhaseOffset(waterPos.xz + u_OriginXZ, 7.0 / (1.0 + surfDist * 0.12))) : ivec2(0);

    vec3 reflColor;
    float reflAlpha;
    // Sea-level test: the next possible fluid surface is a full block up (tops
    // are always at integerY - 0.125), so 0.5 is the widest correct tolerance.
    // It's deliberately generous: waterY comes from unprojecting a 24-bit
    // hyperbolic depth, whose quantization error grows with distance^2 and
    // exceeds a tight epsilon within the visible range — distant sea water
    // would otherwise flip between the planar and SSR paths per pixel,
    // striping the ocean with SSR-miss sky color along constant-depth lines.
    if(abs(waterY - u_SeaSurfaceY) < 0.5) {
        // Sea-level fluid: the mirrored-world pass is exact.
        vec4 r = reflectionMultisample(multiCoords + rip);
        reflColor = r.rgb;
        reflAlpha = r.a;
    } else {
        reflColor = ssrReflection(waterPos, rayDir);
        reflAlpha = 1.0;
    }

    // Water absorbs warm wavelengths: blue-shift the reflected scene so
    // grazing reflections read as water rather than a neutral mirror.
    reflColor *= vec3(0.6f, 0.75f, 1.05f);

    // Fog the reflection through the same two stages as the water surface it
    // sits on, so the fade matches MEDIUM (no reflections). Stage 1 (chunk
    // shader): color -> sky average by colorFog over the first half of the
    // fog range, while alphaFog is still 0 — without this the overlay drew
    // unfogged reflections across that whole band. Stage 2 (composite):
    // color -> sky attachment by pow(alphaFog, 0.5).
    float fogC = colorFogMultisample(multiCoords);
    float fogF = fogFactorMultisample(multiCoords);
    reflColor = mix(reflColor, u_FogColor, fogC);
    vec3 fogTarget = (u_Underwater != 0) ? u_WaterFogColor : skyColorMultisample(multiCoords);
    reflColor = mix(reflColor, fogTarget, clamp(pow(fogF, 0.5), 0.0, 1.0));
    float weight = reflAlpha * fresnel * u_ExtraAlpha * (1.0 - fogF);

    color = vec4(reflColor, weight);
}

void main() {
    vec4 finalColor;
    ivec2 multiCoords = tex_to_multisaple(TexCoords);

    if(u_WaterPass != 0) {
        waterMain(multiCoords);
        return;
    }

    // Refraction wobble for the water-region scene draw: the whole pixel
    // (color + stencil + fog lookups) shifts coherently. The ripple phase is
    // anchored to the surface's world position and fades with distance.
    if(u_Ripple != 0) {
        float surfDepth = depthMultisample(multiCoords);
        vec4 wp = u_InvMVP * vec4(TexCoords * 2.0 - 1.0, surfDepth * 2.0 - 1.0, 1.0);
        vec3 wpos = wp.xyz / wp.w;
        float dist = length(wpos - u_CameraPos);
        // Lava doesn't wiggle — the flag lives in the fog attachment's G,
        // which is only the real fog texture when u_FogBlend is set (plain
        // draw_texture calls bind the drawn texture there as a dummy).
        if(u_FogBlend == 0 || lavaMaskMultisample(multiCoords) <= 0.5) {
            multiCoords += ivec2(ripplePhaseOffset(wpos.xz + u_OriginXZ, 2.0 / (1.0 + dist * 0.12)));
        }
    }

    if(u_Blur != 0) {
        uint stencilCenter = stecilSample(multiCoords);

        int blurSize = 1;
        float numValid = 0.0;
        for(int i = -blurSize; i < blurSize + 1; i += 1) {
            for(int j = -blurSize; j < blurSize + 1; j += 1) {
                ivec2 offset = ivec2(i, j);
                ivec2 pixelCoords = multiCoords + offset;
                uint stencil = stecilSample(pixelCoords);
                vec4 textureColor = textureSample(pixelCoords);
                bool valid = (u_IgnoreStencil != 0 || stencilCenter == stencil) && textureColor.a > 0.0;
                if(valid) {
                    // Center-dominant weights: enough to smooth edges without
                    // smearing the water/terrain texture.
                    float weight = (offset.x == 0 && offset.y == 0) ? 1.0 : 0.25 / float(offset.x * offset.x + offset.y * offset.y);
                    // float weight = 1.0f;
                    numValid += weight;
                    finalColor += weight * textureColor;
                }
            }
        }
        finalColor /= numValid;
    } else {
        finalColor = textureMultisample(multiCoords);
    }

    if(u_FogBlend != 0) {
        // Fog compositing: blend the opaque terrain/water (RGB) with the actual
        // sky using the fog factor stored in the fog texture's alpha channel.
        // The color texture's alpha is used for normal blending (opaque=1,
        // water=natural alpha) and is not the fog factor.
        // Discard pixels with alpha=0 (e.g. non-water pixels in the reflection
        // texture) so only valid content is composited.
        if(u_DiscardZeroAlpha != 0 && finalColor.a == 0.0) {
            discard;
        }
        // For the main terrain compositing, the fog factor comes from the
        // dedicated fog texture (water surface distance). For the reflection
        // compositing, the fog factor is the max of the water surface distance
        // (from the fog texture) and the reflected geometry's distance (from
        // the reflection texture's alpha). This accounts for the full light
        // path (object -> water -> eye) and hides pop-in at the render edge:
        // if either the water or the reflected chunk is far, the reflection
        // is fully fogged out.
        float waterFog = fogFactorMultisample(multiCoords);
        float reflectedFog = 1.0 - finalColor.a;
        float fogFactor = (u_DiscardZeroAlpha != 0) ? max(waterFog, reflectedFog) : waterFog;
        vec3 skyColor = skyColorMultisample(multiCoords);
        // Blend toward the actual sky color faster than the alpha fades, so
        // the terrain color matches the sky before it becomes fully
        // transparent. This hides the silhouette edge of mountains at the
        // render boundary where the horizon fog color (used in the chunk
        // shader) doesn't match the actual sky at that elevation.
        float colorBlend = clamp(pow(fogFactor, 0.5), 0.0, 1.0);
        // The blend target is the sky for air-fogged pixels and the water
        // murk (the same depth-graded color the in-shader phase blends
        // toward) for water-fogged ones, weighted by the fog attachment's
        // water share — a fully submerged view reads waterShare ~1, the old
        // u_Underwater behavior.
        vec3 fogTarget = mix(skyColor, u_WaterFogColor, waterShareMultisample(multiCoords));
        vec3 result = mix(finalColor.rgb, fogTarget, colorBlend);
        if(u_Underwater == FLUID_MEDIUM_WATER) {
            // The wash still applies so the whole view keeps the blue cast.
            result = mix(result, vec3(0.04f, 0.16f, 0.55f), 0.45f);
        } else if(u_Underwater == FLUID_MEDIUM_LAVA) {
            result = mix(result, u_WaterFogColor, 0.65f);
        }
        // Main terrain compositing (u_DiscardZeroAlpha==0) outputs alpha=1.0
        // since the FBO already has the complete rendered image. Reflection
        // compositing (u_DiscardZeroAlpha==1) is semi-transparent so the
        // water/terrain beneath shows through. The reflection's alpha also
        // decreases with the fog factor, so reflections (including the
        // reflected sky) fade out entirely as the water surface approaches
        // the fog edge — without this, the reflected sky would stay visible
        // at a constant opacity since its RGB is already the sky color and
        // blending it toward the sky color is a no-op.
        // Static screen-space dither before the 8-bit display quantizes the
        // composited gradient — see dither_glsl.hpp.
        result = dither_rgb8( result );
        float outAlpha = (u_DiscardZeroAlpha != 0) ? finalColor.a * u_ExtraAlpha * (1.0 - fogFactor) : 1.0;
        color = vec4(result, outAlpha);
        return;
    }

    if(u_DiscardZeroAlpha != 0) {
        // Reflection compositing: preserve semi-transparency for reflections
        // blended over the terrain/water beneath.
        if(finalColor.a == 0.0) {
            discard;
        }
        color = vec4(finalColor.rgb, finalColor.a * u_ExtraAlpha);
    } else {
        // Main terrain compositing (non-fog-blend path, e.g. underwater):
        // the FBO already contains the complete composited image (sky + terrain
        // with fog blended in-shader), so output opaque to avoid darkening
        // from the screen clear color where the FBO alpha is < 1.
        if(u_Underwater == FLUID_MEDIUM_WATER) {
            // Wash everything toward blue — including sky seen through the
            // surface (it's invisible from below: backface-culled) — so the
            // whole view reads as underwater. Only set when fully submerged,
            // so the above-water half of a straddled view stays clean.
            finalColor.rgb = mix(finalColor.rgb, vec3(0.04f, 0.16f, 0.55f), 0.45f);
        } else if(u_Underwater == FLUID_MEDIUM_LAVA) {
            finalColor.rgb = mix(finalColor.rgb, u_WaterFogColor, 0.65f);
        }
        color = vec4(finalColor.rgb, 1.0);
    }
}
