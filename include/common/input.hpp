#pragma once

#include <cstdint>

#include "common/world_draw_quality.hpp"
#if defined( REPGAME_LINUX ) || defined( REPGAME_WINDOWS ) || defined( REPGAME_WASM )
#include "common/RepGameSDL2.hpp" // SDL_Keycode (keysInput)
#endif

// The "Shadows" pause-menu setting: SMOOTH uploads the raw chamfer light
// field; SMOOTHER applies the air-gated 3x3x3 upload-time blur (light_upload.cpp).
// REPGAME_LIGHT_SMOOTH overrides it when set.
enum ShadowQuality { SHADOW_SMOOTH = 0, SHADOW_SMOOTHER = 1, SHADOW_QUALITY_LAST };

// Third-person camera mode (F5 / the pause-menu "Camera" button on desktop;
// capture mode and scripts set it too): FIRST renders from the eye, BACK is a
// boom behind the player along the look line, FRONT faces the player.
// Persisted as player.dat's camera_mode (docs/persistence.md).
enum CameraMode : uint8_t { CAMERA_FIRST = 0, CAMERA_BACK, CAMERA_FRONT, CAMERA_MODE_COUNT };

static inline const char *camera_mode_name( const CameraMode mode ) {
    switch ( mode ) {
        case CAMERA_BACK:
            return "Back";
        case CAMERA_FRONT:
            return "Front";
        default:
            return "First";
    }
}

class Input {
    void processMovement( );

  public:
    struct {
        float sizeH;
        float angleH;
        bool jumpPressed;
        bool sneakPressed;
    } movement;
    struct {
        struct {
            int left;
            int right;
            int middle;
            bool left_click_handled;
            bool right_click_handled;
            bool middle_click_handled;
            // Where each held press began: set to inventory_open on the down
            // edge, cleared on the up edge. World actions (mine/place/pick)
            // ignore presses that began over the UI, and inventory clicks
            // ignore presses that began in the world.
            bool left_pressed_in_ui;
            bool right_pressed_in_ui;
            bool middle_pressed_in_ui;
            // Monotonic press edges observed by platform mouse events. MCP
            // agents use these because a short click can begin and end
            // between their much slower polling samples.
            uint32_t left_press_count = 0;
            uint32_t right_press_count = 0;
            uint32_t middle_press_count = 0;
        } buttons;
        struct {
            float x;
            float y;
            int wheel_counts;
        } currentPosition;
        struct {
            float x;
            float y;
            int wheel_counts;
        } previousPosition;
        struct {
            int x;
            int y;
        } absPosition;
        // Exponential look smoothing (MOUSE_SMOOTHING_MS): pending_* holds raw
        // look motion not yet applied to the camera; last_look_us timestamps
        // the last apply so dt tracks the variable call rate (frame + tick).
        float smoothing_ms;
        float pending_dx;
        float pending_dy;
        long long last_look_us;
    } mouse;
    bool exitGame;
    int click_delay_left;
    int click_delay_right;
    int click_delay_middle;
    bool debug_mode;
    bool inventory_open;
    // Pause menu open (Escape / Android menu button). Releases the pointer
    // like inventory_open and routes clicks to PauseMenu::hitTest.
    bool menu_open;
    // Pause-menu sub-page (PauseMenu::PAGE_*; int so input.hpp stays free
    // of the pause_menu include). Esc/back on a sub-page returns to MAIN;
    // opening the menu or dying resets it.
    int menu_page = 0;
    // Pause-menu "Music"/"Sound Effects" volumes, percent 0..100. Source
    // of truth for the player.dat keys — the audio module only mirrors
    // them into its gains. Defaults come from REPGAME_MUSIC_VOLUME /
    // REPGAME_SFX_VOLUME; a saved value wins.
    int music_volume_pct = 50;
    int sfx_volume_pct = 100;
    bool player_flying;
    bool player_sprinting;
    bool no_clip;
    // Third-person camera mode, cycled by F5 / the pause-menu button /
    // `camera` script verb; saved in player.dat. effective_camera_mode overrides it
    // for VR (always FIRST) and capture mode (REPGAME_CAPTURE_CAMERA).
    CameraMode camera_mode = CAMERA_FIRST;
    WorldDrawQuality worldDrawQuality;
    ShadowQuality shadow_quality = SHADOW_SMOOTHER;
    // "Spawn Marks" pause-menu toggle: shader overlay outlining top faces
    // whose spawn cell fails the night hostile-spawn light test. While on it
    // also forces the raw (unsmoothed) light upload — light_spawn_overlay in
    // light_upload.cpp. Saved in player.dat; REPGAME_SPAWN_OVERLAY forces on.
    bool spawn_overlay = false;
    // Active horizontal render distance in chunks [1, RENDER_RADIUS_MAX];
    // adjusted live with =/- (numpad +/- too), applied to ChunkLoader each
    // frame. CHUNK_RADIUS_* remains the compiled-in torus capacity.
    int render_distance;
    // Armed on the Q down edge; consumed by the inventory tick to throw one
    // item (Ctrl: the whole stack). The release must not arm it.
    bool drop_item;
    // Q's physical held state, tracked separately so OS key-repeat (which
    // arrives as pressed while held) can't re-arm drop_item. Held repeats
    // instead fire through drop_item_delay at a fixed tick rate.
    bool drop_item_held;
    // Ticks until the next held-Q repeat throw may fire.
    int drop_item_delay;
    // Ctrl modifier state, sampled like shift_held — Ctrl+Q throws the whole
    // selected stack instead of one item.
    bool ctrl_held;
    bool screenshot_requested;
    bool toggle_game_mode;
    // Set by the 'v' key; consumed by the SDL frame loop to flip
    // SDL_GL_SetSwapInterval (hardware vsync) at runtime.
    bool toggle_vsync;
    // Set by the 'g' key; consumed by imgui_overlay_draw to show/hide the
    // debug overlay at runtime.
    bool toggle_imgui;
    // F1 toggle: hides the whole HUD layer in draw_ui_pass (hotbar, vitals,
    // crosshair, chat, held item, inventory panels, touch controls) for
    // screenshots. The ImGui overlay and the modal screens (pause menu,
    // sign editor) still draw.
    bool ui_hidden = false;
    // Set by the 'n' key (debug); consumed by RepGame::tick to spawn a mob
    // in front of the player.
    bool spawn_mob;
    bool shift_held;
    // Accumulated PageUp/PageDown time-of-day nudges (in day-fraction steps);
    // consumed by RepGame each frame and applied to world_time.
    int time_skip_hours;
    // Set by touch platforms when the screen is tapped. Consumed once per tick:
    // acts as a click at absPosition when the inventory is open, or a hotbar
    // slot tap-select when it is closed.
    bool screen_tap_pending;
    // Enables the on-screen touch controls (TouchControls): set at init on
    // Android, from JS on WASM, and toggled by the pause menu / `touchui`
    // rep-dbg verb elsewhere.
    bool touch_ui = false;
    // Creative-inventory search box: the 'f' down-edge while the inventory
    // is open arms search_toggle, which the inventory tick turns into a
    // search_focused flip (only when the creative palette is actually
    // showing). While search_focused, keypresses are text input — the
    // buffers below queue the edits for the tick to apply to
    // CreativeInventory's query.
    bool search_toggle;
    bool search_focused;
    char search_chars[ 32 ];
    int search_chars_len;
    int search_backspaces;
    bool search_close;
    // Modal text capture: while text_input_active the platform loop
    // runs SDL text input and every printable key goes to text_chars for
    // the sign-edit / chat tick to drain — raw key presses don't reach
    // movement keys or the world.
    bool text_input_active = false;
    char text_chars[ 128 ];
    int text_chars_len = 0;
    int text_backspaces = 0;
    int text_enters = 0;
    int text_ups = 0;     // Up arrow: move to the previous line
    int text_downs = 0;   // Down arrow: move to the next line
    int text_lefts = 0;   // Left arrow: move the cursor left (chat only)
    int text_rights = 0;  // Right arrow: move the cursor right (chat only)
    int text_homes = 0;   // Home: cursor to line start (chat only)
    int text_ends = 0;    // End: cursor to line end (chat only)
    int text_deletes = 0; // Delete: erase the char at the cursor (chat only)
    int text_tabs = 0;    // Tab: chat command completion (sign editor ignores it)
    bool text_escape = false;
    // Armed on the chat-open key down edge ('t'/Tab = 1, '/' = 2 for a
    // slash-prefilled box) or a tap on the touch Chat button; the chat
    // tick consumes it — opening the box, or toggling it closed when the
    // button is tapped while the box is already up. Down edge only so
    // key-repeat can't reopen the box after Escape.
    int chat_open_request = 0;

#if defined( REPGAME_LINUX ) || defined( REPGAME_WINDOWS ) || defined( REPGAME_WASM )
    void mouseInput( int button, int state );
    void set_enable_mouse( bool enable );
    void keysInput( const SDL_Keycode key, const bool pressed );
    void mouseWheel( const int x_delta, const int y_delta );
    void mousePosition( int x, int y );
#endif
    // Touch-path input (shared input_touch.cpp): driven by the C++ touch
    // controls on every platform — Android JNI and WASM forward to it.
    void positionHMove( float sizeH, float angleH );
    void setJumpPressed( int jumpPressed );
    void setButtonState( int left, int middle, int right );
    void onInventoryClicked( );
    // Text event payload (UTF-8) from the platform — SDL text events, the
    // WASM hidden <input>, or Android's IME InputConnection; queues the
    // printable-ASCII bytes into text_chars.
    void textInput( const char *utf8 );
    // Enter/leave modal text capture. begin clears held movement keys so a
    // key held across the open doesn't keep the player moving. VR has no
    // text editing, so that build never calls these.
    void text_input_begin( );
    void text_input_end( );
    // Escape (desktop) / Menu button (Android): closes the inventory if it's
    // open, otherwise toggles the pause menu.
    void onMenuClicked( );
    // Android back / WASM history-back: abandons an open text capture or
    // search box first, otherwise behaves like Menu/Escape.
    void backPressed( );
    void lookMove( float x, float y );
};