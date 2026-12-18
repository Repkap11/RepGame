// Transport-independent parts of Multiplayer: frame dispatch and the
// send-side helpers. The platform files (linux/ — also used by Windows — and
// wasm/) provide init/process_events/cleanup plus the
// flush_outbound()/disconnect() hooks these functions call.

#include <stdio.h>
#include <string.h>

#include "common/RepGame.hpp"
#include "common/block_definitions.hpp"
#include "common/chunk.hpp"
#include "common/constants_world.hpp"
#include "common/mp_test.hpp"
#include "common/multiplayer.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp" // queue_neighbor_block_updates
#include "common/net/mpload_trace.hpp"
#include "common/net/packet.hpp"
#include "common/utils/env_config.hpp"

void Multiplayer::handle_frame( RepGameState &state, const std::vector<uint8_t> &payload ) {
    World &world = state.world;
    // Any delivered frame proves the server's event loop is alive.
    this->last_recv = std::chrono::steady_clock::now( );
    // Parse the fixed payload header: version(1) type(1) player_id(4)
    if ( payload.size( ) < 6 ) {
        pr_debug( "Received too-short frame payload: %zu", payload.size( ) );
        return;
    }
    const uint8_t version = payload[ 0 ];
    const NetMsgType type = static_cast<NetMsgType>( payload[ 1 ] );
    const int32_t player_id = static_cast<int32_t>(
        static_cast<uint32_t>( payload[ 2 ] )
        | ( static_cast<uint32_t>( payload[ 3 ] ) << 8 )
        | ( static_cast<uint32_t>( payload[ 4 ] ) << 16 )
        | ( static_cast<uint32_t>( payload[ 5 ] ) << 24 ) );
    if ( version != NET_PROTOCOL_VERSION ) {
        pr_debug( "Protocol version mismatch: got %u expected %u", version, NET_PROTOCOL_VERSION );
        this->mismatched_server_version = version;
        this->disconnect( );
        return;
    }
    if ( net_trace_enabled( ) ) {
        pr_debug( "net_in  %s from=%d n=%zu", net_msg_type_name( type ), player_id, payload.size( ) );
    }

    // Reader over the type-specific payload (after the 6-byte fixed header).
    PacketReader r( payload.data( ) + 6, payload.size( ) - 6 );

    // Entity-protocol messages route to the sync hub.
    if ( this->entities.handle( state, type, player_id, r ) ) {
        return;
    }
    // CONTAINER_* messages route to the container hub.
    if ( this->containers.handle( state, type, player_id, r ) ) {
        return;
    }

    switch ( type ) {
        case NetMsgType::CHUNK_DIFF_RESULT: {
            NetChunkDiffResultPayload diff;
            if ( !net_deserialize_chunk_diff_result( r, diff ) ) {
                pr_debug( "Malformed CHUNK_DIFF_RESULT, skipping" );
                return;
            }
            glm::ivec3 chunk_pos = glm::ivec3( diff.chunk_x, diff.chunk_y, diff.chunk_z );
            Chunk *chunk_prt = world.chunkLoader.get_chunk( chunk_pos );
            if ( chunk_prt == nullptr || chunk_prt->load_state ) {
                if ( mpload_trace_enabled( ) ) {
                    mpload_tracef( "recv chunk=%d,%d,%d n=%u bytes=%zu state=queued",
                                   chunk_pos.x, chunk_pos.y, chunk_pos.z, diff.num_diffs, payload.size( ) );
                }
                // Chunk isn't loaded yet (terrain gen still running, or
                // no chunk slot at this position). Queue the diff to apply
                // when the chunk finishes loading.
                this->queue_pending_diff( diff );
                return;
            }
            if ( mpload_trace_enabled( ) ) {
                mpload_tracef( "recv chunk=%d,%d,%d n=%u bytes=%zu state=live",
                               chunk_pos.x, chunk_pos.y, chunk_pos.z, diff.num_diffs, payload.size( ) );
            }
            Chunk &chunk = *chunk_prt;
            if ( !chunk.accept_late_diff ) {
                // Already live via a normal reveal: its covering request's
                // DONE was awaited, so every diff of that request already
                // applied — a later result is a reask duplicate or a box
                // overlap, redundant at best and stale at worst (it would
                // clobber state the resumed sim already advanced). Only a
                // settle-timeout reveal (Chunk::accept_late_diff) still owes
                // this chunk diff data.
                if ( mpload_trace_enabled( ) ) {
                    mpload_tracef( "recv chunk=%d,%d,%d n=%u bytes=%zu state=live-dropped",
                                   chunk_pos.x, chunk_pos.y, chunk_pos.z, diff.num_diffs, payload.size( ) );
                }
                break;
            }
            chunk.accept_late_diff = false;
            for ( uint32_t i = 0; i < diff.num_diffs; i++ ) {
                const NetChunkDiffEntry &entry = diff.diffs[ i ];
                if ( entry.blocks_index >= static_cast<uint32_t>( NET_CHUNK_BLOCK_SIZE ) ) {
                    pr_debug( "CHUNK_DIFF_RESULT bad blocks_index:%u (max:%d)", entry.blocks_index, NET_CHUNK_BLOCK_SIZE );
                    continue;
                }
                world.chunkLoader.apply_diff_block( chunk, static_cast<int>( entry.blocks_index ), &entry.blockState );
            }
            break;
        }
        case NetMsgType::CHUNK_DIFF_DONE:
            // The server finished a request box — handled here, on the same
            // dispatch point that applies CHUNK_DIFF_RESULT, so ordering
            // with the diffs holds for the portal-travel gate.
            this->diff_boxes_done.fetch_add( 1 );
            if ( mpload_trace_enabled( ) ) {
                mpload_tracef( "done n=%u", this->diff_boxes_done.load( ) );
            }
            break;
        case NetMsgType::BLOCK_UPDATE: {
            NetBlockUpdatePayload bu;
            if ( !net_deserialize_block_update( r, bu ) ) {
                pr_debug( "Malformed BLOCK_UPDATE, skipping" );
                return;
            }
            pr_debug( "Read message: block:%d", bu.blockState.id );
            glm::ivec3 block_pos = glm::ivec3( bu.x, bu.y, bu.z );
            glm::ivec3 chunk_pos = glm::floor( glm::vec3( block_pos ) / CHUNK_SIZE_F );
            Chunk *chunk_prt = world.chunkLoader.get_chunk( chunk_pos );
            if ( chunk_prt == nullptr || chunk_prt->load_state ) {
                // Loading or parked slot — there may be no block storage to
                // write (parking releases it). Queue the update as a pending
                // diff so it lands at the next load's finalize.
                NetChunkDiffResultPayload diff;
                diff.chunk_x = chunk_pos.x;
                diff.chunk_y = chunk_pos.y;
                diff.chunk_z = chunk_pos.z;
                NetChunkDiffEntry entry;
                entry.blocks_index = static_cast<uint32_t>( Chunk::get_index_from_coords( block_pos - chunk_pos * CHUNK_SIZE_I ) );
                entry.blockState = bu.blockState;
                diff.diffs.push_back( entry );
                diff.num_diffs = 1;
                this->queue_pending_diff( diff );
                break;
            }
            const BlockState prev_state = world.get_loaded_block( block_pos );
            // sim-write exempt: applies a received BLOCK_UPDATE — the
            // writer's authority was already stated on the sender's side;
            // this is a local-only apply with no relay.
            world.set_loaded_block( block_pos, bu.blockState );
            // Simulation authority: the received write wakes this chunk's
            // neighbourhood on every client — only the chunk's OWNER
            // actually runs the consequences (the drain's sim_allowed gate
            // drops them elsewhere), which is how a write relayed from a
            // foreign causer propagates into the owner's simulation.
            // CHUNK_DIFF_RESULT (load) deliberately doesn't wake — gate
            // revival covers that path.
            queue_neighbor_block_updates( state, block_pos );
            // NO_DEBRIS marks in-place conversions and moves (grazes, tills,
            // grass spread/death, crop growth, lit swaps, piston moves) —
            // nothing broke, so no debris. Legacy unflagged writes keep the
            // old any-id-change behaviour.
            if ( ( bu.flags & NET_BU_FLAG_NO_DEBRIS ) == 0 ) {
                world.spawn_block_debris( block_pos, prev_state, bu.blockState.id );
            }
            break;
        }
        case NetMsgType::CLIENT_INIT: {
            NetPlayerPayload p;
            if ( !net_deserialize_player( r, p ) ) {
                pr_debug( "Malformed CLIENT_INIT, skipping" );
                return;
            }
            world.multiplayer_avatars.add( player_id );
            glm::mat4 rotation = glm::make_mat4( p.rotation );
            world.multiplayer_avatars.update_position( player_id, p.x, p.y, p.z, rotation, p.eye_height, p.flags, p.health, p.held_item, state.camera.pos, p.riding_vehicle, p.armor );
            break;
        }
        case NetMsgType::PLAYER_LOCATION: {
            NetPlayerPayload p;
            if ( !net_deserialize_player( r, p ) ) {
                pr_debug( "Malformed PLAYER_LOCATION, skipping" );
                return;
            }
            glm::mat4 rotation = glm::make_mat4( p.rotation );
            world.multiplayer_avatars.update_position( player_id, p.x, p.y, p.z, rotation, p.eye_height, p.flags, p.health, p.held_item, state.camera.pos, p.riding_vehicle, p.armor );
            break;
        }
        case NetMsgType::PLAYER_CONNECTED: {
            pr_debug( "Updating player connected:%d", player_id );
            world.multiplayer_avatars.add( player_id );
            break;
        }
        case NetMsgType::PLAYER_DISCONNECTED: {
            pr_debug( "Updating player disconected:%d", player_id );
            world.multiplayer_avatars.remove( player_id );
            this->player_names.erase( player_id );
            break;
        }
        case NetMsgType::CHAT: {
            NetChatPayload p;
            if ( !net_deserialize_chat( r, p ) ) {
                pr_debug( "Malformed CHAT, skipping" );
                return;
            }
            state.chat.push( static_cast<ChatKind>( p.kind ), p.from, p.target, p.text, state.tick_number );
            mp_test::chat_received( &state, p );
            break;
        }
        case NetMsgType::PLAYER_NAME: {
            NetPlayerNamePayload p;
            if ( !net_deserialize_player_name( r, p ) ) {
                pr_debug( "Malformed PLAYER_NAME, skipping" );
                return;
            }
            this->player_names[ player_id ] = p.name;
            break;
        }
        case NetMsgType::HEARTBEAT:
            // Server liveness probe — the frame's arrival already stamped
            // last_recv; nothing else to do.
            break;
        case NetMsgType::WORLD_TIME: {
            NetWorldTimePayload p;
            if ( !net_deserialize_world_time( r, p ) ) {
                pr_debug( "Malformed WORLD_TIME, skipping" );
                return;
            }
            // Snap to the server's authoritative clock. The tick loop keeps
            // advancing world_time locally; these syncs only correct drift.
            state.world_time = static_cast<long>( p.world_time );
            break;
        }
        case NetMsgType::WEATHER: {
            NetWeatherPayload p;
            if ( !net_deserialize_weather( r, p ) ) {
                pr_debug( "Malformed WEATHER, skipping" );
                return;
            }
            // Snap to the server's authoritative weather. The tick loop
            // advances it locally with weather_count_down between snaps.
            const WeatherKind had_kind = state.weather.kind;
            const bool first_snap = !state.weather_snapshot_seen;
            state.weather.kind = static_cast<WeatherKind>( p.kind );
            state.weather.prev = static_cast<WeatherKind>( p.prev );
            state.weather.transition_elapsed = p.transition_elapsed;
            state.weather.transition_ticks = p.transition_ticks;
            state.weather.remaining = p.remaining;
            state.weather_snapshot_seen = true;
            // Announce actual changes (the join snap is silent). A forced
            // REPGAME_WEATHER rewrites the kind every tick, which would
            // re-announce on every periodic snap — so it silences this too.
            if ( !first_snap && p.kind != had_kind &&
                 weather_kind_from_name( env_get( "REPGAME_WEATHER" ) ) == WEATHER_COUNT ) {
                state.chat.push( CHAT_KIND_INFO, "", "", weather_profile( state.weather.kind )->arrive_msg,
                                 state.tick_number );
            }
            break;
        }
        case NetMsgType::SIGN_TEXT: {
            NetSignTextPayload p;
            if ( !net_deserialize_sign_text( r, p ) ) {
                pr_debug( "Malformed SIGN_TEXT, skipping" );
                return;
            }
            const glm::ivec3 pos( p.x, p.y, p.z );
            const glm::ivec3 chunk_pos = glm::floor( glm::vec3( pos ) / CHUNK_SIZE_F );
            Chunk *chunk_prt = world.chunkLoader.get_chunk( chunk_pos );
            if ( chunk_prt == nullptr || chunk_prt->load_state ) {
                // Terrain still generating — stage for the chunk's finalize.
                this->pending_signs[ chunk_pos ].push_back( p );
                return;
            }
            world.set_sign_text_from_net( pos, p.text );
            break;
        }
        default: {
            pr_debug( "Saw unexpected packet type:%d from:%d", static_cast<int>( type ), player_id );
            break;
        }
    }
}

void Multiplayer::set_block( const glm::ivec3 &block_pos, BlockState blockState, uint8_t flags ) {
    NetBlockUpdatePayload p;
    p.x = block_pos.x;
    p.y = block_pos.y;
    p.z = block_pos.z;
    p.blockState = blockState;
    p.flags = flags;
    this->send( NetMsgType::BLOCK_UPDATE, p );
}

bool Multiplayer::request_chunk( const glm::ivec3 &chunk_pos ) {
    // Phase 1: send a 1x1x1 box. Phase 2 will batch via request_chunks_box.
    return request_chunks_box( chunk_pos, 1, 1, 1 );
}

bool Multiplayer::request_chunks_box( const glm::ivec3 &min, uint8_t sx, uint8_t sy, uint8_t sz, bool initial ) {
    if ( !this->active ) {
        return false;
    }
    NetChunkDiffRequestPayload p;
    p.min_x = min.x;
    p.min_y = min.y;
    p.min_z = min.z;
    p.size_x = sx;
    p.size_y = sy;
    p.size_z = sz;
    this->diff_boxes_sent.fetch_add( 1 );
    this->send( NetMsgType::CHUNK_DIFF_REQUEST, p );
    if ( mpload_trace_enabled( ) ) {
        mpload_tracef( "req min=%d,%d,%d size=%d,%d,%d initial=%d",
                       min.x, min.y, min.z, ( int )sx, ( int )sy, ( int )sz, initial ? 1 : 0 );
    }
    return true;
}

void Multiplayer::send_payload( NetMsgType type, int32_t player_id, const std::vector<uint8_t> &payload ) {
    if ( !this->active ) {
        return;
    }
    this->last_send = std::chrono::steady_clock::now( );
    if ( net_trace_enabled( ) ) {
        pr_debug( "net_out %s id=%d n=%zu", net_msg_type_name( type ), player_id, payload.size( ) );
    }
    this->framed_socket.send_message( type, player_id, payload );
    this->flush_outbound( );
    if ( this->framed_socket.had_error( ) ) {
        pr_debug( "Multiplayer send error, disconnecting" );
        this->disconnect( );
    }
}

void Multiplayer::update_players_position( const glm::vec3 &player_pos, const glm::mat4 &rotation, float eye_height, uint8_t flags, float health, ItemID held_item, uint64_t riding_vehicle, const ItemID armor[ 4 ] ) {
    if ( !this->active ) {
        return;
    }
    if ( prev_player_pos == player_pos && prev_rotation == rotation && prev_eye_height == eye_height && prev_flags == flags && prev_health == health && prev_held_item == held_item && prev_riding_vehicle == riding_vehicle && memcmp( prev_armor, armor, sizeof( prev_armor ) ) == 0 ) {
        return;
    }
    prev_player_pos = player_pos;
    prev_rotation = rotation;
    prev_eye_height = eye_height;
    prev_flags = flags;
    prev_health = health;
    prev_held_item = held_item;
    prev_riding_vehicle = riding_vehicle;
    memcpy( prev_armor, armor, sizeof( prev_armor ) );
    NetPlayerPayload p;
    p.x = player_pos.x;
    p.y = player_pos.y;
    p.z = player_pos.z;
    memcpy( p.rotation, glm::value_ptr( rotation ), sizeof( glm::mat4 ) );
    p.eye_height = eye_height;
    p.flags = flags;
    p.health = health;
    p.held_item = held_item;
    p.riding_vehicle = riding_vehicle;
    memcpy( p.armor, armor, sizeof( p.armor ) );
    this->send( NetMsgType::PLAYER_LOCATION, p );
}

void Multiplayer::send_world_time( long world_time ) {
    NetWorldTimePayload p{ static_cast<int64_t>( world_time ) };
    this->send( NetMsgType::WORLD_TIME, p );
}

void Multiplayer::send_weather( uint8_t kind, uint32_t remaining_ticks, uint32_t transition_ticks ) {
    NetWeatherPayload p{ kind, kind, 0, remaining_ticks, transition_ticks };
    this->send( NetMsgType::WEATHER, p );
}

void Multiplayer::send_sign_text( const glm::ivec3 &pos, const SignText &text ) {
    NetSignTextPayload p;
    p.x = pos.x;
    p.y = pos.y;
    p.z = pos.z;
    p.text = text;
    this->send( NetMsgType::SIGN_TEXT, p );
}

void Multiplayer::send_chat( uint8_t kind, const std::string &target, const std::string &text ) {
    NetChatPayload p{ kind, "", target, text };
    this->send( NetMsgType::CHAT, p );
}

void Multiplayer::send_player_name( const std::string &name ) {
    NetPlayerNamePayload p{ name };
    this->send( NetMsgType::PLAYER_NAME, p );
}

const std::string *Multiplayer::name_of( int32_t player_id ) const {
    const auto it = this->player_names.find( player_id );
    return it == this->player_names.end( ) ? nullptr : &it->second;
}

bool Multiplayer::find_player( const std::string &name_ci, int32_t &player_id ) const {
    for ( const auto &pair : this->player_names ) {
        if ( chat_name_equal( pair.second, name_ci ) ) {
            player_id = pair.first;
            return true;
        }
    }
    return false;
}

void Multiplayer::queue_pending_diff( const NetChunkDiffResultPayload &diff ) {
    glm::ivec3 chunk_pos = glm::ivec3( diff.chunk_x, diff.chunk_y, diff.chunk_z );
    // If a diff for this chunk is already pending (e.g. server sent two
    // frames for the same chunk), merge the new entries into the existing
    // pending diff. This is rare but handles it correctly.
    auto it = this->pending_diffs.find( chunk_pos );
    if ( it != this->pending_diffs.end( ) ) {
        for ( const auto &entry : diff.diffs ) {
            it->second.diffs.push_back( entry );
        }
        it->second.num_diffs = static_cast<uint32_t>( it->second.diffs.size( ) );
    } else {
        this->pending_diffs[ chunk_pos ] = diff;
    }
}

bool Multiplayer::apply_pending_diffs( ChunkLoader &chunkLoader, Chunk &chunk ) {
    auto it = this->pending_diffs.find( chunk.chunk_pos );
    if ( it == this->pending_diffs.end( ) ) {
        return false;
    }
    if ( mpload_trace_enabled( ) ) {
        mpload_tracef( "apply_pending chunk=%d,%d,%d n=%u",
                       chunk.chunk_pos.x, chunk.chunk_pos.y, chunk.chunk_pos.z, it->second.num_diffs );
    }
    const NetChunkDiffResultPayload &diff = it->second;
    for ( uint32_t i = 0; i < diff.num_diffs; i++ ) {
        const NetChunkDiffEntry &entry = diff.diffs[ i ];
        if ( entry.blocks_index >= static_cast<uint32_t>( NET_CHUNK_BLOCK_SIZE ) ) {
            pr_debug( "Pending diff bad blocks_index:%u (max:%d)", entry.blocks_index, NET_CHUNK_BLOCK_SIZE );
            continue;
        }
        chunkLoader.apply_diff_block( chunk, static_cast<int>( entry.blocks_index ), &entry.blockState );
    }
    this->pending_diffs.erase( it );
    return true;
}

bool Multiplayer::apply_pending_signs( Chunk &chunk ) {
    auto it = this->pending_signs.find( chunk.chunk_pos );
    if ( it == this->pending_signs.end( ) ) {
        return false;
    }
    chunk.containers.signs_loaded = 1;
    const glm::ivec3 base = chunk.chunk_pos * CHUNK_SIZE_I;
    for ( const NetSignTextPayload &p : it->second ) {
        const glm::ivec3 diff = glm::ivec3( p.x, p.y, p.z ) - base;
        if ( diff.x < 0 || diff.x >= CHUNK_SIZE_X || diff.y < 0 || diff.y >= CHUNK_SIZE_Y || diff.z < 0 || diff.z >= CHUNK_SIZE_Z ) {
            continue;
        }
        const int index = Chunk::get_index_from_coords( diff );
        // A text for a cell that isn't a sign (edit vs break race) is
        // stale — the server's record has already moved on, so drop it.
        if ( !block_is_sign( chunk.state_at( index ).id ) ) {
            continue;
        }
        if ( p.text.empty( ) ) {
            chunk.containers.signs.erase( index );
        } else {
            chunk.containers.signs[ index ] = p.text;
        }
    }
    this->pending_signs.erase( it );
    return true;
}
