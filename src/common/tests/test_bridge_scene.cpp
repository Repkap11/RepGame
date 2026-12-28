#include "test_util.hpp"

#include "../bridge/mesh_sample_cache.hpp"
#include "../bridge/voxelize_internal.hpp"
#include "common/block.hpp"
#include "common/bridge/scene_client.hpp"
#include "common/bridge/scene_format.hpp"
#include "common/bridge/voxelize.hpp"
#include "common/bridge/voxelize_entries.hpp"
#include "common/external_content.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace {

void push_u32( std::vector<uint8_t> &out, uint32_t value ) {
    out.push_back( value & 0xff );
    out.push_back( ( value >> 8 ) & 0xff );
    out.push_back( ( value >> 16 ) & 0xff );
    out.push_back( ( value >> 24 ) & 0xff );
}

void push_i32( std::vector<uint8_t> &out, int32_t value ) {
    push_u32( out, static_cast<uint32_t>( value ) );
}

void push_u64( std::vector<uint8_t> &out, uint64_t value ) {
    for ( int i = 0; i < 8; i++ ) out.push_back( ( value >> ( i * 8 ) ) & 0xff );
}

void push_section( std::vector<uint8_t> &out, const char tag[ 4 ], const std::vector<uint8_t> &payload ) {
    out.insert( out.end(), tag, tag + 4 );
    push_u64( out, payload.size() );
    out.insert( out.end(), payload.begin(), payload.end() );
}

std::vector<uint8_t> minimal_scene_record( bool with_edge, const std::vector<uint8_t> &angles = {}, const std::vector<uint8_t> &atmosphere = {} ) {
    using namespace bridge2009;
    std::vector<uint8_t> out;
    out.insert( out.end(), { 'R', '4', 'S', 'C' } );
    push_u32( out, SCENE_FORMAT_VERSION );
    push_i32( out, 1 );
    push_i32( out, 2 );
    push_i32( out, 3 );
    push_i32( out, 4 );
    push_u32( out, 5 + with_edge + !angles.empty() + !atmosphere.empty() );

    std::vector<uint8_t> terr;
    for ( int plane = 0; plane < SCENE_PLANES; plane++ ) {
        for ( int i = 0; i < SCENE_SIZE * SCENE_SIZE; i++ ) push_i32( terr, 0 );
        for ( int i = 0; i < SCENE_SIZE * SCENE_SIZE * 4; i++ ) terr.push_back( 0 );
    }
    push_section( out, "TERR", terr );

    if ( with_edge ) {
        std::vector<uint8_t> edge;
        for ( int plane = 0; plane < SCENE_PLANES; plane++ ) {
            for ( int y = 0; y <= SCENE_SIZE; y++ ) push_i32( edge, SCENE_SIZE + y );
            for ( int x = 0; x <= SCENE_SIZE; x++ ) push_i32( edge, x + SCENE_SIZE );
        }
        push_section( out, "EDGE", edge );
    }
    if ( !angles.empty() ) push_section( out, "ANGL", angles );

    std::vector<uint8_t> flor;
    push_u32( flor, 0 );
    push_u32( flor, 0 );
    push_section( out, "FLOR", flor );

    std::vector<uint8_t> locs;
    push_u32( locs, 0 );
    push_section( out, "LOCS", locs );

    std::vector<uint8_t> geom;
    push_u32( geom, 0 );
    push_section( out, "GEOM", geom );

    push_section( out, "STRS", {} );
    if ( !atmosphere.empty() ) push_section( out, "ATMO", atmosphere );
    return out;
}

std::vector<uint8_t> walk_scene_record( ) {
    using namespace bridge2009;
    std::vector<uint8_t> out;
    out.insert( out.end(), { 'R', '4', 'S', 'C' } );
    push_u32( out, SCENE_FORMAT_VERSION );
    push_i32( out, 1 );
    push_i32( out, 2 );
    push_i32( out, 3 );
    push_i32( out, 4 );
    push_u32( out, 6 );

    std::vector<uint8_t> terr;
    for ( int plane = 0; plane < SCENE_PLANES; plane++ ) {
        for ( int i = 0; i < SCENE_SIZE * SCENE_SIZE; i++ ) push_i32( terr, 0 );
        for ( int i = 0; i < SCENE_SIZE * SCENE_SIZE * 4; i++ ) terr.push_back( 0 );
    }
    push_section( out, "TERR", terr );

    std::vector<uint8_t> flor;
    push_u32( flor, 0 );
    push_u32( flor, 0 );
    push_section( out, "FLOR", flor );

    std::vector<uint8_t> locs;
    push_u32( locs, 1 );
    for ( int i = 0; i < 25; i++ ) push_i32( locs, 0 );
    for ( int i = 0; i < 6; i++ ) push_u32( locs, 0 );
    push_section( out, "LOCS", locs );

    std::vector<uint8_t> walk;
    push_u32( walk, 1 );
    push_i32( walk, 1 );
    push_section( out, "WALK", walk );

    std::vector<uint8_t> geom;
    push_u32( geom, 0 );
    push_section( out, "GEOM", geom );

    push_section( out, "STRS", {} );
    return out;
}

} // namespace

int test_bridge_scene_doors( ) {
    using namespace bridge2009;
    int failures = 0;
    auto check = [ & ]( const char *name, bool ok ) {
        pr_test( "  %-70s %s", name, ok ? "PASS" : "FAIL" );
        if ( !ok ) failures++;
    };
    if ( block_definitions == nullptr ) block_definitions_initilize_definitions( nullptr );

    Scene doorway;
    SceneLoc loc;
    loc.name = "Door";
    loc.options_joined = "Open";
    loc.rotation = 2;
    loc.min_bounds[ 0 ] = 128;
    loc.max_bounds[ 0 ] = 255;
    loc.min_bounds[ 2 ] = -383;
    loc.max_bounds[ 2 ] = -256;
    loc.max_bounds[ 1 ] = 256;
    const int scale = voxel_scale();
    const int door_h = std::max( 2, std::min( 2 * scale, int( std::ceil( 2 * vertical_scale() ) ) ) );
    const int x0 = int( world_x_from_rs_subtile( doorway.origin_x, scale ) );
    const int z0 = int( world_z_from_rs_subtile( doorway.origin_y, 2 * scale ) );
    auto matches_footprint = [&]( int height, BlockID uniform_block, int x_start, int z_start, int width, int depth, int yaw ) {
        EntryMap entries;
        voxelize_loc_entries( doorway, loc, entries );
        if ( entries.size() != size_t( width * depth * height ) ) return false;
        for ( int x = x_start; x < x_start + width; x++ ) {
            for ( int z = z_start; z < z_start + depth; z++ ) {
                for ( int y = 0; y < height; y++ ) {
                    BlockID expected = uniform_block;
                    if ( expected == AIR ) {
                        if ( y % 2 == 1 ) expected = WOODEN_DOOR_UPPER;
                        else expected = y + 1 < height ? WOODEN_DOOR : OAK_PLANKS;
                    }
                    const int rotation = expected == TRAPDOOR || expected == OAK_PLANKS ? 0 : yaw;
                    const auto it = entries.find( PosKey{ x0 + x, base_y() + 1 + y, z0 - z } );
                    if ( it == entries.end() || it->second.state.id != expected || it->second.state.rotation != rotation ) return false;
                }
            }
        }
        return true;
    };
    auto matches_doorway = [&]( int height, BlockID uniform_block = AIR ) {
        if ( uniform_block == TRAPDOOR ) return matches_footprint( height, uniform_block, 0, 0, scale, scale, 0 );
        return matches_footprint( height, uniform_block, 127 * scale / 256, 0, 1, scale, 3 );
    };
    check( "wooden door pairs fill the scaled doorway", matches_doorway( door_h ) );
    loc.max_bounds[ 1 ] = 160;
    const int short_door_h = std::max( 2, std::min( 2 * scale, int( std::ceil( 1.25 * vertical_scale() ) ) ) );
    check( "short doorway fills without a partial door pair", matches_doorway( short_door_h ) );
    loc.name = "Trapdoor";
    check( "trapdoors fill one scaled layer", matches_doorway( 1, TRAPDOOR ) );

    // Lumbridge castle south hallway doorway, RS (3215,3211): the anonymous
    // permanently open leaf 36842 on the east edge of (3215,3212) becomes a
    // thin door slab on that edge instead of a plank column, and the 33886
    // jamb trim sliver on the doorway tile vanishes.
    SceneLoc open_leaf;
    open_leaf.id = open_leaf.type_id = 36842;
    open_leaf.name = "null";
    open_leaf.shape = 0;
    open_leaf.rotation = 2;
    open_leaf.color = 0x534934;
    open_leaf.tex = 73;
    open_leaf.fill = 95;
    open_leaf.min_bounds[ 0 ] = 224;
    open_leaf.max_bounds[ 0 ] = 256;
    open_leaf.min_bounds[ 2 ] = -384;
    open_leaf.max_bounds[ 2 ] = -256;
    open_leaf.max_bounds[ 1 ] = 240;
    check( "castle open door leaf 36842 classifies as door", classify_voxel_loc( open_leaf ) == "door" );
    EntryMap leaf_entries;
    voxelize_loc_entries( doorway, open_leaf, leaf_entries );
    const int leaf_yaw = ( 1 - open_leaf.rotation ) & 3;
    const int leaf_x = int( world_x_from_rs_subtile( doorway.origin_x, 2 * scale - 1 ) );
    int leaf_doors = 0, leaf_other = 0;
    for ( const auto &pair : leaf_entries ) {
        const BlockState &state = pair.second.state;
        if ( pair.first.x != leaf_x ) leaf_other++;
        else if ( ( state.id == WOODEN_DOOR || state.id == WOODEN_DOOR_UPPER ) && state.rotation == leaf_yaw ) leaf_doors++;
        else if ( state.id != OAK_PLANKS ) leaf_other++;
    }
    check( "castle open door leaf is a door column on the tile's east voxel", leaf_doors > 0 && leaf_other == 0 );
    SceneLoc jamb_trim = open_leaf;
    jamb_trim.id = jamb_trim.type_id = 33886;
    jamb_trim.shape = 1;
    jamb_trim.rotation = 1;
    jamb_trim.min_bounds[ 0 ] = 245;
    jamb_trim.max_bounds[ 0 ] = 256;
    jamb_trim.min_bounds[ 2 ] = -256;
    jamb_trim.max_bounds[ 2 ] = -244;
    jamb_trim.min_bounds[ 1 ] = 38;
    jamb_trim.max_bounds[ 1 ] = 206;
    EntryMap trim_entries;
    voxelize_loc_entries( doorway, jamb_trim, trim_entries );
    check( "castle doorway jamb trim 33886 leaves the doorway open", trim_entries.empty() );

    // The wall beside that doorway (33864, a 28-unit north-edge wall spanning
    // its whole tile) ends exactly on the doorway's tile edge. Its mesh must
    // not spill into the doorway's first voxel; the thin axis keeps its
    // any-overlap thickness.
    Scene hall;
    hall.geometry_models.push_back( GeometryModel{ { -64, 0, -64, 64, 0, -64, 64, 240, -64, -64, 240, -64, -64, 0, -36, 64, 0, -36, 64, 240, -36, -64, 240, -36 },
                                                   { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 }, { 0, 0 }, { -1, -1 }, { 0, 0 } } );
    SceneLoc hall_wall;
    hall_wall.id = hall_wall.type_id = 33864;
    hall_wall.name = "null";
    hall_wall.shape = 0;
    hall_wall.rotation = 1;
    hall_wall.color = 0x534737;
    hall_wall.tex = 64;
    hall_wall.fill = 67;
    hall_wall.tile_x = 1;
    hall_wall.tile_y = 2;
    hall_wall.min_bounds[ 0 ] = 128;
    hall_wall.max_bounds[ 0 ] = 256;
    hall_wall.min_bounds[ 2 ] = -384;
    hall_wall.max_bounds[ 2 ] = -356;
    hall_wall.max_bounds[ 1 ] = 240;
    hall_wall.geometry = 0;
    hall_wall.geometry_pos[ 0 ] = 192;
    hall_wall.geometry_pos[ 2 ] = -320;
    check( "castle hallway wall 33864 classifies as wall", classify_voxel_loc( hall_wall ) == "wall" );
    EntryMap hall_entries;
    voxelize_loc_entries( hall, hall_wall, hall_entries );
    const int hall_x0 = int( world_x_from_rs_subtile( hall.origin_x, scale ) );
    std::set<int> hall_xs, hall_zs;
    for ( const auto &pair : hall_entries ) {
        hall_xs.insert( pair.first.x );
        hall_zs.insert( pair.first.z );
    }
    check( "wall mesh ending on a tile edge stays inside its tile",
           !hall_xs.empty() && *hall_xs.begin() == hall_x0 && *hall_xs.rbegin() == hall_x0 + scale - 1 );
    check( "wall mesh keeps its thin-axis thickness", hall_zs.size() == 2 );

    loc.name = "Fence gate";
    loc.max_bounds[ 1 ] = 384;
    const int gate_h = std::clamp( int( std::ceil( 3 * vertical_scale() ) ), 1, 2 * scale );
    check( "interactive fence gates fill the scaled footprint and height",
           classify_voxel_loc( loc ) == "door" && matches_doorway( gate_h, FENCE_GATE ) );
    loc.options_joined.clear();
    loc.fill = 30;
    loc.geometry = 0;
    loc.geometry_pos[ 0 ] = 128;
    loc.geometry_pos[ 2 ] = -256;
    doorway.geometry_models.push_back( GeometryModel{ { 0, 16, 0, 127, 16, 0, 127, 384, 0 }, { 0, 1, 2 }, { 0 }, { -1 }, { 0 } } );
    check( "wall-classified fence gates keep their full stack with a sparse mesh",
           classify_voxel_loc( loc ) == "wall" && matches_doorway( gate_h, FENCE_GATE ) );
    loc.max_bounds[ 1 ] = 96;
    const int short_gate_h = std::clamp( int( std::ceil( 0.75 * vertical_scale() ) ), 1, 2 * scale );
    check( "short wall-classified gates respect model height", matches_doorway( short_gate_h, FENCE_GATE ) );
    loc.options_joined = "Open";
    check( "short interactive gates respect model height", matches_doorway( short_gate_h, FENCE_GATE ) );

    loc.name = "Door";
    loc.max_bounds[ 1 ] = 256;
    doorway.underlay_types.push_back( FloorType{ 0x805040 } );
    doorway.planes[ 1 ].underlays.fill( 1 );
    doorway.planes[ 1 ].heights.fill( -int( std::round( 128 * door_h / vertical_scale() ) ) );
    check( "upper floor clips the doorway without orphaning a door", matches_doorway( door_h - 1 ) );
    doorway.planes[ 1 ].heights.fill( -int( std::round( 128 / vertical_scale() ) ) );
    check( "upper floor leaves no door cells when there is no clearance", matches_doorway( 0 ) );

    loc.name = "Fence gate";
    loc.max_bounds[ 1 ] = 384;
    check( "upper floor leaves no gate cells when there is no clearance", matches_doorway( 0, FENCE_GATE ) );
    doorway.planes[ 1 ].heights.fill( -int( std::round( 128 * gate_h / vertical_scale() ) ) );
    check( "upper floor clips interactive fence gates", matches_doorway( gate_h - 1, FENCE_GATE ) );
    loc.options_joined.clear();
    check( "upper floor clips wall-classified fence gates", matches_doorway( gate_h - 1, FENCE_GATE ) );

    doorway.planes[ 1 ].underlays.fill( 0 );
    loc.name = "Door";
    loc.options_joined = "Open";
    loc.max_bounds[ 1 ] = 256;
    loc.min_bounds[ 0 ] = 176;
    loc.max_bounds[ 0 ] = 208;
    check( "door straddling an X subtile boundary uses the midpoint column",
           matches_footprint( door_h, AIR, scale / 2, 0, 1, scale, 3 ) );
    loc.name = "Fence gate";
    loc.max_bounds[ 1 ] = 384;
    loc.options_joined.clear();
    check( "wall-classified gate straddling an X boundary stays one block thick",
           matches_footprint( gate_h, FENCE_GATE, scale / 2, 0, 1, scale, 3 ) );

    loc.name = "Door";
    loc.options_joined = "Open";
    loc.max_bounds[ 1 ] = 256;
    loc.min_bounds[ 0 ] = 128;
    loc.max_bounds[ 0 ] = 255;
    loc.min_bounds[ 2 ] = -336;
    loc.max_bounds[ 2 ] = -304;
    loc.rotation = 1;
    check( "door straddling a Z subtile boundary uses the midpoint row",
           matches_footprint( door_h, AIR, 0, scale / 2, scale, 1, 0 ) );
    loc.name = "Fence gate";
    loc.max_bounds[ 1 ] = 384;
    check( "interactive gate straddling a Z boundary stays one block thick",
           matches_footprint( gate_h, FENCE_GATE, 0, scale / 2, scale, 1, 0 ) );
    return failures;
}

int test_bridge_scene( ) {
    using namespace bridge2009;
    int failures = 0;
    auto check = [ & ]( const char *name, int actual, int expected ) {
        const bool ok = actual == expected;
        pr_test( "  %-55s value=%-9d expected=%-9d  %s", name, actual, expected, ok ? "PASS" : "FAIL" );
        if ( !ok ) failures++;
    };

    check( "bridge world origin x is the Lumbridge home tile", int( rs_tile_x_from_world_x( 0.0 ) ), 3222 );
    check( "bridge world origin z is the Lumbridge home tile", int( rs_tile_y_from_world_z( 0.0 ) ), 3218 );
    check( "zone lattice starts at the Lumbridge scene origin", zone_index_for_tile_x( 3168 ), 402 );
    check( "zone lattice includes the first scene's last tile", zone_index_for_tile_x( 3271 ), 402 );
    check( "zone lattice advances after 104 tiles", zone_index_for_tile_x( 3272 ), 415 );
    check( "zone lattice y starts at the Lumbridge scene origin", zone_index_for_tile_y( 3168 ), 402 );
    check( "zone lattice y advances after 104 tiles", zone_index_for_tile_y( 3272 ), 415 );

    {
        MeshSampleCache cache( 1536 );
        const auto samples = []( int x ) {
            return std::make_shared<const std::vector<MeshPoint>>( 32, MeshPoint{ x, 0, 0, 0 } );
        };
        const auto first = cache.remember( 1, samples( 1 ) );
        const auto second = cache.remember( 2, samples( 2 ) );
        check( "mesh sample cache returns a hit and marks it recent", cache.find( 1 ) == first, 1 );
        check( "mesh sample cache retains two entries within budget", cache.find( 2 ) == second, 1 );
        cache.find( 1 );
        const auto third = cache.remember( 3, samples( 3 ) );
        check( "mesh sample cache evicts the least recently used entry", !cache.find( 2 ), 1 );
        check( "mesh sample cache retains the recently accessed entry", cache.find( 1 ) == first, 1 );
        check( "mesh sample cache retains the new entry", cache.find( 3 ) == third, 1 );
        check( "evicted mesh samples remain valid for existing readers", second->size() == 32 && second->front().x == 2, 1 );
        check( "mesh sample cache keeps the first result for a key", cache.remember( 3, samples( 4 ) ) == third, 1 );

        std::vector<MeshPoint> sparse;
        sparse.reserve( 128 );
        const auto oversized = std::make_shared<const std::vector<MeshPoint>>( std::move( sparse ) );
        check( "oversized mesh samples are returned without being cached", cache.remember( 4, oversized ) == oversized && !cache.find( 4 ), 1 );
        check( "oversized mesh samples do not evict cached entries", cache.find( 1 ) == first && cache.find( 3 ) == third, 1 );

        MeshSampleCache zero_budget( 0 );
        const auto empty = std::make_shared<const std::vector<MeshPoint>>();
        check( "zero byte budget accounts for even empty entry overhead", zero_budget.remember( 1, empty ) == empty && !zero_budget.find( 1 ), 1 );
    }

    const std::vector<uint8_t> record = minimal_scene_record( true );
    Scene scene;
    std::string error;
    const bool parsed = parse_scene_record( record.data(), record.size(), scene, &error );
    check( "EDGE scene parses", parsed ? 1 : 0, 1 );
    check( "EDGE east corner row", scene.planes[ 0 ].height_at( SCENE_SIZE, 7 ), SCENE_SIZE + 7 );
    check( "EDGE north corner column", scene.planes[ 0 ].height_at( 9, SCENE_SIZE ), 9 + SCENE_SIZE );
    check( "EDGE shared corner", scene.planes[ 0 ].height_at( SCENE_SIZE, SCENE_SIZE ), SCENE_SIZE * 2 );

    const std::vector<uint8_t> legacy_record = minimal_scene_record( false );
    Scene legacy;
    const bool legacy_parsed = parse_scene_record( legacy_record.data(), legacy_record.size(), legacy, &error );
    check( "legacy scene without EDGE parses", legacy_parsed ? 1 : 0, 1 );
    check( "legacy edge extrapolates flat heights", legacy.planes[ 0 ].height_at( SCENE_SIZE, 7 ), 0 );

    constexpr int grid = SCENE_SIZE * SCENE_SIZE;
    std::vector<uint8_t> angles( SCENE_PLANES * grid );
    angles[ 2 * SCENE_SIZE + 7 ] = 1;
    angles[ grid + 7 * SCENE_SIZE + 2 ] = 2;
    angles.back() = 3;
    const auto angle_record = minimal_scene_record( false, angles );
    check( "ANGL scene parses", parse_scene_record( angle_record.data(), angle_record.size(), scene ), 1 );
    check( "ANGL first plane x-major", scene.planes[ 0 ].angles[ 2 * SCENE_SIZE + 7 ], 1 );
    check( "ANGL second plane x-major", scene.planes[ 1 ].angles[ 7 * SCENE_SIZE + 2 ], 2 );
    check( "ANGL last plane and tile", scene.planes[ 3 ].angles.back(), 3 );
    check( "legacy scene without ANGL parses", parse_scene_record( legacy_record.data(), legacy_record.size(), scene ), 1 );
    check( "legacy scene resets overlay rotation to zero", scene.planes[ 3 ].angles.back(), 0 );
    angles.pop_back();
    const auto short_angle_record = minimal_scene_record( false, angles );
    check( "short ANGL rejected", !parse_scene_record( short_angle_record.data(), short_angle_record.size(), scene, &error ) && error == "bad ANGL length", 1 );

    constexpr float neutral_ambient = 1.15234375f;
    constexpr float draynor_ambient = 0.44140625f;
    std::vector<uint8_t> atmosphere;
    for ( int i = 0; i < 169; i++ ) {
        const bool draynor = i == 2 * 13 + 5;
        push_u32( atmosphere, draynor ? 0x3EE20000u : 0x3F938000u );
        push_u32( atmosphere, draynor ? 0x1267ABu : 0xFFFFFFu );
        push_u32( atmosphere, draynor ? 0x201E1Eu : 0xC8C0A8u );
    }
    const auto atmo_record = minimal_scene_record( false, {}, atmosphere );
    SceneRecord atmo_scene;
    check( "ATMO scene parses", parse_scene_record( atmo_record.data(), atmo_record.size(), atmo_scene ), 1 );
    check( "ATMO Draynor ambient at x-major tile", atmo_scene.atmosphere_ambient_at( 23, 47 ) == draynor_ambient, 1 );
    check( "ATMO transposed tile is neutral", atmo_scene.atmosphere_ambient_at( 47, 23 ) == neutral_ambient, 1 );
    check( "ATMO light RGB decoded", atmo_scene.atmosphere[ 2 * 13 + 5 ].light_rgb, 0x1267AB );
    check( "ATMO fog RGB decoded", atmo_scene.atmosphere[ 2 * 13 + 5 ].fog_rgb, 0x201E1E );
    atmo_scene.atmosphere.front().ambient = draynor_ambient;
    atmo_scene.atmosphere.back().ambient = draynor_ambient;
    check( "ATMO clamps below scene", atmo_scene.atmosphere_ambient_at( -16, -40 ) == draynor_ambient, 1 );
    check( "ATMO clamps beyond scene", atmo_scene.atmosphere_ambient_at( 200, 120 ) == draynor_ambient, 1 );
    check( "legacy scene without ATMO parses", parse_scene_record( legacy_record.data(), legacy_record.size(), atmo_scene ), 1 );
    check( "legacy ATMO resets ambient to neutral", atmo_scene.atmosphere_ambient_at( 23, 47 ) == neutral_ambient, 1 );
    check( "legacy ATMO resets light RGB", atmo_scene.atmosphere[ 2 * 13 + 5 ].light_rgb, 0xFFFFFF );
    check( "legacy ATMO resets fog RGB", atmo_scene.atmosphere[ 2 * 13 + 5 ].fog_rgb, 0xC8C0A8 );
    atmosphere.pop_back();
    const auto short_atmo_record = minimal_scene_record( false, {}, atmosphere );
    check( "short ATMO rejected", !parse_scene_record( short_atmo_record.data(), short_atmo_record.size(), atmo_scene, &error ) && error == "bad ATMO length", 1 );

    const std::vector<uint8_t> walk_record = walk_scene_record( );
    Scene walk_scene;
    const bool walk_parsed = parse_scene_record( walk_record.data(), walk_record.size(), walk_scene, &error );
    check( "WALK scene parses", walk_parsed ? 1 : 0, 1 );
    check( "WALK loc count", static_cast<int>( walk_scene.locs.size() ), 1 );
    check( "WALK blockwalk parsed", walk_scene.locs.empty() ? -99 : walk_scene.locs[ 0 ].blockwalk, 1 );

    if ( block_definitions == nullptr ) block_definitions_initilize_definitions( nullptr );
    {
        Scene floors;
        floors.underlay_types = { FloorType{ 0x805040 }, FloorType{ 0x404040 }, FloorType{ 0x008000 }, FloorType{ 0x204080 } };
        floors.planes[ 1 ].heights.fill( -128 );
        floors.atmosphere[ 13 ].ambient = neutral_ambient * 0.75f;
        floors.atmosphere[ 26 ].ambient = draynor_ambient;
        for ( int x : { 0, 8, 16 } ) {
            for ( int y = 0; y < 4; y++ ) floors.planes[ 1 ].underlays[ x * SCENE_SIZE + y ] = y + 1;
        }
        EntryMap entries;
        voxelize_terrain_entries( floors, entries, 2 );
        const int x0 = int( world_x_from_rs_subtile( floors.origin_x, 0 ) );
        const int z0 = int( world_z_from_rs_subtile( floors.origin_y, 0 ) );
        const int upper_y = base_y() + int( std::nearbyint( vertical_scale() ) );
        auto floor_at = [&]( int x, int y ) {
            const auto it = entries.find( PosKey{ x0 + x * 2, upper_y, z0 - y * 2 } );
            return it == entries.end() ? AIR : it->second.state.id;
        };
        check( "neutral wood floor stays oak", floor_at( 0, 0 ), OAK_PLANKS );
        check( "moderate wood floor becomes spruce", floor_at( 8, 0 ), SPRUCE_PLANKS );
        check( "Draynor wood floor becomes dark oak", floor_at( 16, 0 ), DARK_OAK_PLANKS );
        check( "neutral masonry floor stays stone", floor_at( 0, 1 ), STONE );
        check( "moderate masonry floor becomes cobblestone", floor_at( 8, 1 ), COBBLESTONE );
        check( "Draynor masonry floor becomes cobbled deepslate", floor_at( 16, 1 ), COBBLED_DEEPSLATE );
        check( "Draynor grass stays grass", floor_at( 16, 2 ), GRASS );
        check( "Draynor water stays water", floor_at( 16, 3 ), WATER );
    }
    {
        Scene scenery;
        SceneLoc loc;
        loc.tile_x = 16;
        loc.tile_y = 24;
        loc.min_bounds[ 0 ] = 16 * 128;
        loc.min_bounds[ 2 ] = -26 * 128;
        loc.max_bounds[ 0 ] = 18 * 128;
        loc.max_bounds[ 1 ] = 256;
        loc.max_bounds[ 2 ] = -24 * 128;
        auto has_material = [&]( float ambient, BlockID primary, BlockID secondary = AIR ) {
            scenery.atmosphere[ 2 * 13 + 3 ].ambient = ambient;
            EntryMap entries;
            voxelize_loc_entries( scenery, loc, entries );
            bool found_primary = false, found_secondary = secondary == AIR;
            for ( const auto &pair : entries ) {
                const BlockID id = pair.second.state.id;
                if ( id == primary ) found_primary = true;
                else if ( id == secondary ) found_secondary = true;
                else return false;
            }
            return found_primary && found_secondary;
        };
        loc.shape = 0;
        // These cases isolate atmosphere shading; a visibly pale input keeps
        // the base material birch without relying on texture evidence.
        loc.color = 0xB8B0A0;
        loc.tex_color = -1;
        check( "neutral pale wall stays birch", has_material( neutral_ambient, BIRCH_PLANKS ), 1 );
        check( "moderate pale wall becomes oak", has_material( neutral_ambient * 0.75f, OAK_PLANKS ), 1 );
        check( "Draynor pale wall becomes dark oak", has_material( draynor_ambient, DARK_OAK_PLANKS ), 1 );
        loc.color = 0x505050;
        check( "neutral masonry wall stays stone bricks", has_material( neutral_ambient, STONE_BRICKS ), 1 );
        check( "Draynor masonry wall becomes deepslate bricks", has_material( draynor_ambient, DEEPSLATE_BRICKS ), 1 );
        loc.fill = 30;
        check( "Draynor sparse masonry keeps its wall shape", has_material( draynor_ambient, DEEPSLATE_BRICK_WALL ), 1 );
        // A flat lone roof is all slabs; a raised neighbour piece makes the
        // lower piece's cells against the step into stairs, so both shapes
        // are exercised under the same atmosphere slot.
        auto has_roof_material = [&]( float ambient, BlockID slab, BlockID stair ) {
            scenery.atmosphere[ 2 * 13 + 3 ].ambient = ambient;
            SceneLoc upper = loc;
            upper.tile_x = 18;
            upper.min_bounds[ 0 ] = loc.max_bounds[ 0 ] + ( 128 + voxel_scale() - 1 ) / voxel_scale();
            upper.max_bounds[ 0 ] = upper.min_bounds[ 0 ] + 2 * 128;
            upper.min_bounds[ 1 ] = 128;
            upper.max_bounds[ 1 ] = loc.max_bounds[ 1 ] + 128;
            EntryMap entries;
            voxelize_loc_entries( scenery, loc, entries );
            voxelize_loc_entries( scenery, upper, entries );
            roof_stair_edges( entries );
            bool found_slab = false, found_stair = false;
            for ( const auto &pair : entries ) {
                const BlockID id = pair.second.state.id;
                if ( id == slab ) found_slab = true;
                else if ( id == stair ) found_stair = true;
                else return false;
            }
            return found_slab && found_stair;
        };
        loc.shape = 12;
        loc.color = 0x805040;
        check( "neutral roof stays oak slabs and stairs", has_roof_material( neutral_ambient, OAK_SLAB, OAK_STAIRS ), 1 );
        check( "moderate roof uses spruce slabs and stairs", has_roof_material( neutral_ambient * 0.75f, SPRUCE_SLAB, SPRUCE_STAIRS ), 1 );
        check( "Draynor roof uses dark oak slabs and stairs", has_roof_material( draynor_ambient, DARK_OAK_SLAB, DARK_OAK_STAIRS ), 1 );
        loc.color = 0x505050;
        check( "neutral masonry roof stays stone brick", has_roof_material( neutral_ambient, STONE_BRICK_SLAB, STONE_BRICK_STAIRS ), 1 );
        check( "Draynor masonry roof uses deepslate brick shapes", has_roof_material( draynor_ambient, DEEPSLATE_BRICK_SLAB, DEEPSLATE_BRICK_STAIRS ), 1 );
    }
    {
        Scene floors;
        floors.underlay_types.push_back( FloorType{ 0x008000 } );
        floors.overlay_types.push_back( FloorType{} );
        floors.overlay_types.push_back( FloorType{ -1 } );
        ScenePlane &plane = floors.planes[ 0 ];
        constexpr int shapes[] = { 0, 1, 7, 8 };
        for ( int i = 0; i < 4; i++ ) {
            for ( int rotation = 0; rotation < 4; rotation++ ) {
                const int idx = i * SCENE_SIZE + rotation;
                plane.shapes[ idx ] = shapes[ i ];
                plane.angles[ idx ] = rotation;
                plane.overlays[ idx ] = 1;
                plane.underlays[ idx ] = 1;
            }
        }
        for ( int x = 4; x <= 6; x++ ) {
            ScenePlane &target = floors.planes[ x == 4 ? 0 : 1 ];
            const int idx = x * SCENE_SIZE;
            target.shapes[ idx ] = 1;
            target.overlays[ idx ] = x == 6 ? 1 : 2;
            target.underlays[ idx ] = x == 6 ? 0 : 1;
        }
        floors.planes[ 1 ].heights.fill( -128 );
        const int x0 = int( world_x_from_rs_subtile( floors.origin_x, 0 ) );
        const int z0 = int( world_z_from_rs_subtile( floors.origin_y, 0 ) );
        auto id_at = [&]( const EntryMap &entries, int u, int y, int v ) {
            const auto it = entries.find( PosKey{ x0 + u, y, z0 - v } );
            return it == entries.end() ? AIR : it->second.state.id;
        };
        auto overlay_sample = []( int shape, int rotation, int u, int v, int scale ) {
            for ( int turn = 0; turn < rotation; turn++ ) {
                const int old_u = u;
                u = scale - 1 - v;
                v = old_u;
            }
            if ( shape == 0 ) return true;
            if ( shape == 1 ) return u + v <= scale - 1;
            if ( shape == 7 ) return u + v <= scale / 2 - 1;
            return u + v >= scale / 2 - 1;
        };
        auto shape_mismatches = [&]( int scale, const EntryMap &entries, int i ) {
            int mismatches = 0;
            for ( int rotation = 0; rotation < 4; rotation++ )
                for ( int u = 0; u < scale; u++ )
                    for ( int v = 0; v < scale; v++ ) {
                        const BlockID expected = overlay_sample( shapes[ i ], rotation, u, v, scale ) ? GRASS_PATH : GRASS;
                        mismatches += id_at( entries, i * scale + u, base_y(), rotation * scale + v ) != expected;
                    }
            return mismatches;
        };
        EntryMap default_entries;
        voxelize_terrain_entries( floors, default_entries, 2 );
        check( "scale 2 diagonal keeps ties in all rotations", shape_mismatches( 2, default_entries, 1 ), 0 );
        EntryMap entries;
        voxelize_terrain_entries( floors, entries, 4 );
        check( "plain overlay covers every subtile", shape_mismatches( 4, entries, 0 ), 0 );
        check( "diagonal split across all rotations", shape_mismatches( 4, entries, 1 ), 0 );
        check( "corner split across all rotations", shape_mismatches( 4, entries, 2 ), 0 );
        check( "inverted corner split across all rotations", shape_mismatches( 4, entries, 3 ), 0 );
        const int upper_y = base_y() + int( std::nearbyint( vertical_scale() ) );
        check( "culled ground overlay subtile is air", id_at( entries, 16, base_y(), 0 ), AIR );
        check( "culled ground overlay preserves the underlay", id_at( entries, 19, base_y(), 3 ), GRASS );
        check( "culled upper overlay subtile is air", id_at( entries, 20, upper_y, 0 ), AIR );
        check( "culled upper overlay preserves the underlay", id_at( entries, 23, upper_y, 3 ), GRASS );
        check( "upper overlay emits without underlay", id_at( entries, 24, upper_y, 0 ), OAK_PLANKS );
        check( "upper subtile with neither material is air", id_at( entries, 27, upper_y, 3 ), AIR );
    }
    {
        Scene corners;
        corners.underlay_types = { FloorType{ 0x008000 }, FloorType{ 0xC8A064 } };
        corners.overlay_types.push_back( FloorType{} );
        ScenePlane &ground = corners.planes[ 0 ];
        ground.underlays.fill( 1 );
        auto sand_tile = [&]( int x, int y ) { ground.underlays[ x * SCENE_SIZE + y ] = 2; };
        for ( int x : { 10, 11 } ) for ( int y : { 10, 11 } ) sand_tile( x, y );
        sand_tile( 21, 20 );
        sand_tile( 20, 21 );
        sand_tile( 21, 21 );
        sand_tile( 30, 30 );
        sand_tile( 31, 31 );
        ground.overlays[ 40 * SCENE_SIZE + 40 ] = 1;
        sand_tile( 41, 40 );
        sand_tile( 40, 41 );
        sand_tile( 41, 41 );
        const int x0 = int( world_x_from_rs_subtile( corners.origin_x, 0 ) );
        const int z0 = int( world_z_from_rs_subtile( corners.origin_y, 0 ) );
        auto id_at = [&]( const EntryMap &entries, int u, int v ) {
            const auto it = entries.find( PosKey{ x0 + u, base_y(), z0 - v } );
            return it == entries.end() ? AIR : it->second.state.id;
        };
        EntryMap entries;
        voxelize_terrain_entries( corners, entries, 4 );
        // Each outer corner of the 2x2 sand block chamfers its 3 innermost
        // voxels to grass; the rest of the block stays sand.
        check( "sand block corner chamfers to grass", id_at( entries, 40, 40 ), GRASS );
        check( "sand block chamfer leg along x", id_at( entries, 41, 40 ), GRASS );
        check( "sand block chamfer leg along z", id_at( entries, 40, 41 ), GRASS );
        check( "sand block keeps voxel past chamfer", id_at( entries, 41, 41 ), SAND );
        check( "sand block keeps voxel beside chamfer", id_at( entries, 42, 40 ), SAND );
        check( "sand block corner +x -z chamfers", id_at( entries, 47, 40 ), GRASS );
        check( "sand block corner +x -z leg", id_at( entries, 46, 40 ), GRASS );
        check( "sand block corner +x +z chamfers", id_at( entries, 47, 47 ), GRASS );
        check( "sand block corner -x +z chamfers", id_at( entries, 40, 47 ), GRASS );
        check( "sand block inner corner stays sand", id_at( entries, 43, 43 ), SAND );
        check( "diagonal grass tile keeps its corner", id_at( entries, 39, 39 ), GRASS );
        check( "edge-adjacent grass corner unchanged", id_at( entries, 39, 40 ), GRASS );
        // L-shape: the lone grass tile's 3-vs-1 corner becomes sand.
        check( "grass L corner chamfers to sand", id_at( entries, 83, 83 ), SAND );
        check( "grass L chamfer leg along x", id_at( entries, 82, 83 ), SAND );
        check( "grass L chamfer leg along z", id_at( entries, 83, 82 ), SAND );
        check( "grass L keeps voxel past chamfer", id_at( entries, 82, 82 ), GRASS );
        // Checkerboard: the diagonal matches the tile, so nothing smooths.
        check( "checkerboard sand corner unchanged", id_at( entries, 123, 123 ), SAND );
        check( "checkerboard grass corner unchanged", id_at( entries, 124, 123 ), GRASS );
        // Overlay tiles never chamfer even in a 3-vs-1 configuration.
        check( "overlay tile corner stays overlay", id_at( entries, 163, 163 ), GRASS_PATH );
        check( "overlay tile far corner stays overlay", id_at( entries, 160, 163 ), GRASS_PATH );
        EntryMap entries2;
        voxelize_terrain_entries( corners, entries2, 2 );
        check( "scale 2 chamfers only the corner voxel", id_at( entries2, 20, 20 ), GRASS );
        check( "scale 2 keeps the voxel past the corner", id_at( entries2, 21, 21 ), SAND );
    }
    {
        Scene shaped;
        shaped.underlay_types = { FloorType{ 0x606060 }, FloorType{ 0x6B4A2A } };
        shaped.overlay_types.push_back( FloorType{} );
        ScenePlane &ground = shaped.planes[ 0 ];
        ground.underlays.fill( 1 );
        auto shape_tile = [&]( int x, int y, int underlay ) {
            const int i = x * SCENE_SIZE + y;
            ground.shapes[ i ] = 3;
            ground.overlays[ i ] = 1;
            ground.underlays[ i ] = underlay;
        };
        auto overlay_tile = [&]( int x, int y ) {
            ground.shapes[ x * SCENE_SIZE + y ] = 0;
            ground.overlays[ x * SCENE_SIZE + y ] = 1;
            ground.underlays[ x * SCENE_SIZE + y ] = 1;
        };
        // The logout-spot layout: a shaped path-border tile whose own underlay
        // is dirt while the underlay terrain beside it is stone.
        shape_tile( 10, 10, 2 );
        overlay_tile( 11, 10 );
        overlay_tile( 10, 11 );
        overlay_tile( 11, 11 );
        // Every underlay-only neighbour shares the tile's material: unchanged.
        shape_tile( 20, 10, 2 );
        for ( int dx = -1; dx <= 1; dx++ )
            for ( int dy = -1; dy <= 1; dy++ )
                if ( dx || dy ) ground.underlays[ ( 20 + dx ) * SCENE_SIZE + 10 + dy ] = 2;
        // No underlay-only neighbour at all: own underlay survives.
        shape_tile( 30, 10, 2 );
        for ( int dx = -1; dx <= 1; dx++ )
            for ( int dy = -1; dy <= 1; dy++ )
                if ( dx || dy ) overlay_tile( 30 + dx, 10 + dy );
        const int x0 = int( world_x_from_rs_subtile( shaped.origin_x, 0 ) );
        const int z0 = int( world_z_from_rs_subtile( shaped.origin_y, 0 ) );
        auto id_at = [&]( const EntryMap &entries, int u, int v ) {
            const auto it = entries.find( PosKey{ x0 + u, base_y(), z0 - v } );
            return it == entries.end() ? AIR : it->second.state.id;
        };
        // Mirrors subtile_uses_overlay for cache shape 3, rotation 0: the
        // single triangle through cache vertices 3(128,0), 5(128,128),
        // 6(64,128) — triangle indices index the shape's vertex list.
        auto shape3_overlay = []( int su, int sv, int scale ) {
            const int64_t denominator = 2LL * 4 * scale;
            int hits = 0;
            for ( int i = 0; i < 4; i++ )
                for ( int j = 0; j < 4; j++ ) {
                    const int64_t x = ( 8LL * su + 2 * i + 1 ) * 128;
                    const int64_t y = ( 8LL * sv + 2 * j + 1 ) * 128;
                    auto side = [&]( int64_t ax, int64_t ay, int64_t bx, int64_t by ) {
                        return ( bx - ax ) * ( y - ay * denominator ) - ( by - ay ) * ( x - ax * denominator );
                    };
                    if ( side( 128, 0, 128, 128 ) >= 0 && side( 128, 128, 64, 128 ) >= 0 && side( 64, 128, 128, 0 ) >= 0 ) hits++;
                }
            return hits >= 8;
        };
        EntryMap entries;
        voxelize_terrain_entries( shaped, entries, 4 );
        int path = 0, stone = 0, wrong = 0;
        for ( int su = 0; su < 4; su++ )
            for ( int sv = 0; sv < 4; sv++ ) {
                const BlockID id = id_at( entries, 40 + su, 40 + sv );
                const BlockID expected = shape3_overlay( su, sv, 4 ) ? GRASS_PATH : STONE;
                wrong += id != expected;
                path += id == GRASS_PATH;
                stone += id == STONE;
            }
        check( "shaped tile underlay voxels take nearest underlay material", wrong, 0 );
        check( "shaped tile keeps its overlay voxels", path > 0 ? 1 : 0, 1 );
        check( "shaped tile has no dirt voxels", stone > 0 ? 1 : 0, 1 );
        check( "same-material neighbours keep own underlay", id_at( entries, 80, 40 ) == DIRT || id_at( entries, 80, 40 ) == GRASS_PATH ? 1 : 0, 1 );
        check( "all-overlay neighbours keep own underlay", id_at( entries, 120, 40 ) == DIRT || id_at( entries, 120, 40 ) == GRASS_PATH ? 1 : 0, 1 );
    }
    register_dynamic_content();
    const BlockID small_stones = external_block_from_key( "2009scape:small_stones" );
    check( "small stones use external block range", static_cast<int>( small_stones ), EXTERNAL_BLOCK_FIRST_ID );
    check( "small stones are non-colliding", small_stones < LAST_BLOCK_ID && !block_definition_get_definition( small_stones )->collides_with_player ? 1 : 0, 1 );
    check( "small stones are shallow", small_stones < LAST_BLOCK_ID ? block_definition_get_definition( small_stones )->scale.y : 0, 3 );
    check( "small stones expose a runtime name", small_stones < LAST_BLOCK_ID && block_definition_get_name( small_stones ) != nullptr && strcmp( block_definition_get_name( small_stones ), "RS_SMALL_STONES" ) == 0 ? 1 : 0, 1 );

    const BlockID small_pebbles = external_block_from_key( "2009scape:small_pebbles" );
    const BlockID stone_shards = external_block_from_key( "2009scape:stone_shards" );
    const BlockID debris_scatter = external_block_from_key( "2009scape:debris_scatter" );
    const BlockID leaf_litter = external_block_from_key( "2009scape:leaf_litter" );
    const BlockID wood_debris = external_block_from_key( "2009scape:wood_debris" );
    check( "small pebbles registered externally", small_pebbles >= EXTERNAL_BLOCK_FIRST_ID && small_pebbles < EXTERNAL_BLOCK_FIRST_ID + EXTERNAL_BLOCK_COUNT ? 1 : 0, 1 );
    check( "small pebbles use multi-box shape", small_pebbles < LAST_BLOCK_ID ? block_definition_get_definition( small_pebbles )->custom_shape : 0, BLOCK_CUSTOM_SHAPE_SMALL_PEBBLES );
    check( "stone shards use multi-box shape", stone_shards < LAST_BLOCK_ID ? block_definition_get_definition( stone_shards )->custom_shape : 0, BLOCK_CUSTOM_SHAPE_STONE_SHARDS );
    check( "debris scatter uses multi-box shape", debris_scatter < LAST_BLOCK_ID ? block_definition_get_definition( debris_scatter )->custom_shape : 0, BLOCK_CUSTOM_SHAPE_DEBRIS_SCATTER );
    check( "leaf litter uses multi-box shape", leaf_litter < LAST_BLOCK_ID ? block_definition_get_definition( leaf_litter )->custom_shape : 0, BLOCK_CUSTOM_SHAPE_LEAF_LITTER );
    check( "wood debris uses multi-box shape", wood_debris < LAST_BLOCK_ID ? block_definition_get_definition( wood_debris )->custom_shape : 0, BLOCK_CUSTOM_SHAPE_WOOD_DEBRIS );
    SceneLoc pebbles_loc;
    pebbles_loc.id = 3149;
    pebbles_loc.type_id = 3149;
    check( "object 3149 maps to stone button", ground_decor_block_id( pebbles_loc, nullptr ), STONE_BUTTON );
    pebbles_loc.id = 23100;
    pebbles_loc.type_id = 23100;
    check( "object 23100 maps to stone button", ground_decor_block_id( pebbles_loc, nullptr ), STONE_BUTTON );
    pebbles_loc.id = 336;
    pebbles_loc.type_id = 336;
    check( "object 336 maps to stone button", ground_decor_block_id( pebbles_loc, nullptr ), STONE_BUTTON );
    pebbles_loc.id = 4342;
    pebbles_loc.type_id = 4342;
    check( "object 4342 maps to stone button", ground_decor_block_id( pebbles_loc, nullptr ), STONE_BUTTON );
    pebbles_loc.id = 24229;
    pebbles_loc.type_id = 24229;
    check( "object 24229 maps to stone button", ground_decor_block_id( pebbles_loc, nullptr ), STONE_BUTTON );
    pebbles_loc.color = 0x202020;
    check( "dark pebbles map to polished blackstone button", ground_decor_block_id( pebbles_loc, nullptr ), POLISHED_BLACKSTONE_BUTTON );
    pebbles_loc.color = -1;
    pebbles_loc.id = 24246;
    pebbles_loc.type_id = 24246;
    check( "object 24246 maps to debris scatter", ground_decor_block_id( pebbles_loc, nullptr ), debris_scatter );
    pebbles_loc.id = 24325;
    pebbles_loc.type_id = 24325;
    check( "object 24325 maps to leaf litter", ground_decor_block_id( pebbles_loc, nullptr ), leaf_litter );
    pebbles_loc.id = 24327;
    pebbles_loc.type_id = 24327;
    check( "object 24327 maps to leaf litter", ground_decor_block_id( pebbles_loc, nullptr ), leaf_litter );
    pebbles_loc.id = 38426;
    pebbles_loc.type_id = 38426;
    check( "object 38426 maps to wood debris", ground_decor_block_id( pebbles_loc, nullptr ), wood_debris );

    SceneLoc flat_loc;
    flat_loc.id = 99999;
    flat_loc.type_id = 99999;
    flat_loc.name = "null";
    flat_loc.color = 6644572;
    flat_loc.max_bounds[ 0 ] = 128;
    flat_loc.max_bounds[ 1 ] = 8;
    flat_loc.max_bounds[ 2 ] = 128;
    auto collides = []( const SceneLoc &loc ) {
        const BlockID id = static_cast<BlockID>( ground_decor_block_id( loc, nullptr ) );
        return id < LAST_BLOCK_ID && block_definition_get_definition( id )->collides_with_player;
    };
    flat_loc.shape = 22;
    flat_loc.blockwalk = 2;
    check( "shape 22 blockwalk 2 stays carpet", collides( flat_loc ) ? 1 : 0, 0 );
    check( "shape 22 blockwalk 2 walk surface collides",
           static_cast<BlockID>( ground_decor_block_id( flat_loc, nullptr, true ) ) < LAST_BLOCK_ID &&
                   block_definition_get_definition( static_cast<BlockID>( ground_decor_block_id( flat_loc, nullptr, true ) ) )->collides_with_player ? 1 : 0, 1 );
    flat_loc.blockwalk = 1;
    check( "shape 22 blockwalk 1 collides", collides( flat_loc ) ? 1 : 0, 1 );
    flat_loc.name = "Trapdoor";
    check( "blocking trapdoor loc maps to TRAPDOOR", ground_decor_block_id( flat_loc, nullptr ), TRAPDOOR );
    flat_loc.name = "null";
    flat_loc.shape = 10;
    flat_loc.blockwalk = 2;
    check( "shape 10 blockwalk 2 collides", collides( flat_loc ) ? 1 : 0, 1 );
    flat_loc.blockwalk = -1;
    check( "missing blockwalk stays non-colliding", collides( flat_loc ) ? 1 : 0, 0 );

    // Lumbridge bridge deck: level-1 flat decor over a culled plane-1 overlay
    // is the only floor there, so it must collide even when blockwalk is 2.
    SceneLoc deck_loc;
    deck_loc.id = 33905;
    deck_loc.type_id = 33905;
    deck_loc.name = "null";
    deck_loc.shape = 22;
    deck_loc.blockwalk = 2;
    deck_loc.level = 1;
    deck_loc.color = 6842208;
    deck_loc.min_bounds[ 1 ] = 240;
    deck_loc.max_bounds[ 0 ] = 128;
    deck_loc.max_bounds[ 1 ] = 244;
    deck_loc.max_bounds[ 2 ] = 128;
    Scene deck_scene;
    deck_scene.planes[ 1 ].overlays[ 0 ] = 1;
    deck_scene.overlay_types.resize( 1 );
    deck_scene.overlay_types[ 0 ].color = -1;
    auto all_entries_collide = []( EntryMap &entries ) {
        if ( entries.empty() ) return -1;
        for ( const auto &pair : entries ) {
            const BlockID id = pair.second.state.id;
            if ( id >= LAST_BLOCK_ID || !block_definition_get_definition( id )->collides_with_player ) return 0;
        }
        return 1;
    };
    EntryMap deck_entries;
    voxelize_loc_entries( deck_scene, deck_loc, deck_entries );
    check( "bridge deck over culled floor collides", all_entries_collide( deck_entries ), 1 );
    deck_scene.overlay_types[ 0 ].color = 0x808080;
    EntryMap floored_entries;
    voxelize_loc_entries( deck_scene, deck_loc, floored_entries );
    check( "flat decor over a real floor stays carpet", all_entries_collide( floored_entries ), 0 );

    check( "full_variant inverts slab_variant",
           full_variant( slab_variant( COBBLESTONE ) ) == COBBLESTONE && full_variant( COBBLESTONE_SLAB ) == COBBLESTONE &&
                   full_variant( SANDSTONE_SLAB ) == SANDSTONE && full_variant( STONE_SLAB ) == STONE && full_variant( TORCH ) == TORCH,
           1 );

    // Lumbridge river bridge (zone 402,402): deck decor locs 33905 sit at
    // level 1 over tiles 3240..3250 x 3225..3226 whose plane-1 overlay is
    // culled, while level-0 arch locs 33887..33901 carry masonry up through
    // the deck. The deck must voxelize as a half-block heightfield of the
    // plane-1 corner heights (240,240,272,296,320,336,336,320,296,272,240,240
    // along the arch) with the lower-plane loc clipped under it, so the walk
    // surface never steps more than half a block.
    {
        const int scale = voxel_scale();
        Scene arch;
        arch.underlay_types = { FloorType{ 0x008000 } };
        arch.planes[ 0 ].underlays.fill( 1 );
        arch.planes[ 0 ].heights.fill( -240 );
        const int profile[] = { 240, 240, 272, 296, 320, 336, 336, 320, 296, 272, 240, 240 };
        const int deck_tx0 = 20, deck_ty = 10;
        ScenePlane &deck_plane = arch.planes[ 1 ];
        for ( int x = 0; x < SCENE_SIZE; x++ )
            for ( int y = 0; y < SCENE_SIZE; y++ )
                deck_plane.heights[ x * SCENE_SIZE + y ] = -profile[ std::clamp( x - deck_tx0, 0, 11 ) ];
        arch.overlay_types.resize( 1 );
        arch.overlay_types[ 0 ].color = -1;
        for ( int ty = deck_ty; ty <= deck_ty + 1; ty++ )
            for ( int tx = deck_tx0; tx <= deck_tx0 + 10; tx++ )
                deck_plane.overlays[ tx * SCENE_SIZE + ty ] = 1;
        for ( int ty = deck_ty; ty <= deck_ty + 1; ty++ ) {
            for ( int tx = deck_tx0; tx <= deck_tx0 + 10; tx++ ) {
                SceneLoc dl;
                dl.id = dl.type_id = 33905;
                dl.name = "null";
                dl.shape = 22;
                dl.blockwalk = 2;
                dl.level = 1;
                dl.tile_x = tx;
                dl.tile_y = ty;
                dl.color = 6842208;
                dl.min_bounds[ 0 ] = tx * 128;
                dl.max_bounds[ 0 ] = ( tx + 1 ) * 128;
                dl.min_bounds[ 1 ] = 240;
                dl.max_bounds[ 1 ] = 244;
                dl.min_bounds[ 2 ] = -( ty + 1 ) * 128;
                dl.max_bounds[ 2 ] = -ty * 128;
                arch.locs.push_back( dl );
            }
        }
        // RS object 33887: arch masonry reaching through the deck from below.
        SceneLoc arch_loc;
        arch_loc.id = arch_loc.type_id = 33887;
        arch_loc.name = "null";
        arch_loc.shape = 10;
        arch_loc.level = 0;
        arch_loc.tile_x = deck_tx0 + 5;
        arch_loc.tile_y = deck_ty;
        arch_loc.color = 6052692;
        arch_loc.tex = 72;
        arch_loc.fill = 43;
        arch_loc.min_bounds[ 0 ] = ( deck_tx0 + 5 ) * 128;
        arch_loc.max_bounds[ 0 ] = ( deck_tx0 + 6 ) * 128;
        arch_loc.min_bounds[ 1 ] = 0;
        arch_loc.max_bounds[ 1 ] = 336;
        arch_loc.min_bounds[ 2 ] = -( deck_ty + 1 ) * 128;
        arch_loc.max_bounds[ 2 ] = -deck_ty * 128;
        arch.locs.push_back( arch_loc );

        EntryMap merged, dyn;
        voxelize_scene_entries( arch, merged, dyn );
        for ( const auto &pair : dyn ) merge_entry( merged, pair.second );
        std::map<std::pair<int, int>, const Entry *> tops;
        for ( const auto &pair : merged ) {
            const auto key = std::make_pair( pair.first.x, pair.first.z );
            const auto it = tops.find( key );
            if ( it == tops.end() || pair.first.y > it->second->y ) tops[ key ] = &pair.second;
        }
        auto surface = []( const Entry &e ) {
            const Block *def = block_definition_get_definition( e.state.id );
            return e.y + ( def != nullptr && def->is_slab ? 0.5 : 1.0 );
        };
        int missing = 0, bad_top = 0;
        double max_step = 0;
        for ( int ty = deck_ty; ty <= deck_ty + 1; ty++ ) {
            for ( int tx = deck_tx0; tx <= deck_tx0 + 10; tx++ ) {
                for ( int lx = tx * scale; lx < ( tx + 1 ) * scale; lx++ ) {
                    for ( int ly = ty * scale; ly < ( ty + 1 ) * scale; ly++ ) {
                        const int x = int( round( world_x_from_rs_subtile( arch.origin_x, lx ) ) );
                        const int z = int( round( world_z_from_rs_subtile( arch.origin_y, ly ) ) );
                        const auto top = tops.find( { x, z } );
                        if ( top == tops.end() ) {
                            missing++;
                            continue;
                        }
                        const BlockID id = top->second->state.id;
                        if ( id != COBBLESTONE && id != COBBLESTONE_SLAB ) bad_top++;
                        if ( lx > deck_tx0 * scale ) {
                            const auto prev = tops.find( { x - 1, z } );
                            if ( prev != tops.end() ) max_step = std::max( max_step, std::fabs( surface( *top->second ) - surface( *prev->second ) ) );
                        }
                    }
                }
            }
        }
        check( "arched deck fills every column", missing, 0 );
        check( "arched deck top is always its own material", bad_top, 0 );
        check( "arched deck never steps over half a block", max_step <= 0.5 ? 1 : 0, 1 );
    }

    // Falador moat bridge, object 11655 at RS 2964,3364: a deck whose bounds
    // end exactly on a tile edge covers only its own subtiles — an inclusive
    // max would spill one extra cell into the neighbouring tile's floor.
    {
        Scene edge_scene;
        edge_scene.planes[ 1 ].overlays[ 0 ] = 1;
        edge_scene.overlay_types.resize( 1 );
        edge_scene.overlay_types[ 0 ].color = -1;
        SceneLoc edge_loc = deck_loc;
        edge_loc.min_bounds[ 0 ] = 0;
        edge_loc.max_bounds[ 0 ] = 128;
        edge_loc.min_bounds[ 2 ] = -128;
        edge_loc.max_bounds[ 2 ] = 0;
        EntryMap edge_entries;
        voxelize_loc_entries( edge_scene, edge_loc, edge_entries );
        check( "edge-exact deck covers only its own subtiles", int( edge_entries.size() ), voxel_scale() * voxel_scale() );
    }

    // Falador moat bridge approach, loc 33501 at RS 2964-2965,3365-3366: a
    // run of full-block surface-skin cells climbing one block per column
    // becomes bottom stairs ascending toward the higher neighbour, while
    // bumps, buried cells and non-candidate terrain stay put.
    {
        EntryMap ramp;
        std::vector<PosKey> tops;
        auto column = [ & ]( int x, int z, int top, BlockID id ) {
            for ( int y = 63; y <= top; y++ )
                ramp[ PosKey{ x, y, z } ] = Entry{ x, y, z, make_state( id ), entry_priority( id ) };
        };
        const int ramp_tops[] = { 64, 65, 66, 66 };
        for ( int x = 0; x < 4; x++ ) {
            column( x, 0, ramp_tops[ x ], OAK_PLANKS );
            tops.push_back( { x, ramp_tops[ x ], 0 } );
        }
        const int bump_tops[] = { 64, 65, 64 };
        for ( int x = 0; x < 3; x++ ) {
            column( x, 10, bump_tops[ x ], OAK_PLANKS );
            tops.push_back( { x, bump_tops[ x ], 10 } );
        }
        column( 5, 0, 66, OAK_PLANKS );
        tops.push_back( { 5, 65, 0 } );
        tops.push_back( { 5, 66, 0 } );
        column( 7, 0, 65, GRASS );
        walk_ramp_stairs( ramp, tops );
        auto at = [ & ]( int x, int y, int z ) -> BlockState {
            const auto it = ramp.find( PosKey{ x, y, z } );
            return it == ramp.end() ? make_state( AIR ) : it->second.state;
        };
        check( "walk ramp first rise becomes a stair", at( 1, 65, 0 ).id == OAK_STAIRS && at( 1, 65, 0 ).rotation == 1, 1 );
        check( "walk ramp second rise becomes a stair", at( 2, 66, 0 ).id == OAK_STAIRS && at( 2, 66, 0 ).rotation == 1, 1 );
        check( "walk ramp foot stays a full block", at( 0, 64, 0 ).id, OAK_PLANKS );
        check( "walk ramp top stays a full block", at( 3, 66, 0 ).id, OAK_PLANKS );
        check( "isolated bump stays a full block", at( 1, 65, 10 ).id, OAK_PLANKS );
        check( "buried candidate stays a full block", at( 5, 65, 0 ).id, OAK_PLANKS );
        check( "non-candidate terrain stays put", at( 7, 65, 0 ).id, GRASS );
    }

    BlockBox shape_boxes[ CUSTOM_SHAPE_MAX_BOXES ];
    const int pebble_box_count = custom_shape_boxes( BLOCK_CUSTOM_SHAPE_SMALL_PEBBLES, shape_boxes );
    check( "small pebbles emit two boxes", pebble_box_count, 2 );
    int scatter_boxes_in_cell = 1;
    for ( int shape = BLOCK_CUSTOM_SHAPE_SMALL_PEBBLES; shape <= BLOCK_CUSTOM_SHAPE_WOOD_DEBRIS; shape++ ) {
        const int count = custom_shape_boxes( static_cast<unsigned char>( shape ), shape_boxes );
        for ( int box = 0; box < count; box++ ) {
            for ( int axis = 0; axis < 3; axis++ ) {
                if ( shape_boxes[ box ].offset[ axis ] < 0 || shape_boxes[ box ].scale[ axis ] < 1 ||
                     shape_boxes[ box ].offset[ axis ] + shape_boxes[ box ].scale[ axis ] > 16 ) scatter_boxes_in_cell = 0;
            }
            if ( ( shape_boxes[ box ].skip_faces & ( 1u << FACE_BOTTOM ) ) == 0 ) scatter_boxes_in_cell = 0;
        }
    }
    check( "scatter shape boxes fit and skip ground caps", scatter_boxes_in_cell, 1 );

    check( "white textured canopy reads as leaves", tree_mesh_leaf_weight( pack_mesh_style( 0x94e7, 8, 0 ) ), 2 );
    check( "white tropical canopy reads as leaves", tree_mesh_leaf_weight( pack_mesh_style( 0x007f, 29, 0 ) ), 2 );
    check( "green untextured canopy reads as leaves", tree_mesh_leaf_weight( pack_mesh_style( 0x4f3f, -1, 0 ) ), 2 );
    check( "black canopy shade weakly reads as leaves", tree_mesh_leaf_weight( pack_mesh_style( 0x0000, -1, 0 ) ), 1 );
    check( "brown bark does not read as leaves", tree_mesh_leaf_weight( pack_mesh_style( 0x1621, 77, 0 ) ), 0 );

    {
        Scene woodland;
        GeometryModel model;
        model.vertices = { 14, 4, -14, 42, 4, -42, 14, 184, -14,
                           -94, 180, -14, 143, 180, -42, 14, 377, -14 };
        model.triangles = { 0, 1, 2, 3, 4, 5 };
        model.colors = { 0x1931, 0x007f };
        model.textures = { 80, 30 };
        woodland.geometry_models.push_back( model );
        SceneLoc loc;
        loc.id = loc.type_id = 3879;
        loc.name = "Tree";
        loc.options_joined = "Chop down";
        loc.shape = 10;
        loc.tile_x = loc.tile_y = 5;
        loc.geometry = 0;
        loc.geometry_pos[ 0 ] = 640;
        loc.geometry_pos[ 2 ] = -640;
        loc.min_bounds[ 0 ] = 546;
        loc.min_bounds[ 1 ] = 4;
        loc.min_bounds[ 2 ] = -682;
        loc.max_bounds[ 0 ] = 783;
        loc.max_bounds[ 1 ] = 377;
        loc.max_bounds[ 2 ] = -654;

        EntryMap entries;
        voxelize_loc_entries( woodland, loc, entries );
        const int trunk_x = int( world_x_from_rs_subtile( woodland.origin_x, loc.tile_x * voxel_scale() ) );
        const int trunk_z = int( world_z_from_rs_subtile( woodland.origin_y, loc.tile_y * voxel_scale() ) );
        const auto trunk = entries.find( PosKey{ trunk_x, base_y() + 1, trunk_z } );
        check( "Tirannwn tree mesh preserves the bark trunk", trunk != entries.end() && trunk->second.state.id == OAK_LOG, 1 );
        int lowest_leaf = 1 + base_y() + int( std::ceil( vertical_scale() * 377 / 128 ) );
        int highest_leaf = base_y();
        bool overhang = false;
        for ( const auto &pair : entries ) {
            if ( pair.second.state.id != OAK_LEAVES_PERSISTENT ) continue;
            lowest_leaf = std::min( lowest_leaf, pair.first.y );
            highest_leaf = std::max( highest_leaf, pair.first.y );
            overhang |= pair.first.x != trunk_x;
        }
        check( "Tirannwn foliage follows the overhanging mesh", overhang && highest_leaf > lowest_leaf, 1 );
    }

    SceneLoc tropical_leaves_loc;
    tropical_leaves_loc.id = 1329;
    tropical_leaves_loc.type_id = 1329;
    tropical_leaves_loc.name = "Tropical leaves";
    tropical_leaves_loc.shape = 10;
    tropical_leaves_loc.max_bounds[ 0 ] = 128;
    tropical_leaves_loc.max_bounds[ 1 ] = 512;
    tropical_leaves_loc.max_bounds[ 2 ] = 128;
    check( "tropical leaves classify as tree canopy", classify_voxel_loc( tropical_leaves_loc ) == "tree" ? 1 : 0, 1 );
    EntryMap tropical_entries;
    voxelize_loc_entries( scene, tropical_leaves_loc, tropical_entries );
    int tropical_jungle_leaves = 0;
    int tropical_magenta = 0;
    for ( const auto &pair : tropical_entries ) {
        if ( pair.second.state.id == JUNGLE_LEAVES_PERSISTENT ) tropical_jungle_leaves++;
        if ( pair.second.state.id == MAGENTA_WOOL ) tropical_magenta++;
    }
    check( "tropical canopy uses jungle leaves", tropical_jungle_leaves > 0 ? 1 : 0, 1 );
    check( "tropical canopy never uses magenta fallback", tropical_magenta, 0 );

    SceneLoc stones_loc;
    stones_loc.id = 3149;
    stones_loc.type_id = 3149;
    stones_loc.name = "null";
    stones_loc.shape = 10;
    stones_loc.max_bounds[ 0 ] = 64;
    stones_loc.max_bounds[ 1 ] = 240;
    stones_loc.max_bounds[ 2 ] = 128;
    check( "object 3149 classifies as ground decor", classify_voxel_loc( stones_loc ) == "ground_decor" ? 1 : 0, 1 );
    EntryMap stones_entries;
    voxelize_loc_entries( scene, stones_loc, stones_entries );
    check( "small stones voxelize to exactly one cell", static_cast<int>( stones_entries.size() ), 1 );
    const auto stones_entry = stones_entries.begin();
    const bool stones_is_button = stones_entry != stones_entries.end() &&
                                  block_definition_get_definition( stones_entry->second.state.id )->is_button;
    check( "small stones voxelize to a button", stones_is_button ? 1 : 0, 1 );
    check( "small stones button is floor mounted",
           stones_entry != stones_entries.end() && ( stones_entry->second.state.rotation == BUTTON_ROT_FLOOR || stones_entry->second.state.rotation == BUTTON_ROT_FLOOR_X ) ? 1 : 0, 1 );
    check( "small stones never use the external block", stones_entry != stones_entries.end() && stones_entry->second.state.id != small_stones ? 1 : 0, 1 );

    SceneLoc flowerbed_loc;
    flowerbed_loc.id = 24100;
    flowerbed_loc.type_id = 24100;
    flowerbed_loc.name = "Flowerbed";
    flowerbed_loc.shape = 10;
    flowerbed_loc.color = 0x094050;
    flowerbed_loc.max_bounds[ 0 ] = 128;
    flowerbed_loc.max_bounds[ 1 ] = 64;
    flowerbed_loc.max_bounds[ 2 ] = 128;
    check( "flowerbed classifies as plant", classify_voxel_loc( flowerbed_loc ) == "plant" ? 1 : 0, 1 );
    EntryMap flowerbed_entries;
    voxelize_loc_entries( scene, flowerbed_loc, flowerbed_entries );
    int flowerbed_blue = 0;
    int flowerbed_red_wool = 0;
    for ( const auto &pair : flowerbed_entries ) {
        if ( pair.second.state.id == LARGE_BLUE_FLOWER ) flowerbed_blue++;
        if ( pair.second.state.id == RED_WOOL || pair.second.state.id == RED_WOOL_SLAB ) flowerbed_red_wool++;
    }
    check( "flowerbed uses blue flowers", flowerbed_blue > 0 ? 1 : 0, 1 );
    check( "flowerbed never uses red wool", flowerbed_red_wool, 0 );

    SceneLoc brown_roof_loc;
    brown_roof_loc.id = 33691;
    brown_roof_loc.type_id = 33691;
    brown_roof_loc.name = "null";
    brown_roof_loc.shape = 10;
    brown_roof_loc.color = 6577484;
    brown_roof_loc.max_bounds[ 0 ] = 128;
    brown_roof_loc.max_bounds[ 1 ] = 109;
    brown_roof_loc.max_bounds[ 2 ] = 128;
    check( "brown sloped roof is not vegetation", classify_voxel_loc( brown_roof_loc ) == "decor" ? 1 : 0, 1 );
    brown_roof_loc.color = 6518871;
    check( "clearly green anonymous scenery stays vegetation", classify_voxel_loc( brown_roof_loc ) == "plant" ? 1 : 0, 1 );

    // The huge non-cuttable tree canopy west of Lumbridge castle is anonymous,
    // averages grey from its white/green leaf-textured faces, and has a 7x7-tile
    // footprint. Its dominant foliage texture average is green, and that visible
    // texture evidence must win over the wall fallback.
    SceneLoc lumbridge_canopy_loc;
    lumbridge_canopy_loc.id = 36704;
    lumbridge_canopy_loc.type_id = 36704;
    lumbridge_canopy_loc.name = "null";
    lumbridge_canopy_loc.shape = 10;
    lumbridge_canopy_loc.color = 0x676868;
    lumbridge_canopy_loc.tex = 8;
    lumbridge_canopy_loc.tex_color = 0x657530;
    lumbridge_canopy_loc.fill = 70;
    lumbridge_canopy_loc.max_bounds[ 0 ] = 835;
    lumbridge_canopy_loc.max_bounds[ 1 ] = 420;
    lumbridge_canopy_loc.max_bounds[ 2 ] = 775;
    check( "huge Lumbridge canopy classifies as tree", classify_voxel_loc( lumbridge_canopy_loc ) == "tree" ? 1 : 0, 1 );

    // Object 1133 is the bottom anonymous trunk segment under that canopy
    // (1135/1138/1143 stack above it). Its dark saturated brown vertex tint
    // stays wood after modulation by the pale bark texture; the bright texture
    // average must not turn the trunk into a quartz pillar.
    SceneLoc lumbridge_trunk_loc;
    lumbridge_trunk_loc.id = 1133;
    lumbridge_trunk_loc.type_id = 1133;
    lumbridge_trunk_loc.name = "null";
    lumbridge_trunk_loc.shape = 10;
    lumbridge_trunk_loc.color = 0x47330e;
    lumbridge_trunk_loc.tex = 77;
    lumbridge_trunk_loc.tex_color = 0xd1cbca;
    lumbridge_trunk_loc.fill = 42;
    lumbridge_trunk_loc.max_bounds[ 0 ] = 113;
    lumbridge_trunk_loc.max_bounds[ 1 ] = 240;
    lumbridge_trunk_loc.min_bounds[ 2 ] = -125;
    check( "huge Lumbridge trunk segment classifies as pillar", classify_voxel_loc( lumbridge_trunk_loc ) == "pillar" ? 1 : 0, 1 );
    EntryMap lumbridge_trunk_entries;
    voxelize_loc_entries( scene, lumbridge_trunk_loc, lumbridge_trunk_entries );
    int lumbridge_trunk_spruce = 0, lumbridge_trunk_quartz = 0;
    for ( const auto &pair : lumbridge_trunk_entries ) {
        if ( pair.second.state.id == SPRUCE_LOG ) lumbridge_trunk_spruce++;
        if ( pair.second.state.id == QUARTZ_PILLAR ) lumbridge_trunk_quartz++;
    }
    check( "huge Lumbridge trunk voxelizes as spruce log", lumbridge_trunk_spruce > 0 ? 1 : 0, 1 );
    check( "huge Lumbridge trunk never quartz", lumbridge_trunk_quartz, 0 );

    SceneLoc mossy_wall_loc;
    mossy_wall_loc.id = 23810;
    mossy_wall_loc.type_id = 23810;
    mossy_wall_loc.name = "null";
    mossy_wall_loc.shape = 10;
    mossy_wall_loc.color = 0x474e3e;
    mossy_wall_loc.tex = 187;
    mossy_wall_loc.tex_color = 0xdbd6d6;
    mossy_wall_loc.max_bounds[ 0 ] = 128;
    mossy_wall_loc.max_bounds[ 1 ] = 292;
    mossy_wall_loc.max_bounds[ 2 ] = 100;
    const std::string mossy_kind = classify_voxel_loc( mossy_wall_loc );
    check( "mossy grey wall is not tree", mossy_kind == "tree" ? 1 : 0, 0 );
    check( "mossy grey wall is not plant", mossy_kind == "plant" ? 1 : 0, 0 );

    // Golden varnished-wood railing (Varrock west bank) must not read as sandstone.
    SceneLoc railing_loc;
    railing_loc.id = 23922;
    railing_loc.type_id = 23922;
    railing_loc.name = "null";
    railing_loc.shape = 0;
    railing_loc.color = 0x83772e;
    railing_loc.tex_color = 0xdfdbdb;
    railing_loc.fill = 30;
    railing_loc.max_bounds[ 0 ] = 128;
    railing_loc.max_bounds[ 1 ] = 104;
    railing_loc.max_bounds[ 2 ] = 16;
    EntryMap railing_entries;
    voxelize_loc_entries( scene, railing_loc, railing_entries );
    int railing_oak_fence = 0, railing_sand = 0;
    for ( const auto &pair : railing_entries ) {
        if ( pair.second.state.id == OAK_FENCE ) railing_oak_fence++;
        if ( pair.second.state.id == SANDSTONE || pair.second.state.id == SANDSTONE_WALL ) railing_sand++;
    }
    check( "golden railing voxelizes as oak fence", railing_oak_fence > 0 ? 1 : 0, 1 );
    check( "golden railing never sandstone", railing_sand, 0 );

    railing_loc.color = 0xc1a07a;
    EntryMap sandy_entries;
    voxelize_loc_entries( scene, railing_loc, sandy_entries );
    int sandy_wall = 0;
    for ( const auto &pair : sandy_entries ) {
        if ( pair.second.state.id == SANDSTONE || pair.second.state.id == SANDSTONE_WALL ) sandy_wall++;
    }
    check( "desert wall stays sandstone", sandy_wall > 0 ? 1 : 0, 1 );

    // Dry-stone field walls by the Mill Lane windmill (object 33916): rough
    // fieldstone texture 72 with a warm shaded mean that reads as wood by colour.
    SceneLoc field_wall_loc;
    field_wall_loc.id = 33916;
    field_wall_loc.type_id = 33916;
    field_wall_loc.name = "null";
    field_wall_loc.shape = 0;
    field_wall_loc.color = 0x504c3d;
    field_wall_loc.tex = 72;
    field_wall_loc.tex_color = 0xafa3a3;
    field_wall_loc.fill = 94;
    field_wall_loc.max_bounds[ 0 ] = 128;
    field_wall_loc.max_bounds[ 1 ] = 168;
    field_wall_loc.max_bounds[ 2 ] = 24;
    auto count_wall_blocks = [&]( const SceneLoc &loc, int &stone, int &wood, int &solid ) {
        EntryMap es;
        voxelize_loc_entries( scene, loc, es );
        stone = wood = solid = 0;
        for ( const auto &pair : es ) {
            const BlockID id = pair.second.state.id;
            if ( id == COBBLESTONE_WALL ) stone++;
            if ( id == COBBLESTONE || id == STONE_BRICKS ) solid++;
            if ( id == OAK_PLANKS || id == BIRCH_PLANKS || id == SPRUCE_PLANKS || id == DARK_OAK_PLANKS || id == OAK_FENCE || id == BIRCH_FENCE || id == SPRUCE_FENCE || id == DARK_OAK_FENCE ) wood++;
        }
    };
    int field_stone = 0, field_wood = 0, field_solid = 0;
    count_wall_blocks( field_wall_loc, field_stone, field_wood, field_solid );
    check( "fieldstone field wall voxelizes as cobblestone wall", field_stone > 0 ? 1 : 0, 1 );
    check( "fieldstone field wall has no solid masonry", field_solid, 0 );
    check( "fieldstone field wall is never wood", field_wood, 0 );
    // Building-height walls with the same texture (Lumbridge castle) stay solid.
    field_wall_loc.max_bounds[ 1 ] = 240;
    count_wall_blocks( field_wall_loc, field_stone, field_wood, field_solid );
    check( "fieldstone building wall stays solid masonry", field_solid > 0 ? 1 : 0, 1 );
    check( "fieldstone building wall has no wall blocks", field_stone, 0 );
    field_wall_loc.max_bounds[ 1 ] = 168;
    field_wall_loc.tex = 63;
    count_wall_blocks( field_wall_loc, field_stone, field_wood, field_solid );
    check( "same wall with wood-grain texture stays wood", field_wood > 0 ? 1 : 0, 1 );

    // Anonymous farm fence objects 980/981 around the Lumbridge fields use a
    // dark brown vertex tint under a pale wood-grain texture. The multiplied
    // visible colour is dark timber, so these become spruce rather than birch.
    SceneLoc farm_fence_loc;
    farm_fence_loc.id = 980;
    farm_fence_loc.type_id = 980;
    farm_fence_loc.name = "null";
    farm_fence_loc.shape = 0;
    farm_fence_loc.rotation = 1;
    farm_fence_loc.color = 0x462d06;
    farm_fence_loc.tex = 63;
    farm_fence_loc.tex_color = 0xd5d0cf;
    farm_fence_loc.fill = 43;
    farm_fence_loc.min_bounds[ 1 ] = 232;
    farm_fence_loc.max_bounds[ 0 ] = 128;
    farm_fence_loc.max_bounds[ 1 ] = 393;
    farm_fence_loc.min_bounds[ 2 ] = -1152;
    farm_fence_loc.max_bounds[ 2 ] = -1144;
    EntryMap farm_fence_entries;
    voxelize_loc_entries( scene, farm_fence_loc, farm_fence_entries );
    int farm_fence_spruce = 0, farm_fence_birch = 0;
    for ( const auto &pair : farm_fence_entries ) {
        if ( pair.second.state.id == SPRUCE_FENCE ) farm_fence_spruce++;
        if ( pair.second.state.id == BIRCH_FENCE || pair.second.state.id == BIRCH_PLANKS ) farm_fence_birch++;
    }
    check( "Lumbridge farm fence voxelizes as spruce", farm_fence_spruce > 0 ? 1 : 0, 1 );
    check( "Lumbridge farm fence is never birch", farm_fence_birch, 0 );

    // Anonymous ruined-wall object 1626 uses masonry texture 23. Its product
    // is warm and dark, but the texture identifies stone: keep it masonry and
    // use the darker deepslate-brick wall variant rather than oak.
    SceneLoc ruin_wall_loc;
    ruin_wall_loc.id = 1626;
    ruin_wall_loc.type_id = 1626;
    ruin_wall_loc.name = "null";
    ruin_wall_loc.shape = 3;
    ruin_wall_loc.rotation = 2;
    ruin_wall_loc.color = 0xb2b2b2;
    ruin_wall_loc.tex = 23;
    ruin_wall_loc.tex_color = 0x45402b;
    ruin_wall_loc.fill = 82;
    ruin_wall_loc.min_bounds[ 0 ] = 5232;
    ruin_wall_loc.min_bounds[ 1 ] = 510;
    ruin_wall_loc.min_bounds[ 2 ] = -2704;
    ruin_wall_loc.max_bounds[ 0 ] = 5248;
    ruin_wall_loc.max_bounds[ 1 ] = 604;
    ruin_wall_loc.max_bounds[ 2 ] = -2688;
    EntryMap ruin_wall_entries;
    voxelize_loc_entries( scene, ruin_wall_loc, ruin_wall_entries );
    int ruin_deepslate = 0, ruin_wood = 0;
    for ( const auto &pair : ruin_wall_entries ) {
        const BlockID id = pair.second.state.id;
        if ( id == DEEPSLATE_BRICK_WALL ) ruin_deepslate++;
        if ( id == OAK_PLANKS || id == OAK_FENCE || id == SPRUCE_PLANKS || id == SPRUCE_FENCE || id == DARK_OAK_PLANKS || id == DARK_OAK_FENCE ) ruin_wood++;
    }
    check( "Lumbridge ruined wall voxelizes as deepslate brick", ruin_deepslate > 0 ? 1 : 0, 1 );
    check( "Lumbridge ruined wall is never wood", ruin_wood, 0 );

    SceneLoc newspapers_loc;
    newspapers_loc.id = 23633;
    newspapers_loc.type_id = 23633;
    newspapers_loc.name = "Newspapers";
    newspapers_loc.shape = 10;
    newspapers_loc.color = 0x6a5a38;
    newspapers_loc.tex_color = 0xd1cbca;
    newspapers_loc.max_bounds[ 0 ] = 236;
    newspapers_loc.max_bounds[ 1 ] = 98;
    newspapers_loc.max_bounds[ 2 ] = 81;
    check( "newspapers classify as decor", classify_voxel_loc( newspapers_loc ) == "decor" ? 1 : 0, 1 );
    EntryMap newspaper_entries;
    voxelize_loc_entries( scene, newspapers_loc, newspaper_entries );
    int newspaper_carpet = 0, newspaper_magenta = 0;
    for ( const auto &pair : newspaper_entries ) {
        if ( pair.second.state.id == LIGHT_GRAY_CARPET ) newspaper_carpet++;
        if ( pair.second.state.id == MAGENTA_WOOL ) newspaper_magenta++;
    }
    check( "newspapers voxelize as light gray carpet", newspaper_carpet > 0 ? 1 : 0, 1 );
    check( "newspapers never use magenta fallback", newspaper_magenta, 0 );

    // Natural rocks pick a vanilla block by colour (Shantay khaki rocks et al.).
    SceneLoc rock_loc;
    rock_loc.id = 35402;
    rock_loc.type_id = 35402;
    rock_loc.name = "null";
    rock_loc.shape = 10;
    rock_loc.max_bounds[ 0 ] = 128;
    rock_loc.max_bounds[ 1 ] = 100;
    rock_loc.max_bounds[ 2 ] = 128;
    auto rock_has = [ & ]( int color, BlockID want ) {
        rock_loc.color = color;
        EntryMap es;
        voxelize_loc_entries( scene, rock_loc, es );
        int hit = 0;
        for ( const auto &pair : es ) if ( pair.second.state.id == want ) hit++;
        return std::make_pair( int( es.size() ), hit );
    };
    auto khaki = rock_has( 0x5f5332, DRIPSTONE_BLOCK );
    check( "khaki desert rock emits entries", khaki.first > 0 ? 1 : 0, 1 );
    check( "khaki desert rock is dripstone", khaki.second > 0 ? 1 : 0, 1 );
    rock_loc.color = 0x5f5332;
    EntryMap khaki_entries;
    voxelize_loc_entries( scene, rock_loc, khaki_entries );
    int khaki_cobble = 0;
    for ( const auto &pair : khaki_entries ) if ( pair.second.state.id == COBBLESTONE ) khaki_cobble++;
    check( "khaki desert rock never cobblestone", khaki_cobble, 0 );
    check( "grey rock stays cobblestone", rock_has( 0x6a6a6a, COBBLESTONE ).second > 0 ? 1 : 0, 1 );
    check( "reddish rock is granite", rock_has( 0x8a4a3a, GRANITE ).second > 0 ? 1 : 0, 1 );
    check( "pale desert rock is sandstone", rock_has( 0xb8a070, SANDSTONE ).second > 0 ? 1 : 0, 1 );
    check( "dark brown rock is terracotta", rock_has( 0x3a2e20, BROWN_TERRACOTTA ).second > 0 ? 1 : 0, 1 );

    SceneLoc flat_roof_loc;
    flat_roof_loc.id = 33748;
    flat_roof_loc.type_id = 33748;
    flat_roof_loc.name = "null";
    flat_roof_loc.shape = 10;
    flat_roof_loc.level = 1;
    flat_roof_loc.color = 6644572;
    flat_roof_loc.min_bounds[ 1 ] = 480;
    flat_roof_loc.max_bounds[ 0 ] = 128;
    flat_roof_loc.max_bounds[ 1 ] = 480;
    flat_roof_loc.max_bounds[ 2 ] = 128;
    EntryMap upper_flat_entries;
    voxelize_loc_entries( scene, flat_roof_loc, upper_flat_entries );
    check( "upper-level flat roof sheets voxelize", upper_flat_entries.empty() ? 0 : 1, 1 );
    flat_roof_loc.level = 0;
    EntryMap ground_flat_entries;
    voxelize_loc_entries( scene, flat_roof_loc, ground_flat_entries );
    check( "ground-level flat decals stay suppressed", ground_flat_entries.empty() ? 1 : 0, 1 );

    Scene cap_scene;
    for ( int32_t &height : cap_scene.planes[ 1 ].heights ) height = -1416;
    GeometryModel cap_model;
    cap_model.vertices = { -64, -120, 64, 64, -120, 64, 64, -120, -64, -64, -120, -64 };
    cap_model.triangles = { 0, 1, 2, 0, 2, 3 };
    cap_model.colors = { 0, 0 };
    cap_model.textures = { -1, -1 };
    cap_model.alpha = { 0, 0 };
    cap_scene.geometry_models.push_back( cap_model );
    SceneLoc cap_loc = flat_roof_loc;
    cap_loc.level = 1;
    cap_loc.min_bounds[ 1 ] = 1296;
    cap_loc.max_bounds[ 1 ] = 1296;
    cap_loc.geometry = 0;
    cap_loc.geometry_pos[ 0 ] = 640;
    cap_loc.geometry_pos[ 1 ] = 1416;
    cap_loc.geometry_pos[ 2 ] = -640;
    EntryMap cap_entries;
    voxelize_loc_entries( cap_scene, cap_loc, cap_entries );
    check( "upper flat roof mesh survives contact culling", cap_entries.size() >= 4 ? 1 : 0, 1 );

    // Four single-tile roof locs forming one flat 4x4-cell roof. Only the
    // zone-merged union pass sees the real eaves — run per loc, every side
    // where a neighbouring loc continues the roof reads as open air and the
    // cell would freeze into a stair facing an arbitrary seam direction.
    {
        Scene roof_scene;
        for ( int j = 0; j < 2; j++ ) {
            for ( int i = 0; i < 2; i++ ) {
                SceneLoc roof_loc;
                roof_loc.id = 33748;
                roof_loc.type_id = 33748;
                roof_loc.name = "null";
                roof_loc.shape = 12;
                roof_loc.level = 1;
                roof_loc.tile_x = i;
                roof_loc.tile_y = j;
                roof_loc.color = 6644572;
                roof_loc.min_bounds[ 0 ] = 128 * i;
                roof_loc.max_bounds[ 0 ] = 128 * i + 127;
                roof_loc.min_bounds[ 1 ] = 480;
                roof_loc.max_bounds[ 1 ] = 480;
                roof_loc.min_bounds[ 2 ] = -128 * j - 127;
                roof_loc.max_bounds[ 2 ] = -128 * j;
                roof_scene.locs.push_back( roof_loc );
            }
        }
        EntryMap roof_static, roof_dyn;
        voxelize_scene_entries( roof_scene, roof_static, roof_dyn );
        // A flat single-height roof has no uphill neighbour anywhere — every
        // cell stays a plain bottom slab (no stairs, no TOP bits).
        int roof_cells = 0, non_slabs = 0, top_bits = 0;
        for ( const auto &pair : roof_static ) {
            const Block *def = block_definition_get_definition( pair.second.state.id );
            if ( def == nullptr || ( !def->is_slab && !def->is_stairs ) ) continue;
            roof_cells++;
            if ( !def->is_slab ) non_slabs++;
            if ( pair.second.state.rotation & BLOCK_ROTATE_STAIRS_TOP ) top_bits++;
        }
        check( "zone roof union emits the full sheet", roof_cells, 16 );
        check( "flat zone roof stays all slabs", non_slabs, 0 );
        check( "flat zone roof has no top-half cells", top_bits, 0 );
        check( "static roof locs produce no dynamic entries", roof_dyn.empty() ? 1 : 0, 1 );
    }

    // roof_stair_edges on a hand-built gable cross-section: columns of
    // OAK_SLAB at heights 10,11,12,11,10 over x=0..4 for three z rows, plus
    // one slab buried under the x=0 eave cell. Slope cells become
    // bottom-half stairs facing uphill; the ridge stays a bottom slab; the
    // buried cell fills solid.
    {
        EntryMap gable;
        const int heights[] = { 10, 11, 12, 11, 10 };
        for ( int x = 0; x <= 4; x++ ) {
            for ( int z = 0; z <= 2; z++ ) {
                Entry e{ x, heights[ x ], z, BLOCK_STATE_AIR, 1 };
                e.state.id = OAK_SLAB;
                gable[ PosKey{ x, heights[ x ], z } ] = e;
            }
        }
        Entry buried{ 0, 9, 0, BLOCK_STATE_AIR, 1 };
        buried.state.id = OAK_SLAB;
        gable[ PosKey{ 0, 9, 0 } ] = buried;
        roof_stair_edges( gable );
        const auto at = [ & ]( int x, int y, int z ) {
            return gable.find( PosKey{ x, y, z } )->second.state;
        };
        int top_bits = 0;
        for ( const auto &pair : gable )
            if ( pair.second.state.rotation & BLOCK_ROTATE_STAIRS_TOP ) top_bits++;
        check( "gable roof has no top-half cells", top_bits, 0 );
        for ( int z = 0; z <= 2; z++ ) {
            char name[ 64 ];
            snprintf( name, sizeof( name ), "gable west slope z%d is +x stair", z );
            check( name, at( 0, 10, z ).id == OAK_STAIRS && at( 0, 10, z ).rotation == 1 &&
                           at( 1, 11, z ).id == OAK_STAIRS && at( 1, 11, z ).rotation == 1 ? 1 : 0, 1 );
            snprintf( name, sizeof( name ), "gable east slope z%d is -x stair", z );
            check( name, at( 3, 11, z ).id == OAK_STAIRS && at( 3, 11, z ).rotation == 3 &&
                           at( 4, 10, z ).id == OAK_STAIRS && at( 4, 10, z ).rotation == 3 ? 1 : 0, 1 );
            snprintf( name, sizeof( name ), "gable ridge z%d stays bottom slab", z );
            check( name, at( 2, 12, z ).id == OAK_SLAB && at( 2, 12, z ).rotation == 0 ? 1 : 0, 1 );
        }
        check( "buried eave cell fills solid", at( 0, 9, 0 ).id, OAK_PLANKS );
    }

    const auto entry = []( BlockID id, int priority ) {
        Entry out{ 4, 5, 6, BLOCK_STATE_AIR, priority };
        out.state.id = id;
        return out;
    };
    const auto merged_id = [&]( BlockID first, int first_priority, BlockID second, int second_priority ) {
        EntryMap entries;
        merge_entry( entries, entry( first, first_priority ) );
        merge_entry( entries, entry( second, second_priority ) );
        return entries.begin()->second.state.id;
    };
    const int grass_priority = entry_priority( SHORT_GRASS );
    const int wall_priority = entry_priority( COBBLESTONE_WALL );
    check( "short grass is non-colliding merge priority", grass_priority, 1 );
    check( "cobblestone wall is collision merge priority", wall_priority, 2 );
    check( "wall replaces earlier short grass", merged_id( SHORT_GRASS, grass_priority, COBBLESTONE_WALL, wall_priority ), COBBLESTONE_WALL );
    check( "later short grass does not replace wall", merged_id( COBBLESTONE_WALL, wall_priority, SHORT_GRASS, grass_priority ), COBBLESTONE_WALL );
    check( "non-colliding scenery still covers terrain", merged_id( GRASS, 0, SHORT_GRASS, grass_priority ), SHORT_GRASS );
    check( "equal collision priority keeps merge order", merged_id( STONE_BRICKS, wall_priority, COBBLESTONE_WALL, wall_priority ), COBBLESTONE_WALL );

    // thin_short_grass: stacked shorts pair into TALL_GRASS/TALL_GRASS_UPPER
    // bottom-up (run of 3 leaves a short on top) before the 1/4 thinning, and
    // a tall pair is kept or dropped as a unit keyed on its lower cell.
    const auto grass_at = []( int x, int y, int z ) {
        EntryMap entries;
        for ( int i = 0; i <= y; i++ ) {
            Entry e{ x, i, z, BLOCK_STATE_AIR, 1 };
            e.state.id = SHORT_GRASS;
            entries[ PosKey{ x, i, z } ] = e;
        }
        return entries;
    };
    const auto id_at = []( const EntryMap &entries, int x, int y, int z ) {
        const auto it = entries.find( PosKey{ x, y, z } );
        return it == entries.end() ? AIR : it->second.state.id;
    };
    {
        EntryMap e = grass_at( 5000, 1, 5000 );
        thin_short_grass( e );
        const BlockID lo = id_at( e, 5000, 0, 5000 ), hi = id_at( e, 5000, 1, 5000 );
        // One pair: both present as tall grass, or both thinned away.
        check( "stacked shorts become tall grass pair",
               ( lo == TALL_GRASS && hi == TALL_GRASS_UPPER ) || ( lo == AIR && hi == AIR ) ? 1 : 0, 1 );
    }
    {
        EntryMap e = grass_at( 5001, 2, 5000 );
        thin_short_grass( e );
        const BlockID lo = id_at( e, 5001, 0, 5000 ), hi = id_at( e, 5001, 1, 5000 );
        check( "run of 3 pairs bottom-up",
               ( lo == TALL_GRASS && hi == TALL_GRASS_UPPER ) || ( lo == AIR && hi == AIR ) ? 1 : 0, 1 );
        const BlockID top = id_at( e, 5001, 2, 5000 );
        check( "run of 3 leaves short grass on top", top == SHORT_GRASS || top == AIR ? 1 : 0, 1 );
        check( "run of 3 top never becomes an unpaired tall half", ( top == TALL_GRASS || top == TALL_GRASS_UPPER ) ? 0 : 1, 1 );
    }
    {
        // Survey a grid of stacked pairs: every survivor column is a complete
        // pair — thinning never splits lower from upper.
        EntryMap e;
        for ( int x = 5000; x < 5100; x++ ) {
            for ( int y = 0; y < 2; y++ ) {
                Entry g{ x, y, 5000, BLOCK_STATE_AIR, 1 };
                g.state.id = SHORT_GRASS;
                e[ PosKey{ x, y, 5000 } ] = g;
            }
        }
        thin_short_grass( e );
        int whole_pairs = 0, split = 0;
        for ( int x = 5000; x < 5100; x++ ) {
            const BlockID lo = id_at( e, x, 0, 5000 ), hi = id_at( e, x, 1, 5000 );
            if ( lo == TALL_GRASS && hi == TALL_GRASS_UPPER ) whole_pairs++;
            else if ( lo != AIR || hi != AIR ) split++;
        }
        check( "tall pairs never split by thinning", split, 0 );
        check( "some tall pairs kept", whole_pairs > 0 ? 1 : 0, 1 );
    }

    check( "terrain_row rounds 2.5 up", terrain_row( 2.5 ), 3 );
    check( "terrain_row rounds 3.5 up", terrain_row( 3.5 ), 4 );
    check( "terrain_row rounds -0.5 up", terrain_row( -0.5 ), 0 );
    check( "terrain_row keeps 4.49 down", terrain_row( 4.49 ), 4 );

    // RS ramps climb one block per voxel column, so at the default scale
    // every subtile sample lands on an exact .5 boundary. Half-even rounding
    // turned that into 2-high steps on smooth RS slopes;
    // monotone rows must keep adjacent columns within one block.
    {
        Scene ramp;
        ramp.underlay_types = { FloorType{ 0x008000 } };
        ScenePlane &ramp_ground = ramp.planes[ 0 ];
        ramp_ground.underlays.fill( 1 );
        const int scale = voxel_scale();
        const int corner_step = int( 128.0 * scale / vertical_scale() );
        for ( int x = 0; x < SCENE_SIZE; x++ )
            for ( int y = 0; y < SCENE_SIZE; y++ )
                ramp_ground.heights[ x * SCENE_SIZE + y ] = -corner_step * x;
        EntryMap ramp_entries;
        voxelize_terrain_entries( ramp, ramp_entries, scale );
        const int x0 = int( world_x_from_rs_subtile( ramp.origin_x, 0 ) );
        const int z0 = int( world_z_from_rs_subtile( ramp.origin_y, 0 ) );
        std::map<std::pair<int, int>, int> tops;
        for ( const auto &pair : ramp_entries ) {
            const auto key = std::make_pair( pair.first.x - x0, z0 - pair.first.z );
            auto it = tops.find( key );
            if ( it == tops.end() || pair.first.y > it->second ) tops[ key ] = pair.first.y;
        }
        auto top_at = [&]( int u, int v ) {
            const auto it = tops.find( { u, v } );
            return it == tops.end() ? INT32_MIN : it->second;
        };
        int missing = 0, two_step = 0;
        for ( int u = 0; u + 1 < 64; u++ ) {
            const int a = top_at( u, 16 ), b = top_at( u + 1, 16 );
            if ( a == INT32_MIN || b == INT32_MIN ) missing++;
            else if ( std::abs( b - a ) > 1 ) two_step++;
        }
        check( "ramp emits a surface for every probed column", missing, 0 );
        check( "one-block-per-column ramp never steps two high", two_step, 0 );
    }

    // Varrock paved-ramp decor (object 23885 at RS tile 3213,3441): a thin
    // ground-decor sheet resting just above the terrain. Its donor block is
    // a full colliding cube, so it must replace the terrain's own top cell —
    // stacked one row up it forms a lip and 2-high steps beside the slope.
    {
        Scene paved;
        paved.planes[ 0 ].heights.fill( -256 );
        GeometryModel skin;
        skin.vertices = { -64, 0, 64, 64, 0, 64, 64, 0, -64, -64, 0, -64 };
        skin.triangles = { 0, 1, 2, 0, 2, 3 };
        skin.colors = { 0, 0 };
        skin.textures = { 98, 98 };
        skin.alpha = { 0, 0 };
        paved.geometry_models.push_back( skin );
        SceneLoc skin_loc;
        skin_loc.id = 23885;
        skin_loc.type_id = 23885;
        skin_loc.name = "null";
        skin_loc.shape = 22;
        skin_loc.rotation = 2;
        skin_loc.tile_x = skin_loc.tile_y = 8;
        skin_loc.color = 6250327;
        skin_loc.tex = 98;
        skin_loc.fill = 80;
        skin_loc.min_bounds[ 0 ] = 8 * 128;
        skin_loc.max_bounds[ 0 ] = 9 * 128;
        skin_loc.min_bounds[ 1 ] = 200;
        skin_loc.max_bounds[ 1 ] = 290;
        skin_loc.min_bounds[ 2 ] = -9 * 128;
        skin_loc.max_bounds[ 2 ] = -8 * 128;
        skin_loc.geometry = 0;
        skin_loc.geometry_pos[ 0 ] = 8 * 128 + 64;
        skin_loc.geometry_pos[ 2 ] = -( 8 * 128 + 64 );
        const int terrain_y = base_y() + terrain_row( ( 256 / 128.0 ) * vertical_scale() );
        // Sheet ~0.4 block above the flat terrain surface.
        skin_loc.geometry_pos[ 1 ] = int( std::lround( 256 + 0.4 * 128 / vertical_scale() ) );
        EntryMap skin_entries;
        voxelize_loc_entries( paved, skin_loc, skin_entries );
        int skin_cells = 0, skin_above = 0;
        for ( const auto &pair : skin_entries ) {
            skin_cells++;
            if ( pair.first.y > terrain_y ) skin_above++;
        }
        check( "paved ramp decor emits cells", skin_cells > 0 ? 1 : 0, 1 );
        check( "paved ramp decor sits on the terrain row", skin_above, 0 );
        // The same sheet raised ~3 blocks stays a shelf above the terrain.
        skin_loc.geometry_pos[ 1 ] += int( std::lround( 3.0 * 128 / vertical_scale() ) );
        EntryMap raised_entries;
        voxelize_loc_entries( paved, skin_loc, raised_entries );
        int raised_above = 0;
        for ( const auto &pair : raised_entries )
            if ( pair.first.y > terrain_y ) raised_above++;
        check( "raised ground decor stays above the terrain row", raised_above > 0 ? 1 : 0, 1 );
    }
    return failures;
}
