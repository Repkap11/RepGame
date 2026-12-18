// NetEntities: client side of entity sync. See net_entities.hpp.

#include "common/net_entities.hpp"

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/block_bodies.hpp"
#include "common/block_update_events/TntExplodeEvent.hpp"
#include "common/block_update_events/redstone_persist.hpp"
#include "common/chunk.hpp"
#include "common/container_ops.hpp"
#include "common/game/game_internal.hpp" // repgame_item_drop_hop
#include "common/hopper.hpp"
#include "common/item_entities.hpp"
#include "common/vehicles.hpp"
#include "common/mp_test.hpp"
#include "common/multiplayer.hpp"
#include "common/utils/env_config.hpp"
#include "common/world.hpp"
#include "common/constants_world.hpp"

#include <algorithm>
#include <chrono>

static glm::ivec3 chunk_of_dpos( const glm::dvec3 &pos ) {
    return glm::ivec3( glm::floor( pos / glm::dvec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z ) ) );
}

// POS_DELTA decode baseline for an incoming ENTITY_STATE entry: the pos
// this client last received for the entity (NetSync::recv_pos). Unknown
// ids get {0,0,0} — their deltas decode meaningless and net_apply_state
// ignores the entry as usual.
static bool entity_state_baseline( void *ctx, const NetEntityId id, const uint8_t kind, glm::dvec3 &out ) {
    World &world = *static_cast<World *>( ctx );
    const NetSync *net = nullptr;
    if ( kind == static_cast<uint8_t>( NetEntityKind::ITEM ) ) {
        if ( ItemEntities::ItemEntity *e = world.items.find_by_net_id( id ) ) {
            net = &e->net;
        }
    } else if ( kind == static_cast<uint8_t>( NetEntityKind::MOB ) ) {
        net = world.mobs.find_net_sync( id );
    } else if ( kind == static_cast<uint8_t>( NetEntityKind::BODY ) ) {
        net = world.bodies.find_net_sync( id );
    } else if ( kind == static_cast<uint8_t>( NetEntityKind::ARROW ) ) {
        if ( ArrowEntities::Arrow *e = world.arrows.find_by_net_id( id ) ) {
            net = &e->net;
        }
    } else if ( kind == static_cast<uint8_t>( NetEntityKind::VEHICLE ) ) {
        if ( Vehicles::Vehicle *e = world.vehicles.find_by_net_id( id ) ) {
            net = &e->net;
        }
    }
    if ( net == nullptr ) {
        return false;
    }
    out = net->recv_pos;
    return true;
}

bool NetEntities::chunk_live( RepGameState &state, const glm::ivec3 &chunk ) const {
    const glm::ivec3 block = chunk * CHUNK_SIZE_I + CHUNK_SIZE_I / 2;
    const Chunk *c = state.world.get_loaded_chunk( block );
    return c != nullptr && c->load_state == CHUNK_LIVE;
}

int NetEntities::role_of( const glm::ivec3 &chunk ) const {
    const auto it = this->roles.find( chunk );
    return it == this->roles.end( ) ? static_cast<int>( NET_ROLE_NONE ) : it->second;
}

bool NetEntities::owns_chunk( const glm::ivec3 &chunk ) const {
    return this->role_of( chunk ) == NET_ROLE_OWNER;
}

bool NetEntities::views_chunk( const glm::ivec3 &chunk ) const {
    return this->role_of( chunk ) != NET_ROLE_NONE;
}

NetEntityId NetEntities::mint_id( ) {
    if ( !this->welcomed ) {
        return 0;
    }
    const uint32_t counter = this->entity_counter++;
    if ( this->entity_counter == 0 ) {
        this->entity_counter = 1;
    }
    return ( static_cast<NetEntityId>( this->session_id ) << 32 ) | counter;
}

void NetEntities::reset( ) {
    this->session_id = 0;
    this->entity_counter = 1;
    this->welcomed = false;
    this->roles.clear( );
    this->pending_roles.clear( );
    this->pending_timers.clear( );
    this->gone_ids.clear( );
    this->stray_spawns.clear( );
    this->view_sent = false;
    this->view_rx = -1;
    this->view_ry = -1;
}

void NetEntities::send_view( int cx, int cy, int cz, int rx, int ry ) {
    NetViewPayload p;
    p.cx = cx;
    p.cy = cy;
    p.cz = cz;
    p.radius_xz = static_cast<uint8_t>( rx );
    p.radius_y = static_cast<uint8_t>( ry );
    this->mp->send( NetMsgType::VIEW, p );
    this->view_sent = true;
    this->view_center = glm::ivec3( cx, cy, cz );
    this->view_rx = rx;
    this->view_ry = ry;
}

NetEntities::PendingRole *NetEntities::pending_for( const glm::ivec3 &chunk ) {
    for ( PendingRole &p : this->pending_roles ) {
        if ( p.chunk == chunk ) {
            return &p;
        }
    }
    return nullptr;
}

bool NetEntities::chunk_in_view( const glm::ivec3 &chunk ) const {
    if ( !this->view_sent ) {
        return false;
    }
    return std::abs( chunk.x - this->view_center.x ) <= this->view_rx && //
           std::abs( chunk.z - this->view_center.z ) <= this->view_rx && //
           std::abs( chunk.y - this->view_center.y ) <= this->view_ry;
}

void NetEntities::send_spawn( const NetEntityRecord &rec ) {
    if ( !this->welcomed ) {
        return;
    }
    const glm::ivec3 chunk = chunk_of_dpos( glm::dvec3( rec.x, rec.y, rec.z ) );
    // Own spawn into a chunk whose grant is still pending: the grant's
    // record snapshot predates this entity, so exempt it from the resync wipe.
    if ( PendingRole *p = this->pending_for( chunk ) ) {
        p->late_ids.insert( rec.id );
    }
    // Spawn outside our advertised view: the server sidecar-persists it
    // under no id and re-mints it when coverage arrives, so the resync wipe
    // must still replace our copy then (see stray_spawns).
    if ( !this->chunk_in_view( chunk ) ) {
        this->stray_spawns.insert( rec.id );
    }
    this->mp->send( NetMsgType::ENTITY_SPAWN, rec );
}

void NetEntities::send_remove( NetEntityId id, uint8_t reason ) {
    if ( !this->welcomed ) {
        return;
    }
    this->gone_ids.insert( id );
    this->stray_spawns.erase( id );
    NetEntityRemovePayload p{ id, reason };
    this->mp->send( NetMsgType::ENTITY_REMOVE, p );
}

void NetEntities::send_pickup_request( NetEntityId id, int32_t room ) {
    if ( !this->welcomed ) {
        return;
    }
    NetPickupRequestPayload p{ id, room };
    this->mp->send( NetMsgType::PICKUP_REQUEST, p );
}

void NetEntities::send_entity_action( const NetEntityActionPayload &p ) {
    if ( !this->welcomed ) {
        return;
    }
    this->mp->send( NetMsgType::ENTITY_ACTION, p );
}

void NetEntities::send_state_now( const NetEntityStatePayload &p ) {
    if ( !this->welcomed ) {
        return;
    }
    this->mp->send( NetMsgType::ENTITY_STATE, p );
}

void NetEntities::send_explosion( double x, double y, double z, float radius ) {
    if ( !this->welcomed ) {
        return;
    }
    NetExplosionPayload p{ x, y, z, radius };
    this->mp->send( NetMsgType::EXPLOSION, p );
}

void NetEntities::send_chunk_populated( const glm::ivec3 &chunk ) {
    if ( !this->welcomed ) {
        return;
    }
    NetChunkPopulatedPayload p{ chunk.x, chunk.y, chunk.z };
    this->mp->send( NetMsgType::CHUNK_POPULATED, p );
}

void NetEntities::send_player_hit( const int32_t target_player_id, const glm::dvec3 &from, const float damage ) {
    if ( !this->welcomed ) {
        return;
    }
    NetPlayerHitPayload p{ target_player_id, from.x, from.y, from.z, damage };
    this->mp->send( NetMsgType::PLAYER_HIT, p );
}

void NetEntities::send_timer_handoff( RepGameState &state, const glm::ivec3 &chunk, const std::vector<TimerFileRecord> &timers ) {
    if ( timers.empty( ) || !this->welcomed ) {
        return;
    }
    NetTimerHandoffPayload p;
    p.cx = chunk.x;
    p.cy = chunk.y;
    p.cz = chunk.z;
    p.timers = timers;
    this->mp->send( NetMsgType::TIMER_HANDOFF, p );
    mp_test::event( &state, "timers_sent", "\"chunk\":[%d,%d,%d],\"n\":%zu", chunk.x, chunk.y, chunk.z, timers.size( ) );
}

void NetEntities::receive_timers( RepGameState &state, const glm::ivec3 &chunk, std::vector<TimerFileRecord> timers, const char *via ) {
    if ( timers.empty( ) ) {
        return;
    }
    if ( !this->chunk_live( state, chunk ) ) {
        // Apply from the per-tick pump once the chunk finalizes.
        std::vector<TimerFileRecord> &stash = this->pending_timers[ chunk ];
        stash.insert( stash.end( ), timers.begin( ), timers.end( ) );
        return;
    }
    if ( !this->owns_chunk( chunk ) ) {
        // Ownership raced away after the server routed these to us — hand
        // them straight back so the server can re-route to the real owner.
        this->send_timer_handoff( state, chunk, timers );
        return;
    }
    mp_test::event( &state, "timers_received", "\"chunk\":[%d,%d,%d],\"n\":%zu,\"via\":\"%s\"", chunk.x, chunk.y, chunk.z, timers.size( ), via );
    for ( const TimerFileRecord &record : timers ) {
        redstone_restore_timer( state, record );
        // The restored event now owns this cell's pending transition —
        // revival must not also fire it.
        state.redstone_revival_candidates.erase( glm::ivec3( record.x, record.y, record.z ) );
    }
}

void NetEntities::apply_chunk_role( RepGameState &state, const PendingRole &grant ) {
    const int prev_role = this->role_of( grant.chunk );
    if ( prev_role == NET_ROLE_OWNER && grant.role != NET_ROLE_OWNER ) {
        // Losing ownership: the drain gate would drop this chunk's queued
        // events — upload its pending timers to the server instead so the
        // next owner (or a reload) resumes them. Runs before the role
        // update while the records are still meaningfully ours. Same for
        // the container lease: the snapshot carries the last contents.
        this->send_timer_handoff( state, grant.chunk, redstone_take_chunk_timers( state, grant.chunk ) );
        state.multiplayer.containers.release( state, grant.chunk );
    }
    if ( grant.role == NET_ROLE_NONE ) {
        this->roles.erase( grant.chunk );
    } else {
        this->roles[ grant.chunk ] = grant.role;
    }
    // Owner grant: this client now simulates the chunk's redstone, so
    // scan its gates for revival candidates — covers the causer-
    // disconnect freeze where the previous owner's in-flight events
    // died with its session and nobody re-evaluates the circuit.
    if ( grant.role == NET_ROLE_OWNER ) {
        // Restore the grant's pending timers FIRST — even on a re-grant to
        // an existing owner, since the server cleared its store when it
        // attached them: a restored event is the exact owed timing the
        // gate scan's confirm-window evaluation would otherwise re-derive.
        this->receive_timers( state, grant.chunk, grant.timers, "grant" );
        // And claim the container lease — the chunk is live (pending
        // grants wait for CHUNK_LIVE), so the server's LEASE applies
        // straight into the World containers.
        state.multiplayer.containers.claim( state, grant.chunk );
        Chunk *chunk = state.world.get_loaded_chunk( grant.chunk * CHUNK_SIZE_I + CHUNK_SIZE_I / 2 );
        if ( prev_role != NET_ROLE_OWNER && chunk != nullptr && chunk->get_chunk_pos( ) == grant.chunk ) {
            redstone_revive_gates( state, *chunk );
        }
    }
    // The record snapshot predates apply time for pending grants: drop ids
    // removed since the grant arrived (dead entities must not resurrect),
    // and keep post-grant spawns (late_ids) out of the resync wipe.
    std::vector<NetEntityRecord> records;
    records.reserve( grant.records.size( ) );
    for ( const NetEntityRecord &rec : grant.records ) {
        if ( !this->gone_ids.count( rec.id ) ) {
            records.push_back( rec );
        }
    }
    state.world.items.net_apply_chunk_role( grant.chunk, grant.role, records, grant.late_ids );
    state.world.mobs.net_apply_chunk_role( state, grant.chunk, grant.role, grant.populated, records, grant.removed_natural, grant.late_ids );
    state.world.bodies.net_apply_chunk_role( state.world, grant.chunk, grant.role, records, grant.late_ids );
    state.world.arrows.net_apply_chunk_role( grant.chunk, grant.role, records, grant.late_ids );
    state.world.vehicles.net_apply_chunk_role( grant.chunk, grant.role, records, grant.late_ids );
}

bool NetEntities::handle( RepGameState &state, NetMsgType type, int32_t player_id, PacketReader &r ) {
    switch ( type ) {
        case NetMsgType::WELCOME: {
            NetWelcomePayload p;
            if ( !net_deserialize_welcome( r, p ) ) {
                pr_debug( "Malformed WELCOME" );
                return true;
            }
            this->session_id = p.session_id;
            this->welcomed = true;
            this->view_sent = false; // next tick advertises the view
            // The server stamps WELCOME's frame player_id with our fd
            // (ServerEntities::on_client_connected) — that's our id in
            // the player_names table. Publish our display name now that
            // the session is live.
            this->mp->self_player_id = player_id;
            this->mp->send_player_name( state.player_name );
            mp_test::event( &state, "welcome", "\"session\":\"%u\"", p.session_id );
            return true;
        }
        case NetMsgType::CHUNK_ROLE: {
            NetChunkRolePayload p;
            if ( !net_deserialize_chunk_role( r, p ) ) {
                pr_debug( "Malformed CHUNK_ROLE" );
                return true;
            }
            PendingRole grant;
            grant.chunk = glm::ivec3( p.cx, p.cy, p.cz );
            grant.role = p.role;
            grant.populated = p.populated;
            grant.records = std::move( p.records );
            grant.removed_natural = std::move( p.removed_natural );
            grant.timers = std::move( p.timers );
            // The latest grant supersedes anything still queued for this
            // chunk — but its record snapshot still predates the spawns and
            // transfers the queued one accumulated: carry late_ids over so
            // the resync wipe keeps sparing them.
            for ( size_t i = 0; i < this->pending_roles.size( ); i++ ) {
                if ( this->pending_roles[ i ].chunk == grant.chunk ) {
                    grant.late_ids.insert( this->pending_roles[ i ].late_ids.begin( ), this->pending_roles[ i ].late_ids.end( ) );
                    this->pending_roles.erase( this->pending_roles.begin( ) + static_cast<long>( i ) );
                    break;
                }
            }
            if ( grant.role != NET_ROLE_NONE && !this->chunk_live( state, grant.chunk ) ) {
                // The chunk isn't live locally yet; apply when it finalizes.
                this->pending_roles.push_back( std::move( grant ) );
                return true;
            }
            this->apply_chunk_role( state, grant );
            return true;
        }
        case NetMsgType::TIMER_HANDOFF: {
            NetTimerHandoffPayload p;
            if ( !net_deserialize_timer_handoff( r, p ) ) {
                pr_debug( "Malformed TIMER_HANDOFF" );
                return true;
            }
            this->receive_timers( state, glm::ivec3( p.cx, p.cy, p.cz ), std::move( p.timers ), "handoff" );
            return true;
        }
        case NetMsgType::ENTITY_SPAWN: {
            NetEntityRecord rec;
            if ( !net_read_entity_record( r, rec ) ) {
                pr_debug( "Malformed ENTITY_SPAWN" );
                return true;
            }
            if ( this->gone_ids.count( rec.id ) ) {
                // Already removed this session — a stale relay (including
                // our own spawn echo) must not resurrect it.
                return true;
            }
            const glm::ivec3 rec_chunk = chunk_of_dpos( glm::dvec3( rec.x, rec.y, rec.z ) );
            // This spawn postdates any pending grant's record snapshot for
            // its chunk — exempt it from that grant's resync wipe.
            if ( PendingRole *pend = this->pending_for( rec_chunk ) ) {
                pend->late_ids.insert( rec.id );
            }
            if ( rec.kind == NetEntityKind::ITEM ) {
                const bool mirror = !this->owns_chunk( rec_chunk );
                state.world.items.net_apply_spawn( rec, mirror );
            } else if ( rec.kind == NetEntityKind::MOB ) {
                const bool mirror = !this->owns_chunk( rec_chunk );
                state.world.mobs.net_apply_spawn( rec, mirror );
            } else if ( rec.kind == NetEntityKind::BODY ) {
                // Bodies are causer-simulated: a relayed spawn is always a
                // mirror here (unless we already own that net_id).
                state.world.bodies.net_apply_spawn( state.world, rec, true, state.tick_number );
            } else if ( rec.kind == NetEntityKind::ARROW ) {
                // Same causer-simulated model as bodies.
                state.world.arrows.net_apply_spawn( rec, true );
            } else if ( rec.kind == NetEntityKind::VEHICLE ) {
                // The cart decides its own mirror flag — a rider field on
                // the record beats the chunk-role guess.
                state.world.vehicles.net_apply_spawn( rec );
            }
            return true;
        }
        case NetMsgType::ENTITY_STATE: {
            NetEntityStatePayload p;
            if ( !net_deserialize_entity_state( r, p, entity_state_baseline, &state.world ) ) {
                pr_debug( "Malformed ENTITY_STATE" );
                return true;
            }
            for ( const NetEntityStateEntry &e : p.entries ) {
                if ( e.kind == static_cast<uint8_t>( NetEntityKind::ITEM ) ) {
                    state.world.items.net_apply_state( e );
                } else if ( e.kind == static_cast<uint8_t>( NetEntityKind::MOB ) ) {
                    state.world.mobs.net_apply_state( e, state.camera.pos );
                } else if ( e.kind == static_cast<uint8_t>( NetEntityKind::BODY ) ) {
                    state.world.bodies.net_apply_state( e );
                } else if ( e.kind == static_cast<uint8_t>( NetEntityKind::ARROW ) ) {
                    state.world.arrows.net_apply_state( e );
                } else if ( e.kind == static_cast<uint8_t>( NetEntityKind::VEHICLE ) ) {
                    state.world.vehicles.net_apply_state( e );
                }
            }
            return true;
        }
        case NetMsgType::ENTITY_REMOVE: {
            NetEntityRemovePayload p;
            if ( !net_deserialize_entity_remove( r, p ) ) {
                pr_debug( "Malformed ENTITY_REMOVE" );
                return true;
            }
            this->gone_ids.insert( p.id );
            this->stray_spawns.erase( p.id );
            for ( PendingRole &pend : this->pending_roles ) {
                pend.late_ids.erase( p.id );
            }
            // One kind owns the id; try all five.
            state.world.items.net_apply_remove( p.id );
            state.world.mobs.net_apply_remove( p.id );
            state.world.bodies.net_apply_remove( p.id, p.reason );
            state.world.arrows.net_apply_remove( p.id );
            state.world.vehicles.net_apply_remove( p.id );
            return true;
        }
        case NetMsgType::ENTITY_TRANSFER: {
            NetEntityTransferPayload p;
            if ( !net_deserialize_entity_transfer( r, p ) ) {
                pr_debug( "Malformed ENTITY_TRANSFER" );
                return true;
            }
            mp_test::event( &state, "entity_transfer", "\"id\":\"%llu\",\"kind\":%d,\"adopt\":%d",
                            static_cast<unsigned long long>( p.record.id ), static_cast<int>( p.record.kind ), p.adopt );
            if ( p.adopt ) {
                if ( PendingRole *pend = this->pending_for( chunk_of_dpos( glm::dvec3( p.record.x, p.record.y, p.record.z ) ) ) ) {
                    pend->late_ids.insert( p.record.id );
                }
            }
            if ( p.record.kind == NetEntityKind::ITEM ) {
                if ( p.adopt ) {
                    // We now simulate it (owned, not a mirror).
                    state.world.items.net_apply_spawn( p.record, false );
                } else {
                    const glm::ivec3 chunk = chunk_of_dpos( glm::dvec3( p.record.x, p.record.y, p.record.z ) );
                    state.world.items.net_release_entity( p.record, this->views_chunk( chunk ) );
                }
            } else if ( p.record.kind == NetEntityKind::MOB ) {
                if ( p.adopt ) {
                    state.world.mobs.net_apply_spawn( p.record, false );
                } else {
                    const glm::ivec3 chunk = chunk_of_dpos( glm::dvec3( p.record.x, p.record.y, p.record.z ) );
                    state.world.mobs.net_release_entity( p.record, this->views_chunk( chunk ) );
                }
            } else if ( p.record.kind == NetEntityKind::BODY ) {
                // Sim handover after the previous sim disconnected.
                if ( p.adopt ) {
                    state.world.bodies.net_apply_transfer( state, p.record );
                }
            } else if ( p.record.kind == NetEntityKind::ARROW ) {
                if ( p.adopt ) {
                    state.world.arrows.net_apply_transfer( p.record );
                }
            } else if ( p.record.kind == NetEntityKind::VEHICLE ) {
                if ( p.adopt ) {
                    // We now simulate it (owned, not a mirror).
                    state.world.vehicles.net_apply_spawn( p.record, false );
                } else {
                    const glm::ivec3 chunk = chunk_of_dpos( glm::dvec3( p.record.x, p.record.y, p.record.z ) );
                    state.world.vehicles.net_release_entity( p.record, this->views_chunk( chunk ) );
                }
            }
            return true;
        }
        case NetMsgType::PICKUP_RESULT: {
            NetPickupResultPayload p;
            if ( !net_deserialize_pickup_result( r, p ) ) {
                pr_debug( "Malformed PICKUP_RESULT" );
                return true;
            }
            mp_test::event( &state, "pickup_result", "\"id\":\"%llu\",\"item\":%d,\"granted\":%d",
                            static_cast<unsigned long long>( p.id ), p.item, p.granted );
            ItemEntities::ItemEntity *it = state.world.items.find_by_net_id( p.id );
            // A hopper suction pickup routes into the hopper instead of the
            // player inventory — even granted==0, so the reservation clears.
            glm::ivec3 hopper_pos;
            if ( state.multiplayer.containers.take_hopper_pickup( p.id, &hopper_pos ) ) {
                if ( p.granted > 0 ) {
                    HopperContents *h = state.world.get_or_create_hopper_contents( hopper_pos );
                    int left = p.granted;
                    if ( h != nullptr ) {
                        ContainerContents blob = container_to_blob( *h );
                        left -= container_insert( NetContainerKind::HOPPER, blob, static_cast<ItemID>( p.item ), p.granted, InsertFrom::ANY );
                        container_from_blob( blob, *h );
                        state.world.set_hopper_contents( hopper_pos, *h );
                    }
                    if ( left > 0 ) {
                        state.world.items.spawn( static_cast<ItemID>( p.item ), left,
                                                 glm::dvec3( hopper_pos ) + glm::dvec3( 0.5, 1.0, 0.5 ), repgame_item_drop_hop( ), 10 );
                    }
                }
            } else if ( p.granted > 0 ) {
                RepGame::give_item_to_player( state, static_cast<ItemID>( p.item ), p.granted );
                audio_play_sfx_gain( "pop", 0.5f );
                state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
            }
            if ( it != nullptr ) {
                // The ENTITY_REMOVE (full pickup) or updated ENTITY_STATE
                // (partial) resolves the entity; just unhide.
                it->pickup_pending = false;
            }
            return true;
        }
        case NetMsgType::PLAYER_HIT: {
            NetPlayerHitPayload p;
            if ( !net_deserialize_player_hit( r, p ) ) {
                pr_debug( "Malformed PLAYER_HIT" );
                return true;
            }
            mp_test::event( &state, "player_hit_received", "\"damage\":%g", p.damage );
            RepGame::player_hurt( state, glm::dvec3( p.fx, p.fy, p.fz ), p.damage );
            return true;
        }
        case NetMsgType::EXPLOSION: {
            NetExplosionPayload p;
            if ( !net_deserialize_explosion( r, p ) ) {
                pr_debug( "Malformed EXPLOSION" );
                return true;
            }
            mp_test::event( &state, "explosion_received", "\"x\":%g,\"y\":%g,\"z\":%g,\"radius\":%g",
                            p.x, p.y, p.z, p.radius );
            // A remote client's blast: play its audio and shove the entities
            // we own. Blocks arrive separately via BLOCK_UPDATE; mirrors are
            // skipped inside the impulse loops (their sim got this too).
            const glm::dvec3 center( p.x, p.y, p.z );
            if ( glm::length( center - state.camera.pos ) < 96.0 ) {
                audio_play_sfx( "explode" );
            }
            state.world.bodies.impulse( center, p.radius, TNT_IMPULSE_STRENGTH );
            state.world.items.impulse( center, p.radius, TNT_IMPULSE_STRENGTH );
            // Remote blast: each client damages/shoves only its own player —
            // health is client-authoritative.
            repgame_explosion_affect_player( state, center, p.radius );
            return true;
        }
        case NetMsgType::ENTITY_ACTION: {
            NetEntityActionPayload p;
            if ( !net_deserialize_entity_action( r, p ) ) {
                pr_debug( "Malformed ENTITY_ACTION" );
                return true;
            }
            // Forwarded to us as the owner of the entity's chunk (mob HITs,
            // cart HITs). The action payload carries no kind — route by
            // which manager holds the id.
            if ( state.world.vehicles.find_by_net_id( p.id ) != nullptr ) {
                state.world.vehicles.net_apply_action( state, p );
            } else {
                state.world.mobs.net_apply_action( state, p );
            }
            return true;
        }
        default:
            return false;
    }
}

void NetEntities::tick( RepGameState &state ) {
    if ( !this->mp->is_active( ) ) {
        if ( this->welcomed || !this->roles.empty( ) || this->view_sent ) {
            this->reset( );
            // Mirror bodies/arrows would freeze mid-flight without their sim.
            state.world.bodies.net_disconnect( );
            state.world.arrows.net_disconnect( );
            // Riding a cart when the wire drops: get out of the seat.
            state.world.vehicles.net_disconnect( state );
        }
        return;
    }

    // Liveness: a peer that never produces bytes is indistinguishable from
    // a hung one, so emit a HEARTBEAT whenever the wire has been
    // outbound-quiet (any real traffic suppresses it). Prolonged inbound
    // silence means a dead/hung server — drop the connection rather than
    // dead-reckoning frozen entities forever. REPGAME_NET_TIMEOUT_SECONDS=0
    // disables both (e.g. long debugger pauses).
    static const int net_timeout_s = env_int( "REPGAME_NET_TIMEOUT_SECONDS", NET_HEARTBEAT_TIMEOUT_SECONDS );
    if ( net_timeout_s > 0 ) {
        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now( );
        if ( this->mp->last_send.time_since_epoch( ) == std::chrono::steady_clock::duration::zero( ) ) {
            this->mp->last_send = now;
        }
        if ( this->mp->last_recv.time_since_epoch( ) == std::chrono::steady_clock::duration::zero( ) ) {
            this->mp->last_recv = now;
        }
        const auto silence = now - this->mp->last_recv;
        if ( silence > std::chrono::seconds( net_timeout_s ) ) {
            const long long silence_s = std::chrono::duration_cast<std::chrono::seconds>( silence ).count( );
            pr_debug( "No server traffic for %llds — treating connection as dead", silence_s );
            mp_test::event( &state, "heartbeat_timeout", "\"silence_s\":%lld", silence_s );
            this->mp->disconnect( );
            return;
        }
        if ( now - this->mp->last_send >= std::chrono::seconds( NET_HEARTBEAT_INTERVAL_SECONDS ) ) {
            this->mp->send_payload( NetMsgType::HEARTBEAT, 0, { } );
        }
    }

    // Apply queued role grants whose chunks have become live.
    for ( size_t i = 0; i < this->pending_roles.size( ); ) {
        if ( this->chunk_live( state, this->pending_roles[ i ].chunk ) ) {
            PendingRole grant = std::move( this->pending_roles[ i ] );
            this->pending_roles.erase( this->pending_roles.begin( ) + static_cast<long>( i ) );
            this->apply_chunk_role( state, grant );
        } else {
            i++;
        }
    }
    // Stashed timer handoffs whose chunks finalized: owned -> restore,
    // not owned -> the bounce sends them back through the server.
    for ( auto it = this->pending_timers.begin( ); it != this->pending_timers.end( ); ) {
        if ( this->chunk_live( state, it->first ) ) {
            std::vector<TimerFileRecord> timers = std::move( it->second );
            const glm::ivec3 chunk = it->first;
            it = this->pending_timers.erase( it );
            this->receive_timers( state, chunk, std::move( timers ), "handoff" );
        } else {
            ++it;
        }
    }
    // Hold VIEW until the player's real position is known: advertising the
    // pre-spawn default would grab ownership of chunks we never stand in.
    if ( !this->welcomed || state.spawn_pending ) {
        return;
    }

    // VIEW: re-advertise when the player's chunk or the active render
    // radius changed (clamped to the protocol window).
    const glm::ivec3 center = chunk_of_dpos( state.camera.pos );
    const int rx = std::max( 1, std::min( static_cast<int>( state.input.render_distance ), NET_ENTITY_RADIUS_XZ ) );
    const int ry = std::min( CHUNK_RADIUS_Y, NET_ENTITY_RADIUS_Y );
    if ( !this->view_sent || center != this->view_center || rx != this->view_rx || ry != this->view_ry ) {
        this->send_view( center.x, center.y, center.z, rx, ry );
        mp_test::event( &state, "view_sent", "\"center\":[%d,%d,%d],\"rx\":%d,\"ry\":%d", center.x, center.y, center.z, rx, ry );
    }

    // Owned entities batch state at ~12 Hz (dead-reckoned — quiet sims
    // emit nothing between keyframes).
    if ( state.tick_number % NET_ENTITY_STATE_INTERVAL_TICKS == 0 ) {
        NetEntityStatePayload p;
        state.world.items.collect_net_state( *this, p.entries, state.tick_number );
        state.world.mobs.collect_net_state( *this, p.entries, state.tick_number );
        state.world.bodies.collect_net_state( p.entries, state.tick_number );
        state.world.arrows.collect_net_state( p.entries, state.tick_number );
        state.world.vehicles.collect_net_state( *this, p.entries, state.tick_number );
        if ( !p.entries.empty( ) ) {
            this->mp->send( NetMsgType::ENTITY_STATE, p );
        }
    }
}
