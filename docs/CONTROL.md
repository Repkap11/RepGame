# 2009scape streaming bridge

`REPGAME_2009SCAPE=unix:/path.sock` switches terrain generation to the
2009scape cache streaming bridge on Linux. Start the exporter daemon from a
`2009scape-client-rs` checkout, then start RepGame with the same socket:

```sh
cargo build --release -p rt4-app --bin rt4-export-scene
./target/release/rt4-export-scene --serve unix:/tmp/r4scene.sock
REPGAME_2009SCAPE=unix:/tmp/r4scene.sock ./out/linux/release/RepGame World1 localhost
```

The daemon reads only the local disk cache (`RT4_CACHE_DIR`, defaulting to
the checkout's `cache/`); no 2009scape client or server is needed. It logs
the cache directory at startup because a stale cache produces stale world
geometry.

## Socket protocol

Requests and responses are length-prefixed little-endian records. The client
sends `{u32 msg_len, u8 msg_type=1, i32 zone_x, i32 zone_y}` for one cache
zone. The server replies `{u32 msg_len, u8 status, payload}`; status 0 is a
scene record and status 1 means the zone is unavailable. A connect failure
or unavailable zone makes the affected RepGame chunks use normal procedural
mapgen instead, so the world still loads.

The payload is the version-1 binary scene record implemented by
`crates/rt4-app/src/bin/rt4-export-scene.rs` and parsed by
`src/common/bridge/scene_format.cpp`: an `R4SC` header followed by
length-prefixed `TERR`, `FLOR`, `LOCS`, `GEOM` and `STRS` sections. Unknown
sections are skippable. `TERR` carries the 104x104 tile grids for four
planes; the importer extrapolates the final interpolation corner. `GEOM` is
always present and carries the decoded i16/i8 mesh arrays without base64.

## Voxel mapping

`src/common/bridge/voxelize.cpp` implements the terrain material mapping,
loc classification heuristics and barycentric mesh sampling originally
prototyped by the Python bridge. Earth-toned ground decoration voxelizes as
brown carpet instead of foliage so flat dirt patches remain low ground detail.
Imported water carries RepGame's static-water marker, so river, pool and
waterfall voxels keep their authored shape instead of flowing when nearby
blocks change. It uses the same fixed scene-origin reference as the live Python bridge
(2808,3224) and the same default scale of two RepGame blocks per RuneScape
tile, so coordinates line up with the live mirror and legacy baked worlds.
`RT4_VOXEL_SCALE`, `RT4_VERTICAL_SCALE` and `RT4_BASE_Y` must match the Python
mirror's `--scale`, `--vertical-scale` and `--base-y` values and are read once
at startup by `src/common/bridge/scene_client.cpp`.

Scene zones are decoded once and kept in a small worker-side LRU because many
62-block chunks overlap one 104-tile source zone. Generation writes the
normal halo-inclusive chunk cells, then `Chunk::load_terrain` proceeds to the
ordinary saved-edit overlay. Player edits therefore persist in `world.db`
exactly as they do over procedural terrain.

In `2009scape-client-rs`, `tools/repgame_bridge.py` is now only the live
control/state mirror: movement and clicks, entities/items/effects, containers,
chat and sparse dynamic-object diffs. It does not bake or write static terrain;
this streaming importer is the static-terrain implementation.
