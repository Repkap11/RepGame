#include "common/item_entities.hpp"
#include "common/utils/env_config.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <unordered_map>

#include "common/RepGame.hpp"
#include "common/audio.hpp"
#include "common/block.hpp"
#include "common/chunk_loader.hpp"
#include "common/chunk.hpp"
#include "common/fluid.hpp"
#include "common/multiplayer.hpp"
#include "common/net_entities.hpp"
#include "common/ui_overlay_buffers.hpp"
#include "common/utils/profile.hpp"
#include "common/utils/ray_traversal.hpp"
#include "common/constants_sim.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/constants_physics.hpp"
#include "common/constants_player.hpp"

// Per-tick constants at UPS_RATE (144). Gravity and air drag are MC's item
// values (0.04/tick², 0.98 at 20 TPS) rescaled to 144 UPS: ~16 blocks/s²
// (0.00077/tick²) and 0.9972 drag — gentler than the player's
// GRAVITY_STRENGTH. Ground friction 0.6 on xz. In a fluid the item rides a
// submersion spring: buoyancy scales with the submerged fraction minus
// gravity, and drag lerps air->water with it, so nothing in the force model
// is discontinuous as the item bobs through the surface. The spring's
// target is the bilinear corner-height surface the renderer draws
// (item_surface_at) — continuous across cell boundaries, unlike the old
// per-cell flat level which stepped the target as the item drifted. The
// surface's own downhill gradient pushes the item with the current
// (ITEM_FLOW_ACCEL) and a falling column drags it down (ITEM_FALL_*).
#define ITEM_GRAVITY 0.00077
// Fully-submerged rise: (B - G) * 0.9/0.1 — 0.0037 sat at the 0.03 cap,
// ~1.5x the old 0.0022 terminal.
#define ITEM_WATER_BUOYANCY 0.0045
#define ITEM_WATER_RISE_CAP 0.03
#define ITEM_FLOW_ACCEL 0.004
#define ITEM_FALL_PULL 0.002
#define ITEM_FALL_SPEED 0.02
#define ITEM_AIR_DRAG 0.9972
#define ITEM_WATER_DRAG 0.9
#define ITEM_GROUND_FRICTION 0.6
// Player pickup: items with pickup_delay 0 within this distance of the
// player's chest magnet toward it; an overlap with the feet AABB (expanded
// this much horizontally/vertically) is collected.
#define ITEM_MAGNET_RADIUS 2.0
#define ITEM_MAGNET_PULL 0.2
#define ITEM_PICKUP_EXPAND_XZ 1.0
#define ITEM_PICKUP_EXPAND_Y 0.5
// Stacks of the same item merge into the older entity within this distance,
// checked every MERGE_INTERVAL ticks, capped at item_max_stack.
#define ITEM_MERGE_RADIUS 0.5
#define ITEM_MERGE_INTERVAL 10

// The shared extruded-sprite mesh: a 16x16 tile in the unit square [0,1]²
// extruded 1/16 in z. Every quad — front/back texel cells and the side/cap
// slices — is pinned to exactly one texel: all four vertices carry that
// texel's center uv, so uv interpolation is constant across the quad and the
// fragment's per-texel alpha test is all-or-nothing per quad. Without that,
// MSAA shades a pixel straddling a texel boundary once at its center and a
// center landing in a transparent texel discards the whole pixel even though
// its covered samples lie in the opaque texel — see-through pinholes along
// the icon's texel grid. 1536 quads total.
#define ITEM_SPRITE_QUADS ( 16 * 16 * 6 )
#define ITEM_SPRITE_VERTS ( ITEM_SPRITE_QUADS * 4 )
#define ITEM_SPRITE_INDICES ( ITEM_SPRITE_QUADS * 6 )

static ParticleVertex item_sprite_vb[ ITEM_SPRITE_VERTS ];
static unsigned int item_sprite_ib[ ITEM_SPRITE_INDICES ];
static bool item_sprite_mesh_built = false;

static void sprite_quad( int q, float x0, float y0, float x1, float y1, float z0, float z1, unsigned int face, float u0, float v0, float u1, float v1, int flip ) {
    // Axis-aligned quad: varying axes picked by the plane (z0==z1: xy plane;
    // x0==x1: zy plane; y0==y1: xz plane). flip selects the winding so the
    // face stays outward — matches how a face is oriented on the cube mesh.
    ParticleVertex *v = &item_sprite_vb[ q * 4 ];
    if ( z0 == z1 ) { // xy quad at fixed z
        v[ 0 ] = { x0, y0, z0, u0, v0, face };
        v[ 1 ] = { x1, y0, z0, u1, v0, face };
        v[ 2 ] = { x1, y1, z0, u1, v1, face };
        v[ 3 ] = { x0, y1, z0, u0, v1, face };
    } else if ( x0 == x1 ) { // zy quad at fixed x
        v[ 0 ] = { x0, y0, z0, u0, v0, face };
        v[ 1 ] = { x0, y0, z1, u0, v0, face };
        v[ 2 ] = { x0, y1, z1, u0, v1, face };
        v[ 3 ] = { x0, y1, z0, u0, v1, face };
    } else { // xz quad at fixed y
        v[ 0 ] = { x0, y0, z0, u0, v0, face };
        v[ 1 ] = { x1, y0, z0, u1, v0, face };
        v[ 2 ] = { x1, y0, z1, u1, v0, face };
        v[ 3 ] = { x0, y0, z1, u0, v0, face };
    }
    unsigned int *ix = &item_sprite_ib[ q * 6 ];
    if ( flip ) {
        ix[ 0 ] = q * 4 + 0;
        ix[ 1 ] = q * 4 + 2;
        ix[ 2 ] = q * 4 + 1;
        ix[ 3 ] = q * 4 + 0;
        ix[ 4 ] = q * 4 + 3;
        ix[ 5 ] = q * 4 + 2;
    } else {
        ix[ 0 ] = q * 4 + 0;
        ix[ 1 ] = q * 4 + 1;
        ix[ 2 ] = q * 4 + 2;
        ix[ 3 ] = q * 4 + 0;
        ix[ 4 ] = q * 4 + 2;
        ix[ 5 ] = q * 4 + 3;
    }
}

static void build_item_sprite_mesh( ) {
    if ( item_sprite_mesh_built ) {
        return;
    }
    item_sprite_mesh_built = true;
    int q = 0;
    const float d = 1.0f / 16.0f;
    for ( int i = 0; i < 16; i++ ) {
        for ( int j = 0; j < 16; j++ ) {
            const float u = ( i + 0.5f ) / 16.0f;
            const float v = ( j + 0.5f ) / 16.0f;
            // Front (+z) and back (-z): one quad per texel, u along +x and v
            // along +y as before so the icon isn't mirrored.
            sprite_quad( q++, i * d, j * d, ( i + 1 ) * d, ( j + 1 ) * d, d, d, FACE_FRONT, u, v, u, v, 0 );
            sprite_quad( q++, i * d, j * d, ( i + 1 ) * d, ( j + 1 ) * d, 0.0f, 0.0f, FACE_BACK, u, v, u, v, 1 );
            // Left edge of column i (normal -x) and right edge (normal +x),
            // row j of that column.
            sprite_quad( q++, i * d, j * d, i * d, ( j + 1 ) * d, 0.0f, d, FACE_LEFT, u, v, u, v, 0 );
            sprite_quad( q++, ( i + 1 ) * d, j * d, ( i + 1 ) * d, ( j + 1 ) * d, 0.0f, d, FACE_RIGHT, u, v, u, v, 1 );
            // Bottom edge of row j (normal -y) and top edge (normal +y),
            // column i of that row.
            sprite_quad( q++, i * d, j * d, ( i + 1 ) * d, j * d, 0.0f, d, FACE_BOTTOM, u, v, u, v, 0 );
            sprite_quad( q++, i * d, ( j + 1 ) * d, ( i + 1 ) * d, ( j + 1 ) * d, 0.0f, d, FACE_TOP, u, v, u, v, 1 );
        }
    }
}

const ParticleVertex *item_sprite_mesh_vertices( int *count ) {
    build_item_sprite_mesh( );
    *count = ITEM_SPRITE_VERTS;
    return item_sprite_vb;
}

const unsigned int *item_sprite_mesh_indices( int *count ) {
    build_item_sprite_mesh( );
    *count = ITEM_SPRITE_INDICES;
    return item_sprite_ib;
}

void ItemEntities::init( const VertexBufferLayout &vbl_object_vertex, const VertexBufferLayout &vbl_block_object_instance, const VertexBufferLayout &vbl_item_instance ) {
    build_item_sprite_mesh( );
    this->render_cube.init( vbl_object_vertex, vbl_block_object_instance, vd_data_player_object, VB_DATA_SIZE_PARTICLE, ib_data_solid, IB_SOLID_SIZE );
    this->render_sprite.init( vbl_object_vertex, vbl_item_instance, item_sprite_vb, ITEM_SPRITE_VERTS, item_sprite_ib, ITEM_SPRITE_INDICES );
    this->render_held.init( vbl_object_vertex, vbl_item_instance, item_sprite_vb, ITEM_SPRITE_VERTS, item_sprite_ib, ITEM_SPRITE_INDICES );
    this->render_held_block.init( vbl_object_vertex, vbl_block_object_instance, vd_data_player_object, VB_DATA_SIZE_PARTICLE, ib_data_solid, IB_SOLID_SIZE );
    this->render_inited = true;

    // REPGAME_ITEM_TEST="name,x,y,z[,count];..." — exact spawns for
    // deterministic captures, stationary with an effectively infinite
    // pickup delay so they stay put.
    const char *spec = env_get( "REPGAME_ITEM_TEST" );
    if ( spec != nullptr ) {
        char buf[ 1024 ];
        strncpy( buf, spec, sizeof( buf ) - 1 );
        buf[ sizeof( buf ) - 1 ] = 0;
        for ( char *entry = strtok( buf, ";" ); entry != nullptr; entry = strtok( nullptr, ";" ) ) {
            char name[ 40 ];
            double x, y, z;
            int amount = 1;
            if ( sscanf( entry, "%39[^,],%lf,%lf,%lf,%d", name, &x, &y, &z, &amount ) < 4 ) {
                pr_debug( "REPGAME_ITEM_TEST: bad entry '%s' (want name,x,y,z[,count])", entry );
                continue;
            }
            const ItemID item = item_id_from_name( name );
            if ( item == LAST_BLOCK_ID ) {
                pr_debug( "REPGAME_ITEM_TEST: unknown item '%s'", name );
                continue;
            }
            // Non-persistent (never written to an items file) and facing the
            // -z/+z axis (spin_seed 0): captures see the icon face-on.
            const uint32_t id = this->spawn( item, amount > 0 ? amount : 1, glm::dvec3( x, y, z ), glm::dvec3( 0.0 ), INT_MAX / 2, 0 );
            (void)id;
            this->items.back( ).spin_seed = 0.0f;
        }
    }
}

void resolve_item_faces( const ItemID item, unsigned short face[ NUM_FACES_IN_CUBE ] ) {
    const BlockState state = { static_cast<BlockID>( item ), 0, 0, static_cast<BlockID>( item ), 0 };
    const Block *block = block_definition_get_definition( state.id );
    BlockCoords coords = {};
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        coords.face[ f ] = block->textures[ f ];
    }
    block_adjust_coord_based_on_state( block, &state, &coords );
    // block_icon_face maps each drawn face back to the def face for yawed
    // icons (panes draw the plate turned 90 — see block_icon_boxes).
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        face[ f ] = coords.face[ block_icon_face( block, f ) ];
    }
}

static glm::dvec3 item_center( const ItemEntities::ItemEntity &it ) {
    return it.pos + glm::dvec3( 0.0, ItemEntities::ITEM_SIZE * 0.5, 0.0 );
}

static glm::dvec3 item_min( const ItemEntities::ItemEntity &it ) {
    return it.pos - glm::dvec3( ItemEntities::ITEM_SIZE * 0.5, 0.0, ItemEntities::ITEM_SIZE * 0.5 );
}

// Spin phase seed: derived from the entity id in single player but from
// the wire net_id in multiplayer so every client's mirror spins in phase.
static float item_spin_seed( const uint64_t id ) {
    return static_cast<float>( ( id * 2654435761ull ) % 1024 ) / 1024.0f * 6.2831853f;
}

void ItemEntities::render_pose( const ItemEntity &it, const float alpha, float *yaw, float *bob ) {
    const double t = static_cast<double>( it.age_ticks + static_cast<double>( alpha ) ) / UPS_RATE;
    *yaw = it.spin_seed + static_cast<float>( t ) * 2.0f;
    *bob = ( it.grounded || it.in_water ) ? 0.05f + 0.05f * sinf( it.spin_seed + static_cast<float>( t ) * 2.0f ) : 0.0f;
}

bool ItemEntities::item_chunk_live( World &world, const ItemEntity &it ) const {
    const Chunk *chunk = world.get_loaded_chunk( glm::ivec3( glm::floor( item_center( it ) ) ) );
    return chunk != nullptr && chunk->load_state == CHUNK_LIVE;
}

void ItemEntities::drop_render_instance( ItemEntity &it ) {
    const bool cube = item_is_block( it.item ) && item_icon_is_isometric( it.item );
    for ( int i = 0; i < ICON_MAX_BOXES; i++ ) {
        if ( it.entities[ i ] == entt::null ) {
            continue;
        }
        if ( cube ) {
            this->render_cube.remove( it.entities[ i ] );
        } else {
            this->render_sprite.remove( it.entities[ i ] );
        }
        it.entities[ i ] = entt::null;
    }
}

void ItemEntities::collect_box( const glm::dvec3 &lo, const glm::dvec3 &hi, int ( *accept )( ItemID, int, void * ), void *ctx ) {
    const double half = ITEM_SIZE * 0.5;
    for ( size_t i = 0; i < this->items.size( ); i++ ) {
        ItemEntity &it = this->items[ i ];
        if ( it.pickup_delay > 0 || it.pickup_pending || it.net.mirror || it.net.id != 0 || it.count <= 0 ) {
            continue;
        }
        // pos is the box's bottom-center.
        if ( it.pos.x + half <= lo.x || it.pos.x - half >= hi.x ||
             it.pos.y + ITEM_SIZE <= lo.y || it.pos.y >= hi.y ||
             it.pos.z + half <= lo.z || it.pos.z - half >= hi.z ) {
            continue;
        }
        int take = accept( it.item, it.count, ctx );
        if ( take > it.count ) {
            take = it.count;
        }
        if ( take <= 0 ) {
            continue;
        }
        it.count -= take;
        if ( it.count <= 0 ) {
            remove_item( i );
            i--;
        }
    }
}

void ItemEntities::for_each_net_in_box( const glm::dvec3 &lo, const glm::dvec3 &hi, void ( *visit )( ItemEntity &, void * ), void *ctx ) {
    const double half = ITEM_SIZE * 0.5;
    for ( ItemEntity &it : this->items ) {
        if ( it.pickup_delay > 0 || it.pickup_pending || it.net.mirror || it.net.id == 0 || it.count <= 0 ) {
            continue;
        }
        if ( it.pos.x + half <= lo.x || it.pos.x - half >= hi.x ||
             it.pos.y + ITEM_SIZE <= lo.y || it.pos.y >= hi.y ||
             it.pos.z + half <= lo.z || it.pos.z - half >= hi.z ) {
            continue;
        }
        visit( it, ctx );
    }
}

void ItemEntities::remove_item( const size_t i ) {
    ItemEntity &it = this->items[ i ];
    drop_render_instance( it );
    this->items.erase( this->items.begin( ) + i );
}

uint32_t ItemEntities::spawn( const ItemID item, const int count, const glm::dvec3 &pos, const glm::dvec3 &vel, const int pickup_delay, const int persistent, const bool from_net ) {
    if ( this->items.size( ) >= MAX_ITEM_ENTITIES ) {
        // Evict the oldest entity (lowest id).
        size_t oldest = 0;
        for ( size_t i = 1; i < this->items.size( ); i++ ) {
            if ( this->items[ i ].id < this->items[ oldest ].id ) {
                oldest = i;
            }
        }
        remove_item( oldest );
    }
    ItemEntity it;
    it.id = this->next_id++;
    if ( this->next_id == 0 ) {
        this->next_id = 1;
    }
    it.item = item;
    it.count = count;
    it.pos = pos;
    it.prev_pos = pos;
    it.vel = vel;
    it.pickup_delay = pickup_delay;
    it.persistent = persistent;
    it.spin_seed = item_spin_seed( it.id );
    if ( item_is_block( item ) ) {
        resolve_item_faces( item, it.face );
    }
    this->items.push_back( it );
    ItemEntity &back = this->items.back( );
    back.net.chunk = glm::ivec3( glm::floor( pos / glm::dvec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z ) ) );
    // Multiplayer: announce the spawn to the server. mint_id returns 0
    // before WELCOME — those entities stay local-only forever.
    if ( this->net != nullptr && !from_net ) {
        const NetEntityId nid = this->net->mint_id( );
        if ( nid != 0 ) {
            back.net.id = nid;
            back.spin_seed = item_spin_seed( nid );
            NetEntityRecord rec;
            rec.id = nid;
            rec.kind = NetEntityKind::ITEM;
            rec.x = back.pos.x;
            rec.y = back.pos.y;
            rec.z = back.pos.z;
            rec.vx = static_cast<float>( back.vel.x );
            rec.vy = static_cast<float>( back.vel.y );
            rec.vz = static_cast<float>( back.vel.z );
            rec.type = back.item;
            rec.count = back.count;
            rec.age_ticks = back.age_ticks;
            rec.pickup_delay = back.pickup_delay;
            this->net->send_spawn( rec );
        }
    }
    return it.id;
}

uint32_t ItemEntities::spawn_remote( const ItemID item, const int count, const glm::dvec3 &pos ) {
    const uint32_t id = this->spawn( item, count, pos, glm::dvec3( 0.0 ), INT_MAX / 2, 0, true );
    for ( ItemEntity &it : this->items ) {
        if ( it.id == id ) {
            it.net.mirror = true;
            it.net.pos = pos;
            it.net.recv_pos = pos;
            it.net.vel = glm::dvec3( 0.0 );
            return id;
        }
    }
    return 0;
}

bool ItemEntities::has_remote( const uint32_t id ) const {
    for ( const ItemEntity &it : this->items ) {
        if ( it.id == id && it.net.mirror && it.net.id == 0 ) {
            return true;
        }
    }
    return false;
}

void ItemEntities::set_remote_pose( const uint32_t id, const glm::dvec3 &pos, const int count ) {
    for ( ItemEntity &it : this->items ) {
        if ( it.id == id ) {
            it.net.pos = pos;
            it.net.recv_pos = pos;
            it.net.vel = glm::dvec3( 0.0 );
            it.count = count;
            return;
        }
    }
}

void ItemEntities::remove_remote( const uint32_t id ) {
    for ( size_t i = 0; i < this->items.size( ); i++ ) {
        if ( this->items[ i ].id == id ) {
            this->remove_item( i );
            return;
        }
    }
}

int ItemEntities::raycast_remote( const glm::dvec3 &origin, const glm::dvec3 &dir, const double max_dist, double *out_dist ) const {
    int best = -1;
    double best_t = max_dist;
    for ( size_t i = 0; i < this->items.size( ); i++ ) {
        const ItemEntity &it = this->items[ i ];
        if ( !it.net.mirror || it.net.id != 0 || it.pickup_pending ) {
            continue;
        }
        const double visual_scale = 2.0;
        const double half = ITEM_SIZE * visual_scale * 0.5 + 0.1;
        const double height = ITEM_SIZE * visual_scale + 0.15;
        const glm::dvec3 lo( it.pos.x - half, it.pos.y, it.pos.z - half );
        const glm::dvec3 hi( it.pos.x + half, it.pos.y + height, it.pos.z + half );
        double t = 0.0;
        if ( RayTraversal::ray_aabb_entry( origin, dir, lo, hi, best_t, &t ) && t < best_t ) {
            best = static_cast<int>( i );
            best_t = t;
        }
    }
    if ( best >= 0 && out_dist != nullptr ) {
        *out_dist = best_t;
    }
    return best;
}

const ItemEntities::ItemEntity *ItemEntities::entity_at( const int index ) const {
    return index >= 0 && index < static_cast<int>( this->items.size( ) ) ? &this->items[ index ] : nullptr;
}

void ItemEntities::impulse( const glm::dvec3 &center, const double radius, const double strength ) {
    for ( ItemEntity &it : this->items ) {
        if ( it.net.mirror ) {
            continue; // mirrors are shoved by their own owner's blast
        }
        const glm::dvec3 offset = item_center( it ) - center;
        const double d = glm::length( offset );
        if ( d >= radius ) {
            continue;
        }
        const glm::dvec3 dir = d > 1e-6 ? offset / d : glm::dvec3( 0.0, 1.0, 0.0 );
        // Items are light: take 3x the body shove.
        it.vel += dir * strength * ( 1.0 - d / radius ) * 3.0;
        it.grounded = 0;
    }
}

void ItemEntities::push_with_moving_boxes( World &world, const MovingBoxPushSet &push ) {
    for ( ItemEntity &it : this->items ) {
        if ( it.net.mirror || it.pickup_pending || !item_chunk_live( world, it ) ) {
            continue;
        }
        glm::dvec3 min = item_min( it );
        glm::dvec3 max = min + glm::dvec3( ITEM_SIZE );
        const glm::dvec3 before = min;
        for ( const MovingBodyBox &moving : push.movers ) {
            Collision::apply_moving_box_push( world, moving, min, max, push.collision );
        }
        it.pos += min - before;
    }
}

// Cell-keyed spatial hash for the merge broadphase (same scheme as the
// BlockBodies one).
static int64_t item_cell_key( const glm::ivec3 &c ) {
    return ( ( static_cast<int64_t>( c.x ) & 0x1FFFFF ) << 42 ) | ( ( static_cast<int64_t>( c.y ) & 0x1FFFFF ) << 21 ) | ( static_cast<int64_t>( c.z ) & 0x1FFFFF );
}

// Bilinear fluid surface at (fx, fz) inside `cell` — the same corner-
// height field the chunk mesher renders: each corner averages the four
// cells meeting there (fluid_corner_height), interpolated across the cell
// face, so the float target slopes smoothly across cell boundaries instead
// of stepping per level. *flow gets the downhill vector of that surface
// (-dh/dx, -dh/dz in heights per block); zero on a flat surface, so still
// water doesn't push.
static double item_surface_at( World &world, const glm::ivec3 &cell, const BlockID fluid,
                               const double fx, const double fz, glm::dvec2 *flow ) {
    const Block *def = block_definition_get_definition( fluid );
    const int own_height = fluid_level_height( fluid_level( world.get_loaded_block( cell ) ), def->flow_range );
    // The 3x3 row around the cell, indexed [z+1][x+1]: everything any of
    // the four corners can touch. An unloaded cell reads as air.
    FluidCornerCell halo[ 3 ][ 3 ];
    for ( int dz = 0; dz < 3; dz++ ) {
        for ( int dx = 0; dx < 3; dx++ ) {
            const glm::ivec3 p = cell + glm::ivec3( dx - 1, 0, dz - 1 );
            const BlockState s = world.get_loaded_block( p );
            const bool same = fluid_in_cell( s ) == fluid;
            FluidCornerCell &c = halo[ dz ][ dx ];
            c.level = same ? fluid_level_height( fluid_level( s ), def->flow_range ) : -1;
            c.fluid_above = fluid_in_cell( world.get_loaded_block( p + glm::ivec3( 0, 1, 0 ) ) ) == fluid;
            c.solid = !same && s.id != LAST_BLOCK_ID && block_definition_get_definition( s.id )->collides_with_player;
        }
    }
    // Corner (sx, sz) at offset (sx, sz) in the cell averages self + the
    // three neighbors toward it — the mesher's exact contributor set.
    double h[ 2 ][ 2 ];
    for ( int sz = 0; sz < 2; sz++ ) {
        for ( int sx = 0; sx < 2; sx++ ) {
            const FluidCornerCell cc[ 4 ] = {
                halo[ 1 ][ 1 ], halo[ 1 ][ sx * 2 ], halo[ sz * 2 ][ 1 ], halo[ sz * 2 ][ sx * 2 ],
            };
            h[ sz ][ sx ] = fluid_corner_height( own_height, cc );
        }
    }
    flow->x = -( ( h[ 0 ][ 1 ] - h[ 0 ][ 0 ] ) * ( 1.0 - fz ) + ( h[ 1 ][ 1 ] - h[ 1 ][ 0 ] ) * fz );
    flow->y = -( ( h[ 1 ][ 0 ] - h[ 0 ][ 0 ] ) * ( 1.0 - fx ) + ( h[ 1 ][ 1 ] - h[ 0 ][ 1 ] ) * fx );
    *flow /= static_cast<double>( FLUID_HEIGHT_UNITS );
    const double surf = ( h[ 0 ][ 0 ] * ( 1.0 - fx ) + h[ 0 ][ 1 ] * fx ) * ( 1.0 - fz ) +
                        ( h[ 1 ][ 0 ] * ( 1.0 - fx ) + h[ 1 ][ 1 ] * fx ) * fz;
    return cell.y + surf / static_cast<double>( FLUID_HEIGHT_UNITS );
}

void ItemEntities::tick( RepGameState &state ) {
    PROFILE_SCOPE( "items_tick" );
    World &world = state.world;
    this->now_tick = state.tick_number;
    const bool freeze = RepGame::capture_mode( );
    // Bind the sync hub while multiplayer is on; entities with net_id 0
    // (spawned before WELCOME) behave exactly like single player.
    this->net = this->mp_mode ? &state.multiplayer.entities : nullptr;

    // Player feet AABB (camera pos is the eye position).
    const double feet_y = state.camera.pos.y - state.camera.eye_height;
    const double half_w = PLAYER_WIDTH * 0.5;
    const glm::dvec3 chest = state.camera.pos - glm::dvec3( 0.0, state.camera.eye_height * 0.5, 0.0 );

    const bool do_merge = state.tick_number % ITEM_MERGE_INTERVAL == 0;
    std::unordered_map<int64_t, std::vector<int>> hash;
    if ( do_merge ) {
        hash.reserve( this->items.size( ) );
        for ( size_t i = 0; i < this->items.size( ); i++ ) {
            hash[ item_cell_key( glm::ivec3( glm::floor( item_center( this->items[ i ] ) ) ) ) ].push_back( static_cast<int>( i ) );
        }
    }

    std::vector<size_t> dead;
    for ( size_t i = 0; i < this->items.size( ); i++ ) {
        ItemEntity &it = this->items[ i ];
        it.prev_pos = it.pos;
        if ( freeze || !item_chunk_live( world, it ) ) {
            continue;
        }

        if ( it.net.mirror ) {
            // Mirror of a remote-owned entity: no physics or merging —
            // ease toward the last streamed target. age_ticks still ticks:
            // it's the spin/bob render clock (despawn below is owner-only).
            it.age_ticks++;
            if ( it.pickup_delay > 0 ) {
                it.pickup_delay--;
            }
            // Dead-reckon the streamed target forward between ENTITY_STATEs.
            it.net.pos += it.net.vel;
            const glm::dvec3 delta = it.net.pos - it.pos;
            if ( glm::length( delta ) > 4.0 ) {
                it.pos = it.net.pos;
            } else {
                it.pos += delta * 0.35;
            }
            it.vel = it.net.vel;
            // Magnet is visual only for mirrors: drift toward the chest.
            const glm::dvec3 to_chest = chest - item_center( it );
            const double cd = glm::length( to_chest );
            if ( it.pickup_delay == 0 && cd < ITEM_MAGNET_RADIUS && cd > 1e-6 ) {
                it.pos += to_chest / cd * ITEM_MAGNET_PULL * 0.02;
            }
            // Same in-water signal as the owner (the render bob reads it):
            // the cell at the item center holds a fluid.
            const BlockState medium = world.get_loaded_block( glm::ivec3( glm::floor( item_center( it ) ) ) );
            it.in_water = fluid_in_cell( medium ) != LAST_BLOCK_ID ? 1 : 0;
            const BlockState under = world.get_loaded_block(
                glm::ivec3( glm::floor( item_center( it ) - glm::dvec3( 0.0, ITEM_SIZE * 0.5 + 1e-3, 0.0 ) ) ) );
            it.grounded = std::fabs( it.net.vel.y ) < 1e-3 &&
                          ( under.id == LAST_BLOCK_ID || block_definition_get_definition( under.id )->collides_with_player )
                              ? 1
                              : 0;
        } else {
        it.age_ticks++;
        if ( it.pickup_delay > 0 ) {
            it.pickup_delay--;
        }

        // Medium: the cell holding the item's bottom face (pos is
        // bottom-center). depth is how far that face sits under the
        // fluid's surface — measured against the bilinear corner-height
        // surface the renderer draws, so the target is continuous as the
        // item drifts across cell boundaries instead of stepping a level
        // at a time. Negative depth = bottom above the surface.
        const glm::ivec3 medium_cell( glm::floor( it.pos ) );
        const BlockState medium = world.get_loaded_block( medium_cell );
        const BlockID medium_fluid = fluid_in_cell( medium );
        double depth = -1.0;
        glm::dvec2 flow( 0.0 );
        // Depth of the bottom face under one fluid column's surface. A
        // covered cell's surface sits at its top — the real surface can be
        // cells higher. Only depth up to ITEM_SIZE feeds the spring, so
        // climb same-fluid cells just until the cell's top clears the
        // item's top face.
        const auto column_depth = [ & ]( const glm::ivec3 &cell, const BlockID fluid, const double fx, const double fz, glm::dvec2 *out_flow ) {
            glm::ivec3 scell = cell;
            while ( scell.y + 1.0 < it.pos.y + ITEM_SIZE &&
                    fluid_in_cell( world.get_loaded_block( scell + glm::ivec3( 0, 1, 0 ) ) ) == fluid ) {
                scell.y += 1;
            }
            if ( fluid_in_cell( world.get_loaded_block( scell + glm::ivec3( 0, 1, 0 ) ) ) == fluid ) {
                // Still covered: fully under — subm clamps to 1 below.
                return ITEM_SIZE;
            }
            return item_surface_at( world, scell, fluid, fx, fz, out_flow ) - it.pos.y;
        };
        // The fluid the box floats on. Normally the medium cell's, but the
        // box also feels a fluid its footprint still overlaps when the
        // center has already moved on — at a stream's lip the center
        // crosses onto the air over the drop while the back of the box is
        // still over the last water cell. Center-only sampling cuts the
        // current exactly there: the item grounds on the lip and wedges
        // instead of sliding over the edge.
        BlockID float_fluid = medium_fluid;
        if ( medium_fluid != LAST_BLOCK_ID ) {
            depth = column_depth( medium_cell, medium_fluid,
                                  it.pos.x - medium_cell.x, it.pos.z - medium_cell.z, &flow );
        } else {
            const glm::dvec3 bmin = item_min( it );
            const glm::dvec3 bmax = bmin + glm::dvec3( ITEM_SIZE );
            const int x0 = static_cast<int>( floor( bmin.x ) );
            const int x1 = static_cast<int>( floor( bmax.x - 1e-4 ) );
            const int z0 = static_cast<int>( floor( bmin.z ) );
            const int z1 = static_cast<int>( floor( bmax.z - 1e-4 ) );
            for ( int cx = x0; cx <= x1; cx++ ) {
                for ( int cz = z0; cz <= z1; cz++ ) {
                    if ( cx == medium_cell.x && cz == medium_cell.z ) {
                        continue;
                    }
                    const glm::ivec3 cell( cx, medium_cell.y, cz );
                    const BlockID f = fluid_in_cell( world.get_loaded_block( cell ) );
                    if ( f == LAST_BLOCK_ID ) {
                        continue;
                    }
                    glm::dvec2 fflow( 0.0 );
                    const double d = column_depth( cell, f,
                                                   glm::clamp( it.pos.x - static_cast<double>( cx ), 0.0, 1.0 ),
                                                   glm::clamp( it.pos.z - static_cast<double>( cz ), 0.0, 1.0 ),
                                                   &fflow );
                    if ( d > depth ) {
                        depth = d;
                        flow = fflow;
                        float_fluid = f;
                    }
                }
            }
        }
        // A little hysteresis keeps the flag (and the render bob that reads
        // it) from chattering as the item crests the surface.
        it.in_water = float_fluid != LAST_BLOCK_ID && ( depth > 0.0 || ( it.in_water && depth > -0.03 ) ) ? 1 : 0;

        // Lava and open flame destroy the item on contact — a small burst
        // of the item's own texels (fire for pure items) stands in for the
        // burn. pickup_pending hides the entity and keeps it out of the
        // merge pass until the dead sweep removes it.
        if ( ( float_fluid == LAVA && depth > -0.05 ) || medium.id == FIRE || medium.id == SOUL_FIRE ) {
            const BlockID burn = item_is_block( it.item ) ? static_cast<BlockID>( it.item ) : FIRE;
            world.spawn_block_debris( medium_cell, { burn, BLOCK_ROTATE_0, 0, burn, 0 }, AIR, 8 );
            // Shared listener-distance falloff (audio_distance_gain).
            audio_play_sfx_gain( "fizz", audio_distance_gain( glm::length( item_center( it ) - state.camera.pos ) ) );
            it.pickup_pending = true;
            this->send_net_remove( it, NET_REMOVE_DIED );
            dead.push_back( i );
            continue;
        }

        // Submerged fraction of the item's height: the spring's scale and
        // the air->water drag lerp both key off it, so entering, cresting
        // and leaving the surface change the forces continuously — the old
        // binary in_water switch was the fast-bob driver's leftover kick.
        const double subm = glm::clamp( depth / ITEM_SIZE, 0.0, 1.0 );
        if ( subm > 0.0 ) {
            // The fluid is falling when this cell is inside a column
            // (flowing level with the same fluid above) or sits directly
            // over one — a stream cell feeding a fall drags whatever
            // floats on it down with it. Still water (sources) never
            // falls, so deep pools keep floating items up.
            const BlockState below = world.get_loaded_block( medium_cell + glm::ivec3( 0, -1, 0 ) );
            const BlockState above = world.get_loaded_block( medium_cell + glm::ivec3( 0, 1, 0 ) );
            const bool falling = ( fluid_in_cell( below ) == medium_fluid && fluid_level( below ) > 0 ) ||
                                 ( fluid_level( medium ) > 0 && fluid_in_cell( above ) == medium_fluid );
            if ( falling ) {
                it.vel.y -= ITEM_FALL_PULL;
                if ( it.vel.y < -ITEM_FALL_SPEED ) {
                    it.vel.y = -ITEM_FALL_SPEED;
                }
            } else {
                it.vel.y += ITEM_WATER_BUOYANCY * subm - ITEM_GRAVITY;
            }
            // Water contact scales the current push and lerps the drag
            // air->water — full strength once ~1/4 under (the float rest
            // depth), still continuous through the surface on entry.
            const double contact = std::min( subm * 4.0, 1.0 );
            it.vel.x += flow.x * ITEM_FLOW_ACCEL * contact;
            it.vel.z += flow.y * ITEM_FLOW_ACCEL * contact;
            it.vel *= ITEM_AIR_DRAG + ( ITEM_WATER_DRAG - ITEM_AIR_DRAG ) * contact;
            if ( it.vel.y > ITEM_WATER_RISE_CAP ) {
                it.vel.y = ITEM_WATER_RISE_CAP;
            }
        } else {
            it.vel.y -= ITEM_GRAVITY;
            it.vel *= ITEM_AIR_DRAG;
            if ( it.vel.y > TERMINAL_VELOCITY ) {
                it.vel.y = TERMINAL_VELOCITY;
            } else if ( it.vel.y < -TERMINAL_VELOCITY ) {
                it.vel.y = -TERMINAL_VELOCITY;
            }
        }

        // Magnet: a collectable item near the player drifts toward the chest.
        const glm::dvec3 to_chest = chest - item_center( it );
        const double chest_dist = glm::length( to_chest );
        if ( it.pickup_delay == 0 && chest_dist < ITEM_MAGNET_RADIUS && chest_dist > 1e-6 ) {
            it.vel += to_chest / chest_dist * ITEM_MAGNET_PULL * 0.02;
        }

        glm::dvec3 min = item_min( it );
        glm::dvec3 max = min + glm::dvec3( ITEM_SIZE );
        bool hit_axis[ 3 ];
        int hit_extra_axis[ 3 ];
        bool standing = false;
        Collision::move_box( world, min, max, it.vel, world.bodies.piston_collision_boxes( ), hit_axis, hit_extra_axis, &standing );
        // A block placed (or piston-pushed, or dropped) into the item's cell
        // leaves the box embedded in solid terrain — move_box's clamps only
        // stop face crossings, so the item would sit underground forever.
        // Slip out the cheapest open side; when every side is walled, float
        // up onto the covering block (a block per tick under a column).
        Collision::unstick_box( world, min, max );
        it.pos = min + glm::dvec3( ITEM_SIZE * 0.5, 0.0, ITEM_SIZE * 0.5 );
        for ( int axis = 0; axis < 3; axis++ ) {
            if ( !hit_axis[ axis ] ) {
                continue;
            }
            if ( axis == 1 && it.vel.y < 0.0 ) {
                // Bouncy blocks (slime): reflect the impact speed instead of
                // stopping. it.vel is move_box's const input — still the
                // pre-collision velocity — and it.pos was just rewritten to
                // the resolved bottom-center.
                it.vel.y = Collision::bounce_speed( it.vel.y, Collision::landing_bounciness( world, it.pos, ItemEntities::ITEM_SIZE * 0.5 ) );
            } else {
                it.vel[ axis ] = 0.0;
            }
        }
        it.grounded = standing ? 1 : 0;
        // Friction only out of the water — submerged, water drag governs;
        // a grounded-in-puddle flicker would just kick the xz velocity.
        if ( it.grounded && subm <= 0.0 ) {
            it.vel.x *= ITEM_GROUND_FRICTION;
            it.vel.z *= ITEM_GROUND_FRICTION;
        }
        } // end remote/owned branch

        // Pickup: the item box overlaps the feet AABB expanded a little.
        {
        glm::dvec3 min = item_min( it );
        glm::dvec3 max = min + glm::dvec3( ITEM_SIZE );
        if ( it.pickup_delay == 0 && //
             max.x > state.camera.pos.x - half_w - ITEM_PICKUP_EXPAND_XZ && min.x < state.camera.pos.x + half_w + ITEM_PICKUP_EXPAND_XZ && //
             max.z > state.camera.pos.z - half_w - ITEM_PICKUP_EXPAND_XZ && min.z < state.camera.pos.z + half_w + ITEM_PICKUP_EXPAND_XZ && //
             max.y > feet_y - ITEM_PICKUP_EXPAND_Y && min.y < feet_y + state.camera.player_height + ITEM_PICKUP_EXPAND_Y ) {
            if ( this->mp_mode && it.net.id != 0 ) {
                // Synced entity (owned or mirror): the server arbitrates the
                // pickup. One request per overlap; hidden while it flies.
                if ( !it.pickup_pending && this->net != nullptr && this->net->connected( ) ) {
                    const int room = RepGame::inventory_space_for_item( state, it.item );
                    this->net->send_pickup_request( it.net.id, room );
                    it.pickup_pending = true;
                }
                continue;
            }
            const int leftover = RepGame::give_item_to_player( state, it.item, it.count );
            if ( leftover < it.count ) {
                audio_play_sfx_gain( "pop", 0.5f );
                // The pickup may have filled the selected hotbar slot —
                // refresh the held-item overlay.
                state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
            }
            it.count = leftover;
            if ( it.count <= 0 ) {
                dead.push_back( i );
                continue;
            }
        }

        if ( !it.net.mirror && it.age_ticks >= ITEM_DESPAWN_TICKS ) {
            this->send_net_remove( it, NET_REMOVE_DESPAWN );
            dead.push_back( i );
        }
        }
    }

    // Merge pass: same item, close together, into the older entity. Runs
    // before removals so indices stay valid. Mirrors and hidden
    // pickup-pending items don't take part.
    if ( do_merge ) {
        for ( size_t i = 0; i < this->items.size( ); i++ ) {
            ItemEntity &a = this->items[ i ];
            if ( a.count >= item_max_stack( a.item ) || a.net.mirror || a.pickup_pending ) {
                continue;
            }
            const glm::ivec3 cc( glm::floor( item_center( a ) ) );
            for ( int dx = -1; dx <= 1; dx++ ) {
                for ( int dy = -1; dy <= 1; dy++ ) {
                    for ( int dz = -1; dz <= 1; dz++ ) {
                        const auto found = hash.find( item_cell_key( cc + glm::ivec3( dx, dy, dz ) ) );
                        if ( found == hash.end( ) ) {
                            continue;
                        }
                        for ( const int j : found->second ) {
                            if ( static_cast<size_t>( j ) <= i ) {
                                continue;
                            }
                            ItemEntity &b = this->items[ j ];
                            if ( b.item != a.item || a.count >= item_max_stack( a.item ) || b.net.mirror || b.pickup_pending ) {
                                continue;
                            }
                            if ( glm::length( item_center( a ) - item_center( b ) ) >= ITEM_MERGE_RADIUS ) {
                                continue;
                            }
                            const int space = item_max_stack( a.item ) - a.count;
                            const int move = b.count < space ? b.count : space;
                            a.count += move;
                            b.count -= move;
                        }
                    }
                }
            }
        }
        // Zero-count merged-away entities die with the rest.
        for ( size_t i = 0; i < this->items.size( ); i++ ) {
            if ( this->items[ i ].count <= 0 ) {
                this->send_net_remove( this->items[ i ], NET_REMOVE_MERGED );
                dead.push_back( i );
            }
        }
    }

    std::sort( dead.rbegin( ), dead.rend( ) );
    dead.erase( std::unique( dead.begin( ), dead.end( ) ), dead.end( ) );
    for ( const size_t i : dead ) {
        remove_item( i );
    }

    // Owned-chunk leave-poll (~every 16 ticks), same cadence as mobs.
    if ( ++this->poll_count >= 16 ) {
        this->poll_count = 0;
        this->poll_owned( world );
    }
}

// Called from World::render for every chunk that finished load+finalize this
// frame. Claims ownership (so the leave path knows whether to persist) and
// spawns the worker-side pending_items as live item entities.
// Same test-mode gate as the chunk's mobs load: no item file reads or
// writes under REPGAME_MOBS=0 / REPGAME_MOB_TEST.
static bool item_persistence_enabled( ) {
    static const bool enabled = env_bool( "REPGAME_MOBS", true ) && !env_is_set( "REPGAME_MOB_TEST" );
    return enabled;
}

void ItemEntities::adopt_chunk( Chunk &chunk ) {
    // Multiplayer mode: entity files live server-side; nothing local to load.
    if ( this->storage == nullptr || !item_persistence_enabled( ) || this->mp_mode ) {
        chunk.sidecars.items.clear( );
        return;
    }
    for ( const OwnedItemChunk &owned : this->owned_chunks ) {
        if ( owned.pos == chunk.chunk_pos ) {
            chunk.sidecars.items.clear( );
            return;
        }
    }
    for ( const ItemFileRecord &record : chunk.sidecars.items ) {
        const uint32_t id = this->spawn( record.item, record.count, glm::dvec3( record.x, record.y, record.z ),
                                         glm::dvec3( record.vx, record.vy, record.vz ), 0 );
        (void)id;
        this->items.back( ).age_ticks = record.age_ticks;
    }
    this->owned_chunks.push_back( { chunk.chunk_pos, chunk.sidecars.items_file_present } );
    chunk.sidecars.items.clear( );
}

// Roughly every 16 ticks: persist+remove items whose owning chunk left the
// active window (slot empty, different pos, or PARKED) — same rules as
// MobManager::poll_owned.
void ItemEntities::poll_owned( World &world ) {
    const glm::dvec3 csize( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
    for ( size_t i = 0; i < this->owned_chunks.size( ); ) {
        const OwnedItemChunk &owned = this->owned_chunks[ i ];
        const Chunk *chunk = world.get_loaded_chunk( owned.pos * glm::ivec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z ) );
        const bool left = chunk == nullptr || chunk->chunk_pos != owned.pos || chunk->load_state == CHUNK_PARKED;
        if ( !left ) {
            i++;
            continue;
        }
        std::vector<ItemFileRecord> records;
        for ( size_t j = 0; j < this->items.size( ); ) {
            ItemEntity &it = this->items[ j ];
            const glm::ivec3 owner = glm::ivec3( glm::floor( it.pos / csize ) );
            if ( it.persistent && owner == owned.pos ) {
                ItemFileRecord record = { 0, 0, 0.0, 0.0, 0.0, 0.0f, 0.0f, 0.0f, 0 };
                record.item = it.item;
                record.count = it.count;
                record.x = it.pos.x;
                record.y = it.pos.y;
                record.z = it.pos.z;
                record.vx = static_cast<float>( it.vel.x );
                record.vy = static_cast<float>( it.vel.y );
                record.vz = static_cast<float>( it.vel.z );
                record.age_ticks = it.age_ticks;
                records.push_back( record );
                remove_item( j );
            } else {
                j++;
            }
        }
        // Persist when there was a file (an empty list unlinks it) so stale
        // records don't resurrect, or when there is something to record.
        if ( this->storage != nullptr && item_persistence_enabled( ) && !RepGame::capture_mode( ) && !RepGame::fly_mode( ) && ( !records.empty( ) || owned.file_present ) ) {
            this->storage->persist_items( owned.pos, records );
        }
        this->owned_chunks.erase( this->owned_chunks.begin( ) + static_cast<long>( i ) );
    }
}

void ItemEntities::persist_all( ) {
    if ( this->storage == nullptr || !item_persistence_enabled( ) || RepGame::capture_mode( ) || RepGame::fly_mode( ) || this->mp_mode ) {
        return;
    }
    const glm::dvec3 csize( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
    this->storage->batch_begin( ); // every owned chunk in one commit
    for ( const OwnedItemChunk &owned : this->owned_chunks ) {
        std::vector<ItemFileRecord> records;
        for ( const ItemEntity &it : this->items ) {
            if ( it.persistent && glm::ivec3( glm::floor( it.pos / csize ) ) == owned.pos ) {
                ItemFileRecord record = { 0, 0, 0.0, 0.0, 0.0, 0.0f, 0.0f, 0.0f, 0 };
                record.item = it.item;
                record.count = it.count;
                record.x = it.pos.x;
                record.y = it.pos.y;
                record.z = it.pos.z;
                record.vx = static_cast<float>( it.vel.x );
                record.vy = static_cast<float>( it.vel.y );
                record.vz = static_cast<float>( it.vel.z );
                record.age_ticks = it.age_ticks;
                records.push_back( record );
            }
        }
        if ( !records.empty( ) || owned.file_present ) {
            this->storage->persist_items( owned.pos, records );
        }
    }
    this->storage->batch_end( );
}

// ---------------------------------------------------------------------------
// Multiplayer sync (server arbitrates, owner client simulates). mp_mode is
// set from World::render once a hostname exists; while it's set, local
// items_* file reads/writes are off and every networked entity obeys the
// records streamed through NetEntities.
// ---------------------------------------------------------------------------

void ItemEntities::set_multiplayer_mode( const bool mp_mode, NetEntities *net ) {
    this->mp_mode = mp_mode;
    this->net = mp_mode ? net : nullptr;
}

void ItemEntities::send_net_remove( ItemEntity &it, const uint8_t reason ) {
    netsync_send_remove_owned( this->net, it.net, reason );
}

ItemEntities::ItemEntity *ItemEntities::find_by_net_id( const NetEntityId net_id ) {
    return netsync_find( this->items, net_id );
}

// Spawn one entity from a wire record (CHUNK_ROLE / ENTITY_SPAWN /
// ENTITY_TRANSFER). mirror=true means another client simulates it.
uint32_t ItemEntities::spawn_record( const NetEntityRecord &rec, const bool mirror ) {
    const uint32_t id = this->spawn( static_cast<ItemID>( rec.type ), rec.count,
                                     glm::dvec3( rec.x, rec.y, rec.z ), glm::dvec3( rec.vx, rec.vy, rec.vz ),
                                     rec.pickup_delay, 1, true );
    ItemEntity &it = this->items.back( );
    netsync_apply_record( it.net, rec, mirror );
    it.spin_seed = item_spin_seed( rec.id );
    it.age_ticks = rec.age_ticks;
    return id;
}

void ItemEntities::net_apply_spawn( const NetEntityRecord &rec, const bool mirror ) {
    ItemEntity *existing = this->find_by_net_id( rec.id );
    if ( existing != nullptr ) {
        // Already local (e.g. our own predicted spawn): just set ownership.
        existing->net.mirror = mirror;
        existing->net.pos = glm::dvec3( rec.x, rec.y, rec.z );
        existing->net.recv_pos = existing->net.pos;
        existing->net.vel = glm::dvec3( rec.vx, rec.vy, rec.vz );
        existing->net.chunk = net_entity_chunk_of( existing->net.pos );
        return;
    }
    this->spawn_record( rec, mirror );
}

void ItemEntities::net_apply_state( const NetEntityStateEntry &e ) {
    ItemEntity *it = this->find_by_net_id( e.id );
    if ( it == nullptr ) {
        return;
    }
    // The incoming state reflects the server's belief: track the chunk it
    // places the entity in (same boundary hysteresis the server applies),
    // and only treat it as ours when we own that chunk.
    const bool has_pos = ( e.present & ( NET_SE_POS_ABS | NET_SE_POS_DELTA ) ) != 0;
    if ( has_pos ) {
        it->net.recv_pos = glm::dvec3( e.x, e.y, e.z );
        netsync_track_chunk( it->net, it->net.recv_pos );
    }
    const bool owned_here = this->net != nullptr && this->net->owns_chunk( it->net.chunk );
    if ( it->net.mirror || !owned_here ) {
        // Mirror (or a predicted spawn we don't own): the streamed state is
        // authoritative — ease toward it.
        it->net.mirror = true;
        if ( has_pos ) {
            it->net.pos = it->net.recv_pos;
        }
        if ( e.present & NET_SE_VEL ) {
            it->net.vel = glm::dvec3( e.vx, e.vy, e.vz );
        }
        if ( e.present & NET_SE_COUNT ) {
            it->count = e.count;
        }
    } else if ( e.present & NET_SE_COUNT ) {
        // Owned: only the count is server-driven (partial pickups).
        it->count = e.count;
    }
    // pickup_pending is deliberately NOT cleared here — a routine state must
    // not unhide an item whose PICKUP_RESULT hasn't landed (re-requests).
}

void ItemEntities::net_apply_remove( const NetEntityId net_id ) {
    for ( size_t i = 0; i < this->items.size( ); i++ ) {
        if ( this->items[ i ].net.id == net_id && net_id != 0 ) {
            remove_item( i );
            return;
        }
    }
}

void ItemEntities::net_release_entity( const NetEntityRecord &rec, const bool still_viewed ) {
    ItemEntity *it = this->find_by_net_id( rec.id );
    if ( it == nullptr ) {
        return;
    }
    if ( still_viewed ) {
        it->net.mirror = true;
        it->net.pos = glm::dvec3( rec.x, rec.y, rec.z );
        it->net.recv_pos = it->net.pos;
        it->net.vel = glm::dvec3( rec.vx, rec.vy, rec.vz );
        it->net.chunk = net_entity_chunk_of( it->net.pos );
    } else {
        for ( size_t i = 0; i < this->items.size( ); i++ ) {
            if ( &this->items[ i ] == it ) {
                remove_item( i );
                return;
            }
        }
    }
}

void ItemEntities::net_apply_chunk_role( const glm::ivec3 &chunk, const uint8_t role, const std::vector<NetEntityRecord> &records, const std::set<NetEntityId> &keep_ids ) {
    if ( role == NET_ROLE_NONE ) {
        // Chunk left our view entirely: drop its synced entities.
        for ( size_t i = 0; i < this->items.size( ); ) {
            const ItemEntity &it = this->items[ i ];
            if ( it.net.id != 0 && it.net.chunk == chunk ) {
                remove_item( i );
            } else {
                i++;
            }
        }
        return;
    }
    const bool owned = role == NET_ROLE_OWNER;
    // The record list is authoritative: synced items in this chunk that the
    // server doesn't know about are dropped.
    std::unordered_map<NetEntityId, const NetEntityRecord *> by_id;
    for ( const NetEntityRecord &rec : records ) {
        if ( rec.kind == NetEntityKind::ITEM ) {
            by_id[ rec.id ] = &rec;
        }
    }
    const uint32_t session = this->net != nullptr ? this->net->session( ) : 0;
    for ( size_t i = 0; i < this->items.size( ); ) {
        ItemEntity &it = this->items[ i ];
        if ( it.net.id != 0 && it.net.chunk == chunk && by_id.find( it.net.id ) == by_id.end( ) ) {
            // Our in-view spawns are always live server-side: absence from
            // the snapshot only means it predates the spawn, so keep them.
            // Stray spawns carry no id server-side — the wipe still applies
            // (a remapped record respawns in the same grant).
            const bool ours = session != 0 && ( it.net.id >> 32 ) == session && !this->net->stray_spawn( it.net.id );
            if ( !keep_ids.count( it.net.id ) && !ours ) {
                remove_item( i );
                continue;
            }
            // Kept past a stale snapshot: settle sim ownership on the role
            // (its mirror flag was guessed before the role was known).
            it.net.mirror = !owned;
        }
        i++;
    }
    for ( const NetEntityRecord &rec : records ) {
        if ( rec.kind != NetEntityKind::ITEM ) {
            continue;
        }
        ItemEntity *existing = this->find_by_net_id( rec.id );
        if ( existing != nullptr ) {
            existing->net.mirror = !owned;
            existing->net.pos = glm::dvec3( rec.x, rec.y, rec.z );
            existing->net.recv_pos = existing->net.pos;
            existing->net.vel = glm::dvec3( rec.vx, rec.vy, rec.vz );
            // The grant's chunk is authoritative — a record resting in the
            // boundary margin has floor(pos) != the server's chunk.
            existing->net.chunk = chunk;
        } else {
            this->spawn_record( rec, !owned );
            ItemEntity *sp = this->find_by_net_id( rec.id );
            if ( sp != nullptr ) {
                sp->net.chunk = chunk;
            }
        }
    }
}

void ItemEntities::collect_net_state( NetEntities &net, std::vector<NetEntityStateEntry> &out, const long tick_number ) {
    for ( ItemEntity &it : this->items ) {
        if ( it.net.id == 0 || it.net.mirror || it.pickup_pending ) {
            continue;
        }
        // Ownership keys off the chunk the server believes the entity is in:
        // when it crosses into a foreign chunk we keep streaming so the
        // server sees the crossing and issues ENTITY_TRANSFER.
        if ( !net.owns_chunk( it.net.chunk ) ) {
            continue;
        }
        const bool keyframe = !it.net.sent || netsync_keyframe_due( it.net, it.pos, tick_number );
        const bool crossing = it.net.sent && netsync_chunk_changed( it.net, it.pos );
        const bool count_changed = it.count != it.net_sent_count;
        // Dead reckoning: emit only when the sim diverges from what the
        // receiver predicts (or the count changed, a chunk boundary was
        // crossed, or the move-gated keyframe backstop is due).
        if ( !keyframe && !crossing && !netsync_drifted( it.net, it.pos, it.vel, tick_number ) &&
             !netsync_stale( it.net, it.pos ) && !count_changed ) {
            continue;
        }
        NetEntityStateEntry e;
        e.id = it.net.id;
        e.kind = static_cast<uint8_t>( NetEntityKind::ITEM );
        e.baseline = it.net.sent_pos;
        e.present = static_cast<uint8_t>( ( keyframe ? NET_SE_POS_ABS : NET_SE_POS_DELTA ) | NET_SE_VEL );
        const glm::dvec3 wire_pos = netsync_decoded_pos( it.net, it.pos, keyframe );
        e.x = wire_pos.x;
        e.y = wire_pos.y;
        e.z = wire_pos.z;
        const glm::dvec3 wire_vel = netsync_wire_vel( it.vel );
        e.vx = static_cast<float>( wire_vel.x );
        e.vy = static_cast<float>( wire_vel.y );
        e.vz = static_cast<float>( wire_vel.z );
        if ( keyframe || count_changed ) {
            e.present |= NET_SE_COUNT;
            e.count = it.count;
        }
        out.push_back( e );
        if ( e.present & NET_SE_COUNT ) {
            it.net_sent_count = it.count;
        }
        // The server now applies its boundary hysteresis to this pos.
        netsync_mark_sent( it.net, wire_pos, wire_vel, tick_number, keyframe );
    }
}

// Per-box BlockObjectInstance shape for a dropped/held block item: multi-box
// icons (stairs, fences, gates) draw their icon boxes; other blocks draw one
// def-space box. item_centered recentres single-box shapes on the spin axis
// (slab rests on the ground); icon boxes already span the full footprint at
// y=0.
void block_item_shape( const Block *block, bool item_centered, int box, BlockObjectInstance &inst ) {
    BlockBox boxes[ ICON_MAX_BOXES ];
    if ( block_icon_boxes( block, boxes ) > 0 ) {
        const BlockBox &b = boxes[ box ];
        inst.shape_scale = glm::vec3( b.scale[ 0 ], b.scale[ 1 ], b.scale[ 2 ] );
        inst.shape_offset = glm::vec3( b.offset[ 0 ], b.offset[ 1 ], b.offset[ 2 ] );
        // The chunk multi-box convention: texture position follows the box
        // (-offset); yawed icons rotate the def's tex_offset instead.
        inst.shape_tex_offset = block_icon_tex_offset( block, b, box );
        return;
    }
    block_object_shape( block, item_centered, inst.shape_scale, inst.shape_offset, inst.shape_tex_offset );
}

void ItemEntities::update_render( const float alpha, const ChunkLoader &chunk_loader ) {
    if ( !this->render_inited ) {
        return;
    }
    for ( ItemEntity &it : this->items ) {
        if ( it.pickup_pending ) {
            // PICKUP_REQUEST in flight: hidden until the server rules.
            drop_render_instance( it );
            continue;
        }
        const bool cube = item_is_block( it.item ) && item_icon_is_isometric( it.item );
        // 2009scape-scale external mirrors represent objects from a world
        // where one tile spans two RepGame blocks; enlarge only those
        // non-network mirrors, not normal multiplayer item entities.
        const float visual_scale = it.net.mirror && it.net.id == 0 ? 2.0f : 1.0f;
        const glm::dvec3 rpos = glm::mix( it.prev_pos, it.pos, static_cast<double>( alpha ) );
        const glm::vec2 light = chunk_loader.light_sample( glm::vec3( item_center( it ) ) );
        // Spin about the vertical axis; lift bobs in [0, 0.1] (never below
        // the rest position) while the item rests on the ground or floats.
        float yaw, bob;
        render_pose( it, alpha, &yaw, &bob );
        if ( cube ) {
            const Block *block = block_definition_get_definition( static_cast<BlockID>( it.item ) );
            const int nboxes = block_icon_box_count( block );
            const float s = static_cast<float>( ITEM_SIZE ) * visual_scale;
            glm::mat4 m = glm::translate( glm::mat4( 1.0f ), glm::vec3( rpos ) + glm::vec3( 0.0f, bob + s * 0.5f, 0.0f ) );
            m = glm::rotate( m, yaw, glm::vec3( 0.0f, 1.0f, 0.0f ) );
            m = glm::scale( m, glm::vec3( s ) );
            m = glm::translate( m, glm::vec3( -0.5f ) );
            for ( int i = 0; i < nboxes; i++ ) {
                if ( it.entities[ i ] == entt::null ) {
                    const std::pair<entt::entity, BlockObjectInstance &> data = this->render_cube.create_instance( );
                    it.entities[ i ] = data.first;
                    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
                        data.second.face[ f ] = it.face[ f ];
                    }
                    // Scaffolding's platform underside samples the woven top
                    // tile, like the placed block (block_mesh_emit.cpp). The
                    // icon orders the plate last so it draws over the legs.
                    if ( block->is_scaffolding && i == nboxes - 1 ) {
                        data.second.face[ FACE_BOTTOM ] = data.second.face[ FACE_TOP ];
                    }
                    block_icon_box_faces( block, i, data.second.face );
                    // The block's shape recentred on the spin axis: a slab rests
                    // on the ground, a chest keeps its proportions centered.
                    block_item_shape( block, true, i, data.second );
                }
                BlockObjectInstance &inst = this->render_cube.get_instance( it.entities[ i ] );
                inst.transform = m;
                inst.light = light;
            }
        } else {
            if ( it.entities[ 0 ] == entt::null ) {
                const std::pair<entt::entity, ItemSpriteInstance &> data = this->render_sprite.create_instance( );
                it.entities[ 0 ] = data.first;
                data.second.tex_layer = item_icon_texture( it.item );
            }
            ItemSpriteInstance &inst = this->render_sprite.get_instance( it.entities[ 0 ] );
            // Upright sprite centered on the entity, spinning and bobbing
            // while it rests on the ground or floats.
            glm::mat4 m = glm::translate( glm::mat4( 1.0f ), glm::vec3( rpos ) + glm::vec3( 0.0f, bob, 0.0f ) );
            m = glm::rotate( m, yaw, glm::vec3( 0.0f, 1.0f, 0.0f ) );
            m = glm::scale( m, glm::vec3( 0.35f * visual_scale ) );
            m = glm::translate( m, glm::vec3( -0.5f, 0.0f, -0.5f * ( 1.0f / 16.0f ) ) );
            inst.transform = m;
            inst.light = light;
        }
    }
    this->render_cube.invalidate_all( );
    this->render_sprite.invalidate_all( );
}

void ItemEntities::draw( const Renderer &renderer, const Shader &block_object_shader, const Shader &item_sprite_shader ) {
    if ( !this->render_inited ) {
        return;
    }
    this->render_cube.draw( renderer, block_object_shader );
    this->render_sprite.draw( renderer, item_sprite_shader );
}

void ItemEntities::set_held_item( ItemID item ) {
    if ( !this->render_inited || item == this->held_item_id ) {
        return;
    }
    this->held_item_id = item;
    this->held_entity = entt::null;
    for ( int i = 0; i < ICON_MAX_BOXES; i++ ) {
        this->held_block_entities[ i ] = entt::null;
    }
    this->render_held.clear( );
    this->render_held_block.clear( );
    if ( !item_id_valid( item ) || item == LAST_BLOCK_ID ) {
        return;
    }
    if ( item_is_block( item ) && item_icon_is_isometric( item ) ) {
        // Isometric block icon: the same cube mesh dropped block items draw,
        // one instance per icon box (stairs/fences/gates draw their boxes).
        const Block *block = block_definition_get_definition( static_cast<BlockID>( item ) );
        const int nboxes = block_icon_box_count( block );
        for ( int i = 0; i < nboxes; i++ ) {
            const std::pair<entt::entity, BlockObjectInstance &> data = this->render_held_block.create_instance( );
            this->held_block_entities[ i ] = data.first;
            for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
                data.second.face[ f ] = block->textures[ block_icon_face( block, f ) ];
            }
            // Scaffolding's platform underside samples the woven top
            // tile, like the placed block (block_mesh_emit.cpp). The
            // icon orders the plate last so it draws over the legs.
            if ( block->is_scaffolding && i == nboxes - 1 ) {
                data.second.face[ FACE_BOTTOM ] = data.second.face[ FACE_TOP ];
            }
            block_icon_box_faces( block, i, data.second.face );
            block_item_shape( block, true, i, data.second );
            data.second.transform = glm::mat4( 0.0f ); // hidden until update_held
            data.second.light = glm::vec2( 1.0f );
        }
        return;
    }
    const std::pair<entt::entity, ItemSpriteInstance &> data = this->render_held.create_instance( );
    this->held_entity = data.first;
    data.second.tex_layer = item_icon_texture( item );
    data.second.transform = glm::mat4( 0.0f ); // hidden until update_held
    data.second.light = glm::vec2( 1.0f );
}

void ItemEntities::update_held( const glm::vec2 &light ) {
    if ( this->held_entity != entt::null ) {
        ItemSpriteInstance &inst = this->render_held.get_instance( this->held_entity );
        inst.transform = glm::mat4( 1.0f );
        inst.light = light;
        this->render_held.invalidate_all( );
    }
    for ( int i = 0; i < ICON_MAX_BOXES; i++ ) {
        if ( this->held_block_entities[ i ] == entt::null ) {
            continue;
        }
        BlockObjectInstance &inst = this->render_held_block.get_instance( this->held_block_entities[ i ] );
        inst.transform = glm::mat4( 1.0f );
        inst.light = light;
    }
    this->render_held_block.invalidate_all( );
}

void ItemEntities::draw_held( const Renderer &renderer, const Shader &item_sprite_shader, const Shader &block_object_shader ) {
    if ( !this->render_inited ) {
        return;
    }
    this->render_held.draw( renderer, item_sprite_shader );
    this->render_held_block.draw( renderer, block_object_shader );
}

void ItemEntities::cleanup( ) {
    this->render_cube.clear( );
    this->render_sprite.clear( );
    this->render_held.clear( );
    this->render_held_block.clear( );
    this->items.clear( );
}
