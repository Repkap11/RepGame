#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace bridge2009 {

struct MeshPoint {
    int x, y, z, style;
};

class MeshSampleCache {
  public:
    using Samples = std::shared_ptr<const std::vector<MeshPoint>>;

    explicit MeshSampleCache( std::size_t budget ) : budget( budget ) {}
    Samples find( std::uint64_t key );
    Samples remember( std::uint64_t key, Samples samples );

  private:
    struct Entry {
        std::uint64_t key;
        Samples samples;
        std::size_t bytes;
    };
    using List = std::list<Entry>;
    using Index = std::unordered_map<std::uint64_t, List::iterator>;

    Samples find_locked( std::uint64_t key );

    const std::size_t budget;
    std::size_t bytes = 0;
    std::mutex mutex;
    List lru;
    Index index;
};

} // namespace bridge2009
