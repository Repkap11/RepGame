// RepGame member functions: the per-frame draw path.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <stdlib.h>

#include "common/RepGame.hpp"
#include "common/block_definitions.hpp"
#include "common/dimension_profile.hpp"
#include "common/fluid.hpp"
#include "common/utils/map_storage.hpp"
#include "common/utils/profile.hpp"
#include "common/renderer/texture.hpp"
#include "common/renderer/frame_buffer.hpp"
#include "common/world.hpp"
#include "common/utils/angles.hpp"
#include "common/utils/collision.hpp"
#include "common/multiplayer.hpp"
#include "common/mp_test.hpp"
#include "common/mcp/mcp.hpp"
#include "common/harness/run_policy.hpp"
#include "common/harness/results.hpp"
#include "common/light.hpp"
#include "common/sky.hpp"
#include "common/weather.hpp"
#include "common/smelting.hpp"
#include "common/game/game_internal.hpp"
#include "common/constants_sim.hpp"
#include "common/constants_world.hpp"
#include "common/constants_player.hpp"

// "<kind>_<n>" for the first n >= *counter whose display image doesn't exist
// yet: a new session's F12 shots don't overwrite the previous session's,
// while a fresh run dir (rep-dbg) still numbers from 0.
static std::string next_shot_prefix( const char *kind, int *counter ) {
    for ( ;; ) {
        std::string prefix = std::string( kind ) + "_" + std::to_string( ( *counter )++ );
        FILE *f = fopen( ( "screenshots/" + prefix + "_display.tga" ).c_str( ), "rb" );
        if ( f == nullptr ) {
            return prefix;
        }
        fclose( f );
    }
}

void RepGame::draw( float alpha ) {
    draw_frame( alpha, nullptr, 0 );
}

void RepGame::draw_vr( float alpha, const RenderView *views, int num_views ) {
    draw_frame( alpha, views, num_views );
}

void RepGame::draw_frame( float alpha, const RenderView *views, int num_views ) {
    PROFILE_SCOPE( "draw_frame" );
    static int screenshot_counter = 0;
    if ( globalGameState.input.exitGame ) {
        // Don't bother draw the state if the game is exiting
        return;
    }
    const long long t_draw_start = repgame_now_us( );
    profiling.us_render = 0;
    profiling.us_world_draw = 0;
    profiling.us_ui_draw = 0;
    profiling.num_drawable_chunks = 0;
    profiling.num_chunks_remeshed = 0;
    // Interpolate the rendered camera between the previous tick's transform (prev_*) and the
    // current tick's transform. This decouples the visual camera from the fixed-timestep
    // simulation, so walking stays smooth even when the render rate exceeds UPS_RATE.
    // Mouse look is applied per rendered frame (apply_frame_look) by shifting BOTH
    // prev_* and current angles by the same delta — through the time-based
    // exponential smoother (MOUSE_SMOOTHING_MS) — so it is not delayed by this
    // interpolation; only non-mouse angle changes interpolate.
    if ( alpha < 0.0f ) {
        alpha = 0.0f;
    } else if ( alpha > 1.0f ) {
        alpha = 1.0f;
    }
    glm::dvec3 eye_pos = glm::mix( globalGameState.camera.prev_pos, globalGameState.camera.pos, static_cast<double>( alpha ) );
    // Interpolate the feet (not the eye) so a sneak-pose change doesn't shift
    // the ground plane, then add the render-eased eye height so the camera
    // glides down/up over a few ticks instead of snapping.
    const double prev_feet_y = globalGameState.camera.prev_pos.y - globalGameState.camera.prev_eye_height;
    const double feet_y = globalGameState.camera.pos.y - globalGameState.camera.eye_height;
    eye_pos.y = glm::mix( prev_feet_y, feet_y, static_cast<double>( alpha ) ) + globalGameState.camera.eye_height_render;
    float render_angle_V = glm::mix( globalGameState.camera.prev_angle_V, globalGameState.camera.angle_V, alpha );
    // angle_H wraps around 360, so interpolate along the shortest angular path.
    const float angle_diff = wrap_degrees_180( globalGameState.camera.angle_H - globalGameState.camera.prev_angle_H );
    float render_angle_H = wrap_degrees_360( globalGameState.camera.prev_angle_H + angle_diff * alpha );
    if ( run_policy().capture.enabled && run_policy().capture.view_index < static_cast<int>( run_policy().capture.views.size( ) ) ) {
        // Draw the capture view exactly, bypassing tick interpolation and
        // eye-height easing, so the rendered camera is bit-identical to the
        // one an F12 log line hands to REPGAME_CAPTURE.
        const CaptureView &view = run_policy().capture.views[ run_policy().capture.view_index ];
        eye_pos = glm::dvec3( view.x, view.y, view.z );
        render_angle_H = view.yaw;
        render_angle_V = view.pitch;
    }
    glm::vec3 render_look;
    glm::mat4 render_rotation;
    glm::mat4 render_view_look;
    glm::mat4 render_view_trans;
    build_camera_view( render_angle_H, render_angle_V, eye_pos, render_look, render_rotation, render_view_look, render_view_trans );
    // Third-person camera (F5 / the pause-menu button / REPGAME_CAPTURE_CAMERA):
    // the boom rides the eye-look line — BACK sits behind the player, FRONT
    // in front with the view rotated back onto them. VR's world-space views
    // and first person keep the eye transform.
    glm::dvec3 cam_pos = eye_pos;
    if ( views == nullptr ) {
        const CameraMode camera_mode = effective_camera_mode( globalGameState );
        const glm::dvec3 look_dir( render_look );
        float cam_angle_H = render_angle_H;
        float cam_angle_V = render_angle_V;
        if ( camera_mode == CAMERA_BACK ) {
            cam_pos = third_person_camera_pos( globalGameState.world, eye_pos, -look_dir, THIRD_PERSON_DIST );
        } else if ( camera_mode == CAMERA_FRONT ) {
            cam_pos = third_person_camera_pos( globalGameState.world, eye_pos, look_dir, THIRD_PERSON_DIST );
            cam_angle_H = wrap_degrees_360( render_angle_H + 180.0f );
            cam_angle_V = -render_angle_V;
        }
        if ( camera_mode != CAMERA_FIRST ) {
            glm::vec3 cam_look;
            glm::mat4 cam_rotation;
            build_camera_view( cam_angle_H, cam_angle_V, cam_pos, cam_look, cam_rotation, render_view_look, render_view_trans );
        }
    }

    // Floating origin: snap an integer origin to the chunk grid so all
    // coordinates fed to the GPU stay near zero regardless of how far the
    // player is from the world origin. blockCoords in the VBO are
    // integer-valued floats, so subtracting the integer u_Origin in the
    // shader is exact in float32 (both < 2^24). The view translation also
    // becomes small, eliminating the large-float cancellation that caused
    // Z-fighting between the selection outline and terrain at distance.
    const glm::ivec3 renderOrigin = glm::ivec3( glm::floor( cam_pos / glm::dvec3( CHUNK_SIZE_F ) ) ) * CHUNK_SIZE_I;

    constexpr glm::mat4 rotation = glm::mat4( //
        1, 0, 0, 0,                           //
        0, -1, 0, 0,                          //
        0, 0, 1, 0,                           //
        0, 0, 0, 1                            //
    );

    // In capture mode the pinned view owns eye_pos; send the unsneaked
    // eye height consistently with the rest of the packet.
    const float send_eye_height = run_policy().capture.enabled ? static_cast<float>( globalGameState.camera.eye_height )
                                                    : static_cast<float>( globalGameState.camera.eye_height_render );
    const uint8_t send_flags = ( RepGame::player_targetable( globalGameState ) ? NET_PLAYER_FLAG_TARGETABLE : 0 ) |
                               ( globalGameState.input.no_clip ? NET_PLAYER_FLAG_NO_CLIP : 0 ) |
                               ( globalGameState.held_swing.held ? NET_PLAYER_FLAG_SWINGING : 0 ) |
                               ( RepGame::player_gait_flying( globalGameState ) ? NET_PLAYER_FLAG_FLYING : 0 );
    if ( !globalGameState.spawn_pending ) {
        const Vehicles::Vehicle *ridden =
            globalGameState.camera.riding_vehicle != 0 ? globalGameState.world.vehicles.find( globalGameState.camera.riding_vehicle ) : nullptr;
        ItemID armor_ids[ ARMOR_SLOT_COUNT ];
        for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
            armor_ids[ i ] = static_cast<ItemID>( globalGameState.armor[ i ].item_id );
        }
        globalGameState.multiplayer.update_players_position( glm::vec3( eye_pos ), render_rotation, send_eye_height, send_flags, globalGameState.vitals.health,
                                                           globalGameState.hotbar.getSelectedItem( ), ridden != nullptr ? ridden->net.id : 0, armor_ids );
    }

#if defined( REPGAME_WASM )
    // With pthreads enabled, terrain generation runs on background workers and
    // the main thread just drains finished chunks (like native). Without
    // pthreads, generation happens inline in dequeue(), so limit_render keeps
    // the time-budgeted loop in render_chunks from blocking the frame.
#  if defined( __EMSCRIPTEN_PTHREADS__ )
    const bool limit_render = false;
#  else
    const bool limit_render = true;
#  endif
    const bool do_render = true;
#else
    const bool do_render = true;
    const bool limit_render = false;
#endif
    if ( do_render ) {
        const long long t_render_start = repgame_now_us( );
        // Live render distance: storing it is all ChunkLoader needs — the
        // next render_chunks rescan parks/reactivates slots.
        globalGameState.world.chunkLoader.set_render_distance( globalGameState.input.render_distance );
        // Face culling follows the rendering camera (the boom in third
        // person); loading below stays centred on the eye.
        globalGameState.world.chunkLoader.set_view_pos( cam_pos );
        // The eye stays the chunk-loader centre (not the boom position): a
        // pulled-back camera must not pop chunks in behind the player.
        globalGameState.world.render( globalGameState.multiplayer, eye_pos, limit_render, render_rotation );
        profiling.us_render = repgame_now_us( ) - t_render_start;
        profiling.num_drawable_chunks = globalGameState.world.get_num_drawable_chunks( );
        profiling.num_chunks_remeshed = globalGameState.world.get_num_remeshed_chunks( );
    }

    showErrors( );

    // glm::mat4 mvp_mirror = glm::translate( mvp, glm::vec3( 0, -10, 0 ) );
    // glm::mat4 rotation = glm::diagonal4x4( glm::vec4( 1, 1, -1, 1 ) );
    // glm::mat4 rotation = glm::rotate( glm::mat4( 1.0 ), glm::radians( 90.0f ), glm::vec3( 1, 0, 1 ) );
    // glm::mat4 mvp_reflect = mvp * rotation;
    // mvp_mirror = glm::translate( mvp_mirror, glm::vec3( 0, -10, 0 ) );
    glm::ivec3 round_block = glm::ivec3( glm::round( cam_pos - 0.5 ) );
    BlockState blockInHead = globalGameState.world.get_loaded_block( round_block );
    // Waterlogged cells hold water too (fluid_in_cell maps them to WATER).
    const BlockID head_fluid = fluid_in_cell( blockInHead );
    const bool headInWater = head_fluid == WATER;
    const bool headInLava = head_fluid == LAVA;
    // Height of the fluid surface inside the head block (0..1 in the cell);
    // WATER_HEIGHT is the fallback for non-fluid cells.
    const float head_surface_height = ( headInWater || headInLava ) ? fluid_surface_height( globalGameState.world, round_block ) : WATER_HEIGHT;
    // The planar reflection mirrors the camera across the dimension's sea
    // surface: the overworld's y = WATER_HEIGHT - 1, repheim's at its wrapped
    // band seam. head_surface_height shifts the plane the same way it does at
    // sea level — a head in a lowered/flowing surface cell mirrors across
    // that cell's surface.
    const float sea_surface_y = static_cast<float>( dim_sea_level_block_y( dimension_of_pos( cam_pos ) ) ) + WATER_HEIGHT - 1.0f;

    globalGameState.blocksTexture.bind( );
    glTexParameteri( globalGameState.blocksTexture.target, GL_TEXTURE_WRAP_S, GL_REPEAT );
    glTexParameteri( globalGameState.blocksTexture.target, GL_TEXTURE_WRAP_T, GL_REPEAT );

    // night_ambient (deep night) .. 1.0 (noon) — scales the sky-light
    // nibble in the chunk shader and dims sky/mobs in the object shader.
    // The night_ambient floor is moonlight: it lifts terrain, sky, mobs, and
    // fog together since they all scale by this same factor.
    ImGuiDebugVars &debugVars = imgui_overlay_get_imgui_debug_vars( );
    const DimensionId camera_dim_sky = dimension_of_pos( cam_pos );
    const WeatherEffects weather_fx = weather_effects( globalGameState.weather, camera_dim_sky );
    // Lightning flash (0 when the storm columns are 0 — weatherless dims
    // resolve the CLEAR row, so this needs no dimension check).
    float lightning_flash = weather_lightning_flash( globalGameState.world_time, alpha, weather_fx.thunder );
    // ImGui "Flash" button: a full-intensity flash for ~0.8 s of wall time.
    if ( repgame_now_us( ) < debugVars.force_flash_until_us ) {
        lightning_flash = 1.0f;
    }
    const float daylight = render_daylight( globalGameState.world_time, debugVars.night_ambient, weather_fx, lightning_flash );
    // The frame's sky dome + fog target, resolved once for both the flat and
    // VR World::draw call sites (sky_glsl.hpp consumes it via uniforms).
    SkyParams sky_params = sky_resolve( globalGameState.world_time, alpha, camera_dim_sky, weather_fx, lightning_flash );
    if ( debugVars.sky_override ) {
        // ImGui "Sky / Weather" tuning: replace resolved fields live.
        sky_params.sun_size = debugVars.sky_sun_size;
        sky_params.sun_glow = debugVars.sky_sun_glow;
        sky_params.zenith = debugVars.sky_zenith;
        sky_params.horizon = debugVars.sky_horizon;
        sky_params.horizon_away = debugVars.sky_horizon;
        sky_params.fog_color = glm::mix( sky_params.horizon, sky_params.zenith, 0.25f );
    }
    // ImGui "Sunlight tint" strength: 0 = neutral skylight, 1 = the palette
    // hue, up to 2 = exaggerated (debug dial — sky_resolve stays pure).
    sky_params.sky_light_tint = glm::mix( glm::vec3( 1.0f ), sky_params.sky_light_tint, debugVars.sky_light_tint_strength );
    // ImGui "Moon phase" dial: >= 0 pins the phase (illumination recomputed;
    // sky_resolve stays pure).
    if ( debugVars.moon_phase_override >= 0.0f ) {
        sky_params.moon_phase = debugVars.moon_phase_override;
        sky_params.moon_illumination = sky_moon_illumination( debugVars.moon_phase_override );
        sky_params.star_limit = sky_star_limit( sky_params.sun_height, sky_params.moon_illumination, sky_params.moon_dir.y );
    }

    {
        const long long t_world_draw_start = repgame_now_us( );
        // Wrapped to an hour so shader sine functions keep float precision.
        // Wall-clock driving every u_Time consumer (particles, fluid shading,
        // flipbook animation). Pinned to 0 in capture mode so animated
        // blocks stay frame-deterministic between capture runs.
        const float time_s = run_policy( ).capture.enabled ? 0.0f : static_cast<float>( fmod( repgame_now_us( ) / 1.0e6, 3600.0 ) );
        // Seed from the last value set through World::set_chunk_debug_flags
        // (the script `flags` command) so those bits persist across frames;
        // capture mode then replaces them with the current view's flags.
        int chunk_debug_flags = globalGameState.world.get_chunk_debug_flags( );
        if ( run_policy().capture.enabled && run_policy().capture.view_index < static_cast<int>( run_policy().capture.views.size( ) ) ) {
            chunk_debug_flags = run_policy().capture.views[ run_policy().capture.view_index ].flags;
        }
        // With light mipmaps off the volume is non-mipmapped RG8 and the
        // shader's footprint-mip branch must never run (a missing level
        // reads b=0 and ramps distant light to 1) — force bit 32, the same
        // flag that disables it for capture A/B.
        if ( !light_mipmaps_enabled( ) ) {
            chunk_debug_flags |= 32;
        }
        globalGameState.world.set_chunk_debug_flags( chunk_debug_flags );
        if ( views == nullptr ) {
            // Flat path: the screen projection and the interpolated camera —
            // no FBO bind, no clear, no viewport change (the main loop owns
            // the default framebuffer and already cleared it).
            // Subtract the integer origin in double so the small rebased
            // offset keeps full precision, then cast to float for the view
            // matrix.
            render_view_trans = glm::translate( glm::mat4( 1.0f ), glm::vec3( -( cam_pos - glm::dvec3( renderOrigin ) ) ) );
            const glm::mat4 mvp_sky = globalGameState.screen.proj * render_view_look;
            // glm::mat4 mvp_sky_reflect = globalGameState.screen.proj * globalGameState.camera.view_look;
            const glm::mat4 mvp = mvp_sky * render_view_trans;
            const glm::mat4 flipped_look = render_view_look * rotation;
            // glm::mat4 flipped_look = rotation * globalGameState.camera.view_look;
            // glm::mat4 flipped_trans = rotation * globalGameState.camera.view_trans;
            // TODO globalGameState.camera.y causes a strange jump, perhaps the vars are updated in the wrong order.
            const float height_above_water = static_cast<float>( cam_pos.y ) - ( sea_surface_y + head_surface_height - WATER_HEIGHT );
            const float offset = 2.0f * height_above_water;
            const glm::mat4 flipped_trans = glm::translate( render_view_trans, glm::vec3( 0.0, offset, 0.0 ) );
            // glm::mat4 flipped_trans = globalGameState.camera.view_trans;
            const glm::mat4 mvp_sky_reflect = globalGameState.screen.proj * flipped_look;
            const glm::mat4 mvp_reflect = globalGameState.screen.proj * flipped_look * flipped_trans;
            // inv_mvp lets the fullscreen water shader unproject pixels to the
            // rebased world frame for screen-space reflections.
            const glm::mat4 inv_mvp = glm::inverse( mvp );
            globalGameState.world.draw( globalGameState.blocksTexture, mvp, inv_mvp, render_view_look, mvp_reflect, mvp_sky, mvp_sky_reflect, globalGameState.input.debug_mode, !globalGameState.input.inventory_open && !globalGameState.input.menu_open, cam_pos.y, head_fluid,
                                        globalGameState.input.worldDrawQuality, cam_pos, renderOrigin, time_s, daylight, debugVars.min_ambient( ), alpha, globalGameState.input.spawn_overlay ? 1 : 0, sky_params );
        } else {
            // Stereo: per-eye view = body yaw ∘ tracked eye pose, eye position
            // offset from the (once-per-frame) render origin. Eye 0 issues
            // the occlusion probes; eye 1 reuses this view generation's
            // verdicts (the two eyes' boxes are close enough that a shared
            // verdict costs a little overdraw, never a hole).
            const glm::mat4 R_body = glm::rotate( glm::mat4( 1.0f ), glm::radians( -globalGameState.vr.body_yaw ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
            for ( int i = 0; i < num_views; i++ ) {
                const RenderView &view = views[ i ];
                const glm::mat4 eye_rot = R_body * glm::mat4_cast( view.orientation );
                const glm::mat4 view_look = glm::transpose( eye_rot );
                const glm::dvec3 vr_eye_pos = eye_pos + glm::dvec3( glm::vec3( R_body * glm::vec4( view.position, 0.0f ) ) );
                const glm::mat4 view_trans = glm::translate( glm::mat4( 1.0f ), glm::vec3( -( vr_eye_pos - glm::dvec3( renderOrigin ) ) ) );
                const glm::mat4 mvp_sky = view.proj * view_look;
                const glm::mat4 mvp = mvp_sky * view_trans;
                const glm::mat4 flipped_look = view_look * rotation;
                const float height_above_water = static_cast<float>( vr_eye_pos.y ) - ( sea_surface_y + head_surface_height - WATER_HEIGHT );
                const float offset = 2.0f * height_above_water;
                const glm::mat4 flipped_trans = glm::translate( view_trans, glm::vec3( 0.0, offset, 0.0 ) );
                const glm::mat4 mvp_sky_reflect = view.proj * flipped_look;
                const glm::mat4 mvp_reflect = view.proj * flipped_look * flipped_trans;
                const glm::mat4 inv_mvp = glm::inverse( mvp );
                FrameBuffer::set_display( view.fbo );
                FrameBuffer::bind_display( );
                glViewport( 0, 0, view.width, view.height );
                glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
                globalGameState.world.chunkLoader.set_occlusion_probe_pass( i == 0 );
                globalGameState.world.draw( globalGameState.blocksTexture, mvp, inv_mvp, view_look, mvp_reflect, mvp_sky, mvp_sky_reflect, globalGameState.input.debug_mode, !globalGameState.input.inventory_open && !globalGameState.input.menu_open, static_cast<float>( vr_eye_pos.y ), head_fluid,
                                            globalGameState.input.worldDrawQuality, vr_eye_pos, renderOrigin, time_s, daylight, debugVars.min_ambient( ), alpha, globalGameState.input.spawn_overlay ? 1 : 0, sky_params );
            }
            globalGameState.world.chunkLoader.set_occlusion_probe_pass( true );
            FrameBuffer::set_display( 0 );
        }
        profiling.us_world_draw = repgame_now_us( ) - t_world_draw_start;
    }

    // Non-GL bookkeeping shared by flat and VR (debug HUD vars, loader stats,
    // PageUp/PageDown time skip).
    debugVars.player_pos = glm::vec3( globalGameState.camera.pos );
    debugVars.world_time = globalGameState.world_time;
    debugVars.daylight = daylight;
    // debug_loader_stats scans every loaded-chunk slot and takes
    // light_work_mutex — only the ImGui overlay reads it, so refresh at
    // most every 100 ms and only while the overlay is shown.
    static long long t_loader_stats_last = 0;
    if ( globalGameState.ui.imgui.shown ) {
        const long long t_now = repgame_now_us( );
        if ( t_now - t_loader_stats_last > 100000 ) {
            t_loader_stats_last = t_now;
            globalGameState.world.chunkLoader.debug_loader_stats( &debugVars.loader );
        }
    }
    debugVars.debris_particles = static_cast<int>( globalGameState.world.blockDebris.count( ) );
    debugVars.primed_tnt = static_cast<int>( globalGameState.world.bodies.count_tnt( ) );
    debugVars.falling_blocks = static_cast<int>( globalGameState.world.bodies.count_falling( ) );
    debugVars.item_entities = static_cast<int>( globalGameState.world.items.count( ) );
    // PageUp/PageDown nudges: ±1 hour per keypress (±6 with Shift),
    // accumulated on the input side. Keep the day count so the moon phase
    // advances; clamp at 0 rather than wrapping into one day cycle.
    if ( globalGameState.input.time_skip_hours != 0 ) {
        globalGameState.world_time += static_cast<long>( globalGameState.input.time_skip_hours ) * ( DAY_LENGTH_TICKS / 24 );
        globalGameState.input.time_skip_hours = 0;
        globalGameState.world_time = std::max( globalGameState.world_time, 0L );
        // When connected, push the new time to the server so every
        // player on it sees the change.
        globalGameState.multiplayer.send_world_time( globalGameState.world_time );
    }

    // Flat-only tail: HUD/held item/ImGui, screenshot logging, capture shots,
    // periodic and anomaly dumps. Skipped in VR — the compositor owns the
    // final image and none of these paths know the eye FBO.
    if ( views != nullptr ) {
        profiling.us_total_draw = repgame_now_us( ) - t_draw_start;
        return;
    }

    {
        const long long t_ui_start = repgame_now_us( );
        draw_ui_pass( eye_pos, daylight, !run_policy().capture.enabled, alpha );
        profiling.us_ui_draw = repgame_now_us( ) - t_ui_start;
    }
    showErrors( );

    if ( globalGameState.input.screenshot_requested ) {
        globalGameState.input.screenshot_requested = false;
        // Capture intermediate framebuffer attachments for debugging.
        const std::string prefix = next_shot_prefix( "screenshot", &screenshot_counter );
        globalGameState.world.screenshot( prefix );
        results::event( globalGameState.tick_number, "screenshot", "\"file\":\"screenshots/%s_display.tga\"", prefix.c_str( ) );
        // Emit the current view in REPGAME_CAPTURE format so an interesting
        // spot can be reproduced deterministically in capture mode.
        // Log the exact rendered eye (this frame's interpolated pos +
        // eased eye height — the third-person boom derives from it) with
        // round-trip precision so REPGAME_CAPTURE reproduces this frame
        // sub-pixel-exactly.
        pr_debug( "Capture view: REPGAME_CAPTURE=\"%.17g,%.17g,%.17g,%.9g,%.9g\"", eye_pos.x,
                  eye_pos.y, eye_pos.z, static_cast<double>( render_angle_H ),
                  static_cast<double>( render_angle_V ) );
    }

    // Script mode: the `screenshot <name>` command was drawn this frame.
    if ( run_policy().script.shot_pending ) {
        run_policy().script.shot_pending = false;
        const std::string name = run_policy().script.shot_name;
        globalGameState.world.screenshot( "script_" + name );
        results::event( globalGameState.tick_number, "screenshot",
                        "\"name\":\"%s\",\"file\":\"screenshots/script_%s_display.tga\"", name.c_str(), name.c_str() );
    }

    // Capture mode: the settled view was drawn this frame — shoot it and
    // advance to the next view (or exit after the last).
    if ( run_policy().capture.enabled && run_policy().capture.shot_pending ) {
        run_policy().capture.shot_pending = false;
        globalGameState.world.screenshot( "capture_" + std::to_string( run_policy().capture.view_index ) );
        results::event( globalGameState.tick_number, "capture_shot",
                        "\"view\":%d,\"file\":\"screenshots/capture_%d_display.tga\",\"ticks\":%ld,\"timeout\":%d",
                        run_policy().capture.view_index, run_policy().capture.view_index, run_policy().capture.ticks_in_view,
                        run_policy().capture.shot_timed_out ? 1 : 0 );
#if defined( REPGAME_WASM )
        // WASM: exiting reloads the page and loses the captures — mark done
        // and keep the camera pinned on the last (still valid) view.
        if ( run_policy().capture.view_index == static_cast<int>( run_policy().capture.views.size( ) ) - 1 ) {
            run_policy().capture.finished = true;
            results::note_exit_reason( "capture_done" );
            pr_debug( "Capture complete" );
        } else {
            run_policy().capture.view_index++;
            run_policy().capture.ticks_in_view = 0;
            run_policy().capture.idle_streak = 0;
        }
#else
        run_policy().capture.view_index++;
        if ( run_policy().capture.view_index >= static_cast<int>( run_policy().capture.views.size( ) ) ) {
            results::note_exit_reason( "capture_done" );
            globalGameState.input.exitGame = true;
        } else {
            run_policy().capture.ticks_in_view = 0;
            run_policy().capture.idle_streak = 0;
        }
#endif
    }

    // REPGAME_CAPTURE_PERIODIC=n: dump all FBO attachments + display every n
    // frames regardless of anomalies — samples whatever is on screen for
    // offline corruption scans (e.g. during daytime with terrain visible).
    static int periodic_frame = 0;
    if ( run_policy( ).capture_periodic > 0 && ( periodic_frame++ % run_policy( ).capture_periodic ) == 0 ) {
        const std::string prefix = next_shot_prefix( "periodic", &screenshot_counter );
        globalGameState.world.screenshot( prefix );
    }

    // REPGAME_CAPTURE_ANOMALY=1: per-frame display readback, scans for
    // isolated bright RGB outliers (cheap, mild pipeline stall).
    // REPGAME_CAPTURE_ANOMALY=2: additionally blit-resolves FBO attachment 0
    // and scans its alpha for isolated outliers (heavy — halves framerate —
    // but the fog-alpha signature fires on ANY backdrop, textured terrain
    // included, where bright-speck detection is blind).
    // On a hit, dump all FBO attachments + display for forensics.
#if ( SUPPORTS_FRAME_BUFFER )
    const int capture_anomaly = run_policy( ).capture_anomaly;
    if ( capture_anomaly ) {
        GLint viewport[ 4 ];
        glGetIntegerv( GL_VIEWPORT, viewport );
        const int w = viewport[ 2 ], h = viewport[ 3 ];
        static std::vector<unsigned char> px;
        px.resize( w * h * 4 );
        // Level 1 scans the display: skip the top-left debug overlay block
        // (imgui text trips the outlier test). Level 2 scans attachment 0,
        // which contains no UI — no skip needed.
        const int skip_y = capture_anomaly >= 2 ? -1 : h - 400, skip_x = 720;
        const bool check_alpha = capture_anomaly >= 2; // display alpha is 0/255, meaningless
        if ( capture_anomaly >= 2 ) {
            static GLuint resolveFBO = 0, resolveTex = 0;
            if ( !resolveFBO ) {
                glGenFramebuffers( 1, &resolveFBO );
                glGenTextures( 1, &resolveTex );
                glBindTexture( GL_TEXTURE_2D, resolveTex );
                glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr );
                glBindFramebuffer( GL_FRAMEBUFFER, resolveFBO );
                glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, resolveTex, 0 );
            }
            glBindFramebuffer( GL_READ_FRAMEBUFFER, globalGameState.world.frameBuffer.id( ) );
            glReadBuffer( GL_COLOR_ATTACHMENT0 );
            glBindFramebuffer( GL_DRAW_FRAMEBUFFER, resolveFBO );
            const GLenum att = GL_COLOR_ATTACHMENT0;
            glDrawBuffers( 1, &att );
            const bool fbo_ok = glCheckFramebufferStatus( GL_READ_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE &&
                                glCheckFramebufferStatus( GL_DRAW_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
            if ( !fbo_ok ) {
                goto anomaly_done; // LOW mode: no FBO path, nothing to scan
            }
            glBlitFramebuffer( 0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST );
            glBindFramebuffer( GL_READ_FRAMEBUFFER, resolveFBO );
            glReadBuffer( GL_COLOR_ATTACHMENT0 );
            glReadPixels( 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data( ) );
            glBindFramebuffer( GL_FRAMEBUFFER, 0 );
        } else {
            glBindFramebuffer( GL_FRAMEBUFFER, 0 );
            glReadBuffer( GL_BACK );
            glReadPixels( 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data( ) );
        }
        static int anomaly_hits = 0, frames_since_hit = 999;
        frames_since_hit++;
        for ( int y = 1; y < h - 1 && anomaly_hits < 200 && frames_since_hit > 30; y++ ) {
            for ( int x = 1; x < w - 1; x++ ) {
                if ( y > skip_y && x < skip_x ) {
                    continue;
                }
                const unsigned char *c = &px[ ( y * w + x ) * 4 ];
                int worst_diff = 1000000, worst_alpha = 1000000;
                for ( int dy = -1; dy <= 1; dy++ ) {
                    for ( int dx = -1; dx <= 1; dx++ ) {
                        if ( dx == 0 && dy == 0 ) {
                            continue;
                        }
                        const unsigned char *n = &px[ ( ( y + dy ) * w + ( x + dx ) ) * 4 ];
                        int d = abs( c[ 0 ] - n[ 0 ] );
                        d = std::max( d, abs( c[ 1 ] - n[ 1 ] ) );
                        worst_diff = std::min( worst_diff, std::max( d, abs( c[ 2 ] - n[ 2 ] ) ) );
                        worst_alpha = std::min( worst_alpha, abs( c[ 3 ] - n[ 3 ] ) );
                    }
                }
                if ( ( c[ 0 ] + c[ 1 ] + c[ 2 ] >= 200 && worst_diff > 140 ) || ( check_alpha && worst_alpha > 80 ) ) {
                    anomaly_hits++;
                    frames_since_hit = 0;
                    pr_debug( "ANOMALY pixel at (%d,%d) rgba=(%d,%d,%d,%d) min_rgb_diff=%d min_alpha_diff=%d — dumping attachments",
                              x, y, c[ 0 ], c[ 1 ], c[ 2 ], c[ 3 ], worst_diff, worst_alpha );
                    const std::string prefix = next_shot_prefix( "anomaly", &screenshot_counter );
                    globalGameState.world.screenshot( prefix );
                    goto anomaly_done;
                }
            }
        }
    anomaly_done:;
    }
#endif
    profiling.us_total_draw = repgame_now_us( ) - t_draw_start;
}
glm::mat4 RepGame::projection_from_fov( float angle_left, float angle_right, float angle_up, float angle_down, float near_z, float far_z ) {
    // Per-edge FOV angles (OpenXR convention: left/down are negative), GL
    // [-1,1] clip-space depth. Column-major: m[col][row].
    const float tl = tanf( angle_left ), tr = tanf( angle_right );
    const float tu = tanf( angle_up ), td = tanf( angle_down );
    const float w = tr - tl, h = tu - td;
    glm::mat4 m( 0.0f );
    m[ 0 ][ 0 ] = 2.0f / w;
    m[ 1 ][ 1 ] = 2.0f / h;
    m[ 2 ][ 0 ] = ( tr + tl ) / w;
    m[ 2 ][ 1 ] = ( tu + td ) / h;
    m[ 2 ][ 2 ] = -( far_z + near_z ) / ( far_z - near_z );
    m[ 2 ][ 3 ] = -1.0f;
    m[ 3 ][ 2 ] = -2.0f * far_z * near_z / ( far_z - near_z );
    return m;
}
// The UI draw sequence shared by the flat tail and the VR UI layer pass.
// Caller owns the bound FBO, viewport and blend state — this does the atlas
// rebind, depth/stencil clear, the ImGui draw (the bottom UI layer), the
// overlay + held-item draws, and the VR laser pointer marker.
void RepGame::draw_ui_pass( const glm::dvec3 &render_pos, float daylight, bool draw_imgui, float alpha ) {
    // glTexParameteri edits the texture bound on the *active* unit, so
    // re-bind the atlas first — world.draw leaves the light unit active.
    globalGameState.blocksTexture.bind( );
    glTexParameteri( globalGameState.blocksTexture.target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
    glTexParameteri( globalGameState.blocksTexture.target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
    showErrors( );
    // Clear depth and stencil before drawing the UI/ImGui overlays. The world
    // compositing pass uses stencil on the default framebuffer (for the
    // water-blur separation) and leaves stencil values behind; clearing it
    // here ensures a clean state for the overlays.
    glClear( GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );

    // The ImGui overlay is the bottom UI layer: drawn first so the hotbar,
    // inventory panels (and their text — e.g. the creative search box),
    // held item and pause menu all composite on top of it. ImGui renders
    // with depth testing off and writes no depth, so the overlays drawn
    // after always win where they overlap.
    if ( draw_imgui ) {
        imgui_overlay_draw( &globalGameState.ui.imgui, globalGameState.input, globalGameState );
    }

    // All UI text this pass is batched: callers queue glyphs with
    // text_append*; flushes draw them in layer order (HUD/inventory text
    // under the pause menu, menu text on top).
    globalGameState.ui.font.text_begin( );

    // F1 (input.ui_hidden) suppresses the same HUD/inventory/touch layer
    // capture mode does — the ImGui overlay above and the modal pause
    // menu / sign editor below still draw.
    const bool draw_hud = !run_policy().capture.enabled && !globalGameState.input.ui_hidden;

    // Third-person camera: the first-person in-hand item only draws in FIRST
    // (the self avatar's arm shows it otherwise), and the crosshair only
    // makes sense looking where the player looks — hide it in FRONT.
    const CameraMode camera_mode = effective_camera_mode( globalGameState );
    globalGameState.ui.overlay.set_hide_held( camera_mode != CAMERA_FIRST );
    globalGameState.ui.overlay.set_hide_crosshair( camera_mode == CAMERA_FRONT );

    const bool chat_under_gui = globalGameState.input.menu_open || globalGameState.input.inventory_open || globalGameState.ui.sign_edit.open;
    if ( draw_hud ) {
        const ChestContents *chest_contents = nullptr;
        const ChestContents *chest_contents2 = nullptr;
        if ( globalGameState.ui.chest.open ) {
            chest_contents = globalGameState.world.get_chest_contents( globalGameState.ui.chest.pos );
            if ( globalGameState.ui.chest.paired ) {
                chest_contents2 = globalGameState.world.get_chest_contents( globalGameState.ui.chest.pos2 );
            }
        }
        // Light the in-hand block from the flood-fill volume at the eye,
        // combined like the chunk/object shaders (skylight scales with
        // the day factor, torch light doesn't, min ambient lifts caves —
        // the dimension's inherent floor stacks on the user's setting).
        const glm::vec2 held_light = globalGameState.world.chunkLoader.light_sample( glm::vec3( render_pos ) );
        const float held_ambient = glm::max( imgui_overlay_get_imgui_debug_vars( ).min_ambient( ),
                                             dimension_profile( dimension_of_pos( render_pos ) )->min_ambient );
        const float held_block_light = glm::mix( held_ambient, 1.0f, glm::max( held_light.x * daylight, held_light.y ) );
        // The in-hand item draws with the same meshes the dropped-item
        // entities use, posed in camera space right after the depth clear —
        // extruded sprite for flat items, real cube for isometric block
        // icons, never clipped by the world. The poses
        // (ImGuiDebugVars::held_*/held_block_*, tunable live in the
        // overlay) turn the sprite edge-on to the right, foreshortened
        // like a tool angled away from the player in the right hand — the
        // front face natively shows the icon mirrored, which is the correct
        // right-hand orientation. The poses ride in u_MVP only — the
        // shaders already apply the per-instance transform.
        if ( !globalGameState.vr.active && camera_mode == CAMERA_FIRST ) {
            const ImGuiDebugVars &held_vars = imgui_overlay_get_imgui_debug_vars( );
            ItemEntities &items = globalGameState.world.items;
            const ItemID held_item_id = globalGameState.ui.overlay.held_item( );
            items.set_held_item( held_item_id );
            const bool bow_held = held_item_id == BOW;
            const glm::vec3 &held_pos = bow_held ? held_vars.bow_pos : held_vars.held_pos;
            const glm::vec3 &held_rot = bow_held ? held_vars.bow_rot : held_vars.held_rot;
            const float held_scale = bow_held ? held_vars.bow_scale : held_vars.held_scale;
            glm::mat4 held_pose = glm::translate( glm::mat4( 1.0f ), held_pos );
            held_pose = glm::rotate( held_pose, glm::radians( held_rot.y ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
            held_pose = glm::rotate( held_pose, glm::radians( held_rot.x ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
            held_pose = glm::rotate( held_pose, glm::radians( held_rot.z ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
            held_pose = glm::scale( held_pose, glm::vec3( held_scale ) );
            if ( bow_held ) {
                // bow_spin rotates the icon in-plane about the sprite
                // center, applied before the recenter translate below
                // cancels the offsets.
                held_pose = glm::rotate( held_pose, glm::radians( held_vars.bow_spin ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
            }
            held_pose = glm::translate( held_pose, glm::vec3( -0.5f, -0.5f, -0.03125f ) );
            glm::mat4 cube_pose = glm::translate( glm::mat4( 1.0f ), held_vars.held_block_pos );
            cube_pose = glm::rotate( cube_pose, glm::radians( held_vars.held_block_rot.y ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
            cube_pose = glm::rotate( cube_pose, glm::radians( held_vars.held_block_rot.x ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
            cube_pose = glm::rotate( cube_pose, glm::radians( held_vars.held_block_rot.z ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
            cube_pose = glm::scale( cube_pose, glm::vec3( held_vars.held_block_scale ) );
            cube_pose = glm::translate( cube_pose, glm::vec3( -0.5f ) );
            // Held-item swing (mine/attack arm): HeldSwing::tick advances the
            // phase per tick; interpolate its snapshots like the camera. The
            // phase wraps 1->0 while the button is held — both ends are the
            // rest pose, so interpolating across the wrap keeps it seamless.
            const HeldSwing &swing = globalGameState.held_swing;
            float swing_phase = swing.phase < swing.prev_phase ? swing.phase + 1.0f : swing.phase;
            swing_phase = glm::mix( swing.prev_phase, swing_phase, alpha );
            swing_phase -= floorf( swing_phase );
            if ( swing_phase > 0.0f ) {
                // Chop about a pivot below-and-behind the hand so the item
                // arcs down-and-forward at the block instead of spinning in
                // place: raise() winds the item back/up, strikes it fast
                // down to -65° forward, then eases back to rest.
                const float r = HeldSwing::raise( swing_phase );
                const float pitch_deg = r > 0.0f ? 25.0f * r : ( 65.0f / HeldSwing::OVERSHOOT ) * r;
                const float sweep = sinf( swing_phase * static_cast<float>( M_PI ) );
                auto apply_swing = [ & ]( glm::mat4 &pose, const glm::vec3 &rest_pos ) {
                    const glm::vec3 pivot = rest_pos + glm::vec3( 0.0f, -0.4f, 0.15f );
                    glm::mat4 swing_mat = glm::translate( glm::mat4( 1.0f ), pivot );
                    swing_mat = glm::rotate( swing_mat, glm::radians( pitch_deg ), glm::vec3( 1.0f, 0.0f, 0.0f ) );
                    swing_mat = glm::rotate( swing_mat, glm::radians( 20.0f * sweep ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
                    swing_mat = glm::translate( swing_mat, -pivot );
                    pose = swing_mat * pose;
                };
                apply_swing( held_pose, held_pos );
                apply_swing( cube_pose, held_vars.held_block_pos );
            }
            items.update_held( held_light );

            Shader &sprite_shader = globalGameState.world.item_sprite_shader;
            sprite_shader.set_uniform1i( "u_DrawToReflection", 0 );
            sprite_shader.set_uniform1i_texture( "u_Texture", globalGameState.blocksTexture );
            sprite_shader.set_uniform1f( "u_ReflectionHeight", 0 );
            sprite_shader.set_uniform1i( "u_TintUnderWater", 0 );
            sprite_shader.set_uniform1i( "u_Underwater", globalGameState.world.screen_wash_medium );
            sprite_shader.set_uniform1f( "u_ExtraAlpha", 1.0f );
            sprite_shader.set_uniform_mat4f( "u_MVP", globalGameState.screen.proj * held_pose );
            sprite_shader.set_uniform1i( "u_IsSky", 0 );
            sprite_shader.set_uniform3f( "u_Origin", 0.0f, 0.0f, 0.0f );
            sprite_shader.set_uniform3f( "u_CameraPos", 0.0f, 0.0f, 0.0f );

            Shader &cube_shader = globalGameState.world.block_object_shader;
            cube_shader.set_uniform1i( "u_DrawToReflection", 0 );
            cube_shader.set_uniform1i_texture( "u_Texture", globalGameState.blocksTexture );
            cube_shader.set_uniform1f( "u_ReflectionHeight", 0 );
            cube_shader.set_uniform1i( "u_TintUnderWater", 0 );
            cube_shader.set_uniform1i( "u_Underwater", globalGameState.world.screen_wash_medium );
            cube_shader.set_uniform1f( "u_ExtraAlpha", 1.0f );
            cube_shader.set_uniform_mat4f( "u_MVP", globalGameState.screen.proj * cube_pose );
            cube_shader.set_uniform1i( "u_IsSky", 0 );
            cube_shader.set_uniform3f( "u_Origin", 0.0f, 0.0f, 0.0f );
            cube_shader.set_uniform3f( "u_CameraPos", 0.0f, 0.0f, 0.0f );
            items.draw_held( globalGameState.world.renderer, sprite_shader, cube_shader );
        }
        // While a modal screen (pause menu, inventory/container, sign
        // editor) is up the chat stays visible underneath it: draw it
        // first and flush its text now, so the panels and the menu layer
        // below composite over it instead of the glyphs landing on top.
        if ( chat_under_gui ) {
            repgame_draw_chat( globalGameState, globalGameState.world.renderer, globalGameState.ui.font, globalGameState.screen.ortho_center );
            globalGameState.ui.font.text_flush( globalGameState.world.renderer, globalGameState.screen.ortho_center );
        }
        // The window is two overlapping frames — the shared frame around
        // the survival inventory plus one hugging the floating panel
        // group — so both paint before the slabs composite inside. The
        // container screens are mutually exclusive.
        const UiLayoutRects &ui_rects = globalGameState.ui.layout.rects( );
        if ( repgame_crafting_grid_visible( globalGameState ) ) {
            const UiRect &backdrop = repgame_crafting_dim( globalGameState ) == 3 ? ui_rects.crafting_backdrop3 : ui_rects.crafting_backdrop2;
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.surv_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
            globalGameState.ui.overlay.draw_panel_backdrop( backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
        } else if ( globalGameState.ui.chest.open ) {
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.surv_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
            globalGameState.ui.overlay.draw_panel_backdrop( globalGameState.ui.chest.paired ? ui_rects.chest_backdrop2 : ui_rects.chest_backdrop,
                                                          globalGameState.world.renderer, globalGameState.screen.ortho_center );
        } else if ( globalGameState.ui.furnace.open && globalGameState.world.get_furnace_contents( globalGameState.ui.furnace.pos ) != nullptr ) {
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.surv_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.furnace_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
        } else if ( globalGameState.ui.hopper.open && globalGameState.world.get_hopper_contents( globalGameState.ui.hopper.pos ) != nullptr ) {
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.surv_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.hopper_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
        } else if ( globalGameState.input.inventory_open && globalGameState.game_mode == GameMode_Creative ) {
            // The creative palette is a single window (slab + search strip).
            globalGameState.ui.overlay.draw_panel_backdrop( ui_rects.creative_backdrop, globalGameState.world.renderer, globalGameState.screen.ortho_center );
        }
        globalGameState.ui.overlay.draw( globalGameState.ui.creative, globalGameState.survival_inventory, globalGameState.hotbar, globalGameState.game_mode, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.input, globalGameState.ui.font, globalGameState.screen.ortho_center, chest_contents ? &globalGameState.ui.chest.inventory_renderer : nullptr, chest_contents, globalGameState.ui.crafting.table_open, globalGameState.ui.furnace.open || globalGameState.ui.hopper.open, held_block_light );
        // A paired chest draws its right half's 27 slots on the lower slab.
        if ( chest_contents2 != nullptr ) {
            globalGameState.ui.overlay.draw_slot_panel( globalGameState.ui.chest.inventory_renderer2, chest_contents2->slots, CHEST_SLOTS,
                                                      globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font,
                                                      globalGameState.screen.ortho_center );
        }
        // Survival vitals: hearts above the hotbar (+ air bubbles while
        // underwater). Hidden in creative and under the death screen. The
        // row rect comes from the layout pass.
        if ( globalGameState.game_mode == GameMode_Survival && !globalGameState.vitals.dead ) {
            globalGameState.ui.overlay.draw_vitals( globalGameState.vitals.health, PLAYER_MAX_HEALTH, globalGameState.vitals.air_ticks, PLAYER_AIR_MAX_TICKS, globalGameState.ui.layout.rects( ).vitals, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.screen.ortho_center );
            // MC only shows the armor strip while a piece is worn.
            const int armor_points = armor_total_points( globalGameState.armor );
            if ( armor_points > 0 ) {
                globalGameState.ui.overlay.draw_armor_bar( armor_points, ui_rects.armor_bar, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.screen.ortho_center );
            }
        }
        if ( repgame_crafting_grid_visible( globalGameState ) ) {
            const int dim = repgame_crafting_dim( globalGameState );
            InventoryRenderer &grid = repgame_crafting_grid( globalGameState );
            globalGameState.ui.overlay.draw_slot_panel( grid, globalGameState.ui.crafting.slots, dim * dim, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
            globalGameState.ui.overlay.draw_slot_panel( globalGameState.ui.crafting.output, &globalGameState.ui.crafting.output_slot, 1, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
            // "->" arrow centered in the one-stride gap between the panels.
            const float arrow_size = 24.0f;
            const UiRect &gap = repgame_crafting_dim( globalGameState ) == 3 ? ui_rects.crafting_gap3 : ui_rects.crafting_gap2;
            const float arrow_x = gap.center_x( ) - globalGameState.ui.font.getTextWidth( "->", arrow_size ) / 2.0f;
            const float arrow_y = gap.center_y( ) - arrow_size / 2.0f;
            const float white[ 4 ] = { 1.0f, 1.0f, 1.0f, 1.0f };
            globalGameState.ui.font.text_append( "->", arrow_x, arrow_y, arrow_size, white );
            if ( dim == 2 ) {
                // The armor column rides the 2x2 screen: cells + equipped
                // pieces (no count text — a piece's stack is always 1),
                // then faded silhouettes in the empty cells.
                globalGameState.ui.armor.inventory_renderer.draw( globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.overlay.get_shader( ) );
                globalGameState.ui.overlay.draw_armor_placeholders( globalGameState.ui.armor.inventory_renderer, globalGameState.armor, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.screen.ortho_center );

                // The paperdoll: the local player's avatar standing in the
                // armor_doll rect — a slight 3/4 turn, head tracking the
                // cursor like MC's inventory screen. The recessed well
                // behind it matches the inventory cells' bevel so the doll
                // reads as sunk into the panel.
                const UiRect &doll = ui_rects.armor_doll;
                globalGameState.ui.overlay.draw_doll_backdrop( doll, globalGameState.ui.armor.inventory_renderer.getInvBevel( ), globalGameState.world.renderer, globalGameState.screen.ortho_center );
                const float mx = static_cast<float>( globalGameState.input.mouse.absPosition.x ) - globalGameState.screen.width / 2.0f;
                const float my = -( static_cast<float>( globalGameState.input.mouse.absPosition.y ) - globalGameState.screen.height / 2.0f );
                // ~2.7 model-heights leaves headroom so a pitched-up head
                // or swung arm stays inside the recessed well.
                const float doll_scale = doll.height / 2.7f;
                glm::mat4 doll_m( 1.0f );
                doll_m = glm::translate( doll_m, glm::vec3( doll.center_x( ), doll.bottom + doll.height * 0.08f, 0.25f ) );
                // Z is negated: ortho_center maps +z to the near side, and
                // the model's face is -Z — without it the doll draws
                // inside-out (the back of the head wins the depth test).
                // A healthy z magnitude keeps overlapping parts (e.g. the
                // two boots at a 3/4 turn) apart in depth — too flat and
                // they z-fight.
                doll_m = glm::scale( doll_m, glm::vec3( doll_scale, doll_scale, -0.5f ) );
                doll_m = glm::rotate( doll_m, glm::radians( 30.0f ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
                // Neutral look = cursor over the eyes, not the rect centre:
                // project the model-space eye point through the rest pose,
                // nudged a touch right onto the rendered between-eyes
                // midpoint (the head yaws ~30° toward the camera in the
                // straight pose, dragging the face off the projection).
                glm::vec3 eye = glm::vec3( doll_m * glm::vec4( 0.0f, 1.7f, -0.25f, 1.0f ) );
                eye.x += doll_scale * 0.16f;
                // look/pitch aim the face AT the cursor: atan(offset /
                // distance), with half the doll height as the virtual
                // viewing distance — so the angle tracks cursor distance,
                // not a fixed gain. look is clamped so the eyes stay
                // visible; the body trails the face at 80% so the head
                // leads by ~10° at the extremes — and both are straight-on
                // when the cursor is over the face.
                const float view_d = doll.height * 0.5f;
                const float look = glm::clamp( glm::degrees( glm::atan( ( mx - eye.x ) / view_d ) ), -50.0f, 50.0f );
                const float body_az = look * 0.8f;
                const float head_yaw = look - body_az;
                const float head_pitch = glm::clamp( glm::degrees( glm::atan( ( my - eye.y ) / view_d ) ), -30.0f, 30.0f );
                ItemID armor_ids[ ARMOR_SLOT_COUNT ];
                for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
                    armor_ids[ i ] = globalGameState.armor[ i ].item_id;
                }
                globalGameState.world.mobs.update_preview( armor_ids, globalGameState.hotbar.getSelectedItem( ), head_yaw, head_pitch, globalGameState.camera.sneaking != 0 ? 1.0f : 0.0f );
                doll_m = glm::rotate( doll_m, glm::radians( -( body_az + 30.0f ) ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
                const glm::mat4 doll_mvp = globalGameState.screen.ortho_center * doll_m;
                // The doll's MVP is screen-space: pin u_Origin at 0 or the
                // world pass's camera rebase shoves the doll off the frustum,
                // and u_ReflectionHeight at 0 or the reflection pass's clip
                // plane can discard it.
                // Its vertices are screen pixels, so the world pass's
                // distance fog (and water tint) would read them as hundreds
                // of blocks away and fade the doll out (HIGH+ quality).
                // Push the fog out of reach; World::draw re-applies the
                // frame's values next frame.
                for ( Shader *doll_shader : { &globalGameState.world.mob_shader, &globalGameState.world.block_object_shader, &globalGameState.world.item_sprite_shader } ) {
                    doll_shader->set_uniform1f( "u_FogNear", 1.0e8f );
                    doll_shader->set_uniform1f( "u_FogFar", 2.0e8f );
                    doll_shader->set_uniform1f( "u_WaterFogNear", 1.0e8f );
                    doll_shader->set_uniform1f( "u_WaterFogFar", 2.0e8f );
                    doll_shader->set_uniform1i( "u_TintUnderWater", 0 );
                    doll_shader->set_uniform1i( "u_OpaqueFog", 0 );
                    doll_shader->set_uniform1i( "u_DrawToReflection", 0 );
                }
                globalGameState.world.mob_shader.set_uniform_mat4f( "u_MVP", doll_mvp );
                globalGameState.world.mob_shader.set_uniform3f( "u_Origin", 0.0f, 0.0f, 0.0f );
                globalGameState.world.mob_shader.set_uniform1f( "u_ReflectionHeight", 0.0f );
                globalGameState.world.mob_shader.set_uniform1i_texture( "u_Texture", globalGameState.world.mobsTexture );
                globalGameState.world.block_object_shader.set_uniform_mat4f( "u_MVP", doll_mvp );
                globalGameState.world.block_object_shader.set_uniform3f( "u_Origin", 0.0f, 0.0f, 0.0f );
                globalGameState.world.block_object_shader.set_uniform1f( "u_ReflectionHeight", 0.0f );
                globalGameState.world.item_sprite_shader.set_uniform_mat4f( "u_MVP", doll_mvp );
                globalGameState.world.item_sprite_shader.set_uniform3f( "u_Origin", 0.0f, 0.0f, 0.0f );
                globalGameState.world.item_sprite_shader.set_uniform1f( "u_ReflectionHeight", 0.0f );
                globalGameState.world.mobs.draw_preview( globalGameState.world.renderer, globalGameState.world.mob_shader, globalGameState.world.block_object_shader, globalGameState.world.item_sprite_shader );
            }
        }
        if ( globalGameState.ui.hopper.open ) {
            const HopperContents *contents = globalGameState.world.get_hopper_contents( globalGameState.ui.hopper.pos );
            if ( contents != nullptr ) {
                globalGameState.ui.overlay.draw_slot_panel( globalGameState.ui.hopper.inventory_renderer, contents->slots, HOPPER_SLOTS, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
            }
        }
        if ( globalGameState.ui.furnace.open ) {
            const FurnaceContents *contents = globalGameState.world.get_furnace_contents( globalGameState.ui.furnace.pos );
            if ( contents != nullptr ) {
                globalGameState.ui.overlay.draw_slot_panel( globalGameState.ui.furnace.input, &contents->slots[ FURNACE_SLOT_INPUT ], 1, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
                globalGameState.ui.overlay.draw_slot_panel( globalGameState.ui.furnace.fuel, &contents->slots[ FURNACE_SLOT_FUEL ], 1, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
                globalGameState.ui.overlay.draw_slot_panel( globalGameState.ui.furnace.output, &contents->slots[ FURNACE_SLOT_OUTPUT ], 1, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
                // Smelt progress + remaining burn time, centered in the gap
                // between the input and output panels.
                const float mid_x = ui_rects.furnace_mid.center_x( );
                const float mid_y = ui_rects.furnace_mid.center_y( );
                const float text_size = 20.0f;
                const float white[ 4 ] = { 1.0f, 1.0f, 1.0f, 1.0f };
                const float dim[ 4 ] = { 1.0f, 1.0f, 1.0f, 0.55f };
                if ( contents->cook_progress > 0 || contents->burn_ticks > 0 ) {
                    char buf[ 32 ];
                    const int pct = contents->cook_progress * 100 / SMELT_TICKS;
                    snprintf( buf, sizeof( buf ), "%d%%", pct );
                    const float tx = mid_x - globalGameState.ui.font.getTextWidth( buf, text_size ) / 2.0f;
                    globalGameState.ui.font.text_append_outlined( buf, tx, mid_y - text_size / 2.0f, text_size, white );
                }
                if ( contents->burn_ticks > 0 ) {
                    char buf[ 32 ];
                    snprintf( buf, sizeof( buf ), "%ds", contents->burn_ticks / UPS_RATE );
                    const float tx = mid_x - globalGameState.ui.font.getTextWidth( buf, text_size ) / 2.0f;
                    globalGameState.ui.font.text_append( buf, tx, mid_y + text_size * 0.6f, text_size * 0.8f, dim );
                }
            }
        }
        {
            // Name the item in the selected hotbar slot (empty slot: nothing).
            // Hidden while the pause menu is up — it can peek out from
            // under the panel's bottom edge.
            const char *name = item_name( globalGameState.hotbar.getSelectedItem( ) );
            if ( name && !globalGameState.input.menu_open ) {
                std::string label( name );
                std::replace( label.begin( ), label.end( ), '_', ' ' );
                const char *buf = label.c_str( );
                const float text_size = UI_ITEM_LABEL_SIZE;
                const float white[ 4 ] = { 1.0f, 1.0f, 1.0f, 1.0f };
                const float tx = -globalGameState.ui.font.getTextWidth( buf, text_size ) / 2.0f;
                // Baseline comes from the layout pass: survival sits the
                // label above the hearts row (the in-strip reservation),
                // creative hugs the hotbar top.
                const UiLayoutRects &rects = globalGameState.ui.layout.rects( );
                const float ty = ( globalGameState.game_mode == GameMode_Survival && !globalGameState.vitals.dead ) ? rects.item_label.bottom : rects.item_label_low.bottom;
                globalGameState.ui.font.text_append_outlined( buf, tx, ty, text_size, white );
            }
        }
        // The MCP agent badge: the logical lines word-wrap to the badge
        // width and stack downward from the top-right anchor (each row
        // right-aligned) at the ai_status row pitch (max 8 rows) — hidden under the pause menu
        // like the item label. Line-1 rows take the state tone; line-2
        // (detail) rows are always soft near-white.
        {
            const mcp::HudBadge badge = mcp::hud_badge( globalGameState );
            if ( !badge.line1.empty( ) && !globalGameState.input.menu_open ) {
                const UiLayoutRects &rects = globalGameState.ui.layout.rects( );
                FontRenderer &font = globalGameState.ui.font;
                static const float tone_tints[ 5 ][ 4 ] = {
                    { 0.65f, 0.65f, 0.65f, 1.0f }, // Off: not connected
                    { 0.55f, 0.85f, 1.0f, 1.0f },  // Ready: waiting for /ai
                    { 1.0f, 0.82f, 0.35f, 1.0f },  // Working
                    { 0.55f, 1.0f, 0.55f, 1.0f },  // Done
                    { 1.0f, 0.5f, 0.35f, 1.0f },   // Warn
                };
                static const float detail_tint[ 4 ] = { 0.85f, 0.85f, 0.85f, 1.0f };
                const float *tone_tint = tone_tints[ static_cast<int>( badge.tone ) ];
                const auto measure = [ & ]( const std::string &s ) { return font.getTextWidth( s.c_str( ), UI_ITEM_LABEL_SIZE ); };
                const std::vector<mcp::HudRow> rows = mcp::hud_badge_rows( badge, rects.ai_status.width, measure );
                const float cap_h = font.getCapHeight( UI_ITEM_LABEL_SIZE );
                for ( size_t i = 0; i < rows.size( ); i++ ) {
                    font.text_append_outlined( rows[ i ].text.c_str( ), rects.ai_status.right( ) - measure( rows[ i ].text ),
                                               rects.ai_status.top( ) - cap_h - i * rects.ai_status.height,
                                               UI_ITEM_LABEL_SIZE, rows[ i ].detail ? detail_tint : tone_tint );
                }
            }
        }
        // The chat console: scrollback + input bar in the HUD layer. Under
        // a modal screen it already drew (and flushed) before the panels.
        if ( !chat_under_gui ) {
            repgame_draw_chat( globalGameState, globalGameState.world.renderer, globalGameState.ui.font, globalGameState.screen.ortho_center );
        }
    }
    if ( draw_hud && globalGameState.ui.holding_slot ) {
        int block_size, cell_size;
        globalGameState.survival_inventory.inventory_renderer.getBlockMetrics( block_size, cell_size );
        globalGameState.ui.overlay.draw_held_inventory_item( globalGameState.ui.held_slot, globalGameState.ui.holding_slot, globalGameState.input.mouse.absPosition.x, globalGameState.input.mouse.absPosition.y, block_size, cell_size, globalGameState.world.renderer, globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center );
    }
    // The touch controls ride the HUD layer: they self-hide while the
    // menu is up (or input.touch_ui is off), and their labels flush with
    // the HUD text below.
    if ( draw_hud ) {
        globalGameState.ui.touch.draw( globalGameState.world.renderer, globalGameState.ui.overlay.get_shader( ), globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center, globalGameState );
    }
    // Flush the HUD/inventory text layer before the pause menu: glyphs in
    // the batch rasterize at flush time, so anything still queued (item
    // label, furnace readout, slot counts) would otherwise draw over the
    // menu panel.
    globalGameState.ui.font.text_flush( globalGameState.world.renderer, globalGameState.screen.ortho_center );
    // The pause menu draws last, on top of the hotbar/inventory/held item
    // and the ImGui overlay. The sign editor shares the menu layer and
    // wins over it — while it owns text capture the menu can't open.
    if ( !run_policy().capture.enabled && globalGameState.input.menu_open ) {
        globalGameState.ui.pause.draw( globalGameState.world.renderer, globalGameState.ui.overlay.get_shader( ), globalGameState.blocksTexture, globalGameState.ui.font, globalGameState.screen.ortho_center, globalGameState );
    }
    if ( !run_policy().capture.enabled && globalGameState.ui.sign_edit.open ) {
        repgame_draw_sign_editor( globalGameState, globalGameState.world.renderer, globalGameState.ui.overlay.get_shader( ), globalGameState.ui.font, globalGameState.screen.ortho_center );
    }
    // Laser-pointer marker where the aim ray hits the world-locked UI quad.
    if ( globalGameState.vr.active && globalGameState.input.inventory_open && globalGameState.vr.pointer_on_ui ) {
        const float marker_size = 32.0f;
        const float marker_x = static_cast<float>( globalGameState.input.mouse.absPosition.x ) - globalGameState.screen.width / 2.0f - globalGameState.ui.font.getTextWidth( "+", marker_size ) / 2.0f;
        const float marker_y = globalGameState.screen.height / 2.0f - static_cast<float>( globalGameState.input.mouse.absPosition.y );
        const float white[ 4 ] = { 1.0f, 1.0f, 1.0f, 1.0f };
        globalGameState.ui.font.text_append( "+", marker_x, marker_y, marker_size, white );
    }
    globalGameState.ui.font.text_flush( globalGameState.world.renderer, globalGameState.screen.ortho_center );
}
