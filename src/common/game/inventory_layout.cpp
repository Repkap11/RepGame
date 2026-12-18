// Inventory container panel layout: fixed-stride sizing and adoption of UI layout rects.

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
#include "common/game/game_internal.hpp"
#include "inventory_internal.hpp"

// Container sizing (called from changeSize before the layout pass): the
// chest/crafting/furnace panels draw their cells at the survival grid's
// stride — compute_layout gives them the fixed-stride metrics the pass's
// slab sizes assume. Positions are adopted later from the layout rects.
void repgame_layout_containers( RepGameState &state ) {
    const int w = static_cast<int>( state.screen.width );
    const int h = static_cast<int>( state.screen.height );
    const float stride = state.survival_inventory.inventory_renderer.getCellStride( );
    for ( InventoryRenderer *r : { &state.ui.chest.inventory_renderer, &state.ui.chest.inventory_renderer2, &state.ui.crafting.grid2,
                                   &state.ui.crafting.grid3, &state.ui.crafting.output, &state.ui.furnace.input, &state.ui.furnace.fuel,
                                   &state.ui.furnace.output, &state.ui.armor.inventory_renderer,
                                   &state.ui.hopper.inventory_renderer } ) {
        r->options.fixed_cell_stride = stride;
        r->compute_layout( w, h );
    }

    // A paired chest stacks a second 9x3 slab over the survival slab —
    // the tallest container screen. When the two slabs plus the
    // inter-slab gap can't fit in the space above the HUD strip, shrink
    // the chest cells below the shared stride so both halves stay on
    // screen (fixed-stride slab dims are linear in stride).
    const UiLayoutInput in = ui_layout_input( state );
    if ( in.chest_slab_h > 0.0f && in.surv_slab_h > 0.0f ) {
        const UiSurvPin pin = ui_layout_surv_pin( in );
        const float headroom = in.screen_h - in.surv_slab_h - pin.strip_h - pin.pin_gap;
        // Reserve the 0.1-stride slab gap, the backdrop's 0.2-stride top
        // pad, and a 0.15-stride edge margin; the second slab overlaps the
        // first by its cell border (chest_cell_offset).
        const float fit = ( headroom - 0.45f * stride + in.chest_cell_offset ) / ( 2.0f * in.chest_slab_h );
        if ( fit < 1.0f ) {
            const float chest_stride = stride * fmaxf( 0.3f, fit );
            for ( InventoryRenderer *r : { &state.ui.chest.inventory_renderer, &state.ui.chest.inventory_renderer2 } ) {
                r->options.fixed_cell_stride = chest_stride;
                r->compute_layout( w, h );
            }
        }
    }
}

// Adopts the layout pass's rects for the container panels: positions each
// slab and rebuilds its background/icons. Runs at resize and whenever a
// container screen toggles (the crafting table's open moves the output
// panel between the 2x2 and 3x3 groups without a resize).
void repgame_apply_ui_layout( RepGameState &state ) {
    const UiLayoutRects &r = state.ui.layout.rects( );
    const auto place = []( InventoryRenderer &panel, const UiRect &rect, const InventorySlot *slots ) {
        panel.set_items_pos( static_cast<int>( lroundf( rect.left ) ), static_cast<int>( lroundf( rect.bottom ) ) );
        panel.rebuild( slots );
    };

    // The renderer rebuilds icons from a slots pointer; use the live chest
    // contents when one is open, an empty chest otherwise. A paired chest
    // draws its left half on the upper slab (chest_items2) and the right
    // half on the lower slab directly above the player inventory.
    static const ChestContents empty_chest;
    const ChestContents *chest_contents = &empty_chest;
    if ( state.ui.chest.open ) {
        if ( const ChestContents *live = state.world.get_chest_contents( state.ui.chest.pos ) ) {
            chest_contents = live;
        }
    }
    place( state.ui.chest.inventory_renderer, state.ui.chest.paired ? r.chest_items2 : r.chest_items, chest_contents->slots );
    const ChestContents *chest_contents2 = &empty_chest;
    if ( state.ui.chest.paired ) {
        if ( const ChestContents *live = state.world.get_chest_contents( state.ui.chest.pos2 ) ) {
            chest_contents2 = live;
        }
    }
    place( state.ui.chest.inventory_renderer2, state.ui.chest.paired ? r.chest_items : r.chest_items2, chest_contents2->slots );

    // Both crafting grids adopt their slabs (only the active dim draws);
    // the shared output panel joins the active group.
    place( state.ui.crafting.grid2, r.crafting_grid2, state.ui.crafting.slots );
    place( state.ui.crafting.grid3, r.crafting_grid3, state.ui.crafting.slots );
    place( state.ui.crafting.output, state.ui.crafting.table_open ? r.crafting_out3 : r.crafting_out2, &state.ui.crafting.output_slot );

    // The armor column: renderer slot 0 is the bottom cell, so the
    // ArmorSlot order (head first) runs bottom-up — reverse it.
    InventorySlot armor_rev[ ARMOR_SLOT_COUNT ];
    for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
        armor_rev[ i ] = state.armor[ ARMOR_SLOT_COUNT - 1 - i ];
    }
    place( state.ui.armor.inventory_renderer, r.armor_items, armor_rev );
    memcpy( state.ui.armor.drawn, armor_rev, sizeof( armor_rev ) );

    // Furnace panels: live contents when open, empty furnace otherwise.
    static const FurnaceContents empty_furnace;
    const FurnaceContents *contents = &empty_furnace;
    if ( state.ui.furnace.open ) {
        if ( const FurnaceContents *live = state.world.get_furnace_contents( state.ui.furnace.pos ) ) {
            contents = live;
        }
    }
    place( state.ui.furnace.input, r.furnace_input, &contents->slots[ FURNACE_SLOT_INPUT ] );
    place( state.ui.furnace.fuel, r.furnace_fuel, &contents->slots[ FURNACE_SLOT_FUEL ] );
    place( state.ui.furnace.output, r.furnace_output, &contents->slots[ FURNACE_SLOT_OUTPUT ] );

    // Hopper panel: live contents when open, empty otherwise.
    static const HopperContents empty_hopper;
    const HopperContents *hopper_contents = &empty_hopper;
    if ( state.ui.hopper.open ) {
        if ( const HopperContents *live = state.world.get_hopper_contents( state.ui.hopper.pos ) ) {
            hopper_contents = live;
        }
    }
    place( state.ui.hopper.inventory_renderer, r.hopper_items, hopper_contents->slots );
}

