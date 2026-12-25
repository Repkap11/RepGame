#version 300 es
// Shares CHUNK_SIZE_*/CHUNK_SIZE_INTERNAL_* with the C++ side so the light
// volume divisor below always matches the compiled chunk geometry.
#include "common/chunk_dimensions.hpp"
#include "common/texture_ids_gen.hpp"
#include "common/texture_anim_gen.hpp"
#include "common/end_sky_glsl.hpp"
#include "common/sky_glsl.hpp"
#include "common/fluid_render.hpp"
#define eps 0.00001f
// Edge length of the per-chunk light volume in texels (interior + 1-cell halo).
// Per-axis: internal dims need not be equal (e.g. X/Z=128, Y=64).
#define LIGHT_VOLUME_DIM vec3( float( CHUNK_SIZE_INTERNAL_X ), float( CHUNK_SIZE_INTERNAL_Y ), float( CHUNK_SIZE_INTERNAL_Z ) )
// Hard cap on the mip level sampled from the light volume (see light_lod).
#define LIGHT_LOD_MAX 1.0
// Footprint-mipmapped light tuning (the light_lod expression below):
// LIGHT_LOD_BIAS shifts the LOD higher (blurs the per-block light pattern
// at closer range); LIGHT_FAR_AO adds a small deliberate blend toward the
// solid-inclusive average as distant AO (0 = air cells only). It is kept
// small on purpose: a surface-straddling texel's air fraction reflects
// where the texel landed as much as real occlusion, so a large blend
// darkens even flat unoccluded ground — and it is now 0 because that
// height-parity-dependent signal aliases into moire at distance anyway.
// LIGHT_FAR_OCC is the strength (0..1) of the band-limited occlusion term
// applied to light_far below.
#define LIGHT_LOD_BIAS 1.5
#define LIGHT_FAR_AO 0.0
#define LIGHT_FAR_OCC 0.5
// How many cells further out along the face normal the occlusion probe
// samples (see the LIGHT_FAR_OCC branch below).
#define LIGHT_OCC_OFFSET 1.0
// Flowers sample the light volume inside their own cell, so GL_LINEAR blends
// in the adjacent ground/wall cells (which hold 0 light); dividing by the
// base-level air mask (B) averages only cells that can hold light.
// Blend amount: 0 = raw blend (darkens toward solids), 1 = fully normalized.
#define FLOWER_LIGHT_AIR_NORMALIZE 0.5
// Cutout-foliage smoothing window in texel lods (0 = 1 texel/pixel,
// 3 = 8 texels/pixel): lod where the hashed alpha test starts fading
// toward solid, and lod where it is fully solid.
#define CUTOUT_FADE_START 0.3
#define CUTOUT_FADE_END 1.2
// Artificial (block-channel) light colour: a warm torch-glow tint so
// lamp/fire-lit areas read orange against neutral daylight. The same
// define lives in object_fragment.glsl — keep them in sync.
#define BLOCK_LIGHT_TINT vec3(1.0, 0.90, 0.75)
#define TINT_UNDER_WATER_OBJECT_NEVER 0
#define TINT_UNDER_WATER_OBJECT_UNDER_Y_LEVEL 1
#define TINT_UNDER_WATER_OBJECT_ALWAYS 2

precision highp float;
precision lowp sampler2DArray;
precision lowp sampler3D;

uniform float u_shouldDiscardAlpha;
uniform sampler2DArray u_Texture;
// Flood-fill lighting: per-chunk internal-volume texture (R=sky, G=block,
// both pre-scaled to 0-1), bound to a shared texture unit per chunk draw.
// GL_RG8 when light mipmaps are off, GL_RGBA8 (B = air mask) when on —
// see light_mipmaps_enabled() in light.cpp.
// u_LightBase = chunk block-origin in u_Origin-rebased coords, u_Daylight
// scales the sky channel for day/night, u_MinAmbient is a light floor so
// unlit caves are never fully black.
uniform sampler3D u_LightTex;
uniform vec3 u_LightBase;
uniform float u_Daylight;
uniform float u_MinAmbient;
uniform float u_ReflectionHeight;
uniform float u_ShowRotation;
uniform int u_TintUnderWater;
uniform int u_Underwater;
// FLUID_MEDIUM_*: which fluid the camera eye is in, independent of quality tier.
uniform int u_FluidMedium;
// Camera-fluid tint: blue for water, orange-red for lava.
uniform vec3 u_FluidTintColor;
uniform float u_ReflectionDotSign;
// REPGAME_TRANSLUCENT_AFTER_WATER=split: +1 keeps fragments at/above the
// u_SplitY plane, -1 keeps strictly below, 0 draws everything. Complementary
// so the before/after-water translucent passes cover each fragment once.
uniform float u_SplitSign;
uniform int u_DrawToReflection;
// Spawn Marks overlay (pause menu / REPGAME_SPAWN_OVERLAY): red outline
// around the top face of every block whose spawn cell fails the night
// worst-case hostile-spawn light test — see the mark block below.
uniform int u_SpawnOverlay;
// Per-atlas-layer bitset: layers whose block can never be a hostile-spawn
// floor (leaves, fluids, non-colliders; block_is_spawn_floor fails). Built
// on the CPU at shader init; a layer shared with a valid floor is left
// clear. v_blockID is the span's first layer id (pre-anim-remap).
uniform uint u_NoSpawnTex[(TEXTURE_COUNT + 31) / 32];
// REPGAME_TRANSLUCENT_BLEND=multiply: translucent pass emits an unlit colour
// filter instead of a lit colour (blended as DST_COLOR,ZERO — order-free).
uniform int u_TranslucentMultiply;
uniform float u_ExtraAlpha;
uniform vec3 u_Origin;
uniform int u_OpaqueFog;

uniform float u_FogNear;
uniform float u_FogFar;
uniform float u_WaterFogNear;
uniform float u_WaterFogFar;
uniform vec3 u_CameraPos;
uniform vec3 u_SkyAvgColor;
// Fog target for the submerged leg of each view ray (depth-graded water
// murk); u_SkyAvgColor is the target above the surface.
uniform vec3 u_WaterFogColor;
// Camera dimension's sea surface in absolute world y — the fog/murk split
// and water-side tint rebase it by u_Origin per fragment.
uniform float u_SeaSurfaceY;
// Sky texture (equirect sphere map, layer 0): lets the no-framebuffer fog
// path blend toward the actual sky color behind each fragment instead of
// fading alpha toward an unknown backdrop.
uniform sampler2DArray u_SkyTexture;
// Tiling noises behind the end portal/gateway screen-space starfield
// (end_sky_glsl.hpp) — end portal blocks sample these instead of their
// atlas tile. u_ViewportSize (same uniform the vertex stage uses for the
// face grow) turns gl_FragCoord into the screen-projected UV the effect
// keys on: the starfield is glued to the screen, so the portal surface
// reads as a window into the void rather than a textured plate.
uniform sampler2DArray u_EndNoise;
uniform sampler2DArray u_EndStars;
uniform vec2 u_ViewportSize;
// The sky dome style the object sky pass reads (u_SkyStyle is declared in
// sky_glsl.hpp): in the End the sky is cube-mapped noise (not the equirect
// panorama), so the no-framebuffer fog blend below must resample the sky
// the same way or distant terrain fades toward the wrong backdrop.

// u_Time is set for every pass (it also drives the flipbook animation
// below). u_FluidAnim is the X_HIGH procedural water/lava shading — set
// only during the dedicated water pass (which draws both WATER and LAVA,
// RenderOrder_Water).
uniform float u_Time;
uniform int u_FluidAnim;
uniform float u_WaterOpacityBoost;
uniform float u_WaterDarken;
uniform float u_WaterDistanceStart;
uniform float u_WaterDistanceEnd;
uniform float u_WaterDistanceDarken;
uniform float u_WaterDistanceOpacity;

// Capture-mode A/B debug toggles (REPGAME_CAPTURE per-view flags bitmask);
// 0 in normal play except bit 32, which the C++ side also sets when the
// mipmapped light volume is off (REPGAME_LIGHT_MIPMAPS=0).
uniform int u_DebugFlags;

in vec2 v_TexCoordBlock;
flat in vec2 v_tex_min;
flat in vec2 v_tex_max;
in float v_face_light;
in float v_planarDot;
in vec3 v_world_coords;
// The owning quad's xz bounds (min.xy, max.xy) — the spawn-mark light lookup
// clamps into them so MSAA/grow-extrapolated edge fragments still test the
// quad's own cell.
flat in vec4 v_quad_xz;
in float v_SplitDot;
flat in vec3 v_face_normal;
// World-xz flow direction of a fluid surface (0,0 when level). Top-face
// UVs arrive pre-rotated by the vertex shader so +v runs along it.
flat in vec2 v_flow_dir;
in vec3 v_light_pos;

flat in uint v_blockID;
flat in int v_block_auto_rotates;

// Flipbook-animated textures (fire, fluids, magma, ...): the atlas layers in
// [TEXTURE_ANIM_BASE, TEXTURE_COUNT) hold each animated texture's playback
// frames contiguously, and TEX_ANIM_TABLE maps every layer in the span to
// {span_first_layer, playback_len, ticks_per_frame, blend} — ticks at 20/s.
// A face arrives with the span's first layer id; remap it to the current
// frame. blend (Java's .mcmeta "interpolate") crossfades toward the next
// frame across each frame's display time so sparse strips like magma/sculk
// read as a continuous pulse; the loop wraps last->first.
// Returns {layer_a, layer_b, mix} — sample layer_b only when mix > 0.
// u_DebugFlags bit 512 freezes animation at playback frame 0.
vec3 anim_layers(uint id) {
    vec3 r = vec3(float(id), float(id), 0.0f);
    if(id >= uint(TEXTURE_ANIM_BASE) && (u_DebugFlags & 512) == 0) {
        uvec4 e = TEX_ANIM_TABLE[id - uint(TEXTURE_ANIM_BASE)];
        float dt = float(e.z) * 0.05f;
        float pos = mod(u_Time, float(e.y) * dt) / dt;
        uint f0 = uint(pos);
        r.x = float(e.x + f0);
        if(e.w != 0u) {
            r.y = float(e.x + (f0 + 1u) % e.y);
            r.z = fract(pos);
        }
    }
    return r;
}

uint anim_layer(uint id) {
    return uint(anim_layers(id).x);
}

layout(location = 0) out vec4 color;
layout(location = 1) out vec4 reflection;
layout(location = 2) out vec4 fogFactor;
layout(location = 3) out vec4 skyColor;

// layout( location = 1 ) out vec4 color;
// layout( location = 0 ) out vec4 reflection;

void main() {
    float dist = distance(v_world_coords, u_CameraPos);
    // Mip/aniso selection must use derivatives of the continuous quad UV:
    // the per-cell random rotation below makes `working` jump at every block
    // boundary inside a greedy-merged quad, and implicit derivatives across
    // that jump pick a near-1x1 mip — a grid of wrong texels that aliases
    // in the distance.
    vec2 uv_dx = dFdx(v_TexCoordBlock);
    vec2 uv_dy = dFdy(v_TexCoordBlock);
    if(v_planarDot * u_ReflectionDotSign < 0.0f && u_ReflectionHeight != 0.0f) {
        discard;
    }
    if(u_SplitSign != 0.0f && ((v_SplitDot >= 0.0f) != (u_SplitSign > 0.0f))) {
        discard;
    }
    vec2 working_fract = vec2(fract(v_TexCoordBlock.x), fract(v_TexCoordBlock.y));
    vec2 working_int = vec2(v_TexCoordBlock.x - working_fract.x, v_TexCoordBlock.y - working_fract.y);
    // working_fract = vec2( 1.0 - working_fract.x, working_fract.y );
    int mod_sum = -1;
    vec3 adjusted_face = vec3(1, 1, 1);
    // u_DebugFlags bit 4: random rotation off (gradients stay unrotated too).
    if(bool(v_block_auto_rotates) && (u_DebugFlags & 4) == 0) {
        // Hash the world cell this face fragment covers so the rotation is a
        // pure function of position — the same no matter how greedy meshing
        // merged the block into quads. Stepping half a cell against the face
        // normal lands inside the block the face belongs to. (The old scheme
        // hashed the merged quad's origin in the vertex shader and corrected
        // per-texel with 27*tile_x + tile_y, which only reproduces the world
        // hash for top/bottom faces merged along x/z — side faces merged
        // along y/z rotated differently depending on run placement.)
        vec3 cell = floor(v_world_coords + u_Origin - v_face_normal * 0.5);
        mod_sum = int(mod(27.0 * mod(cell.x, 32.0) + 3.0 * mod(cell.y, 32.0) + mod(cell.z, 32.0), 32.0));
        if(mod_sum >= 8 && mod_sum < 16) {
            int offset = 1 - (mod_sum % 2);
            mod_sum = (mod_sum + 2 * offset) % 8;
        } else if(mod_sum >= 24 && mod_sum < 32) {
            mod_sum = 7 - (mod_sum % 8);
        } else if(mod_sum >= 16 && mod_sum < 24) {
            int offset = 4 - (mod_sum % 5);
            mod_sum = (mod_sum + 2 * offset) % 8;
        }

        if(mod_sum == 0) {
            adjusted_face.r = 2.0f;
            working_fract = vec2(1.0f - working_fract.y, working_fract.x);
            uv_dx = vec2(-uv_dx.y, uv_dx.x);
            uv_dy = vec2(-uv_dy.y, uv_dy.x);
        } else if(mod_sum == 1) {
            adjusted_face.b = 2.0f;
            working_fract = vec2(1.0f - working_fract.x, 1.0f - working_fract.y);
            uv_dx = -uv_dx;
            uv_dy = -uv_dy;
        } else if(mod_sum == 2) {
            adjusted_face.g = 2.0f;
            working_fract = vec2(working_fract.y, 1.0f - working_fract.x);
            uv_dx = vec2(uv_dx.y, -uv_dx.x);
            uv_dy = vec2(uv_dy.y, -uv_dy.x);
        } else {
            working_fract = vec2(working_fract.x, working_fract.y);
        }
    }
    vec2 working = working_int + working_fract;
    // Edge-clamp inside this face's texture region (the [v_tex_min, v_tex_max]
    // span): bilinear taps at the region boundary would blend in texels from
    // the neighboring band of the atlas layer — for tiles drawn with
    // transparent borders (slab sides, chest edges) that drops alpha below
    // the discard threshold and leaks sky as a hairline between faces.
    // Interior texels are untouched; only the outermost half-texel is pinned.
    vec2 working_lo = v_tex_min + (0.5f / 16.0f);
    vec2 working_hi = max(v_tex_max - (0.5f / 16.0f), working_lo);
    working = clamp(working, working_lo, working_hi);

    // Atlas layer the face samples after flipbook animation; v_blockID
    // stays the unanimated id for comparisons/hashes below. al.y/al.z are
    // the blend-flagged second frame + mix (none for unflagged textures).
    vec3 al = anim_layers(v_blockID);
    uint layer = uint(al.x);
    vec4 texColor;
    if(u_FluidAnim == 0 && v_face_normal.y > 0.5f &&
       (v_blockID == uint(TEX_WATER_FLOW) || v_blockID == uint(TEX_LAVA_FLOW))) {
        // Static tiers get no flow-strip shading, and the rotated top UVs
        // would smear under the `working` edge clamp — show the still tile
        // at the raw (rotated) UVs so sloped tops keep their texture and
        // match the source surface's hue. (At X_HIGH the u_FluidAnim
        // branch below shades tops with the flow strip.)
        uint still_layer = v_blockID == uint(TEX_WATER_FLOW) ? uint(TEX_WATER_STILL) : uint(TEX_LAVA_STILL);
        texColor = texture(u_Texture, vec3(v_TexCoordBlock, anim_layer(still_layer)));
    } else {
        texColor = textureGrad(u_Texture, vec3(working, al.x), uv_dx, uv_dy);
        if(al.z > 0.0f) {
            texColor = mix(texColor, textureGrad(u_Texture, vec3(working, al.y), uv_dx, uv_dy), al.z);
        }
    }
    // u_DebugFlags bit 2: texture detail off — resample at a coarse mip.
    if((u_DebugFlags & 2) != 0) {
        texColor.rgb = textureLod(u_Texture, vec3(working, layer), 4.0).rgb;
        if(al.z > 0.0f) {
            texColor.rgb = mix(texColor.rgb, textureLod(u_Texture, vec3(working, al.y), 4.0).rgb, al.z);
        }
    }

    if(texColor.a == 0.0f) {
        discard;
    }
    // X_HIGH animated fluids: scrolling + sine-warped UVs. Only runs during
    // the dedicated water pass (u_FluidAnim), which contains just water/lava.
    if(u_FluidAnim == 1) {
        vec2 wpos = v_world_coords.xz;
        if(v_blockID == uint(TEX_WATER_STILL)) { // WATER top texture
            vec2 flow = vec2(u_Time * 0.045f, u_Time * 0.032f);
            vec2 warp = vec2(sin(wpos.x * 1.7f + u_Time * 1.8f), sin(wpos.y * 1.5f + u_Time * 1.4f)) * 0.18f;
            // v_TexCoordBlock, not the clamped `working`: the scroll is added
            // after the clamp, so the pinned outer half-texel can't move with
            // the texture — it holds one texel until the scroll steps it to
            // the next, a stretched rim stripe along every quad edge. The
            // fluid layers are fully opaque and tile under GL_REPEAT, so
            // out-of-range UVs wrap instead of bleeding neighbor texels.
            vec4 c1 = texture(u_Texture, vec3(v_TexCoordBlock + flow + warp, layer));
            vec4 c2 = texture(u_Texture, vec3(v_TexCoordBlock * 0.63f - flow * 1.3f - warp * 0.7f, layer));
            texColor = mix(c1, c2, 0.5f);
            if(texColor.a == 0.0f) {
                discard;
            }
            // Fresnel: transparent looking straight down, opaque at grazing
            // angles. Water only — lava must stay opaque.
            vec3 viewDir = normalize(u_CameraPos - v_world_coords);
            float fresnel = 0.18f + 0.82f * pow(1.0f - clamp(abs(viewDir.y), 0.0f, 1.0f), 3.0f);
            // Push the water texel toward a deeper blue and keep most of the
            // surface coverage even looking straight down — the terrain blend
            // underneath reads as "transparent" otherwise.
            texColor.rgb = mix(texColor.rgb, vec3(0.03f, 0.13f, 0.46f), 0.82f);
            texColor.a *= 0.9f + 0.1f * fresnel;
        } else if(v_blockID == uint(TEX_LAVA_STILL)) { // LAVA top texture
            // Slow scroll + a faint emissive pulse, but no positional warp —
            // lava shouldn't wiggle like water.
            vec2 flow = vec2(u_Time * 0.008f, u_Time * 0.011f);
            texColor = texture(u_Texture, vec3(v_TexCoordBlock + flow, layer));
            texColor.rgb *= 0.96f + 0.07f * sin(u_Time * 1.3f + (wpos.x + wpos.y) * 0.6f);
            if(texColor.a == 0.0f) {
                discard;
            }
        } else if(v_blockID == uint(TEX_WATER_FLOW) || v_blockID == uint(TEX_LAVA_FLOW)) {
            // Flow strip: sides + sloped tops. The vertex shader rotates
            // top UVs so +v runs along the surface gradient; sides always
            // run downhill (texture v increases upward on a side face).
            bool is_lava = v_blockID == uint(TEX_LAVA_FLOW);
            float speed = is_lava ? u_Time * 0.02f : u_Time * 0.12f;
            vec2 flow;
            if(v_face_normal.y > 0.5) {
                // Top winding: scroll along the flow, frozen for the
                // (paranoia-only) level-surface case.
                flow = vec2(0.0f, dot(v_flow_dir, v_flow_dir) > 0.25f ? -speed : 0.0f);
            } else if(abs(v_face_normal.y) < 0.5) {
                // Side: downward in v, whichever way the surface tilts.
                flow = vec2(0.0f, speed);
            } else {
                flow = vec2(0.0f);
            }
            vec2 warp = vec2(sin(wpos.x * 1.7f + u_Time * 1.8f), sin(wpos.y * 1.5f + u_Time * 1.4f)) * (is_lava ? 0.0f : 0.10f);
            // v_TexCoordBlock, not the clamped `working`: the rotated top
            // UVs run outside [0,1] and the edge clamp would smear the tile
            // border across the quad — the layer wraps anyway (GL_REPEAT).
            // Lava tops sample the still tile: lava_flow's pattern differs
            // enough from lava_still's that a sloped top next to a flat pool
            // reads as a different fluid. Water keeps the flow strip — the
            // deep tint below unifies it with the still tile.
            uint top_layer = (is_lava && v_face_normal.y > 0.5f) ? uint(TEX_LAVA_STILL) : v_blockID;
            texColor = texture(u_Texture, vec3(v_TexCoordBlock + flow + warp, anim_layer(top_layer)));
            if(texColor.a == 0.0f) {
                discard;
            }
            if(!is_lava) {
                // Same deep-water tint + fresnel as TEX_WATER_STILL so a
                // sloped surface reads as the same water body.
                vec3 viewDir = normalize(u_CameraPos - v_world_coords);
                float fresnel = 0.18f + 0.82f * pow(1.0f - clamp(abs(viewDir.y), 0.0f, 1.0f), 3.0f);
                texColor.rgb = mix(texColor.rgb, vec3(0.03f, 0.13f, 0.46f), 0.82f);
                texColor.a *= 0.9f + 0.1f * fresnel;
            } else {
                texColor.rgb *= 0.96f + 0.07f * sin(u_Time * 1.3f + (wpos.x + wpos.y) * 0.6f);
            }
        }
    }
    if(v_blockID == uint(TEX_WATER_STILL) || v_blockID == uint(TEX_WATER_FLOW)) {
        float water_rgb_scale = 1.0f - clamp(u_WaterDarken, 0.0f, 1.0f);
        float distance_f = 0.0f;
        if(u_TintUnderWater == TINT_UNDER_WATER_OBJECT_NEVER) {
            float distance_start = max(u_WaterDistanceStart, 0.0f);
            float distance_end = max(u_WaterDistanceEnd, distance_start + 0.001f);
            distance_f = smoothstep(distance_start, distance_end, dist);
            water_rgb_scale *= 1.0f - clamp(u_WaterDistanceDarken, 0.0f, 1.0f) * distance_f;
        }
        texColor.rgb *= water_rgb_scale;
        texColor.a = mix(texColor.a, 1.0f, clamp(u_WaterOpacityBoost, 0.0f, 1.0f));
        texColor.a = mix(texColor.a, 1.0f, clamp(u_WaterDistanceOpacity, 0.0f, 1.0f) * distance_f);
    }
    // Alpha-tested passes (opaque + flowers): hashed alpha test. Cutout
    // tiles' mips store box-averaged alpha (texture.cpp), so sampled alpha is
    // the coverage of the filtered footprint; surviving iff alpha beats a
    // per-texel hash makes rendered coverage a *linear* function of it —
    // correct at every mip level with no threshold cliff. A fixed cutoff
    // would instead snap a texel in/out as soon as the blend crosses it,
    // banding between mips. The hash is quantized to a footprint-scaled grid
    // (16/2^lod cells per tile) + block cell: at mip 0 each authored texel is
    // a coin flip, and deeper mips keep
    // flip granularity ~pixel-sized, so marginal texels fail as fine noise
    // rather than whole authored texels popping on/off as the footprint
    // slides — a fixed authored grid makes distant flips cover many pixels,
    // which is exactly the distant-canopy shimmer. A 0.1 floor keeps
    // genuinely-invisible texels from sparkling.
    // u_DebugFlags bit 128: plain 0.1 threshold, no dither — the old look.
    // highp on every hash operand is REQUIRED: without it uint defaults to
    // mediump, and on Mesa/AMD fragment shaders that means 16-bit math — the
    // constants wrap mod 2^16, the hash collapses to ~0, and the test silently
    // degenerates to the fixed 0.1 cutoff (and the h2 dither below pins at its
    // darkest factor, dimming all cutout foliage ~40%).
    if(u_shouldDiscardAlpha == 1.0f) {
        float sampled_a = texColor.a;
        float cutoff = 0.1f;
        highp uint h = 0u;
        float texel_lod = 0.0f;
        float cutout_smooth = 0.0f;
        if((u_DebugFlags & 128) == 0) {
            vec3 cellf = floor(v_world_coords + u_Origin - v_face_normal * 0.5f);
            texel_lod = log2(max(16.0f * max(length(uv_dx), length(uv_dy)), 1.0f));
            float grid = 16.0f / exp2(clamp(texel_lod, 0.0f, 5.0f));
            highp ivec2 texel_i = ivec2(floor(fract(working) * grid));
            highp uvec3 ci = uvec3(ivec3(cellf));
            highp uint bid = v_blockID;
            h = (ci.x * 747796405u) ^ (ci.y * 2891336453u) ^ (ci.z * 277803737u) ^
                (uint(texel_i.x) * 1013904223u) ^ (uint(texel_i.y) * 1664525u) ^
                (bid * 22695477u);
            h ^= h >> 15u;
            h *= 747796405u;
            h ^= h >> 16u;
            cutoff = max(float(h) * (1.0f / 4294967296.0f), 0.1f);
            // Converge to solid over the CUTOUT_FADE lod window: once a leaf
            // texel is a fraction of a pixel the holes can't be resolved, and
            // stochastic 60% coverage renders as salt-and-pepper noise.
            // Fading the cutoff to zero fills the canopy back in — the mip's
            // filtered rgb is already a smooth leaf green, so distant foliage
            // reads as a solid canopy instead of high-frequency speckle.
            cutout_smooth = clamp((texel_lod - CUTOUT_FADE_START) / max(CUTOUT_FADE_END - CUTOUT_FADE_START, 0.01f), 0.0f, 1.0f);
            cutoff *= 1.0f - cutout_smooth;
        }
        if(sampled_a < cutoff) {
            discard;
        }
        texColor.a = 1.0f;
        if((u_DebugFlags & 128) == 0 && (u_DebugFlags & 256) == 0) {
            // Re-inject the authored-scale brightness dither that linear
            // filtering can't carry: a cutout tile's texel-to-texel
            // variation is at the texture's Nyquist limit, so it dies in the
            // first bilinear blend no matter what the mips contain — that
            // loss is the visible mip boundary on leaf canopies. Modulate
            // rgb by a second hash on the same (cell, footprint-texel) key so
            // the speckle is stable, block-sized and identical at every mip
            // level. Ramp in with texel lod (authored dither still wins at
            // mip 0) and only where sampled alpha < 1 marks the tile as
            // cutout-ish, so solid tiles keep their plain filtered colour.
            highp uint h2 = h * 2246822519u;
            h2 ^= h2 >> 13u;
            h2 *= 3266489917u;
            h2 ^= h2 >> 16u;
            float inject = clamp(texel_lod, 0.0f, 1.0f) * (sampled_a < 0.999f ? 1.0f : 0.0f);
            // Log-symmetric range: a plain 0.55-1.45 multiplier is
            // perceptually dark-skewed in sRGB (halving brightness is far
            // more salient than +45%), which dropped the distant canopy's
            // mean ~20% below the authored look. Geometric mean 1.0 keeps
            // dark and bright texels balanced. Amplitude fades out over the
            // CUTOUT_FADE window alongside the alpha test: once the canopy
            // converges to solid, per-texel brightness noise reads as shimmer
            // rather than leaf detail, so it settles to the filtered mean on
            // the same schedule.
            float amp = 0.8f * (1.0f - cutout_smooth);
            texColor.rgb *= mix(1.0f, exp2(amp * (2.0f * float(h2) * (1.0f / 4294967296.0f) - 1.0f)), inject);
        }
    }
    // if ( float( mod_sum ) == u_ShowRotation ) {
    //     texColor.r *= 2.1f;
    // }
    if(u_ShowRotation != -2.0f) {
        texColor.rgb *= adjusted_face;
    }
    // End portal/gateway starfield: vanilla's rendertype_end_portal — a
    // screen-projected noise background plus 15 additive star layers (the
    // gateway adds a 16th blue one), each layer rotated/scaled/phased
    // differently and scrolling slowly upward. Fully unlit (see the
    // lightedColor override below); the atlas tile is irrelevant.
    // u_DebugFlags bit 512 freezes the scroll like the flipbook animation.
    bool end_portal_face = v_blockID == uint(TEX_END_PORTAL) || v_blockID == uint(TEX_END_GATEWAY);
    if(end_portal_face) {
        vec2 sp = gl_FragCoord.xy / u_ViewportSize;
        float game_time = ((u_DebugFlags & 512) != 0 ? 0.0f : u_Time) / 1200.0f;
        vec3 starfield = textureLod(u_EndNoise, vec3(sp, 0.0), 0.0).rgb * END_PORTAL_LAYER_COLORS[0];
        int layer_count = v_blockID == uint(TEX_END_GATEWAY) ? 16 : 15;
        for(int i = 0; i < layer_count; i++) {
            vec2 layer_uv = end_portal_layer_uv(sp, float(i + 1), game_time);
            starfield += textureLod(u_EndStars, vec3(layer_uv, 0.0), 0.0).rgb * END_PORTAL_LAYER_COLORS[i];
        }
        texColor = vec4(starfield, 1.0);
    }
    // Water-side is per-fragment now, not per-camera: only what sits in
    // the medium takes the full tint. A submerged head seeing
    // above-surface geometry still views it through the water column
    // between eye and surface — tint by that crossing length so a mob or
    // shore block just overhead reads through the medium too, while thin
    // crossings keep most of the above-water color. A dry camera's
    // submerged seabed stays untinted (the murk does that work).
    if(u_TintUnderWater != TINT_UNDER_WATER_OBJECT_NEVER) {
        float tintAmt = 0.45f;
        if(v_world_coords.y >= (u_SeaSurfaceY - u_Origin.y - eps)) {
            float surfY = u_SeaSurfaceY - u_Origin.y;
            float loY = min(u_CameraPos.y, v_world_coords.y);
            float hiY = max(u_CameraPos.y, v_world_coords.y);
            float crossFrac = (clamp(surfY, loY, hiY) - loY) / max(hiY - loY, eps);
            float crossLen = distance(v_world_coords, u_CameraPos) * crossFrac;
            tintAmt *= clamp(crossLen / u_WaterFogNear, 0.0f, 1.0f);
        }
        texColor = mix(texColor, vec4(u_FluidTintColor, 1.0f), tintAmt);
    }

    // Flood-fill light: v_light_pos is the face position +0.5*normal — the
    // center of the air cell this face points at — or the fragment's own
    // position for flowers (zero normal). +1.0 is the halo offset mapping
    // world->internal texel space (cell centers already sit at +0.5, and texel
    // centers are sampled at (i+0.5)/LIGHT_VOLUME_DIM). GL_LINEAR then
    // interpolates along the face plane for smooth gradients across merged quads.
    vec3 light_coord = (v_light_pos - u_LightBase + 1.0) / LIGHT_VOLUME_DIM;
    // Two independent channels (r=sky, g=block, both already 0-1): keeping
    // them separate matters because GL_LINEAR interpolates raw texel values —
    // a packed byte would cross-contaminate the nibbles mid-gradient.
    // Level 0 is the exact per-cell light (implicit LOD would now pick mips).
    vec3 light_l0 = textureLod(u_LightTex, light_coord, 0.0).rgb;
    vec2 light_sample = light_l0.rg;
    // A zero face normal identifies flowers: their sample sits inside their
    // own cell, so the linear blend drags in unlit solid neighbours — divide
    // by the air fraction to average only light-holding cells. In RG8 mode
    // (REPGAME_LIGHT_MIPMAPS=0) B reads 0 and this falls back to the raw sample.
    if(v_face_normal == vec3(0.0) && light_l0.b > 0.0) {
        light_sample = mix(light_l0.rg, min(light_l0.rg / light_l0.b, vec2(1.0)), FLOWER_LIGHT_AIR_NORMALIZE);
    }
    // Contact shadows for light floors (blocks_light_down: slabs, path):
    // the volume's A channel is 0 for floor cells and 255 elsewhere. A
    // vertical face (top or bottom) re-samples A snapped to the center of
    // the cell layer it points into — a slab top reads the layer above
    // itself (no self-shade), a ground top reads its own layer and blends
    // against a neighbouring slab cell's 0, restoring the soft shadow the
    // old opaque-cell light=0 produced. Wall faces (normal.y == 0) skip
    // this: darkening their sample is what the light-floor fix removed.
    // Applied to the level-0 sample so the footprint blend below fades it
    // out with distance like the old darkening did.
    if(v_face_normal.y != 0.0) {
        // A face on a mid-cell plane (a top-half slab's underside) puts
        // v_light_pos exactly ON a layer boundary — floor() then picks the
        // slab's own light-floor cell and self-shades to black. Bias the
        // snap along the normal so a boundary sample lands in the cell the
        // face points into: the underside reads the layer below the slab,
        // the same no-self-shade skip a bottom slab's top gets by landing
        // on the upper boundary.
        float shade_layer = floor(v_light_pos.y - u_LightBase.y + v_face_normal.y * 0.01f);
        vec3 shade_pos = vec3(v_light_pos.x, u_LightBase.y + shade_layer + 0.5, v_light_pos.z);
        float shade = textureLod(u_LightTex, (shade_pos - u_LightBase + 1.0) / LIGHT_VOLUME_DIM, 0.0).a;
        light_sample *= shade;
    }
    // Band-limit the light to the pixel footprint: once a block spans less
    // than ~2 pixels (distance, edge-on views) the per-block light pattern
    // (AO-like darkening toward solid cells, stepped seabeds seen through
    // water) aliases into moire. The volume is mipmapped with B = air
    // fraction (cells that can hold light, same predicate as propagation —
    // dark air counts, solid doesn't), so rg / b is the average light over
    // the *air* cells in the
    // footprint — solid cells don't drag it dark. LIGHT_FAR_AO adds a small
    // deliberate bias toward the raw (solid-inclusive) average. It is kept
    // small on purpose: the air fraction of a surface-straddling texel
    // reflects where the texel landed as much as any real occlusion, so
    // blending toward it darkens even flat unoccluded ground.
    // u_DebugFlags bit 32 disables this for A/B captures.
    // Footprint = geometric mean of the two screen axes (sqrt of footprint
    // area). The major axis alone explodes on surfaces seen edge-on even up
    // close (e.g. a cave ceiling at eye level), picking a mip that averages
    // light from outside the cave across the wall.
    // When light mipmaps are off (REPGAME_LIGHT_MIPMAPS=0), the C++ side
    // sets u_DebugFlags bit 32 so this branch never runs — an RG8 volume
    // has no mip chain, and sampling a missing level would read b=0 and
    // ramp distant light toward 1.
    // The LOD is capped at LIGHT_LOD_MAX: coarse mips break twice over
    // because the volume is per-chunk. CHUNK_SIZE (62) is not a power of
    // two, so mip level L puts each chunk on a texel grid shifted by
    // (62k + 1) mod 2^L — identical across chunks only for L <= 1 — and
    // neighbouring chunks band-limit on differently aligned grids, landing
    // hard steps on chunk boundaries. The cap also bounds how much light a
    // coarse texel can smear into a sealed volume: with an honest air mask
    // a deep cave wall still evaluates to ~0 through level 4 and only leaks
    // at level 5, so the cap stays at or below that.
    float light_footprint = sqrt(length(dFdx(v_world_coords)) * length(dFdy(v_world_coords)));
    float light_lod = min(log2(max(light_footprint, 1e-4)) + LIGHT_LOD_BIAS, LIGHT_LOD_MAX);
    if(light_lod > 0.0 && (u_DebugFlags & 32) == 0) {
        vec3 light_mip = textureLod(u_LightTex, light_coord, light_lod).rgb;
        vec2 light_air = light_mip.rg / max(light_mip.b, 1.0 / 255.0);
        vec2 light_far = min(mix(light_air, light_mip.rg, LIGHT_FAR_AO), vec2(1.0));
        // Band-limited occlusion: the level-1 air fraction sampled
        // LIGHT_OCC_OFFSET cells further out along the face normal (1.5 cells
        // from the face in total). Out there, flat open ground reads b
        // ~0.875..1.0 depending on height parity, so the remap's upper edge
        // sits at 0.875 to keep flat terraces from banding; concave spots
        // (valleys, wall bases, gaps between terraces) read lower.
        // The probe is a fixed mip-1 read, so its signal has a ~2-block
        // period; once a block covers less than ~1-2 px that signal aliases
        // (shimmer), so the term fades out between 2 px/block and 1 px/block
        // (log2(footprint) -1 -> 0).
        float occ_strength = LIGHT_FAR_OCC * (1.0 - smoothstep(-1.0, 0.0, log2(max(light_footprint, 1e-4))));
        if(occ_strength > 0.0) {
            vec3 occ_pos = v_light_pos + v_face_normal * LIGHT_OCC_OFFSET;
            vec3 occ_uv = (occ_pos - u_LightBase + 1.0) / LIGHT_VOLUME_DIM;
            // Faces in the outermost ~1.5 cells of a chunk send the probe
            // past the halo; the edge mip texel then folds the face's own
            // solid row into the read (~0.5 on flat surfaces that straddle
            // a chunk boundary — pond beds at a y seam, ridge crests), so
            // out-of-volume probes report "open" rather than borrowing the
            // clamped texel's phantom occlusion.
            float occ_b = 1.0;
            if(all(greaterThan(occ_uv, vec3(0.0))) && all(lessThan(occ_uv, vec3(1.0)))) {
                occ_b = textureLod(u_LightTex, occ_uv, 1.0).b;
            }
            light_far *= mix(1.0, smoothstep(0.4, 0.875, occ_b), occ_strength);
        }
        light_sample = mix(light_sample, light_far, clamp(light_lod, 0.0, 1.0));
    }
    // u_MinAmbient lifts the result linearly (0 -> m, 1 -> 1): cells with no
    // skylight and no block light (deep caves) still get a faint ambient
    // instead of pure black, without flattening light falloff the way a
    // max() floor would. The block channel is tinted warm
    // (BLOCK_LIGHT_TINT) while skylight takes u_SkyLightTint — the time-of-
    // day hue from the palette (luminance 1, hue only); the per-channel
    // max() keeps the brighter source per colour band, so torchlight
    // bleeding into a daylit edge leaves a warm fringe.
    vec3 scene_light = mix(vec3(u_MinAmbient), vec3(1.0), max(vec3(light_sample.r * u_Daylight * u_SkyLightTint), BLOCK_LIGHT_TINT * light_sample.g));
    // u_DebugFlags bit 1: lighting off.
    if((u_DebugFlags & 1) != 0) {
        scene_light = vec3(1.0);
    }
    // u_DebugFlags bit 16: per-face shading off.
    float face_light_used = (u_DebugFlags & 16) != 0 ? 1.0 : v_face_light;
    vec4 lightedColor = texColor * vec4(face_light_used * scene_light, u_ExtraAlpha);
    if(end_portal_face) {
        // The starfield is unlit in vanilla — applying scene light would
        // dim it with the day/night cycle and the face orientation.
        lightedColor = vec4(texColor.rgb, u_ExtraAlpha);
    }

    vec4 finalColor = lightedColor;
    vec4 finalReflection = lightedColor;
    if(u_DrawToReflection == 1) {
        finalColor.a = 0.0f;
    } else {
        finalReflection.a = 0.0f;
    }

    // Spawn Marks overlay: red ~1.5px outline around the top face of each
    // block whose spawn cell could take a hostile mob at night. The gate is
    // the night worst case of mobs.hpp hostile_spawn_light_ok (Java 1.18+):
    // sky*daylight goes to 0 at midnight, and the per-attempt roll can be 0,
    // so only a BLOCK level of exactly 0 keeps spawns out. Light bytes are
    // 17/level, so the test is raw < 17 — evaluated at 16.5 to dodge float
    // equality. The sky channel is ignored on purpose: marks must not vanish
    // during the day.
    // v_light_pos is the face position + 0.5*normal, i.e. the air cell a mob
    // would spawn in; snapping to the cell centre and sampling lod 0 keeps
    // the mark per-block instead of GL_LINEAR-blended across the boundary.
    // Top faces of blocks that can never be spawn floors (leaves, fluids,
    // non-colliders) are skipped via the u_NoSpawnTex layer bitset.
    // Mixed in BEFORE the distance-fog blend below so marks fog out like
    // the terrain they sit on (and their own 48->64 fade caps the range).
    if(u_SpawnOverlay != 0 && u_DrawToReflection == 0 && u_ReflectionHeight == 0.0f &&
       v_face_normal.y > 0.5f &&
       (u_NoSpawnTex[v_blockID >> 5u] & (1u << (v_blockID & 31u))) == 0u) {
        // Clamp the cell into this quad's own xz extent: MSAA edge pixels and
        // the opaque-pass face grow evaluate v_light_pos off the quad, and
        // without the clamp an edge fragment at a trunk/step samples the
        // neighbouring (solid, dark) cell and marks a lit face.
        highp vec3 mark_cell = floor(v_light_pos) + 0.5;
        mark_cell.xz = clamp(floor(v_light_pos.xz),
                             floor(v_quad_xz.xy + 1e-3),
                             ceil(v_quad_xz.zw - 1e-3) - 1.0) + 0.5;
        float mark_block = textureLod(u_LightTex, (mark_cell - u_LightBase + 1.0) / LIGHT_VOLUME_DIM, 0.0).g;
        if(mark_block < 16.5 / 255.0) {
            vec2 cellf = fract(v_world_coords.xz + u_Origin.xz);
            vec2 edge = min(cellf, 1.0 - cellf) / fwidth(v_world_coords.xz);
            float mark = clamp(1.5 - min(edge.x, edge.y), 0.0, 1.0);
            mark *= 1.0 - smoothstep(48.0, 64.0, dist);
            finalColor.rgb = mix(finalColor.rgb, vec3(1.0, 0.08, 0.05), mark);
        }
    }

    // Distance fog: blend terrain color toward fog color AND reduce alpha.
    // The color blend reaches full fog color before the alpha fade starts,
    // so terrain is fully fog-colored before it blends with the sky.
    // The fog color is sampled from the sky texture at the horizon in the
    // view direction, so it matches the actual sky color behind the terrain.
    // Fog follows the medium each part of the view ray travels through, not
    // the camera alone: split the camera->fragment segment at the sea-level
    // plane, run the air range on the above-surface leg and the water range
    // on the submerged leg. The seabed murks over when seen from above, and
    // far above-surface terrain stays visible from underwater.
    float surfY = u_SeaSurfaceY - u_Origin.y;
    float loY = min(u_CameraPos.y, v_world_coords.y);
    float hiY = max(u_CameraPos.y, v_world_coords.y);
    float waterPath = dist * clamp((clamp(surfY, loY, hiY) - loY) / max(hiY - loY, eps), 0.0f, 1.0f);
    // Lava pools have no dimension-wide surface plane; once the eye is
    // fully submerged, treat the whole view ray as inside the fluid.
    if(u_FluidMedium == FLUID_MEDIUM_LAVA && u_TintUnderWater == TINT_UNDER_WATER_OBJECT_ALWAYS) {
        waterPath = dist;
    }
    // A camera below the plane in air (dry caves below sea level, the
    // nether's below-plane bands) isn't looking through water — the split
    // only applies looking down from above or from inside actual water.
    bool cameraUnderWater = u_TintUnderWater != TINT_UNDER_WATER_OBJECT_NEVER;
    if(!cameraUnderWater && u_CameraPos.y < surfY) {
        waterPath = 0.0f;
    }
    float airPath = dist - waterPath;
    float airFogLinear = clamp((airPath - u_FogNear) / (u_FogFar - u_FogNear), 0.0f, 1.0f);
    // Light from a submerged fragment crosses the water column twice for a
    // dry camera — down from the surface, back up to the eye — so the
    // submerged leg counts double. In water the one-way path is what the
    // fog range was tuned for.
    float waterPathEff = (!cameraUnderWater && u_CameraPos.y >= surfY) ? waterPath * 2.0f : waterPath;
    float waterFogLinear = clamp((waterPathEff - u_WaterFogNear) / (u_WaterFogFar - u_WaterFogNear), 0.0f, 1.0f);
    // Independent absorption per medium; the water share picks the blend
    // target (sky average vs murk) here and rides to the composite in the
    // fog attachment's B channel.
    float fogLinear = 1.0f - (1.0f - airFogLinear) * (1.0f - waterFogLinear);
    float waterShare = waterFogLinear / max(fogLinear, 0.001f);
    // A sea-level water face under a dry camera is where the ray enters the
    // medium: everything beyond it is submerged, so the pixel's fog target
    // is the murk — the same value the seabed behind reports. The face's
    // own geometric share is ~0 because it sits on the plane.
    if((v_blockID == uint(TEX_WATER_STILL) || v_blockID == uint(TEX_WATER_FLOW)) &&
       !cameraUnderWater && u_CameraPos.y >= surfY && v_world_coords.y <= surfY + eps) {
        waterShare = 1.0f;
    }
    // Above-surface geometry seen from inside the water is filtered by
    // the surface crossing, not by open air: it all converges toward the
    // murk, with the blend easing only toward the zenith — the Snell
    // window reads as a lighter patch, not a clear view out. Grazing rays
    // would mirror entirely anyway (TIR at ~48 deg from vertical).
    float aboveOcc = 0.0f;
    if(cameraUnderWater && v_world_coords.y > surfY + eps) {
        float cosExit = (v_world_coords.y - u_CameraPos.y) / max(dist, eps);
        aboveOcc = mix(1.0f, 0.6f, smoothstep(0.6f, 0.9f, cosExit));
        waterShare = 1.0f;
    }
    // The render edge has to converge to the sky like the terrain around
    // it, or the chunk border shows as a navy band: yield the murk target
    // across the middle of the AIR fog band so distant water dissolves on
    // roughly the same schedule the terrain fades on. In-water
    // airFogLinear is 0, so underwater keeps its murk all the way out.
    float airFade = clamp((airFogLinear - 0.3f) / 0.4f, 0.0f, 1.0f);
    waterShare *= 1.0f - airFade * airFade * (3.0f - 2.0f * airFade);
    // Per-fragment "below the surface" still gates the water tint and the
    // alpha-fade skip, so a straddled view — and now a fully submerged one
    // looking up — keeps its waterline split.
    bool belowWater = u_TintUnderWater != TINT_UNDER_WATER_OBJECT_NEVER &&
                      v_world_coords.y < (surfY - eps);
    // Color blend: reaches 100% fog color by 50% of the fog range — its
    // second half is spent on the alpha fade. For a dry camera looking in,
    // the water murk has no alpha fade below the surface, so its ramp
    // spans the whole band and builds gradually instead of snapping to
    // full at half range. In-water viewing keeps the tuned half-range pace.
    float colorHalf = (!cameraUnderWater && u_CameraPos.y >= surfY) ? mix(0.5f, 1.0f, waterShare) : 0.5f;
    float colorFog = clamp(fogLinear / colorHalf, 0.0f, 1.0f);
    colorFog = colorFog * colorFog * (3.0f - 2.0f * colorFog);
    // The surface crossing occludes, it doesn't absorb — the blend isn't
    // paced by the fog distance.
    colorFog = max(colorFog, aboveOcc);
    // Alpha fade: starts at 50% of the fog range, reaches full at the edge.
    float alphaFog = clamp((fogLinear - 0.5f) / 0.5f, 0.0f, 1.0f);
    alphaFog = alphaFog * alphaFog * (3.0f - 2.0f * alphaFog);
    // u_DebugFlags bit 8: fog off.
    if((u_DebugFlags & 8) != 0) {
        colorFog = 0.0;
        alphaFog = 0.0;
        waterShare = 0.0;
    }

    // Blend target: sky colour for the air leg of the ray, water murk for
    // the submerged leg, weighted by which medium supplies the fog.
    // Procedural sky: the target is directional (twilight warms toward the
    // sun's azimuth only) — sky_fog_color mirrors the dome per fragment.
    vec3 skyFogTarget = u_SkyAvgColor;
    if (u_SkyStyle == SKY_PROCEDURAL) {
        skyFogTarget = sky_fog_color(normalize(v_world_coords - u_CameraPos));
    }
    vec3 dynamicFogColor = mix(skyFogTarget, u_WaterFogColor, waterShare);

    // Multiply-filter mode: how much of the filter's coverage survives the
    // distance-fog alpha fade below, so far-away glass stops tinting.
    float coverage_fade = 1.0f;
    if(u_DrawToReflection == 0) {
        // Color blend: terrain → dynamicFogColor (average sky color) over
        // the first half of the fog range. Alpha fade over the second half.
        // In framebuffer mode, the fullscreen shader then blends the fog-colored
        // terrain toward the actual sky color (from the sky color attachment)
        // using alphaFog, so distant terrain seamlessly merges with the skybox.
        finalColor.rgb = mix(finalColor.rgb, dynamicFogColor, colorFog);
        if(u_OpaqueFog == 1) {
            coverage_fade = 1.0f - alphaFog;
            // Store alphaFog in the fog texture for the post-process sky
            // blend (above water this is the sky; underwater it's the
            // water-range fog so the composite fades toward the sky
            // attachment's "seen through water" content).
            // R carries colorFog so the water reflection overlay can apply
            // the same first-stage (sky average) blend as the surface. G
            // flags lava: the stencil marks every fluid pixel, but lava
            // gets no reflection overlay in the water composite. B is the
            // water share so the composite picks sky vs murk per pixel.
            fogFactor = vec4(colorFog,
                             (v_blockID == uint(TEX_LAVA_STILL) || v_blockID == uint(TEX_LAVA_FLOW)) ? 1.0f : 0.0f,
                             waterShare, alphaFog);
            // Underwater fragments skip the alpha fade: it was designed to
            // dissolve terrain into the sky, but underwater the murk comes
            // from the color blend and reduced alpha reveals untinted sky /
            // breaks alpha>0 validity checks (visible block edges). Below-water
            // translucent fragments (the water surface) keep a fraction of
            // their texture alpha so the sky and terrain above the surface
            // stay clearly visible through it.
            if(u_shouldDiscardAlpha == 1.0f) {
                finalColor.a = 1.0f;
            } else if(belowWater) {
                finalColor.a *= 0.5f;
            } else {
                finalColor.a *= (1.0f - alphaFog);
            }
        } else {
            // No framebuffer: the sky is a camera-centred dome (procedural
            // sky_color, or the equirect-textured nether panorama — inverse
            // of sky_box.cpp's mapping: y = -cos(phi), x/z =
            // cos/sin(theta) * sin(phi)), so the exact sky color behind this
            // fragment is computable here. Blend toward
            // it opaquely — alpha stays 1 so overlapping geometry (tree
            // canopies) can't accumulate transparency and darken, and there
            // is no sky-mismatch silhouette at the fog edge.
            if(!belowWater) {
                // Same effective rate as the framebuffer path: there the
                // alpha fade blends alphaFog over the sky attachment, then
                // the composite blends toward it again by sqrt(alphaFog).
                float skyFade = 1.0f - (1.0f - alphaFog) * (1.0f - sqrt(alphaFog));
                coverage_fade = 1.0f - skyFade;
                if(skyFade > 0.0f) {
                    vec3 dir = normalize(v_world_coords - u_CameraPos);
                    vec2 skyUV = vec2(fract(atan(dir.z, dir.x) / 6.2831853f),
                                      acos(clamp(-dir.y, -1.0f, 1.0f)) / 3.14159265f);
                    // Equirect seam: u wraps 1->0 across the atan2 discontinuity,
                    // so implicit LOD picks the coarsest mip for one pixel column.
                    // Wrap the gradient deltas the short way around instead.
                    vec2 skyUVdx = dFdx(skyUV);
                    vec2 skyUVdy = dFdy(skyUV);
                    skyUVdx.x -= floor(skyUVdx.x + 0.5f);
                    skyUVdy.x -= floor(skyUVdy.x + 0.5f);
                    // Same dimming as the sky pass: sky v_light is 1 (FACE_TOP).
                    vec3 skyHere;
                    if (u_SkyStyle == SKY_END_NOISE) {
                        // Mirror object_fragment's End sky: cube-mapped crisp
                        // noise with the #282828 tint, no day/night dimming.
                        vec2 cubeUV = end_sky_cube_uv(dir);
                        skyHere = textureLod(u_SkyTexture, vec3(cubeUV, 0.0), 0.0f).rgb * 0.157f;
                    } else if (u_SkyStyle == SKY_PROCEDURAL) {
                        // Identical to the dome's sky pass: the fog target is the
                        // same procedural sky at the same view direction. Most
                        // terrain sits inside the fog band (skyFade == 0), so
                        // keeping this expensive evaluation inside the branch
                        // matters on mobile GPUs; boundary lanes have a zero-
                        // weight sky contribution in any case.
                        skyHere = sky_color(dir, u_SkyTexture);
                    } else {
                        skyHere = textureGrad(u_SkyTexture, vec3(skyUV, 0.0), skyUVdx, skyUVdy).rgb * u_Daylight;
                    }
                    // Match the sky pass's water tint (object_fragment): the dome
                    // is blue-mixed while the camera is in water — wholly when
                    // deep, below the waterline when straddling the surface (the
                    // sky pass tests sky_y < -0.125; dir.y < 0 is the same horizon
                    // plane to within a fraction of a degree).
                    if(u_TintUnderWater == TINT_UNDER_WATER_OBJECT_ALWAYS ||
                       (u_TintUnderWater == TINT_UNDER_WATER_OBJECT_UNDER_Y_LEVEL && dir.y < 0.0f)) {
                        skyHere = mix(skyHere, u_FluidTintColor, 0.5f);
                    }
                    // The submerged leg targets water murk, not the sky sample.
                    finalColor.rgb = mix(finalColor.rgb, mix(skyHere, u_WaterFogColor, waterShare), skyFade);
                }
            } else if(u_shouldDiscardAlpha != 1.0f) {
                // Same see-through surface as the framebuffer path, but only
                // for translucent fragments — opaque terrain keeps alpha 1.
                finalColor.a *= 0.5f;
            }
            fogFactor = vec4(0.0f, 0.0f, 0.0f, 0.0f);
        }
    } else {
        finalReflection.rgb = mix(finalReflection.rgb, dynamicFogColor, colorFog);
        finalReflection.a *= (1.0f - alphaFog);
        coverage_fade = 1.0f - alphaFog;
        fogFactor = vec4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    // Chunks are never sky; write black to preserve the sky color attachment
    // (replace blending keeps the sky color written by the sky pass).
    skyColor = vec4(0.0);
    if(u_TranslucentMultiply == 1) {
        // Emit a multiplicative filter: rgb=tint, alpha=coverage, blended as
        // (DST_COLOR, ZERO) so draw order doesn't matter. The tint is UNLIT —
        // a filter darkened by scene light would go black at night instead of
        // transmitting. The unused output stays 1.0 (multiply-by-identity).
        float coverage = texColor.a * coverage_fade;
        if(u_DrawToReflection == 0) {
            color = vec4(mix(vec3(1.0), texColor.rgb, coverage), 1.0);
            reflection = vec4(1.0);
        } else {
            color = vec4(1.0);
            reflection = vec4(mix(vec3(1.0), texColor.rgb, coverage), 1.0);
        }
        return;
    }
    // Underwater on tiers without the framebuffer composite: apply the blue
    // screen wash here instead (the FSQ composite handles it otherwise).
    if(u_Underwater == FLUID_MEDIUM_WATER) {
        finalColor.rgb = mix(finalColor.rgb, vec3(0.04f, 0.16f, 0.55f), 0.45f);
    } else if(u_Underwater == FLUID_MEDIUM_LAVA) {
        finalColor.rgb = mix(finalColor.rgb, u_WaterFogColor, 0.65f);
    }
    color = finalColor;
    reflection = finalReflection;
}
