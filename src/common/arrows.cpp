#include "common/arrows.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include <glm/gtc/matrix_transform.hpp>

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/block.hpp"
#include "common/block_definitions.hpp"
#include "common/chunk.hpp"
#include "common/chunk_loader.hpp"
#include "common/fluid.hpp"
#include "common/mobs.hpp"
#include "common/net_entities.hpp"
#include "common/utils/collision.hpp"
#include "common/utils/profile.hpp"
#include "common/utils/ray_traversal.hpp"
#include "common/world.hpp"
#include "common/constants_player.hpp"

// Per-tick constants at UPS_RATE (144). MC's arrow ballistics at 20 TPS
// (gravity 0.05/tick², drag 0.99, submerged drag 0.6) rescaled to 144:
// ~0.001/tick² gravity, 0.9986 air drag, 0.93 water drag — underwater arrows
// still sink, just crawl.
#define ARROW_GRAVITY 0.001
#define ARROW_AIR_DRAG 0.9986
#define ARROW_WATER_DRAG 0.93
// Collision box around the arrow center: small enough that the rendered
// tip (ARROW_LEN/2 ahead) reads as embedded when the box face stops flush.
#define ARROW_HALF 0.05
// Rendered shaft length: the sprite's extruded 16x16 icon scaled to this.
#define ARROW_LEN 0.7
// Stuck-arrow pickup: overlap of the shaft box against the player's feet
// AABB expanded this much horizontally/vertically (item-pickup feel).
#define ARROW_PICKUP_EXPAND_XZ 0.6
#define ARROW_PICKUP_EXPAND_Y 0.4
static glm::dvec3 arrow_min( const ArrowEntities::Arrow &a ) {
    return a.pos - glm::dvec3( ARROW_HALF );
}

// True while the cell can anchor a stuck arrow: a solid block, or an
// unloaded cell — unloaded counts as solid in the collision code, so an
// anchor that reads LAST_BLOCK_ID can't have broken, and releasing on it
// would just re-collide with the same unloaded face next tick.
static bool arrow_cell_holds( World &world, const glm::ivec3 &cell ) {
    const BlockState b = world.get_loaded_block( cell );
    return b.id == LAST_BLOCK_ID || block_definition_get_definition( b.id )->collides_with_player;
}

// The cell whose collision face stopped the box on `axis` (the box was
// moving `sgn` along it): it rests a SKIN off the face, so probe just past
// the face plane across the box's footprint. Fence-height boxes reach a
// cell above their own, so probe a second layer deeper. Returns the first
// holding cell found.
static bool arrow_face_anchor( World &world, const glm::dvec3 &bmin, const glm::dvec3 &bmax, const int axis, const int sgn, glm::ivec3 *out ) {
    const double eps = 1e-4;
    const int c0 = static_cast<int>( floor( sgn < 0 ? bmin[ axis ] - 0.01 : bmax[ axis ] + 0.01 ) );
    const int a1 = ( axis + 1 ) % 3, a2 = ( axis + 2 ) % 3;
    const int lo1 = static_cast<int>( floor( bmin[ a1 ] ) );
    const int hi1 = static_cast<int>( floor( bmax[ a1 ] - eps ) );
    const int lo2 = static_cast<int>( floor( bmin[ a2 ] ) );
    const int hi2 = static_cast<int>( floor( bmax[ a2 ] - eps ) );
    for ( int layer = 0; layer < 2; layer++ ) {
        for ( int j = lo1; j <= hi1; j++ ) {
            for ( int k = lo2; k <= hi2; k++ ) {
                glm::ivec3 cell;
                cell[ axis ] = c0 + layer * sgn;
                cell[ a1 ] = j;
                cell[ a2 ] = k;
                if ( arrow_cell_holds( world, cell ) ) {
                    *out = cell;
                    return true;
                }
            }
        }
    }
    return false;
}

// Anchor for a spawn already overlapping solid (no hit face to derive
// from): the tip cell when it holds, else the first holding cell the box
// overlaps.
static glm::ivec3 arrow_overlap_anchor( World &world, const glm::dvec3 &amin, const glm::dvec3 &amax, const glm::ivec3 &tip_cell ) {
    const double eps = 1e-4;
    const int x0 = static_cast<int>( floor( amin.x ) );
    const int x1 = static_cast<int>( floor( amax.x - eps ) );
    // One extra layer below: fence-height boxes reach above their own cell.
    const int y0 = static_cast<int>( floor( amin.y ) ) - 1;
    const int y1 = static_cast<int>( floor( amax.y - eps ) );
    const int z0 = static_cast<int>( floor( amin.z ) );
    const int z1 = static_cast<int>( floor( amax.z - eps ) );
    for ( int x = x0; x <= x1; x++ ) {
        for ( int y = y0; y <= y1; y++ ) {
            for ( int z = z0; z <= z1; z++ ) {
                if ( arrow_cell_holds( world, glm::ivec3( x, y, z ) ) ) {
                    return glm::ivec3( x, y, z );
                }
            }
        }
    }
    return tip_cell;
}

// Flag application shared by the net paths. The anchor cell is never
// streamed: a stuck arrow's vel carries the entry direction (kept for
// mirror orientation), so the tip cell falls out of pos + dir and can be
// re-derived wherever the parked state lands — including adoption after
// the sim disconnects.
static void arrow_apply_net_flags( ArrowEntities::Arrow &a, const uint32_t flags, const glm::dvec3 &pos, const glm::dvec3 &vel ) {
    a.stuck = ( flags & NET_ARROW_FLAG_STUCK ) ? 1 : 0;
    a.attacker_survival = ( flags & NET_ARROW_FLAG_ATTACKER_SURVIVAL ) ? 1 : 0;
    a.mob_fired = ( flags & NET_ARROW_FLAG_MOB_FIRED ) ? 1 : 0;
    a.fireball = ( flags & NET_ARROW_FLAG_FIREBALL ) ? 1 : 0;
    a.ender_pearl = ( flags & NET_ARROW_FLAG_ENDER_PEARL ) ? 1 : 0;
    if ( a.ender_pearl ) {
        a.stuck = 0;
    }
    if ( a.stuck ) {
        const glm::dvec3 dir = glm::length( vel ) > 1e-6 ? glm::normalize( vel ) : a.orient;
        a.stuck_cell = glm::ivec3( glm::floor( pos + dir * ( ARROW_LEN * 0.5 ) ) );
    }
}

// arrow_hit faded by the shared listener-distance falloff.
static void arrow_hit_sfx( const RepGameState &state, const glm::dvec3 &pos ) {
    audio_play_sfx_gain( "arrow_hit", audio_distance_gain( glm::length( pos - state.camera.pos ) ) );
}

// Ender-pearl teleport events are emitted only for pearls thrown by this
// client. Mirrors never simulate, and a pearl adopted after its thrower
// disconnected must not teleport the adopting client instead.
static void ender_pearl_land( ArrowEntities::ArrowTickOutput *out, const ArrowEntities::Arrow &a, const glm::dvec3 &pos, const glm::dvec3 &normal ) {
    if ( a.teleport_player && out != nullptr ) {
        out->pearl_lands.push_back( { pos, normal } );
    }
}

glm::dvec3 arrow_aim_vel( const glm::dvec3 &from, const glm::dvec3 &to, const double speed ) {
    const glm::dvec3 d = to - from;
    const double dh = std::hypot( d.x, d.z );
    if ( dh < 0.5 ) {
        // Point blank: a straight shot, gravity is negligible this close.
        return ( glm::length( d ) > 1e-6 ? glm::normalize( d ) : glm::dvec3( 0.0, 1.0, 0.0 ) ) * speed;
    }
    // Launch-angle solve: dy = dh·tanθ − g·dh²/(2·s²·cos²θ). With u = tanθ
    // and A = g·dh²/(2·s²) that's A·u² − dh·u + (dy + A) = 0; the low root
    // is the flat fast shot. A negative discriminant means the target is
    // out of range at this speed — the max-range angle (u at the vertex)
    // is the best effort.
    const double A = ARROW_GRAVITY * dh * dh / ( 2.0 * speed * speed );
    const double disc = dh * dh - 4.0 * A * ( d.y + A );
    const double u = disc >= 0.0 ? ( dh - std::sqrt( disc ) ) / ( 2.0 * A ) : dh / ( 2.0 * A );
    const double inv = 1.0 / std::sqrt( 1.0 + u * u );
    return glm::dvec3( d.x / dh * speed * inv, speed * u * inv, d.z / dh * speed * inv );
}

bool ArrowEntities::arrow_chunk_live( World &world, const Arrow &a ) const {
    const Chunk *chunk = world.get_loaded_chunk( glm::ivec3( glm::floor( a.pos ) ) );
    return chunk != nullptr && chunk->load_state == CHUNK_LIVE;
}

// Slab test of the arrow segment against every targetable player hitbox —
// the local player (camera pos is the eye) plus the remote targets the
// hostile AI chases. Returns the player_id (-1 = local) or -2 on a miss.
int32_t ArrowEntities::raycast_players( const RepGameState &state, const std::vector<MobRemoteTarget> *remote_targets, const glm::dvec3 &origin,
                                        const glm::dvec3 &dir, const double max_dist, double *out_t ) const {
    const double hw = PLAYER_WIDTH * 0.5;
    double best_t = max_dist;
    int32_t best = -2;
    if ( RepGame::player_targetable( state ) ) {
        const glm::dvec3 bmin = state.camera.pos - glm::dvec3( hw, state.camera.eye_height, hw );
        const glm::dvec3 bmax = bmin + glm::dvec3( hw * 2.0, state.camera.player_height, hw * 2.0 );
        if ( RayTraversal::ray_aabb_entry( origin, dir, bmin, bmax, best_t, &best_t ) ) {
            best = -1;
        }
    }
    if ( remote_targets != nullptr ) {
        for ( const MobRemoteTarget &t : *remote_targets ) {
            if ( !t.targetable ) {
                continue;
            }
            const glm::dvec3 bmin = t.eye_pos - glm::dvec3( hw, t.eye_height, hw );
            const glm::dvec3 bmax = bmin + glm::dvec3( hw * 2.0, PLAYER_HEIGHT, hw * 2.0 );
            double t0 = 0.0;
            if ( RayTraversal::ray_aabb_entry( origin, dir, bmin, bmax, best_t, &t0 ) ) {
                best_t = t0;
                best = t.player_id;
            }
        }
    }
    if ( best != -2 && out_t != nullptr ) {
        *out_t = best_t;
    }
    return best;
}

void ArrowEntities::init( const VertexBufferLayout &vbl_object_vertex, const VertexBufferLayout &vbl_item_instance ) {
    int nv = 0, ni = 0;
    const ParticleVertex *vb = item_sprite_mesh_vertices( &nv );
    const unsigned int *ib = item_sprite_mesh_indices( &ni );
    this->render_chain.init( vbl_object_vertex, vbl_item_instance, vb, nv, ib, ni );
    this->render_inited = true;
}

uint32_t ArrowEntities::spawn( const glm::dvec3 &pos, const glm::dvec3 &vel, const float damage, const int attacker_survival, const bool mob_fired, const bool fireball,
                               const bool from_net, const bool ender_pearl ) {
    if ( this->arrows.size( ) >= MAX_ARROWS ) {
        // Evict the oldest arrow (lowest id).
        size_t oldest = 0;
        for ( size_t i = 1; i < this->arrows.size( ); i++ ) {
            if ( this->arrows[ i ].id < this->arrows[ oldest ].id ) {
                oldest = i;
            }
        }
        remove_arrow( oldest );
    }
    Arrow a;
    a.id = this->next_id++;
    if ( this->next_id == 0 ) {
        this->next_id = 1;
    }
    a.pos = pos;
    a.prev_pos = pos;
    a.vel = vel;
    a.orient = glm::length( vel ) > 1e-9 ? glm::normalize( vel ) : glm::dvec3( 0.0, 1.0, 0.0 );
    a.damage = damage;
    a.attacker_survival = attacker_survival;
    a.mob_fired = mob_fired ? 1 : 0;
    a.fireball = fireball ? 1 : 0;
    a.ender_pearl = ender_pearl ? 1 : 0;
    a.teleport_player = ender_pearl && !from_net ? 1 : 0;
    this->arrows.push_back( a );
    Arrow &back = this->arrows.back( );
    back.net.chunk = net_entity_chunk_of( pos );
    if ( this->net != nullptr && !from_net ) {
        this->announce_spawn( back );
    }
    return a.id;
}

uint32_t ArrowEntities::spawn_ender_pearl( const glm::dvec3 &pos, const glm::dvec3 &vel, const int attacker_survival ) {
    return this->spawn( pos, vel, 0.0f, attacker_survival, false, false, false, true );
}

uint32_t ArrowEntities::spawn_remote( const glm::dvec3 &pos, const glm::dvec3 &vel, const bool fireball, const bool ender_pearl ) {
    const uint32_t id = this->spawn( pos, vel, 0.0f, 0, false, fireball, true, ender_pearl );
    for ( Arrow &a : this->arrows ) {
        if ( a.id == id ) {
            a.net.mirror = true;
            a.net.pos = pos;
            a.net.recv_pos = pos;
            a.net.vel = vel;
            return id;
        }
    }
    return 0;
}

bool ArrowEntities::has_remote( const uint32_t id ) const {
    for ( const Arrow &a : this->arrows ) {
        if ( a.id == id && a.net.mirror && a.net.id == 0 ) {
            return true;
        }
    }
    return false;
}

void ArrowEntities::set_remote_pose( const uint32_t id, const glm::dvec3 &pos, const glm::dvec3 &vel ) {
    for ( Arrow &a : this->arrows ) {
        if ( a.id == id ) {
            a.net.pos = pos;
            a.net.recv_pos = pos;
            a.net.vel = vel;
            return;
        }
    }
}

void ArrowEntities::remove_remote( const uint32_t id ) {
    for ( size_t i = 0; i < this->arrows.size( ); i++ ) {
        if ( this->arrows[ i ].id == id ) {
            this->remove_arrow( i );
            return;
        }
    }
}

void ArrowEntities::remove_arrow( const size_t i ) {
    Arrow &a = this->arrows[ i ];
    if ( a.entity != entt::null ) {
        this->render_chain.remove( a.entity );
        a.entity = entt::null;
    }
    this->arrows.erase( this->arrows.begin( ) + i );
}

void ArrowEntities::tick( RepGameState &state, ArrowTickOutput *out, const std::vector<MobRemoteTarget> *remote_targets ) {
    PROFILE_SCOPE( "arrows_tick" );
    World &world = state.world;
    // Bind the sync hub while multiplayer is on; entities with net.id 0
    // behave exactly like single player.
    this->net = this->mp_mode ? &state.multiplayer.entities : nullptr;
    const bool freeze = RepGame::capture_mode( );

    // Player feet AABB (camera pos is the eye position) for stuck-arrow pickup.
    const double feet_y = state.camera.pos.y - state.camera.eye_height;
    const double half_w = PLAYER_WIDTH * 0.5;

    static const std::vector<BodyBox> no_extra;
    std::vector<size_t> dead;
    for ( size_t i = 0; i < this->arrows.size( ); i++ ) {
        Arrow &a = this->arrows[ i ];
        a.prev_pos = a.pos;
        if ( freeze || !arrow_chunk_live( world, a ) ) {
            continue;
        }

        if ( a.net.mirror ) {
            // Mirror of a remote-simulated arrow: no physics — ease toward
            // the last streamed pose. vel tracks net.vel so the render
            // orientation follows the stream (stuck arrows keep their
            // entry direction). The streamed target is dead-reckoned
            // forward between states — except stuck arrows, whose streamed
            // vel is the entry direction, not motion.
            if ( !a.stuck ) {
                a.net.pos += a.net.vel;
            }
            const glm::dvec3 delta = a.net.pos - a.pos;
            if ( glm::length( delta ) > 4.0 ) {
                a.pos = a.net.pos;
            } else {
                a.pos += delta * 0.35;
            }
            a.vel = a.net.vel;
            if ( glm::length( a.vel ) > 1e-6 ) {
                a.orient = glm::normalize( a.vel );
            }
            continue;
        }

        a.age_ticks++;

        if ( a.stuck ) {
            // The block holding the arrow broke: drop free from rest,
            // keeping the entry orientation until gravity bends it.
            const BlockState anchor = world.get_loaded_block( a.stuck_cell );
            if ( anchor.id != LAST_BLOCK_ID && !block_definition_get_definition( anchor.id )->collides_with_player ) {
                a.stuck = 0;
                a.vel = glm::dvec3( 0.0 );
            } else {
                if ( a.pickup_delay > 0 ) {
                    a.pickup_delay--;
                }
                // Walk-over pickup: shaft box vs feet AABB (expanded a
                // little). A full inventory leaves the arrow in place.
                const glm::dvec3 amin = a.pos - glm::dvec3( ARROW_LEN * 0.5 );
                const glm::dvec3 amax = a.pos + glm::dvec3( ARROW_LEN * 0.5 );
                if ( !a.mob_fired && a.pickup_delay == 0 && //
                     amax.x > state.camera.pos.x - half_w - ARROW_PICKUP_EXPAND_XZ && amin.x < state.camera.pos.x + half_w + ARROW_PICKUP_EXPAND_XZ && //
                     amax.z > state.camera.pos.z - half_w - ARROW_PICKUP_EXPAND_XZ && amin.z < state.camera.pos.z + half_w + ARROW_PICKUP_EXPAND_XZ && //
                     amax.y > feet_y - ARROW_PICKUP_EXPAND_Y && amin.y < feet_y + state.camera.player_height + ARROW_PICKUP_EXPAND_Y ) {
                    const int leftover = RepGame::give_item_to_player( state, ARROW, 1 );
                    if ( leftover == 0 ) {
                        audio_play_sfx_gain( "pop", 0.5f );
                        // The pickup may have filled the selected hotbar
                        // slot — refresh the held-item overlay.
                        state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
                        this->send_net_remove( a, NET_REMOVE_PICKED_UP );
                        dead.push_back( i );
                        continue;
                    }
                }
                if ( a.age_ticks >= ARROW_DESPAWN_TICKS ) {
                    this->send_net_remove( a, NET_REMOVE_DESPAWN );
                    dead.push_back( i );
                }
                continue;
            }
        }

        // Medium: lava and open flame destroy the arrow on contact (the
        // fizz feedback of dropped items).
        const glm::ivec3 medium_cell( glm::floor( a.pos ) );
        const BlockState medium = world.get_loaded_block( medium_cell );
        const BlockID medium_fluid = fluid_in_cell( medium );
        if ( !a.fireball && ( medium_fluid == LAVA || medium.id == FIRE || medium.id == SOUL_FIRE ) ) {
            audio_play_sfx_gain( "fizz", audio_distance_gain( glm::length( a.pos - state.camera.pos ) ) );
            this->send_net_remove( a, NET_REMOVE_DIED );
            dead.push_back( i );
            continue;
        }

        // Integrate: gravity, then medium drag. Fireballs hold a flat
        // trajectory (no gravity or drag).
        if ( !a.fireball ) {
            a.vel.y -= ARROW_GRAVITY;
            a.vel *= medium_fluid != LAST_BLOCK_ID ? ARROW_WATER_DRAG : ARROW_AIR_DRAG;
        }
        if ( glm::length( a.vel ) > 1e-6 ) {
            a.orient = glm::normalize( a.vel );
        }

        const double seg_len = glm::length( a.vel );
        if ( seg_len < 1e-9 ) {
            continue;
        }
        const glm::dvec3 dir = a.vel / seg_len;

        glm::dvec3 amin = arrow_min( a );
        glm::dvec3 amax = amin + glm::dvec3( ARROW_HALF * 2 );
        // move_box only clamps faces the leading edge crosses — a spawn
        // already inside a solid (a point-blank release into a wall) would
        // tunnel straight through. Settle it like a face hit where it sits.
        if ( Collision::box_collides( world, amin, amax, true ) ) {
            if ( a.ender_pearl ) {
                ender_pearl_land( out, a, a.pos, glm::dvec3( 0.0 ) );
                this->send_net_remove( a, NET_REMOVE_DIED );
                dead.push_back( i );
                continue;
            }
            a.pos += dir * ( ARROW_HALF + 0.1 - ARROW_LEN * 0.5 );
            a.stuck = 1;
            const glm::ivec3 tip_cell = glm::ivec3( glm::floor( a.pos + dir * ( ARROW_LEN * 0.5 ) ) );
            a.stuck_cell = arrow_cell_holds( world, tip_cell ) ? tip_cell : arrow_overlap_anchor( world, amin, amax, tip_cell );
            a.pickup_delay = ARROW_PICKUP_DELAY_TICKS;
            arrow_hit_sfx( state, a.pos );
            continue;
        }

        // First mob hitbox along the full intended segment — resolved
        // against the block hit below so a nearer wall wins. A mob-fired
        // arrow tests player hitboxes instead (it can't hit mobs — the
        // skeleton would shoot itself on release).
        double mob_t = 0.0;
        const int mob = a.mob_fired ? -1 : world.mobs.raycast( a.pos, dir, seg_len, &mob_t );
        double player_t = 0.0;
        const int32_t player = a.mob_fired ? this->raycast_players( state, remote_targets, a.pos, dir, seg_len, &player_t ) : -2;

        // Move a tiny box at the arrow center: stops flush on the first
        // colliding face (plants/torches don't collide), so the tip reads
        // as embedded once the pose is adjusted below.
        const glm::dvec3 want = a.vel;
        const glm::dvec3 start_min = amin;
        bool hit_axis[ 3 ];
        int hit_extra_axis[ 3 ];
        bool standing = false;
        Collision::move_box( world, amin, amax, want, no_extra, hit_axis, hit_extra_axis, &standing, -1, true );
        const bool box_hit = hit_axis[ 0 ] || hit_axis[ 1 ] || hit_axis[ 2 ];
        glm::dvec3 landed = amin + glm::dvec3( ARROW_HALF );
        if ( box_hit ) {
            // move_box finishes the whole substep on every axis, so a face
            // reached mid-substep still lets the lateral axes slide to the
            // substep end — grazing shots then land on a lattice
            // ~COLLISION_MAX_SUBSTEP apart along the wall instead of where
            // the box touched. Re-march the segment for the first contact
            // so the stick lands at the true hit point.
            double lo = 0.0, hi = 1.0;
            for ( int it = 0; it < 12; it++ ) {
                const double mid = ( lo + hi ) * 0.5;
                const glm::dvec3 tmin = start_min + want * mid;
                if ( Collision::box_collides( world, tmin, tmin + glm::dvec3( ARROW_HALF * 2 ), true ) ) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            landed = start_min + want * lo + glm::dvec3( ARROW_HALF );
            // Anchor probing below reads the box at rest.
            amin = start_min + want * lo;
            amax = amin + glm::dvec3( ARROW_HALF * 2 );
        }
        const double traveled = glm::length( landed - a.pos );

        if ( mob >= 0 && mob_t <= traveled + 1e-4 ) {
            // The mob's box entry is nearer than whatever stopped the box.
            a.pos = a.pos + dir * mob_t;
            if ( a.ender_pearl ) {
                ender_pearl_land( out, a, a.pos, glm::dvec3( 0.0 ) );
            } else {
                if ( out != nullptr ) {
                    out->mob_hits.push_back( { mob, a.pos, a.damage, a.attacker_survival } );
                }
                arrow_hit_sfx( state, a.pos );
            }
            this->send_net_remove( a, NET_REMOVE_DIED );
            dead.push_back( i );
            continue;
        }
        if ( player != -2 && player_t <= traveled + 1e-4 ) {
            // Same resolution for a mob-fired arrow vs a player hitbox.
            a.pos = a.pos + dir * player_t;
            if ( a.ender_pearl ) {
                ender_pearl_land( out, a, a.pos, glm::dvec3( 0.0 ) );
            } else {
                if ( out != nullptr ) {
                    out->player_hits.push_back( { a.pos, a.damage, player } );
                }
                arrow_hit_sfx( state, a.pos );
            }
            this->send_net_remove( a, NET_REMOVE_DIED );
            dead.push_back( i );
            continue;
        }
        a.pos = landed;
        if ( box_hit && !a.fireball ) {
            // Bouncy faces (slime): reflect off slime tops and walls alike,
            // losing speed per axis. Every hit face must be bouncy — one
            // stone face in a corner sticks — and every reflected axis must
            // clear the rest speed, so an arrow skidding across slime sticks
            // once its hops die out instead of bouncing on horizontal speed.
            glm::dvec3 bounced = a.vel;
            bool reflect = true;
            for ( int axis = 0; axis < 3; axis++ ) {
                if ( !hit_axis[ axis ] ) {
                    continue;
                }
                glm::dvec3 probe = landed;
                probe[ axis ] += std::copysign( ARROW_HALF + 1e-3, a.vel[ axis ] );
                const double bounciness = Collision::block_bounciness( world, glm::ivec3( glm::floor( probe ) ) );
                const double speed = Collision::bounce_speed( a.vel[ axis ], bounciness );
                if ( speed > 0.0 ) {
                    bounced[ axis ] = std::copysign( speed, -a.vel[ axis ] );
                } else {
                    reflect = false;
                }
            }
            if ( reflect ) {
                a.vel = bounced;
                a.orient = glm::normalize( a.vel );
                continue;
            }
        }
        if ( box_hit && a.ender_pearl ) {
            // A pearl's flight ends at first contact: report the contact
            // point for the thrower's teleport instead of sticking.
            glm::dvec3 hit_normal( 0.0 );
            int dominant_axis = -1;
            double dominant_speed = 0.0;
            for ( int axis = 0; axis < 3; axis++ ) {
                if ( hit_axis[ axis ] && fabs( a.vel[ axis ] ) > dominant_speed ) {
                    dominant_speed = fabs( a.vel[ axis ] );
                    dominant_axis = axis;
                }
            }
            if ( dominant_axis >= 0 ) {
                hit_normal[ dominant_axis ] = a.vel[ dominant_axis ] > 0.0 ? -1.0 : 1.0;
            }
            ender_pearl_land( out, a, landed, hit_normal );
            this->send_net_remove( a, NET_REMOVE_DIED );
            dead.push_back( i );
            continue;
        }
        if ( box_hit && a.fireball ) {
            // Fireball bursts on contact instead of sticking.
            audio_play_sfx_gain( "fizz", audio_distance_gain( glm::length( a.pos - state.camera.pos ) ) );
            this->send_net_remove( a, NET_REMOVE_DIED );
            dead.push_back( i );
            continue;
        }
        if ( box_hit ) {
            // Stick: seat the center so the tip embeds ~0.1 into the face
            // (landed sits ARROW_HALF back from it). vel keeps the entry
            // direction — it streams to mirrors as the stuck orientation.
            a.pos += dir * ( ARROW_HALF + 0.1 - ARROW_LEN * 0.5 );
            a.stuck = 1;
            // Anchor on the cell whose face actually stopped the box (the
            // dominant motion axis first). The tip cell alone is only a
            // guess: a grazing hit on a face edge leaves the tip over air,
            // and anchoring there made the arrow release and re-land
            // forever.
            int order[ 3 ] = { 0, 1, 2 };
            std::sort( order, order + 3, [ &a ]( const int p, const int q ) { return fabs( a.vel[ p ] ) > fabs( a.vel[ q ] ); } );
            bool anchored = false;
            for ( const int axis : order ) {
                if ( hit_axis[ axis ] && hit_extra_axis[ axis ] < 0 &&
                     arrow_face_anchor( world, amin, amax, axis, a.vel[ axis ] < 0.0 ? -1 : 1, &a.stuck_cell ) ) {
                    anchored = true;
                    break;
                }
            }
            if ( !anchored ) {
                a.stuck_cell = glm::ivec3( glm::floor( a.pos + dir * ( ARROW_LEN * 0.5 ) ) );
            }
            a.pickup_delay = ARROW_PICKUP_DELAY_TICKS;
            arrow_hit_sfx( state, a.pos );
        }
    }

    std::sort( dead.rbegin( ), dead.rend( ) );
    for ( const size_t i : dead ) {
        remove_arrow( i );
    }
}

void ArrowEntities::update_render( const float alpha, const ChunkLoader &chunk_loader, const glm::mat4 &view_look ) {
    if ( !this->render_inited ) {
        return;
    }
    for ( Arrow &a : this->arrows ) {
        const glm::dvec3 rpos = glm::mix( a.prev_pos, a.pos, static_cast<double>( alpha ) );
        if ( a.entity == entt::null ) {
            const std::pair<entt::entity, ItemSpriteInstance &> data = this->render_chain.create_instance( );
            a.entity = data.first;
            data.second.tex_layer = item_icon_texture( a.ender_pearl ? ENDER_PEARL : a.fireball ? FIRE_CHARGE : ARROW );
        }
        ItemSpriteInstance &inst = this->render_chain.get_instance( a.entity );
        // Velocity-aligned shaft: the sprite's +y is the flight direction
        // (the icon's diagonal is rotated in-plane onto it). The sprite
        // plane is the vertical plane through the shaft (+x is world-up),
        // so the arrow keeps a fixed world orientation instead of rolling
        // toward the camera; viewed shaft-on it thins to its extruded
        // edge like a real arrow. Vertical flight degenerates the up
        // reference, so swap in +x for that.
        glm::mat4 m( 0.0f );
        if ( a.fireball || a.ender_pearl ) {
            // Camera-facing billboards: a wide blaze fireball, or the small
            // round ender pearl item sprite. view_look is rotation-only, so
            // its rows are the camera basis; view-space +z faces backward
            // toward the viewer.
            const glm::vec3 right( view_look[ 0 ][ 0 ], view_look[ 1 ][ 0 ], view_look[ 2 ][ 0 ] );
            const glm::vec3 up( view_look[ 0 ][ 1 ], view_look[ 1 ][ 1 ], view_look[ 2 ][ 1 ] );
            const glm::vec3 normal( view_look[ 0 ][ 2 ], view_look[ 1 ][ 2 ], view_look[ 2 ][ 2 ] );
            const float s = a.ender_pearl ? 0.45f : 1.2f;
            m[ 0 ] = glm::vec4( right * s, 0.0f );
            m[ 1 ] = glm::vec4( up * s, 0.0f );
            m[ 2 ] = glm::vec4( normal * s, 0.0f );
        } else {
            const glm::vec3 fwd = glm::length( a.orient ) > 1e-6 ? glm::vec3( glm::normalize( a.orient ) ) : glm::vec3( 0.0f, 1.0f, 0.0f );
            const glm::vec3 up = fabsf( fwd.y ) > 0.999f ? glm::vec3( 1.0f, 0.0f, 0.0f ) : glm::vec3( 0.0f, 1.0f, 0.0f );
            const glm::vec3 normal = glm::normalize( glm::cross( up, fwd ) );
            const float s = static_cast<float>( ARROW_LEN );
            m[ 0 ] = glm::vec4( up * s, 0.0f );
            m[ 1 ] = glm::vec4( fwd * s, 0.0f );
            m[ 2 ] = glm::vec4( normal * s, 0.0f );
            // Rotate the icon's diagonal onto +y with the tip leading (the
            // mesh's +y samples image-down, so the tail->tip diagonal maps to
            // +y at 315 deg, not 135 deg) about the sprite's own center — the shaft
            // stays centered on pos, tip at +ARROW_LEN/2 along the flight dir.
            m = m * glm::rotate( glm::mat4( 1.0f ), glm::radians( 315.0f ), glm::vec3( 0.0f, 0.0f, 1.0f ) );
        }
        m[ 3 ] = glm::vec4( glm::vec3( rpos ), 1.0f );
        m = m * glm::translate( glm::mat4( 1.0f ), glm::vec3( -0.5f, -0.5f, -0.5f / 16.0f ) );
        inst.transform = m;
        inst.light = chunk_loader.light_sample( glm::vec3( rpos ) );
    }
    this->render_chain.invalidate_all( );
}

void ArrowEntities::draw( const Renderer &renderer, const Shader &item_sprite_shader ) {
    if ( !this->render_inited ) {
        return;
    }
    this->render_chain.draw( renderer, item_sprite_shader );
}

void ArrowEntities::cleanup( ) {
    this->render_chain.clear( );
    this->arrows.clear( );
}

// ---------------------------------------------------------------------------
// Multiplayer sync ("causer simulates", like BlockBodies): the spawning
// client runs the flight sim and streams ENTITY_STATE; everyone else holds
// mirrors. Role drops never move arrow ownership — the record rides in the
// entity's current chunk.
// ---------------------------------------------------------------------------

void ArrowEntities::set_multiplayer_mode( const bool mp_mode, NetEntities *net ) {
    this->mp_mode = mp_mode;
    this->net = mp_mode ? net : nullptr;
}

void ArrowEntities::announce_spawn( Arrow &a ) {
    if ( this->net == nullptr || a.net.id != 0 ) {
        return;
    }
    const NetEntityId nid = this->net->mint_id( );
    if ( nid == 0 ) {
        return;
    }
    a.net.id = nid;
    NetEntityRecord rec;
    rec.id = nid;
    rec.kind = NetEntityKind::ARROW;
    rec.x = a.pos.x;
    rec.y = a.pos.y;
    rec.z = a.pos.z;
    rec.vx = static_cast<float>( a.vel.x );
    rec.vy = static_cast<float>( a.vel.y );
    rec.vz = static_cast<float>( a.vel.z );
    rec.health = a.damage;
    rec.age_ticks = a.age_ticks;
    rec.flags = ( a.stuck ? NET_ARROW_FLAG_STUCK : 0u ) | ( a.attacker_survival ? NET_ARROW_FLAG_ATTACKER_SURVIVAL : 0u ) |
                ( a.mob_fired ? NET_ARROW_FLAG_MOB_FIRED : 0u ) | ( a.fireball ? NET_ARROW_FLAG_FIREBALL : 0u ) |
                ( a.ender_pearl ? NET_ARROW_FLAG_ENDER_PEARL : 0u );
    this->net->send_spawn( rec );
}

void ArrowEntities::send_net_remove( Arrow &a, const uint8_t reason ) {
    netsync_send_remove( this->net, a.net, reason );
}

ArrowEntities::Arrow *ArrowEntities::find_by_net_id( const NetEntityId net_id ) {
    return netsync_find( this->arrows, net_id );
}

bool ArrowEntities::spawn_record( const NetEntityRecord &rec, const bool mirror ) {
    if ( this->arrows.size( ) >= MAX_ARROWS ) {
        return false;
    }
    Arrow a;
    a.id = this->next_id++;
    if ( this->next_id == 0 ) {
        this->next_id = 1;
    }
    a.pos = glm::dvec3( rec.x, rec.y, rec.z );
    a.prev_pos = a.pos;
    a.vel = glm::dvec3( rec.vx, rec.vy, rec.vz );
    a.orient = glm::length( a.vel ) > 1e-6 ? glm::normalize( a.vel ) : glm::dvec3( 0.0, 1.0, 0.0 );
    a.damage = rec.health > 0.0f ? rec.health : ARROW_DAMAGE;
    arrow_apply_net_flags( a, rec.flags, a.pos, a.vel );
    a.age_ticks = rec.age_ticks;
    if ( a.stuck ) {
        // Adopted straight onto a wall: hold the same pickup cooldown as a
        // locally-landed arrow (the delay isn't streamed).
        a.pickup_delay = ARROW_PICKUP_DELAY_TICKS;
    }
    netsync_apply_record( a.net, rec, mirror );
    this->arrows.push_back( a );
    return true;
}

void ArrowEntities::net_apply_spawn( const NetEntityRecord &rec, const bool mirror ) {
    Arrow *existing = this->find_by_net_id( rec.id );
    if ( existing != nullptr ) {
        // Already local (e.g. our own echo or a relayed re-spawn): retarget
        // mirrors; owned arrows keep simulating.
        if ( existing->net.mirror ) {
            existing->net.pos = glm::dvec3( rec.x, rec.y, rec.z );
            existing->net.recv_pos = existing->net.pos;
            existing->net.vel = glm::dvec3( rec.vx, rec.vy, rec.vz );
            existing->net.chunk = net_entity_chunk_of( existing->net.pos );
            arrow_apply_net_flags( *existing, rec.flags, existing->net.pos, existing->net.vel );
        }
        return;
    }
    this->spawn_record( rec, mirror );
}

void ArrowEntities::net_apply_state( const NetEntityStateEntry &e ) {
    Arrow *a = this->find_by_net_id( e.id );
    if ( a == nullptr || !a->net.mirror ) {
        return;
    }
    if ( e.present & ( NET_SE_POS_ABS | NET_SE_POS_DELTA ) ) {
        a->net.recv_pos = glm::dvec3( e.x, e.y, e.z );
        a->net.pos = a->net.recv_pos;
        netsync_track_chunk( a->net, a->net.pos );
    }
    if ( e.present & NET_SE_VEL ) {
        a->net.vel = glm::dvec3( e.vx, e.vy, e.vz );
    }
    if ( e.present & NET_SE_FLAGS ) {
        arrow_apply_net_flags( *a, e.flags, a->net.pos, a->net.vel );
    }
}

void ArrowEntities::net_apply_remove( const NetEntityId net_id ) {
    for ( size_t i = 0; i < this->arrows.size( ); i++ ) {
        if ( this->arrows[ i ].net.id == net_id && net_id != 0 ) {
            remove_arrow( i );
            return;
        }
    }
}

void ArrowEntities::net_apply_transfer( const NetEntityRecord &rec ) {
    // Sim handover after the causer disconnected: we now own the arrow.
    Arrow *a = this->find_by_net_id( rec.id );
    if ( a == nullptr ) {
        if ( !this->spawn_record( rec, false ) ) {
            return;
        }
        a = &this->arrows.back( );
    } else {
        // Resume the sim from the last streamed pose rather than the
        // mirror's eased approximation.
        a->pos = a->net.pos;
        a->vel = a->net.vel;
    }
    if ( a->stuck && a->pickup_delay == 0 ) {
        a->pickup_delay = ARROW_PICKUP_DELAY_TICKS;
    }
    a->net.mirror = false;
    a->net.sent = false; // stream resumes with the next collect
}

void ArrowEntities::net_apply_chunk_role( const glm::ivec3 &chunk, const uint8_t role, const std::vector<NetEntityRecord> &records, const std::set<NetEntityId> &keep_ids ) {
    if ( role == NET_ROLE_NONE ) {
        for ( size_t i = 0; i < this->arrows.size( ); ) {
            if ( this->arrows[ i ].net.mirror && this->arrows[ i ].net.chunk == chunk ) {
                remove_arrow( i );
            } else {
                i++;
            }
        }
        return;
    }
    // VIEWER/OWNER: sync mirror arrows to the record list. Roles don't move
    // arrow ownership — arrows we simulate are left alone.
    std::unordered_map<NetEntityId, const NetEntityRecord *> by_id;
    for ( const NetEntityRecord &rec : records ) {
        if ( rec.kind == NetEntityKind::ARROW ) {
            by_id[ rec.id ] = &rec;
        }
    }
    for ( size_t i = 0; i < this->arrows.size( ); ) {
        const Arrow &a = this->arrows[ i ];
        if ( a.net.mirror && a.net.id != 0 && a.net.chunk == chunk && by_id.find( a.net.id ) == by_id.end( ) && !keep_ids.count( a.net.id ) ) {
            remove_arrow( i );
        } else {
            i++;
        }
    }
    for ( const NetEntityRecord &rec : records ) {
        if ( rec.kind != NetEntityKind::ARROW ) {
            continue;
        }
        Arrow *existing = this->find_by_net_id( rec.id );
        if ( existing != nullptr ) {
            if ( existing->net.mirror ) {
                existing->net.pos = glm::dvec3( rec.x, rec.y, rec.z );
                existing->net.recv_pos = existing->net.pos;
                existing->net.vel = glm::dvec3( rec.vx, rec.vy, rec.vz );
                // The grant's chunk is authoritative (margin records have
                // floor(pos) != the server's chunk).
                existing->net.chunk = chunk;
                arrow_apply_net_flags( *existing, rec.flags, existing->net.pos, existing->net.vel );
            }
        } else if ( this->spawn_record( rec, true ) ) {
            this->arrows.back( ).net.chunk = chunk;
        }
    }
}

void ArrowEntities::net_disconnect( ) {
    // Mirror arrows freeze mid-flight without their sim — drop them. Arrows
    // we simulate keep flying locally.
    for ( size_t i = 0; i < this->arrows.size( ); ) {
        if ( this->arrows[ i ].net.mirror ) {
            remove_arrow( i );
        } else {
            i++;
        }
    }
}

void ArrowEntities::collect_net_state( std::vector<NetEntityStateEntry> &out, const long tick_number ) {
    for ( Arrow &a : this->arrows ) {
        if ( a.net.id == 0 || a.net.mirror ) {
            continue;
        }
        const bool keyframe = !a.net.sent || netsync_keyframe_due( a.net, a.pos, tick_number );
        const bool crossing = a.net.sent && netsync_chunk_changed( a.net, a.pos );
        // Dead reckoning: emit only when the sim diverges from what the
        // receiver predicts (or a chunk boundary was crossed / the
        // move-gated keyframe backstop is due). Stuck arrows predict vel 0
        // — the streamed vel is the entry direction (orientation), not
        // motion.
        const glm::dvec3 eff_vel = a.stuck ? glm::dvec3( 0.0 ) : a.vel;
        if ( !keyframe && !crossing && !netsync_drifted( a.net, a.pos, eff_vel, tick_number ) &&
             !netsync_stale( a.net, a.pos ) ) {
            continue;
        }
        NetEntityStateEntry e;
        e.id = a.net.id;
        e.kind = static_cast<uint8_t>( NetEntityKind::ARROW );
        e.baseline = a.net.sent_pos;
        e.present = static_cast<uint8_t>( ( keyframe ? NET_SE_POS_ABS : NET_SE_POS_DELTA ) | NET_SE_VEL | NET_SE_FLAGS );
        const glm::dvec3 wire_pos = netsync_decoded_pos( a.net, a.pos, keyframe );
        e.x = wire_pos.x;
        e.y = wire_pos.y;
        e.z = wire_pos.z;
        const glm::dvec3 wire_vel = netsync_wire_vel( a.vel );
        e.vx = static_cast<float>( wire_vel.x );
        e.vy = static_cast<float>( wire_vel.y );
        e.vz = static_cast<float>( wire_vel.z );
        e.flags = ( a.stuck ? NET_ARROW_FLAG_STUCK : 0u ) | ( a.attacker_survival ? NET_ARROW_FLAG_ATTACKER_SURVIVAL : 0u ) |
                  ( a.mob_fired ? NET_ARROW_FLAG_MOB_FIRED : 0u ) | ( a.fireball ? NET_ARROW_FLAG_FIREBALL : 0u ) |
                  ( a.ender_pearl ? NET_ARROW_FLAG_ENDER_PEARL : 0u );
        out.push_back( e );
        // The server now applies its boundary hysteresis to this pos. The
        // receiver's prediction runs on eff_vel (0 while stuck).
        netsync_mark_sent( a.net, wire_pos, netsync_wire_vel( eff_vel ), tick_number, keyframe );
    }
}
