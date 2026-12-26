#include "common/bridge/scene_format.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace bridge2009 {

namespace {

struct Reader {
    const uint8_t *data;
    size_t size;
    size_t pos = 0;

    bool take( void *out, size_t n ) {
        if ( n > size - pos ) {
            return false;
        }
        memcpy( out, data + pos, n );
        pos += n;
        return true;
    }
    bool u8( uint8_t &v ) { return take( &v, 1 ); }
    bool u32( uint32_t &v ) {
        uint8_t b[ 4 ];
        if ( !take( b, 4 ) ) return false;
        v = uint32_t( b[ 0 ] ) | uint32_t( b[ 1 ] ) << 8 | uint32_t( b[ 2 ] ) << 16 | uint32_t( b[ 3 ] ) << 24;
        return true;
    }
    bool f32( float &v ) {
        uint32_t bits;
        if ( !u32( bits ) ) return false;
        static_assert( sizeof( v ) == sizeof( bits ) );
        memcpy( &v, &bits, sizeof( bits ) );
        return true;
    }
    bool u64( uint64_t &v ) {
        uint8_t b[ 8 ];
        if ( !take( b, 8 ) ) return false;
        v = 0;
        for ( int i = 7; i >= 0; i-- ) v = ( v << 8 ) | b[ i ];
        return true;
    }
    bool i32( int32_t &v ) {
        uint32_t u;
        if ( !u32( u ) ) return false;
        v = static_cast<int32_t>( u );
        return true;
    }
    bool i16( int16_t &v ) {
        uint8_t b[ 2 ];
        if ( !take( b, 2 ) ) return false;
        v = static_cast<int16_t>( uint16_t( b[ 0 ] ) | uint16_t( b[ 1 ] ) << 8 );
        return true;
    }
    bool i8( int8_t &v ) {
        uint8_t u;
        if ( !u8( u ) ) return false;
        v = static_cast<int8_t>( u );
        return true;
    }
    bool bytes( std::vector<uint8_t> &out, size_t n ) {
        if ( n > size - pos ) return false;
        out.assign( data + pos, data + pos + n );
        pos += n;
        return true;
    }
};

uint32_t tag( const char s[ 5 ] ) {
    return uint32_t( uint8_t( s[ 0 ] ) ) | uint32_t( uint8_t( s[ 1 ] ) ) << 8 | uint32_t( uint8_t( s[ 2 ] ) ) << 16 | uint32_t( uint8_t( s[ 3 ] ) ) << 24;
}

bool fail( std::string *error, const char *message ) {
    if ( error != nullptr ) *error = message;
    return false;
}

std::string pool_string( const std::vector<uint8_t> &pool, uint32_t offset, uint32_t length ) {
    if ( offset > pool.size() || length > pool.size() - offset ) return {};
    return std::string( reinterpret_cast<const char *>( pool.data() + offset ), length );
}

} // namespace

int ScenePlane::height_at( int x, int y ) const {
    // The binary tile grid omits the cache's 105th corner. Use the optional
    // EDGE lattice when present; older records repeat the edge gradient so
    // interpolation at the outer tile remains continuous.
    auto raw = [this]( int xx, int yy ) -> int32_t {
        xx = xx < 0 ? 0 : xx >= SCENE_SIZE ? SCENE_SIZE - 1 : xx;
        yy = yy < 0 ? 0 : yy >= SCENE_SIZE ? SCENE_SIZE - 1 : yy;
        return heights[ xx * SCENE_SIZE + yy ];
    };
    if ( x < SCENE_SIZE && y < SCENE_SIZE ) return raw( x, y );
    if ( edge_valid ) {
        if ( x == SCENE_SIZE && y <= SCENE_SIZE ) return edge_east[ y ];
        if ( y == SCENE_SIZE && x <= SCENE_SIZE ) return edge_north[ x ];
    }
    if ( x >= SCENE_SIZE && y >= SCENE_SIZE ) {
        return raw( SCENE_SIZE - 1, SCENE_SIZE - 2 ) + raw( SCENE_SIZE - 2, SCENE_SIZE - 1 ) - raw( SCENE_SIZE - 2, SCENE_SIZE - 2 );
    }
    if ( x >= SCENE_SIZE ) return 2 * raw( SCENE_SIZE - 1, y ) - raw( SCENE_SIZE - 2, y );
    return 2 * raw( x, SCENE_SIZE - 1 ) - raw( x, SCENE_SIZE - 2 );
}

std::vector<std::string> SceneLoc::options() const {
    std::vector<std::string> out;
    size_t start = 0;
    while ( start <= options_joined.size() ) {
        const size_t end = options_joined.find( '\0', start );
        if ( end == std::string::npos ) {
            if ( start < options_joined.size() ) out.push_back( options_joined.substr( start ) );
            break;
        }
        out.push_back( options_joined.substr( start, end - start ) );
        start = end + 1;
    }
    return out;
}

float Scene::atmosphere_ambient_at( int x, int y ) const {
    const int sx = std::clamp( x / 8, 0, ATMOSPHERE_SIZE - 1 );
    const int sy = std::clamp( y / 8, 0, ATMOSPHERE_SIZE - 1 );
    return atmosphere[ sx * ATMOSPHERE_SIZE + sy ].ambient;
}

bool parse_scene_record( const uint8_t *data, size_t size, Scene &out, std::string *error ) {
    Reader r{ data, size, 0 };
    char magic[ 4 ];
    uint32_t version, section_count;
    if ( !r.take( magic, 4 ) || memcmp( magic, "R4SC", 4 ) != 0 ) return fail( error, "bad magic" );
    if ( !r.u32( version ) || version != SCENE_FORMAT_VERSION ) return fail( error, "unsupported format version" );
    if ( !r.i32( out.zone_x ) || !r.i32( out.zone_y ) || !r.i32( out.origin_x ) || !r.i32( out.origin_y ) || !r.u32( section_count ) ) {
        return fail( error, "truncated header" );
    }

    std::unordered_map<uint32_t, std::vector<uint8_t>> sections;
    for ( uint32_t i = 0; i < section_count; i++ ) {
        uint32_t section_tag;
        uint64_t length;
        if ( !r.u32( section_tag ) || !r.u64( length ) || length > r.size - r.pos ) return fail( error, "truncated section header" );
        std::vector<uint8_t> payload;
        if ( !r.bytes( payload, static_cast<size_t>( length ) ) ) return fail( error, "truncated section payload" );
        sections.emplace( section_tag, std::move( payload ) );
    }

    auto terr_it = sections.find( tag( "TERR" ) );
    auto edge_it = sections.find( tag( "EDGE" ) );
    auto angl_it = sections.find( tag( "ANGL" ) );
    auto flor_it = sections.find( tag( "FLOR" ) );
    auto locs_it = sections.find( tag( "LOCS" ) );
    auto walk_it = sections.find( tag( "WALK" ) );
    auto geom_it = sections.find( tag( "GEOM" ) );
    auto strs_it = sections.find( tag( "STRS" ) );
    auto atmo_it = sections.find( tag( "ATMO" ) );
    if ( terr_it == sections.end() || flor_it == sections.end() || locs_it == sections.end() || geom_it == sections.end() || strs_it == sections.end() ) {
        return fail( error, "missing required section" );
    }

    Reader terr{ terr_it->second.data(), terr_it->second.size(), 0 };
    constexpr size_t plane_bytes = SCENE_SIZE * SCENE_SIZE * 4 + SCENE_SIZE * SCENE_SIZE * 4;
    if ( terr.size != plane_bytes * SCENE_PLANES ) return fail( error, "bad TERR length" );
    for ( ScenePlane &plane : out.planes ) {
        for ( int32_t &v : plane.heights ) {
            if ( !terr.i32( v ) ) return fail( error, "truncated heights" );
        }
        for ( auto *grid : { &plane.underlays, &plane.overlays, &plane.shapes, &plane.flags } ) {
            for ( uint8_t &v : *grid ) {
                if ( !terr.u8( v ) ) return fail( error, "truncated terrain grid" );
            }
        }
    }

    if ( edge_it != sections.end() ) {
        Reader edge{ edge_it->second.data(), edge_it->second.size(), 0 };
        constexpr size_t edge_bytes = SCENE_PLANES * 2 * ( SCENE_SIZE + 1 ) * 4;
        if ( edge.size != edge_bytes ) return fail( error, "bad EDGE length" );
        for ( ScenePlane &plane : out.planes ) {
            for ( int32_t &v : plane.edge_east ) {
                if ( !edge.i32( v ) ) return fail( error, "truncated EDGE" );
            }
            for ( int32_t &v : plane.edge_north ) {
                if ( !edge.i32( v ) ) return fail( error, "truncated EDGE" );
            }
            plane.edge_valid = true;
        }
    }

    if ( angl_it != sections.end() ) {
        Reader angl{ angl_it->second.data(), angl_it->second.size(), 0 };
        if ( angl.size != SCENE_PLANES * SCENE_SIZE * SCENE_SIZE ) return fail( error, "bad ANGL length" );
        for ( ScenePlane &plane : out.planes ) {
            if ( !angl.take( plane.angles.data(), plane.angles.size() ) ) return fail( error, "truncated ANGL" );
        }
    } else {
        for ( ScenePlane &plane : out.planes ) plane.angles.fill( 0 );
    }

    if ( atmo_it != sections.end() ) {
        Reader atmo{ atmo_it->second.data(), atmo_it->second.size(), 0 };
        if ( atmo.size != out.atmosphere.size() * 12 ) return fail( error, "bad ATMO length" );
        for ( AtmosphereSlot &slot : out.atmosphere ) {
            if ( !atmo.f32( slot.ambient ) || !atmo.u32( slot.light_rgb ) || !atmo.u32( slot.fog_rgb ) ) return fail( error, "truncated ATMO" );
        }
    } else {
        out.atmosphere.fill( AtmosphereSlot{} );
    }

    Reader flor{ flor_it->second.data(), flor_it->second.size(), 0 };
    uint32_t count;
    if ( !flor.u32( count ) ) return fail( error, "truncated underlay table" );
    out.underlay_types.resize( count );
    for ( FloorType &t : out.underlay_types ) {
        if ( !flor.i32( t.color ) || !flor.i32( t.texture ) || !flor.u8( t.water ) || !flor.i32( t.water_color ) ) return fail( error, "truncated underlay" );
    }
    if ( !flor.u32( count ) ) return fail( error, "truncated overlay table" );
    out.overlay_types.resize( count );
    for ( FloorType &t : out.overlay_types ) {
        if ( !flor.i32( t.color ) || !flor.i32( t.texture ) || !flor.u8( t.water ) || !flor.i32( t.water_color ) ) return fail( error, "truncated overlay" );
    }

    Reader geom{ geom_it->second.data(), geom_it->second.size(), 0 };
    if ( !geom.u32( count ) ) return fail( error, "truncated geometry count" );
    out.geometry_models.resize( count );
    for ( GeometryModel &model : out.geometry_models ) {
        uint32_t vertex_count, triangle_count;
        if ( !geom.u32( vertex_count ) || !geom.u32( triangle_count ) ) return fail( error, "truncated geometry header" );
        if ( vertex_count > 1u << 22 || triangle_count > 1u << 22 ) return fail( error, "implausible geometry count" );
        model.vertices.resize( vertex_count * 3 );
        model.triangles.resize( triangle_count * 3 );
        model.colors.resize( triangle_count );
        model.textures.resize( triangle_count );
        model.alpha.resize( triangle_count );
        for ( int16_t &v : model.vertices ) if ( !geom.i16( v ) ) return fail( error, "truncated vertices" );
        for ( int16_t &v : model.triangles ) if ( !geom.i16( v ) ) return fail( error, "truncated triangles" );
        for ( int16_t &v : model.colors ) if ( !geom.i16( v ) ) return fail( error, "truncated colors" );
        for ( int16_t &v : model.textures ) if ( !geom.i16( v ) ) return fail( error, "truncated textures" );
        for ( int8_t &v : model.alpha ) if ( !geom.i8( v ) ) return fail( error, "truncated alpha" );
    }

    Reader locs{ locs_it->second.data(), locs_it->second.size(), 0 };
    if ( !locs.u32( count ) ) return fail( error, "truncated loc count" );
    out.locs.resize( count );
    struct LocStrings {
        uint32_t name_off, name_len, options_off, options_len, params_off, params_len;
    };
    std::vector<LocStrings> loc_strings( count );
    for ( uint32_t i = 0; i < count; i++ ) {
        SceneLoc &loc = out.locs[ i ];
        int32_t interactive = 0, animated = 0;
        bool ok = locs.i32( loc.id ) && locs.i32( loc.type_id ) && locs.i32( loc.level ) && locs.i32( loc.tile_x ) && locs.i32( loc.tile_y ) &&
                  locs.i32( loc.pos_x ) && locs.i32( loc.pos_y ) && locs.i32( loc.shape ) && locs.i32( loc.rotation ) && locs.i32( interactive ) &&
                  locs.i32( animated );
        for ( int32_t &v : loc.min_bounds ) ok = ok && locs.i32( v );
        for ( int32_t &v : loc.max_bounds ) ok = ok && locs.i32( v );
        ok = ok && locs.i32( loc.color ) && locs.i32( loc.tex ) && locs.i32( loc.tex_color ) && locs.i32( loc.fill ) && locs.i32( loc.geometry );
        for ( int32_t &v : loc.geometry_pos ) ok = ok && locs.i32( v );
        LocStrings &strings = loc_strings[ i ];
        ok = ok && locs.u32( strings.name_off ) && locs.u32( strings.name_len ) && locs.u32( strings.options_off ) && locs.u32( strings.options_len ) &&
             locs.u32( strings.params_off ) && locs.u32( strings.params_len );
        if ( !ok ) return fail( error, "truncated loc record" );
        loc.interactive = interactive != 0;
        loc.animated = animated != 0;
    }
    if ( walk_it != sections.end() ) {
        Reader walk{ walk_it->second.data(), walk_it->second.size(), 0 };
        uint32_t walk_count;
        if ( !walk.u32( walk_count ) || walk_count != count || walk.size != 4 + 4 * count ) return fail( error, "bad WALK length" );
        for ( uint32_t i = 0; i < count; i++ ) {
            if ( !walk.i32( out.locs[ i ].blockwalk ) ) return fail( error, "truncated WALK" );
        }
    }
    for ( uint32_t i = 0; i < count; i++ ) {
        const LocStrings &s = loc_strings[ i ];
        out.locs[ i ].name = pool_string( strs_it->second, s.name_off, s.name_len );
        out.locs[ i ].options_joined = pool_string( strs_it->second, s.options_off, s.options_len );
        out.locs[ i ].params_json = pool_string( strs_it->second, s.params_off, s.params_len );
    }
    return true;
}

} // namespace bridge2009
