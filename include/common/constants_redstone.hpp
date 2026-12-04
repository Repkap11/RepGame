#pragma once

// Redstone power and timing constants.

// Redstone power emitted by a pressed button/pressure plate (same as a torch).
#define REDSTONE_SOURCE_POWER 15

// The redstone clock rate: MC game ticks ("gt"), 20 per second.
#define REDSTONE_UPS 20
// MC redstone-torch reaction delay: 2 gt.
#define REDSTONE_TORCH_DELAY_GT 2
// MC redstone ticks are 2 game ticks each: a repeater waits 2 * delay gt.
#define REDSTONE_REPEATER_STEP_GT 2
// MC piston move duration: the moving_piston slide takes 2 gt (the block
// event itself starts on the edge's game tick, so there is no extra delay).
#define PISTON_MOVE_GT 2
// MC observer pulse delay: a watched-cell change powers the output 2 gt
// later, and the powered observer turns itself off 2 gt after that.
#define OBSERVER_DELAY_GT 2
// MC door open/close on a power edge: 1 gt.
#define DOOR_DELAY_GT 1
// MC button press durations: stone 1 s, wood 1.5 s.
#define STONE_BUTTON_PRESS_GT 20
#define WOOD_BUTTON_PRESS_GT 30
// MC pressure-plate release: ~1 s after stepping off (the recheck cadence).
#define PRESSURE_PLATE_RECHECK_GT 20
// Load-time gate revival's multiplayer confirmation window: a candidate
// gate must sit unchanged this long before the owner re-evaluates it.
// Longer than every gate delay (repeater max 4 rt = 8 gt, torch 2 gt), so
// a clock another client is actively simulating changes state — visible
// here via relayed BLOCK_UPDATEs — inside the window, and only a truly
// frozen gate survives unchanged to evaluation.
#define REDSTONE_REVIVAL_CONFIRM_GT 20
