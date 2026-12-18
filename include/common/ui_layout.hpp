#pragma once

#include <stdint.h>

#include "common/sign.hpp" // SIGN_LINES

// Screen-space UI layout: one Clay pass produces every rect the draw and
// input code reads, replacing per-caller position re-derivation (the
// source of panel/HUD overlap regressions). Pure geometry — no GL — so
// rep_tests can exercise it across screen sizes.
//
// Clay works top-left origin, y-down, in pixels; every rect handed out
// here is converted to RepGame's centered-origin, y-up UI space (the same
// space UIOverlayInstance::screen_x/screen_y live in). The conversion is
// centralized in ui_layout.cpp so draw code never mixes conventions.

struct Clay_Context;
class FontRenderer;

// Selected-item label pixel size — the layout pass reserves a slot this
// tall (label_h is its cap height) and game_render draws the label at it.
constexpr float UI_ITEM_LABEL_SIZE = 22.0f;
// The font's native 13px raster: pause-menu text draws at integer
// multiples (button labels kx, the title (k+1)x) so it stays pixel-crisp.
constexpr float UI_TEXT_BASE_SIZE = 13.0f;
// Pause-menu row capacity — PauseMenu::MAX_ROWS aliases this (one value
// owns the row array size in UiLayoutRects and the Line buffers).
constexpr int UI_LAYOUT_MAX_ROWS = 24;

// One axis-aligned rect in centered, y-up UI pixels.
struct UiRect {
    float left = 0;
    float bottom = 0;
    float width = 0;
    float height = 0;

    float top( ) const {
        return this->bottom + this->height;
    }
    float right( ) const {
        return this->left + this->width;
    }
    float center_x( ) const {
        return this->left + this->width * 0.5f;
    }
    float center_y( ) const {
        return this->bottom + this->height * 0.5f;
    }
    bool contains( float x, float y ) const {
        return x >= this->left && x < this->right( ) && y >= this->bottom && y < this->top( );
    }
};

// Everything one layout pass needs, kept POD so tests can build it
// without a RepGameState (ui_layout_input fills it from live state).
struct UiLayoutInput {
    float screen_w = 0;
    float screen_h = 0;
    // Hotbar items-slab size in px and its cell stride — the stride that
    // sizes the vitals icons and inter-element gaps.
    float hotbar_slab_w = 0;
    float hotbar_slab_h = 0;
    float cell_stride = 0;
    // How far the hotbar selection frame pokes past the items slab's top
    // and bottom edges — the strip adds it to the gap above so the frame
    // never clips there.
    float sel_overhang = 0;
    // The hotbar slab's drawn bevel ring past its items rect — the strip
    // reserves it below (the bar's shadow) so the drawn slab edge sits on
    // the screen bottom; the frame's extra overhang hangs off-screen.
    float hotbar_bevel = 0;
    // Cap height of the selected-item label at its drawn size.
    float label_h = 0;
    // Survival inventory items-slab size (from its compute_layout).
    float surv_slab_w = 0;
    float surv_slab_h = 0;
    // Survival cell stride — the shared grid the container screens draw
    // their cells at (fixed_cell_stride panels).
    float surv_stride = 0;
    // Container-screen slab sizes measured off each panel's
    // InventoryRenderer items rect (stride*dim + border) — read, never
    // re-derived here, so the border math stays renderer-owned.
    float chest_slab_w = 0;
    float chest_slab_h = 0;
    // The chest slab's inner cell border (renderer cell offset): the
    // second double-chest slab overlaps the first by this much so the
    // seam between halves matches the inter-row dividers.
    float chest_cell_offset = 0;
    // Square slabs at the survival stride: the 2x2/3x3 crafting grids and
    // output cell, and the furnace cells (input/output/fuel are all 1x1).
    float craft_grid2_slab = 0;
    float craft_grid3_slab = 0;
    float craft_out_slab = 0;
    float furnace_slab = 0;
    // Hopper's 5x1 items slab at the survival stride.
    float hopper_slab_w = 0;
    float hopper_slab_h = 0;
    // The survival screen's armor column (1x4 slab at the survival stride)
    // and the paperdoll preview viewport beside it.
    float armor_slab_w = 0;
    float armor_slab_h = 0;
    float armor_doll_w = 0;
    float armor_doll_h = 0;
    // Creative palette: items slab, the (undrawn) panel bounds the search
    // bar anchors to, and the cell stride that sizes the search bar.
    float creative_slab_w = 0;
    float creative_slab_h = 0;
    float creative_panel_w = 0;
    float creative_panel_h = 0;
    float creative_stride = 0;
    // Bevel ring thickness — how far the drawn slab edge reaches below
    // the items rect's bottom.
    float creative_bevel = 0;
    // Lowest y (centered coords) the creative panel bottom may sit at —
    // its bottom_reserved_percent floor.
    float creative_floor = 0;
    // Pause-menu content variant: the death screen collapses to
    // Respawn + Exit under "You died!" (ignores pause_page).
    bool pause_dead = false;
    // PauseMenu::PAGE_* the rows are laid out for. The panel width is
    // measured over every page's lines so page switches never resize it.
    int pause_page = 0;
    // The on-screen touch controls are up (input.touch_ui): the chat
    // console hangs from the top band right of the Sneak/Chat buttons
    // instead of above the HUD strip — the soft keyboard covers the
    // bottom half while typing.
    bool touch_ui = false;
};

// The survival slab's vertical pin, solved from the input alone: the HUD
// strip height, the dead space under the inventory group, and the
// creative panel's bottom edge (the pin's other candidate). compute()
// places the group with these; the container sizing code uses
// strip_h + pin_gap to fit the stacked chest slabs above the slab.
struct UiSurvPin {
    float strip_h = 0;
    float pin_gap = 0;
    float creative_bottom = 0;
    // in.creative_floor raised so the creative panel's bottom edge can
    // never cover the item label floating above the hotbar.
    float creative_floor = 0;
};
UiSurvPin ui_layout_surv_pin( const UiLayoutInput &in );

// Named regions draw/input code reads instead of re-deriving positions.
struct UiLayoutRects {
    // Hotbar items slab (slot cells, border and all).
    UiRect hotbar;
    // Hearts/bubbles strip; always reserved so panel pins survive a
    // game-mode toggle without a resize, drawn only in survival.
    UiRect vitals;
    // Armor-icon row directly above vitals; always reserved like vitals,
    // drawn only in survival while any armor piece is equipped.
    UiRect armor_bar;
    // Reservation slot for the selected-item name — its bottom edge is
    // the text baseline in survival.
    UiRect item_label;
    // Creative-mode position for the same label (snug above the hotbar;
    // there is no hearts row to sit over).
    UiRect item_label_low;
    // Whole bottom HUD strip including top headroom: inventory panels pin
    // their bottom edge to hud_strip.top().
    UiRect hud_strip;

    // Survival inventory items slab — bottom edge at the higher of the
    // creative panel's bottom or the HUD strip top (matching the old
    // surv_pin rule), horizontally centered. Container screens stack
    // above it inside the same group.
    UiRect survival_items;
    // Creative palette window bounds (not drawn — the search bar anchors
    // to its top edge and its bottom edge feeds the survival pin).
    UiRect creative_panel;
    // Creative palette items slab, bottom-anchored in the panel.
    UiRect creative_items;
    // Creative search bar, floating above the panel's top edge.
    UiRect search_box;

    // Container screens, all floating above the survival slab (every
    // rect is always computed — the draw pass decides which screen is
    // actually open, so nothing needs a relayout on open/close).
    // Chest: one 9x3 slab directly above the player inventory; a double
    // chest stacks a second slab (its left half's slots) on top.
    UiRect chest_items;
    UiRect chest_items2;
    // Crafting: the 2x2 and 3x3 variants side by side — grid, the
    // one-stride arrow gap, the output cell. The 2x2 (survival screen)
    // row carries the armor column + paperdoll preview on its left.
    UiRect crafting_grid2, crafting_out2, crafting_gap2;
    UiRect crafting_grid3, crafting_out3, crafting_gap3;
    // Survival screen armor column (1x4, head on top) and the paperdoll
    // preview viewport between it and the 2x2 crafting grid.
    UiRect armor_items;
    UiRect armor_doll;
    // Furnace: input + output on the top row (furnace_mid is the text
    // gap between them), fuel centered below.
    UiRect furnace_input, furnace_mid, furnace_output, furnace_fuel;
    // Hopper: one 5x1 items slab, bottom edge pinned like the chest's.
    UiRect hopper_items;
    // Window backdrops: each container screen draws two frames — the
    // shared surv_backdrop hugging the survival slab, plus the screen's
    // own rect hugging its floating panel group — each padded by the
    // same 0.2-stride frame on every edge, so the window reads uniform
    // even where the upper group is narrower than the survival slab.
    // chest_backdrop2 is the paired (54-slot) variant covering both
    // chest slabs. creative_backdrop frames the palette slab.
    UiRect surv_backdrop;
    UiRect chest_backdrop;
    UiRect chest_backdrop2;
    UiRect crafting_backdrop2, crafting_backdrop3;
    UiRect furnace_backdrop;
    UiRect hopper_backdrop;
    UiRect creative_backdrop;

    // Pause menu (modal, centered; always laid out, drawn/hit-tested only
    // while open). pause_rows[i] is the full-width band of line i;
    // PauseMenu::split_row subdivides it into equal button cells.
    UiRect pause_panel;
    // Title band (one cap-height tall); its bottom edge is the baseline.
    UiRect pause_title;
    UiRect pause_rows[ UI_LAYOUT_MAX_ROWS ];
    int pause_row_count = 0;
    // Inter-row/cell gap and the fit-solved integer text scale: button
    // labels draw at 13*pause_k px, the title at 13*(pause_k+1).
    float pause_gap = 0;
    int pause_k = 0;

    // Sign editor (modal text capture, centered; always laid out, drawn
    // only while ui.sign_edit.open). sign_lines[i] is the field band of
    // line i; sign_hint the "Enter/Esc" footer band. sign_k shares the
    // pause menu's fit-solved text scale.
    UiRect sign_panel;
    UiRect sign_title;
    UiRect sign_lines[ SIGN_LINES ];
    UiRect sign_hint;
    int sign_k = 0;

    // Chat console: the scrollback region (chat_lines rows tall) stacked
    // directly over the input bar — left-anchored above the HUD strip,
    // or on touch layouts top-anchored right of the Sneak/Chat buttons.
    // Always laid out; drawn only where the draw pass allows it. chat_k
    // is the integer text scale (rows draw at 13*chat_k px).
    UiRect chat_log;
    UiRect chat_input;
    int chat_lines = 0;
    int chat_k = 0;

    // The MCP agent badge: one status line at the top-left edge
    // (docs/mcp.md). Always laid out; drawn only while the socket is on
    // and the menu is closed.
    UiRect ai_status;

    // Touch controls (UIOverlayView port; drawn/hit-tested only while
    // input.touch_ui and the menu is closed — always laid out). Buttons
    // are squares of side r where r = min(w/4, h/2)/2; the joystick is a
    // 2r square.
    UiRect touch_joystick, touch_jump, touch_sneak, touch_menu, touch_chat;
    UiRect touch_break, touch_pick, touch_place, touch_inventory;
    // Inventory-open variants: Close at the inventory button's spot,
    // and the creative page arrows in the side margins beside the
    // creative panel.
    UiRect touch_inv_close, touch_page_prev, touch_page_next;

    // Bitmask of UiOverflow — which screens exceeded the viewport this
    // pass. Overflow is possible (a window can be smaller than a screen
    // needs) but inspectable: the draw code still runs, and tests/debug
    // runs can assert it is 0 at supported sizes.
    unsigned overflow = 0;
};

// Viewport-overflow flags reported in UiLayoutRects::overflow.
enum UiOverflow : unsigned {
    UI_OVERFLOW_NONE = 0,
    UI_OVERFLOW_HUD = 1u << 0,
    UI_OVERFLOW_SURVIVAL = 1u << 1,
    UI_OVERFLOW_CREATIVE = 1u << 2,
    UI_OVERFLOW_CHEST = 1u << 3,
    UI_OVERFLOW_CRAFTING2 = 1u << 4,
    UI_OVERFLOW_CRAFTING3 = 1u << 5,
    UI_OVERFLOW_FURNACE = 1u << 6,
    UI_OVERFLOW_PAUSE = 1u << 7,
    UI_OVERFLOW_SIGN = 1u << 8,
    UI_OVERFLOW_CHAT = 1u << 9,
    UI_OVERFLOW_TOUCH = 1u << 10,
    UI_OVERFLOW_ARMOR = 1u << 11,
    UI_OVERFLOW_HOPPER = 1u << 12,
};

// 16:9-normalized height basis shared by UI sizing: the UI stays a
// constant fraction of screen width on displays wider than 16:9, so
// controls don't shrink on ultrawide phones.
inline float ui_layout_height_basis( float w, float h ) {
    const float basis = w * ( 9.0f / 16.0f );
    return h > basis ? h : basis;
}

class UiLayout {
  public:
    // Allocates the Clay arena/context and binds `font` as the
    // MeasureText callback used by CLAY_TEXT elements.
    void init( FontRenderer &font );
    void destroy( );
    // Runs the layout pass and refreshes rects(). No GL state touched.
    void compute( const UiLayoutInput &in );
    const UiLayoutRects &rects( ) const {
        return this->rects_;
    }

  private:
    // Fills rects_.overflow and warns (once per newly-overflowing screen)
    // when emitted rects escape the viewport or overlap their siblings.
    // strip_h is the precomputed HUD-strip height the pin math assumed —
    // validated against the measured strip since it duplicates the
    // declared children's sum.
    void validate( const UiLayoutInput &in, float strip_h );
    void *arena_mem = nullptr;
    Clay_Context *context = nullptr;
    // Kept for content measurement during layout (worst-case labels etc.).
    FontRenderer *font_ = nullptr;
    UiLayoutRects rects_;
    // Last pass's overflow mask — warnings log only on newly-set bits so
    // a window drag doesn't spam one line per resize event.
    unsigned last_overflow_ = 0;
    uint64_t last_overlap_ = 0;
};

struct RepGameState;
// Builds the UiLayoutInput for the current frame's state (reads the
// hotbar renderer's slab metrics + font metrics).
UiLayoutInput ui_layout_input( const RepGameState &state );
