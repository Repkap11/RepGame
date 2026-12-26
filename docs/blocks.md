# Blocks & textures (data-driven)

Block definitions live one JSON file per `BlockID` in `data/blocks/<name>.json`.
`id` is the persisted/network block id — never renumber; `LAST_BLOCK_ID` is
2047 (the maximum `BlockCell` can hold via `BLOCK_CELL_ID_MASK`). Ids may
contain gaps — `block_id_defined()`/`BLOCK_DEFINED_BITS` reports which ids
have a file; undefined ids get the C++ defaults (`is_pickable=false`, all
faces `TEX_AIR`) so creative skips them. **Id 1249 is permanently reserved**:
it was the empty-slot sentinel in pre-2047 saves and the importer fails if
any file claims it; load paths map it to empty (`save_slot_id_is_empty`) /
`AIR` (`save_chunk_block_id`). Removing a block frees its id for reuse — old
saves holding a removed id get the AIR/empty migration paths, but only while
the id stays undefined: once a new def claims it, those cells become the new
block, so reuse freed ids only for defs that never reached real saves. Ids
1920-2046 are reserved for session-scoped external blocks
(`include/common/external_content.hpp`) and the importer rejects data files in
that range; those rows stay undefined in `BLOCK_DEFINED_BITS`, are registered
at runtime before terrain meshing, and are not persistent or portable vanilla
content. External blocks may select one of the render-only
`BLOCK_CUSTOM_SHAPE_*` multi-box templates (`custom_shape_boxes`); the def
scale remains the fallback pick shape and should stay non-full so these cells
never merge away their extra boxes. The 16 stub `*_candle_cake` ids freed in 2026-11 are the current
reuse pool:
603, 619, 679, 695, 714, 739, 834, 903, 1013,
1046, 1368, 1389 (428 is `END_PORTAL_FRAME_EYE`) — claim one of them in a
new `"id"` before taking from the top of the range. (The file name
must equal the lowercased `name`.) Face keys in `"textures"`: `all`, `side`,
`top`, `bottom`, `left`, `right`, `front`, `back` (specific beats `side` beats
`all`, mapped to the `FACE_*` constants); `"icon"` names the non-isometric
inventory texture and implies `icon_is_isometric=false`. Remaining keys are
snake_case `Block` fields — unknown keys are a hard error; fields equal to the
defaults are omitted. `"aliases"` lists extra enum names for the same id.

`scale`/`offset`/`tex_offset` are the sub-block geometry trio, in pixels
(0-16): `scale`/`offset` place the block's quads inside the cell (pick box,
selection outline and collision all derive from them) and the quads sample
the tile window `[-tex_offset, -tex_offset + scale]` per axis. For a sprite
drawn at a fixed position in the tile (torches, flowers, crops) that means
`tex_offset = -offset` — the quad samples the texels it covers. Leaving
`tex_offset` at 0 samples the tile corner instead and visibly crops the
sprite. Deviations are deliberate artistic alignment (slabs sample the
middle rows, buttons/heads centre their sprite) — set the values from the
sprite's opaque bounding box for cross-quad blocks.

That window is in *sampled space*: `loadTexture` mirrors every tile in X
at GL upload, so sampled column `c` is PNG column `15 - c` (the cube
texcoords and face-rotation remap are all authored for the flipped tile,
so the flip is load-bearing — don't remove it). `extract` rect fields are
PNG space by default; `"mirror": true` on a rect reinterprets `to` in
sampled space for strips/bands that must land on an exact sampled column.
The importer recomputes each face's sampled window and warns when a
window-filling solid strip is shifted so it clips one edge while leaving
empty margin on the other — the signature of `to`/`tex_offset` written in
the wrong space. Narrow organic sprites and art deliberately offset
inside (or wider than) its window are ignored.

Texture layers are independent `TextureID`s. `data/textures/<name>.png` holds
repo-authored 16x16 tiles; `data/textures.json` carries per-texture metadata:

- `source` — override image source. `textures/...` paths are relative to the
  Bedrock resource pack root (extensionless, `.png`/`.tga` auto-detected);
  plain names try `data/textures/`, `textures/blocks/*.png|tga`, then
  `textures/items/`.
- `frame` — index into a vertically stacked flipbook (default 0); the crop
  must be 16x16 after framing.
- `tint` — `"#rrggbb"` multiplied into RGB only (alpha preserved).
- `alpha` — `0..255` written into every nonzero-alpha pixel (transparent
  pixels stay 0). For Bedrock sources that are opaque where our tile was
  translucent (e.g. `water_still` vs `water`).
- `overlay` — `{source, tint?, frame?}`: a second tile alpha-composited over
  the processed base, e.g. `grass_side_carried` is Bedrock `dirt` plus the
  grayscale `grass_side` fringe tinted to the legacy green. The tint applies
  to the overlay only.
- `extract` — `{from: [x,y], size: [w,h], to: [x,y]}`: blit a rect of the
  resolved tile onto a fresh transparent tile. Torch top/bottom faces sample
  the window that tracks the cuboid's x/z position (cols/rows 7-8 for the
  2-wide stick), not the spot the sprite paints the cap or base — `torch_top`
  is Bedrock `torch_on` with the cap rect (rows 6-7) copied to the sampled
  window (rows 7-8), `torch_bottom` likewise with the stick end (rows
  13-14). `data/textures/redstone_torch_on.png` is the Java-edition tile on
  purpose: Java paints the lit jewel's visible 2-column core pink/red, while
  Bedrock's clipped core is plain yellow-white and reads as a normal torch.
  `redstone_torch_glow` (`keep`) is the solid fd0000 tile for the lit
  torch's inward-facing 3x3x3 glow shell (Java's `template_redstone_torch`),
  emitted in `chunk_mesh.cpp` with the `BLOCK_COORDS_INSIDE_OUT |
  BLOCK_COORDS_HALF_PIXEL` `face_shift` flags — INSIDE_OUT mirrors the unit
  cube so every quad faces inward (back-face culling leaves the far walls),
  HALF_PIXEL makes scale/offset/tex_offset 1/32-block units instead of
  1/16. A rect may set `"mirror": true` to write `to` in sampled space
  (see the X-flip note under `scale`/`offset`/`tex_offset`): the rect's
  content is flipped and pasted at `16 - to.x - size.x`, so the tile as
  sampled shows it at `[to.x, to.x + size.x)` in authored order —
  `chain_block` uses it to park Bedrock's 3px chain strip on sampled
  cols 6-8, the window the `Flowers` cross quads cover for a
  `scale [3,16,3]`/`offset [6,0,6]` box. The two cross quads sample
  different face slots — the first diagonal reads `textures[FACE_BACK]`,
  the second `textures[FACE_FRONT]` — so a def can give each plane its
  own tile: chains override `"front"` with the `*_block_2` tiles
  (Bedrock's `chain2`-family strip, offset so the two planes' links
  interlock instead of overlapping).
- `random_rotate` — tile participates in per-block random rotation. Used by
  dirt, grass top, snow and all leaf tiles.
- `flip` — whole-tile transform applied last: `"x"` mirrors left-right,
  `"y"` flips top-bottom, `"transpose"` swaps the axes, `"90"`/`"270"`
  rotate a quarter turn (the vertical observer lateral tiles use them),
  `"180"` rotates a
  half turn (the repeater top tiles use it — Bedrock's groove runs toward
  the fixed-torch end while ours must run under the movable torch). Use
  when a face's
  baked quad winding samples a directional tile backwards or on the wrong
  axis — the left flank's u runs opposite the right's (`vd_data_solid`),
  so the bed's side profile needs a `flip:"x"` variant on `left`, and its
  `bed_head_top` needs `"transpose"` to move the pillow band from the x
  edge to the head edge.
- `keep` — pack even when no block references it (e.g. `player_selection`).
- `animated` — the source is a vertically stacked flipbook strip; every
  playback position becomes its own atlas layer and the terrain fragment
  shader steps frames on `u_Time` (docs/rendering.md). Mutually exclusive
  with `frame` and `random_rotate`. Playback rate/order come from the
  matching entry in Bedrock's `textures/flipbook_textures.json` — looked up
  by `atlas_tile` == texture name, else by `flipbook_texture` == `source`;
  an entry's omitted `ticks_per_frame` means the Bedrock default of 1.
- `ticks` — ticks per playback frame at 20 ticks/s for an `animated`
  texture. Overrides the flipbook entry; required when the texture has no
  flipbook entry at all (it then plays the strip top-to-bottom).
- `frames` — explicit playback order (a list of strip frame indices, like
  Java's .mcmeta `frames`) for an `animated` texture, overriding the
  flipbook entry's own order. `lava_still` uses it to ping-pong
  frames 0-19 then back down to 1 instead of cycling all 32.
- `blend` — for an `animated` texture, crossfade toward the next frame
  across each frame's display time (Java .mcmeta `interpolate`) instead of
  hard-stepping; wraps last frame back to first. For sparse strips like
  magma/sculk whose few frames would visibly jump.

`make bedrock_samples_build` clones Mojang's bedrock-samples (pinned
`BEDROCK_SAMPLES_TAG`) into `bedrock-samples/` (git-ignored);
`make blocks-import` runs `tools/blocks_import.py` with
`BEDROCK_SAMPLES=bedrock-samples/resource_pack` and regenerates the committed
outputs (idempotent/deterministic — a dirty diff after rerun is a bug;
outputs are only rewritten when their content changes, so a field-only JSON
edit rebuilds just the `.inc` TU that consumes it, not the `*_ids_gen.hpp`
includers):

- `include/common/block_ids_gen.hpp` — `BlockID` enum, explicit values + aliases
- `include/common/texture_ids_gen.hpp` — `#define`-only `TEX_<NAME>` layer ids
  (safe for the shader preprocessor; compare as `uint(TEX_*)` in GLSL), plus
  `TEXTURE_COUNT`, `TEXTURE_ROTATABLE_COUNT`, `TEXTURE_ANIM_BASE`,
  `TEXTURE_ANIM_COUNT`, `BLOCK_TEXTURE_ATLAS_ROWS`
- `include/common/texture_anim_gen.hpp` — `TEX_ANIM_TABLE`, one `uvec4`
  per animated span layer `{span_first_layer, playback_len,
  ticks_per_frame, blend}` (GLSL-only; indexed by
  `layer - TEXTURE_ANIM_BASE`)
- `src/common/block_definitions_gen.inc` — all 6 `textures[]` + `icon_texture`
  per block plus non-default fields
- `src/common/block_names_gen.inc` / `src/common/texture_names_gen.inc` —
  per-id name tables backing `block_definition_get_name` / `texture_name`
  (nullptr for undefined ids)
- `bitmaps/blocks.png` — 24-column atlas, layer `i` at col `i%24`, row `i/24`

Layer order is deterministic: `random_rotate` textures first (name-sorted),
then the rest name-sorted, then every `animated` texture's playback frames
contiguous per texture (name-sorted) — so the vertex shader tests
`texture_id < uint(TEXTURE_ROTATABLE_COUNT)` and the fragment shader tests
`id >= TEXTURE_ANIM_BASE`. Animated layers never dedup (the span must stay
contiguous); a block references the base name — playback frame 0 — so
non-terrain consumers (items, held blocks, icons) show the static first
frame. Adding a block = add `data/blocks/foo.json` (+ tile under
`data/textures/` or a `source` in `textures.json`), `make blocks-import`,
rebuild. `make mobs-import` similarly regenerates `mob_models_gen.hpp` +
`mobs.png` from `tools/mobs_manifest.txt` (see `docs/mobs.md`). For scripting,
`BLOCKS_IMPORT_DATA_DIR` / `BLOCKS_IMPORT_OUT_DIR` redirect the importer's
input/output (used for testing against a copy of `data/`). `TEXTURE_COUNT`
must stay ≤ 2048 (GLES3 guarantees far fewer layers; the importer enforces
it).

New blocks get their property set by render class, copied from a template
block rather than hand-tuned: opaque cubes use the defaults; binary-cutout
tiles copy `GLASS`/leaves (see-through, `should_draw_*` off);
partial-alpha tiles copy a translucent template like `GLASS_LIGHT_BLUE`;
cross-quad plants copy the `Flowers` render template. Unrenderable shapes
(banners, rails...) are placeholder full cubes
until a render class exists for them — see `data/shapes.json` below for the
workaround. Panes (`GLASS_PANE`, every `*_STAINED_GLASS_PANE`) sidestep a
shape entry with the `scale [16,16,2]`/`offset [0,0,7]` thin plate plus
`rotate_on_placement` — no neighbour connection, the wide front/back
faces take the `glass*` tile and the four edges take `glass_pane_top*`.
Their `hides_self [true,true,false]` + `hides_self_same_rot` culls the
thin x/y edge faces against a same-id neighbour whose yaw matches mod
180 (rotation parity — `GPUBlockDef.hides_self` mode 2 in
mesh_vis_logic.hpp), so coplanar panes read as one sheet while a
perpendicular neighbour keeps its edge cap. The def plate is thin in z,
which reads edge-on in the held pose, so the item icon draws it yawed 90 —
`block_icon_yaw`/`block_icon_boxes` emit the plate thin in x like the
fence/bars icon boxes, `block_icon_face` remaps the face textures and
`block_icon_tex_offset` the tex_offset windows the way a placed yaw-1
pane samples them (the mesh shader swaps face_shift components under
rotation; the icon paths take the already-rotated box and must yaw the
vector themselves). Default
hardness is 1.5. Light emitters set `emits_light` and mirror the torch-style
flags (`no_light`, `casts_shadow:false`); see existing `data/blocks/*.json`
for the emitted levels. A block that should emit only while powered names
its lit form in `"lit_variant"` (a block ref, validated to exist and emit
light) — `redstone_lamp.json` → `LIT_REDSTONE_LAMP`; the light engine reads
the variant's `emits_light` while the cell's powered bit is set.

`"mineable"` (optional, `"pickaxe"`/`"axe"`/`"shovel"`/`"shears"`/`"none"`)
sets the tool family that speeds up survival mining of the block
(`Block::mineable`, `MINEABLE_*`). When absent the importer derives it from
the block name via the ordered `MINEABLE_RULES` substring table in
`tools/blocks_import.py` — first match wins — so `<SPECIES>_*` families land
on axe, stone/mineral/metal names on pickaxe, dirt/sand/powder on shovel
and leaves/wool/vines on shears; everything unmatched (plants, decorations,
unbreakables) stays none. Only set the key when the heuristic is wrong.

`"climbable": true` (ladder) makes the block's whole cell act as a
ladder for the player: while the body AABB overlaps it, forward input or
jump ascends, sneak hangs, and descent is capped — see `docs/player.md`
movement physics and `Collision::on_climbable`. Independent of
`collides_with_player`: ladders stay non-colliding thin slabs.

`"bounciness"` (slime, 0.8) is the restitution movers get when they land
on the block: the incoming vertical speed reflects at
`incoming * bounciness` instead of stopping (`Collision::bounce_speed`,
gated by `BOUNCE_MIN_SPEED` so hops die out at rest), probed through
`Collision::landing_bounciness` (supporting cell under the footprint —
center, falling back to the corners). Players, mobs, dropped items and
block bodies bounce off slime tops; arrows and ender pearls reflect off
any slime face and stick/land once slow. MC rules apply to the player:
no fall damage on slime, and sneaking lands without bouncing
(docs/player.md). 0 (default) means no bounce.

`"is_solid": true` (slime) forces redstone solidity on for a block the
derive would call non-solid — `is_solid` normally requires a colliding,
opaque, full cube (docs/redstone.md), but slime stays `is_seethrough`
translucent while still holding strong and weak power, gating dust's
diagonal edges like an opaque block, and feeding repeaters.

`"is_scaffolding": true` (scaffolding) bundles the scaffold mechanics.
Rendering emits the frame model per cell — `scaffolding_boxes`: a 16x2x16
platform plate at the cell top (its underside samples the woven top tile
too — the interior looks up at mesh, not the sparse bottom rim), four
2x16x2 corner legs, and a bottom lattice plate only where the cell below
is neither scaffolding nor a face-covering block (seams between adjacent
frames are dropped through
`skip_faces`/`nmask` like the fence rail culls; the block is excluded
from merged-run meshing like fences/bamboo). The same nmask feeds ray
picking (`scaffolding_pick_boxes`) — the frame boxes are the pick shape,
so rays through the interior reach the blocks behind; while holding
scaffolding, four zero-thickness pick panels cover the lateral cell
faces so the whole side is clickable. The item icon (`block_icon_boxes`)
passes the covered-below bit so it draws the bare frame — plate and
legs without the base lattice. Collision is the MC model:
`block_collision_boxes_for_state`
returns only the 2px platform lip at the cell top, and the move scans skip
it for a mover whose feet are below the lip top
(`scaffold_box_active` in collision.cpp) — so the frame interior is
enterable, the platform is standable, and sneaking never sinks through
the lip (sneak still slides down inside the open frame, docs/player.md).
Support is MC Java's distance rule: `scaffolding_supported`
(BlockNextToChangeEvent.cpp) 0-1 BFS's the scaffold graph — descending a
column is free, each horizontal hop costs 1 — and the cell survives while
a column resting on a colliding non-scaffold block is reachable within
`SCAFFOLDING_MAX_DISTANCE` steps; the generic neighbor-update kill
path then cascades the pop through the structure. Placement is never
rejected on support: `player_placement_valid` always accepts scaffolding
in a placeable cell, and an unsupported write releases as a falling body
(`PlayerBlockPlacedEvent`, docs/entities.md) that drops to the ground and
lands as a new grounded column base — an over-extended arm can keep
growing. Scaffolding is also
`climbable`, with its own hang/descend feel (docs/player.md), and clicking
a scaffold while holding scaffolding redirects by the face hit
(repgame_scaffold_place_target — MC's use-on redirect): the target is the
first non-scaffold cell walking UP from the clicked cell on a side or
bottom face (the column's top), or walking in the player's horizontal
facing direction on the top face — the walk skips connected scaffold
cells, so a top click anywhere on a beam extends its end; sneaking places
against the exact face hit.

`blocks_light_down` (derived, no JSON key): bottom-aligned partial blocks —
casts_shadow, opaque, scale.x/z=16, offset 0, scale.y<16, e.g. bottom slabs
and grass path. The post-pass clears `casts_shadow` (cell holds light,
lit from above/sides) while light.cpp never spreads light downward from it
and the skylight column fill stops at it — slab roofs shade but path tops
next to full blocks aren't dark. Floor cells also get a bit in
`ChunkLight::shade_mask` (sibling of `air_mask`): the light
texture's A channel is 0 for them, and chunk_fragment re-darkens the
ground layer a floor sits in — the old opaque-cell contact shadow —
while wall faces beside it stay undarkened.

The creative menu lists `CREATIVE_BLOCKS` from
`include/common/creative_order_gen.hpp`, computed by the importer. Pickable
blocks are deduped by visual signature (6 face textures + icon +
icon_is_isometric + scale/offset/tex_offset + render_order): each identical
group contributes one representative (prefer the block named after its
material, then the lowest shape rank, then a pre-import id from
`data/kept_block_ids.txt`, then lowest id); hidden duplicates stay real,
placeable blocks. `"creative": true|false` in a block JSON forces listing
on/off. Double-slab blocks (`DOUBLE` + `SLAB` in the name — the Bedrock
top-half states and the legacy `DOUBLE_STONE_SLAB*` variants) are never
listed unless forced on. The list is grouped by material — the name minus `STRIPPED_`/`WAXED_`
prefixes and one shape suffix, with dye-coloured blocks grouped into colour
families (WOOL, CONCRETE, STAINED_GLASS, ...) sorted in dye order.

A block JSON may set `"shape": "<name>"` (defined in `data/shapes.json`,
three kinds). **Mask shapes** (banner) are for silhouettes we can't
render: the importer
replaces the 4 side faces with generated `<face_tex>__<shape>` tiles — the
resolved source tile with the mask's `.` pixels cut to transparent black —
and applies the shared `cutout` property set (see-through, no light
blocking, no shadow). Top/bottom keep the plain material texture.
**Model shapes** (fence, fence_gate, wall, bars, stairs) have real multi-box geometry: the
importer applies the `cutout` set plus the entry's own properties
(`is_fence`, `is_wall`, `is_bars`, `is_stairs`, `scale`, `offset`, ...) and keeps the block's
plain textures; the entry's optional `"icon_mask"` grid cuts a generated
`<side_tex>__<shape>`
tile used as the flat inventory icon (`icon_is_isometric=false`) — stairs,
fences and gates don't use it, they draw real multi-box isometric icons
instead (`block_icon_boxes`), and buttons draw one centered box there too.
**Template shapes** (slab, button, pressure_plate, carpet, trapdoor,
standing_sign, wall_sign, hanging_sign) copy
geometry (`scale`/`offset`/`tex_offset`) plus behaviour properties
(`is_button`, `is_pressure_plate`, `collides_with_player`, ...) from a named
kept block via `"template"`; `"drop"` removes copied keys and other entry
keys override the template but not the block's own JSON. Textures always
stay the block's own. Button and pressure-plate icons are isometric like
the models: `button_icon_boxes` draws a centered 6x4x4 box (MC's
button_inventory model — the def box sits against the mount face, wrong
for the item), while plates and trapdoors fall back to their own def
boxes (14x2x14 and 16x3x16). Carpets template off SPRUCE_PRESSURE_PLATE
too but keep a flat icon through the entry's `"icon_is_isometric": false`
override.

End portal frames (`is_end_portal_frame`) are another multi-box model:
`end_portal_frame_boxes` emits the 16x13x16 base plus, only when the cell's
`display_id` is `END_PORTAL_FRAME_EYE`, an 8x3x8 eye cube centred on top
(pixel rows 13-16). The def geometry stays the empty-frame box, so the
creative item icon is the base without an eye. At emit time the base side
quads sample rows 3-16 of the composed `endframe_side` tile while the eye
box samples the direct `endframe_eye` tile — the top cap reads the centred
8x8 eye square and the side quads read the 3-row strip above it (authored
rows 0-3, which the bottom-up GL tile space addresses as rows 13-16); the
eye's buried bottom cap is skipped. The same display-dependent boxes drive ray
picking, the mouse-selection outline and collision, so an empty frame tops
out at 13/16 of a block while a filled frame's eye reaches the cell top.

Anvils (`is_anvil`) draw Java's `template_anvil` model as four boxes from
`anvil_boxes` in block.cpp: a 12x4x12 base plate, an 8x1x10 foot, a 4x5x8
waist column and a 10x6x16 top slab, in definition space with the long axis
along z. The top slab spans the full z extent because the `anvil_top*` tile's
content strip runs the full v height — position-based sampling then keeps the
stripe on the slab's long axis. Only the top slab's up face samples the
damaged `anvil_top*` tile; the three lower boxes cap with `anvil_base`
(`textures.bottom`), in the mesher and in the isometric item icon
(`block_icon_box_faces`, `set_block_icon`). The icon is the same four boxes
un-yawed — yawing it would desync the stripe from the slab. Placed anvils are
`rotate_on_placement` with the yaw bucket turned one quarter
(`anvil_placed_yaw`): the long axis lies perpendicular to the view, like MC's
anvil facing. World-space consumers (collision, ray picking, selection
outline) use `anvil_world_boxes`, the def boxes turned by the cell's yaw.

Cauldrons (`is_cauldron`) draw as five axisymmetric boxes from
`cauldron_boxes` in block.cpp: a 16x4x16 floor plate plus four 2px-thick
full-height walls. `WATER_CAULDRON` and `LAVA_CAULDRON` add a sixth,
non-colliding 12x1x12 fluid plate whose surface sits at pixel row 13. The
wall boxes use position-based texture sampling to reassemble the full-width
`cauldron_side`/rim tiles across the split geometry (`BLOCK_COORDS_WORLD_TEXOFFSET`
makes the shader's lateral texture offsets world-axis aligned for this model);
inward wall faces and the inner floor use `cauldron_inner`, while the fluid
plate uses `cauldron_water` or `lava_still`. The first five boxes drive ray picking
and collision, so the interior is hollow and a downward centre ray lands on
the inner floor; the mouse-selection outline is a plain full cube. Filled variants are
non-creative blocks whose item form is the empty `CAULDRON`
(`block_item_id`); one bucket fills or drains the whole vessel, with no
partial-fill levels. The blocks use the Opaque pass — the opaque vessel
writes depth before the contents, avoiding translucent-in-translucent
painter-order artifacts.

Campfires (`is_campfire`) draw Java's `template_campfire` model as five
boxes from `campfire_boxes` in block.cpp: two low z-logs (4x4x16 at x
1-5 and 11-15), two x-logs stacked on them (16x4x4 at z 1-5 and 11-15,
y 3-7), and the 6x1x16 coal bed plate between — plus the flames, a
crossed-quad instance on the Flowers channel like the lantern bail (the
def's `top` tile is the animated flame sheet). The boxes are def-space
and yaw with `rotate_on_placement` via `face_shift`; the model carries
`BLOCK_COORDS_WORLD_TEXOFFSET` so the end caps' u window follows each
log's own position. Java's per-face UV windows are reproduced with
composed tiles (`data/textures.json`): the end caps sample
`campfire_log_end`'s relocated 4x4 cut patches, the log tops and lower
undersides the all-bark `campfire_log_top` strip, the bed's surface
`campfire_coals`/`soul_campfire_coals` (the lit tile's ember band
transposed onto the up face) and its underside `campfire_dark`
(`campfire_box_faces` in block.hpp; the log boxes set
`tex_offset_y = -12` so lateral faces sample the tile's top bark rows,
not the dark base rows the `-offset` convention lands on, and take their
*yawed* x/z offset — the chunk shader turns a lateral face's extent with
the yaw but reads `tex_offset` x/z unrotated, so def-space offsets would
put a yawed log's end caps on `campfire_log_end`'s transparent columns).
The boundary
faces — log/bed end caps and the y=0 undersides — are culled at emit
time only against covering neighbors (Java's cullface), so the ends
stay drawn through transparent ones. Collision, picking and the
selection outline use the def's 16x7x16 box — MC's campfire shape — so
the model needs no per-part wiring in those paths. The isometric icon
adds a sixth box (`campfire_icon_boxes`): an axis-aligned plate through
the ring's middle carrying the whole flame tile on its broad faces
(zero tex_offset — the icon's FRONT face takes its u shift from z) and
`TEX_AIR` on its 1px rim, since the icon can't draw crossed quads; `campfire_icon_model_box` orders the set far-to-near for
the painter pass.

Signs are thin boxes whose faces sample the Bedrock entity/item sprites.
A `*_STANDING_SIGN` (`is_standing_sign`) renders as two boxes
(`standing_sign_boxes` in block.cpp, emitted through the same multi-box
path as fences/stairs): a 16x9x2 board plate at the top of the cell plus a
2x7x2 post under its middle — the post's top/bottom caps are skipped
(coplanar with the board bottom and the supporting face). The def's own
`scale [8,16,8]`/`offset [4,0,4]` then describe only the pick box — MC's
selection column, so the board's outer edges aren't clickable. All four
lateral quads share one composed `sign_*_standing` tile: the entity
texture's 16-wide board band pasted into the rows the plate covers plus a
frame-1 `extract` of the 2-wide post strip into the column the post
covers (extract accepts a list of rects, each with optional
`source`/`frame`; the post lives on entity rows 16-31, outside frame 0).
The board's front/back window is depth-anchored like every lateral face
([offset.z, +width) = [7,23) — off-tile), so the mesher zeroes the
board box's `tex_offset.z`, anchoring it at the full-width band instead;
its top/bottom caps then sample rows 0-1 of the plain planks tiles. A
`*_WALL_SIGN`
is a 2px plate hugging the clicked block face (`scale [16,9,2]`,
`offset [0,4,0]`, `rotate_on_placement` + `needs_place_on_any_solid.front`
— the ladder/button wall-mount convention): its front/back quads sample a
`sign_*_wall` tile, the `extract`-lifted 16x12 board band out of the
species' 64x32 `textures/entity/*sign*` texture (the band fills tile rows
2-13 edge to edge, leaving the 9-row face window opaque margin on both
sides; the item icon is unusable here — it's a small board+post sprite
whose outline bleeds dark texels into the crop), while edge quads stay
plain planks. A
`*_HANGING_SIGN` (`is_hanging_sign`) renders as three boxes
(`hanging_sign_boxes`): the same 16x9x2 board plate parked at the bottom
of the cell plus two 3x7x3 chain strands rising from the board's top edge
to the support block overhead (`needs_place_on_any_solid.bottom` — the
support sits at pos - dir, i.e. `bottom` means "colliding block
overhead"); strand caps are skipped (coplanar with the support face and
the board's top quad). Lateral quads sample the `sign_*_hanging`
composite tile: the entity texture's board band pasted into the rows the
plate covers plus three `mirror` extracts of the chain link strip into
the strand windows (front/back anchor u at the z offset, left/right at
each x offset). Hanging signs share the sign yaw —
`rotate_on_placement` — so the board turns with the placer's look angle.
All three are
non-colliding, see-through, non-shadow-casting and carry
`breaks_in_liquid` + `waterloggable` (the kelp pattern): flow treats the
cell as a wall and never pops them, while a direct water write waterlogs
the sign instead of breaking it. Signs share the one generic 4-yaw
rotation, so
a wall sign reads its support through `block_supports_present` like any
ladder and pops when the block behind it breaks.

All three sign forms — standing, wall and hanging — carry editable
front text: `block_is_sign`/`block_is_wall_sign`/`block_is_hanging_sign` in
`include/common/sign.hpp` classify the ids without the definition table
so the dedicated server can use them too. Text lives in
`ChunkContainers.signs`, persists in `sign_*` sidecar files
(`docs/persistence.md`), syncs over `SIGN_TEXT`
(`docs/multiplayer.md`), edits through the sign panel (`docs/ui.md`),
and renders in world space via `WorldTextRenderer`
(`docs/rendering.md`).

Each species' standing and wall signs share one item (MC's single sign
item): the standing block's `wall_variant` names its wall form and the
wall block's `standing_variant` points back — a paired block-ref like
`door_partner` that the importer requires to be symmetric. Placement
(player.cpp) runs `block_wall_variant_rotation` against the clicked
face: a side click writes the wall variant when it survives there, a
floor/ceiling click keeps the standing block. `block_item_id` maps the
wall block back to the standing block, so drops, pick-block and the
survival inventory all yield the shared item; wall signs also carry
`creative: false` so the creative list shows one sign entry per species.

Levers (`is_lever`, `LEVER` id 677) are a two-box model — a cobblestone
base plate plus a spruce stick — with the mount baked into `rotation`:
0-3 are wall yaws on a canonical -z-wall model
(`needs_place_on_any_solid.front`, the ladder/button convention — the
mesher's `face_shift` and the pick path's `block_rotate_box` apply the
yaw), while `LEVER_ROT_FLOOR`/`LEVER_ROT_CEILING` (4/5, throw along z)
and `LEVER_ROT_FLOOR_X`/`LEVER_ROT_CEILING_X` (6/7, throw along x) emit
world-baked floor/ceiling models — `face_shift` >= 4 is a shader no-op,
the piston up/down precedent. `getPlacedRotation` keeps the wall-mount
yaw on side clicks and picks the floor/ceiling variant on top/bottom
clicks with the throw axis along the player's facing axis.
`lever_boxes` in block.cpp authors all of these; `lever_pick_boxes`
yaws the wall variant to world space so raycast and the `MouseSelection`
outline hit the real model, and powered state shifts the stick ~4px
(`current_redstone_power != 0`) so on/off reads in-world. The base draws
the def's cobblestone faces while the stick box's faces are overridden
to `TEX_PLANKS_SPRUCE` at emit time and in `block_icon_box_faces` (the
same helper covers the dropped item, held item and mob-held paths).
`lever_icon_boxes` supplies the floor model as the isometric item icon.
The plate's mount-side quad is culled at emit time only when the
support's facing side is opaque — a lever on glass renders its back
through the block (the lantern-underside boundary-cover test).
Floor/ceiling mounts read their support through
`lever_vertical_support_dir` in `block_can_survive_at` — wall mounts
fall through to the generic `block_supports_present` — and support loss
pops the lever with normal survival drops. Crafting is a stick over a
cobblestone; the redstone behaviour is in `docs/redstone.md`.

Hoppers (`is_hopper`, `HOPPER` id 642) draw as seven boxes from
`hopper_boxes` in block.cpp: a 16x1x16 bowl floor at y 10..11, four
2px bowl walls rising to the cell top, an 8x6x8 funnel, and a 4px
spout. `rotation` reuses the piston encoding — 0-3 side facings yaw a
canonical +z-spout model via `face_shift`/`hopper_pick_boxes`'
`block_rotate_box` like signs (the click-spout rule in
`block_placement_rotation` points the spout into the clicked block on
side clicks; top/bottom clicks give `PISTON_ROTATE_DOWN`, the
world-baked down model — hoppers never face up), and `block_yaw` masks
hopper rotations >= 4 to 0. `hopper_box_faces` overrides the faces:
the bowl floor's top quad draws `hopper_inside` (the def's bottom
slot), the wall rims draw `hopper_top`, everything else
`hopper_outside`. The same seven boxes drive mesh emit, ray picking
(`mouse_selection`), collision (`block_collision_boxes`) and the item
icon — `hopper_icon_boxes` supplies the down-facing model to the
isometric icon path (`icon_is_isometric`). The panel and transfer sim
are in `docs/ui.md`/`docs/redstone.md`; crafting is a chest under a
5-ingot V.

Corals follow the same pairing pattern: every `*_CORAL_FAN` /
`DEAD_*_CORAL_FAN` (plus the standing `*_CORAL` plants) is a
bottom-anchored Flowers cross on `needs_place_on_any_solid.top`,
`waterloggable` and `breaks_in_liquid`, since reefs generate submerged.
`scale.y` matches the sprite's opaque rows (9–16 px — the fan/plant art
hugs the bottom of the tile, so a full-cell box would pick above the
art); the shortened quads sample the tile's bottom rows by default, so
no `tex_offset` is needed (a negative `tex_offset.y` would shift the
sampled window into the transparent top rows and cut the sprite off). Each of the ten
`*_CORAL_WALL_FAN` defs — plus the old-family `CORAL_FAN_HANG{,2,3}`,
Bedrock's wall-mounted fan forms — is a 16xHx2 plate `offset [0,0,1]`
(one pixel off the cell edge so neither big quad lands on a cell
boundary: no z-fighting and no culling of the wall face behind it),
`front`-mounted, `rotate_on_placement`, `creative: false`, edges `air`,
with the fan sprite on BOTH `front` and `back` — a one-sided plate
vanishes from behind (chunk face-masking emits only camera-facing
quads). `CORAL_FAN` pairs with `CORAL_FAN_HANG`; `HANG2`/`HANG3`
(purple/yellow wall forms) have no standing counterpart. Live plants
carry `coral_plant_*` and fans `coral_fan_*` (bushy vs flat silhouettes
— the original import had them swapped); dead plants use
`graycale_coral_6-10` (no dead plant art exists) and dead fans the
Bedrock `coral_fan_*_dead` tiles, matching their wall variants.
`test_coral` pins the shapes, sprite families, pairing, and all four
mount rotations.

Lanterns (`is_lantern`) render as two boxes (`lantern_boxes` in
block.cpp, the same multi-box path): the 6x7x6 body and the 4x2x4 lid —
plus the bail handle, emitted separately as a diagonal cross on the
Flowers channel (like the bamboo leaf tier), the stand-in for MC's pair
of 45-degree handle quads, at half-pixel bounds `[6.5,9,6.5]`-
`[9.5,11,9.5]` via `BLOCK_COORDS_HALF_PIXEL` so the quads centre on the
block axis; coplanar caps are skipped (lid bottom on the body top) and
the ground-contact bottoms — lantern body, rod shaft — are culled only
when the support's top face is opaque, so their undersides still draw
over glass (the rail-underside rule). Pick/outline and raycast use
`lantern_pick_boxes`: the body plus the 4x4x4 union of lid and bail,
since the crossed quads span ~4px on the diagonal. The
def box `[6,9,6]`/`offset [5,0,5]` is only the collision shape and
the item icon is the flat `textures/items/*_lantern` sprite
(`"icon_is_isometric": false` via `"icon"`). All six side tiles are
composed `extract` lists in the block-pixel window each box covers —
body band at rows 9-15, lid nub at 7-8, bail strip at 5-6 — so every
box's faces read the right art through the shared `tex_offset = -offset`
convention; `*_lantern_cap` tiles the top/bottom windows. Lightning rods
(`is_lightning_rod`) are two boxes (`lightning_rod_boxes`): the 2-wide
shaft y 0-12 plus the 4x4 head y 12-16, shaft top cap skipped; the def's
4x16x4 column stays the pick/collision shape (MC's own voxel shape) and
the same box pair draws the isometric item icon via `block_icon_boxes`.
End rods (`is_end_rod`) are the mirror image (`end_rod_boxes`): the 4x4x4
bulb base y 0-4 plus the 2-wide shaft y 4-16, shaft bottom cap skipped;
the 4x16x4 def column is the collision hull while the rendered pair is
the pick model and iso icon. Dragon eggs (`is_dragon_egg`) are eight
centred horizontal slices (`dragon_egg_boxes`), swelling from a 6px foot
to a 14px lower equator and tapering to a 4px tip; the same boxes are the
mesh, ray pick/outline model and isometric item icon. The 14x16x14 def
box is only the coarse fallback shape — collision stays disabled on the
egg — and its ground-contact bottom culls like the lantern/rod models.

Fire blocks (FIRE, SOUL_FIRE — `block_is_fire`) render as crossed quads
spanning the full cell, and raycast/selection outline pick against the
region the fire texture actually draws (`fire_pick_boxes`): across the
fire_0/soul_fire_0 flipbook frames the tallest flames end 1px below the
top, giving a shared 16x15x16 box. Collision is unaffected — fire has
`collides_with_player: false`.

`"spine_shell": true` (cactus) replaces the block's mesh with Java's
three-element cactus model: a full-cell box drawing only top/bottom, plus
two 14-wide boxes drawing only their side quads, which sit 1px inside each
cell edge and sample the whole side tile — the tile's opaque interior forms
the inset body while its mostly-transparent edge columns land on the cell
boundary as spines; the quads cross at the corners (independent planes, not
a real cube). Side quads live inside the cell so they never z-fight;
top/bottom sit on the boundary and are culled when the neighbor's opposing
face covers it (`mesh_face_seethrough`, Java's `cullface`). With
`spine_shell` the block's `scale`/`offset`/`tex_offset` describe only the
pick/collision/icon box (cactus uses `[14,16,14]`/`[1,0,1]`), and
`can_mesh_*` is disabled so emission stays per-cell — see `cactus.json` and
the `block->spine_shell` block in chunk_mesh.cpp phase 2.

`"is_bamboo": true` (bamboo stalks) is a two-order model: the def box is
the thin 4px stalk drawn in the block's own order, and a cell whose
`BlockState::rotation` is a nonzero leaf tier also emits a leaf cross
into `RenderOrder_Flowers` through `BlockEmitSink`'s second channel —
the only index buffer that draws the diagonal quads. The leaf tiles ride
the def's TOP/BOTTOM texture slots (the stalk's bottom cap is culled
since it sits coplanar on the support; the 4px top cap just reads as leaf
material at the column tip). Block bodies pass no second channel and draw
the bare stalk. `can_mesh_*` is disabled so emission stays per-cell.

Pistons are the opposite special case: their mesh box depends on state, not
just the def — a head plate (`is_piston_head`, the
`*_ARM_COLLISION` blocks) is thin on its facing axis while the def carries
only the canonical front-facing plate, and an extended base
(`is_piston` + power) loses the 4px at its head end.
`block_adjust_coord_based_on_state` bakes the real box per state and
`piston_head_shape`/`piston_base_shape` (block.hpp) give the same
world-space box for all six rotations. Phase-2 greedy merging keys off that
effective box rather than the def scale (chunk_mesh.cpp): a run only tiles along
axes the box fully spans, so head plates merge in the plate plane and never
along their thin axis. In `chunk_vertex.glsl` the top/bottom face UV window
must still pick up `mesh_size` for the non-yaw up/down rotations — without
it a merged run draws one tile stretched over the whole quad instead of
repeating per cell. The arm is two instances (like Java's split between
`piston_head` and `piston_extended`): each head cell emits a second
instance — the 4x4 shaft spanning from the plate back to the base end —
def-space for the yaw rotations, world-baked for up/down — with both end
caps skipped and one instance per merged-run cell; each powered base cell
emits the matching 4x4x4 stub inside its recessed throat so the shaft
reads continuous from plate to body. The shaft uses the authored
`piston_arm` tile (wood boards with steel edges, after Bedrock's
`pistonArm.png`); since the grain must run along the axis on every
lateral, the horizontal LEFT/RIGHT slots — whose u runs along the shaft —
get the rotated twin `piston_arm_h`. Both plate faces get the head tile —
the interior face shows through the throat gap — and the head defs carry
an explicit `tex_offset: [0,0,0]`: the importer's default `tex_offset =
-offset` would wrap the 4px-shifted tile across the plate's front face
and push the rim sampling windows off the band quarter. For neighbor-face
coverage `mesh_face_seethrough` special-cases `is_piston_head`: only the
head-end boundary is covered (`MESH_PISTON_HEAD_COVERED`), since the
canonical def's `is_seethrough_face` would claim a full side face on the
wrong axis for up/down rotations and cull solid neighbors into holes.
Heads are raycast-targetable despite staying `is_pickable: false`
(creative + drop exclusion — the door upper precedent): `contains_block`
ORs `is_piston_head` in and picks against `piston_head_boxes` — the plate
plus the 4x4 arm shaft, the same two boxes the mesher emits and collision
blocks with, so the arm can't be clicked or walked through. The mirrored
`piston_base_boxes` covers the extended base (recessed body + throat
stub); the selection outline draws the pair. For lighting both base
defs are `casts_shadow: false` like the heads — light flows through a
piston cell (they shade nothing, and a piston over grass doesn't count
as cover), while mesh culling still treats them as the full cubes they
draw as. Mining or pick-blocking a
head retargets the base (`piston_head_base` in BlockNextToChangeEvent.cpp —
the same pairing `block_can_survive_at` checks), so breaking it drops the
piston and pops the head through the survive check.

During a move each touched cell holds `MOVING_PISTON` (id 243): an
invisible, non-solid `piston_immovable` placeholder that still collides with
the player. The mesher skips it outright — the carried block is drawn by
the sliding `BODY_PISTON` body — while `display_id`/`rotation` encode the
carried block so a cell that outlives its side-table entry still lands
correctly (see docs/redstone.md for the move lifecycle). Slime and honey
blocks carry `piston_sticky_group` (1 and 2): pistons move the whole group
of blocks stuck to them, and the two groups never stick to each other.

Fences and fence gates draw several box instances per cell in the CPU
meshing pass (chunk_mesh.cpp phase 2, `fence_boxes`/`fence_gate_boxes` in
block.cpp): a 4x16x4 post plus 2px rails that connect to neighbors.
Wooden fences connect to any wooden fence, nether brick only to nether
brick, and every fence connects to gates whose span axis matches the
direction and to `is_solid` blocks; rails on both sides of an axis merge
into one 0..16 box, and rail end faces get `NO_LIGHT_NO_DRAW` — `skip_faces`
bits are definition-space `FACE_*` indexes, and the mesher counter-rotates
them by the box's yaw into the world-space `packed_lighting` slots (the
shader's `faceType` quads are world faces). Face naming gotcha:
`needs_place_on_any_solid[F]` checks the mount at `pos - FACE_DIR[F]`, so
`needs.front` mounts at z-1 and the buried quad facing that mount is
`FACE_BACK` (the -z face) — don't skip `FACE_FRONT` for a front-mounted
plate, or you cull the quad the player sees. When the mount can be
seethrough (glass), cull the buried quad conditionally at emit time
like the lantern underside instead of via `skip_faces`. A closed
gate's leaf rails are emitted pre-split where the center upright crosses
them — an unsplit rail's z faces would sit coplanar with the upright's and
z-fight. Gates rotate
on placement and store open/closed in rotation bit 2
(`BLOCK_ROTATE_GATE_OPEN`; facing is `rotation & 3`, the gate spans world x
when `(rotation & 1) == 0`); right-click toggles them (sneak + right-click
places instead), and open gates don't collide. `block_yaw` masks the open
bit for single-box consumers (raycast, selection, debris), so
gates never hit the `rotation >= 4` wall-torch branches. Collision is
multi-box (`fence_collision_boxes` via `block_collision_boxes` in
collision.cpp): the post plus a 4px bar spanning from the post face to
the cell edge on each connected side (both sides merge to 0..16), all
1.5 blocks tall like Minecraft — closed gates also collide at 1.5
blocks from the cell floor — so players and mobs can neither slip
between adjacent posts nor jump the fence. Because a box can reach above
its cell, the collision scan includes one layer below the player AABB.
Open gates still don't collide. Raycast and the `MouseSelection` outline
consume `fence_pick_boxes` — the rendered boxes with each direction's two
rails merged into one bar, so the gap between the rails isn't
click-through — while gates stay a single bounding box. Fence and gate
items draw the model boxes as their icons (`icon_is_isometric`, no
`icon_mask`): `fence_icon_boxes` shows a connected segment and
`fence_gate_icon_boxes` the closed leaf — both yawed to span z so the
long profile lands on the iso view's RIGHT face (a held fence/gate
points away instead of lying flat across the hand). Every icon box
instance shares one screen depth and later boxes draw nearer: the fence
splits each rail where it crosses the post so the halves behind emit
first and the halves in front last (the middle segment is inside the
post's footprint and unneeded). The gate splits each rail the same way
where it crosses the upright — halves behind, upright, halves in front —
while the posts already bracket the leaf: the far post emits first so
the leaf reads over it and the near post last to cover the rail end cap
inside it.

Walls (`is_wall`, e.g. COBBLESTONE_WALL) ride the same multi-box pipeline
with thicker, Minecraft-style geometry — `wall_boxes` in block.cpp emits
an 8px center post plus a 6px-thick arm per connected side, up to
`FENCE_MAX_BOXES` boxes. The mask is `wall_connection_mask` (block.hpp):
the four horizontal `FENCE_CONNECT_*` bits via `wall_connects_to` — any
wall material, a gate on the matching span axis, or a solid block (walls
and fences never connect to each other) — plus `WALL_ABOVE_OCCUPIED` /
`WALL_ABOVE_WALL` read from the cell above. A wall connected on exactly
two opposite sides drops the post into a single cell-spanning arm unless
the cell above is occupied (MC's "up" rule); a wall above raises the arms
to full height. Arm ends buried in the post get `NO_LIGHT_NO_DRAW` via
`skip_faces`; outer ends draw so a wall next to a thin neighbor shows no
hole. Collision (`wall_collision_boxes` via `block_collision_boxes`) is
the rendered boxes stretched to 1.5 blocks tall like fences; raycast and
the `MouseSelection` outline pick against `wall_boxes` directly — the
arms are solid, so there is no pick-merge variant. Icons draw the real
shape too: `wall_icon_boxes` emits the arm half behind the post, the
post, then the front half in the same painter's order as the fence icon.

Bars (`is_bars`, e.g. IRON_BARS and every copper variant) ride the same
multi-box pipeline with Minecraft's thin-plate geometry — `bars_boxes` in
block.cpp emits a 2x2x16 center post plus one 2-thick, full-height plate
arm per connected side, up to `FENCE_MAX_BOXES` boxes. The mask is
`bars_connection_mask` (block.hpp): the four horizontal `FENCE_CONNECT_*`
bits — any bars cell (iron and copper join, MC's BARS tag) or a block
whose facing side is a full cube (`bars_full_face_neighbor`:
`collides_with_player` and not `non_full_size`, so glass attaches but
panes and fences don't) — plus per-direction `BARS_SOLID_*` bits marking
the full-face neighbors. The arm's post-facing end always gets
`NO_LIGHT_NO_DRAW` via `skip_faces` (it sits coplanar with the post's own
face); the outer end skips only against a `BARS_SOLID` neighbor where it
is buried inside the cube face, so a bars-to-bars seam keeps its cap and
reads as a bar end. Render, collision (`block_collision_boxes`), raycast
and the `MouseSelection` outline all consume `bars_boxes` — the
full-height rendered shape is MC's collision shape too (unlike the 1.5
fence/wall stretch), so there is no stretch or pick-merge variant. Icons
draw a straight z segment via `bars_icon_boxes` in the fence icon's
back-to-front painter's order.

Chorus plants (`is_chorus_plant`, CHORUS_PLANT) ride the same multi-box
pipeline with Minecraft's connected-stem geometry — `chorus_boxes` in
block.cpp emits a centered 8px core cube plus a 4-long, 8x8-cross-section
arm per connected direction, up to `CHORUS_MAX_BOXES` boxes. The mask is
`chorus_connection_mask` (block.hpp): the six `CHORUS_CONNECT_*` bits —
CHORUS_PLANT cells connect on every axis, CHORUS_FLOWER/CHORUS_2 only
upward (a flower caps a column, never joins sideways), and CHORUS_PLANT
or a full-face block (`bars_full_face_neighbor`) below. Every arm skips
BOTH end faces: the core-facing end sits coplanar with the core's face
and the outer end always abuts a matching neighbour arm or a full face.
Render, collision, raycast and the `MouseSelection` outline all consume
`chorus_boxes`; icons draw the vertical up|down segment reordered in
painter's order (`chorus_icon_boxes`). The flowers are plain opaque full
cubes on the Bedrock tiles. Survival is `chorus_supported` in
`block_can_survive_at` (BlockNextToChangeEvent.cpp): grounded on
CHORUS_PLANT or a colliding non-flower block, or — CHORUS_PLANT only —
on a horizontal CHORUS_PLANT chain at most two cells long reaching a
grounded cell, so generated branch arms live while a cut trunk cascades
out through them.

Stairs render as 2-3 box instances per cell (chunk_mesh.cpp phase 2,
`stairs_boxes` in block.cpp): a full-width half slab plus a full-height
step half — `rotation` bits 0-1 hold the facing (the yaw index doubles as
the world-direction index, 0=-z/1=+x/2=+z/3=-x, matching
`getPlacedRotation`'s buckets) and bit 2
(`BLOCK_ROTATE_STAIRS_TOP`) is the upside-down half, placed by MC's rule:
clicking a block's bottom face, or the upper half of a side face
(`BlockSelection::hit_y_in_cell` from the selection raycast's hit t).
`block_yaw` masks bit 2 so single-yaw consumers see facing 0-3. The
straight/inner/outer corner shape is never stored — `stairs_shape_derive`
(MC's `getStairsShape`) derives it live from the four horizontal neighbors
each mesh/collision/raycast pass: a perpendicular same-half stair in the
facing direction makes an outer corner, one behind makes an inner corner,
and a same-facing stair on the merge's probe side suppresses it. The boxes
are emitted in definition space and yawed by the same `face_shift`
remap the shader shares with collision/raycast (`block_rotate_box`);
step faces coplanar with the slab surface get `NO_LIGHT_NO_DRAW` via
`skip_faces`. Collision (`block_collision_boxes`), raycast
(`contains_block`'s `ray_aabb_hit` loop — nearest box wins, so the
upper-front void stays walk-through-pickable) and the selection outline
(`MouseSelection` keeps `FENCE_MAX_BOXES` instances — fences and bars
need 5, stairs 3 — extras collapsed to zero scale) all consume the same
`stairs_collision_boxes`
world-space list, so a neighbor change re-shapes every consumer at once.
Half-height steps ride the normal `STEP_HEIGHT` path, so walking up a
staircase needs no special movement code. Stair items draw their real
shape everywhere an icon appears (`icon_is_isometric`, no `icon_mask`):
`stairs_icon_boxes` gives the straight bottom-half stair yawed 270 so the
tread faces the iso view's front, and inventory slots, the dragged item,
the in-hand block and dropped item entities each emit one instance per
box (`block_icon_box_count`). Fences, gates and buttons ride the same
path — `block_icon_boxes` dispatches on the block flags (`button_icon_boxes`
gives the button's single centered 6x4x4 box) and `ICON_MAX_BOXES` bounds
every per-box instance array.

Half slabs (OAK_SLAB etc. — the derived `is_slab` flag marks any colliding,
bottom-aligned, half-height box over the full footprint, so the legacy
`*_DOUBLE_*_SLAB` ids that share that box count too while SLAB-named full
cubes like STONE_SLAB2 don't) ride the same top-half bit as stairs:
`BLOCK_ROTATE_SLAB_TOP` (rotation bit 2) is set by the same placement rule
(clicked bottom face or upper side half). There is no separate top-slab
geometry — every single-box consumer mirrors the def box into the cell's
upper half (`offset_y = 16 - scale_y - offset_y` in collision.cpp,
ray_traversal's `contains_pixel`, the `MouseSelection` outline,
`block_adjust_coord_based_on_state` for the mesh instance, and
`block_debris`'s particle box), and `block_yaw` masks the rotation to 0 so
the bit never reaches yaw consumers. Face coverage flips the same way:
`mesh_slab_face` maps a top slab's world TOP onto def-space BOTTOM (and
vice versa) inside `mesh_face_seethrough`/`mesh_vis_logic.hpp`, so the
slab's real top face draws at the cell boundary and a full block above
culls it. Slabs don't combine into double slabs — a top slab under a
bottom slab simply renders as a full-height pair. Lighting: slab cells
are `blocks_light_down` light floors, and the fragment shader's contact
shadow reads the A channel snapped to `v_light_pos`'s layer — a mid-cell
face lands exactly on a layer boundary, so the snap is biased along the
face normal to keep the face's own cell from self-shading (a top slab's
underside reads the layer below it, not the floor cell it hangs from).

Doors are two-cell blocks: every lower-half id is linked to an upper-half
id by `door_partner` (validated by the importer). Both halves use the
`door_lower`/`door_upper` model shapes — a 16x16x3 slab pushed to the
placer-facing cell edge (offset z 13, matching MC's NORTH AABB) — collide,
render and raycast as single boxes, and carry the slab's current yaw in
rotation bits 0-1, so `block_yaw` masks bit 2 for them exactly like gates.
The flag bit means open on the lower and hinge-right on the upper:
`door_yaw(F, open, hinge)` swings the slab to `F + (hinge ? 3 : 1)` when
open, `door_rotations`/`door_facing` pack and recover the two halves, and
only the toggle logic ever re-reads both cells. Placement is atomic in
`PlayerBlockPlacedEvent` (a lower needs a solid floor below and a
placeable cell above; the upper is unplaceable on its own) and picks the
hinge so a second door on the placer's left becomes the pair's hinge-right
member — MC double doors. `block_can_survive_at` requires the partner half
plus the floor, so breaking either half pops the other through the normal
neighbour-update kill path; drops and picks map through `door_item_id`.
Right-click toggles non-`door_redstone_only` doors through `DoorEvent`
(TOGGLE), like gates; iron doors fall through to placement. Doors are
`is_redstone_mechanism`, so each half stores 0/1 power: a state update
whose combined lower|upper power changed queues `DoorEvent(SYNC_POWER)`
one game tick out, giving MC edge semantics — rising opens, falling closes, and
a hand toggle in between persists. The full power model, dust shapes and
the event queue everything rides on are in `docs/redstone.md`.

Tall plants are the door pattern generalized to two-cell foliage (tall
grass): a lower-half id and upper-half id linked by `tall_plant_partner`
with exactly one `is_tall_plant_upper` (both importer-validated);
`block_is_tall_plant` is the trait. Placement in
`PlayerBlockPlacedEvent` writes both cells when the lower's normal
support holds and the cell above is replaceable; a lone upper is
unplaceable. `block_can_survive_at` requires the partner half, so
breaking either half (or the ground) pops the other through the
neighbour-update kill path. Uppers are `is_pickable: false` (hidden
from creative) but stay raycast-targetable via `block_is_tall_plant` in
`contains_block`, and drops/picks map through `block_item_id` (the
generalized `door_item_id`).

Cake is edible: `"is_cake": true` (plain `CAKE` only — the stub
`*_candle_cake` defs were full-cube placeholders and were removed; their
ids join the freed-id pool above). Right-click
eats one 2px slice off the +x edge — the bite count lives in
`BlockState::rotation` (0..`CAKE_MAX_BITES` = 6, the same slot fluid
levels/stair shapes use — cake's box is yaw-symmetric so
`rotate_on_placement` was a no-op and went away to free the bits) — and
eating past `CAKE_MAX_BITES` removes the block with no drop and no break
debris (the removal queues `BreakDebris::None` — the block was eaten, not
mined; remote clients still debris on the packet replay). The shrunken
box is the shared per-site tweak: `block_adjust_coord_based_on_state`
cuts `scale_x` and swaps the +x face to `cake_inner` (a `keep` texture —
only C++ references it), and `block_collision_boxes`, `contains_pixel`
and the `MouseSelection` outline apply the same `-2*bites`. `block_yaw`
masks the rotation to 0 like slabs so a large bite count never reaches
the `rotation >= 4` wall-torch branches, and `block_supports_present`
skips the face rotation for `is_cake` so a bitten cake still reads its
floor support. `casts_shadow: false` because the cell is mostly air —
the default-true flag made even a 2px sliver darken a whole cell column.
Old-world caveat: cakes placed while
`rotate_on_placement` was set may have yaw 1-3 saved in rotation — they
render as that many bites taken once disturbed.

`BED` is a two-cell block like a door turned on its side: the foot half
(the item, `data/blocks/bed.json`) and the head half (`bed_head.json`)
link through `bed_partner`, with exactly one `is_bed_head` — the same
paired-ref convention as `door_partner`. Placement writes both cells:
the foot lands on the clicked cell and the head one block in the
placer's facing direction (the shared 4-yaw `rotate_on_placement`
rotation lives in both halves' `BlockState::rotation`);
`block_bed_partner_dir` turns a half's yaw into its partner offset.
`bed_foot_can_place` checks the head cell is replaceable plus both
cells' floor support (each half also carries
`needs_place_on_any_solid.top`), `block_can_survive_at` requires the
partner half — so breaking either pops the other through the
neighbour-update kill path — and `break_drops` yields the one `BED`
item whichever half dies first (`block_item_id` maps the head back to
the foot). Both halves are `scale [16,9,16]`, `is_seethrough`,
`casts_shadow: false`, `piston_immovable` (a push would orphan a cell),
and `is_bed` — right-clicking either runs `repgame_try_sleep`
(docs/player.md). The head is `is_pickable: false` + `creative: false`:
ray-targetable but unlisted, like a door upper (`is_bed` is on the pick
whitelist in `ray_traversal.cpp`, same as `is_door`). Face tiles are the
Bedrock pack's real two-block bed set (`bed_feet_end`, `bed_head_end`,
`planks_oak` bottoms); the two touching inner faces use the fully
transparent `air` tile so the coplanar quads never z-fight. Three faces
sample their tiles through `textures.json` `flip` variants because the
baked quad winding isn't symmetric: `left` gets `*_side_mirror`
(`flip:"x"` — the left quad's u runs opposite the right's, so the side
profile would show the pillow at the foot end), and the tops get
`bed_head_top_rot` (`"transpose"` — moves the pillow band onto the head
edge) and `bed_feet_top_flip` (`"y"` — parks the frame lip at the foot
edge). The flat item icon is Bedrock's `bed_red` sprite. Old
single-block BED cells read back as foot halves — they keep working
until a neighbour edit asks them to re-survive, at which point the
missing head pops them.

`REPGAME_BLOCK_WORLD=1` ("block world") is a debug mode for eyeballing
every block: `make linux-run-blocks` runs it. Normal terrain, structures,
water, persistence and multiplayer are all off — nothing is read or
written under `~/.repgame` and no server is contacted. Natural mob
spawning and the night spawner are off too, but one of each mob type
stands in a column at x=-3 (z = 2,5,8,...) facing +x toward the block
grid with AI disabled (`MobManager::spawn_block_world_showcase`,
`Mob::no_ai`) — they can still be hit and killed. `REPGAME_MOB_TEST`
replaces the showcase. `REPGAME_MOB_WORLD` (the mob stress world,
docs/mobs.md) runs on the same plumbing but swaps the whole layout below
for a walled mob arena. The ground is solid
SANDSTONE for y≤0 (solid, not a one-block floor, so the light cascade has
no void volume to sweep) with every defined non-AIR block placed
once at y=1 on a 2-spaced grid (32 per row, starting at x=2/z=2), ordered
`CREATIVE_BLOCKS` first then the remaining defined ids ascending. Blocks
with an animated face texture (layers ≥ `TEXTURE_ANIM_BASE`) are split
into their own section on the same grid mirrored off to -x (slots at
x=-8,-10,..., clear of the mob column at x=-3) so the moving textures sit
apart from the rest — the
layout lives in `MapGen::block_world_cell` (`block_world_id` unwraps the
id for callers that ignore rotation). The z<0 side also holds a
scaffolding showcase: a 4-high column at x=-9/z=-33 with a 6-cell arm off
its top (horizontal distances 1-6, the Java support limit) and a
freestanding frame at (0,-34). The z<0 half of the y=1 plane
holds a fixed fence showcase: an oak run with an inline gate, an L corner,
a T and a + junction, a lone post, a fence against planks, an oak fence
against nether brick (must not connect), and a nether brick run.

A coral showcase lives at z=-38..-58: one stone pillar per fan species
with its wall form mounted on all four faces (the showcase table carries
a `rot` field — rotation 0 mounts the plate facing +z, 2 faces -z,
3 faces +x, 1 faces -x), the standing fan a row in front (z=-38 live,
z=-44 dead; live pillars z=-40, dead z=-46), then standing plants
(z=-50/-52) and solid coral blocks (z=-56/-58). `CORAL_FAN`'s wall form
is `CORAL_FAN_HANG`; `HANG2`/`HANG3` are shown as unpaired wall plates.
A flying-machine showcase hovers at z=-62/-63, y=3-4: the canonical
6-block slimestone engine (2 sticky pistons, 2 slime blocks, 2 observers
both watching up). It's dormant until an observer is poked — place+remove
a block in the cell the back observer watches (y=5 above it) to launch it
along +x. The ImGui debug overlay
shows the targeted block's `NAME (id)` ("Looking At"); spawn is
(0.5, y=2, 0.5) facing +x/+z in creative mode.

## Trees & leaves

`BlockCell` has no spare bits for a placed/natural flag, so leaves come in
two ids per species: the natural `<NAME>` block the generator and grown
trees write, and a `<NAME>_PERSISTENT` twin (`natural_variant` /
`persistent_variant` importer-validated ref fields — each points back and
all six face textures must match). Placing a leaf item writes the
persistent variant (`block_placed_leaf_id` in the placement path);
`block_item_id` maps persistent leaves back to the natural item, so picks,
drops and shears always yield the natural leaf. Helpers in
`block.hpp`: `block_is_natural_leaf`, `block_is_persistent_leaf`,
`block_is_leaf`, `block_natural_leaf_id`. `Block::is_log` is a derived
flag (no JSON key): members of the `"logs"` item tag hold leaves up.
`Block::is_flower` is derived the same way from the `"flowers"` item tag —
the bee's breed food (`docs/mobs.md`).

Decay: when a neighbour change may have removed a natural leaf's support,
`BlockNextToChangeEvent` queues a jittered `LeafDecayEvent` (0.5–2.5 s,
deduped through `RepGameState::pending_leaf_decay`). The event BFSes
face-adjacent leaf cells of any species up to `LEAF_DECAY_RANGE` = 6
(`leaf_has_log_support`); an `is_log` face neighbour or an unloaded cell
(`LAST_BLOCK_ID`) counts as supported. Unsupported leaves get an AIR
write with `BreakDrops::Always`, whose neighbour updates wake the next
leaves — a severed canopy unravels over a few seconds. Persistent leaves
never decay; breaking leaves (or shears on them) keeps the normal drop
rolls.

Growth: saplings grow on random ticks (`World::process_random_ticks` —
24 samples/chunk, live chunks within 2 XZ / 1 Y of the player, light ≥ 9,
1/3 grow chance ≈ 3.5 min mean) or instantly on bone meal. `tree_grow_try`
(`tree_grow.cpp`) resolves the `TreeSpec` from the sapling's world
position and writes it through the shared builders in
`include/common/tree_shapes.hpp` — the same code the new terrain
generator runs, so shapes are a pure function of position and two clients
grow identical cells. Random ticks are off in capture mode, fly mode, the
block world and flat worlds, and paused while the player is flying or
no-clipping (traversal would otherwise persist frontier chunks nobody
edited — every natural write marks its chunk `dirty`). Dead,
garbage and potted saplings and the mangrove propagule never grow.

Bamboo grows as a column, not a tree: `bamboo_grow_try` (tree_grow.cpp)
converts a `BAMBOO_SAPLING` shoot on soil (the tree list plus sands, or
stacked on more bamboo — worldgen's stacked shoots convert bottom-up) and
stacks new `BAMBOO` segments onto the column's top, into air only, under
a per-column cap of 11–16 hashed off the base (`sg_roll`). Random ticks
grow one segment and only when the sampled cell is the column top; a shoot
tick pops a small column (`BAMBOO_SAPLING_SEGMENTS` = 3). Bone meal grows
two segments from any cell clicked. The leaf tier rides in
`BlockState::rotation` (0 none, 1 small, 2 large — MC's `leaves`
property: top is large, second small, deeper none); `block_yaw` masks it
to 0 so it's never a yaw, and the same positional rule demotes the old
tip when a player stacks bamboo by hand.

## Grass & dirt

Grass spreads source-side on the same random-tick sampler
(`World::grass_random_tick`, called for every sampled `GRASS`,
`SNOWY_GRASS` or `MYCELIUM` cell): a grass cell covered by a
`casts_shadow` block — the light engine's opacity test — or by a cell
holding fluid (`World::grass_covered`; `fluid_in_cell` counts
waterlogged cells as water, so submerged grass dies) dies back to
`DIRT` (torches, leaves and partial blocks only shade, they don't
cover; an unloaded cell above counts as open), and an uncovered one
rolls 1-in-3
(`GRASS_SPREAD_CHANCE_DEN`) for up to `GRASS_SPREAD_ATTEMPTS` (4) target
picks in MC's reach (±1 horizontally, −3/+1 vertically). A pick converts
its target when it is `DIRT` and the cell above the target is not
covered either. Snowy grass spreads plain `GRASS`, mycelium spreads `MYCELIUM`;
podzol does not spread. Writes use the crop-growth path
(`set_loaded_block_natural` + `BLOCK_UPDATE`), so each client simulates
and broadcasts its own conversions. This is also what re-greens sheep
grazes and farmland tramples — both convert the cell to `DIRT`
(`docs/mobs.md`, `docs/player.md`).

## Crops & farmland

Crop chains are data-driven: a stage block's `"crop_next"` ref key points
at the next growth stage (`null`/absent = mature, the chain terminator).
`Block::crop_next` holds the resolved id and `Block::is_crop` is derived
for every chain member, mature included. Wheat has 8 stages
(`WHEAT_0`..`WHEAT_7`), carrots 5 (`CARROT_0`..`CARROT_4`), potatoes 4
(`POTATOES`..`POTATOES_3`) and beetroots 4 (`BEETROOT_0`..`BEETROOT_2` →
`BEETROOTS`). All stages are `"creative": false` — farming yields the
produce items, not the stage blocks.

`block_can_survive_at` requires an `is_crop` block to sit directly above
`FARMLAND`, which covers planting rules, creative placement and the
pop-off kill path when the field reverts: trampling converts farmland to
dirt (`repgame_convert_block` in `PlayerBlockPlacedEvent.cpp`), the
neighbor update kills the crop, and its stage-appropriate drops roll.
Stage drops live in each JSON's `"drops"`: mature wheat drops `WHEAT`
plus 1–3 `WHEAT_SEEDS`, carrots/potatoes drop 2–5 of their produce,
mature beetroot drops `BEETROOT` plus 1–3 `BEETROOT_SEEDS`, and young
stages drop a single seed/produce. The grass/fern/tuft foliage variants
roll a wheat-seed chance.

Random ticks advance crops along `crop_next` on the same sample/light/1-in-3
cadence as saplings (`CROP_GROW_CHANCE_DEN`), writing the next stage with
`set_loaded_block_natural` — not a player edit, so the pen rule stays
out — plus a `BLOCK_UPDATE`. Bone meal on a crop skips the light check
and advances exactly one stage per click (player.cpp).

Old-save caveat: leaves placed before persistent variants existed save as
the natural id and may decay once disturbed when no log is within range.

## Fluids

`flows != 0` marks a fluid (water, lava): the value is the per-step
spread delay in ticks at `UPS_RATE`. Companion keys
(`include/common/block_definitions.hpp`):

- `flow_range` — max flowing level; capped at `FLUID_MAX_LEVEL` (7)
  because the level lives in `BlockState::rotation`'s 3 bits (sources
  are rotation 0, flowing cells rotation 1..`flow_range`).
- `flow_slope` — how far sideways spread searches for a drop
  (`fluid_slope_distance`).
- `forms_sources` — MC's infinite-water rule: a fed cell with two
  adjacent plain sources over a solid/source cell becomes a source.
- `waterloggable` — the block may live inside a water cell
  (`BlockState::waterlogged` is the per-cell flag; such cells are walls
  to flow — only source-level water writes waterlog them, via
  `block_state_normalize`).
- `breaks_in_liquid` — a fluid writing over the block pops it
  (water carries survival drops, lava burns them), unless the block is
  also waterloggable — those get waterlogged instead of broken.

The sim itself — `FluidUpdateEvent`, level recompute, drop-seeking
spread, lava/water reactions — is `docs/fluids.md`; sloped-surface
rendering is `docs/rendering.md`.

## Rails

`is_rail` blocks (`RAIL`, `POWERED_RAIL`, and the hidden render-only
`RAIL_CORNER` tile) are 1px plates: scale
[16,1,16], air on every face but the top tile, non-colliding, and they
survive only over a colliding block — checked directly in
`block_can_survive_at` rather than through `needs_place_on_any_solid`,
because a rail's `rotation` is its shape, not a yaw. Picking is the one
exception: `rail_pick_height_px` makes ascending shapes select on an 8px
box (MC behaviour; flat and curved stay 1px), applied in
`ray_traversal.cpp` and `mouse_selection.cpp` so the outline matches.

All track logic is pure and unit-tested in `include/common/rail.hpp` /
`src/common/rail.cpp`: the `RailShape` enum (NS, EW, four ASC slopes,
SE/SW/NW/NE curves), `rail_endpoints`/`rail_render_yaw` for the mesher
and future cart physics, `rail_resolve_shape` for connection resolution
(straights beat curves, sticky endpoints keep T-junctions stable, a lone
uphill link makes an ascending shape, powered rails never curve, unloaded
neighbours freeze the shape), and `powered_rail_chain_powered` for
powered-rail chaining (`docs/redstone.md`). State encoding borrows
dust's trick: shapes 0-5 live in `rotation` with `display_id == id`;
the four curves keep `id == RAIL` but display `RAIL_CORNER` (the turned
tile; SE/SW/NW/NE store rotations 3,0,1,2). The stored curve rotation
is not the render yaw: `rail_render_yaw` maps the curves through a
measured table (the turned tile draws an N+W arc at yaw 0 and turns
clockwise per yaw step), so SE/SW/NW/NE render at yaw 2/3/0/1.

Placement pre-resolves the shape from `camera.angle_H`
(`src/common/game/player.cpp`) so there's no wrong-shape flash, and
`perform_checks` re-resolves on every neighbour change. In the mesher
(`chunk_mesh.cpp` phase 2) rails emit one instance per cell with
`face_shift = rail_render_yaw(shape)` — plus `BLOCK_COORDS_SLOPE` for
ascending shapes, which makes `chunk_vertex.glsl` raise the uphill end
of the plate (the rotation nibble doubles as the uphill direction:
0=-z, 1=+x, 2=+z, 3=-x). Every rail copies its top tile onto the
bottom face so the plate's underside isn't air: a flat rail over an
opaque support keeps the underside culled (it would z-fight the
support's coplanar top face), but over glass or another non-full
support it shows like any block's bottom face. An ascending rail's
underside is the tilted plate's back — always drawn, and lit like the
top face in `chunk_vertex.glsl` (`BLOCK_COORDS_SLOPE` + FACE_BOTTOM),
matching MC's two-sided slope quad.
