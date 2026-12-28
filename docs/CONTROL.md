# 2009scape streaming bridge

`REPGAME_2009SCAPE=unix:/path.sock` switches terrain generation to the
2009scape cache streaming bridge on Linux. The normal launcher is
`2009scape-client-rs/run_repgame_bridge.sh`, which starts the unified `rt4-bridge`
daemon and RepGame together.

For terrain only (no live mirror, no 2009scape login), RepGame launches the
scene server itself — `start_scene_server_from_env` /
`stop_scene_server` in `src/common/bridge/scene_server.cpp`: when
`REPGAME_2009SCAPE_SERVER` names an `rt4-export-scene` binary, RepGame binds
the scene unix socket in-process (so worker connects never race startup —
they queue in the listen backlog), spawns the binary as a child with the
listener as `fd:3` and a parent-death pipe as `fd:4` (the child exits when
the pipe EOFs, even through a RepGame SIGKILL), and a monitor thread
respawns a dead child on the same socket, giving up after repeated instant
deaths (connects then fail and zones fall back to sandstone). A plain
`REPGAME_2009SCAPE` without `REPGAME_2009SCAPE_SERVER` still means "connect
to an existing server". `REPGAME_2009SCAPE_CACHE` points the child at a
cache directory or an Android-style manifest file; the socket path comes
from `REPGAME_2009SCAPE` when set, otherwise an auto-picked runtime-dir path
is exported. `make linux-bridge-run` (BRIDGE_WORLD, default BridgeStream)
wraps all of this:

```sh
make linux-bridge-run
# manual form:
REPGAME_2009SCAPE_SERVER=../2009scape-client-rs/target/release/rt4-export-scene \
REPGAME_2009SCAPE_CACHE=../2009scape-client-rs/cache \
./out/linux/release/RepGame BridgeStream
```

On Android, `scene_client.cpp`'s socket client is also compiled in, and
the `bridge` Gradle flavor runs the same exporter as a child process
against the cache bundled as APK assets (docs/platforms.md, Android).

The daemon reads only the local disk cache (`RT4_CACHE_DIR`, defaulting to
the checkout's `cache/`); no 2009scape client or server is needed. It logs
the cache directory at startup because a stale cache produces stale world
geometry.

## Socket protocol

Requests and responses are length-prefixed little-endian records. The client
sends `{u32 msg_len, u8 msg_type=1, i32 zone_x, i32 zone_y}` for one cache
zone. The server replies `{u32 msg_len, u8 status, payload}`; status 0 is a
scene record and status 1 means the zone is unavailable. A connect failure
or unavailable zone leaves the affected columns to the flat fallback instead
of normal mapgen: every column no fetched zone's ground grid covers is filled
with solid sandstone down to the chunk bottom, with the floor's top cell at
`RT4_FLAT_Y` (default `RT4_BASE_Y`). The streamed map's edge and a down or
partial scene server therefore produce a superflat-style slab rather than
procedural peaks poking through the scene or holes in chunk sides.

The payload is the version-1 binary scene record implemented by
`crates/rt4-app/src/scene_export.rs` and parsed by
`src/common/bridge/scene_format.cpp`: an `R4SC` header followed by
length-prefixed `TERR`, `EDGE`, `ANGL`, `FLOR`, `LOCS`, `WALK`, `GEOM`, `STRS` and `ATMO`
sections.
Unknown sections are skippable. `WALK` carries one i32 `blockwalk` flag per loc
in LOCS order (older records omit it, in which case locs read as -1).
`TERR` carries the 104x104 tile grids for four
planes; `EDGE` carries the cache height lattice's final interpolation corner
row/column as little-endian i32 per plane: `heights[104][0..=104]` followed by
`heights[0..=104][104]` (older records omit it, in which case the importer
extrapolates). Optional `ANGL` stores one overlay rotation byte per tile in
plane, x, y order; older records use rotation zero. `GEOM` is always present and carries the decoded i16/i8 mesh
arrays without base64.
Optional `ATMO` contains a 13×13 x-major grid (`x * 13 + y`) of 8×8-tile
atmosphere slots. Each slot contains little-endian f32 ambient, u32 light RGB
and u32 fog RGB (2028 bytes total). Older records use neutral ambient
(`295 / 256`), white light and fog RGB `#C8C0A8`.

Zone exports are expensive (the exporter decodes all loc types/models/geometry
per zone), so `rt4-export-scene --serve`/`rt4-bridge` cache finished
`{status, payload}` responses per zone, deduplicating concurrent requests for
the same zone. The cache is bounded by total payload bytes with LRU eviction;
`RT4_SCENE_CACHE_MB` sets the budget (default 1024). Failed exports are never
cached.

## Voxel mapping

Upright doors and fence gates span their scaled model width, but occupy
only one row along the thinner horizontal axis, centered on the model
bounds. Upright doors stack wooden door pairs, with planks filling an
odd final layer. Fence gates stack to their scaled height whether
classified as a door or a wall. The floor above limits both stacks.
Trapdoors still fill one horizontal layer across their full footprint.
Wall-kind mesh cells are clipped to the loc's bounds along any axis the loc
spans at least one subtile (`replace_with_mesh_voxels`): a wall ending
exactly on a tile edge would otherwise spill its end into the neighbouring
voxel and narrow every doorway on its +x/north side. Thin axes keep
any-overlap sampling, so wall thickness is unchanged. Lumbridge castle's
anonymous, permanently open hallway door leaf (36842) is overridden to
`door`, and its floating door-jamb trim sliver (33886, `doorway_trim_loc`)
is skipped.

`src/common/bridge/voxelize_*.cpp` implements the terrain material mapping,
loc classification heuristics and barycentric mesh sampling originally
prototyped by the Python bridge — `voxelize.cpp` keeps the zone cache and
live overlay, `voxelize_classify.cpp` the loc kind classifier,
`voxelize_materials.cpp` the block-material helpers, `voxelize_terrain.cpp`
the floor-tile mapping, `voxelize_locs.cpp` the per-loc voxelizer and
`voxelize_mesh.cpp` the mesh sampling path. Each voxel in a shaped floor tile samples the
rotated overlay triangles and uses the overlay if at least half its samples
are covered. A culled overlay leaves only its own voxels open, preserving
the underlay portion of the tile. Level-0 underlay-only tiles additionally
chamfer 3-vs-1 material corners — RS gouraud-blends underlays rather than
shaping them, so where both edge neighbours share one different material the
corner's inner voxels take it (checkerboards and overlay tiles stay crisp).
For the same reason a level-0 shaped tile's underlay voxels take the material
of the nearest underlay-only neighbour tile instead of the tile's own underlay
(path borders carry the path's underlay, e.g. dirt beside stone terrain). After classification, ambient below 85% of
neutral selects darker wood and masonry variants; below 60% it selects dark oak
and deepslate. Terrain uses the tile's slot, and a loc uses its anchor tile's
slot. Grass, fluids, and foliage are unchanged. Ground decoration becomes foliage only for
plant names, known cache vegetation object ids (including dry grass whose
mesh color is brown), strongly green sparse geometry, or upright/sparse
meshes whose recolored cache faces are predominantly green. Mesh-face colors
are used because texture brightening can make green grass average gray or
brown. Named flowerbeds are plants despite the `bed` substring and use the
clustered `LARGE_BLUE_FLOWER` rather than furniture wool. Flat non-plant decor
keeps its color as carpet (earth tones brown),
except for session-registered external scatter blocks and walk-blocking locs:
a flat loc whose `blockwalk` blocks walking per the RS collision rule
(blockwalk != 0, and shape 22 only when blockwalk == 1) becomes a colliding
slab of its material color instead — names containing "trapdoor" become
`TRAPDOOR` — since carpet has no hitbox. Upper-level flat decor that is
itself the only walk surface (its plane's tile has no underlay/overlay, or a
culled color -1 overlay — e.g. the Lumbridge bridge deck, `walk_deck_slab`)
becomes a half-block heightfield of its own plane's corner heights
(`walk_deck_entries`): even half-steps emit a full block of the slab's
material (`full_variant`) and odd ones a bottom slab, so sloped decks stay
walk-smooth instead of stacking mesh-sampled slabs two rows deep. Because
the culled floor leaves no `floor_above` ceiling, `voxelize_scene_entries`
then clips every lower-plane loc's cells at or above each deck column's
lowest deck cell, so bridge arches and wall tops can't poke through the
walking surface. Finally `walk_ramp_stairs` converts full-cube column tops
of deck and level-0 surface-skin cells into bottom stairs where a column
rises exactly one block over a solid lower neighbour (built walk ramps such
as the Falador moat-bridge approach, loc 33501); plain terrain and isolated
bumps are never candidates. Level-0 ground decor whose mesh
donor is a full colliding cube (paved ramps such as object 23885 north of
Varrock square) is a terrain skin: `replace_with_mesh_voxels` drops its mesh
cells one row onto the terrain's own top cell (exact subtile contact)
instead of stacking a lip above it. Terrain rows everywhere come from
`terrain_row` (monotone half-up rounding), never `round_half_even`, so a
slope of at most one block per column can't produce a 2-high step. Cache object 3149
("Some small stones.") and the pebble/shard clutter objects
185/336/3614/3949/4343/5520/23100/24230 and
186/3615/3948/3950/4342/4344/5519/5521/23099/23101/24229/24231
become floor-mounted `STONE_BUTTON`s — one per loc, never expanded from the
source mesh — with the long axis alternating per tile. Dark loc colours
(brightness below 60) or a dark atmosphere tier use
`POLISHED_BLACKSTONE_BUTTON` instead. If solid scenery occupies the button's
preferred cell, it is nudged to a neighboring unblocked cell instead of
disappearing. The `RS_SMALL_STONES`/`RS_SMALL_PEBBLES`/`RS_STONE_SHARDS`
custom blocks remain registered but are unused for now. Object
24246 uses `RS_DEBRIS_SCATTER`. Leaf-litter objects
24325/24326/24327/24330/24331/24332 use `RS_LEAF_LITTER`, two pixel-thin
plates textured with the sparse leaf-litter tile rather than a solid brown
sheet. Low plank/beam debris objects 770/5601/23720/23721/31123/31124/37127/
38425/38426 use `RS_WOOD_DEBRIS`, a few thin spruce-plank pieces. These are
render-only non-colliding boxes inside each voxel cell, so they approximate
low ground clutter without blocking movement. Newspaper piles use light-gray
carpet as loose paper sheets. Raised architectural decor uses the wood/stone
material heuristic. That heuristic multiplies the exported vertex-tint and
dominant-texture averages to approximate the shader's visible modulation,
then classifies the visible hue as wood, stone, sand or a pale material.
Dark visible wood selects spruce or dark oak variants, and dark visible
masonry selects cobblestone or deepslate variants before the atmosphere
shading pass. Unnamed walls whose dominant cache texture is masonry
(`stone_texture` in voxelize_materials.cpp: rough fieldstone 72/83/104/105,
ruined stone 23, dressed stone 96/265) stay masonry regardless of their warm
shaded colour; fieldstone walls under building height (model height < 200,
e.g. the dry-stone field walls by the Mill Lane windmill) become stacked
stone wall blocks while building-height walls stay solid masonry.
Leafy trees split trunk and canopy from mesh-face material evidence — the
cache foliage textures (including the tropical and Tirannwn canopy textures),
green tints and dark canopy-shade faces — rather than letting the coarse
full-height heuristic trunk hide canopy surfaces; bark-only lower trunk cells
remain wood. Separate cache `Tropical leaves` locs are canopy too, and
tropical species use jungle wood/leaves rather than the unresolved-material
magenta fallback. Anonymous scenery also uses that product as vegetation
colour evidence. This marks the huge non-cuttable Lumbridge canopy (object
36704) as green foliage even though its pale vertex tints average grey. The
same visible-colour evidence keeps the separate dark brown trunk segments
under that canopy (objects 1133/1135/1138/1143) as dark wood rather than
letting their pale bark-texture average read as quartz.
When independently voxelized locs (including locs stitched across zone edges)
compete for one cell, collision-bearing RepGame blocks win over non-colliding
vegetation, carpet and water; equal-priority conflicts keep the existing merge
order, so structural walls are no longer cut off by short grass at their base.
Roof surfaces voxelize as slabs reshaped by `roof_stair_edges` into the
standard Minecraft roof look: each column's top cell whose highest
neighbouring column rises above it becomes a bottom-half stair facing
uphill, so rows of stairs form a continuous half-step slope ascending to
the ridge; ridges, flat eaves and flat interiors stay bottom slabs; and
roof cells buried under another roof cell in the same column become the
roof's solid material, sealing the half-gap in stacked tiers. Static roof
locs get the pass only once, on the zone-merged union of all of them: a
single-tile roof
piece run through it alone sees "open air" on every side where a
neighbouring loc continues the roof, so it would become a stair facing an
arbitrary seam direction and the union pass would never revisit it.
Dynamic roof locs and the live overlay have no union, so they still take
the pass per loc. Stair corner shapes derive live.
`eave_soffit_fill` then closes the open band where an eave overhangs a
recessed upper wall: under each column's lowest roof cell it fills down to
the column's own structure with the roof's solid material — capped at five
cells so post-supported canopies stay open.
Imported water carries RepGame's static-water marker, so river, pool and
waterfall voxels keep their authored shape instead of flowing when nearby
blocks change. It uses the same fixed scene-origin reference as the live bridge
(3170,3166 — putting RepGame world (0,0) on the Lumbridge home tile, RS
(3222,3218)) and the same default scale of two RepGame blocks per RuneScape
tile, so coordinates line up with the live Rust mirror. The offline-zone
request lattice stays separately anchored to the 8-tile cache zones at
(3168,3168).
`RT4_VOXEL_SCALE`, `RT4_VERTICAL_SCALE` and `RT4_BASE_Y` must match the Rust
mirror's `--scale`, `--vertical-scale` and `--base-y` values and are read once
at startup by `src/common/bridge/scene_client.cpp`. `RT4_FLAT_Y` (same file)
sets the fallback floor's top cell and defaults to `RT4_BASE_Y`.

Scene zones are decoded once and kept in a small worker-side LRU because many
62-block chunks overlap one 104-tile source zone. Generation writes the
normal halo-inclusive chunk cells.

A bridge launch keeps **no local world state at all**: `chunk_io_enabled`
stays off (the same gate multiplayer clients use), so no per-chunk record is
read or written — block edits, containers, timers and the mob/item/vehicle
sidecars are all session-only and anything the player or the sim changes
heals on the next load. With the live mirror (`REPGAME_2009SCAPE_LIVE` also
set — `RepGameState::bridge_mode`), `player.dat` is read and written only
for the logout position + view angles (via
`MapStorage::update_player_position`, which preserves an existing file's
other fields): inventory, game mode and settings start fresh every
session. A terrain-only launch (`REPGAME_2009SCAPE` alone, e.g.
`make linux-bridge-run`) keeps a normal local player: `player.dat` persists
and none of the survival-lock rules below apply. Local mob spawning is suppressed (`MobManager::bridge_mode` — set at init,
never from the MCP attach): the night spawner, the natural roll and
`MobManager::spawn` are gated off so mobs only arrive as `sync_mobs` remotes
from the agent.

Bridge mode (scene + live mirror) is locked to survival so the authoritative 2009scape hitpoints
can display on RepGame's heart row. The creative/survival toggle is inert
and `/gamemode creative` is refused, RepGame-side damage (fall, lava/fire,
drowning, mob hits and explosions) is disabled, `/kill` is disabled,
food/peaceful regeneration does not mutate health, and the Rust
mirror owns the value through the `sync_player_health` MCP tool. MCP writes
used for bridge maintenance do not consume the mirrored inventory, and the
MCP `teleport` needed for authoritative position corrections remains
available despite the visible survival mode.

In `2009scape-client-rs`, `rt4-bridge` is now the unified live daemon: cache
scene export, the headless client/live scene server, movement and clicks,
entities/items/effects, containers, chat and sparse dynamic-object diffs. Its
mirror does not bake or write static terrain; this streaming importer is the
static-terrain implementation.

## Live scene

`REPGAME_2009SCAPE_LIVE=unix:/path.sock` adds the live layer on top: it
connects to the unified `rt4-bridge` live-scene endpoint (backed by the
headless 2009scape client, not the cache exporter) and polls the current
area's scene record. The socket speaks the same framing as the zone protocol; the request
is `{u32 msg_len, u8 msg_type=2, u64 known_rev}`, the reply
`{u32 len, u8 status, u64 rev, payload}` — status 0 carries a fresh `R4SC`
record, 2 means the revision is unchanged. Locs in the live record carry the
shown varp/multi-loc state and server loc changes the static bake can't have.

Chunk generation always bakes the cache's dynamic locs into the static scene.
`bridge2009::live_tick` (called from the game tick) then diffs each record's
dynamic locs — the interactive/stateful set: interactive
locs, trees/stumps/doors/gates/rocks/fires and anything with chop/mine/
open/close options — against that baked baseline. Only deviations inside the
stable interior (12-subtile margin from the scene edge, where streaming
doesn't oscillate) become overlay cells and are written through
`World::write_bulk_cell` as ordinary world edits (ephemeral like everything
else under the bridge). A removed baked loc leaves a tombstone that restores
whatever the static zone's non-dynamic content generates there; a deviation
that returns to the cache state is dropped from the overlay. Chunk generation
reads the same overlay on top of the fully baked scene, so late-loading chunks
start in the current state and cache-identical live scenes do not rewrite the
world.

The overlay is in-memory and re-derived from the live scene each session. It
is single-player only, same as the MCP write path; bridge mode remains
eligible even though its visible game mode is locked to survival, because the
live scene is the authoritative external writer.

Neither chunk generation nor live apply blocks on the scene socket longer
than one request: `bridge2009::prefetch_zones` runs a persistent 3-thread
pool that fetches zones ahead (each terrain chunk prefetches its sibling
zones, and live apply prefetches whatever it still needs), and the fetched
scenes warm the decoded VoxelZone cache on the pool threads. Live apply only
uses the non-blocking `peek_zone`/`peek_voxel_zone` probes — a scene whose
covering zones aren't all cached yet is deferred (`LiveOverlay::deferred`)
and retried each tick instead of stalling the game thread; the
static restore-target lookups are also resolved before the overlay mutex so
terrain workers aren't stalled behind them. The decoded-scene LRU holds 24
zones and the VoxelZone LRU 48 (the rd=8 working set is ~36 zones).
