#include "common/precipitation.hpp"

#include <math.h>
#include <string.h>

#include "common/RepGame.hpp"
#include "common/world.hpp"
#include "common/block_definitions.hpp"
#include "common/fluid.hpp"
#include "common/map_gen.hpp"
#include "common/map_gen_consts.hpp"
#include "common/weather.hpp"
#include "common/renderer/vertex_buffer.hpp"
#include "common/renderer/vertex_array.hpp"
#include "common/renderer/index_buffer.hpp"
#include "common/renderer/vertex_buffer_layout.hpp"
#include "common/renderer/texture.hpp"
#include "common/renderer/shader.hpp"
#include "common/renderer/renderer.hpp"

bool precip_is_blocker( const BlockState &bs ) {
    if ( bs.id == AIR || bs.id >= LAST_BLOCK_ID ) {
        return false;
    }
    const Block *def = block_definition_get_definition( bs.id );
    // Fluids stop precipitation at their surface too (no streaks under
    // the sea); plants/torches pass through via !collides_with_player.
    return def->collides_with_player || block_is_fluid( def );
}

int precip_column_top( World &world, const int x, const int z, const int y_bottom, const int y_top ) {
    for ( int y = y_top - 1; y >= y_bottom; y-- ) {
        const BlockState bs = world.get_loaded_block( glm::ivec3( x, y, z ) );
        if ( bs.id == LAST_BLOCK_ID ) {
            return PRECIP_COLUMN_OPEN; // unloaded cell: treat the column as not-built
        }
        if ( precip_is_blocker( bs ) ) {
            return y;
        }
    }
    return PRECIP_COLUMN_OPEN;
}

static float precip_smoothstep( const float lo, const float hi, const float v ) {
    const float t = fminf( fmaxf( ( v - lo ) / ( hi - lo ), 0.0f ), 1.0f );
    return t * t * ( 3.0f - 2.0f * t );
}

// Desert-edge thresholds shared with mg_desert (map_gen_fields.hpp):
// desert > 0 <=> biome > DESERT_BIOME_EDGE && weird < DESERT_WEIRD_EDGE.
// If mg_desert's inverse_lerp bounds change these must move too.
#define PRECIP_DESERT_BIOME_EDGE 0.68f
#define PRECIP_DESERT_WEIRD_EDGE 0.64f
// Rain fade extents in field units: mostly outside each edge, a sliver
// inside (dry is ~0.84 per field right at the edge).
#define PRECIP_DESERT_FADE_OUT 0.045f
#define PRECIP_DESERT_FADE_IN 0.015f

float precip_dry_factor( const DimensionId dim, const int x, const int z ) {
    if ( dim == DIM_REPHEIM ) {
        // Desert columns get no rain. The dry factor ramps across the
        // desert edge — mostly outside it, finishing just inside — built
        // from the same two fields mg_desert multiplies (mg_biome heat,
        // mg_weird dryness), so rain thins over the border band, is light
        // at the edge, and the desert interior is fully dry.
        return precip_smoothstep( PRECIP_DESERT_BIOME_EDGE - PRECIP_DESERT_FADE_OUT,
                                  PRECIP_DESERT_BIOME_EDGE + PRECIP_DESERT_FADE_IN, map_gen_biome( x, z ) ) *
               precip_smoothstep( PRECIP_DESERT_WEIRD_EDGE + PRECIP_DESERT_FADE_OUT,
                                  PRECIP_DESERT_WEIRD_EDGE - PRECIP_DESERT_FADE_IN, map_gen_weird( x, z ) );
    }
    return 0.0f;
}

bool precip_open_to_sky( World &world, const glm::ivec3 &pos ) {
    for ( int y = pos.y + 1; y <= pos.y + PRECIP_SKY_SCAN; y++ ) {
        const BlockState bs = world.get_loaded_block( glm::ivec3( pos.x, y, pos.z ) );
        if ( bs.id == LAST_BLOCK_ID ) {
            return true; // unloaded cell: treat the column as open
        }
        if ( precip_is_blocker( bs ) ) {
            return false;
        }
    }
    return true;
}

bool precip_rain_falls_at( RepGameState &state, const glm::ivec3 &pos ) {
    const DimensionId dim = dimension_of_block_y( pos.y );
    if ( weather_effects( state.weather, dim ).precipitation < 0.3f ) {
        return false;
    }
    if ( precip_snow_factor( dim, pos.x, pos.z, pos.y ) >= 0.5f ||
         precip_dry_factor( dim, pos.x, pos.z ) >= 0.5f ) {
        return false;
    }
    return precip_open_to_sky( state.world, pos );
}

float precip_snow_factor( const DimensionId dim, const int x, const int z, const int display_y ) {
    if ( dim == DIM_OVERWORLD ) {
        // Legacy terrain puts snow caps on the mountain band; the band here
        // is tuned so snowfall starts where peaks read white.
        return precip_smoothstep( PRECIP_SNOW_O_LO, PRECIP_SNOW_O_HI, static_cast<float>( display_y ) );
    }
    if ( dim == DIM_REPHEIM ) {
        const int rep_y = repheim_gen_block_y( display_y );
        const float alt = precip_smoothstep( SNOW_LINE - PRECIP_SNOW_BAND, SNOW_LINE + PRECIP_SNOW_BAND,
                                             static_cast<float>( rep_y ) );
        // Cold biome (mg_biome < 0.22 gives SNOWY_GRASS ground cover) with a
        // soft blend across the biome edge.
        const float biome = map_gen_biome( x, z );
        const float cold = precip_smoothstep( 0.26f, 0.20f, biome );
        return fmaxf( alt, cold );
    }
    return 0.0f;
}

void precip_remap_map( const unsigned char *old_map, unsigned char *out_map, const int dx, const int dz,
                       const int old_base_y, const int new_base_y ) {
    for ( int z = 0; z < PRECIP_MAP_SIZE; z++ ) {
        for ( int x = 0; x < PRECIP_MAP_SIZE; x++ ) {
            const int sx = x + dx;
            const int sz = z + dz;
            unsigned char r = 0;
            unsigned char g = 0;
            unsigned char b = 0;
            if ( sx >= 0 && sx < PRECIP_MAP_SIZE && sz >= 0 && sz < PRECIP_MAP_SIZE ) {
                const unsigned char *src = old_map + ( sz * PRECIP_MAP_SIZE + sx ) * 4;
                g = src[ 1 ];
                b = src[ 2 ];
                if ( src[ 0 ] != 0 ) {
                    // r encodes blocker_y - base_y + 128; decode with the old
                    // base then re-encode against the new one.
                    const int blocker_y = static_cast<int>( src[ 0 ] ) - 128 + old_base_y;
                    const int o = 128 + ( blocker_y - new_base_y );
                    r = static_cast<unsigned char>( o < 1 ? 1 : o > 255 ? 255 : o );
                }
            }
            unsigned char *dst = out_map + ( z * PRECIP_MAP_SIZE + x ) * 4;
            dst[ 0 ] = r;
            dst[ 1 ] = g;
            dst[ 2 ] = b;
            dst[ 3 ] = 0;
        }
    }
}

// --- Precipitation -----------------------------------------------------------

void Precipitation::init( ) {
    memset( map, 0, sizeof( map ) );
    // Unit quad: x in [-1, 1], y in [0, 1] — scaled per drop in the shader.
    static const float quad[ 8 ] = { -1, 0, 1, 0, 1, 1, -1, 1 };
    static const unsigned int idx[ 6 ] = { 0, 1, 2, 2, 3, 0 };
    vbl = new VertexBufferLayout( );
    vbl->push_float( 2 );
    vb = new VertexBuffer( );
    vb->init( );
    vb->set_data( quad, sizeof( quad ) );
    va = new VertexArray( );
    va->init( );
    va->add_buffer( *vb, *vbl );
    ib = new IndexBuffer( );
    ib->init( );
    ib->set_data( idx, 6 );
    occ_unit = texture_reserve_unit( );
    glGenTextures( 1, &occ_tex );
    glActiveTexture( GL_TEXTURE0 + occ_unit );
    glBindTexture( GL_TEXTURE_2D, occ_tex );
    glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, PRECIP_MAP_SIZE, PRECIP_MAP_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, map );
    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
}

// Encode one texel of the occlusion map: r = blocker y as offset from
// base_y + 128 (0 = open column); g = snow fraction at that surface (or
// the window bottom when the column is open); b = dry factor (desert ->
// rain drops die, flakes survive); a = 0 unused.
static void precip_encode_texel( World &world, unsigned char *dst, const int wx, const int wz, const int base_y ) {
    const int top = precip_column_top( world, wx, wz, base_y, base_y + PRECIP_WIN_HEIGHT );
    unsigned char r = 0;
    if ( top != PRECIP_COLUMN_OPEN ) {
        const int o = 128 + ( top - base_y );
        r = static_cast<unsigned char>( o < 1 ? 1 : o > 255 ? 255 : o );
    }
    const int surface_y = top != PRECIP_COLUMN_OPEN ? top : base_y;
    const DimensionId dim = dimension_of_block_y( surface_y );
    const float snow = precip_snow_factor( dim, wx, wz, surface_y );
    const float dry = precip_dry_factor( dim, wx, wz );
    dst[ 0 ] = r;
    dst[ 1 ] = static_cast<unsigned char>( snow * 255.0f + 0.5f );
    dst[ 2 ] = static_cast<unsigned char>( dry * 255.0f + 0.5f );
    dst[ 3 ] = 0;
}

// CPU half of tick_map: recentre handling + the rolling column scan, all
// without GL so rep_tests can drive it.
void Precipitation::update_map( World &world, const glm::dvec3 &camera_pos ) {
    const int ccx = static_cast<int>( floor( camera_pos.x ) );
    const int ccz = static_cast<int>( floor( camera_pos.z ) );
    const int base_y = static_cast<int>( floor( camera_pos.y ) ) - PRECIP_Y_BELOW;
    if ( !map_valid || ccx != map_cell_x || ccz != map_cell_z || base_y != map_base_y ) {
        const int dx = ccx - map_cell_x;
        const int dz = ccz - map_cell_z;
        const int x0 = ccx - PRECIP_MAP_SIZE / 2;
        const int z0 = ccz - PRECIP_MAP_SIZE / 2;
        if ( map_valid && dx > -PRECIP_MAP_SIZE && dx < PRECIP_MAP_SIZE && dz > -PRECIP_MAP_SIZE && dz < PRECIP_MAP_SIZE ) {
            // Recentre: remap the existing map into the new frame (XZ
            // shift + base_y re-encode) so kept texels stay coherent.
            unsigned char tmp[ PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4 ];
            precip_remap_map( map, tmp, dx, dz, map_base_y, base_y );
            memcpy( map, tmp, sizeof( map ) );
            map_cell_x = ccx;
            map_cell_z = ccz;
            map_base_y = base_y;
            // The remap zeroes texels whose source fell outside the old
            // frame (the newly exposed strips at the leading edges) —
            // encode them now so rain/dry never flickers in while moving;
            // the rolling cursor below refreshes everything else.
            for ( int z = 0; z < PRECIP_MAP_SIZE; z++ ) {
                for ( int x = 0; x < PRECIP_MAP_SIZE; x++ ) {
                    const int sx = x + dx;
                    const int sz = z + dz;
                    if ( sx < 0 || sx >= PRECIP_MAP_SIZE || sz < 0 || sz >= PRECIP_MAP_SIZE ) {
                        precip_encode_texel( world, map + ( z * PRECIP_MAP_SIZE + x ) * 4, x0 + x, z0 + z, base_y );
                    }
                }
            }
        } else {
            // First fill or a jump past the whole map (teleport): nothing
            // is salvageable — encode the full pass synchronously.
            map_cell_x = ccx;
            map_cell_z = ccz;
            map_base_y = base_y;
            for ( int i = 0; i < PRECIP_MAP_SIZE * PRECIP_MAP_SIZE; i++ ) {
                precip_encode_texel( world, map + i * 4, x0 + i % PRECIP_MAP_SIZE, z0 + i / PRECIP_MAP_SIZE, base_y );
            }
        }
        map_valid = true;
    }
    const int x0 = map_cell_x - PRECIP_MAP_SIZE / 2;
    const int z0 = map_cell_z - PRECIP_MAP_SIZE / 2;
    for ( int n = 0; n < PRECIP_COLS_PER_FRAME; n++ ) {
        const int i = scan_cursor;
        scan_cursor = ( scan_cursor + 1 ) % ( PRECIP_MAP_SIZE * PRECIP_MAP_SIZE );
        precip_encode_texel( world, map + i * 4, x0 + i % PRECIP_MAP_SIZE, z0 + i / PRECIP_MAP_SIZE, map_base_y );
    }
}

void Precipitation::tick_map( World &world, const glm::dvec3 &camera_pos ) {
    update_map( world, camera_pos );
    glActiveTexture( GL_TEXTURE0 + occ_unit );
    glBindTexture( GL_TEXTURE_2D, occ_tex );
    glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, PRECIP_MAP_SIZE, PRECIP_MAP_SIZE, GL_RGBA, GL_UNSIGNED_BYTE, map );
}

void Precipitation::draw( Renderer &renderer, Shader &s, const glm::mat4 &mvp,
                          const glm::vec3 &renderOriginF, const glm::vec3 &camera_pos_rebased, const float time_s,
                          const float daylight, const glm::vec3 &sky_light_tint,
                          const float fog_near, const float fog_far, const float precipitation, const float snow_override ) {
    if ( precipitation <= 0.0f || !map_valid ) {
        return;
    }
    s.set_uniform_mat4f( "u_MVP", mvp );
    s.set_uniform3f( "u_Origin", renderOriginF.x, renderOriginF.y, renderOriginF.z );
    s.set_uniform3f( "u_CameraPos", camera_pos_rebased.x, camera_pos_rebased.y, camera_pos_rebased.z );
    s.set_uniform3f( "u_MapCenter", map_cell_x - PRECIP_MAP_SIZE / 2.0f, map_cell_z - PRECIP_MAP_SIZE / 2.0f,
                     map_base_y * 1.0f );
    s.set_uniform1f( "u_Time", time_s );
    s.set_uniform1f( "u_Precipitation", powf( precipitation, PRECIP_DENSITY_EXP ) );
    s.set_uniform1f( "u_SnowOverride", snow_override );
    s.set_uniform1f( "u_Daylight", daylight );
    s.set_uniform3f( "u_SkyLightTint", sky_light_tint.r, sky_light_tint.g, sky_light_tint.b );
    s.set_uniform2f( "u_FogBand", fog_near, fog_far );
    glActiveTexture( GL_TEXTURE0 + occ_unit );
    glBindTexture( GL_TEXTURE_2D, occ_tex );
    s.set_uniform1i( "u_OccMap", occ_unit );
    renderer.draw( *va, *ib, s, PRECIP_GRID_RADIUS * 2 * PRECIP_GRID_RADIUS * 2 * PRECIP_DROPS_PER_COLUMN );
}

float Precipitation::snow_at( const glm::dvec3 &pos ) const {
    if ( !map_valid ) {
        return 0.0f;
    }
    const int tx = static_cast<int>( floor( pos.x ) ) - ( map_cell_x - PRECIP_MAP_SIZE / 2 );
    const int tz = static_cast<int>( floor( pos.z ) ) - ( map_cell_z - PRECIP_MAP_SIZE / 2 );
    if ( tx < 0 || tx >= PRECIP_MAP_SIZE || tz < 0 || tz >= PRECIP_MAP_SIZE ) {
        return 0.0f;
    }
    return map[ ( tz * PRECIP_MAP_SIZE + tx ) * 4 + 1 ] / 255.0f;
}

float Precipitation::dry_at( const glm::dvec3 &pos ) const {
    if ( !map_valid ) {
        return 0.0f;
    }
    const int tx = static_cast<int>( floor( pos.x ) ) - ( map_cell_x - PRECIP_MAP_SIZE / 2 );
    const int tz = static_cast<int>( floor( pos.z ) ) - ( map_cell_z - PRECIP_MAP_SIZE / 2 );
    if ( tx < 0 || tx >= PRECIP_MAP_SIZE || tz < 0 || tz >= PRECIP_MAP_SIZE ) {
        return 0.0f;
    }
    return map[ ( tz * PRECIP_MAP_SIZE + tx ) * 4 + 2 ] / 255.0f;
}

bool Precipitation::roofed_at( const glm::dvec3 &pos ) const {
    if ( !map_valid ) {
        return false;
    }
    const int tx = static_cast<int>( floor( pos.x ) ) - ( map_cell_x - PRECIP_MAP_SIZE / 2 );
    const int tz = static_cast<int>( floor( pos.z ) ) - ( map_cell_z - PRECIP_MAP_SIZE / 2 );
    if ( tx < 0 || tx >= PRECIP_MAP_SIZE || tz < 0 || tz >= PRECIP_MAP_SIZE ) {
        return false;
    }
    const unsigned char r = map[ ( tz * PRECIP_MAP_SIZE + tx ) * 4 ];
    if ( r == 0 ) {
        return false;
    }
    // Roofed = the column's top blocker sits at or above the head cell.
    const int blocker_y = static_cast<int>( r ) - 128 + map_base_y;
    return blocker_y >= static_cast<int>( floor( pos.y ) );
}

float repgame_precip_snow_at_camera( RepGameState &gs ) {
    return gs.world.precip_snow_at( gs.camera.pos );
}

float repgame_precip_dry_at_camera( RepGameState &gs ) {
    return gs.world.precip_dry_at( gs.camera.pos );
}

bool repgame_precip_roofed_at_camera( RepGameState &gs ) {
    return gs.world.precip_roofed_at( gs.camera.pos );
}
