#include "common/utils/collision.hpp"
#include "common/RepGame.hpp"
#include "common/constants_physics.hpp"

#include <algorithm>
#include <cmath>

// The camera position is the eye; the body is centered on (pos.x, pos.z) with
// the feet eye_height below the eye and the head (player_height - eye_height)
// above it. half_width is the AABB's horizontal half-extent.
// Small skin kept between the player and block faces so floating-point error
// never causes a re-collision on the next substep.
static const double SKIN = 1e-4;
// Sentinel used when no clamping block has been found yet.
static const double NO_CLAMP_POS = 1e9;
static const double NO_CLAMP_NEG = -1e9;

// Build the player collision AABB from the eye position.
static void player_aabb( const glm::dvec3 &eye, double player_height, double eye_height, double half_width, glm::dvec3 &out_min, glm::dvec3 &out_max ) {
    out_min = glm::dvec3( eye.x - half_width, eye.y - eye_height, eye.z - half_width );
    out_max = glm::dvec3( eye.x + half_width, out_min.y + player_height, eye.z + half_width );
}

// True if two AABBs overlap (strict inequalities so flush contact does not
// count as a collision).
static bool aabb_overlap( const glm::dvec3 &min1, const glm::dvec3 &max1, const glm::dvec3 &min2, const glm::dvec3 &max2 ) {
    return min1.x < max2.x && max1.x > min2.x && //
           min1.y < max2.y && max1.y > min2.y && //
           min1.z < max2.z && max1.z > min2.z;
}

// Contact test for the movement scan in resolve_axis. Overlap is strict
// except on the perpendicular Y axis, which must overlap by more than SKIN:
// gravity noise can leave a resting actor a hair inside its support, and a
// horizontal scan must not read that floor contact as a wall (walking
// survives it only through step-up, while move_box bodies/pushes glue in
// place). Horizontal micro-overlaps stay strict — the step-up settle relies
// on landing on a surface the mover only just barely slid over.
static bool scan_overlap( const glm::dvec3 &min1, const glm::dvec3 &max1, const glm::dvec3 &min2, const glm::dvec3 &max2, int move_axis ) {
    bool ok = true;
    for ( int a = 0; a < 3; a++ ) {
        const double tol = a == 1 && move_axis != 1 ? SKIN : 0.0;
        if ( !( min1[ a ] < max2[ a ] - tol && max1[ a ] > min2[ a ] + tol ) ) {
            ok = false;
        }
    }
    return ok;
}

// Neighbor state used by shape derivation. Live terrain reads the world;
// moving bodies read the spawn-time 3x3x3 snapshot so their shape stays
// stable for the duration of the slide.
static BlockState collision_neighbor_state( World *world, const glm::ivec3 &cell, const BlockEmitNeighbors *neighbors, int dx, int dy, int dz ) {
    if ( neighbors != nullptr ) {
        return neighbors->at( dx, dy, dz );
    }
    return world->get_loaded_block( cell + glm::ivec3( dx, dy, dz ) );
}

// Computes the collision AABBs a block with `blockState` has at `origin` —
// also used for a not-yet-placed block, where the live neighbors are exactly
// what its connection arms will reach. Returns the box count (0 = no
// collision). Unloaded blocks are treated as solid full blocks so the player
// can't fall into the unloaded void (matches the previous
// collide_with_unloaded behavior). Fences emit the post plus full-height
// bars toward connected sides (fence_collision_boxes); stairs/pistons and
// walls/bars can emit multiple boxes; every other type emits exactly one.
static int collision_boxes_for_state_impl( World *world, const glm::dvec3 &origin, const glm::ivec3 &cell, const BlockState &blockState,
                                           const BlockEmitNeighbors *neighbors, glm::dvec3 mins[ CHORUS_MAX_BOXES ], glm::dvec3 maxs[ CHORUS_MAX_BOXES ],
                                           bool projectile = false ) {
    BlockID blockID = blockState.id;
    if ( blockID >= LAST_BLOCK_ID ) {
        mins[ 0 ] = origin;
        maxs[ 0 ] = origin + glm::dvec3( 1.0 );
        return 1;
    }
    Block *block = block_definition_get_definition( blockID );
    if ( !block->collides_with_player ) {
        return 0;
    }
    // Open fence gates don't collide — an open gate can be walked through.
    if ( block->is_fence_gate && ( blockState.rotation & BLOCK_ROTATE_GATE_OPEN ) != 0 ) {
        return 0;
    }
    if ( block->is_fence ) {
        // Build the connection mask from the 4 horizontal neighbours, the
        // same rules as the mesher in chunk_mesh.cpp phase 2; an unloaded cell
        // (LAST_BLOCK_ID) doesn't connect.
        unsigned connections = 0;
        static const int conn_dir[ 4 ][ 4 ] = { // dx, dz, connect bit, along_x
            { 1, 0, FENCE_CONNECT_POS_X, 1 },
            { -1, 0, FENCE_CONNECT_NEG_X, 1 },
            { 0, 1, FENCE_CONNECT_POS_Z, 0 },
            { 0, -1, FENCE_CONNECT_NEG_Z, 0 },
        };
        for ( int d = 0; d < 4; d++ ) {
            const BlockState neighbor = collision_neighbor_state( world, cell, neighbors, conn_dir[ d ][ 0 ], 0, conn_dir[ d ][ 1 ] );
            if ( neighbor.id != LAST_BLOCK_ID && fence_connects_to( block, neighbor.id, neighbor.rotation, conn_dir[ d ][ 3 ] ) ) {
                connections |= conn_dir[ d ][ 2 ];
            }
        }
        BlockBox boxes[ FENCE_MAX_BOXES ];
        const int num_boxes = fence_collision_boxes( connections, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
            if ( projectile ) {
                // Projectiles use the visual height: panels fill the cell, no 1.5 reach.
                mins[ i ].y = origin.y;
                maxs[ i ].y = origin.y + 1.0;
            }
        }
        return num_boxes;
    }
    if ( block->is_wall ) {
        // The same mask gather as the mesher (wall_connection_mask), then the
        // rendered boxes stretched to 1.5 blocks tall. Projectiles use the
        // rendered shape itself — walls don't reach into the cell above.
        const unsigned mask = wall_connection_mask( [ & ]( int dx, int dy, int dz ) {
            return collision_neighbor_state( world, cell, neighbors, dx, dy, dz );
        } );
        BlockBox boxes[ FENCE_MAX_BOXES ];
        const int num_boxes = projectile ? wall_boxes( mask, boxes ) : wall_collision_boxes( mask, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_bars ) {
        // Rendered shape = collision shape (the post plus a 2-thick plate
        // arm per connected side — MC's outline is the same), from the same
        // mask gather the mesher does.
        const unsigned mask = bars_connection_mask( [ & ]( int dx, int dy, int dz ) {
            return collision_neighbor_state( world, cell, neighbors, dx, dy, dz );
        } );
        BlockBox boxes[ FENCE_MAX_BOXES ];
        const int num_boxes = bars_boxes( mask, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_chorus_plant ) {
        // Rendered shape = collision shape (the core cube plus an arm per
        // connected side), from the same mask gather the mesher does.
        const unsigned mask = chorus_connection_mask( [ & ]( int dx, int dy, int dz ) {
            return collision_neighbor_state( world, cell, neighbors, dx, dy, dz );
        } );
        BlockBox boxes[ CHORUS_MAX_BOXES ];
        const int num_boxes = chorus_boxes( mask, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_stairs ) {
        // Neighbor stair rotations for the corner derive (stair_rots[d] =
        // rotation of the stair in world direction d, -1 = not a stair) —
        // the same gather the mesher does in chunk_mesh.cpp phase 2; an unloaded
        // cell doesn't merge.
        static const glm::ivec3 stair_dirs[ 4 ] = {
            glm::ivec3( 0, 0, -1 ), glm::ivec3( 1, 0, 0 ), glm::ivec3( 0, 0, 1 ), glm::ivec3( -1, 0, 0 ),
        };
        int stair_rots[ 4 ];
        for ( int d = 0; d < 4; d++ ) {
            const glm::ivec3 dir = stair_dirs[ d ];
            const BlockState neighbor = collision_neighbor_state( world, cell, neighbors, dir.x, dir.y, dir.z );
            stair_rots[ d ] = ( neighbor.id < LAST_BLOCK_ID && block_definition_get_definition( neighbor.id )->is_stairs ) ? neighbor.rotation : -1;
        }
        BlockBox boxes[ STAIRS_MAX_BOXES ];
        const int num_boxes = stairs_collision_boxes( blockState.rotation, stair_rots, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_scaffolding ) {
        // Only the platform lip at the cell top collides — the frame
        // interior is enterable (MC's model). The agent-aware scans skip
        // this box for a mover whose feet are below the lip top
        // (scaffold_box_active), so the lip can never seal a mover inside
        // the frame.
        mins[ 0 ] = origin + glm::dvec3( 0.0, PIXEL_TO_FLOAT( 14 ), 0.0 );
        maxs[ 0 ] = origin + glm::dvec3( 1.0, 1.0, 1.0 );
        return 1;
    }
    if ( block->is_end_portal_frame ) {
        // Base box plus the seated eye when display_id shows one — the
        // same boxes the mesher emits and the raycast picks.
        BlockBox boxes[ END_PORTAL_FRAME_MAX_BOXES ];
        const int num_boxes = end_portal_frame_boxes( blockState.display_id == END_PORTAL_FRAME_EYE, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_anvil ) {
        // Base/foot/waist/top — the same boxes the mesher emits, yawed to
        // world space like the stair/sign boxes.
        BlockBox boxes[ ANVIL_MAX_BOXES ];
        const int num_boxes = anvil_world_boxes( block_yaw( block, blockState.rotation ), boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_cauldron ) {
        // Floor plate + four walls; the fluid surface itself doesn't collide.
        BlockBox boxes[ CAULDRON_COLLISION_BOXES ];
        const int num_boxes = cauldron_collision_boxes( boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    if ( block->is_hopper ) {
        // All seven rendered boxes yawed to world space — items fall into
        // the bowl and rest on its floor.
        BlockBox boxes[ HOPPER_MAX_BOXES ];
        const int num_boxes = hopper_pick_boxes( blockState.rotation, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    const bool piston_extended = block->is_piston && blockState.piston_extended != 0;
    if ( block->is_piston_head || piston_extended ) {
        // Plate + arm shaft (head cell) or recessed body + throat stub
        // (extended base) — the same boxes the mesher emits, so the gap
        // around the arm can't be walked or clicked through.
        BlockBox boxes[ PISTON_MAX_BOXES ];
        const int num_boxes = block->is_piston_head ? piston_head_boxes( blockState.rotation, boxes ) //
                                                  : piston_base_boxes( blockState.rotation, boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            mins[ i ] = origin + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].offset[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].offset[ 2 ] ) );
            maxs[ i ] = mins[ i ] + glm::dvec3( PIXEL_TO_FLOAT( boxes[ i ].scale[ 0 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 1 ] ), PIXEL_TO_FLOAT( boxes[ i ].scale[ 2 ] ) );
        }
        return num_boxes;
    }
    glm::dvec3 &out_min = mins[ 0 ];
    glm::dvec3 &out_max = maxs[ 0 ];
    const unsigned char rot = block_yaw( block, blockState.rotation );
    if ( !block->non_full_size ) {
        out_min = origin;
        out_max = origin + glm::dvec3( 1.0 );
        return 1;
    }
    // Non-full-size block: apply the same horizontal rotation logic used by
    // ray_traversal's contains_pixel so partial blocks (slabs, fences, etc.)
    // collide with the correct footprint.
    short scale_x = block->scale.x;
    short scale_y = block->scale.y;
    short scale_z = block->scale.z;
    short offset_x = block->offset.x;
    short offset_y = block->offset.y;
    short offset_z = block->offset.z;
    if ( rot == BLOCK_ROTATE_90 ) {
        scale_x = block->scale.z;
        scale_z = block->scale.x;
        offset_x = 16 - block->scale.z - block->offset.z;
        offset_z = block->offset.x;
    } else if ( rot == BLOCK_ROTATE_180 ) {
        offset_x = 16 - block->scale.x - block->offset.x;
        offset_z = 16 - block->scale.z - block->offset.z;
    } else if ( rot == BLOCK_ROTATE_270 ) {
        scale_x = block->scale.z;
        scale_z = block->scale.x;
        offset_x = block->offset.z;
        offset_z = 16 - block->scale.x - block->offset.x;
    }
    if ( block->is_slab && ( blockState.rotation & BLOCK_ROTATE_SLAB_TOP ) != 0 ) {
        // Top-half slab: the box mirrors into the upper half of the cell.
        offset_y = 16 - scale_y - offset_y;
    }
    if ( block->is_cake ) {
        // Eaten cake: each bite in rotation removes 2px off the +x edge.
        scale_x = static_cast<short>( scale_x - 2 * blockState.rotation );
    }
    out_min.x = origin.x + PIXEL_TO_FLOAT( offset_x );
    out_max.x = out_min.x + PIXEL_TO_FLOAT( scale_x );
    out_min.z = origin.z + PIXEL_TO_FLOAT( offset_z );
    out_max.z = out_min.z + PIXEL_TO_FLOAT( scale_z );
    out_min.y = origin.y + PIXEL_TO_FLOAT( offset_y );
    out_max.y = out_min.y + PIXEL_TO_FLOAT( scale_y );
    if ( block->is_fence_gate && !projectile ) {
        // Closed gates collide like fences: 1.5 blocks tall from the cell
        // floor, so nothing hops them or crawls under the 5px bottom gap.
        out_min.y = origin.y;
        out_max.y = out_min.y + 1.5;
    }
    return 1;
}

// Live-world form of collision_boxes_for_state_impl. `cell` is both the box
// origin and the center cell for neighbor lookups.
static int block_collision_boxes_for_state( World &world, const glm::ivec3 &block_pos, const BlockState &blockState,
                                            glm::dvec3 mins[ CHORUS_MAX_BOXES ], glm::dvec3 maxs[ CHORUS_MAX_BOXES ], bool projectile = false ) {
    return collision_boxes_for_state_impl( &world, glm::dvec3( block_pos ), block_pos, blockState, nullptr, mins, maxs, projectile );
}

int Collision::shaped_boxes_for_state( const glm::dvec3 &origin, const glm::ivec3 &cell, const BlockState &blockState,
                                       const BlockEmitNeighbors &neighbors, glm::dvec3 *mins, glm::dvec3 *maxs ) {
    return collision_boxes_for_state_impl( nullptr, origin, cell, blockState, &neighbors, mins, maxs, false );
}

// The collision AABBs of whatever the cell currently holds. A MOVING_PISTON
// actively represented by a BODY_PISTON mover contributes no static full
// cube; orphaned cells keep the fallback collision below. The fetched state
// is returned through state_out so the scaffold check doesn't re-read it.
static int block_collision_boxes( World &world, const glm::ivec3 &block_pos, glm::dvec3 mins[ CHORUS_MAX_BOXES ], glm::dvec3 maxs[ CHORUS_MAX_BOXES ],
                                  bool projectile = false, BlockState *state_out = nullptr ) {
    const BlockState state = world.get_loaded_block( block_pos );
    if ( state_out != nullptr ) {
        *state_out = state;
    }
    if ( state.id == MOVING_PISTON && world.bodies.piston_move_pending( block_pos ) ) {
        return 0;
    }
    return block_collision_boxes_for_state( world, block_pos, state, mins, maxs, projectile );
}

// A scaffold cell's lip box is skipped for a mover whose feet are below the
// lip's top face — inside the frame it can't hold them, and a live box at
// that level would seal every cell above their feet. Sneaking never sinks a
// mover through the lip (docs/player.md). True for every other cell.
// feet_y is the mover's AABB min.y at the pre-move pose.
static bool scaffold_box_active( const BlockState &state, const glm::dvec3 &bmax, double feet_y ) {
    if ( state.id >= LAST_BLOCK_ID || !block_definition_get_definition( state.id )->is_scaffolding ) {
        return true;
    }
    return feet_y >= bmax.y - SKIN;
}

double Collision::block_collision_top( World &world, const glm::ivec3 &block_pos ) {
    glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
    const int num_boxes = block_collision_boxes( world, block_pos, mins, maxs );
    double top = block_pos.y;
    for ( int i = 0; i < num_boxes; i++ ) {
        if ( maxs[ i ].y > top ) {
            top = maxs[ i ].y;
        }
    }
    return top;
}

// Returns true if the player AABB overlaps any solid block or dynamic body
// box. `ignore_index` excludes one mover (the piston currently pushing the
// actor, for example).
static bool aabb_collides_world( World &world, const glm::dvec3 &amin, const glm::dvec3 &amax, double feet_y,
                                 const BodyBox *extra = nullptr, size_t extra_count = 0, int ignore_index = -1, bool projectile = false ) {
    const int x0 = static_cast<int>( floor( amin.x ) );
    // The +side boundary cell is scanned without an epsilon margin, the same
    // reach resolve_axis uses: a sliver of penetration past the face is a
    // real overlap there (strict aabb_overlap still spares flush contact),
    // so forgiving it here would leave depenetrated boxes embedded in the
    // movement solver's eyes.
    const int x1 = static_cast<int>( floor( amax.x ) );
    // Fence/gate collision reaches 0.5 into the cell above, so also scan the
    // layer below the AABB; ordinary boxes there never overlap.
    const int y0 = static_cast<int>( floor( amin.y ) ) - 1;
    const int y1 = static_cast<int>( floor( amax.y ) );
    const int z0 = static_cast<int>( floor( amin.z ) );
    const int z1 = static_cast<int>( floor( amax.z ) );
    for ( int x = x0; x <= x1; x++ ) {
        for ( int y = y0; y <= y1; y++ ) {
            for ( int z = z0; z <= z1; z++ ) {
                glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
                BlockState cell_state;
                const int num_boxes = block_collision_boxes( world, glm::ivec3( x, y, z ), mins, maxs, projectile, &cell_state );
                for ( int i = 0; i < num_boxes; i++ ) {
                    if ( !scaffold_box_active( cell_state, maxs[ i ], feet_y ) ) {
                        continue;
                    }
                    if ( aabb_overlap( amin, amax, mins[ i ], maxs[ i ] ) ) {
                        return true;
                    }
                }
            }
        }
    }
    for ( size_t e = 0; e < extra_count; e++ ) {
        if ( extra[ e ].index != ignore_index && aabb_overlap( amin, amax, extra[ e ].min, extra[ e ].max ) ) {
            return true;
        }
    }
    return false;
}

// Moves the AABB by `delta` on `axis` (0=x, 1=y, 2=z) and clamps it against any
// solid block it penetrated, plus any of the optional `extra` body boxes.
// Sets `hit` if something was hit (writing the winning extra box, or nullptr
// for terrain, to `hit_extra`), and `standing` if a downward Y move was
// blocked (player/body is resting on a surface).
// resticky_down (move_box's Y axis): also clamp when the leading edge was
// already inside the SKIN band past the face. Without it, a resting body's
// sub-SKIN downward step slips into the overlap margin — the crossing test
// fails, standing flickers every other tick, and the body never settles.
static void resolve_axis( World &world, glm::dvec3 &amin, glm::dvec3 &amax, int axis, double delta, bool &hit, bool &standing,
                          const BodyBox *extra = nullptr, size_t extra_count = 0, const BodyBox **hit_extra = nullptr,
                          bool resticky_down = false, int ignore_index = -1, bool projectile = false ) {
    hit = false;
    if ( delta == 0.0 ) {
        return;
    }
    // Record the pre-move extent on this axis so we can tell whether a block
    // face was actually crossed by this movement (vs. already overlapping the
    // player's body from before — e.g. a wall block at body height that the
    // player is standing next to).
    const double pre_min = amin[ axis ];
    const double pre_max = amax[ axis ];
    // Scaffold lips key off the mover's pre-move feet, not this axis's
    // pre_min — a horizontal step still judges them by body height.
    const double feet_y = amin.y;

    amin[ axis ] += delta;
    amax[ axis ] += delta;

    int x0 = static_cast<int>( floor( amin.x ) );
    // Scan the positive-side boundary cell without an epsilon margin: a small
    // move can otherwise enter a wall by less than the margin, after which the
    // face-crossing test no longer recognizes it as a collision.
    int x1 = static_cast<int>( floor( amax.x ) );
    // One extra layer below: 1.5-block-tall collision boxes (fences, closed
    // gates) reach above their own cell.
    int y0 = static_cast<int>( floor( amin.y ) ) - 1;
    int y1 = static_cast<int>( floor( amax.y ) );
    int z0 = static_cast<int>( floor( amin.z ) );
    int z1 = static_cast<int>( floor( amax.z ) );
    // On the move axis only the cells the leading edge entered can hold a
    // clamping face — the crossing test needs the face inside the swept
    // range, and no collision box extends past its own cell in x/z (the
    // 1.5-block fence/wall reach is +y only, covered by y0's pad).
    if ( axis == 0 ) {
        if ( delta > 0.0 ) {
            x0 = static_cast<int>( floor( pre_max ) );
        } else {
            x1 = static_cast<int>( floor( pre_min ) );
        }
    } else if ( axis == 1 ) {
        if ( delta > 0.0 ) {
            y0 = static_cast<int>( floor( pre_max ) );
        } else {
            y1 = static_cast<int>( floor( pre_min ) );
        }
    } else {
        if ( delta > 0.0 ) {
            z0 = static_cast<int>( floor( pre_max ) );
        } else {
            z1 = static_cast<int>( floor( pre_min ) );
        }
    }

    double best = delta > 0.0 ? NO_CLAMP_POS : NO_CLAMP_NEG;
    bool found = false;
    const BodyBox *extra_hit = nullptr;
    for ( int x = x0; x <= x1; x++ ) {
        for ( int y = y0; y <= y1; y++ ) {
            for ( int z = z0; z <= z1; z++ ) {
                glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
                BlockState cell_state;
                const int num_boxes = block_collision_boxes( world, glm::ivec3( x, y, z ), mins, maxs, projectile, &cell_state );
                for ( int i = 0; i < num_boxes; i++ ) {
                    const glm::dvec3 &bmin = mins[ i ];
                    const glm::dvec3 &bmax = maxs[ i ];
                    if ( !scaffold_box_active( cell_state, bmax, feet_y ) ) {
                        continue;
                    }
                    // resticky_down also counts a face within SKIN below the
                    // leading edge as contact (a clamped body rests exactly
                    // SKIN above the face, so a sub-SKIN step never overlaps).
                    const bool overlap = scan_overlap( amin, amax, bmin, bmax, axis ) ||
                                         ( resticky_down && amin.x < bmax.x && amax.x > bmin.x && ( amin.y - SKIN ) < bmax.y &&
                                           amax.y > bmin.y && amin.z < bmax.z && amax.z > bmin.z );
                    if ( !overlap ) {
                        continue;
                    }
                    if ( delta > 0.0 ) {
                        // Moving +: clamp to the block's min face, but only if the
                        // player's leading edge (pre_max) actually crossed it.
                        if ( bmin[ axis ] >= pre_max && bmin[ axis ] < amax[ axis ] ) {
                            if ( bmin[ axis ] < best ) {
                                best = bmin[ axis ];
                                extra_hit = nullptr;
                            }
                            found = true;
                        }
                    } else {
                        // Moving -: clamp to the block's max face, but only if the
                        // player's leading edge (pre_min) actually crossed it.
                        if ( bmax[ axis ] > amin[ axis ] - ( resticky_down ? SKIN : 0.0 ) && bmax[ axis ] <= pre_min + ( resticky_down ? SKIN : 0.0 ) ) {
                            if ( bmax[ axis ] > best ) {
                                best = bmax[ axis ];
                                extra_hit = nullptr;
                            }
                            found = true;
                        }
                    }
                }
            }
        }
    }
    // Extra body boxes obey the same clamp rules as terrain; the tightest
    // clamp over both sets wins.
    for ( size_t e = 0; e < extra_count; e++ ) {
        if ( extra[ e ].index == ignore_index ) {
            continue;
        }
        const glm::dvec3 &bmin = extra[ e ].min;
        const glm::dvec3 &bmax = extra[ e ].max;
        const bool overlap = scan_overlap( amin, amax, bmin, bmax, axis ) ||
                             ( resticky_down && amin.x < bmax.x && amax.x > bmin.x && ( amin.y - SKIN ) < bmax.y && amax.y > bmin.y &&
                               amin.z < bmax.z && amax.z > bmin.z );
        if ( !overlap ) {
            continue;
        }
        if ( delta > 0.0 ) {
            if ( bmin[ axis ] >= pre_max && bmin[ axis ] < amax[ axis ] ) {
                if ( bmin[ axis ] < best ) {
                    best = bmin[ axis ];
                    extra_hit = &extra[ e ];
                }
                found = true;
            }
        } else {
            if ( bmax[ axis ] > amin[ axis ] - ( resticky_down ? SKIN : 0.0 ) && bmax[ axis ] <= pre_min + ( resticky_down ? SKIN : 0.0 ) ) {
                if ( bmax[ axis ] > best ) {
                    best = bmax[ axis ];
                    extra_hit = &extra[ e ];
                }
                found = true;
            }
        }
    }

    if ( !found ) {
        return;
    }
    hit = true;
    if ( hit_extra != nullptr ) {
        *hit_extra = extra_hit;
    }
    const double size = amax[ axis ] - amin[ axis ];
    if ( delta > 0.0 ) {
        amax[ axis ] = best - SKIN;
        amin[ axis ] = amax[ axis ] - size;
    } else {
        amin[ axis ] = best + SKIN;
        amax[ axis ] = amin[ axis ] + size;
        if ( axis == 1 ) {
            standing = true;
        }
    }
}

// Attempts to step the player up by STEP_HEIGHT to clear a small ledge (slab,
// snow layer) that blocked a horizontal move on `axis`. On success the AABB is
// updated to the stepped-up-and-settled position; on failure it is left as the
// clamped position produced by resolve_axis.
static void try_step_up( World &world, glm::dvec3 &amin, glm::dvec3 &amax, int axis, double requested_delta,
                         const BodyBox *extra, size_t extra_count ) {
    const glm::dvec3 clamped_min = amin;
    const glm::dvec3 clamped_max = amax;

    // Raise the player by STEP_HEIGHT and check there is headroom.
    glm::dvec3 up_min = amin;
    glm::dvec3 up_max = amax;
    up_min.y += STEP_HEIGHT;
    up_max.y += STEP_HEIGHT;
    if ( aabb_collides_world( world, up_min, up_max, up_min.y, extra, extra_count ) ) {
        amin = clamped_min;
        amax = clamped_max;
        return;
    }

    // Try to move forward by the full requested delta at the raised height.
    glm::dvec3 test_min = up_min;
    glm::dvec3 test_max = up_max;
    test_min[ axis ] += requested_delta;
    test_max[ axis ] += requested_delta;
    if ( aabb_collides_world( world, test_min, test_max, test_min.y, extra, extra_count ) ) {
        amin = clamped_min;
        amax = clamped_max;
        return;
    }

    // Success: accept the raised + forward position, then settle straight down
    // by STEP_HEIGHT so the player rests on the step surface.
    amin = test_min;
    amax = test_max;
    bool yhit = false;
    bool standing = false;
    resolve_axis( world, amin, amax, 1, -STEP_HEIGHT, yhit, standing, extra, extra_count, nullptr, false );
    // resolve_axis can't write back into the caller's standing flag, so we
    // don't propagate it here; the next gravity substep will re-detect ground.
    ( void ) yhit;
    ( void ) standing;
}

// True if something solid exists within STEP_HEIGHT below the player AABB —
// i.e. the move leaves the player over a surface they could still step back
// onto. STEP_HEIGHT matches step-up range, so sneaking can descend slabs and
// stairs (0.5 drops) but is stopped at drops of a full block or more.
static bool has_support_below( World &world, const glm::dvec3 &amin, const glm::dvec3 &amax,
                               const BodyBox *extra, size_t extra_count ) {
    const glm::dvec3 probe_min( amin.x, amin.y - STEP_HEIGHT, amin.z );
    // The scaffold lip check keys off the mover's real feet (amin.y), not
    // the lowered probe — otherwise the lip they stand on reads "below the
    // feet" and never counts as support.
    return aabb_collides_world( world, probe_min, amax, amin.y, extra, extra_count );
}

// Moves the player AABB by `delta` on a horizontal axis (0=x, 2=z), resolving
// collisions and attempting a step-up over small ledges. When edge_guard is
// set and the player is standing, the move is clamped so the AABB never ends
// fully past the edge of its support (sneak edge protection).
static void move_horizontal_axis( World &world, glm::dvec3 &amin, glm::dvec3 &amax, int axis, double delta, bool standing, bool edge_guard,
                                  const BodyBox *extra, size_t extra_count ) {
    if ( delta == 0.0 ) {
        return;
    }
    const glm::dvec3 pre_min = amin;
    const glm::dvec3 pre_max = amax;
    bool hit = false;
    resolve_axis( world, amin, amax, axis, delta, hit, standing, extra, extra_count, nullptr, false );
    // The clamped (non-stepped) position, kept so a stepped position that
    // turned out to be over a void can be rolled back to it.
    const glm::dvec3 clamped_min = amin;
    const glm::dvec3 clamped_max = amax;
    if ( standing && hit ) {
        // Step forward by only the unapplied remainder of this substep's
        // move so the total displacement never exceeds what was requested.
        try_step_up( world, amin, amax, axis, delta - ( amin[ axis ] - pre_min[ axis ] ), extra, extra_count );
    }
    if ( !edge_guard || !standing || has_support_below( world, amin, amax, extra, extra_count ) ) {
        return;
    }
    // The move (possibly via step-up) left the player with no support below.
    // Go back to the clamped position and binary-search the largest fraction
    // of that axis move that still has ground underneath.
    amin = clamped_min;
    amax = clamped_max;
    double lo = 0.0, hi = 1.0;
    for ( int i = 0; i < 10; i++ ) {
        const double mid = ( lo + hi ) * 0.5;
        glm::dvec3 tmin = pre_min;
        glm::dvec3 tmax = pre_max;
        tmin[ axis ] += mid * ( clamped_min[ axis ] - pre_min[ axis ] );
        tmax[ axis ] += mid * ( clamped_max[ axis ] - pre_max[ axis ] );
        if ( has_support_below( world, tmin, tmax, extra, extra_count ) ) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    amin[ axis ] = pre_min[ axis ] + lo * ( clamped_min[ axis ] - pre_min[ axis ] );
    amax[ axis ] = pre_max[ axis ] + lo * ( clamped_max[ axis ] - pre_max[ axis ] );
}

int Collision::check_collides_with_block( World &world, const glm::dvec3 &player, const glm::ivec3 &block, const BlockState &blockState,
                                          double player_height, double eye_height, double half_width ) {
    // Placement validation: reject when the player AABB overlaps the
    // would-be block's own collision boxes — a pane's thin plate lets the
    // player keep standing in the rest of its cell, while a fence's 1.5-tall
    // post still catches feet in the cell above.
    glm::dvec3 pmin, pmax;
    player_aabb( player, player_height, eye_height, half_width, pmin, pmax );
    glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
    const int num_boxes = block_collision_boxes_for_state( world, block, blockState, mins, maxs );
    // The same enterable-frame rule as the move scans, keyed off the
    // would-be block's own def (the cell isn't written yet): a scaffold
    // can be placed with the player's lower body inside its frame.
    const bool scaffold = blockState.id < LAST_BLOCK_ID && block_definition_get_definition( blockState.id )->is_scaffolding;
    for ( int i = 0; i < num_boxes; i++ ) {
        if ( scaffold && pmin.y < maxs[ i ].y - SKIN ) {
            continue;
        }
        if ( aabb_overlap( pmin, pmax, mins[ i ], maxs[ i ] ) ) {
            return 1;
        }
    }
    return 0;
}

bool Collision::collides_at( World &world, const glm::dvec3 &eye, double player_height, double eye_height, double half_width ) {
    glm::dvec3 amin, amax;
    player_aabb( eye, player_height, eye_height, half_width, amin, amax );
    return aabb_collides_world( world, amin, amax, amin.y );
}

bool Collision::on_climbable( World &world, const glm::dvec3 &eye, double player_height, double eye_height, double half_width, BlockID *found_id ) {
    glm::dvec3 amin, amax;
    player_aabb( eye, player_height, eye_height, half_width, amin, amax );
    const double eps = 1e-4;
    const int x0 = static_cast<int>( floor( amin.x ) );
    const int x1 = static_cast<int>( floor( amax.x - eps ) );
    const int y0 = static_cast<int>( floor( amin.y ) );
    const int y1 = static_cast<int>( floor( amax.y - eps ) );
    const int z0 = static_cast<int>( floor( amin.z ) );
    const int z1 = static_cast<int>( floor( amax.z - eps ) );
    for ( int x = x0; x <= x1; x++ ) {
        for ( int y = y0; y <= y1; y++ ) {
            for ( int z = z0; z <= z1; z++ ) {
                const BlockState cell = world.get_loaded_block( glm::ivec3( x, y, z ) );
                if ( cell.id != LAST_BLOCK_ID && block_definition_get_definition( cell.id )->climbable ) {
                    if ( found_id != nullptr ) {
                        *found_id = cell.id;
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

bool Collision::unstick( World &world, glm::dvec3 &eye, double player_height, double eye_height, double half_width ) {
    glm::dvec3 amin, amax;
    player_aabb( eye, player_height, eye_height, half_width, amin, amax );
    for ( int iter = 0; iter < 8; iter++ ) {
        // The overlapping box with the shallowest escape: for each axis the
        // cheaper of pushing the min edge up past the box's max face or the
        // max edge down past its min face.
        double best_push = 1e9;
        int best_axis = -1;
        int best_sign = 0;
        // Same no-margin +side boundary reach as aabb_collides_world: the
        // loop is only done once no cell with a strictly-overlapping box is
        // left out of the scan.
        const int x0 = static_cast<int>( floor( amin.x ) );
        const int x1 = static_cast<int>( floor( amax.x ) );
        // One extra layer below: fence/gate collision reaches above its cell.
        const int y0 = static_cast<int>( floor( amin.y ) ) - 1;
        const int y1 = static_cast<int>( floor( amax.y ) );
        const int z0 = static_cast<int>( floor( amin.z ) );
        const int z1 = static_cast<int>( floor( amax.z ) );
        for ( int x = x0; x <= x1; x++ ) {
            for ( int y = y0; y <= y1; y++ ) {
                for ( int z = z0; z <= z1; z++ ) {
                    glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
                    BlockState cell_state;
                    const int num_boxes = block_collision_boxes( world, glm::ivec3( x, y, z ), mins, maxs, false, &cell_state );
                    for ( int i = 0; i < num_boxes; i++ ) {
                        if ( !scaffold_box_active( cell_state, maxs[ i ], amin.y ) ) {
                            continue;
                        }
                        if ( !aabb_overlap( amin, amax, mins[ i ], maxs[ i ] ) ) {
                            continue;
                        }
                        for ( int a = 0; a < 3; a++ ) {
                            const double push_pos = maxs[ i ][ a ] - amin[ a ];
                            const double push_neg = amax[ a ] - mins[ i ][ a ];
                            if ( push_pos < best_push ) {
                                best_push = push_pos;
                                best_axis = a;
                                best_sign = 1;
                            }
                            if ( push_neg < best_push ) {
                                best_push = push_neg;
                                best_axis = a;
                                best_sign = -1;
                            }
                        }
                    }
                }
            }
        }
        if ( best_axis < 0 ) {
            eye.x = ( amin.x + amax.x ) * 0.5;
            eye.y = amin.y + eye_height;
            eye.z = ( amin.z + amax.z ) * 0.5;
            return true;
        }
        // SKIN past the face so fp error can't re-overlap on the rescan; a
        // push can land the box inside a new cell, so iterate until clean.
        amin[ best_axis ] += best_sign * ( best_push + SKIN );
        amax[ best_axis ] += best_sign * ( best_push + SKIN );
    }
    return false;
}

bool Collision::box_collides( World &world, const glm::dvec3 &min, const glm::dvec3 &max, bool projectile ) {
    return aabb_collides_world( world, min, max, min.y, nullptr, 0, -1, projectile );
}

bool Collision::unstick_box( World &world, glm::dvec3 &amin, glm::dvec3 &amax ) {
    if ( !aabb_collides_world( world, amin, amax, amin.y ) ) {
        return true;
    }
    // Same no-margin +side boundary reach as aabb_collides_world.
    const int x0 = static_cast<int>( floor( amin.x ) );
    const int x1 = static_cast<int>( floor( amax.x ) );
    // One extra layer below: fence/gate collision reaches above its cell.
    const int y0 = static_cast<int>( floor( amin.y ) ) - 1;
    const int y1 = static_cast<int>( floor( amax.y ) );
    const int z0 = static_cast<int>( floor( amin.z ) );
    const int z1 = static_cast<int>( floor( amax.z ) );
    // Per horizontal direction (+x, -x, +z, -z) the shift that clears every
    // overlapping box on that axis; `top` is the highest overlapping box's
    // top face — the float-up target.
    double side_push[ 4 ] = { 0.0, 0.0, 0.0, 0.0 };
    double top = -1e9;
    for ( int x = x0; x <= x1; x++ ) {
        for ( int y = y0; y <= y1; y++ ) {
            for ( int z = z0; z <= z1; z++ ) {
                glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
                BlockState cell_state;
                const int num_boxes = block_collision_boxes( world, glm::ivec3( x, y, z ), mins, maxs, false, &cell_state );
                for ( int i = 0; i < num_boxes; i++ ) {
                    if ( !scaffold_box_active( cell_state, maxs[ i ], amin.y ) ) {
                        continue;
                    }
                    if ( !aabb_overlap( amin, amax, mins[ i ], maxs[ i ] ) ) {
                        continue;
                    }
                    side_push[ 0 ] = std::max( side_push[ 0 ], maxs[ i ].x - amin.x );
                    side_push[ 1 ] = std::max( side_push[ 1 ], amax.x - mins[ i ].x );
                    side_push[ 2 ] = std::max( side_push[ 2 ], maxs[ i ].z - amin.z );
                    side_push[ 3 ] = std::max( side_push[ 3 ], amax.z - mins[ i ].z );
                    top = std::max( top, maxs[ i ].y );
                }
            }
        }
    }
    // Push to the side: cheapest direction whose landing spot is free.
    static const int side_axis[ 4 ] = { 0, 0, 2, 2 };
    static const double side_sign[ 4 ] = { 1.0, -1.0, 1.0, -1.0 };
    int best = -1;
    for ( int d = 0; d < 4; d++ ) {
        if ( best >= 0 && side_push[ d ] >= side_push[ best ] ) {
            continue;
        }
        glm::dvec3 tmin = amin;
        glm::dvec3 tmax = amax;
        tmin[ side_axis[ d ] ] += side_sign[ d ] * ( side_push[ d ] + SKIN );
        tmax[ side_axis[ d ] ] += side_sign[ d ] * ( side_push[ d ] + SKIN );
        if ( !aabb_collides_world( world, tmin, tmax, tmin.y ) ) {
            best = d;
        }
    }
    if ( best >= 0 ) {
        amin[ side_axis[ best ] ] += side_sign[ best ] * ( side_push[ best ] + SKIN );
        amax[ side_axis[ best ] ] += side_sign[ best ] * ( side_push[ best ] + SKIN );
        return true;
    }
    // Walled in: float up — bottom just above the highest overlapping box
    // top. Still embedded under a taller column; the caller re-runs next
    // tick and the box climbs a block at a time.
    const double size_y = amax.y - amin.y;
    amin.y = top + SKIN;
    amax.y = amin.y + size_y;
    return !aabb_collides_world( world, amin, amax, amin.y );
}

double Collision::block_bounciness( World &world, const glm::ivec3 &cell ) {
    const BlockState state = world.get_loaded_block( cell );
    if ( state.id == LAST_BLOCK_ID ) {
        return 0.0;
    }
    return block_definition_get_definition( state.id )->bounciness;
}

// Unloaded cells count as solid (collision treats them as full blocks).
static bool support_collides( World &world, const glm::ivec3 &cell ) {
    const BlockState state = world.get_loaded_block( cell );
    return state.id == LAST_BLOCK_ID || block_definition_get_definition( state.id )->collides_with_player;
}

// Bounciness of the cell's block when it can actually bear weight; unloaded
// and non-colliding cells never support a landing.
static double support_bounciness( World &world, const glm::ivec3 &cell ) {
    const BlockState state = world.get_loaded_block( cell );
    if ( state.id == LAST_BLOCK_ID ) {
        return 0.0;
    }
    const Block *block = block_definition_get_definition( state.id );
    return block->collides_with_player ? block->bounciness : 0.0;
}

double Collision::landing_bounciness( World &world, const glm::dvec3 &feet_center, double half_width ) {
    const double probe_y = feet_center.y - 0.05;
    const glm::ivec3 center_cell( glm::floor( glm::dvec3( feet_center.x, probe_y, feet_center.z ) ) );
    if ( support_collides( world, center_cell ) ) {
        return support_bounciness( world, center_cell );
    }
    // Center hangs over air: the mover rests on whatever collides at the
    // footprint corners — take the max so slime under any corner still
    // bounces (MC reads the supporting block, not the whole footprint).
    const double hw = half_width - 1e-4;
    double best = 0.0;
    for ( int sx = 0; sx < 2; sx++ ) {
        for ( int sz = 0; sz < 2; sz++ ) {
            const double x = feet_center.x + ( sx ? hw : -hw );
            const double z = feet_center.z + ( sz ? hw : -hw );
            best = std::max( best, support_bounciness( world, glm::ivec3( glm::floor( glm::dvec3( x, probe_y, z ) ) ) ) );
        }
    }
    return best;
}

double Collision::bounce_speed( double incoming_speed, double bounciness ) {
    const double speed = std::fabs( incoming_speed ) * bounciness;
    return speed >= BOUNCE_MIN_SPEED ? speed : 0.0;
}

void Collision::check_move( World &world, glm::dvec3 &movement_vec, glm::dvec3 &position, int *out_standing,
                            double player_height, double eye_height, bool edge_guard, double half_width,
                            const std::vector<BodyBox> *extra_boxes ) {
    bool standing = false;
    const BodyBox *extra = extra_boxes != nullptr ? extra_boxes->data( ) : nullptr;
    const size_t extra_count = extra_boxes != nullptr ? extra_boxes->size( ) : 0;

    glm::dvec3 amin, amax;
    player_aabb( position, player_height, eye_height, half_width, amin, amax );
    const glm::dvec3 initial_center = ( amin + amax ) * 0.5;

    // Substep so no single resolve moves more than COLLISION_MAX_SUBSTEP on any
    // axis. This guarantees a substep can't tunnel through a 1-block-thick wall.
    const double max_delta = std::fmax( std::fabs( movement_vec.x ), std::fmax( std::fabs( movement_vec.y ), std::fabs( movement_vec.z ) ) );
    int steps = static_cast<int>( ceil( max_delta / COLLISION_MAX_SUBSTEP ) );
    if ( steps < 1 ) {
        steps = 1;
    }
    const glm::dvec3 step = movement_vec / static_cast<double>( steps );

    for ( int i = 0; i < steps; i++ ) {
        bool hit = false;
        // Resolve Y first so gravity/landing is settled before horizontal
        // moves and so step-up has a stable base to work from.
        resolve_axis( world, amin, amax, 1, step.y, hit, standing, extra, extra_count, nullptr, false );

        // Step-up only applies when the player is standing on the ground this
        // tick — otherwise jumping/falling next to a wall would launch the
        // player up and over it. Edge guard (sneaking) likewise only clamps
        // while standing: airborne players can drift past edges and land
        // beyond them.
        move_horizontal_axis( world, amin, amax, 0, step.x, standing, edge_guard, extra, extra_count );
        move_horizontal_axis( world, amin, amax, 2, step.z, standing, edge_guard, extra, extra_count );
    }

    // Write back the actual applied displacement (eye-space). The caller adds
    // this to position, so we must not modify position here.
    const glm::dvec3 final_center = ( amin + amax ) * 0.5;
    movement_vec = final_center - initial_center;
    *out_standing = standing ? 1 : 0;
}

int Collision::terrain_boxes( World &world, const glm::dvec3 &amin, const glm::dvec3 &amax,
                              glm::dvec3 *mins_out, glm::dvec3 *maxs_out, const int max_boxes ) {
    const double eps = 1e-4;
    const int x0 = static_cast<int>( floor( amin.x ) );
    const int x1 = static_cast<int>( floor( amax.x - eps ) );
    const int y0 = static_cast<int>( floor( amin.y ) ) - 1;
    const int y1 = static_cast<int>( floor( amax.y - eps ) );
    const int z0 = static_cast<int>( floor( amin.z ) );
    const int z1 = static_cast<int>( floor( amax.z - eps ) );
    int n = 0;
    for ( int x = x0; x <= x1; x++ ) {
        for ( int y = y0; y <= y1; y++ ) {
            for ( int z = z0; z <= z1; z++ ) {
                glm::dvec3 mins[ CHORUS_MAX_BOXES ], maxs[ CHORUS_MAX_BOXES ];
                BlockState cell_state;
                const int num_boxes = block_collision_boxes( world, glm::ivec3( x, y, z ), mins, maxs, false, &cell_state );
                for ( int i = 0; i < num_boxes && n < max_boxes; i++ ) {
                    if ( !scaffold_box_active( cell_state, maxs[ i ], amin.y ) ) {
                        continue;
                    }
                    mins_out[ n ] = mins[ i ];
                    maxs_out[ n ] = maxs[ i ];
                    n++;
                }
            }
        }
    }
    return n;
}

void Collision::move_box( World &world, glm::dvec3 &min, glm::dvec3 &max, const glm::dvec3 &delta,
                          const std::vector<BodyBox> &extra, bool hit_axis[3], int hit_extra_axis[3], bool *standing,
                          int ignore_index, bool projectile ) {
    hit_axis[ 0 ] = hit_axis[ 1 ] = hit_axis[ 2 ] = false;
    hit_extra_axis[ 0 ] = hit_extra_axis[ 1 ] = hit_extra_axis[ 2 ] = -1;
    *standing = false;

    // Same sub-stepping as check_move so a fast body can't tunnel through a
    // 1-block-thick wall.
    const double max_delta = std::fmax( std::fabs( delta.x ), std::fmax( std::fabs( delta.y ), std::fabs( delta.z ) ) );
    int steps = static_cast<int>( ceil( max_delta / COLLISION_MAX_SUBSTEP ) );
    if ( steps < 1 ) {
        steps = 1;
    }
    const glm::dvec3 step = delta / static_cast<double>( steps );

    for ( int i = 0; i < steps; i++ ) {
        static const int axis_order[ 3 ] = { 1, 0, 2 }; // Y first, then X, then Z
        for ( const int axis : axis_order ) {
            bool hit = false;
            const BodyBox *hit_extra = nullptr;
            resolve_axis( world, min, max, axis, step[ axis ], hit, *standing, extra.data( ), extra.size( ), &hit_extra, axis == 1, ignore_index, projectile );
            if ( hit ) {
                hit_axis[ axis ] = true;
                if ( hit_extra != nullptr ) {
                    hit_extra_axis[ axis ] = hit_extra->index;
                }
            }
        }
    }

}

glm::dvec3 Collision::apply_moving_box_push( World &world, const MovingBodyBox &moving, glm::dvec3 &min, glm::dvec3 &max,
                                             const std::vector<BodyBox> &dynamic ) {
    if ( !aabb_overlap( min, max, moving.box.min, moving.box.max ) ) {
        return glm::dvec3( 0.0 );
    }
    int axis = 0;
    double amount = std::fabs( moving.delta.x );
    if ( std::fabs( moving.delta.y ) > amount ) {
        axis = 1;
        amount = std::fabs( moving.delta.y );
    }
    if ( std::fabs( moving.delta.z ) > amount ) {
        axis = 2;
        amount = std::fabs( moving.delta.z );
    }
    if ( amount < 1e-12 ) {
        return glm::dvec3( 0.0 );
    }

    // Contact has to be on the leading half of the moving shape. Without
    // this gate a block moving away from an overlap on its trailing side
    // would drag the actor backwards — sticky retraction would become a
    // pull even though no support-carry behavior exists.
    const double actor_center = ( min[ axis ] + max[ axis ] ) * 0.5;
    const double box_center = ( moving.box.min[ axis ] + moving.box.max[ axis ] ) * 0.5;
    if ( ( moving.delta[ axis ] > 0.0 && actor_center < box_center ) ||
         ( moving.delta[ axis ] < 0.0 && actor_center > box_center ) ) {
        return glm::dvec3( 0.0 );
    }

    glm::dvec3 request( 0.0 );
    if ( moving.delta[ axis ] > 0.0 ) {
        // Positive motion carries contacts ahead of the leading face.
        request[ axis ] = moving.box.max[ axis ] - min[ axis ] + SKIN;
    } else {
        // Negative motion carries contacts behind its leading (minimum) face.
        request[ axis ] = moving.box.min[ axis ] - max[ axis ] - SKIN;
    }
    if ( request[ axis ] == 0.0 ) {
        return glm::dvec3( 0.0 );
    }

    const glm::dvec3 before = min;
    bool hit_axis[ 3 ];
    int hit_extra_axis[ 3 ];
    bool standing = false;
    move_box( world, min, max, request, dynamic, hit_axis, hit_extra_axis, &standing, moving.box.index );
    return min - before;
}
