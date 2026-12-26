#include "common/mouse_selection.hpp"
#include "common/block.hpp"
#include "common/rail.hpp"
#include "common/world.hpp"

MK_SHADER( selection_vertex );
MK_SHADER( selection_fragment );

#define SELECTION_SIZE_OFFSET ( 0.0003f )

constexpr static CubeFace vd_data_selection[] = {
    // x=right/left, y=top/bottom, z=front/back : 1/0
    { 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 0, FACE_BACK, CORNER_OFFSET_bbl }, // 0
    { 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 0, FACE_BACK, CORNER_OFFSET_bbr }, // 1
    { 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 1, FACE_BACK, CORNER_OFFSET_tbr }, // 2
    { 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 1, FACE_BACK, CORNER_OFFSET_tbl }, // 3

    { 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 0, FACE_FRONT, CORNER_OFFSET_bfl }, // 4
    { 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 0, FACE_FRONT, CORNER_OFFSET_bfr }, // 5
    { 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 1, FACE_FRONT, CORNER_OFFSET_tfr }, // 6
    { 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 1, FACE_FRONT, CORNER_OFFSET_tfl }, // 7

    { 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 0, FACE_LEFT, CORNER_OFFSET_bbl },  // 8
    { 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 0, FACE_RIGHT, CORNER_OFFSET_bbr }, // 9
    { 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 1, FACE_RIGHT, CORNER_OFFSET_tbr }, // 10
    { 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 1, FACE_LEFT, CORNER_OFFSET_tbl },  // 11

    { 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 0, FACE_LEFT, CORNER_OFFSET_bfl },  // 12
    { 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 0, FACE_RIGHT, CORNER_OFFSET_bfr }, // 13
    { 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 1, FACE_RIGHT, CORNER_OFFSET_tfr }, // 14
    { 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 1, FACE_LEFT, CORNER_OFFSET_tfl },  // 15

    { 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 1, FACE_BOTTOM, CORNER_OFFSET_bbl }, // 16
    { 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 1, FACE_BOTTOM, CORNER_OFFSET_bbr }, // 17
    { 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 0, FACE_TOP, CORNER_OFFSET_tbr },    // 18
    { 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 0, FACE_TOP, CORNER_OFFSET_tbl },    // 19

    { 0.0f - SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 0, FACE_BOTTOM, CORNER_OFFSET_bfl }, // 20
    { 1.0f + SELECTION_SIZE_OFFSET, 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 0, FACE_BOTTOM, CORNER_OFFSET_bfr }, // 21
    { 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0, 1, FACE_TOP, CORNER_OFFSET_tfr },    // 22
    { 0.0f - SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 1, 1, FACE_TOP, CORNER_OFFSET_tfl },    // 23

    { 0.5f, 1.0f + SELECTION_SIZE_OFFSET, 0.5f, /*Coords  Texture coords*/ 0.5f, 0.5f, FACE_TOP, CORNER_OFFSET_c },    // 24
    { 0.5f, 0.0f - SELECTION_SIZE_OFFSET, 0.5f, /*Coords  Texture coords*/ 0.5f, 0.5f, FACE_BOTTOM, CORNER_OFFSET_c }, // 25
    { 1.0f + SELECTION_SIZE_OFFSET, 0.5f, 0.5f, /*Coords  Texture coords*/ 0.5f, 0.5f, FACE_RIGHT, CORNER_OFFSET_c },  // 26
    { 0.5f, 0.5f, 1.0f + SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0.5f, 0.5f, FACE_FRONT, CORNER_OFFSET_c },  // 27
    { 0.0f - SELECTION_SIZE_OFFSET, 0.5f, 0.5f, /*Coords  Texture coords*/ 0.5f, 0.5f, FACE_LEFT, CORNER_OFFSET_c },   // 28
    { 0.5f, 0.5f, 0.0f - SELECTION_SIZE_OFFSET, /*Coords  Texture coords*/ 0.5f, 0.5f, FACE_BACK, CORNER_OFFSET_c },   // 29
};
#define VB_DATA_SIZE_SELECTION ( 4 * 6 + 6 )

void MouseSelection::init( const VertexBufferLayout &vbl_block, const VertexBufferLayout &vbl_coords ) {
    this->render_chain_mouse_selection.init( vbl_block, vbl_coords, vd_data_selection, VB_DATA_SIZE_SELECTION, ib_data_solid, IB_SOLID_SIZE );
    for ( int i = 0; i < FENCE_GATE_MAX_BOXES; i++ ) {
        const auto pair = this->render_chain_mouse_selection.create_instance( );
        this->entity[ i ] = pair.first;
        BlockCoords &blockCoords = pair.second;

        for ( int f = 0; f < NUM_FACES_IN_CUBE; f++ ) {
            blockCoords.face[ f ] = TEX_PLAYER_SELECTION;
        }
        blockCoords.x = 0;
        blockCoords.y = 0;
        blockCoords.z = 0;
        blockCoords.mesh_x = 1;
        blockCoords.mesh_y = 1;
        blockCoords.mesh_z = 1;

        // Instance 0 is the single-box outline; the rest hide at zero scale
        // until a multi-box model claims them.
        blockCoords.scale_x = i == 0 ? 16 : 0;
        blockCoords.scale_y = i == 0 ? 16 : 0;
        blockCoords.scale_z = i == 0 ? 16 : 0;

        blockCoords.offset_x = 0;
        blockCoords.offset_y = 0;
        blockCoords.offset_z = 0;

        blockCoords.tex_offset_x = 0;
        blockCoords.tex_offset_y = 0;
        blockCoords.tex_offset_z = 0;
    }
    this->shouldDraw = 0;

    this->break_progress = 0.0f;
    this->shader.init( &selection_vertex, &selection_fragment );
}
void MouseSelection::set_break_progress( const float progress ) {
    this->break_progress = progress;
}
void MouseSelection::hide( ) {
    this->shouldDraw = 0;
}
void MouseSelection::set_block( const World &world, const glm::ivec3 &pos, const bool shouldDraw, const BlockState &blockState ) {
    Block *block = block_definition_get_definition( blockState.id );
    this->shouldDraw = shouldDraw;
    // Multi-box models (stairs, fences) outline every sub-box; the neighbor
    // gathers below are the same reads collision.cpp/ray_traversal make, so
    // a neighbor change re-shapes the outline too.
    BlockBox boxes[ FENCE_GATE_MAX_BOXES ];
    int num_boxes = 0;
    if ( block->is_stairs ) {
        // The real stair boxes (slab + step + corner octet), already yawed
        // to world space by stairs_collision_boxes.
        static const glm::ivec3 stair_dirs[ 4 ] = {
            glm::ivec3( 0, 0, -1 ), glm::ivec3( 1, 0, 0 ), glm::ivec3( 0, 0, 1 ), glm::ivec3( -1, 0, 0 ),
        };
        int stair_rots[ 4 ];
        for ( int d = 0; d < 4; d++ ) {
            const BlockState neighbor = world.get_loaded_block( pos + stair_dirs[ d ] );
            stair_rots[ d ] = ( neighbor.id < LAST_BLOCK_ID && block_definition_get_definition( neighbor.id )->is_stairs ) ? neighbor.rotation : -1;
        }
        num_boxes = stairs_collision_boxes( blockState.rotation, stair_rots, boxes );
    } else if ( block->is_fence ) {
        // The pick boxes: the post plus one merged rail bar per connected
        // axis (the two rendered rails merged so the outline shows the same
        // box the ray hits), from the same connection gather collision.cpp
        // and chunk_mesh.cpp phase 2 do (unloaded cells don't connect).
        static const int conn_dir[ 4 ][ 4 ] = { // dx, dz, connect bit, along_x
            { 1, 0, FENCE_CONNECT_POS_X, 1 },
            { -1, 0, FENCE_CONNECT_NEG_X, 1 },
            { 0, 1, FENCE_CONNECT_POS_Z, 0 },
            { 0, -1, FENCE_CONNECT_NEG_Z, 0 },
        };
        unsigned connections = 0;
        for ( int d = 0; d < 4; d++ ) {
            const BlockState neighbor = world.get_loaded_block( pos + glm::ivec3( conn_dir[ d ][ 0 ], 0, conn_dir[ d ][ 1 ] ) );
            if ( neighbor.id != LAST_BLOCK_ID && fence_connects_to( block, neighbor.id, neighbor.rotation, conn_dir[ d ][ 3 ] ) ) {
                connections |= conn_dir[ d ][ 2 ];
            }
        }
        num_boxes = fence_pick_boxes( connections, boxes );
    } else if ( block->is_wall ) {
        // The rendered wall boxes (post + arms) — the same boxes the ray
        // hits, from the same mask gather collision.cpp does.
        const unsigned mask = wall_connection_mask( [ & ]( int dx, int dy, int dz ) {
            return world.get_loaded_block( pos + glm::ivec3( dx, dy, dz ) );
        } );
        num_boxes = wall_boxes( mask, boxes );
    } else if ( block->is_bars ) {
        // The rendered bars boxes (post + arms) — the same boxes the ray
        // hits, from the same mask gather collision.cpp does.
        const unsigned mask = bars_connection_mask( [ & ]( int dx, int dy, int dz ) {
            return world.get_loaded_block( pos + glm::ivec3( dx, dy, dz ) );
        } );
        num_boxes = bars_boxes( mask, boxes );
    } else if ( block->is_chorus_plant ) {
        // The rendered stem boxes (core + arms) — the same boxes the ray
        // hits, from the same mask gather collision.cpp does.
        const unsigned mask = chorus_connection_mask( [ & ]( int dx, int dy, int dz ) {
            return world.get_loaded_block( pos + glm::ivec3( dx, dy, dz ) );
        } );
        num_boxes = chorus_boxes( mask, boxes );
    } else if ( block->is_piston_head || ( block->is_piston && blockState.piston_extended != 0 ) ) {
        // The same two boxes the raycast hits and collision blocks with: a
        // head's plate + arm shaft, or an extended base's recessed body +
        // throat stub — world-space, so face_shift stays 0 below.
        num_boxes = block->is_piston_head ? piston_head_boxes( blockState.rotation, boxes ) //
                                        : piston_base_boxes( blockState.rotation, boxes );
    } else if ( block->is_standing_sign || block->is_hanging_sign ) {
        // The same board plate + post / chain strands the raycast hits and
        // chunk_mesh.cpp draws — yawed to world space like the stair boxes.
        num_boxes = block->is_standing_sign ? standing_sign_boxes( boxes ) : hanging_sign_boxes( boxes );
        for ( int i = 0; i < num_boxes; i++ ) {
            block_rotate_box( block_yaw( block, blockState.rotation ), &boxes[ i ] );
        }
    } else if ( block->is_lantern || block->is_lightning_rod || block->is_end_rod ) {
        // Lantern: body + lid/bail union; rods: rendered pair — the pick
        // model; axisymmetric, so no yaw remap.
        num_boxes = block->is_lantern ? lantern_pick_boxes( boxes ) : block->is_lightning_rod ? lightning_rod_boxes( boxes ) : end_rod_boxes( boxes );
    } else if ( block->is_dragon_egg ) {
        // The rendered stepped egg — the same boxes the raycast hits;
        // axisymmetric, so no yaw remap.
        num_boxes = dragon_egg_boxes( boxes );
    } else if ( block->is_end_portal_frame ) {
        // Base box plus the protruding eye when seated — the same boxes
        // the raycast hits; axisymmetric, so no yaw remap.
        num_boxes = end_portal_frame_boxes( blockState.display_id == END_PORTAL_FRAME_EYE, boxes );
    } else if ( block->is_anvil ) {
        // Base/foot/waist/top — the same boxes the raycast hits, yawed to
        // world space like the sign boxes.
        num_boxes = anvil_world_boxes( block_yaw( block, blockState.rotation ), boxes );
    } else if ( block->is_lever ) {
        // Base + stick — the same boxes the raycast hits, world-baked by
        // lever_pick_boxes for the mount.
        num_boxes = lever_pick_boxes( blockState.rotation, blockState.current_redstone_power != 0, boxes );
    } else if ( block->is_hopper ) {
        // Bowl + funnel + spout merged into three boxes so the wireframe
        // doesn't seam (the raycast itself still uses the detailed boxes).
        num_boxes = hopper_outline_boxes( blockState.rotation, boxes );
    } else if ( block_is_fire( blockState.id ) ) {
        // The drawn flame region — the same box the raycast hits.
        num_boxes = fire_pick_boxes( block, boxes );
    }
    if ( num_boxes > 0 ) {
        for ( int i = 0; i < FENCE_GATE_MAX_BOXES; i++ ) {
            BlockCoords &bc = this->render_chain_mouse_selection.get_instance( this->entity[ i ] );
            bc.x = pos.x;
            bc.y = pos.y;
            bc.z = pos.z;
            bc.face_shift = 0;
            if ( i < num_boxes ) {
                bc.scale_x = boxes[ i ].scale[ 0 ];
                bc.scale_y = boxes[ i ].scale[ 1 ];
                bc.scale_z = boxes[ i ].scale[ 2 ];
                bc.offset_x = boxes[ i ].offset[ 0 ];
                bc.offset_y = boxes[ i ].offset[ 1 ];
                bc.offset_z = boxes[ i ].offset[ 2 ];
            } else {
                bc.scale_x = 0;
                bc.scale_y = 0;
                bc.scale_z = 0;
            }
            this->render_chain_mouse_selection.invalidate( this->entity[ i ] );
        }
        this->selected_block_state = blockState;
        return;
    }
    // Single-box model: instance 0 is the whole outline, the rest collapse.
    for ( int i = 1; i < FENCE_GATE_MAX_BOXES; i++ ) {
        BlockCoords &bc = this->render_chain_mouse_selection.get_instance( this->entity[ i ] );
        bc.scale_x = 0;
        bc.scale_y = 0;
        bc.scale_z = 0;
        this->render_chain_mouse_selection.invalidate( this->entity[ i ] );
    }
    BlockCoords &blockCoords = this->render_chain_mouse_selection.get_instance( this->entity[ 0 ] );
    if ( blockCoords.x != pos.x ||                                    //
         blockCoords.y != pos.y ||                                    //
         blockCoords.z != pos.z ||                                    //
         !BlockStates_equal( blockState, this->selected_block_state ) //
    ) {
        blockCoords.x = pos.x;
        blockCoords.y = pos.y;
        blockCoords.z = pos.z;
        this->selected_block_state = blockState;

        blockCoords.scale_x = block->scale.x;
        blockCoords.scale_y = block->scale.y;
        blockCoords.scale_z = block->scale.z;

        blockCoords.offset_x = block->offset.x;
        blockCoords.offset_y = block->offset.y;
        blockCoords.offset_z = block->offset.z;

        // Pressed buttons/plates render thinner, so the selection box matches.
        if ( block->is_pressure_plate && blockState.current_redstone_power > 0 ) {
            blockCoords.scale_y = 1;
        } else if ( block->is_button && button_vertical_mount( blockState.rotation ) ) {
            short button_scale[ 3 ], button_offset[ 3 ];
            button_vertical_shape( block, blockState.rotation, blockState.current_redstone_power > 0, button_scale, button_offset );
            blockCoords.scale_x = static_cast<signed char>( button_scale[ 0 ] );
            blockCoords.scale_y = static_cast<signed char>( button_scale[ 1 ] );
            blockCoords.scale_z = static_cast<signed char>( button_scale[ 2 ] );
            blockCoords.offset_x = static_cast<signed char>( button_offset[ 0 ] );
            blockCoords.offset_y = static_cast<signed char>( button_offset[ 1 ] );
            blockCoords.offset_z = static_cast<signed char>( button_offset[ 2 ] );
        } else if ( block->is_button && blockState.current_redstone_power > 0 ) {
            blockCoords.scale_z = 1;
        }

        // Torches select on the wider 4px pick box (side mounts hug the wall).
        if ( block->is_torch ) {
            short torch_scale[ 3 ], torch_offset[ 3 ];
            torch_pick_shape( block, blockState.rotation, torch_scale, torch_offset );
            blockCoords.scale_x = torch_scale[ 0 ];
            blockCoords.scale_y = torch_scale[ 1 ];
            blockCoords.scale_z = torch_scale[ 2 ];
            blockCoords.offset_x = torch_offset[ 0 ];
            blockCoords.offset_y = torch_offset[ 1 ];
            blockCoords.offset_z = torch_offset[ 2 ];
        }

        // Ascending rails outline an 8px box, matching the pick path.
        if ( block->is_rail ) {
            blockCoords.scale_y = rail_pick_height_px( blockState );
        }

        // Top-half slab: the outline mirrors into the upper half of the cell.
        if ( block->is_slab && ( blockState.rotation & BLOCK_ROTATE_SLAB_TOP ) != 0 ) {
            blockCoords.offset_y = 16 - blockCoords.scale_y - blockCoords.offset_y;
        }

        // Eaten cake: each bite in rotation removes 2px off the +x edge.
        if ( block->is_cake ) {
            blockCoords.scale_x = static_cast<signed char>( blockCoords.scale_x - 2 * blockState.rotation );
        }

        blockCoords.face_shift = block_yaw( block, blockState.rotation );

        this->render_chain_mouse_selection.invalidate( this->entity[ 0 ] );
    }
}
void MouseSelection::draw( const Renderer &renderer, const glm::mat4 &mvp, const glm::vec3 &origin ) {
    if ( this->shouldDraw ) {
        this->shader.set_uniform_mat4f( "u_MVP", mvp );
        this->shader.set_uniform1f( "u_LineWidth", 3.0f );
        this->shader.set_uniform1f( "u_BreakProgress", this->break_progress );
        this->shader.set_uniform3f( "u_Origin", origin.x, origin.y, origin.z );
        this->render_chain_mouse_selection.draw( renderer, this->shader );
    }
}
void MouseSelection::destroy( ) {
    this->shader.destroy( );
}
