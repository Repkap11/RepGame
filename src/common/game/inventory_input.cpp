// Inventory input dispatch: creative palette, cursor throws, panel clicks, and pause-menu actions.

#include <math.h>
#include <stdlib.h>

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/block_definitions.hpp"
#include "common/renderer/texture.hpp"
#include "common/world.hpp"
#include "common/utils/collision.hpp"
#include "common/multiplayer.hpp"
#include "common/mp_test.hpp"
#include "common/harness/debug_commands.hpp"
#include "common/light.hpp"
#include "common/furnace.hpp"
#include "common/smelting.hpp"
#include "common/ui_layout.hpp"
#include "common/utils/env_config.hpp"
#include "common/game/game_internal.hpp"
#include "common/constants_sim.hpp"
#include "common/constants_render.hpp"
#include "common/constants_inventory.hpp"
#include "inventory_internal.hpp"

// A click while the inventory is open is "outside the panels" when it lands
// on no visible UI region — the items slabs of the open panels (chest /
// furnace / crafting if open, the creative or survival inventory, the
// hotbar strip) or a container screen's window backdrop rect, whose dead
// areas (including the gap above the player inventory) count as
// inside-the-window.
static bool off_inventory_panels( RepGameState &state ) {
    const int x = state.input.mouse.absPosition.x;
    const int y = state.input.mouse.absPosition.y;
    // Centered, y-up coords — the space the backdrop rects live in.
    const int cx = x - static_cast<int>( state.screen.width ) / 2;
    const int cy = -( y - static_cast<int>( state.screen.height ) / 2 );
    // Hit tests run against the visible items slabs (containsItemsPoint)
    // or the two window backdrop frames (survival frame + the screen's
    // panel-group frame) — the dead areas between them count as
    // inside-the-window where the frames overlap, but the shoulders
    // beside a narrow upper group are outside and drop the held stack.
    const UiLayoutRects &ui_rects = state.ui.layout.rects( );
    if ( state.ui.chest.open &&
         ( state.ui.chest.inventory_renderer.containsItemsPoint( x, y ) ||
           ( state.ui.chest.paired && state.ui.chest.inventory_renderer2.containsItemsPoint( x, y ) ) ||
           ui_rects.surv_backdrop.contains( cx, cy ) ||
           ( state.ui.chest.paired ? ui_rects.chest_backdrop2 : ui_rects.chest_backdrop ).contains( cx, cy ) ) ) {
        return false;
    }
    if ( state.ui.furnace.open &&
         ( state.ui.furnace.input.containsItemsPoint( x, y ) || state.ui.furnace.fuel.containsItemsPoint( x, y ) ||
           state.ui.furnace.output.containsItemsPoint( x, y ) || ui_rects.surv_backdrop.contains( cx, cy ) ||
           ui_rects.furnace_backdrop.contains( cx, cy ) ) ) {
        return false;
    }
    if ( state.ui.hopper.open &&
         ( state.ui.hopper.inventory_renderer.containsItemsPoint( x, y ) ||
           ui_rects.surv_backdrop.contains( cx, cy ) ||
           ui_rects.hopper_backdrop.contains( cx, cy ) ) ) {
        return false;
    }
    if ( repgame_crafting_grid_visible( state ) &&
         ( repgame_crafting_grid( state ).containsItemsPoint( x, y ) || state.ui.crafting.output.containsItemsPoint( x, y ) ||
           ( repgame_crafting_dim( state ) == 2 && state.ui.armor.inventory_renderer.containsItemsPoint( x, y ) ) ||
           ui_rects.surv_backdrop.contains( cx, cy ) ||
           ( repgame_crafting_dim( state ) == 3 ? ui_rects.crafting_backdrop3 : ui_rects.crafting_backdrop2 ).contains( cx, cy ) ) ) {
        return false;
    }
    // The palette slab is only on screen in creative mode with no
    // container open; in a container screen the survival slab shows
    // instead (its backdrop check above already covers it).
    const bool creative_palette = state.game_mode == GameMode_Creative && !state.ui.chest.open && !state.ui.furnace.open && !state.ui.hopper.open && !state.ui.crafting.table_open;
    if ( creative_palette ) {
        if ( state.ui.creative.inventory_renderer.containsItemsPoint( x, y ) || ( state.input.search_focused && state.ui.creative.searchBoxContainsPoint( x, y ) ) ||
             ui_rects.creative_backdrop.contains( cx, cy ) ) {
            return false;
        }
    } else if ( state.survival_inventory.inventory_renderer.containsItemsPoint( x, y ) ) {
        return false;
    }
    return !state.hotbar.inventory_renderer.containsItemsPoint( x, y );
}

// Throws the held cursor stack (whole) or one item from it as an item
// entity; the remainder stays on the cursor.
static void throw_held_cursor_stack( RepGameState &state, const bool whole ) {
    if ( !state.ui.holding_slot || state.ui.held_slot.item_id == LAST_BLOCK_ID || state.ui.held_slot.quantity <= 0 ) {
        return;
    }
    const int qty = whole ? state.ui.held_slot.quantity : 1;
    throw_item( state, state.ui.held_slot.item_id, qty );
    state.ui.held_slot.quantity -= qty;
    if ( state.ui.held_slot.quantity <= 0 ) {
        state.ui.held_slot.item_id = LAST_BLOCK_ID;
        state.ui.holding_slot = false;
    }
}

// Creative palette clicks are both an infinite source and a sink. With an
// empty cursor the clicked item goes to the hotbar when that can happen
// without overwriting a full hotbar slot; otherwise it rides the cursor so
// the player can swap it into the bar manually. Clicking the palette with a
// cursor stack discards that stack.
void repgame_creative_click_palette( RepGameState &state, ItemID item ) {
    if ( state.ui.holding_slot ) {
        state.ui.held_slot.item_id = LAST_BLOCK_ID;
        state.ui.held_slot.quantity = 0;
        state.ui.holding_slot = false;
        return;
    }
    if ( !item_id_valid( item ) ) {
        return;
    }
    const bool already_on_bar = state.hotbar.findSlotWithItem( item, false ) >= 0;
    if ( already_on_bar || state.hotbar.spaceFor( item ) > 0 ) {
        if ( state.hotbar.addItem( true, item ) ) {
            state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
        }
        return;
    }
    state.ui.held_slot.item_id = item;
    state.ui.held_slot.quantity = 1;
    state.ui.holding_slot = true;
}

// Creative mode has no visible survival grid to shift-move hotbar items
// into: the palette is the destination, so shift-click deletes the stack.
// Unshifted clicks use the ordinary cursor pickup/merge/swap semantics.
void repgame_creative_click_hotbar( RepGameState &state, int slot, bool shift ) {
    if ( slot < 0 || slot >= HOTBAR_WIDTH * HOTBAR_HEIGHT ) {
        return;
    }
    if ( shift ) {
        state.hotbar.setSlotContents( slot, { LAST_BLOCK_ID, 0 } );
    } else {
        state.hotbar.pickupOrSwapSlot( slot, state.ui.held_slot, state.ui.holding_slot );
        // The creative screen historically let clicks select hotbar slots;
        // keep that convenience after the slot mutation.
        state.hotbar.setSelectedSlot( slot );
    }
    state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
}

void RepGame::process_inventory_events( ) {
    // Creative search box: 'f' while the palette is showing toggles focus;
    // while focused, queued text edits apply to the filter query. Hiding
    // the palette (inventory close, chest/furnace/table open, survival
    // mode) drops focus and clears the query — runs every tick so a stale
    // pending edit can't leak across a state change.
    {
        Input &in = globalGameState.input;
        CreativeInventory &creative = globalGameState.ui.creative;
        const bool palette = in.inventory_open && globalGameState.game_mode == GameMode_Creative && !globalGameState.ui.chest.open && !globalGameState.ui.furnace.open && !globalGameState.ui.hopper.open && !globalGameState.ui.crafting.table_open;
        if ( in.search_toggle && palette ) {
            in.search_focused = !in.search_focused;
            if ( !in.search_focused ) {
                creative.searchClear( );
            }
        }
        in.search_toggle = false;
        if ( in.search_focused ) {
            if ( !palette ) {
                in.search_focused = false;
                creative.searchClear( );
            } else {
                for ( int i = 0; i < in.search_chars_len; i++ ) {
                    creative.searchAppendChar( in.search_chars[ i ] );
                }
                for ( int i = 0; i < in.search_backspaces; i++ ) {
                    creative.searchBackspace( );
                }
                if ( in.search_close ) {
                    in.search_focused = false;
                    creative.searchClear( );
                }
            }
        }
        in.search_chars_len = 0;
        in.search_backspaces = 0;
        in.search_close = false;
    }
    if ( globalGameState.input.toggle_game_mode ) {
        globalGameState.input.toggle_game_mode = false;
        if ( !globalGameState.bridge_mode ) {
            if ( globalGameState.game_mode == GameMode_Creative ) {
                globalGameState.game_mode = GameMode_Survival;
            } else {
                globalGameState.game_mode = GameMode_Creative;
                // Creative hides the 2x2 grid; return its contents. The 3x3
                // stays visible while a table is open.
                if ( !globalGameState.ui.crafting.table_open ) {
                    repgame_crafting_return_grid( globalGameState );
                }
            }
            pr_debug( "Game mode toggled to: %s", globalGameState.game_mode == GameMode_Creative ? "Creative" : "Survival" );
        }
    }
    if ( globalGameState.input.spawn_mob ) {
        globalGameState.input.spawn_mob = false;
        // Debug spawn cycles the non-remote types one per press.
        static const MobType debug_spawn_types[] = { MOB_PIG, MOB_COW, MOB_CHICKEN, MOB_SHEEP, MOB_ZOMBIE, MOB_CREEPER, MOB_BEE, MOB_CAT,
                                                   MOB_DOG, MOB_SKELETON, MOB_ZOMBIFIED_PIGLIN, MOB_WITHER_SKELETON, MOB_BLAZE, MOB_GHAST, MOB_ENDERMAN };
        static int debug_spawn_idx = 0;
        const MobType type = debug_spawn_types[ debug_spawn_idx ];
        debug_spawn_idx = ( debug_spawn_idx + 1 ) % static_cast<int>( sizeof( debug_spawn_types ) / sizeof( debug_spawn_types[ 0 ] ) );
        if ( globalGameState.world.mobs.spawn_in_front( type, globalGameState.camera.pos, glm::dvec3( globalGameState.camera.look ), globalGameState.world ) ) {
            pr_debug( "Debug-spawned %s", mob_types[ type ].name );
        }
    }
    // Held-Q repeat: ~3 throws/s, down from the ~25/s OS key-repeat rate
    // that used to drive held throws.
    static constexpr int DROP_ITEM_REPEAT_TICKS = UPS_RATE / 3;
    if ( globalGameState.input.drop_item || ( globalGameState.input.drop_item_held && globalGameState.input.drop_item_delay == 0 ) ) {
        globalGameState.input.drop_item = false;
        globalGameState.input.drop_item_delay = DROP_ITEM_REPEAT_TICKS;
        // Q throws one of the selected item; Ctrl+Q throws the whole stack.
        const int qty = globalGameState.input.ctrl_held ? globalGameState.hotbar.getSelectedQuantity( ) : 1;
        const ItemID held = globalGameState.hotbar.getSelectedItem( );
        if ( held != LAST_BLOCK_ID && qty > 0 && globalGameState.hotbar.consumeSelected( qty ) ) {
            throw_item( globalGameState, held, qty );
            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
        }
    }
    // A screen tap (touch platforms) is a click at absPosition while the
    // inventory is open, or a hotbar slot tap-select while it is closed.
    const bool screen_tap = globalGameState.input.screen_tap_pending;
    globalGameState.input.screen_tap_pending = false;
    if ( globalGameState.input.menu_open ) {
        // The pause menu eats every click/tap while it's up; the inventory
        // and hotbar below it stay inert.
        if ( ( globalGameState.input.mouse.buttons.left && globalGameState.input.mouse.buttons.left_pressed_in_ui && globalGameState.input.mouse.buttons.left_click_handled == false ) || screen_tap ) {
            globalGameState.input.mouse.buttons.left_click_handled = true;
            switch ( globalGameState.ui.pause.hitTest( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y ) ) {
                case PauseMenu::BUTTON_RESUME:
                    // On the death screen this button is "Respawn".
                    if ( globalGameState.vitals.dead ) {
                        this->respawn( );
                    } else {
                        globalGameState.input.menu_open = false;
                    }
                    break;
                case PauseMenu::BUTTON_GRAPHICS:
                    // Same as the 'r' key.
                    globalGameState.input.worldDrawQuality = world_draw_quality_step( globalGameState.input.worldDrawQuality, 1 );
                    break;
                case PauseMenu::BUTTON_SHADOW:
                    // Rebuild every live light texture under the new upload
                    // mode; the canonical light field is untouched.
                    globalGameState.input.shadow_quality = globalGameState.input.shadow_quality == SHADOW_SMOOTHER ? SHADOW_SMOOTH : SHADOW_SMOOTHER;
                    light_shadow_smooth_set( globalGameState.input.shadow_quality == SHADOW_SMOOTHER );
                    // While Spawn Marks forces the raw upload the effective
                    // mode can't change — this click only stores the pref.
                    if ( !light_spawn_overlay( ) ) {
                        globalGameState.world.chunkLoader.light_shadow_refresh_all( );
                    }
                    break;
                case PauseMenu::BUTTON_RENDER_MINUS:
                    if ( globalGameState.input.render_distance > 1 ) {
                        globalGameState.input.render_distance--;
                    }
                    break;
                case PauseMenu::BUTTON_RENDER_PLUS:
                    if ( globalGameState.input.render_distance < RENDER_RADIUS_MAX ) {
                        globalGameState.input.render_distance++;
                    }
                    break;
                case PauseMenu::BUTTON_RENDER_RESET:
                    // Same as the '0' key.
                    globalGameState.input.render_distance = RENDER_RADIUS_DEFAULT;
                    break;
                // Cave Brightness buttons clear the REPGAME_MIN_AMBIENT
                // override, then step the night_ambient fraction.
                case PauseMenu::BUTTON_BRIGHT_MINUS:
                    imgui_overlay_get_imgui_debug_vars( ).min_ambient_override = -1.0f;
                    imgui_overlay_get_imgui_debug_vars( ).cave_ratio = brightness_step( imgui_overlay_get_imgui_debug_vars( ).cave_ratio, -1 );
                    break;
                case PauseMenu::BUTTON_BRIGHT_PLUS:
                    imgui_overlay_get_imgui_debug_vars( ).min_ambient_override = -1.0f;
                    imgui_overlay_get_imgui_debug_vars( ).cave_ratio = brightness_step( imgui_overlay_get_imgui_debug_vars( ).cave_ratio, 1 );
                    break;
                case PauseMenu::BUTTON_BRIGHT_RESET:
                    imgui_overlay_get_imgui_debug_vars( ).min_ambient_override = -1.0f;
                    imgui_overlay_get_imgui_debug_vars( ).cave_ratio = CAVE_RATIO_DEFAULT;
                    break;
                case PauseMenu::BUTTON_NIGHT_MINUS:
                    imgui_overlay_get_imgui_debug_vars( ).night_ambient = brightness_step( imgui_overlay_get_imgui_debug_vars( ).night_ambient, -1 );
                    break;
                case PauseMenu::BUTTON_NIGHT_PLUS:
                    imgui_overlay_get_imgui_debug_vars( ).night_ambient = brightness_step( imgui_overlay_get_imgui_debug_vars( ).night_ambient, 1 );
                    break;
                case PauseMenu::BUTTON_NIGHT_RESET:
                    imgui_overlay_get_imgui_debug_vars( ).night_ambient = NIGHT_AMBIENT_DEFAULT;
                    break;
                case PauseMenu::BUTTON_TIME_MINUS:
                    // Same as PageDown: consumed by the world-time nudge in
                    // draw_frame, which wraps the day and broadcasts it.
                    globalGameState.input.time_skip_hours -= 1;
                    break;
                case PauseMenu::BUTTON_TIME_PLUS:
                    // Same as PageUp.
                    globalGameState.input.time_skip_hours += 1;
                    break;
                case PauseMenu::BUTTON_TIME_RESET:
                    // Morning: one clock hour after sunrise (world_time 0).
                    dbgcmd::set_time( globalGameState, DAY_LENGTH_TICKS / 24 );
                    break;
                case PauseMenu::BUTTON_PEACEFUL:
                    globalGameState.peaceful = !globalGameState.peaceful;
                    break;
                case PauseMenu::BUTTON_DEBUG_VIEW:
                    globalGameState.input.debug_mode = !globalGameState.input.debug_mode;
                    break;
                case PauseMenu::BUTTON_GAME_MODE:
                    globalGameState.input.toggle_game_mode = true;
                    break;
                case PauseMenu::BUTTON_FLYING:
                    globalGameState.input.player_flying = !globalGameState.input.player_flying;
                    break;
                case PauseMenu::BUTTON_IMGUI:
                    globalGameState.input.toggle_imgui = true;
                    break;
                case PauseMenu::BUTTON_TOUCH:
                    globalGameState.input.touch_ui = !globalGameState.input.touch_ui;
                    if ( !globalGameState.input.touch_ui ) {
                        globalGameState.ui.touch.cancel_all( globalGameState.input );
                    }
                    // The chat column moves between the top band (touch)
                    // and above the HUD strip — relayout like a resize.
                    globalGameState.ui.layout.compute( ui_layout_input( globalGameState ) );
                    break;
                case PauseMenu::BUTTON_SPAWN_OVERLAY:
                    // The overlay reads per-cell block light, so it forces
                    // the raw light upload while on — re-upload every live
                    // texture only when the effective smoothing changed.
                    {
                        const bool smooth_before = light_shadow_smooth( );
                        globalGameState.input.spawn_overlay = !globalGameState.input.spawn_overlay;
                        light_spawn_overlay_set( globalGameState.input.spawn_overlay );
                        if ( light_shadow_smooth( ) != smooth_before ) {
                            globalGameState.world.chunkLoader.light_shadow_refresh_all( );
                        }
                    }
                    break;
                case PauseMenu::BUTTON_CAMERA:
                    // Same as F5: First -> Back -> Front -> First.
                    globalGameState.input.camera_mode = static_cast<CameraMode>( ( globalGameState.input.camera_mode + 1 ) % CAMERA_MODE_COUNT );
                    break;
                case PauseMenu::BUTTON_EXIT:
                    globalGameState.input.exitGame = true;
                    break;
                case PauseMenu::BUTTON_PAGE_VIDEO:
                    globalGameState.input.menu_page = PauseMenu::PAGE_VIDEO;
                    break;
                case PauseMenu::BUTTON_PAGE_AUDIO:
                    globalGameState.input.menu_page = PauseMenu::PAGE_AUDIO;
                    break;
                case PauseMenu::BUTTON_PAGE_GAME:
                    globalGameState.input.menu_page = PauseMenu::PAGE_GAME;
                    break;
                case PauseMenu::BUTTON_PAGE_DEBUG:
                    globalGameState.input.menu_page = PauseMenu::PAGE_DEBUG;
                    break;
                case PauseMenu::BUTTON_BACK:
                    globalGameState.input.menu_page = PauseMenu::PAGE_MAIN;
                    break;
                // Volume steppers: Input owns the percents (they're what
                // player.dat saves); the audio gains just mirror them.
                case PauseMenu::BUTTON_MUSIC_MINUS:
                    globalGameState.input.music_volume_pct = glm::max( 0, globalGameState.input.music_volume_pct - 10 );
                    audio_set_music_gain( globalGameState.input.music_volume_pct / 100.0f );
                    break;
                case PauseMenu::BUTTON_MUSIC_PLUS:
                    globalGameState.input.music_volume_pct = glm::min( 100, globalGameState.input.music_volume_pct + 10 );
                    audio_set_music_gain( globalGameState.input.music_volume_pct / 100.0f );
                    break;
                case PauseMenu::BUTTON_MUSIC_RESET:
                    globalGameState.input.music_volume_pct = static_cast<int>( lroundf( env_music_volume( ) * 100.0f ) );
                    audio_set_music_gain( globalGameState.input.music_volume_pct / 100.0f );
                    break;
                case PauseMenu::BUTTON_SFX_MINUS:
                    globalGameState.input.sfx_volume_pct = glm::max( 0, globalGameState.input.sfx_volume_pct - 10 );
                    audio_set_sfx_gain( globalGameState.input.sfx_volume_pct / 100.0f );
                    break;
                case PauseMenu::BUTTON_SFX_PLUS:
                    globalGameState.input.sfx_volume_pct = glm::min( 100, globalGameState.input.sfx_volume_pct + 10 );
                    audio_set_sfx_gain( globalGameState.input.sfx_volume_pct / 100.0f );
                    break;
                case PauseMenu::BUTTON_SFX_RESET:
                    globalGameState.input.sfx_volume_pct = static_cast<int>( lroundf( env_sfx_volume( ) * 100.0f ) );
                    audio_set_sfx_gain( globalGameState.input.sfx_volume_pct / 100.0f );
                    break;
                default:
                    break;
            }
        }
        globalGameState.input.mouse.buttons.left_click_handled = true;
        globalGameState.input.mouse.buttons.right_click_handled = true;
        globalGameState.input.mouse.buttons.middle_click_handled = true;
        return;
    }
    if ( globalGameState.input.inventory_open ) {
        // An in-progress grid drag: releasing the button makes the applied
        // state final; while it's held, sweep newly hovered grid slots into
        // the target list and re-apply the snapshot-based distribution.
        if ( globalGameState.ui.crafting.drag.active ) {
            const bool drag_held = globalGameState.ui.crafting.drag.right ? globalGameState.input.mouse.buttons.right : globalGameState.input.mouse.buttons.left;
            if ( !drag_held || !repgame_crafting_grid_visible( globalGameState ) ) {
                globalGameState.ui.crafting.drag.active = false;
            } else {
                const int gs = repgame_crafting_grid( globalGameState ).whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                const int cells = repgame_crafting_dim( globalGameState ) * repgame_crafting_dim( globalGameState );
                if ( gs >= 0 && gs < cells ) {
                    bool seen = false;
                    for ( int i = 0; i < globalGameState.ui.crafting.drag.count; i++ ) {
                        seen = seen || globalGameState.ui.crafting.drag.targets[ i ] == gs;
                    }
                    if ( !seen && globalGameState.ui.crafting.drag.count + 1 <= globalGameState.ui.crafting.drag.snapshot_held.quantity && crafting_drag_accepts( globalGameState.ui.crafting.drag.snapshot_slots[ gs ], globalGameState.ui.crafting.drag.snapshot_held ) ) {
                        globalGameState.ui.crafting.drag.targets[ globalGameState.ui.crafting.drag.count ] = gs;
                        globalGameState.ui.crafting.drag.count++;
                        crafting_drag_apply( globalGameState );
                    }
                }
            }
            // The other button's clicks do nothing during a drag.
            if ( globalGameState.ui.crafting.drag.right ) {
                globalGameState.input.mouse.buttons.left_click_handled = true;
            } else {
                globalGameState.input.mouse.buttons.right_click_handled = true;
            }
        }
        // Crafting panel hit tests, shared by the left/middle/right click
        // branches below.
        const bool craft_ui = repgame_crafting_grid_visible( globalGameState );
        int craft_slot = -1;
        int craft_out = -1;
        if ( craft_ui ) {
            const int mx = globalGameState.input.mouse.absPosition.x;
            const int my = globalGameState.input.mouse.absPosition.y;
            const int gs = repgame_crafting_grid( globalGameState ).whichSlotClicked( mx, my );
            if ( gs >= 0 && gs < repgame_crafting_dim( globalGameState ) * repgame_crafting_dim( globalGameState ) ) {
                craft_slot = gs;
            }
            if ( globalGameState.ui.crafting.output.whichSlotClicked( mx, my ) >= 0 ) {
                craft_out = 0;
            }
        }
        const int furnace_slot = globalGameState.ui.furnace.open
                                     ? furnace_slot_clicked( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y )
                                     : -1;
        const int hopper_slot = globalGameState.ui.hopper.open
                                    ? hopper_slot_at_point( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y )
                                    : -1;
        // The armor column only exists on the 2x2 (non-table) survival
        // screen; armor_slot_at_point also gates on the dim.
        const int armor_slot = craft_ui ? armor_slot_at_point( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y ) : -1;
        if ( ( globalGameState.input.mouse.buttons.left && globalGameState.input.mouse.buttons.left_pressed_in_ui && globalGameState.input.mouse.buttons.left_click_handled == false ) || screen_tap ) {
            globalGameState.input.mouse.buttons.left_click_handled = true;
            if ( !screen_tap && globalGameState.ui.holding_slot && off_inventory_panels( globalGameState ) ) {
                // Left-click outside every panel while holding a stack throws
                // the whole stack as an item entity.
                throw_held_cursor_stack( globalGameState, true );
            } else if ( armor_slot >= 0 ) {
                // Armor cell: shift-click unequips into the inventory;
                // otherwise cursor-swap (a held piece must fit the slot).
                if ( globalGameState.input.shift_held ) {
                    armor_slot_to_player( globalGameState, armor_slot );
                } else {
                    armor_slot_pickup_or_swap( globalGameState, armor_slot );
                }
            } else if ( craft_slot >= 0 ) {
                // Grid slot: shift-click moves the stack to the player;
                // otherwise pick up / merge / swap.
                if ( globalGameState.input.shift_held ) {
                    crafting_slot_to_player( globalGameState, craft_slot );
                } else if ( globalGameState.ui.holding_slot && crafting_drag_accepts( globalGameState.ui.crafting.slots[ craft_slot ], globalGameState.ui.held_slot ) ) {
                    // Holding a stack that fits: begin a left-drag split.
                    crafting_drag_start( globalGameState, craft_slot, false );
                } else {
                    slot_pickup_or_swap( globalGameState.ui.crafting.slots[ craft_slot ], globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                    repgame_crafting_grid( globalGameState ).changeSlotItem( craft_slot, globalGameState.ui.crafting.slots[ craft_slot ] );
                    crafting_recompute( globalGameState );
                }
            } else if ( craft_out >= 0 ) {
                // Output slot: take the result (shift-click crafts all).
                if ( globalGameState.input.shift_held ) {
                    crafting_craft_all( globalGameState );
                } else {
                    crafting_take_result( globalGameState );
                }
            } else if ( globalGameState.ui.chest.open ) {
                // Chest UI: chest slots win, then survival, then hotbar.
                const int chest_slot = chest_slot_at_point( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                if ( chest_slot >= 0 && chest_slot < DOUBLE_CHEST_SLOTS ) {
                    if ( globalGameState.input.shift_held ) {
                        chest_slot_to_player( globalGameState, chest_slot );
                    } else {
                        chest_pickup_or_swap( globalGameState, chest_slot );
                    }
                } else {
                    const int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( globalGameState.input.shift_held ) {
                            survival_slot_to_chest( globalGameState, slot, false );
                        } else {
                            globalGameState.survival_inventory.pickupOrSwapSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        }
                    } else {
                        const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( globalGameState.input.shift_held ) {
                                hotbar_slot_to_chest( globalGameState, hotbar_slot, false );
                            } else {
                                globalGameState.hotbar.pickupOrSwapSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            }
                            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
                        }
                    }
                }
            } else if ( globalGameState.ui.furnace.open ) {
                // Furnace UI: furnace slots win, then survival, then hotbar.
                if ( furnace_slot >= 0 ) {
                    if ( globalGameState.input.shift_held ) {
                        furnace_slot_to_player( globalGameState, furnace_slot );
                    } else {
                        furnace_pickup_or_swap( globalGameState, furnace_slot );
                    }
                } else {
                    const int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( globalGameState.input.shift_held ) {
                            survival_slot_to_furnace( globalGameState, slot, false );
                        } else {
                            globalGameState.survival_inventory.pickupOrSwapSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        }
                    } else {
                        const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( globalGameState.input.shift_held ) {
                                hotbar_slot_to_furnace( globalGameState, hotbar_slot, false );
                            } else {
                                globalGameState.hotbar.pickupOrSwapSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            }
                            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
                        }
                    }
                }
            } else if ( globalGameState.ui.hopper.open ) {
                // Hopper UI: hopper slots win, then survival, then hotbar.
                if ( hopper_slot >= 0 ) {
                    if ( globalGameState.input.shift_held ) {
                        hopper_slot_to_player( globalGameState, hopper_slot );
                    } else {
                        hopper_pickup_or_swap( globalGameState, hopper_slot );
                    }
                } else {
                    const int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( globalGameState.input.shift_held ) {
                            survival_slot_to_hopper( globalGameState, slot, false );
                        } else {
                            globalGameState.survival_inventory.pickupOrSwapSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        }
                    } else {
                        const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( globalGameState.input.shift_held ) {
                                hotbar_slot_to_hopper( globalGameState, hotbar_slot, false );
                            } else {
                                globalGameState.hotbar.pickupOrSwapSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            }
                            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
                        }
                    }
                }
            } else if ( globalGameState.game_mode == GameMode_Creative && !craft_ui ) {
                const int mx = globalGameState.input.mouse.absPosition.x;
                const int my = globalGameState.input.mouse.absPosition.y;
                if ( globalGameState.ui.creative.inventory_renderer.containsItemsPoint( mx, my ) ) {
                    repgame_creative_click_palette( globalGameState, globalGameState.ui.creative.whichItemClicked( mx, my ) );
                } else {
                    const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( mx, my );
                    if ( hotbar_slot >= 0 ) {
                        repgame_creative_click_hotbar( globalGameState, hotbar_slot, globalGameState.input.shift_held );
                    }
                }
            } else {
                // Survival mode
                bool shift_held = globalGameState.input.shift_held;
                if ( shift_held ) {
                    // Shift-click: move the stack to the other inventory, or
                    // into the table grid while a crafting table is open.
                    const bool to_crafting = globalGameState.ui.crafting.table_open;
                    int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( to_crafting ) {
                            survival_slot_to_crafting( globalGameState, slot, false );
                        } else {
                            // Shift-click on an armor piece equips it; other
                            // stacks move to the hotbar as usual.
                            InventorySlot &from = globalGameState.survival_inventory.getSlotsMut( )[ slot ];
                            if ( armor_item_equip( globalGameState, from ) ) {
                                globalGameState.survival_inventory.inventory_renderer.changeSlotItem( slot, from );
                            } else {
                                globalGameState.survival_inventory.moveToHotbar( slot, globalGameState.hotbar, false );
                            }
                        }
                        ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                        globalGameState.ui.overlay.set_holding_item( selectedBlock );
                    } else {
                        int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( to_crafting ) {
                                hotbar_slot_to_crafting( globalGameState, hotbar_slot, false );
                            } else {
                                InventorySlot from = globalGameState.hotbar.getSlotContents( hotbar_slot );
                                if ( armor_item_equip( globalGameState, from ) ) {
                                    globalGameState.hotbar.setSlotContents( hotbar_slot, from );
                                } else {
                                    globalGameState.hotbar.moveToSurvivalInventory( hotbar_slot, globalGameState.survival_inventory );
                                }
                            }
                            ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                            globalGameState.ui.overlay.set_holding_item( selectedBlock );
                        }
                    }
                } else {
                    // Normal click: Minecraft-style pick-up / place / swap.
                    int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        globalGameState.survival_inventory.pickupOrSwapSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                    } else {
                        int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            globalGameState.hotbar.pickupOrSwapSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                            globalGameState.ui.overlay.set_holding_item( selectedBlock );
                        }
                    }
                }
            }
        }
        if ( globalGameState.input.mouse.buttons.middle && globalGameState.input.mouse.buttons.middle_pressed_in_ui && globalGameState.input.mouse.buttons.middle_click_handled == false ) {
            globalGameState.input.mouse.buttons.middle_click_handled = true;
            if ( craft_slot >= 0 || craft_out >= 0 ) {
                // Middle-click on crafting panels does nothing.
            } else if ( globalGameState.ui.chest.open ) {
                // Middle-click on a chest slot moves the stack to the player.
                const int chest_slot = chest_slot_at_point( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                if ( chest_slot >= 0 && chest_slot < DOUBLE_CHEST_SLOTS ) {
                    chest_slot_to_player( globalGameState, chest_slot );
                }
            } else if ( globalGameState.ui.furnace.open ) {
                if ( furnace_slot >= 0 ) {
                    furnace_slot_to_player( globalGameState, furnace_slot );
                }
            } else if ( globalGameState.ui.hopper.open ) {
                if ( hopper_slot >= 0 ) {
                    hopper_slot_to_player( globalGameState, hopper_slot );
                }
            } else if ( globalGameState.game_mode == GameMode_Survival ) {
                // Survival mode: middle-clicking a survival inventory slot moves
                // the stack to the hotbar.
                int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                if ( slot >= 0 ) {
                    globalGameState.survival_inventory.moveToHotbar( slot, globalGameState.hotbar, false );
                    ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                    globalGameState.ui.overlay.set_holding_item( selectedBlock );
                }
            }
        }
        if ( globalGameState.input.mouse.buttons.right && globalGameState.input.mouse.buttons.right_pressed_in_ui && globalGameState.input.mouse.buttons.right_click_handled == false ) {
            globalGameState.input.mouse.buttons.right_click_handled = true;
            if ( globalGameState.ui.holding_slot && off_inventory_panels( globalGameState ) ) {
                // Right-click outside every panel while holding a stack
                // throws one item of it.
                throw_held_cursor_stack( globalGameState, false );
            } else if ( craft_slot >= 0 ) {
                // Grid slot right-click: take half, or place one — or begin
                // a right-drag that places one item per slot.
                if ( globalGameState.ui.holding_slot && crafting_drag_accepts( globalGameState.ui.crafting.slots[ craft_slot ], globalGameState.ui.held_slot ) ) {
                    crafting_drag_start( globalGameState, craft_slot, true );
                } else {
                    slot_right_click( globalGameState.ui.crafting.slots[ craft_slot ], globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                    repgame_crafting_grid( globalGameState ).changeSlotItem( craft_slot, globalGameState.ui.crafting.slots[ craft_slot ] );
                    crafting_recompute( globalGameState );
                }
            } else if ( craft_out >= 0 ) {
                if ( globalGameState.input.shift_held ) {
                    crafting_craft_all( globalGameState );
                } else {
                    crafting_take_result( globalGameState );
                }
            } else if ( armor_slot >= 0 ) {
                // Right-click on an armor cell: same pickup/swap — a
                // piece's stack is always 1, so there's no half-click.
                armor_slot_pickup_or_swap( globalGameState, armor_slot );
            } else if ( globalGameState.ui.chest.open ) {
                const int chest_slot = chest_slot_at_point( globalGameState, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                if ( chest_slot >= 0 && chest_slot < DOUBLE_CHEST_SLOTS ) {
                    if ( globalGameState.input.shift_held ) {
                        chest_move_to_player( globalGameState, chest_slot, true );
                    } else {
                        chest_right_click( globalGameState, chest_slot );
                    }
                } else {
                    const int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( globalGameState.input.shift_held ) {
                            survival_slot_to_chest( globalGameState, slot, true );
                        } else {
                            globalGameState.survival_inventory.rightClickSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        }
                    } else {
                        const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( globalGameState.input.shift_held ) {
                                hotbar_slot_to_chest( globalGameState, hotbar_slot, true );
                            } else {
                                globalGameState.hotbar.rightClickSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            }
                            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
                        }
                    }
                }
            } else if ( globalGameState.ui.furnace.open ) {
                const int fslot = furnace_slot;
                if ( fslot >= 0 ) {
                    if ( globalGameState.input.shift_held ) {
                        furnace_move_to_player( globalGameState, fslot, true );
                    } else {
                        furnace_right_click( globalGameState, fslot );
                    }
                } else {
                    const int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( globalGameState.input.shift_held ) {
                            survival_slot_to_furnace( globalGameState, slot, true );
                        } else {
                            globalGameState.survival_inventory.rightClickSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        }
                    } else {
                        const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( globalGameState.input.shift_held ) {
                                hotbar_slot_to_furnace( globalGameState, hotbar_slot, true );
                            } else {
                                globalGameState.hotbar.rightClickSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            }
                            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
                        }
                    }
                }
            } else if ( globalGameState.ui.hopper.open ) {
                if ( hopper_slot >= 0 ) {
                    if ( globalGameState.input.shift_held ) {
                        hopper_move_to_player( globalGameState, hopper_slot, true );
                    } else {
                        hopper_right_click( globalGameState, hopper_slot );
                    }
                } else {
                    const int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( slot >= 0 ) {
                        if ( globalGameState.input.shift_held ) {
                            survival_slot_to_hopper( globalGameState, slot, true );
                        } else {
                            globalGameState.survival_inventory.rightClickSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        }
                    } else {
                        const int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( globalGameState.input.shift_held ) {
                                hotbar_slot_to_hopper( globalGameState, hotbar_slot, true );
                            } else {
                                globalGameState.hotbar.rightClickSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                            }
                            globalGameState.ui.overlay.set_holding_item( globalGameState.hotbar.getSelectedItem( ) );
                        }
                    }
                }
            } else if ( globalGameState.game_mode == GameMode_Survival || craft_ui ) {
                int slot = globalGameState.survival_inventory.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                if ( globalGameState.input.shift_held ) {
                    // Shift-right-click: transfer half of the stack (rounded
                    // up) between the survival inventory and the hotbar, or
                    // into the table grid while a crafting table is open.
                    const bool to_crafting = globalGameState.ui.crafting.table_open;
                    if ( slot >= 0 ) {
                        if ( to_crafting ) {
                            survival_slot_to_crafting( globalGameState, slot, true );
                        } else {
                            globalGameState.survival_inventory.moveHalfToHotbar( slot, globalGameState.hotbar );
                        }
                    } else {
                        int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                        if ( hotbar_slot >= 0 ) {
                            if ( to_crafting ) {
                                hotbar_slot_to_crafting( globalGameState, hotbar_slot, true );
                            } else {
                                globalGameState.hotbar.moveHalfToSurvivalInventory( hotbar_slot, globalGameState.survival_inventory );
                            }
                        }
                    }
                    ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                    globalGameState.ui.overlay.set_holding_item( selectedBlock );
                } else if ( slot >= 0 ) {
                    // Right-click picks up half a stack (rounded up), or
                    // places a single held block into the slot.
                    globalGameState.survival_inventory.rightClickSlot( slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                } else {
                    int hotbar_slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
                    if ( hotbar_slot >= 0 ) {
                        globalGameState.hotbar.rightClickSlot( hotbar_slot, globalGameState.ui.held_slot, globalGameState.ui.holding_slot );
                        ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                        globalGameState.ui.overlay.set_holding_item( selectedBlock );
                    }
                }
            }
        }
    } else {
        if ( screen_tap ) {
            // Tapping a rendered hotbar slot selects it.
            const int slot = globalGameState.hotbar.inventory_renderer.whichSlotClicked( globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y );
            if ( slot >= 0 ) {
                globalGameState.hotbar.setSelectedSlot( slot );
                const ItemID selectedBlock = globalGameState.hotbar.getSelectedItem( );
                globalGameState.ui.overlay.set_holding_item( selectedBlock );
            }
        }
        // Steal any left/middle click events so they don't trigger right when we open the inventory.
        globalGameState.input.mouse.buttons.left_click_handled = true;
        globalGameState.input.mouse.buttons.right_click_handled = true;
        globalGameState.input.mouse.buttons.middle_click_handled = true;
        // Closing the inventory (E / tap) also closes any open chest/furnace/hopper
        // and returns any crafting-grid contents to the player (idempotent —
        // this branch runs every tick while the inventory is closed).
        RepGame::close_chest( globalGameState );
        RepGame::close_furnace( globalGameState );
        RepGame::close_hopper( globalGameState );
        repgame_crafting_return_grid( globalGameState );
        // If we were holding an inventory item when the inventory closed, return
        // it to the survival inventory to avoid item loss.
        if ( globalGameState.ui.holding_slot ) {
            int leftover = globalGameState.survival_inventory.addItem( globalGameState.ui.held_slot.item_id, globalGameState.ui.held_slot.quantity );
            if ( leftover > 0 ) {
                globalGameState.hotbar.addItemWithQuantity( globalGameState.ui.held_slot.item_id, leftover );
            }
            globalGameState.ui.held_slot.item_id = LAST_BLOCK_ID;
            globalGameState.ui.held_slot.quantity = 0;
            globalGameState.ui.holding_slot = false;
        }
    }
}

// VR UI quad placement tunables: REPGAME_VR_UI_WIDTH (meters wide, default
// 1.0; height keeps the screen aspect — the layer texture is eye-sized) and
