# Entities: block bodies, arrows and multiplayer sync

The dedicated server is a thin C++ binary under `src/server/`
(`out/server/RepGameServer`, `make server` / `make server-run`): it holds
the world save, relays block updates, and arbitrates entity ownership
(`ServerEntities` in `src/server/server_entities.cpp`) but never simulates
gameplay — owner clients do that and stream the results. `RepGameServer
--selftest` (`make server-test`) exercises the sync rules end-to-end. The
wire framing, session handshake, chunk diffs, chest sync and world clock
that ride the same connection are in `docs/multiplayer.md`.

## Block bodies (falling blocks + primed TNT)

`BlockBodies` (`include/common/block_bodies.hpp`, `src/common/block_bodies.cpp`,
owned by `World` as `world.bodies`) is the shared CPU simulation for
axis-aligned block-sized bodies (0.98 box; `BODY_PISTON` movers use the full
1.0 cell so a pushed block matches its landed mesh, `MAX_BLOCK_BODIES` = 1024, stable
nonzero ids). It integrates three kinds: `BODY_FALLING` (any block with
`falls_with_gravity` — sand, gravel, concrete powder, anvils),
`BODY_PRIMED_TNT` (ignited TNT) and `BODY_PISTON` (a piston move's kinematic
slide, spawned by `PistonEvent` — `spawn_piston_mover(from, to, start_gt,
duration_gt)` lerps the box between the two cells over a redstone-clock
window, deriving a fractional game tick from `tick_number` for smooth
per-physics-tick interpolation). `BODY_PISTON` never integrates or
impulses (kinematic — no gravity, no momentum), doesn't count
against the cap's eviction, and expires silently at its slide end (a
retracting head) unless the landing write `take()`s it first — take() parks
a taken mover in the `landed` list so it keeps drawing until the destination
chunk remeshes.

Movers do collide and push, though. `bodies.piston_collision_boxes()` caches
the shaped collision AABBs of every live mover at its interpolated position —
real shapes, not full cubes: `Collision::shaped_boxes_for_state` derives
slabs/stairs/fences/walls/bars/piston parts from the spawn-time `Body::nb`
snapshot, so a moving fence keeps the connections it had when the move
started. Player/mob movement passes them to `Collision::check_move` as extra
colliders, item entities and non-piston bodies to `Collision::move_box`, so
the sliding block is an ordinary obstacle for ordinary motion. A
`MOVING_PISTON` cell actively represented by a mover contributes no static
full cube (`block_collision_boxes` skips it while `piston_move_pending`) —
orphaned cells keep the fallback collision.

Those same shaped mover boxes also provide coarse interaction picking:
`BlockBodies::raycast_piston_pick` considers only movers whose carried state
is a piston base or piston head (pushed ordinary blocks remain body-only),
rejects a mover whose logical base cell no longer holds a piston, and
returns the base cell rather than the fractional body position. Head movers
map extension back to their `from` cell and retraction to their `to` cell;
base movers map to `to`. `RepGame::update_block_selection` compares the
nearest body hit with the voxel hit, so a sliding arm can be targeted even
where no `MOVING_PISTON` cell exists (notably a retracting head), while the
actual break still targets an integer cell.

Collision alone can't push: a sliding block advances into a stationary
entity that never crosses a face under its own movement. So after entity
integration, `repgame_piston_push_entities` (game/piston_push.cpp, runs in
`tick_entities` before entity network sync) applies direct-contact
corrections: for each mover box overlapping an actor,
`Collision::apply_moving_box_push` computes the separation along the slide
axis and resolves it through `move_box` against terrain plus the other mover
boxes (ignoring the pushing mover itself). Contact must sit on the leading
half of the moving shape — a retracting sticky piston never pulls an overlap
on the trailing side, and there is no support-carrying/conveyor behavior.
The correction is positional only and applies solely to entities this client
simulates: the local player (velocity/knockback/fall accounting untouched,
no-clip/riding/dead excluded), owned live mobs, owned item entities and
owned non-piston bodies. Mirrors and remote avatars constrain nothing here
and are never locally mutated; no-ai/seated/chunk-frozen entities are
excluded. A wedged actor simply stays wedged — the terrain-resolved push
can't tunnel it. Because the redstone clock quantizes the slide start, a
mover's landing write can arrive mid-slide: `take()`/expiry then queue the
remaining fractional slide as a one-shot final push
(`final_piston_pushes`), consumed by the same coordinator on the next tick. It syncs over multiplayer like any other body:
`spawn_piston_mover` announces it with the slide encoded in the generic
record fields (pos = the `from` cell, vel = the slide velocity in blocks per
physics tick, `fuse_ticks` = the slide length in physics ticks), mirrors
rebuild `from`/`to` and replay the same lerp on their own redstone clock,
and `ENTITY_REMOVE`(`NET_REMOVE_LANDED`) — sent on `take()` and on slide-end
expiry — parks the mirror in its own `landed` list (a mirror that outlives
its slide window without a remove holds at its end cell, expiring after a
2 s safety). ENTITY_STATE is never streamed for movers — the lerp is
deterministic — and an ENTITY_TRANSFER-adopted mover whose destination cell
is still `MOVING_PISTON` runs `piston_land_cell` at slide end, landing the
carried state (with the generic landed-piston power recompute). A retracting piston's *base* cell is also a `BODY_PISTON`
move — same cell for `from` and `to`, holding the powered (extended) state —
so the base keeps drawing its extended model until the retraction lands. Physics runs at `UPS_RATE` inside
`bodies.tick` (called right
after `mobs.tick`): gravity/drag/terminal velocity (`GRAVITY_STRENGTH`,
`TERMINAL_VELOCITY`, air drag ~0.9972), water medium (`WATER_GRAVITY_STRENGTH`,
`SWIM_TERMINAL_VELOCITY`, ~0.97 drag), ground friction 0.952, wall restitution
0.2, per-cell broadphase body-vs-body collision with inelastic exchange, and
voxel collision via `Collision::move_box` (same axis resolution/substepping as
the player path, Y→X→Z, no step-up, no edge guard; unloaded cells are solid).
A downward hit onto slime (`Collision::landing_bounciness`) reflects the
impact speed at `impact * bounciness` instead of stopping — falling blocks
and primed TNT hop until the bounce decays below `BOUNCE_MIN_SPEED`, then
settle normally.
Bodies freeze in capture mode and while their containing chunk is not
`CHUNK_LIVE` — a primed TNT frozen in a parked chunk still explodes at its
frozen position when the fuse event lands.

A `falls_with_gravity` block releases as a body when a neighbor update leaves
it over a loaded non-colliding cell — the trigger sits in `perform_checks`
(`BlockNextToChangeEvent.cpp`), queuing `FallingBlockEvent` two ticks out so a
quick support restore wins; the event re-checks live state and releases the
whole contiguous run of falling blocks above. A grounded, slow, grid-aligned
body settles after a few ticks and `settle_land` writes it back
(`set_loaded_block` + `multiplayer.set_block` + neighbor updates): air/water/
replaceable cells take the block (a replaced plant breaks into debris), a
non-colliding cell (torch) breaks the falling block into debris, a cell that
went solid meanwhile (another body landed beneath) stacks on top, and a rest
cell over unloaded space drops as debris. Bodies blocked by the player keep
waiting. `land_all` runs before `world.cleanup` so live bodies persist into
the save.

Primed TNT keeps its fuse as an event: `tnt_ignite`/`tnt_launch` (in
`TntExplodeEvent.cpp`) remove the block, spawn a `BODY_PRIMED_TNT` with a
small hop, and queue `TntExplodeEvent(tick + fuse, fallback_pos, body_id,
inverse)` — body id 0 is the non-body path (creepers). When the blast runs it
`take()`s the body so it explodes at the real position, and shoves every live
body (`bodies.impulse`, radius R+2 — still-fusing primed TNT and falling
blocks already in flight). Gravity blocks sitting in the world are destroyed
like everything else; a gravity block that loses support outside the sphere
still falls normally through `FallingBlockEvent`. TNT spawning at the body cap evicts the oldest falling body; a falling
spawn at the cap leaves the block in place.

Rendering reuses the terrain path: `update_render` emits every non-TNT
body's full block model through the shared per-cell emitter
(`block_mesh_emit.hpp` — the same multi-box instance set the chunk mesher
produces: stairs incl. corner shapes, fences with their connection rails,
piston heads incl. the arm, repeaters with torches + glow shell, anvils,
signs, dust, rails) into `World::body_batch`, a `BlockInstanceBatch` grouped
by render order and by the chunk containing the body's centre cell.
`ChunkLoader::draw` then renders each group right after that order's terrain
through the chunk shader and shared index buffer (full-shell face ranges;
`chunk_ib_buffer` lazily uploads the buffer since a joining client can draw
remote movers before its first chunk is revealed),
binding the group chunk's 3D light volume (`light_ensure_texture`, or
`light_fallback_texture()` for unloaded/missing chunks) — so bodies get
terrain-identical models, lighting and blending, and the reflection pass
covers them for free. All bodies draw at full 1.0 cell size; `BODY_SIZE`
(0.98) stays the physics/collision box only, so a falling body's drawn
origin is `min - (1-BODY_SIZE)/2` while a piston mover slides cell-to-cell
with no inset. Neighbour-dependent shapes freeze the form they had when the
move started: `Body::nb` is a 3x3x3 snapshot taken at spawn before the
piston's MOVING_PISTON/AIR writes (all-AIR for falling/net-spawned bodies —
no neighbour-shaped block falls). Emitter neighbour culls
(`cull_against_neighbors`) stay off for bodies. Body instances carry
`BLOCK_COORDS_ENTITY` in `face_shift`, which only disables the per-cell
random texture rotation (the cell changes mid-move); lighting, AO and face
grow are terrain's. The batch draw must rebind the chunk shader before its
raw `glUniform3f(u_LightBase)` — the opaque occlusion probe leaves
`occl_shader` bound, and a stale light base lit bodies from the last-drawn
chunk's volume (view-dependent black flicker). Primed TNT keeps its own
`render_tnt` + `primed_tnt_shader` chain (`PrimedTntInstance`: transform +
light + CPU fuse-blink `flash`). Chains and the batch are only touched
after `init()`/`render_inited`, so headless tests simulate fine. Landed
bodies keep emitting at their rest cell until the target chunk's
`needs_repopulation` drains (the remesh safety net). In multiplayer each
body is simulated by the client that caused it (the "causer simulates"
rule for *entities* — block events instead follow the chunk
OWNER-simulates rule, `docs/multiplayer.md` "Simulation authority",
which is what spawns those bodies: the owner becomes the causer) and
mirrored to viewers; see "Multiplayer entity sync" below for the
spawn/state/remove/handover rules.

## Arrows

`ArrowEntities` (`include/common/arrows.hpp`, `src/common/arrows.cpp`,
owned by `World` as `world.arrows`) is the projectile sim for bow arrows,
blaze fireballs and thrown ender pearls — a headless CPU tick in the same
shape as `ItemEntities`/`BlockBodies`
(`MAX_ARROWS` = 256, oldest evicted at the cap; frozen in capture mode and
while the center's chunk isn't `CHUNK_LIVE`). MCP `sync_arrows` may also
create external projectile mirrors: they reuse this renderer and mirror
motion path but carry no network id, never collide/damage/stick/persist or
teleport, and are removed when the agent omits or disconnects them. `repgame_fire_arrow` (the
bow's right-click) spawns one at `ARROW_SPEED` (0.42 blocks/tick, ~60
blocks/s) biased a step along the look vector; each tick integrates
gravity 0.001/tick² + drag (air 0.9986, water/lava medium 0.93 — arrows
still sink underwater), then moves a point-sized collision box
(`Collision::move_box`, so plants/torches don't collide) along the
segment and cross-checks `MobManager::raycast` against the whole intended
path — the nearer of block-vs-mob wins, so a fast arrow can't tunnel
through either. move_box resolves each axis for the whole substep, so a
face reached mid-substep still lets the lateral axes slide to the substep
end — a grazing hit would land the arrow on a lattice ~COLLISION_MAX_SUBSTEP
apart along the wall — so on a hit the tick segment is re-marched with
`Collision::box_collides` for the first contact and the arrow sticks there
instead. move_box only clamps faces the leading edge crosses, so
a spawn already inside a solid (a point-blank release into a wall) is
settled as a block hit where it sits (`Collision::box_collides`) instead
of tunnelling through. All three calls run with `projectile=true`, so
arrows/pearls/fireballs collide with the visual height of fences, walls and
closed gates (they don't extend 1.5 into the cell above like actor boxes).
Lava/fire contact destroys the arrow with a `fizz`.
Arrows and ender pearls bounce off slime: when every face the box hit is
bouncy and each reflected axis still clears `BOUNCE_MIN_SPEED`, the hit
axes reflect at `speed * bounciness` and flight continues (tops and walls
alike — a pearl keeps flying instead of teleporting); once the hops decay
below the rest speed the normal stick/`pearl_lands` path runs. Fireballs
never bounce.
Blaze fireballs (`NET_ARROW_FLAG_FIREBALL`, set by `MOB_AI_HOSTILE_BLAZE`'s
volley shots) are the same sim with the flag on: flat trajectory (no
gravity or medium drag, and lava/fire don't destroy them), they burst
with a `fizz` on block impact instead of sticking, and they render as a
camera-facing `FIRE_CHARGE` billboard ~1.2 blocks wide rather than the
velocity-aligned arrow sprite.
Thrown ender pearls (`NET_ARROW_FLAG_ENDER_PEARL`, spawned by
`repgame_throw_ender_pearl`) share the same ballistic collision sim but
never stick, damage, or become pickupable: the first block or mob impact
removes the pearl and emits an `ArrowTickOutput::pearl_lands` contact
point plus hit-face normal. The throwing client turns that into a feet
placement (`repgame_ender_pearl_teleport`), first dismounting any ridden
vehicle, depenetrating along the contact normal on wall hits and zeroing
fall/horizontal motion. A pearl renders as a camera-facing `ENDER_PEARL`
billboard ~0.45 blocks wide.
Only the original throwing client's locally spawned pearl can teleport
its player — mirrors never simulate, and an adopted pearl whose thrower
disconnected carries no teleport right.

A block hit parks the arrow: `stuck` freezes the sim with the tip ~0.1
inside the hit face (`stuck_cell` is the cell whose collision face stopped
the box — a grazing edge hit can leave the rendered tip over air, so it
can't be derived from the tip position; it is rechecked each tick —
breaking that block releases the arrow to fall again, while an unloaded
anchor counts as still holding since collision treats it as solid), the
`arrow_hit` pool plays, and
the shooter-side stuck arrow can be walked over to collect one `ARROW`
into the inventory once `ARROW_PICKUP_DELAY_TICKS` counts down (the same
cooldown a player-thrown item spawns with; item-pickup box semantics,
`pop` sound; full inventory leaves it in place) and despawns after
`ARROW_DESPAWN_TICKS` (5 minutes). A mob hit emits an
`ArrowEntities::ArrowMobHit` via `ArrowTickOutput` and removes the arrow;
`RepGame::tick_entities` applies it through the melee path —
`mobs.hurt` (survival `ARROW_DAMAGE` 9.0, creative bows carry the
one-shot 1000.0) + `spawn_mob_drops` on kill, or ENTITY_ACTION/
NET_ACTION_HIT to the owner of a mirrored mob — so knockback, hurt
flash, panic and baby-drop rules all match melee.

Hostile mobs fire through the same sim (`mob_fired` on `Arrow`, set by
the `spawn` flag — `MobTickOutput::arrow_shots` from the skeleton's
ranged AI lands in `RepGame::tick_entities` which calls `arrows.spawn`;
`arrow_aim_vel` solves the no-drag ballistic lob for a target point,
drag costs a fraction of a block at skeleton ranges). A mob-fired
arrow swaps the hit set: it skips `mobs.raycast` entirely — no
friendly fire between mobs — and instead raycasts the local player's
hitbox plus the `MobRemoteTarget` list handed in by `tick_entities`
(same remote targets the hostile AI chases, so arrows only test
players in the mob's targeting dimension context). A hit emits
`ArrowEntities::ArrowPlayerHit` and removes the arrow: the local hit
goes through `RepGame::player_hurt` exactly like a melee
`MobPlayerHit`, a remote hit is forwarded to that player with
`NetEntities::send_player_hit` — the owning client simulates and the
victim applies its own damage, matching the melee path. Mob-fired
arrows skip player pickup (a stuck one isn't ammo) and only the local
client's own shots can hurt the local player.

Rendering reuses the dropped-item extruded-sprite mesh/shader
(`ItemSpriteInstance` over the shared `item_sprite_vertices` buffers,
`item_sprite_shader`): the `arrow` icon's diagonal is rotated in-plane
onto the shaft (the sprite mesh's +y samples image-down, so the
in-plane rotation is 315° so the tip leads), the sprite's +y aligns to the flight
direction (`orient` — the last nonzero velocity direction, which
stays put while stuck). The sprite plane is fixed in world space:
its normal is `cross(world up, fwd)` (x-axis fallback for vertical
shots), so a stuck arrow never reorients as the camera moves —
viewed shaft-on it correctly reads as a thin edge. Arrows are
never persisted to disk.

Multiplayer follows the body's "causer simulates" model (`NetEntityKind::ARROW`):
the shooting client runs the sim and streams ENTITY_STATE (stuck plus the
shooter's survival flag ride `NetEntityStateEntry::flags`,
`NET_ARROW_FLAG_*`); viewers hold mirrors that ease toward the streamed
pose with no physics/pickup/despawn of their own; the shooter's
disconnect hands the sim to the arrow's chunk owner via ENTITY_TRANSFER
adopt=1, and arrows in uncovered chunks are dropped rather than
persisted. Remote mob hits still go through ENTITY_ACTION.

## Vehicles

`Vehicles` (`include/common/vehicles.hpp`, `src/common/vehicles.cpp`,
owned by `World` as `world.vehicles`) is the rideable-entity sim — a
headless CPU tick in the same shape as `ItemEntities`/`BlockBodies`
(`MAX_VEHICLES` = 128; frozen in capture mode and while the vehicle's
chunk isn't `CHUNK_LIVE`). It is type-generic: every per-type constant
lives in a `VehicleTypeDef` row (`include/common/vehicle_types.hpp`,
table in `src/common/vehicle_types.cpp`) — the `name` spelling used by
scripts/mp-test/inspect, the drop item, the `MobModel` + skin, the
`width`/`height` box, the seat/eye offsets, and `physics`, which picks
the per-type sim the generic `Vehicles::tick` dispatches to
(`vehicle_physics.hpp` is the seam: `vehicle_tick_rail`,
`vehicle_rail_mirror_pitch`, `vehicle_rail_spawn_pose` for RAIL and
`vehicle_tick_boat` for `VehiclePhysics::WATER`). The enum is
append-only — `VehicleType` values persist in `carts_*` files and ride
the wire. Generic code always goes through
`vehicle_type_def( v.type )`; pair collisions sum the two vehicles'
half-widths.

`NetEntityRecord::type` carries the `VehicleType` on the wire —
`spawn_record` drops records that fail `vehicle_type_valid`. Mount and
rider routing keys off `net_entity_rideable( kind )` (packet.hpp) — the
seam a future rideable mob kind plugs into.

### Minecarts

`VEHICLE_MINECART` (`VehiclePhysics::RAIL`, sim in
`src/common/vehicle_rail.cpp`) is the rail cart. Minecarts spawn via
right-clicking a rail while holding `MINECART` (`spawn_on_rail` centres
on the cell and faces the rail axis nearest the look yaw) or via the
`cart` script command. `MAX_VEHICLES` counts owned vehicles and mirrors
alike. Local cart file IO stays off while `multiplayer_mode()` is on
(the server owns `carts_*` persistence).

Rail following projects the cart onto a per-cell path — the straight
segment between the shape's two `rail_endpoints` edge midpoints (the
ascending end sits a block up; a curve is the diagonal between its two
edge mids, like MC). Signed speed `s` along the path gets, per tick
(constants are MC 20-TPS values converted to `UPS_RATE`, all named in
`vehicle_rail.cpp`): downhill gravity `CART_SLOPE_ACCEL`, powered
`POWERED_RAIL` boost `CART_POWERED_BOOST` toward `CART_MAX_SPEED` (12 b/s),
a `CART_LAUNCH_KICK` off a rest cart whose powered-rail end faces a solid
block, unpowered `CART_POWERED_BRAKE`/`CART_POWERED_SNAP`, friction
`CART_FRICTION_RIDDEN`/`CART_FRICTION_EMPTY`, rider push
`CART_PUSH_ACCEL` capped at `CART_PUSH_MAX` (fed by
`VehicleTickInput::rider_*` while the player rides — see below), and
`CART_PLAYER_PUSH` when
the player's box overlaps an empty cart. The same overlap shove works
off-rail (`CART_PLAYER_PUSH_GROUND` — ground drag is much heavier than
rail friction, so the accel is stronger), accelerating the cart's
world-space velocity so a grounded cart can be pushed back onto a
track. Passing an endpoint steps into
the next rail cell (same level, one up when the exit end climbs, or one
down onto a rail ascending back); a solid next cell stops the cart at
the endpoint and no rail at all derails it — derailed carts run gravity/
drag through `Collision::move_box` and re-snap onto any rail their
bottom-centre enters (including one the player shoves them into). `raycast` picks vehicles for clicks — the
block-vs-entity compare in `resolve_target` uses the pick ray's shape
hit distance (`block_selection.block_hit_dist`), so a cart wins over the
rail under it even though it sits inside the rail's cell; overlapping
vehicles separate and swap along-normal speeds (equal mass).

Left-click a vehicle: creative removes it (no drop); survival
accumulates `CART_DAMAGE_PER_HIT` that decays (`CART_DAMAGE_DECAY`) so
three quick hits break it into a dropped item — the def's `item`
(`MINECART` for a minecart). `hurt_ticks` drives the render wobble.

Rolling SFX live in `vehicle_rail_sfx` (vehicles.cpp): a RAIL-physics
vehicle on a rail moving faster than ~0.1 blocks/s re-triggers the
`minecart_base` one-shot every ~1.9 s (the loop clip's length) with
gain following a sqrt ramp of horizontal speed, a `CART_SFX_VOLUME`
cap (on top of the
convert-time loudness normalization in convert_sounds.sh) and the
shared distance falloff; the cart the local player rides adds the
`minecart_inside` loop on a ~5.7 s retrigger. The plays are tracked
(`audio_play_sfx_handle`) and `audio_sfx_stop` cuts them short when the
cart derails, stops, loses its rider or is removed — otherwise a
clip's tail would outlive the movement. Mirrors run the same logic off their
streamed velocity; the countdowns and play handles live on `Vehicle`
(`roll_sfx_ticks`/`inside_sfx_ticks`/`roll_sfx`/`inside_sfx`) —
client-local like `paddle_phase`, never streamed.

Riding lives in `src/common/game/vehicle_ride.cpp`: right-click a
vehicle to mount (`repgame_vehicle_mount` — sneak-click skips it, like
other interactions), sneak to dismount (`repgame_vehicle_dismount`).
While `camera.riding_vehicle` is set, `process_movement` skips all body
physics and turns W/S intent into `VehicleTickInput::rider_push` (a
sneak press is edge-gated so one held through the mount click doesn't
eject instantly), and `repgame_vehicle_ride_follow` seats the camera at
`v.pos + def.rider_eye_offset` every tick right after `vehicles.tick`,
keeping `y_speed`/`horizontal_vel`/`fall_dist` zeroed — no fall damage
while riding. The ridden vehicle isn't targetable (`resolve_target_mob`
excludes it), can't be punched, and the player body doesn't shove
vehicles. Dismount picks the first player-box-free cell perpendicular to
the vehicle's yaw, then forward/back, then on top of it. Breaking
or losing the ridden vehicle clears `riding_vehicle`; `RepGame::cleanup`
dismounts before `player.dat` is written.

Rendering rides the mob-model pipeline: the def's `model`/`skin`
(a manifest model with no `MobType` — `docs/mobs.md`), one
`MobPartInstance` per cube under `mob_shader`/`mobsTexture`, transform
= interpolated pos × yaw × slope pitch × hurt-wobble roll ×
`def.model_scale`/16 × the shared `mob_bone_worlds`/`mob_cube_matrix`
model matrices.

Multiplayer (`NetEntityKind::VEHICLE`, protocol 17+) follows the
owner-simulated items model: the chunk OWNER simulates, streams
position/velocity/yaw plus `NET_VEHICLE_FLAG_HURT` in `flags`, and sends
removals; every other covering client holds an easing/dead-reckoned
mirror that runs no physics, collisions or pushes (its pitch is
re-derived locally per physics — the rail cell under it for minecarts —
pitch isn't streamed). A left-click on a mirror sends ENTITY_ACTION /
NET_ACTION_HIT instead of local damage; the owner applies it through
the same `hurt` path, so three quick survival hits still break the cart
and drop one `MINECART` item through the ordinary item-sync spawn.
VEHICLE `count` is the rider session id — server-authoritative; clients
never set NET_SE_COUNT on vehicle entries and the server strips it
before applying/relaying client-sent state. Remote players push nearby
empty vehicles through `VehicleTickInput::extra_pushers` (remote avatar
feet) on whoever simulates.

Riding sync: right-clicking a vehicle sends ENTITY_ACTION /
NET_ACTION_MOUNT (client `pending_mount`, 3 s timeout) — never a local
mount, even when the client owns the vehicle's chunk. The server accepts
only while `count == 0` and the requester views the chunk, then writes
`count` to the rider's session, broadcasts a server-originated
POS_ABS|VEL|COUNT state to all viewers (incl. the requester) and, when
the rider isn't the chunk owner, ENTITY_TRANSFERs the record to the
rider. From then on the RIDER simulates (`Vehicles::sim_here` —
`rider_session == my session`, else the chunk owner for empty vehicles)
and streams state; the chunk owner's state is ignored and ENTITY_ACTION
routing (e.g. HIT) goes to the rider. A ridden vehicle crossing chunk
boundaries moves the record but sends NO transfer — simulation stays
with the rider. NET_ACTION_DISMOUNT (sent after the dismount's immediate
POS_ABS flush) broadcasts `count = 0` and hands the record back to the
chunk owner; the ex-rider keeps simulating until that COUNT=0 state
arrives so the vehicle doesn't stall mid-handoff. Rider disconnect clears
the rider on every rideable record before view teardown — an owned chunk
gets an adopt=1 transfer plus the COUNT=0 broadcast, an uncovered one is
persisted via `persist_stray_entity` with `count` already 0. Riders see
themselves through the single-player path; other clients seat the remote
avatar via `NetPlayerPayload::riding_vehicle` + `apply_vehicle_seats`
after `vehicles.tick` (feet at `Vehicles::seat_pos`, body yaw =
`Vehicles::rider_yaw` — the vehicle yaw, flipped 180 while a cart runs
backwards along it (`Vehicle::rider_reversed`, derived each tick from
`vel`, latched below `CART_RIDER_FLIP_SPEED`) — head keeps the streamed look; seated mobs skip gait/crouch and fold
their legs in `mobs.cpp`). Avatars riding a vehicle are excluded from
`extra_pushers` and ridden vehicles are never pushed or rider-targeted.
Server-side, vehicles persist in `carts_*` sidecars exactly like items
(uncover/empty rewrite, stray persist, reload as minted records with
count=0).

Persistence is the items-style sidecar flow: `VehicleFileRecord`
(`x,y,z` + `vx,vy,vz,yaw` + `type` — the on-disk `carts_x_y_z` name is
unchanged) staged per-chunk on the worker, adopted in `World::render`
next to `items.adopt_chunk`, persisted on window exit and
`persist_all`, non-finite and invalid-type records dropped (pre-`type`
40-byte files zero-fill the tail and load as `VEHICLE_MINECART`).
Local vehicle IO is off in multiplayer and capture mode, same gates as
item entities.

### Boats

`VEHICLE_OAK_BOAT` … `VEHICLE_POPLAR_BOAT` (ten wood variants, all
`VehiclePhysics::WATER`, sim in `src/common/vehicle_boat.cpp`) share one
`MOB_MODEL_BOAT` with the variant picked by the def's `skin`. The hull
footprint is a 1.25 × 2.0 rectangle (def `width`/`length`) rotated by
yaw; `vehicle_type_for_item` maps each `*_BOAT` item.

Collision uses a compound oriented hull (`src/common/vehicle_hull.cpp`):
the footprint is a union of concentric yaw-aligned rectangles
(`VehicleTypeDef::hull_rects` — boats use 1.50×1.25, 1.80×0.80 and
1.94×0.30, every corner inside radius ~0.99 of centre so the union can
spin in place in a 2-wide channel while the narrow end rects still
cover the bow/stern; types without rects fall back to the single
`length × width` rect). For a hull at `(pos, yaw)` the terrain
`block_collision_boxes` (slabs and
fences included) under the union's XZ bounding box are SAT-tested in 2D
against each rect on four axes (world x/z, hull forward/side);
a box only counts when its Y range overlaps the hull's by more than a
skin (`HULL_SKIN`), so the block a boat rests on never pushes sideways.
Types with `length <= width` (minecart) keep the plain AABB path. XZ
motion is move-then-depenetrate: per substep (`COLLISION_MAX_SUBSTEP`
bound, so a push can never resolve to the far side of a one-block wall)
the hull translates, then up to four passes push it out along the
minimum-translation vector of the deepest overlap and strip the
velocity component into each contact normal — the tangential part
survives, which is what makes a boat slide along a wall instead of
stopping dead. The total push per tick is capped (`BOAT_PUSH_CAP`,
0.3), so a badly embedded hull (vehicle-vehicle separation, a stale
mirror handoff, a legacy save) escapes over a few ticks rather than
teleporting; a substep whose passes leave the hull deeper than it
started is rejected outright. Turning is rotate-then-depenetrate: the
yaw delta is applied, the rotated hull is depenetrated positionally (no
velocity change) and accepted when it ends skin-clear within the push
cap; otherwise a half-delta is retried once, else the yaw is reverted
and `yaw_rate` zeroed — the depenetration slide is kept when it doesn't
worsen the overlap, so holding A/D pivots a pressed hull off the wall
or wiggles it out of a wedge. Rotation gets its own much smaller shared
budget (`BOAT_TURN_PUSH_CAP`, 0.02 — a ~1.2°/tick pivot only needs to
move a hull corner a hair), so a refused turn can't fling the boat. Y stays AABB-style (`vehicle_hull_move_y`
crossed-face clamp), but only against boxes some hull rect strictly
overlaps in XZ. `vehicle_hull_collides` (pair-separation
revert, placement fit) uses the same exact union test; the coarser
`vehicle_hull_boxes` sub-grid survives only for raycast picking, player
shove overlap and the pair touch test. Vehicle-vehicle separation
reverts a push that would embed a hull in terrain.

Placement (`repgame_vehicle_place` in `vehicle_ride.cpp`): the water ray
(`pick_water` in `game_tick.cpp`) runs whenever the held item maps to a
WATER-physics type, so right-clicking water with a `*_BOAT` item spawns
the boat centred on the hit cell with its bottom at
`surface − VEHICLE_BOAT_DRAFT` and yaw = `camera.angle_H`; with a solid
block selected instead it spawns on top when the box fits. Survival
consumes one item, `click_delay_right` 30 ticks; MP spawn goes through
the generic `spawn()` announcement.

The medium is decided per tick from fluid samples over the hull
footprint (4 corners + centre, `fluid_in_cell` — waterlogged counts,
lava doesn't; the surface is the max `fluid_surface_height`):
`UNDER_WATER` (water above the box top — rises via `BOAT_RISE_ACCEL`
capped at `BOAT_RISE_MAX`), `IN_WATER` (a damped spring on `vel.y`,
`BOAT_BUOY_ACCEL` × `BOAT_VERTICAL_DAMP`, settles the bottom at
`surface − BOAT_DRAFT`), `ON_LAND` (rests on the hull's axis-clamped move),
`IN_AIR` (gravity like the derailed cart).

Ridden boats take `VehicleTickInput::rider_forward`/`rider_turn`
(`process_movement`'s riding branch maps W/S to forward/back paddle,
A/D to steer — the camera stays free-look): `BOAT_FORWARD_ACCEL`,
`BOAT_BACK_ACCEL` (⅛), `BOAT_TURN_ACCEL` × `BOAT_TURN_DAMP` (MC's
≈180°/s steady rate), friction `BOAT_FRICTION_WATER`/`_AIR` vs the much
stronger `BOAT_FRICTION_LAND` — all MC 20-TPS values converted to
`UPS_RATE` like the rail constants. Mounting a water vehicle snaps
`camera.angle_H` to the hull yaw, and `repgame_vehicle_ride_follow` adds
the hull's yaw delta to `camera.angle_H` so the view turns with the boat
while otherwise remaining free-look. Walls deflect the hull through the
move-then-depenetrate solve described above (sliding, no tunnelling,
stays afloat); empty boats are
shoved by player overlap
(`BOAT_PLAYER_PUSH`), ridden ones never are. Dismount prefers adjacent
land cells and falls back to the water beside the boat. No step-up and
no water-current push yet — follow-ups; the rendered 2.0×1.25 hull can
visually overlap terrain ~0.03 bow/stern-first and ~0.18 on a diagonal
corner where the narrower collision rects don't reach (the price of a
spin-in-2-wide hull). Mirrors run no physics and hold
`pitch = 0`; the paddle bones row by `paddle_phase` (advanced by
horizontal speed while any rider is aboard — render-only, not
streamed). Everything else — hurt/drop of the variant item, mount
routing, remote seats, persistence, pair collisions — is the generic
vehicle path.

## Multiplayer entity sync

Protocol v10+ (`include/common/net/packet.hpp`; ENTITY_STATE became
mask-coded delta stream in v12) — "server arbitrates, owner
client simulates". The server (`ServerEntities`, `server_entities.cpp`)
holds the authoritative entity table per chunk and never simulates;
clients (`NetEntities`, `net_entities.cpp`) announce what they own and
mirror the rest. A client declares its interest with VIEW (clamped to
`NET_ENTITY_RADIUS_XZ` ±8 / `NET_ENTITY_RADIUS_Y` ±3 chunks); per covered
chunk the server assigns roles — OWNER to the nearest covering player
(hysteresis: the incumbent keeps it while within best+2 chunks), VIEWER
to the rest — and pushes CHUNK_ROLE grants carrying the chunk's live
records plus the chunk's tombstoned natural-roll indices
(`removed_natural`). Net ids are `(session << 32) | counter`; session 0
is server-minted (chunk-load restores), and the `0xFF` top byte is the
deterministic natural-mob namespace — `net_natural_mob_id` packs the
home chunk + roll index so tombstones key off the index alone. Every
streamed entity carries a
`net.chunk` — the server's belief of its chunk — which drives all local
ownership checks, so an entity keeps streaming while it physically
crosses until the server's ENTITY_TRANSFER lands.

Messages (`NetMsgType`): WELCOME assigns the session id; VIEW declares
coverage; CHUNK_ROLE grants/revokes per-chunk roles with records;
ENTITY_SPAWN announces a new entity — relayed to *all* viewers including
the sender, whose echo doubles as the spawn's ack (a CHUNK_ROLE snapshot
generated before the spawn reached the server would otherwise wipe the
sender's predicted copy on apply and never restore it); ENTITY_STATE
streams state (batched
every 12 ticks; since protocol 12 each entry is mask-coded — `NetEntityStateEntry::
present` picks which fields follow: pos absolute f64 (POS_ABS — first
send, move-gated keyframes, out-of-range deltas) or a 1/256-block i16
delta (POS_DELTA) against the receiver's last-known pos, vel as 1/4096
i16s, yaw as a u8, and count/health/flags only when changed. Receivers
dead-reckon `net.pos += net.vel` per tick, so the owner only emits when
the sim diverges from that prediction (`netsync_drifted`: >1/16 block of
pos drift or >1e-3 vel change), an aux field changed, the entity would
cross a chunk boundary (`netsync_chunk_changed` — keeps the server's
believed chunk fresh for silent movers), the record is >2 blocks stale
(`netsync_stale` — CHUNK_ROLE grants hand newcomers the last-streamed
pos), or the 10 s move-gated keyframe backstop is due
(`netsync_keyframe_due` — stationary entities never keyframe at all: a
still entity would only re-send its own record). Stuck arrows predict
vel=0 (their streamed vel is the entry direction, not motion). Dying mobs
stream vel=0 too — a corpse freezes where it stood (tick_mob returns
early on death_ticks, so the kill blow's kb/hop vel is never integrated),
and mirrors also zero the prediction on the DYING flag edge — otherwise
the leftover vel would dead-reckon the corpse into a sawtooth bob between
drift corrections. The delta baseline is the
entity's sent_pos for owners, the server's pre-update record for relays,
and `net.recv_pos` for receivers; chunk crossings apply the
shared `net_entity_next_chunk` margin — an entity only changes chunks once
it sits NET_ENTITY_CHUNK_MARGIN=0.5 blocks inside the new one, so a
boundary-resting entity never flip-flops owners); ENTITY_REMOVE removes
with a reason; ENTITY_TRANSFER switches ownership (adopt=1) or demotes to
mirror (adopt=0); ENTITY_ACTION carries hits against remote entities
(NET_ACTION_HIT + damage), mob feeding (NET_ACTION_FEED + the claimed
`item` — the owning client's `feedable()` re-validates it
against the type's breed foods (`MobTypeDef::breed_items` plus
`breeds_with_flowers`) before applying), and mob shearing
(NET_ACTION_SHEAR — `shearable()` re-validates `item == SHEARS` plus the
adult/unshorn state before the owner's `shear()` applies it);
PICKUP_REQUEST/PICKUP_RESULT arbitrate item pickup races server-side
(exactly one grant, partial pickups reduce the count via a server state) —
hopper suction rides the same arbitration: the lease holder requests the
net id with the hopper's free space as `room`, records it in
`NetContainers::hopper_pickups`, and the granted RESULT inserts into the
hopper (overflow spills back as an item entity) instead of the player
inventory (`docs/multiplayer.md` "Containers");
CHUNK_POPULATED marks a chunk's natural-mob roll done for this coverage
(the server's `rolled` flag is in-memory only — a re-covered chunk
reports `populated=0` and re-rolls, since pristine products were
dropped); PLAYER_HIT carries
a remote mob's melee hit to its target; EXPLOSION relays a blast.

Client-side, items, mobs and bodies share one bookkeeping struct:
`NetSync` (`include/common/net/net_sync.hpp`) carries the net id, the
mirror/owned flag, the server's-belief `chunk`, the dead-reckoned easing
target `pos`/`vel` plus its `recv_pos` anchor, and the sent-state
snapshot + keyframe tick that drive the 12-tick batch cadence. The
`netsync_*` helpers (`netsync_find`,
`netsync_apply_record`, `netsync_track_chunk`, `netsync_send_remove`,
`netsync_keyframe_due`/`netsync_drifted`/`netsync_decoded_pos`/
`netsync_wire_vel`/`netsync_mark_sent`) implement the
parts all three entity types used to duplicate: find-by-net-id, spawn
from a record, chunk tracking via `net_entity_next_chunk`, removal, and
dead-reckoned send-throttle. Entity-specific payload (item count/pickup, mob
yaw/health/variant/flags, body kind/fuse/transfer) stays per-type.

Items, mobs and vehicles are chunk-owner simulated: the OWNER spawns,
streams
states, and sends removals (LANDED/DIED/DESPAWN/PICKED_UP/EXPLODED);
everyone else holds easing mirrors. The server persists items,
non-despawnable mobs and carts in `items_`/`mobs_`/`carts_` sidecar
files on uncover —
client-side entity files are off while the session is or was connected
(`multiplayer_mode`; a never-connected session persists locally).
The OWNER grant also rescans the chunk's redstone gates for revival
candidates (`NetEntities::apply_chunk_role` → `redstone_revive_gates`):
a clock frozen when its previous owner disconnected is re-evaluated by
the new owner after the `REDSTONE_REVIVAL_CONFIRM_GT` confirmation
window (docs/redstone.md, "Unload/load persistence"). Losing the role
(OWNER→non-OWNER), unloading an owned chunk, or quitting hands the
chunk's in-flight redstone-queue timers to the server as
`TIMER_HANDOFF`, which re-routes them to the new owner or attaches them
to a later OWNER grant (and persists them in the `timers_*` sidecar in
between) — revival is the fallback only when no handoff could run
(docs/multiplayer.md, "Pending-timer handoff").
Natural mob spawning runs on the OWNER of an
unrolled chunk from `Chunk::spawn_mobs`'s seeded roll, announced with
`NET_MOB_FLAG_NATURAL` and completed by CHUNK_POPULATED; the roll skips
the grant's `removed_natural` indices and ids already live locally.
Natural-mob provenance follows the single-player rules
(`docs/mobs.md`): pristine naturals (NATURAL && !TOUCHED) are never
persisted — the server drops their records on uncover and the next
coverage re-rolls them; a mob gains `NET_MOB_FLAG_TOUCHED` on a player
hit or in a player-edited chunk, which tombstones its roll index in the
home chunk's `removed_natural` and turns it into an ordinary persisted
record. The server drops a natural ENTITY_SPAWN when the sender isn't
the owner, the chunk already rolled, the index is tombstoned, or the id
is already live — bouncing it back with ENTITY_REMOVE when the id isn't
live so the sender's copy dies. Hits on mirrored mobs go through
ENTITY_ACTION to the
owner; owned hostiles also target remote players via `remote_targets` and
reach them through PLAYER_HIT (`NetPlayerPayload.flags` bit0 =
targetable). Mob breeding state rides the same streams: `NetEntityRecord.age_ticks`
is negative for a baby's remaining growth and positive for an adult's
re-breed cooldown, `NET_MOB_FLAG_BABY` carries the half-scale flag through
state entries (a mirror keeps its own countdown while flagged), and
feeds reach the owner as ENTITY_ACTION/NET_ACTION_FEED — see
`docs/mobs.md` "Breeding". `NET_MOB_FLAG_LOVE` carries a mob's in-love
state the same way; its rising edge opens the feed-heart window on
every client, not just the owner. `NET_MOB_FLAG_SHEARED` likewise
carries the sheared-sheep state (model swap + wool-off flag through
spawns and state entries — see `docs/mobs.md` "Shearing"), its rising
edge playing `sheep_shear` on mirrors, and persists through the
provenance mask in the `mobs_` sidecars like TOUCHED.

Bodies (falling blocks + primed TNT + piston movers) and arrows differ:
the *causing*
client simulates — ENTITY_SPAWN fixes a sim fd
(`net_entity_causer_simulated`, the server's `body_sim_fd` table covers
all three kinds), only that client's states and removals count, chunk
crossings never transfer, and crossing/spawning into uncovered space
just drops the server record (bodies and arrows are never persisted).
When the sim disconnects, the entity's chunk owner takes over via
ENTITY_TRANSFER adopt=1 (primed TNT reschedules its fuse event
locally; an adopted piston mover that reaches its slide end with its
destination cell still `MOVING_PISTON` runs `piston_land_cell` to land
the carried state — the old sim's landing events died with it);
entities in uncovered chunks are erased. Mirrors interpolate
only — no physics, landing, impulses, or collisions — and die on
ENTITY_REMOVE, CHUNK_ROLE NONE, or disconnect. Piston movers are the
exception to position streaming: they emit no ENTITY_STATE at all
(their slide is a deterministic lerp the mirror replays locally), and
their removes carry `NET_REMOVE_LANDED` so the mirror parks in its
landed list instead of vanishing a frame before the landing block
write. Blasts send EXPLOSION
after running locally; receivers play the sound and impulse their own
bodies/items (mirrors skip impulses — their sim applies it), while block
damage arrives separately through BLOCK_UPDATE.

`make server-test` covers ownership, hysteresis, relays, crossing,
pickup arbitration, persistence, natural-spawn gating, body sim rules,
handover and disconnect cleanup end-to-end against the real ServerLogic.

### WIP notes

Two behaviours currently in the tree are works-in-progress:

- **Server-side chunk-crossing hysteresis** (WIP): the server applies
  `net_entity_next_chunk` (`NET_ENTITY_CHUNK_MARGIN` = 0.5,
  `include/common/net/packet.hpp`) when it updates an entity's `net.chunk`
  from streamed states in `server_entities.cpp` — an entity only changes
  chunks once it sits at least 0.5 blocks inside the new one, so a
  boundary-resting entity never flip-flops owners.
- **Client stale-grant filtering** (WIP): `late_ids`/`gone_ids` in
  `include/common/net_entities.hpp` keep a pending CHUNK_ROLE grant's
  record snapshot honest — ENTITY_REMOVE lands ids in `gone_ids` so dead
  entities aren't resurrected by a late grant (or by a stale spawn relay,
  including our own echo), and ENTITY_SPAWN adds ids to `late_ids` so
  post-grant spawns survive the grant's resync wipe. The sender-included
  spawn echo covers the remaining gap — a spawn sent while the chunk's
  grant was still in flight registers into the pending grant's
  `late_ids` (or respawns after a wipe, since the snapshot can't know
  about it either way), and `late_ids` carry over when a newer grant
  supersedes a still-pending one. The resync wipe additionally keeps any
  entity whose id carries our session (`id >> 32 == session`): our in-view
  spawns are always live server-side, so absence from the snapshot only
  means it predates the spawn — that holds even against a server that
  pre-dates the spawn echo. The exception is marked by `stray_spawns`:
  spawns sent while their chunk sat outside our advertised VIEW are
  sidecar-persisted under no id and re-minted on cover, so the wipe still
  runs for them (the remapped record respawns in the same grant).
  Entities kept via `keep_ids` settle
  `net.mirror` to `!owned` at apply: a relay received before the role was
  known can't guess the sim side correctly.

### Multiplayer e2e harness

`make mp-test` runs `tools/mp_test.py`: it boots a real `RepGameServer`
plus headless clients (`SDL_VIDEODRIVER=offscreen`,
`SDL_AUDIODRIVER=dummy`) on a free port and drives them through 15
scenarios (item mirrors/pickup/race/transfer, ownership flips, natural
mobs, mob combat, remote targeting, falling blocks, TNT blast/handover,
persistence, disconnect cleanup, first-VIEW correctness), asserting
cross-client consistency
from per-tick JSON dumps. Full usage: the `mp-test` skill
(`.devin/skills/mp-test/SKILL.md`); the ctl command list and env seams
live in `include/common/mp_test.hpp`.
