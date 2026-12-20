// RepGame::tick — one simulation step, as an ordered list of named phases.
// Harness-only phases (capture/fly/walktest/script/results) live in
// game_harness.cpp; the VR phases live in vr.cpp. The call order below is
// the historical tick order — do not reorder.

#include <cmath>
#include <stdlib.h>

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/audio_synth.hpp"
#include "common/dimension.hpp"
#include "common/dimension_profile.hpp"
#include "common/light.hpp"
#include "common/weather.hpp"
#include "common/block_definitions.hpp"
#include "common/utils/profile.hpp"
#include "common/world.hpp"
#include "common/utils/ray_traversal.hpp"
#include "common/utils/collision.hpp"
#include "common/utils/angles.hpp"
#include "common/multiplayer.hpp"
#include "common/harness/run_policy.hpp"
#include "common/utils/env_config.hpp"
#include "common/map_gen.hpp"
#include "common/block_update_events/TntExplodeEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/PistonEvent.hpp"
#include "common/game/game_internal.hpp"
#include "common/hopper_sim.hpp"
#include "common/piston_push.hpp"
#include "common/constants_sim.hpp"
#include "common/map_gen_consts.hpp"
#include "common/constants_player.hpp"

void RepGame::tick( ) {
    PROFILE_SCOPE( "tick" );
    if ( globalGameState.input.exitGame ) {
        // Don't bother updating the state if the game is exiting
        return;
    }
    const bool vr_drives = vr_drives_camera( );
    if ( vr_drives ) {
        // VR controller state lands on the shared Input fields before anything
        // else reads them this tick.
        process_vr_input( );
        update_vr_ui_pointer( );
    }
    // Touch controls housekeeping: drops held pointers when the menu
    // opens or the touch UI is switched off.
    globalGameState.ui.touch.tick( globalGameState.input );
    advance_clocks( );
    resolve_pending_spawn( );
    apply_harness_camera_pins( );
    // Snapshot the camera transform as it was at the end of the previous tick, so the
    // render loop can interpolate between this and the freshly-computed transform below.
    globalGameState.camera.snapshot_prev( );
    // Inbound network state is simulation input: pump it only at tick
    // ownership boundaries, before block updates and selection raycasts.
    globalGameState.multiplayer.process_events( globalGameState );
    process_hotbar_scroll( );
    // Apply pending block updates before recomputing the selection so the
    // cursor reflects the post-destruction world. Player clicks queue events
    // tagged with the current tick, which processAllBlockUpdates defers until
    // the next tick (it skips events with tick_number >= current_tick); so
    // the destroy queued last tick is applied here, before the ray cast below.
    RepGame::process_block_updates( );
    close_out_of_reach_containers( );
    repgame_tick_sign_editor( globalGameState );
    repgame_tick_chat( globalGameState );
    if ( RepGame::should_lock_pointer( ) || run_policy().capture.enabled ) {
        if ( !run_policy().capture.enabled ) {
            RepGame::process_mouse_events( );
        }
        update_block_selection( );
    } else {
        // Pointer unlocked (inventory open): abandon any in-progress mining,
        // and drop un-applied look motion so it can't drift the camera later.
        globalGameState.block_mining.progress_ticks = 0.0f;
        reset_look_smoothing( );
    }
    update_break_progress( );
    recenter_mouse( );
    apply_harness_input_overrides( );
    if ( vr_drives ) {
        apply_vr_head_angles( );
    }
    // Refresh camera.movement (and the view matrices) from the current angle_H
    // before consuming it: process_movement builds the player's velocity from
    // camera.movement, so it must reflect this tick's angle_H rather than the
    // previous tick's. Running camera angle first keeps the walk direction in
    // sync with the look direction.
    RepGame::process_camera_angle( );
    RepGame::process_movement( );
    tick_vitals( );
    repgame_portal_tick( globalGameState );
    tick_entities( );
    // Container sim: furnaces burn/cook and hoppers push/pull under
    // container_authority — singleplayer ticks everything; in multiplayer
    // the container-lease holder ticks and uploads CONTAINER_STATE.
    repgame_tick_containers( globalGameState );
    // Tick-driven furnace changes (singleplayer) and inbound container
    // writes (multiplayer) converge here: icons follow the live contents —
    // the net layer never touches UI state directly.
    repgame_chest_sync_icons( globalGameState );
    repgame_furnace_sync_icons( globalGameState );
    repgame_hopper_sync_icons( globalGameState );
    repgame_armor_sync_icons( globalGameState );
    RepGame::process_pressure_plates( );
    tick_fly_flight( );
    tick_input_latches( );
    RepGame::process_inventory_events( );
    tick_harness_reporting( );
}

// REPGAME_WEATHER=<clear|cloudy|overcast|rain|thunderstorm> forces+freezes
// the weather locally and
// overrides server snapshots; capture mode pins CLEAR unless the var is
// set. Returns the forced kind or WEATHER_COUNT. Client-only (the harness
// and env layers don't link server-side).
static WeatherKind weather_forced_kind( ) {
    const WeatherKind forced = weather_kind_from_name( env_get( "REPGAME_WEATHER" ) );
    if ( forced != WEATHER_COUNT ) {
        return forced;
    }
    // Captures stay deterministic: overcast rolls would change every shot.
    return run_policy( ).capture.enabled ? WEATHER_CLEAR : WEATHER_COUNT;
}

void RepGame::advance_clocks( ) {
    globalGameState.tick_number++;
    // Music scheduling + one-shot SFX reaping (no-op without REPGAME_AUDIO).
    // The dimension's music set selects the rotation (nether tracks play
    // underground in the nether band). Cave ambience detection reuses the
    // packed light volume: one O(1) probe of the sky channel at the head
    // cell — 0 means fully enclosed (deep cave or sealed unlit interior),
    // which is the whole "in a cave" test. A still-loading/unloaded chunk
    // reports -1 and counts as open air.
    const glm::ivec3 head_cell( ( int )floor( globalGameState.camera.pos.x ),
                                ( int )floor( globalGameState.camera.pos.y ),
                                ( int )floor( globalGameState.camera.pos.z ) );
    const bool in_cave = globalGameState.world.chunkLoader.light_probe( head_cell, LIGHT_CHANNEL_SKY ) == 0;
    audio_tick( globalGameState.tick_number, dimension_profile( dimension_of_pos( globalGameState.camera.pos ) )->music_set, in_cave );
    // Feed the tick to the light pool: the BFS starve window measures backlog
    // age in ticks so the seed hot paths never read the clock.
    globalGameState.world.chunkLoader.light_note_tick( globalGameState.tick_number );
    // Day/night clock; light_daylight_factor() maps it to u_Daylight.
    globalGameState.world_time++;
    // Weather clock: REPGAME_WEATHER forces+freezes a kind (capture mode
    // pins CLEAR via weather_forced_kind). Otherwise the singleplayer
    // client is the weather authority; a multiplayer client only counts
    // down locally until the server's sync (weather sync lands with the
    // protocol work).
    const WeatherKind forced_weather = weather_forced_kind( );
    if ( forced_weather != WEATHER_COUNT ) {
        globalGameState.weather.prev = forced_weather;
        globalGameState.weather.kind = forced_weather;
        globalGameState.weather.transition_ticks = weather_profile( forced_weather )->transition_ticks;
        globalGameState.weather.transition_elapsed = globalGameState.weather.transition_ticks;
    } else if ( globalGameState.multiplayer.is_active( ) ) {
        weather_count_down( globalGameState.weather );
    } else {
        if ( globalGameState.weather_rng == 0 ) {
            globalGameState.weather_rng = static_cast<uint32_t>( globalGameState.world_time ) * 2654435761u | 1u;
        }
        // Natural rolls are silent — the arrive_msg chat line is reserved
        // for /weather changes (SP chats it in dbgcmd::set_weather, MP
        // gets it from the server's chat broadcast).
        weather_tick( globalGameState.weather, globalGameState.weather_rng );
    }

    // Thunder + rain ambience at the camera's dimension (weatherless dims
    // resolve the CLEAR row: thunder/precipitation 0, everything idles).
    repgame_tick_weather_audio( globalGameState, in_cave );
}

// Thunder schedule: strikes are the pure world-clock function
// weather_lightning_at; each strike carries one distance (hashed off the
// bucket) that dims the flash and sets the rumble's delay
// (linear in distance) and gain (inverse-distance), so near
// strikes flash bright and rumble soon/loud, far ones faint and late.
// The SFX clip is chosen by the same distance (near/mid/far pools).
// A fixed 8-deep queue — storms never stack more than a couple.
struct PendingThunder {
    long play_tick = 0;
    float gain = 0.0f;
    const char *sfx = nullptr;
};
static PendingThunder pending_thunders[ 8 ];
static int pending_thunder_count = 0;
// Rain ambience voices: the rain clips are only ~2 s long, so a single
// replayed clip pulses with an audible gap. Instead a new random variant
// starts every RAIN_VOICE_INTERVAL (jittered, slight pitch spread) while
// the older ones are still playing — 3ish overlapping voices blend into a
// continuous wash, and gain changes land within one interval.
#define RAIN_VOICES 4
#define RAIN_VOICE_GAIN 0.6f
static uint64_t rain_sfx_handles[ RAIN_VOICES ] = { };
static long rain_next_voice_tick = 0;
static int rain_voice_slot = 0;
static uint32_t rain_voice_rng = 0x2545F491u;
// Wind ambience voices: the generated clip is WIND_CLIP_SECONDS long with a
// Hann window, so starting a new voice every ~half clip keeps ~3 voices in
// flight summing to a constant wash (WIND_GAIN scales the whole loop down
// under the storm SFX).
#define WIND_VOICES 3
// Wind ambience a couple dB under the rain loop: rain clips measure
// ~0.031 RMS x RAIN_VOICE_GAIN(0.6) x ~3 overlapping voices ~= 0.032; a
// wind clip normalized to 0.15 RMS -> 0.15 x 0.07 ~= 0.011 in the mix.
#define WIND_GAIN 0.07f
static uint64_t wind_sfx_handles[ WIND_VOICES ] = { };
static long wind_next_voice_tick = 0;
static int wind_voice_slot = 0;
static uint32_t wind_voice_rng = 0x31A8C4E7u;
static float wind_last_gain = 0.0f;
// ImGui tuning multiplier on WIND_GAIN (Sky / Weather section).
static float wind_gain_tune = 1.0f;

void repgame_tick_weather_audio( RepGameState &gs, const bool in_cave ) {
    const WeatherEffects fx = weather_effects( gs.weather, dimension_of_pos( gs.camera.pos ) );
    if ( fx.thunder > 0.0f ) {
        WeatherStrike s;
        if ( weather_lightning_at( gs.world_time, fx.thunder, &s ) && pending_thunder_count < 8 ) {
            pending_thunders[ pending_thunder_count++ ] =
                { gs.tick_number + lround( weather_lightning_thunder_delay_s( s.distance ) * UPS_RATE ),
                  weather_lightning_thunder_gain( s.distance ),
                  weather_lightning_thunder_sfx( s.distance ) };
        }
    }
    for ( int i = 0; i < pending_thunder_count; ) {
        if ( gs.tick_number >= pending_thunders[ i ].play_tick ) {
            audio_play_sfx_gain( pending_thunders[ i ].sfx, pending_thunders[ i ].gain );
            pending_thunders[ i ] = pending_thunders[ --pending_thunder_count ];
        } else {
            i++;
        }
    }

    // Rain ambience: overlapping short clips (see RAIN_VOICES). Snow is silent — the snow
    // fraction at the camera mutes the loop where precipitation falls as
    // snow (M4's occlusion/snow map feeds precip_snow_at_camera).
    const float rain_gain = fx.precipitation * ( 1.0f - repgame_precip_snow_at_camera( gs ) ) *
                            ( 1.0f - repgame_precip_dry_at_camera( gs ) ) *
                            ( repgame_precip_roofed_at_camera( gs ) ? 0.3f : 1.0f );
    if ( rain_gain >= 0.02f ) {
        if ( gs.tick_number >= rain_next_voice_tick ) {
            // Round-robin: voices start in slot order, so the next slot
            // holds the oldest voice (normally already finished).
            const int slot = rain_voice_slot;
            rain_voice_slot = ( rain_voice_slot + 1 ) % RAIN_VOICES;
            audio_sfx_stop( rain_sfx_handles[ slot ] );
            rain_sfx_handles[ slot ] = audio_play_sfx_handle( "weather_rain", rain_gain * RAIN_VOICE_GAIN, 0.06f );
            rain_voice_rng ^= rain_voice_rng << 13;
            rain_voice_rng ^= rain_voice_rng >> 17;
            rain_voice_rng ^= rain_voice_rng << 5;
            const float u = static_cast<float>( rain_voice_rng & 0xFFFF ) / 65536.0f;
            // 0.55-0.8 s apart: ~3 of the ~2 s clips overlap at any time.
            rain_next_voice_tick = gs.tick_number + static_cast<long>( ( 0.55f + 0.25f * u ) * UPS_RATE );
        }
    } else {
        for ( uint64_t &h : rain_sfx_handles ) {
            if ( h != 0 ) {
                audio_sfx_stop( h );
                h = 0;
            }
        }
        rain_next_voice_tick = 0;
    }

    // Wind ambience: gains with the weather `wind` column, muted under a
    // roof and nearly silent in a sealed cave (in_cave is the skylight
    // probe computed in advance_clocks).
    const float w_t = fminf( fmaxf( ( fx.wind - 0.15f ) / ( 1.0f - 0.15f ), 0.0f ), 1.0f );
    const float wind_gain = WIND_GAIN * wind_gain_tune * ( w_t * w_t * ( 3.0f - 2.0f * w_t ) ) *
                            ( repgame_precip_roofed_at_camera( gs ) ? 0.35f : 1.0f ) *
                            ( in_cave ? 0.15f : 1.0f );
    wind_last_gain = wind_gain;
    if ( wind_gain >= 0.02f ) {
        if ( gs.tick_number >= wind_next_voice_tick ) {
            const int slot = wind_voice_slot;
            wind_voice_slot = ( wind_voice_slot + 1 ) % WIND_VOICES;
            audio_sfx_stop( wind_sfx_handles[ slot ] );
            wind_sfx_handles[ slot ] = audio_play_sfx_handle( "weather_wind", wind_gain, 0.08f );
            wind_voice_rng ^= wind_voice_rng << 13;
            wind_voice_rng ^= wind_voice_rng >> 17;
            wind_voice_rng ^= wind_voice_rng << 5;
            const float u = static_cast<float>( wind_voice_rng & 0xFFFF ) / 65536.0f;
            // ~half a clip apart, jittered +-1.5 s.
            wind_next_voice_tick = gs.tick_number + static_cast<long>( ( WIND_CLIP_SECONDS / 2.0f - 1.5f + 3.0f * u ) * UPS_RATE );
        }
    } else {
        for ( uint64_t &h : wind_sfx_handles ) {
            if ( h != 0 ) {
                audio_sfx_stop( h );
                h = 0;
            }
        }
        wind_next_voice_tick = 0;
    }
}

// The last computed wind-ambience gain (debug overlay readout).
float repgame_weather_wind_gain( ) {
    return wind_last_gain;
}

// The ImGui wind-gain tuning multiplier (Sky / Weather section).
float repgame_weather_wind_gain_tune( ) {
    return wind_gain_tune;
}
void repgame_weather_wind_gain_tune_set( float v ) {
    wind_gain_tune = v;
}

void RepGame::resolve_pending_spawn( ) {
    repgame_resolve_pending_spawn( globalGameState );
}

// The body of RepGame::resolve_pending_spawn as a free function so rep_tests
// can drive it. Fresh spawn: the terrain-height estimate in
// initializeGameState can't see structure blocks (trees, features). Once
// every cell in the spawn column reports real generated data, stand on the
// topmost colliding block so the player never starts inside a trunk or
// spire. With spawn_point_set the target is the recorded bed instead:
// stand on the bed top, or fall back to the world-spawn column when the
// bed is missing or obstructed.
void repgame_resolve_pending_spawn( RepGameState &state ) {
    CameraState &cam = state.camera;
    if ( !state.spawn_pending ) {
        return;
    }
    if ( state.spawn_point_set && !state.spawn_world_pending ) {
        // Bed respawn: stand the player on the bed cell once its column
        // reports real data. A missing or obstructed bed clears the
        // point and falls through to the world-spawn scan.
        const glm::ivec3 bed = state.spawn_point;
        const BlockState bed_bs = state.world.get_loaded_block( bed );
        if ( bed_bs.id == LAST_BLOCK_ID ) {
            // The column isn't generated yet: keep the camera over it so
            // the chunk window centers there, and retry next tick.
            cam.pos.x = bed.x + 0.5;
            cam.pos.z = bed.z + 0.5;
            return;
        }
        if ( block_definition_get_definition( bed_bs.id )->is_bed ) {
            glm::dvec3 eye( bed.x + 0.5, Collision::block_collision_top( state.world, bed ) + PLAYER_EYE_HEIGHT, bed.z + 0.5 );
            for ( int tries = 0; tries < 4 && Collision::collides_at( state.world, eye, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ); tries++ ) {
                eye.y += 1.0;
            }
            if ( !Collision::collides_at( state.world, eye, PLAYER_HEIGHT, PLAYER_EYE_HEIGHT ) ) {
                cam.pos = eye;
                cam.y_speed = 0.0;
                state.spawn_pending = false;
                return;
            }
        }
        // Bed gone or unreachable: forget the point and respawn at the
        // world-spawn column (camera re-aimed so that column loads).
        state.spawn_point_set = false;
        cam.pos = glm::dvec3( 0.5, ceil( MapGen::maxTerrainHeight( DIM_OVERWORLD ) ) + 2.0, 0.5 );
    }
    const int top_bound = ( int )ceil( MapGen::maxTerrainHeight( DIM_OVERWORLD ) );
    for ( int y = top_bound; y >= BEDROCK_LEVEL; y-- ) {
        const BlockState bs = state.world.get_loaded_block( glm::ivec3( 0, y, 0 ) );
        if ( bs.id == LAST_BLOCK_ID ) {
            break; // Some chunk in the column isn't generated yet — retry next tick.
        }
        if ( block_definition_get_definition( bs.id )->collides_with_player ) {
            cam.pos.x = 0.5;
            cam.pos.z = 0.5;
            cam.pos.y = y + 1.0 + PLAYER_EYE_HEIGHT + 0.5;
            cam.y_speed = 0.0;
            state.spawn_pending = false;
            state.spawn_world_pending = false;
            break;
        }
    }
}

void RepGame::process_hotbar_scroll( ) {
    Input &in = globalGameState.input;
    const int wheel_diff = in.mouse.previousPosition.wheel_counts - in.mouse.currentPosition.wheel_counts;
    if ( wheel_diff != 0 && !in.menu_open ) {
        if ( in.inventory_open && globalGameState.game_mode == GameMode_Creative ) {
            globalGameState.ui.creative.incrementSelectedPage( wheel_diff );
        } else {
            ItemID holdingBlock = globalGameState.hotbar.incrementSelectedSlot( wheel_diff );
            globalGameState.ui.overlay.set_holding_item( holdingBlock );
        }
    }
}

void RepGame::close_out_of_reach_containers( ) {
    Input &in = globalGameState.input;
    // Close an open chest when the block is gone (broken by anyone), its
    // chunk unloaded, or the player walked out of reach. A paired chest
    // closes when either half is out of reach or the pair breaks up.
    if ( globalGameState.ui.chest.open ) {
        bool chest_gone = false;
        double dist;
        if ( globalGameState.ui.chest.paired ) {
            glm::ivec3 left_pos, right_pos;
            chest_gone = !globalGameState.world.get_chest_pair( globalGameState.ui.chest.pos, left_pos, right_pos ) ||
                         left_pos != globalGameState.ui.chest.pos || right_pos != globalGameState.ui.chest.pos2;
            const glm::dvec3 center1 = glm::dvec3( globalGameState.ui.chest.pos ) + glm::dvec3( 0.5 );
            const glm::dvec3 center2 = glm::dvec3( globalGameState.ui.chest.pos2 ) + glm::dvec3( 0.5 );
            dist = std::max( glm::length( globalGameState.camera.pos - center1 ), glm::length( globalGameState.camera.pos - center2 ) );
        } else {
            const BlockState chest_state = globalGameState.world.get_loaded_block( globalGameState.ui.chest.pos );
            chest_gone = !block_is_chest( chest_state.id );
            const glm::dvec3 chest_center = glm::dvec3( globalGameState.ui.chest.pos ) + glm::dvec3( 0.5 );
            dist = glm::length( globalGameState.camera.pos - chest_center );
        }
        if ( chest_gone || dist > REACH_DISTANCE + 2.0 ) {
            RepGame::close_chest( globalGameState );
            in.inventory_open = false;
        }
    }

    // Same for an open furnace: closes when the block is gone (broken by
    // anyone), its chunk unloaded, or the player walks out of reach.
    if ( globalGameState.ui.furnace.open ) {
        const BlockState furnace_state = globalGameState.world.get_loaded_block( globalGameState.ui.furnace.pos );
        const glm::dvec3 furnace_center = glm::dvec3( globalGameState.ui.furnace.pos ) + glm::dvec3( 0.5 );
        const double dist = glm::length( globalGameState.camera.pos - furnace_center );
        if ( !block_is_furnace( furnace_state.id ) || dist > REACH_DISTANCE + 2.0 ) {
            RepGame::close_furnace( globalGameState );
            in.inventory_open = false;
        }
    }

    // Same for an open hopper.
    if ( globalGameState.ui.hopper.open ) {
        const BlockState hopper_state = globalGameState.world.get_loaded_block( globalGameState.ui.hopper.pos );
        const glm::dvec3 hopper_center = glm::dvec3( globalGameState.ui.hopper.pos ) + glm::dvec3( 0.5 );
        const double dist = glm::length( globalGameState.camera.pos - hopper_center );
        if ( !block_is_hopper( hopper_state.id ) || dist > REACH_DISTANCE + 2.0 ) {
            RepGame::close_hopper( globalGameState );
            in.inventory_open = false;
        }
    }

    // Same for an open crafting table: closes when the block is gone (broken
    // by anyone), its chunk unloaded, or the player walks out of reach.
    if ( globalGameState.ui.crafting.table_open ) {
        const BlockState table_state = globalGameState.world.get_loaded_block( globalGameState.ui.crafting.table_pos );
        const glm::dvec3 table_center = glm::dvec3( globalGameState.ui.crafting.table_pos ) + glm::dvec3( 0.5 );
        const double dist = glm::length( globalGameState.camera.pos - table_center );
        if ( table_state.id != CRAFTING_TABLE || dist > REACH_DISTANCE + 2.0 ) {
            repgame_crafting_return_grid( globalGameState );
            in.inventory_open = false;
        }
    }
}

void RepGame::update_block_selection( ) {
    BlockSelection &sel = globalGameState.block_selection;
    // The raycast also runs in capture mode so the selection box matches
    // what was on screen when the view was F12'd (the camera is pinned
    // above, so the ray is deterministic).
    int whichFace = 0;
    glm::dvec3 ray_origin = globalGameState.camera.pos;
    glm::dvec3 pos_with_reach = ray_origin + ( glm::dvec3( globalGameState.camera.look ) * static_cast<double>( REACH_DISTANCE ) );
    if ( globalGameState.vr.active && globalGameState.vr.input.aim_valid ) {
        // The right controller's aim pose (tracking space) becomes the
        // selection ray, rebased into world space by the body yaw.
        const glm::mat4 R_body = glm::rotate( glm::mat4( 1.0f ), glm::radians( -globalGameState.vr.body_yaw ), glm::vec3( 0.0f, 1.0f, 0.0f ) );
        ray_origin = globalGameState.camera.pos + glm::dvec3( glm::vec3( R_body * glm::vec4( globalGameState.vr.input.aim_position, 0.0f ) ) );
        const glm::vec3 dir = glm::normalize( glm::vec3( R_body * glm::vec4( globalGameState.vr.input.aim_orientation * glm::vec3( 0.0f, 0.0f, -1.0f ), 0.0f ) ) );
        pos_with_reach = ray_origin + glm::dvec3( dir ) * static_cast<double>( REACH_DISTANCE );
    }
    // Keep the ray for the mob hit test in process_mouse_events (next
    // tick; the ray is recomputed every tick so it's at most 1 tick old).
    sel.ray_origin = ray_origin;
    sel.ray_dir = glm::normalize( pos_with_reach - ray_origin );
    const ItemID selected_block = globalGameState.hotbar.getSelectedItem( );
    // The water pick ray also runs for boat items, which place on water
    // like can_float_on_water blocks.
    const VehicleType held_vehicle_type = vehicle_type_for_item( selected_block );
    const bool pick_water =
        ( item_is_block( selected_block ) && block_definition_get_definition( static_cast<BlockID>( selected_block ) )->can_float_on_water ) ||
        ( held_vehicle_type != VEHICLE_TYPE_COUNT && vehicle_type_def( held_vehicle_type ).physics == VehiclePhysics::WATER );
    // Holding scaffolding turns scaffold cells' lateral faces into pick
    // panels so change_block can tell a side click from a top click;
    // other holds keep the frame-only pick and its interior click-through.
    const bool scaffold_sides =
        item_is_block( selected_block ) && block_definition_get_definition( static_cast<BlockID>( selected_block ) )->is_scaffolding;
    double hit_t = 0.0;
    sel.selectionInBounds = RayTraversal::find_block_from_to( globalGameState.world, ray_origin, pos_with_reach, sel.pos_destroy, &whichFace, 0, &hit_t, scaffold_sides );

    // Moving piston parts are kinematic bodies, not voxel geometry. Give
    // them a coarse shaped pick when the body is closer than the voxel hit;
    // the resulting target remains the logical base cell so block updates
    // never have to address a fractional body position.
    BlockBodies::PistonPick piston_pick;
    const double piston_pick_max_t = sel.selectionInBounds ? hit_t : static_cast<double>( REACH_DISTANCE );
    if ( globalGameState.world.bodies.raycast_piston_pick( globalGameState.world, ray_origin, sel.ray_dir, piston_pick_max_t, &piston_pick ) ) {
        sel.selectionInBounds = 1;
        sel.pos_destroy = piston_pick.pos;
        whichFace = piston_pick.face;
        hit_t = piston_pick.dist;
    }
    // A moving head's placeholder cell and its body both canonicalize to the
    // piston base. Without that, tiny distance changes could alternate the
    // selected cell between head and base and continually restart mining.
    if ( sel.selectionInBounds && globalGameState.world.get_loaded_block( sel.pos_destroy ).id == MOVING_PISTON ) {
        sel.pos_destroy = piston_break_target( globalGameState, sel.pos_destroy );
    }

    sel.face = whichFace;
    sel.pos_create = RayTraversal::placement_cell( sel.pos_destroy, whichFace );
    // Exact hit position inside the cell — the stair half placement rule
    // reads the y fraction. t is along the normalized look direction.
    const glm::dvec3 hit_pos = ray_origin + sel.ray_dir * hit_t;
    sel.hit_y_in_cell = sel.selectionInBounds ? hit_pos.y - sel.pos_destroy.y : 0.0;
    // The mob/cart resolve compares hitbox entries against the pick-shape
    // hit distance, not the cell boundary — a cart inside its rail's cell
    // would otherwise always lose to the rail under it.
    sel.block_hit_dist = sel.selectionInBounds ? hit_t : REACH_DISTANCE;

    if ( pick_water ) {
        int whichFace_water = 0;
        sel.floatSelectionInBounds = RayTraversal::find_block_from_to( globalGameState.world, ray_origin, pos_with_reach, sel.pos_destroy_water, &whichFace_water, 1 );
        sel.pos_create_water = RayTraversal::placement_cell( sel.pos_destroy_water, whichFace_water );
    } else {
        sel.floatSelectionInBounds = 0;
    }

    if ( item_is_bucket( selected_block ) ) {
        // Buckets pick fluids: pos_fluid is the fluid cell under the
        // crosshair (scoop target / pour-back target), pos_fluid_create the
        // cell beside the hit face a pour lands in. The empty bucket casts
        // the mode-3 ray — flowing cells are transparent so a fall or
        // shallow flow can't shadow the source behind them — while a
        // filled bucket keeps mode 2 so a pour can aim at the flow itself.
        int whichFace_fluid = 0;
        const int mode = item_bucket_fluid( selected_block ) == LAST_BLOCK_ID ? 3 : 2;
        sel.fluidSelectionInBounds = RayTraversal::find_block_from_to( globalGameState.world, ray_origin, pos_with_reach, sel.pos_fluid, &whichFace_fluid, mode );
        sel.pos_fluid_create = RayTraversal::placement_cell( sel.pos_fluid, whichFace_fluid );
    } else {
        sel.fluidSelectionInBounds = 0;
    }

    // A mob under the crosshair beats the block behind/under it: clears
    // the block selection so the outline (and any place/pick) doesn't
    // reach through the mob.
    RepGame::resolve_target_mob( globalGameState, ray_origin );
    globalGameState.world.set_selected_block( sel.pos_destroy, sel.selectionInBounds );
}

// Drop any un-applied look motion and the dt baseline. Called when the
// pointer isn't lockable (inventory/menu open, exiting, capture) so leftover
// motion can't drift the camera on relock and the next dt starts at 0.
void RepGame::reset_look_smoothing( ) {
    Input &in = globalGameState.input;
    in.mouse.pending_dx = 0.0f;
    in.mouse.pending_dy = 0.0f;
    in.mouse.last_look_us = 0;
    // Also consume the raw motion: cursor moves made while unlocked must not
    // land as a look jump when the pointer relocks.
    in.mouse.previousPosition.x = in.mouse.currentPosition.x;
    in.mouse.previousPosition.y = in.mouse.currentPosition.y;
}

void RepGame::apply_mouse_look_dt( const float dt_s ) {
    Input &in = globalGameState.input;
    // Consume the motion accumulated since the last call (per-tick SDL poll or
    // per-frame peel): prev re-baselines to cur so a later call in the same
    // tick/frame only sees new motion. The pending delta goes through a
    // time-based exponential smoother so the response is identical at any
    // call rate; smoothing_ms <= 0 applies the motion raw.
    in.mouse.pending_dx += in.mouse.currentPosition.x - in.mouse.previousPosition.x;
    in.mouse.pending_dy += in.mouse.currentPosition.y - in.mouse.previousPosition.y;
    in.mouse.previousPosition.x = in.mouse.currentPosition.x;
    in.mouse.previousPosition.y = in.mouse.currentPosition.y;
    const float k = in.mouse.smoothing_ms <= 0.0f ? 1.0f : 1.0f - expf( -dt_s * 1000.0f / in.mouse.smoothing_ms );
    const float dx = in.mouse.pending_dx * k;
    const float dy = in.mouse.pending_dy * k;
    in.mouse.pending_dx -= dx;
    in.mouse.pending_dy -= dy;
    // Snap the exponential tail to zero instead of decaying forever.
    if ( fabsf( in.mouse.pending_dx ) < 1e-4f ) {
        in.mouse.pending_dx = 0.0f;
    }
    if ( fabsf( in.mouse.pending_dy ) < 1e-4f ) {
        in.mouse.pending_dy = 0.0f;
    }
    // Both angle and prev_angle are shifted by the same delta, so the
    // renderer's mix(prev, cur, alpha) shows mouse rotation immediately
    // while every other angle change still interpolates.
    if ( globalGameState.vr.active ) {
        // VR: the mouse turns the body, not the head — horizontal
        // motion maps to body_yaw (the head's own orientation comes
        // from the HMD), vertical motion does nothing.
        globalGameState.vr.body_yaw = wrap_degrees_360( globalGameState.vr.body_yaw + dx * MOUSE_SENSITIVITY );
    } else {
        const float d_H = dx * MOUSE_SENSITIVITY;
        globalGameState.camera.angle_H = wrap_degrees_360( globalGameState.camera.angle_H + d_H );
        globalGameState.camera.prev_angle_H = wrap_degrees_360( globalGameState.camera.prev_angle_H + d_H );
        // FRONT faces the player with the view pitch mirrored, so invert the
        // vertical mouse axis there to keep "mouse up tilts the view up".
        const float pitch_sign = effective_camera_mode( globalGameState ) == CAMERA_FRONT ? -1.0f : 1.0f;
        const float want_V = pitch_sign * dy * MOUSE_SENSITIVITY;
        const float raw_V = globalGameState.camera.angle_V + want_V;
        const float new_V = fminf( CAMERA_PITCH_UP_LIMIT, fmaxf( CAMERA_PITCH_DOWN_LIMIT, raw_V ) );
        const float applied_V = new_V - globalGameState.camera.angle_V;
        globalGameState.camera.angle_V = new_V;
        globalGameState.camera.prev_angle_V += applied_V;
        if ( new_V != raw_V ) {
            // The pitch limit ate part of the motion: drop the rest of the
            // pending vertical delta so it can't wind up against the clamp
            // and release the view when the player reverses.
            in.mouse.pending_dy = 0.0f;
        }
    }
}

void RepGame::apply_mouse_look( ) {
    // dt since the last apply drives the exponential smoother: called once
    // per tick and once per rendered frame, so the wall-clock gap is what
    // keeps the response frame-rate independent. First call (or first after
    // a reset) gets dt = 0; the 0.1s clamp bounds catch-up after stalls.
    const long long now = repgame_now_us( );
    float dt_s = 0.0f;
    if ( globalGameState.input.mouse.last_look_us != 0 ) {
        dt_s = static_cast<float>( now - globalGameState.input.mouse.last_look_us ) / 1e6f;
        if ( dt_s < 0.0f ) {
            dt_s = 0.0f;
        } else if ( dt_s > 0.1f ) {
            dt_s = 0.1f;
        }
    }
    globalGameState.input.mouse.last_look_us = now;
    apply_mouse_look_dt( dt_s );
}

void RepGame::apply_frame_look( ) {
    if ( globalGameState.input.exitGame || capture_mode( ) || run_policy( ).capture.enabled || !should_lock_pointer( ) ) {
        reset_look_smoothing( );
        return;
    }
    apply_mouse_look( );
}

void RepGame::update_break_progress( ) {
    // Feed mining progress to the selection overlay so the block shows crack
    // damage while the left button is held.
    float break_progress = 0.0f;
    if ( globalGameState.block_mining.progress_ticks > 0.0f ) {
        const float break_ticks = block_definition_get_definition( globalGameState.block_mining.id )->hardness * static_cast<float>( UPS_RATE );
        break_progress = break_ticks > 0.0f ? globalGameState.block_mining.progress_ticks / break_ticks : 0.0f;
    }
    globalGameState.world.mouseSelection.set_break_progress( break_progress );
}

void RepGame::recenter_mouse( ) {
    Input &in = globalGameState.input;
    // Shift cur AND prev by the same offset instead of pinning cur to center:
    // the not-yet-applied delta (cur - prev) is what apply_mouse_look_dt
    // consumes, so a raw cur=center would silently discard motion that
    // arrived since the per-frame look sample.
    const float off_x = globalGameState.screen.width / 2.0f - in.mouse.currentPosition.x;
    const float off_y = globalGameState.screen.height / 2.0f - in.mouse.currentPosition.y;
    in.mouse.currentPosition.x += off_x;
    in.mouse.currentPosition.y += off_y;
    in.mouse.previousPosition.x += off_x;
    in.mouse.previousPosition.y += off_y;
}

void RepGame::tick_entities( ) {
    RepGameState &gs = globalGameState;
    // Mob physics + wander/chase AI run on the same tick cadence as the
    // player. Frozen in capture mode and when the feet chunk isn't live.
    // The input marks the player targetable only when hostile mobs are
    // enabled and the player isn't no-clipping; the output carries melee
    // hits + creeper explosions back here.
    MobTickInput mob_in;
    mob_in.player_targetable = RepGame::player_targetable( gs );
    mob_in.world_time = gs.world_time;
    mob_in.player_eye_height = static_cast<float>( gs.camera.eye_height );
    mob_in.player_height = static_cast<float>( gs.camera.player_height );
    mob_in.player_pushable = !gs.input.no_clip && gs.camera.riding_vehicle == 0 && !gs.vitals.dead && !gs.spawn_pending;
    // The held item tempts breedable livestock toward the player.
    mob_in.player_no_clip = gs.input.no_clip;
    mob_in.held_item = gs.hotbar.getSelectedItem( );
    // Undead burning reads the overworld weather row — the one blended
    // WeatherState drives every weathered dimension's effects identically,
    // and nether/end types never burn.
    mob_in.mob_daylight_scale = weather_effects( gs.weather, DIM_OVERWORLD ).mob_daylight_scale;
    // Owned hostiles also consider remote players (positions + targetable
    // flags come from the PLAYER_LOCATION stream).
    if ( gs.multiplayer.multiplayer_mode( ) ) {
        gs.world.multiplayer_avatars.fill_remote_targets( mob_in.remote_targets, dimension_of_pos( gs.camera.pos ) );
    }
    MobTickOutput mob_out;
    gs.world.mobs.tick( gs.world, gs.camera.pos, &mob_in, &mob_out );
    // Crowd collision is positional only: MobManager terrain-resolves the
    // push, while camera state remains owned here. It intentionally does not
    // feed horizontal_vel or fall damage.
    gs.camera.pos += mob_out.player_push;
    // A mob that landed on farmland tramples it back to dirt — the crop on
    // top pops through the neighbour-update kill path. Grazing sheep leave
    // the same grass→dirt conversion (their wool regrows on the finish).
    // Both are natural writes: a mob write must not flag the chunk
    // player_edited or every natural standing in it becomes "kept
    // livestock" under the pen rule.
    for ( const glm::ivec3 &pos : mob_out.tramples ) {
        repgame_convert_block_natural( gs, pos, DIRT );
    }
    for ( const glm::ivec3 &pos : mob_out.grazes ) {
        repgame_convert_block_natural( gs, pos, DIRT );
    }
    // Falling blocks + primed TNT bodies integrate on the same cadence.
    gs.world.bodies.tick( gs );
    // Vehicles: rail following, derailment and pushing. A riding player
    // feeds the cart their forward intent and is never counted as a
    // shoving body; the seat follow runs right after the cart tick.
    Vehicles::VehicleTickInput vehicle_in;
    vehicle_in.rider_vehicle = gs.camera.riding_vehicle;
    vehicle_in.rider_push = gs.camera.rider_push;
    vehicle_in.rider_forward = gs.camera.rider_forward;
    vehicle_in.rider_turn = gs.camera.rider_turn;
    vehicle_in.player_feet = gs.camera.pos - glm::dvec3( 0.0, PLAYER_EYE_HEIGHT, 0.0 );
    vehicle_in.player_width = PLAYER_WIDTH;
    vehicle_in.player_height = PLAYER_HEIGHT;
    vehicle_in.player_no_clip = gs.input.no_clip || gs.camera.riding_vehicle != 0;
    // Remote players shove owned empty vehicles with the same overlap rule.
    if ( gs.multiplayer.multiplayer_mode( ) ) {
        gs.world.multiplayer_avatars.fill_remote_feet( vehicle_in.extra_pushers, dimension_of_pos( gs.camera.pos ) );
    }
    gs.world.vehicles.tick( gs, vehicle_in );
    repgame_vehicle_ride_follow( gs );
    // Remote riders: seat each avatar in its cart's eased position.
    if ( gs.multiplayer.multiplayer_mode( ) ) {
        gs.world.multiplayer_avatars.apply_vehicle_seats( gs.world.vehicles );
    }
    // Dropped item entities: physics, merge, magnet/pickup, despawn.
    gs.world.items.tick( gs );
    // Arrow projectiles: ballistic flight, block sticking, mob hits.
    ArrowEntities::ArrowTickOutput arrow_out;
    gs.world.arrows.tick( gs, &arrow_out, &mob_in.remote_targets );
    // Locally thrown ender pearls teleport this client at their impact
    // point. Remote mirrors don't simulate, and adopted pearls carry no
    // teleport right (the original thrower owned that).
    for ( const ArrowEntities::EnderPearlLand &land : arrow_out.pearl_lands ) {
        repgame_ender_pearl_teleport( gs, land.pos, land.normal );
    }
    // Arrow mob hits reuse the melee path: a local mob takes hurt + drops;
    // a remote-owned mob gets the ENTITY_ACTION forwarded to its owner.
    for ( const ArrowEntities::ArrowMobHit &hit : arrow_out.mob_hits ) {
        if ( gs.world.mobs.net_mirror_at( hit.mob_index ) ) {
            gs.world.mobs.mirror_hit_feedback( hit.mob_index, gs.camera.pos );
            NetEntityActionPayload act;
            act.id = gs.world.mobs.net_id_at( hit.mob_index );
            act.action = NET_ACTION_HIT;
            act.damage = hit.damage;
            act.ax = hit.pos.x;
            act.ay = hit.pos.y;
            act.az = hit.pos.z;
            act.attacker_survival = hit.attacker_survival;
            act.item = 0;
            gs.multiplayer.entities.send_entity_action( act );
        } else {
            const bool killed = gs.world.mobs.hurt( hit.mob_index, hit.damage, hit.pos, gs.camera.pos );
            if ( killed && hit.attacker_survival && !gs.world.mobs.is_baby_at( hit.mob_index ) ) {
                spawn_mob_drops( gs, gs.world.mobs.def_at( hit.mob_index ), gs.world.mobs.pos_at( hit.mob_index ) );
            }
        }
    }
    // Piston contact is positional-only and runs after ordinary integration
    // so render interpolation includes the correction. It must precede entity
    // sync for the owned results to stream this tick.
    repgame_piston_push_entities( gs );
    // Entity sync: apply pending role grants, advertise the VIEW, stream
    // ENTITY_STATE for owned entities. No-op in single player.
    gs.multiplayer.entities.tick( gs );
    gs.multiplayer.containers.tick( gs );
    for ( const MobPlayerHit &hit : mob_out.player_hits ) {
        if ( hit.target_player_id < 0 ) {
            RepGame::player_hurt( gs, hit.from, hit.damage );
        } else {
            // An owned hostile connected on a remote player — forward it.
            gs.multiplayer.entities.send_player_hit( hit.target_player_id, hit.from, hit.damage );
        }
    }
    // Ranged hostiles' released shots become mob-fired arrows — they target
    // player hitboxes, not mobs.
    for ( const MobArrowShot &shot : mob_out.arrow_shots ) {
        gs.world.arrows.spawn( shot.pos, shot.vel, shot.damage, 1, true, shot.fireball != 0 );
    }
    for ( const ArrowEntities::ArrowPlayerHit &hit : arrow_out.player_hits ) {
        if ( hit.player_id < 0 ) {
            RepGame::player_hurt( gs, hit.pos, hit.damage );
        } else {
            // A mob-fired arrow owned by this client hit a remote player.
            gs.multiplayer.entities.send_player_hit( hit.player_id, hit.pos, hit.damage );
        }
    }
    for ( const glm::dvec3 &pos : mob_out.explosions ) {
        schedule_block_update<TntExplodeEvent>( gs, 0, glm::ivec3( glm::floor( pos + glm::dvec3( 0.0, 0.5, 0.0 ) ) ), 0, false );
    }
    // Third-person self avatar: last so it poses from the tick's final
    // camera (and despawns the tick the mode turns off).
    repgame_sync_self_avatar( gs );
}

void RepGame::tick_input_latches( ) {
    Input &in = globalGameState.input;
    in.click_delay_right = in.click_delay_right > 0 ? in.click_delay_right - 1 : 0;
    in.click_delay_left = in.click_delay_left > 0 ? in.click_delay_left - 1 : 0;
    in.click_delay_middle = in.click_delay_middle > 0 ? in.click_delay_middle - 1 : 0;
    in.drop_item_delay = in.drop_item_delay > 0 ? in.drop_item_delay - 1 : 0;

    // The held-item swing follows any world-aimed left- or right-button
    // hold — mining, a mob hit, a block place, or a swing at air — and
    // keeps chopping until the button releases or a UI swallows the press.
    const bool left_swing = in.mouse.buttons.left && !in.mouse.buttons.left_pressed_in_ui;
    const bool right_swing = in.mouse.buttons.right && !in.mouse.buttons.right_pressed_in_ui;
    globalGameState.held_swing.tick( ( left_swing || right_swing ) && !in.inventory_open && !in.menu_open );

    in.mouse.previousPosition.wheel_counts = in.mouse.currentPosition.wheel_counts;
}
