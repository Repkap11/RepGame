# Player: input, movement & interaction

Player state lives in `RepGameState`: `camera` (position, look angles,
velocities, pose heights — `include/common/game/player_state.hpp`),
`input` (`include/common/input.hpp`), `block_selection`,
`block_mining`, `held_swing`, `hotbar`. Per-tick work happens in
`src/common/game/game_tick.cpp` (`RepGame::tick`) and
`src/common/game/player.cpp`; this doc covers the desktop keyboard/mouse
path — VR bindings are `docs/vr.md`, and the touch controls live in the
shared `src/common/touch_controls.cpp` (see *Touch bindings* below). `RepGame::tick` itself is a short ordered
list of named phases: gameplay phases live in `game_tick.cpp`, the
scripted/debug-only phases (capture, fly, walktest, results, script) in
`src/common/game/game_harness.cpp`, and the VR phases in `vr.cpp`.

The platform main loops schedule `RepGame::tick` at exactly `UPS_RATE`
per wall second: SDL3 uses `SDL_GetTicksNS` nanoseconds (wasm/Android use
double-milliseconds) with a 10-tick catch-up cap per frame — an
integer-ms step (6 ms at 144 UPS) ran the sim ~16% fast and made the
client race ahead of the server's world clock between WORLD_TIME syncs.

## Key bindings (Linux/SDL, `src/linux/input.cpp`)

| Input | Action |
|---|---|
| `W`/`A`/`S`/`D`, arrows (also `o`/`k`/`;`/`l`) | Move — folded into `input.movement` (`angleH`: W=0, D=+90, S=180, A=-90, diagonals ±45/±135; `sizeH` analog magnitude) |
| `Space` | Jump; fly up; swim up; climb up |
| `'` (apostrophe) / `Shift` (either) | Sneak; fly down; sink while swimming; hang on climbables; dismount a ridden minecart |
| `P` (hold) | Sprint |
| `F` | Toggle flying; with the creative inventory open, opens its item-name search box instead (typing filters the palette, `Enter`/`Esc` closes it) |
| `C` | Toggle no-clip (`Ctrl+C` exits) |
| `I`/`E` | Toggle inventory |
| `T`/`Tab` | Open the chat box (`docs/chat.md`) |
| `/` | Open the chat box pre-filled with a command slash |
| `Esc` | Close chat/inventory, else pause menu |
| `` ` `` (grave) | Toggle creative/survival |
| `R` / `Shift+R` | Cycle `worldDrawQuality` up/down |
| `=`/`-` (numpad ±), `0` | Render distance +/-/reset to `RENDER_RADIUS_DEFAULT` |
| `PgUp`/`PgDn` (`+Shift`) | World time ±1h (±6h with shift) — sends `WORLD_TIME` in MP |
| `Q` / `Ctrl+Q` | Throw one item / the whole stack |
| `M` | Debug block render mode |
| `G` | ImGui debug overlay |
| `V` | Toggle vsync |
| `N` | Spawn a mob (debug) |
| `F1` | Hide/show the HUD layer (`input.ui_hidden`) for screenshots — hotbar, vitals, crosshair, chat, held item, inventory panels, touch controls. ImGui overlay and pause menu still draw |
| `F5` | Cycle the camera mode (`input.camera_mode`): first → third-person back → third-person front (desktop only; ignored while the inventory is open). The pause menu's "Camera" button cycles the same state |
| `F12` | Screenshot (`./screenshots/screenshot_<n>_*.tga`, first unused `n` — earlier sessions' shots are kept) |
| Left click | Mine / attack mob |
| Right click | Place / interact; `Shift`+right-click places past interactables |
| Middle click | Pick block (survival: pulls to hotbar; creative: gives) |
| Wheel | Hotbar slot; creative-inventory page while inventory is open |

While `menu_open`, key *presses* are swallowed except Esc/inventory
(resume), F1, F12, Ctrl+C; releases still flow so held-key flags stay
consistent. Movement keys still reach gameplay while `inventory_open`,
except sneak: `processMovement` reports `sneakPressed = down &&
!inventory_open` so the shift key stays free as the UI's shift-click
modifier (it re-engages on close if shift is still held). Mouse presses
record where they began
(`*_pressed_in_ui`) so a drag started over the UI never mines and a drag
started in the world never moves items.

## Touch bindings (`TouchControls`, `src/common/touch_controls.cpp`)

The shared touch controls — the C++ port of Android's `UIOverlayView`,
active while `input.touch_ui` (Android at init, WASM from JS, the pause
menu's "Touch Controls" button elsewhere). Geometry is the layout pass's
`UiLayoutRects::touch_*` (docs/ui.md); buttons are 4:3 (`r` wide,
`0.75r` tall with `r = min(w/4, h/2)/2`), the joystick a `2r` square.

| Touch | Action |
|---|---|
| Joystick (bottom-left corner, hold + drag) | Move — `positionHMove(dist/maxDist, angleH)` with the same convention as WASD (drag up = 0 forward, right = +90); release resets `sizeH` to 0 |
| Jump (top-right, hold) | `movement.jumpPressed` |
| Sneak (top-left, tap / hold while flying) | On foot: toggle `movement.sneakPressed` — a toggle because holding it while aiming is impractical. While `player_flying`: a normal hold button (fly descend, like desktop Shift) |
| Break / Place (bottom-right corner row, hold) + Pick (top, right of Menu) | `setButtonState` left / middle / right |
| Inv (right edge, directly above Place, tap) | `onInventoryClicked` |
| Menu (top-center, tap) | `onMenuClicked` (close inventory, else pause menu); opening the menu releases every held control |
| Chat (left edge, directly under Sneak, tap) | `chat_open_request` → `repgame_tick_chat` toggles the box open/closed (the button stays live and held-looking while it's up). Chat uses the shared `text_input_active` capture — on Android the soft keyboard comes up via the `wantsText`/`text`/`textKey` JNI bridge, and the chat panel moves to the top band right of the Sneak/Chat buttons so the keyboard doesn't cover it (`UiLayoutInput::touch_ui`) |
| System back (Android) / browser back (WASM) | `Input::backPressed()`: text field → `text_escape`, focused creative search → `search_close`, else `onMenuClicked` |
| Drag anywhere else | Look — `lookMove(dx, dy)` at `TOUCH_LOOK_SENSITIVITY` (1.25×) per move |
| Short tap anywhere else | Tap — `screen_tap_pending` at `absPosition`: hotbar slot select with the inventory closed, a UI click when it's open (slop = `TOUCH_TAP_SLOP_FRACTION` × short screen edge) |
| Inventory open: Close / `<` `>` | Close the inventory / page the creative palette (wheel counter, creative only); other touches tap-track like the menu case |
| `menu_open` or `text_input_active` | Every touch is a tap: `absPosition` tracks the finger, `screen_tap_pending` on a within-slop release — except a tap on the Chat button, which re-arms `chat_open_request` to toggle the box closed |

Multi-touch tracks one pointer id per control (a second finger on a held
control is ignored); `TOUCH_CANCEL` releases without a tap. Controls sit
at fixed screen positions — on narrow screens the bottom set may simply
cover the hotbar.

## Movement (`RepGame::process_movement`)

Tick-rate physics at `UPS_RATE` (144 Hz). The player is an AABB
`PLAYER_WIDTH` wide × `player_height` tall centered on x/z;
`camera.pos` is the *eye*, `eye_height` above the feet.

- **Pose.** Sneak shrinks to `PLAYER_SNEAK_HEIGHT`/`PLAYER_SNEAK_EYE_HEIGHT`
  and drops the eye by `PLAYER_SNEAK_EYE_DROP`; standing back up is gated
  by a `Collision::collides_at` headroom check each tick.
  `eye_height_render` eases toward the target for render smoothing.
- **Horizontal.** Input builds a yaw-plane target velocity
  (`movement_speed` picked from the `MOVEMENT_SENSITIVITY_*` ladder —
  walk/sprint/fly/swim/wade/sneak variants); `horizontal_vel` approaches
  it at a per-tick rate chosen by medium and intent
  (`PLAYER_GROUND/AIR/WATER_ACCEL`, `*_FRICTION`, `PLAYER_FLY_ACCEL`).
  Pitch never steers.
- **Vertical.** `y_speed` integrates `-gravity`
  (`GRAVITY_STRENGTH`, `WATER_GRAVITY_STRENGTH` swimming, 0 flying),
  capped by `TERMINAL_VELOCITY`/`SWIM_TERMINAL_VELOCITY` (flying sets
  `y_speed` directly from jump/sneak at `FLY_VERTICAL_SPEED`). Grounded
  jump needs `standing_on_solid` and applies `JUMP_STRENGTH`; swimming
  eases `y_speed` toward jump/sink targets under `PLAYER_WATER_ACCEL`
  with `WATER_VERTICAL_DRAG` when idle.
- **Riding a minecart.** Right-click a cart to mount
  (`camera.riding_vehicle`); sneak dismounts. All body physics above is
  skipped while riding — the seat comes from
  `repgame_vehicle_ride_follow` (`src/common/game/vehicle_ride.cpp`),
  W/S intent pushes the cart along the rail, `fall_dist` stays 0
  (no fall damage), and the player's box doesn't shove carts. See
  `docs/entities.md` Vehicles for mount/dismount/targeting details.
- **Riding a boat.** Same mount/dismount, but the controls are
  Minecraft-style: W/S paddle the boat forward/backward along its own
  hull yaw and A/D steer (≈180°/s) — mounting turns the camera to the
  hull's forward yaw, after which it stays free-look and turns with the
  hull's yaw. A boat on land barely crawls.
- **Swim vs wade.** Swimming requires the *standing* body center below
  the liquid's surface — `fluid_surface_height`, so a shallow flowing
  cell wades rather than swims (`WATER_HEIGHT` when the body cell
  isn't liquid) — a crouched dip doesn't
  flip into swim and oscillate. Feet-in-liquid but body above the
  surface is wading (slower walk, normal physics). Liquid occupancy is
  `fluid_in_cell`, so a waterlogged cell (seagrass, a sign under water,
  ...) counts as source water for movement exactly like a WATER cell.
- **Climbing.** While the body AABB overlaps a cell holding a block
  flagged `"climbable"` (`Collision::on_climbable` — ladders, scaffolding;
  the whole cell counts even though the slab geometry is thin), holding
  jump or pressing *forward* into a wall that blocks the move ascends at
  `CLIMB_VERTICAL_SPEED` — strafe/back input blocked by a wall does not
  climb. On a ladder, sneak hangs in place (gravity off for the tick) and
  idle descent is capped at `CLIMB_SLIDE_SPEED`, so a falling player is
  caught by the ladder. On scaffolding — whose enterable frame is
  detected through `on_climbable`'s out id — idle hangs in place like MC
  and sneak sinks at the slide speed inside the open frame — but the
  platform lips stay solid for a sneaking mover (`scaffold_box_active`
  uses only the feet-below-lip rule), so sneak never drops the player
  through a platform, on top or inside. The branch
  sits between flying and swimming — flying and `no_clip` bypass it — and
  climb descent doesn't count toward fall distance.
- **Collision.** `Collision::check_move`
  (`include/common/utils/collision.hpp`) resolves the requested
  `movement_vector` axis-by-axis with sub-steps and step-up
  (`STEP_HEIGHT` — slabs, snow layers), writes back the applied
  displacement, and sets `standing_on_solid`. Sneaking adds the edge
  guard: horizontal moves that would walk off a ledge are clamped.
  `no_clip` skips it entirely. The scan's contact test requires overlap
  past `SKIN` on the axes perpendicular to the motion — a resting actor
  micro-penetrating its support by float noise must not turn the floor
  into a wall at every cell boundary (walking masked that through
  step-up; `move_box` bodies and piston pushes glued in place). The
  overlap queries (`collides_at`, `box_collides`, `unstick`,
  `unstick_box`) share the move scan's boundary reach: the cell a +side
  edge only just enters is included, so any strictly positive overlap
  counts — forgiving a sub-margin sliver left depenetrated teleports
  standing on a wall face the solver still treats as solid. The same
  move-box core
  (`Collision::move_box`) collides mobs/items against voxels *and*
  `BlockBodies` AABBs (`docs/entities.md`), and `check_move` takes the
  live piston-mover boxes as extra colliders so a sliding block is an
  ordinary obstacle; the active push that moves entities out of a sliding
  block's way runs in the post-integration piston-push coordinator
  (`docs/entities.md`). A grounded tick zeroes
  `y_speed` so a step-up can't launch the player; a blocked axis zeroes
  that velocity component. Mobs and remote avatars are not hard player
  colliders: `MobManager::tick_crowding` computes a soft horizontal
  separation and returns `MobTickOutput::player_push`, which
  `tick_entities` applies as terrain-resolved positional displacement
  after player movement. That channel bypasses `horizontal_vel`,
  knockback momentum and fall-distance accounting; no-clipping, riding or
  dead players do not participate (`docs/mobs.md`).
- **Bouncing (slime).** When a landing rests the player on a block with
  `bounciness` (`Collision::landing_bounciness` — slime), the pre-collision
  impact speed (captured before `check_move` rewrites `movement_vector`)
  reflects back up at `impact * bounciness` instead of zeroing
  (`Collision::bounce_speed`, gated by `BOUNCE_MIN_SPEED` so the hops die
  out into a rest). MC rules: slime negates fall damage — `fall_dist`
  resets each hop, so only the fall since the last apex would count even
  without the explicit skip — and sneaking suppresses the bounce (and
  takes normal fall damage). Flying and no-clip never bounce.
- **Feel.** Footsteps accumulate collision-resolved ground distance and
  play the underfoot block's step sound; the water-entry splash scales
  its gain by entry speed (walking in is a lap, a real fall is the heavy
  splash) and only fires after ~0.5 s out of liquid, so fluid rewrites
  reshaping the cell underfoot don't re-splash; submerged strokes run
  per distance swum (all in player.cpp). Splash and stroke contact use
  `fluid_in_cell` too, so entering or moving through a waterlogged cell
  sounds like water.

## Third-person camera (`src/common/game/camera_view.cpp`)

F5 (or the pause menu's "Camera" button, or the `camera first|back|front`
script verb) cycles `input.camera_mode` through first → back → front;
`RepGame::effective_camera_mode` decides what actually renders — VR always
runs first person and capture mode follows `REPGAME_CAPTURE_CAMERA`
(default first, so capture output is unchanged). The mode is saved as
`player.dat`'s `camera_mode` (docs/persistence.md).
In FRONT the vertical mouse axis is inverted (`apply_mouse_look`), since
the view pitch is mirrored there.

- **Boom.** `third_person_camera_pos` marches a small probe box
  (`THIRD_PERSON_PROBE` half-extent, clears the 0.1 near plane) along the
  exact eye→look line in 0.1-block steps, keeping the last clear t up to
  `THIRD_PERSON_DIST` — the back camera sits at `eye - look·t`, the front
  camera at `eye + look·t` with the view rotated 180°. The boom therefore
  never crosses a wall, and picking needs no change (block selection still
  runs from the eye along look). Computed per frame — no smoothing, so
  capture output stays deterministic. Unloaded cells count as solid.
- **Eye vs camera in `draw_frame`.** The eye keeps owning the pick,
  collision, the chunk-loader centre (`world.render`), the streamed
  `update_players_position` pose and the F12/capture view log line; the
  boom position owns the render origin, head-in-fluid checks, fog/reflection
  heights and the world draw matrices.
- **Self avatar.** In a third-person mode `repgame_sync_self_avatar` (end
  of `tick_entities`) keeps a remote `MOB_PLAYER` mob posed exactly at the
  camera each tick (`set_remote_exact_pose` — no ease, `prev_pos` still
  tracks the previous pose for interpolation), mirroring held item, armor,
  swing and minecart seating like a remote player. It despawns on return
  to first person, death or `spawn_pending`. See docs/mobs.md.
- **UI.** The first-person in-hand item hides outside first person (the
  avatar's arm shows it); the crosshair hides in front mode since the
  camera doesn't look where the player aims.

## Look & selection

Mouse deltas apply once per rendered frame at a fixed phase
(`apply_frame_look`; on desktop the loop peels `SDL_EVENT_MOUSE_MOTION`
events off the queue right after swap returns, before the tick loop — ticks
no longer apply look): each delta shifts both `angle_*` and `prev_angle_*`
by the same amount, so tick interpolation never delays mouse look. Deltas pass through a time-based
exponential smoother (`MOUSE_SMOOTHING_MS`, 20 ms time constant, measured in wall-clock
time so the response is frame-rate independent;
`REPGAME_MOUSE_SMOOTHING_MS=0` disables it). The per-tick mouse recenter
shifts cur and prev by the same offset so un-applied motion survives.
Angles are clamped just inside ±90° (`CAMERA_PITCH_*_LIMIT`), then
`build_camera_view` derives the look vector and view matrices.
The SDL3 desktop client sets `SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE=1`
(`repgame_sdl2_main`), so mouse-look uses the OS pointer-acceleration
curve like the browser build (whose `movementX` is always accelerated on
Linux); `SDL_MOUSE_RELATIVE_SYSTEM_SCALE=0` in the environment restores
raw deltas.
Look deltas are accumulated as floats end to end — SDL3/touch fractional
deltas reach `angle_H`/`angle_V` un-truncated.
`RayTraversal::find_block_from_to` (`include/common/utils/ray_traversal.hpp`)
marches the eye ray out to `REACH_DISTANCE`: the hit cell becomes
`pos_destroy`, the adjacent cell along the hit face `pos_create`. A
second traversal ignoring water fills `pos_create_water` so placement
against the water surface works. A third traversal runs while a
bucket is held — mode 3 (sources only) for an empty bucket, mode 2
(any fluid cell) for a filled one — and fills `pos_fluid` /
`pos_fluid_create` / `fluidSelectionInBounds` (`docs/fluids.md`).
`World::set_selected_block` feeds the
`MouseSelection` highlight box, and `mobs.resolve_target` lets a closer
mob pre-empt the block target for left clicks. Piston motion is an
exception to the voxel-only rule: `BlockBodies::raycast_piston_pick` also
tests the shaped boxes of moving piston bases/heads and canonicalizes the
hit to the logical base cell, while a `MOVING_PISTON` cell carrying a
piston part reads as that part through `block_state_piston_interaction`.
Pushed ordinary blocks stay unselectable.

- **Mining.** Survival: holding left click accumulates
  `block_mining.progress_ticks` by `item_mining_speed(held, block)` per
  tick until `def->hardness * UPS_RATE` (`hardness < 0` is unbreakable);
  a matching tool class (pickaxe on `MINEABLE_PICKAXE` blocks, axe on
  `MINEABLE_AXE`, shovel on `MINEABLE_SHOVEL`, shears on `MINEABLE_SHEARS`)
  multiplies the rate — anything else mines at 1. Retargeting resets
  progress. Creative breaks instantly. `break_selected_block` plays the
  dig sound, rolls drops (`block_roll_drops` — survival only, spawned as
  item entities), and loots chest contents. Mining a piston head —
  settled or hidden in a `MOVING_PISTON` placeholder — retargets the
  removal at its base (`piston_break_target`, falling back to
  `piston_head_base`) so the whole piston drops; the head cell then pops
  through the survive check. If a slide is still in flight, the queued AIR
  write first lands that move (`piston_finish_moves`) so the landing can't
  resurrect the base being broken.
  While either mouse button is held on the world (mining, mob hits,
  placement, or air), `held_swing` (`tick_input_latches` →
  `HeldSwing::tick`) runs a looping 0..1 chop phase that
  `game_render.cpp` interpolates and applies as an extra camera-space
  rotation on the held item's pose, shaped by the shared
  `HeldSwing::raise` curve (short wind-up back, fast strike down, slow
  recover); releasing mid-swing finishes the chop out to the rest pose. `HeldSwing::held` latches the input for
  `NET_PLAYER_FLAG_SWINGING` — remote avatars' arms play the same chop
  (`docs/multiplayer.md`).
- **Placement.** `change_block` rejects positions that would intersect
  the player AABB (`check_collides_with_block` tests the placed state's
  own collision boxes — thin panes/fence posts place fine in a cell the
  player clips into, 1.5-tall fence/wall boxes still catch feet in the
  cell above, including the cell a door's upper half or a bed's head
  occupies; projectiles see the visual height instead, see
  `docs/entities.md`) and runs `player_placement_valid` /
  `can_be_placed_in` / `block_can_survive_at` rules; the write itself is
  a `PlayerBlockPlacedEvent` on the block-update queue
  (`docs/redstone.md`), which is also where debris spawns — and where an
  unsupported scaffolding write releases as a falling body instead of
  rejecting (docs/blocks.md). Rotation is
  chosen by yaw (`rotate_on_placement`), face for torches, pitch for
  pistons (`getPlacedRotation`); wall-mounted blocks — anything whose
  `needs_place_on_any_solid` requires a side face, like ladders and
  buttons — instead anchor to the face the ray actually hit
  (`block_mount_rotation` on `pos_create - pos_destroy`), with
  top/bottom clicks falling back to yaw. Stairs and half slabs also
  take their top-half bit from the clicked face/hit height (bottom
  face or upper side half => top-half block, `docs/blocks.md`).
- **Use.** The right-click chain handles mob feeding (a breedable mob
  takes precedence over block clicks), buttons, doors/gates, chests,
  crafting tables, cake eating (`is_cake` — each click consumes a 2px
  slice, the last one removes the block; `docs/blocks.md`), sign text
  editing (`block_is_sign` — opens the four-line sign editor, and
  sneak-click places past it like other interactables — `docs/ui.md`),
  beds (`is_bed` — sets the respawn point and sleeps at night; see
  "Sleeping" below), dust
  toggling, buckets (`repgame_use_bucket` —
  `BUCKET` scoops the fluid source under `fluidSelectionInBounds`,
  `WATER_BUCKET`/`LAVA_BUCKET` pour a source at the flowing hit cell,
  `pos_fluid_create` or `pos_create`), bone meal (sapling, crop
  stage, or bamboo — two column segments per use), hoe tilling, spawn
  eggs and the bow before falling through to
  placement (`docs/redstone.md`, `docs/ui.md`). A held `BOW` fires an
  arrow along the camera look vector at the standard 30-tick click
  cadence (`repgame_fire_arrow` — no charge-up; release is biased a
  step along the aim so it can't collide with the shooter's own head
  cell). Survival consumes one `ARROW` — hotbar first, then the
  survival inventory (`consumeItem` helpers on both) — and refuses to
  fire empty; creative fires free and one-shots (1000 damage vs the
  survival `ARROW_DAMAGE`). A held `ENDER_PEARL` throws one along the
  same look vector at a lighter lob (`repgame_throw_ender_pearl`);
  survival consumes the held pearl, creative throws free, and the
  projectile's first impact teleports the player there with carried
  motion zeroed (dismounting a ridden boat/minecart first). Throws use
  the `ender_pearl_throw` pool and impacts the `ender_pearl_teleport`
  pool, both at half gain. Block interactions keep precedence — a
  right-click aimed at a chest/door still opens/toggles it — and VR's
  use-binding lands here the same way (`vr.haptic_pending`).

## Farming

`player.cpp`'s right-click chain gives hoes, seeds and bone meal their
farm behaviours ahead of block placement (sneak-click skips them like
the other interactions):

- **Tilling** — a held hoe (`item_is_hoe`, the `*_HOE` tool class)
  converts the clicked soil: grass/snowy grass/dirt/grass path →
  `FARMLAND`, podzol/mycelium/coarse dirt → `DIRT`, but only when the
  cell above is open (`can_be_placed_in`). `repgame_convert_block`
  (PlayerBlockPlacedEvent.cpp) does the write + `BLOCK_UPDATE` + neighbor
  updates for every soil conversion (tilling, trampling, growth).
- **Planting** — items with a `"plants"` JSON key (seeds/produce —
  `item_plant_block`) go through `change_block` like a placed block:
  the adjacent cell must be open and `block_can_survive_at` requires
  `FARMLAND` below an `is_crop` block (see `docs/blocks.md`).
- **Trampling** — landing on farmland after >0.5 blocks of real fall
  (accumulated like the mob sim's `fall_dist`; flying, no-clip and
  swimming don't count) converts the field to `DIRT` and the crop pops
  through the neighbor kill path. Mobs trample the same way via
  `MobTickOutput::tramples` (`docs/mobs.md`).

## Health & food

`PlayerVitals` (`include/common/game/player_state.hpp`, `state.vitals`)
holds the local player's health in half-hearts (0..
`PLAYER_MAX_HEALTH` = 20, drawn as ten heart slots on the HUD), the
`air_ticks` breath meter, the shared `hurt_cooldown` i-frame window, the
peaceful `regen_accum`, the `dead` flag and the `fall_dist` tracker.

Every damage source funnels through `RepGame::player_damage` — survival
only (creative is invulnerable), refused while dead or inside
`PLAYER_HURT_COOLDOWN_TICKS`, which also paces the periodic sources to
~2 hits/s. Sources: mob melee via `player_hurt` (knockback + hurt sfx,
then the funnel), fall damage (the movement loop's `fall_dist`:
`floor(dist) - PLAYER_FALL_SAFE_DISTANCE` half-hearts on landing, same
accumulator as farmland trampling — landing on slime never hurts),
lava at the eye/body/feet
(`PLAYER_LAVA_DAMAGE`), standing in `FIRE`/`SOUL_FIRE`
(`PLAYER_FIRE_DAMAGE`), standing on `MAGMA`
(`PLAYER_MAGMA_DAMAGE` — `standing_on_solid` only, exempt while
sneaking, flying or no-clipping), explosions (`repgame_explosion_affect_player`,
linear falloff from `PLAYER_EXPLOSION_MAX_DAMAGE` plus a shove — both
local TNT and remote `EXPLOSION` frames; each client damages only
itself), and drowning once `air_ticks` runs out under water
(`PLAYER_DROWN_DAMAGE`). `repgame_tick_vitals` runs this upkeep each
tick after movement; breath drains while the head is under water and
refills at the surface.

Equipped armor (`RepGameState::armor`, four `InventorySlot`s in head/
chest/legs/feet `ArmorSlot` order) reduces every hit through the funnel:
`player_damage` applies `armor_reduce_damage(hp, armor_total_points)`
— the MC model, 4% absorbed per armor point capped at 20 points (80%)
— unless the call passes `bypass_armor` (fall damage and drowning
currently do). Equipping: right-click with a held armor piece swaps it
into its slot (`repgame_equip_armor`), or click/shift-click in the
survival inventory's armor column (`docs/ui.md` "Armor"). The gear is
persisted in `player.dat` and broadcast to other players
(`docs/multiplayer.md`).

Right-click with a food item (`"food"` in `data/items`,
`item_food_heal`) eats it: `repgame_eat_food` heals the item's value
instantly (beta-MC style, no eating animation) and consumes one item in
survival — refused at full health or on non-food. Eating plays `eat`.

While `state.peaceful` is on, survival health regenerates one
half-heart per `PLAYER_PEACEFUL_REGEN_TICKS` (MC's peaceful
difficulty).

At 0 health `player_damage` sets `dead` and raises the death screen:
`PauseMenu` dead mode ("You died!" + only Respawn and Exit — Esc can't
dismiss it; `tick_vitals` re-pins `menu_open` each tick). Inventory is
kept. `repgame_respawn` restores full vitals and re-pins the spawn
column — the recorded bed when `spawn_point_set`, else the (0,0)
world-spawn column (`spawn_pending` does the ground snap once it loads;
`repgame_resolve_pending_spawn` is the free-function body the tests
drive). Health is
persisted in `player.dat` (`docs/persistence.md`); a saved 0 — quitting
on the death screen — loads as a fresh spawn. In multiplayer the local
health rides the player-location payload and a drop flashes the avatar
red on other clients (`docs/multiplayer.md`).

## Sleeping & respawn points

Right-clicking a bed (`is_bed`) runs `repgame_try_sleep` and always
records the clicked cell as `state.spawn_point` (persisted as `player.dat`'s
`spawn` key). The bed block itself is two cells — foot on the clicked
cell, head one block in the placer's facing direction (docs/blocks.md) —
and either half answers the click. From dusk on (`world_time` mod
`DAY_LENGTH_TICKS` ≥ `SLEEP_EARLIEST_TICKS` — when the daylight factor
starts dimming, just before the half-day sunset) it additionally sleeps: `world_time` jumps
just past the next dawn (`SLEEP_WAKE_OFFSET` — the boundary itself is
still sunrise-dim) and goes out as `WORLD_TIME` when connected — one sleeper
skips the night for everyone, the same permissive model as the
PgUp/PgDn clock keys. A successful sleep also clears wet weather (MC
rule): multiplayer asks the server for CLEAR via `send_weather` (it
broadcasts the arrive line), singleplayer `weather_set`s it silently —
a refused sleep (daytime, monsters nearby) leaves rain running. Sleeping is refused while a live hostile mob is
within `SLEEP_MONSTER_RADIUS` (8 blocks —
`MobManager::hostiles_within`); the spawn point is still set either way.
Sneak-click places against the bed like the other interactables, and
"can't sleep" feedback is log-only. In a dimension whose profile sets
`beds_explode` (the nether), the click detonates the bed instead of
sleeping — no spawn point is recorded (`docs/dimensions.md`).

`resolve_pending_spawn` honors the point on respawn: it keeps the camera
over the bed column until the chunk reports generated data, stands the
player on the bed top (stepping up past a low ceiling, bounded), and —
when the bed is missing or unreachable — clears the point and falls back
to the world-spawn column. Fresh saves and beds never clicked spawn at
(0,0) as before.

## Game modes

`input.toggle_game_mode` flips `state.game_mode`
(`GameMode_Creative`/`GameMode_Survival`, persisted in `player.dat`).
Creative: instant break, unlimited placement, the creative palette
inventory. Survival: timed mining, item consumption, drops, chest
loot, health, mob `HIT_DAMAGE` melee with knockback (`player_hurt` —
see "Health & food"). Whether hostile mobs target the player is a
separate `state.peaceful` toggle (pause menu "Mobs" button, `peaceful`
key in `player.dat`, `RepGame::player_targetable` =
`!peaceful && !no_clip && !dead`); `NET_PLAYER_FLAG_TARGETABLE` carries it to
remote clients (`docs/multiplayer.md`).

## Scripted/debug paths

`RepGame::tick` can override input each tick (`apply_harness_input_overrides`
in `game_harness.cpp`): `REPGAME_TELEPORT` (position/angle/spin — parsed
once into `RunPolicy::teleport`), `REPGAME_FLY` and walktest (`RunPolicy`,
`src/common/harness/`) drive deterministic stress runs — see `docs/env-vars.md`
and the `capture` skill. `WT` log lines from walktest print position,
velocity and standing state per tick.
