#pragma once

#include <glm/glm.hpp>

#include "block_definitions.hpp"
#include "chest.hpp"           // block_is_chest_half for block_item_id
#include "mesh_gen_shared.hpp" // canonical face/piston lookup tables

// See world.cpp for vbl
typedef struct {
    float x;
    float y;
    float z;

    float tex_coord_x; // Float just because it needs to be in shader, and we can avoid the gpu side cast
    float tex_coord_y;

    unsigned int which_face;
    unsigned int corner_shift;

} CubeFace;

// Order must match order of FACE_
// Two triangles per face: the per-vertex AO that needed a center vertex is
// gone, so faces are plain quads. Winding preserved from the old center fans.
static unsigned int ib_data_solid[] = {
    22, 18, 19, // Top
    22, 19, 23, //

    17, 21, 20, // Bottom
    17, 20, 16, //

    14, 13, 9,  // Right
    14, 9,  10, //

    7, 4, 5, // Front
    7, 5, 6, //

    11, 8,  12, // Left
    11, 12, 15, //

    2, 1, 0, // Back
    2, 0, 3, //
};
#define IB_SOLID_SIZE ( 3 * 2 * 6 )

static unsigned int ib_data_face[] = {
    2, 1, 4, //
    4, 1, 0, // Back
    0, 3, 4, //
    4, 3, 2, //
};
#define IB_FACE_SIZE ( 3 * 4 )

// Quad offsets into ib_data_water: the four side quads and the bottom quad
// come first — both windings each, always appended (per-face visibility is
// carried by the instance's packed_lighting, NO_LIGHT_NO_DRAW clips the
// quad in the shader) — then the two top-quad windings, still selected by
// the camera mask like before.
#define IB_POSITION_WATER_SIDES 0
#define IB_POSITION_WATER_TOP 10
#define IB_POSITION_WATER_BOTTOM 11
static unsigned int ib_data_water[] = {
    // Side quads, both windings: RIGHT, FRONT, LEFT, BACK.
    7, 6, 4,   7, 4, 5,   7, 5, 4,   7, 4, 6,   // Right
    9, 8, 10,  9, 10, 11, 9, 11, 10, 9, 10, 8,  // Front
    15, 14, 12, 15, 12, 13, 15, 13, 12, 15, 12, 14, // Left
    17, 16, 18, 17, 18, 19, 17, 19, 18, 17, 18, 16, // Back

    21, 23, 22, // Bottom
    21, 22, 20, //
    21, 20, 22, // Bottom, from the top
    21, 22, 23, //

    2, 0, 1, // Top from the top
    2, 1, 3, //

    2, 3, 1, // Top, from the bottom
    2, 1, 0, //
};
#define IB_WATER_SIZE ( 3 * 2 * 12 )

#define WATER_HEIGHT ( 0.875f )

// Fluid vertex template: a full cube whose top edge marks "surface height".
// For BLOCK_COORDS_FLUID instances the vertex shader lowers every y=1.0
// vertex to the per-corner fluid height (and slopes the top quad), so side
// quads run bottom y=0 to top y=1.0 and the top quad sits at y=1.0 instead
// of the old fixed WATER_HEIGHT. Side tex v = cube y so the flow strip can
// compress on partial faces; top u = x, v = z so the shader can rotate the
// flow texture toward the flow direction.
static CubeFace vd_data_water[] = {
    // Top quad (verts 0-3), u = x, v = z.
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !0, 0, FACE_TOP, 0 }, // 0
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !1, 0, FACE_TOP, 0 }, // 1

    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !0, 1, FACE_TOP, 0 }, // 2
    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !1, 1, FACE_TOP, 0 }, // 3

    // Side quads (verts 4-19), v = cube y. RIGHT, FRONT, LEFT, BACK.
    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !0, 0, FACE_RIGHT, 0 }, // 4
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !0, 1, FACE_RIGHT, 0 }, // 5
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !1, 0, FACE_RIGHT, 0 }, // 6
    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !1, 1, FACE_RIGHT, 0 }, // 7

    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !0, 0, FACE_FRONT, 0 }, // 8
    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !0, 1, FACE_FRONT, 0 }, // 9
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !1, 0, FACE_FRONT, 0 }, // 10
    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !1, 1, FACE_FRONT, 0 }, // 11

    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !0, 0, FACE_LEFT, 0 }, // 12
    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !0, 1, FACE_LEFT, 0 }, // 13
    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !1, 0, FACE_LEFT, 0 }, // 14
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !1, 1, FACE_LEFT, 0 }, // 15

    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !0, 0, FACE_BACK, 0 }, // 16
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !0, 1, FACE_BACK, 0 }, // 17
    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !1, 0, FACE_BACK, 0 }, // 18
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !1, 1, FACE_BACK, 0 }, // 19

    // Bottom quad (verts 20-23), u = x, v = 1 - z like vd_data_solid.
    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !1, 1, FACE_BOTTOM, 0 }, // 20
    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !0, 1, FACE_BOTTOM, 0 }, // 21
    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !1, 0, FACE_BOTTOM, 0 }, // 22
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !0, 0, FACE_BOTTOM, 0 }, // 23
};
#define VB_DATA_SIZE_WATER ( 4 * 6 )

static CubeFace vd_data_solid[] = {
    // x=right/left, y=top/bottom, z=front/back : 1/0
    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !1, 0, FACE_BACK, CORNER_OFFSET_bbl }, // 0
    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !0, 0, FACE_BACK, CORNER_OFFSET_bbr }, // 1
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !0, 1, FACE_BACK, CORNER_OFFSET_tbr }, // 2
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !1, 1, FACE_BACK, CORNER_OFFSET_tbl }, // 3

    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !0, 0, FACE_FRONT, CORNER_OFFSET_bfl }, // 4
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !1, 0, FACE_FRONT, CORNER_OFFSET_bfr }, // 5
    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !1, 1, FACE_FRONT, CORNER_OFFSET_tfr }, // 6
    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !0, 1, FACE_FRONT, CORNER_OFFSET_tfl }, // 7

    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !0, 0, FACE_LEFT, CORNER_OFFSET_bbl },  // 8
    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !1, 0, FACE_RIGHT, CORNER_OFFSET_bbr }, // 9
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !1, 1, FACE_RIGHT, CORNER_OFFSET_tbr }, // 10
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !0, 1, FACE_LEFT, CORNER_OFFSET_tbl },  // 11

    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !1, 0, FACE_LEFT, CORNER_OFFSET_bfl },  // 12
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !0, 0, FACE_RIGHT, CORNER_OFFSET_bfr }, // 13
    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !0, 1, FACE_RIGHT, CORNER_OFFSET_tfr }, // 14
    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !1, 1, FACE_LEFT, CORNER_OFFSET_tfl },  // 15

    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !1, 1, FACE_BOTTOM, CORNER_OFFSET_bbl }, // 16
    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ !0, 1, FACE_BOTTOM, CORNER_OFFSET_bbr }, // 17
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !0, 0, FACE_TOP, CORNER_OFFSET_tbr },    // 18
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ !1, 0, FACE_TOP, CORNER_OFFSET_tbl },    // 19

    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !1, 0, FACE_BOTTOM, CORNER_OFFSET_bfl }, // 20
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ !0, 0, FACE_BOTTOM, CORNER_OFFSET_bfr }, // 21
    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !0, 1, FACE_TOP, CORNER_OFFSET_tfr },    // 22
    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ !1, 1, FACE_TOP, CORNER_OFFSET_tfl },    // 23

    // Vertices for the two crossed "flower" quads (ib_data_flowers). The
    // quads' geometric crossing is always the centre of each diagonal, so
    // along their intersection both quads interpolate the identical texture
    // column (u=0.5, the texel 7|8 boundary for a 14-texel window). Where
    // that column is transparent both fragments discard at the same pixel
    // and the block behind peeks through the crossing. Shifting both quads'
    // tex_x window by half a texel moves the crossing sample onto the centre
    // of texel 7 — a texel-centre landing is required: it picks that texel
    // under NEAREST and gets no contribution from the neighbouring column
    // under LINEAR mipmapping. Flower textures keep the stem/blade at the
    // texture centre, so texel 7 is opaque at the crossing rows for both
    // quads, and the two quads' stems stay aligned at the seam.
    // Each quad carries a single face label so the whole plane samples one
    // texture slot: the first diagonal (verts 24-27) reads textures[FACE_BACK],
    // the second (verts 28-31) textures[FACE_FRONT]. Defs where the two
    // planes need different art (chains — the second strip is offset so the
    // links interlock) map them through the back/front face keys.
    { 0.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ -0.5f / 16.0f, 0, FACE_BACK, CORNER_OFFSET_bbl },   // 24
    { 1.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ 15.5f / 16.0f, 0, FACE_BACK, CORNER_OFFSET_bfr },   // 25
    { 1.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ 15.5f / 16.0f, 1, FACE_BACK, CORNER_OFFSET_tfr },   // 26
    { 0.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ -0.5f / 16.0f, 1, FACE_BACK, CORNER_OFFSET_tbl },   // 27

    { 0.0f, 1.0f, 1.0f, /*Coords  Texture coords*/ 15.5f / 16.0f, 1, FACE_FRONT, CORNER_OFFSET_tfl },  // 28
    { 1.0f, 0.0f, 0.0f, /*Coords  Texture coords*/ -0.5f / 16.0f, 0, FACE_FRONT, CORNER_OFFSET_bbr },  // 29
    { 0.0f, 0.0f, 1.0f, /*Coords  Texture coords*/ 15.5f / 16.0f, 0, FACE_FRONT, CORNER_OFFSET_bfl },  // 30
    { 1.0f, 1.0f, 0.0f, /*Coords  Texture coords*/ -0.5f / 16.0f, 1, FACE_FRONT, CORNER_OFFSET_tbr },  // 31
};
#define VB_DATA_SIZE_SOLID ( 4 * 6 + 8 )

// FACE_*, FACE_DIR_*_OFFSETS, FACE_ROTATE_90, OPPOSITE_FACE, PISTON_ROTATE_*
// and the piston head/covered face tables now live in mesh_gen_shared.hpp —
// the single source every meshing backend (CPU, HIP, WebGPU) consumes.

// World face the head end of a piston points at for a given rotation.
static inline int piston_head_face( unsigned char rotation ) {
    return MESH_PISTON_HEAD_FACES[ rotation < 6 ? rotation : 0 ];
}

// Unit offset from a piston base toward where its head extends.
static inline glm::ivec3 piston_facing_dir( unsigned char rotation ) {
    const int face = piston_head_face( rotation );
    return glm::ivec3( FACE_DIR_X_OFFSETS[ face ], FACE_DIR_Y_OFFSETS[ face ], FACE_DIR_Z_OFFSETS[ face ] );
}

// Interaction-only view of a piston part hidden inside a MOVING_PISTON
// placeholder. The placeholder itself is invisible and unbreakable, but a
// slide carrying a piston base or head should keep targeting that logical
// part. Other carried blocks stay unselectable: they belong to the move,
// not to the piston being broken. Power and extension are zeroed — the
// exact carried state lives in RepGameState::piston_moves, while selection
// only needs a stable id/rotation and a conservative shape.
static inline bool block_state_moving_piston_part( const BlockState &state, BlockState *logical ) {
    if ( state.id != MOVING_PISTON || state.display_id >= LAST_BLOCK_ID ) {
        return false;
    }
    const Block *carried = block_definition_get_definition( state.display_id );
    if ( !carried->is_piston && !carried->is_piston_head ) {
        return false;
    }
    if ( logical != nullptr ) {
        *logical = state;
        logical->id = state.display_id;
        logical->display_id = state.display_id;
        logical->current_redstone_power = 0;
        logical->piston_extended = 0;
    }
    return true;
}

// `state`, except that a MOVING_PISTON carrying a piston base/head reads as
// that logical part for picking, mining, outlining and pick-block.
static inline BlockState block_state_piston_interaction( const BlockState &state ) {
    BlockState logical;
    return block_state_moving_piston_part( state, &logical ) ? logical : state;
}

// Pixel-space (0-16) box of a piston head plate for each rotation. The mesh
// shader already yaws scale/offset for rotations 0-3, so block_adjust only
// needs this for 4/5; collision and ray code consume all six.
static inline void piston_head_shape( unsigned char rotation, short scale[ 3 ], short offset[ 3 ] ) {
    scale[ 0 ] = 16;
    scale[ 1 ] = 16;
    scale[ 2 ] = 16;
    offset[ 0 ] = 0;
    offset[ 1 ] = 0;
    offset[ 2 ] = 0;
    const int face = piston_head_face( rotation );
    // The plate is 4 pixels thick against the head-side face of the cell.
    if ( face == FACE_TOP ) {
        scale[ 1 ] = 4;
        offset[ 1 ] = 12;
    } else if ( face == FACE_BOTTOM ) {
        scale[ 1 ] = 4;
    } else if ( face == FACE_RIGHT ) {
        scale[ 0 ] = 4;
        offset[ 0 ] = 12;
    } else if ( face == FACE_LEFT ) {
        scale[ 0 ] = 4;
    } else if ( face == FACE_FRONT ) {
        scale[ 2 ] = 4;
        offset[ 2 ] = 12;
    } else { // FACE_BACK
        scale[ 2 ] = 4;
    }
}

// Fills the BlockObjectInstance shape vectors (pixels 0-16, matching
// Block::scale/offset/tex_offset) for a non-full-cube block drawn through
// block_object_vertex.glsl. item_centered recentres the box on the item
// entity's spin axis — x/z centred on (16-scale)/2, y at 0 so a slab rests
// on the ground — instead of the block's in-world offset; false uses the
// literal Block::offset so a falling body matches the block it lands as.
static inline void block_object_shape( const Block *b, const bool item_centered, glm::vec3 &scale, glm::vec3 &offset, glm::vec3 &tex_offset ) {
    scale = glm::vec3( static_cast<float>( b->scale.x ), static_cast<float>( b->scale.y ), static_cast<float>( b->scale.z ) );
    if ( item_centered ) {
        offset = glm::vec3( ( 16.0f - scale.x ) * 0.5f, 0.0f, ( 16.0f - scale.z ) * 0.5f );
    } else {
        offset = glm::vec3( static_cast<float>( b->offset.x ), static_cast<float>( b->offset.y ), static_cast<float>( b->offset.z ) );
    }
    tex_offset = glm::vec3( static_cast<float>( b->tex_offset.x ), static_cast<float>( b->tex_offset.y ), static_cast<float>( b->tex_offset.z ) );
}

// The cell-boundary face of an extended piston base that still fully covers
// its boundary: the one opposite the head end. Given as a def-space face index
// (the rotated_face/opposing_face space the meshers' coverage checks use):
// horizontal bases always cover their FACE_BACK slot, rot4 covers the world
// bottom (yaw table maps it to def BOTTOM), rot5 covers the world top.
static inline int piston_base_covered_face( unsigned char rotation ) {
    return MESH_PISTON_COVERED[ rotation < 6 ? rotation : 0 ];
}

// Pixel-space (0-16) box of an extended piston base: the full cube minus the
// 4-pixel slab at the head end, recessing the throat the arm slides through.
// Collision and ray code consume all six rotations; the mesh shader yaws
// scale/offset for rotations 0-3 so block_adjust only needs z for those.
static inline void piston_base_shape( unsigned char rotation, short scale[ 3 ], short offset[ 3 ] ) {
    scale[ 0 ] = 16;
    scale[ 1 ] = 16;
    scale[ 2 ] = 16;
    offset[ 0 ] = 0;
    offset[ 1 ] = 0;
    offset[ 2 ] = 0;
    const int face = piston_head_face( rotation );
    if ( face == FACE_TOP ) {
        scale[ 1 ] = 12;
    } else if ( face == FACE_BOTTOM ) {
        scale[ 1 ] = 12;
        offset[ 1 ] = 4;
    } else if ( face == FACE_RIGHT ) {
        scale[ 0 ] = 12;
    } else if ( face == FACE_LEFT ) {
        scale[ 0 ] = 12;
        offset[ 0 ] = 4;
    } else if ( face == FACE_FRONT ) {
        scale[ 2 ] = 12;
    } else { // FACE_BACK
        scale[ 2 ] = 12;
        offset[ 2 ] = 4;
    }
}

// Pixel-space (0-16) pick/bounding box of a torch: 4px wide on x/z instead of
// the 2px drawn stick so torches are easier to hit. Both the ray test
// (ray_traversal.cpp) and the selection outline (mouse_selection.cpp) use it;
// the drawn mesh and debris stay on the 2px stick. Wall mounts (rotation 4-7)
// hug their wall with the same mapping chunk_mesh.cpp applies.
static inline void torch_pick_shape( const Block *b, unsigned char rotation, short scale[ 3 ], short offset[ 3 ] ) {
    scale[ 0 ] = 4;
    scale[ 1 ] = b->scale.y;
    scale[ 2 ] = 4;
    offset[ 0 ] = 6;
    offset[ 1 ] = b->offset.y;
    offset[ 2 ] = 6;
    if ( rotation == 4 ) {
        offset[ 0 ] = 0;
    } else if ( rotation == 5 ) {
        offset[ 2 ] = 16 - 4;
    } else if ( rotation == 6 ) {
        offset[ 0 ] = 16 - 4;
    } else if ( rotation == 7 ) {
        offset[ 2 ] = 0;
    }
}

#define PIXEL_TO_FLOAT( pixel ) ( ( ( float )( pixel ) ) / ( 16.0f ) )

// Wall-mounted blocks (ladders, buttons — needs_place_on_any_solid on a
// side face): the rotation that attaches the block to the face the ray hit.
// mount_dir is geometric — clicked cell to new cell — which sidesteps the
// ray traversal's flipped z-face convention (RayTraversal::placement_cell).
// The world face F whose rotated def-space face is required is where
// block_supports_present looks for the support (pos - FACE_DIR_OFFSETS[F]);
// this returns the yaw mapping some required def face onto the mount side,
// or -1 when the mount direction isn't horizontal or has no required face —
// callers then fall back to yaw.
static inline int block_mount_rotation( const Block *block, const glm::ivec3 &mount_dir ) {
    for ( int face = FACE_RIGHT; face <= FACE_BACK; face++ ) {
        if ( glm::ivec3( FACE_DIR_X_OFFSETS[ face ], FACE_DIR_Y_OFFSETS[ face ], FACE_DIR_Z_OFFSETS[ face ] ) != mount_dir ) {
            continue;
        }
        int def_face = face;
        for ( int r = 0; r < 4; r++, def_face = FACE_ROTATE_90[ def_face ] ) {
            if ( block->needs_place_on_any_solid[ def_face ] ) {
                return r;
            }
        }
        return -1;
    }
    return -1;
}

// ---- Fences and fence gates -------------------------------------------------
// One sub-box of a fence/gate model, in pixel units (0-16). skip_faces is a
// bit per FACE_* in definition space — those faces get NO_LIGHT_NO_DRAW in
// the emitted instance (the mesher turns the bits by the box's yaw, since
// packed_lighting indexes the world-space quad each face lands on).
typedef struct {
    signed char scale[ 3 ];
    signed char offset[ 3 ];
    unsigned char skip_faces;
} BlockBox;

#define CUSTOM_SHAPE_MAX_BOXES 8
// Definition-space boxes for the render-only BLOCK_CUSTOM_SHAPE_* templates
// selectable by runtime-registered external blocks. The shader yaws them like
// the other multi-box models; skip_faces carries buried ground-contact caps.
int custom_shape_boxes( unsigned char shape, BlockBox out[ CUSTOM_SHAPE_MAX_BOXES ] );

// The pick/collision boxes a piston cell actually renders (chunk_mesh.cpp emits
// the same pair): a head is the plate plus the 4x4 arm shaft spanning the
// 12px back to the cell's base end; an extended base is the recessed body
// plus the 4x4x4 arm stub seated in its open throat. All world-space for
// the six rotations; skip_faces is unused (pick/outline ignore it).
#define PISTON_MAX_BOXES 2
int piston_head_boxes( unsigned char rotation, BlockBox out[ PISTON_MAX_BOXES ] );
int piston_base_boxes( unsigned char rotation, BlockBox out[ PISTON_MAX_BOXES ] );

// Fence connection mask bits (the four horizontal directions).
#define FENCE_CONNECT_POS_X 1u
#define FENCE_CONNECT_NEG_X 2u
#define FENCE_CONNECT_POS_Z 4u
#define FENCE_CONNECT_NEG_Z 8u
#define FENCE_MAX_BOXES 5
#define FENCE_GATE_MAX_BOXES 8
// Wall mask bits on top of the four FENCE_CONNECT_* directions: bit 4 =
// the cell above is loaded and not AIR, bit 5 = the cell above is a wall.
#define WALL_ABOVE_OCCUPIED 16u
#define WALL_ABOVE_WALL 32u
// The largest multi-box item icon (the dragon egg's 8 slices).
// Every per-box icon path — inventory slots, the dragged item, held and
// dropped item entities — sizes its instance array by this.
#define ICON_MAX_BOXES 8
// Fence gates store open/closed in rotation bit 2; the facing is rotation & 3
// and a gate spans world x when ( rotation & 1 ) == 0.
#define BLOCK_ROTATE_GATE_OPEN 4

// Whether a fence connects to a horizontal neighbor: same-family fences
// (nether brick only to nether brick), gates whose span axis matches the
// connection direction, and full solid blocks.
bool fence_connects_to( const Block *fence, BlockID neighbor_id, unsigned char neighbor_rotation, bool along_x );
// Fill `out` with the fence's boxes for a connection mask; box 0 is the post.
// Returns the box count.
int fence_boxes( unsigned connections, BlockBox out[ FENCE_MAX_BOXES ] );
// Fill `out` with the fence's pick/selection boxes: the rendered boxes
// with each direction's two rails merged into one bar, so a ray can't
// slip through the gap between them. Returns the box count.
int fence_pick_boxes( unsigned connections, BlockBox out[ FENCE_MAX_BOXES ] );
// Fill `out` with the fence's collision boxes: the post plus a bar per
// connected axis, all 24px tall (1.5 blocks, like Minecraft) so fences
// can't be jumped. Returns the box count.
int fence_collision_boxes( unsigned connections, BlockBox out[ FENCE_MAX_BOXES ] );
// Icon/pickup shape for a fence item: a lone post reads as a stick, so the
// item shows a connected segment spanning z, with each rail split where it
// crosses the post. Icon boxes draw back-to-front (one depth per box,
// later = nearer): the rail halves behind the post emit first and the
// halves in front last, so the rails read on top of the post's near face
// while the far ends tuck behind it. Returns 5 boxes.
int fence_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] );
// Fill `out` with the gate's definition-space (rotation 0, spans x) boxes;
// the shader turns them with face_shift = rot & 3. Closed-leaf rails are
// pre-split where the center upright crosses them — an unsplit rail's z
// faces would sit coplanar with the upright's and z-fight. Returns the box
// count.
int fence_gate_boxes( bool open, BlockBox out[ FENCE_GATE_MAX_BOXES ] );
// Right-click toggle: closing clears bit 2; opening sets it, retargeting the
// facing to the player's yaw when it shares the gate's axis (so the gate
// opens away from the player).
unsigned char fence_gate_toggle_rotation( unsigned char rotation, unsigned char player_yaw_rot );
// Icon/pickup shape for a gate item: the closed leaf yawed 90 to span z,
// with the painter's order faking depth like the fence's split rails —
// the leaf's rails come pre-split at the upright, so the halves behind
// emit before it and the halves in front after. The far post emits first
// so the leaf reads over it, the near post last to cover the rail end cap
// inside it. Returns 7 boxes.
int fence_gate_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] );

// ---- Walls -----------------------------------------------------------------
// Walls ride the fence multi-box pipeline with thicker geometry (MC-style):
// an 8px center post plus 6px-thick arms to each connected neighbor.
// `mask` is the FENCE_CONNECT_* bits plus WALL_ABOVE_*.

// Whether a wall connects to a horizontal neighbor: any wall, a gate whose
// span axis matches the connection direction (same rule as fences), or a
// solid block. Walls and fences never connect to each other.
bool wall_connects_to( BlockID neighbor_id, unsigned char neighbor_rotation, bool along_x );
// The wall connection mask: the 4 horizontal FENCE_CONNECT_* bits via
// wall_connects_to plus the two above-cell bits. `neighbor_at(dx,dy,dz)`
// returns the cell's BlockState; unloaded cells report id >= LAST_BLOCK_ID
// (they don't connect and don't count as occupied). Shared by the mesher
// (halo cells), collision, raycast and the selection outline so a neighbor
// change re-shapes every consumer at once.
template <typename F>
static inline unsigned wall_connection_mask( F neighbor_at ) {
    static const int conn_dir[ 4 ][ 4 ] = { // dx, dz, connect bit, along_x
        { 1, 0, FENCE_CONNECT_POS_X, 1 },
        { -1, 0, FENCE_CONNECT_NEG_X, 1 },
        { 0, 1, FENCE_CONNECT_POS_Z, 0 },
        { 0, -1, FENCE_CONNECT_NEG_Z, 0 },
    };
    unsigned mask = 0;
    for ( int d = 0; d < 4; d++ ) {
        const BlockState neighbor = neighbor_at( conn_dir[ d ][ 0 ], 0, conn_dir[ d ][ 1 ] );
        if ( neighbor.id < LAST_BLOCK_ID && wall_connects_to( neighbor.id, neighbor.rotation, conn_dir[ d ][ 3 ] ) ) {
            mask |= conn_dir[ d ][ 2 ];
        }
    }
    const BlockState above = neighbor_at( 0, 1, 0 );
    if ( above.id < LAST_BLOCK_ID && above.id != AIR ) {
        mask |= WALL_ABOVE_OCCUPIED;
        if ( block_definition_get_definition( above.id )->is_wall ) {
            mask |= WALL_ABOVE_WALL;
        }
    }
    return mask;
}
// Fill `out` with the wall's boxes (rendered and pick — the arms are solid,
// so unlike fences there is no separate pick merge). Box 0 is the post when
// present. Returns the box count (<= FENCE_MAX_BOXES).
int wall_boxes( unsigned mask, BlockBox out[ FENCE_MAX_BOXES ] );
// The rendered boxes stretched to 1.5 blocks tall (like fence collision),
// so walls can't be jumped. Returns the box count.
int wall_collision_boxes( unsigned mask, BlockBox out[ FENCE_MAX_BOXES ] );
// Icon/pickup shape: a connected z segment with the post — emitted in
// painter's order like fence_icon_boxes. Returns 3 boxes.
int wall_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] );

// ---- Bars ------------------------------------------------------------------
// Iron/copper bars ride the fence multi-box pipeline with pane geometry
// (MC's iron_bars model): a 2x2 center post plus a 2-thick 16-tall plate
// arm reaching each connected horizontal side. The mask is the four
// horizontal FENCE_CONNECT_* bits plus, in bits 4-7, a per-direction "the
// neighbor face is a full cube" flag — the arm's outer end cap sits inside
// that face and skips drawing (MC's cullface); the cap on an arm joined to
// another bars cell stays, so the seam reads as a bar end.
#define BARS_SOLID_POS_X 16u
#define BARS_SOLID_NEG_X 32u
#define BARS_SOLID_POS_Z 64u
#define BARS_SOLID_NEG_Z 128u

// Whether the neighbor's facing side is a full cube face — bars attach to
// it (MC's isFaceSturdy: opaque or transparent, just not a partial shape)
// and the arm's end cap is buried inside it.
static inline bool bars_full_face_neighbor( const Block *neighbor ) {
    return neighbor->collides_with_player && !neighbor->non_full_size;
}

// The bars connection mask: the 4 horizontal FENCE_CONNECT_* bits — any
// bars cell (MC's BARS tag, so iron and copper join) or a full-face block —
// plus the BARS_SOLID_* bits for the full-face ones. `neighbor_at(dx,dy,dz)`
// returns the cell's BlockState; unloaded cells report id >= LAST_BLOCK_ID
// (they don't connect). Shared by the mesher (halo cells), collision,
// raycast and the selection outline so a neighbor change re-shapes every
// consumer at once.
template <typename F>
static inline unsigned bars_connection_mask( F neighbor_at ) {
    static const int conn_dir[ 4 ][ 4 ] = { // dx, dz, connect bit, solid bit
        { 1, 0, FENCE_CONNECT_POS_X, BARS_SOLID_POS_X },
        { -1, 0, FENCE_CONNECT_NEG_X, BARS_SOLID_NEG_X },
        { 0, 1, FENCE_CONNECT_POS_Z, BARS_SOLID_POS_Z },
        { 0, -1, FENCE_CONNECT_NEG_Z, BARS_SOLID_NEG_Z },
    };
    unsigned mask = 0;
    for ( int d = 0; d < 4; d++ ) {
        const BlockState neighbor = neighbor_at( conn_dir[ d ][ 0 ], 0, conn_dir[ d ][ 1 ] );
        if ( neighbor.id >= LAST_BLOCK_ID ) {
            continue;
        }
        const Block *nb = block_definition_get_definition( neighbor.id );
        if ( nb->is_bars || bars_full_face_neighbor( nb ) ) {
            mask |= conn_dir[ d ][ 2 ];
            if ( bars_full_face_neighbor( nb ) ) {
                mask |= conn_dir[ d ][ 3 ];
            }
        }
    }
    return mask;
}

// Fill `out` with the bars' boxes: box 0 is the post (x/z 7..9, all faces —
// its side faces are MC's post/cap quads on unconnected sides and cover the
// arm seam on connected ones), then one plate arm per connected side from
// the post face to the cell edge. The arm's post-facing end always skips
// (coplanar with the post's own face); the outer end skips only when the
// neighbor carries a full face. Render, pick and collision share these
// boxes (MC's outline is the same shape). Returns the box count.
int bars_boxes( unsigned mask, BlockBox out[ FENCE_MAX_BOXES ] );
// Icon/pickup shape: a straight bars segment spanning z — the arm half
// behind the post emits first and the half in front last, the painter's
// order fence_icon_boxes uses. Returns 3 boxes.
int bars_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] );

// ---- Chorus plants -------------------------------------------------------------
// CHORUS_PLANT draws Minecraft's connected-stem model — a centered 8px
// core cube plus an 8x8-cross-section arm reaching each connected
// neighbour (MC's chorus_plant multipart): CHORUS_PLANT cells connect on
// all six axes, CHORUS_FLOWER/CHORUS_2 only upward (a flower caps a
// column, it never joins sideways), and any full-face block below.
// Core + six arms bounds the model at CHORUS_MAX_BOXES.
#define CHORUS_CONNECT_POS_X 1u
#define CHORUS_CONNECT_NEG_X 2u
#define CHORUS_CONNECT_POS_Z 4u
#define CHORUS_CONNECT_NEG_Z 8u
#define CHORUS_CONNECT_UP 16u
#define CHORUS_CONNECT_DOWN 32u
#define CHORUS_MAX_BOXES 7

// The chorus connection mask: the six CHORUS_CONNECT_* bits.
// `neighbor_at(dx,dy,dz)` returns the cell's BlockState; unloaded cells
// report id >= LAST_BLOCK_ID (they never connect). Shared by the mesher
// (halo cells), collision, raycast and the selection outline so a neighbor
// change re-shapes every consumer at once.
template <typename F>
static inline unsigned chorus_connection_mask( F neighbor_at ) {
    unsigned mask = 0;
    static const int horiz_dir[ 4 ][ 3 ] = { // dx, dz, connect bit
        { 1, 0, CHORUS_CONNECT_POS_X },
        { -1, 0, CHORUS_CONNECT_NEG_X },
        { 0, 1, CHORUS_CONNECT_POS_Z },
        { 0, -1, CHORUS_CONNECT_NEG_Z },
    };
    for ( int d = 0; d < 4; d++ ) {
        if ( neighbor_at( horiz_dir[ d ][ 0 ], 0, horiz_dir[ d ][ 1 ] ).id == CHORUS_PLANT ) {
            mask |= horiz_dir[ d ][ 2 ];
        }
    }
    const BlockState above = neighbor_at( 0, 1, 0 );
    if ( above.id == CHORUS_PLANT || above.id == CHORUS_FLOWER || above.id == CHORUS_2 ) {
        mask |= CHORUS_CONNECT_UP;
    }
    const BlockState below = neighbor_at( 0, -1, 0 );
    if ( below.id < LAST_BLOCK_ID ) {
        const Block *nb = block_definition_get_definition( below.id );
        if ( below.id == CHORUS_PLANT || bars_full_face_neighbor( nb ) ) {
            mask |= CHORUS_CONNECT_DOWN;
        }
    }
    return mask;
}

// Fill `out` with the stem's boxes: box 0 is the core cube (offset 4,4,4
// scale 8,8,8, every face drawn — its faces cap the arm seams), then one
// 4-long arm per connected direction from the core face to the cell edge
// (+x: offset 12,4,4 scale 4,8,8; up: offset 4,12,4 scale 8,4,8; and so
// on). Each arm skips BOTH end faces: the core-facing end sits coplanar
// with the core's face, the outer end always abuts a matching neighbour
// arm or a full face. Render, pick and collision share these boxes.
// Returns the box count (<= CHORUS_MAX_BOXES).
int chorus_boxes( unsigned mask, BlockBox out[ CHORUS_MAX_BOXES ] );
// Icon/pickup shape: a vertical stem segment — chorus_boxes(UP|DOWN)
// reordered for painter's order (down arm, core, up arm). Returns 3 boxes.
int chorus_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] );

// ---- Stairs -----------------------------------------------------------------
// Stairs store the facing in rotation bits 0-1 — the yaw index doubles as the
// world direction index (0=-z, 1=+x, 2=+z, 3=-x, matching getPlacedRotation's
// buckets) — and the top/upside-down half in bit 2. The straight/inner/outer
// corner shape is never stored: it is derived live from the four horizontal
// neighbors (MC's getStairsShape) each mesh/collision/ray pass, so placing or
// breaking a stair re-shapes its neighbors through their own derives.
#define BLOCK_ROTATE_STAIRS_TOP 4
#define STAIRS_MAX_BOXES 3

typedef enum {
    STAIRS_STRAIGHT = 0,
    STAIRS_INNER_LEFT,
    STAIRS_INNER_RIGHT,
    STAIRS_OUTER_LEFT,
    STAIRS_OUTER_RIGHT,
} StairShape;

// MC's getStairsShape: stair_rots[d] is the full rotation of the stair cell
// in world direction d (d indexes the same 0=-z/1=+x/2=+z/3=-x space as
// rotation & 3), or -1 when the neighbor isn't a stair. A corner needs a
// perpendicular-facing stair of the same half on the front (outer) or back
// (inner) side, and is suppressed when the cell on the merge's third side is
// a same-facing stair of the same half.
StairShape stairs_shape_derive( unsigned char rotation, const int stair_rots[ 4 ] );
// The stair's definition-space boxes (rotation 0 = facing -z, the full-height
// half at the low-z edge): box 0 is the half slab, boxes 1-2 the step(s);
// top_half flips the model upside-down (BLOCK_ROTATE_STAIRS_TOP). skip_faces
// kills the faces coplanar with the slab surface or the inner seam. Returns
// the box count (2 straight/outer, 3 inner).
int stairs_boxes( StairShape shape, bool top_half, BlockBox out[ STAIRS_MAX_BOXES ] );
// Def->world yaw for a pixel-space box — the same scale/offset remap the
// mesh shader's face_shift rotation and collision/raycast apply:
// ROTATE_90/270 swap the x/z axes, ROTATE_180 mirrors both. Takes the whole
// BlockBox (not scale/offset pointers): GCC's -Wstringop-overflow otherwise
// folds the offset member into the scale subobject and false-positives.
static inline void block_rotate_box( unsigned char yaw, BlockBox *box ) {
    if ( yaw == BLOCK_ROTATE_90 ) {
        const signed char sx = box->scale[ 0 ], ox = box->offset[ 0 ];
        box->scale[ 0 ] = box->scale[ 2 ];
        box->scale[ 2 ] = sx;
        box->offset[ 0 ] = static_cast<signed char>( 16 - box->scale[ 0 ] - box->offset[ 2 ] );
        box->offset[ 2 ] = ox;
    } else if ( yaw == BLOCK_ROTATE_180 ) {
        box->offset[ 0 ] = static_cast<signed char>( 16 - box->scale[ 0 ] - box->offset[ 0 ] );
        box->offset[ 2 ] = static_cast<signed char>( 16 - box->scale[ 2 ] - box->offset[ 2 ] );
    } else if ( yaw == BLOCK_ROTATE_270 ) {
        const signed char sx = box->scale[ 0 ], ox = box->offset[ 0 ];
        box->scale[ 0 ] = box->scale[ 2 ];
        box->scale[ 2 ] = sx;
        box->offset[ 0 ] = box->offset[ 2 ];
        box->offset[ 2 ] = static_cast<signed char>( 16 - sx - ox );
    }
}
// World-space stair boxes: derive the corner shape, emit the def-space
// boxes, yaw each by rotation & 3. Collision and raycast consume these; the
// mesher emits the def-space stairs_boxes and lets the shader yaw them.
int stairs_collision_boxes( unsigned char rotation, const int stair_rots[ 4 ], BlockBox out[ STAIRS_MAX_BOXES ] );
// Icon/pickup shape for a stair item: the lone straight bottom-half stair,
// yawed 270 so the staircase profile faces +z — the isometric icon view's
// FRONT — and the steps read ascending to the left. Returns the box count
// (2: slab + step).
int stairs_icon_boxes( BlockBox out[ STAIRS_MAX_BOXES ] );

// ---- Buttons ----------------------------------------------------------------
// rotation encodes the mount: 0-3 are wall yaws on the canonical -z-wall
// model (needs_place_on_any_solid.front — the mesher's face_shift applies
// the yaw). 4/6 are floor mounts and 5/7 ceiling mounts with the plate's
// long axis along z/x; those world-baked models use rotation >= 4, where
// face_shift is a shader no-op. The 3-bit packed rotation exactly holds
// this 0-7 mount space.
#define BUTTON_ROT_FLOOR 4
#define BUTTON_ROT_CEILING 5
#define BUTTON_ROT_FLOOR_X 6
#define BUTTON_ROT_CEILING_X 7
static inline bool button_vertical_mount( unsigned char rotation ) {
    return rotation >= BUTTON_ROT_FLOOR;
}
// Direction from a floor/ceiling button's cell to its support: below for
// floor variants (4/6), above for ceiling variants (5/7). Same numeric
// mount encoding as levers.
static inline glm::ivec3 button_vertical_support_dir( unsigned char rotation ) {
    return glm::ivec3( 0, ( rotation == BUTTON_ROT_CEILING || rotation == BUTTON_ROT_CEILING_X ) ? 1 : -1, 0 );
}
// World-baked pixel shape of a floor/ceiling button. The canonical wall
// plate is x-wide/y-tall/z-thin; tipping it onto a horizontal mount makes
// y the thickness axis and the wall height the other horizontal axis.
// Powered plates keep the pixel touching the mount (bottom on floors, top
// on ceilings) and thin from 2px to 1px.
static inline void button_vertical_shape( const Block *block, unsigned char rotation, bool powered, short scale[ 3 ], short offset[ 3 ] ) {
    const bool ceiling = rotation == BUTTON_ROT_CEILING || rotation == BUTTON_ROT_CEILING_X;
    const bool x_axis = rotation >= BUTTON_ROT_FLOOR_X;
    const short thickness = powered ? 1 : block->scale.z;
    scale[ 0 ] = x_axis ? block->scale.x : block->scale.y;
    scale[ 1 ] = thickness;
    scale[ 2 ] = x_axis ? block->scale.y : block->scale.x;
    offset[ 0 ] = x_axis ? block->offset.x : block->offset.y;
    offset[ 1 ] = ceiling ? static_cast<short>( 16 - thickness ) : 0;
    offset[ 2 ] = x_axis ? block->offset.y : block->offset.x;
}
// Icon/pickup shape for a button item: the def box sits against the mount
// face (offset z 0, thin), but the item shows MC's button_inventory model —
// a small centered 6x4x4 button. Returns 1 box.
int button_icon_boxes( BlockBox out[ ICON_MAX_BOXES ] );

// ---- Standing signs ---------------------------------------------------------
// The two definition-space boxes of a standing sign: box 0 is the 16x9x2
// board plate at the top of the cell (offset y 7, matching the wall sign's
// plate), box 1 the 2x7x2 post under its middle. The post's top is coplanar
// with the board's bottom quad — skip_faces drops it — and its bottom sits
// coplanar on the supporting block's top face, so that cap is skipped too.
// Every lateral quad samples its side tile at the model-space rows/cols it
// covers (tex_offset = -offset), so the tile lays the board band over the
// post column; the shader yaws the pair with face_shift like fences/stairs.
#define SIGN_MAX_BOXES 3
int standing_sign_boxes( BlockBox out[ SIGN_MAX_BOXES ] );

// ---- Hanging signs ----------------------------------------------------------
// The three definition-space boxes of a hanging sign: box 0 is the same
// 16x9x2 board plate the standing sign mounts, parked at the bottom of the
// cell (y 0..8); boxes 1-2 are 3x7x3 chain strands rising from the board's
// top edge to the cell's top face (the support sits overhead). The strands'
// caps are skipped — top is coplanar with the support's bottom face, bottom
// with the board's top quad. The shader yaws the trio with face_shift like
// the standing pair.
int hanging_sign_boxes( BlockBox out[ SIGN_MAX_BOXES ] );

// ---- Lanterns ---------------------------------------------------------------
// The two rendered definition-space boxes of a standing lantern (MC's
// template_lantern): the 6x7x6 body on the cell floor and the 4x2x4 lid on
// its top — the bail handle is emitted separately as a diagonal cross on
// the Flowers channel, not a solid box. The lid's bottom cap is skipped
// (buried in the body's top quad); the body's bottom cap is culled at
// emit time only against opaque supports.
#define LANTERN_MAX_BOXES 2
int lantern_boxes( BlockBox out[ LANTERN_MAX_BOXES ] );
// The pick/outline model: the body plus the 4x4x4 union of lid + bail —
// the bail's crossed quads span ~4px, wider than the lid's own box.
int lantern_pick_boxes( BlockBox out[ LANTERN_MAX_BOXES ] );

// ---- Lightning rods ---------------------------------------------------------
// The two definition-space boxes of a lightning rod: the 2-wide shaft
// (y 0..12) and the 4x4 head (y 12..16). The shaft's top cap is skipped
// (buried in the head); its bottom cap is culled at emit time only
// against opaque supports — over glass the underside draws. The same
// pair is the isometric item icon.
#define ROD_MAX_BOXES 2
int lightning_rod_boxes( BlockBox out[ ROD_MAX_BOXES ] );
// The two definition-space boxes of an end rod: the 4x4x4 bulb base
// (y 0..4) and the 2-wide shaft on it (y 4..16). The shaft's bottom cap
// is skipped (buried in the bulb); the bulb's bottom cap is culled at
// emit time only against opaque supports. The same pair is the
// isometric item icon.
int end_rod_boxes( BlockBox out[ ROD_MAX_BOXES ] );

// ---- Dragon eggs -------------------------------------------------------------
// The stepped egg model: eight centred horizontal slices growing from a 6px
// foot to a 14px lower equator and tapering back to a 4px tip, the silhouette
// of Minecraft's classic eight-tier dragon egg renderer. Adjacent slices
// share exact planes and their horizontal caps form the stepped exterior,
// so no faces are skipped; the same boxes are the ray pick model and the
// isometric item icon.
#define DRAGON_EGG_MAX_BOXES 8
int dragon_egg_boxes( BlockBox out[ DRAGON_EGG_MAX_BOXES ] );

// ---- End portal frames -------------------------------------------------------
// The frame model (MC's end_portal_frame): box 0 is the full-footprint
// 16x13x16 base. With an eye seated (the END_PORTAL_FRAME_EYE display
// variant) box 1 is the 8x3x8 eye cube centred on top, rising from y 13
// to the cell top; its bottom cap is skipped. The same boxes are the
// collision/pick/outline model.
#define END_PORTAL_FRAME_MAX_BOXES 2
int end_portal_frame_boxes( bool has_eye, BlockBox out[ END_PORTAL_FRAME_MAX_BOXES ] );

// ---- Anvils ------------------------------------------------------------------
// The anvil model (Java's template_anvil), in definition space with the long
// axis along z: box 0 is the 12x4x12 base plate, box 1 the 8x1x10 foot on it,
// box 2 the 4x5x8 waist column and box 3 the 10x6x16 top slab. The top slab
// spans the full z extent because the anvil_top tile's content (cols 3-12)
// runs the full v height — position-based sampling then keeps the stripe on
// the slab's long axis. The foot's bottom cap and the waist's two caps are
// buried (skipped); the same boxes are the collision/pick/outline model.
// rotation is a plain yaw applied by the mesher's face_shift, so world-space
// consumers rotate these boxes with block_rotate_box like signs.
#define ANVIL_MAX_BOXES 4
int anvil_boxes( BlockBox out[ ANVIL_MAX_BOXES ] );
// World-space anvil boxes: the def-space model yawed by `yaw`
// (block_yaw( block, rotation )).
int anvil_world_boxes( unsigned char yaw, BlockBox out[ ANVIL_MAX_BOXES ] );

// Placement yaw for anvils: MC's anvil facing is the player's facing turned
// clockwise, so the long axis lies perpendicular to the view — the yaw bucket
// getPlacedRotation computes, turned one quarter (angle_H 0 looks along -z;
// rotation 1 turns the def's z-long model x-long).
static inline unsigned char anvil_placed_yaw( unsigned char yaw_bucket ) {
    return static_cast<unsigned char>( ( yaw_bucket + 1 ) & 3 );
}

// ---- Cauldrons ---------------------------------------------------------------
// The vessel model, axisymmetric in definition/world space: box 0 is the
// 16x4x16 floor plate, boxes 1-4 the west/east/back/front walls (2px thick,
// full height). WATER_CAULDRON and LAVA_CAULDRON add box 5, a thin fluid
// plate inside the walls with its surface at y=13. The first five boxes are
// also the collision/pick/outline model — the interior is enterable and rays
// can hit the inner floor. Position-based texture sampling reassembles the
// full-width side/rim tiles across the separate wall boxes.
#define CAULDRON_COLLISION_BOXES 5
#define CAULDRON_MAX_BOXES 6
int cauldron_boxes( BlockID id, BlockBox out[ CAULDRON_MAX_BOXES ] );
static inline int cauldron_collision_boxes( BlockBox out[ CAULDRON_COLLISION_BOXES ] ) {
    return cauldron_boxes( CAULDRON, out );
}
// Icon draw order for the cauldron boxes. Icons have no depth test and draw
// in box order, so the far (back/west) walls go first and the near
// (east/front) walls last — otherwise the back wall's inner face overdraws
// the east wall's outer face. Maps icon box index -> cauldron_boxes index.
static inline int cauldron_icon_model_box( BlockID id, int icon_index ) {
    static const int empty_order[ CAULDRON_COLLISION_BOXES ] = { 3, 1, 0, 2, 4 };
    static const int filled_order[ CAULDRON_MAX_BOXES ] = { 3, 1, 0, 5, 2, 4 };
    return ( id == WATER_CAULDRON || id == LAVA_CAULDRON ) ? filled_order[ icon_index ] : empty_order[ icon_index ];
}
// Per-box faces for the cauldron model. `face` starts from the def's ordinary
// side/top/bottom textures; interior vertical faces and the inner floor use
// cauldron_inner, and a filled cauldron's box 5 uses the fluid's still tile.
static inline void cauldron_box_faces( const Block *block, int box_index, unsigned short face[ NUM_FACES_IN_CUBE ] ) {
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        face[ f ] = block->textures[ FACE_BACK ];
    }
    face[ FACE_TOP ] = block->textures[ FACE_TOP ];
    face[ FACE_BOTTOM ] = block->textures[ FACE_BOTTOM ];
    if ( box_index == 0 ) {
        face[ FACE_TOP ] = TEX_CAULDRON_INNER;
        return;
    }
    if ( box_index >= 1 && box_index <= 4 ) {
        static const int inner_face[ 5 ] = { 0, FACE_RIGHT, FACE_LEFT, FACE_FRONT, FACE_BACK };
        face[ inner_face[ box_index ] ] = TEX_CAULDRON_INNER;
        return;
    }
    const TextureID fluid = block->id == LAVA_CAULDRON ? TEX_LAVA_STILL : TEX_CAULDRON_WATER;
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        face[ f ] = fluid;
    }
}
// ---- Campfires ---------------------------------------------------------------
// The campfire model (Java's template_campfire), in definition space with
// the placement yaw applied by the mesher's face_shift like signs: boxes
// 0-1 are the low west/east logs running along z (x 1-5 and 11-15, y
// 0-4), boxes 2-3 the back/front logs running along x stacked on them
// (z 1-5 and 11-15, y 3-7), and box 4 the 6x1x16 coal bed plate between
// (x 5-11, y 0-1). The flames are emitted separately as a diagonal
// crossed quad on the Flowers channel (block_mesh_emit.cpp), not from
// this list. The bed's two x faces are skip_faces'd — coplanar with the
// side logs' inner faces. The boundary faces (log end caps, bed ends,
// the y=0 undersides) are culled at emit time only against covering
// neighbors — Java's cullface — so they stay drawn through transparent
// ones. Collision/pick/outline use the def's 16x7x16 single box, MC's
// campfire shape — no per-part model there.
#define CAMPFIRE_MAX_BOXES 5
int campfire_boxes( BlockBox out[ CAMPFIRE_MAX_BOXES ] );
// The icon model: the five world boxes plus a sixth — an axis-aligned
// plate through the ring's middle carrying the flame tile so the
// isometric icon reads as a lit campfire (the world model's flames are
// crossed quads the icon can't draw). Returns CAMPFIRE_ICON_BOXES.
#define CAMPFIRE_ICON_BOXES 6
int campfire_icon_boxes( BlockBox out[ CAMPFIRE_ICON_BOXES ] );
// Icon draw order for the campfire boxes, far-to-near for the iso
// painter pass (icons have no depth test): the west log and back log
// first, then the coal bed and fire plate inside the ring, then the
// nearer east/front logs over them. Maps icon box index ->
// campfire_icon_boxes index (5 is the fire plate).
static inline int campfire_icon_model_box( int icon_index ) {
    static const int order[ CAMPFIRE_ICON_BOXES ] = { 0, 2, 4, 5, 1, 3 };
    return order[ icon_index ];
}
// Per-box faces for the campfire model and the icon's extra plate. The
// def's slots supply the three authored tiles: bottom = campfire_log
// (bark top rows, the 4x4 end-cut patch at cols 0-3 rows 4-7, charcoal
// base), side = campfire_log_lit (bark + animated embers), top =
// campfire / soul_campfire (the flame sheet). Java's per-face UV
// windows are reproduced with composed tiles: the end caps sample
// campfire_log_end's relocated cut patches, the log tops and lower-log
// undersides campfire_log_top's all-bark strip, the coal bed's surface
// campfire_coals / soul_campfire_coals (the lit tile's ember band
// transposed onto the up face), and its underside campfire_dark.
static inline void campfire_box_faces( const Block *block, int box_index, unsigned short face[ NUM_FACES_IN_CUBE ] ) {
    if ( box_index >= CAMPFIRE_MAX_BOXES ) {
        // The icon-only fire plate: the flame tile on its two broad
        // faces only — its 1px rim would draw a stray strip of flame
        // texels along the top and ends.
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            face[ f ] = TEX_AIR;
        }
        face[ FACE_FRONT ] = block->textures[ FACE_TOP ];
        face[ FACE_BACK ] = block->textures[ FACE_TOP ];
        return;
    }
    const unsigned short lit = block->textures[ FACE_BACK ];
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        face[ f ] = block->textures[ FACE_BOTTOM ];
    }
    if ( box_index < 4 ) {
        face[ FACE_TOP ] = TEX_CAMPFIRE_LOG_TOP;
        if ( box_index < 2 ) {
            // z-logs (west/east): the face into the fire pit is lit_log;
            // the underside is bark like Java's #log rows 0-3 — sampling
            // `log` straight would hit the tile's transparent band.
            face[ box_index == 0 ? FACE_RIGHT : FACE_LEFT ] = lit;
            face[ FACE_BACK ] = TEX_CAMPFIRE_LOG_END;
            face[ FACE_FRONT ] = TEX_CAMPFIRE_LOG_END;
            face[ FACE_BOTTOM ] = TEX_CAMPFIRE_LOG_TOP;
        } else {
            // x-logs (back/front) float over the fire: lit_log on both
            // side faces and the ember underside.
            face[ FACE_BACK ] = lit;
            face[ FACE_FRONT ] = lit;
            face[ FACE_LEFT ] = TEX_CAMPFIRE_LOG_END;
            face[ FACE_RIGHT ] = TEX_CAMPFIRE_LOG_END;
            face[ FACE_BOTTOM ] = lit;
        }
        return;
    }
    // Coal bed: the animated ember band on top, charcoal under, dark
    // end grain on the cut ends (both x faces are skip_faces'd).
    face[ FACE_TOP ] = block->id == SOUL_CAMPFIRE ? TEX_SOUL_CAMPFIRE_COALS : TEX_CAMPFIRE_COALS;
    face[ FACE_BOTTOM ] = TEX_CAMPFIRE_DARK;
}
// ---- Hoppers ----------------------------------------------------------------
// The seven-box hopper model, in the facing's own pixel space: box 0 is the
// 16x1x16 bowl floor at y 10..11, boxes 1-4 the 2px bowl walls rising to
// the cell top, box 5 the middle funnel section (8x6x8), and box 6 the
// spout. rotation uses the piston encoding (piston_facing_dir): 0-3 are
// the side facings with the canonical spout poking out +z — the mesher's
// face_shift and pick-time block_rotate_box apply the yaw like signs —
// while PISTON_ROTATE_DOWN (5) emits the world-baked down-facing model
// (face_shift >= 4 is a shader no-op). skip_faces drops the quads buried
// in a neighbouring box of the same model.
#define HOPPER_MAX_BOXES 7
int hopper_boxes( unsigned char rotation, BlockBox out[ HOPPER_MAX_BOXES ] );
// The pick/collision model: the rendered boxes yawed to world
// space for the side facings (the down model is world-baked already).
int hopper_pick_boxes( unsigned char rotation, BlockBox out[ HOPPER_MAX_BOXES ] );
// The selection-outline model: three boxes so the wireframe doesn't seam
// — the whole bowl top (16x6x16 at y 10..16), the funnel middle, and the
// spout, yawed like hopper_pick_boxes for the side facings.
#define HOPPER_OUTLINE_BOXES 3
int hopper_outline_boxes( unsigned char rotation, BlockBox out[ HOPPER_OUTLINE_BOXES ] );
// Icon draw order for the hopper boxes, far-to-near for the iso view
// (icons have no depth test and draw in box order): spout and funnel
// behind, then the bowl floor (its top quad covers every wall's
// footprint), then the walls far-to-near — west before north (west's
// inner face is nearer over the z 0..2 strip the north wall occupies),
// and south before east (south's +x end hides behind the nearer east
// wall). Maps icon box index -> hopper_boxes index.
static inline int hopper_icon_model_box( int icon_index ) {
    static const int order[ HOPPER_MAX_BOXES ] = { 6, 5, 0, 1, 3, 4, 2 };
    return order[ icon_index ];
}
// Per-box faces for the hopper model: the bowl floor's top face draws
// hopper_inside (the def's bottom slot), the wall rims hopper_top (the
// def's top slot), and everything else hopper_outside (the def's side
// slots).
static inline void hopper_box_faces( const Block *block, int box_index, unsigned short face[ NUM_FACES_IN_CUBE ] ) {
    for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
        face[ f ] = block->textures[ FACE_BACK ];
    }
    if ( box_index == 0 ) {
        face[ FACE_TOP ] = block->textures[ FACE_BOTTOM ];
    } else if ( box_index >= 1 && box_index <= 4 ) {
        face[ FACE_TOP ] = block->textures[ FACE_TOP ];
    }
}
// Icon/pickup shape for a hopper item: the down-facing model reads as a
// hopper in the iso slot. Returns HOPPER_MAX_BOXES.
int hopper_icon_boxes( BlockBox out[ HOPPER_MAX_BOXES ] );

// ---- Levers -----------------------------------------------------------------
// The two-box lever model (cobblestone base + wood stick). rotation encodes
// the mount, not a plain yaw: 0-3 are wall yaws on the canonical -z-wall
// model (needs_place_on_any_solid.front — the mesher's face_shift and
// pick-time block_rotate_box apply the yaw like signs), while
// LEVER_ROT_FLOOR/CEILING (z-axis) and LEVER_ROT_FLOOR_X/CEILING_X (x-axis)
// emit world-baked floor/ceiling models — face_shift >= 4 applies no shader
// transform, the piston up/down precedent. powered shifts the stick ~4px
// along the throw axis so the on/off state reads in-world. Box 0 is the
// base, box 1 the stick; skip_faces drops the quads coplanar with the
// mount surface or buried in the base.
#define LEVER_ROT_FLOOR 4
#define LEVER_ROT_CEILING 5
#define LEVER_ROT_FLOOR_X 6
#define LEVER_ROT_CEILING_X 7
#define LEVER_MAX_BOXES 2
// The direction from a floor/ceiling lever's cell to the block it mounts
// on: floor variants (4/6) the block below, ceiling variants (5/7) the
// block above. Wall mounts (0-3) instead use the generic
// needs_place_on_any_solid.front side-face lookup (the button convention).
static inline glm::ivec3 lever_vertical_support_dir( unsigned char rotation ) {
    return glm::ivec3( 0, ( rotation == LEVER_ROT_CEILING || rotation == LEVER_ROT_CEILING_X ) ? 1 : -1, 0 );
}
int lever_boxes( unsigned char rotation, bool powered, BlockBox out[ LEVER_MAX_BOXES ] );
// The pick/outline model: the rendered pair yawed to world space for wall
// mounts (floor/ceiling boxes are world-baked already).
int lever_pick_boxes( unsigned char rotation, bool powered, BlockBox out[ LEVER_MAX_BOXES ] );
// Icon/pickup shape: the floor model, stick unthrown. Returns LEVER_MAX_BOXES.
int lever_icon_boxes( BlockBox out[ LEVER_MAX_BOXES ] );

// ---- Fire -------------------------------------------------------------------
// The pick/outline box covering the region the fire texture actually
// draws: FIRE's crossed quads span the full cell but fire_0 frame 0's
// opaque rows end 3px below the top (16x13x16); soul fire draws inside
// its def box (its scale/offset). Returns 1.
int fire_pick_boxes( const Block *block, BlockBox out[ FENCE_MAX_BOXES ] );

// ---- Scaffolding ------------------------------------------------------------
// The frame model (MC's scaffolding): box 0 is the 16x2x16 platform plate
// at the cell top (y 14..16), boxes 1-4 the four 2x16x2 corner legs, and —
// only when the cell below isn't scaffolding — box 5 the 16x2x16 lattice
// plate at the cell bottom (y 0..2). `nmask` carries a FACE_* bit per
// direction whose boundary faces are buried: the four lateral bits mean
// "neighbor is scaffolding or covers the shared face" (gathered by the
// mesher, since the halo read is needed); FACE_BOTTOM means "the cell
// below is scaffolding or covers the shared face", which drops the
// bottom plate. The same nmask feeds ray picking — the frame boxes are
// the pick shape (scaffolding_pick_boxes adds lateral panels while
// holding scaffolding), so the interior is click-through. Leg caps are
// always skipped — the top is buried in the platform plate and the bottom
// in the base plate or the next leg cap down.
// The collision model is unrelated: a single lip box at the cell top with
// agent-aware filtering (collision.cpp, scaffold_box_active).
#define SCAFFOLDING_MAX_BOXES 6
int scaffolding_boxes( unsigned nmask, BlockBox out[ SCAFFOLDING_MAX_BOXES ] );
// Pick shape: the frame boxes plus, while `side_panels`, four
// zero-thickness panels covering the lateral cell faces — appended last,
// in x=0, x=16, z=0, z=16 plane order. The panels make the whole side
// face clickable while holding scaffolding (change_block reads the hit
// face to tell a side click from a top click); without them mid-face
// interior rays pass through to the blocks behind. Pick-only — never
// drawn. A panel hit must report the cell face it stands for, not the
// slab-test entry face.
#define SCAFFOLDING_PICK_PANEL_BOXES 4
#define SCAFFOLDING_PICK_MAX_BOXES ( SCAFFOLDING_MAX_BOXES + SCAFFOLDING_PICK_PANEL_BOXES )
int scaffolding_pick_boxes( unsigned nmask, bool side_panels, BlockBox out[ SCAFFOLDING_PICK_MAX_BOXES ] );

// ---- Item icons -------------------------------------------------------------
// Icon-space yaw for the item/pickup model: panes (hides_self_same_rot —
// the symmetric flat plate) author the def plate thin in z, which reads
// edge-on in the held pose and lays the broad face across the iso FRONT,
// so the icon turns it 90 — thin in x, broad face on the iso RIGHT like
// fences/bars/gates. block_icon_boxes emits the yawed box; drawn faces
// sample textures through block_icon_face. Returns 0 for everything else.
static inline unsigned char block_icon_yaw( const Block *block ) {
    return block->hides_self_same_rot ? BLOCK_ROTATE_90 : 0;
}
// The def-space face an icon-space drawn face samples — the FACE_ROTATE_90
// remap a placed yaw-1 pane gets from the mesh shader's face_shift, or the
// identity for un-yawed icons (block_icon_yaw).
static inline int block_icon_face( const Block *block, int face ) {
    return block_icon_yaw( block ) == BLOCK_ROTATE_90 ? FACE_ROTATE_90[ face ] : face;
}
// The icon-space tex_offset for a block_icon_boxes box. The multi-box
// convention samples the texels the box covers (-offset), but a yawed icon
// rotates the def's tex_offset with the geometry: side faces take their
// u-shift from tex_offset[face normal], so yawing the plate 90 moves the
// pane's strip window onto the drawn z-normal edges and leaves the drawn
// x-normal broad faces on the full tile, like a placed yaw-1 pane.
static inline glm::vec3 block_icon_tex_offset( const Block *block, const BlockBox &box, int box_index ) {
    if ( block->is_campfire ) {
        const int model = campfire_icon_model_box( box_index );
        if ( model < 4 ) {
            // The log boxes sample campfire_log's bark band at the
            // tile's top rows (tex_offset_y = -12) like the placed
            // model — the -offset default would land on the tile's
            // dark base rows at these y windows.
            return glm::vec3( static_cast<float>( -box.offset[ 0 ] ), -12.0f, static_cast<float>( -box.offset[ 2 ] ) );
        }
        if ( model == 5 ) {
            // The fire plate samples the flame tile whole: its broad
            // FRONT face takes the u shift from the z component, so a
            // -offset there would split the flame down the middle and
            // wrap the halves to the plate's edges.
            return glm::vec3( 0.0f );
        }
    }
    if ( block_icon_yaw( block ) == BLOCK_ROTATE_90 ) {
        return glm::vec3( static_cast<float>( block->tex_offset.z ), static_cast<float>( block->tex_offset.y ), static_cast<float>( block->tex_offset.x ) );
    }
    return glm::vec3( static_cast<float>( -box.offset[ 0 ] ), static_cast<float>( -box.offset[ 1 ] ), static_cast<float>( -box.offset[ 2 ] ) );
}
// Per-box icon face fixups: the lever's stick box (box 1) draws spruce on
// every face — the same override the placed model gets in
// block_mesh_emit.cpp. Everything else keeps the def faces the caller
// already filled through block_icon_face.
static inline void block_icon_box_faces( const Block *block, int box_index, unsigned short face[ NUM_FACES_IN_CUBE ] ) {
    if ( block->is_lever && box_index == 1 ) {
        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            face[ f ] = TEX_PLANKS_SPRUCE;
        }
    }
    // Anvil boxes 0-2 cap with the base tile — only the top slab's up face
    // shows the damaged top tile (the placed model's rule).
    if ( block->is_anvil && box_index < 3 ) {
        face[ FACE_TOP ] = block->textures[ FACE_BOTTOM ];
    }
    if ( block->is_cauldron ) {
        cauldron_box_faces( block, cauldron_icon_model_box( block->id, box_index ), face );
    }
    if ( block->is_campfire ) {
        campfire_box_faces( block, campfire_icon_model_box( box_index ), face );
    }
    if ( block->is_hopper ) {
        hopper_box_faces( block, hopper_icon_model_box( box_index ), face );
    }
}
// The model-space boxes a block's item icon draws: stairs their
// stairs_icon_boxes, fences a connected z segment (fence_icon_boxes),
// gates the closed leaf spanning z (fence_gate_icon_boxes), buttons the
// centered button_inventory box (button_icon_boxes), dragon eggs the
// stepped egg slices (dragon_egg_boxes), panes the def plate
// yawed 90 (block_icon_yaw), scaffolding the frame without the base
// plate (scaffolding_boxes with the covered-below nmask bit, plate
// ordered last since icons draw in box order). Returns the
// box count — 0 for blocks whose icon is their single def box
// (Block::scale/offset/tex_offset), which callers draw through the
// non-box path.
int block_icon_boxes( const Block *block, BlockBox out[ ICON_MAX_BOXES ] );

// ---- Slabs ------------------------------------------------------------------
// Half slabs store the vertical half in rotation bit 2 — the same bit the
// stair top half and gate/door flags reuse on their own types. The yaw bits
// are meaningless on a slab, so block_yaw masks the whole rotation away.
#define BLOCK_ROTATE_SLAB_TOP BLOCK_ROTATE_STAIRS_TOP

// ---- Doors -----------------------------------------------------------------
// Doors share the gate's flag bit: the lower half's rotation bit 2 is the
// open flag, the upper's is hinge-right; bits 0-1 of both hold the slab's
// current yaw (the facing it would have if placed with that yaw). The door's
// placement facing F is recovered by the toggle logic only.
#define BLOCK_ROTATE_DOOR_FLAG 4

// World yaw of the door slab: closed it's the placement facing; open it
// swings 90° — +1 for a left hinge, -1 for a right one (MC's door shape
// table: an open door equals the closed slab of a neighbouring facing).
static inline unsigned char door_yaw( unsigned char facing, bool open, bool hinge_right ) {
    return open ? static_cast<unsigned char>( ( facing + ( hinge_right ? 3 : 1 ) ) & 3 ) : facing;
}

// Per-half rotations for a door state: lower = yaw|open, upper = yaw|hinge.
static inline void door_rotations( unsigned char facing, bool open, bool hinge_right, unsigned char &lower_rot, unsigned char &upper_rot ) {
    const unsigned char yaw = door_yaw( facing, open, hinge_right );
    lower_rot = static_cast<unsigned char>( yaw | ( open ? BLOCK_ROTATE_DOOR_FLAG : 0 ) );
    upper_rot = static_cast<unsigned char>( yaw | ( hinge_right ? BLOCK_ROTATE_DOOR_FLAG : 0 ) );
}

// Recover the placement facing from a door pair's rotations.
static inline unsigned char door_facing( unsigned char lower_rot, unsigned char upper_rot ) {
    const unsigned char yaw = lower_rot & 3;
    if ( !( lower_rot & BLOCK_ROTATE_DOOR_FLAG ) ) {
        return yaw; // closed: the yaw IS the facing
    }
    return static_cast<unsigned char>( ( yaw + ( ( upper_rot & BLOCK_ROTATE_DOOR_FLAG ) ? 1 : 3 ) ) & 3 );
}

// A tall plant is a two-cell foliage pair (tall grass): the lower and
// upper halves link through tall_plant_partner, exactly one flagged
// is_tall_plant_upper.
static inline bool block_is_tall_plant( const Block *b ) {
    return b->tall_plant_partner != LAST_BLOCK_ID;
}

// Natural (decaying) leaves point at their player-placed twin.
static inline bool block_is_natural_leaf( const Block *b ) {
    return b->persistent_variant != LAST_BLOCK_ID;
}

// Player-placed (persistent) leaves point back at the natural variant.
static inline bool block_is_persistent_leaf( const Block *b ) {
    return b->natural_variant != LAST_BLOCK_ID;
}

// Fire blocks (regular and soul) — they pick/outline through
// fire_pick_boxes, the box covering the drawn flame region.
static inline bool block_is_fire( BlockID id ) {
    return id == FIRE || id == SOUL_FIRE;
}

// Any leaf, natural or persistent.
static inline bool block_is_leaf( BlockID id ) {
    const Block *b = block_definition_get_definition( id );
    return block_is_natural_leaf( b ) || block_is_persistent_leaf( b );
}

// The natural-spawn floor predicate, in pure block-id form: a mob can only
// materialize on a colliding, non-leaf block. mob_terrain::spawn_floor_at
// calls this, and the chunk shader's u_NoSpawnTex layer bitset is built
// from it — keep every "can spawn stand here" path on this one predicate.
static inline bool block_is_spawn_floor( BlockID id ) {
    return id < LAST_BLOCK_ID && !block_is_leaf( id ) && block_definition_get_definition( id )->collides_with_player;
}

// The natural id a placed/persistent leaf decays-as: natural leaves map to
// themselves, persistent leaves to their twin.
static inline BlockID block_natural_leaf_id( BlockID id ) {
    const Block *b = block_definition_get_definition( id );
    return block_is_persistent_leaf( b ) ? b->natural_variant : id;
}

// The block actually written to the world when a leaf item is placed:
// placing natural leaves always stores the persistent variant.
static inline BlockID block_placed_leaf_id( BlockID id ) {
    const Block *b = block_definition_get_definition( id );
    return block_is_natural_leaf( b ) ? b->persistent_variant : id;
}

// The inventory block for a multi-cell block: breaking or picking a door's
// or tall plant's upper half gives the lower's item; persistent leaves
// give the natural leaf item; a wall-mounted sign variant gives the shared
// standing-sign item.
static inline BlockID block_item_id( BlockID id ) {
    const Block *b = block_definition_get_definition( id );
    if ( b->is_door_upper ) {
        return b->door_partner;
    }
    if ( b->is_tall_plant_upper ) {
        return b->tall_plant_partner;
    }
    if ( b->is_bed_head ) {
        return b->bed_partner;
    }
    if ( block_is_persistent_leaf( b ) ) {
        return b->natural_variant;
    }
    if ( b->standing_variant != LAST_BLOCK_ID ) {
        return b->standing_variant;
    }
    // A double-chest half drops/picks the plain chest item — the merged
    // pair is two chests, not a distinct block.
    if ( block_is_chest_half( id ) ) {
        return CHEST;
    }
    // Filled cauldrons have no item form of their own: breaking or
    // pick-blocking one gives the empty cauldron item.
    if ( id == WATER_CAULDRON || id == LAVA_CAULDRON ) {
        return CAULDRON;
    }
    return id;
}

// The cell offset from a bed half to its partner: a foot's head cell sits
// one block in the placer's facing direction (rotation bits 0-1, yaw 0 =
// -z); a head's foot sits the same vector negated. Only meaningful for
// blocks with bed_partner set.
static inline glm::ivec3 block_bed_partner_dir( const Block *b, unsigned char rotation ) {
    static const int yaw_to_face[ 4 ] = { FACE_BACK, FACE_RIGHT, FACE_FRONT, FACE_LEFT };
    const int face = yaw_to_face[ rotation & 3 ];
    const glm::ivec3 dir( FACE_DIR_X_OFFSETS[ face ], FACE_DIR_Y_OFFSETS[ face ], FACE_DIR_Z_OFFSETS[ face ] );
    return b->is_bed_head ? -dir : dir;
}

// A sign-style item covers a floor block and a wall block: a side-face
// click (mount_dir horizontal) mounts the wall variant on the clicked
// block. Returns the yaw that attaches it, or -1 when the block has no
// wall variant or the clicked face isn't a wall mount — the caller then
// keeps the standing block.
static inline int block_wall_variant_rotation( const Block *block, const glm::ivec3 &mount_dir ) {
    if ( block->wall_variant == LAST_BLOCK_ID ) {
        return -1;
    }
    return block_mount_rotation( block_definition_get_definition( block->wall_variant ), mount_dir );
}

// The yaw part of a rotation for single-box consumers (collision, raycast,
// selection, debris): an open gate or toggled door keeps a yaw and must
// never reach the rotation >= 4 wall-torch branches. Slabs mask to 0 — their
// rotation is only the top-half bit (BLOCK_ROTATE_SLAB_TOP), which those
// consumers read off the raw rotation instead. Cake masks to 0 too — its
// rotation is the bite count, not an orientation — and so do rails, whose
// rotation is a rail shape (0-5, see common/rail.hpp), not a yaw. Bamboo
// masks to 0 as well — its rotation is a leaf tier (see is_bamboo), and
// the symmetric stalk box has no yaw to give. Hopper rotations of 4 or
// more (the world-baked down model) mask to yaw 0 for the same reason,
// as do floor/ceiling buttons (their world-baked mount models).
static inline unsigned char block_yaw( const Block *b, unsigned char rot ) {
    return ( b->is_fence_gate || b->is_door || b->is_stairs || b->is_slab ) ? ( rot & 3 )
         : ( b->is_cake || b->is_rail || b->is_bamboo || ( b->is_hopper && rot >= 4 ) || ( b->is_button && button_vertical_mount( rot ) ) ? 0 : rot );
}

// face_shift flag bits: the low nibble holds the yaw rotation (0-7).
#define BLOCK_COORDS_ROTATION_MASK 0xfu
// Mirror the unit cube so every quad faces inward (inward-facing shells).
#define BLOCK_COORDS_INSIDE_OUT 0x10u
// scale/offset/tex_offset are in 1/32 block instead of 1/16.
#define BLOCK_COORDS_HALF_PIXEL 0x20u
// Fluid cell: the vd_data_water cube's y=1 verts drop to the per-corner
// surface heights in fluid_h0/fluid_h (1/64 block units) and the flow
// texture animates along the surface gradient.
#define BLOCK_COORDS_FLUID 0x40u
// Ascending rail: the rotation nibble is the uphill direction (0=-z, 1=+x,
// 2=+z, 3=-x); the vertex shader raises each vertex's y by its coordinate
// along that axis so the 1px plate reads as a slope.
#define BLOCK_COORDS_SLOPE 0x80u
// Block-body (falling block / piston mover) instance at a fractional
// position: lit like terrain, but no per-cell random texture rotation (the
// cell changes mid-move, so the texture would pop).
#define BLOCK_COORDS_ENTITY 0x100u
// tex_offset is world-axis aligned on lateral faces: right/left u follows z
// and front/back u follows x. Legacy multi-box models use the historical
// swapped axes; new hollow models opt into the physical mapping so boxes
// reassemble one continuous texture across their seams.
#define BLOCK_COORDS_WORLD_TEXOFFSET 0x200u

// See world.cpp for vbl
typedef struct {
    float x;
    float y;
    float z;

    unsigned char mesh_x;
    unsigned char mesh_y;
    unsigned char mesh_z;
    // Fluid corner heights in 1/64 block units (BLOCK_COORDS_FLUID
    // instances only — free space otherwise). Corner order for fluid_h0 +
    // fluid_h[0..2] is (x=0,z=0),(x=1,z=0),(x=0,z=1),(x=1,z=1).
    unsigned char fluid_h0;

    unsigned short face[ NUM_FACES_IN_CUBE ];
    unsigned int packed_lighting[ NUM_FACES_IN_CUBE ];
    unsigned int face_shift;

    // Pixel values (0-16 range, offset can be slightly negative for outsets).
    // Uploaded as signed bytes; the shader divides by 16.0 to get floats.
    signed char scale_x;
    signed char scale_y;
    signed char scale_z;

    signed char offset_x;
    signed char offset_y;
    signed char offset_z;

    signed char tex_offset_x;
    signed char tex_offset_y;
    signed char tex_offset_z;

    // Corners (x=1,z=0),(x=0,z=1),(x=1,z=1) — see fluid_h0 above. Bound as
    // uvec3 at location 13 (world.cpp vbl_coords push_byte). Aligns the
    // struct to 4 bytes (stride = 68).
    unsigned char fluid_h[ 3 ];

} BlockCoords;

// The instance vbl in world.cpp binds locations 4-13 against this exact
// layout — grow fields only into the fluid_h0/fluid_h slots.
static_assert( sizeof( BlockCoords ) == 68, "BlockCoords stride must stay 68 (vbl_coords in world.cpp)" );

void block_adjust_coord_based_on_state( const Block *block, const BlockState *blockState, BlockCoords *blockCoord );
// The rotation a placement click produces, pure so both the mouse path
// (RepGame::getPlacedRotation — a thin wrapper feeding it the live
// selection/camera) and the MCP write path can share it. `mount_dir` is
// pos_create - pos_destroy (from the placed cell toward the clicked
// support's neighbour direction is the reverse — callers pass the
// support-to-cell vector), `face` the FACE_* the click hit on the support
// block, `hit_y_in_cell` the hit height within it (0-1), and pitch_deg the
// camera's vertical angle (pistons/observers face up/down past +-60).
unsigned char block_placement_rotation( const Block *block, float yaw_deg, float pitch_deg, const glm::ivec3 &mount_dir,
                                        int face, double hit_y_in_cell );

