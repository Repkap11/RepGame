# Dimensions (overworld + nether + end)

RepGame has no separate per-dimension coordinate spaces. A dimension is a
64-chunk band of the signed-8-bit chunk-y field — the narrowest field in the
packed natural-mob id (`net/packet.hpp`), so two high bits of chunk y give
four dimension slots and the low six bits are chunk y inside the slot:

| slot | dimension   | encoded chunk y              | encoded block y |
|------|-------------|------------------------------|-----------------|
| 0    | overworld   | -32..31                      | -1984..1983     |
| 1    | nether      | -96..-33                     | -5952..-1985    |
| 2    | end         | 32..95                       | 1984..5951      |
| 3    | repheim     | 96..127 and -128..-97 (wrap) | ±5952..7936     |

The overworld band is centered on y=0 so existing saves stay in slot 0.
Everything keyed on `ivec3 chunk_pos` — chunk files, block updates, entity
sync, the server — works unchanged; band separation (≈4000 blocks) is far
wider than the vertical load radius, so a torus never straddles two bands.
Portal travel applies Minecraft's **8:1 coordinate compression** — one block
in the nether is eight in the overworld: a source portal's x/z maps to the
destination anchor by /8 when nether-bound and *8 when leaving the nether
(`PORTAL_COORD_SCALE`, `portal_scale_coord`). Trips with the nether on
neither side keep x/z — the repgate (overworld↔repheim) is the in-game
case, landing on the mirror site since repheim is the same terrain at the
same coordinates; End trips ignore x/z entirely (fixed pad in, respawn
point out — see "End travel").

All helpers live in `include/common/dimension.hpp`:
`dimension_of_chunk/block_y/pos`, `dim_local_*` (band-local y),
`dim_world_*` (inverse), `dim_name`/`dim_from_name`, plus the WGSL-safe
`DIM_IS_*_BY` predicates above the `REPGAME_WGSL_GEN` guard — the mapgen
dialect (`docs/mapgen.md`) can use only the `#define` half of the header.

The band encoding is hidden from the player: user-facing y runs in the
**display frame** — every band reads overworld-like coordinates (blocks
-1984..1983, chunks -32..31). `dim_display_block_y`/`dim_display_chunk_y`
convert encoded→display (repheim's display y is the rep frame), and
`dim_encode_block_y(dim, y)` converts a display y back into a band,
folding out-of-band input modulo the span. `/pos`, `/tp`, `/setblock`,
`/fill`, `/summon` and the ImGui overlay's Player Pos line all use the
display frame, so a `/tp` y can never cross dimensions; debug-only
consumers (F12's `REPGAME_CAPTURE` log line, rep-dbg, results.jsonl)
keep the real encoded y.

## Per-dimension profile

`include/common/dimension_profile.hpp` is the policy table — skylight,
sky_style (procedural dome / End noise / fog void) + `has_weather`
(`docs/weather.md`), fog tint/range, ambient light floor, water evaporation, bed
explosions, natural spawns, the despawnable-mob cap, music set.
Gameplay/rendering code reads
`dimension_profile(dim)` rather than scattering `dim == DIM_NETHER`
checks. Repheim's row mirrors the overworld's (sky, water, safe beds,
natural spawns, overworld music) — it is another overworld.

## Terrain

`include/common/map_gen_nether.hpp` (`mgn_pick_block`) is the shared
nether generator in the multi-backend dialect — bedrock floor, a ~90-block
netherrack underworld (cave worms and big hollows fade out with depth
rather than clipping, so lava-filled voids get rounded beds),
basin-sagged lava lakes whose beds bowl toward their centres,
quartz/gold veins, glowstone veins plus
crystal clusters hanging from the cavern ceiling,
soul sand/soil, basalt veins, magma veins clustered in the lava-sea
band (patchy crust on the submerged seafloor and shorelines, flecks
shot through the basalt deltas — it also burns players standing on
it, `PLAYER_MAGMA_DAMAGE`), sparse natural `FIRE` on netherrack
surfaces and `SOUL_FIRE` on soul-valley tops (both emit light via their
block definitions), and pillars that fuse the cavern floor to
the roof — a sparse 2D field converges `floor_h`/`roof_base` onto a
vertically-wandering mid-band (no fixed "mid line"), so pillars are
terrain deformed into mountains fused into the ceiling with hourglass
pinches, not stamped columns; a separate masked field lays floating
shelf ledges through the mid-cavern that merge into pillars where they
touch, and carving bores windows and tunnels through both. The roof mass
is a bounded
`MGN_ROOF_THICK` layer over `roof_base` with carving held a few blocks
below the jittered bedrock cap, so the ceiling always keeps a netherrack
skin; past the cap the rest of the band is solid bedrock filler, so
digging/flying up ends in ~50 blocks of rock, not kilometres of caves.
`map_gen.cpp` dispatches on
`DIM_IS_NETHER_BY(y)` so CPU, CUDA, HIP and the WGSL/WebGPU path all pick
it up; `StructureGen::place` also stamps huge fungi (crimson/warped
stems, wart caps with embedded shroomlights, weeping vines on crimson,
twisting vines on warped)
onto the nylium crust — `place_nether_trees` in `structure_gen.cpp`
finds the up-facing surface by probing `gen_block_id` down the column
and roots a `SHAPE_FUNGUS` tree wherever the top cell is nylium, so
species follows the painted fungal-forest patches. The same nether
branch runs `place_nether_fortress`
(`src/common/structure_fortress.cpp`): deterministic nether-brick
fortresses — multi-section complexes: a two-storey keep linked by
stepped connectors to satellite halls, with corridors converging at
shared junction halls, plus bridge arms, platforms and towers —
anchored in the cavern band (deck at local y ~68–110, between the lava
sea and the roof mass) with loot chests and inert `MOB_SPAWNER` blocks;
layout, carving and loot are pure functions of world coords
(docs/mapgen.md "Structures"). Flat/block worlds
bypass dimensions entirely.

`include/common/map_gen_end.hpp` (`mge_pick_block`) is the shared End
generator — the band is void except an island layer around local y
~1990–2160: a fixed central end-stone dome at x/z 0 (flat top at
`MGE_ISLAND_Y`) holding ten obsidian pillars on a r=43 ring, the exit
fountain (a 3x3 `END_PORTAL` pool in a 5x5 bedrock ring) and the obsidian
arrival pad beside it; outer islands are noise-blob end-stone shelves
past the `MGE_GAP_R` moat, topped with branching `CHORUS_PLANT`/
`CHORUS_FLOWER` plants (`mge_chorus` — at most one per 7x7 cell: a 2..6
stalk trunk capped by a flower plus up to four 2-cell branch arms each
topped by a riser and flower; the footprint stays inside the cell so
plants never touch). `map_logic.hpp` dispatches on `DIM_IS_END_BY(y)` in every
backend. Chorus survival is `chorus_supported` in
`block_can_survive_at`: a cell is grounded on `CHORUS_PLANT` or a
colliding non-flower block, and `CHORUS_PLANT` cells can also hang on a
horizontal chain at most two cells long back to a grounded cell — so
breaking a trunk cascades out through its arm while the generated arms
stay alive.
`chunk_load.cpp`'s empty-chunk early-out only applies to the overworld
and repheim bands — its "above max terrain" bound would wrongly mark
End island chunks all-air.

Repheim (band 3) is **another overworld**: it runs the reworked
generator — `mg_column_info`/`mg_pick_block` from
`include/common/map_gen_fields.hpp`, the code new-terrain builds used
to select via `REPGAME_MAP_GEN_LEGACY` (now removed) — while the
overworld band keeps the legacy generator; both are compiled into every
backend and `map_logic.hpp` dispatches on the band (`DIM_IS_REPHEIM_BY`,
`DIM_IS_NETHER_BY`, `DIM_IS_END_BY`, else legacy). The band wraps, so
generators evaluate in a **rep frame** (`repheim_gen_block_y` /
`repheim_encoded_block_y` in `dimension.hpp`): rep frame y = band-local
y − 1984, i.e. sea level at 0 just like the overworld — repheim terrain
and structures are identical to a new-gen overworld at the same x/z. The
render-side sea plane follows too: `dim_sea_level_block_y(dim)` gives each
band's sea level in encoded block y, so the mirrored-water reflection pass,
the fog/murk split and the water composite's planar-vs-SSR pick all use
repheim's surface at its band seam instead of the overworld's y≈0.
`StructureGen::place` repoints the structure passes' frame too, so
trees/decorations/ores land the same way. The repgate (see *Portals*)
is the in-game path to repheim — gold ring, flint & steel, 1:1 x/z.
`/repheim` remains the portal-less debug drop; `portal_travel_no_build`
still refuses it.

## Lighting + environment

`has_sky = 0` in the nether gates the skylight model in `light_chunks.cpp`: no
column fills, no boundary sky seeds, no cascade sky contribution — the
band is lit only by lava/fire/glowstone/portal emitters. Rendering keys
off the profile too: `World::draw` swaps the panorama skybox for a
fog-colored void (`SkyBox` nether variant) with a short red-brown fog, and
the day/night factor is pinned dark. The profile's `min_ambient` is an
inherent light floor — `max()`'d with the player's Cave Brightness before
it reaches the shaders, so nether caverns stay dimly visible regardless of
that setting. `/pos` and the debug overlay report the
dimension name (`dim_name`) with y in the display frame.

### End rendering: noise sky + screen-space portal starfield

The End follows vanilla Minecraft's two procedural effects, both built on
two small tiling noises generated by `tools/gen_end_textures.py`
(`bitmaps/end_noise.png` — a bright low-contrast purple white-noise tile in
the style of vanilla's `environment/end_sky.png` — and
`bitmaps/end_stars.png` — a sparse star field). Neither is a Mojang asset;
regenerate with `python3 tools/gen_end_textures.py`. The shared GLSL lives
in `include/common/end_sky_glsl.hpp`.

- **End sky** (`object_fragment.glsl`, `u_IsSky && u_SkyStyle == SKY_END_NOISE`):
  the usual
  sky-sphere draw, but the fragment's normalized sphere position is
  dominant-axis cube-mapped and the noise tiles 16× per face edge, sampled
  at lod 0 with NEAREST filtering (no mip chain — the noise must stay
  crisp) and dimmed by vanilla's `#282828` tint. The sky pass skips the
  day/night factor in the End — the noise already carries the dimension's
  fixed darkness. The no-framebuffer fog path in `chunk_fragment.glsl`
  mirrors the same cube-mapped sample (`u_SkyStyle` on the chunk shader) so
  distant terrain dissolves into the same noise. Fog targets the noise
  average (`SkyBox` keys the End off the profile's `sky_style` rather
  than `has_sky` — the End has no skylight but does have a sky).
- **End portal/gateway blocks** (`chunk_fragment.glsl`, keyed on the
  `TEX_END_PORTAL`/`TEX_END_GATEWAY` atlas layers): truly screen-space —
  UVs come from `gl_FragCoord / u_ViewportSize`, so the starfield is glued
  to the screen and the plate reads as a window into the void. The effect
  stacks a dark background layer (end noise × `#06191C`) plus 15 additive
  star layers (16 for the gateway) with vanilla's per-layer
  rotation/scale/offset constants and color table; layers scroll slowly on
  `u_Time` (frozen in captures, which pin time). The static
  `end_portal`/`end_gateway` atlas tiles survive only as inventory/icons.

## Portals

`include/common/portal.hpp` — `portal.cpp` (world helpers) +
`portal_travel.cpp` (per-tick `PortalState` on `RepGameState`). Two portal
kinds share all of this machinery via `PORTAL_KINDS`
(ring/interior/min-size): the nether portal (`OBSIDIAN` ring, `PORTAL`
interior, min interior 2x3) and the repgate (`GOLD_BLOCK` ring,
`REPHEIM_PORTAL` interior — the portal flipbook recolored gold — min
interior 1x2).

- **Frame**: a ring of the kind's material, interior up to 16x25
  (`PORTAL_MAX_INTERIOR_W/H`), detected by `portal_find_frame` from any
  AIR/FIRE/SOUL_FIRE/interior cell — each kind tried in turn, the
  match recorded in `PortalFrame::kind`.
- **Ignition**: `portal_ignite` validates the ring and fills the interior
  with the kind's portal cells — each a `PlayerBlockPlacedEvent`, so
  ignition syncs in multiplayer. Flint & steel use and placing a fire /
  soul fire block on an interior cell call it. An obsidian frame in
  repheim never ignites; use a repgate there.
- **Survival**: `portal_cell_survives` (the `block_can_survive_at` rule)
  requires runs to the kind's ring through its own interior cells along
  both in-plane horizontal directions and vertically — breaking any
  frame block pops the adjacent cell, cascading through the whole
  interior.
- **Travel**: `repgame_portal_tick` counts `PORTAL_TRAVEL_TICKS` (80)
  inside a portal, then `portal_travel` scales the source frame's
  interior centre x/z by the 8:1 ratio into the destination anchor
  (`dst_center`), drops the player on generated ground near it
  (`hold_feet`), and freezes them there — each
  pending tick re-snaps position and zeroes velocity until the
  destination resolves.
- **Readiness** (`portal_destination_ready`): the resolve waits for
  (1) the loader window to reach the hold chunk, (2) every chunk
  overlapping the search box (dst_center x/z ± `portal_search_radius`:
  `PORTAL_SEARCH_R` = 64 in the overworld, 64/8 = 8 in the nether, so
  both directions link the same ~64-overworld-block area; full
  destination y band) inside the *active* window to be `CHUNK_LIVE`, and
  (3) in multiplayer, `CHUNK_DIFF_DONE` confirmation of every diff box
  sent when the gate first passed (a snapshot — new requests can't
  extend the wait; if a reconnect resets the counters so sent drops
  below the target, `portal_destination_ready` re-snapshots). The gate
  never gives up early anymore: `PORTAL_RESOLVE_TIMEOUT_TICKS` is a
  soft timeout that only logs "still waiting" once, and the hard cap
  `PORTAL_RESOLVE_GIVEUP_TICKS` (60 s) resolves without building —
  `portal_find_nearest` may still adopt an already-loaded portal, but
  if none is found the player is simply left at `hold_feet`. Building
  on chunks whose diffs never landed is what planted a new frame
  beside the real portal, so the give-up path clears `pending_build`/
  `pending_carve` and writes nothing.
- **Early adopt**: while the gate is unmet, every
  `PORTAL_ADOPT_SCAN_TICKS` (~0.5 s) `portal_try_adopt` re-scans the
  box's live chunks; a PORTAL cell can only sit in confirmed chunks, so
  the first one found moves `hold_feet` inside its plate and the player
  waits *there* — the eventual release is a no-op teleport instead of a
  visible snap from the predicted site to the real portal. A nearer
  portal in a still-unsettled chunk can still win at resolve.
- **Resolve**: `portal_find_nearest` scans the box's live chunks for the
  closest existing PORTAL cell (horizontal distance to dst_center, |dy|
  tie-break) and the player is stood inside its plate; otherwise the
  build site is picked from the *loaded* world (spiral from dst_center,
  not the hold point) and any candidate whose clearance volume —
  u in [-2, w+1], v in [-3, 3], y in [0, h+2] — holds a portal cell,
  ring block or BEDROCK is vetoed, so a new frame never overlaps or
  carves into an existing one. A built frame copies the source's axis,
  interior size and kind; landing inside any portal sets `must_exit` +
  `PORTAL_COOLDOWN_TICKS` so you don't bounce straight back —
  `must_exit` is only released on loaded non-portal ground.
- **Site order** (`portal_find_spot`): portal travel (and `/nether`,
  `/overworld`) clamps every pass to `portal_max_drift` — 7 blocks
  nether-bound (the next trip from the same overworld portal only
  searches ±8, and the return trip multiplies the drift by 8 against the
  ±64 overworld box), unclamped (48) overworld-bound. It tries a *dry*
  floor (no fluid in the cavity), then a **floating** site — a column
  open down to a lava/water surface (`portal_column_float`) gets the
  frame one block above the surface on a slab of the ring's material
  one cell wider than the ring's bottom row on every side
  (`portal_build_platform`, which fills only air/fluid cells) — then the
  old scans (wet floor, embedded surface, the lava-sea/sea-level ledge —
  which also gets the slab). `portal_travel_to_dimension` skips the link
  passes and the cap.
- **Carve**: `portal_carve_pocket` still opens a pocket around embedded
  sites, but never writes over either kind's ring or interior, or
  BEDROCK.
- **Repgate travel**: `repgame_portal_tick`'s `REPHEIM_PORTAL` branch
  pairs overworld↔repheim only (a repgate in the nether or end does
  nothing): same dwell, hold-and-resolve, adopt and build logic, but the
  anchor is unscaled x/z and `PortalState::pending_kind` carries
  `PORTAL_KIND_REPHEIM` so the destination frame is built (or adopted)
  in gold — a repgate in repheim returns to the overworld. The site
  scan lands on the same column search `/repheim` uses (`portal_scan_block_y`
  through `repheim_encoded_block_y`). `/overworld` from repheim picks
  the same kind (`portal_travel_no_build`), so its adoption search finds
  repgates rather than dropping the player at a nether portal.
- **End frames**: a horizontal 5x5 ring of `END_PORTAL_FRAME` (the
  generated fountain uses `BEDROCK` in the same role) around a 3x3
  interior, corners ignored — `end_portal_find_frame` /
  `end_portal_ignite` / `end_portal_cell_survives` in `portal.cpp`.
  Eyes of ender light it, not flint & steel: right-clicking a frame
  with `ENDER_EYE` seats the eye (`end_portal_insert_eye` — a
  display-state write flipping `display_id` to the hidden
  `END_PORTAL_FRAME_EYE` render variant; the cell id never changes, so
  picks, drops and ring detection are unaffected), and once all twelve
  frames of a complete ring hold one, `end_portal_complete_ring` fills
  the interior with `END_PORTAL`. The `END_PORTAL` block
  is MC's 12/16-tall plate (`scale` in `data/blocks/end_portal.json`;
  travel checks the cell, not the box). Bedrock's
  `textures/blocks/end_portal` is a rounded sprite with transparent
  corners, so the `end_portal` entry in `data/textures.json` `extract`s
  interior patches over them to make the tile opaque. The frame's own
  tiles are Bedrock's real set — `endframe_top`/`endframe_side` over an
  `end_stone` bottom and backing rows. The frame geometry is the 13/16
  base plus the seated eye cube on the display variant, whose protruding
  box samples the direct `endframe_eye` tile (see `docs/blocks.md`).
- **End travel**: `repgame_portal_tick`'s `END_PORTAL` branch — standing
  in a pool for `PORTAL_TRAVEL_TICKS` goes to the End's obsidian pad
  (fixed, beside the fountain — no x/z mapping, no destination build,
  no 8:1 scaling; `portal_travel_end`); standing in END_PORTAL inside the
  End returns the player to their **respawn point** — the recorded bed,
  else the world-spawn column (`portal_return_from_end` →
  `repgame_goto_respawn_point`, the death respawn minus the vitals
  reset, resolved by the `spawn_pending` ground snap). The pad wait
  (`pending_platform`) just holds the player until the pad's chunk is
  live.
- `/end` takes the same fixed-pad trip as an end portal; `/overworld`
  from the End takes the fountain's respawn-point return instead of the
  portal-style x/z drop.
- `/repheim` (`chat_commands.cpp`) is the portal-less debug path to the
  repheim band: the same landing-column search at unscaled x/z, no frame
  built. The scan runs the overworld's [-90, 300] window in the rep
  frame — `portal_scan_block_y` maps each row through
  `repheim_encoded_block_y` — so below-sea floors (encoded in the band's
  wrapped HI half) are reachable. Likewise `portal_band_span` returns the
  wrapping span for repheim and its consumers filter chunks to the band,
  since no single contiguous encoded range covers it.
- `/nether` and `/overworld` (`portal_travel_no_build`) run the real portal
  trip minus the frame: 8:1-scaled anchor, hold-and-resolve freeze,
  early/resolve adoption of an existing PORTAL cell, pocket carve on
  embedded sites — but the resolve lands the player on the site instead of
  building a frame (`PortalState::pending_no_build`).

## Rules

Per the profile: water placement evaporates in the nether
(`bucket.cpp`), beds explode on sleep attempts (`player.cpp`), and the
music set switches (`audio.cpp` `MUSIC_SET_*`). The nether runs the same
two natural-spawn paths as the overworld but on its own table: the
fresh-chunk roll and the despawnable spawner are both gated per type by
`MobTypeDef::spawn_dims`, so nether chunks roll zombified piglin herds
(on netherrack/crimson nylium) and wither skeletons (soul sand,
netherrack, blackstone), and the
2 s spawner picks zombified piglin .7 / wither skeleton .3 instead of the
overworld zombie/skeleton/creeper mix (docs/mobs.md). The End rolls
endermen on end stone — `MOB_ENDERMAN` gained the `DIM_END` bit and
`END_STONE` floor — and the night spawner applies the spawn_on
whitelist in the End too. Repheim shares the overworld's spawn sets:
every `DIM_OVERWORLD` spawn_dims bit is ORed with `DIM_REPHEIM`.

## Multiplayer

`NET_PROTOCOL_VERSION` is 24 — v18 introduced the dimension band and
v19 dropped the floor heightfield's mid-frequency octave (base-terrain
contract changes); v20 added `CHUNK_DIFF_DONE` so clients can tell when
a request box's edits have all been applied (portal travel's
readiness gate); v21 raised the nether stack and added basin lakebeds;
v22 added nether fortresses; v23 fills band 2 with the End generator;
v24 fills band 3 with the repheim band's reworked terrain and retires
the 0x80 generator-selection bit (all base-terrain contract changes).

Remote avatars are dimension-filtered in `multiplayer_avatars.cpp`:
`update_position` despawns the mob when a position packet lands in a
different band and respawns it on re-entry — but keeps the streamed
`eye_pos_map`/`eye_height_map`, so `/tp <player>` works even for a hidden
player. `fill_remote_targets`/`fill_remote_feet` have `DimensionId`
overloads so mob targeting and cart shoving can't reach across bands.
Non-player entities need no filter: bands are ~4000 blocks apart, so
items/arrows/bodies/vehicles are always torus-local.

## Tests

- `test_dimension.cpp` — band classification (incl. the signed wrap),
  local/world round-trips, profiles, mob-id band separation, nether
  terrain properties (roof/floor/caverns/lava sea/no overworld blocks),
  end terrain (island/fountain/pillars/moat/outer islands/chorus),
  portal detect/ignite/survive/cascade and travel incl. end rings and
  the repheim band edge.
- `tests/scenarios/nether_portal.rds` — scripted real-world walk:
  build + `ignite`, dwell-travel both ways, break-frame cascade.
- `mp_test.py` `dimension` scenario — two clients, avatar hiding and
  `/tp <player>` across bands.
