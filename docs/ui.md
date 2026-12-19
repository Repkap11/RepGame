# UI: HUD, inventories, chests & overlays

Everything in the screen-space UI pass hangs off `RepGameState::ui`
(`UiState`, `include/common/game/ui_state.hpp`) — panels, overlays and
the dragged stack. The *player inventories themselves* are game data
outside it (`state.hotbar`, `state.survival_inventory`); the classes
under `ui` only render and route clicks to them.

```
UiState
├── layout     UiLayout      one Clay pass -> all UiRects (ui_layout.*)
├── overlay    UIOverlay     crosshair, held block, dragged-item draw
├── imgui      ImGuiOverlay  debug window ('g' toggles .shown)
├── font       FontRenderer  bitmap text (13px glyphs, pixelScale steps)
├── creative   CreativeInventory  creative palette pages + renderer, plus
│              the 'f'-opened item-name search box (docs/player.md keys)
├── pause      PauseMenu     Esc menu: buttons + stepper rows
├── touch      TouchControls on-screen touch controls (input.touch_ui)
├── held_slot / holding_slot  stack currently dragged by the mouse
├── chest      ChestUi       open chest panel (at most one; a double
│              chest is `paired`: two positions, two renderers)
├── furnace    FurnaceUi     open furnace panel: input/fuel/output 1x1s
├── hopper     HopperUi      open hopper panel: one 5x1 row
├── sign_edit  SignEditUi    modal sign editor: 4 text lines + cursor
├── chat       ChatUi        chat box: one-line editor + scrollback
└── crafting   CraftingUi    2x2/3x3 grid + output + drag-split state
```

## Panels: `InventoryRenderer`

One reusable panel class (`include/common/inventory_renderer.hpp`)
draws every grid: hotbar strip, survival grid, creative palette, chest,
crafting grids. `compute_layout` sizes a `width×height` cell matrix under
`InventoryRenderOptions` — percentage bounds, `fixed_cell_stride`
overrides — and `set_items_pos` + `rebuild` place and repaint it once the
shared layout pass decides where the slab goes. Cells draw as instanced
`UIOverlayInstance`s through `RenderChain` — each slab and cell is a
three-quad pixel bevel (`InventoryRenderer::beveled_quad`: slabs raised,
slot wells recessed, the selected slot a white frame drawn above the icons
just outside its cell — it pokes over the slab's top/bottom edges; the
layout pass reserves that overhang above the hotbar, the slab sits flush on
the screen bottom, and icons are padded in by the overhang so a neighbour's
frame never covers them);
block icons are projected
isometrically in the ui_overlay shader using the same
`Block::scale/offset` shape data the chunk mesh uses. Hit testing is
`whichSlotClicked`/`containsItemsPoint` in centered y-up coords;
`changeSlotItem` repaints a single slot.

Screen-space placement is owned by `UiLayout` (`include/common/ui_layout.hpp`):
one Clay pass declares the whole UI tree — the bottom HUD strip (item
label reservation, vitals row, hotbar slab), the survival/creative
inventory slabs, the container screens floating off the survival slab's
top edge, the floating pause menu, and the `ai_status` MCP-agent badge
(one badge-row pitch — `1.6 * label_h` — tucked under the top-right edge, rows right-aligned;
drawn only while MCP is on and no menu is open, each logical line
word-wraps and stacks downward at that pitch, max 8 rows: the state
line in the state's tone colour on line 1, the agent's status/activity
in soft white on line 2; see docs/mcp.md) —
and emits named `UiRect`s in
centered y-up coords (`ui_layout.cpp` owns the conversion from Clay's
top-left y-down space). `RepGame::changeSize` runs it as:
`compute_layout` sizing for every renderer, the pass, then `apply_layout`
/`repgame_apply_ui_layout` adopting the rects into the renderers. Draw
code and click routing both read `state.ui.layout.rects()` — nothing
re-derives positions at draw time. The pass also self-checks:
`UiLayout::validate` flags screens whose rects escape the viewport
(`UiLayoutRects::overflow`, a `UI_OVERFLOW_*` bitmask — inspectable,
surfaces in `rep_tests` across aspect ratios) and warns once per
newly-overlapping sibling pair, so an overlap regression shows up at
resize time rather than as a visual bug.

Container screens — chest, the furnace trio, and the crafting grid +
output (both 2x2 and 3x3 variants declared, so `table_open` toggles just
re-apply) — get a window backdrop that unifies them with the player
inventory: the layout pass computes the shared `surv_backdrop` framing
the survival items slab plus a per-screen `*_backdrop` rect framing the
screen's floating panel group, each padded by the same 0.2-stride frame
on all four edges (the two frames overlap across the stack_gap bridge,
so the window reads as one shape that hugs narrow upper groups instead
of spanning the survival slab's width).
`UIOverlay::draw_panel_backdrop` paints each frame as a raised
three-quad bevel through the shared ui_overlay shader *before* the
panels and inventory slab composite inside them, and `off_inventory_panels` treats the union of
the two frames as inside-the-window rather than "outside every panel".
Outside the frames, clicks hit-test the visible items slab
(`containsItemsPoint`) — the layout panel rect is laid out far wider than
the slab, so the items rect is what "outside the window" means for
held-stack drops.

## Input routing

`RepGame::process_inventory_events` (`src/common/game/inventory.cpp`)
runs per tick while `input.inventory_open`. Click targets resolve in a
fixed order — crafting grid/output, chest panel, survival grid, hotbar,
creative palette — via each panel's `whichSlotClicked`. Pickup semantics
are shared with chests (`chest_pickup_or_swap`/`chest_right_click`):
left click picks up / merges / swaps, right click picks half or places
one. Slot storage order is reading order — renderer slot 0 is the
top-left cell, so `SurvivalInventory::addItem`, `chest_add` and
`crafting_grid_add` all fill their destinations in plain index order,
while hopper inserts (`container_ops.cpp`) use MC's single first-fit pass in the same slot order. `ui.held_slot` + `holding_slot` is the dragged stack;
`ui.crafting.drag` snapshots the grid so a button-drag re-splits from
scratch across each new target cell. Mouse presses remember where they
began (`input.mouse.buttons.*_pressed_in_ui`) so drags crossing the
UI/world boundary don't double-fire (`docs/player.md`).

In the standalone creative screen the palette is both an infinite source
and a delete sink (`repgame_creative_click_palette` /
`repgame_creative_click_hotbar`). With an empty cursor, clicking a palette
item sends it to the hotbar when it fits without overwriting a full bar;
otherwise it rides the cursor so it can be swapped into a hotbar slot.
Hotbar slots use the normal left-click pickup/merge/swap semantics there
(and still select the clicked slot). Clicking the palette with a cursor
stack discards that stack, as does shift-clicking a hotbar slot.

The creative palette has a search box (`CreativeInventory::search_text`):
`f` while the palette is open flips `input.search_focused` (armed as
`search_toggle` in `keysInput`, applied by `process_inventory_events`),
which swallows subsequent presses into `input.search_*` pending buffers
the same tick drains into `searchAppendChar`/`searchBackspace`. A
non-empty query filters `CREATIVE_BLOCKS` by `item_name`
(`creative_search_matches` — case-insensitive, `_` as a space) and pages
the match list; `Enter`/`Esc` or hiding the palette closes and clears it.

## Chests

A placed `CHEST` block is a 9×3 container
(`include/common/chest.hpp`; `block_is_chest` is the only identity
check — it's by block id so the GL-less server can call it, and it
counts the `DOUBLE_CHEST_*_LATCH` halves too). Contents live in the
owning `Chunk` (`World::get_chest_contents`/`set_chest_slot`, keyed by
in-chunk index, `chests_loaded` flag, persisted per chunk —
`docs/persistence.md`).

`RepGame::open_chest`/`close_chest` (inventory.cpp): opening sets
`ui.chest.{open,pos}`, raises `inventory_open`, plays the sound, and —
in multiplayer — sends `CONTAINER_OPEN` through
`state.multiplayer.containers`. The layout pass places the chest slab
where the crafting grid sits — survival-stride cells, bottom edge
floating just above the survival items slab — framed by the
`chest_backdrop` + `surv_backdrop` window frames. Inbound
`CONTAINER_*` frames only write World state (`NetContainers` never
touches `ui`); the open panel
repaints by pulling each tick — `repgame_chest_sync_icons` diffs
world-owned contents against `ui.chest.drawn[]` and repaints just the
slots that changed. Every local mutation funnels through
`chest_sync_slot`: write the chunk, repaint the slot, and — when the
chunk's container lease isn't ours — batch the click's writes into one
`CONTAINER_OP` CAS (a REJECTED/RETRY answer re-opens the position for
the authoritative snapshot and reverses the player side by
conservation); the holder's own writes just mark the container dirty
for its `CONTAINER_STATE` upload (`docs/multiplayer.md`).
Breaking a chest spills its contents as item entities at the block
(`repgame_loot_container` locally, or `pending_container_loot` + a
server snapshot in MP — `docs/multiplayer.md`) — same scatter as block
drops, for anyone to pick up. TNT loots the same way:
`TntExplodeEvent` drops every container cell it destroys (and the
inverse-blast terrain restore), so exploded chests spill like mined
ones.

### Double chests

Two same-yaw chests placed side by side on the axis perpendicular to
their front merge automatically (MC-style): the placement event
rewrites both cells to `DOUBLE_CHEST_LEFT_LATCH` /
`DOUBLE_CHEST_RIGHT_LATCH` — the cell at `+chest_pair_left_dir` is the
pair's left — keeping each cell's own contents. Sneak placement stays
single, a third chest can't join a pair, and only an *unpaired*
same-yaw neighbour merges (`World::get_chest_pair` /
`chest_is_unpaired` resolve the geometry from block id + rotation).
A latch whose partner disappears or mismatches reverts to `CHEST` on
the next neighbour wake (`perform_checks` in
BlockNextToChangeEvent.cpp), which covers mining, explosions, and
support loss alike; latch halves drop/pick the plain `CHEST` item
(`block_item_id`).

A pair is still two per-position 27-slot containers — the 54-slot
panel is purely a UI composition. `open_chest` normalizes
`ui.chest.pos` to the pair's LEFT half (its slots fill the panel's top
three rows), sets `pos2`/`paired`, and opens a second
`CONTAINER_OPEN` subscription for the right half; `close_chest` drops
both. `ui.chest.inventory_renderer2` draws the right half on the lower
slab (`chest_items`), the left half's renderer moves up to the new
`chest_items2` slab stacked on top — overlapping the lower slab by one
cell border (`in.chest_cell_offset`) so the seam between halves matches
the row dividers — and `chest_backdrop2` frames both chest slabs
(`surv_backdrop` frames the survival slab as usual). `ui.chest.drawn[]` is a combined 54-slot snapshot:
indices 0–26 map to `pos`, 27–53 to `pos2` — `chest_slot_parts`
translates a combined index to its owning position + local slot so
every click path (swap, half-pickup, shift-move, middle-move) writes
and syncs the correct half, and `close_out_of_reach_containers` shuts
the panel if the pair breaks up or either half leaves reach.

The two-slab stack is the tallest container screen — on short windows
it can overflow the top edge. `repgame_layout_containers` solves for
that at resize: when two slabs plus the gap and backdrop pad can't fit
in `screen_h - surv_slab_h - strip_h - pin_gap` (the pin math is shared
via `ui_layout_surv_pin`), both chest renderers get a shrunken
`fixed_cell_stride` so the pair stays on screen — chest cells draw a
fraction below the survival stride at those sizes.

## Furnaces

A placed `FURNACE`/`LIT_FURNACE` block is a 3-slot container
(`include/common/furnace.hpp`): input, fuel, output plus `cook_progress`
and `burn_ticks` (in UPS_RATE ticks). `block_is_furnace` is the identity
check — by block id so the GL-less server can call it; the two ids share
one contents entry and the lit variant only changes the rendered block.
Contents live in the owning `Chunk` (`World::get_furnace_contents`/
`get_or_create_furnace_contents`/`set_furnace_slot`/`set_furnace_contents`,
keyed by in-chunk index, `furnaces_loaded` flag, persisted per chunk —
`docs/persistence.md`).

`RepGame::open_furnace`/`close_furnace` mirror the chest flow: opening
sets `ui.furnace.{open,pos}`, raises `inventory_open`, and sends
`CONTAINER_OPEN`; inbound `CONTAINER_CONTENTS` snapshots land in World
and `repgame_furnace_sync_icons` pulls diffs into the three panels each
tick (slots via `ui.furnace.drawn[]`, aux into `cook_progress`/
`burn_ticks`). Every local mutation funnels through `furnace_sync_slot`
(world write + repaint + the same visitor-CAS flow as chests).
Furnace panels are
three 1x1 `InventoryRenderer`s placed by the layout pass — input and
output on the top row, fuel centered below, all floating above the
survival inventory. The draw pass adds the window backdrop frames
(`surv_backdrop` + `furnace_backdrop`), plus
a cook-progress percent and remaining burn seconds in the `furnace_mid`
gap between the input/output panels. `World::tick_furnaces`
advances every loaded furnace each tick in singleplayer (fuel burn →
cook progress → output, lit-block swap via `set_loaded_block`); in
multiplayer the container-lease holder ticks it under
`container_authority` instead (`docs/multiplayer.md`).
Smelt/fuel tables are data-driven — `docs/items-crafting.md` "Smelting".
Breaking a furnace spills all three slots as item entities
(`repgame_loot_container`, or `pending_container_loot` + a server
snapshot in MP).

## Hoppers

A placed `HOPPER` block is a 5-slot container
(`include/common/hopper.hpp`, `HOPPER_SLOTS`; `block_is_hopper` is the
block-id identity check, like chests/furnaces). `HopperContents` also
carries the client-local `cooldown_gt`/`pending_in` transfer fields —
never serialized or synced. Contents live in the owning `Chunk`
(`World::get_hopper_contents`/`get_or_create_hopper_contents`/
`set_hopper_slot`/`set_hopper_contents`, keyed by in-chunk index,
`hoppers_loaded` flag, persisted per chunk — `docs/persistence.md`).

`RepGame::open_hopper`/`close_hopper` mirror the chest flow: opening
sets `ui.hopper.{open,pos}`, raises `inventory_open`, and sends
`CONTAINER_OPEN`; `repgame_hopper_sync_icons` pulls world-state diffs
into `ui.hopper.drawn[]` each tick, and every local mutation funnels
through `hopper_sync_slot` (world write + repaint + the visitor-CAS
flow in MP). The panel is a single 5x1
`InventoryRenderer` on the `hopper_items` slab — pinned above the
survival slab like the chest's, framed by `surv_backdrop` +
`hopper_backdrop`. The click set (pickup/swap, half-pickup,
shift-move, middle-move) reuses the single-renderer chest helpers in
`inventory_containers.cpp`. Right-click opens (sneak places instead);
the panel closes when the block breaks or leaves reach
(`close_out_of_reach_containers`). Breaking a hopper spills its slots
like a chest. The transfer simulation is in `docs/redstone.md`.

## Signs

Standing, wall and hanging signs carry four lines of front text (`SignText`,
`include/common/sign.hpp`, `SIGN_LINE_MAX` = 15 printable ASCII chars per
line) stored per position in `ChunkContainers.signs`. The editor
(`ui.sign_edit`, `src/common/game/sign_edit.cpp`) opens on
right-clicking one (sneak-click still places instead, like
containers) — `repgame_open_sign_editor` snapshots the stored text into
the edit buffer, closes every other screen, and raises
`input.text_input_active`, which releases the pointer and switches the
SDL event loops to `SDL_StartTextInput`/`SDL_EVENT_TEXT_INPUT` so real
text (capitals, shifted symbols) arrives through `input.text_*` counters
rather than the raw `key_down` path the search box uses.

`repgame_tick_sign_editor` drains those counters each tick through
`sign_edit_apply_input` (pure — test-driven): printable chars append to
the active line, Backspace deletes (or climbs a line when empty),
Up/Down and Enter navigate lines, Enter on the last line or Escape
commits. The tick also closes *without* committing when the chunk
unloads, the cell stops being a sign (after a few open-time grace
ticks), or the player walks out of reach — the same `+2` slack the
container screens use. Commit (`repgame_commit_sign_edit`) writes
`World::set_sign_text` and, in multiplayer, sends `SIGN_TEXT`; the
server's broadcast is the authoritative copy
(`docs/multiplayer.md`).

The panel is a Clay-declared screen (`sign_panel` + `sign_lines[4]` +
`sign_title`/`sign_hint`, scale `sign_k` fit-solved like the pause
menu). `repgame_draw_sign_editor` draws a full-screen backdrop quad plus
per-line field quads through the shared ui_overlay shader at menu layer
z (depth cleared first, `ORDER_Z_SIGN_*`), with the active line
brightened and a `_` cursor; text is the normal `FontRenderer` batch.
It draws late in `draw_ui_pass`, after the pause menu, and is skipped
under `capture` so screenshots stay world-only. Text in the world
itself is the `WorldTextRenderer` pass — `docs/rendering.md`. Android
and VR have no text-input path yet, so the editor is compiled out there.

## Chat

`ui.chat` (`ChatUi`, `src/common/game/chat_ui.cpp`) is the `t`/`Tab`-opened
chat box (`/` opens it pre-filled with a command slash) — a one-line
editor over the message scrollback. It borrows the sign editor's whole
text-capture path: the key handler only arms `input.chat_open_request`
on a down edge (and only when no other screen is up), the tick
(`repgame_tick_chat`) performs the open — `text_input_begin` clears the
buffers so the opening key never leaks into the line — and drains the
shared `input.text_*` counters through `chat_edit_apply_input` (pure —
test-driven). Enter submits via `chat_submit` (plain text to the wire,
`/` lines to the local command dispatcher), Escape closes, Up/Down
recalls `ChatUi::sent` history. Messages themselves live in
`state.chat` (`ChatLog`) — see `docs/chat.md`.

Like the sign panel, the chat panel is Clay-declared
(`chat_panel`/`chat_input`/`chat_lines` rects, `UI_OVERFLOW_CHAT`):
a left-anchored scrollback region over a one-line input bar, bottom edge
above the hotbar strip. On touch layouts (`input.touch_ui` in
`UiLayoutInput`) the column instead hangs from the top-left edge, right
of the Sneak/Chat buttons and short of the centered Menu button — the
soft keyboard covers the bottom half while typing; `touch_ui` toggles
(pause-menu button, `touchui` verb, WASM init) relayout like a resize. `repgame_draw_chat` draws backdrop quads through
the shared ui_overlay shader before the first HUD text flush in
`draw_ui_pass`, wraps each visible message to the panel width, and is
skipped under `capture`. While a menu/inventory/sign screen is up it
draws first in the HUD block and flushes its text immediately, so the
panels, pause menu and sign editor composite over it.

## Crafting

`ui.crafting` (`CraftingUi`): 2×2 grid inside the survival inventory,
3×3 while a crafting table is open (`table_open`/`table_pos`,
`repgame_crafting_*` helpers). Grid contents are temporary —
`repgame_crafting_return_grid` puts them back when the UI closes. Recipe
matching and the output slot are documented with the item/recipe data in
`docs/items-crafting.md`.

## Armor

The survival screen carries the equipment column: `ui.armor`
(`ArmorUi`), a 1×4 `InventoryRenderer` bound to `state.armor` —
renderer slot 0 is the top (helmet) cell, so panel index i maps to
`armor[i]` — the column reads head-to-feet. The layout pass places it left of the 2×2
grid, bottom-aligned to the grid's bottom row, and the paperdoll rect
(`armor_doll`) sits between the column and the grid; both live inside
the survival window's backdrop. The column+doll are floating children of
the crafting row (floaters don't join its fit-sizing), so the row's
centre anchor is offset by half their overhang to centre the whole
armor|doll|grid|out span; `armor_doll_w` caps at what keeps that span
onscreen on narrow viewports. Click rules
(`armor_slot_pickup_or_swap`/`armor_item_equip`/`armor_slot_to_player`
in `inventory_containers.cpp`): a click picks the equipped piece up or
swaps a held piece in when it belongs to that slot (held items for other
slots — and non-armor — don't move, matching MC); shift-click on an
armor cell unequips into the player inventory, and shift-click on an
armor piece in the survival grid or hotbar equips it into an empty
matching slot (occupied → the click does nothing). Empty cells draw the
`empty_armor_slot_*` atlas silhouettes via
`UIOverlay::draw_armor_placeholders`, and
`repgame_armor_sync_icons` repaints cells whose gear changed outside
the click handlers (right-click use, `dbgcmd::armor`, `player.dat`
load) from the `ArmorUi::drawn` snapshot each tick.

The paperdoll is `MobManager`'s preview path: a private `MOB_PLAYER`
(never in `mobs`) whose part instances live in the `render_chain_preview*`
chains, rebuilt per frame by `update_preview` (head follows the cursor,
sneak mirrors the player's stance, gear/held come from the live
inventory; the doll MVP's body yaw drags the head's 50° lead cap like
`tick_avatar_anim` does for world mobs) and drawn by `draw_preview`
under a doll MVP the UI pass builds from the rect — `compose_parts` shares the world pass's
cube/held/armor math (see `docs/mobs.md`). The doll region is drawn as a
recessed bevel well (`UIOverlay::draw_doll_backdrop`, same construction
as the inventory cells) and the doll is scaled/centred to stay inside
its bevels at every tracked pose.

## HUD & menus

- `UIOverlay` draws the crosshair, the in-hand block (shaded by
  `held_block_light` sampled at the camera), and the dragged item — all
  through the shared ui_overlay shader that `PauseMenu` also borrows via
  `get_shader`. The in-hand item sits in the lower-right (right hand)
  and is drawn by `ItemEntities::draw_held` from `draw_ui_pass`, posed
  in camera space after the depth clear: flat sprites use the same
  extruded 16x16 mesh as dropped items (real 1-pixel-thick edge
  faces); isometric block icons use the same cube mesh as dropped
  block items (`block_object_shader` + `BlockObjectInstance`), shaped
  by the block's scale/offset. The poses come from
  `ImGuiDebugVars::held_*`/`held_block_*`/`bow_*`, tunable live from the
  overlay's "Held Item" section while the cursor is free
  (inventory/menu open) when `REPGAME_IMGUI_TUNE=1` is set; edits are logged via `pr_debug` on slider
  release / the "Log pose" button so a settled pose can be baked back
  into the `ImGuiDebugVars` defaults. The bow adds `bow_spin` (in-plane
  icon rotation about the sprite center).
- `draw_ui_pass` (`game_render.cpp`) names the selected hotbar item
  (`item_name`) just above the hotbar — above the hearts row in
  survival — black-outlined via `FontRenderer::text_append_outlined`;
  empty slots show nothing, and the label hides while `menu_open` so
  it can't peek out past the pause panel's edge. All UI text is
  batched: callers queue glyphs with `text_append*` and `text_flush`
  rasterizes the queue — so flush order *is* layer order. The pass
  flushes the HUD/inventory text before `pause.draw` and the menu's
  text after, keeping menu text on top and HUD text underneath.
- `UIOverlay::draw_vitals` renders the survival health row above the
  hotbar — ten `TEX_HEART_CONTAINER` slots with `TEX_HEART` /
  `TEX_HEART_HALF` filled by `vitals.health` (half-hearts), plus a
  `TEX_BUBBLE` breath row while `air_ticks` is below max underwater —
  through the same ui_overlay shader atlas path as the crosshair.
  `UIOverlay::draw_armor_bar` draws the matching armor strip over the
  hearts — `TEX_ARMOR_EMPTY`/`_FULL`/`_HALF` icons per two points of
  `armor_total_points` — only while a piece is worn.
  The layout pass keeps the survival inventory slab's bottom edge above
  the HUD strip (label reservation + vitals + hotbar), and the
  chest/crafting/furnace screens follow since they float off the
  survival items top.
- `PauseMenu` content is static tables (`build_lines`/`Line::kinds`):
  rows of one or two side-by-side cells, compile-time-gated
  (`SUPPORTS_FRAME_BUFFER`/`SUPPORTS_IMGUI_OVERLAY`), organized into
  sub-pages (`PauseMenu::Page`; `input.menu_page` — int so input.hpp
  stays free of the pause_menu include). MAIN is Resume + the four
  page buttons + Exit; VIDEO has Graphics/Shadows, the Render
  Distance, Night Brightness and Cave Brightness steppers, and Camera;
  AUDIO has the
  Music and Sound Effects steppers (`input.music_volume_pct` /
  `sfx_volume_pct`, persisted in `player.dat` — docs/audio.md); GAME
  has Game Mode/Mobs, the Time of Day stepper, and Touch Controls;
  DEBUG has Flying/Block Debug View and Debug Overlay/Spawn Marks.
  Every sub-page ends in Back. The layout pass
  owns the geometry — `pause_panel` is a floating screen-centered Clay
  element (measured against real font metrics over EVERY page's
  worst-case labels so a page switch never resizes it, fit-solved by
  shrinking the integer text scale `pause_k` until it fits),
  `pause_title` the title band, `pause_rows[i]` the row bands
  `hitTest`/`split_row` slice into equal cells (`hitTest` returns
  `BUTTON_*`). `UiLayoutInput::pause_page` picks the row set;
  `PauseMenu::sync_page` (top of `hitTest`/`draw`) relayouts when
  `input.menu_page` drifts from the laid-out page — page buttons just
  set the field. Esc/`onMenuClicked` on a sub-page returns to MAIN
  before closing, and opening the menu or dying resets to MAIN. It draws
  in the
  inventory's pixel-bevel style and palette at the hotbar's bevel
  thickness: the panel is the items slab's raised bevel, buttons are the
  slot wells' grays with the bevel flipped to raised, brightening under
  the pointer and sinking into a recessed well while the click is held (dead mode tints the same bevels red). Six `[-][label][+]`
  stepper rows (the `stepper_row_table`) cover render distance, night/cave
  brightness (`brightness_step`), time of day
  (`input.time_skip_hours`, same path as PgUp/PgDn), and the two
  volumes; a "Mobs: Peaceful/Hostile" button flips
  `state.peaceful`; "Spawn Marks" toggles
  `input.spawn_overlay` (the torch-placement light overlay —
  docs/rendering.md). `input.menu_open` swallows gameplay input
  while it's up. Dead mode (`set_dead`, raised by
  `RepGame::player_damage` at 0 health) relayouts to a "You died!"
  screen with only Respawn (the RESUME button, relabelled) and Exit —
  `tick_vitals` re-pins `menu_open` each tick so it can't be dismissed
  without respawning (`docs/player.md`).
- `TouchControls` (`include/common/touch_controls.hpp`): the shared C++
  port of Android's `UIOverlayView` — a joystick plus
  Jump/Sneak/Break/Pick/Place/Inv/Menu buttons while playing (a
  `touch_chat` button under Sneak opens chat via
  `input.chat_open_request`), and Close/creative-page-arrow
  buttons while `inventory_open` (game mode toggles on the pause menu).
  Geometry comes from the layout pass (`UiLayoutRects::touch_*`: fixed
  screen positions — a `2r` joystick bottom-left, Break+Place
  bottom-right with Inv stacked directly above Place, Jump/Sneak/Menu
  on the top corners/edge, Chat under
  Sneak on the left, Pick top-aligned
  right of Menu; buttons are `r` wide × `0.75r` tall with
  `r = min(w/4, h/2)/2`, separated by a `0.04r` gap (edge-anchored
  sides stay flush to the screen), page arrows in the margins beside
  the creative panel; on narrow screens the bottom set may cover the
  hotbar, and `UI_OVERFLOW_TOUCH` flags any escaping rect. Platform touches enter through `RepGame::touch_event` ->
  `repgame_touch_event` (window pixels, y down — a no-op unless
  `input.touch_ui`), which builds a `TouchContext` and calls
  `TouchControls::event`; `tick` runs once per frame from `RepGame::tick`
  and cancels held controls when the menu opens or `touch_ui` turns off.
  `input.touch_ui` is forced on at Android init, defaults from the
  coarse-pointer media query on WASM (`?touch=0|1` overrides), and
  toggles everywhere via the pause menu's "Touch Controls" button or the
  `touchui` rep-dbg verb. Draws translucent quads + labels
  in the HUD text layer of `draw_ui_pass`, hidden while `menu_open`.
  Platform back buttons feed `Input::backPressed()` (src/common/
  input_touch.cpp): an open text field eats it as `text_escape`, a
  focused creative search as `search_close`, otherwise it toggles the
  pause menu — Android's system back and the WASM browser-back path
  both route through it.
- `ImGuiOverlay` (`SUPPORTS_IMGUI_OVERLAY` platforms): `shown` toggled
  by 'g', persisted as `player.dat`'s `show_imgui` (default hidden,
  `SHOW_IMGUI`), `REPGAME_IMGUI` overrides at start; `ImGuiDebugVars` (position, world
  time, daylight, ambient floors, `LoaderDebugStats`, entity counts) is
  refreshed per frame from `RepGame::draw`. `draw_ui_pass` draws it
  first — the bottom UI layer — so the hotbar, inventory panels (the
  creative search box included), held item and pause menu all composite
  on top of it. Its FPS line shows avg / 1% low / 0.1% low from
  `FrameTimeStats` (`include/common/utils/frame_stats.hpp`) — each over
  its own trailing window (1s avg, 2s 1% low, 5s 0.1% low, refreshed
  every 0.25s) where "X% low" is the average FPS of the slowest X% of
  frames in that window; the same stats extend the once-a-second `FPS:`
  pr_debug line in the SDL3 main loop (`main_loop_fps_log`).
- `FontRenderer` draws bitmap text at integer `pixelScale` sizes —
  stack counts, pause labels, overlay text.

`RepGame::draw_ui_pass` (`src/common/game/game_render.cpp`) renders all
of it into the platform UI pass after the world draw; VR substitutes its
own quad-layer path (crosshair/in-hand are skipped there —
`docs/vr.md`). Two switches suppress the HUD layer (everything between
the ImGui draw and the pause menu: hotbar, vitals, crosshair, chat,
held item, inventory panels, touch controls): `capture.enabled` for
scripted shots, and `input.ui_hidden` toggled by F1 at runtime — the
ImGui overlay, pause menu and sign editor draw regardless.
