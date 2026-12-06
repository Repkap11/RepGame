#pragma once

#include "common/block_types.hpp"

#include <glm/glm.hpp>
#include <vector>

class Chunk;

// CPU-regenerated natural world: terrain + structures exactly as chunk
// generation produces them, with no saved edits. Chunks generate lazily on
// first touch and are freed with the object. Not thread-safe; main thread.
class NaturalTerrain {
  public:
    NaturalTerrain( ) = default;
    NaturalTerrain( const NaturalTerrain & ) = delete;
    NaturalTerrain &operator=( const NaturalTerrain & ) = delete;
    ~NaturalTerrain( );

    BlockState get_block( const glm::ivec3 &world_pos );

    // Number of chunks an inclusive box [lo,hi] touches (for callers' cost caps).
    static long long chunks_spanned( const glm::ivec3 &lo, const glm::ivec3 &hi );

  private:
    Chunk *get_chunk( const glm::ivec3 &chunk_pos );
    std::vector<std::pair<glm::ivec3, Chunk *>> chunks_; // linear search is fine (few chunks)
};
