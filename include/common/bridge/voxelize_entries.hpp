#pragma once

// Internal bridge voxel-entry merge model, split out so regression tests can
// exercise the same priority rules as zone generation. Not a stable API.

#include "common/block_types.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace bridge2009 {

struct Entry {
    int x = 0;
    int y = 0;
    int z = 0;
    BlockState state = BLOCK_STATE_AIR;
    // Merge rank across independently voxelized locs/zones. Terrain is 0,
    // non-colliding scenery is 1, and blocks with a real collision box are 2.
    int priority = 0;
};

struct PosKey {
    int x, y, z;
    bool operator==( const PosKey &o ) const { return x == o.x && y == o.y && z == o.z; }
};

struct PosHash {
    size_t operator()( const PosKey &p ) const {
        uint64_t x = uint32_t( p.x ) + 0x8000;
        uint64_t y = uint32_t( p.y ) + 0x8000;
        uint64_t z = uint32_t( p.z ) + 0x8000;
        return size_t( ( x << 42 ) ^ ( y << 21 ) ^ z );
    }
};

using EntryMap = std::unordered_map<PosKey, Entry, PosHash>;

int entry_priority( BlockID id );
void merge_entry( EntryMap &entries, const Entry &entry );
void thin_short_grass( EntryMap &entries );

} // namespace bridge2009
