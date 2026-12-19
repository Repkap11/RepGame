# Lighting

Per-chunk flood-fill lighting, independent of the mesh: each chunk owns a
`light[]` volume the fragment shader samples per face-adjacent cell, so
light changes never trigger a remesh. This doc covers the light model
and propagation algorithm; the worker/queue concurrency design lives in
`docs/lighting-thread-plan.md`, and the shader-side sampling tunables in
`docs/rendering.md`.

Implementation lives in four files, split by concern: `light.cpp`
(cell access, seed queues, BFS propagation), `light_chunks.cpp`
(column setup/finalization, border sync, `light_fill_chunk`),
`light_upload.cpp` (GPU upload, mipmaps, smoothing, staging pool) and
`light_thread.cpp` (job lanes, column claims, the worker loop, healing,
debug counters). Shared state and hot inline helpers live in
`include/common/light_internal.hpp`.

## Storage

`Chunk::light[]` (`include/common/light.hpp`,
`include/common/chunk.hpp`) is an `unsigned short` per cell over the
chunk's *internal* (halo-inclusive, `CHUNK_SIZE+2` per axis) layout —
same index space as `cells[]`, addressed by `light_index`. Each short
packs two byte channels: high byte skylight, low byte block light
(`light_get_sky`/`light_get_block`). Channels hold *raw* light units,
0–255 (`LIGHT_RAW_MAX`), with `LIGHT_RAW_PER_LEVEL` (17) raw units per
display level so `LIGHT_MAX_LEVEL` (15) still describes the shader-facing
range — 15 levels × 17 = 255. The sub-level granularity is what the
chamfer propagation (below) needs: weighted step costs of 17/24/29 raw
units wouldn't fit in a 4-bit nibble.

A uniform all-zero volume is folded to `Chunk::light.uniform` instead of
an allocation; `light.volume[]` materializes on the first nonuniform
write. The volume uploads to a per-chunk 3D texture — flat `GL_RG8` where
each raw byte channel passes straight through (`light_expand_cell`), or a
mipmapped RGBA8 mode (`light_mipmaps_enabled`, `REPGAME_LIGHT_MIPMAPS`)
that additionally stores the lit-cell fraction for footprint-LOD
sampling. `light.air_mask`/`light.shade_mask` are bit-caches of
"cell admits light" / "cell is a light floor" the upload reads instead
of walking `cells[]`.

On top of the raw field, `light_fill_scratch_smooth` can smooth *only
the uploaded copy* — `Chunk::light[]` stays exact — with a 3x3x3
`[1,2,1]`-profile blur in raw units. Neighbour gating mirrors flood
connectivity (`light_ctx_link`): non-air cells never contribute, edge
diagonals need an open shared-face path (no corner leaks), and a light
floor seals its vertical adjacencies. Maxed channels stay maxed so
emitters and sun shafts aren't dimmed. Dirty sub-box uploads grow by
the 1-cell footprint. This is the pause-menu "Shadows" setting
(`input.shadow_quality` — `SHADOW_SMOOTHER`/`SHADOW_SMOOTH`, persisted in
player.dat; toggling re-uploads every live texture via
`ChunkLoader::light_shadow_refresh_all`). `REPGAME_LIGHT_SMOOTH=0|1`
forces the mode and ignores the menu. The Spawn Marks overlay
(`input.spawn_overlay` — docs/rendering.md) forces the raw upload while
on via `light_spawn_overlay`, winning over both the env pin and the
saved pref: the overlay's per-cell block-light test needs the unblurred
field.

Under "Smoother" the blur only runs on chunks within
`REPGAME_LIGHT_SMOOTH_RADIUS` chunks of the camera
(`light_smooth_in_radius`); farther chunks upload the raw field —
the smoothing delta is sub-perceptual at that distance and streamed-in
chunks stay cheap. Mixed-mode borders stay byte-exact: a halo texel
delegates to its *owner's* presentation mode, so a smoothed chunk
bordering a raw one computes the raw byte for shared texels
(`raw_owners`), and a raw chunk bordering a smoothed one still delegates
its halo texels to the smoothed interior. Each texture records the mode
it was last fully filled under (`light.tex_mode`); on drift — toggle or
radius crossing — `light_ensure_texture`/`light_upload_dirty` upgrade the
next upload to a full-volume refill, so no texture ever mixes modes
mid-volume. A flip isn't a field change, so the mirror-mark walk never
fires for it: `light_remark_owned_halos` separately re-marks the ring
slabs the flipped chunk owns inside its neighbours' volumes.

Borders need two extra mechanisms. The blur footprint is one cell, but
texels ON the volume edge (the halo ring) mirror a neighbour's interior
cell and would need a second ring past the border; instead they delegate
to the owning chunk's predicate bundle (`light_ctx_smooth_cell`'s `nb`
table, filled by `Chunk::light_nb_ctxs`), so both chunks' textures store
the identical smoothed byte — no seam by construction. And since a
texel's uploaded value now depends on cells around it, an interior light
change must re-upload those texels in every chunk that stores them:
`light_mark_dirty_now` marks the mirror copies of border cells held by
neighbouring chunks on top of the owning cell's own mark — but only for
positions whose owner smoothes (raw owners' texels don't depend on the
footprint).

`REPGAME_LIGHT_VERIFY=1` (fly mode) runs `light_debug_verify` once at the
settle point and again when the post-flight hover drains: it checks every
settled cell against the best offer from its step neighbours (under/over
lit), halo mirrors against their canonical owner, and reads each light
texture back to compare with a fresh fill of the current field (stale
uploads). A clean run logs all zeros.

Per-column skylight metadata lives in `chunk->light.columns`, three
`CHUNK_SIZE_X*Z` planes indexed by `LIGHT_COLUMN_INDEX`: `column_open`
(no light-blocking cell in this chunk's column), `sky_open_above` (no
blocker anywhere above in the loaded grid), and `fill_from` — the first
y the sky cascade fills, so the fill needs no per-cell opacity reads.

## Values that drive it

From `Block` (`include/common/block_definitions.hpp`): `emits_light`
seeds the block channel (in display levels, scaled ×17 to raw) —
`light_emit_level` reads it, returning the `lit_variant`'s level instead
while the cell's powered bit is set (the redstone lamp's lit state is a
power bit on the same id, not a block swap);
`light_absorb` is extra attenuation per cell (also display levels,
charged per step entry); opacity (`light_opaque_id`) blocks both
channels; `blocks_light_down` (slabs, path blocks) holds light *in* the
cell but stops direct vertical descent — the "light floor" case, which
also seals the downward hop of any diagonal route through it.

## Propagation

Two work functions, both 18-direction chamfer BFS over `ChunkLoader`'s
queues (`src/common/light.cpp`, `light_internal.hpp`). `light_step_dirs` lists the step set: 6
face steps at cost 17 (one level) and 12 edge diagonals at 24 (≈√2·17).
Corner diagonals aren't steps — corner-to-corner light arrives via
edge + face at 41. (The old 8 corner steps at 29 were dropped after A/B
showed them visually indistinguishable while costing propagation work.)
The weighted metric turns shadow
contours from Manhattan diamonds into near-circles and — because the raw
values rarely land on whole display levels — dissolves the 16-step
quantization banding without any presentation smoothing. A diagonal step
is additionally gated (`light_diag_open`): at least one shared-face cell
must be non-opaque and neither hop may be a downward step sealed by a
`blocks_light_down` cell, so light can't cut corners or squeeze between
two opaque cells touching diagonally.

- **Add** (`light_add_seed`/queue): a cell offers
  `v - step_cost - absorb*17` (`light_offered`) to each reachable
  non-opaque neighbour; higher offers win, lower ones are dropped.
  One exception: skylight moving straight *down* at full strength keeps
  255 (sun shafts don't attenuate vertically) through non-absorbing
  cells. Emitters re-seed themselves so their emission survives any
  recomputation.
- **Remove** (`light_push_remove_seed`): when a value drops, the old
  value propagates a removal along the same 18 directions that erases
  everything it previously lit, then neighbours re-seed adds for light
  that flows back in. This is what makes "break the torch" converge
  instead of leaving ghosts. Removal checks no floor/gate conditions —
  a cell's current block isn't what it was while it held the old value,
  so the cascade clears whatever the old value could have carried and
  relies on re-seeding to converge.

Cross-chunk spread works because each chunk stores the first ring of its
neighbours in its halo: `light_border_sync` copies boundary values both
ways and seeds whatever direction changed. Edits go through
`ChunkLoader::light_recheck_block` (queued by `World::set_loaded_block`
as `light_submit_recheck`): it updates `column_open` (a sky column
opening/closing fires `light_cascade_column`), resets the cell's own
floor (emission or 0), pushes a remove seed if it dropped, then re-seeds
from all neighbours in both channels. `light_defer_marks` batches the
dirty marks so the emit cell uploads together with its spread.

## Skylight columns

Skylight is resolved column-by-column at finalize, not by BFS alone:
`light_fill_chunk` (run on the terrain worker inside
`Chunk::load_terrain`) zeroes the volume, BFS-fills emitters on the
block channel, and computes `column_open`/`fill_from` per (x,z).
`ChunkLoader::light_finalize_chunk` then runs `light_cascade_columns`:
each `sky_open_above` column directly fills sky=15 from `fill_from`
downward, `light_seed_interior_boundary` seeds BFS for cells the direct
fill can't reach (caves, overhang lips, `blocks_light_down` floors —
which hold sky=0 but *are* lit, so the cell above their cap is pushed
explicitly), and `light_border_sync` stitches chunk edges.

`fill_from`/`sky_open_above` are finalized only once neighbouring chunks
exist; a chunk finalized early with optimistic assumptions is flagged
and later re-finalized ("healed", `light_heal_chunk`, bounded by
`LIGHT_HEAL_PER_SHIFT` per grid shift plus `light_heal_idle`).

All of the above is gated per dimension band: where
`dimension_profile(dim)->has_sky` is 0 (the nether) `light_chunks.cpp` skips the
column fills, boundary sky seeds and the cascade's sky contribution, so
the band is lit only by block emitters (`docs/dimensions.md`).

The same stale flag is also set by `light_seed_gate` when a propagation
seed is refused under the backlog caps. The flags live in a per-slot
atomic bitset, `ChunkLoader::light_stale_bits` (64 chunk slots per
`uint64_t` word), bound to each chunk as `light.stale_word` /
`light.stale_bit`; chunks outside the loader array (TNT temps, test
chunks) are unbound and their helpers no-op. `light_heal_idle` walks the
words each frame, skips whole empty words, and re-finalizes up to
`LIGHT_HEAL_PER_FRAME` flagged live chunks per frame, throttled by the
`LIGHT_HEAL_FEED` backlog gate; `debug_loader_stats` reports the count
as a popcount over the words. `ChunkLoader::light_settled_at` is the
consumer-side "has light converged at this cell" predicate — it requires
every chunk in light reach to be live+finalized+unstale with no queued
seeds, locks, claims or jobs on its columns (the hostile spawner gates
on it, docs/mobs.md).

## Execution model

`LIGHT_ON_THREAD`: on native builds a lighting thread runs
finalize/propagation out of `ChunkLoader`'s job lanes (near/far
priorities, claims via `light_claim`, backlog starvation handling);
without it (WASM without pthreads, tests) the same code runs inline from
`render_chunks` — `light_drain_pending` + `light_process_queue` under a
per-frame budget scaled by backlog. All mutation is single-writer either
way; the render thread only owns GL.

Uploads are render-thread work: `light_mark_dirty` accumulates a dirty
sub-box (`light.dirty_box`, CAS'd so workers can mark concurrently) and
`light_upload_dirty` uploads at most `LIGHT_MAX_UPLOADS_PER_FRAME`
volumes per frame, debounced per chunk (`light.write_tick`,
`light.upload_defers`) so a busy region coalesces into fewer
`glTexSubImage3D` calls, and the whole pass is time-boxed —
`LIGHT_UPLOAD_BUDGET_US` clipped further by the shared frame-work pool
(`docs/chunks.md`) — entries the budget skips re-queue (staged
buffers stay READY, inline boxes merge back into `dirty_box`).
`light_ensure_texture` allocates + full-uploads on first draw — eager at
finalize for drawable chunks so the cost isn't bunched into the first
camera pan. Creation is capped per frame (`LIGHT_ENSURE_MAX_PER_FRAME`,
reset by `light_frame_begin`); chunks waiting on the cap draw the shared
full-sky stand-in (`light_fallback_texture`) instead of a neighbor's
volume. A recycled slot keeps its texture object across repositioning
(only `release_terrain` frees it, and a fast park re-entry can beat the
deferred release): `load_terrain` flags it `tex_stale` so it keeps
drawing the stand-in until the full-volume re-upload that
`finalize_loaded_chunk` queues lands — without it a portal hop binds the
previous position's field (nether sky=0 terrain in the overworld).

The smoothed presentation fill is ~25x the raw expand per texel, so under
"Smoother" it runs on the light workers instead of synchronously in the
upload pass (render-thread `upl` was the dominant hitch): the pop loop
claims the chunk (`light.stage_state` IDLE→BUSY) and queues it, a worker
exchanges the dirty box, fills a pooled buffer
(`ChunkLoader::light_stage_chunk` → `light_fill_upload_box`), and
publishes READY — the next upload pass does only the GL calls. The state
packs a generation above the status so a slot recycled mid-stage can't
publish stale texels (`light_reset_staging` bumps it on
release/reposition). Raw-mode chunks keep the inline fill — their expand
is already cheap — and everything stays inline when no light workers run
(WASM, tests). A new texture's creation fill is always the raw path; a
smoothed chunk's first staged full-volume fill lands a few frames later
(the delta is a few LSB, invisible in the interim).

Upload-pass budget: READY uploads skip the per-frame *count* (they're
only the GL call and they free a pool buffer) but still share the pass's
wall-clock budget — `min(LIGHT_UPLOAD_BUDGET_US, shared frame-work pool
remaining)`, floored at `LIGHT_UPLOAD_FLOOR_US` so a saturated frame
can't starve uploads entirely (see "Shared frame-work pool" in
`docs/chunks.md`). A staged-publish burst used to drain unbounded in one
frame. A
stage claim is only issued when a pool buffer is free (`light_stage_live`
plus claims still queued); a chunk that wants staging but can't get one
stays listed without spending a slot. Before this, claims that bounced
off an empty pool ate the whole cap every frame while the camera moved,
and the far list — raw chunks that need no buffer — never uploaded until
the player flew close enough to make those chunks near.

## Day/night and tuning

`light_daylight_factor(world_time)` maps `state.world_time`
(`DAY_LENGTH_TICKS` per day, 0 = dawn, quarter = noon) to a 0..1.0
scale (a smoothstep over sun height -0.45..0.25, so the land
brightens with the pre-dawn sky dome) the shaders multiply skylight by; `REPGAME_MIN_AMBIENT` /
`REPGAME_NIGHT_AMBIENT` are the absolute floor (an override for the
cave_ratio fraction of night) and the daylight-factor floor (imgui overlay
+ pause menu adjustables, persisted in `player.dat`). The two channels also differ in colour: skylight is
multiplied by `u_SkyLightTint` — a luminance-normalised time-of-day hue
from the procedural-sky palette (warm at dawn/dusk, cool blue at night,
neutral under overcast or in non-procedural dims — see
`docs/weather.md`) — while block light is multiplied by
`BLOCK_LIGHT_TINT` (a warm
torch-glow orange, compile-time define in `chunk_fragment.glsl` and
`object_fragment.glsl`), so torch-lit areas read warm against daylight. Worker count and claim radius:
`REPGAME_LIGHT_WORKERS`, `REPGAME_LIGHT_CLAIM_RADIUS`. Debug counters
(`light_dbg_*`) feed the `loader` section of `ImGuiDebugVars` and
`ChunkLoader::LoaderDebugStats`.
