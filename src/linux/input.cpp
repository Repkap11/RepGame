#include "common/RepGame.hpp"
#include "common/constants_render.hpp"

// SDL3 renamed KMOD_CTRL/KMOD_SHIFT to SDL_KMOD_CTRL/SDL_KMOD_SHIFT.
// WASM still uses SDL2 which only has the old names. Provide compat
// for SDL2 (SDL3 already defines SDL_KMOD_CTRL/SDL_KMOD_SHIFT).
#ifndef SDL_KMOD_CTRL
#define SDL_KMOD_CTRL KMOD_CTRL
#endif
#ifndef SDL_KMOD_SHIFT
#define SDL_KMOD_SHIFT KMOD_SHIFT
#endif

static bool front, back, left, right, up, down;

void Input::processMovement( ) {
    float angleH = 0;
    int sizeH = 0;
    int jumpPressed = false;
    int sneakPressed = false;

    if ( front ) {
        sizeH = 1;
        if ( left && !right ) {
            angleH -= 45;
        }
        if ( right && !left ) {
            angleH += 45;
        }
        if ( !right && !left ) {
        }
    }
    if ( back ) {
        sizeH = 1;
        if ( left && !right ) {
            angleH -= 135;
        }
        if ( right && !left ) {
            angleH += 135;
        }
        if ( !right && !left ) {
            angleH += 180;
        }
    }
    if ( !front && !back ) {
        if ( left && !right ) {
            sizeH = 1;
            angleH -= 90;
        }
        if ( right && !left ) {
            sizeH = 1;
            angleH += 90;
        }
    }
    if ( up ) {
        jumpPressed = true;
    }
    if ( down && !this->inventory_open ) {
        sneakPressed = true;
    }
    this->movement.angleH = angleH;
    this->movement.jumpPressed = jumpPressed;
    this->movement.sneakPressed = sneakPressed;
    this->movement.sizeH = sizeH;
}

void Input::mouseInput( const int button, const int state ) {
    this->shift_held = ( SDL_GetModState( ) & SDL_KMOD_SHIFT ) != 0;
    switch ( button ) {
        case SDL_BUTTON_LEFT:
            if ( !state && !this->mouse.buttons.left ) {
                this->mouse.buttons.left_press_count++;
            }
            this->mouse.buttons.left = !state;
            this->mouse.buttons.left_click_handled = state;
            this->mouse.buttons.left_pressed_in_ui = !state && ( this->inventory_open || this->menu_open || this->text_input_active );
            // pr_debug( "Left Click %d", !state );
            break;
        case SDL_BUTTON_RIGHT:
            if ( !state && !this->mouse.buttons.right ) {
                this->mouse.buttons.right_press_count++;
            }
            this->mouse.buttons.right = !state;
            this->mouse.buttons.right_click_handled = state;
            this->mouse.buttons.right_pressed_in_ui = !state && ( this->inventory_open || this->menu_open || this->text_input_active );
            // pr_debug( "Right Click %d", !state );
            break;
        case SDL_BUTTON_MIDDLE:
            if ( !state && !this->mouse.buttons.middle ) {
                this->mouse.buttons.middle_press_count++;
            }
            this->mouse.buttons.middle = !state;
            this->mouse.buttons.middle_click_handled = state;
            this->mouse.buttons.middle_pressed_in_ui = !state && ( this->inventory_open || this->menu_open || this->text_input_active );
            // pr_debug( "Middle Click %d", !state );
            break;

            pr_debug( "Other mouse %d", button );
        default:
            break;
    }
}
void Input::mouseWheel( const int x_delta, const int y_delta ) {
    this->mouse.currentPosition.wheel_counts += y_delta;
}

void Input::keysInput( const SDL_Keycode key, const bool pressed ) {

    this->shift_held = ( SDL_GetModState( ) & SDL_KMOD_SHIFT ) != 0;
    this->ctrl_held = ( SDL_GetModState( ) & SDL_KMOD_CTRL ) != 0;

    // While the pause menu is up only these keys do anything; every other
    // press (including SDL key-repeat, which arrives as pressed) is
    // swallowed. Releases still fall through so the held-key flags stay
    // consistent.
    if ( pressed && this->menu_open ) {
        if ( key == SDLK_ESCAPE ) {
#if !defined( REPGAME_WASM )
            // Browsers never let Escape acquire pointer lock (it grants no
            // user activation), so on WASM the menu closes via Resume only.
            this->onMenuClicked( );
#endif
        } else if ( key == 'e' || key == 'i' ) {
            // The inventory key also resumes (on WASM it's the only key that
            // can, since it grants the activation pointer lock needs).
            this->onMenuClicked( );
        } else if ( key == SDLK_F1 ) {
            this->ui_hidden = !this->ui_hidden;
        } else if ( key == SDLK_F12 ) {
            this->screenshot_requested = true;
        } else if ( key == 'c' && this->ctrl_held ) {
            this->exitGame = true;
        }
        return;
    }

    // While the sign editor owns text capture every press is consumed:
    // printable characters arrive through SDL text events (textInput), and
    // the keys below queue counters for the sign-edit tick. Unlike
    // search_focused this also swallows Escape (commit+close) and the
    // arrows (line navigation) instead of letting them open the menu or
    // move the player. Releases fall through so held-key flags stay
    // consistent.
    if ( pressed && this->text_input_active ) {
        if ( key == SDLK_BACKSPACE ) {
            this->text_backspaces++;
        } else if ( key == SDLK_RETURN || key == SDLK_KP_ENTER ) {
            this->text_enters++;
        } else if ( key == SDLK_UP ) {
            this->text_ups++;
        } else if ( key == SDLK_DOWN ) {
            this->text_downs++;
        } else if ( key == SDLK_LEFT ) {
            this->text_lefts++;
        } else if ( key == SDLK_RIGHT ) {
            this->text_rights++;
        } else if ( key == SDLK_HOME ) {
            this->text_homes++;
        } else if ( key == SDLK_END ) {
            this->text_ends++;
        } else if ( key == SDLK_DELETE ) {
            this->text_deletes++;
        } else if ( key == SDLK_TAB ) {
            this->text_tabs++;
        } else if ( key == SDLK_ESCAPE ) {
            this->text_escape = true;
        }
        return;
    }

    // While the creative search box is focused every press is text input:
    // printable ASCII queues for the filter, Backspace deletes, Enter and
    // Escape close the box. The inventory tick drains the pending edits.
    // Releases fall through so held-key flags stay consistent.
    if ( pressed && this->search_focused ) {
        if ( key == SDLK_BACKSPACE ) {
            if ( this->search_backspaces < ( int )sizeof( this->search_chars ) ) {
                this->search_backspaces++;
            }
        } else if ( key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_ESCAPE ) {
            // Esc/Enter close the box. 'f' must stay a typed character —
            // closing on it would make names like "furnace" unsearchable.
            this->search_close = true;
        } else if ( key >= ' ' && key <= '~' && this->search_chars_len < ( int )sizeof( this->search_chars ) ) {
            this->search_chars[ this->search_chars_len++ ] = ( char )key;
        }
        return;
    }

    switch ( key ) {
        case 'q':
            // Down edge only: the release and OS key-repeat (pressed while
            // already held) must not arm a throw. Held repeats are
            // tick-rate-limited via drop_item_delay instead.
            if ( pressed && !this->drop_item_held ) {
                this->drop_item = true;
            }
            this->drop_item_held = pressed;
            break;
        case SDLK_ESCAPE: // escape
            if ( pressed ) {
#if defined( REPGAME_WASM )
                // Same reason as above: Escape can't re-lock the pointer, so
                // from the inventory it goes to the pause menu, not gameplay.
                this->inventory_open = false;
#endif
                this->onMenuClicked( );
            }
            break;

        case 'w':
        case 'o':
        case SDLK_UP:

            front = pressed;

            break;

        case 'a':
        case 'k':
        case SDLK_LEFT:

            left = pressed;

            break;

        case 's':
        case 'l':
        case SDLK_DOWN:

            back = pressed;

            break;

        case 'd':
        case ';':
        case SDLK_RIGHT:

            right = pressed;

            break;

        case 'p':
            this->player_sprinting = pressed;
            break;

        case ' ':
            if ( pressed ) {
                up = true;
            } else {
                up = false;
            }

            break;

        case '\'':
        case SDLK_LSHIFT:
        case SDLK_RSHIFT:
            down = pressed;

            break;

        case 'f':
            if ( pressed ) {
                if ( this->inventory_open ) {
                    // The tick flips search_focused only when the creative
                    // palette is actually showing; otherwise this is a no-op.
                    this->search_toggle = true;
                } else {
                    this->player_flying = !this->player_flying;
                }
            }
            break;
        case 'c':
            if ( pressed ) {
                if ( SDL_GetModState( ) & SDL_KMOD_CTRL ) {
                    // ctrl-c exits
                    this->exitGame = true;
                } else {
                    this->no_clip = !this->no_clip;
                }
            }
            break;
        case 'm':
            if ( pressed ) {
                this->debug_mode = !this->debug_mode;
            }
            break;
        case 'v':
            if ( pressed ) {
                this->toggle_vsync = true;
            }
            break;
        case 'g':
            if ( pressed ) {
                this->toggle_imgui = true;
            }
            break;
        case 'n':
            if ( pressed ) {
                this->spawn_mob = true;
            }
            break;
        case 't':
        case SDLK_TAB:
            // Down edge only, and never from inside the inventory — the
            // chat tick turns the request into an open (or refuses it).
            if ( pressed && !this->inventory_open ) {
                this->chat_open_request = 1;
            }
            break;
        case SDLK_SLASH:
            if ( pressed && !this->inventory_open ) {
                this->chat_open_request = 2;
            }
            break;
        case 'i':
        case 'e':
            if ( pressed ) {
                this->inventory_open = !this->inventory_open;
            }
            break;
        case 'r':
            if ( pressed ) {
                this->worldDrawQuality = world_draw_quality_step( this->worldDrawQuality, ( SDL_GetModState( ) & SDL_KMOD_SHIFT ) ? -1 : 1 );
            }
            break;
#ifdef REPGAME_WASM
        case SDLK_BACKQUOTE:
#else
        case SDLK_GRAVE:
#endif
            if ( pressed ) {
                this->toggle_game_mode = true;
            }
            break;
        case SDLK_F1:
            if ( pressed ) {
                this->ui_hidden = !this->ui_hidden;
            }
            break;
#ifndef REPGAME_WASM
        case SDLK_F5:
            if ( pressed && !this->inventory_open ) {
                this->camera_mode = static_cast<CameraMode>( ( this->camera_mode + 1 ) % CAMERA_MODE_COUNT );
            }
            break;
#endif
        case SDLK_F12:
            if ( pressed ) {
                this->screenshot_requested = true;
            }
            break;
        case SDLK_PAGEUP:
            if ( pressed ) {
                // Key-repeat events keep nudging while held. Shift = 6 hours.
                this->time_skip_hours += this->shift_held ? 6 : 1;
            }
            break;
        case SDLK_PAGEDOWN:
            if ( pressed ) {
                this->time_skip_hours -= this->shift_held ? 6 : 1;
            }
            break;
        case SDLK_EQUALS:
        case SDLK_KP_PLUS:
            // '+' is shift+'=' on a US layout, so the unshifted code covers it.
            if ( pressed && this->render_distance < RENDER_RADIUS_MAX ) {
                this->render_distance++;
            }
            break;
        case SDLK_MINUS:
        case SDLK_KP_MINUS:
            if ( pressed && this->render_distance > 1 ) {
                this->render_distance--;
            }
            break;
        case SDLK_0:
        case SDLK_KP_0:
            if ( pressed ) {
                this->render_distance = RENDER_RADIUS_DEFAULT;
            }
            break;

        default:
            if ( pressed ) {
                pr_debug( "Got Unhandled Key Down: %d", key );

            } else {
                pr_debug( "Got Unhandled Key Up: %d", key );
            }
            break;
    }
    processMovement( );
}

void Input::text_input_begin( ) {
    this->text_input_active = true;
    this->text_chars_len = 0;
    this->text_backspaces = 0;
    this->text_enters = 0;
    this->text_ups = 0;
    this->text_downs = 0;
    this->text_lefts = 0;
    this->text_rights = 0;
    this->text_homes = 0;
    this->text_ends = 0;
    this->text_deletes = 0;
    this->text_tabs = 0;
    this->text_escape = false;
    // Drop held keys so a key held across the open doesn't keep the player
    // moving while the editor is up.
    front = back = left = right = up = down = false;
    this->drop_item_held = false;
    this->player_sprinting = false;
    this->processMovement( );
}

void Input::text_input_end( ) {
    this->text_input_active = false;
}

void Input::onMenuClicked( ) {
    if ( this->inventory_open ) {
        this->inventory_open = false;
    } else if ( this->menu_open && this->menu_page != PauseMenu::PAGE_MAIN ) {
        // Esc/back on a sub-page steps back to the main page first.
        this->menu_page = PauseMenu::PAGE_MAIN;
    } else {
        this->menu_open = !this->menu_open;
        if ( this->menu_open ) {
            this->menu_page = PauseMenu::PAGE_MAIN;
            // Drop held keys so a key held across the open doesn't keep the
            // player moving while the menu is up.
            front = back = left = right = up = down = false;
            this->drop_item_held = false;
            this->player_sprinting = false;
            this->processMovement( );
        }
    }
}

void Input::lookMove( const float x, const float y ) {
    // pr_debug( "Using location %d %d", x, y );
    this->mouse.currentPosition.x += x;
    this->mouse.currentPosition.y += y;
}

void Input::mousePosition( const int x, const int y ) {
    this->mouse.absPosition.x = x;
    this->mouse.absPosition.y = y;
}
