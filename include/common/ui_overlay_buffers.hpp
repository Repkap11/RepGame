#pragma once

#include "common/block.hpp"
#include "common/item.hpp"
#include "common/ui_overlay.hpp"

// Number of isometric faces rendered for a block icon (top, front, right).
#define ISOMETRIC_FACES 3

// Face indices used to look up block textures for isometric icons.
constexpr static int inventory_isometric_face[] = { FACE_TOP, FACE_FRONT, FACE_RIGHT };

// Vertex buffer for the in-hand held-block icon (lower-right corner). The
// non-isometric quad section is unused: flat held items draw through the
// extruded-sprite path (ItemEntities::draw_held).
#define VB_ISOMETRIC_QUAD_SIZE 16
// Isometric UVs match the chunk mesh's vd_data_solid conventions so icons
// sample textures the same way the world does: TOP u=x/v=z, FRONT u=1-x/v=y,
// RIGHT u=z/v=y (the previous top face sampled u=z/v=1-x, i.e. rotated 90°,
// which showed directional textures like piston sides on the wrong edge).
constexpr static UIOverlayVertex vb_isometric_quad_held[ VB_ISOMETRIC_QUAD_SIZE ] = {
    // Isometric
    { 0.5f, 0.625, { 1, 1 }, 1, ISO_FACE_TOP, { 1, 1, 1 } },   // 0
    { 0.0f, 0.8125f, { 0, 1 }, 1, ISO_FACE_TOP, { 0, 1, 1 } }, // 1
    { 1.0f, 0.8125f, { 1, 0 }, 1, ISO_FACE_TOP, { 1, 1, 0 } }, // 2
    { 0.5f, 1.0f, { 0, 0 }, 1, ISO_FACE_TOP, { 0, 1, 0 } },    // 3

    { 0.0f, 0.1875f, { 1, 0 }, 1, ISO_FACE_FRONT, { 0, 0, 1 } }, // 4
    { 0.0f, 0.8125f, { 1, 1 }, 1, ISO_FACE_FRONT, { 0, 1, 1 } }, // a
    { 0.5f, 0.0f, { 0, 0 }, 1, ISO_FACE_FRONT, { 1, 0, 1 } },    // 5
    { 0.5f, 0.625, { 0, 1 }, 1, ISO_FACE_FRONT, { 1, 1, 1 } },   // b

    { 0.5f, 0.0f, { 1, 0 }, 1, ISO_FACE_RIGHT, { 1, 0, 1 } },    // c
    { 0.5f, 0.625, { 1, 1 }, 1, ISO_FACE_RIGHT, { 1, 1, 1 } },   // d
    { 1.0f, 0.1875f, { 0, 0 }, 1, ISO_FACE_RIGHT, { 1, 0, 0 } }, // 6
    { 1.0f, 0.8125f, { 0, 1 }, 1, ISO_FACE_RIGHT, { 1, 1, 0 } }, // e

    // Quad — unused; flat held items draw through the extruded-sprite
    // path (ItemEntities::draw_held), the overlay chain only carries
    // isometric icons.
    { 0.5f, 0.0f + 0.24, { 1, 0 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } },    //
    { 0.5f, 0.625f + 0.24, { 0, 0 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } },  //
    { 1.0f, 0.1875f + 0.24, { 1, 1 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } }, //
    { 1.0f, 0.8125f + 0.24, { 0, 1 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } }  //
};

// Vertex buffer for inventory grid icons and the dragged item. The
// non-isometric quad section uses a plain unit quad (0,0)-(1,1) so flat
// icons fill the cell exactly, matching the inventory grid.
constexpr static UIOverlayVertex vb_isometric_quad_inventory[ VB_ISOMETRIC_QUAD_SIZE ] = {
    // Isometric
    { 0.5f, 0.625, { 1, 1 }, 1, ISO_FACE_TOP, { 1, 1, 1 } },   // 0
    { 0.0f, 0.8125f, { 0, 1 }, 1, ISO_FACE_TOP, { 0, 1, 1 } }, // 1
    { 1.0f, 0.8125f, { 1, 0 }, 1, ISO_FACE_TOP, { 1, 1, 0 } }, // 2
    { 0.5f, 1.0f, { 0, 0 }, 1, ISO_FACE_TOP, { 0, 1, 0 } },    // 3

    { 0.0f, 0.1875f, { 1, 0 }, 1, ISO_FACE_FRONT, { 0, 0, 1 } }, // 4
    { 0.0f, 0.8125f, { 1, 1 }, 1, ISO_FACE_FRONT, { 0, 1, 1 } }, // a
    { 0.5f, 0.0f, { 0, 0 }, 1, ISO_FACE_FRONT, { 1, 0, 1 } },    // 5
    { 0.5f, 0.625, { 0, 1 }, 1, ISO_FACE_FRONT, { 1, 1, 1 } },   // b

    { 0.5f, 0.0f, { 1, 0 }, 1, ISO_FACE_RIGHT, { 1, 0, 1 } },    // c
    { 0.5f, 0.625, { 1, 1 }, 1, ISO_FACE_RIGHT, { 1, 1, 1 } },   // d
    { 1.0f, 0.1875f, { 0, 0 }, 1, ISO_FACE_RIGHT, { 1, 0, 0 } }, // 6
    { 1.0f, 0.8125f, { 0, 1 }, 1, ISO_FACE_RIGHT, { 1, 1, 0 } }, // e

    // Quad
    { 0, 0, { 1, 0 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } }, //
    { 0, 1, { 1, 1 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } }, //
    { 1, 0, { 0, 0 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } }, //
    { 1, 1, { 0, 1 }, 0, ISO_FACE_FRONT, { 0, 0, 0 } }  //
};

#define IB_ISOMETRIC_QUAD_SIZE 24
constexpr static unsigned int ib_isometric_quad[ IB_ISOMETRIC_QUAD_SIZE ] = {
    // Top
    // 0, 3, 1, 3, 0, 2, 4, 7, 5, 7, 4, 6, 8, 11, 9, 11, 8, 10,
    0,  3,  1, //
    3,  0,  2, //

    4,  7,  5, //
    7,  4,  6, //

    8,  11, 9,  //
    11, 8,  10, //

    13, 12, 14, //
    13, 14, 15  //
};

// Icon instances a block needs: multi-box models (stairs, fences, gates)
// draw their real boxes so the icon reads as the shape, not a cube;
// everything else is one icon.
static inline int block_icon_box_count( const Block *block ) {
    BlockBox boxes[ ICON_MAX_BOXES ];
    const int n = block_icon_boxes( block, boxes );
    return n > 0 ? n : 1;
}

// Populates the block-specific fields of a UIOverlayInstance from a Block
// definition: is_isometric, tint, id_isos and the box's scale/offset. For
// multi-box icons box_index picks the box (see block_icon_box_count). The
// caller is responsible for setting screen position, size, z-order, and
// is_block.
inline void set_block_icon( UIOverlayInstance &inst, const Block *block, int box_index = 0 ) {
    inst.is_isometric = block->icon_is_isometric ? 1u : 0u;
    for ( int i = 0; i < 4; i++ ) {
        inst.tint[ i ] = 1.0f;
    }
    for ( int face = 0; face < ISOMETRIC_FACES; face++ ) {
        if ( !block->icon_is_isometric ) {
            // Like Reeds
            inst.id_isos[ face ] = block->icon_texture;
        } else if ( block->is_lever && box_index == 1 ) {
            // The lever's stick is spruce on every face — the same per-box
            // override the chunk mesh applies in block_mesh_emit.cpp.
            inst.id_isos[ face ] = TEX_PLANKS_SPRUCE;
        } else if ( block->is_anvil && box_index < 3 && inventory_isometric_face[ face ] == FACE_TOP ) {
            // The anvil's base/foot/waist cap with the base tile — the same
            // per-box top override the chunk mesh applies; only the top
            // slab shows the damaged-top tile.
            inst.id_isos[ face ] = block->textures[ FACE_BOTTOM ];
        } else if ( block->is_cauldron ) {
            unsigned short faces[ NUM_FACES_IN_CUBE ];
            cauldron_box_faces( block, cauldron_icon_model_box( block->id, box_index ), faces );
            inst.id_isos[ face ] = faces[ inventory_isometric_face[ face ] ];
        } else if ( block->is_hopper ) {
            // Bowl floor top = hopper_inside, wall rims = hopper_top —
            // the same per-box faces the chunk mesh applies.
            unsigned short faces[ NUM_FACES_IN_CUBE ];
            hopper_box_faces( block, hopper_icon_model_box( box_index ), faces );
            inst.id_isos[ face ] = faces[ inventory_isometric_face[ face ] ];
        } else if ( block->is_campfire ) {
            // Log bark/end caps, coal bed and the fire plate — the same
            // per-box faces the chunk mesh applies.
            unsigned short faces[ NUM_FACES_IN_CUBE ];
            campfire_box_faces( block, campfire_icon_model_box( box_index ), faces );
            inst.id_isos[ face ] = faces[ inventory_isometric_face[ face ] ];
        } else {
            // Like grass. block_icon_face maps the drawn face back to the
            // def face for yawed icons (panes draw the plate turned 90).
            inst.id_isos[ face ] = block->textures[ block_icon_face( block, inventory_isometric_face[ face ] ) ];
        }
    }
    BlockBox boxes[ ICON_MAX_BOXES ];
    if ( block_icon_boxes( block, boxes ) > 0 ) {
        const BlockBox &b = boxes[ box_index ];
        // The chunk multi-box convention: texture position follows the box's
        // world position (-offset); yawed icons rotate the def's tex_offset
        // instead (block_icon_tex_offset).
        const glm::vec3 tex_offset = block_icon_tex_offset( block, b, box_index );
        for ( int i = 0; i < 3; i++ ) {
            inst.block_scale[ i ] = b.scale[ i ];
            inst.block_offset[ i ] = b.offset[ i ];
            inst.block_tex_offset[ i ] = tex_offset[ i ];
        }
        return;
    }
    inst.block_scale[ 0 ] = block->scale.x;
    inst.block_scale[ 1 ] = block->scale.y;
    inst.block_scale[ 2 ] = block->scale.z;
    inst.block_offset[ 0 ] = block->offset.x;
    inst.block_offset[ 1 ] = block->offset.y;
    inst.block_offset[ 2 ] = block->offset.z;
    inst.block_tex_offset[ 0 ] = block->tex_offset.x;
    inst.block_tex_offset[ 1 ] = block->tex_offset.y;
    inst.block_tex_offset[ 2 ] = block->tex_offset.z;
}

// Populates the item-icon fields of a UIOverlayInstance from an ItemID:
// is_isometric, tint, and id_isos. Block items forward to their Block
// definition (isometric icons draw from the face textures); pure items draw
// flat with full-block scale. The caller is responsible for setting screen
// position, size, z-order, and is_block.
inline void set_item_icon( UIOverlayInstance &inst, ItemID item_id, int box_index = 0 ) {
    if ( !item_is_block( item_id ) ) {
        inst.is_isometric = 0u;
        for ( int i = 0; i < 4; i++ ) {
            inst.tint[ i ] = 1.0f;
        }
        const TextureID icon = item_icon_texture( item_id );
        for ( int face = 0; face < ISOMETRIC_FACES; face++ ) {
            inst.id_isos[ face ] = icon;
        }
        inst.block_scale[ 0 ] = 16;
        inst.block_scale[ 1 ] = 16;
        inst.block_scale[ 2 ] = 16;
        inst.block_offset[ 0 ] = 0;
        inst.block_offset[ 1 ] = 0;
        inst.block_offset[ 2 ] = 0;
        inst.block_tex_offset[ 0 ] = 0;
        inst.block_tex_offset[ 1 ] = 0;
        inst.block_tex_offset[ 2 ] = 0;
        return;
    }
    set_block_icon( inst, block_definition_get_definition( static_cast<BlockID>( item_id ) ), box_index );
}

// Icon instances an item needs — see block_icon_box_count.
inline int item_icon_box_count( ItemID item_id ) {
    if ( !item_is_block( item_id ) ) {
        return 1;
    }
    return block_icon_box_count( block_definition_get_definition( static_cast<BlockID>( item_id ) ) );
}

