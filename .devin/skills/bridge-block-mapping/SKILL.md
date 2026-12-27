---
name: bridge-block-mapping
description: Add or adjust how the 2009scape bridge maps cache terrain and locs (scenery objects) to RepGame blocks — the classify -> kind -> material -> mesh pipeline in src/common/bridge/voxelize_*.cpp, how to identify the offending loc, pick the narrowest lever, lock it with a test_bridge_scene check, and verify visually. Use when a bridged area shows the wrong block, magenta wool, missing/extra scenery, or a new RS object needs a dedicated block.
---

# 2009scape bridge block mapping

Reference: `docs/CONTROL.md` ("Voxel mapping") describes the current
behaviour in prose; keep it in sync with every mapping change (Doc upkeep).
For runtime testing/coordinates see the `repgame-bridge-testing` skill.

## Where the mapping lives

All cache -> block mapping is C++ under `src/common/bridge/` (namespace
`bridge2009`), split across `voxelize_classify.cpp` (loc kind classifier),
`voxelize_materials.cpp` (block-material helpers), `voxelize_locs.cpp`
(per-loc voxelizer + merge passes), `voxelize_mesh.cpp` (cache-mesh
sampling), `voxelize_terrain.cpp` (floor tiles), and `voxelize.cpp` (zone
cache, live overlay, chunk generation). The Rust side (`2009scape-client-rs`) only exports
the scene (`crates/rt4-app/src/scene_export.rs`, `R4SC` record) and never
picks blocks. The old `tools/repgame_bridge.py` no longer exists — comments
saying "port of the Python bridge" are historical; the C++ is the source of
truth. (Items/equipment/NPC names are a *different* mapping, in Rust:
`crates/rt4-app/src/repgame_mirror/mapping.rs` — `repgame_item_name`,
`repgame_worn_item_name`, `npc_repgame_type`.)

Inputs per loc (`SceneLoc`, parsed in `scene_format.cpp`): `id`, `type_id`,
`name`, `options()`, `shape` (RS loc shape: 0-9 walls, 10/11 scenery,
12-21 roofs, 22 ground decor), `rotation`, `level`, `tile_x/tile_y`,
`min_bounds/max_bounds` (renderer bounds, 128 units = 1 tile), `color`
(mean RGB, -1 = unknown), `tex` (dominant cache texture id), `tex_color`,
`fill` (mesh fill %, -1 = unknown), `blockwalk`, `interactive`, `geometry`
(index into `scene.geometry_models`, NOT the cache model id).

## Pipeline (per loc, `voxelize_scene_entries`)

1. **Kind** — `classify_voxel_loc_impl` (voxelize_classify.cpp): the `overrides` id table first
   (`type_id`, then `id`), then `classify_loc_base` (options -> name
   substrings/tokens -> shape fallbacks; **order is significant**, specific
   checks come before broad ones), then anonymous (`"null"`) shape-10/11
   scenery falls back to colour/dimension heuristics. Result is a string
   kind: `tree rock wall roof door chest water_feature lava light anvil
   bookcase storage pillar net armour metalwork animal hole post plant crop
   ground_decor decor treasure furniture fire altar bones stairs generic`.
2. **Heuristic cells** — `loc_entries` (voxelize_locs.cpp) switches on the
   kind and writes cells through `LocVoxelizer::cell` with a material from
   a per-kind helper (voxelize_materials.cpp):
   `tree_blocks`, `ore_block`/`resource_block`/`natural_rock_block`,
   `wall_block`, `decor_block`, `plant_block`,
   `ground_decor_block_impl`, `material_by_color` (generic
   wood/stone/sand/pale chooser), plus inline name checks for
   door/storage/light/crop/fire/furniture/stairs. `generic` (unclassified)
   becomes a **MAGENTA_WOOL** box — magenta always means "unmapped kind or
   unresolved material", never a deliberate choice.
3. **Atmosphere shading** — `shade()` = `darken_block_for_atmosphere`
   (voxelize_materials.cpp):
   dark areas swap wood/stone to darker variants. Add new variant rows there
   if you introduce a material that should darken.
4. **Mesh replacement** — `replace_with_mesh_voxels` (voxelize_mesh.cpp) for kinds in
   `mesh_direct_kind` (wall roof rock decor furniture pillar ground_decor
   generic tree): the heuristic only supplies the *block* (the most common
   heuristic state becomes the donor), the cache mesh supplies the *shape*.
   So for these kinds, changing the block = change the heuristic material;
   changing the shape = mesh sampling, not `loc_entries` geometry. Trees
   split leaf vs trunk per cell from mesh face styles
   (`tree_mesh_leaf_weight`). Stone-button locs skip this on purpose.
5. **Post passes** — `thin_short_grass` (voxelize.cpp), `roof_stair_edges` (+
   `eave_soffit_fill`, both voxelize_locs.cpp) on the merged static roof union, door maps merged
   last, deferred ground-stone nudging.
6. **Merge** — `merge_entry` by `entry_priority` (both voxelize.cpp): collision-bearing blocks
   (2) beat non-colliding (1); ties keep later-wins order. If your new block
   vanishes where it overlaps a wall, this is why.
7. **Variants** — `slab_variant`, `stair_variant`, `roof_fill_block`
   (voxelize_materials.cpp), `entry_rotation` (voxelize_locs.cpp; which blocks get RS yaw). A new material used on roofs,
   slabs or rotated blocks needs rows in these tables too.

Terrain (not locs; all voxelize_terrain.cpp): `terrain_surface` -> `overlay_block`/`underlay_block`
-> `surface_block` (level 0) / `floor_block` (upper floors) from the floor
type's RGB; `soil_block` for the band below; `underlay_corner_chamfer` for
3-vs-1 corners.

`dynamic_loc` (voxelize_classify.cpp) decides static bake vs live-overlay (trees, doors, rocks,
fires, interactive...). Mapping changes apply to both; the live overlay
uses the same `loc_entries` path.

## Approach — narrowest lever first

1. **Identify the exact loc** before touching code. Convert the RepGame
   position to an RS tile (scale = `RT4_VOXEL_SCALE`; `make linux-bridge-run`
   uses RepGame's default of **2**, as does `run_repgame_bridge.sh`):
   `rsX = x/scale + 2860`, `rsY = 3276 - z/scale`
   (`rs_tile_x_from_world_x` / `rs_tile_y_from_world_z` in
   `scene_client.cpp`). Export the zone and read the loc's fields:
   ```sh
   # zone index: zone_index_for_tile_x/y in scene_client.cpp
   cd ~/Software/2009scape-client-rs
   ./target/release/rt4-export-scene <zoneX>,<zoneY> /tmp/repgame/zone.json --geometry
   ```
   Find the loc by `tile` (zone-local; origin = `(zone-6)*8`) and note
   `id`, `type_id`, `name`, `options`, `shape`, `color`, `tex`,
   `tex_color`, `fill`, `min`/`max`, `blockwalk`. Probe a 3x3/5x5
   neighbourhood — mesh bounds shift voxels by a block or more. Then run the
   fields through `classify_voxel_loc` mentally (or in a test) to see which
   rule fired.
2. **Choose the lever** (prefer the top of this list):
   - One specific object, generic name (`"null"`) -> id-keyed: the
     `overrides` kind table in `classify_voxel_loc_impl`, or an id set
     like `stone_button_loc` / `vegetation_object_id_one` /
     `resource_block` / the `loc_object_in` lists in
     `ground_decor_block_impl`. Match both `id` and `type_id`
     (`loc_object_in` does) — multi-locs and recolors differ.
   - A named family (all "X tree", all "Y wall") -> a name rule in the
     kind's material helper (`wall_block`, `decor_block`, `plant_block`,
     `tree_blocks`...). Use `has_token`/`has_any_token` for short words
     (`"ore"`, `"hop"`) so they don't match inside other words; `contains`
     for distinctive phrases.
   - Wrong *kind* (a bench classified as wall) -> a rule in
     `classify_loc_base`, placed **before** the broader rule that currently
     wins. Never reorder existing rules casually; each guards a past
     regression.
   - Wrong colour/material family across many anonymous locs -> the
     threshold helpers (`material_by_color`, `greenish`,
     `vegetation_green`, `earth_tone`, `carpet_by_color`,
     `surface_block`) or texture evidence (`stone_texture`). These are
     global: expect side effects elsewhere and check several areas.
   - Wrong shape/height with the right block -> mesh path
     (`replace_with_mesh_voxels`, `sample_mesh_model`) or the per-kind
     heights/caps in `loc_entries` — only when the kind isn't mesh-direct.
3. **Prefer evidence over names** when names are `"null"`: texture id
   (`tex`), mesh face colours (`vegetation_geometry_green`), `fill`,
   bounds and `blockwalk` are more reliable than mean `color`, which
   texture brightening and shading distort.
4. **New look needed?** Use an existing vanilla block if one is close.
   **Never add a custom block (content-pipeline or runtime external)
   without repkap11's explicit permission** — stop and ask first, proposing
   the closest existing block as the alternative. With permission, a
   genuinely new block either goes through the content pipeline
   (`add-content` skill — persistent id, never renumber) or, for
   bridge-only clutter, a runtime external block like
   `register_scatter_block` (key `2009scape:<name>`, custom shape in the
   `BLOCK_CUSTOM_SHAPE_*` set). Register it from `register_dynamic_content`
   so ids are stable before chunk generation.
5. **Collision matters**: carpets/plants/scatter blocks have no hitbox;
   walk-blocking flat locs must become slabs (`loc_blocks_walk`). Check
   `collides_with_player` of whatever you map to.

## Lock it with a test

Add cases to `src/common/tests/test_bridge_scene.cpp` (`test_bridge_scene`)
using the real field values from the exported zone — build a `SceneLoc`,
then assert with `check(...)` on `classify_voxel_loc(loc)`,
`ground_decor_block_id(loc, model, walk_surface)`, or count block ids in
`voxelize_loc_entries(scene, loc, entries)`. Add a negative check too
(e.g. "golden railing never sandstone") so the rule can't silently widen.
Comment the place/object id the case comes from, like existing cases.

```sh
make linux_debug && make tests TESTS="bridge_scene"
```

## Verify visually

1. `make linux`, then `make linux-bridge-run` (cache-only, no login — it
   cargo-builds `rt4-export-scene` and launches RepGame with the scene-server
   env vars). No local world state
   is kept, so the remapped scene appears on the next launch — no world
   wipe needed. The scene server caches zone exports, but those are
   cache-derived payloads; mapping changes are RepGame-side and need only
   a RepGame restart.
2. Fly to the converted coordinates and compare against the RS client
   (or `rt4-app` screenshot) of the same spot. For repeatable views and
   `get_blocks` probes see `repgame-bridge-testing` (`REPGAME_SCRIPT`
   camera, `/mcp on`, `rep-dbg shot --env REPGAME_RENDER_DISTANCE=2`).
3. Spot-check one or two *other* areas that use the same helper if you
   changed a threshold or a `classify_loc_base` rule (Varrock, Lumbridge,
   Draynor, a desert/Tirannwn zone cover most material families).
4. Update `docs/CONTROL.md` "Voxel mapping" with the new rule (point at the
   function/object ids rather than restating long lists).
