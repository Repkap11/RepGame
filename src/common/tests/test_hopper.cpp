// Hopper tests: the container_ops insert/extract/CAS rules, the
// singleplayer hopper simulation (push/pull, the 8gt cooldown chain rule,
// the powered lock, double-chest reads, item-entity suction), placement
// rotation, the 7-box model, and the MapStorage hopper round trip.
#include "test_util.hpp"
#include "common/container_ops.hpp"
#include "common/container.hpp"
#include "common/hopper.hpp"
#include "common/hopper_sim.hpp"
#include "common/chest.hpp"
#include "common/furnace.hpp"
#include "common/net_containers.hpp"

static ContainerContents chest_blob( const InventorySlot &a, const InventorySlot &b ) {
    ContainerContents c;
    c.slots.assign( CHEST_SLOTS, InventorySlot{ LAST_BLOCK_ID, 0 } );
    c.slots[ 0 ] = a;
    c.slots[ 1 ] = b;
    return c;
}

static ContainerContents furnace_blob( const InventorySlot &in, const InventorySlot &fuel, const InventorySlot &out ) {
    ContainerContents c;
    c.slots.assign( FURNACE_INVENTORY_SLOTS, InventorySlot{ LAST_BLOCK_ID, 0 } );
    c.slots[ FURNACE_SLOT_INPUT ] = in;
    c.slots[ FURNACE_SLOT_FUEL ] = fuel;
    c.slots[ FURNACE_SLOT_OUTPUT ] = out;
    c.aux.assign( 2, 0 );
    return c;
}

static int slot_count( const ContainerContents &c, int i ) {
    return c.slots[ i ].quantity;
}

static int hopper_item_count( const HopperContents &h, ItemID item ) {
    int n = 0;
    for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
        if ( h.slots[ i ].item_id == item ) {
            n += h.slots[ i ].quantity;
        }
    }
    return n;
}

int test_hopper( ) {
    if ( block_definitions == nullptr ) {
        block_definitions_initilize_definitions( nullptr );
    }
    int failures = 0;
    auto check_bool = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    const InventorySlot EMPTY{ LAST_BLOCK_ID, 0 };

    // --- container_insert ----------------------------------------------------
    {
        // MC's single pass in slot order: the first slot that is empty OR
        // mergeable takes it — an empty cell before a matching stack wins.
        ContainerContents c = chest_blob( { STICK, 30 }, EMPTY );
        check_bool( "ops: chest insert merges existing stack",
                    container_insert( NetContainerKind::CHEST, c, STICK, 5, InsertFrom::ANY ) == 5 && //
                        slot_count( c, 0 ) == 35 && slot_count( c, 1 ) == 0 );
        {
            ContainerContents c1 = chest_blob( EMPTY, EMPTY );
            c1.slots[ 2 ] = { STICK, 30 };
            check_bool( "ops: empty slot wins over a later merge",
                        container_insert( NetContainerKind::CHEST, c1, STICK, 5, InsertFrom::ANY ) == 5 && //
                            slot_count( c1, 0 ) == 5 && slot_count( c1, 2 ) == 30 );
        }
        // A full mergeable slot is skipped for the next empty one.
        ContainerContents c2 = chest_blob( { STICK, MAX_STACK_SIZE }, EMPTY );
        check_bool( "ops: chest insert skips full stack",
                    container_insert( NetContainerKind::CHEST, c2, STICK, 5, InsertFrom::ANY ) == 5 && //
                        slot_count( c2, 0 ) == MAX_STACK_SIZE && slot_count( c2, 1 ) == 5 );
        // Overflow returns only the accepted count.
        ContainerContents c3;
        c3.slots.assign( HOPPER_SLOTS, InventorySlot{ STICK, MAX_STACK_SIZE } );
        c3.slots[ 4 ] = { STICK, MAX_STACK_SIZE - 4 };
        check_bool( "ops: insert accepts what fits",
                    container_insert( NetContainerKind::HOPPER, c3, STICK, 10, InsertFrom::ANY ) == 4 && slot_count( c3, 4 ) == MAX_STACK_SIZE );
        // Hoppers take face-agnostic inserts like chests.
        ContainerContents h;
        h.slots.assign( HOPPER_SLOTS, EMPTY );
        check_bool( "ops: hopper insert fills first slot",
                    container_insert( NetContainerKind::HOPPER, h, STICK, 7, InsertFrom::BELOW ) == 7 && slot_count( h, 0 ) == 7 );
    }
    {
        // Furnace faces: top feeds the input, a side fuels it (fuel items
        // only), below is rejected.
        ContainerContents f = furnace_blob( EMPTY, EMPTY, EMPTY );
        check_bool( "ops: furnace top -> input",
                    container_insert( NetContainerKind::FURNACE, f, RAW_IRON, 3, InsertFrom::ABOVE ) == 3 && //
                        slot_count( f, FURNACE_SLOT_INPUT ) == 3 );
        ContainerContents f2 = furnace_blob( EMPTY, EMPTY, EMPTY );
        check_bool( "ops: furnace side -> fuel",
                    container_insert( NetContainerKind::FURNACE, f2, COAL, 2, InsertFrom::SIDE ) == 2 && //
                        slot_count( f2, FURNACE_SLOT_FUEL ) == 2 && slot_count( f2, FURNACE_SLOT_INPUT ) == 0 );
        ContainerContents f3 = furnace_blob( EMPTY, EMPTY, EMPTY );
        check_bool( "ops: furnace side rejects non-fuel",
                    container_insert( NetContainerKind::FURNACE, f3, STONE, 2, InsertFrom::SIDE ) == 0 );
        ContainerContents f4 = furnace_blob( EMPTY, EMPTY, EMPTY );
        check_bool( "ops: furnace below rejected",
                    container_insert( NetContainerKind::FURNACE, f4, COAL, 2, InsertFrom::BELOW ) == 0 && //
                        container_insert( NetContainerKind::FURNACE, f4, RAW_IRON, 2, InsertFrom::BELOW ) == 0 );
    }

    // --- container_extract_one -------------------------------------------------
    {
        // Furnaces only yield their output — input and fuel are pull-proof.
        ContainerContents f = furnace_blob( { RAW_IRON, 3 }, { COAL, 2 }, EMPTY );
        InventorySlot taken;
        check_bool( "ops: furnace without output gives nothing", !container_extract_one( NetContainerKind::FURNACE, f, taken ) );
        ContainerContents f2 = furnace_blob( { RAW_IRON, 3 }, { COAL, 2 }, { IRON_INGOT, 1 } );
        check_bool( "ops: furnace extract takes the output",
                    container_extract_one( NetContainerKind::FURNACE, f2, taken ) && //
                        taken.item_id == IRON_INGOT && slot_count( f2, FURNACE_SLOT_OUTPUT ) == 0 );
        ContainerContents c = chest_blob( EMPTY, { STICK, 4 } );
        check_bool( "ops: chest extract takes first non-empty",
                    container_extract_one( NetContainerKind::CHEST, c, taken ) && //
                        taken.item_id == STICK && taken.quantity == 1 && slot_count( c, 1 ) == 3 );
    }

    // --- container_cas ----------------------------------------------------------
    {
        ContainerContents c = chest_blob( { STICK, 4 }, EMPTY );
        std::vector<SlotCas> ops = {
            { 0u, { STICK, 4 }, { STICK, 3 } },
            { 1u, EMPTY, { STICK, 1 } },
        };
        check_bool( "ops: cas commits all slots",
                    container_cas( c, ops ) && slot_count( c, 0 ) == 3 && //
                        c.slots[ 1 ].item_id == STICK && slot_count( c, 1 ) == 1 );
        ContainerContents c2 = chest_blob( { STICK, 4 }, EMPTY );
        std::vector<SlotCas> bad = {
            { 0u, { STICK, 4 }, EMPTY },
            { 1u, { COAL, 1 }, { STICK, 1 } }, // mismatch: nothing commits
        };
        check_bool( "ops: cas mismatch writes nothing",
                    !container_cas( c2, bad ) && slot_count( c2, 0 ) == 4 && //
                        c2.slots[ 0 ].item_id == STICK && c2.slots[ 1 ].item_id == LAST_BLOCK_ID );
    }

    // --- The 7-box model + spout yaw ------------------------------------------
    {
        BlockBox boxes[ HOPPER_MAX_BOXES ];
        check_bool( "model: 7 boxes for every facing",
                    hopper_boxes( 0, boxes ) == HOPPER_MAX_BOXES && hopper_boxes( 3, boxes ) == HOPPER_MAX_BOXES && //
                        hopper_boxes( PISTON_ROTATE_DOWN, boxes ) == HOPPER_MAX_BOXES );
        // Box 6 is the spout: after hopper_pick_boxes' world yaw its center
        // sits displaced from the cell center along piston_facing_dir.
        const unsigned char rots[ 5 ] = { BLOCK_ROTATE_0, BLOCK_ROTATE_90, BLOCK_ROTATE_180, BLOCK_ROTATE_270, PISTON_ROTATE_DOWN };
        bool dirs_ok = true;
        for ( int r = 0; r < 5; r++ ) {
            const unsigned char rot = rots[ r ];
            if ( hopper_pick_boxes( rot, boxes ) != HOPPER_MAX_BOXES ) {
                dirs_ok = false;
                continue;
            }
            const BlockBox &spout = boxes[ 6 ];
            const glm::ivec3 dir = piston_facing_dir( rot );
            for ( int a = 0; a < 3; a++ ) {
                // Center of the spout box in pixels: displaced past the
                // midline toward the facing axis, centered on the other
                // horizontal axis. (The side spout rides low in y.)
                const int center = spout.offset[ a ] + spout.scale[ a ] / 2;
                if ( dir[ a ] > 0 ? center <= 8 : ( dir[ a ] < 0 ? center >= 8 : ( a != 1 && center != 8 ) ) ) {
                    dirs_ok = false;
                }
            }
        }
        check_bool( "model: spout displaced toward piston_facing_dir", dirs_ok );
        const Block *hopper = block_definition_get_definition( HOPPER );
        check_bool( "def: hopper flags",
                    hopper->is_hopper && hopper->is_redstone_mechanism && hopper->rotate_on_placement && hopper->icon_is_isometric );
        check_bool( "icon: down-facing model boxes", block_icon_boxes( hopper, boxes ) == HOPPER_MAX_BOXES );

        // Selection outline: three merged boxes — the whole top is one
        // 16x6x16 box so the wireframe doesn't seam between walls.
        BlockBox oboxes[ HOPPER_OUTLINE_BOXES ];
        bool outline_ok = hopper_outline_boxes( 0, oboxes ) == HOPPER_OUTLINE_BOXES &&
                          hopper_outline_boxes( PISTON_ROTATE_DOWN, oboxes ) == HOPPER_OUTLINE_BOXES;
        if ( hopper_outline_boxes( PISTON_ROTATE_DOWN, oboxes ) == HOPPER_OUTLINE_BOXES ) {
            const BlockBox &top = oboxes[ 0 ];
            outline_ok = outline_ok && top.scale[ 0 ] == 16 && top.scale[ 1 ] == 6 && top.scale[ 2 ] == 16 &&
                         top.offset[ 0 ] == 0 && top.offset[ 1 ] == 10 && top.offset[ 2 ] == 0;
        } else {
            outline_ok = false;
        }
        check_bool( "outline: 3 boxes, top spans 16x6x16", outline_ok );
        // The outline's spout (box 2) points along piston_facing_dir too.
        bool outline_dirs_ok = true;
        for ( int r = 0; r < 5; r++ ) {
            const unsigned char rot = rots[ r ];
            if ( hopper_outline_boxes( rot, oboxes ) != HOPPER_OUTLINE_BOXES ) {
                outline_dirs_ok = false;
                continue;
            }
            const BlockBox &spout = oboxes[ 2 ];
            const glm::ivec3 dir = piston_facing_dir( rot );
            for ( int a = 0; a < 3; a++ ) {
                const int center = spout.offset[ a ] + spout.scale[ a ] / 2;
                if ( dir[ a ] > 0 ? center <= 8 : ( dir[ a ] < 0 ? center >= 8 : ( a != 1 && center != 8 ) ) ) {
                    outline_dirs_ok = false;
                }
            }
        }
        check_bool( "outline: spout displaced toward piston_facing_dir", outline_dirs_ok );

        // Icon draw order: hopper_icon_model_box is a permutation of 0..6.
        {
            bool seen[ HOPPER_MAX_BOXES ] = {};
            bool perm_ok = true;
            for ( int i = 0; i < HOPPER_MAX_BOXES; i++ ) {
                const int m = hopper_icon_model_box( i );
                if ( m < 0 || m >= HOPPER_MAX_BOXES || seen[ m ] ) {
                    perm_ok = false;
                }
                seen[ m ] = true;
            }
            check_bool( "icon: order is a permutation of the 7 model boxes", perm_ok );
        }
        // Icon faces: the bowl floor's top samples hopper_inside (the rim
        // tile's middle is transparent), its bottom hopper_outside.
        {
            unsigned short faces[ NUM_FACES_IN_CUBE ];
            // icon index whose model box is 0 (the bowl floor)
            int floor_icon = -1;
            for ( int i = 0; i < HOPPER_MAX_BOXES; i++ ) {
                if ( hopper_icon_model_box( i ) == 0 ) {
                    floor_icon = i;
                }
            }
            block_icon_box_faces( hopper, floor_icon, faces );
            check_bool( "icon: floor top = hopper_inside", faces[ FACE_TOP ] == TEX_HOPPER_INSIDE );
            check_bool( "icon: floor bottom = hopper_outside", faces[ FACE_BOTTOM ] == TEX_HOPPER_OUTSIDE );
        }
    }

    // --- Placement rotation ------------------------------------------------------
    {
        const Block *hopper = block_definition_get_definition( HOPPER );
        const glm::ivec3 floor_mount( 0, 1, 0 );
        check_bool( "rot: top click faces down",
                    block_placement_rotation( hopper, 0, 0, floor_mount, FACE_TOP, 0.5 ) == PISTON_ROTATE_DOWN );
        check_bool( "rot: bottom click faces down",
                    block_placement_rotation( hopper, 0, 0, glm::ivec3( 0, -1, 0 ), FACE_BOTTOM, 0.5 ) == PISTON_ROTATE_DOWN );
        // A side click feeds the clicked block: the spout's facing is the
        // clicked face's outward direction.
        bool side_ok = true;
        const int side_faces[ 4 ] = { FACE_FRONT, FACE_BACK, FACE_LEFT, FACE_RIGHT };
        for ( int i = 0; i < 4; i++ ) {
            const int f = side_faces[ i ];
            const glm::ivec3 mount( FACE_DIR_X_OFFSETS[ f ], FACE_DIR_Y_OFFSETS[ f ], FACE_DIR_Z_OFFSETS[ f ] );
            const unsigned char rot = block_placement_rotation( hopper, 0, 0, mount, f, 0.5 );
            // The support sits opposite the clicked face: the spout points
            // at -mount (from the new cell back into the clicked block).
            if ( rot >= 4 || piston_facing_dir( rot ) != -mount ) {
                side_ok = false;
            }
        }
        check_bool( "rot: side clicks spout into the clicked block", side_ok );
        // block_yaw masks hopper rotations >= 4 to 0 (the yaw bits are
        // only meaningful for the side-facing model).
        check_bool( "rot: yaw masks down facing", block_yaw( hopper, PISTON_ROTATE_DOWN ) == 0 );
    }

    // --- Singleplayer sim: chest -> hopper -> chest chain ------------------------
    {
        RepGameState &gs = *new RepGameState( ); // leaked like the other sim tests
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 10, 5, 10 );
        const glm::ivec3 above_pos( 10, 6, 10 );
        const glm::ivec3 below_pos( 10, 4, 10 );
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( above_pos, { CHEST, 0, 0, CHEST, 0 } );
        gs.world.set_loaded_block( below_pos, { CHEST, 0, 0, CHEST, 0 } );
        ChestContents *above = gs.world.get_or_create_chest_contents( above_pos );
        above->slots[ 0 ] = { STICK, 2 };
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );

        // Tick 1: nothing to push, pull takes one stick from the chest.
        hopper_tick_one( gs, hopper_pos, *h );
        check_bool( "sim: pull takes one item", above->slots[ 0 ].quantity == 1 && hopper_item_count( *h, STICK ) == 1 );
        check_bool( "sim: success charges the cooldown", h->cooldown_gt == 8 );
        // The next 7 ticks only decrement; the 8th acts — one item per
        // hop per 8 game ticks.
        for ( int i = 0; i < 7; i++ ) {
            hopper_tick_one( gs, hopper_pos, *h );
        }
        check_bool( "sim: cooldown still holding",
                    h->cooldown_gt == 1 && gs.world.get_chest_contents( below_pos ) == nullptr );
        hopper_tick_one( gs, hopper_pos, *h );
        const ChestContents *below = gs.world.get_chest_contents( below_pos );
        check_bool( "sim: push + pull on the cooldown tick",
                    below != nullptr && below->slots[ 0 ].item_id == STICK && below->slots[ 0 ].quantity == 1 && //
                        above->slots[ 0 ].quantity == 0 && hopper_item_count( *h, STICK ) == 1 );
        // Drain the chain: one more 8gt period lands the last stick.
        for ( int i = 0; i < 8; i++ ) {
            hopper_tick_one( gs, hopper_pos, *h );
        }
        below = gs.world.get_chest_contents( below_pos );
        check_bool( "sim: chain drained at 1 item / 8gt",
                    below != nullptr && below->slots[ 0 ].quantity == 2 && hopper_item_count( *h, STICK ) == 0 );
    }

    // --- A push into an empty single chest lands in slot 0 ------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 22, 5, 20 );
        const glm::ivec3 below_pos( 22, 4, 20 );
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( below_pos, { CHEST, 0, 0, CHEST, 0 } );
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );
        h->slots[ 0 ] = { STICK, 1 };
        hopper_tick_one( gs, hopper_pos, *h );
        const ChestContents *below = gs.world.get_chest_contents( below_pos );
        check_bool( "sim: push into empty chest lands in slot 0",
                    below != nullptr && below->slots[ 0 ].item_id == STICK && below->slots[ 0 ].quantity == 1 );
    }

    // --- A push into an empty double chest lands in the LEFT half's slot 0 ---
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 25, 5, 20 );
        const glm::ivec3 right_pos( 25, 4, 20 );   // directly under the hopper
        const glm::ivec3 left_pos( 24, 4, 20 );    // rotation 0: left half at -x
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( left_pos, { DOUBLE_CHEST_LEFT_LATCH, 0, 0, DOUBLE_CHEST_LEFT_LATCH, 0 } );
        gs.world.set_loaded_block( right_pos, { DOUBLE_CHEST_RIGHT_LATCH, 0, 0, DOUBLE_CHEST_RIGHT_LATCH, 0 } );
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );
        h->slots[ 0 ] = { STICK, 1 };
        hopper_tick_one( gs, hopper_pos, *h );
        const ChestContents *left = gs.world.get_chest_contents( left_pos );
        const ChestContents *right = gs.world.get_chest_contents( right_pos );
        check_bool( "sim: push into empty double chest lands in left slot 0",
                    left != nullptr && left->slots[ 0 ].item_id == STICK && left->slots[ 0 ].quantity == 1 && //
                        ( right == nullptr || right->slots[ 0 ].item_id == LAST_BLOCK_ID ) );
    }

    // --- The powered lock --------------------------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 12, 5, 10 );
        const glm::ivec3 above_pos( 12, 6, 10 );
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 1, HOPPER, 0 } );
        gs.world.set_loaded_block( above_pos, { CHEST, 0, 0, CHEST, 0 } );
        ChestContents *above = gs.world.get_or_create_chest_contents( above_pos );
        above->slots[ 0 ] = { STICK, 2 };
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );
        for ( int i = 0; i < 10; i++ ) {
            hopper_tick_one( gs, hopper_pos, *h );
        }
        check_bool( "sim: powered hopper stays locked",
                    above->slots[ 0 ].quantity == 2 && hopper_item_count( *h, STICK ) == 0 && h->cooldown_gt == 0 );
    }

    // --- The empty->non-empty chain cooldown -------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_a( 14, 5, 10 );
        const glm::ivec3 hopper_b( 14, 4, 10 );
        gs.world.set_loaded_block( hopper_a, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( hopper_b, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        HopperContents *a = gs.world.get_or_create_hopper_contents( hopper_a );
        HopperContents *b = gs.world.get_or_create_hopper_contents( hopper_b );
        a->slots[ 0 ] = { STICK, 1 };
        hopper_tick_one( gs, hopper_a, *a );
        // A's push charged B's transfer cooldown — B holds its item for a
        // full 8gt before moving it on.
        check_bool( "sim: inbound item charges target cooldown",
                    hopper_item_count( *b, STICK ) == 1 && b->cooldown_gt == 8 );
        hopper_tick_one( gs, hopper_b, *b );
        check_bool( "sim: target holds during its cooldown", hopper_item_count( *b, STICK ) == 1 );
        // A blob write into the hopper (push/pull target store, net
        // snapshot) replaces only the slots — the client-local cooldown
        // and pending_in survive.
        b->cooldown_gt = 5;
        b->pending_in = 2;
        ContainerContents blob = container_to_blob( *b );
        blob.slots[ 1 ] = { APPLE, 1 };
        gs.world.set_container_contents( NetContainerKind::HOPPER, hopper_b, blob );
        check_bool( "sim: blob write keeps cooldown/pending",
                    b->cooldown_gt == 5 && b->pending_in == 2 && //
                        b->slots[ 1 ].item_id == APPLE && b->slots[ 1 ].quantity == 1 );
    }

    // --- Placement emplaces a ticking entry -----------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 16, 5, 20 );
        const glm::ivec3 above_pos( 16, 6, 20 );
        // No get_or_create: the block write alone must make the hopper tick.
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( above_pos, { CHEST, 0, 0, CHEST, 0 } );
        ChestContents *above = gs.world.get_or_create_chest_contents( above_pos );
        above->slots[ 0 ] = { STICK, 2 };
        gs.world.tick_hoppers( gs );
        const HopperContents *h = gs.world.get_hopper_contents( hopper_pos );
        check_bool( "sim: placed hopper pulls without a stored entry",
                    h != nullptr && hopper_item_count( *h, STICK ) == 1 && above->slots[ 0 ].quantity == 1 );
    }

    // --- A failed attempt retries next game tick --------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 18, 5, 20 );
        const glm::ivec3 below_pos( 18, 4, 20 );
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( below_pos, { CHEST, 0, 0, CHEST, 0 } );
        ChestContents *below = gs.world.get_or_create_chest_contents( below_pos );
        for ( int i = 0; i < CHEST_SLOTS; i++ ) {
            below->slots[ i ] = { STONE, MAX_STACK_SIZE };
        }
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );
        h->slots[ 0 ] = { STICK, 1 };
        hopper_tick_one( gs, hopper_pos, *h );
        check_bool( "sim: full target charges no cooldown", h->cooldown_gt == 0 && h->slots[ 0 ].item_id == STICK );
        below->slots[ 0 ] = { LAST_BLOCK_ID, 0 }; // a slot opens up — next tick pushes
        hopper_tick_one( gs, hopper_pos, *h );
        check_bool( "sim: freed slot receives the retry",
                    h->slots[ 0 ].item_id == LAST_BLOCK_ID && //
                        below->slots[ 0 ].item_id == STICK && below->slots[ 0 ].quantity == 1 );
    }

    // --- Double chests read as one inventory ---------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 20, 5, 20 );
        const glm::ivec3 right_pos( 20, 6, 20 );
        const glm::ivec3 left_pos( 19, 6, 20 ); // rotation 0: left half at -x
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( left_pos, { DOUBLE_CHEST_LEFT_LATCH, 0, 0, DOUBLE_CHEST_LEFT_LATCH, 0 } );
        gs.world.set_loaded_block( right_pos, { DOUBLE_CHEST_RIGHT_LATCH, 0, 0, DOUBLE_CHEST_RIGHT_LATCH, 0 } );
        // The only item lives in the right half; the hopper sits under the
        // left half — the combined read still finds it.
        ChestContents *right = gs.world.get_or_create_chest_contents( right_pos );
        right->slots[ 0 ] = { APPLE, 1 };
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );
        hopper_tick_one( gs, hopper_pos, *h );
        check_bool( "sim: pull reaches across the pair", right->slots[ 0 ].quantity == 0 && hopper_item_count( *h, APPLE ) == 1 );
    }

    // --- Item-entity suction --------------------------------------------------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        const glm::ivec3 hopper_pos( 30, 5, 30 );
        gs.world.set_loaded_block( hopper_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        gs.world.set_loaded_block( hopper_pos + glm::ivec3( 0, 1, 0 ), BLOCK_STATE_AIR );
        gs.world.items.spawn( STICK, 3, glm::dvec3( 30.5, 6.2, 30.5 ), glm::dvec3( 0.0 ), 0 );
        HopperContents *h = gs.world.get_or_create_hopper_contents( hopper_pos );
        hopper_tick_one( gs, hopper_pos, *h );
        check_bool( "sim: suction takes the resting stack", hopper_item_count( *h, STICK ) == 3 );

        const glm::ivec3 hopper2_pos( 40, 5, 30 );
        gs.world.set_loaded_block( hopper2_pos, { HOPPER, PISTON_ROTATE_DOWN, 0, HOPPER, 0 } );
        // A full collision block above seals the bowl — no suction.
        gs.world.set_loaded_block( hopper2_pos + glm::ivec3( 0, 1, 0 ), { STONE, 0, 0, STONE, 0 } );
        gs.world.items.spawn( APPLE, 1, glm::dvec3( 40.5, 7.2, 30.5 ), glm::dvec3( 0.0 ), 0 );
        HopperContents *h2 = gs.world.get_or_create_hopper_contents( hopper2_pos );
        hopper_tick_one( gs, hopper2_pos, *h2 );
        check_bool( "sim: solid block above blocks suction",
                    hopper_item_count( *h2, APPLE ) == 0 && gs.world.items.count( ) == 1 );
    }

    // --- Persistence round trip ------------------------------------------------------
    {
        ScopedTempHome temp_home( "/tmp/repgame/test_hopper_home" );
        MapStorage storage;
        storage.init( "TestHopper" );
        const glm::ivec3 chunk_offset( 0, 0, 0 );
        HopperContentsMap hoppers;
        HopperContents full;
        full.slots[ 0 ] = { STICK, 33 };
        full.slots[ 4 ] = { APPLE, 2 };
        // Client-local fields must never reach the file.
        full.cooldown_gt = 7;
        full.pending_in = 3;
        hoppers[ glm::ivec3( 5, 5, 5 ) ] = full;
        hoppers[ glm::ivec3( 6, 5, 6 ) ] = HopperContents( ); // empty: skipped
        storage.persist_hoppers( chunk_offset, hoppers );
        HopperContentsMap back;
        check_bool( "persist: round trip decodes", storage.load_hoppers( chunk_offset, back ) == 1 );
        check_bool( "persist: empty hoppers skipped", back.size( ) == 1 );
        const HopperContents &rt = back[ glm::ivec3( 5, 5, 5 ) ];
        check_bool( "persist: slots round trip",
                    rt.slots[ 0 ].item_id == STICK && rt.slots[ 0 ].quantity == 33 && //
                        rt.slots[ 4 ].item_id == APPLE && rt.slots[ 4 ].quantity == 2 );
        check_bool( "persist: sim fields not serialized", rt.cooldown_gt == 0 && rt.pending_in == 0 );
    }

    // --- Protocol v28: authority gate + CAS conservation rollback -----------------
    {
        RepGameState &gs = *new RepGameState( );
        gs.tick_number = 0;
        test_setup_world( gs.world );
        test_setup_inventories( gs );
        gs.camera.pos = glm::dvec3( 8.5, 6.5, 8.5 );
        // Singleplayer: every cell is ours; the multiplayer lease gate is
        // exercised by the server self-test / mp-test suites.
        check_bool( "authority: singleplayer owns every container", container_authority( gs, glm::ivec3( 3, 5, 3 ) ) );

        // A rejected visitor deposit returns the items to the player.
        std::vector<SlotCas> deposit{ SlotCas{ 0, InventorySlot{ LAST_BLOCK_ID, 0 }, InventorySlot{ IRON_INGOT, 3 } } };
        NetContainers::cas_reverse_player( gs, deposit );
        check_bool( "rollback: rejected deposit returns items",
                    gs.hotbar.countItem( IRON_INGOT ) + gs.survival_inventory.countItem( IRON_INGOT ) == 3 );

        // A rejected withdraw takes back what the optimistic pickup gave
        // the cursor — cursor first, then the inventories.
        gs.ui.held_slot = InventorySlot{ STICK, 2 };
        gs.ui.holding_slot = true;
        std::vector<SlotCas> withdraw{ SlotCas{ 1, InventorySlot{ STICK, 2 }, InventorySlot{ LAST_BLOCK_ID, 0 } } };
        NetContainers::cas_reverse_player( gs, withdraw );
        check_bool( "rollback: rejected withdraw clears the cursor",
                    !gs.ui.holding_slot && gs.ui.held_slot.item_id == LAST_BLOCK_ID );
        // More than the cursor holds drains the hotbar too.
        gs.ui.held_slot = InventorySlot{ APPLE, 1 };
        gs.ui.holding_slot = true;
        gs.hotbar.setSlotContents( 3, InventorySlot{ APPLE, 2 } );
        std::vector<SlotCas> withdraw3{ SlotCas{ 2, InventorySlot{ APPLE, 3 }, InventorySlot{ LAST_BLOCK_ID, 0 } } };
        NetContainers::cas_reverse_player( gs, withdraw3 );
        check_bool( "rollback: withdraw drains cursor then hotbar",
                    !gs.ui.holding_slot && gs.hotbar.countItem( APPLE ) == 0 );
    }

    return failures;
}
