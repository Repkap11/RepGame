// The Clay-backed UI layout pass: HUD-strip + pause-menu rect geometry
// across aspect ratios. Runs without GL — the FontRenderer here is
// uninit'd, so text measures as zero (deterministic) and only the
// panel/row structure is asserted, not label widths.

#include "test_util.hpp"
#include "common/font_renderer.hpp"
#include "common/ui_layout.hpp"
#include "common/pause_menu.hpp"

static int check_strip( UiLayout &layout, const char *name, float w, float h, float slab_w, float stride, unsigned want_overflow, bool check_positions = true, bool touch_ui = false ) {
    int failures = 0;
    UiLayoutInput in;
    in.screen_w = w;
    in.screen_h = h;
    in.touch_ui = touch_ui;
    in.hotbar_slab_w = slab_w;
    in.hotbar_slab_h = stride + 5.0f;
    in.cell_stride = stride;
    in.sel_overhang = 4.0f;
    in.hotbar_bevel = 3.0f;
    in.label_h = 18.0f;
    // Inventory slabs mirror compute_layout's outputs: survival is a 9x3
    // grid at its own stride; the creative palette is screen-fraction
    // sized with a 0.1*basis bottom reservation and a height-limited
    // (0.75*panel) items slab.
    in.surv_slab_w = 9.1f * stride;
    in.surv_slab_h = 3.1f * stride;
    in.surv_stride = stride;
    // Container slab dims mirror what the panels' measured items rects
    // produce (stride*dim + a 0.1-stride border).
    in.chest_slab_w = 9.1f * stride;
    in.chest_slab_h = 3.1f * stride;
    in.chest_cell_offset = 0.1f * stride;
    in.craft_grid2_slab = 2.1f * stride;
    in.craft_grid3_slab = 3.1f * stride;
    in.craft_out_slab = 1.1f * stride;
    in.furnace_slab = 1.1f * stride;
    in.hopper_slab_w = 5.1f * stride;
    in.hopper_slab_h = 1.1f * stride;
    // Survival screen: 1x4 armor column at the survival stride plus the
    // ~3-cell paperdoll viewport matching its height, capped to keep
    // the centred armor|doll|grid|out band onscreen (mirrors
    // compute_layout).
    in.armor_slab_w = 1.1f * stride;
    in.armor_slab_h = 4.1f * stride;
    const float doll_room = w - ( in.craft_grid2_slab + stride + in.craft_out_slab ) -
                            in.armor_slab_w - 0.75f * stride - 20.0f;
    in.armor_doll_w = fmaxf( stride, fminf( 3.0f * stride, doll_room ) );
    in.armor_doll_h = in.armor_slab_h;
    in.creative_slab_w = fminf( w * 0.7f, 720.0f );
    in.creative_panel_w = w * 0.75f;
    const float basis = fmaxf( h, w * ( 9.0f / 16.0f ) );
    in.creative_panel_h = fminf( 0.75f * basis, h );
    in.creative_slab_h = fminf( 6.1f * 60.0f, 0.75f * in.creative_panel_h );
    in.creative_stride = in.creative_slab_h / 6.1f;
    in.creative_bevel = 3.0f;
    in.creative_floor = -h * 0.5f + 0.1f * basis + 6.0f;
    layout.compute( in );
    const UiLayoutRects &r = layout.rects( );

    const float s = in.cell_stride;
    const float eps = 0.01f;
    auto near_to = [ & ]( const char *what, float got, float want ) {
        const bool ok = fabsf( got - want ) <= eps;
        pr_test( "  %-58s got=%-9.3f want=%-9.3f  %s", what, got, want, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };
    auto is_true = [ & ]( const char *what, bool ok ) {
        pr_test( "  %-58s %s", what, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };

    char what[ 128 ];
    snprintf( what, sizeof( what ), "%s: overflow mask (want %#x)", name, want_overflow );
    near_to( what, static_cast<float>( r.overflow ), static_cast<float>( want_overflow ) );
    if ( !check_positions ) {
        // Degenerate sizes: Clay clamps/repositions rather than centers —
        // only the overflow flags and rect finiteness are meaningful.
        for ( const UiRect *q : { &r.hotbar, &r.survival_items, &r.chest_items, &r.pause_panel } ) {
            is_true( "extreme: rects finite", std::isfinite( q->left ) && std::isfinite( q->bottom ) && std::isfinite( q->width ) && std::isfinite( q->height ) );
        }
        return failures;
    }
    // The slab rides its shadow: the drawn bevel ring below the items
    // rect lands flush at the screen bottom.
    snprintf( what, sizeof( what ), "%s: hotbar slab over its shadow", name );
    near_to( what, r.hotbar.bottom, -h * 0.5f + in.hotbar_bevel );
    snprintf( what, sizeof( what ), "%s: hotbar slab centered", name );
    near_to( what, r.hotbar.left, -in.hotbar_slab_w * 0.5f );
    snprintf( what, sizeof( what ), "%s: vitals row clears frame + gap", name );
    near_to( what, r.vitals.bottom, r.hotbar.top( ) + in.sel_overhang + 0.08f * s );
    snprintf( what, sizeof( what ), "%s: vitals icon height = 1/3 stride", name );
    near_to( what, r.vitals.height, s / 3.0f );
    snprintf( what, sizeof( what ), "%s: vitals spans the slab", name );
    near_to( what, r.vitals.left, r.hotbar.left );
    // The armor bar is an always-reserved icon row directly above the
    // hearts; the item label floats over it with the same gap.
    snprintf( what, sizeof( what ), "%s: armor bar over vitals", name );
    near_to( what, r.armor_bar.bottom, r.vitals.top( ) );
    snprintf( what, sizeof( what ), "%s: armor bar icon height = 1/3 stride", name );
    near_to( what, r.armor_bar.height, s / 3.0f );
    snprintf( what, sizeof( what ), "%s: armor bar spans the slab", name );
    near_to( what, r.armor_bar.left, r.hotbar.left );
    snprintf( what, sizeof( what ), "%s: label baseline over armor bar + gap", name );
    near_to( what, r.item_label.bottom, r.armor_bar.top( ) + 0.08f * s );
    snprintf( what, sizeof( what ), "%s: creative label hugs the hotbar", name );
    near_to( what, r.item_label_low.bottom, r.hotbar.top( ) + in.sel_overhang + 0.08f * s );
    snprintf( what, sizeof( what ), "%s: strip top clears the label + pad", name );
    near_to( what, r.hud_strip.top( ), r.item_label.top( ) + 0.3f * s );

    snprintf( what, sizeof( what ), "%s: hotbar under vitals", name );
    is_true( what, r.hotbar.top( ) <= r.vitals.bottom + eps );
    snprintf( what, sizeof( what ), "%s: vitals under label", name );
    is_true( what, r.vitals.top( ) <= r.item_label.bottom + eps );
    snprintf( what, sizeof( what ), "%s: strip inside viewport", name );
    is_true( what, r.hud_strip.bottom >= -h * 0.5f - eps && r.hud_strip.left >= -w * 0.5f - eps && r.hud_strip.right( ) <= w * 0.5f + eps );

    // Chat console: the scrollback stacked over the input bar, at least
    // three visible rows. Off touch it's left-anchored above the HUD
    // strip; on touch it hangs from the top edge right of the Sneak/Chat
    // buttons (the IME covers the bottom half).
    if ( touch_ui ) {
        const float touch_r = fminf( w * 0.25f, h * 0.5f ) * 0.5f;
        const float touch_gap = touch_r * 0.04f;
        snprintf( what, sizeof( what ), "%s: chat log top-anchored", name );
        near_to( what, r.chat_log.top( ), h * 0.5f - 8.0f );
        snprintf( what, sizeof( what ), "%s: chat log right of Sneak/Chat buttons", name );
        near_to( what, r.chat_log.left, -w * 0.5f + touch_r + 8.0f );
        snprintf( what, sizeof( what ), "%s: chat input under the log", name );
        near_to( what, r.chat_input.top( ), r.chat_log.bottom - 8.0f );
        snprintf( what, sizeof( what ), "%s: chat log matches input width", name );
        near_to( what, r.chat_log.left, r.chat_input.left );
        near_to( what, r.chat_log.width, r.chat_input.width );
        snprintf( what, sizeof( what ), "%s: chat clears the Menu button", name );
        is_true( what, r.chat_log.right( ) <= -touch_r * 0.5f - touch_gap + eps );
        snprintf( what, sizeof( what ), "%s: chat column in the upper half", name );
        is_true( what, r.chat_input.bottom > 0.0f );
    } else {
        snprintf( what, sizeof( what ), "%s: chat input left-anchored", name );
        near_to( what, r.chat_input.left, -w * 0.5f + 8.0f );
        snprintf( what, sizeof( what ), "%s: chat input above HUD strip", name );
        near_to( what, r.chat_input.bottom, r.hud_strip.top( ) + 8.0f );
        snprintf( what, sizeof( what ), "%s: chat log above input bar", name );
        near_to( what, r.chat_log.bottom, r.chat_input.top( ) + 8.0f );
        snprintf( what, sizeof( what ), "%s: chat log matches input width", name );
        near_to( what, r.chat_log.left, r.chat_input.left );
        near_to( what, r.chat_log.width, r.chat_input.width );
    }
    snprintf( what, sizeof( what ), "%s: chat shows 3+ lines", name );
    is_true( what, r.chat_lines >= 3 );
    snprintf( what, sizeof( what ), "%s: chat log height = lines*row", name );
    is_true( what, r.chat_log.height >= 3.0f * UI_TEXT_BASE_SIZE && r.chat_log.top( ) <= h * 0.5f + eps );
    snprintf( what, sizeof( what ), "%s: no chat overflow", name );
    is_true( what, ( r.overflow & UI_OVERFLOW_CHAT ) == 0 );

    // The MCP agent badge: one badge row pitch (1.6x cap height —
    // descenders/outline get leading) tucked under the top-right edge at
    // the console's pad (top-left is the debug overlay); wrapped rows
    // stack at the same pitch.
    snprintf( what, sizeof( what ), "%s: ai_status top-right anchored", name );
    near_to( what, r.ai_status.right( ), w * 0.5f - 8.0f );
    near_to( what, r.ai_status.top( ), h * 0.5f - 8.0f );
    snprintf( what, sizeof( what ), "%s: ai_status is one badge row pitch", name );
    near_to( what, r.ai_status.height, 1.6f * in.label_h );

    // Inventory panels: the survival slab pins to the higher of the
    // creative panel's bottom or the HUD strip's top; the palette is
    // centered + floor-lifted with the search bar above it.
    snprintf( what, sizeof( what ), "%s: survival slab centered", name );
    near_to( what, r.survival_items.left, -in.surv_slab_w * 0.5f );
    snprintf( what, sizeof( what ), "%s: creative panel centered", name );
    near_to( what, r.creative_panel.left, -in.creative_panel_w * 0.5f );
    snprintf( what, sizeof( what ), "%s: creative panel bottom = center+floor", name );
    const float label_top = -in.screen_h * 0.5f + in.hotbar_bevel + in.hotbar_slab_h + in.sel_overhang + 0.08f * s + in.label_h;
    const float label_floor = label_top + in.creative_bevel + 0.08f * s;
    near_to( what, r.creative_panel.bottom, fmaxf( -in.creative_panel_h * 0.5f, fmaxf( in.creative_floor, label_floor ) ) );
    snprintf( what, sizeof( what ), "%s: creative drawn edge clears item label", name );
    is_true( what, r.creative_items.bottom - in.creative_bevel >= r.item_label_low.top( ) + 0.08f * s - eps );
    snprintf( what, sizeof( what ), "%s: creative slab hugs panel bottom", name );
    near_to( what, r.creative_items.bottom, r.creative_panel.bottom );
    snprintf( what, sizeof( what ), "%s: creative slab centered in panel", name );
    near_to( what, r.creative_items.center_x( ), r.creative_panel.center_x( ) );
    snprintf( what, sizeof( what ), "%s: survival pins above strip/creative", name );
    near_to( what, r.survival_items.bottom, fmaxf( r.creative_panel.bottom, r.hud_strip.top( ) ) );
    snprintf( what, sizeof( what ), "%s: search bar over slab top + gap", name );
    near_to( what, r.search_box.bottom, r.creative_items.top( ) + 0.15f * in.creative_stride );
    snprintf( what, sizeof( what ), "%s: search bar sized by stride", name );
    near_to( what, r.search_box.height, 0.55f * in.creative_stride );
    snprintf( what, sizeof( what ), "%s: search bar spans the panel", name );
    near_to( what, r.search_box.left, r.creative_panel.left );
    near_to( what, r.search_box.width, r.creative_panel.width );

    // Container screens float a stack_gap (0.4 stride) off the survival
    // slab's top edge, all drawn at the survival stride (slab =
    // stride*dim + 0.1*stride border).
    const float s2 = in.surv_stride;
    const float surv_top = r.survival_items.top( );
    snprintf( what, sizeof( what ), "%s: chest bottom pins above survival", name );
    near_to( what, r.chest_items.bottom, surv_top + 0.4f * s2 );
    snprintf( what, sizeof( what ), "%s: chest slab centered", name );
    near_to( what, r.chest_items.center_x( ), r.survival_items.center_x( ) );
    snprintf( what, sizeof( what ), "%s: chest slab is 9x3 at stride", name );
    near_to( what, r.chest_items.width, 9.1f * s2 );
    near_to( what, r.chest_items.height, 3.1f * s2 );
    // The double-chest variant stacks a second identical slab on the
    // first, overlapping its top cell border so the seam between halves
    // matches the row dividers (its left half fills the upper panel).
    snprintf( what, sizeof( what ), "%s: chest2 slab overlaps chest border", name );
    near_to( what, r.chest_items2.bottom, r.chest_items.top( ) - 0.1f * s2 );
    snprintf( what, sizeof( what ), "%s: chest2 slab mirrors chest", name );
    near_to( what, r.chest_items2.width, r.chest_items.width );
    near_to( what, r.chest_items2.height, r.chest_items.height );
    snprintf( what, sizeof( what ), "%s: chest2 slab centered", name );
    near_to( what, r.chest_items2.center_x( ), r.chest_items.center_x( ) );
    // Crafting rows: grid | 1-stride arrow gap | output. The 2x2 row's
    // floating armor column + doll hang off its left edge, so the whole
    // armor|doll|row span centres — not the bare row.
    for ( int dim = 2; dim <= 3; dim++ ) {
        const UiRect &g = dim == 2 ? r.crafting_grid2 : r.crafting_grid3;
        const UiRect &gap = dim == 2 ? r.crafting_gap2 : r.crafting_gap3;
        const UiRect &out = dim == 2 ? r.crafting_out2 : r.crafting_out3;
        const float group_w = ( dim + 0.1f ) * s2 + s2 + 1.1f * s2;
        const float overhang = dim == 2 ? in.armor_slab_w + lroundf( 0.15f * s2 ) + in.armor_doll_w + 0.6f * s2 : 0.0f;
        snprintf( what, sizeof( what ), "%s: crafting %dx%d row centered", name, dim, dim );
        near_to( what, g.left, -group_w * 0.5f + overhang * 0.5f );
        snprintf( what, sizeof( what ), "%s: crafting %dx%d row above survival", name, dim, dim );
        near_to( what, g.bottom, surv_top + 0.4f * s2 );
        snprintf( what, sizeof( what ), "%s: crafting %dx%d gap is one stride", name, dim, dim );
        near_to( what, gap.width, s2 );
        near_to( what, gap.left, g.right( ) );
        snprintf( what, sizeof( what ), "%s: crafting %dx%d output right of gap", name, dim, dim );
        near_to( what, out.left, gap.right( ) );
        snprintf( what, sizeof( what ), "%s: crafting %dx%d output centers on grid", name, dim, dim );
        near_to( what, out.center_y( ), g.center_y( ) );
    }
    // The armor column + paperdoll hang off the 2x2 row's left edge,
    // bottom-aligned (the 4-cell column rises above the grid like MC).
    snprintf( what, sizeof( what ), "%s: armor column bottom-aligned to grid", name );
    near_to( what, r.armor_items.bottom, r.crafting_grid2.bottom );
    snprintf( what, sizeof( what ), "%s: armor column rises above grid", name );
    is_true( what, r.armor_items.top( ) > r.crafting_grid2.top( ) + eps );
    snprintf( what, sizeof( what ), "%s: armor column clears the slab", name );
    is_true( what, r.armor_items.bottom > surv_top + eps );
    snprintf( what, sizeof( what ), "%s: paperdoll between column and grid", name );
    near_to( what, r.armor_doll.left, r.armor_items.right( ) + lroundf( 0.15f * s2 ) );
    snprintf( what, sizeof( what ), "%s: paperdoll left of the 2x2 grid", name );
    near_to( what, r.armor_doll.right( ), r.crafting_grid2.left - 0.6f * s2 );
    snprintf( what, sizeof( what ), "%s: paperdoll bottom-aligned to grid", name );
    near_to( what, r.armor_doll.bottom, r.crafting_grid2.bottom );
    snprintf( what, sizeof( what ), "%s: paperdoll matches column height", name );
    near_to( what, r.armor_doll.height, r.armor_items.height );
    snprintf( what, sizeof( what ), "%s: armor|doll|row span centred", name );
    near_to( what, r.armor_items.left, -r.crafting_out2.right( ) );
    // Furnace: input | mid | output row with fuel centered below, the
    // fuel cell's bottom at stack_gap like the other screens.
    snprintf( what, sizeof( what ), "%s: furnace fuel centered below", name );
    near_to( what, r.furnace_fuel.center_x( ), 0.0f );
    near_to( what, r.furnace_fuel.bottom, surv_top + 0.4f * s2 );
    snprintf( what, sizeof( what ), "%s: furnace in/out row above fuel", name );
    near_to( what, r.furnace_input.bottom, surv_top + 1.7f * s2 );
    near_to( what, r.furnace_output.bottom, surv_top + 1.7f * s2 );
    snprintf( what, sizeof( what ), "%s: furnace input/output mirrored", name );
    near_to( what, r.furnace_input.center_x( ), -1.45f * s2 );
    near_to( what, r.furnace_output.center_x( ), 1.45f * s2 );
    snprintf( what, sizeof( what ), "%s: furnace mid spans the gap", name );
    near_to( what, r.furnace_mid.left, r.furnace_input.right( ) );
    near_to( what, r.furnace_mid.right( ), r.furnace_output.left );
    // Hopper: one 5x1 slab pinned above the survival slab like the chest's.
    snprintf( what, sizeof( what ), "%s: hopper bottom pins above survival", name );
    near_to( what, r.hopper_items.bottom, surv_top + 0.4f * s2 );
    snprintf( what, sizeof( what ), "%s: hopper slab centered", name );
    near_to( what, r.hopper_items.center_x( ), r.survival_items.center_x( ) );
    snprintf( what, sizeof( what ), "%s: hopper slab is 5x1 at stride", name );
    near_to( what, r.hopper_items.width, 5.1f * s2 );
    near_to( what, r.hopper_items.height, 1.1f * s2 );
    // Backdrops: the shared survival-slab frame plus a per-screen frame
    // hugging the floating panel group, each padded by bpad on all edges.
    const float bp = 0.2f * s2 * ( 2.0f / 3.0f );
    snprintf( what, sizeof( what ), "%s: survival frame pads the slab", name );
    near_to( what, r.surv_backdrop.bottom, r.survival_items.bottom - bp );
    near_to( what, r.surv_backdrop.top( ), r.survival_items.top( ) + bp );
    near_to( what, r.surv_backdrop.left, r.survival_items.left - bp );
    near_to( what, r.surv_backdrop.right( ), r.survival_items.right( ) + bp );
    snprintf( what, sizeof( what ), "%s: chest frame pads the chest slab", name );
    near_to( what, r.chest_backdrop.bottom, r.chest_items.bottom - bp );
    near_to( what, r.chest_backdrop.top( ), r.chest_items.top( ) + bp );
    near_to( what, r.chest_backdrop.left, r.chest_items.left - bp );
    snprintf( what, sizeof( what ), "%s: chest2 frame tops the second slab", name );
    near_to( what, r.chest_backdrop2.bottom, r.chest_items.bottom - bp );
    near_to( what, r.chest_backdrop2.top( ), r.chest_items2.top( ) + bp );
    near_to( what, r.chest_backdrop2.left, r.chest_items.left - bp );
    snprintf( what, sizeof( what ), "%s: crafting3 frame tops grid, spans row", name );
    near_to( what, r.crafting_backdrop3.top( ), r.crafting_grid3.top( ) + bp );
    near_to( what, r.crafting_backdrop3.left, r.crafting_grid3.left - bp );
    near_to( what, r.crafting_backdrop3.right( ), r.crafting_out3.right( ) + bp );
    snprintf( what, sizeof( what ), "%s: furnace frame tops in/out row", name );
    near_to( what, r.furnace_backdrop.top( ), r.furnace_input.top( ) + bp );
    near_to( what, r.furnace_backdrop.left, r.furnace_input.left - bp );
    near_to( what, r.furnace_backdrop.right( ), r.furnace_output.right( ) + bp );
    snprintf( what, sizeof( what ), "%s: furnace frame covers fuel", name );
    is_true( what, r.furnace_backdrop.left <= r.furnace_fuel.left && r.furnace_backdrop.bottom <= r.furnace_fuel.bottom );
    snprintf( what, sizeof( what ), "%s: hopper frame pads the slab", name );
    near_to( what, r.hopper_backdrop.bottom, r.hopper_items.bottom - bp );
    near_to( what, r.hopper_backdrop.top( ), r.hopper_items.top( ) + bp );
    near_to( what, r.hopper_backdrop.left, r.hopper_items.left - bp );
    near_to( what, r.hopper_backdrop.right( ), r.hopper_items.right( ) + bp );

    // Touch controls: fixed screen positions — buttons are 4:3
    // (r wide, 0.75r tall), the joystick a 2r square. They may cover
    // the hotbar at narrow aspects (no lift fallback); they must not
    // overlap each other.
    const UiRect *gp[] = { &r.touch_joystick, &r.touch_jump, &r.touch_sneak, &r.touch_menu, &r.touch_chat,
                           &r.touch_break, &r.touch_pick, &r.touch_place, &r.touch_inventory };
    const char *gpn[] = { "joystick", "jump", "sneak", "menu", "chat", "break", "pick", "place", "inv" };
    const auto overlaps = []( const UiRect &a, const UiRect &b, float margin ) {
        return a.left < b.right( ) - margin && a.right( ) > b.left + margin &&
               a.bottom < b.top( ) - margin && a.top( ) > b.bottom + margin;
    };
    for ( int i = 0; i < 9; i++ ) {
        snprintf( what, sizeof( what ), "%s: touch %s inside viewport", name, gpn[ i ] );
        is_true( what, gp[ i ]->left >= -w * 0.5f - eps && gp[ i ]->right( ) <= w * 0.5f + eps &&
                       gp[ i ]->bottom >= -h * 0.5f - eps && gp[ i ]->top( ) <= h * 0.5f + eps );
        for ( int j = i + 1; j < 9; j++ ) {
            snprintf( what, sizeof( what ), "%s: touch %s/%s disjoint", name, gpn[ i ], gpn[ j ] );
            is_true( what, !overlaps( *gp[ i ], *gp[ j ], eps ) );
        }
    }
    const float touch_r = fminf( w * 0.25f, h * 0.5f ) * 0.5f;
    const float touch_bh = touch_r * 0.75f;
    const float touch_gap = touch_r * 0.04f;
    snprintf( what, sizeof( what ), "%s: touch joystick is 2r square", name );
    near_to( what, r.touch_joystick.width, 2.0f * touch_r );
    near_to( what, r.touch_joystick.height, 2.0f * touch_r );
    snprintf( what, sizeof( what ), "%s: touch joystick bottom-left", name );
    near_to( what, r.touch_joystick.bottom, -h * 0.5f );
    near_to( what, r.touch_joystick.left, -w * 0.5f );
    // Every other button is r wide, bh tall.
    const UiRect *btns[] = { &r.touch_jump, &r.touch_sneak, &r.touch_menu, &r.touch_chat,
                             &r.touch_break, &r.touch_pick, &r.touch_place, &r.touch_inventory,
                             &r.touch_inv_close };
    for ( int i = 0; i < 9; i++ ) {
        snprintf( what, sizeof( what ), "%s: touch button %d is r x 0.75r", name, i );
        near_to( what, btns[ i ]->width, touch_r );
        near_to( what, btns[ i ]->height, touch_bh );
    }
    // Top row: Jump/Sneak in the corners, Menu centered, Pick right of
    // Menu, Chat under Sneak (left edge).
    snprintf( what, sizeof( what ), "%s: touch jump top-right", name );
    near_to( what, r.touch_jump.right( ), w * 0.5f );
    near_to( what, r.touch_jump.top( ), h * 0.5f );
    snprintf( what, sizeof( what ), "%s: touch sneak top-left", name );
    near_to( what, r.touch_sneak.left, -w * 0.5f );
    near_to( what, r.touch_sneak.top( ), h * 0.5f );
    snprintf( what, sizeof( what ), "%s: touch pick right of menu", name );
    near_to( what, r.touch_pick.left, r.touch_menu.right( ) + touch_gap );
    snprintf( what, sizeof( what ), "%s: touch pick top-aligned with menu", name );
    near_to( what, r.touch_pick.top( ), r.touch_menu.top( ) );
    snprintf( what, sizeof( what ), "%s: touch chat under sneak", name );
    near_to( what, r.touch_chat.top( ), r.touch_sneak.bottom - touch_gap );
    snprintf( what, sizeof( what ), "%s: touch chat at left edge", name );
    near_to( what, r.touch_chat.left, -w * 0.5f );
    snprintf( what, sizeof( what ), "%s: touch inv above place", name );
    near_to( what, r.touch_inventory.bottom, r.touch_place.top( ) + touch_gap );
    snprintf( what, sizeof( what ), "%s: touch inv at right edge", name );
    near_to( what, r.touch_inventory.right( ), w * 0.5f );
    // Bottom-right: Break left of Place, both on the screen's bottom.
    snprintf( what, sizeof( what ), "%s: touch break left of place", name );
    near_to( what, r.touch_break.right( ), r.touch_place.left - touch_gap );
    snprintf( what, sizeof( what ), "%s: touch break bottom = screen bottom", name );
    near_to( what, r.touch_break.bottom, -h * 0.5f );
    snprintf( what, sizeof( what ), "%s: touch place bottom-right", name );
    near_to( what, r.touch_place.bottom, -h * 0.5f );
    near_to( what, r.touch_place.right( ), w * 0.5f );
    snprintf( what, sizeof( what ), "%s: touch close at inv spot", name );
    near_to( what, r.touch_inv_close.left, r.touch_inventory.left );
    near_to( what, r.touch_inv_close.bottom, r.touch_inventory.bottom );
    // The inventory-open set is pairwise disjoint: Close sits above
    // Place on the right edge, the page arrows share one y high enough
    // to clear it.
    const UiRect *is[] = { &r.touch_inv_close, &r.touch_page_prev, &r.touch_page_next };
    const char *isn[] = { "close", "prev", "next" };
    for ( int i = 0; i < 3; i++ ) {
        for ( int j = i + 1; j < 3; j++ ) {
            snprintf( what, sizeof( what ), "%s: touch inv-set %s/%s disjoint", name, isn[ i ], isn[ j ] );
            is_true( what, !overlaps( *is[ i ], *is[ j ], eps ) );
        }
    }
    // The inventory set vs the inventory panels: the page arrows must
    // not cover the creative palette; Close rides above Place on the
    // right edge, clear of the panels at every tested aspect (a sub-3px
    // edge graze at narrow aspects is inherent to the bounding-square
    // geometry the Java circles were drawn inside).
    snprintf( what, sizeof( what ), "%s: page prev/next clear creative", name );
    is_true( what, !overlaps( r.touch_page_prev, r.creative_panel, eps ) && !overlaps( r.touch_page_next, r.creative_panel, eps ) );
    snprintf( what, sizeof( what ), "%s: inventory close ~clears panels", name );
    is_true( what, !overlaps( r.touch_inv_close, r.creative_panel, 3.0f ) && !overlaps( r.touch_inv_close, r.survival_items, 3.0f ) );

    // Pause menu: floating centered panel of stacked rows.
    snprintf( what, sizeof( what ), "%s: pause panel centered", name );
    near_to( what, r.pause_panel.center_x( ), 0.0f );
    snprintf( what, sizeof( what ), "%s: pause panel vertically centered", name );
    near_to( what, r.pause_panel.center_y( ), 0.0f );
    snprintf( what, sizeof( what ), "%s: pause text scale sane", name );
    is_true( what, r.pause_k >= 1 );
    snprintf( what, sizeof( what ), "%s: pause rows laid out", name );
    is_true( what, r.pause_row_count > 0 && r.pause_row_count <= UI_LAYOUT_MAX_ROWS );
    snprintf( what, sizeof( what ), "%s: title above first row", name );
    is_true( what, r.pause_title.bottom >= r.pause_rows[ 0 ].top( ) - eps );
    for ( int i = 0; i < r.pause_row_count; i++ ) {
        snprintf( what, sizeof( what ), "%s: row %d inside panel", name, i );
        const UiRect &row = r.pause_rows[ i ];
        is_true( what, row.left >= r.pause_panel.left - eps && row.right( ) <= r.pause_panel.right( ) + eps &&
                       row.bottom >= r.pause_panel.bottom - eps && row.top( ) <= r.pause_panel.top( ) + eps );
        if ( i > 0 ) {
            snprintf( what, sizeof( what ), "%s: row %d below row %d", name, i, i - 1 );
            is_true( what, row.top( ) <= r.pause_rows[ i - 1 ].bottom + eps );
        }
    }

    // Pause sub-pages: every page lays out rows inside the same-width
    // panel (the pass measures worst labels across ALL pages, so a page
    // switch never resizes it) with no overflow at supported sizes.
    float main_w = r.pause_panel.width;
    for ( int p = 0; p < PauseMenu::NUM_PAGES; p++ ) {
        in.pause_page = p;
        layout.compute( in );
        const UiLayoutRects &pr = layout.rects( );
        snprintf( what, sizeof( what ), "%s: page %d rows laid out", name, p );
        is_true( what, pr.pause_row_count > 0 && pr.pause_row_count <= UI_LAYOUT_MAX_ROWS );
        snprintf( what, sizeof( what ), "%s: page %d same panel width", name, p );
        near_to( what, pr.pause_panel.width, main_w );
        for ( int i = 0; i < pr.pause_row_count; i++ ) {
            snprintf( what, sizeof( what ), "%s: page %d row %d inside panel", name, p, i );
            const UiRect &row = pr.pause_rows[ i ];
            is_true( what, row.left >= pr.pause_panel.left - eps && row.right( ) <= pr.pause_panel.right( ) + eps &&
                           row.bottom >= pr.pause_panel.bottom - eps && row.top( ) <= pr.pause_panel.top( ) + eps );
        }
        snprintf( what, sizeof( what ), "%s: page %d no pause overflow", name, p );
        is_true( what, ( pr.overflow & UI_OVERFLOW_PAUSE ) == 0 );
    }
    return failures;
}

int test_ui_layout( ) {
    UiLayout layout;
    FontRenderer font;
    layout.init( font );
    int failures = 0;
    // Slab dims mirror what InventoryRenderer::compute_layout produces:
    // the auto-fit stride shrinks so the slab always fits the screen.
    failures += check_strip( layout, "16:9", 1920.0f, 1080.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE );
    // Phone landscape + the Pixel's in-game resolution.
    failures += check_strip( layout, "phone", 2400.0f, 1080.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE );
    failures += check_strip( layout, "pixel", 1568.0f, 704.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE );
    failures += check_strip( layout, "21:9", 2560.0f, 1080.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE );
    failures += check_strip( layout, "32:9", 3840.0f, 1080.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE );
    failures += check_strip( layout, "9:16", 600.0f, 1080.0f, 460.0f, 50.0f, UI_OVERFLOW_NONE );
    // Touch layouts: the chat column moves to the top band, right of the
    // Sneak/Chat buttons and short of Menu — phone sizes and portrait.
    failures += check_strip( layout, "phone-touch", 2400.0f, 1080.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE, true, true );
    failures += check_strip( layout, "21:9-touch", 2560.0f, 1080.0f, 500.0f, 55.0f, UI_OVERFLOW_NONE, true, true );
    failures += check_strip( layout, "9:16-touch", 600.0f, 1080.0f, 460.0f, 50.0f, UI_OVERFLOW_NONE, true, true );
    // A 480x320 window fits the HUD + survival but not the tall screens
    // (every container backdrop tops out above the viewport).
    failures += check_strip( layout, "tiny", 480.0f, 320.0f, 360.0f, 40.0f,
                           UI_OVERFLOW_CHEST | UI_OVERFLOW_CRAFTING2 | UI_OVERFLOW_CRAFTING3 | UI_OVERFLOW_FURNACE |
                               UI_OVERFLOW_ARMOR );
    // 240x160 fits nothing — the creative screen's label floor pushes it
    // out of frame too; the chat scrollback tops out of the viewport as
    // well. The paged pause menu is short enough to still fit (pages
    // split the old 10-row list). Clay repositions rather than centers at
    // degenerate sizes, so only the mask is asserted. The touch set just
    // fits: the shorter 4:3 buttons stay inside even here.
    failures += check_strip( layout, "extreme", 240.0f, 160.0f, 360.0f, 40.0f,
                           UI_OVERFLOW_HUD | UI_OVERFLOW_SURVIVAL | UI_OVERFLOW_CREATIVE | UI_OVERFLOW_CHEST |
                               UI_OVERFLOW_CRAFTING2 | UI_OVERFLOW_CRAFTING3 | UI_OVERFLOW_FURNACE |
                               UI_OVERFLOW_CHAT | UI_OVERFLOW_ARMOR | UI_OVERFLOW_HOPPER,
                           false );

    // Every pause-menu control survived the sub-page split exactly once
    // across the non-dead pages (counted by row kind; the compile-time
    // buttons follow their platform's page).
    {
        int seen[ PauseMenu::NUM_BUTTONS ] = { };
        PauseMenu::Line lines[ PauseMenu::MAX_ROWS ];
        for ( int p = 0; p < PauseMenu::NUM_PAGES; p++ ) {
            const int n = PauseMenu::build_lines( false, p, lines, PauseMenu::MAX_ROWS );
            for ( int i = 0; i < n; i++ ) {
                for ( int j = 0; j < lines[ i ].count; j++ ) {
                    seen[ lines[ i ].kinds[ j ] ]++;
                }
            }
        }
        const int want[] = { PauseMenu::BUTTON_RESUME, PauseMenu::BUTTON_SHADOW, PauseMenu::BUTTON_RENDER_ROW,
                             PauseMenu::BUTTON_BRIGHT_ROW, PauseMenu::BUTTON_NIGHT_ROW, PauseMenu::BUTTON_TIME_ROW, PauseMenu::BUTTON_GAME_MODE,
                             PauseMenu::BUTTON_PEACEFUL, PauseMenu::BUTTON_FLYING, PauseMenu::BUTTON_DEBUG_VIEW,
                             PauseMenu::BUTTON_TOUCH, PauseMenu::BUTTON_CAMERA, PauseMenu::BUTTON_SPAWN_OVERLAY,
                             PauseMenu::BUTTON_EXIT, PauseMenu::BUTTON_PAGE_VIDEO, PauseMenu::BUTTON_PAGE_AUDIO,
                             PauseMenu::BUTTON_PAGE_GAME, PauseMenu::BUTTON_PAGE_DEBUG,
                             PauseMenu::BUTTON_MUSIC_ROW, PauseMenu::BUTTON_SFX_ROW };
        for ( int b : want ) {
            char what[ 96 ];
            snprintf( what, sizeof( what ), "pages: button %d on exactly one row", b );
            const bool ok = seen[ b ] == 1;
            pr_test( "  %-58s %s", what, ok ? "PASS" : "FAIL" );
            if ( !ok ) {
                failures++;
            }
        }
#if SUPPORTS_FRAME_BUFFER
        const bool gfx_ok = seen[ PauseMenu::BUTTON_GRAPHICS ] == 1;
#else
        const bool gfx_ok = seen[ PauseMenu::BUTTON_GRAPHICS ] == 0;
#endif
        pr_test( "  %-58s %s", "pages: graphics button follows platform", gfx_ok ? "PASS" : "FAIL" );
        if ( !gfx_ok ) {
            failures++;
        }
#if SUPPORTS_IMGUI_OVERLAY
        const bool imgui_ok = seen[ PauseMenu::BUTTON_IMGUI ] == 1;
#else
        const bool imgui_ok = seen[ PauseMenu::BUTTON_IMGUI ] == 0;
#endif
        pr_test( "  %-58s %s", "pages: imgui button follows platform", imgui_ok ? "PASS" : "FAIL" );
        if ( !imgui_ok ) {
            failures++;
        }
        // BACK appears once per sub-page (4), never on MAIN.
        const int backs = seen[ PauseMenu::BUTTON_BACK ];
        const bool backs_ok = backs == PauseMenu::NUM_PAGES - 1;
        pr_test( "  %-58s %s", "pages: Back on every sub-page", backs_ok ? "PASS" : "FAIL" );
        if ( !backs_ok ) {
            failures++;
        }
    }

    // Death screen: the menu collapses to Respawn + Exit.
    {
        UiLayoutInput in;
        in.screen_w = 1920.0f;
        in.screen_h = 1080.0f;
        in.hotbar_slab_w = 500.0f;
        in.hotbar_slab_h = 60.0f;
        in.cell_stride = 55.0f;
        in.label_h = 18.0f;
        in.pause_dead = true;
        layout.compute( in );
        const bool ok = layout.rects( ).pause_row_count == 2;
        pr_test( "  %-58s %s", "dead: pause menu has 2 rows", ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    }
    layout.destroy( );
    return failures;
}
