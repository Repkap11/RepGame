#include <math.h>
#include <stdio.h>

#include "common/RepGame.hpp"
#include "common/light.hpp"
#include "common/pause_menu.hpp"
#include "common/ui_layout.hpp"
#include "common/ui_overlay_buffers.hpp"
#include "common/constants_render.hpp"

// Z order within the UI depth pass (larger screen_z wins; draw_ui_pass
// clears depth before the menu so these only order against each other).
#define ORDER_Z_MENU_PANEL 0.6f
#define ORDER_Z_MENU_BUTTON 0.7f

static const char *const quality_names[] = { "LOW", "MEDIUM", "HIGH", "X_HIGH" };

// The -/+ stepper rows (render distance, cave/night brightness, time of
// day, music/SFX volume) share the [-] [label] [+] layout; stepper_ids
// maps a row kind to its button ids.
struct StepperRowIds {
    int row;
    int minus;
    int reset;
    int plus;
};
static const StepperRowIds stepper_row_table[] = {
    { PauseMenu::BUTTON_RENDER_ROW, PauseMenu::BUTTON_RENDER_MINUS, PauseMenu::BUTTON_RENDER_RESET, PauseMenu::BUTTON_RENDER_PLUS },
    { PauseMenu::BUTTON_BRIGHT_ROW, PauseMenu::BUTTON_BRIGHT_MINUS, PauseMenu::BUTTON_BRIGHT_RESET, PauseMenu::BUTTON_BRIGHT_PLUS },
    { PauseMenu::BUTTON_NIGHT_ROW, PauseMenu::BUTTON_NIGHT_MINUS, PauseMenu::BUTTON_NIGHT_RESET, PauseMenu::BUTTON_NIGHT_PLUS },
    { PauseMenu::BUTTON_TIME_ROW, PauseMenu::BUTTON_TIME_MINUS, PauseMenu::BUTTON_TIME_RESET, PauseMenu::BUTTON_TIME_PLUS },
    { PauseMenu::BUTTON_MUSIC_ROW, PauseMenu::BUTTON_MUSIC_MINUS, PauseMenu::BUTTON_MUSIC_RESET, PauseMenu::BUTTON_MUSIC_PLUS },
    { PauseMenu::BUTTON_SFX_ROW, PauseMenu::BUTTON_SFX_MINUS, PauseMenu::BUTTON_SFX_RESET, PauseMenu::BUTTON_SFX_PLUS },
};

bool PauseMenu::is_stepper_row( const int button ) {
    for ( const StepperRowIds &row : stepper_row_table ) {
        if ( row.row == button ) {
            return true;
        }
    }
    return false;
}

void PauseMenu::stepper_ids( const int row_button, int &minus, int &reset, int &plus ) {
    for ( const StepperRowIds &row : stepper_row_table ) {
        if ( row.row == row_button ) {
            minus = row.minus;
            reset = row.reset;
            plus = row.plus;
            return;
        }
    }
    minus = reset = plus = BUTTON_NONE;
}

// Lines of one or two side-by-side buttons; the steppers are always
// alone on their line. Compile-time gaps leave a single-button line,
// which is just a full-width button.
int PauseMenu::build_lines( const bool dead, const int page, Line *lines, const int max_lines ) {
    int nl = 0;
    if ( dead ) {
        // Death screen: the RESUME button relabels to "Respawn" in draw();
        // everything else hides — settings mid-death would be weird.
        lines[ nl++ ] = Line{ { BUTTON_RESUME }, 1 };
        lines[ nl++ ] = Line{ { BUTTON_EXIT }, 1 };
        return nl;
    }
    switch ( page ) {
        case PAGE_VIDEO:
#if SUPPORTS_FRAME_BUFFER
            lines[ nl++ ] = Line{ { BUTTON_GRAPHICS, BUTTON_SHADOW }, 2 };
#else
            lines[ nl++ ] = Line{ { BUTTON_SHADOW }, 1 };
#endif
            lines[ nl++ ] = Line{ { BUTTON_RENDER_ROW }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_NIGHT_ROW }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_BRIGHT_ROW }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_CAMERA }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_BACK }, 1 };
            break;
        case PAGE_AUDIO:
            lines[ nl++ ] = Line{ { BUTTON_MUSIC_ROW }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_SFX_ROW }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_BACK }, 1 };
            break;
        case PAGE_GAME:
            lines[ nl++ ] = Line{ { BUTTON_GAME_MODE, BUTTON_PEACEFUL }, 2 };
            lines[ nl++ ] = Line{ { BUTTON_TIME_ROW }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_TOUCH }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_BACK }, 1 };
            break;
        case PAGE_DEBUG:
            lines[ nl++ ] = Line{ { BUTTON_FLYING, BUTTON_DEBUG_VIEW }, 2 };
#if SUPPORTS_IMGUI_OVERLAY
            lines[ nl++ ] = Line{ { BUTTON_IMGUI, BUTTON_SPAWN_OVERLAY }, 2 };
#else
            lines[ nl++ ] = Line{ { BUTTON_SPAWN_OVERLAY }, 1 };
#endif
            lines[ nl++ ] = Line{ { BUTTON_BACK }, 1 };
            break;
        case PAGE_MAIN:
        default:
            lines[ nl++ ] = Line{ { BUTTON_RESUME }, 1 };
            lines[ nl++ ] = Line{ { BUTTON_PAGE_VIDEO, BUTTON_PAGE_AUDIO }, 2 };
            lines[ nl++ ] = Line{ { BUTTON_PAGE_GAME, BUTTON_PAGE_DEBUG }, 2 };
            lines[ nl++ ] = Line{ { BUTTON_EXIT }, 1 };
            break;
    }
    return nl;
}

// Worst-case label per row kind; the panel width is derived from these,
// so labels can't overflow their buttons.
const char *PauseMenu::worst_label( const int button, const bool dead, char *buf, const size_t buf_size ) {
    switch ( button ) {
        case BUTTON_RESUME:
            return dead ? "Respawn" : "Resume";
        case BUTTON_GRAPHICS:
            return "Graphics: X_HIGH";
        case BUTTON_SHADOW:
            return "Shadows: Smoother (env)";
        case BUTTON_RENDER_ROW:
            snprintf( buf, buf_size, "Render Distance: %d", RENDER_RADIUS_MAX );
            return buf;
        case BUTTON_BRIGHT_ROW:
            return "Cave Brightness: 100% of Night";
        case BUTTON_NIGHT_ROW:
            return "Night Brightness: 100%";
        case BUTTON_TIME_ROW:
            return "Time of Day: 00:00";
        case BUTTON_DEBUG_VIEW:
            return "Block Debug View: Off";
        case BUTTON_GAME_MODE:
            return "Game Mode: Survival";
        case BUTTON_PEACEFUL:
            return "Mobs: Peaceful";
        case BUTTON_FLYING:
            return "Flying: Off";
        case BUTTON_IMGUI:
            return "Debug Overlay: Off";
        case BUTTON_TOUCH:
            return "Touch Controls: Off";
        case BUTTON_CAMERA:
            return "Camera: Front";
        case BUTTON_SPAWN_OVERLAY:
            return "Spawn Marks: Off";
        case BUTTON_EXIT:
            return "Exit Game";
        case BUTTON_PAGE_VIDEO:
            return "Video...";
        case BUTTON_PAGE_AUDIO:
            return "Audio...";
        case BUTTON_PAGE_GAME:
            return "Game...";
        case BUTTON_PAGE_DEBUG:
            return "Debug...";
        case BUTTON_BACK:
            return "Back";
        case BUTTON_MUSIC_ROW:
            return "Music: 100%";
        case BUTTON_SFX_ROW:
            return "Sound Effects: 100%";
        default:
            return "";
    }
}

// Splits a layout row into its cells with the same whole-pixel edges the
// old manual layout produced (lroundf'd x edges keep the gaps even).
int PauseMenu::split_row( const Line &line, const UiRect &row, const float gap, int ids[ 3 ], UiRect rects[ 3 ] ) {
    if ( line.count == 1 && is_stepper_row( line.kinds[ 0 ] ) ) {
        int minus, reset, plus;
        stepper_ids( line.kinds[ 0 ], minus, reset, plus );
        const float sq = row.height;
        const float mid_x = row.left + sq + gap;
        ids[ 0 ] = minus;
        rects[ 0 ] = UiRect{ row.left, row.bottom, sq, row.height };
        ids[ 1 ] = reset;
        rects[ 1 ] = UiRect{ mid_x, row.bottom, row.right( ) - sq - gap - mid_x, row.height };
        ids[ 2 ] = plus;
        rects[ 2 ] = UiRect{ row.right( ) - sq, row.bottom, sq, row.height };
        return 3;
    }
    const float cell_w = ( row.width - ( line.count - 1 ) * gap ) / line.count;
    for ( int j = 0; j < line.count; j++ ) {
        const float x = j == 0 ? row.left : lroundf( row.left + j * ( cell_w + gap ) );
        const float right = j == line.count - 1 ? row.right( ) : lroundf( x + cell_w );
        ids[ j ] = line.kinds[ j ];
        rects[ j ] = UiRect{ x, row.bottom, right - x, row.height };
    }
    return line.count;
}

void PauseMenu::init( const VertexBufferLayout &vbl_vertex, const VertexBufferLayout &vbl_instance ) {
    this->render_chain_quads.init( vbl_vertex, vbl_instance, vb_isometric_quad_inventory, VB_ISOMETRIC_QUAD_SIZE, ib_isometric_quad, IB_ISOMETRIC_QUAD_SIZE );
}

static UIOverlayInstance &add_quad( RenderChain<UIOverlayVertex, UIOverlayInstance> &chain, //
                                    float x, float y, float w, float h, float z,          //
                                    float r, float g, float b, float a ) {
    auto pair = chain.create_instance( );
    UIOverlayInstance &quad = pair.second;
    quad.screen_x = x;
    quad.screen_y = y;
    quad.screen_z = z;
    quad.width = w;
    quad.height = h;
    quad.is_block = 0;
    quad.is_isometric = 0;
    quad.tint[ 0 ] = r;
    quad.tint[ 1 ] = g;
    quad.tint[ 2 ] = b;
    quad.tint[ 3 ] = a;
    return quad;
}

void PauseMenu::set_dead( RepGameState &state, const bool dead ) {
    if ( this->dead_mode == dead ) {
        return;
    }
    this->dead_mode = dead;
    // Death drops any sub-page — the death screen ignores pages, and the
    // next live menu opens on MAIN.
    state.input.menu_page = PAGE_MAIN;
    // The row set and panel tint change — relayout immediately like a
    // resize. compute() is a no-op until the layout is initialized.
    state.ui.layout.compute( ui_layout_input( state ) );
}

void PauseMenu::sync_page( RepGameState &state ) {
    if ( this->page_ == state.input.menu_page ) {
        return;
    }
    this->page_ = state.input.menu_page;
    state.ui.layout.compute( ui_layout_input( state ) );
}

int PauseMenu::hitTest( RepGameState &state, const int abs_x, const int abs_y ) {
    this->sync_page( state );
    const UiLayoutRects &rects = state.ui.layout.rects( );
    // Mouse/tap coords are top-left origin, y down; the UI is center origin,
    // y up (see UIOverlay::draw_held_inventory_item).
    const float x = ( float )abs_x - state.screen.width * 0.5f;
    const float y = state.screen.height * 0.5f - ( float )abs_y;
    Line lines[ MAX_ROWS ];
    const int nl = build_lines( this->dead_mode, this->page_, lines, MAX_ROWS );
    const int nrows = nl < rects.pause_row_count ? nl : rects.pause_row_count;
    for ( int i = 0; i < nrows; i++ ) {
        int ids[ 3 ];
        UiRect cells[ 3 ];
        const int n = split_row( lines[ i ], rects.pause_rows[ i ], rects.pause_gap, ids, cells );
        for ( int j = 0; j < n; j++ ) {
            if ( cells[ j ].contains( x, y ) ) {
                return ids[ j ];
            }
        }
    }
    return BUTTON_NONE;
}

// The live label for a button id — the stepper reset buttons carry the
// row label, the -/+ cells their glyphs.
static void button_label( const int button, const bool dead, const RepGameState &state, char *buf, const size_t buf_size ) {
    switch ( button ) {
        case PauseMenu::BUTTON_RESUME:
            snprintf( buf, buf_size, "%s", dead ? "Respawn" : "Resume" );
            break;
        case PauseMenu::BUTTON_GRAPHICS:
            snprintf( buf, buf_size, "Graphics: %s", quality_names[ state.input.worldDrawQuality ] );
            break;
        case PauseMenu::BUTTON_SHADOW:
            // The Spawn Marks overlay forces the raw light upload; while it
            // does, "(marks)" says why instead of showing the stored pref.
            if ( light_spawn_overlay( ) ) {
                snprintf( buf, buf_size, "Shadows: Smooth (marks)" );
            } else {
                snprintf( buf, buf_size, "Shadows: %s%s", light_shadow_smooth( ) ? "Smoother" : "Smooth",
                          light_shadow_smooth_forced( ) ? " (env)" : "" );
            }
            break;
        case PauseMenu::BUTTON_RENDER_RESET:
            snprintf( buf, buf_size, "Render Distance: %d", state.input.render_distance );
            break;
        case PauseMenu::BUTTON_BRIGHT_RESET: {
            const ImGuiDebugVars &vars = imgui_overlay_get_imgui_debug_vars( );
            if ( vars.min_ambient_override >= 0.0f ) {
                snprintf( buf, buf_size, "Cave Brightness: %d%% (env)", ( int )lroundf( vars.min_ambient_override * 100.0f ) );
            } else {
                snprintf( buf, buf_size, "Cave Brightness: %d%% of Night", ( int )lroundf( vars.cave_ratio * 100.0f ) );
            }
            break;
        }
        case PauseMenu::BUTTON_NIGHT_RESET:
            snprintf( buf, buf_size, "Night Brightness: %d%%", ( int )lroundf( imgui_overlay_get_imgui_debug_vars( ).night_ambient * 100.0f ) );
            break;
        case PauseMenu::BUTTON_TIME_RESET: {
            // Same clock as the ImGui overlay: ticks within the day
            // mapped onto 24*60 minutes.
            const long time_of_day = state.world_time % DAY_LENGTH_TICKS;
            const int clock_minutes = static_cast<int>( time_of_day * 24 * 60 / DAY_LENGTH_TICKS );
            snprintf( buf, buf_size, "Time of Day: %02d:%02d", clock_minutes / 60, clock_minutes % 60 );
            break;
        }
        case PauseMenu::BUTTON_DEBUG_VIEW:
            snprintf( buf, buf_size, "Block Debug View: %s", state.input.debug_mode ? "On" : "Off" );
            break;
        case PauseMenu::BUTTON_GAME_MODE:
            snprintf( buf, buf_size, "Game Mode: %s", state.game_mode == GameMode_Creative ? "Creative" : "Survival" );
            break;
        case PauseMenu::BUTTON_PEACEFUL:
            snprintf( buf, buf_size, "Mobs: %s", state.peaceful ? "Peaceful" : "Hostile" );
            break;
        case PauseMenu::BUTTON_FLYING:
            snprintf( buf, buf_size, "Flying: %s", state.input.player_flying ? "On" : "Off" );
            break;
        case PauseMenu::BUTTON_IMGUI:
            snprintf( buf, buf_size, "Debug Overlay: %s", state.ui.imgui.shown ? "On" : "Off" );
            break;
        case PauseMenu::BUTTON_TOUCH:
            snprintf( buf, buf_size, "Touch Controls: %s", state.input.touch_ui ? "On" : "Off" );
            break;
        case PauseMenu::BUTTON_CAMERA:
            snprintf( buf, buf_size, "Camera: %s", camera_mode_name( state.input.camera_mode ) );
            break;
        case PauseMenu::BUTTON_SPAWN_OVERLAY:
            snprintf( buf, buf_size, "Spawn Marks: %s", state.input.spawn_overlay ? "On" : "Off" );
            break;
        case PauseMenu::BUTTON_EXIT:
            snprintf( buf, buf_size, "Exit Game" );
            break;
        case PauseMenu::BUTTON_PAGE_VIDEO:
            snprintf( buf, buf_size, "Video..." );
            break;
        case PauseMenu::BUTTON_PAGE_AUDIO:
            snprintf( buf, buf_size, "Audio..." );
            break;
        case PauseMenu::BUTTON_PAGE_GAME:
            snprintf( buf, buf_size, "Game..." );
            break;
        case PauseMenu::BUTTON_PAGE_DEBUG:
            snprintf( buf, buf_size, "Debug..." );
            break;
        case PauseMenu::BUTTON_BACK:
            snprintf( buf, buf_size, "Back" );
            break;
        case PauseMenu::BUTTON_MUSIC_RESET:
            snprintf( buf, buf_size, "Music: %d%%", state.input.music_volume_pct );
            break;
        case PauseMenu::BUTTON_SFX_RESET:
            snprintf( buf, buf_size, "Sound Effects: %d%%", state.input.sfx_volume_pct );
            break;
        case PauseMenu::BUTTON_RENDER_MINUS:
        case PauseMenu::BUTTON_BRIGHT_MINUS:
        case PauseMenu::BUTTON_NIGHT_MINUS:
        case PauseMenu::BUTTON_TIME_MINUS:
        case PauseMenu::BUTTON_MUSIC_MINUS:
        case PauseMenu::BUTTON_SFX_MINUS:
            snprintf( buf, buf_size, "-" );
            break;
        case PauseMenu::BUTTON_RENDER_PLUS:
        case PauseMenu::BUTTON_BRIGHT_PLUS:
        case PauseMenu::BUTTON_NIGHT_PLUS:
        case PauseMenu::BUTTON_TIME_PLUS:
        case PauseMenu::BUTTON_MUSIC_PLUS:
        case PauseMenu::BUTTON_SFX_PLUS:
            snprintf( buf, buf_size, "+" );
            break;
        default:
            buf[ 0 ] = '\0';
            break;
    }
}

// The title band's text: the death screen's "You died!", "Paused" on the
// main page, the section name on each sub-page.
static const char *menu_title( const bool dead, const int page ) {
    if ( dead ) {
        return "You died!";
    }
    switch ( page ) {
        case PauseMenu::PAGE_VIDEO:
            return "Video Settings";
        case PauseMenu::PAGE_AUDIO:
            return "Audio Settings";
        case PauseMenu::PAGE_GAME:
            return "Game Settings";
        case PauseMenu::PAGE_DEBUG:
            return "Debug";
        default:
            return "Paused";
    }
}

void PauseMenu::draw( const Renderer &renderer, Shader &shader, const Texture &blocksTexture, FontRenderer &font, const glm::mat4 &mvp, RepGameState &state ) {
    this->sync_page( state );
    const UiLayoutRects &rects = state.ui.layout.rects( );
    if ( rects.pause_row_count == 0 ) {
        return;
    }
    const float text_size = UI_TEXT_BASE_SIZE * rects.pause_k;
    const float title_size = UI_TEXT_BASE_SIZE * ( rects.pause_k + 1 );
    shader.set_uniform_mat4f( "u_MVP", mvp );
    shader.set_uniform1i_texture( "u_Texture", blocksTexture );
    shader.set_uniform1f( "u_HeldBlockLight", 1.0f );
    // The menu must cover everything else in the UI pass (hotbar, held item).
    glEnable( GL_DEPTH_TEST );
    glClear( GL_DEPTH_BUFFER_BIT );

    // Same pixel-bevel look and palette as the inventory/hotbar
    // (InventoryRenderer::beveled_quad), at the hotbar's bevel thickness:
    // the panel is the items slab's raised bevel, buttons use the slot
    // wells' grays with the bevel flipped so they stick out, brighten under
    // the pointer, and sink into a recessed well while the click is held.
    const float bevel = floorf( fmaxf( 1.0f, state.hotbar.inventory_renderer.getInvBevel( ) ) );
    // The death screen keeps its blood tint by scaling green/blue down.
    const float gb = this->dead_mode ? 0.45f : 1.0f;
    const auto beveled = [ & ]( const UiRect &r, float z, float outer, float mid, float inner ) {
        add_quad( this->render_chain_quads, r.left, r.bottom, r.width, r.height, z, outer, outer * gb, outer * gb, 1.0f );
        add_quad( this->render_chain_quads, r.left, r.bottom + bevel, r.width - bevel, r.height - bevel, z + 0.001f, mid, mid * gb, mid * gb, 1.0f );
        add_quad( this->render_chain_quads, r.left + bevel, r.bottom + bevel, r.width - 2.0f * bevel, r.height - 2.0f * bevel, z + 0.002f, inner, inner * gb, inner * gb, 1.0f );
    };

    this->render_chain_quads.clear( );
    const UiRect &panel = rects.pause_panel;
    beveled( panel, ORDER_Z_MENU_PANEL, 0.18f, 0.65f, 0.4f );

    Line lines[ MAX_ROWS ];
    const int nl = build_lines( this->dead_mode, this->page_, lines, MAX_ROWS );
    const int nrows = nl < rects.pause_row_count ? nl : rects.pause_row_count;
    const int hovered = this->hitTest( state, state.input.mouse.absPosition.x, state.input.mouse.absPosition.y );
    const bool pressed = state.input.mouse.buttons.left != 0;
    for ( int i = 0; i < nrows; i++ ) {
        int ids[ 3 ];
        UiRect cells[ 3 ];
        const int n = split_row( lines[ i ], rects.pause_rows[ i ], rects.pause_gap, ids, cells );
        for ( int j = 0; j < n; j++ ) {
            if ( ids[ j ] == hovered && pressed ) {
                beveled( cells[ j ], ORDER_Z_MENU_BUTTON, 0.7f, 0.12f, 0.35f );
            } else if ( ids[ j ] == hovered ) {
                beveled( cells[ j ], ORDER_Z_MENU_BUTTON, 0.15f, 0.85f, 0.5f );
            } else {
                beveled( cells[ j ], ORDER_Z_MENU_BUTTON, 0.12f, 0.7f, 0.35f );
            }
        }
    }
    this->render_chain_quads.draw( renderer, shader );

    const float white[ 4 ] = { 1.0f, 1.0f, 1.0f, 1.0f };
    char buf[ 64 ];

    // Title baseline sits on the band's bottom edge: 'd' tops touch the
    // band top so the padding reads even on both sides.
    const char *title = menu_title( this->dead_mode, this->page_ );
    font.text_append( title, panel.center_x( ) - font.getTextWidth( title, title_size ) / 2.0f, rects.pause_title.bottom, title_size, white );

    // Center by cap height so the capital letters sit symmetric in the
    // button (FontRenderer snaps the baseline to the pixel grid itself).
    for ( int i = 0; i < nrows; i++ ) {
        int ids[ 3 ];
        UiRect cells[ 3 ];
        const int n = split_row( lines[ i ], rects.pause_rows[ i ], rects.pause_gap, ids, cells );
        for ( int j = 0; j < n; j++ ) {
            button_label( ids[ j ], this->dead_mode, state, buf, sizeof( buf ) );
            if ( buf[ 0 ] == '\0' ) {
                continue;
            }
            const float baseline = cells[ j ].center_y( ) - font.getCapHeight( text_size ) / 2.0f;
            font.text_append( buf, cells[ j ].center_x( ) - font.getTextWidth( buf, text_size ) / 2.0f, baseline, text_size, white );
        }
    }
    showErrors( );
}

void PauseMenu::cleanup( ) {
    this->render_chain_quads.clear( );
}
