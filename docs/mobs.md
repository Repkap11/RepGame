# Mobs

Client-local mobs — passive pig, cow, chicken, sheep, bee, cat and dog plus
hostile zombie, creeper and skeleton in the overworld, zombified piglin,
wither skeleton, blaze and ghast in the nether, and the enderman in both —
and network-driven remote players (`MOB_PLAYER`),
driven by a type table and models imported from Bedrock
`geo.json`. Simulation (gravity, collision,
auto-jump, buoyancy, idle/wander/panic AI, hostile chase/fuse/ranged AI, hit
flash, death tip-over) runs
in `MobManager::tick` (`src/common/mobs.cpp`); rendering rebuilds one
instanced `RenderChain<ParticleVertex, MobPartInstance>` per frame from
CPU-evaluated bone transforms (`mob_vertex.glsl` + `object_fragment`;
negative `v_flash` is a red hurt tint, positive is the creeper's white
fuse flash). Mobs are drawn in both the main
and reflection passes and share the chunk light sampling. The auto-jump
hops a blocked mob over a wall only when the wall's real collision top
(`Collision::block_collision_top`) is within a block of its feet —
fences and closed gates occupy one cell but collide 1.5 high, so a mob
pressing against one waits instead of hopping forever. Landing on slime
(`bounciness`, `Collision::landing_bounciness`) reflects the impact speed
instead of zeroing `vel.y` — mobs bounce in decaying hops like the
player, with no fall damage to skip (mobs don't take any).

Entity crowding is soft and horizontal-only. After ordinary mob physics,
`MobManager::tick_crowding` broadphases hitboxes through a unit-cell x/z
spatial hash, applies a bounded positional separation impulse along the
shallower overlapping horizontal axis (`MOB_CROWD_RESPONSE`,
`MOB_CROWD_PAIR_MAX`, `MOB_CROWD_TOTAL_MAX`), and terrain-resolves that
motion with `Collision::move_box`. There is no vertical entity collision:
vertically overlapping hitboxes separate only in x/z, so mobs can still
share a column rather than acting as solid cylinders. Only locally owned,
live, non-seated mobs are repositioned. Mirrors and remote player avatars
act as constraints whose owning client applies that entity's share; the
resulting positions propagate through ordinary entity sync. `no_ai` and
chunk-frozen mobs are immovable constraints, while dying/seated mobs and
avatars whose sender no-clips or is dead (`crowd_collides`) are ignored.
The local player participates when physically pushable; MobManager returns
the terrain-resolved displacement as `MobTickOutput::player_push` and
`RepGame::tick_entities` applies it directly to the camera, so the push is
not input velocity, knockback momentum, or fall distance. Capture/frozen
mode skips crowding to keep scripted poses exact.

Wandering is a pick-align-commit cycle: an idle mob (`ai_state == 0`,
2–6 s) picks a ground column within ±8 blocks — validated against terrain
the mob can actually cross, so the random walk doesn't ratchet uphill.
Walkers need a surface within one hop up or a 3-block drop of their feet —
a probe that ends inside a hillside reports the slope's interior as
"ground", lands outside that band, and is rejected like a cliff. Flyers
(`hover_h > 0`) probe a tall window with the water-counting hover scan —
a bee picks a valley floor or a ridge crest equally. The mob steers toward
the pick at up to
4°/tick only until aligned (|Δyaw| ≤ 2°), then *locks* the heading
(`leg_locked`) and walks it straight — it never re-aims mid-leg. A leg
ends on arrival, overshoot (the mob has walked past the pick), or a
distance-scaled timeout (~1.5× the walk plus 1 s, capped at 20 s), then
the mob idles and re-picks. Constant-velocity legs are deliberate: they
read less twitchy and, in multiplayer, dead-reckon perfectly — a locked
walker emits no `ENTITY_STATE` at all. A leg pinned on collision
(`blocked_ticks` > ~0.5 s of pushing with <30% progress) latches a
stand-still for the rest of the leg — speed 0, frozen heading — instead
of grinding the wall and streaming dead-reckon corrections for a mob
going nowhere (the counter only clears when the leg ends; see
`netsync_stale` in `docs/entities.md` for why silent walkers still
check in every couple of blocks).

Hostiles target the player only while targetable
(`MobTickInput.player_targetable` = not peaceful + not no-clip; in-game
that means `RepGame::player_targetable` — `state.peaceful` is the pause
menu "Mobs" toggle, persisted in `player.dat`. `MobTickInput`/`MobTickOutput`
carry `player_hits` and `explosions` per tick). They acquire within 16
blocks, drop past 24, and chase at `chase_speed` (10°/tick max turn);
untargeted hostiles wander like passives but don't panic when hit.
Remote-player targets come from `fill_remote_targets(dim)` — players in
another dimension band are never valid (`docs/dimensions.md`).
Zombies melee in reach (mob half-width + 0.3 + 0.5, |dy| < 1.5) with a
1 s cooldown → a `MobPlayerHit`, handled by `RepGame::player_hurt`
(knockback away from the hit + a hop off the ground + the `player_hurt`
sound pool, then `damage` half-hearts through the `player_damage` funnel
— docs/player.md). In daylight (`light_daylight_factor > 0.8`, head sky
light ≥ 0.95, not in water — see `mob_burns_in_daylight`) types with
`MobTypeDef::burns_in_daylight` (zombie, skeleton) burn at
1 hp/s with hurt flash/sound and no knockback; nether mobs and creepers
never burn. Creepers chase like
zombies, stop within 3 blocks, hiss for ~1.5 s (the `fuse` sfx +
`MOB_ANIM_SWELL` growing/white-flash render), and defuse if the player
gets > 7 away; at fuse end they push their position to
`out->explosions` and are removed — `RepGame::tick` turns each entry
into a `TntExplodeEvent` with a null `primed_entity` (null is a safe
no-op in `World::despawn_primed_tnt`/`PrimedTnt::despawn`).
Skeletons (`MOB_AI_HOSTILE_RANGED`) are archers: they face the target
but never close to melee — they approach past `MOB_RANGED_FAR` (14),
strafe on a ±65° orbit inside the band (re-rolling the strafe direction
every 1–3 s), and backpedal diagonally under `MOB_RANGED_NEAR` (5),
walking on a `strafe_yaw` separate from the body `yaw` so they slide
sideways while aimed. Every ~2 s (randomized 1.6–2.4 `attack_ticks`),
with the target inside `MOB_RANGED_SHOT_RANGE` (16) and a clear
`RayTraversal::find_block_from_to` pick line from eye to chest, they
push a `MobArrowShot` — `arrow_aim_vel` ballistic velocity at the
slower `MOB_ARROW_SPEED` (0.35) plus range-scaled horizontal jitter —
to `out->arrow_shots`, and `RepGame::tick_entities` spawns it as a
`mob_fired` `ArrowEntities` arrow (docs/entities.md): those shots test
the player hitboxes instead of `mobs.raycast`, so a skeleton can't
friendly-fire another mob and can't be hit by its own arrow. A
`fall_cap` per type limits downward speed (chickens and bees glide at 0.02).
Endermen (`MOB_AI_HOSTILE_MELEE`) are the 2.9-tall end mob — 40 hp and a
harder melee hit than the zombie. MC's neutral/provoked AI (aggro on eye
contact), teleport and block carrying don't exist here, so they're
always-hostile like the zombified piglin. They spawn in the overworld via
the night spawner and in the nether's warped (green nylium) forests: the
fresh-chunk roll only takes `WARPED_NYLIUM` floors and the nether night
spawner honors `spawn_on` too. Drops 0-1 `ENDER_PEARL`.
Blazes (`MOB_AI_HOSTILE_BLAZE`) are nether archers: they hover ~1 block
off the ground (`hover_h`) and share the skeleton's strafing stand-off
band, but the attack is a 3-shot fireball volley — when the attack
cooldown clears with a clear pick line, `volley_ticks` counts 15 down
to 0 firing one flat-trajectory `mob_fired`+`fireball` arrow every 5
ticks (no gravity/drag, bursts on block impact instead of sticking,
billboard `FIRE_CHARGE` sprite — docs/entities.md), then a ~4 s
cooldown. Pressed against the player they hit on contact like a melee
mob instead. There's no natural spawn (`spawn_chance` 0): the
`BLAZE_SPAWN_EGG`, `n`-key debug cycle or `REPGAME_MOB_TEST` place them.
The `MOB_ANIM_BLAZE_RODS` animator reproduces `animation.blaze.move`:
the 12 `upperBodyParts` bones all share one cube at the centre, and
per-bone position offsets ride them on three rings around the head —
outer r=9 at -360°/s, middle r=7 at +108°/s, inner r=5 at -180°/s, with
fixed y offsets (+2, -2, -11 px) and a ±1 px per-rod bob. The orbit runs
on `Mob::anim_phase`, a constant-rate tick clock (`wing_phase`'s
state-varying rate would speed the rings up while flying). Drops 0-1
`BLAZE_ROD`.
Ghasts (`MOB_AI_HOSTILE_GHAST`) share the blaze's strafing stand-off AI
but keep a wider band (~12–24 blocks), acquire targets out to 32 (drop
past 48) and shoot at 30 (`MOB_GHAST_SHOT_RANGE`). The volley is a
single fireball: `volley_ticks` counts a ~0.4 s `ghast_charge` scream
down to 0, firing once at tick 5, then the ~4 s cooldown. The model is
authored at 1/4.5 scale (the Bedrock geo is 4.5 pixels/texel) and
`MobTypeDef::model_scale` renders it back up; `MOB_ANIM_GHAST_TENTACLES`
sways the nine `tentacles_N` bones on a per-tentacle phase off
`wing_phase`, and the skin swaps to the open-mouth `ghast_shooting`
variant while a shot charges. They hover ~6 blocks up and spawn
rarely on nether wastes floors (`spawn_chance` 1/20, herds of 1–2) plus
through the night spawner at weight 0.1; `GHAST_SPAWN_EGG`, the `n`-key
cycle or `REPGAME_MOB_TEST` place them. Drops 0-1 `GHAST_TEAR` and
0-2 `GUNPOWDER`.
`hover_h` > 0 swaps gravity for a spring easing the feet to `hover_h`
above the highest ground found in the mob's own column and a look-ahead
column scanned from above the head — a ledge or tree canopy reads as
raised ground so a flyer climbs over obstacles instead of auto-jumping.
The look-ahead (`hover_ground_ahead_at`) also checks the opening under the
solid run it finds: a gap tall enough for `hover_h` + the hitbox (a
2-high doorway) reports the floor below, so the bee flies *through*
doors instead of over the wall.
The water surface counts as ground (skim, don't dunk); with no ground in
range the mob falls normally. A dying hoverer drops while tipping.
`standing` stays false in flight, so `MOB_ANIM_WING_FLAP` holds the fast
airborne rate. The bee hovers at `hover_h = 1`.

Breeding (pigs, cows, sheep, chickens, bees, cats, dogs — `MobTypeDef::breed_items`
lists
each type's foods: pigs eat carrots/potatoes/beetroots, cows and sheep
wheat, chickens wheat or beetroot seeds, cats raw `COD`/`SALMON`, dogs raw
`BEEF`/`PORKCHOP`/`CHICKEN`/`MUTTON`; the bee
instead sets
`breeds_with_flowers`, which counts every `is_flower` block — members of
the `"flowers"` item tag in `data/item_tags.json` — as food, keeping a
single flower in `breed_items[0]` only as the `feed` debug command's
default): a passive mob within
`MOB_TEMPT_RANGE` (10 blocks, ±4 y) of a player holding its food drops the
wander AI and follows (`MobTickInput::held_item`; remote held items are
synced for display only, so only the local player tempts). Tempting ignores a
no-clipping player but not the hostiles toggle — peaceful worlds still
tempt. Right-clicking a breedable
mob while holding a valid food calls `MobManager::feed` — an adult
enters `love_ticks` (no expiry: love lasts until the mob mates), a baby
sheds ~10% of its
remaining growth. Feeding marks the mob `touched` so it persists like
penned livestock. Love only changes the AI when a partner exists: seeking
the nearest same-type mob also in love outranks tempting and wandering
(panic still wins), but a mob in love with no partner keeps following food
and wandering as usual. When both are in love they path to each other and
the pair check at the end of `tick` spawns a baby at their midpoint
(`age_ticks = -MOB_BABY_AGE_TICKS`, ~5 min at `MOB_BABY_SCALE` = 0.5 for
collision/raycast/eye/render scale) and starts both parents'
`breed_cooldown` (~2 min, blocks re-feeding). Babies count up to adult
and drop nothing when killed. Grow-up doubles the hitbox in one tick —
a baby pressed against a wall/fence would overlap the block and tunnel
through it (check_move only clamps face crossings), so reaching adult
flags `needs_unstick` and `tick_mob` pushes the mob back to free space
via `Collision::unstick` (also set by a growth-finishing `feed`). Right-click feeding a mirrored mob goes
through `ENTITY_ACTION`/`NET_ACTION_FEED` — the owner validates the item
against `breed_items` before applying (see `docs/entities.md`); baby
state rides `NET_MOB_FLAG_BABY` + `NetEntityRecord.age_ticks`, and
`MobFileRecord::grow_ticks` persists it (`docs/persistence.md`).
Breeding feedback is red-heart particles (`HeartParticles`): feeding
opens a `heart_ticks` window (~5 s, one heart per ~0.5 s; on mirrors the
`NET_MOB_FLAG_LOVE` rising edge opens the same window), a burst
over a newborn, and a smaller puff when a baby eats. The window is
bounded because love itself never expires — keying emission to
`love_ticks` would accumulate particles without bound. Emission runs
inside `MobManager::update_render` so hearts interpolate with the
render frame; capture mode skips it to stay deterministic. Mobs
also trample: landing on `FARMLAND` after >0.5 blocks of real fall pushes
the cell to `MobTickOutput::tramples` and `RepGame::tick` converts it to
dirt — same model as the player trample (`docs/player.md`).

Dogs are passive tamed-wolf-style mobs: nine collar-and-coat skin variants
(`MobTypeDef::skins`/`variant`), packs of 2–4 in the deterministic grass
roll, meat breeding, no item drops, bark/hurt/death/step sound pools, and a
raised tail rest pose. There is no taming, sitting, or owner AI — feeding is
the breeding interaction shared with the other passive types.

Shearing (sheep — `MobTypeDef::shear_drop` is the per-type opt-in):
right-clicking an unshorn adult with `SHEARS` calls `MobManager::shear`,
which sets `sheared`, marks the mob `touched`, plays `sheep_shear` at the
feed distance falloff, and the caller spawns `shear_drop` (1–3
`WHITE_WOOL`) where the mob stood via `RepGame::spawn_mob_shear_drop`.
Shears are a stack-1 tool and aren't consumed. While `sheared` the mob
renders `MobTypeDef::sheared_model` (the sheared body under the wool
layer — `MOB_MODEL_SHEEP_SHEARED`, imported from Bedrock's
`geometry.sheep.sheared`); `spawn_any` allocates part instances for the
larger of the two cube sets so the swap never reallocates, and
`update_render` zero-fills the spares. The state rides
`NET_MOB_FLAG_SHEARED` through the wire — its rising edge plays the snip
on mirrors — and `MobFileRecord::flags` on disk; right-click shearing a
mirrored mob goes through `ENTITY_ACTION`/`NET_ACTION_SHEAR` like a feed
(the owner validates the claimed `item` against `SHEARS`).

Wool regrows by grazing: a shorn sheep idling on `GRASS` starts a ~2 s
`graze_ticks` graze (~1/(2.5 s·UPS) — `MobManager::tick_mob`) that pins
the AI and dips the head instead of the player look-at; a woolly sheep
never starts (Java's ambient graze is deliberately skipped — grass out
of tick range can't spread back, so remote pastures would end as dirt).
Finishing over still-`GRASS` ground pushes the cell to
`MobTickOutput::grazes`, clears `sheared`, and sheds ~10% of a baby's
remaining growth; `RepGame::tick` converts the cell to `DIRT` (no drop,
no debris, same `repgame_convert_block` hand-off as tramples). Panic or
losing the ground aborts a started graze.

The night spawner runs inside `MobManager::tick` (off under
`REPGAME_MOB_TEST`, capture mode, fly mode, `REPGAME_MOB_SPAWNER=0` and
in dimensions whose profile clears `natural_spawns` — `docs/dimensions.md`):
every 2 s, while fewer than the dimension's `mob_cap` despawnable
hostiles live (12 overworld, 24 nether — the nether runs denser), up to 4
attempts pick a random ring 24–44 blocks out, scan down from
player_y + 16 to player_y − 63 (the despawn bound — anything deeper would
be culled next tick) for a colliding top block — leaves never count as a
spawn floor (`mob_terrain::spawn_floor_at`), so the scan passes through
the canopy and mobs materialize on the trunk or ground under trees, never
on the leaves themselves (they can still *stand* on leaves fine) — with 2
standable
(non-colliding, non-liquid) cells above — re-checked to `ceil(hitbox_h)`
cells for the rolled type so tall mobs don't spawn into ceilings —
inside a `CHUNK_LIVE` chunk, and
spawn where `hostile_spawn_light_ok` (Java 1.18+ rule, raw light units:
block light must be level 0, and `max(sky * daylight, block)` must floor
to a level <= a per-attempt roll uniform in [0,7])
holds — `persistent=0` + `despawnable=1`. Before the light read, the feet
cell must also pass `ChunkLoader::light_settled_at` — CHUNK_LIVE is
published before the finalize job runs and an unconverged volume reads
sky 0 (a noon meadow would look dark), so attempts on unfinalized, stale
or still-queued columns are deferred to a later cycle and counted in the
`light_unsettled` spawn_diag field. The type picked is a weighted
roll over `MobTypeDef::night_spawn_weight` among types whose `spawn_dims`
bit covers the player's dimension: zombie .4 / skeleton .3 / creeper .3 in
the overworld, zombified piglin .7 / wither skeleton 1.0 / ghast .1 /
enderman .15 in the nether, and enderman .15 in the overworld.
A non-empty `spawn_on` list whitelists the floor block on this path too
(`mob_spawn_floor_ok`), nether picks only: the wither skeleton's
nether-brick list ties it to fortress floors, the ghast takes
netherrack/soul sand/blackstone, the enderman warped nylium only, and
the piglin's list covers the whole natural nether floor family
(netherrack, soul sand/soil, basalt, blackstone, both
nyliums) — nether brick deliberately excluded so fortress floors stay
wither-only — while overworld picks and the night-only hostiles' empty
list accept any dark surface. In
the nether sky light is always 0, so the gate reduces to block light
level 0 — only fully dark floors spawn (torch-lit or lava-lit ground
doesn't). The gate reads the exact feet cell's light
(`ChunkLoader::light_raw`), not a bilinear sample. Wander picks and
both spawn paths veto liquid cells, so mobs don't spawn or path into
oceans and lava seas.
Despawnables are removed > 64 blocks out, randomly at
1/(8·UPS_RATE)/tick past 40, or when their feet chunk leaves
`CHUNK_LIVE`, and are never persisted.

`MAX_MOBS` (256) caps only non-seed population — the night spawner
gates on `under_mob_cap()` (owned non-mirror, non-avatar, non-natural
count). Seed-derived naturals are exempt: the deterministic roll bounds
the farm-animal population, so a loaded window full of livestock can't
starve hostile spawns. Everything else passes `capped=false` and always
goes through: spawn eggs, the `n` key, `dbgcmd::mob`, `REPGAME_MOB_TEST`
fixtures and every adopted record (persisted restores and natural roll
products alike). It is not a storage or render limit:
`spawn_any` never refuses, so avatars, mirrored mobs and owned transfers
always fit, and the live count can exceed the cap.

- `REPGAME_MOBS=0` — disables local mobs (spawning, simulation,
  persistence) but NOT remote players: `spawn_remote` and remote
  rendering still work.
- `REPGAME_MOB_SPAWNER=0` — disables only the night spawner.
- 2009scape bridge mode — while the MCP agent named `2009scape-bridge`
  is attached (`MobManager::bridge_mode`, set from the hello/generation
  lifecycle in `mcp_server.cpp`), mobs only come from the bridge's
  `sync_mobs`: the night spawner, `adopt_chunk` record loads (natural
  roll products and file restores alike), the MP owner re-roll and
  `spawn()` itself are all gated off, and enabling culls any local mobs
  already live. Remote/mirror mobs (`uid != 0`, `net.mirror`) are
  untouched.
- `REPGAME_MOB_TEST="type,x,y,z,yaw[,pitch[,sneak[,item]]][;...]"` — exact
  deterministic spawns (non-persistent; also disables natural spawn and
  mobs-file loading for the run). `player` entries spawn a remote
  `MOB_PLAYER` at feet position through `set_remote_pose` (the optional
  pitch is the look pitch; the optional sneak is 0..1 and drops the eye
  height `sneak * PLAYER_SNEAK_EYE_DROP`). The optional trailing `item`
  is an item/block JSON name resolved by `item_id_from_name` — the remote
  player is drawn holding it (`set_remote_held_item`); unknown names log
  a warning and hold nothing.
- Capture mode (`REPGAME_CAPTURE`) freezes mob AI and physics — spawn
  poses are as authored, no falls or wandering mid-capture.
- `Mob::no_ai` is the per-mob variant of that freeze (used by the block
  world's `spawn_block_world_showcase` line-up): `tick_mob` returns right
  after the hurt/death bookkeeping, skipping targeting, daylight burn,
  grazing, look-at, wander/panic, physics, knockback and ambient sounds.
  The mob can still be hit (hurt flash + tip-over death) but never moves.
- `n` — debug spawn key: drops a mob three blocks in front of the
  player, cycling pig → cow → chicken → sheep → zombie → creeper → bee →
  cat → dog → skeleton → zombified_piglin → wither_skeleton → blaze → ghast →
  enderman on successive presses (`MobManager::spawn_in_front`; edge-triggered
  through `Input`, handled in `RepGame::tick`, persistent, uncapped).
  The ImGui overlay shows `Mobs: <n> (players <m>)` — remote players
  count separately.
- Spawn eggs — `data/items/<type>_spawn_egg.json` (one per non-remote
  type; `MobTypeDef::spawn_egg` binds item → type and
  `mob_type_for_spawn_egg` resolves it). Right-clicking a block face
  hatches the mob in the cell a placed block would go, facing the player
  (persistent, uncapped; survival consumes one — `player.cpp`, same
  pattern as bone meal). Block interactions still win: clicking a chest
  opens it unless sneaking.

### Mob stress world (`REPGAME_MOB_WORLD`)

A debug world for measuring how mob tick/render cost scales with
population. `make linux-run-mobs MOBS="<spec>"` (default `500`) launches
it; the spec is

```
REPGAME_MOB_WORLD="<count>[,ai=0|1][,max=<n>][,<type>...]"
```

- `count` — initial population and the held target (clamped to
  `MOB_STRESS_MAX`).
- `ai=0` — start frozen (`Mob::no_ai`): render + animation cost only,
  no AI/physics.
- `max=<n>` — arena capacity (default `count`); the ceiling of the
  ImGui target slider.
- `<type>...` — `mob_types[]` names cycled round-robin (default every
  type, including the `player` avatar, which holds a torch so the
  held-item chains are exercised).

Parsing and the layout live in `common/mob_stress.hpp`
(`mob_stress_parse`, `mob_stress_arena_cell`, `mob_stress_cell_pos`).
`repgame_mob_world()` implies `repgame_block_world()`, so terrain, disk,
network, the night spawner and the natural roll are all off exactly as in
the block world. `MapGen::block_world_cell` swaps in the arena: sandstone
at y≤0, a 2-high stone wall ring just outside a square interior of
`ceil(sqrt(capacity))` cells per side (`MOB_STRESS_SPACING` blocks apart,
centered on the origin), air elsewhere. Flyers (ghast, blaze, bee) can
cross the wall.

`MobManager::init_stress` fills the grid. While the spec is enabled
every mob in the manager is a stress mob: `tick()` rebalances once a
second (`stress_rebalance` — refill to `stress_target` in the same
grid/type rotation after undead burn, creeper fuses or kills, and trim
the newest past it). The player starts creative and flying behind the
+z wall, facing the arena. The ImGui overlay ('g') shows a **Mob Stress**
panel — live/target/capacity, frozen and avatar counts, a target slider
and an "AI + physics" toggle (`set_stress_target` / `set_stress_ai`);
it's interactive while the cursor is free (open the pause menu or
inventory).

Measurement: the `mob-stress` rep-dbg scenario parks the camera over the
arena with `REPGAME_PROFILE=1` and reports the `mobs_tick`,
`mobs_render`, `mobs_draw` (both draw passes), `world_draw` and
`arrows_tick` scopes plus the metric record's `mobs` population block —
docs/debug-tools.md has the sweep recipe.

Remote players: `MultiplayerAvatars` is a thin adapter over `MobManager`
(`player_id → uid` map) — `add`/`update_position`/`remove` translate to
`spawn_remote`/`set_remote_pose`/`remove_remote` on a `MOB_PLAYER` mob.
The packet position is the sender's eye position plus its eye height
(feet = eye − eye_height; eye height drops to `PLAYER_SNEAK_EYE_HEIGHT`
while sneaking, driving the `MOB_ANIM_HUMANOID_SNEAK` crouch pose).
The camera rotation matrix is inverted by
`mob_look_from_camera_rotation` (`mobs.hpp`). `MOB_AI_REMOTE` mobs skip
physics/AI, ease toward the latest network pose, walk-animate from the
horizontal delta (`MOB_ANIM_HUMANOID_WALK`), never persist, never
raycast, and keep ticking in capture mode. `NET_PLAYER_FLAG_SWINGING`
latches `Mob::swing.held` (`set_remote_swinging`), and `tick_remote`
advances the same `HeldSwing` chop the sender's first-person item
plays — `bone_worlds` poses it on the `bone_arms[1]` arm (the character's
right hand) via the same `HeldSwing::raise`/`engage` curves: the arm
blends up to an aim line from `head_pitch`, winds above it, strikes fast
below it, then drops back to hanging, with a slight inward roll.
The walk gait advances `walk_dist` at `REMOTE_PLAYER_GAIT_RATE` (0.5,
`mob_internal.hpp`) of the distance covered — the full rate read too fast
at player walk/sprint speeds. `NET_PLAYER_FLAG_FLYING` (sender flying
off the ground, not riding — `RepGame::player_gait_flying`) sets
`Mob::flying` via `set_remote_flying`; while set the gait stops
advancing and `leg_amp` eases to 0, so arms and legs hold still.

The MCP `sync_mobs` tool (docs/mcp.md) reuses this remote pipeline for
external entity mirrors: any mob type can be spawned by stable caller
key, posed each tick from feet coordinates, given an optional
`Mob::remote_name` overhead nametag and held/armor/swinging cosmetics, and
removed when it leaves the caller's next complete-set update. These
mirrors are session-only like remote players and never persist. By
default they are not raycast targets; `interactable:true` opts one into
crosshair selection (with a small hitbox pad for easier external-entity
clicking), `get_player.target_mob`, and click consumption while still
keeping local damage/use disabled. When the agent is the 2009scape
bridge (hello name `2009scape-bridge`), these mirrors are the only mob
source — see the bridge-mode bullet under spawn control above.

The local player's third-person avatar (docs/player.md "Third-person
camera") is the same mechanism: `repgame_sync_self_avatar` spawns it via
`spawn_self_avatar` (a `MOB_PLAYER` remote with `exact_pose` set and
`crowd_collides` cleared) while `effective_camera_mode` isn't FIRST, and
poses it with `set_remote_exact_pose` — which writes `pos`/`target`
directly each tick (skipping `tick_remote`'s 0.35 ease, since the pose is
already final) while `prev_pos` keeps the previous pose for render
interpolation. Held item, armor, swing and minecart seating come straight
from the local game state (`set_remote_held_item`/`set_remote_armor`/
`set_remote_swinging`/`set_remote_seated`); the avatar counts in
`remote_count`/`population().players` like a remote player while it lives.

`update_position` also carries the sender's selected hotbar item
(`Mob::held_item`); `set_remote_held_item` stores it and `update_render`
rebuilds `mob.held_parts` on change. Owned mobs get `held_item` from
`MobTypeDef::held_item` at `spawn_any` (the skeleton's `BOW`), so mirrors
derive it too without a wire field; — a sprite instance via
`render_held_sprite` for flat items/non-isometric block icons, or one
`render_held_cube` `BlockObjectInstance` per `block_icon_box_count` box
for isometric icons (same `resolve_item_faces`/`block_item_shape` rules
as dropped items). The instances ride the `bone_arms[1]` bone world in
`update_render` — the arm cube at +X is the character's right hand, the
bone names being authored mirrored — so walk swing, sneak and the death
tip-over all carry the item. `MobManager::draw_held` draws both chains
after the parts pass (`world.cpp` calls it in the normal and reflection
passes). An invalid/`LAST_BLOCK_ID` item holds nothing.

Equipped armor renders the same way. `Mob::armor_parts` is a per-mob
table of `MobArmorPart` — one `MobType` lookup (`armor1`/`armor2`
manifest entries under `ARMOR_PIECES` in `mobs_render.cpp`), the overlay
cube set that geometry adds (paired bone-name matching against the
character model), the attachment bone id, and a `BlockObjectInstance` —
rebuilt alongside `held_parts` whenever the piece changes. The local
player's gear comes from `state.armor`; remote avatars carry theirs on
`Mob::armor` (set by `set_remote_armor` from the `PLAYER_LOCATION`
payload) — either way the pieces ride `bone_world`, so walk swing,
sneak and the death tip-over carry the gear.

The same `compose_parts` math drives the survival-inventory paperdoll:
`MobManager::spawn_preview` creates a private `MOB_PLAYER` (never in
`mobs`), `update_preview` poses it from the live game state each frame
(cursor-tracked head yaw) and rebuilds its parts into the dedicated
`render_chain_preview`/`render_chain_held_preview` chains, and
`draw_preview` issues those chains under a doll-space MVP built from the
layout's `armor_doll` rect — the preview never enters the world draw
(`docs/ui.md` "Armor").

Adding a mob:

1. Add a line to `tools/mobs_manifest.txt`:
   `name|geo_file|geometry_id|skin1,skin2,...[|bone=rx,ry,rz;...]` —
   `geo_file`/`skin` paths are under `BEDROCK_SAMPLES`
   (`bedrock-samples/resource_pack` in the repo by default — see
   `docs/blocks.md`), the
   trailing field overrides rest-pose bone rotations that Bedrock keeps in
   animation files (the pig's `body=-90,0,0` comes from
   `animation.pig.setup.v1.0`; with `+90` the body cube swings up and back
   instead of lying flat — keep the `-90` sign). A `bone.cubes=rx,ry,rz`
   entry instead stores the rotation on the bone's own cubes only
   (`MobCubeDef::rot`, applied about the bone pivot inside the bone
   transform — the children stay at their authored positions and each
   face keeps its painted texels; remapping origin/size to an AABB
   instead would scramble the box-uv face layout) — for models stored
   Java-style with a pre-rotated body cube under a transform hierarchy
   (the cat's `body.cubes=-90,0,0`). Plain `bone=` entries in the same
   field cover the rest-pose baseline a Bedrock animation holds (the
   cat's `tail1=-51.57` slope comes from `animation.cat.walk` — `sneak`'s
   zeroed tail hangs straight down the rump, coplanar with the body's
   rear face). A `bone.move=dx,dy,dz` entry translates the bone's
   authored cubes and pivot and reparents it to the root — for
   Java-ported geometry whose bind layout relies on runtime pivot glue
   the geo can't express (the cat's `tail2` is authored detached behind
   `tail1`, and its 8-px column reads as a second tail at any curl — so
   `tail2.move` parks its pivot inside the belly and `tail2=-90,0,0`
   lays the column flat fully inside the body volume, hidden) or to
   tuck a part inside the body (the cat's `frontLeg*.move` hides the
   authored 0.2 shoulder nub — the x component also keeps the leg's
   outer face off the body's side plane so they don't z-fight).
2. `make mobs-import` runs `tools/mob_import.py` →
   `include/common/mob_models_gen.hpp` + `bitmaps/mobs.png`. Output is
   deterministic (byte-identical reruns; the gen header is only rewritten
   when its content changes); the importer handles geo.json
   1.8 and 1.12, box UVs only (per-face UVs are rejected), bone
   mirror/pivot/rotation, and pads each skin into one 64x64 layer of the
   atlas. `"geometry.a:geometry.b"` inheritance merges bones by name:
   a same-named child bone's cubes layer on top of the parent's (that's
   how the sheep's wool sits over the sheared body — `reset: true` on a
   bone drops the inherited content instead).
3. Add a `MobTypeDef` row in `src/common/mob_types.cpp` (+ `MOB_*` enum in
   `mob_types.hpp`): model/skin bindings, hitbox, health,
   walk/panic/chase speeds, `fall_cap`, `hover_h`, `attack_damage`, drops, sound
   pool names, natural-spawn data (`spawn_on` block list + `spawn_chance`
   + herd size for the deterministic farm-animal roll — hostile types
   leave it 0 — a non-empty `spawn_on` also
   whitelists the night spawner's floor, `spawn_dims` bitmask gating both
   spawn paths to a dimension band, `night_spawn_weight` for the
   despawnable spawner's pick, `burns_in_daylight` for undead-overworld
   burning), AI profile (`MOB_AI_PASSIVE`,
   `MOB_AI_HOSTILE_MELEE`, `MOB_AI_HOSTILE_CREEPER`,
   `MOB_AI_HOSTILE_RANGED`, `MOB_AI_HOSTILE_BLAZE`,
   `MOB_AI_HOSTILE_GHAST`, `MOB_AI_REMOTE`),
   animation mask (`MOB_ANIM_*` — quadruped/humanoid walk, head look,
   death tip, sneak, wing flap, creeper swell) and the head/leg/arm/
   body/wing bone names the animators bind to (NULL = unused).
   `gait_scale` multiplies the quadruped leg swing (0 = the full 80°;
   the cat uses 0.3 — its 10-px legs at full swing read as extra tails).
4. Optional sounds: append `sfx` entries to `tools/sounds_manifest.txt`
   (base + `_N` variants pool, e.g. `pig_say_1..3`; `pig_death`,
   `pig_step_1..5`). `sound_say` plays every 10–30 s and `sound_step` every
   ~0.7 blocks of ground travel, scaled by `audio_distance_gain` and with a
   per-play pitch jitter (0.15 / 0.1) so crowds don't phase — both are also
   subject to the global SFX budget/throttle in `audio_play_sfx_handle`
   (docs/audio.md). The say play's handle is kept in `Mob::say_sfx` and
   cut by `MobManager::stop_say` when the mob dies or is removed, so
   long clips (bee buzz loops, blaze breathing) don't outlive the mob.

A manifest entry with no `MobTypeDef`/`MOB_*` enum is a model-only import:
it still yields `MOB_MODEL_*`/`MOB_SKIN_*` + `mob_cubes_*`/`mob_bones_*`
for anything else that wants the Bedrock pipeline (the minecart and the
boats — `docs/entities.md` — render this way, driven by `Vehicles`
rather than `MobManager`; `MOB_MODEL_BOAT` carries ten wood-variant
skins).

Manifest geometry paths prefixed `repo:` resolve against the repo root
instead of the Bedrock resource-pack samples — that's how
`data/models/boat.geo.json` (authored, no upstream `geometry.boat`
exists) is imported.

Skin atlas convention: each skin is one 64x64 layer (`MOB_SKIN_*` is the
layer index into `mobs.png`, `MK_TEXTURE(mobs, 128, 64*MOB_SKIN_COUNT,
128, 64)` — the atlas widened to 128 so boat skins keep their native
128×64 layout; NEAREST + no mipmaps via
`Texture::init(..., mipmaps=false)`).
The loader maps skin pixel `(px, py)` to UV `(1 - px/64, 1 - py/64)` —
vertical flip from the texture load plus a per-tile X mirror; mirrored
cubes also swap left/right face rects (`mob_face_rect` in
`include/common/mob_uv.hpp`, also unit-tested in `test_mobs`). Skin alpha
is normalized on import: Bedrock renders entity skins opaque, so nonzero
alpha (e.g. sheep.tga's a=3 undercoat/face texels) is promoted to 255 —
only true a=0 texels stay cutout.

`MobManager::draw` disables `GL_CULL_FACE` for the instanced cube pass
(Java renders entities `entityCutoutNoCull`; Bedrock's `chicken_legs`
material is no-cull too): some skins leave cube faces untextured — the
chicken leg only paints its back + bottom rects — so the far side's
interior must show through the near face's alpha cutout. The cull-face
mode is left alone so the reflection pass's `GL_FRONT` survives. A
`GL_POLYGON_OFFSET_FILL` bias keeps feet — coplanar with the block top
face — from z-fighting the ground.

Persistence: each chunk's mobs live in `mobs_x_y_z` beside the
`chunk_x_y_z`/`chest_x_y_z` files — `u32 record_size`, `u32 count`,
packed `MobFileRecord`s (each carrying a `net_id`), then a tombstone
section `u32 removed_count, u8 removed[]` listing natural-roll indices
that must never respawn (readers copy the shared prefix and skip
`type >= MOB_TYPE_COUNT`; file formats: `docs/persistence.md`).

Natural-spawn products are *provenance-tracked* rather than saved
wholesale. The terrain worker's roll (`spawn_chance` ≈1/12 per type,
seeded `hash(chunk_pos, type, MAP_SEED)`) is the farm-animal table —
hostile types keep `spawn_chance` 0 and never produce records (all
nether mobs included; they exist only through the despawnable
near-player spawner). The roll is deterministic, so a
*pristine* natural mob (`NET_MOB_FLAG_NATURAL` && !`NET_MOB_FLAG_TOUCHED`)
needs no record — it is recreated by re-rolling on every load, and a
chunk holding only pristine mobs leaves no `mobs_` file behind
(`persist_mobs` deletes the file when records and tombstones are both
empty). Each rolled record carries a `net_natural_mob_id` (home chunk +
roll index, `include/common/net/packet.hpp`). A mob becomes **touched**
(sticky `Mob::touched`, `MobManager::mark_touched`) on a player hit or by
the *pen rule* — a natural mob ticking inside a chunk with
`Chunk::sidecars.player_edited` (set by real player edits, never random
ticks or mob-driven writes like grazing/trampling)
counts as kept livestock. Touching tombstones the mob's roll index in
its *home* chunk's removed set; the mob itself then persists as an
ordinary record under its natural id, and the re-roll skips tombstoned
indices so it can never duplicate.

The worker loads records + tombstones and *always* re-rolls into
`Chunk::sidecars.mobs` (skipping tombstoned/already-loaded indices);
`World::render` hands just-finalized chunks to
`MobManager::adopt_chunk`, and a ~16-tick poll
persists+removes mobs whose owning chunk leaves the active window
(parked/reused — `CHUNK_LOADING` at the same position has not left).
`World::cleanup` persists every owned chunk. `despawnable` (night-spawn)
mobs are never written, and a `NATURAL` record whose type no longer
rolls (legacy nether hostiles) is dropped at adopt/server-persist rather
than restored forever. No writes in capture or fly
mode — and no local reads/writes at all in multiplayer, where the server
holds `mobs_`/`items_` sidecars and the same pristine/touched rules (see
`docs/entities.md` "Multiplayer entity sync"). Natural spawn stands herds on `spawn_on`
column tops with hitbox headroom inside the chunk — the column scan skips
leaf blocks, so herds land on the ground under trees rather than the
canopy; in multiplayer the
chunk's owning client runs the roll on its CHUNK_ROLE grant and reports
`CHUNK_POPULATED`.

Hitting: left click raycasts mobs (`MobManager::raycast`, AABB slab test)
against `block_selection.ray_origin/ray_dir`; a mob nearer than the
selected block takes `HIT_DAMAGE` (4.0, creative kills in one hit), gets
knockback + a 0.3 s red flash + 5 s panic, and rolls `MobTypeDef::drops`
in survival when killed (zombies: rotten flesh 0-2 plus bones 0-2,
skeletons: bones 0-2 plus arrows 0-2 — the
bone feeds the bone-meal recipe). Babies (`is_baby_at`) drop nothing.
Bow arrows reach the same `MobManager::raycast` during `arrows.tick` —
`ArrowTickOutput::mob_hits` are applied in `RepGame::tick_entities`
through the identical hurt path (survival `ARROW_DAMAGE` 9.0, `hurt()`
knockback/flash/panic, drops on kill) or forwarded as
ENTITY_ACTION/NET_ACTION_HIT for remote-owned mobs — see
`docs/entities.md` "Arrows".
