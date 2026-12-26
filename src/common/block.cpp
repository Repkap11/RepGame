#include "common/RepGame.hpp"
#include "common/block.hpp"

inline void change_all_textures_to( unsigned short *face, TextureID new_texture ) {
    for ( int i = 0; i < NUM_FACES_IN_CUBE; i++ ) {
        face[ i ] = new_texture;
    }
}

#define REDSTONE_DUST_IF( name )                                                                                                                                                                                                               \
    if ( blockState->display_id == name ) {                                                                                                                                                                                                    \
        if ( blockState->current_redstone_power > 0 ) {                                                                                                                                                                                        \
            blockCoord->face[ FACE_TOP ] = TEX_##name##_POWERED;                                                                                                                                                                                     \
        } else {                                                                                                                                                                                                                               \
            blockCoord->face[ FACE_TOP ] = TEX_##name##_UNPOWERED;                                                                                                                                                                                   \
        }                                                                                                                                                                                                                                      \
    }

static inline BlockBox custom_shape_box( int x, int y, int z, int sx, int sy, int sz ) {
    BlockBox box;
    box.scale[ 0 ] = static_cast<signed char>( sx );
    box.scale[ 1 ] = static_cast<signed char>( sy );
    box.scale[ 2 ] = static_cast<signed char>( sz );
    box.offset[ 0 ] = static_cast<signed char>( x );
    box.offset[ 1 ] = static_cast<signed char>( y );
    box.offset[ 2 ] = static_cast<signed char>( z );
    box.skip_faces = 1u << FACE_BOTTOM;
    return box;
}

int custom_shape_boxes( const unsigned char shape, BlockBox out[ CUSTOM_SHAPE_MAX_BOXES ] ) {
    switch ( shape ) {
    case BLOCK_CUSTOM_SHAPE_SMALL_PEBBLES:
        out[ 0 ] = custom_shape_box( 3, 0, 3, 3, 3, 3 );
        out[ 1 ] = custom_shape_box( 10, 0, 9, 3, 3, 3 );
        return 2;
    case BLOCK_CUSTOM_SHAPE_STONE_SHARDS:
        out[ 0 ] = custom_shape_box( 1, 0, 2, 6, 2, 4 );
        out[ 1 ] = custom_shape_box( 7, 0, 9, 6, 3, 4 );
        return 2;
    case BLOCK_CUSTOM_SHAPE_DEBRIS_SCATTER:
        out[ 0 ] = custom_shape_box( 2, 0, 2, 4, 1, 2 );
        out[ 1 ] = custom_shape_box( 8, 0, 6, 3, 1, 2 );
        out[ 2 ] = custom_shape_box( 11, 0, 11, 3, 1, 2 );
        return 3;
    case BLOCK_CUSTOM_SHAPE_LEAF_LITTER:
        // Two adjacent pixel-thin plates. The leaf texture's transparent gaps
        // break up their rectangular outline; per-cell yaw varies the diagonal.
        out[ 0 ] = custom_shape_box( 2, 0, 2, 8, 1, 6 );
        out[ 1 ] = custom_shape_box( 7, 0, 8, 7, 1, 6 );
        return 2;
    case BLOCK_CUSTOM_SHAPE_WOOD_DEBRIS:
        out[ 0 ] = custom_shape_box( 1, 0, 3, 12, 1, 2 );
        out[ 1 ] = custom_shape_box( 5, 0, 8, 9, 1, 3 );
        out[ 2 ] = custom_shape_box( 10, 0, 12, 4, 2, 3 );
        return 3;
    default:
        return 0;
    }
}

bool fence_connects_to( const Block *fence, BlockID neighbor_id, unsigned char neighbor_rotation, bool along_x ) {
    const Block *neighbor = block_definition_get_definition( neighbor_id );
    if ( neighbor->is_fence_gate ) {
        // A gate spans world x when ( rot & 1 ) == 0; it connects to fences
        // on the two sides perpendicular to its span.
        return ( ( neighbor_rotation & 1 ) == 0 ) == along_x;
    }
    if ( neighbor->is_fence ) {
        // Nether brick fences only connect to nether brick fences; wooden
        // fences connect to every other wooden fence.
        if ( fence->id == NETHER_BRICK_FENCE ) {
            return neighbor_id == NETHER_BRICK_FENCE;
        }
        return neighbor_id != NETHER_BRICK_FENCE;
    }
    return neighbor->is_solid;
}

// Rail thickness 2px centered on the post (z/x 7..9), heights 6..9 and 12..15.
// Both end faces of a rail are always hidden — the inner end sits against the
// post and the outer end touches the connected cell — so they skip drawing.
int fence_boxes( unsigned connections, BlockBox out[ FENCE_MAX_BOXES ] ) {
    int n = 0;
    out[ n ].scale[ 0 ] = 4;
    out[ n ].scale[ 1 ] = 16;
    out[ n ].scale[ 2 ] = 4;
    out[ n ].offset[ 0 ] = 6;
    out[ n ].offset[ 1 ] = 0;
    out[ n ].offset[ 2 ] = 6;
    out[ n ].skip_faces = 0;
    n++;
    const unsigned char skip_x = ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT );
    const unsigned char skip_z = ( 1u << FACE_FRONT ) | ( 1u << FACE_BACK );
    if ( connections & ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X ) ) {
        // Opposite connections merge into one rail spanning the whole cell.
        signed char lo = 0, hi = 16;
        if ( !( connections & FENCE_CONNECT_POS_X ) ) {
            hi = 6; // post face at x=6
        } else if ( !( connections & FENCE_CONNECT_NEG_X ) ) {
            lo = 10; // post face at x=10
        }
        for ( int rail = 0; rail < 2; rail++ ) {
            out[ n ].scale[ 0 ] = hi - lo;
            out[ n ].scale[ 1 ] = 3;
            out[ n ].scale[ 2 ] = 2;
            out[ n ].offset[ 0 ] = lo;
            out[ n ].offset[ 1 ] = rail == 0 ? 6 : 12;
            out[ n ].offset[ 2 ] = 7;
            out[ n ].skip_faces = skip_x;
            n++;
        }
    }
    if ( connections & ( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z ) ) {
        signed char lo = 0, hi = 16;
        if ( !( connections & FENCE_CONNECT_POS_Z ) ) {
            hi = 6;
        } else if ( !( connections & FENCE_CONNECT_NEG_Z ) ) {
            lo = 10;
        }
        for ( int rail = 0; rail < 2; rail++ ) {
            out[ n ].scale[ 0 ] = 2;
            out[ n ].scale[ 1 ] = 3;
            out[ n ].scale[ 2 ] = hi - lo;
            out[ n ].offset[ 0 ] = 7;
            out[ n ].offset[ 1 ] = rail == 0 ? 6 : 12;
            out[ n ].offset[ 2 ] = lo;
            out[ n ].skip_faces = skip_z;
            n++;
        }
    }
    return n;
}

// Pick/selection boxes: the rendered fence_boxes with each direction's
// (lower, upper) rail pair merged into one bar — lower-rail bottom to
// upper-rail top — so the 3px gap between the rails isn't click-through.
// Pick/outline consumers don't read skip_faces.
int fence_pick_boxes( unsigned connections, BlockBox out[ FENCE_MAX_BOXES ] ) {
    const int n_rendered = fence_boxes( connections, out );
    int n = 1; // box 0 is the post, unchanged
    for ( int i = 1; i < n_rendered; i += 2 ) {
        const BlockBox &upper = out[ i + 1 ];
        out[ n ] = out[ i ];
        out[ n ].scale[ 1 ] = upper.offset[ 1 ] + upper.scale[ 1 ] - out[ n ].offset[ 1 ];
        n++;
    }
    return n;
}

// Collision boxes: the post plus one full-height 4px-thick bar per
// connected axis, spanning from the post face to the cell edge(s) — two
// fences one apart meet edge-to-edge so a 0.6-wide player can't slip
// between posts. Same merge rule as fence_boxes: both sides of an axis
// give one 0..16 bar. Boxes are 1.5 blocks tall (24px, Minecraft-style)
// so players and mobs can't hop fences.
int fence_collision_boxes( unsigned connections, BlockBox out[ FENCE_MAX_BOXES ] ) {
    int n = 0;
    out[ n ].scale[ 0 ] = 4;
    out[ n ].scale[ 1 ] = 24;
    out[ n ].scale[ 2 ] = 4;
    out[ n ].offset[ 0 ] = 6;
    out[ n ].offset[ 1 ] = 0;
    out[ n ].offset[ 2 ] = 6;
    out[ n ].skip_faces = 0;
    n++;
    if ( connections & ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X ) ) {
        signed char lo = 0, hi = 16;
        if ( !( connections & FENCE_CONNECT_POS_X ) ) {
            hi = 6; // post face at x=6
        } else if ( !( connections & FENCE_CONNECT_NEG_X ) ) {
            lo = 10; // post face at x=10
        }
        out[ n ].scale[ 0 ] = hi - lo;
        out[ n ].scale[ 1 ] = 24;
        out[ n ].scale[ 2 ] = 4;
        out[ n ].offset[ 0 ] = lo;
        out[ n ].offset[ 1 ] = 0;
        out[ n ].offset[ 2 ] = 6;
        out[ n ].skip_faces = 0;
        n++;
    }
    if ( connections & ( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z ) ) {
        signed char lo = 0, hi = 16;
        if ( !( connections & FENCE_CONNECT_POS_Z ) ) {
            hi = 6;
        } else if ( !( connections & FENCE_CONNECT_NEG_Z ) ) {
            lo = 10;
        }
        out[ n ].scale[ 0 ] = 4;
        out[ n ].scale[ 1 ] = 24;
        out[ n ].scale[ 2 ] = hi - lo;
        out[ n ].offset[ 0 ] = 6;
        out[ n ].offset[ 1 ] = 0;
        out[ n ].offset[ 2 ] = lo;
        out[ n ].skip_faces = 0;
        n++;
    }
    return n;
}

bool wall_connects_to( BlockID neighbor_id, unsigned char neighbor_rotation, bool along_x ) {
    const Block *neighbor = block_definition_get_definition( neighbor_id );
    // Walls connect to every wall material and to solid blocks; the gate
    // axis rule is the fence's (a gate spans world x when ( rot & 1 ) == 0
    // and connects on the sides perpendicular to its span). Fences aren't
    // walls and aren't solid, so walls and fences never connect.
    if ( neighbor->is_wall ) {
        return true;
    }
    if ( neighbor->is_fence_gate ) {
        return ( ( neighbor_rotation & 1 ) == 0 ) == along_x;
    }
    return neighbor->is_solid;
}

// Post x/z 4..12, y 0..16; arms 6 thick (5..11 on the perpendicular axis),
// y 0..14 — or the full 16 when another wall sits on top (the taller arm
// meets the upper wall's post cap, MC's "up" behaviour). Each arm runs from
// the post face to the cell edge and never overlaps the post, so the arm's
// buried end face is skipped (+x arm skips its -x face, etc.) while the
// outer end face draws — a wall next to a thin neighbor (gate) would
// otherwise show a hole.
int wall_boxes( unsigned mask, BlockBox out[ FENCE_MAX_BOXES ] ) {
    const unsigned conn = mask & ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X | FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z );
    // A run straight through on one axis with a clear cell above draws no
    // post — one arm spans the whole cell.
    const bool straight = conn == ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X ) || conn == ( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z );
    const bool post = !straight || ( mask & WALL_ABOVE_OCCUPIED ) != 0;
    const signed char arm_h = ( mask & WALL_ABOVE_WALL ) != 0 ? 16 : 14;
    int n = 0;
    if ( !post ) {
        const bool along_x = ( conn & FENCE_CONNECT_POS_X ) != 0;
        out[ n ].scale[ 0 ] = along_x ? 16 : 6;
        out[ n ].scale[ 1 ] = arm_h;
        out[ n ].scale[ 2 ] = along_x ? 6 : 16;
        out[ n ].offset[ 0 ] = along_x ? 0 : 5;
        out[ n ].offset[ 1 ] = 0;
        out[ n ].offset[ 2 ] = along_x ? 5 : 0;
        out[ n ].skip_faces = 0;
        return 1;
    }
    out[ n ].scale[ 0 ] = 8;
    out[ n ].scale[ 1 ] = 16;
    out[ n ].scale[ 2 ] = 8;
    out[ n ].offset[ 0 ] = 4;
    out[ n ].offset[ 1 ] = 0;
    out[ n ].offset[ 2 ] = 4;
    out[ n ].skip_faces = 0;
    n++;
    // (bit, axis is x, positive dir): post first, then arms +x, -x, +z, -z.
    static const struct {
        unsigned bit;
        bool along_x;
        bool positive;
    } arm_dir[ 4 ] = {
        { FENCE_CONNECT_POS_X, true, true },
        { FENCE_CONNECT_NEG_X, true, false },
        { FENCE_CONNECT_POS_Z, false, true },
        { FENCE_CONNECT_NEG_Z, false, false },
    };
    for ( int d = 0; d < 4; d++ ) {
        if ( !( conn & arm_dir[ d ].bit ) ) {
            continue;
        }
        out[ n ].scale[ 0 ] = arm_dir[ d ].along_x ? 4 : 6;
        out[ n ].scale[ 1 ] = arm_h;
        out[ n ].scale[ 2 ] = arm_dir[ d ].along_x ? 6 : 4;
        out[ n ].offset[ 0 ] = arm_dir[ d ].along_x ? ( arm_dir[ d ].positive ? 12 : 0 ) : 5;
        out[ n ].offset[ 1 ] = 0;
        out[ n ].offset[ 2 ] = arm_dir[ d ].along_x ? 5 : ( arm_dir[ d ].positive ? 12 : 0 );
        // The arm's end buried in the post: FACE_LEFT/FRONT are the -x/-z
        // faces, FACE_RIGHT/BACK the +x/+z ones.
        const int buried_face = arm_dir[ d ].along_x ? ( arm_dir[ d ].positive ? FACE_LEFT : FACE_RIGHT )
                                                   : ( arm_dir[ d ].positive ? FACE_FRONT : FACE_BACK );
        out[ n ].skip_faces = static_cast<unsigned char>( 1u << buried_face );
        n++;
    }
    return n;
}

// Collision boxes: the rendered boxes stretched to 1.5 blocks tall (24px),
// like fences — a post's 16px cap can't be jumped either way.
int wall_collision_boxes( unsigned mask, BlockBox out[ FENCE_MAX_BOXES ] ) {
    const int n = wall_boxes( mask, out );
    for ( int i = 0; i < n; i++ ) {
        out[ i ].scale[ 1 ] = 24;
        out[ i ].offset[ 1 ] = 0;
    }
    return n;
}

// Post x/z 7..9, y 0..16, always emitted with every face drawn: the post's
// side faces are MC's noside/cap quads on unconnected sides, and they seal
// the seam on connected ones — each arm ends at the post surface and skips
// its post-facing end, which would otherwise sit coplanar with the post's
// own face. Arms are 2-thick plates from the post face (x/z 9 or 7) out to
// the cell edge, like MC's iron_bars_side — never merged into one run, so
// their flat faces only ever tile the post's face planes, never overlap.
int bars_boxes( unsigned mask, BlockBox out[ FENCE_MAX_BOXES ] ) {
    const unsigned conn = mask & ( FENCE_CONNECT_POS_X | FENCE_CONNECT_NEG_X | FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z );
    int n = 0;
    out[ n ].scale[ 0 ] = 2;
    out[ n ].scale[ 1 ] = 16;
    out[ n ].scale[ 2 ] = 2;
    out[ n ].offset[ 0 ] = 7;
    out[ n ].offset[ 1 ] = 0;
    out[ n ].offset[ 2 ] = 7;
    out[ n ].skip_faces = 0;
    n++;
    // (connect bit, solid bit, axis is x, positive dir): post first, then
    // arms +x, -x, +z, -z — the wall_boxes order.
    static const struct {
        unsigned bit;
        unsigned solid;
        bool along_x;
        bool positive;
    } arm_dir[ 4 ] = {
        { FENCE_CONNECT_POS_X, BARS_SOLID_POS_X, true, true },
        { FENCE_CONNECT_NEG_X, BARS_SOLID_NEG_X, true, false },
        { FENCE_CONNECT_POS_Z, BARS_SOLID_POS_Z, false, true },
        { FENCE_CONNECT_NEG_Z, BARS_SOLID_NEG_Z, false, false },
    };
    for ( int d = 0; d < 4; d++ ) {
        if ( !( conn & arm_dir[ d ].bit ) ) {
            continue;
        }
        out[ n ].scale[ 0 ] = arm_dir[ d ].along_x ? 7 : 2;
        out[ n ].scale[ 1 ] = 16;
        out[ n ].scale[ 2 ] = arm_dir[ d ].along_x ? 2 : 7;
        out[ n ].offset[ 0 ] = arm_dir[ d ].along_x ? ( arm_dir[ d ].positive ? 9 : 0 ) : 7;
        out[ n ].offset[ 1 ] = 0;
        out[ n ].offset[ 2 ] = arm_dir[ d ].along_x ? 7 : ( arm_dir[ d ].positive ? 9 : 0 );
        // The buried end (the face touching the post): FACE_LEFT/FRONT are
        // -x/-z, FACE_RIGHT/BACK +x/+z. The outer end skips only when it is
        // buried in a full-face block — a bars-to-bars seam keeps its cap,
        // which reads as a bar end like MC's edge quads.
        const int buried_face = arm_dir[ d ].along_x ? ( arm_dir[ d ].positive ? FACE_LEFT : FACE_RIGHT )
                                                   : ( arm_dir[ d ].positive ? FACE_FRONT : FACE_BACK );
        unsigned char skip = static_cast<unsigned char>( 1u << buried_face );
        if ( mask & arm_dir[ d ].solid ) {
            const int outer_face = arm_dir[ d ].along_x ? ( arm_dir[ d ].positive ? FACE_RIGHT : FACE_LEFT )
                                                      : ( arm_dir[ d ].positive ? FACE_BACK : FACE_FRONT );
            skip |= static_cast<unsigned char>( 1u << outer_face );
        }
        out[ n ].skip_faces = skip;
        n++;
    }
    return n;
}

int bars_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] ) {
    // A straight z segment — the arm half behind the post emits first and
    // the half in front last, the back-to-front painter's order
    // fence_icon_boxes uses. bars_boxes order is post, +z arm, -z arm.
    BlockBox conn[ FENCE_MAX_BOXES ];
    bars_boxes( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z, conn );
    out[ 0 ] = conn[ 2 ]; // -z arm half behind the post
    out[ 1 ] = conn[ 0 ]; // post
    out[ 2 ] = conn[ 1 ]; // +z arm half in front
    return 3;
}

// Core 4..12 on every axis, all faces drawn — like the bars post its side
// faces cap the seam on connected sides (each arm ends at the core surface
// and skips its core-facing end). Arms are 8x8-cross-section stubs from
// the core face out to the cell edge; both end faces always skip — the
// outer one abuts a matching neighbour arm or a full face.
int chorus_boxes( unsigned mask, BlockBox out[ CHORUS_MAX_BOXES ] ) {
    int n = 0;
    out[ n ].scale[ 0 ] = 8;
    out[ n ].scale[ 1 ] = 8;
    out[ n ].scale[ 2 ] = 8;
    out[ n ].offset[ 0 ] = 4;
    out[ n ].offset[ 1 ] = 4;
    out[ n ].offset[ 2 ] = 4;
    out[ n ].skip_faces = 0;
    n++;
    // (connect bit, axis, positive dir) — core first, then arms
    // +x, -x, +z, -z, up, down.
    static const struct {
        unsigned bit;
        int axis;
        bool positive;
    } arm_dir[ 6 ] = {
        { CHORUS_CONNECT_POS_X, 0, true },
        { CHORUS_CONNECT_NEG_X, 0, false },
        { CHORUS_CONNECT_POS_Z, 2, true },
        { CHORUS_CONNECT_NEG_Z, 2, false },
        { CHORUS_CONNECT_UP, 1, true },
        { CHORUS_CONNECT_DOWN, 1, false },
    };
    // Per-axis buried/outer faces: FACE_LEFT/FRONT = -x/-z, FACE_RIGHT/BACK
    // = +x/+z, FACE_BOTTOM/TOP = -y/+y.
    static const int face_neg[ 3 ] = { FACE_LEFT, FACE_BOTTOM, FACE_FRONT };
    static const int face_pos[ 3 ] = { FACE_RIGHT, FACE_TOP, FACE_BACK };
    for ( int d = 0; d < 6; d++ ) {
        if ( !( mask & arm_dir[ d ].bit ) ) {
            continue;
        }
        const int axis = arm_dir[ d ].axis;
        for ( int a = 0; a < 3; a++ ) {
            out[ n ].scale[ a ] = a == axis ? 4 : 8;
            out[ n ].offset[ a ] = a == axis ? ( arm_dir[ d ].positive ? 12 : 0 ) : 4;
        }
        out[ n ].skip_faces = static_cast<unsigned char>( ( 1u << face_neg[ axis ] ) | ( 1u << face_pos[ axis ] ) );
        n++;
    }
    return n;
}

int chorus_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] ) {
    // A vertical stem segment — the down arm emits first and the up arm
    // last, the back-to-front painter's order fence_icon_boxes uses.
    // chorus_boxes(UP|DOWN) order is core, up arm, down arm.
    BlockBox conn[ CHORUS_MAX_BOXES ];
    chorus_boxes( CHORUS_CONNECT_UP | CHORUS_CONNECT_DOWN, conn );
    out[ 0 ] = conn[ 2 ]; // down arm
    out[ 1 ] = conn[ 0 ]; // core
    out[ 2 ] = conn[ 1 ]; // up arm
    return 3;
}

static void block_box_from_shape( const short scale[ 3 ], const short offset[ 3 ], BlockBox *out ) {
    for ( int i = 0; i < 3; i++ ) {
        out->scale[ i ] = static_cast<signed char>( scale[ i ] );
        out->offset[ i ] = static_cast<signed char>( offset[ i ] );
    }
    out->skip_faces = 0;
}

int piston_head_boxes( unsigned char rotation, BlockBox out[ PISTON_MAX_BOXES ] ) {
    short scale[ 3 ], offset[ 3 ];
    piston_head_shape( rotation, scale, offset );
    block_box_from_shape( scale, offset, &out[ 0 ] );
    // The 4x4 shaft fills the 12px between the plate and the cell's base
    // end, centred on the other two axes — same box chunk_mesh.cpp's arm
    // instance draws.
    out[ 1 ].scale[ 0 ] = 4;
    out[ 1 ].scale[ 1 ] = 4;
    out[ 1 ].scale[ 2 ] = 4;
    out[ 1 ].offset[ 0 ] = 6;
    out[ 1 ].offset[ 1 ] = 6;
    out[ 1 ].offset[ 2 ] = 6;
    const int face = piston_head_face( rotation );
    if ( face == FACE_TOP ) {
        out[ 1 ].scale[ 1 ] = 12;
        out[ 1 ].offset[ 1 ] = 0;
    } else if ( face == FACE_BOTTOM ) {
        out[ 1 ].scale[ 1 ] = 12;
        out[ 1 ].offset[ 1 ] = 4;
    } else if ( face == FACE_RIGHT ) {
        out[ 1 ].scale[ 0 ] = 12;
        out[ 1 ].offset[ 0 ] = 0;
    } else if ( face == FACE_LEFT ) {
        out[ 1 ].scale[ 0 ] = 12;
        out[ 1 ].offset[ 0 ] = 4;
    } else if ( face == FACE_FRONT ) {
        out[ 1 ].scale[ 2 ] = 12;
        out[ 1 ].offset[ 2 ] = 0;
    } else { // FACE_BACK
        out[ 1 ].scale[ 2 ] = 12;
        out[ 1 ].offset[ 2 ] = 4;
    }
    out[ 1 ].skip_faces = 0;
    return 2;
}

int piston_base_boxes( unsigned char rotation, BlockBox out[ PISTON_MAX_BOXES ] ) {
    short scale[ 3 ], offset[ 3 ];
    piston_base_shape( rotation, scale, offset );
    block_box_from_shape( scale, offset, &out[ 0 ] );
    // The 4x4x4 arm stub seated in the open throat at the head end — same
    // box chunk_mesh.cpp's throat-stub instance draws.
    out[ 1 ].scale[ 0 ] = 4;
    out[ 1 ].scale[ 1 ] = 4;
    out[ 1 ].scale[ 2 ] = 4;
    out[ 1 ].offset[ 0 ] = 6;
    out[ 1 ].offset[ 1 ] = 6;
    out[ 1 ].offset[ 2 ] = 6;
    const int face = piston_head_face( rotation );
    if ( face == FACE_TOP ) {
        out[ 1 ].offset[ 1 ] = 12;
    } else if ( face == FACE_BOTTOM ) {
        out[ 1 ].offset[ 1 ] = 0;
    } else if ( face == FACE_RIGHT ) {
        out[ 1 ].offset[ 0 ] = 12;
    } else if ( face == FACE_LEFT ) {
        out[ 1 ].offset[ 0 ] = 0;
    } else if ( face == FACE_FRONT ) {
        out[ 1 ].offset[ 2 ] = 12;
    } else { // FACE_BACK
        out[ 1 ].offset[ 2 ] = 0;
    }
    out[ 1 ].skip_faces = 0;
    return 2;
}

// Definition space at rotation 0: the gate spans x, posts at x 0..2 and
// 14..16. Open leaves fold toward def -z (camera yaw 0 looks toward -z).
int fence_gate_boxes( bool open, BlockBox out[ FENCE_GATE_MAX_BOXES ] ) {
    int n = 0;
    for ( int post = 0; post < 2; post++ ) {
        out[ n ].scale[ 0 ] = 2;
        out[ n ].scale[ 1 ] = 11;
        out[ n ].scale[ 2 ] = 2;
        out[ n ].offset[ 0 ] = post == 0 ? 0 : 14;
        out[ n ].offset[ 1 ] = 5;
        out[ n ].offset[ 2 ] = 7;
        out[ n ].skip_faces = 0;
        n++;
    }
    if ( !open ) {
        // Rails x 2..14 at y 6..9 / 12..15, split where the center upright
        // (x 6..10, y 6..15 — all z 7..9) crosses them: an unsplit rail's z
        // faces sit coplanar with the upright's and z-fight. Every segment
        // end is buried in a post or the upright, so they skip drawing like
        // fence rail ends.
        const unsigned char skip_x = ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT );
        for ( int rail = 0; rail < 2; rail++ ) {
            for ( int seg = 0; seg < 2; seg++ ) {
                out[ n ].scale[ 0 ] = 4;
                out[ n ].scale[ 1 ] = 3;
                out[ n ].scale[ 2 ] = 2;
                out[ n ].offset[ 0 ] = seg == 0 ? 2 : 10;
                out[ n ].offset[ 1 ] = rail == 0 ? 6 : 12;
                out[ n ].offset[ 2 ] = 7;
                out[ n ].skip_faces = skip_x;
                n++;
            }
        }
        out[ n ].scale[ 0 ] = 4;
        out[ n ].scale[ 1 ] = 9;
        out[ n ].scale[ 2 ] = 2;
        out[ n ].offset[ 0 ] = 6;
        out[ n ].offset[ 1 ] = 6;
        out[ n ].offset[ 2 ] = 7;
        out[ n ].skip_faces = 0;
        n++;
    } else {
        // Each leaf swings to the side of its post: rails z 3..7 and the
        // leaf edge upright z 1..3, at x 0..2 and x 14..16.
        for ( int leaf = 0; leaf < 2; leaf++ ) {
            const signed char lx = leaf == 0 ? 0 : 14;
            for ( int rail = 0; rail < 2; rail++ ) {
                out[ n ].scale[ 0 ] = 2;
                out[ n ].scale[ 1 ] = 3;
                out[ n ].scale[ 2 ] = 4;
                out[ n ].offset[ 0 ] = lx;
                out[ n ].offset[ 1 ] = rail == 0 ? 6 : 12;
                out[ n ].offset[ 2 ] = 3;
                out[ n ].skip_faces = 0;
                n++;
            }
            out[ n ].scale[ 0 ] = 2;
            out[ n ].scale[ 1 ] = 9;
            out[ n ].scale[ 2 ] = 2;
            out[ n ].offset[ 0 ] = lx;
            out[ n ].offset[ 1 ] = 6;
            out[ n ].offset[ 2 ] = 1;
            out[ n ].skip_faces = 0;
            n++;
        }
    }
    return n;
}

int fence_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] ) {
    // A connected segment spanning z: the merged z rails put the fence's
    // long profile on the iso RIGHT face so a held fence points away
    // rather than lying flat across the hand. Each rail is split where it
    // crosses the post — icon boxes share one depth and later boxes draw
    // nearer — so emitting back halves, post, front halves puts the rails
    // on top of the post's near face while the far ends tuck behind it.
    // The middle segment sits inside the post's x footprint and is never
    // visible, so it isn't emitted.
    BlockBox conn[ FENCE_MAX_BOXES ];
    fence_boxes( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z, conn );
    const int z1 = conn[ 0 ].offset[ 2 ] + conn[ 0 ].scale[ 2 ]; // post z-max
    int n = 0;
    for ( int i = 1; i <= 2; i++ ) { // rail halves behind the post
        BlockBox b = conn[ i ];
        b.scale[ 2 ] = conn[ 0 ].offset[ 2 ] - b.offset[ 2 ];
        out[ n++ ] = b;
    }
    out[ n++ ] = conn[ 0 ];
    for ( int i = 1; i <= 2; i++ ) { // rail halves in front of the post
        BlockBox b = conn[ i ];
        b.scale[ 2 ] += b.offset[ 2 ] - z1;
        b.offset[ 2 ] = z1;
        out[ n++ ] = b;
    }
    return n;
}

int fence_gate_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] ) {
    // The closed leaf yawed 90 to span z, putting the leaf profile on the
    // iso RIGHT face like the fence — and the same painter's-order trick:
    // the rails arrive pre-split where they cross the upright (the world
    // model splits them so their z faces aren't coplanar with the
    // upright's), so the halves behind emit before it and the halves in
    // front after. The posts already bracket the leaf: the far (z<2) post
    // emits first so the leaf reads over it, the near post last so it
    // covers the rail end cap inside it.
    BlockBox leaf[ FENCE_GATE_MAX_BOXES ];
    const int n_leaf = fence_gate_boxes( false, leaf ); // [0,1] posts (far, near x), [2..n-2] rail segments, [n-1] upright
    const BlockBox &upright = leaf[ n_leaf - 1 ];
    const int u0 = upright.offset[ 0 ];
    const int u1 = u0 + upright.scale[ 0 ];
    int n = 0;
    out[ n++ ] = leaf[ 0 ]; // far post — ROTATE_90 sends x 0..2 to z 0..2
    for ( int i = 2; i < n_leaf - 1; i++ ) { // rail halves behind the upright
        if ( leaf[ i ].offset[ 0 ] + leaf[ i ].scale[ 0 ] <= u0 ) {
            out[ n++ ] = leaf[ i ];
        }
    }
    out[ n++ ] = upright;
    for ( int i = 2; i < n_leaf - 1; i++ ) { // rail halves in front of it
        if ( leaf[ i ].offset[ 0 ] >= u1 ) {
            out[ n++ ] = leaf[ i ];
        }
    }
    out[ n++ ] = leaf[ 1 ]; // near post — x 14..16 to z 14..16
    for ( int i = 0; i < n; i++ ) {
        block_rotate_box( BLOCK_ROTATE_90, &out[ i ] );
    }
    return n;
}

int wall_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] ) {
    // A connected z segment with a raised post (WALL_ABOVE_OCCUPIED forces
    // the post on so the icon doesn't read as a flat slab): the -z arm half
    // behind the post emits first and the +z half last — the same
    // back-to-front painter's order fence_icon_boxes uses.
    BlockBox conn[ FENCE_MAX_BOXES ];
    wall_boxes( FENCE_CONNECT_POS_Z | FENCE_CONNECT_NEG_Z | WALL_ABOVE_OCCUPIED, conn );
    out[ 0 ] = conn[ 2 ]; // -z arm half
    out[ 1 ] = conn[ 0 ]; // post
    out[ 2 ] = conn[ 1 ]; // +z arm half
    return 3;
}

unsigned char fence_gate_toggle_rotation( unsigned char rotation, unsigned char player_yaw_rot ) {
    if ( rotation & BLOCK_ROTATE_GATE_OPEN ) {
        return static_cast<unsigned char>( rotation & ~BLOCK_ROTATE_GATE_OPEN );
    }
    unsigned char facing = rotation & 3;
    if ( ( player_yaw_rot & 1 ) == ( facing & 1 ) ) {
        facing = static_cast<unsigned char>( player_yaw_rot & 3 );
    }
    return static_cast<unsigned char>( facing | BLOCK_ROTATE_GATE_OPEN );
}

// MC's getStairsShape. Left of facing d is (d+3)&3, right is (d+1)&3 (the
// 0=-z/1=+x/2=+z/3=-x direction indexing). The suppression probes keep a
// continuous run straight: an outer corner doesn't form when the cell on
// the side opposite the merge is another same-facing stair, an inner one
// doesn't form when the cell on the merge's own side is (the corner then
// belongs to that neighbor instead).
StairShape stairs_shape_derive( unsigned char rotation, const int stair_rots[ 4 ] ) {
    const int facing = rotation & 3;
    const int half = rotation & BLOCK_ROTATE_STAIRS_TOP;
    const int left = ( facing + 3 ) & 3;
    const int front_rot = stair_rots[ facing ];
    if ( front_rot >= 0 && ( front_rot & BLOCK_ROTATE_STAIRS_TOP ) == half ) {
        const int f2 = front_rot & 3;
        const int third = stair_rots[ ( f2 + 2 ) & 3 ];
        const bool third_same = third >= 0 && ( third & 3 ) == facing && ( third & BLOCK_ROTATE_STAIRS_TOP ) == half;
        if ( f2 != facing && f2 != ( ( facing + 2 ) & 3 ) && !third_same ) {
            return f2 == left ? STAIRS_OUTER_LEFT : STAIRS_OUTER_RIGHT;
        }
    }
    const int back_rot = stair_rots[ ( facing + 2 ) & 3 ];
    if ( back_rot >= 0 && ( back_rot & BLOCK_ROTATE_STAIRS_TOP ) == half ) {
        const int b2 = back_rot & 3;
        // Suppression probe on the merge side (MC: pos + back stair facing).
        const int third = stair_rots[ b2 ];
        const bool third_same = third >= 0 && ( third & 3 ) == facing && ( third & BLOCK_ROTATE_STAIRS_TOP ) == half;
        if ( b2 != facing && b2 != ( ( facing + 2 ) & 3 ) && !third_same ) {
            return b2 == left ? STAIRS_INNER_LEFT : STAIRS_INNER_RIGHT;
        }
    }
    return STAIRS_STRAIGHT;
}

// Definition space at rotation 0: the stair descends from the -z edge, so
// the full-height step sits at z 0..8. Bottom-half stairs: slab y 0..8,
// steps y 8..16; top-half stairs mirror it. The step boxes' face coplanar
// with the slab surface is skipped (it would z-fight / draw dark interior
// quads); the inner corner's second octet also skips its -z seam face
// against the main step strip.
int stairs_boxes( StairShape shape, bool top_half, BlockBox out[ STAIRS_MAX_BOXES ] ) {
    const signed char slab_y = top_half ? 8 : 0;
    const signed char step_y = top_half ? 0 : 8;
    const unsigned char skip_slab_face = static_cast<unsigned char>( 1u << ( top_half ? FACE_TOP : FACE_BOTTOM ) );
    int n = 0;
    out[ n ].scale[ 0 ] = 16;
    out[ n ].scale[ 1 ] = 8;
    out[ n ].scale[ 2 ] = 16;
    out[ n ].offset[ 0 ] = 0;
    out[ n ].offset[ 1 ] = slab_y;
    out[ n ].offset[ 2 ] = 0;
    out[ n ].skip_faces = 0;
    n++;
    if ( shape == STAIRS_OUTER_LEFT || shape == STAIRS_OUTER_RIGHT ) {
        // Outer corner: the step shrinks to the octet at the (facing,
        // merge-side) corner — -x or +x at the -z edge.
        const signed char ox = shape == STAIRS_OUTER_LEFT ? 0 : 8;
        out[ n ].scale[ 0 ] = 8;
        out[ n ].scale[ 1 ] = 8;
        out[ n ].scale[ 2 ] = 8;
        out[ n ].offset[ 0 ] = ox;
        out[ n ].offset[ 1 ] = step_y;
        out[ n ].offset[ 2 ] = 0;
        out[ n ].skip_faces = skip_slab_face;
        n++;
    } else {
        // Straight and inner share the full-width step strip at -z.
        out[ n ].scale[ 0 ] = 16;
        out[ n ].scale[ 1 ] = 8;
        out[ n ].scale[ 2 ] = 8;
        out[ n ].offset[ 0 ] = 0;
        out[ n ].offset[ 1 ] = step_y;
        out[ n ].offset[ 2 ] = 0;
        out[ n ].skip_faces = skip_slab_face;
        n++;
        if ( shape == STAIRS_INNER_LEFT || shape == STAIRS_INNER_RIGHT ) {
            // Inner corner: extra octet at the (back, merge-side) corner.
            const signed char ox = shape == STAIRS_INNER_LEFT ? 0 : 8;
            out[ n ].scale[ 0 ] = 8;
            out[ n ].scale[ 1 ] = 8;
            out[ n ].scale[ 2 ] = 8;
            out[ n ].offset[ 0 ] = ox;
            out[ n ].offset[ 1 ] = step_y;
            out[ n ].offset[ 2 ] = 8;
            out[ n ].skip_faces = skip_slab_face | ( 1u << FACE_BACK );
            n++;
        }
    }
    return n;
}

int stairs_collision_boxes( unsigned char rotation, const int stair_rots[ 4 ], BlockBox out[ STAIRS_MAX_BOXES ] ) {
    const int n = stairs_boxes( stairs_shape_derive( rotation, stair_rots ), ( rotation & BLOCK_ROTATE_STAIRS_TOP ) != 0, out );
    const unsigned char yaw = rotation & 3;
    for ( int i = 0; i < n; i++ ) {
        block_rotate_box( yaw, &out[ i ] );
    }
    return n;
}

int stairs_icon_boxes( BlockBox out[ STAIRS_MAX_BOXES ] ) {
    const int n = stairs_boxes( STAIRS_STRAIGHT, false, out );
    for ( int i = 0; i < n; i++ ) {
        block_rotate_box( BLOCK_ROTATE_270, &out[ i ] );
    }
    return n;
}

int button_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] ) {
    // MC's button_inventory model: the plate's def box sits against the
    // mount face, but the item shows a small centered button.
    out[ 0 ].scale[ 0 ] = 6;
    out[ 0 ].scale[ 1 ] = 4;
    out[ 0 ].scale[ 2 ] = 4;
    out[ 0 ].offset[ 0 ] = 5;
    out[ 0 ].offset[ 1 ] = 6;
    out[ 0 ].offset[ 2 ] = 6;
    out[ 0 ].skip_faces = 0;
    return 1;
}

int standing_sign_boxes( BlockBox out[ SIGN_MAX_BOXES ] ) {
    // Board plate: same 16x9x2 slab the wall sign mounts, parked at the top
    // of the cell (y 7..15).
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 9;
    out[ 0 ].scale[ 2 ] = 2;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 7;
    out[ 0 ].offset[ 2 ] = 7;
    out[ 0 ].skip_faces = 0;
    // Post: 2-wide column under the board's middle (x/z 7..8). Top and
    // bottom caps are coplanar with the board's bottom quad and the
    // supporting block's top face respectively — both skipped.
    out[ 1 ].scale[ 0 ] = 2;
    out[ 1 ].scale[ 1 ] = 7;
    out[ 1 ].scale[ 2 ] = 2;
    out[ 1 ].offset[ 0 ] = 7;
    out[ 1 ].offset[ 1 ] = 0;
    out[ 1 ].offset[ 2 ] = 7;
    out[ 1 ].skip_faces = ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM );
    return 2;
}

int hanging_sign_boxes( BlockBox out[ SIGN_MAX_BOXES ] ) {
    // Board plate: the same 16x9x2 slab, parked at the bottom of the cell
    // (y 0..8 — the sign hangs off the block above).
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 9;
    out[ 0 ].scale[ 2 ] = 2;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 7;
    out[ 0 ].skip_faces = 0;
    // Two chain strands from the board's top edge to the support's bottom
    // face (x 1..4 and 12..15). Top cap is coplanar with the support,
    // bottom cap with the board's top quad — both skipped.
    for ( int i = 1; i <= 2; i++ ) {
        out[ i ].scale[ 0 ] = 3;
        out[ i ].scale[ 1 ] = 7;
        out[ i ].scale[ 2 ] = 3;
        out[ i ].offset[ 0 ] = i == 1 ? 1 : 12;
        out[ i ].offset[ 1 ] = 9;
        out[ i ].offset[ 2 ] = 6;
        out[ i ].skip_faces = ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM );
    }
    return 3;
}

int lantern_boxes( BlockBox out[ LANTERN_MAX_BOXES ] ) {
    // Body: 6x7x6 on the cell floor; bottom cap coplanar with the support.
    out[ 0 ].scale[ 0 ] = 6;
    out[ 0 ].scale[ 1 ] = 7;
    out[ 0 ].scale[ 2 ] = 6;
    out[ 0 ].offset[ 0 ] = 5;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 5;
    // Bottom cap is culled only when the support's top face covers it —
    // through glass the underside must draw (emit-time check).
    out[ 0 ].skip_faces = 0;
    // Lid: 4x2x4 on the body's top; bottom cap buried in the body's top
    // quad.
    out[ 1 ].scale[ 0 ] = 4;
    out[ 1 ].scale[ 1 ] = 2;
    out[ 1 ].scale[ 2 ] = 4;
    out[ 1 ].offset[ 0 ] = 6;
    out[ 1 ].offset[ 1 ] = 7;
    out[ 1 ].offset[ 2 ] = 6;
    out[ 1 ].skip_faces = 1u << FACE_BOTTOM;
    // MC's third element — the bail handle's pair of 3x2 quads crossing
    // at 45 degrees — is emitted separately as a diagonal cross on the
    // Flowers channel (block_mesh_emit.cpp), not from this list.
    return 2;
}

int lantern_pick_boxes( BlockBox out[ LANTERN_MAX_BOXES ] ) {
    // The selection/raycast model: body plus the union of lid and bail.
    // The bail's crossed quads span ~4px on the diagonal — the top box
    // covers y 7..11 rather than just the lid's 7..9.
    lantern_boxes( out );
    out[ 1 ].scale[ 1 ] = 4;
    out[ 1 ].skip_faces = 0;
    return 2;
}

int lightning_rod_boxes( BlockBox out[ ROD_MAX_BOXES ] ) {
    // Shaft: 2x12 column; top cap buried in the head's bottom quad, bottom
    // cap coplanar with the support.
    out[ 0 ].scale[ 0 ] = 2;
    out[ 0 ].scale[ 1 ] = 12;
    out[ 0 ].scale[ 2 ] = 2;
    out[ 0 ].offset[ 0 ] = 7;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 7;
    // Top cap buried in the head's bottom quad; the bottom cap is culled
    // only when the support's top face covers it — through glass the
    // underside must draw (emit-time check).
    out[ 0 ].skip_faces = 1u << FACE_TOP;
    // Head: the 4x4x4 cap on the shaft's top (y 12..16).
    out[ 1 ].scale[ 0 ] = 4;
    out[ 1 ].scale[ 1 ] = 4;
    out[ 1 ].scale[ 2 ] = 4;
    out[ 1 ].offset[ 0 ] = 6;
    out[ 1 ].offset[ 1 ] = 12;
    out[ 1 ].offset[ 2 ] = 6;
    out[ 1 ].skip_faces = 0;
    return 2;
}

int end_rod_boxes( BlockBox out[ ROD_MAX_BOXES ] ) {
    // Bulb: the 4x4x4 glowing base (y 0..4). Its top face draws — the
    // ring around the shaft's footprint is visible.
    out[ 0 ].scale[ 0 ] = 4;
    out[ 0 ].scale[ 1 ] = 4;
    out[ 0 ].scale[ 2 ] = 4;
    out[ 0 ].offset[ 0 ] = 6;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 6;
    out[ 0 ].skip_faces = 0;
    // Shaft: 2x12 column on the bulb (y 4..16); the bottom cap is
    // coplanar with the bulb's top face and inside it.
    out[ 1 ].scale[ 0 ] = 2;
    out[ 1 ].scale[ 1 ] = 12;
    out[ 1 ].scale[ 2 ] = 2;
    out[ 1 ].offset[ 0 ] = 7;
    out[ 1 ].offset[ 1 ] = 4;
    out[ 1 ].offset[ 2 ] = 7;
    out[ 1 ].skip_faces = 1u << FACE_BOTTOM;
    return 2;
}

int dragon_egg_boxes( BlockBox out[ DRAGON_EGG_MAX_BOXES ] ) {
    // Centred horizontal slices in scale-x/y/z + offset-x/y/z order. The
    // widths/heights match Minecraft's classic eight-tier renderer: a small
    // foot, a fast lower swell to the 14px equator, then a gradual taper.
    static const signed char boxes[ DRAGON_EGG_MAX_BOXES ][ 6 ] = {
        { 6, 1, 6, 5, 0, 5 },
        { 12, 2, 12, 2, 1, 2 },
        { 14, 5, 14, 1, 3, 1 },
        { 12, 3, 12, 2, 8, 2 },
        { 10, 2, 10, 3, 11, 3 },
        { 8, 1, 8, 4, 13, 4 },
        { 6, 1, 6, 5, 14, 5 },
        { 4, 1, 4, 6, 15, 6 },
    };
    for ( int i = 0; i < DRAGON_EGG_MAX_BOXES; i++ ) {
        for ( int axis = 0; axis < 3; axis++ ) {
            out[ i ].scale[ axis ] = boxes[ i ][ axis ];
            out[ i ].offset[ axis ] = boxes[ i ][ 3 + axis ];
        }
        out[ i ].skip_faces = 0;
    }
    return DRAGON_EGG_MAX_BOXES;
}

int end_portal_frame_boxes( bool has_eye, BlockBox out[ END_PORTAL_FRAME_MAX_BOXES ] ) {
    // Base: full footprint, 13px tall — the frame's side tile samples rows
    // 3..16 at emit time so the stone backing rows stay off the frame.
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 13;
    out[ 0 ].scale[ 2 ] = 16;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 0;
    out[ 0 ].skip_faces = 0;
    if ( !has_eye ) {
        return 1;
    }
    // Eye: an 8x3x8 cube centred on the base's top (y 13..16). Its bottom
    // cap is coplanar with the base top and inside it.
    out[ 1 ].scale[ 0 ] = 8;
    out[ 1 ].scale[ 1 ] = 3;
    out[ 1 ].scale[ 2 ] = 8;
    out[ 1 ].offset[ 0 ] = 4;
    out[ 1 ].offset[ 1 ] = 13;
    out[ 1 ].offset[ 2 ] = 4;
    out[ 1 ].skip_faces = 1u << FACE_BOTTOM;
    return 2;
}

int anvil_boxes( BlockBox out[ ANVIL_MAX_BOXES ] ) {
    // Base plate: 12x4x12 centred on the cell floor.
    out[ 0 ].scale[ 0 ] = 12;
    out[ 0 ].scale[ 1 ] = 4;
    out[ 0 ].scale[ 2 ] = 12;
    out[ 0 ].offset[ 0 ] = 2;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 2;
    // Bottom cap is coplanar with the support's top face — culled at emit
    // time only against an opaque support (through glass it draws).
    out[ 0 ].skip_faces = 0;
    // Foot: the 8x1x10 step on the base plate; bottom cap buried in the
    // base's top quad.
    out[ 1 ].scale[ 0 ] = 8;
    out[ 1 ].scale[ 1 ] = 1;
    out[ 1 ].scale[ 2 ] = 10;
    out[ 1 ].offset[ 0 ] = 4;
    out[ 1 ].offset[ 1 ] = 4;
    out[ 1 ].offset[ 2 ] = 3;
    out[ 1 ].skip_faces = 1u << FACE_BOTTOM;
    // Waist: the 4x5x8 column between foot and top slab; both caps buried.
    out[ 2 ].scale[ 0 ] = 4;
    out[ 2 ].scale[ 1 ] = 5;
    out[ 2 ].scale[ 2 ] = 8;
    out[ 2 ].offset[ 0 ] = 6;
    out[ 2 ].offset[ 1 ] = 5;
    out[ 2 ].offset[ 2 ] = 4;
    out[ 2 ].skip_faces = ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM );
    // Top slab: 10 wide along x, the full 16 along z (y 10..16) — the
    // anvil_top tile's content strip runs the tile's full v height, so
    // position-based sampling lays the stripe along the slab's long axis.
    out[ 3 ].scale[ 0 ] = 10;
    out[ 3 ].scale[ 1 ] = 6;
    out[ 3 ].scale[ 2 ] = 16;
    out[ 3 ].offset[ 0 ] = 3;
    out[ 3 ].offset[ 1 ] = 10;
    out[ 3 ].offset[ 2 ] = 0;
    out[ 3 ].skip_faces = 0;
    return 4;
}

int anvil_world_boxes( unsigned char yaw, BlockBox out[ ANVIL_MAX_BOXES ] ) {
    const int n = anvil_boxes( out );
    for ( int i = 0; i < n; i++ ) {
        block_rotate_box( yaw, &out[ i ] );
    }
    return n;
}

int cauldron_boxes( BlockID id, BlockBox out[ CAULDRON_MAX_BOXES ] ) {
    // Floor plate (y 0..4). Its four vertical faces are coplanar with the
    // lower wall faces, so only the underside and inner floor draw.
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 4;
    out[ 0 ].scale[ 2 ] = 16;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 0;
    out[ 0 ].skip_faces = ( 1u << FACE_RIGHT ) | ( 1u << FACE_FRONT ) | ( 1u << FACE_LEFT ) | ( 1u << FACE_BACK );
    // West and east walls span the full z extent; the back/front walls fill
    // the 12px between them, so no wall volumes overlap. Wall bottom caps
    // are coplanar with the floor plate's underside.
    const signed char wall_scale[ 4 ][ 3 ] = {
        { 2, 16, 16 },
        { 2, 16, 16 },
        { 12, 16, 2 },
        { 12, 16, 2 },
    };
    const signed char wall_offset[ 4 ][ 3 ] = {
        { 0, 0, 0 },
        { 14, 0, 0 },
        { 2, 0, 0 },
        { 2, 0, 14 },
    };
    for ( int i = 0; i < 4; i++ ) {
        for ( int a = 0; a < 3; a++ ) {
            out[ i + 1 ].scale[ a ] = wall_scale[ i ][ a ];
            out[ i + 1 ].offset[ a ] = wall_offset[ i ][ a ];
        }
        out[ i + 1 ].skip_faces = 1u << FACE_BOTTOM;
    }
    if ( id != WATER_CAULDRON && id != LAVA_CAULDRON ) {
        return CAULDRON_COLLISION_BOXES;
    }
    // One bucket fills the cauldron: a thin fluid plate whose top surface
    // sits at y=13, three pixels below the rim.
    out[ 5 ].scale[ 0 ] = 12;
    out[ 5 ].scale[ 1 ] = 1;
    out[ 5 ].scale[ 2 ] = 12;
    out[ 5 ].offset[ 0 ] = 2;
    out[ 5 ].offset[ 1 ] = 12;
    out[ 5 ].offset[ 2 ] = 2;
    out[ 5 ].skip_faces = 0;
    return CAULDRON_MAX_BOXES;
}

int campfire_boxes( BlockBox out[ CAMPFIRE_MAX_BOXES ] ) {
    // The two low logs running along z (y 0..4): west at x 1-5, east at
    // x 11-15. Their end caps are boundary faces — culled at emit time
    // only against a covering neighbor (Java's cullface), like the y=0
    // undersides.
    static const signed char log_off[ 2 ] = { 1, 11 };
    for ( int i = 0; i < 2; i++ ) {
        out[ i ].scale[ 0 ] = 4;
        out[ i ].scale[ 1 ] = 4;
        out[ i ].scale[ 2 ] = 16;
        out[ i ].offset[ 0 ] = log_off[ i ];
        out[ i ].offset[ 1 ] = 0;
        out[ i ].offset[ 2 ] = 0;
        out[ i ].skip_faces = 0;
    }
    // The two x-logs stacked on top (y 3..7): back at z 1-5, front at
    // z 11-15 — the crisscross MC gives a campfire.
    for ( int i = 0; i < 2; i++ ) {
        out[ 2 + i ].scale[ 0 ] = 16;
        out[ 2 + i ].scale[ 1 ] = 4;
        out[ 2 + i ].scale[ 2 ] = 4;
        out[ 2 + i ].offset[ 0 ] = 0;
        out[ 2 + i ].offset[ 1 ] = 3;
        out[ 2 + i ].offset[ 2 ] = log_off[ i ];
        out[ 2 + i ].skip_faces = 0;
    }
    // The coal bed plate: 6x1x16 between the z-logs, top at y=1. Its x
    // faces are coplanar with the z-logs' inner faces — skip them.
    out[ 4 ].scale[ 0 ] = 6;
    out[ 4 ].scale[ 1 ] = 1;
    out[ 4 ].scale[ 2 ] = 16;
    out[ 4 ].offset[ 0 ] = 5;
    out[ 4 ].offset[ 1 ] = 0;
    out[ 4 ].offset[ 2 ] = 0;
    out[ 4 ].skip_faces = ( 1u << FACE_LEFT ) | ( 1u << FACE_RIGHT );
    // MC's flames — two quads crossed on the diagonals, y 1..17 — are
    // emitted separately on the Flowers channel (block_mesh_emit.cpp).
    return CAMPFIRE_MAX_BOXES;
}

int campfire_icon_boxes( BlockBox out[ CAMPFIRE_ICON_BOXES ] ) {
    const int n = campfire_boxes( out );
    // The sixth box is icon-only: an axis plate through the ring's
    // middle carrying the flame tile, standing in for the world model's
    // crossed quads so the iso icon reads as a lit campfire.
    out[ n ].scale[ 0 ] = 16;
    out[ n ].scale[ 1 ] = 15;
    out[ n ].scale[ 2 ] = 1;
    out[ n ].offset[ 0 ] = 0;
    out[ n ].offset[ 1 ] = 1;
    out[ n ].offset[ 2 ] = 7;
    out[ n ].skip_faces = 0;
    return CAMPFIRE_ICON_BOXES;
}

// Lever model, in the mount's own pixel space. rotation 0-3 return the
// canonical wall model — the base plate against the -z wall, the stick
// poking out +z — for the mesher's face_shift / pick-time block_rotate_box
// to yaw; LEVER_ROT_* return world-baked floor/ceiling models (face_shift
// >= 4 is a shader no-op). powered throws the stick: on a wall it rides up
// the base plate, on a floor/ceiling it shifts 4px along the base's long
// axis. Box 0 is the base, box 1 the stick.
int lever_boxes( unsigned char rotation, bool powered, BlockBox out[ LEVER_MAX_BOXES ] ) {
    if ( rotation < LEVER_ROT_FLOOR ) {
        // Base plate on the wall (z 0..3); its -z quad (FACE_BACK — the
        // mesh label for the -z face, not needs.front's mount direction)
        // is buried in the support — culled at emit time, only when the
        // support's facing side is opaque so the back renders through
        // glass. The stick's -z end seats inside the plate.
        out[ 0 ].scale[ 0 ] = 8;
        out[ 0 ].scale[ 1 ] = 8;
        out[ 0 ].scale[ 2 ] = 3;
        out[ 0 ].offset[ 0 ] = 4;
        out[ 0 ].offset[ 1 ] = 4;
        out[ 0 ].offset[ 2 ] = 0;
        out[ 0 ].skip_faces = 0;
        // Stick along +z (z 2..10): unpowered low on the plate (y 5..7),
        // powered high (y 9..11) — the up/down throw of a wall lever.
        out[ 1 ].scale[ 0 ] = 2;
        out[ 1 ].scale[ 1 ] = 2;
        out[ 1 ].scale[ 2 ] = 8;
        out[ 1 ].offset[ 0 ] = 7;
        out[ 1 ].offset[ 1 ] = powered ? 9 : 5;
        out[ 1 ].offset[ 2 ] = 2;
        out[ 1 ].skip_faces = 1u << FACE_BACK;
        return LEVER_MAX_BOXES;
    }
    // Floor/ceiling models, world-baked. The base is an 8x3 plate running
    // 10px along the throw axis (z for 4/5, x for 6/7); the stick stands
    // on it (floor) or hangs off it (ceiling) and throws 4px along the
    // axis. The plate's mount-side quad (bottom on a floor, top on a
    // ceiling) is culled at emit time only against an opaque support;
    // the stick's buried cap sits inside the plate and always skips.
    const bool ceiling = rotation == LEVER_ROT_CEILING || rotation == LEVER_ROT_CEILING_X;
    const bool x_axis = rotation >= LEVER_ROT_FLOOR_X;
    const signed char base_y = ceiling ? 13 : 0;
    const signed char stick_y = ceiling ? 4 : 3;
    const unsigned char buried = 1u << ( ceiling ? FACE_TOP : FACE_BOTTOM );
    const signed char throw_lo = 5, throw_hi = 9;
    out[ 0 ].scale[ 0 ] = x_axis ? 10 : 8;
    out[ 0 ].scale[ 1 ] = 3;
    out[ 0 ].scale[ 2 ] = x_axis ? 8 : 10;
    out[ 0 ].offset[ 0 ] = x_axis ? 3 : 4;
    out[ 0 ].offset[ 1 ] = base_y;
    out[ 0 ].offset[ 2 ] = x_axis ? 4 : 3;
    out[ 0 ].skip_faces = 0;
    out[ 1 ].scale[ 0 ] = 2;
    out[ 1 ].scale[ 1 ] = 9;
    out[ 1 ].scale[ 2 ] = 2;
    out[ 1 ].offset[ 0 ] = x_axis ? ( powered ? throw_hi : throw_lo ) : 7;
    out[ 1 ].offset[ 1 ] = stick_y;
    out[ 1 ].offset[ 2 ] = x_axis ? 7 : ( powered ? throw_hi : throw_lo );
    out[ 1 ].skip_faces = buried;
    return LEVER_MAX_BOXES;
}

// Hopper model, in the facing's own pixel space: the bowl floor and four
// walls on top, the middle funnel section below, and the spout. rotation
// 0-3 return the canonical side-facing model — the spout poking out +z —
// for the mesher's face_shift / pick-time block_rotate_box to yaw like
// signs; PISTON_ROTATE_DOWN returns the world-baked down model (face_shift
// >= 4 is a no-op). The bowl floor's top face is the hopper_inside tile,
// the wall rims hopper_top, everything else hopper_outside
// (hopper_box_faces).
int hopper_boxes( unsigned char rotation, BlockBox out[ HOPPER_MAX_BOXES ] ) {
    // Bowl floor (y 10..11): the visible interior bottom.
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 1;
    out[ 0 ].scale[ 2 ] = 16;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 10;
    out[ 0 ].offset[ 2 ] = 0;
    out[ 0 ].skip_faces = 0;
    // The four 2px bowl walls (y 11..16): west/east span the full z extent,
    // north/south fill the 12px between them, so no wall volumes overlap.
    // The wall bottoms are coplanar with the floor's top quad — skipped.
    const signed char wall_scale[ 4 ][ 3 ] = {
        { 2, 5, 16 },
        { 2, 5, 16 },
        { 12, 5, 2 },
        { 12, 5, 2 },
    };
    const signed char wall_offset[ 4 ][ 3 ] = {
        { 0, 11, 0 },
        { 14, 11, 0 },
        { 2, 11, 0 },
        { 2, 11, 14 },
    };
    for ( int i = 0; i < 4; i++ ) {
        for ( int a = 0; a < 3; a++ ) {
            out[ i + 1 ].scale[ a ] = wall_scale[ i ][ a ];
            out[ i + 1 ].offset[ a ] = wall_offset[ i ][ a ];
        }
        out[ i + 1 ].skip_faces = 1u << FACE_BOTTOM;
    }
    // Middle funnel section (y 4..10): its top cap is buried under the
    // bowl floor — skipped.
    out[ 5 ].scale[ 0 ] = 8;
    out[ 5 ].scale[ 1 ] = 6;
    out[ 5 ].scale[ 2 ] = 8;
    out[ 5 ].offset[ 0 ] = 4;
    out[ 5 ].offset[ 1 ] = 4;
    out[ 5 ].offset[ 2 ] = 4;
    out[ 5 ].skip_faces = 1u << FACE_TOP;
    if ( rotation >= 4 ) {
        // Down-facing spout (y 0..4 under the funnel): its top cap is
        // buried in the funnel's bottom face — skipped.
        out[ 6 ].scale[ 0 ] = 4;
        out[ 6 ].scale[ 1 ] = 4;
        out[ 6 ].scale[ 2 ] = 4;
        out[ 6 ].offset[ 0 ] = 6;
        out[ 6 ].offset[ 1 ] = 0;
        out[ 6 ].offset[ 2 ] = 6;
        out[ 6 ].skip_faces = 1u << FACE_TOP;
    } else {
        // Side-facing spout (y 4..8, poking out +z to the cell edge): its
        // -z cap is buried in the funnel's +z face — skipped.
        out[ 6 ].scale[ 0 ] = 4;
        out[ 6 ].scale[ 1 ] = 4;
        out[ 6 ].scale[ 2 ] = 4;
        out[ 6 ].offset[ 0 ] = 6;
        out[ 6 ].offset[ 1 ] = 4;
        out[ 6 ].offset[ 2 ] = 12;
        out[ 6 ].skip_faces = 1u << FACE_BACK;
    }
    return HOPPER_MAX_BOXES;
}

int hopper_pick_boxes( unsigned char rotation, BlockBox out[ HOPPER_MAX_BOXES ] ) {
    const int n = hopper_boxes( rotation, out );
    if ( rotation < 4 ) {
        // The side-facing model is def-space — yaw it to world space like
        // the mesher does with face_shift (the down model is world-baked).
        for ( int i = 0; i < n; i++ ) {
            block_rotate_box( rotation, &out[ i ] );
        }
    }
    return n;
}

int hopper_outline_boxes( unsigned char rotation, BlockBox out[ HOPPER_OUTLINE_BOXES ] ) {
    // One box for the whole bowl top (floor + walls, y 10..16), the
    // funnel middle, and the spout — reusing the rendered model's last
    // two boxes so the wireframe doesn't show the wall seams.
    BlockBox model[ HOPPER_MAX_BOXES ];
    hopper_boxes( rotation, model );
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 6;
    out[ 0 ].scale[ 2 ] = 16;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 10;
    out[ 0 ].offset[ 2 ] = 0;
    out[ 0 ].skip_faces = 0;
    out[ 1 ] = model[ 5 ];
    out[ 2 ] = model[ 6 ];
    if ( rotation < 4 ) {
        for ( int i = 0; i < HOPPER_OUTLINE_BOXES; i++ ) {
            block_rotate_box( rotation, &out[ i ] );
        }
    }
    return HOPPER_OUTLINE_BOXES;
}

int hopper_icon_boxes( BlockBox out[ HOPPER_MAX_BOXES ] ) {
    // The down-facing model reads as a hopper in the iso slot.
    return hopper_boxes( PISTON_ROTATE_DOWN, out );
}

int lever_pick_boxes( unsigned char rotation, bool powered, BlockBox out[ LEVER_MAX_BOXES ] ) {
    const int n = lever_boxes( rotation, powered, out );
    if ( rotation < LEVER_ROT_FLOOR ) {
        // Wall model is def-space — yaw it to world space like the mesher
        // does with face_shift.
        for ( int i = 0; i < n; i++ ) {
            block_rotate_box( rotation, &out[ i ] );
        }
    }
    return n;
}

int lever_icon_boxes( BlockBox out[ LEVER_MAX_BOXES ] ) {
    // The floor model, stick unthrown — reads as a lever in the iso slot.
    return lever_boxes( LEVER_ROT_FLOOR, false, out );
}

int scaffolding_boxes( unsigned nmask, BlockBox out[ SCAFFOLDING_MAX_BOXES ] ) {
    // Platform plate: 16x2x16 at the cell top (y 14..16). Lateral faces
    // buried against a scaffold neighbor's mirrored plate (or an opaque
    // neighbor's covering face) are skipped — the plates would otherwise
    // sit coplanar and z-fight.
    const unsigned lateral = nmask & ( ( 1u << FACE_RIGHT ) | ( 1u << FACE_FRONT ) | ( 1u << FACE_LEFT ) | ( 1u << FACE_BACK ) );
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 2;
    out[ 0 ].scale[ 2 ] = 16;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 14;
    out[ 0 ].offset[ 2 ] = 0;
    out[ 0 ].skip_faces = static_cast<unsigned char>( lateral );
    // The four 2x16x2 corner legs. Each leg's two boundary faces are
    // coplanar with the mirrored leg of a scaffold (or covered by an
    // opaque) neighbor on that side — skipped. The caps are always
    // buried: the top in the platform plate, the bottom in the base
    // plate or the leg cap of the scaffold cell below.
    static const signed char leg_off[ 4 ][ 2 ] = { { 0, 0 }, { 14, 0 }, { 0, 14 }, { 14, 14 } };
    static const int leg_face[ 4 ][ 2 ] = {
        { FACE_LEFT, FACE_BACK },
        { FACE_RIGHT, FACE_BACK },
        { FACE_LEFT, FACE_FRONT },
        { FACE_RIGHT, FACE_FRONT },
    };
    for ( int l = 0; l < 4; l++ ) {
        BlockBox &leg = out[ 1 + l ];
        leg.scale[ 0 ] = 2;
        leg.scale[ 1 ] = 16;
        leg.scale[ 2 ] = 2;
        leg.offset[ 0 ] = leg_off[ l ][ 0 ];
        leg.offset[ 1 ] = 0;
        leg.offset[ 2 ] = leg_off[ l ][ 1 ];
        leg.skip_faces = static_cast<unsigned char>( ( 1u << FACE_TOP ) | ( 1u << FACE_BOTTOM ) |
                                                    ( nmask & ( ( 1u << leg_face[ l ][ 0 ] ) | ( 1u << leg_face[ l ][ 1 ] ) ) ) );
    }
    int n = 5;
    if ( ( nmask & ( 1u << FACE_BOTTOM ) ) == 0 ) {
        // Bottom lattice plate — drawn only where the frame doesn't
        // continue below and no support face covers it: freestanding
        // cells and the exposed underside of horizontal arms.
        out[ n ].scale[ 0 ] = 16;
        out[ n ].scale[ 1 ] = 2;
        out[ n ].scale[ 2 ] = 16;
        out[ n ].offset[ 0 ] = 0;
        out[ n ].offset[ 1 ] = 0;
        out[ n ].offset[ 2 ] = 0;
        out[ n ].skip_faces = static_cast<unsigned char>( lateral );
        n++;
    }
    return n;
}

int scaffolding_pick_boxes( unsigned nmask, bool side_panels, BlockBox out[ SCAFFOLDING_PICK_MAX_BOXES ] ) {
    const int n = scaffolding_boxes( nmask, out );
    if ( !side_panels ) {
        return n;
    }
    // Zero-thickness panels on the four lateral cell faces, in x=0, x=16,
    // z=0, z=16 plane order — ray_traversal maps that order onto its own
    // face names (its FRONT/BACK z labels are opposite the mesh FACE_*
    // table's). Degenerate boxes still slab-test fine: the thin axis
    // contributes an equal entry/exit t and the other two bound the hit
    // to the face square.
    static const signed char panel_off[ SCAFFOLDING_PICK_PANEL_BOXES ][ 3 ] = {
        { 0, 0, 0 },  // x=0 plane
        { 16, 0, 0 }, // x=16 plane
        { 0, 0, 0 },  // z=0 plane
        { 0, 0, 16 }, // z=16 plane
    };
    static const signed char panel_scale[ SCAFFOLDING_PICK_PANEL_BOXES ][ 3 ] = {
        { 0, 16, 16 }, { 0, 16, 16 }, { 16, 16, 0 }, { 16, 16, 0 },
    };
    for ( int i = 0; i < SCAFFOLDING_PICK_PANEL_BOXES; i++ ) {
        BlockBox &panel = out[ n + i ];
        for ( int a = 0; a < 3; a++ ) {
            panel.scale[ a ] = panel_scale[ i ][ a ];
            panel.offset[ a ] = panel_off[ i ][ a ];
        }
        panel.skip_faces = 0;
    }
    return n + SCAFFOLDING_PICK_PANEL_BOXES;
}

int fire_pick_boxes( const Block *block, BlockBox out[ FENCE_MAX_BOXES ] ) {
    // The crossed quads span the full cell; across the fire_0/soul_fire_0
    // flipbook frames the tallest flames end 1px below the cell top, so
    // the drawn flames cover y 0..15px across the whole footprint.
    out[ 0 ].scale[ 0 ] = 16;
    out[ 0 ].scale[ 1 ] = 15;
    out[ 0 ].scale[ 2 ] = 16;
    out[ 0 ].offset[ 0 ] = 0;
    out[ 0 ].offset[ 1 ] = 0;
    out[ 0 ].offset[ 2 ] = 0;
    out[ 0 ].skip_faces = 0;
    return 1;
}

int block_icon_boxes( const Block *block, BlockBox out[ ICON_MAX_BOXES ] ) {
    if ( block->is_stairs ) {
        return stairs_icon_boxes( out );
    }
    if ( block->is_fence ) {
        return fence_icon_boxes( out );
    }
    if ( block->is_fence_gate ) {
        return fence_gate_icon_boxes( out );
    }
    if ( block->is_wall ) {
        return wall_icon_boxes( out );
    }
    if ( block->is_bars ) {
        return bars_icon_boxes( out );
    }
    if ( block->is_chorus_plant ) {
        return chorus_icon_boxes( out );
    }
    if ( block->is_button ) {
        return button_icon_boxes( out );
    }
    if ( block->is_lever ) {
        // Base + stick of the floor model — the iso icon reads as a
        // lever, not a flat mount plate.
        return lever_icon_boxes( out );
    }
    if ( block->is_lightning_rod ) {
        // The real shaft + head pair — the iso icon reads as a rod, not a
        // fat column.
        return lightning_rod_boxes( out );
    }
    if ( block->is_end_rod ) {
        // Bulb + shaft — the iso icon reads as a rod, not a cross sprite.
        return end_rod_boxes( out );
    }
    if ( block->is_dragon_egg ) {
        return dragon_egg_boxes( out );
    }
    if ( block->is_anvil ) {
        // The real four-box model, un-yawed — yawing the icon would desync
        // the top tile's stripe from the slab's long axis.
        return anvil_boxes( out );
    }
    if ( block->is_hopper ) {
        // The real hopper model, down-facing — reads as a hopper in the
        // iso slot — reordered far-to-near (hopper_icon_model_box).
        BlockBox model[ HOPPER_MAX_BOXES ];
        const int n = hopper_icon_boxes( model );
        for ( int i = 0; i < n; i++ ) {
            out[ i ] = model[ hopper_icon_model_box( i ) ];
        }
        return n;
    }
    if ( block->is_cauldron ) {
        // The hollow vessel model — the empty cauldron is the inventory item —
        // reordered far-to-near (cauldron_icon_model_box).
        BlockBox model[ CAULDRON_MAX_BOXES ];
        const int n = cauldron_boxes( block->id, model );
        for ( int i = 0; i < n; i++ ) {
            out[ i ] = model[ cauldron_icon_model_box( block->id, i ) ];
        }
        return n;
    }
    if ( block->is_campfire ) {
        // The log-ring model plus the fire plate — reordered far-to-near
        // (campfire_icon_model_box) for the icon's painter pass.
        BlockBox model[ CAMPFIRE_ICON_BOXES ];
        const int n = campfire_icon_boxes( model );
        for ( int i = 0; i < n; i++ ) {
            out[ i ] = model[ campfire_icon_model_box( i ) ];
        }
        return n;
    }
    if ( block->is_scaffolding ) {
        // Plate + legs — the item is the bare frame; the bottom lattice
        // only exists against a supporting cell, so the icon passes the
        // covered-below bit to drop it. The plate is moved last: icon
        // paths draw in box order, and the back legs' coplanar top caps
        // and side strips must lose to the plate's faces.
        const int n = scaffolding_boxes( 1u << FACE_BOTTOM, out );
        const BlockBox plate = out[ 0 ];
        for ( int i = 1; i < n; i++ ) {
            out[ i - 1 ] = out[ i ];
        }
        out[ n - 1 ] = plate;
        return n;
    }
    if ( block_icon_yaw( block ) != 0 ) {
        // Panes: the def plate yawed 90 — thin in x so the broad face lands
        // on the iso RIGHT like the other thin items (block_icon_yaw).
        for ( int i = 0; i < 3; i++ ) {
            out[ 0 ].scale[ i ] = static_cast<signed char>( i == 0 ? block->scale.x : i == 1 ? block->scale.y : block->scale.z );
            out[ 0 ].offset[ i ] = static_cast<signed char>( i == 0 ? block->offset.x : i == 1 ? block->offset.y : block->offset.z );
        }
        out[ 0 ].skip_faces = 0;
        block_rotate_box( block_icon_yaw( block ), &out[ 0 ] );
        return 1;
    }
    return 0;
}

void block_adjust_coord_based_on_state( const Block *block, const BlockState *blockState, BlockCoords *blockCoord ) {
    // Top-half slab: mirror the bottom-aligned box into the upper half of
    // the cell (the tex_offset window stays — slab sides keep the same band).
    if ( block->is_slab && ( blockState->rotation & BLOCK_ROTATE_SLAB_TOP ) != 0 ) {
        blockCoord->offset_y = 16 - blockCoord->scale_y - blockCoord->offset_y;
    }

    if ( blockState->display_id == REDSTONE_LAMP && blockState->current_redstone_power > 0 ) {
        change_all_textures_to( blockCoord->face, TEX_REDSTONE_LAMP_ON );
    }

    // Powered rails swap their top tile for the lit variant — same
    // mechanism swap as REDSTONE_LAMP, display-id based so it works from
    // every emitter (chunk, debris, items).
    if ( blockState->display_id == POWERED_RAIL && blockState->current_redstone_power > 0 ) {
        blockCoord->face[ FACE_TOP ] = TEX_RAIL_GOLDEN_POWERED;
    }

    // Powered repeaters swap their top tile for the lit variant — the
    // block-def flag covers REPEATER and the display-id delay variants.
    if ( block->is_repeater && blockState->current_redstone_power > 0 ) {
        blockCoord->face[ FACE_TOP ] = TEX_REPEATER_ON;
    }

    REDSTONE_DUST_IF( REDSTONE_WIRE_LINE_1 )
    REDSTONE_DUST_IF( REDSTONE_WIRE_LINE_2 )
    REDSTONE_DUST_IF( REDSTONE_WIRE_CROSS )
    REDSTONE_DUST_IF( REDSTONE_WIRE_DOT )

    REDSTONE_DUST_IF( REDSTONE_WIRE_L_Q1 )
    REDSTONE_DUST_IF( REDSTONE_WIRE_L_Q2 )
    REDSTONE_DUST_IF( REDSTONE_WIRE_L_Q3 )
    REDSTONE_DUST_IF( REDSTONE_WIRE_L_Q4 )

    REDSTONE_DUST_IF( REDSTONE_WIRE_T_F )
    REDSTONE_DUST_IF( REDSTONE_WIRE_T_R )
    REDSTONE_DUST_IF( REDSTONE_WIRE_T_B )
    REDSTONE_DUST_IF( REDSTONE_WIRE_T_L )

    // if ( blockState->display_id == REDSTONE_WIRE_LINE_1 ) {
    //     if ( blockState->current_redstone_power > 0 ) {
    //         change_all_textures_to( blockCoord->face, REDSTONE_WIRE_LINE_1_POWERED );
    //     } else {
    //         change_all_textures_to( blockCoord->face, REDSTONE_WIRE_LINE_1_UNPOWERED );
    //     }
    // }
    // if ( blockState->display_id == REDSTONE_WIRE_LINE_2 ) {
    //     if ( blockState->current_redstone_power > 0 ) {
    //         change_all_textures_to( blockCoord->face, REDSTONE_WIRE_LINE_2_POWERED );
    //     } else {
    //         change_all_textures_to( blockCoord->face, REDSTONE_WIRE_LINE_2_UNPOWERED );
    //     }
    // }
    // if ( blockState->display_id == REDSTONE_WIRE_CROSS ) {
    //     if ( blockState->current_redstone_power > 0 ) {
    //         change_all_textures_to( blockCoord->face, REDSTONE_WIRE_CROSS_POWERED );
    //     } else {
    //         change_all_textures_to( blockCoord->face, REDSTONE_WIRE_CROSS_UNPOWERED );
    //     }
    // }
    if ( blockState->display_id == REDSTONE_TORCH && blockState->current_redstone_power == 0 ) {
        // Switch side faces to the off texture, but keep the top and bottom
        // using their dedicated textures.
        for ( int i = 0; i < NUM_FACES_IN_CUBE; i++ ) {
            if ( i != FACE_TOP && i != FACE_BOTTOM ) {
                blockCoord->face[ i ] = TEX_REDSTONE_TORCH_OFF;
            }
        }
        blockCoord->face[ FACE_TOP ] = TEX_REDSTONE_TORCH_OFF_TOP;
        blockCoord->face[ FACE_BOTTOM ] = TEX_REDSTONE_TORCH_BOTTOM;
    }

    // Pressed activators get thinner: plates squash down, buttons sink into
    // their mount (the unrotated z axis on walls, y on floors/ceilings).
    if ( block->is_pressure_plate && blockState->current_redstone_power > 0 ) {
        blockCoord->scale_y = 1;
    } else if ( block->is_button ) {
        if ( button_vertical_mount( blockState->rotation ) ) {
            short button_scale[ 3 ], button_offset[ 3 ];
            button_vertical_shape( block, blockState->rotation, blockState->current_redstone_power > 0, button_scale, button_offset );
            blockCoord->scale_x = static_cast<signed char>( button_scale[ 0 ] );
            blockCoord->scale_y = static_cast<signed char>( button_scale[ 1 ] );
            blockCoord->scale_z = static_cast<signed char>( button_scale[ 2 ] );
            blockCoord->offset_x = static_cast<signed char>( button_offset[ 0 ] );
            blockCoord->offset_y = static_cast<signed char>( button_offset[ 1 ] );
            blockCoord->offset_z = static_cast<signed char>( button_offset[ 2 ] );
        } else if ( blockState->current_redstone_power > 0 ) {
            blockCoord->scale_z = 1;
        }
    }

    // Eaten cake: each bite (rotation) removes 2px off the +x edge, and the
    // cut face exposed there draws the interior tile instead of the frosted
    // side. The tex_offset window follows the shrink automatically.
    if ( block->is_cake && blockState->rotation > 0 ) {
        blockCoord->scale_x = static_cast<signed char>( blockCoord->scale_x - 2 * blockState->rotation );
        blockCoord->face[ FACE_RIGHT ] = TEX_CAKE_INNER;
    }

    if ( block->is_piston ) {
        const bool extended = blockState->piston_extended != 0;
        const unsigned char rot = blockState->rotation;
        if ( extended ) {
            // Extended: the body pulls back 4px from the head end so the throat
            // the arm slides through sits recessed. The shrink clips the
            // texture's UV window to [0, 0.75] on the thin axis, so each slot
            // needs the band variant with the wood band on the clipped
            // UV-high edge. Faces that already used such a variant keep their
            // tile (pixel-identical to the retracted face); faces that used a
            // UV-low band variant get the *_EXT tile — the same body pixels
            // shifted 4px, so every side keeps its retracted texture.
            const int head_slot = rot == PISTON_ROTATE_UP ? FACE_TOP : rot == PISTON_ROTATE_DOWN ? FACE_BOTTOM : FACE_FRONT;
            if ( rot == PISTON_ROTATE_UP || rot == PISTON_ROTATE_DOWN ) {
                // Vertical: all four laterals are v-thin (v runs along y).
                const TextureID side = rot == PISTON_ROTATE_UP ? TEX_PISTON_SIDE_UP : TEX_PISTON_SIDE_DOWN_EXT;
                blockCoord->face[ FACE_RIGHT ] = side;
                blockCoord->face[ FACE_LEFT ] = side;
                blockCoord->face[ FACE_FRONT ] = side;
                blockCoord->face[ FACE_BACK ] = side;
                blockCoord->face[ head_slot ] = TEX_PISTON_FRONT_EXTENDED;
                blockCoord->face[ head_slot == FACE_TOP ? FACE_BOTTOM : FACE_TOP ] = TEX_PISTON_BOTTOM;
            } else {
                // Horizontal: the shader rotates the TOP/BOTTOM texcoords with
                // the block yaw, so the thin axis always lands on the slot's
                // band edge — the assignment is rotation-invariant, matching
                // the retracted one with each UV-low-band tile swapped for its
                // *_EXT variant.
                blockCoord->face[ FACE_TOP ] = TEX_PISTON_SIDE_UP;
                blockCoord->face[ FACE_BOTTOM ] = TEX_PISTON_SIDE_DOWN_EXT;
                blockCoord->face[ FACE_RIGHT ] = TEX_PISTON_SIDE_LEFT;
                blockCoord->face[ FACE_LEFT ] = TEX_PISTON_SIDE_RIGHT_EXT;
                blockCoord->face[ FACE_FRONT ] = TEX_PISTON_FRONT_EXTENDED;
                blockCoord->face[ FACE_BACK ] = TEX_PISTON_BOTTOM;
            }
            if ( rot == PISTON_ROTATE_UP ) {
                blockCoord->scale_y = 12;
            } else if ( rot == PISTON_ROTATE_DOWN ) {
                blockCoord->scale_y = 12;
                blockCoord->offset_y = 4;
            } else {
                // The shader yaw-remaps scale_z/offset_z onto the facing axis.
                blockCoord->scale_z = 12;
            }
        } else if ( rot == PISTON_ROTATE_UP || rot == PISTON_ROTATE_DOWN ) {
            // Head faces straight up/down: the shader only yaws, so permute the
            // face textures here. All laterals get the same band variant, so
            // the shader's rot-5 lateral index shift is harmless.
            const TextureID face_tile = block->is_sticky_piston ? TEX_PISTON_TOP_STICKY : TEX_PISTON_TOP_NORMAL;
            const int head_slot = rot == PISTON_ROTATE_UP ? FACE_TOP : FACE_BOTTOM;
            const int back_slot = rot == PISTON_ROTATE_UP ? FACE_BOTTOM : FACE_TOP;
            const TextureID side = rot == PISTON_ROTATE_UP ? TEX_PISTON_SIDE_UP : TEX_PISTON_SIDE_DOWN;
            blockCoord->face[ head_slot ] = face_tile;
            blockCoord->face[ back_slot ] = TEX_PISTON_BOTTOM;
            blockCoord->face[ FACE_RIGHT ] = side;
            blockCoord->face[ FACE_LEFT ] = side;
            blockCoord->face[ FACE_FRONT ] = side;
            blockCoord->face[ FACE_BACK ] = side;
        } else {
            // Horizontal (rot 0-3): the shader's face-shift lands FACE_FRONT's
            // texture on the head-facing world face. The lateral slots never
            // need per-rotation variants: as the rotation permutes which
            // geometric face a slot lands on, the band edge each slot needs
            // stays the same (RIGHT slot's band edge is always u1, LEFT's u0;
            // TOP always wants the band at v1, BOTTOM at v0 — the shader
            // rotates top/bottom texcoords with the block).
            const TextureID face_tile = block->is_sticky_piston ? TEX_PISTON_TOP_STICKY : TEX_PISTON_TOP_NORMAL;
            blockCoord->face[ FACE_FRONT ] = face_tile;
            blockCoord->face[ FACE_BACK ] = TEX_PISTON_BOTTOM;
            blockCoord->face[ FACE_TOP ] = TEX_PISTON_SIDE_UP;
            blockCoord->face[ FACE_BOTTOM ] = TEX_PISTON_SIDE_DOWN;
            blockCoord->face[ FACE_RIGHT ] = TEX_PISTON_SIDE_LEFT;
            blockCoord->face[ FACE_LEFT ] = TEX_PISTON_SIDE_RIGHT;
        }
    }

    if ( block->is_observer ) {
        // The output tile lives in the def's FRONT slot (it faces the
        // player at placement, and piston_facing_dir(rotation) is the
        // output direction); powered swaps it for the lit variant.
        // Vertical rotations get no shader-side x-tilt — only the yaw in
        // rotation & 3 (rot UP → 0, rot DOWN → 1) — so the face
        // permutation is baked here: the output face lands on TOP/BOTTOM,
        // the watch face opposite, and the laterals carry rotated top/side
        // variants with their arrows running along the facing axis, like
        // MC's x-rotated model. The shader still yaws the lateral slots by
        // that residual rotation, so each tile goes into the slot the
        // face-shift lands on its intended world face.
        const unsigned char rot = blockState->rotation;
        const TextureID output = blockState->current_redstone_power > 0 ? TEX_OBSERVER_BACK_LIT : TEX_OBSERVER_BACK;
        if ( rot == PISTON_ROTATE_UP || rot == PISTON_ROTATE_DOWN ) {
            const int out_slot = rot == PISTON_ROTATE_UP ? FACE_TOP : FACE_BOTTOM;
            blockCoord->face[ out_slot ] = output;
            blockCoord->face[ OPPOSITE_FACE[ out_slot ] ] = TEX_OBSERVER_FRONT;
            const int yaw = rot & 3;
            int front_slot = FACE_FRONT, back_slot = FACE_BACK, right_slot = FACE_RIGHT, left_slot = FACE_LEFT;
            for ( int i = 0; i < yaw; i++ ) {
                front_slot = FACE_ROTATE_90[ front_slot ];
                back_slot = FACE_ROTATE_90[ back_slot ];
                right_slot = FACE_ROTATE_90[ right_slot ];
                left_slot = FACE_ROTATE_90[ left_slot ];
            }
            blockCoord->face[ front_slot ] = TEX_OBSERVER_TOP_VERT;
            blockCoord->face[ back_slot ] = TEX_OBSERVER_TOP_VERT;
            blockCoord->face[ right_slot ] = TEX_OBSERVER_SIDE_VERT;
            blockCoord->face[ left_slot ] = TEX_OBSERVER_SIDE_VERT;
        } else {
            blockCoord->face[ FACE_FRONT ] = output;
        }
    }

    if ( block->is_piston_head ) {
        // The plate's rim faces are 4px strips sampling only the tile's outer
        // quarter: rims thin in u see columns 0-3, rims thin in v see rows
        // 12-15. After the loader's X-flip those regions are wood bands on
        // tiles 115 (band at image right) and 114 (band at image bottom), so
        // each rim face gets the band tile matching its thin axis and reads
        // as a wooden plate edge. Only the plate's head-end face carries the
        // (possibly sticky) head tile — the tail face is always plain wood.
        const TextureID head_tile = block->id == STICKY_PISTON_ARM_COLLISION ? TEX_PISTON_TOP_STICKY : TEX_PISTON_TOP_NORMAL;
        const unsigned char rot = blockState->rotation;
        if ( rot == PISTON_ROTATE_UP || rot == PISTON_ROTATE_DOWN ) {
            // Horizontal plate — the shader only applies yaw to the canonical
            // forward-facing plate, so bake the vertical geometry here. Every
            // lateral slot lands on a rim thin in v.
            blockCoord->face[ FACE_TOP ] = rot == PISTON_ROTATE_UP ? head_tile : TEX_PISTON_TOP_NORMAL;
            blockCoord->face[ FACE_BOTTOM ] = rot == PISTON_ROTATE_DOWN ? head_tile : TEX_PISTON_TOP_NORMAL;
            blockCoord->face[ FACE_FRONT ] = TEX_PISTON_SIDE_DOWN;
            blockCoord->face[ FACE_BACK ] = TEX_PISTON_SIDE_DOWN;
            blockCoord->face[ FACE_RIGHT ] = TEX_PISTON_SIDE_DOWN;
            blockCoord->face[ FACE_LEFT ] = TEX_PISTON_SIDE_DOWN;
            blockCoord->scale_y = 4;
            blockCoord->scale_z = 16;
            blockCoord->offset_z = 0;
            blockCoord->offset_y = rot == PISTON_ROTATE_UP ? 12 : 0;
        } else {
            blockCoord->face[ FACE_FRONT ] = head_tile;
            blockCoord->face[ FACE_BACK ] = TEX_PISTON_TOP_NORMAL;
            if ( rot == BLOCK_ROTATE_90 || rot == BLOCK_ROTATE_270 ) {
                // Plate thin in x. The ±z rims sample columns 0-3 (SIDE_RIGHT's
                // band), but the shader's top/bottom texcoord rotation puts the
                // thin axis on v for those faces, so they need the tile whose
                // band sits at rows 12-15 instead.
                blockCoord->face[ FACE_TOP ] = TEX_PISTON_SIDE_DOWN;
                blockCoord->face[ FACE_BOTTOM ] = TEX_PISTON_SIDE_DOWN;
                blockCoord->face[ FACE_RIGHT ] = TEX_PISTON_SIDE_RIGHT;
                blockCoord->face[ FACE_LEFT ] = TEX_PISTON_SIDE_RIGHT;
            } else {
                blockCoord->face[ FACE_TOP ] = TEX_PISTON_SIDE_DOWN;
                blockCoord->face[ FACE_BOTTOM ] = TEX_PISTON_SIDE_DOWN;
                blockCoord->face[ FACE_RIGHT ] = TEX_PISTON_SIDE_RIGHT;
                blockCoord->face[ FACE_LEFT ] = TEX_PISTON_SIDE_RIGHT;
            }
        }
    }
}

unsigned char block_placement_rotation( const Block *block, float yaw_deg, float pitch_deg, const glm::ivec3 &mount_dir,
                                        int face, double hit_y_in_cell ) {
    unsigned char rotation = BLOCK_ROTATE_0;
    if ( block->rotate_on_placement ) {
        // Wall-mounted blocks (ladders, buttons) anchor to the face the ray
        // actually hit, not the yaw bucket, so an oblique click still lands
        // on the clicked face; floor/ceiling clicks fall back to yaw.
        const int mounted_rotation = block_mount_rotation( block, mount_dir );
        if ( mounted_rotation >= 0 ) {
            rotation = static_cast<unsigned char>( mounted_rotation );
        } else if ( yaw_deg < 45 ) {
            rotation = BLOCK_ROTATE_0;
        } else if ( yaw_deg < 135 ) {
            rotation = BLOCK_ROTATE_90;
        } else if ( yaw_deg < 225 ) {
            rotation = BLOCK_ROTATE_180;
        } else if ( yaw_deg < 315 ) {
            rotation = BLOCK_ROTATE_270;
        } else {
            rotation = BLOCK_ROTATE_0;
        }
        // Anvils face the player turned clockwise, so the long axis lies
        // perpendicular to the view (MC's facing rule).
        if ( block->is_anvil ) {
            rotation = anvil_placed_yaw( rotation );
        }
    }
    // Stairs flip upside-down and slabs ride the top half (rotation bit 2)
    // by MC's rule: clicking the bottom face of a block, or the upper half
    // of a side face, places the top-half variant.
    if ( block->is_stairs || block->is_slab ) {
        if ( face == FACE_BOTTOM || ( face != FACE_TOP && hit_y_in_cell > 0.5 ) ) {
            rotation = static_cast<unsigned char>( rotation | BLOCK_ROTATE_STAIRS_TOP );
        }
    }
    // Torches can be placed on the sides of blocks.
    // rotation >= 4 encodes attachment face: 4=LEFT, 5=FRONT, 6=RIGHT, 7=BACK
    if ( block->is_torch ) {
        if ( face == FACE_RIGHT ) {
            rotation = 4;       // attached LEFT (solid block is to the left)
        } else if ( face == FACE_FRONT ) {
            rotation = 5;       // attached FRONT (solid block is in front)
        } else if ( face == FACE_LEFT ) {
            rotation = 6;       // attached RIGHT (solid block is to the right)
        } else if ( face == FACE_BACK ) {
            rotation = 7;       // attached BACK (solid block is behind)
        }
    }
    // Levers mount on walls, floors and ceilings. Side clicks keep the
    // needs.front mount yaw block_mount_rotation already returned; top/bottom
    // clicks pick the floor/ceiling model with the throw axis along the
    // player's facing axis, like MC.
    if ( block->is_lever ) {
        const bool x_axis = ( yaw_deg >= 45 && yaw_deg < 135 ) || ( yaw_deg >= 225 && yaw_deg < 315 );
        if ( face == FACE_TOP ) {
            rotation = static_cast<unsigned char>( x_axis ? LEVER_ROT_FLOOR_X : LEVER_ROT_FLOOR );
        } else if ( face == FACE_BOTTOM ) {
            rotation = static_cast<unsigned char>( x_axis ? LEVER_ROT_CEILING_X : LEVER_ROT_CEILING );
        }
    }
    // Buttons use the same wall/floor/ceiling mount space, but their long
    // axis is perpendicular to the player's facing axis — the plate keeps
    // the left-right orientation it has on a wall.
    if ( block->is_button ) {
        const bool facing_x = ( yaw_deg >= 45 && yaw_deg < 135 ) || ( yaw_deg >= 225 && yaw_deg < 315 );
        const bool x_axis = !facing_x;
        if ( face == FACE_TOP ) {
            rotation = static_cast<unsigned char>( x_axis ? BUTTON_ROT_FLOOR_X : BUTTON_ROT_FLOOR );
        } else if ( face == FACE_BOTTOM ) {
            rotation = static_cast<unsigned char>( x_axis ? BUTTON_ROT_CEILING_X : BUTTON_ROT_CEILING );
        }
    }
    // Hoppers: the spout points into the clicked block — a side click gives
    // the side-facing model whose spout enters that block (the clicked
    // face's opposite, as a piston yaw); top/bottom clicks give the
    // down-facing model. Hoppers can never face up.
    if ( block->is_hopper ) {
        if ( face == FACE_TOP || face == FACE_BOTTOM ) {
            rotation = PISTON_ROTATE_DOWN;
        } else {
            switch ( OPPOSITE_FACE[ face ] ) {
                case FACE_FRONT: rotation = BLOCK_ROTATE_0; break;
                case FACE_LEFT: rotation = BLOCK_ROTATE_90; break;
                case FACE_BACK: rotation = BLOCK_ROTATE_180; break;
                default: rotation = BLOCK_ROTATE_270; break;
            }
        }
    }
    // Pistons and observers can also face up/down: the head/output points
    // at the player, so looking steeply down places an upward-facing
    // block, steeply up a downward one.
    if ( block->is_piston || block->is_observer ) {
        if ( pitch_deg > 60 ) {
            rotation = PISTON_ROTATE_UP;
        } else if ( pitch_deg < -60 ) {
            rotation = PISTON_ROTATE_DOWN;
        }
    }
    return rotation;
}
