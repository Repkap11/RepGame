// rep_tests runner: the explicit test table + rep_tests_start. Test bodies
// live one group per file under src/common/tests/ and are declared in
// test_list.hpp; the table order here is the run order.

#include "common/rep_tests.hpp"
#include "common/Logging.hpp"

#include "test_list.hpp"

#include <string.h>

typedef struct Test {
    const char *name;
    int ( *test_func )( );
    // Slow tests (multi-minute terrain surveys / long tick simulations) are
    // skipped when no filter is given; any explicit filter still matches them.
    bool slow;
} Test;

#define MK_TEST( name ) { #name, &test_##name, false }
#define MK_TEST_SLOW( name ) { #name, &test_##name, true }

constexpr Test all_tests[] = {  //
    MK_TEST( vr_projection ),   //
    MK_TEST( brightness_step ), //
    MK_TEST( world_draw_quality_step ), //
    MK_TEST( angle_wrap ),       //
    MK_TEST( teleport_parse ),   //
    MK_TEST( bridge_scene ),     //
    MK_TEST( bridge_scene_doors ), //
    MK_TEST( redstone ),        //
    MK_TEST( repeaters ),       //
    MK_TEST( observer ),        //
    MK_TEST( redstone_clock ),  //
    MK_TEST( dust_instant ),    //
    MK_TEST( redstone_revival ), //
    MK_TEST( redstone_revival_stable ), //
    MK_TEST( redstone_revival_frontier ), //
    MK_TEST( timer_sidecar ),   //
    MK_TEST( observer_timer_sidecar ), //
    MK_TEST( piston_orphan_rescue ), //
    MK_TEST( sim_authority ),   //
    MK_TEST( lever ),           //
    MK_TEST( piston ),          //
    MK_TEST( piston_sticky ),   //
    MK_TEST( piston_qc ),       //
    MK_TEST( flying_machine ),  //
    MK_TEST( piston_entities ), //
    MK_TEST( rails ),           //
    MK_TEST( minecarts ),       //
    MK_TEST( boats ),           //
    MK_TEST( torch_pick ),      //
    MK_TEST( ray_face_neighbor ), //
    MK_TEST( player_placement_valid ), //
    MK_TEST( sneak ),           //
    MK_TEST( waterlogged_movement ), //
    MK_TEST( climb ),           //
    MK_TEST( scaffolding ),     //
    MK_TEST( end_portal_frame ), //
    MK_TEST( anvil ),           //
    MK_TEST( cauldron ),        //
    MK_TEST( campfire ),        //
    MK_TEST( vitals ),          //
    MK_TEST( third_person ),    //
    MK_TEST( sleep ),           //
    MK_TEST( bed_pair ),        //
    MK_TEST( chest_pair ),      //
    MK_TEST( held_swing ),       //
    MK_TEST( items ),          //
    MK_TEST( furnace ),
    MK_TEST( hopper ),        //
    MK_TEST( item_entities ),  //
    MK_TEST( slime ),          //
    MK_TEST( save_migration ),  //
    MK_TEST( player_data ),     //
    MK_TEST( creative ),        //
    MK_TEST( ui_layout ),       //
    MK_TEST( touch ),           //
    MK_TEST( input ),           //
    MK_TEST( look ),            //
    MK_TEST( fences ),          //
    MK_TEST( walls ),           //
    MK_TEST( bars ),            //
    MK_TEST( chorus ),          //
    MK_TEST( stairs ),          //
    MK_TEST( buttons ),         //
    MK_TEST( levers ),          //
    MK_TEST( slabs ),           //
    MK_TEST( cake ),            //
    MK_TEST( doors ),           //
    MK_TEST( block_world ),     //
    MK_TEST_SLOW( mapgen ),     //
    MK_TEST_SLOW( dimension ),  //
    MK_TEST( weather ),          //
    MK_TEST( sky ),              //
    MK_TEST( waterlog ),        //
    MK_TEST( fluids ),          //
    MK_TEST( lighting ),        //
    MK_TEST( tnt ),             //
    MK_TEST( falling_blocks ),  //
    MK_TEST( structure_border ), //
    MK_TEST_SLOW( fortress ),    //
    MK_TEST( particles ),        //
    MK_TEST( mobs ),             //
    MK_TEST( audio_sfx_budget ), //
    MK_TEST( audio_sfx_throttle ), //
    MK_TEST( audio_wind ),         //
    MK_TEST( net_codec_registry ), //
    MK_TEST( net_containers ),  //
    MK_TEST( container_lease ), //
    MK_TEST( net_entities ),     //
    MK_TEST( net_item_crossing ), //
    MK_TEST( net_item_grant ),   //
    MK_TEST( net_item_mirror_visuals ), //
    MK_TEST( net_mobs ),          //
    MK_TEST( net_bodies ),         //
    MK_TEST( arrows ),             //
    MK_TEST( net_multiplayer_mode ), //
    MK_TEST( signs ),             //
    MK_TEST( chat ),              //
    MK_TEST( mcp ),               //
    MK_TEST( crafting ),         //
    MK_TEST( results ),          //
    MK_TEST( script ),          //
    MK_TEST( inspect ),          //
    MK_TEST( profile ),          //
    MK_TEST( frame_stats ),      //
    MK_TEST( chunk_edits ),      //
    MK_TEST( chunk_sort ),       //
    MK_TEST( chunk_occlusion ),  //
    MK_TEST( light_stale ),      //
    MK_TEST( async_remesh ),     //
    MK_TEST( chunk_diff_gate ),  //
    MK_TEST( chunk_diff_stale ), //
    MK_TEST( terrain_queue ),    //
    MK_TEST( leaf_decay ),       //
    MK_TEST( support_drops ),    //
    MK_TEST( coral ),            //
    MK_TEST( sapling_grow ),     //
    MK_TEST( bamboo_grow ),      //
    MK_TEST( leaf_placement ),   //
    MK_TEST( shears_bonemeal ),  //
    MK_TEST_SLOW( farming ),     //
    MK_TEST_SLOW( grass ),       //
    MK_TEST( weather_ticks ),     //
    MK_TEST_SLOW( grass_persist ), //
    { nullptr, nullptr, false }

};

// Runs every test whose name contains any argv filter as a substring; zero
// filters runs the whole table.
int rep_tests_start( int argc, const char *const *argv ) {
    pr_test( "\nStarting Rep Tests" );
    if ( argc > 0 ) {
        pr_test( "Filter(s):" );
        for ( int i = 0; i < argc; i++ ) {
            pr_test( "  %s", argv[ i ] );
        }
    }

    int run_count = 0;
    int fail_count = 0;
    int slow_count = 0;
    const char *failed[ sizeof( all_tests ) / sizeof( all_tests[ 0 ] ) ];
    for ( const Test *test = all_tests; test->name != nullptr && test->test_func != nullptr; test++ ) {
        if ( argc > 0 ) {
            bool selected = false;
            for ( int i = 0; i < argc; i++ ) {
                if ( strstr( test->name, argv[ i ] ) != nullptr ) {
                    selected = true;
                    break;
                }
            }
            if ( !selected ) {
                continue;
            }
        } else if ( test->slow ) {
            slow_count++;
            continue;
        }
        run_count++;
        if ( const int result = test->test_func( ) ) {
            failed[ fail_count++ ] = test->name;
            pr_test( "Test \"%s\" failed with %d", test->name, result );
        } else {
            pr_test( "Test \"%s\" passed", test->name );
        }
    }
    if ( run_count == 0 ) {
        pr_test( "No tests matched the filter\n" );
        return 1;
    }
    if ( slow_count > 0 ) {
        pr_test( "Skipped %d slow tests; opt in with TESTS=\"mapgen dimension fortress farming grass grass_persist\"\n", slow_count );
    }
    if ( fail_count > 0 ) {
        pr_test( "%d of %d test(s) failed:", fail_count, run_count );
        for ( int i = 0; i < fail_count; i++ ) {
            pr_test( "  %s", failed[ i ] );
        }
        pr_test( "A Rep Tests Failed!!!\n" );
    } else {
        pr_test( "All %d Rep Tests passed\n", run_count );
    }
    return fail_count > 0 ? 1 : 0;
}
