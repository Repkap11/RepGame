// NaturalTerrain: regenerate the natural world (terrain + structures) for
// arbitrary cells by running the same CPU pipeline chunk loading does —
// MapGen::load_block_c + StructureGen::place on a scratch Chunk — minus any
// saved edits. Used by inverse TNT and the MCP get_natural_blocks tool.

#include "common/natural_terrain.hpp"

#include "common/chunk.hpp"
#include "common/constants_world.hpp"
#include "common/map_gen.hpp"
#include "common/structure_gen.hpp"

#include <cmath>
#include <utility>

static glm::ivec3 chunk_of_pos( const glm::ivec3 &world_pos ) {
    return glm::ivec3(
        static_cast<int>( std::floor( static_cast<double>( world_pos.x ) / CHUNK_SIZE_X ) ),
        static_cast<int>( std::floor( static_cast<double>( world_pos.y ) / CHUNK_SIZE_Y ) ),
        static_cast<int>( std::floor( static_cast<double>( world_pos.z ) / CHUNK_SIZE_Z ) ) );
}

long long NaturalTerrain::chunks_spanned( const glm::ivec3 &lo, const glm::ivec3 &hi ) {
    const glm::ivec3 cl = chunk_of_pos( lo );
    const glm::ivec3 ch = chunk_of_pos( hi );
    return static_cast<long long>( ch.x - cl.x + 1 ) * ( ch.y - cl.y + 1 ) * ( ch.z - cl.z + 1 );
}

Chunk *NaturalTerrain::get_chunk( const glm::ivec3 &chunk_pos ) {
    for ( const std::pair<glm::ivec3, Chunk *> &entry : this->chunks_ ) {
        if ( entry.first == chunk_pos ) {
            return entry.second;
        }
    }
    Chunk *chunk = new Chunk( );
    chunk->chunk_pos = chunk_pos;
    chunk->cells = chunk_alloc_cells( );
    chunk->extras = nullptr;
    chunk->light.air_mask = nullptr;
    chunk->light.shade_mask = nullptr;
    if ( repgame_flat_world( ) || repgame_block_world( ) ) {
        // Mirror the flat/block-world branch of Chunk::load_terrain: the same
        // expression over the full internal range, no structure gen.
        const bool flat_world = repgame_flat_world( );
        const glm::ivec3 chunk_offset = chunk_pos * glm::ivec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
        for ( int x = chunk_offset.x - 1; x < chunk_offset.x + CHUNK_SIZE_INTERNAL_X - 1; x++ ) {
            for ( int z = chunk_offset.z - 1; z < chunk_offset.z + CHUNK_SIZE_INTERNAL_Z - 1; z++ ) {
                for ( int y = chunk_offset.y - 1; y < chunk_offset.y + CHUNK_SIZE_INTERNAL_Y - 1; y++ ) {
                    const int index = Chunk::get_index_from_coords( glm::ivec3( x, y, z ) - chunk_offset );
                    chunk->cells[ index ] = flat_world ? static_cast<BlockCell>( MapGen::flat_world_id( x, y, z ) ) : MapGen::block_world_cell( x, y, z );
                }
            }
        }
    } else {
        MapGen::load_block_c( chunk );
        StructureGen::place( *chunk );
    }
    this->chunks_.emplace_back( chunk_pos, chunk );
    return chunk;
}

BlockState NaturalTerrain::get_block( const glm::ivec3 &world_pos ) {
    const glm::ivec3 cpos = chunk_of_pos( world_pos );
    Chunk *chunk = this->get_chunk( cpos );
    const glm::ivec3 local = world_pos - cpos * glm::ivec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
    return chunk->get_block( local );
}

NaturalTerrain::~NaturalTerrain( ) {
    for ( const std::pair<glm::ivec3, Chunk *> &entry : this->chunks_ ) {
        entry.second->free_generated_buffers( );
        delete entry.second;
    }
}
