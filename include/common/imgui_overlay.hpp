#pragma once

typedef struct {
    // Runtime visibility of the debug overlay, toggled by the 'g' key.
    // Initial value: player.dat's show_imgui (SHOW_IMGUI without a save),
    // overridden by REPGAME_IMGUI.
    bool shown;
} ImGuiOverlay;

#include <glm/glm.hpp>
#include "common/input.hpp"
#include "common/chunk_loader.hpp" // LoaderDebugStats

struct RepGameState;

// Cave brightness (ImGuiDebugVars::cave_ratio): fraction of night_ambient
// used as the absolute light floor. The 0.25 default keeps the effective
// floor at 0.05 under the default 0.20 night_ambient.
#define CAVE_RATIO_DEFAULT 0.25f

// Moonlight floor on the daylight factor (ImGuiDebugVars::night_ambient):
// default and max (the pause-menu steppers use brightness_step's grid).
#define NIGHT_AMBIENT_DEFAULT 0.20f
#define NIGHT_AMBIENT_MAX 1.0f

struct ImGuiDebugVars {
    glm::vec3 player_pos;
    // Day/night clock (see light.hpp) — displayed in the overlay.
    long world_time;
    float daylight;
    // Minimum light levels (0-1): night_ambient is a floor on the daylight
    // factor, i.e. "moonlight"; cave_ratio is the cave floor as a fraction
    // of night_ambient. min_ambient() is the effective absolute floor
    // applied in the chunk/object shaders so pitch-black caves stay
    // faintly visible; min_ambient_override (>= 0, from
    // REPGAME_MIN_AMBIENT) pins it to an absolute value until a Cave
    // Brightness button clears it.
    float cave_ratio = CAVE_RATIO_DEFAULT;
    float night_ambient = NIGHT_AMBIENT_DEFAULT;
    float min_ambient_override = -1.0f;
    float min_ambient( ) const {
        return min_ambient_override >= 0.0f ? min_ambient_override : cave_ratio * night_ambient;
    }
    // Experimental water-surface/fog controls, initialized from the
    // REPGAME_WATER_* environment variables and tunable live in the overlay.
    bool water_fog = false;
    float water_opacity_boost = 0.20f;
    float water_darken = 0.10f;
    float water_distance_start = 0.0f;
    float water_distance_end = 30.0f;
    float water_distance_darken = 0.35f;
    float water_distance_opacity = 0.75f;
    // Chunk-loading and lighting queue depths, refreshed once per frame by
    // RepGame::draw (see LoaderDebugStats in chunk_loader.hpp).
    LoaderDebugStats loader;
    // Live instanced-particle counts, refreshed once per frame.
    int debris_particles;
    int primed_tnt;
    int falling_blocks;
    int item_entities;
    // In-hand flat item pose (camera space), tunable live from the ImGui
    // overlay while the cursor is free: translate, euler rotation in
    // degrees (applied yaw about Y, then pitch about X, then roll about Z),
    // and uniform scale. Consumed by draw_ui_pass.
    glm::vec3 held_pos = glm::vec3( 0.35f, -0.16f, -0.46f );
    glm::vec3 held_rot = glm::vec3( 0.0f, -70.0f, -15.0f ); // pitch, yaw, roll
    float held_scale = 0.2f;
    // Same pose values for the held isometric block (perspective cube).
    glm::vec3 held_block_pos = glm::vec3( 0.47f, -0.26f, -0.59f );
    glm::vec3 held_block_rot = glm::vec3( 0.0f, 50.0f, 10.0f ); // pitch, yaw, roll
    float held_block_scale = 0.18f;
    // Bow-only pose override (same fields as held_*), plus bow_spin — an
    // in-plane icon rotation applied about the sprite center before the
    // pose's recenter (the icon's diagonal then reads as the bow's limb
    // direction). Tunable live in the overlay's Held Item section.
    glm::vec3 bow_pos = glm::vec3( 0.35f, -0.16f, -0.46f );
    glm::vec3 bow_rot = glm::vec3( 0.0f, -70.0f, 45.0f ); // pitch, yaw, roll
    float bow_scale = 0.2f;
    float bow_spin = 90.0f;
    // Remote avatar held-item grip: model-pixel space, multiplied onto the
    // bone_arms[1] bone world in MobManager::update_render. Same
    // translate/euler/scale layout as the first-person fields; sprite and
    // isometric-block poses tune separately.
    glm::vec3 avatar_held_pos = glm::vec3( 6.0f, 16.5f, -7.0f );
    glm::vec3 avatar_held_rot = glm::vec3( 0.0f, -90.0f, 25.0f ); // pitch, yaw, roll
    float avatar_held_scale = 13.0f;
    // Bow-only override for the avatar grip (same fields, plus spin — the
    // in-plane icon rotation the first-person bow_spin also applies, so
    // the icon's diagonal reads as the bow's limbs instead of a slash).
    glm::vec3 avatar_bow_pos = glm::vec3( 6.0f, 15.0f, -2.5f );
    glm::vec3 avatar_bow_rot = glm::vec3( 0.0f, -90.0f, 65.0f ); // pitch, yaw, roll
    float avatar_bow_scale = 10.0f;
    float avatar_bow_spin = 90.0f;
    glm::vec3 avatar_held_block_pos = glm::vec3( 6.0f, 12.5f, -5.0f );
    glm::vec3 avatar_held_block_rot = glm::vec3( 15.0f, 135.0f, -15.0f ); // pitch, yaw, roll
    float avatar_held_block_scale = 5.5f;
    // Procedural-sky tuning (the overlay's "Sky / Weather" section): when
    // sky_override is on, game_render swaps these into the resolved
    // SkyParams before the uniforms upload — for art tweaking, not play.
    // Skylight tint strength 0..2 — scales sky_light_tint's hue away from
    // neutral (game_render applies it after sky_resolve). Always live, not
    // part of sky_override.
    float sky_light_tint_strength = 1.0f;
    // Lunar phase dial: >= 0 replaces the resolved moon_phase (game_render
    // recomputes the illumination); negative = auto from the world clock.
    float moon_phase_override = -1.0f;
    bool sky_override = false;
    float sky_sun_size = 0.9993f;
    float sky_sun_glow = 0.40f;
    glm::vec3 sky_zenith = glm::vec3( 0.19f, 0.40f, 0.85f );
    glm::vec3 sky_horizon = glm::vec3( 0.62f, 0.76f, 0.94f );
    // Precipitation tuning (rain/snow debug): -1 = the weather row's value.
    // force_flash: a local lightning-flash trigger — wall-clock us deadline,
    // game_render adds a full flash while now < deadline.
    float precip_override = -1.0f;
    float precip_snow_override = -1.0f;
    double force_flash_until_us = 0.0;
};

#if ( defined( REPGAME_WINDOWS ) || defined( REPGAME_LINUX ) || defined( REPGAME_WASM ) )
#define SUPPORTS_IMGUI_OVERLAY 1
#else
#define SUPPORTS_IMGUI_OVERLAY 0
#endif

void imgui_overlay_init( ImGuiOverlay *imgui_overlay );
#if SUPPORTS_IMGUI_OVERLAY
#include "common/RepGameSDL2.hpp"
void imgui_overlay_attach_to_window( ImGuiOverlay *ui_overlay, SDL_Window *window, SDL_GLContext gl_context );
void imgui_overlay_handle_sdl2_event( ImGuiOverlay *ui_overlay, SDL_Event *event, bool *handledMouse, bool *handledKeyboard );
#endif
void imgui_overlay_draw( ImGuiOverlay *ui_overlay, Input &input, RepGameState &state );
void imgui_overlay_cleanup( ImGuiOverlay *ui_overlay );
ImGuiDebugVars &imgui_overlay_get_imgui_debug_vars( );
// Pause-menu stepper for cave_ratio and night_ambient (the Cave/Night
// Brightness rows): snaps current to the nearest entry of a fixed
// non-linear 0..1 table (fine steps in the dark end), moves dir entries,
// and clamps at the table ends.
float brightness_step( float current, int dir );
// Resolves the saved player.dat fields into cave_ratio on load: a saved
// ratio wins; an old save's absolute min_ambient migrates to a fraction of
// the loaded night_ambient; otherwise the default. Pure (no clamp to the
// step table — migrated values keep their exact ratio).
float cave_ratio_from_saved( float saved_ratio, float saved_min_ambient, float night );