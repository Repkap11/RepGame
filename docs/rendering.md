# Rendering, shaders and the pause menu

## Shaders

Shaders in `src/shaders/*.glsl` are preprocessed at build time with
`gcc -E -P -x assembler-with-cpp -nostdinc -I include -DREPGAME_<PLATFORM>`
into `out/<platform>/shaders/`. All platforms compile the same shaders — the
`-DREPGAME_<PLATFORM>` flag only picks the chunk-dimension constants via
`include/common/chunk_dimensions.hpp`. LOW/MEDIUM/HIGH/X_HIGH are runtime
quality tiers, not shader variants; Android/WASM have no offscreen
framebuffer (`SUPPORTS_FRAME_BUFFER=0`), so they always render the forward
LOW-tier path (no reflections/post-process).

The End dimension's two procedural effects — cube-mapped noise sky and the
end portal/gateway screen-space starfield — are documented in
`docs/dimensions.md` ("End rendering"); the shared GLSL is
`include/common/end_sky_glsl.hpp`.

The overworld/repheim sky is a procedural dome — palette gradient, sun,
moon, stars, an animated 2D cloud plane (docs/weather.md "Clouds"), and weather
(desaturate/dim/fog-band) driven by `WeatherEffects` — resolved once per
frame by `sky_resolve` into `SkyParams` and evaluated per fragment by
`sky_color` in `include/common/sky_glsl.hpp`. The horizon colour is
directional — warm toward the sun's azimuth, dusky `horizon_away`
opposite (equal outside twilight); the fog/water blend target is
`sky_fog_color(dir)` under the procedural dome (`SkyParams::fog_color`
is its azimuth average and the fallback) so distant terrain dissolves
into the same sky, and `SkyParams::sky_light_tint` (`u_SkyLightTint`, luminance-
normalised) gives terrain/mob skylight the matching time-of-day hue —
warm at dawn/dusk, cool blue at night, neutral under overcast.
See `docs/weather.md`.

Banding: `sky_color` is float, but the sky pass renders into RGBA8 MSAA
attachments and the composite writes the 8-bit display, so the slow dome
gradients (dusk, clear day, night) quantize into wide visible bands.
`include/common/dither_glsl.hpp` adds a static screen-space dither before
each quantization: a highp-uint hash of `gl_FragCoord` produces two
uniforms whose triangular difference offsets the colour by up to ±1 LSB.
The offset is static (no time input) so captures stay deterministic, the
same value lands on all three channels so it can't speckle chroma, and all
hash math stays `highp`. It is applied to `texColor` right after the
`sky_color()` call in `object_fragment.glsl` (covering the colour,
reflection and sky-color outputs) and to `result` at the end of the
`u_FogBlend` composite path in `full_screen_quad_fragment.glsl`.

Precipitation is a separate instanced pass (`precip_vertex.glsl` /
`precip_fragment.glsl`): one instanced grid of drops around the camera,
fully GPU-animated on `u_Time`, clipped per column by a CPU-built
occlusion/snow map (`u_OccMap`) so it stays dry under roofs and snows
in cold columns. It draws late in `World::draw` — after opaque terrain,
water and translucents — alpha-blended, depth-tested, depth-write off,
colour attachment only (the reflection/fog attachments are masked so the
drops can't corrupt the water composite), and skipped underwater and in
the mirrored pass. Lightning flash brightens the same frame through
`sky_resolve`/`render_daylight` (`docs/weather.md`).

## Pause menu

- Escape (desktop) or the "Menu" button / Back (Android) opens the pause menu
  — it no longer quits directly. Pressing it again resumes; Back/inv while
  the inventory is open closes the inventory instead.
- Buttons are grouped into lines of one or two side-by-side cells: Resume;
  Graphics quality | Shadows (Graphics is the `r` key quality, absent where
  `SUPPORTS_FRAME_BUFFER` is 0 — Android/WASM always render the LOW path,
  leaving Shadows full-width); Render Distance `-`/`+` (clamped to
  `1..RENDER_RADIUS_MAX`; clicking the label resets to
  `RENDER_RADIUS_DEFAULT`, same as `0`); Night Brightness `-`/`+` and Cave
  Brightness `-`/`+` (`brightness_step`'s non-linear 0..100% table — fine
  steps in the dark end; Cave is a fraction of the Night value; clicking
  the label resets to the 20% / 25%-of-night default — the values persist
  in `player.dat` and `REPGAME_NIGHT_AMBIENT` /
  `REPGAME_MIN_AMBIENT` override the saved values); Game Mode | Flying;
  Block Debug View (`m`) |
  Debug Overlay (only where `SUPPORTS_IMGUI_OVERLAY`, else Block Debug
  View alone); Camera mode | Spawn Marks (the light overlay below); and
  Exit Game (`input.exitGame`).
- In-game text uses ProggyClean (`fonts/proggyclean.ttf`) drawn at integer
  multiples of 13px with nearest filtering (`FontRenderer::pixelScale`),
  rendered proportionally: each glyph advances by its ink width plus 1
  raster texel (`glyph_advance` in `font_renderer.cpp`), with a 4-texel
  space.

## Render distance, fog and light

The chunk lifecycle behind render distance (torus, parking, streaming)
is `docs/chunks.md`; the light model these tunables feed is
`docs/lighting.md`.

- `REPGAME_FACE_GROW_PX` — override the screen-space face grow in pixels
  (default 0.125, `CHUNK_FACE_GROW_PX`).
- `REPGAME_FOG_RANGE` — width of the distance-fog band in blocks (default
  96). The band ends at the render edge so pop-in stays hidden, and is
  capped at 38% of render distance so small render distances look
  unchanged (the weather effects scale both the range and the cap —
  `weather_fog_band`, `docs/weather.md`). In dimensions without a sky dome
  the profile's `fog_*` tint and range apply instead (nether: short
  red-brown — `docs/dimensions.md`).

  Water fog splits each view ray at the sea-level plane per fragment
  (`chunk_fragment.glsl`/`object_fragment.glsl`/`world_text_fragment.glsl`).
  The plane is the camera dimension's sea surface (`u_SeaSurfaceY`, from
  `dim_sea_level_block_y`): `WATER_HEIGHT - 1` in the overworld, repheim's at
  its wrapped band seam:
  the above-surface leg fogs over the air range toward the sky average, the
  submerged leg fogs over the short `u_WaterFog*` range toward a
  camera-depth-graded murk (`u_WaterFogColor`), combined as independent
  absorption. For a dry camera the submerged leg counts double — bottom
  light crosses the column down and back. Sea-level water faces report
  full water share when entered from above (they mark the ray's entry into
  the medium), so the surface veil and far water target the murk rather
  than the sky. The seabed therefore cuts off when viewed from above, and
  above-surface terrain stays visible from underwater. The water share of
  the total fog rides the fog attachment's B channel so the composite picks
  the sky-vs-murk blend target per pixel; without a framebuffer (LOW) the
  same mix happens in-shader against the sky-texture sample. The murk
  target itself yields back to the sky across the middle of the air fog
  band (`airFade` in the fragment shaders) so distant water dissolves into
  the haze on the terrain's schedule instead of banding at the chunk
  border; in-water `airFogLinear` is 0, so underwater keeps its murk all
  the way out. The blue tint and the alpha-fade skip are likewise
  per-fragment now (fragment below the plane, camera medium not air), so
  above-surface terrain seen from a submerged camera keeps its air-side
  treatment — the full-screen underwater wash stays camera-wide. From
  inside the water, above-surface fragments also take two extra passes at
  the medium's color: a tint scaled by the submerged length of the
  camera→fragment ray (a shore mob seen through the column keeps the
  water's cast), and an exit-angle occlusion — everything above the surface
  seen from underwater converges toward the murk (`colorFog` boost, not
  distance-paced), ~1.0 at grazing angles easing to ~0.6 near the zenith
  (`smoothstep(0.6, 0.9, cosExit)`), so land mobs and shoreline blend into
  the murk band behind them while a lighter patch survives overhead. In
  the no-framebuffer path those fragments also skip the alpha fade — it
  would open a sky-colored hole through the silhouette, since the sky
  pass drew first.
  Cameras below
  the plane in air (dry caves, the nether) skip the split. The plane
  crossing is geometric, so the legacy dry-camera effect cannot tell real
  water from dry below-sea-level air in open shafts and ravines. That
  legacy dry-camera fog is off by default; `REPGAME_WATER_FOG=1` restores
  it. The normal water fog remains while the player's head is underwater,
  as does the underwater screen wash/tint.

  Lava uses the same submerged-camera pipeline with its own medium: once the
  eye is fully in lava, the whole camera→fragment ray fogs over a much
  shorter range toward a bright orange-red murk, objects and terrain take a
  lava-colored tint instead of water's blue tint, and the full-screen wash
  matches. Lava pools have no dimension-wide surface plane, so the submerged
  lava path does not use the sea-plane split; its fog is intentionally dense
  enough that only very close geometry remains visible.
- `REPGAME_WATER_FOG` — initial geometric water-fog state. The default `0`
  disables only the dry-camera submerged-leg fog; `1` restores the legacy
  effect, including its false murk in dry shafts.
- `REPGAME_WATER_OPACITY_BOOST` / `REPGAME_WATER_DARKEN` /
  `REPGAME_WATER_DISTANCE_START` / `REPGAME_WATER_DISTANCE_END` /
  `REPGAME_WATER_DISTANCE_DARKEN` / `REPGAME_WATER_DISTANCE_OPACITY` —
  water-surface appearance controls. The strength controls are
  clamped to 0..1; distance start/end are the camera-distance ramp in blocks
  (default 0–30). Opacity boost mixes water alpha toward fully opaque;
  darken scales the water texture rgb down before lighting; the distance
  controls apply additional rgb scaling and opacity over the ramp only
  while the camera is not underwater. Together with
  `REPGAME_WATER_FOG`, these are the initial values for the overlay's live
  Water controls: set `REPGAME_IMGUI_TUNE=1`, toggle the overlay with `g`,
  then open the inventory or pause menu to move the sliders.
- `REPGAME_RENDER_DISTANCE` — initial horizontal render distance in chunks
  (1..`CHUNK_RADIUS_XZ`, default `CHUNK_RADIUS_XZ_DEFAULT`; both are
per-platform defines in `chunk_dimensions.hpp`). The chunk torus is always allocated
  at the compile-time `CHUNK_RADIUS_*`; the runtime radius is an active
  window inside it — out-of-window slots park (`load_state` =
  `CHUNK_PARKED`, so light/draw/tick paths treat them as unloaded). Parking
  retains NOTHING: dirty chunks persist through the normal work queue, then
  every owned buffer is released (`Chunk::release_terrain`), so memory
  follows the active window instead of accumulating toward the torus
  capacity. Re-entry reloads the save or regenerates. Adjust live with
  `=`/`+` and `-` (numpad too); `0` resets to
  `RENDER_RADIUS_DEFAULT`. The fog edge
  tracks the active radius, not the torus capacity. The y radius is fixed
  at compile time. The chosen radius persists in `player.dat`
  (`PlayerData::render_distance`, clamped to 1..max on load — absent in
  old saves); `REPGAME_RENDER_DISTANCE` overrides it when set.
- `LIGHT_LOD_BIAS` / `LIGHT_FAR_AO` / `LIGHT_FAR_OCC` — footprint-mipmapped
  light tunables, compile-time defines at the top of
  `src/shaders/chunk_fragment.glsl` (1.5 / 0.0 / 0.5). `LIGHT_LOD_BIAS`
  shifts the LOD higher, `LIGHT_FAR_AO` blends toward the solid-inclusive
  average (0: its height-parity-dependent signal aliases at distance),
  `LIGHT_FAR_OCC` is the strength of a band-limited occlusion term: the
  level-1 air fraction sampled `LIGHT_OCC_OFFSET` cells further out along
  the face normal darkens `light_far` where the volume reads concave
  (remapped via `smoothstep(0.4, 0.875, b)`, faded out between 2 and 1
  px/block since the fixed mip-1 probe aliases past ~1 px; probes outside
  the light volume are treated as open). The effective mip level is capped
  at `LIGHT_LOD_MAX`, so raising the bias past the cap has no further
  effect.
- `BLOCK_LIGHT_TINT` — warm tint on the block-light channel (torches,
  lava) vs neutral skylight; compile-time define mirrored in
  `src/shaders/chunk_fragment.glsl` and `src/shaders/object_fragment.glsl`.
- `REPGAME_NIGHT_AMBIENT` / `REPGAME_MIN_AMBIENT` — night brightness floors
  (0-1, defaults 0.20 / 0.05 effective). `night_ambient` is the moonlight
  floor on the daylight factor (outdoor night: terrain, sky, mobs, fog all
  scale by it); the cave floor `min_ambient` keeps caves from going pure
  black. The pause-menu Cave Brightness row sets `cave_ratio`, a fraction
  of `night_ambient` (default 0.25 → 0.05 effective);
  `REPGAME_MIN_AMBIENT` is an absolute override for that floor — it wins
  over the ratio until any Cave Brightness button clears it. The floor is
  a linear lift, not a clamp: `light = mix(min_ambient, 1, raw)`, so
  falloff gradients stay smooth at high settings and full light stays 1.0.
  Both are also adjustable live from the pause menu (the Night/Cave
  Brightness rows on the Video page) and persisted in `player.dat` (the
  `cave_ratio` key is authoritative; `min_ambient` stays written as the
  effective absolute floor for older clients). The dimension profile adds
  its own inherent
  floor (`DimensionProfile::min_ambient`, e.g. the nether's ember glow):
  the shader gets `max(user, dimension)`. Not
  HDR-related — these are sRGB-encoded light values, identical in SDR and
  HDR.
- `REPGAME_LIGHT_MIPMAPS` — `0|1`: runtime switch for the mipmapped light
  volume (RGBA8 + air-mask mips + footprint-LOD shader sampling) vs the flat
  RG8 volume. Default: on everywhere; the env var overrides on every
  platform (on WASM it's a `?REPGAME_LIGHT_MIPMAPS=1` URL param).
- `REPGAME_TEX_MIPMAPS` — `0|1`: block-atlas mipmaps (default 1; `0`
  restores NEAREST minification for A/B). Mips are generated on the CPU in
  `texture.cpp` (`fill_transparent_rgb`/`downsample_tile`): transparent
  texels get their rgb filled from coloured neighbours, levels store
  un-premultiplied (alpha-weighted) rgb, and binary cutout tiles (leaves,
  flowers, grass) store box-averaged alpha (exact coverage) with
  whole-texel subsampled rgb so the authored palette survives. Tiles with
  partial alpha (glass, water) keep plain filtered downsampling. The
  fragment shader alpha-tests with a hashed per-texel cutoff — sampled
  alpha IS coverage and survival is linear in it, stable across mip
  blends — and re-injects a hashed brightness dither ramped in past mip 0
  to replace the texel-frequency contrast linear filtering can't carry.
  All hash math must stay `highp`: bare `uint` is mediump in ES 300, which
  is 16-bit on Mesa/AMD and silently collapses the hash to ~0 (the test
  degenerates to the fixed cutoff and the dither pins dark).
  Separately, flower/cross-quad plants (short grass, flowers) render with
  `face_light` 1.0 — like Minecraft's cross model with `shade=false` —
  since their quads reuse side-face labels that would otherwise shade them
  at 0.75 (`chunk_vertex.glsl`, `gl_VertexID >= FLOWER_FIRST_VERTEX`).
- `CUTOUT_FADE_START` / `CUTOUT_FADE_END` — texel-lod window (lod = log2 of
  texels per pixel, so 0 is 1:1 and 3 is 8 texels/px) over which the hashed
  cutout test converges to solid: distant canopy fills in smoothly instead
  of rendering sub-pixel holes as salt-and-pepper noise, and the brightness
  dither fades out on the same schedule. Values 0.3 / 1.2 — compile-time
  `#define`s at the top of `src/shaders/chunk_fragment.glsl`.
- `REPGAME_LIGHT_CLAIM_RADIUS` — `1..4` (default 1): Chebyshev distance
  between light-job center columns that counts as a claim conflict.
- `REPGAME_LIGHT_WORKERS` — `1..8` (default 4): light worker pool size.
- `REPGAME_OCCLUSION` — `0|1` (default 1): kill switch for the hardware
  occlusion-culling probe pass.
- `REPGAME_WINDOW_MSAA` — `0` requests a non-multisampled desktop window
  (default on, `MSAA_SAMPLES` samples).
- `REPGAME_VALIDATE_INSTANCES` — when set, sanity-check every BlockCoords
  instance before GPU upload (catches host-memory corruption).
- `REPGAME_NO_HIP` / `REPGAME_NO_HIP_MAPGEN` / `REPGAME_NO_HIP_MESH` —
  force the CPU path for the HIP GPU backend, or for its mapgen / mesh
  halves individually (used to isolate GPU memory corruption).
- `REPGAME_NO_WEBGPU_MAPGEN` / `REPGAME_NO_WEBGPU_MESH` — same idea for the
  WASM WebGPU backend (only consulted when `REPGAME_WEBGPU=1`).

## Translucent blocks (stained glass, ice, honey, slime, ...)

Blocks with `renderOrder = RenderOrder_Translucent` draw in their own pass
inside `ChunkLoader::draw` (`src/common/chunk_loader_draw.cpp`), after opaque and
flowers and before the dedicated water pass. `REPGAME_TRANSLUCENT_BLEND`
selects the compositing mode:

- `legacy` — the historical behaviour: translucent faces write depth while
  blending. Whatever draws first wins the depth test, so overlapping panes
  punch order-dependent holes in each other (visible mostly across chunk
  boundaries, where the back-to-front chunk order flips with camera
  position). Kept for A/B captures.
- `alpha` (default) — same alpha blending, but the translucent pass runs
  with `glDepthMask(GL_FALSE)` (the depth TEST stays on, so opaque terrain
  still occludes glass). Applies to the reflected pass too.
- `multiply` — same depth-mask-off, plus multiplicative "colour filter"
  blending (`glBlendFuncSeparate(GL_DST_COLOR, GL_ZERO, GL_ZERO, GL_ONE)`;
  FBO builds set it via `glBlendFuncSeparatei` on attachments 0 and 1 only,
  fog/sky attachments stay replace). The chunk shader emits an UNLIT
  tint*coverage filter (`u_TranslucentMultiply` in
  `src/shaders/chunk_fragment.glsl`) instead of a lit colour, so draw order
  doesn't matter at all and the tint can't go black at night.

Under `alpha`/`multiply` the depth-mask-off chunk order is the compositing
order, so `ChunkLoader::draw` walks a dedicated `blended_chunks` list — the
drawable chunks with any Translucent/Water layer instances — back-to-front,
sorted by view depth (chunk centre projected on the camera forward) with a
deterministic chunk_pos tie-break (ties were common around the
render-origin corner, and unstable sort order flickered whenever the
drawable list rebuilt). Depth along the view — not radial distance — is
the right painter key: two screen-overlapping surfaces separate mostly
along the view, so their projected order stays stable under small camera
moves, while radial distance can rank a slightly off-axis far surface as
nearer (visible as a glass pane popping in front of a portal when the
camera slides sideways). Membership is maintained incrementally: each slot
mirrors its drawable/blended wish in a `slot_want` byte (refreshed by
`Chunk::refresh_slot_flags` on every relevant field write), and
`rebuild_drawable_list` diffs that byte array, compacting removals out in
place and appending newcomers to the list tail. A re-sort then re-sorts
the surviving prefix for the current camera, sorts the few newcomers, and
merges the two halves — so the blended list re-sorts on any camera move or
rotation while the full drawable list (radially keyed, for early-z) only
re-sorts past `CHUNK_SORT_RESORT_DIST`, since stale order there just costs
early-z efficiency. The Translucent layer additionally keeps its CPU
instance array after upload (`RenderLayer::populated_blocks`) so
`Chunk::sort_translucent_instances` can re-sort *instances within* a chunk
back-to-front by view depth and re-upload `vb_coords` — emission order
alone put the far surface last whenever the camera looked the wrong way,
so e.g. a far portal or glass wall blended on top of the near one.
Re-sorts are hysteresis-limited to 1-block camera moves plus a small view
rotation (~5.7°), and skipped entirely under `multiply` (order-independent)
and for the second stereo eye (reuses eye 0's order). The reflection pass
reuses the normal view's order, and the 6 faces *within* one instance
still draw in fixed index order — per-instance granularity, not
per-fragment OIT.

`REPGAME_TRANSLUCENT_AFTER_WATER` (ignored under `legacy`) moves
the translucent order out of the main Blocks draw (`order_mask` bit
argument; glass keeps stencil writes off so it can't mark water pixels for
the reflection composite). Three values:

- `0` — translucent draws with the main Blocks pass, before
  water. Water seen through glass composites on top of the glass tint and
  washes it out.
- `1` — the whole translucent pass draws after the water pass. Glass *in
  front of* water composites correctly, but glass *below* the surface is
  depth-culled by the water surface (water writes depth), so sunken glass
  disappears from above and glass under water seen from below draws over
  the surface where it shouldn't.
- `split` (default; also used for unknown values) — translucent fragments are split at the sea-level water plane
  (`u_SplitY`/`u_SplitSign` in `chunk_vertex`/`chunk_fragment.glsl`, at the
  dimension's sea surface like the reflection plane): fragments on the far
  side from the camera draw before water, the camera side after — exact
  for sea-level water. Non-sea water (ponds, raised pools, water side
  faces) still misorders: on the camera's side of sea level it behaves
  like `1`, on the far side like `0`.

At HIGH+ the water reflection composite may still overlay glass where
glass covers water pixels. Weighted-blended OIT would be the full fix.

Water emits no faces against translucent neighbours in the water pass
(`liquid_boundary` in `include/common/mesh_vis_logic.hpp` and its CPU
twin `fluid_face_vis_mask` in `chunk_mesh.cpp`). The fluid index buffer
draws both windings so a submerged surface reads from every direction —
a boundary quad there would also render its mirror on the neighbour
side, and its depth write would eat the coplanar glass face, unlike
opaque-order `GLASS` whose own face wins the depth test first.

The replacement is a "film" — a single-sided copy of the face in the
`RenderOrder_Transparent` bucket, never used by meshed blocks — which
`World::draw` renders right after the water pass with the water
uniforms, no depth write, and `GL_LEQUAL` (`emit_boundary_films` in
`chunk_mesh.cpp`; the bucket shares the water cube but gets its own
one-winding index table in `chunk_render.cpp`). The translucent pass
then blends the glass over the film, so a dry-backed wall or ceiling
shows tinted water (`tests/scenarios/glass_room_water.rds`,
`glass_wall_water.rds`), a block with water on both sides shows the
boundary surface through the glass
(`tests/scenarios/glass_in_water.rds`), and from the water side the film
is backface-culled so the glass's own face shows through — the
opaque-glass structure in every blend mode. `GL_LEQUAL` covers the
legacy mode, where the glass wrote depth at that plane in the main
pass; no depth write keeps the glass's own face visible beside the
film's.

Water (`RenderOrder_Water`) still writes depth in every mode: the depth
snapshot taken after the water pass feeds the X_HIGH water composite/SSR in
`full_screen_quad_fragment.glsl`, which reconstructs the surface from it.

The block-selection outline draws twice in `World::draw`: once between the
opaque pass and water (so a selection behind the surface keeps a
water-dimmed outline) and once after the water + translucent passes (so the
glass tint can't wash out the band — glass writes no depth and never
occludes the second draw). Both draws run under `glDepthMask(GL_FALSE)`:
the outline box is pulled toward the camera, so any depth it left would
punch see-through holes in the translucent/water passes and in the SSR
depth snapshot that follows.

### Sloped fluids

Water and lava render as variable-height surfaces (Minecraft's corner
average). Each fluid cell carries four corner heights in 1/64 units packed
into `BlockCoords::fluid_h0`/`fluid_h` (byte i = corner (i&1, i>>1)); the
vertex shader drops the `vd_data_water` cube's y=1 verts onto those
heights, so flowing cells slope and falling columns fill their cell. Cells
whose fluid is level everywhere emit the `*_STILL` top texture and keep
greedy merging; sloped or falling cells emit 1x1 with the `*_FLOW` top,
whose UVs the vertex shader rotates onto the surface gradient so the strip
scrolls downhill. A sub-source-height surface can also be perfectly level
(e.g. a sealed uniform-level patch — solid corner contributors are
skipped, so all four corners land on `own_height`): its `v_flow_dir` is
zero and its top must keep unrotated, unscaled UVs — the by-height
v-scale is for side-top verts only. Side faces always draw the flow
texture and scroll downward. Instance packing is flagged by `BLOCK_COORDS_FLUID` in
`face_shift` (fluids never yaw — `rotation` holds the sim level). Corner
heights come from `fluid_corner_height()`; per-face visibility is
recomputed on CPU in `calculate_populated_blocks` because phase-1 meshing
packs fluids as NO_LIGHT_BRIGHT on every face. The same helpers emit a
water shell instance for a waterlogged cell at the top of a water column
(it renders as a WATER source on its own cell; the host block's instance
is untouched). Fluid faces render unshaded (`face_light` 1.0 like
Minecraft's `shade=false`): directional shading made sky-lit internal
surfaces brighter than the walls they show through — per-cell banding
across flows. `water_still` is tinted toward `water_flow`'s hue in
`textures.json` (the Bedrock tiles were authored ~25 red levels apart, so
still-vs-flow boundaries read as purple-on-blue). Sim-side:
`docs/fluids.md`.

Known remaining limitations: `alpha` mode still composites in chunk/instance
order, so the hue of overlapping different-coloured panes can shift slightly
as the order flips (multiply fixes exactly this); and without
after-water mode, water draws after glass so water seen through glass
composites on top of the glass tint rather than behind it.

### Animated terrain textures

Textures marked `"animated"` in `data/textures.json` (docs/blocks.md) are
flipbooks: the importer packs every playback frame as its own atlas layer in
the `[TEXTURE_ANIM_BASE, TEXTURE_COUNT)` tail span and emits
`TEX_ANIM_TABLE` (`include/common/texture_anim_gen.hpp`). A face still
arrives in `chunk_fragment.glsl` with the texture's *logical* id — the first
playback layer — and `anim_layers()` remaps it to the current frame
(`mod(u_Time, len*dt)/dt`, 20 ticks/s) before every atlas sample, so the
remap is a pure fragment-side layer swap: no per-frame CPU work, no mesh
changes, and `v_blockID` stays logical for the water/lava checks and the
cutout hash. Textures with `"blend": true` in `data/textures.json` (Java's
.mcmeta `interpolate` — currently magma, sculk, sculk vein, the strips too
sparse for stepping) additionally sample the *next* frame and `mix` by the
fractional position, wrapping last→first so the loop stays seamless. Fire,
soul fire, water/lava still+flow, magma, portal, sea
lantern, the campfires, sculk/sculk vein and cauldron water animate this
way; the Bedrock `flipbook_textures.json` supplies authored frame order and
tick rates. Only the terrain shader applies the remap — block defs still
reference the base name (frame 0), so icons, held blocks and debris render
the static first frame. At X_HIGH the dedicated water pass layers the
existing procedural scroll/warp (`u_FluidAnim` branches) on top of the
animated frames.

`u_Time` is the shared frame-start clock (`fmod(now, 3600)` in
`RepGame::draw`, set for every chunk pass, not just the water pass).
Determinism: capture mode pins `time_s` to 0 so screenshots can't jitter,
and `u_DebugFlags` bit 512 freezes `anim_layer()` at playback frame 0 (the
fluid scroll/warp still runs — it's part of the X_HIGH look, not the
flipbook) for scenarios that need a static world while the game clock keeps
running.

## Spawn Marks overlay

Torch-placement aid, toggled by the pause-menu "Spawn Marks" button
(`input.spawn_overlay`, persisted in `player.dat`,
`REPGAME_SPAWN_OVERLAY=1` forces it on — mainly for captures).
`chunk_fragment.glsl` (`u_SpawnOverlay`) draws a ~1.5 px red outline
around the top face of every block a hostile mob could spawn on at
night.

The test is the night worst case of the spawner gate
(`hostile_spawn_light_ok` in `mobs.hpp`, the Java 1.18+ rule):
`sky*daylight` is 0 at midnight (`mobs_tick.cpp` passes
`light_daylight_factor`, no `night_ambient` floor) and the per-attempt
roll can be 0, so only a BLOCK light level of exactly 0 keeps spawns
out. Light bytes are 17/level; the shader compares against
`16.5/255` (raw < 17) to dodge float equality. The sky channel is ignored on purpose: marks stay put during
the day. `v_light_pos` is already the face position + 0.5·normal — the
air cell a mob would occupy — and the overlay samples the light volume
at the snapped cell centre (`floor(v_light_pos) + 0.5`, lod 0) so the
mark is per-block instead of GL_LINEAR-blended across cell boundaries.
The cell is clamped into the quad's own xz bounds (`v_quad_xz` from
chunk_vertex) because MSAA edge pixels and the opaque-pass face grow
evaluate varyings off the quad — unclamped, a lit top face next to a
trunk/step samples the dark neighbouring cell and gets marked.

Marks draw only on top faces (`v_face_normal.y > 0.5`), never on faces
that can never be a spawn floor — leaves, fluids, non-colliders — and
never into the reflection pass (`u_DrawToReflection`/`u_ReflectionHeight`).
The non-floor test is the `u_NoSpawnTex` per-atlas-layer bitset, built at
shader init in `chunk_loader.cpp` from the same `block_is_spawn_floor`
predicate the spawner's `mob_terrain::spawn_floor_at` uses (conservative:
a layer shared with a valid floor keeps marks). The outline
is mixed into the final colour after lighting — emissive, so it reads
in pitch-dark caves — then fades with distance over 48→64 blocks and
rides the normal distance-fog blend. It is still a hint, not a
spawn-accurate predicate: it does NOT check headroom (a non-air cell
above a valid floor, e.g. a log top under leaves, can still be marked)
or chunk simulation ownership.

While the overlay is on, `light_spawn_overlay` (light_upload.cpp) makes
`light_shadow_smooth()` report raw mode — the smoothed upload would blur
exactly the per-cell edge the mark keys on — winning over
`REPGAME_LIGHT_SMOOTH` and the stored Shadows pref (toggling Shadows
then only stores the pref, and the button reads "Shadows: Smooth
(marks)"). Toggling the overlay re-uploads every live light texture via
`ChunkLoader::light_shadow_refresh_all` when the effective mode changed;
the canonical `Chunk::light[]` field is untouched either way.

## World-space text (signs, nametags)

Sign front text renders as real 3D geometry, not screen overlays.
`WorldTextRenderer` (`include/common/world_text.hpp`,
`src/common/world_text.cpp`, shaders `world_text_vertex/fragment.glsl`)
batches glyph quads into its own VBO/IBO and draws them in the world
pass — after the opaque/translucent block draw and before the selection
outline and water passes, so terrain depth culls text correctly.

Each frame `World::collect_signs_near` gathers stored `SignText` records
within `SIGN_TEXT_DRAW_RADIUS` (24 blocks) of the camera; per sign,
`append_sign` lays out the four lines centred on the board's front face
using `FontRenderer` glyph metrics (`glyph_quads` — the same ProggyClean
atlas the 2D UI draws). Geometry is emitted in sign def space and yawed
with the block's `rotation`: the standing and hanging signs draw just
off their board plate's +z face (def z≈9, differing only in the board's
y band), the wall sign just off its plate front (def z≈2) —
`block_is_wall_sign`/`block_is_hanging_sign` pick the plate geometry.
Only the front face gets text. Vertices are quad-wound so they face the
readable side (front-face culling is on).

The fragment shader samples the font atlas and multiplies by the
per-sign tint — pure-black ink, like Minecraft signs — and applies the
standard distance/water fog uniforms, so the pass matches the terrain
around it. Depth test on, depth write
on: the quads sit ~0.01 off the board face so they can't z-fight the
plate but still hide behind walls.

The same batch carries remote-mob nametags: `World::draw` appends one
`append_billboard` line per live `multiplayer_avatars` uid, anchored at
`MobManager::remote_head_pos` (the eased render pose's hitbox top, so
the tag never detaches from the walking body), plus any agent-synced
remote mob carrying `Mob::remote_name` (the MCP `sync_mobs` mirror path).
The billboard yaws to the camera along its horizontal forward — upright
like vanilla nameplates — with a dark drop-shadow copy slid one texel
down-right and pushed a hair behind along the view normal so the two
layers keep a fixed depth order. Multiplayer text comes from
`Multiplayer::name_of` (the PLAYER_NAME table), falling back to
`Player<fd>`; MCP entities use their caller-supplied `sync_mobs` name.
Tags past 64 blocks are skipped and sneaking players dim toward 30 %
alpha.

## Fly mode (load-in / lighting stress runs)

- `REPGAME_FLY="x,y,z,yaw,pitch[,speed]"` — scripted no-clip flight for
  load-in/lighting stress tests. Each tick pins the camera to
  `start + look*speed*t` (speed in blocks/tick; sprint-fly is 2.0 —
  anything much faster outruns terrain gen and every result returns
  out-of-window, re-enqueueing forever: `tw` stays full, nothing
  finalizes). Emits one `FLYMET` line per `REPGAME_FLY_METRICS` ticks
  (default 1) carrying the loader/light counters (`j`=jobs `p`=pending
  `c`=claims `d`=dirty `x`=dropped `s`=BFS seeds, `pri`/`stv` = open
  priority/starve windows, plus the `light_dbg` counters (of which
  `drop`=pop-time dead targets, `pd`=push-time dead targets, `cap`=far-seed
  cap refusals — see the backlog cap in `docs/lighting-thread-plan.md`,
  `def`=write-hot dirty-upload deferrals — see the upload debounce in
  `docs/lighting-thread-plan.md`) and per-phase µs). `rd` is the active
  render radius and `cl` the count of slots with terrain work in flight
  (a nonzero `cl` keeps the settle gate from opening). The same counters
  also land as structured `metric` records on the `REPGAME_RESULTS`
  stream — prefer `rep-dbg fly` + `result.json` stats over parsing FLYMET
  text (docs/debug-tools.md).
  `REPGAME_FLY_RD="tick:radius,tick:radius"` applies scripted
  render-distance changes at those fly ticks (e.g. `200:2,500:8`) — the
  schedule evaluates against flight time, so it exercises the park/release
  and re-entry paths while streaming continues.
  `REPGAME_FLY_TICKS=n` exits at tick n via the normal
  cleanup path. `player.dat` is not written. Combine with
  `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy` for headless runs
  (the dummy audio driver keeps test runs from playing music/sfx).
- `REPGAME_FLY_SETTLE` — consecutive idle loader/light ticks required at
  the start position before the flight begins (default 0 = fly
  immediately). `REPGAME_FLY_SETTLE_TIMEOUT` caps the wait (default
  `30 * UPS_RATE`).
- `REPGAME_FLY_FLY_TICKS` — flight duration in ticks; the camera then holds
  its final position (default -1 = fly until `REPGAME_FLY_TICKS` exits).
