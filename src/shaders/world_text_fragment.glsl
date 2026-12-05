#version 300 es
#include "common/fluid_render.hpp"

// World-space sign text: font-atlas alpha test + the same distance-fog and
// underwater tint object_fragment applies, so sign ink fades out like the
// terrain it floats on. Writes all four framebuffer attachments for the
// FBO quality tiers (ignored on the plain path).

precision highp float;

uniform sampler2D u_Texture;
uniform float u_FogNear;
uniform float u_FogFar;
uniform float u_WaterFogNear;
uniform float u_WaterFogFar;
uniform vec3 u_CameraPos;
uniform vec3 u_SkyAvgColor;
// Same as chunk_fragment: fog target for the submerged leg of the view ray.
uniform vec3 u_WaterFogColor;
uniform vec3 u_Origin;
uniform int u_OpaqueFog;
uniform int u_Underwater;
// FLUID_MEDIUM_*: which fluid the camera eye is in, independent of quality tier.
uniform int u_FluidMedium;
// Camera-fluid tint: blue for water, orange-red for lava.
uniform vec3 u_FluidTintColor;
// TINT_UNDER_WATER_OBJECT_* values from object_fragment.glsl.
uniform int u_TintUnderWater;
// Camera dimension's sea surface in absolute world y (same as
// object_fragment's u_SeaSurfaceY).
uniform float u_SeaSurfaceY;

in vec2 v_TexCoord;
in vec4 v_Tint;
in vec3 v_world_coords;

layout(location = 0) out vec4 color;
layout(location = 1) out vec4 reflection;
layout(location = 2) out vec4 fogFactor;
layout(location = 3) out vec4 skyColor;

void main() {
    float alpha = texture(u_Texture, v_TexCoord).a;
    if (alpha == 0.0) {
        discard;
    }
    vec4 finalColor = vec4(v_Tint.rgb, v_Tint.a * alpha);
    if(u_FluidMedium == FLUID_MEDIUM_LAVA && u_TintUnderWater == 2) {
        finalColor.rgb = mix(finalColor.rgb, u_FluidTintColor, 0.45f);
    }

    // Same fog math as object_fragment (non-sky, forward path): color
    // blends toward the sky average over the first half of the fog range,
    // alpha fades over the second.
    float dist = distance(v_world_coords, u_CameraPos);
    // Same medium-split fog as chunk_fragment: air range on the
    // above-surface leg of the view ray, water range on the submerged leg.
    float surfY = u_SeaSurfaceY - u_Origin.y;
    float loY = min(u_CameraPos.y, v_world_coords.y);
    float hiY = max(u_CameraPos.y, v_world_coords.y);
    float waterPath = dist * clamp((clamp(surfY, loY, hiY) - loY) / max(hiY - loY, 0.00001f), 0.0f, 1.0f);
    // Lava pools have no dimension-wide surface plane; once the eye is
    // fully submerged, treat the whole view ray as inside the fluid.
    if(u_FluidMedium == FLUID_MEDIUM_LAVA && u_TintUnderWater == 2) {
        waterPath = dist;
    }
    // Same gate as chunk_fragment: a camera below the sea plane in air
    // (dry caves, the nether) isn't looking through water.
    bool cameraUnderWater = u_TintUnderWater != 0;
    if(!cameraUnderWater && u_CameraPos.y < surfY) {
        waterPath = 0.0f;
    }
    float airPath = dist - waterPath;
    float airFogLinear = clamp((airPath - u_FogNear) / (u_FogFar - u_FogNear), 0.0, 1.0);
    // Same two-way column as chunk_fragment: a dry camera sees light that
    // crossed the water down and back, so the leg counts double.
    float waterPathEff = (!cameraUnderWater && u_CameraPos.y >= surfY) ? waterPath * 2.0f : waterPath;
    float waterFogLinear = clamp((waterPathEff - u_WaterFogNear) / (u_WaterFogFar - u_WaterFogNear), 0.0, 1.0);
    float fogLinear = 1.0 - (1.0 - airFogLinear) * (1.0 - waterFogLinear);
    float waterShare = waterFogLinear / max(fogLinear, 0.001);
    // Same surface-crossing occlusion as chunk_fragment: above-surface
    // geometry seen from inside converges to murk, easing at the zenith.
    float aboveOcc = 0.0f;
    if(cameraUnderWater && v_world_coords.y > surfY + 0.00001f) {
        float cosExit = (v_world_coords.y - u_CameraPos.y) / max(dist, 0.00001f);
        aboveOcc = mix(1.0f, 0.6f, smoothstep(0.6f, 0.9f, cosExit));
        waterShare = 1.0f;
    }
    // Same edge convergence as chunk_fragment: the murk target yields to
    // the sky over the second half of the air fog band.
    float airFade = clamp((airFogLinear - 0.3f) / 0.4f, 0.0f, 1.0f);
    waterShare *= 1.0f - airFade * airFade * (3.0f - 2.0f * airFade);
    bool belowWater = u_TintUnderWater != 0 && v_world_coords.y < (surfY - 0.00001f);
    // Same as chunk_fragment: a dry camera's water murk ramps over the
    // whole band; everything else saturates by half range.
    float colorHalf = (!cameraUnderWater && u_CameraPos.y >= surfY) ? mix(0.5f, 1.0f, waterShare) : 0.5f;
    float colorFog = clamp(fogLinear / colorHalf, 0.0, 1.0);
    colorFog = colorFog * colorFog * (3.0 - 2.0 * colorFog);
    // Same TIR occlusion as chunk_fragment — not paced by fog distance.
    colorFog = max(colorFog, aboveOcc);
    float alphaFog = clamp((fogLinear - 0.5) / 0.5, 0.0, 1.0);
    alphaFog = alphaFog * alphaFog * (3.0 - 2.0 * alphaFog);
    finalColor.rgb = mix(finalColor.rgb, mix(u_SkyAvgColor, u_WaterFogColor, waterShare), colorFog);
    if (u_OpaqueFog == 1) {
        fogFactor = vec4(colorFog, 0.0, waterShare, alphaFog);
        finalColor.a = 1.0;
    } else {
        // Above-surface text seen from inside the water keeps its alpha:
        // colorFog already converges it to murk, and the fade would open a
        // sky-colored hole (same fix as object_fragment).
        if (!belowWater && !(cameraUnderWater && v_world_coords.y > surfY + 0.00001f)) {
            finalColor.a *= (1.0 - alphaFog);
        }
        fogFactor = vec4(0.0);
    }
    reflection = vec4(0.0);
    skyColor = vec4(0.0);

    if (u_Underwater == FLUID_MEDIUM_WATER) {
        finalColor.rgb = mix(finalColor.rgb, vec3(0.04f, 0.16f, 0.55f), 0.45f);
    } else if (u_Underwater == FLUID_MEDIUM_LAVA) {
        finalColor.rgb = mix(finalColor.rgb, u_WaterFogColor, 0.65f);
    }
    color = finalColor;
}
