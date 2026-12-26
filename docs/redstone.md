# Redstone, mechanisms & block events

Delayed block behaviour runs through two cooperating systems. Genuinely
timed work — torch inversion, repeater delays, piston/door moves, button
releases, water spread, support checks, gravity — runs through the
scheduled-event queues. The wire layer — dust power/shape, weak and hard
power in solids, mechanism activation — is different: those are pure
functions of the connection graph plus the hard power sources, so they
are settled **synchronously to their fixed point at the end of the drain
the triggering write landed in** (`redstone_settle`, see below). Wire is
instant, gates keep their delays — MC's computational shape. Power
levels live on the cells (`BlockState::current_redstone_power`, held in
`Chunk::extras` when nonzero), so a chunk reload restores the whole
powered network without replaying anything.

## The two clocks

RepGame runs two clocks. The **physics clock** is `tick_number` itself,
incremented once per update at `UPS_RATE` (144/s). The **redstone clock**
is Minecraft's 20 Hz game tick ("gt"):
`redstone_tick_now(state) = tick_number * REDSTONE_UPS / UPS_RATE`
(`include/common/block_update_events/schedule.hpp`) — a pure function of
`tick_number`, so there is no persisted or synced state for it. Each
clock has its own `BlockUpdateQueue`: `RepGameState::blockUpdateQueue`
for physics events, `RepGameState::redstoneQueue` for redstone events.

`repgame_drain_block_updates` runs once per physics tick from
`RepGame::process_block_updates` (`src/common/game/player.cpp`) after
the random ticks: first the physics queue, then the redstone queue at
the current redstone time. The two queues have *different* firing
semantics:

- Physics (`processAllBlockUpdates`) fires events with `tick_number`
  *strictly less* than now — an event tagged "now" lands next tick.
- Redstone (`processUpTo`) first pops every event with `tick <= now`
  into a local batch, then runs the batch — so an event queued while
  the batch runs, even one due now, waits for the next drain.

A delay of 0 therefore means "the next drain" on either clock: physics
delay 0 fires next physics tick, redstone delay 0 fires on the next
game-tick drain. Explicit delays on the redstone queue are what wait for
game-tick boundaries.

After both queue drains, `repgame_drain_block_updates` runs
`redstone_settle` (`src/common/block_update_events/redstone_settle.cpp`):
the wire-instant pass. Every power-affecting write funnels through
`queue_neighbor_block_updates`, which seeds the written cell into
`RepGameState::redstone_dirty_seeds`. The settle expands the seeds
across the same wake-neighbour set the queued path uses
(`redstone_wake_offsets` — 6 face neighbours plus the corner-gated
diagonal dust cells), recomputes each cell through
`recompute_cell_redstone_state` — the exact function `perform_checks`
uses — and applies differing states in place (world write + relay +
mechanism edge triggers), spreading to the changed cell's wake
neighbours. Termination is change-driven: a cell only re-spreads when
its state actually changed, and cells past the power-15 frontier never
change, so no distance cap is needed (a hard iteration cap logs and
bails as a pathology backstop). This is sound because the layer is
acyclic within a drain: hard sources are invariant mid-drain (torches
and repeaters only change through delayed queued writes), hard power in
solids derives from sources, dust power derives from the connection
graph plus hard power (`compute_dust_power` never reads other dust),
weak power derives from dust, mechanism activation from all of it — so
each cell has a unique target state and the worklist converges. Torches
are explicitly skipped: their power stays on the 2 gt queued write,
since an inverter with no delay would oscillate inside one drain.

## Scheduling

`include/common/block_update_events/schedule.hpp` (included from .cpp
files only) is the only way to queue an event:

- `schedule_block_update<E>(state, delay, args...)` — physics clock,
  fires `delay` ticks out; 0 = next tick.
- `schedule_redstone_update<E>(state, delay_gt, args...)` — redstone
  clock, fires once `redstone_tick_now` reaches now + `delay_gt`; 0 =
  the next game-tick drain.

**Never schedule from `this->tick_number`** — inside an event it is in
whichever base queued it, so it can't seed a target time on either
clock. `BlockUpdateEvent::performAction(RepGameState&)` takes no queue,
which forces every site through these helpers with an explicit clock.

`queue_neighbor_block_updates(state, pos)` — the neighbour wakes every
block write fans out — always schedules on the physics clock with delay
0, whichever queue the write came from.

Events are pooled — `addBlockUpdate<E>(args...)` placement-news them
into fixed slots carved from seed_fifo's shared 4KB block pool, so a
fluid drain or TNT chain costs no heap traffic. Redstone-clock timer
events persist across chunk unload and save/exit — see "Unload/load
persistence" below. Physics-queue events (TNT fuses, falling blocks,
fluid updates) still die with their chunk: fluids re-derive from cell
state on reload, bodies are the unpersisted remainder.

Which events wait on which clock:

| Site | Clock | Delay |
|---|---|---|
| Wire layer (dust/solid/mechanism power+shape) | settle | same drain |
| `perform_checks` torch power write | redstone | `REDSTONE_TORCH_DELAY_GT` (2) |
| `perform_checks` support kill (AIR write) | physics | 0 |
| `FallingBlockEvent` | physics | 2 |
| `LeafDecayEvent` | physics | jittered |
| `FluidUpdateEvent` | physics | `fluid_schedule_update` |
| `RepeaterEvent` schedule/re-arm | redstone | `2 * delay` |
| `RepeaterEvent` on/off write | redstone | 0 |
| `ObserverEvent` schedule/re-arm | redstone | `OBSERVER_DELAY_GT` (2) |
| `ObserverEvent` on/off write | redstone | 0 |
| `piston_update` on a power edge | inline | same drain |
| `piston_update` on a neighbour wake (`perform_checks`) | inline | same drain |
| `PistonEvent` landing re-check | redstone | 0 |
| `PistonLandEvent` per moved cell | redstone | `PISTON_MOVE_GT` (2) |
| `DoorEvent(SYNC_POWER)` | redstone | `DOOR_DELAY_GT` (1) |
| `tnt_ignite` fuse | physics | `TNT_FUSE_TICKS` |
| Button press write | physics | 0 (instant) |
| Button release | redstone | 20 / 30 gt |
| `PressurePlateEvent` start/write/recheck | redstone | 0 / 0 / `PRESSURE_PLATE_RECHECK_GT` (20) |
| Right-click toggles, buckets, harness writes, place/break | physics | 0 |
| `TntExplodeEvent` | physics | unchanged |
| Neighbour wakes (all writes) | physics | 0 |

The event types live in `src/common/block_update_events/`:

- `PlayerBlockPlacedEvent` — the universal "write this BlockState here"
  carrier. `state_update=false` is a real place/break (survive-checks,
  replaces `can_be_placed_in` cells only, spawns debris); `true` is an
  in-place mutation of the same block (power/display/rotation change —
  dropped entirely if the block meanwhile changed id, so a stale update
  can't resurrect a broken block). It validates
  (`player_placement_valid`, `block_can_survive_at`), writes via
  `World::set_loaded_block` + `multiplayer.set_block`, then fans out
  `queue_neighbor_block_updates` — the 6 face neighbours plus the
  diagonal dust cells whose corner gates them (see "Dust"). The edge
  triggers — door power sync, piston extend/retract, TNT ignition (see
  "Mechanisms") — run through `repgame_redstone_edge_triggers`, shared
  with the settle's cascade writes so both paths trigger mechanisms
  identically.
- `BlockNextToChangeEvent(tick, pos, offset)` — "something changed at
  `pos`, re-evaluate `pos+offset`". `performAction` runs `perform_checks`
  in *both* directions: the neighbour re-derives its own state, and the
  changed cell re-checks the neighbour's effect on it (a block broken
  under a torch must tell the torch, not just be told).
- `FluidUpdateEvent` — the water/lava flow sim, scheduled by
  `fluid_schedule_update` on face-adjacent wakes and by the random-tick
  rescue. The whole model lives in `docs/fluids.md`.
- `RepeaterEvent` — delayed power re-emission for repeaters; see
  "Repeaters" below.
- `ObserverEvent` — the observer's pulse tick; see "Observers" below.
- `FallingBlockEvent`, `DoorEvent`, `PistonEvent`,
  `PressurePlateEvent`, `TntExplodeEvent` — mechanism-specific; below.

## The power model

`recompute_cell_redstone_state` (`BlockNextToChangeEvent.cpp`) recomputes
one cell's `current_redstone_power` and wire shape from scratch against
live neighbours, never reading the cell's own stored power. Two paths
drive it: the drain-end settle applies it synchronously across the
cascade (that's what converges propagation — a ring settles when no
recompute changes anything), and the queued wake path
(`perform_checks`) uses it for the torch delay write, the sole remaining
queued power write. MC's two power strengths map onto the stored level:

- **Hard (>1) power** is emitted by sources: `initial_redstone_power`
  blocks (redstone block — always emits at that level), powered redstone
  torches (`REDSTONE_TORCH_POWER` = 15), and pressed buttons/plates or
  thrown levers strongly powering the block they're attached to
  (`activator_attached_to`). A torch also strongly powers the block
  directly above it. Hard power is what dust reads.
- **Weak (1) power** is what a solid block gets from powered dust whose
  shape points into it (`dust_points_toward`), dust directly above it
  (always feeds down), or a redstone torch beside it that isn't attached
  to it. Weak power turns torches off and activates mechanisms but is
  *not* read by dust.
- **Mechanisms** (`is_redstone_mechanism`: pistons, lamps, doors, TNT, hoppers)
  activate next to any powered emitting block — powered solids, pressed
  buttons/plates, thrown levers — but their stored level is capped at 1 ("activated,
  not emitting"), so two adjacent mechanisms can't latch each other.
  Only `is_solid` blocks hold power at all; air/water/glass and powered
  mechanisms themselves store 0 for transmission purposes.

Which blocks participate is data-driven by `Block` fields
(`include/common/block_definitions.hpp`): `is_redstone_dust`,
`transmits_redstone_power` (dust), `connects_to_redstone_dust` (blocks
dust visually connects to), `initial_redstone_power`,
`affected_by_redstone_power` (solids that can hold weak power),
`is_solid` (can hold hard power — derived from a colliding, opaque,
full cube minus pistons/heads/observers, or forced on by a
`"is_solid": true` JSON key; slime opts in and conducts while staying
translucent. Pistons are opaque but non-solid so they never transmit),
`is_torch`, `is_button`, `is_pressure_plate`,
`is_lever`,
`is_redstone_mechanism`, `is_piston`, `is_sticky_piston`,
`is_piston_head`, `piston_immovable`, `piston_sticky_group`,
`piston_push_only`, `is_tnt`,
`is_inverse_tnt`.

## Dust

Dust is the only block whose *display* differs from its id:
`display_id` is one of the `REDSTONE_WIRE_*` shapes (DOT, LINE_1/2,
L_Q1-4, T_B/R/F/L, CROSS) recomputed in `recompute_cell_redstone_state`
from `connects_to_redstone_dust` neighbours plus the gated diagonals — dust
climbs onto a solid side block while the corner cell above it is open,
and drops through a non-solid side cell. `queue_neighbor_block_updates`
wakes those same diagonal dust cells (an up-diagonal only while the
corner above is open, a down-diagonal only while the side is non-solid),
because a corner filling up both re-shapes the dust and cuts its power
edge.

Power: `compute_dust_power` BFS-walks the *connection graph*
(`dust_feeders`: shaped horizontal edges plus the same gated diagonals)
and takes `max(adjacent_source_power - hops)` — sources via
`dust_adjacent_source_power` skip dust, weakly-powered blocks, and
torches attached to the cell itself. Other dust's stored power is
deliberately ignored: during propagation it's stale, and reading it let
loops keep each other lit (or flicker) instead of settling. Right-click
with dust in hand toggles a connected dust between CROSS and DOT
(`player.cpp`); a DOT feeds only the block below.

## Mechanisms

**Torches** (`is_torch`, `REDSTONE_TORCH`) emit hard power 15, strongly
power the block above, weakly power their other sides, and never power
their attachment (rotation 0=below, 4..7=attached to a horizontal face).
Their own power level is `0` when the attachment block is powered at all
(weak or hard) — that's the inverter. Torches are the one wire-layer
cell the settle never writes: their state change waits
`REDSTONE_TORCH_DELAY_GT` (2 gt) through `perform_checks`' queued write,
because an inverter needs a real delay or feedback loops would oscillate
inside a single drain. The wire leading up to the attachment still
settles instantly — only the torch's own transition is delayed.

**Buttons** (`is_button`) press on right-click (`repgame_press_button`
in `player.cpp`): the pressed state update with `REDSTONE_SOURCE_POWER`
is instant (physics clock), while the release waits on the redstone
clock — `STONE_BUTTON_PRESS_GT` = 20 gt for stone,
`WOOD_BUTTON_PRESS_GT` = 30 gt for wood. The release is re-queued every
press so a saved-pressed button still pops out. Mounting: rotations 0-3
are wall yaws riding `needs_place_on_any_solid.front`; like levers,
`BUTTON_ROT_FLOOR`/`BUTTON_ROT_FLOOR_X` (4/6) mount on the block below
and `BUTTON_ROT_CEILING`/`BUTTON_ROT_CEILING_X` (5/7) on the block above
(`button_vertical_support_dir`), with the plate's long axis along z/x.
The vertical models are world-baked (`button_vertical_shape`) because the
mesh shader only yaws rotations 0-3.
**Pressure plates** (`is_pressure_plate`) press while stood on:
`RepGame::process_pressure_plates` detects a foot AABB overlap per tick
and starts a self-rescheduling `PressurePlateEvent` chain
(`PRESSURE_PLATE_RECHECK_GT` = 20 gt between checks, about a second of
MC release time), deduped by `RepGameState::watched_pressure_plates` so
exactly one chain exists per plate. Both strongly power their
attachment block.

**Levers** (`is_lever`) toggle on right-click
(`repgame_toggle_lever` in `player.cpp`): the write flips
`current_redstone_power` between 0 and `REDSTONE_SOURCE_POWER` on the
physics clock and, unlike a button, never schedules a release — the
lever latches until toggled again. `perform_checks` treats it as an
owning source like buttons/plates (neighbor recomputes leave its stored
level alone), `activator_attached_to` strongly powers its mount block,
and `repeater_input_powered` reads a powered lever on the repeater's
back cell. Mounting: rotations 0-3 are wall yaws riding the same
`needs_place_on_any_solid.front` machinery as buttons;
`LEVER_ROT_FLOOR`/`LEVER_ROT_FLOOR_X` (4/6) mount on the block below and
`LEVER_ROT_CEILING`/`LEVER_ROT_CEILING_X` (5/7) on the block above
(`lever_vertical_support_dir`), so support loss pops the lever through
the usual neighbor-update kill path.

**Pistons** (`is_piston`/`is_sticky_piston`) read activation power through
`piston_activation_power` — MC's `getNeighborSignal`: the face neighbours
*except the cell the piston points into* (a powered block in front never
activates it), the cell below, **and quasi-connectivity** — the neighbours
of the cell above count too, so power two cells above the base activates it.
QC power lands latched, Java's BUD for free: a change at `pos+2up`
recomputes `pos+up` (unchanged — the QC cell never stores power) and the
settle's change-driven reachability never touches the piston, so it only
discharges when a real face-neighbour update recomputes the piston's own
cell. `piston_update` also runs on every neighbour wake in `perform_checks`
(MC's `neighborChanged → checkIfExtend`), which is what discharges a latched
BUD and re-fires a powered piston whose push was refused once the way
clears; the edge and wake paths are both idempotent.

Moves happen on a power edge:
`repgame_redstone_edge_triggers` runs `piston_update` inline in the same
drain the power write lands (a delay-0 schedule would leave
the base showing its unpowered model for a drain before the retraction's
`MOVING_PISTON` swap). A call already consistent with the stored power
returns before touching anything, so a spurious wake can't land an
in-flight slide early; a genuine power flip first lands every in-flight
move of that base (`piston_finish_moves` — MC's finish-on-reverse), then
starts the new slide. Powered extends: `piston_resolve` (a port of MC's
`PistonStructureResolver`) gathers the whole stuck-together structure —
slime/honey blocks (`piston_sticky_group` 1/2) stick to any movable block
they touch and to same-group sticky blocks, but never to each other — up to
`PISTON_PUSH_LIMIT` (12) moved+destroyed cells. Lines end at a free cell
(air or `can_be_placed_in`) or a destroyable non-solid (broken into debris);
unloaded cells and `piston_immovable`/extended-piston/head/`MOVING_PISTON`
cells in a pushed line refuse the whole move (movability keys on
`piston_extended`, not power — a powered-but-blocked piston is still
pushable and pullable, like MC's `EXTENDED` blockstate check), while a
sticky neighbour that
can't move (bedrock stuck to slime) is simply ignored. Like MC's
`addBlockLine`, each line first walks backwards only through sticky blocks —
a non-sticky block joining via a slime's side never drags what is stuck to
its own back face (a slime diagonal to the pushed one stays put). Branching sideways
lines colliding with the already-collected push list trigger MC's
`reorderListAtCollision` rotation so write order stays correct. The resolved
`PistonStructure` is written by `piston_apply_structure`: sources nothing
moves into are AIR-vacated, every destination gets a `MOVING_PISTON` plus a
mover and side-table entry, and destroy cells break into debris.

Physical extension is tracked separately from activation power in
`BlockState::piston_extended` (MC's `extended` blockstate): the flag is set
only when the push scan succeeds and the slide actually starts, and cleared
on retraction. A powered piston whose push is refused — push limit,
immovable block, unloaded cell — keeps `current_redstone_power` 1 but
`piston_extended` 0, so it renders and collides as the retracted body with
no head (before this split the extended look keyed off power alone, so a
blocked piston still drew the recessed body and arm stub). Rendering,
collision, raycast and selection all read `piston_extended` — CPU-side via
`block_state_mesh_powered`, which returns extension for piston bases and
activation power for everything else, matching the hot cell's
`BLOCK_CELL_POWERED` bit the GPU mesh passes see (for piston ids the bit
carries extension; pistons emit no light and their exact power is only ever
the 0/1 activation in extras). Power-only writes
(`PlayerBlockPlacedEvent`'s `state_update` path) carry a state snapshot
from schedule time, so they merge the live cell's `piston_extended` rather
than clobbering an extension that started after the write was queued.

Each destination cell gets a `MOVING_PISTON` (id 243) placeholder — an
invisible, `piston_immovable` block whose `display_id`/`rotation` encode the
carried block as a fallback — while the full carried `BlockState` (so a
pushed repeater keeps its delay) sits in `RepGameState::piston_moves` beside
a `BODY_PISTON` kinematic body that slides source→destination over
`PISTON_MOVE_GT` (2 gt) on the redstone clock. The start writes relay too
(`piston_set_block`: world write + `multiplayer.set_block` with
`NET_BU_FLAG_NO_DEBRIS` + neighbour wake) so remote clients see the
`MOVING_PISTON` cells while the announced `BODY_PISTON` mirrors animate the
same slide; `PistonLandEvent` per touched cell lands the carried state and
relays the final cells, which is also what consumes the mirror movers.
A land event on an
unloaded cell just drops its table entry. Stale `MOVING_PISTON` cells (lost
queue on unload, or a write that raced the slide) are rescued by the random
tick in `world.cpp` through the fallback encoding — remote cells whose
`MOVING_PISTON` has no local side-table entry are skipped while a mirror
mover is still sliding into them (`bodies.piston_move_pending`), since the
sim's landing write is authoritative. The load/ownership-grant scan
(`redstone_revive_gates`, docs/multiplayer.md) lands the same orphans
immediately at chunk finalize / on the OWNER grant instead of waiting on
the random tick, and `PistonLandEvent::sim_allowed` also runs when the
move's base cell is owned — the move was authorised once at the base as a
`SimWrite::Structure` and must not split at a chunk border. All in-flight
moves land in `cleanup` so `MOVING_PISTON` never persists.

Interaction is the one place the placeholder is reinterpreted:
`block_state_piston_interaction` maps a `MOVING_PISTON` carrying a piston
base or head back to that logical part for ray picking, selection outline,
mining hardness/progress and middle-click pick (other carried blocks stay
unselectable). `piston_break_target` sends settled and in-flight heads to
their base, using the `piston_moves` association when one exists and the
geometric base lookup otherwise. A non-state-update AIR write in
`PlayerBlockPlacedEvent` first runs `piston_finish_moves` for the target's
associated base, so breaking a piston mid-slide lands the move and then
removes the base; without that ordering a retracting base's landing write
would resurrect the piston after the break.

Unpowered retracts: the head slides back into the base and is discarded at
arrival — unless the extension was still in flight (or landed earlier in
the same redstone tick, since the retract edge only fires after the batched
land events ran — in the drain-end settle, or a later drain of the same gt
via the queued `PistonEvent`; `RepGameState::piston_landed` tombstones each
landing's dst→base for exactly that check and is cleared when
`redstone_tick_now` advances past `piston_landed_gt`). Power removed
mid-extension is MC's block-drop: the pushed cells keep sliding and land on
their scheduled `PistonLandEvent`s while only the arm retracts — the
short-pulse "block spit" every slimestone engine depends on. Otherwise
sticky pistons resolve the structure in front of the head (the
retracting head cell reads as air) and pull the whole stuck group one cell
back as `MOVING_PISTON` moves — a pull that fails resolution (push limit,
immovable, or a `piston_push_only` block like glazed terracotta, which is
pushable but never sticks and is never pulled) retracts just the head,
matching MC. The pull cells relay AIR. The base
cell itself becomes a `MOVING_PISTON` move for the slide (its destination is
its own cell, carried = the real power-0 base, drawn by a stationary mover
holding the *extended* state) so the model doesn't snap to the unpowered
form until the retraction lands. Because the `MOVING_PISTON` cell ignores
redstone while it slides, `piston_land_cell` recomputes a landed piston's
power with `mechanism_direct_power` and queues a delay-0 `PistonEvent` when
it lands powered — covering re-powering mid-retraction and the fallback
landing path; the recomputed state is what the multiplayer relay sends.
Attachments survive the swap because `MOVING_PISTON` still
`collides_with_player`, so every support check keeps passing. The arm
itself is an `is_piston_head` block
(`PISTON_ARM_COLLISION`/`STICKY_PISTON_ARM_COLLISION`) kept alive by
`block_can_survive_at`'s base check. Pistons and repeaters are not
floors: `block_supports_present` refuses them as support for redstone
dust and repeaters, so neither can be placed or rest on one — except a
downward-facing piston base, whose flat back face points up and carries
dust fine. Every touched cell queues a
physics-clock neighbour update, so redstone and support re-evaluate around
the whole moved chain. While the slide is in flight the mover's shaped
boxes are the collision — a `MOVING_PISTON` cell represented by a live
mover contributes no static full cube — and direct contact pushes the
local player plus owned mobs/items/bodies out of the slide's way (no
support-carrying or pulling); the body physics, pushing and rendering are
in `docs/entities.md`.

**Doors** are `is_redstone_mechanism` blocks whose power edge queues
`DoorEvent(SYNC_POWER)` `DOOR_DELAY_GT` (1 gt) out: combined lower|upper
power rising opens, falling closes, and a hand toggle in between
persists (MC edge semantics). `DoorEvent(TOGGLE)` is the right-click
path, immediate on the physics clock. Placement,
pairing and hinge rules: `docs/blocks.md`.

**TNT** (`is_tnt`) ignites on a *rising* edge in the same event that
applies the power change: `tnt_ignite` removes the block, spawns a
primed body with a small hop, and queues `TntExplodeEvent` at
`tick + TNT_FUSE_TICKS`. `is_inverse_tnt` blasts restore terrain instead
of destroying it — TNT caught in the restore sphere still chain-ignites.
The body physics, blast and multiplayer rules are in
`docs/entities.md`.

**Falling blocks** (`falls_with_gravity`): `perform_checks` queues
`FallingBlockEvent` 2 ticks out when a gravity block sits over a loaded
non-colliding cell — the delay lets a quick support restore win. Sim and
sync: `docs/entities.md`.

**Powered rails** (`POWERED_RAIL`) are mechanisms that also power down the
track: with no direct activation (the `block_neighbor_power` scan every
mechanism runs), `perform_checks` sets power 1 when
`powered_rail_chain_powered` (`src/common/rail.cpp`) finds a directly
activated powered rail within 8 connected hops — a BFS that follows shape
endpoints, slope rises included, and reads only direct activation
(`mechanism_direct_power`), never stored rail power, so a powered loop
can't hold itself on. Powered rails swap their top tile to
`rail_golden_powered` in `block_adjust_coord_based_on_state` (same trick
as the lit lamp). Shape/track rules are in `docs/blocks.md`.

A powered **redstone lamp** stays `REDSTONE_LAMP` — the "on" state is the
cell's powered bit: the texture swaps in
`block_adjust_coord_based_on_state`, and the light engine reads the
`lit_variant` def's `emits_light` (`light_emit_level`) while the bit is
set, so LIT_REDSTONE_LAMP is a data-only variant that is never placed.

**Repeaters** (`is_repeater`, `REPEATER`) are diodes: they read power
only from the block *behind* them, wait a configured delay, then emit
hard power 15 out the front — refreshing the signal and strongly
powering the cell in front. Facing is `rotation & 3` (0=-z, 1=+x,
2=+z, 3=-x) with output toward facing; `repeater_output_dir`/
`repeater_points_into` in `src/common/repeater.cpp` hold the mapping.
The delay (1–4) lives in `display_id`, swapped between
`REPEATER` and the hidden render-only `REPEATER_DELAY_2/3/4` ids — the
id never changes, only the display. Each delay step is
`REDSTONE_REPEATER_STEP_GT` (2) game ticks, so delay-4 waits
`repeater_delay_gt` = 8 gt. Right-click cycles 1→2→3→4→1
(`player.cpp`, skipped while sneaking).

Repeater state changes don't run through `perform_checks` — they need a
real delay, so `BlockNextToChangeEvent::performAction` schedules a
`RepeaterEvent` for any repeater at either of its two positions
(deduped by `RepGameState::pending_repeater_ticks`, one pending event
per cell). When it fires it re-reads the input side: input still powered
(or the output already on) writes the matching power level; a powered
output with input now low writes 0. The one MC diode quirk: an
*unpowered* repeater turns on even if the input already went away, then
re-arms itself for another delay — so a 1-tick input pulse still
produces a full delayed output pulse. `perform_checks` leaves a
repeater's stored power untouched; only `RepeaterEvent` changes it.

Power reads honour the diode direction: `dust_adjacent_source_power` and
`block_neighbor_power` treat a repeater as a source *only* when
`repeater_points_into` the cell being read — a repeater powering its
output block hard-powers it at 15, while blocks beside or behind it see
nothing. Dust connects visually to a repeater only along its axis (in
front or behind), so side dust stays a cross and gets no power.

**Observers** (`is_observer`, `OBSERVER`) are change detectors: the
block watches the cell its face looks at, and when that cell's contents
change it emits a 2 gt pulse of hard power 15 out the opposite (back)
side. Facing reuses the piston rotation encoding (0–3 yaw,
`PISTON_ROTATE_UP`/`DOWN` for the vertical pair); `observer_output_dir`
is `piston_facing_dir(rotation)` and the watched cell is
`pos - output_dir` (`observer_front_pos` in `src/common/observer.cpp`).
Observers are opaque but *not* `is_solid` — they hold no weak power and
only ever emit their own pulse level.

The trigger lives in `observer_notify_change`: every write that goes
through `queue_neighbor_block_updates` — the funnel for place/break,
state updates and the settle's cascade writes — wakes any face-adjacent
observer whose watched cell is the changed one. The few natural writes
that skip that queue call it directly (`World::crop_random_tick`,
the grass death/spread writes in `world_ticks.cpp`,
`WorldTreeTarget::set_block` in `tree_grow.cpp`). Arm is
`observer_schedule_pulse`, deduped by
`RepGameState::pending_observer_ticks`: an already-powered observer or
one with a tick pending ignores further changes — MC's "one pulse, not
stacked" semantics. `ObserverEvent` fires `OBSERVER_DELAY_GT` (2) after
the change: an unpowered observer writes 15 and re-arms for another 2 gt
(which then writes 0), so a change at T powers the output for
[T+2, T+4). Two observers facing each other are the classic 4 gt clock.

Like the repeater, the observer's power reads are one-way:
`diode_points_into` treats it as a source only for its back cell — dust
or a lamp beside the observer or in front of its face sees nothing, a
torch mounted on the back face turns off during the pulse while a side
torch stays lit, and dust connects visually only to the back (the line
shape, side dust stays a cross). `perform_checks` leaves an observer's
stored power untouched; only `ObserverEvent` flips it.

A powered observer pushed by a piston lands unpowered unless it has a
tick pending (`piston_land_cell`) — mid-pulse observers keep their owed
off-tick through the move. An observer that lands unpowered arms a pulse
(`observer_schedule_pulse`, MC Java's landing shape update reaching its
own facing), so it fires once 2 gt after landing — what flying machines
rely on. The arm runs before the powered reset, so a moved powered
observer just turns off without a fresh pulse (Java; Bedrock differs).

**Hoppers** (`is_hopper`, `HOPPER`) are powered mechanisms too: any
`current_redstone_power > 0` on the hopper cell locks it — no push,
pull, or item suction until the power drops. The transfer sim lives in
`src/common/hopper_sim.cpp`: `repgame_tick_containers` runs hoppers
once per new redstone tick (`redstone_tick_now` edge, tracked in
`RepGameState::hopper_last_gt`) under `container_authority` — always
true in singleplayer, and true in multiplayer while the client holds
the chunk's container lease (the server never ticks containers —
`docs/multiplayer.md` "Containers"). A push/pull aimed at a foreign
container goes through a `CONTAINER_OP` INSERT/EXTRACT routed to that
container's holder; item suction claims net-synced drops via
`PICKUP_REQUEST` (`NetContainers::hopper_pickups`). Each active hopper
tick decrements `HopperContents::cooldown_gt`, then — at 0 — pushes one
item along the spout (`piston_facing_dir(rotation)`; inserts through
the target's top face when facing down, a side face otherwise), pulls
one item from the container above, and sucks resting item entities
through the bowl when the cell above isn't a container or a full
collision block. A successful transfer charges an 8 gt cooldown
(`HOPPER_COOLDOWN_GT`), and a hopper that went empty→non-empty (an
inbound push) charges the same cooldown — so chained hoppers advance
one item per hop per 8 gt. Face rules for the insert/extract live in
`src/common/container_ops.cpp`: chests and hoppers merge into the first
empty-or-mergeable slot, a furnace fed from above takes input, from a
side takes fuel items only, from below rejects everything, and only
the furnace output extracts. A double chest reads as one combined
inventory (left half first) via `World::get_chest_pair`.

## Unload/load persistence

Power levels live on the cells, so a reloaded chunk restores the wire
layer exactly — but an active circuit is more than its cells: the
oscillation of a torch/repeater clock is carried by the *event queue*,
and a frozen circuit never changes, so nothing ever re-computes it.
Two mechanisms in `src/common/block_update_events/redstone_persist.cpp`
cover this:

**Load-time gate revival** (`redstone_revive_chunk` /
`redstone_revive_gates`). When a chunk finalizes, the render pass
pushes its position onto `World::redstone_revival_pending` and the next
drain scans its edited cells (iterating the edit bitset, not the cell
space) for gates only — torches and repeaters, the cells whose
transitions live on the event queue. The wire layer is *not* reseeded:
it is a fixed point by construction — the settle converges it in the
drain the write lands and power levels persist on the cells — so
replaying it would only churn.

The scan does not evaluate inline: each gate becomes a candidate in
`RepGameState::redstone_revival_candidates` carrying the cell state it
was first seen with, and `redstone_revival_tick` (inside
`redstone_persist_tick`, once per drain) decides per candidate:

- Cell gone, no longer a gate, or changed since `seen` → dropped (a
  changed cell means someone is actively simulating it).
- A face neighbour still unloaded → kept, never evaluated (recomputing
  at the load frontier would read an unloaded neighbour as no power
  and schedule a spurious transition); the confirmation window
  restarts once inputs exist, and the candidate is dropped after 60 s
  of redstone ticks waiting on the frontier.
- Multiplayer: only the chunk's OWNER may evaluate (the
  owner-simulates model — two clients re-starting one clock would
  double its events), and only after the candidate survives
  `REDSTONE_REVIVAL_CONFIRM_GT` (20 gt — longer than every gate delay)
  unchanged: a clock another client is actively simulating changes
  state within the window via relayed BLOCK_UPDATEs, so only a truly
  frozen gate reaches evaluation. The OWNER grant itself rescans the
  chunk's gates (`NetEntities::apply_chunk_role`), which is what
  restarts a circuit whose previous owner disconnected mid-oscillation
  — the first grant on chunk finalize already covered the rejoin case.
- Singleplayer evaluates immediately (window 0, ownership always).

Evaluation mirrors `perform_checks`: a torch whose stored power
differs from `recompute_cell_redstone_state` gets the usual
`REDSTONE_TORCH_DELAY_GT` write; a repeater goes through
`repeater_schedule_update` (deduped, no-ops when consistent). Either
way the candidate is consumed. A converged world therefore schedules
zero events on load; a frozen oscillator schedules exactly one event
per inconsistent gate and resumes on its own.

**The timer sidecar** (`timers_<x>_<y>_<z>`, `TimerFileRecord`). What
revival cannot reconstruct is genuine *timing*: a repeater pulse
caught mid-delay lives only in the event, not the cells. A scan at the
top of every drain copies persistable redstone-queue events whose
target chunk has left (the target reads `LAST_BLOCK_ID`) into per-chunk
records — `(pos, type, remaining_gt)` plus the write payload for
delayed block writes — and removes them from the queue (exact
transfer: the record owns the event's future). Persisted types:
`RepeaterEvent`, `DoorEvent`, `PressurePlateEvent` and redstone-clock
`PlayerBlockPlacedEvent` writes (torch inversion, repeater on/off,
button releases). Not persisted: neighbour wakes and dust propagation
(pure reactive noise — the wire layer is already converged on the
cells), fluid/leaf-decay
(re-derived or random-tick rescued), TNT fuses/falling blocks (need
body persistence — future work). At shutdown the same scan captures
everything still in flight (`redstone_persist_all` in the cleanup
path, before the loader teardown). On load, `load_terrain` reads the
file into the chunk's staging and the revival pass re-schedules each
record at `now + remaining_gt`, re-arming the dedupe sets
(`pending_repeater_ticks`, `watched_pressure_plates`) exactly as the
original scheduling paths do. The file lifecycle is
write-on-capture/delete-on-restore, so it exists only while its events
are genuinely owed. In multiplayer the same capture
(`redstone_take_chunk_timers`) ships the records to the server as
`TIMER_HANDOFF` instead of the local sidecar — the server holds them
per chunk (memory + its own `timers_*` sidecar) and hands them to the
next owner via a forwarded handoff or the OWNER grant, so pending
timing survives ownership flips, the last logout and server restarts
(see docs/multiplayer.md "Pending-timer handoff"; `remaining_gt` stays
frozen in transit/storage). Known edge: a chunk
that re-enters the torus while its departure persist is still in
flight keeps its memory intact, so no reload happens and the file is
never read — its captured events fire one load late. Rare and
self-healing.

## Other event behaviours

`perform_checks` also drives non-redstone reactions: **leaf decay**
(each `BlockNextToChangeEvent` ends by queueing a jittered
`LeafDecayEvent` for either of its two positions holding natural leaves,
deduped through `RepGameState::pending_leaf_decay` — see
`docs/blocks.md`), **fluid updates** (either of the event's two
positions holding a `flows != 0` cell — but only on manhattan-1 wakes —
gets a `FluidUpdateEvent` via `fluid_schedule_update`, deduped through
`RepGameState::pending_fluid_updates`; the flow sim, levels and
reactions are in `docs/fluids.md`) and **support kills** (`block_can_survive_at` fails → an AIR
write: torches losing their attachment, doors/piston-heads losing their
partner, `needs_place_on_any_solid` faces). Support kills carry
`BreakDrops::Survival`: the queued `PlayerBlockPlacedEvent` AIR write
spawns the broken block's drops through `break_drops`
(`include/common/break_drops.hpp`, shared with the player break path and
leaf decay) — a fluid write destroying a `breaks_in_liquid` block rolls
drops the same way (`docs/fluids.md`). Two-cell blocks (doors, tall plants) drop only while their
partner cell still holds the partner — whichever half goes second sees
an empty partner, so a pair yields exactly one item. `BreakDrops` modes:
`None` (default), `Survival`, `Always`. Right-click interactions
(buttons, levers, chest open, crafting table, gate/door toggles, dust
dot toggle) all live in the right-click chain in
`src/common/game/player.cpp`; sneak+right-click skips them and places
instead.

## Multiplayer note

Multiplayer redstone follows the chunk-OWNER-simulates rule
(`docs/multiplayer.md` "Simulation authority"): every queued gate
transition — torches, repeaters, pistons, doors, TNT ignition — runs
only on the client holding NET_ROLE_OWNER for the target cell's chunk,
gated at drain time by `sim_owns_cell` (include/common/sim_authority.hpp),
and the settle never writes a foreign cell (it still reads them as
inputs). A non-owner's edit still applies locally and relays; the
owner's received-write wake (`queue_neighbor_block_updates` on the
incoming `BLOCK_UPDATE`) seeds its settle, so a wire crossing a chunk
boundary propagates through the owner relay chain with no explicit
forwarding. Revival candidates honour the same split: only the chunk
OWNER may evaluate one, and only after the
`REDSTONE_REVIVAL_CONFIRM_GT` window proves no other client is still
advancing that gate — so a clock frozen by its causer's disconnect
restarts on the newly elected owner instead of restarting on every
viewer at once. Pending in-flight timing moves with the role instead:
on ownership loss, unload or clean quit the chunk's persistable events
are captured into `TIMER_HANDOFF` records that the server re-routes or
persists (docs/multiplayer.md) — the confirm-window revival is the
crash fallback for owners lost without a handoff.

The authority choices are forced by the type system: `sim_allowed`,
`on_sim_dropped` and `capture_timer` are pure virtual on
`BlockUpdateEvent`, and every world write goes through
`sim_write_block` with an explicit `SimWrite` — see the "Adding block
behaviour" checklist in `docs/multiplayer.md`.

## Tests

`test_redstone` (`src/common/tests/test_redstone.cpp`, `make tests
TESTS=redstone`) builds a torch/dust/piston/lamp scenario and asserts
the MC semantics listed at the top of that file — read its header
comment for the canonical example. `test_repeaters` (same file,
`TESTS=repeater`) covers facing, delay cycling, pulse extension and
hard power. `test_observer` (same file, `TESTS=observer`) covers the
encoding, pulse timing, directional output and dust shape, torches on
the faces, foreign/mid-pulse changes, settle-driven and natural-write
triggers, the two-observer clock, vertical facing, render state and the
powered-observer piston landing. `test_redstone_clock` (same file) covers the clock itself:
the `redstone_tick_now` mapping, delay-0 and delay-n firing semantics,
dust speed, and the torch/piston/button/plate game-tick delays.
`test_doors` (same file), `test_lever` (same file, `TESTS=lever` —
mount power, latch, repeater input, support-loss pop) and
`test_falling_blocks`/`test_tnt` (`test_blocks.cpp`) exercise the same
queues. `test_redstone_persist.cpp` covers unload/load persistence:
`redstone_revival` (torch clock resumes after a simulated freeze +
revival), `redstone_revival_stable` (a converged circuit is undisturbed
and revival schedules nothing), `redstone_revival_frontier` (gates with
an unloaded face neighbour are never re-evaluated — zero events, zero
cell changes), `timer_sidecar` (a repeater pulse round-trips capture → record →
restore through a real `MapStorage`) and `observer_timer_sidecar`
(an observer pulse round-trips the same path and the revival scan
turns off a stranded powered observer). Tests drive the clocks with `test_run_game_ticks` /
`test_run_redstone_ticks` (`src/common/tests/test_util.hpp`).
