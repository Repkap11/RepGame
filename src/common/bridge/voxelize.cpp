#include "common/bridge/voxelize.hpp"

#include "common/block.hpp"
#include "common/bridge/scene_client.hpp"
#include "common/bridge/voxelize_entries.hpp"
#include "common/chunk.hpp"
#include "common/external_content.hpp"
#include "common/game/game_state.hpp"
#include "common/player_data.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cctype>
#include <functional>
#include <initializer_list>
#include <list>
#include <memory>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bridge2009 {

int entry_priority( BlockID id ) {
    return block_definition_get_definition( id )->collides_with_player ? 2 : 1;
}

// Equal rank keeps the established merge order (notably doors after walls),
// while a collision-bearing wall wins over a grass tuft or carpet no matter
// which loc or adjacent zone was voxelized first.
void merge_entry( EntryMap &entries, const Entry &entry ) {
    const PosKey key{ entry.x, entry.y, entry.z };
    const auto existing = entries.find( key );
    if ( existing == entries.end() || entry.priority >= existing->second.priority ) entries[ key ] = entry;
}

// Imported ground cover puts a SHORT_GRASS cell under every sampled mesh
// point — thousands of drawn instances per zone. Vertically stacked pairs
// become a two-cell tall grass plant (a run of 3 leaves a short grass on
// top), then a deterministic position hash keeps ~1/4 of plants — identical
// survivors every run and in the static bake and live overlay alike. A tall
// pair drops or survives as a unit keyed on its lower cell.
void thin_short_grass( EntryMap &entries ) {
    // Pair SHORT_GRASS cells bottom-up within each (x,z) column.
    for ( auto it = entries.begin(); it != entries.end(); ++it ) {
        const PosKey &p = it->first;
        if ( it->second.state.id != SHORT_GRASS ) continue;
        const auto below = entries.find( PosKey{ p.x, p.y - 1, p.z } );
        if ( below != entries.end() && below->second.state.id == SHORT_GRASS ) continue;
        for ( int y = p.y; ; y += 2 ) {
            const auto lo = entries.find( PosKey{ p.x, y, p.z } );
            const auto hi = entries.find( PosKey{ p.x, y + 1, p.z } );
            if ( lo == entries.end() || lo->second.state.id != SHORT_GRASS ) break;
            if ( hi == entries.end() || hi->second.state.id != SHORT_GRASS ) break;
            lo->second.state = BlockState{ TALL_GRASS, 0, 0, TALL_GRASS, 0, 0 };
            hi->second.state = BlockState{ TALL_GRASS_UPPER, 0, 0, TALL_GRASS_UPPER, 0, 0 };
        }
    }
    const auto keep = []( const PosKey &p ) {
        uint32_t h = uint32_t( p.x ) * 0x9E3779B1u + uint32_t( p.y ) * 0x85EBCA77u + uint32_t( p.z ) * 0xC2B2AE3Du;
        h ^= h >> 16;
        h *= 0x7FEB352Du;
        h ^= h >> 15;
        h *= 0x846CA68Bu;
        h ^= h >> 16;
        return h % 4 == 0;
    };
    for ( auto it = entries.begin(); it != entries.end(); ) {
        const PosKey &p = it->first;
        const BlockID id = it->second.state.id;
        // TALL_GRASS_UPPER is decided with its lower cell; skip it here.
        if ( id == TALL_GRASS_UPPER ) {
            ++it;
            continue;
        }
        if ( id != SHORT_GRASS && id != TALL_GRASS ) {
            ++it;
            continue;
        }
        if ( keep( p ) ) {
            ++it;
            continue;
        }
        if ( id == TALL_GRASS ) entries.erase( PosKey{ p.x, p.y + 1, p.z } );
        it = entries.erase( it );
    }
}

namespace {

// Sub-surface bands: dirt under grass-family tiles, sand under water, the
// surface block otherwise — repeats of the surface look better on hills than
// an early switch to stone. Below the stone band the fill is bedrock all the
// way down (written procedurally per chunk — see VoxelZone::ground).
constexpr int SOIL_DEPTH = 4;
constexpr int STONE_DEPTH = 4;
constexpr BlockID DEEP_BLOCK = STONE;
constexpr int MESH_DIRECT_KINDS_MASK = 0;

BlockState make_state( BlockID id, int rotation = 0, bool waterlogged = false ) {
    return BlockState{ id, static_cast<unsigned char>( rotation ), 0, id, static_cast<unsigned char>( waterlogged ? 1 : 0 ), 0 };
}

void put_entry( EntryMap &entries, int x, int y, int z, BlockID id, int rotation = 0, bool waterlogged = false, int priority = -1 ) {
    const PosKey key{ x, y, z };
    // The bridge mirrors authoritative scenery, not a fluid simulation initial
    // condition. WATER+waterlogged is otherwise redundant and marks the cell
    // static so a neighbor edit can't make an imported river reshape the world.
    entries[ key ] = Entry{ x, y, z, make_state( id, rotation, waterlogged || id == WATER ), priority >= 0 ? priority : entry_priority( id ) };
}

std::string lower( std::string s ) {
    for ( char &c : s ) c = static_cast<char>( tolower( static_cast<unsigned char>( c ) ) );
    return s;
}

bool contains( const std::string &s, const std::string &needle ) {
    return s.find( needle ) != std::string::npos;
}

bool contains_any( const std::string &s, std::initializer_list<const char *> needles ) {
    for ( const char *needle : needles ) {
        if ( contains( s, needle ) ) return true;
    }
    return false;
}

bool has_token( const std::string &s, const std::string &needle ) {
    size_t pos = 0;
    while ( ( pos = s.find( needle, pos ) ) != std::string::npos ) {
        const bool left = pos == 0 || !isalpha( static_cast<unsigned char>( s[ pos - 1 ] ) );
        const size_t end = pos + needle.size();
        const bool right = end >= s.size() || !isalpha( static_cast<unsigned char>( s[ end ] ) );
        if ( left && right ) return true;
        pos++;
    }
    return false;
}

bool has_any_token( const std::string &s, std::initializer_list<const char *> needles ) {
    for ( const char *needle : needles ) {
        if ( has_token( s, needle ) ) return true;
    }
    return false;
}

std::vector<std::string> lower_options( const SceneLoc &loc ) {
    std::vector<std::string> out;
    for ( const std::string &option : loc.options() ) out.push_back( lower( option ) );
    return out;
}

bool any_option_prefix( const std::vector<std::string> &ops, const char *prefix ) {
    const size_t n = strlen( prefix );
    return std::any_of( ops.begin(), ops.end(), [prefix, n]( const std::string &op ) { return op.compare( 0, n, prefix ) == 0; } );
}

bool any_option_contains( const std::vector<std::string> &ops, const char *text ) {
    return std::any_of( ops.begin(), ops.end(), [text]( const std::string &op ) { return contains( op, text ); } );
}

bool option_in( const std::vector<std::string> &ops, std::initializer_list<const char *> values ) {
    for ( const std::string &op : ops ) {
        for ( const char *value : values ) {
            if ( op == value ) return true;
        }
    }
    return false;
}

// This is a direct C++ port of the semantic name/options/shape classifier in
// tools/repgame_bridge.py. Substring order is significant: specific evidence is
// checked before the broad shape fallbacks.
std::string classify_loc_base( const std::string &name, int shape, const std::vector<std::string> &ops ) {
    const std::string n = lower( name );
    if ( any_option_prefix( ops, "chop" ) ) return "tree";
    if ( option_in( ops, { "mine" } ) ) return "rock";
    if ( any_option_prefix( ops, "climb" ) ) return "stairs";
    if ( any_option_contains( ops, "pray" ) ) return "altar";
    if ( option_in( ops, { "bank", "deposit", "use bank" } ) ) return "chest";
    const bool pick = std::any_of( ops.begin(), ops.end(), []( const std::string &op ) { return ( op == "pick" || op.compare( 0, 5, "pick " ) == 0 ) && op.compare( 0, 9, "pick-lock" ) != 0; } );
    if ( pick || any_option_contains( ops, "harvest" ) ) return "crop";
    if ( option_in( ops, { "enter", "crawl-in", "climb-into" } ) || ( ( option_in( ops, { "open" } ) || option_in( ops, { "close" } ) ) && contains_any( n, { "door", "gate", "exit" } ) ) ) return "door";
    if ( ( option_in( ops, { "open", "close" } ) ) && !contains( n, "door" ) && !contains( n, "gate" ) ) return "chest";
    if ( option_in( ops, { "fill", "draw water" } ) || ( option_in( ops, { "drink" } ) && contains( n, "fountain" ) ) ) return "water_feature";
    if ( contains_any( n, { "tree", "oak", "willow", "maple", "yew", "magic", "teak", "mahogany", "pine", "evergreen", "spruce", "acacia", "dead", "hollow", "jungle", "tropical leaves", "palm", "blossom", "apple", "banana", "orange", "curry", "pineapple", "papaya" } ) ) return "tree";
    if ( has_any_token( n, { "rock", "rocks", "rockslide", "ore", "clay", "essence", "blurite", "silver", "elemental", "sandstone", "granite", "limestone", "marble", "boulder", "stones" } ) ) return "rock";
    if ( contains_any( n, { "fountain", "well", "sink", "pool", "pond", "water pump", "moat", "waterfall" } ) ) return "water_feature";
    if ( contains_any( n, { "torch", "lantern", "candle", "brazier", "candelabra", "candelabrum", "lamp", "light" } ) ) return "light";
    if ( contains( n, "archery range" ) ) return "furniture";
    if ( contains( n, "lava" ) || contains( n, "magma" ) ) return "lava";
    if ( has_any_token( n, { "furnace", "range", "stove", "campfire", "camp fire", "fire", "fireplace", "firebox", "cauldron", "spit roast", "embers", "forging" } ) ) return "fire";
    if ( contains_any( n, { "root", "bullrush", "dais", "fungus", "mushroom", "grass", "heather" } ) ) return "plant";
    if ( contains( n, "bubble" ) ) return "water_feature";
    if ( contains_any( n, { "cabinet", "vat", "cupboard", "dresser" } ) ) return "storage";
    if ( contains_any( n, { "cooker", "oven", "stove" } ) ) return "fire";
    if ( contains_any( n, { "signpost", "sign", "standard", "banner", "flag" } ) ) return "post";
    if ( contains_any( n, { "organ", "divan", "clock", "mangle", "spinning wheel", "easle", "easel", "piano", "mirror" } ) ) return "furniture";
    if ( contains( n, "shantay pass" ) ) return "wall";
    if ( contains( n, "mysterious ruins" ) ) return "rock";
    if ( n == "gold" || contains_any( n, { "coins", "jewellery", "jewelry" } ) ) return "treasure";
    if ( contains( n, "market" ) ) return "furniture";
    if ( contains( n, "display case" ) ) return "chest";
    if ( contains( n, "net" ) ) return "net";
    if ( contains( n, "suit of armour" ) || contains( n, "armor" ) ) return "armour";
    if ( contains_any( n, { "cannonball", "bell" } ) ) return "metalwork";
    if ( contains_any( n, { "dairy cow", "cow", "sheep", "goat", "chicken", "pig" } ) ) return "animal";
    if ( has_any_token( n, { "rat-hole", "rathole", "hole" } ) ) return "hole";
    if ( contains_any( n, { "windsock", "weather vane", "advertisement" } ) ) return "post";
    if ( contains_any( n, { "caved-in mine", "collapsed mine" } ) ) return "rock";
    if ( shape >= 0 && shape <= 9 ) return "wall";
    if ( contains( n, "portal machine" ) ) return "furniture";
    if ( n == "coal" ) return "rock";
    if ( contains( n, "argento" ) ) return "tree";
    if ( contains( n, "mysterious glow" ) ) return "light";
    if ( contains_any( n, { "coal truck", "cogs", "fishing weights", "rat trap", "pickaxe", "metal press", "scuttle", "orrery" } ) ) return "metalwork";
    if ( contains( n, "fly trap" ) ) return "plant";
    if ( contains_any( n, { "closed booth", "ogre drums", "lectern", "caravan", "noticeboard", "gnome goal" } ) ) return "furniture";
    if ( contains_any( n, { "safe", "flour bin" } ) ) return "storage";
    if ( has_token( n, "rift" ) || contains( n, "gap" ) ) return "hole";
    if ( contains( n, "spit-roast" ) ) return "fire";
    if ( contains_any( n, { "washbasin", "fish tank", "river", "panning point", "fishing spot", "aquarium" } ) ) return "water_feature";
    if ( contains_any( n, { "chimney", "steeple" } ) ) return "pillar";
    if ( contains_any( n, { "perch", "crow nest", "weathervane" } ) ) return "post";
    if ( contains( n, "carcass" ) ) return "bones";
    if ( contains( n, "spiders' nest" ) || contains( n, "spider's nest" ) ) return "net";
    if ( contains( n, "flax" ) ) return "plant";
    if ( contains( n, "geyser" ) || contains( n, "water source" ) ) return "water_feature";
    if ( contains( n, "support" ) ) return "pillar";
    if ( has_token( n, "arch" ) ) return "wall";
    if ( contains_any( n, { "harp", "trolley", "parasol", "battering ram" } ) ) return "furniture";
    if ( contains( n, "bags for sale" ) ) return "storage";
    if ( contains( n, "shield display" ) ) return "armour";
    if ( contains( n, "tunnel" ) ) return "hole";
    if ( contains( n, "rocky outcrop" ) ) return "rock";
    if ( n == "washing" || n == "fish" || has_any_token( n, { "sulphur", "ice chunks", "ice cube", "twigs", "sticks", "branch", "driftwood", "log raft", "floats", "beehive", "books", "bottle", "ball", "ornament", "coffee mug", "waste paper bin", "newspapers", "cleaning supplies", "camping equipment", "toy corner", "hogs legs", "hogs head", "turkey platter", "lazy khazard guard", "sithik ints", "big fish", "shark head", "slope", "hill", "giant crystal", "sandpit", "sinclair family crest", "life buoy", "wreck", "fish bits", "hanging pirate", "stone mechanism", "woodcutting stump", "shot", "boards", "handle", "wasp nest" } ) ) return "decor";
    if ( has_any_token( n, { "rotting", "rubble", "brick", "bricks", "stone pile", "wood", "plank", "planks", "junk", "dishes", "sand", "spade", "mould", "feathers", "earth mound", "painting", "crystal ball", "chess", "pillow", "egg", "eggs", "unlit beacon", "creature", "bust", "portal", "orb", "crypt", "canary", "sword in stone", "rupert", "arrow", "hammer", "arm", "old axe", "nesting bird", "customs sergeant", "varrock census" } ) ) return "decor";
    if ( contains_any( n, { "cannon", "multicannon", "obstacle pipe", "pipe", "whetstone", "spikes", "scale", "lever" } ) ) return "metalwork";
    if ( contains_any( n, { "pew", "dummy", "mannequin", "washing line", "scoreboard", "specimen tray", "crashed glider", "glider", "scaffold", "still", "gallows", "cage", "lathe", "drill", "hearth", "swings", "larder", "information booth", "gramophone", "catapult", "crossbow", "birdcage", "incubator", "pet shop", "blackboard", "display board", "sword case", "bow case" } ) ) return "furniture";
    if ( contains_any( n, { "locker", "trunk" } ) ) return "storage";
    if ( has_any_token( n, { "post", "pole" } ) ) return "post";
    if ( contains( n, "chandelier" ) ) return "light";
    if ( contains_any( n, { "font", "waterpump", "pump and drain" } ) ) return "water_feature";
    if ( contains( n, "web" ) ) return "net";
    if ( contains( n, "windbreak" ) ) return "wall";
    if ( contains_any( n, { "thorns", "tulip", "fungi", "flowerbed" } ) ) return "plant";
    if ( contains_any( n, { "massive ribs", "dragon's head" } ) ) return "bones";
    if ( contains_any( n, { "cave", "burrow", "jail entrance" } ) ) return "hole";
    if ( contains( n, "haystack" ) ) return "crop";
    if ( contains( n, "window" ) ) return "wall";
    if ( contains( n, "druid's circle stone" ) || contains( n, "mysterious stone" ) ) return "pillar";
    if ( contains( n, "armour" ) ) return "armour";
    if ( contains_any( n, { "wall", "fence", "gate", "railing", "hedge", "barrier", "palisade" } ) || ( shape >= 0 && shape <= 9 ) ) return "wall";
    if ( ( shape >= 12 && shape <= 21 ) || contains( n, "roof" ) ) return "roof";
    if ( shape == 22 ) return "ground_decor";
    if ( contains( n, "door" ) ) return "door";
    if ( contains_any( n, { "bank", "chest", "coffin", "sarcophagus" } ) ) return "chest";
    if ( contains( n, "anvil" ) ) return "anvil";
    if ( contains_any( n, { "bookcase", "bookshelf", "shelves", "shelf" } ) ) return "bookcase";
    if ( contains_any( n, { "barrel", "sack", "box", "keg", "vase", "urn", "basket", "tools", "bucket", "milk", "cannonballs", "log pile", "logs" } ) || has_any_token( n, { "crate", "crates", "pot", "pots" } ) ) return "storage";
    if ( contains_any( n, { "statue", "pillar", "column", "obelisk", "monument", "totem" } ) ) return "pillar";
    if ( contains_any( n, { "bed", "table", "counter", "bench", "chair", "stool", "throne", "desk", "wardrobe", "drawers", "cupboard", "loom", "spinning", "wheel", "dresser", "mirror", "piano", "bath", "screen", "curtain", "tapestry", "rug", "carpet", "cloth", "stand", "stall", "rack", "cart", "plough", "winch", "target", "telescope", "globe", "hammock", "tent", "sail", "boat", "anchor", "gangplank", "bridge", "organ", "machine", "hopper", "churn", "stocks", "rope", "chain", "tanning line", "trough", "coop", "broom", "crane", "gnomecopter", "gnome glider", "mill", "bar" } ) ) return "furniture";
    if ( has_any_token( n, { "hay", "straw", "pumpkin", "cabbage", "potato", "crop", "allotment", "compost", "wheat", "grain", "corn", "barley", "carrot", "onion", "lettuce", "scarecrow", "hop", "hops", "asgarnian", "jute", "yam", "soil", "weed", "goutweed", "patch" } ) ) return "crop";
    if ( contains_any( n, { "bush", "plant", "flower", "fern", "rose", "sunflower", "lily", "reed", "cane", "vine", "nettle", "thistle", "cactus", "heather", "grass" } ) ) return "plant";
    if ( contains( n, "furnace" ) ) return "fire";
    if ( contains( n, "altar" ) || contains( n, "shrine" ) ) return "altar";
    if ( contains_any( n, { "ladder", "stair", "steps", "manhole", "tunnel entrance" } ) ) return "stairs";
    if ( contains_any( n, { "bone", "skeleton", "grave", "tomb", "skull", "corpse" } ) ) return "bones";
    return "generic";
}

// Port of the Python bridge's dynamic_bridge_loc: the loc kinds the server
// can mutate (chopped trees, opened doors/gates, depleted rocks, fires), so
// the live scene is authoritative for them and the static zone is the restore
// target once they disappear.
bool dynamic_loc( const SceneLoc &loc ) {
    if ( loc.interactive ) return true;
    const std::string n = lower( loc.name );
    if ( has_any_token( n, { "tree", "stump", "door", "gate", "rock", "rocks", "fire", "evergreen", "oak", "willow", "maple",
                            "yew", "copper", "tin", "iron", "coal", "gold", "mithril", "adamantite", "runite" } ) ) {
        return true;
    }
    for ( const std::string &option : loc.options() ) {
        const std::string o = lower( option );
        if ( contains( o, "chop" ) || contains( o, "mine" ) || contains( o, "open" ) || contains( o, "close" ) ) return true;
    }
    return false;
}

int round_half_even( double value ) {
    return int( std::nearbyint( value ) );
}

std::array<int, 3> rgb_parts( int rgb ) {
    return { ( rgb >> 16 ) & 0xff, ( rgb >> 8 ) & 0xff, rgb & 0xff };
}

std::array<int, 3> hsl16_to_rgb( int hsl ) {
    const double h = ( ( hsl >> 10 ) & 0x3f ) / 64.0;
    const double s = ( ( hsl >> 7 ) & 0x7 ) / 8.0;
    const double l = ( hsl & 0x7f ) / 127.0;
    if ( s == 0.0 ) {
        const int v = round_half_even( l * 255.0 );
        return { v, v, v };
    }
    const double q = l < 0.5 ? l * ( 1.0 + s ) : l + s - l * s;
    const double p = 2.0 * l - q;
    auto chan = [p, q]( double t ) {
        t = t - floor( t );
        double c;
        if ( t < 1.0 / 6.0 ) c = p + ( q - p ) * 6.0 * t;
        else if ( t < 0.5 ) c = q;
        else if ( t < 2.0 / 3.0 ) c = p + ( q - p ) * ( 2.0 / 3.0 - t ) * 6.0;
        else c = p;
        return round_half_even( c * 255.0 );
    };
    return { chan( h + 1.0 / 3.0 ), chan( h ), chan( h - 1.0 / 3.0 ) };
}

BlockID surface_block( int r, int g, int b, bool overlay = false ) {
    const int mx = std::max( { r, g, b } ), mn = std::min( { r, g, b } );
    const int sat = mx - mn;
    if ( b > r + 10 && b >= g - 2 ) return WATER;
    if ( overlay ) {
        if ( r > 250 && g > 250 && b > 250 ) return WATER;
        if ( sat < 24 ) return mx > 105 ? COBBLESTONE : DIRT;
        if ( g >= r * 0.85 && g > b ) return GRASS_PATH;
        return DIRT;
    }
    if ( mx > 205 && sat < 35 ) return SNOW;
    if ( r > 105 && g > 75 && r - b > 45 && r >= g * 0.98 ) return SAND;
    if ( sat < 24 ) return mx > 105 ? GRAVEL : STONE;
    if ( g >= r * 0.95 && g >= b * 1.15 ) return GRASS;
    return mx > 85 ? DIRT : MUD;
}

BlockID floor_block( int r, int g, int b ) {
    const int mx = std::max( { r, g, b } ), mn = std::min( { r, g, b } );
    const int sat = mx - mn;
    if ( b > r + 10 && b >= g - 2 ) return WATER;
    if ( sat < 24 ) return mx > 105 ? COBBLESTONE : STONE;
    if ( g >= r * 0.95 && g >= b * 1.15 ) return GRASS;
    return OAK_PLANKS;
}

bool subtile_uses_overlay( int raw_shape, int rotation, int su, int sv, int scale ) {
    // RT4 ShapedTile's VERTEX_INDICES and overlay triples from TRIANGLE_INDICES,
    // indexed by the cache shape (rendered shape minus one).
    static constexpr int vertices[][ 6 ] = {
        { 1, 3, 5, 7 }, { 1, 3, 5, 7 }, { 1, 3, 5, 7, 6 }, { 1, 3, 5, 7, 6 },
        { 1, 3, 5, 7, 6 }, { 1, 3, 5, 7, 6 }, { 1, 3, 5, 7, 2, 6 }, { 1, 3, 5, 7, 2, 8 },
        { 1, 3, 5, 7, 2, 8 }, { 1, 3, 5, 7, 11, 12 }, { 1, 3, 5, 7, 11, 12 }, { 1, 3, 5, 7, 13, 14 },
    };
    static constexpr int triangles[][ 3 ][ 3 ] = {
        {}, { { 0, 1, 3 } }, { { 0, 4, 3 } }, { { 1, 2, 4 } },
        { { 0, 1, 2 }, { 0, 2, 4 } }, { { 0, 1, 4 }, { 0, 4, 3 } },
        { { 0, 4, 5 }, { 0, 5, 3 } }, { { 0, 4, 5 } },
        { { 4, 1, 2 }, { 4, 2, 3 }, { 4, 3, 5 } },
        { { 0, 5, 3 }, { 5, 4, 3 }, { 4, 2, 3 } },
        { { 0, 1, 5 }, { 1, 4, 5 }, { 1, 2, 4 } }, { { 0, 5, 4 }, { 0, 1, 5 } },
    };
    if ( raw_shape <= 0 || raw_shape >= int( std::size( vertices ) ) ) return true;

    struct Point { int x, y; };
    static constexpr Point positions[] = {
        {}, { 0, 0 }, { 64, 0 }, { 128, 0 }, { 128, 64 }, { 128, 128 }, { 64, 128 }, { 0, 128 }, { 0, 64 },
        { 64, 32 }, { 96, 64 }, { 64, 96 }, { 32, 64 }, { 32, 32 }, { 96, 32 }, { 96, 96 }, { 32, 96 },
    };
    auto vertex = [&]( int i ) { return positions[ vertices[ raw_shape ][ i ] ]; };

    // Sample in the unrotated shape; the symmetric grid is preserved by quarter-turns.
    for ( int turn = 0; turn < rotation; turn++ ) {
        const int next_u = scale - 1 - sv;
        sv = su;
        su = next_u;
    }
    constexpr int samples = 4;
    const int64_t denominator = 2LL * samples * scale;
    int overlay_hits = 0;
    for ( int i = 0; i < samples; i++ ) {
        for ( int j = 0; j < samples; j++ ) {
            const int64_t x = ( 2LL * samples * su + 2 * i + 1 ) * 128;
            const int64_t y = ( 2LL * samples * sv + 2 * j + 1 ) * 128;
            auto side = [&]( Point a, Point b ) {
                return ( b.x - a.x ) * ( y - a.y * denominator ) - ( b.y - a.y ) * ( x - a.x * denominator );
            };
            for ( const auto &triangle : triangles[ raw_shape ] ) {
                if ( triangle[ 1 ] == triangle[ 2 ] ) break;
                const Point a = vertex( triangle[ 0 ] ), b = vertex( triangle[ 1 ] ), c = vertex( triangle[ 2 ] );
                if ( side( a, b ) >= 0 && side( b, c ) >= 0 && side( c, a ) >= 0 ) {
                    overlay_hits++;
                    break;
                }
            }
        }
    }
    return overlay_hits * 2 >= samples * samples;
}

BlockID overlay_block( const FloorType &overlay, bool floor_level ) {
    if ( overlay.color == -1 ) return AIR;
    if ( overlay.water || overlay.water_color != 1190717 ) return WATER;
    if ( overlay.color <= 0 ) return floor_level ? OAK_PLANKS : GRASS_PATH;
    const auto rgb = hsl16_to_rgb( overlay.color );
    return floor_level ? floor_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] ) : surface_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ], true );
}

BlockID underlay_block( const Scene &scene, int underlay_index, bool floor_level ) {
    if ( underlay_index >= 0 && underlay_index < int( scene.underlay_types.size() ) ) {
        const auto rgb = rgb_parts( scene.underlay_types[ underlay_index ].color );
        return floor_level ? floor_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] ) : surface_block( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] );
    }
    return floor_level ? ( underlay_index < 0 ? AIR : OAK_PLANKS ) : DIRT;
}

enum class AtmosphereTier { Neutral, Moderate, Dark };

AtmosphereTier atmosphere_tier( float ambient ) {
    const float ambient_ratio = ambient / DEFAULT_AMBIENT;
    if ( ambient_ratio < 0.60f ) return AtmosphereTier::Dark;
    if ( ambient_ratio < 0.85f ) return AtmosphereTier::Moderate;
    return AtmosphereTier::Neutral;
}

BlockID darken_block_for_atmosphere( BlockID block, float ambient ) {
    const AtmosphereTier tier = atmosphere_tier( ambient );
    if ( tier == AtmosphereTier::Neutral ) return block;
    const bool dark = tier == AtmosphereTier::Dark;
    struct WoodVariants {
        BlockID birch, oak, spruce, dark_oak;
    };
    static constexpr WoodVariants wood[] = {
        { BIRCH_PLANKS, OAK_PLANKS, SPRUCE_PLANKS, DARK_OAK_PLANKS },
        { BIRCH_LOG, OAK_LOG, SPRUCE_LOG, DARK_OAK_LOG },
        { BIRCH_WOOD, OAK_WOOD, SPRUCE_WOOD, DARK_OAK_WOOD },
        { STRIPPED_BIRCH_LOG, STRIPPED_OAK_LOG, STRIPPED_SPRUCE_LOG, STRIPPED_DARK_OAK_LOG },
        { STRIPPED_BIRCH_WOOD, STRIPPED_OAK_WOOD, STRIPPED_SPRUCE_WOOD, STRIPPED_DARK_OAK_WOOD },
        { BIRCH_SLAB, OAK_SLAB, SPRUCE_SLAB, DARK_OAK_SLAB },
        { BIRCH_DOUBLE_SLAB, OAK_DOUBLE_SLAB, SPRUCE_DOUBLE_SLAB, DARK_OAK_DOUBLE_SLAB },
        { BIRCH_STAIRS, OAK_STAIRS, SPRUCE_STAIRS, DARK_OAK_STAIRS },
        { BIRCH_FENCE, OAK_FENCE, SPRUCE_FENCE, DARK_OAK_FENCE },
    };
    for ( const WoodVariants &variants : wood ) {
        if ( block == variants.birch ) return dark ? variants.dark_oak : variants.oak;
        if ( block == variants.oak ) return dark ? variants.dark_oak : variants.spruce;
        if ( block == variants.spruce ) return dark ? variants.dark_oak : block;
    }
    switch ( block ) {
    case STONE:
    case SANDSTONE: return dark ? COBBLED_DEEPSLATE : COBBLESTONE;
    case COBBLESTONE: return dark ? COBBLED_DEEPSLATE : block;
    case STONE_SLAB:
    case SANDSTONE_SLAB: return dark ? COBBLED_DEEPSLATE_SLAB : COBBLESTONE_SLAB;
    case COBBLESTONE_SLAB: return dark ? COBBLED_DEEPSLATE_SLAB : block;
    // There is no cobblestone stair; use stone stairs for the moderate tier.
    case STONE_STAIRS:
    case SANDSTONE_STAIRS: return dark ? COBBLED_DEEPSLATE_STAIRS : STONE_STAIRS;
    case STONE_BUTTON: return dark ? POLISHED_BLACKSTONE_BUTTON : block;
    case SANDSTONE_WALL: return dark ? COBBLED_DEEPSLATE_WALL : COBBLESTONE_WALL;
    case COBBLESTONE_WALL: return dark ? COBBLED_DEEPSLATE_WALL : block;
    case STONE_BRICKS: return DEEPSLATE_BRICKS;
    case STONE_BRICK_SLAB: return DEEPSLATE_BRICK_SLAB;
    case STONE_BRICK_STAIRS: return DEEPSLATE_BRICK_STAIRS;
    case STONE_BRICK_WALL: return DEEPSLATE_BRICK_WALL;
    default: return block;
    }
}

// A level-0 tile that carries only an underlay (no valid overlay) contributes
// its underlay material to the boundary smoothing below.
bool underlay_only_material( const Scene &scene, int x, int y, BlockID &out ) {
    if ( x < 0 || x >= SCENE_SIZE || y < 0 || y >= SCENE_SIZE ) return false;
    const ScenePlane &plane = scene.planes[ 0 ];
    const int i = x * SCENE_SIZE + y;
    const int oi = int( plane.overlays[ i ] ) - 1;
    if ( oi >= 0 && oi < int( scene.overlay_types.size() ) ) return false;
    const int ui = int( plane.underlays[ i ] ) - 1;
    if ( ui < 0 || ui >= int( scene.underlay_types.size() ) ) return false;
    out = underlay_block( scene, ui, false );
    return true;
}

// RS gouraud-blends underlay colours across tile boundaries instead of
// shaping them like overlays, so unshaped 3-vs-1 underlay corners show up as
// blocky staircase steps in the voxels. Chamfer them: where the two edge
// neighbours meeting at a tile corner share one material that differs from
// this tile's (and the diagonal isn't this tile's material, which keeps
// checkerboards crisp), the voxels along a 45° chamfer take the neighbour
// material. Only level-0 underlay-only tiles participate — overlays stay
// crisp and only tiles with a real underlay offer a material to compare.
BlockID underlay_corner_chamfer( const Scene &scene, int tx, int ty, int su, int sv, int scale, BlockID self ) {
    int dx, ia;
    if ( 2 * su + 1 < scale ) {
        dx = -1;
        ia = su;
    } else if ( 2 * su + 1 > scale ) {
        dx = 1;
        ia = scale - 1 - su;
    } else {
        return self;
    }
    int dy, ib;
    if ( 2 * sv + 1 < scale ) {
        dy = -1;
        ib = sv;
    } else if ( 2 * sv + 1 > scale ) {
        dy = 1;
        ib = scale - 1 - sv;
    } else {
        return self;
    }
    // Corner quadrant only: voxels whose centre is within 3/4 of a half-tile
    // along the 45° chamfer. An isolated tile's own quadrant can lose voxels
    // but never vanish entirely.
    if ( 4 * ( ia + ib + 1 ) >= 3 * scale ) return self;
    BlockID m1, m2, md;
    if ( !underlay_only_material( scene, tx + dx, ty, m1 ) ) return self;
    if ( !underlay_only_material( scene, tx, ty + dy, m2 ) ) return self;
    if ( m1 != m2 || m1 == self ) return self;
    if ( !underlay_only_material( scene, tx + dx, ty + dy, md ) ) return self;
    if ( md == self ) return self;
    return m1;
}

// Shaped tiles along a path border carry the path's underlay in their
// underlay portion (e.g. DIRT beside STONE terrain), which reads as a stray
// chunk of the wrong material in the voxels. RS hides it by blending underlay
// colours over a wide window; approximate that by giving each underlay voxel
// the material of the nearest underlay-only neighbour tile — distance from
// the voxel centre to the neighbour tile's square, so an edge neighbour is
// measured to the shared edge and a diagonal to the shared corner.
BlockID nearest_underlay_material( const Scene &scene, int tx, int ty, int su, int sv, int scale, BlockID self ) {
    static constexpr int order[][ 2 ] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
    const int64_t cu = 2 * su + 1, cv = 2 * sv + 1; // voxel centre in 1/(2*scale) tile units
    const int64_t span = 2 * scale;
    int64_t best = INT64_MAX;
    BlockID best_material = self;
    for ( const auto &o : order ) {
        BlockID m;
        if ( !underlay_only_material( scene, tx + o[ 0 ], ty + o[ 1 ], m ) ) continue;
        const int64_t lo_u = int64_t( o[ 0 ] ) * span, hi_u = lo_u + span;
        const int64_t lo_v = int64_t( o[ 1 ] ) * span, hi_v = lo_v + span;
        const int64_t du = std::max( { int64_t( 0 ), lo_u - cu, cu - hi_u } );
        const int64_t dv = std::max( { int64_t( 0 ), lo_v - cv, cv - hi_v } );
        const int64_t d2 = du * du + dv * dv;
        if ( d2 < best ) {
            best = d2;
            best_material = m;
        } else if ( d2 == best && m == self ) {
            // Own material is among the tied candidates: keep it.
            best_material = self;
        }
    }
    return best_material;
}

BlockID terrain_surface( const Scene &scene, int u, int v, int level, int scale ) {
    const ScenePlane &plane = scene.planes[ level ];
    const bool floor_level = level > 0;
    const int idx = ( u / scale ) * SCENE_SIZE + v / scale;
    const int overlay_index = int( plane.overlays[ idx ] ) - 1;
    if ( overlay_index >= 0 && overlay_index < int( scene.overlay_types.size() ) ) {
        if ( subtile_uses_overlay( plane.shapes[ idx ], plane.angles[ idx ] & 3, u % scale, v % scale, scale ) ) {
            return overlay_block( scene.overlay_types[ overlay_index ], floor_level );
        }
        const int underlay_index = int( plane.underlays[ idx ] ) - 1;
        const BlockID own = underlay_block( scene, underlay_index, floor_level );
        if ( level == 0 && underlay_index >= 0 && underlay_index < int( scene.underlay_types.size() ) ) {
            return nearest_underlay_material( scene, u / scale, v / scale, u % scale, v % scale, scale, own );
        }
        return own;
    }
    const int underlay_index = int( plane.underlays[ idx ] ) - 1;
    const BlockID self = underlay_block( scene, underlay_index, floor_level );
    if ( level == 0 && underlay_index >= 0 && underlay_index < int( scene.underlay_types.size() ) ) {
        return underlay_corner_chamfer( scene, u / scale, v / scale, u % scale, v % scale, scale, self );
    }
    return self;
}

// The block just under a surface tile — grass buries into dirt, beaches and
// seabeds stay sandy, everything else repeats its own surface block.
BlockID soil_block( BlockID surface ) {
    switch ( surface ) {
    case WATER:
    case SAND:
        return SAND;
    case GRASS:
    case GRASS_PATH:
    case SNOW:
    case MUD:
        return DIRT;
    default:
        return surface;
    }
}

double corner_height( const ScenePlane &plane, int x, int y ) {
    return ( plane.height_at( x, y ) + plane.height_at( x + 1, y ) + plane.height_at( x, y + 1 ) + plane.height_at( x + 1, y + 1 ) ) / 4.0;
}

double subtile_height( const ScenePlane &plane, int u, int v, int scale ) {
    const double x = ( u + 0.5 ) / scale;
    const double y = ( v + 0.5 ) / scale;
    const int tx = std::min( int( x ), SCENE_SIZE - 1 );
    const int ty = std::min( int( y ), SCENE_SIZE - 1 );
    const double fx = std::min( x - tx, 1.0 );
    const double fy = std::min( y - ty, 1.0 );
    return plane.height_at( tx, ty ) * ( 1 - fx ) * ( 1 - fy ) + plane.height_at( tx + 1, ty ) * fx * ( 1 - fy ) +
           plane.height_at( tx, ty + 1 ) * ( 1 - fx ) * fy + plane.height_at( tx + 1, ty + 1 ) * fx * fy;
}

int warmth( int color ) {
    return color >= 0 ? ( ( color >> 16 ) & 0xff ) - ( color & 0xff ) : 0;
}

int brightness( int color ) {
    return color >= 0 ? ( ( ( color >> 16 ) & 0xff ) + ( ( color >> 8 ) & 0xff ) + ( color & 0xff ) ) / 3 : 0;
}

BlockID material_by_color( int color, int tex_color, BlockID wood, BlockID stone, BlockID sand, BlockID pale ) {
    if ( color < 0 ) return MAGENTA_WOOL;
    const int w = warmth( color ), mean = brightness( color );
    const auto rgb = rgb_parts( color );
    const int mx = std::max( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } ), mn = std::min( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } );
    const int sum = mx + mn;
    const double sat = mx == mn ? 0.0 : ( sum <= 255 ? ( mx - mn ) / double( sum ) : ( mx - mn ) / double( 510 - sum ) );
    // Saturated warm colours are varnished/golden wood (e.g. Varrock bank
    // railings), not sandstone — real sand-toned walls stay below sat 0.36.
    if ( w >= 36 && mean > 90 ) return sat >= 0.42 ? wood : sand;
    if ( w < 14 ) return stone;
    if ( tex_color >= 0 && brightness( tex_color ) >= 195 ) return pale;
    return wood;
}

// Dominant cache textures that are masonry: rough fieldstone (72, 83, 104,
// 105 — e.g. Lumbridge castle and the dry-stone field walls by the Mill Lane
// windmill) and dressed stone (96 Varrock, 265 Falador). Their shaded mean
// colour is often warm enough to read as wood, so the texture wins.
bool fieldstone_texture( int tex ) {
    return tex == 72 || tex == 83 || tex == 104 || tex == 105;
}

bool stone_texture( int tex ) {
    return fieldstone_texture( tex ) || tex == 96 || tex == 265;
}

BlockID wall_block( const std::string &name, int color, int tex, int tex_color ) {
    const std::string n = lower( name );
    if ( contains( n, "web" ) ) return WHITE_WOOL;
    if ( contains( n, "hedge" ) ) return OAK_LEAVES_PERSISTENT;
    if ( contains_any( n, { "railing", "iron", "metal", "cage" } ) ) return IRON_BARS;
    if ( contains( n, "gate" ) ) return FENCE_GATE;
    if ( contains( n, "fence" ) || contains( n, "palisade" ) ) return OAK_FENCE;
    if ( contains( n, "window" ) || contains( n, "stained glass" ) ) return GLASS_PANE;
    if ( contains( n, "sandstone" ) ) return SANDSTONE;
    if ( contains_any( n, { "cobble", "rubble", "ruin" } ) ) return contains( n, "mossy" ) ? MOSSY_COBBLESTONE : COBBLESTONE;
    if ( contains( n, "shelf" ) ) return OAK_SHELF;
    if ( contains_any( n, { "stone", "brick", "castle", "fort", "rock", "marble" } ) ) return STONE_BRICKS;
    if ( contains_any( n, { "wood", "timber", "plank", "beam", "board", "rack", "stand", "head", "wheel" } ) ) return OAK_PLANKS;
    if ( stone_texture( tex ) ) return material_by_color( color, -1, STONE_BRICKS, STONE_BRICKS, SANDSTONE, STONE_BRICKS );
    return material_by_color( color, tex_color, OAK_PLANKS, STONE_BRICKS, SANDSTONE, BIRCH_PLANKS );
}

BlockID plant_block( const std::string &name ) {
    const std::string n = lower( name );
    if ( contains( n, "waterlily" ) || n == "water lily" ) return WATERLILY;
    if ( contains( n, "flax" ) ) return CORNFLOWER;
    if ( contains( n, "flowerbed" ) ) return LARGE_BLUE_FLOWER;
    if ( contains( n, "fern" ) ) return FERN;
    if ( contains( n, "rose" ) ) return ROSE_BUSH;
    if ( contains( n, "sunflower" ) ) return SUNFLOWER;
    if ( contains( n, "flower" ) || contains( n, "lily" ) ) return GOLDEN_DANDELION;
    if ( contains( n, "cactus" ) ) return CACTUS;
    if ( contains_any( n, { "cane", "reed", "rush" } ) ) return BAMBOO;
    if ( contains_any( n, { "nettle", "thistle", "vine" } ) ) return FERN;
    if ( contains( n, "bush" ) ) return BUSH;
    return SHORT_GRASS;
}

bool greenish( int color ) {
    if ( color < 0 ) return false;
    const auto rgb = rgb_parts( color );
    const int chroma = std::max( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } ) - std::min( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } );
    // Brown roof timber often lands only a few points below red; treating
    // those earth tones as vegetation replaces mesh sheets with grass tufts.
    // Low-chroma mossy greys (recolored Varrock wall pieces et al.) likewise
    // must not read as foliage.
    return rgb[ 1 ] > rgb[ 0 ] && rgb[ 1 ] >= rgb[ 2 ] * 1.18 && rgb[ 1 ] - rgb[ 2 ] >= 10 && chroma >= 20;
}

bool earth_tone( int color ) {
    if ( color < 0 ) return false;
    const auto rgb = rgb_parts( color );
    return rgb[ 0 ] >= 45 && rgb[ 0 ] >= rgb[ 1 ] * 1.05 && rgb[ 0 ] > rgb[ 2 ] + 12 && rgb[ 1 ] > rgb[ 2 ] + 8;
}

bool vegetation_name( const std::string &name ) {
    const std::string n = lower( name );
    return contains_any( n, { "grass", "bush", "plant", "flower", "fern", "rose", "sunflower", "lily", "waterlily", "reed", "cane", "rush",
                             "vine", "nettle", "thistle", "cactus", "heather", "flax" } );
}

bool vegetation_object_id_one( int id ) {
    static constexpr int ranges[][ 2 ] = {
        {1219, 1221}, {1238, 1265}, {1272, 1275}, {2989, 2989},
        {2993, 2994}, {3698, 3701}, {4330, 4332}, {4337, 4338},
        {5079, 5081}, {5226, 5227}, {14522, 14522}, {14572, 14572},
        {14601, 14601}, {14643, 14643}, {14672, 14672}, {14702, 14702},
        {15785, 15787}, {23911, 23913}, {35355, 35355}, {39310, 39311},
    };
    for ( const auto &range : ranges ) {
        if ( id >= range[ 0 ] && id <= range[ 1 ] ) return true;
    }
    return false;
}

// The cache's upright grass/plant/vine models are reused under these
// region-specific recolored locs, usually with a null name. This is needed
// because dry grass often averages brown rather than green; the flatter leaf
// and soil-patch models are deliberately not included here.
bool vegetation_object_id( const SceneLoc &loc ) {
    return vegetation_object_id_one( loc.type_id ) || vegetation_object_id_one( loc.id );
}

// Cache model colors are packed as 6 bits hue, 3 bits saturation, and 7 bits
// lightness. Ground decoration averages are often distorted by texture
// brightening, so use the recolored mesh faces directly: pale field grass is
// low-saturation yellow-green in the mesh even when its exported average is
// gray or brown. Require a majority so moss or small colored accents do not
// turn an otherwise non-plant decoration into foliage.
bool vegetation_geometry_green( const GeometryModel *model ) {
    if ( model == nullptr || model->colors.empty() ) return false;
    int green = 0;
    for ( const int16_t packed_signed : model->colors ) {
        const uint16_t packed = static_cast<uint16_t>( packed_signed );
        const int hue = ( packed >> 10 ) & 0x3f;
        const int saturation = ( packed >> 7 ) & 0x7;
        const int lightness = packed & 0x7f;
        if ( saturation >= 2 && lightness >= 8 && hue >= 13 && hue <= 31 ) green++;
    }
    return green * 2 >= static_cast<int>( model->colors.size() );
}

// Ground decor needs a much stricter green test than anonymous scenery: the
// cache's shaded stone and wood averages often lean slightly green, while the
// real grass tufts are strongly saturated green.
bool vegetation_green( int color ) {
    if ( color < 0 ) return false;
    const auto rgb = rgb_parts( color );
    return rgb[ 1 ] >= 40 && rgb[ 1 ] >= rgb[ 0 ] * 1.12 && rgb[ 1 ] >= rgb[ 2 ] * 1.35 && rgb[ 1 ] - rgb[ 2 ] >= 18;
}

double rgb_hue( int r, int g, int b ) {
    const int mx = std::max( { r, g, b } ), mn = std::min( { r, g, b } );
    const int delta = mx - mn;
    if ( delta == 0 ) return 0.0;
    double hue;
    if ( mx == r ) hue = 60.0 * ( g - b ) / delta;
    else if ( mx == g ) hue = 120.0 + 60.0 * ( b - r ) / delta;
    else hue = 240.0 + 60.0 * ( r - g ) / delta;
    return hue < 0.0 ? hue + 360.0 : hue;
}

BlockID carpet_by_color( int color ) {
    if ( color < 0 ) return LIGHT_GRAY_CARPET;
    const auto rgb = rgb_parts( color );
    const int r = rgb[ 0 ], g = rgb[ 1 ], b = rgb[ 2 ];
    const int mx = std::max( { r, g, b } ), mn = std::min( { r, g, b } );
    const int mean = ( r + g + b ) / 3;
    if ( mx < 35 ) return BLACK_CARPET;
    if ( ( mx - mn ) * 8 < mx ) {
        if ( mx > 175 ) return WHITE_CARPET;
        if ( mx > 95 ) return LIGHT_GRAY_CARPET;
        return mx > 45 ? GRAY_CARPET : BLACK_CARPET;
    }
    const double hue = rgb_hue( r, g, b );
    if ( hue < 15.0 || hue >= 335.0 ) return RED_CARPET;
    if ( hue < 42.0 ) return mean < 135 ? BROWN_CARPET : ORANGE_CARPET;
    if ( hue < 64.0 ) return mean < 135 ? BROWN_CARPET : YELLOW_CARPET;
    if ( hue < 84.0 ) return LIME_CARPET;
    if ( hue < 160.0 ) return GREEN_CARPET;
    if ( hue < 195.0 ) return CYAN_CARPET;
    if ( hue < 245.0 ) return mean > 150 ? LIGHT_BLUE_CARPET : BLUE_CARPET;
    if ( hue < 285.0 ) return PURPLE_CARPET;
    if ( hue < 325.0 ) return MAGENTA_CARPET;
    return mean > 135 ? PINK_CARPET : RED_CARPET;
}

// Runtime-registered bridge content: a low non-colliding pebble patch for
// 2009scape object 3149 ("Some small stones."). It intentionally uses the
// external-content range rather than spending a persistent vanilla block id.
BlockID small_stones_block() {
    static const BlockID id = [] {
        ExternalBlockSpec spec;
        spec.key = "2009scape:small_stones";
        spec.name = "RS_SMALL_STONES";
        for ( TextureID &texture : spec.textures ) texture = TEX_COBBLESTONE;
        spec.icon_texture = TEX_COBBLESTONE;
        spec.scale = { 10, 3, 10 };
        spec.offset = { 3, 0, 3 };
        spec.tex_offset = { -3, 0, -3 };
        std::string err;
        const BlockID registered = external_block_register( spec, &err );
        if ( registered == LAST_BLOCK_ID ) {
            pr_debug( "2009scape small-stones block registration failed: %s", err.c_str() );
            return LIGHT_GRAY_CARPET;
        }
        return registered;
    }();
    return id;
}

BlockID register_scatter_block( const char *key, const char *name, unsigned char custom_shape, TextureID texture = TEX_GRAVEL ) {
    ExternalBlockSpec spec;
    spec.key = key;
    spec.name = name;
    for ( TextureID &face_texture : spec.textures ) face_texture = texture;
    spec.icon_texture = texture;
    // The custom shape supplies the rendered boxes. Keep the fallback box
    // non-full so chunk meshing never merges these cells into one cuboid run.
    spec.scale = { 1, 1, 1 };
    spec.custom_shape = custom_shape;
    std::string err;
    const BlockID registered = external_block_register( spec, &err );
    if ( registered == LAST_BLOCK_ID ) {
        pr_debug( "2009scape %s block registration failed: %s", name, err.c_str() );
        return BROWN_CARPET;
    }
    return registered;
}

BlockID small_pebbles_block() {
    static const BlockID id = register_scatter_block( "2009scape:small_pebbles", "RS_SMALL_PEBBLES", BLOCK_CUSTOM_SHAPE_SMALL_PEBBLES );
    return id;
}

BlockID stone_shards_block() {
    static const BlockID id = register_scatter_block( "2009scape:stone_shards", "RS_STONE_SHARDS", BLOCK_CUSTOM_SHAPE_STONE_SHARDS );
    return id;
}

BlockID debris_scatter_block() {
    static const BlockID id = register_scatter_block( "2009scape:debris_scatter", "RS_DEBRIS_SCATTER", BLOCK_CUSTOM_SHAPE_DEBRIS_SCATTER );
    return id;
}

BlockID leaf_litter_block() {
    static const BlockID id = register_scatter_block( "2009scape:leaf_litter", "RS_LEAF_LITTER", BLOCK_CUSTOM_SHAPE_LEAF_LITTER, TEX_LEAF_LITTER );
    return id;
}

BlockID wood_debris_block() {
    static const BlockID id = register_scatter_block( "2009scape:wood_debris", "RS_WOOD_DEBRIS", BLOCK_CUSTOM_SHAPE_WOOD_DEBRIS, TEX_PLANKS_SPRUCE );
    return id;
}

BlockID slab_variant( BlockID block );

// RS collision: a loc blocks walking iff blockwalk != 0 and (shape != 22 or
// blockwalk == 1). Unknown (-1, no WALK section) keeps the legacy carpet path.
bool loc_blocks_walk( const SceneLoc &loc ) {
    return loc.blockwalk > 0 && ( loc.shape != 22 || loc.blockwalk == 1 );
}

bool loc_object_in( const SceneLoc &loc, std::initializer_list<int> ids ) {
    return std::any_of( ids.begin(), ids.end(), [ & ]( int id ) { return loc.id == id || loc.type_id == id; } );
}

// Ground stones become floor-mounted buttons: object 3149 ("Some small
// stones.") plus the pebble and shard clutter sets.
bool stone_button_loc( const SceneLoc &loc ) {
    return loc_object_in( loc, { 3149 } ) ||
           loc_object_in( loc, { 185, 336, 3614, 3949, 4343, 5520, 23100, 24230 } ) ||
           loc_object_in( loc, { 186, 3615, 3948, 3950, 4342, 4344, 5519, 5521, 23099, 23101, 24229, 24231 } );
}

BlockID stone_button_block( int color ) {
    return color >= 0 && brightness( color ) < 60 ? POLISHED_BLACKSTONE_BUTTON : STONE_BUTTON;
}

BlockID ground_decor_block_impl( const SceneLoc &loc, const GeometryModel *model, bool walk_surface ) {
    // High-frequency cache ground clutter. Several object ids reuse the same
    // low-poly stone/leaf/wood meshes with different recolors; keeping the map
    // in object-id space avoids rekeying the binary scene format for this
    // dynamic-shape slice.
    if ( stone_button_loc( loc ) ) return stone_button_block( loc.color );
    if ( loc_object_in( loc, { 24246 } ) ) return debris_scatter_block();
    if ( loc_object_in( loc, { 24325, 24326, 24327, 24330, 24331, 24332 } ) ) return leaf_litter_block();
    if ( loc_object_in( loc, { 770, 5601, 23720, 23721, 31123, 31124, 37127, 38425, 38426 } ) ) return wood_debris_block();
    const double height_tiles = ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0;
    const bool flat = height_tiles <= 0.25;
    const bool sparse = loc.fill < 0 || loc.fill < 50;
    const bool upright_or_sparse = !flat || sparse;
    if ( vegetation_name( loc.name ) || vegetation_object_id( loc ) ||
         ( upright_or_sparse && ( vegetation_green( loc.color ) || vegetation_geometry_green( model ) ) ) ) return plant_block( loc.name );
    if ( flat ) {
        if ( loc_blocks_walk( loc ) || walk_surface ) {
            if ( contains( lower( loc.name ), "trapdoor" ) ) return TRAPDOOR;
            return loc.color < 0 ? COBBLESTONE_SLAB
                               : slab_variant( material_by_color( loc.color, loc.tex_color, OAK_PLANKS, COBBLESTONE, SANDSTONE, BIRCH_PLANKS ) );
        }
        if ( earth_tone( loc.color ) ) return BROWN_CARPET;
        return carpet_by_color( loc.color );
    }
    if ( loc.color < 0 ) return COBBLESTONE;
    return material_by_color( loc.color, loc.tex_color, OAK_PLANKS, COBBLESTONE, SANDSTONE, BIRCH_PLANKS );
}

bool bluish( int color ) {
    if ( color < 0 ) return false;
    const auto rgb = rgb_parts( color );
    const int high = std::max( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } ), low = std::min( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } );
    return high - low >= 18 && rgb[ 2 ] >= rgb[ 0 ] * 1.08 && rgb[ 2 ] >= rgb[ 1 ] * 0.95;
}

std::array<double, 3> loc_tile_dims( const SceneLoc &loc ) {
    return { ( loc.max_bounds[ 0 ] - loc.min_bounds[ 0 ] ) / 128.0, ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0, ( loc.max_bounds[ 2 ] - loc.min_bounds[ 2 ] ) / 128.0 };
}

std::string classify_voxel_loc_impl( const SceneLoc &loc ) {
    static const std::unordered_map<int, const char *> overrides = {
        { 21785, "furniture" }, { 34796, "rock" }, { 38665, "decor" }, { 2634, "decor" }, { 12564, "decor" }, { 3149, "ground_decor" },
        { 16940, "wall" }, { 16943, "wall" }, { 3111, "post" }, { 3112, "post" }, { 3113, "post" }, { 3114, "post" },
        { 38815, "hole" }, { 30073, "pillar" }, { 35402, "rock" }, { 35403, "rock" }, { 35404, "rock" },
        { 35405, "rock" }, { 35406, "rock" }, { 35407, "rock" },
    };
    auto override_it = overrides.find( loc.type_id );
    if ( override_it == overrides.end() ) override_it = overrides.find( loc.id );
    if ( override_it != overrides.end() ) return override_it->second;

    const std::vector<std::string> ops = lower_options( loc );
    const std::string kind = classify_loc_base( loc.name, loc.shape, ops );
    const bool anonymous = lower( loc.name ) == "null" || loc.name.empty();
    if ( !anonymous || ( loc.shape != 10 && loc.shape != 11 ) || kind != "generic" ) return kind;
    const auto dims = loc_tile_dims( loc );
    const double horizontal = std::max( dims[ 0 ], dims[ 2 ] );
    const double narrow = std::min( dims[ 0 ], dims[ 2 ] );
    if ( greenish( loc.color ) ) return dims[ 1 ] >= 1.35 ? "tree" : "plant";
    if ( bluish( loc.color ) || bluish( loc.tex_color ) ) return "water_feature";
    if ( dims[ 1 ] <= 0.12 ) return "ground_decor";
    if ( dims[ 1 ] >= 1.15 ) {
        // The binary scene record carries renderer bounds rather than the object
        // config footprint. A mesh filling most of a multi-tile square is the
        // same evidence the bake uses its exact size field for here.
        const bool multi_tile_footprint = dims[ 0 ] >= 1.5 && dims[ 2 ] >= 1.5;
        if ( narrow <= 0.48 || horizontal / std::max( narrow, 0.01 ) >= 2.4 || multi_tile_footprint ) return "wall";
        return "pillar";
    }
    if ( narrow <= 0.06 && horizontal >= 2.0 ) return "wall";
    if ( dims[ 1 ] <= 1.3 && horizontal <= 3.2 ) return "decor";
    return kind;
}

std::pair<BlockID, BlockID> tree_blocks( const std::string &name ) {
    const std::string n = lower( name );
    if ( contains( n, "argento" ) ) return { STRIPPED_SPRUCE_LOG, AIR };
    if ( contains_any( n, { "dead", "burnt", "hollow" } ) ) return { STRIPPED_SPRUCE_LOG, AIR };
    if ( contains_any( n, { "pine", "evergreen", "spruce", "arctic", "polar" } ) ) return { SPRUCE_LOG, SPRUCE_LEAVES_PERSISTENT };
    if ( contains( n, "maple" ) ) return { BIRCH_LOG, BIRCH_LEAVES_PERSISTENT };
    if ( contains( n, "willow" ) ) return { JUNGLE_LOG, JUNGLE_LEAVES_PERSISTENT };
    if ( contains( n, "yew" ) || contains( n, "magic" ) ) return { DARK_OAK_LOG, DARK_OAK_LEAVES_PERSISTENT };
    if ( contains_any( n, { "teak", "mahogany", "jungle", "tropical" } ) ) return { JUNGLE_LOG, JUNGLE_LEAVES_PERSISTENT };
    if ( contains( n, "acacia" ) ) return { ACACIA_LOG, ACACIA_LEAVES_PERSISTENT };
    return { OAK_LOG, OAK_LEAVES_PERSISTENT };
}

BlockID resource_block( int object_id ) {
    // Exact 2009scape SkillingResource object ids, generated from
    // tools/repgame_skilling_resources.json in the exporter checkout.
    static const std::pair<int, BlockID> resources[] = {
        {2090, COPPER_ORE}, {2091, COPPER_ORE}, {2092, IRON_ORE}, {2093, IRON_ORE},
        {2094, COPPER_ORE}, {2095, COPPER_ORE}, {2096, COAL_ORE}, {2097, COAL_ORE},
        {2098, GOLD_ORE}, {2099, GOLD_ORE}, {2100, IRON_ORE}, {2101, IRON_ORE},
        {2102, LAPIS_ORE}, {2103, LAPIS_ORE}, {2104, EMERALD_ORE}, {2105, EMERALD_ORE},
        {2106, DIAMOND_ORE}, {2107, DIAMOND_ORE}, {2108, CLAY}, {2109, CLAY},
        {2491, PRISMARINE}, {2609, GOLD_ORE}, {2610, GOLD_ORE}, {2611, GOLD_ORE},
        {3042, COPPER_ORE}, {3043, COPPER_ORE}, {4027, CALCITE}, {4028, CALCITE},
        {4029, CALCITE}, {4030, CALCITE}, {4676, COAL_ORE}, {4976, COPPER_ORE},
        {4977, COPPER_ORE}, {4978, COPPER_ORE}, {4979, COPPER_ORE}, {4980, COPPER_ORE},
        {4981, COPPER_ORE}, {4982, IRON_ORE}, {4983, IRON_ORE}, {4984, IRON_ORE},
        {4985, COAL_ORE}, {4986, COAL_ORE}, {4987, COAL_ORE}, {4988, LAPIS_ORE},
        {4989, LAPIS_ORE}, {4990, LAPIS_ORE}, {4991, EMERALD_ORE}, {4992, EMERALD_ORE},
        {4993, EMERALD_ORE}, {6669, PRISMARINE}, {6670, PRISMARINE}, {6671, PRISMARINE},
        {6943, IRON_ORE}, {6944, IRON_ORE}, {6945, IRON_ORE}, {6946, IRON_ORE},
        {9708, COPPER_ORE}, {9709, COPPER_ORE}, {9710, COPPER_ORE}, {9711, CLAY},
        {9712, CLAY}, {9713, CLAY}, {9714, IRON_ORE}, {9715, IRON_ORE},
        {9716, IRON_ORE}, {9717, IRON_ORE}, {9718, IRON_ORE}, {9719, IRON_ORE},
        {9720, GOLD_ORE}, {9721, GOLD_ORE}, {9722, GOLD_ORE}, {10946, SANDSTONE},
        {10947, GRANITE}, {10948, COAL_ORE}, {10949, CLAY}, {11183, GOLD_ORE},
        {11184, GOLD_ORE}, {11185, GOLD_ORE}, {11186, IRON_ORE}, {11187, IRON_ORE},
        {11188, IRON_ORE}, {11189, CLAY}, {11190, CLAY}, {11191, CLAY},
        {11930, COAL_ORE}, {11931, COAL_ORE}, {11932, COAL_ORE}, {11933, COPPER_ORE},
        {11934, COPPER_ORE}, {11935, COPPER_ORE}, {11936, COPPER_ORE}, {11937, COPPER_ORE},
        {11938, COPPER_ORE}, {11939, EMERALD_ORE}, {11940, EMERALD_ORE}, {11941, EMERALD_ORE},
        {11942, LAPIS_ORE}, {11943, LAPIS_ORE}, {11944, LAPIS_ORE}, {11945, LAPIS_ORE},
        {11946, LAPIS_ORE}, {11947, LAPIS_ORE}, {11948, IRON_ORE}, {11949, IRON_ORE},
        {11950, IRON_ORE}, {11951, GOLD_ORE}, {11952, GOLD_ORE}, {11953, GOLD_ORE},
        {11954, IRON_ORE}, {11955, IRON_ORE}, {11956, IRON_ORE}, {11957, COPPER_ORE},
        {11958, COPPER_ORE}, {11959, COPPER_ORE}, {11960, COPPER_ORE}, {11961, COPPER_ORE},
        {11962, COPPER_ORE}, {11963, COAL_ORE}, {11964, COAL_ORE}, {11965, COAL_ORE},
        {12746, COPPER_ORE}, {12941, CLAY}, {12942, CLAY}, {12943, CLAY},
        {14850, COAL_ORE}, {14851, COAL_ORE}, {14852, COAL_ORE}, {14853, LAPIS_ORE},
        {14854, LAPIS_ORE}, {14855, LAPIS_ORE}, {14856, IRON_ORE}, {14857, IRON_ORE},
        {14858, IRON_ORE}, {14859, DIAMOND_ORE}, {14860, DIAMOND_ORE}, {14861, DIAMOND_ORE},
        {14862, EMERALD_ORE}, {14863, EMERALD_ORE}, {14864, EMERALD_ORE}, {14900, IRON_ORE},
        {14901, IRON_ORE}, {14902, COPPER_ORE}, {14903, COPPER_ORE}, {14904, CLAY},
        {14905, CLAY}, {14906, COPPER_ORE}, {14907, COPPER_ORE}, {14913, IRON_ORE},
        {14914, IRON_ORE}, {15246, COAL_ORE}, {15247, COAL_ORE}, {15248, COAL_ORE},
        {15503, CLAY}, {15504, CLAY}, {15505, CLAY}, {15576, GOLD_ORE},
        {15577, GOLD_ORE}, {15578, GOLD_ORE}, {15579, IRON_ORE}, {15580, IRON_ORE},
        {15581, IRON_ORE}, {16687, LAPIS_ORE}, {16998, IRON_ORE}, {16999, IRON_ORE},
        {17000, IRON_ORE}, {17001, GOLD_ORE}, {17002, GOLD_ORE}, {17003, GOLD_ORE},
        {17007, IRON_ORE}, {17008, IRON_ORE}, {17009, IRON_ORE}, {17385, IRON_ORE},
        {17386, IRON_ORE}, {17387, IRON_ORE}, {18991, COPPER_ORE}, {18992, COPPER_ORE},
        {18993, COPPER_ORE}, {18994, COPPER_ORE}, {18995, COPPER_ORE}, {18996, COPPER_ORE},
        {18997, COAL_ORE}, {18998, COAL_ORE}, {18999, COAL_ORE}, {19000, IRON_ORE},
        {19001, IRON_ORE}, {19002, IRON_ORE}, {19006, COPPER_ORE}, {19007, COPPER_ORE},
        {19008, COPPER_ORE}, {19012, LAPIS_ORE}, {19013, LAPIS_ORE}, {19014, LAPIS_ORE},
        {19018, EMERALD_ORE}, {19019, EMERALD_ORE}, {19020, EMERALD_ORE}, {19024, COPPER_ORE},
        {19025, COPPER_ORE}, {19026, COPPER_ORE}, {20408, COPPER_ORE}, {20409, CLAY},
        {20410, COAL_ORE}, {20411, COAL_ORE}, {20412, COAL_ORE}, {20413, COAL_ORE},
        {20414, EMERALD_ORE}, {20415, EMERALD_ORE}, {20416, EMERALD_ORE}, {20417, EMERALD_ORE},
        {20418, LAPIS_ORE}, {20419, LAPIS_ORE}, {20420, LAPIS_ORE}, {20421, LAPIS_ORE},
        {20422, IRON_ORE}, {20423, IRON_ORE}, {20424, IRON_ORE}, {20425, IRON_ORE},
        {20446, COPPER_ORE}, {20447, COPPER_ORE}, {20448, COPPER_ORE}, {20449, CLAY},
        {20450, CLAY}, {20451, COPPER_ORE}, {21275, EMERALD_ORE}, {21276, EMERALD_ORE},
        {21277, EMERALD_ORE}, {21278, LAPIS_ORE}, {21279, LAPIS_ORE}, {21280, LAPIS_ORE},
        {21281, IRON_ORE}, {21282, IRON_ORE}, {21283, IRON_ORE}, {21284, COPPER_ORE},
        {21285, COPPER_ORE}, {21286, COPPER_ORE}, {21287, COAL_ORE}, {21288, COAL_ORE},
        {21289, COAL_ORE}, {21290, GOLD_ORE}, {21291, GOLD_ORE}, {21292, GOLD_ORE},
        {21293, COPPER_ORE}, {21294, COPPER_ORE}, {21295, COPPER_ORE}, {23563, COAL_ORE},
        {23564, COAL_ORE}, {23565, COAL_ORE}, {23566, EMERALD_ORE}, {23567, EMERALD_ORE},
        {23568, EMERALD_ORE}, {25368, LAPIS_ORE}, {25369, LAPIS_ORE}, {25370, LAPIS_ORE},
        {29215, COAL_ORE}, {29216, COAL_ORE}, {29217, COAL_ORE}, {29221, IRON_ORE},
        {29222, IRON_ORE}, {29223, IRON_ORE}, {29224, IRON_ORE}, {29225, IRON_ORE},
        {29226, IRON_ORE}, {29227, COPPER_ORE}, {29228, COPPER_ORE}, {29229, COPPER_ORE},
        {29230, COPPER_ORE}, {29231, COPPER_ORE}, {29232, COPPER_ORE}, {29233, EMERALD_ORE},
        {29234, EMERALD_ORE}, {29235, EMERALD_ORE}, {29236, LAPIS_ORE}, {29237, LAPIS_ORE},
        {29238, LAPIS_ORE}, {29746, REDSTONE_ORE}, {31062, CLAY}, {31063, CLAY},
        {31064, CLAY}, {31065, GOLD_ORE}, {31066, GOLD_ORE}, {31067, GOLD_ORE},
        {31068, COAL_ORE}, {31069, COAL_ORE}, {31070, COAL_ORE}, {31071, IRON_ORE},
        {31072, IRON_ORE}, {31073, IRON_ORE}, {31074, IRON_ORE}, {31075, IRON_ORE},
        {31076, IRON_ORE}, {31077, COPPER_ORE}, {31078, COPPER_ORE}, {31079, COPPER_ORE},
        {31080, COPPER_ORE}, {31081, COPPER_ORE}, {31082, COPPER_ORE}, {31083, EMERALD_ORE},
        {31084, EMERALD_ORE}, {31085, EMERALD_ORE}, {31086, LAPIS_ORE}, {31087, LAPIS_ORE},
        {31088, LAPIS_ORE}, {31167, COAL_ORE}, {31168, COAL_ORE}, {31169, COAL_ORE},
        {31170, LAPIS_ORE}, {31171, LAPIS_ORE}, {31172, LAPIS_ORE}, {31173, EMERALD_ORE},
        {31174, EMERALD_ORE}, {31175, EMERALD_ORE}, {32426, COAL_ORE}, {32427, COAL_ORE},
        {32428, COAL_ORE}, {32429, CLAY}, {32430, CLAY}, {32431, CLAY},
        {32432, GOLD_ORE}, {32433, GOLD_ORE}, {32434, GOLD_ORE}, {32435, EMERALD_ORE},
        {32436, EMERALD_ORE}, {32437, EMERALD_ORE}, {32438, LAPIS_ORE}, {32439, LAPIS_ORE},
        {32440, LAPIS_ORE}, {32441, IRON_ORE}, {32442, IRON_ORE}, {32443, IRON_ORE},
        {32444, IRON_ORE}, {32445, IRON_ORE}, {32446, IRON_ORE}, {32449, COAL_ORE},
        {32450, COAL_ORE}, {32451, IRON_ORE}, {32452, IRON_ORE}, {33078, DIAMOND_ORE},
        {33079, DIAMOND_ORE}, {33220, LAPIS_ORE}, {33221, LAPIS_ORE}, {37208, DIAMOND_ORE},
        {37304, IRON_ORE}, {37305, IRON_ORE}, {37306, IRON_ORE}, {37307, IRON_ORE},
        {37308, IRON_ORE}, {37309, IRON_ORE}, {37310, GOLD_ORE}, {37311, GOLD_ORE},
        {37312, GOLD_ORE}, {37465, DIAMOND_ORE}, {37466, DIAMOND_ORE}, {37467, DIAMOND_ORE},
        {37468, EMERALD_ORE}, {37469, EMERALD_ORE}, {37470, EMERALD_ORE}, {37471, GOLD_ORE},
        {37472, GOLD_ORE}, {37473, GOLD_ORE}, {37637, COPPER_ORE}, {37638, COPPER_ORE},
        {37642, COPPER_ORE}, {37643, COPPER_ORE}, {37644, COPPER_ORE}, {37645, COPPER_ORE},
        {37646, COPPER_ORE}, {37647, COPPER_ORE}, {37670, IRON_ORE}, {37685, COPPER_ORE},
        {37686, COPPER_ORE}, {37687, COPPER_ORE}, {37688, COPPER_ORE}, {37689, EMERALD_ORE},
        {37690, EMERALD_ORE}, {37691, EMERALD_ORE}, {37692, LAPIS_ORE}, {37693, LAPIS_ORE},
        {37694, LAPIS_ORE}, {37695, DIAMOND_ORE}, {37696, DIAMOND_ORE}, {37697, COAL_ORE},
        {37698, COAL_ORE}, {37699, COAL_ORE}, {42033, GOLD_ORE}, {42034, IRON_ORE},
        {42035, COAL_ORE}, {42036, LAPIS_ORE}, {42037, EMERALD_ORE},
    };
    for ( const auto &resource : resources ) {
        if ( resource.first == object_id ) return resource.second;
    }
    return AIR;
}

// Colour-driven material for natural, non-resource rocks (anonymous scenery
// forced to kind "rock"): grey stays cobblestone, warm tones pick the closest
// vanilla rock block.
BlockID natural_rock_block( int color ) {
    if ( color < 0 || warmth( color ) < 14 ) return COBBLESTONE;      // grey rock stays cobblestone
    const auto rgb = rgb_parts( color );
    const double hue = rgb_hue( rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] );
    const int mean = brightness( color );
    if ( hue < 22.0 || hue >= 340.0 ) return GRANITE;                 // reddish
    if ( mean >= 140 ) return SANDSTONE;                            // pale desert rock
    if ( mean < 60 ) return BROWN_TERRACOTTA;                       // dark brown
    return DRIPSTONE_BLOCK;                                         // khaki/tan (Shantay rocks)
}

BlockID ore_block( const SceneLoc &loc ) {
    BlockID exact = resource_block( loc.id );
    if ( exact == AIR ) exact = resource_block( loc.type_id );
    if ( exact != AIR ) return exact;
    const std::string n = lower( loc.name );
    static const std::pair<const char *, BlockID> ore_blocks[] = {
        { "coal", COAL_ORE }, { "copper", COPPER_ORE }, { "tin", COPPER_ORE }, { "iron", IRON_ORE },
        { "silver", IRON_ORE }, { "gold", GOLD_ORE }, { "mithril", LAPIS_ORE }, { "adamant", EMERALD_ORE },
        { "runite", DIAMOND_ORE }, { "clay", CLAY }, { "sandstone", SANDSTONE }, { "granite", GRANITE },
        { "limestone", CALCITE }, { "marble", CALCITE }, { "essence", PRISMARINE }, { "blurite", LAPIS_ORE },
        { "elemental", REDSTONE_ORE },
    };
    for ( const auto &ore : ore_blocks ) {
        if ( has_token( n, ore.first ) ) return ore.second;
    }
    const std::vector<std::string> ops = lower_options( loc );
    const bool assume_natural = n == "null" || n.empty() || !option_in( ops, { "mine" } );
    if ( assume_natural || contains_any( n, { "boulder", "rockslide", "stone", "stones" } ) || n == "rock" || n == "rocks" ) return natural_rock_block( loc.color );
    return MAGENTA_WOOL;
}

BlockID decor_block( const SceneLoc &loc ) {
    const std::string n = lower( loc.name );
    if ( contains( n, "sulphur" ) ) return YELLOW_WOOL;
    if ( contains( n, "ice chunks" ) || contains( n, "ice cube" ) ) return ICE;
    if ( contains( n, "crystal" ) ) return GLASS;
    if ( contains_any( n, { "twigs", "sticks", "branch", "driftwood", "log raft", "wreck", "beehive" } ) ) return OAK_PLANKS;
    if ( contains( n, "brick" ) ) return BRICK_BLOCK;
    if ( contains( n, "earth mound" ) || contains( n, "sand pit" ) ) return contains( n, "earth" ) ? DIRT : SAND;
    if ( contains_any( n, { "rotting", "plank", "wood", "log", "unlit beacon" } ) ) return contains( n, "rotting" ) || contains( n, "beacon" ) ? DARK_OAK_PLANKS : OAK_PLANKS;
    if ( contains( n, "portal" ) ) return PURPLE_WOOL;
    if ( contains( n, "orb" ) || contains( n, "crystal ball" ) ) return GLASS;
    if ( contains( n, "newspaper" ) ) return LIGHT_GRAY_CARPET;
    return material_by_color( loc.color, loc.tex_color, OAK_PLANKS, COBBLESTONE, SANDSTONE, OAK_PLANKS );
}

BlockID slab_variant( BlockID block ) {
    switch ( block ) {
    case OAK_PLANKS: return OAK_SLAB;
    case BIRCH_PLANKS: return BIRCH_SLAB;
    case SPRUCE_PLANKS: return SPRUCE_SLAB;
    case DARK_OAK_PLANKS: return DARK_OAK_SLAB;
    case STONE_BRICKS: return STONE_BRICK_SLAB;
    case SANDSTONE: return SANDSTONE_SLAB;
    case COBBLESTONE: return COBBLESTONE_SLAB;
    case COBBLED_DEEPSLATE: return COBBLED_DEEPSLATE_SLAB;
    case DEEPSLATE_BRICKS: return DEEPSLATE_BRICK_SLAB;
    case BRICK_BLOCK: return BRICK_SLAB;
    case STONE: return STONE_SLAB;
    case RED_WOOL: return RED_WOOL_SLAB;
    case WHITE_WOOL: return WHITE_WOOL_SLAB;
    default: return block;
    }
}

BlockID stair_variant( BlockID block ) {
    switch ( block ) {
    case OAK_PLANKS:
    case OAK_SLAB: return OAK_STAIRS;
    case BIRCH_PLANKS:
    case BIRCH_SLAB: return BIRCH_STAIRS;
    case SPRUCE_PLANKS:
    case SPRUCE_SLAB: return SPRUCE_STAIRS;
    case DARK_OAK_PLANKS:
    case DARK_OAK_SLAB: return DARK_OAK_STAIRS;
    case STONE_BRICKS:
    case STONE_BRICK_SLAB: return STONE_BRICK_STAIRS;
    case COBBLED_DEEPSLATE:
    case COBBLED_DEEPSLATE_SLAB: return COBBLED_DEEPSLATE_STAIRS;
    case DEEPSLATE_BRICKS:
    case DEEPSLATE_BRICK_SLAB: return DEEPSLATE_BRICK_STAIRS;
    case SANDSTONE:
    case SANDSTONE_SLAB: return SANDSTONE_STAIRS;
    // No plain cobblestone stairs exist; plain stone is the closest look.
    case COBBLESTONE:
    case COBBLESTONE_SLAB:
    case STONE:
    case STONE_SLAB: return STONE_STAIRS;
    case BRICK_BLOCK:
    case BRICK_SLAB: return BRICK_STAIRS;
    case RED_WOOL:
    case RED_WOOL_SLAB: return RED_WOOL_STAIRS;
    case WHITE_WOOL:
    case WHITE_WOOL_SLAB: return WHITE_WOOL_STAIRS;
    case MAGENTA_WOOL:
    case MAGENTA_WOOL_SLAB: return MAGENTA_WOOL_STAIRS;
    default: return block;
    }
}

BlockID roof_fill_block( BlockID block ) {
    switch ( block ) {
    case OAK_SLAB: case OAK_STAIRS: return OAK_PLANKS;
    case BIRCH_SLAB: case BIRCH_STAIRS: return BIRCH_PLANKS;
    case SPRUCE_SLAB: case SPRUCE_STAIRS: return SPRUCE_PLANKS;
    case DARK_OAK_SLAB: case DARK_OAK_STAIRS: return DARK_OAK_PLANKS;
    case STONE_BRICK_SLAB: case STONE_BRICK_STAIRS: return STONE_BRICKS;
    case COBBLED_DEEPSLATE_SLAB: case COBBLED_DEEPSLATE_STAIRS: return COBBLED_DEEPSLATE;
    case DEEPSLATE_BRICK_SLAB: case DEEPSLATE_BRICK_STAIRS: return DEEPSLATE_BRICKS;
    case SANDSTONE_SLAB: case SANDSTONE_STAIRS: return SANDSTONE;
    case COBBLESTONE_SLAB: case STONE_SLAB: case STONE_STAIRS: return COBBLESTONE;
    case BRICK_SLAB: case BRICK_STAIRS: return BRICK_BLOCK;
    case RED_WOOL_SLAB: case RED_WOOL_STAIRS: return RED_WOOL;
    case WHITE_WOOL_SLAB: case WHITE_WOOL_STAIRS: return WHITE_WOOL;
    case MAGENTA_WOOL_SLAB: case MAGENTA_WOOL_STAIRS: return MAGENTA_WOOL;
    default: return block;
    }
}

// An eave often overhangs a recessed upper wall or parapet, leaving an open
// band between the wall top and the roof's underside through which you can
// see sky — the source data only fills it with scattered decor pieces.
// Complete the band: under each column's lowest roof cell, fill down to the
// column's own structure with the roof's solid material — a fascia that
// reads as a jettied upper wall. Capped at a few cells so canopies on posts
// and free-floating overhangs stay open.
void eave_soffit_fill( EntryMap &entries, const EntryMap &roof_entries, const EntryMap &dyn_entries ) {
    std::unordered_map<int64_t, std::vector<int>> columns;
    for ( const auto &pair : entries )
        columns[ ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z ) ].push_back( pair.first.y );
    std::unordered_map<int64_t, std::pair<int, BlockID>> roof_lo;
    for ( const auto &pair : roof_entries ) {
        const int64_t ck = ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z );
        auto it = roof_lo.find( ck );
        if ( it == roof_lo.end() || pair.first.y < it->second.first ) roof_lo[ ck ] = { pair.first.y, pair.second.state.id };
    }
    for ( const auto &col : roof_lo ) {
        const int lo_y = col.second.first;
        int below = INT32_MIN;
        const auto cit = columns.find( col.first );
        if ( cit != columns.end() )
            for ( const int y : cit->second )
                if ( y < lo_y ) below = std::max( below, y );
        if ( below == INT32_MIN ) continue;
        const int gap = lo_y - below - 1;
        if ( gap < 1 || gap > 5 ) continue;
        const int x = int( int32_t( uint32_t( col.first >> 32 ) ) );
        const int z = int( int32_t( uint32_t( col.first ) ) );
        const BlockID fill = roof_fill_block( col.second.second );
        for ( int y = below + 1; y < lo_y; y++ )
            if ( dyn_entries.find( PosKey{ x, y, z } ) == dyn_entries.end() ) put_entry( entries, x, y, z, fill );
    }
}

int rs_object_yaw( const SceneLoc &loc, int base_yaw = 1 ) {
    return ( base_yaw - loc.rotation ) & 3;
}

int entry_rotation( const SceneLoc &loc, BlockID block ) {
    if ( block == FENCE_GATE || block == WOODEN_DOOR || block == WOODEN_DOOR_UPPER || block == STANDING_SIGN ) return rs_object_yaw( loc );
    if ( block == OAK_STAIRS || block == STONE_STAIRS || block == SANDSTONE_STAIRS || block == BIRCH_STAIRS ||
            block == SPRUCE_STAIRS || block == DARK_OAK_STAIRS || block == COBBLED_DEEPSLATE_STAIRS || block == DEEPSLATE_BRICK_STAIRS ) return rs_object_yaw( loc, 2 );
    if ( block == LADDER || block == CHEST || block == FURNACE || block == LIT_FURNACE ) return rs_object_yaw( loc );
    return 0;
}

std::array<int, 4> bbox_scene_tiles( const SceneLoc &loc, int scale ) {
    const int min_x = int( floor( loc.min_bounds[ 0 ] / 128.0 * scale ) );
    const int max_x = int( floor( loc.max_bounds[ 0 ] / 128.0 * scale ) );
    const int min_y = int( floor( ( -loc.max_bounds[ 2 ] ) / 128.0 * scale ) );
    const int max_y = int( floor( ( -loc.min_bounds[ 2 ] ) / 128.0 * scale ) );
    return { min_x, min_y, max_x, max_y };
}

std::array<int, 4> upright_door_footprint( const SceneLoc &loc, int scale, std::array<int, 4> bbox ) {
    auto &[ sx0, sy0, sx1, sy1 ] = bbox;
    const double span_x = double( loc.max_bounds[ 0 ] ) - loc.min_bounds[ 0 ];
    const double span_z = double( loc.max_bounds[ 2 ] ) - loc.min_bounds[ 2 ];
    if ( span_x == span_z && ( sx0 == sx1 || sy0 == sy1 ) ) return bbox;
    if ( span_z > span_x || ( span_z == span_x && ( rs_object_yaw( loc ) & 1 ) != 0 ) ) {
        const double mid_x = ( double( loc.min_bounds[ 0 ] ) + loc.max_bounds[ 0 ] ) * 0.5;
        sx0 = sx1 = std::clamp( int( floor( mid_x / 128.0 * scale ) ), sx0, sx1 );
    } else {
        const double mid_y = -( double( loc.min_bounds[ 2 ] ) + loc.max_bounds[ 2 ] ) * 0.5;
        sy0 = sy1 = std::clamp( int( floor( mid_y / 128.0 * scale ) ), sy0, sy1 );
    }
    return bbox;
}

bool zero_height_centrepiece( const SceneLoc &loc ) {
    if ( contains( lower( loc.name ), "waterlily" ) ) return false;
    // Ground-plane decals are terrain detail, but flat sheets on upper floors
    // are real geometry (notably roof caps) and must survive voxelization.
    if ( loc.level > 0 ) return false;
    return ( loc.shape == 10 || loc.shape == 11 ) && loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] <= 8;
}

std::vector<std::array<int, 3>> voxel_branch_cells( int x0, int z0, int y0, int x1, int z1, int y1, bool x_first ) {
    const int mid_x = x0 + round_half_even( ( x1 - x0 ) * 0.55 );
    const int mid_z = z0 + round_half_even( ( z1 - z0 ) * 0.55 );
    const int mid_y = y0 + int( ceil( ( y1 - y0 ) * 0.45 ) );
    std::vector<std::array<int, 3>> path{ { x0, z0, y0 } };
    auto add = [&path]( int x, int z, int y ) {
        if ( path.back() != std::array<int, 3>{ x, z, y } ) path.push_back( { x, z, y } );
    };
    auto horizontal = [&]( int target_x, int target_z, int y, bool x_then_z ) {
        int x = path.back()[ 0 ], z = path.back()[ 1 ];
        for ( int axis_pass = 0; axis_pass < 2; axis_pass++ ) {
            const bool do_x = ( axis_pass == 0 ) == x_then_z;
            if ( do_x ) {
                while ( x != target_x ) {
                    x += target_x > x ? 1 : -1;
                    add( x, z, y );
                }
            } else {
                while ( z != target_z ) {
                    z += target_z > z ? 1 : -1;
                    add( x, z, y );
                }
            }
        }
    };
    auto vertical = [&]( int target_y ) {
        int x = path.back()[ 0 ], z = path.back()[ 1 ], y = path.back()[ 2 ];
        while ( y != target_y ) {
            y += target_y > y ? 1 : -1;
            add( x, z, y );
        }
    };
    horizontal( mid_x, mid_z, y0, x_first );
    vertical( mid_y );
    horizontal( x1, z1, mid_y, !x_first );
    vertical( y1 );
    return path;
}

struct LocVoxelizer {
    const Scene &scene;
    const SceneLoc &loc;
    const ScenePlane *heights_plane;
    std::string kind;
    int scale;
    double vscale;
    int base;
    int ground_y;
    double ground_units;
    bool elevated;
    int elevated_bottom_y;
    EntryMap &entries;

    int repx( int lx ) const { return int( round( world_x_from_rs_subtile( scene.origin_x, lx ) ) ); }
    int repz( int ly ) const { return int( round( world_z_from_rs_subtile( scene.origin_y, ly ) ) ); }

    int contact_y( int lx, int ly ) const {
        if ( heights_plane == nullptr ) return ground_y;
        const int tx = std::clamp( lx / scale, 0, SCENE_SIZE - 1 );
        const int ty = std::clamp( ly / scale, 0, SCENE_SIZE - 1 );
        const double units = ( -corner_height( *heights_plane, tx, ty ) / 128.0 ) * vscale;
        return base + round_half_even( units );
    }

    int terrain_contact_y( int lx, int ly ) const {
        if ( heights_plane == nullptr ) return ground_y;
        const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
        const double units = ( -subtile_height( *heights_plane, u, v, scale ) / 128.0 ) * vscale;
        return base + round_half_even( units );
    }

    int floor_above_y( int lx, int ly ) const {
        if ( loc.level + 1 >= SCENE_PLANES ) return INT32_MIN;
        const ScenePlane &upper = scene.planes[ loc.level + 1 ];
        const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
        if ( terrain_surface( scene, u, v, loc.level + 1, scale ) == AIR ) return INT32_MIN;
        const double units = ( -subtile_height( upper, u, v, scale ) / 128.0 ) * vscale;
        return base + round_half_even( units );
    }

    bool spans_planes() const { return kind == "stairs" || kind == "roof"; }

    int bottom_y( int lx, int ly ) const {
        return elevated ? elevated_bottom_y : contact_y( lx, ly ) + 1;
    }

    void cell( int lx, int ly, int yoff, BlockID block, int rotation_override = -1, bool waterlogged = false, int fixed_contact_y = INT32_MIN ) {
        const int x = repx( lx );
        const int z = repz( ly );
        const int bottom = !elevated && fixed_contact_y != INT32_MIN ? fixed_contact_y + 1 : bottom_y( lx, ly );
        const int y = bottom + yoff;
        const int ceiling = floor_above_y( lx, ly );
        if ( ceiling != INT32_MIN && y >= ceiling && !spans_planes() ) return;
        int rotation = rotation_override >= 0 ? rotation_override : entry_rotation( loc, block );
        put_entry( entries, x, y, z, block, rotation, waterlogged );
    }
};

void loc_entries( const Scene &scene, const SceneLoc &loc, EntryMap &entries ) {
    const std::string kind = classify_voxel_loc_impl( loc );
    if ( zero_height_centrepiece( loc ) ) return;
    const int scale = voxel_scale();
    const double vscale = vertical_scale();
    const int base = base_y();
    const auto bbox = bbox_scene_tiles( loc, scale );
    const int sx0 = bbox[ 0 ], sy0 = bbox[ 1 ], sx1 = bbox[ 2 ], sy1 = bbox[ 3 ];
    const int width = std::max( 1, sx1 - sx0 + 1 );
    const int depth = std::max( 1, sy1 - sy0 + 1 );
    const double height_units = std::max( 1.0, ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0 * vscale );
    int height = std::max( 1, std::min( 8 * scale, int( ceil( height_units ) ) ) );
    const int level = std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 );
    const ScenePlane &plane = scene.planes[ level ];
    const int tx = std::clamp( int( loc.tile_x ), 0, SCENE_SIZE - 1 );
    const int ty = std::clamp( int( loc.tile_y ), 0, SCENE_SIZE - 1 );
    const float ambient = scene.atmosphere_ambient_at( tx, ty );
    auto shade = [ambient]( BlockID block ) { return darken_block_for_atmosphere( block, ambient ); };
    const double ground_units = ( -corner_height( plane, tx, ty ) / 128.0 ) * vscale;
    const int ground_y = base + round_half_even( ground_units );
    const double model_units = ( loc.min_bounds[ 1 ] / 128.0 ) * vscale;
    const bool elevated = model_units - ground_units > 0.65;
    const int elevated_bottom_y = base + round_half_even( model_units ) + 1;
    LocVoxelizer lv{ scene, loc, &plane, kind, scale, vscale, base, ground_y, ground_units, elevated, elevated_bottom_y, entries };

    const int cx = round_half_even( ( sx0 + sx1 + 1 ) / 2.0 );
    const int cy = round_half_even( ( sy0 + sy1 + 1 ) / 2.0 );
    const int tile_u = std::clamp( cx, tx * scale, ( tx + 1 ) * scale - 1 );
    const int tile_v = std::clamp( cy, ty * scale, ( ty + 1 ) * scale - 1 );
    bool leafless_dead = false;
    int tree_max_y = INT32_MAX;
    int trunk = 0;

    if ( kind == "tree" ) {
        const auto blocks = tree_blocks( loc.name );
        const BlockID trunk_block = shade( blocks.first );
        const BlockID leaf_block = blocks.second;
        const std::string n = lower( loc.name );
        leafless_dead = leaf_block == AIR && ( contains( n, "dead" ) || contains( n, "burnt" ) );
        const int tree_contact_y = leafless_dead ? lv.terrain_contact_y( cx, cy ) : lv.contact_y( cx, cy );
        auto tree_cell = [&]( int lx, int ly, int yoff, BlockID block ) {
            lv.cell( lx, ly, yoff, block, -1, false, leafless_dead ? tree_contact_y : INT32_MIN );
        };
        if ( leafless_dead ) {
            const int short_tree_height = 3 * scale;
            if ( height > short_tree_height ) height = short_tree_height + int( ceil( ( height - short_tree_height ) * 0.5 ) );
            tree_max_y = tree_contact_y + height;
            const auto dims = loc_tile_dims( loc );
            const double spread_tiles = std::max( dims[ 0 ], dims[ 2 ] );
            const double trunk_ratio = spread_tiles >= 1.5 ? 0.55 : 0.62;
            trunk = std::max( 2, std::min( height - 1, int( ceil( height * trunk_ratio ) ) ) );
        } else {
            trunk = std::max( 2, std::min( 6 * scale, height - 1 ) );
        }
        const int trunk_w = scale < 3 ? 1 : 2;
        std::unordered_set<int64_t> written;
        for ( int txo = 0; txo < trunk_w; txo++ ) {
            for ( int tzo = 0; tzo < trunk_w; tzo++ ) {
                for ( int yo = 0; yo < trunk; yo++ ) {
                    const int lx = cx - trunk_w / 2 + txo, ly = cy - trunk_w / 2 + tzo;
                    written.insert( ( int64_t( lx + 1024 ) << 32 ) | ( int64_t( ly + 1024 ) << 16 ) | ( yo + 1024 ) );
                    tree_cell( lx, ly, yo, trunk_block );
                }
            }
        }
        if ( leafless_dead ) {
            const auto dims = loc_tile_dims( loc );
            const double spread_tiles = std::max( dims[ 0 ], dims[ 2 ] );
            const int branch_base = std::max( 1, trunk - 1 );
            const int branch_top = std::max( branch_base, height - 1 );
            const double spread_cells = spread_tiles * scale;
            const int branch_count = spread_tiles >= 2.5 ? 5 : spread_tiles >= 1.5 ? 4 : spread_cells < 2.5 ? 1 : 2;
            constexpr int angles[] = { 20, 152, 244, 91, 305 };
            constexpr double lengths[] = { 0.9, 0.68, 0.8, 0.55, 0.75 };
            constexpr double top_fracs[] = { 1.0, 0.76, 0.9, 0.66, 0.84 };
            const int model_seed = loc.id;
            const int angle_offset = ( ( model_seed * 37 ) % 23 ) - 11;
            for ( int branch = 0; branch < branch_count; branch++ ) {
                const double angle = ( angles[ branch ] + loc.rotation * 90 + angle_offset ) * M_PI / 180.0;
                const double cos_a = cos( angle ), sin_a = sin( angle );
                const int edge_lx = cos_a > 0.15 ? sx1 : cos_a < -0.15 ? sx0 : cx;
                const int edge_ly = sin_a > 0.15 ? sy1 : sin_a < -0.15 ? sy0 : cy;
                int end_lx = int( floor( cx + ( edge_lx - cx ) * lengths[ branch ] + 0.5 ) );
                int end_ly = int( floor( cy + ( edge_ly - cy ) * lengths[ branch ] + 0.5 ) );
                if ( end_lx == cx && end_ly == cy ) {
                    if ( fabs( cos_a ) >= fabs( sin_a ) ) {
                        const int step = cos_a >= 0 ? 1 : -1;
                        end_lx = cx + step;
                        if ( !( sx0 <= end_lx && end_lx <= sx1 ) && sx0 <= cx - step && cx - step <= sx1 ) end_lx = cx - step;
                    } else {
                        const int step = sin_a >= 0 ? 1 : -1;
                        end_ly = cy + step;
                        if ( !( sy0 <= end_ly && end_ly <= sy1 ) && sy0 <= cy - step && cy - step <= sy1 ) end_ly = cy - step;
                    }
                }
                const int end_y = branch_base + int( ceil( ( branch_top - branch_base ) * top_fracs[ branch ] ) );
                for ( const auto &p : voxel_branch_cells( cx, cy, branch_base, end_lx, end_ly, end_y, branch % 2 == 0 ) ) {
                    const int64_t key = ( int64_t( p[ 0 ] + 1024 ) << 32 ) | ( int64_t( p[ 1 ] + 1024 ) << 16 ) | ( p[ 2 ] + 1024 );
                    if ( written.insert( key ).second ) tree_cell( p[ 0 ], p[ 1 ], p[ 2 ], trunk_block );
                }
            }
        } else if ( leaf_block != AIR ) {
            const int leaf_y = std::max( 1, trunk - 1 );
            for ( int dx = -scale; dx <= scale; dx++ ) {
                for ( int dy = -scale; dy <= scale; dy++ ) {
                    for ( int yo = leaf_y; yo < leaf_y + scale + 1; yo++ ) {
                        if ( abs( dx ) + abs( dy ) <= 2 * scale ) tree_cell( cx + dx, cy + dy, yo, leaf_block );
                    }
                }
            }
        }
    } else if ( kind == "rock" ) {
        const BlockID block = shade( ore_block( loc ) );
        for ( int lx = sx0; lx <= std::min( sx1, sx0 + scale ); lx++ )
            for ( int ly = sy0; ly <= std::min( sy1, sy0 + scale ); ly++ )
                for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( lx, ly, yo, block );
    } else if ( kind == "wall" ) {
        BlockID material = wall_block( loc.name, loc.color, loc.tex, loc.tex_color );
        // Rough fieldstone below building-wall height (240) is a free-standing
        // dry-stone wall: stacked wall blocks rather than solid masonry.
        if ( material == STONE_BRICKS && fieldstone_texture( loc.tex ) && loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] < 200 ) material = COBBLESTONE_WALL;
        int wall_h = material == OAK_FENCE || material == IRON_BARS ? 1 : std::min( 2 * scale, height );
        material = shade( material );
        const int model_h = loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ];
        const bool sparse = loc.fill >= 0 && loc.fill < 70;
        if ( ( sparse || ( model_h > 0 && model_h < 120 ) ) && material != OAK_LEAVES_PERSISTENT && material != FENCE_GATE ) {
            if ( material == OAK_PLANKS ) material = OAK_FENCE;
            else if ( material == BIRCH_PLANKS ) material = BIRCH_FENCE;
            else if ( material == SPRUCE_PLANKS ) material = SPRUCE_FENCE;
            else if ( material == DARK_OAK_PLANKS ) material = DARK_OAK_FENCE;
            else if ( material == STONE_BRICKS || material == COBBLESTONE ) material = COBBLESTONE_WALL;
            else if ( material == COBBLED_DEEPSLATE ) material = COBBLED_DEEPSLATE_WALL;
            else if ( material == DEEPSLATE_BRICKS ) material = DEEPSLATE_BRICK_WALL;
            else if ( material == MOSSY_COBBLESTONE ) material = MOSSY_COBBLESTONE_WALL;
            else if ( material == SANDSTONE ) material = SANDSTONE_WALL;
            wall_h = 1;
        }
        const auto [ wx0, wy0, wx1, wy1 ] = material == FENCE_GATE ? upright_door_footprint( loc, scale, bbox ) : bbox;
        for ( int lx = wx0; lx <= wx1; lx++ )
            for ( int ly = wy0; ly <= wy1; ly++ )
                for ( int yo = 0; yo < wall_h; yo++ ) lv.cell( lx, ly, yo, material );
    } else if ( kind == "roof" ) {
        const int cap_x = std::min( width, 8 * scale );
        const int cap_y = std::min( depth, 8 * scale );
        const BlockID material = slab_variant( shade( material_by_color( loc.color, -1, OAK_PLANKS, STONE_BRICKS, SANDSTONE, BIRCH_PLANKS ) ) );
        for ( int lx = sx0; lx < sx0 + cap_x; lx++ )
            for ( int ly = sy0; ly < sy0 + cap_y; ly++ ) lv.cell( lx, ly, 0, material, 0 );
    } else if ( kind == "door" ) {
        const std::string n = lower( loc.name );
        const BlockID uniform_block = contains( n, "trapdoor" ) ? TRAPDOOR : contains( n, "gate" ) ? FENCE_GATE : AIR;
        const int gate_h = std::min( 2 * scale, height );
        const int door_h = std::max( 2, gate_h );
        const auto [ dx0, dy0, dx1, dy1 ] = uniform_block == TRAPDOOR ? bbox : upright_door_footprint( loc, scale, bbox );
        for ( int lx = dx0; lx <= dx1; lx++ ) {
            for ( int ly = dy0; ly <= dy1; ly++ ) {
                if ( uniform_block != AIR ) {
                    const int layers = uniform_block == TRAPDOOR ? 1 : gate_h;
                    for ( int yo = 0; yo < layers; yo++ ) lv.cell( lx, ly, yo, uniform_block );
                    continue;
                }
                const int ceiling = lv.floor_above_y( lx, ly );
                const int column_h = ceiling == INT32_MIN ? door_h : std::min( door_h, ceiling - lv.bottom_y( lx, ly ) );
                for ( int yo = 0; yo + 1 < column_h; yo += 2 ) {
                    lv.cell( lx, ly, yo, WOODEN_DOOR );
                    lv.cell( lx, ly, yo + 1, WOODEN_DOOR_UPPER );
                }
                if ( column_h > 0 && column_h % 2 == 1 ) lv.cell( lx, ly, column_h - 1, shade( OAK_PLANKS ) );
            }
        }
    } else if ( kind == "chest" ) {
        lv.cell( cx, cy, 0, CHEST );
    } else if ( kind == "water_feature" ) {
        const std::string n = lower( loc.name );
        if ( contains( n, "sink" ) || contains( n, "waterpump" ) || contains( n, "water pump" ) ) {
            lv.cell( cx, cy, 0, WATER_CAULDRON );
        } else if ( contains( n, "waterfall" ) ) {
            for ( int lx = sx0; lx <= sx1; lx++ )
                for ( int ly = sy0; ly <= sy1; ly++ )
                    for ( int yo = 0; yo < std::min( 4 * scale, height ); yo++ ) lv.cell( lx, ly, yo, WATER, 1 );
        } else if ( width >= 2 * scale && depth >= 2 * scale ) {
            const BlockID rim = shade( contains( n, "well" ) ? COBBLESTONE_WALL : STONE_BRICK_WALL );
            const bool natural_pool = contains_any( n, { "pool", "pond", "whirlpool", "moat" } );
            for ( int lx = sx0; lx <= sx1; lx++ ) {
                for ( int ly = sy0; ly <= sy1; ly++ ) {
                    const bool edge = lx == sx0 || lx == sx1 || ly == sy0 || ly == sy1;
                    lv.cell( lx, ly, 0, natural_pool || !edge ? WATER : rim );
                }
            }
            if ( contains( n, "fountain" ) && height > scale ) {
                for ( int yo = 1; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( cx, cy, yo, WATER, 1 );
            }
        } else {
            for ( int lx = sx0; lx <= sx1; lx++ )
                for ( int ly = sy0; ly <= sy1; ly++ ) lv.cell( lx, ly, 0, WATER );
        }
    } else if ( kind == "lava" ) {
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ ) lv.cell( lx, ly, 0, LAVA );
    } else if ( kind == "light" ) {
        const std::string n = lower( loc.name );
        const bool tall = height > scale;
        int support_y = 0;
        if ( tall && !contains_any( n, { "candle", "chandelier", "mysterious glow" } ) ) {
            lv.cell( cx, cy, 0, shade( OAK_LOG ) );
            support_y = 1;
        }
        if ( contains( n, "candle" ) ) lv.cell( cx, cy, support_y, CANDLE );
        else if ( contains( n, "torch" ) ) lv.cell( cx, cy, support_y, TORCH );
        else if ( contains( n, "mysterious glow" ) || n == "light" || contains( n, "landing light" ) ) lv.cell( cx, cy, support_y, GLOWSTONE );
        else lv.cell( cx, cy, support_y, LANTERN );
    } else if ( kind == "anvil" ) {
        lv.cell( cx, cy, 0, ANVIL );
    } else if ( kind == "bookcase" ) {
        for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( cx, cy, yo, BOOKSHELF );
    } else if ( kind == "storage" ) {
        const std::string n = lower( loc.name );
        BlockID block = BARREL;
        if ( contains_any( n, { "safe", "trunk", "locker" } ) ) block = CHEST;
        else if ( contains_any( n, { "crate", "box", "pack" } ) ) block = OAK_PLANKS;
        lv.cell( cx, cy, 0, shade( block ) );
    } else if ( kind == "pillar" ) {
        const std::string n = lower( loc.name );
        BlockID material;
        if ( contains_any( n, { "post", "beam", "support", "mast", "pole" } ) ) material = OAK_LOG;
        else if ( contains_any( n, { "pillar", "column", "obelisk" } ) ) material = QUARTZ_PILLAR;
        else material = material_by_color( loc.color, loc.tex_color, OAK_LOG, STONE_BRICKS, SANDSTONE, QUARTZ_PILLAR );
        material = shade( material );
        for ( int yo = 0; yo < std::min( 4 * scale, height ); yo++ ) lv.cell( cx, cy, yo, material );
    } else if ( kind == "net" ) {
        lv.cell( cx, cy, 0, WHITE_WOOL );
    } else if ( kind == "armour" || kind == "metalwork" ) {
        lv.cell( cx, cy, 0, IRON_BLOCK );
    } else if ( kind == "animal" ) {
        lv.cell( cx, cy, 0, WHITE_WOOL );
    } else if ( kind == "hole" ) {
        lv.cell( cx, cy, 0, BLACK_WOOL );
    } else if ( kind == "post" ) {
        const auto ops = lower_options( loc );
        if ( contains( lower( loc.name ), "signpost" ) || option_in( ops, { "read" } ) ) {
            lv.cell( cx, cy, 0, STANDING_SIGN );
        } else {
            const int pole = std::min( 2, height );
            for ( int yo = 0; yo < pole; yo++ ) lv.cell( cx, cy, yo, shade( OAK_LOG ) );
            if ( contains_any( lower( loc.name ), { "standard", "banner", "flag", "entrance", "windsock", "weather vane", "advertisement" } ) ) lv.cell( cx, cy, pole, WHITE_WOOL );
        }
    } else if ( kind == "plant" ) {
        const std::string n = lower( loc.name );
        const bool aquatic = terrain_surface( scene, tile_u, tile_v, level, scale ) == WATER;
        if ( ( contains( n, "bullrush" ) || contains( n, "reed" ) ) && aquatic ) {
            lv.cell( cx, cy, -1, TALL_SEAGRASS, -1, true );
            lv.cell( cx, cy, 0, TALL_SEAGRASS_UPPER );
        } else {
            lv.cell( cx, cy, 0, plant_block( loc.name ) );
        }
    } else if ( kind == "crop" ) {
        const std::string n = lower( loc.name );
        BlockID block;
        if ( contains( n, "pumpkin" ) ) block = PUMPKIN;
        else if ( contains_any( n, { "hay", "straw", "scarecrow" } ) ) block = HAY_BLOCK;
        else if ( contains( n, "compost" ) ) block = DIRT;
        else if ( contains( n, "potato" ) ) block = POTATOES;
        else if ( contains( n, "carrot" ) ) block = CARROT_4;
        else if ( contains_any( n, { "cabbage", "onion", "lettuce" } ) ) block = BEETROOTS;
        else block = BlockID( WHEAT_3 + ( ( cx * 31 + cy * 17 ) % 5 ) );
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ ) {
                lv.cell( lx, ly, -1, FARMLAND );
                lv.cell( lx, ly, 0, block );
            }
    } else if ( kind == "ground_decor" ) {
        const GeometryModel *model = loc.geometry >= 0 && loc.geometry < static_cast<int>( scene.geometry_models.size() ) ? &scene.geometry_models[ loc.geometry ] : nullptr;
        const bool walk_surface = loc.level > 0 && terrain_surface( scene, tile_u, tile_v, level, scale ) == AIR;
        const BlockID ground_block = shade( ground_decor_block_impl( loc, model, walk_surface ) );
        const Block *ground_def = block_definition_get_definition( ground_block );
        const int button_rotation = ( ( cx * 31 + cy * 17 ) & 1 ) ? BUTTON_ROT_FLOOR_X : BUTTON_ROT_FLOOR;
        lv.cell( cx, cy, 0, ground_block, ground_def != nullptr && ground_def->is_button ? button_rotation : -1 );
    } else if ( kind == "decor" ) {
        const BlockID material = shade( decor_block( loc ) );
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ )
                for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( lx, ly, yo, material );
    } else if ( kind == "treasure" ) {
        lv.cell( cx, cy, 0, GOLD_BLOCK );
    } else if ( kind == "furniture" ) {
        const std::string n = lower( loc.name );
        int slab_rotation = 0;
        const double height_tiles = ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0;
        const bool low = height_tiles <= 1.05;
        const bool anonymous = n == "null" || n.empty();
        const BlockID full_material = anonymous ? material_by_color( loc.color, loc.tex_color, OAK_PLANKS, STONE_BRICKS, SANDSTONE, BIRCH_PLANKS ) : OAK_PLANKS;
        BlockID block;
        if ( low && ( contains( n, "table" ) || contains( n, "counter" ) || contains( n, "desk" ) ) ) {
            block = OAK_SLAB;
            slab_rotation = 4;
        } else if ( contains( n, "bed" ) ) block = low ? RED_WOOL_SLAB : RED_WOOL;
        else if ( contains( n, "throne" ) ) block = GOLD_BLOCK;
        else if ( anonymous ) block = low ? slab_variant( full_material ) : full_material;
        else if ( low ) block = OAK_SLAB;
        else block = full_material;
        const BlockID shaded_block = shade( block );
        for ( int lx = sx0; lx <= sx1; lx++ ) {
            for ( int ly = sy0; ly <= sy1; ly++ ) {
                if ( low || block == OAK_SLAB || block == RED_WOOL_SLAB || block == slab_variant( full_material ) ) lv.cell( lx, ly, 0, shaded_block, slab_rotation );
                else for ( int yo = 0; yo < std::min( 2 * scale, height ); yo++ ) lv.cell( lx, ly, yo, shaded_block );
            }
        }
    } else if ( kind == "fire" ) {
        const std::string n = lower( loc.name );
        if ( contains( n, "remains" ) || contains( n, "embers" ) ) lv.cell( cx, cy, 0, BLACK_CARPET );
        else if ( contains( n, "cauldron" ) ) {
            lv.cell( cx, cy, 0, CAMPFIRE );
            lv.cell( cx, cy, 1, CAULDRON );
        } else if ( contains_any( n, { "furnace", "range", "stove", "oven", "cooker", "firebox", "forging" } ) ) lv.cell( cx, cy, 0, LIT_FURNACE );
        else lv.cell( cx, cy, 0, CAMPFIRE );
    } else if ( kind == "altar" ) {
        const int top = std::min( 2 * scale, height );
        for ( int yo = 0; yo < top; yo++ ) lv.cell( cx, cy, yo, shade( STONE_BRICKS ) );
        lv.cell( cx, cy, top, CANDLE );
    } else if ( kind == "bones" ) {
        for ( int lx = sx0; lx <= sx1; lx++ )
            for ( int ly = sy0; ly <= sy1; ly++ ) lv.cell( lx, ly, 0, BONE_BLOCK );
    } else if ( kind == "stairs" ) {
        const std::string n = lower( loc.name );
        BlockID block;
        if ( contains( n, "ladder" ) ) block = LADDER;
        else if ( contains( n, "staircase" ) ) block = OAK_STAIRS;
        else block = material_by_color( loc.color, loc.tex_color, OAK_STAIRS, STONE_STAIRS, SANDSTONE_STAIRS, BIRCH_STAIRS );
        block = shade( block );
        const int yaw = rs_object_yaw( loc, 2 );
        const int dx = yaw == 1 ? 1 : yaw == 3 ? -1 : 0;
        const int dy = yaw == 0 ? 1 : yaw == 2 ? -1 : 0;
        const int axis_len = dx != 0 ? width : depth;
        if ( block != LADDER && axis_len >= 2 * scale && height > scale ) {
            const int axis0 = dx > 0 ? sx0 : dx < 0 ? sx1 : dy > 0 ? sy0 : sy1;
            const int cross0 = dx != 0 ? sy0 : sx0;
            const int cross1 = dx != 0 ? sy1 : sx1;
            const int run = std::min( { axis_len, height, 4 * scale } );
            for ( int step = 0; step < run; step++ ) {
                const int axis = axis0 + step * ( dx != 0 ? dx : dy );
                for ( int cross = cross0; cross <= cross1; cross++ ) {
                    const int lx = dx != 0 ? axis : cross;
                    const int ly = dx != 0 ? cross : axis;
                    lv.cell( lx, ly, step, block );
                }
            }
        } else {
            for ( int step = 0; step < std::min( 4 * scale, height ); step++ ) lv.cell( cx, cy, step, block );
        }
    } else {
        const int cap_x = std::min( width, 3 * scale );
        const int cap_y = std::min( depth, 3 * scale );
        for ( int lx = cx - cap_x / 2; lx < cx - cap_x / 2 + cap_x; lx++ )
            for ( int ly = cy - cap_y / 2; ly < cy - cap_y / 2 + cap_y; ly++ )
                for ( int yo = 0; yo < std::min( 3 * scale, height ); yo++ ) lv.cell( lx, ly, yo, MAGENTA_WOOL );
    }
    (void)tree_max_y;
}

struct MeshPoint {
    int x, y, z, style;
};

struct MeshKey {
    int x, y, z, style;
    bool operator==( const MeshKey &o ) const { return x == o.x && y == o.y && z == o.z && style == o.style; }
};
struct MeshHash {
    size_t operator()( const MeshKey &p ) const {
        return size_t( uint32_t( p.x ) * 73856093u ^ uint32_t( p.y ) * 19349663u ^ uint32_t( p.z ) * 83492791u ^ uint32_t( p.style ) * 2654435761u );
    }
};

// Scalar port of sample_mesh_model(): dense barycentric triangle samples, then
// xyz+style deduplication. Positions stay in cache units; the caller applies
// the model placement transform and voxel quantization.
std::vector<MeshPoint> sample_mesh_model( const GeometryModel &model, int scale, double vertical_scale ) {
    std::vector<MeshPoint> out;
    if ( model.vertices.size() < 3 || model.triangles.size() < 3 ) return out;
    const int tri_count = int( model.triangles.size() / 3 );
    out.reserve( size_t( tri_count ) * 32 );
    const double resolution = std::min( 128.0 / scale, 128.0 / vertical_scale ) * 0.75;
    for ( int ti = 0; ti < tri_count; ti++ ) {
        double v[ 3 ][ 3 ];
        double max_edge = 0.0;
        for ( int corner = 0; corner < 3; corner++ ) {
            const int index = model.triangles[ ti * 3 + corner ];
            if ( index < 0 || index * 3 + 2 >= int( model.vertices.size() ) ) goto next_triangle;
            for ( int axis = 0; axis < 3; axis++ ) v[ corner ][ axis ] = model.vertices[ index * 3 + axis ];
        }
        for ( int edge = 0; edge < 3; edge++ ) {
            const int a = edge, b = ( edge + 1 ) % 3;
            const double dx = v[ b ][ 0 ] - v[ a ][ 0 ], dy = v[ b ][ 1 ] - v[ a ][ 1 ], dz = v[ b ][ 2 ] - v[ a ][ 2 ];
            max_edge = std::max( max_edge, sqrt( dx * dx + dy * dy + dz * dz ) );
        }
        {
            const int steps = std::clamp( int( ceil( max_edge / resolution ) ), 2, 12 );
            const int color = ti < int( model.colors.size() ) ? model.colors[ ti ] & 0xffff : 0;
            const int texture = ti < int( model.textures.size() ) ? model.textures[ ti ] : -1;
            const int alpha = ti < int( model.alpha.size() ) ? model.alpha[ ti ] : 0;
            const int style = pack_mesh_style( color, texture, alpha );
            for ( int su = 0; su <= steps; su++ ) {
                for ( int sv = 0; sv + su <= steps; sv++ ) {
                    const double uu = double( su ) / steps;
                    const double vv = double( sv ) / steps;
                    const double ww = 1.0 - uu - vv;
                    const double px = v[ 0 ][ 0 ] * ww + v[ 1 ][ 0 ] * uu + v[ 2 ][ 0 ] * vv;
                    const double py = v[ 0 ][ 1 ] * ww + v[ 1 ][ 1 ] * uu + v[ 2 ][ 1 ] * vv;
                    const double pz = v[ 0 ][ 2 ] * ww + v[ 1 ][ 2 ] * uu + v[ 2 ][ 2 ] * vv;
                    out.push_back( MeshPoint{ int( std::nearbyint( px ) ), int( std::nearbyint( py ) ), int( std::nearbyint( pz ) ), style } );
                }
            }
        }
    next_triangle:;
    }
    std::sort( out.begin(), out.end(), []( const MeshPoint &a, const MeshPoint &b ) {
        if ( a.x != b.x ) return a.x < b.x;
        if ( a.y != b.y ) return a.y < b.y;
        if ( a.z != b.z ) return a.z < b.z;
        return a.style < b.style;
    } );
    out.erase( std::unique( out.begin(), out.end(), []( const MeshPoint &a, const MeshPoint &b ) {
        return a.x == b.x && a.y == b.y && a.z == b.z && a.style == b.style;
    } ), out.end() );
    return out;
}


uint64_t fnv1a_update( uint64_t h, const void *data, size_t size ) {
    const uint8_t *p = static_cast<const uint8_t *>( data );
    for ( size_t i = 0; i < size; i++ ) {
        h ^= p[ i ];
        h *= 1099511628211ull;
    }
    return h;
}

template <typename T>
uint64_t fnv1a_vec( uint64_t h, const std::vector<T> &v ) {
    const uint64_t n = v.size();
    h = fnv1a_update( h, &n, sizeof( n ) );
    if ( !v.empty() ) h = fnv1a_update( h, v.data(), v.size() * sizeof( T ) );
    return h;
}

std::shared_ptr<const std::vector<MeshPoint>> sample_mesh_model_cached( const GeometryModel &model, int scale, double vertical_scale ) {
    uint64_t h = 14695981039346656037ull;
    h = fnv1a_vec( h, model.vertices );
    h = fnv1a_vec( h, model.triangles );
    h = fnv1a_vec( h, model.colors );
    h = fnv1a_vec( h, model.textures );
    h = fnv1a_vec( h, model.alpha );
    h = fnv1a_update( h, &scale, sizeof( scale ) );
    h = fnv1a_update( h, &vertical_scale, sizeof( vertical_scale ) );
    static std::mutex cache_mutex;
    static std::unordered_map<uint64_t, std::shared_ptr<const std::vector<MeshPoint>>> cache;
    {
        std::lock_guard<std::mutex> lock( cache_mutex );
        auto it = cache.find( h );
        if ( it != cache.end() ) return it->second;
    }
    auto computed = std::make_shared<const std::vector<MeshPoint>>( sample_mesh_model( model, scale, vertical_scale ) );
    std::lock_guard<std::mutex> lock( cache_mutex );
    return cache.emplace( h, std::move( computed ) ).first->second;
}

struct MeshCellPoint {
    int x = 0, y = 0, z = 0, style = 0;
};

struct MeshCellOffsets {
    bool valid = false;
    std::vector<MeshCellPoint> cells;
};

struct MeshOffsetKey {
    int geometry = 0, rx = 0, ry = 0, rz = 0;
    bool operator==( const MeshOffsetKey &o ) const { return geometry == o.geometry && rx == o.rx && ry == o.ry && rz == o.rz; }
};
struct MeshOffsetHash {
    size_t operator()( const MeshOffsetKey &k ) const {
        return size_t( uint32_t( k.geometry ) * 0x9e3779b1u ) ^ ( size_t( uint32_t( k.rx ) ) << 20 ) ^ ( size_t( uint32_t( k.ry ) ) << 10 ) ^ uint32_t( k.rz );
    }
};
using MeshOffsetCache = std::unordered_map<MeshOffsetKey, MeshCellOffsets, MeshOffsetHash>;

int floor_div_pos( int value, int divisor ) {
    int q = value / divisor;
    if ( value % divisor != 0 && value < 0 ) q--;
    return q;
}

const MeshCellOffsets *mesh_cell_offsets( int geometry, const std::vector<MeshPoint> &points, const SceneLoc &loc, int scale, double vertical_scale, MeshOffsetCache &cache, int &tx, int &ty, int &tz ) {
    const double cell_units_d = 128.0 / scale;
    const double vertical_units_d = 128.0 / vertical_scale;
    const double gx_d = loc.geometry_pos[ 0 ], gy_d = loc.geometry_pos[ 1 ], gz_d = loc.geometry_pos[ 2 ];
    if ( cell_units_d != floor( cell_units_d ) || vertical_units_d != floor( vertical_units_d ) || gx_d != floor( gx_d ) || gy_d != floor( gy_d ) || gz_d != floor( gz_d ) ) return nullptr;
    const int cell = int( cell_units_d );
    const int vcell = int( vertical_units_d );
    const int gx = int( gx_d ), gy = int( gy_d ), gz = int( gz_d );
    const int qx = floor_div_pos( gx, cell );
    const int rx = gx - qx * cell;
    const int qy = floor_div_pos( gy, vcell );
    const int ry = gy - qy * vcell;
    const int qz = floor_div_pos( gz, cell );
    const int rz = gz - qz * cell;
    tx = qx;
    ty = -qz;
    tz = qy;
    const MeshOffsetKey key{ geometry, rx, ry, rz };
    auto existing = cache.find( key );
    if ( existing != cache.end() ) return &existing->second;

    struct CellKey {
        int x, y, z, style;
        bool operator==( const CellKey &o ) const { return x == o.x && y == o.y && z == o.z && style == o.style; }
    };
    struct CellHash {
        size_t operator()( const CellKey &k ) const {
            return ( size_t( uint32_t( k.x ) ) << 42 ) ^ ( size_t( uint32_t( k.y ) ) << 21 ) ^ size_t( uint32_t( k.z ) ) ^ ( size_t( uint32_t( k.style ) ) << 48 );
        }
    };
    MeshCellOffsets out;
    out.valid = true;
    std::unordered_set<CellKey, CellHash> seen;
    for ( const MeshPoint &point : points ) {
        const int xoff = floor_div_pos( point.x + rx, cell );
        const int yoff = floor_div_pos( point.y + ry - 1, vcell );
        const int zoff = floor_div_pos( -point.z - rz, cell );
        const CellKey ck{ xoff, zoff, yoff, point.style };
        if ( seen.insert( ck ).second ) out.cells.push_back( MeshCellPoint{ ck.x, ck.y, ck.z, ck.style } );
    }
    return &cache.emplace( key, std::move( out ) ).first->second;
}

using MeshDensityCell = std::array<int, 3>; // scene subtile x, scene subtile y, base-relative vertical layer

std::vector<std::array<double, 2>> mean_shift_centers_2d( const std::vector<std::array<double, 2>> &points, double bandwidth, double merge_distance,
                                                          const std::vector<std::array<double, 2>> *seed_xy ) {
    if ( points.empty() ) return {};
    std::vector<std::array<double, 2>> seeds;
    const std::vector<std::array<double, 2>> &seed_source = seed_xy != nullptr && !seed_xy->empty() ? *seed_xy : points;
    for ( const auto &p : seed_source ) {
        seeds.push_back( { double( round_half_even( p[ 0 ] ) ), double( round_half_even( p[ 1 ] ) ) } );
    }
    std::sort( seeds.begin(), seeds.end() );
    seeds.erase( std::unique( seeds.begin(), seeds.end() ), seeds.end() );
    if ( seeds.empty() ) return {};
    std::vector<std::array<double, 2>> centers = seeds;
    const double bandwidth2 = bandwidth * bandwidth;
    for ( int iteration = 0; iteration < 12; iteration++ ) {
        double max_delta = 0.0;
        for ( auto &center : centers ) {
            double sx = 0.0, sz = 0.0;
            int count = 0;
            for ( const auto &p : points ) {
                const double dx = center[ 0 ] - p[ 0 ], dz = center[ 1 ] - p[ 1 ];
                if ( dx * dx + dz * dz <= bandwidth2 ) {
                    sx += p[ 0 ];
                    sz += p[ 1 ];
                    count++;
                }
            }
            if ( count == 0 ) continue;
            const double nx = sx / count, nz = sz / count;
            max_delta = std::max( max_delta, hypot( nx - center[ 0 ], nz - center[ 1 ] ) );
            center = { nx, nz };
        }
        if ( max_delta < 0.25 ) break;
    }

    std::vector<char> seen( centers.size(), 0 );
    std::vector<std::array<double, 2>> merged;
    for ( size_t start = 0; start < centers.size(); start++ ) {
        if ( seen[ start ] ) continue;
        std::vector<size_t> stack{ start };
        std::vector<size_t> members;
        seen[ start ] = 1;
        while ( !stack.empty() ) {
            const size_t current = stack.back();
            stack.pop_back();
            members.push_back( current );
            for ( size_t other = 0; other < centers.size(); other++ ) {
                if ( seen[ other ] ) continue;
                const double dx = centers[ current ][ 0 ] - centers[ other ][ 0 ];
                const double dz = centers[ current ][ 1 ] - centers[ other ][ 1 ];
                if ( hypot( dx, dz ) <= merge_distance ) {
                    seen[ other ] = 1;
                    stack.push_back( other );
                }
            }
        }
        double sx = 0.0, sz = 0.0;
        for ( size_t member : members ) {
            sx += centers[ member ][ 0 ];
            sz += centers[ member ][ 1 ];
        }
        merged.push_back( { sx / members.size(), sz / members.size() } );
    }
    return merged;
}

std::vector<std::set<MeshDensityCell>> voxel_edge_components( const std::set<MeshDensityCell> &cells ) {
    std::vector<MeshDensityCell> neighbor_deltas;
    for ( int dx = -1; dx <= 1; dx++ )
        for ( int dz = -1; dz <= 1; dz++ )
            for ( int dy = -1; dy <= 1; dy++ ) {
                const int axes = ( dx != 0 ) + ( dz != 0 ) + ( dy != 0 );
                if ( axes > 0 && axes <= 2 ) neighbor_deltas.push_back( { dx, dz, dy } );
            }
    std::set<MeshDensityCell> remaining = cells;
    std::vector<std::set<MeshDensityCell>> components;
    while ( !remaining.empty() ) {
        const MeshDensityCell seed = *remaining.begin();
        remaining.erase( remaining.begin() );
        std::set<MeshDensityCell> component{ seed };
        std::vector<MeshDensityCell> stack{ seed };
        while ( !stack.empty() ) {
            const MeshDensityCell cell = stack.back();
            stack.pop_back();
            for ( const MeshDensityCell &delta : neighbor_deltas ) {
                const MeshDensityCell neighbor{ cell[ 0 ] + delta[ 0 ], cell[ 1 ] + delta[ 1 ], cell[ 2 ] + delta[ 2 ] };
                auto it = remaining.find( neighbor );
                if ( it != remaining.end() ) {
                    remaining.erase( it );
                    component.insert( neighbor );
                    stack.push_back( neighbor );
                }
            }
        }
        components.push_back( std::move( component ) );
    }
    std::sort( components.begin(), components.end(), []( const auto &a, const auto &b ) { return a.size() > b.size(); } );
    return components;
}

std::vector<MeshDensityCell> voxel_connector_path( MeshDensityCell start, MeshDensityCell end, const std::set<MeshDensityCell> &allowed,
                                                   const std::function<bool( const MeshDensityCell & )> &valid, bool diagonal = true ) {
    std::vector<MeshDensityCell> path{ start };
    MeshDensityCell current = start;
    while ( current != end ) {
        std::vector<std::pair<int, int>> active;
        for ( int axis = 0; axis < 3; axis++ ) {
            const int delta = end[ axis ] - current[ axis ];
            if ( delta != 0 ) active.push_back( { axis, delta > 0 ? 1 : -1 } );
        }
        std::vector<std::vector<std::pair<int, int>>> moves;
        if ( diagonal ) {
            for ( size_t i = 0; i < active.size(); i++ )
                for ( size_t j = i + 1; j < active.size(); j++ ) moves.push_back( { active[ i ], active[ j ] } );
        }
        for ( const auto &move : active ) moves.push_back( { move } );
        MeshDensityCell best = current;
        int best_rank0 = INT32_MAX, best_rank1 = INT32_MAX, best_rank2 = INT32_MAX;
        for ( const auto &move : moves ) {
            MeshDensityCell candidate = current;
            for ( const auto &[ axis, step ] : move ) candidate[ axis ] += step;
            const int invalid = valid && !valid( candidate ) ? 1 : 0;
            const int dimensions = int( move.size() );
            const int dense = allowed.count( candidate ) != 0 ? 0 : 1;
            if ( invalid < best_rank0 || ( invalid == best_rank0 && -dimensions < best_rank1 ) ||
                 ( invalid == best_rank0 && -dimensions == best_rank1 && dense < best_rank2 ) ) {
                best = candidate;
                best_rank0 = invalid;
                best_rank1 = -dimensions;
                best_rank2 = dense;
            }
        }
        current = best;
        path.push_back( current );
    }
    return path;
}

std::set<MeshDensityCell> connect_sparse_mesh_cells( const std::set<MeshDensityCell> &sparse, const std::set<MeshDensityCell> &dense,
                                                     const std::function<bool( const MeshDensityCell & )> &valid ) {
    std::set<MeshDensityCell> connected = sparse;
    while ( true ) {
        const auto components = voxel_edge_components( connected );
        if ( components.size() <= 1 ) return connected;
        const auto &main = components[ 0 ];
        int best_distance = INT32_MAX;
        MeshDensityCell best_a{}, best_b{};
        for ( size_t component_index = 1; component_index < components.size(); component_index++ ) {
            for ( const MeshDensityCell &a : main ) {
                for ( const MeshDensityCell &b : components[ component_index ] ) {
                    const int distance = ( a[ 0 ] - b[ 0 ] ) * ( a[ 0 ] - b[ 0 ] ) + ( a[ 1 ] - b[ 1 ] ) * ( a[ 1 ] - b[ 1 ] ) +
                                         ( a[ 2 ] - b[ 2 ] ) * ( a[ 2 ] - b[ 2 ] );
                    if ( distance < best_distance ) {
                        best_distance = distance;
                        best_a = a;
                        best_b = b;
                    }
                }
            }
        }
        if ( best_distance == INT32_MAX ) return connected;
        for ( const MeshDensityCell &cell : voxel_connector_path( best_a, best_b, dense, valid ) ) connected.insert( cell );
    }
}

std::set<MeshDensityCell> support_mesh_trunk_cells( const std::set<MeshDensityCell> &cells, int trunk_top_layer, const std::set<MeshDensityCell> &dense,
                                                    const std::function<bool( const MeshDensityCell & )> &valid ) {
    if ( cells.empty() ) return cells;
    std::set<MeshDensityCell> supported = cells;
    int lowest = INT32_MAX;
    std::unordered_map<int64_t, int> counts;
    for ( const MeshDensityCell &cell : cells ) {
        lowest = std::min( lowest, cell[ 2 ] );
        counts[ int64_t( uint32_t( cell[ 0 ] ) ) << 32 | uint32_t( cell[ 1 ] ) ]++;
    }
    std::vector<std::pair<int, int>> columns;
    for ( const MeshDensityCell &cell : cells )
        if ( cell[ 2 ] == lowest ) columns.push_back( { cell[ 0 ], cell[ 1 ] } );
    std::sort( columns.begin(), columns.end() );
    columns.erase( std::unique( columns.begin(), columns.end() ), columns.end() );
    const auto column_count = [&]( const std::pair<int, int> &column ) {
        return counts[ int64_t( uint32_t( column.first ) ) << 32 | uint32_t( column.second ) ];
    };
    const auto best_column = *std::min_element( columns.begin(), columns.end(), [&]( const auto &a, const auto &b ) {
        if ( column_count( a ) != column_count( b ) ) return column_count( a ) > column_count( b );
        return a < b;
    } );
    MeshDensityCell previous{ best_column.first, best_column.second, lowest };
    for ( int layer = lowest + 1; layer <= trunk_top_layer; layer++ ) {
        std::vector<MeshDensityCell> layer_cells;
        for ( const MeshDensityCell &cell : cells )
            if ( cell[ 2 ] == layer ) layer_cells.push_back( cell );
        if ( layer_cells.empty() ) continue;
        const MeshDensityCell chosen = *std::min_element( layer_cells.begin(), layer_cells.end(), [&]( const MeshDensityCell &a, const MeshDensityCell &b ) {
            const int da = abs( a[ 0 ] - previous[ 0 ] ) + abs( a[ 1 ] - previous[ 1 ] );
            const int db = abs( b[ 0 ] - previous[ 0 ] ) + abs( b[ 1 ] - previous[ 1 ] );
            if ( da != db ) return da < db;
            if ( abs( a[ 0 ] - previous[ 0 ] ) != abs( b[ 0 ] - previous[ 0 ] ) ) return abs( a[ 0 ] - previous[ 0 ] ) < abs( b[ 0 ] - previous[ 0 ] );
            if ( abs( a[ 1 ] - previous[ 1 ] ) != abs( b[ 1 ] - previous[ 1 ] ) ) return abs( a[ 1 ] - previous[ 1 ] ) < abs( b[ 1 ] - previous[ 1 ] );
            return a < b;
        } );
        if ( chosen != previous ) {
            for ( const MeshDensityCell &cell : voxel_connector_path( previous, chosen, dense, valid, false ) ) supported.insert( cell );
        }
        previous = chosen;
    }
    return supported;
}

std::set<MeshDensityCell> ground_mesh_cells( const std::set<MeshDensityCell> &cells, const std::function<int( int, int )> &contact_layer ) {
    if ( cells.empty() ) return cells;
    std::set<MeshDensityCell> grounded = cells;
    int lowest = INT32_MAX;
    std::unordered_map<int64_t, int> counts;
    for ( const MeshDensityCell &cell : cells ) {
        lowest = std::min( lowest, cell[ 2 ] );
        counts[ int64_t( uint32_t( cell[ 0 ] ) ) << 32 | uint32_t( cell[ 1 ] ) ]++;
    }
    std::vector<std::pair<int, int>> candidates;
    for ( const MeshDensityCell &cell : cells )
        if ( cell[ 2 ] == lowest ) candidates.push_back( { cell[ 0 ], cell[ 1 ] } );
    std::sort( candidates.begin(), candidates.end() );
    candidates.erase( std::unique( candidates.begin(), candidates.end() ), candidates.end() );
    const auto count_column = [&]( const std::pair<int, int> &column ) {
        return counts[ int64_t( uint32_t( column.first ) ) << 32 | uint32_t( column.second ) ];
    };
    const auto column = *std::min_element( candidates.begin(), candidates.end(), [&]( const auto &a, const auto &b ) {
        if ( count_column( a ) != count_column( b ) ) return count_column( a ) > count_column( b );
        return a < b;
    } );
    const int target = contact_layer( column.first, column.second );
    for ( int layer = target; layer < lowest; layer++ ) grounded.insert( { column.first, column.second, layer } );
    return grounded;
}

std::set<MeshDensityCell> mesh_tree_density_cells( const std::vector<MeshPoint> &points, const GeometryModel &model, const SceneLoc &loc, int scale,
                                                   double vertical_scale ) {
    const double cell_units = 128.0 / scale;
    const double vertical_units = 128.0 / vertical_scale;
    struct AbsolutePoint {
        double x, y, z;
    };
    std::vector<AbsolutePoint> absolute;
    absolute.reserve( points.size() );
    std::unordered_map<int, std::vector<size_t>> layers;
    for ( size_t i = 0; i < points.size(); i++ ) {
        const MeshPoint &point = points[ i ];
        const double ax = point.x + loc.geometry_pos[ 0 ];
        const double ay = point.y + loc.geometry_pos[ 1 ];
        const double az = point.z + loc.geometry_pos[ 2 ];
        absolute.push_back( { ax, ay, az } );
        const int layer = int( floor( ( ay - 1e-4 ) / vertical_units ) );
        layers[ layer ].push_back( i );
    }
    std::unordered_map<int, std::vector<size_t>> vertex_layers;
    for ( size_t i = 0; i + 2 < model.vertices.size(); i += 3 ) {
        const double ay = model.vertices[ i + 1 ] + loc.geometry_pos[ 1 ];
        const int layer = int( floor( ( ay - 1e-4 ) / vertical_units ) );
        vertex_layers[ layer ].push_back( i / 3 );
    }
    std::set<MeshDensityCell> sparse;
    const double bandwidth = cell_units * 0.75;
    const double merge_distance = cell_units * 0.375;
    for ( const auto &layer_pair : layers ) {
        const int layer = layer_pair.first;
        std::vector<std::array<double, 2>> layer_points;
        for ( size_t index : layer_pair.second ) layer_points.push_back( { absolute[ index ].x, absolute[ index ].z } );
        std::vector<std::array<double, 2>> seed_points;
        auto vertex_it = vertex_layers.find( layer );
        if ( vertex_it != vertex_layers.end() ) {
            for ( size_t vertex_index : vertex_it->second ) {
                seed_points.push_back( { double( model.vertices[ vertex_index * 3 ] ) + loc.geometry_pos[ 0 ], double( model.vertices[ vertex_index * 3 + 2 ] ) + loc.geometry_pos[ 2 ] } );
            }
        }
        const auto centers = mean_shift_centers_2d( layer_points, bandwidth, merge_distance, seed_points.empty() ? nullptr : &seed_points );
        for ( const auto &center : centers ) {
            const int lx = int( floor( center[ 0 ] / cell_units ) );
            const int ly = int( floor( -center[ 1 ] / cell_units ) );
            sparse.insert( { lx, ly, layer } );
        }
    }
    return sparse;
}

bool mesh_direct_kind( const std::string &kind ) {
    return kind == "wall" || kind == "roof" || kind == "rock" || kind == "decor" || kind == "furniture" || kind == "pillar" || kind == "ground_decor" || kind == "generic" || kind == "tree";
}

void replace_with_mesh_voxels( const Scene &scene, const SceneLoc &loc, const std::string &kind, EntryMap &heuristic, MeshOffsetCache &offset_cache ) {
    if ( loc.geometry < 0 || loc.geometry >= int( scene.geometry_models.size() ) || heuristic.empty() || !mesh_direct_kind( kind ) ) return;
    if ( kind == "wall" && wall_block( loc.name, loc.color, loc.tex, loc.tex_color ) == FENCE_GATE ) return;
    // Stone-button locs are deliberately one floor button. Their source mesh's
    // upright renderer bounds would otherwise expand into a tall stack of
    // floating or duplicate buttons.
    if ( stone_button_loc( loc ) ) return;
    const std::shared_ptr<const std::vector<MeshPoint>> points_owner = sample_mesh_model_cached( scene.geometry_models[ loc.geometry ], voxel_scale(), vertical_scale() );
    const std::vector<MeshPoint> &points = *points_owner;
    if ( points.empty() ) return;

    std::unordered_map<uint32_t, int> style_counts;
    std::unordered_map<uint32_t, BlockState> styles_by_key;
    std::unordered_map<PosKey, Entry, PosHash> exact;
    for ( const auto &pair : heuristic ) {
        const uint32_t style_key = uint32_t( pair.second.state.id ) | uint32_t( pair.second.state.rotation ) << 16;
        style_counts[ style_key ]++;
        styles_by_key[ style_key ] = pair.second.state;
        exact[ pair.first ] = pair.second;
    }
    BlockState donor_state = make_state( MAGENTA_WOOL );
    int best = -1;
    for ( const auto &pair : style_counts ) {
        if ( pair.second > best ) {
            best = pair.second;
            donor_state = styles_by_key[ pair.first ];
        }
    }
    const BlockID donor = donor_state.id;

    const int base = base_y();
    const double vscale = vertical_scale();
    const int scale = voxel_scale();
    const auto bbox = bbox_scene_tiles( loc, scale );
    const int sx0 = bbox[ 0 ], sy0 = bbox[ 1 ], sx1 = bbox[ 2 ], sy1 = bbox[ 3 ];
    const int cx = round_half_even( ( sx0 + sx1 + 1 ) / 2.0 );
    const int cy = round_half_even( ( sy0 + sy1 + 1 ) / 2.0 );
    const std::string tree_name = lower( loc.name );
    auto tree_species = kind == "tree" ? tree_blocks( loc.name ) : std::pair<BlockID, BlockID>{ AIR, AIR };
    tree_species.first = darken_block_for_atmosphere( tree_species.first, scene.atmosphere_ambient_at( loc.tile_x, loc.tile_y ) );
    const bool leafless_dead = kind == "tree" && tree_species.second == AIR && ( contains( tree_name, "dead" ) || contains( tree_name, "burnt" ) );
    int tree_max_y = INT32_MAX;
    int tree_contact_y = 0;
    int trunk = 0;
    if ( leafless_dead ) {
        int height = std::max( 1, std::min( 8 * scale, int( ceil( std::max( 1.0, ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0 * vscale ) ) ) ) );
        const int short_tree_height = 3 * scale;
        if ( height > short_tree_height ) height = short_tree_height + int( ceil( ( height - short_tree_height ) * 0.5 ) );
        const ScenePlane &plane = scene.planes[ std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 ) ];
        const int u = std::clamp( cx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( cy, 0, SCENE_SIZE * scale - 1 );
        const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
        tree_contact_y = base + round_half_even( units );
        tree_max_y = tree_contact_y + height;
        const auto dims = loc_tile_dims( loc );
        const double spread_tiles = std::max( dims[ 0 ], dims[ 2 ] );
        const double trunk_ratio = spread_tiles >= 1.5 ? 0.55 : 0.62;
        trunk = std::max( 2, std::min( height - 1, int( ceil( height * trunk_ratio ) ) ) );
    }
    std::unordered_map<PosKey, std::unordered_map<int, int>, PosHash> styles;
    int fast_tx = 0, fast_ty = 0, fast_tz = 0;
    const MeshCellOffsets *fast = mesh_cell_offsets( loc.geometry, points, loc, scale, vscale, offset_cache, fast_tx, fast_ty, fast_tz );
    const size_t row_count = fast != nullptr ? fast->cells.size() : points.size();
    const ScenePlane &plane = scene.planes[ std::clamp( int( loc.level ), 0, SCENE_PLANES - 1 ) ];

    auto quantize_row = [&]( size_t row_index, int &lx, int &ly, int &yy, int &style, int &layer ) {
        if ( fast != nullptr ) {
            const MeshCellPoint &row = fast->cells[ row_index ];
            lx = row.x + fast_tx;
            ly = row.y + fast_ty;
            layer = row.z + fast_tz;
            yy = layer + base + 1;
            style = row.style;
        } else {
            const MeshPoint &point = points[ row_index ];
            const double ax = point.x + loc.geometry_pos[ 0 ];
            const double ay = point.y + loc.geometry_pos[ 1 ];
            const double az = point.z + loc.geometry_pos[ 2 ];
            lx = int( floor( ax / 128.0 * scale ) );
            ly = int( floor( -az / 128.0 * scale ) );
            const double wy = base + ay / 128.0 * vscale + 1.0;
            yy = int( floor( wy - 1e-4 ) );
            layer = yy - base - 1;
            style = point.style;
        }
    };
    auto contact_for = [&]( int lx, int ly, bool exact_contact ) {
        if ( exact_contact ) {
            const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
            const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
            const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
            return base + round_half_even( units );
        }
        const int tx = std::clamp( lx / scale, 0, SCENE_SIZE - 1 );
        const int ty = std::clamp( ly / scale, 0, SCENE_SIZE - 1 );
        const double units = ( -corner_height( plane, tx, ty ) / 128.0 ) * vscale;
        return base + round_half_even( units );
    };
    auto ceiling_for = [&]( int lx, int ly ) {
        if ( loc.level + 1 >= SCENE_PLANES ) return INT32_MIN;
        const ScenePlane &upper = scene.planes[ loc.level + 1 ];
        const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
        const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
        if ( terrain_surface( scene, u, v, loc.level + 1, scale ) == AIR ) return INT32_MIN;
        const double units = ( -subtile_height( upper, u, v, scale ) / 128.0 ) * vscale;
        return base + round_half_even( units );
    };
    auto mesh_cell_visible = [&]( int lx, int ly, int yy, bool exact_contact ) {
        const int contact = contact_for( lx, ly, exact_contact );
        // Flat sheets on upper levels are floor/ceiling surfaces themselves;
        // their meshes intentionally sit just below the plane contact row.
        const bool upper_flat_sheet = loc.level > 0 && ( loc.shape == 10 || loc.shape == 11 ) && loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] <= 8;
        // Level-0 cells at the surface row are buried under terrain; on upper
        // levels the same row is the floor surface the loc stands on.
        if ( !upper_flat_sheet && yy < contact + ( loc.level > 0 ? 0 : 1 ) ) return false;
        const int ceiling = ceiling_for( lx, ly );
        return ceiling == INT32_MIN || yy < ceiling || kind == "stairs" || kind == "roof";
    };
    auto insert_style = [&]( int lx, int ly, int yy, int style ) {
        const int x = int( round( world_x_from_rs_subtile( scene.origin_x, lx ) ) );
        const int z = int( round( world_z_from_rs_subtile( scene.origin_y, ly ) ) );
        styles[ PosKey{ x, yy, z } ][ style ]++;
    };

    if ( leafless_dead ) {
        std::set<MeshDensityCell> dense_keys;
        for ( size_t row_index = 0; row_index < row_count; row_index++ ) {
            int lx, ly, yy, style, layer;
            quantize_row( row_index, lx, ly, yy, style, layer );
            dense_keys.insert( { lx, ly, layer } );
        }
        const std::set<MeshDensityCell> sparse_cells = mesh_tree_density_cells( points, scene.geometry_models[ loc.geometry ], loc, scale, vscale );
        auto density_cell_visible = [&]( const MeshDensityCell &cell ) {
            const int yy = cell[ 2 ] + base + 1;
            return yy <= tree_max_y && mesh_cell_visible( cell[ 0 ], cell[ 1 ], yy, true );
        };
        std::set<MeshDensityCell> visible_sparse;
        std::set<MeshDensityCell> visible_dense;
        for ( const MeshDensityCell &cell : sparse_cells )
            if ( density_cell_visible( cell ) ) visible_sparse.insert( cell );
        for ( const MeshDensityCell &cell : dense_keys )
            if ( density_cell_visible( cell ) ) visible_dense.insert( cell );
        visible_sparse = ground_mesh_cells( visible_sparse, [&]( int lx, int ly ) {
            const int u = std::clamp( lx, 0, SCENE_SIZE * scale - 1 );
            const int v = std::clamp( ly, 0, SCENE_SIZE * scale - 1 );
            const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
            return round_half_even( units );
        } );
        std::set<MeshDensityCell> connected_sparse = connect_sparse_mesh_cells( visible_sparse, visible_dense, density_cell_visible );
        const int trunk_top_layer = tree_contact_y + trunk - base - 1;
        connected_sparse = support_mesh_trunk_cells( connected_sparse, trunk_top_layer, visible_dense, density_cell_visible );
        for ( const MeshDensityCell &cell : connected_sparse ) insert_style( cell[ 0 ], cell[ 1 ], cell[ 2 ] + base + 1, 0 );
    } else {
        for ( size_t row_index = 0; row_index < row_count; row_index++ ) {
            int lx, ly, yy, style, layer;
            quantize_row( row_index, lx, ly, yy, style, layer );
            if ( yy > tree_max_y || !mesh_cell_visible( lx, ly, yy, false ) ) continue;
            insert_style( lx, ly, yy, style );
        }
    }
    if ( styles.empty() ) return;

    EntryMap mesh_entries;
    for ( const auto &cell : styles ) {
        int style = 0, count = -1;
        for ( const auto &sc : cell.second ) {
            if ( sc.second > count ) {
                count = sc.second;
                style = sc.first;
            }
        }
        Entry entry{ cell.first.x, cell.first.y, cell.first.z, donor_state };
        auto exact_it = exact.find( cell.first );
        if ( block_definition_get_definition( donor )->custom_shape != BLOCK_CUSTOM_SHAPE_NONE ) {
            // Scatter templates repeat across the 2x2 voxel cells an RS tile
            // becomes at the default bridge scale. A deterministic per-cell
            // yaw moves their small boxes into different quadrants instead of
            // stamping the same miniature arrangement four times.
            const uint32_t hash = uint32_t( cell.first.x ) * 0x9e3779b1u ^ uint32_t( cell.first.z ) * 0x85ebca6bu;
            entry.state.rotation = static_cast<unsigned char>( ( donor_state.rotation + ( hash & 3 ) ) & 3 );
        } else if ( kind == "tree" && tree_species.second != AIR ) {
            // The heuristic tree writes a full-height trunk before its small
            // canopy, so using it as an exact-state override hides most mesh
            // foliage behind wood. Mesh material evidence is better. Leaf
            // planes are sparse compared with the solid trunk, though: count
            // foliage faces double and black canopy-shade faces as weak
            // foliage, then let foliage win mixed boundary cells.
            int leaf_score = 0;
            int wood_score = 0;
            for ( const auto &sc : cell.second ) {
                const int leaf_weight = tree_mesh_leaf_weight( sc.first );
                if ( leaf_weight > 0 ) leaf_score += sc.second * leaf_weight;
                else wood_score += sc.second;
            }
            const unsigned char rotation = exact_it != exact.end() ? exact_it->second.state.rotation : donor_state.rotation;
            const bool waterlogged = exact_it != exact.end() ? exact_it->second.state.waterlogged != 0 : donor_state.waterlogged != 0;
            const BlockID block = leaf_score >= wood_score ? tree_species.second : tree_species.first;
            entry.state = make_state( block, rotation, waterlogged );
        } else if ( exact_it != exact.end() ) {
            entry.state = exact_it->second.state;
        } else if ( kind == "tree" ) {
            const int hsl = style & 0xffff;
            BlockID block = donor;
            if ( hsl > 0 ) block = tree_species.first;
            entry.state = make_state( block, donor_state.rotation, donor_state.waterlogged != 0 );
        }
        entry.priority = entry_priority( entry.state.id );
        mesh_entries[ cell.first ] = entry;
    }
    if ( !mesh_entries.empty() ) heuristic = std::move( mesh_entries );
}

// One level-0 terrain column: the surface y and the block the "soil" band
// just under it repeats. load_chunk_from_scenes turns these into solid fill
// (soil band, thin stone band, then bedrock) down to the bottom of whatever
// chunk is being written, so no void ever exists under the terrain shell.
struct GroundColumn {
    int32_t top;
    BlockID soil;
};

BlockID fill_block( const GroundColumn &col, int y ) {
    if ( y >= col.top - SOIL_DEPTH ) return col.soil;
    if ( y >= col.top - SOIL_DEPTH - STONE_DEPTH ) return DEEP_BLOCK;
    return BEDROCK;
}

void voxelize_terrain( const Scene &scene, EntryMap &entries, std::vector<GroundColumn> &ground, int scale ) {
    const double vscale = vertical_scale();
    const int base = base_y();
    const int W = SCENE_SIZE * scale;
    const int x0 = int( world_x_from_rs_subtile( scene.origin_x, 0 ) );
    const int z0 = int( world_z_from_rs_subtile( scene.origin_y, 0 ) );
    if ( ground.empty() ) ground.assign( W * W, GroundColumn{ 0, DIRT } );
    for ( int level = 0; level < SCENE_PLANES; level++ ) {
        const ScenePlane &plane = scene.planes[ level ];
        for ( int u = 0; u < W; u++ ) {
            for ( int v = 0; v < W; v++ ) {
                const BlockID surface = darken_block_for_atmosphere( terrain_surface( scene, u, v, level, scale ),
                    scene.atmosphere_ambient_at( u / scale, v / scale ) );
                if ( surface == AIR && level > 0 ) continue;
                const double units = ( -subtile_height( plane, u, v, scale ) / 128.0 ) * vscale;
                const int top_y = base + round_half_even( units );
                if ( surface != AIR ) put_entry( entries, x0 + u, top_y, z0 - v, surface, 0, false, 0 );
                if ( level != 0 ) continue;
                ground[ u * W + v ] = GroundColumn{ top_y, surface == AIR ? DIRT : soil_block( surface ) };
            }
        }
    }
}

struct VoxelZone {
    // Static half: terrain + locs the server can't mutate. This is also the
    // restore target when a live dynamic loc disappears — the role the Python
    // bridge's SceneUnderlay played.
    std::vector<Entry> dense_static;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid_static;
    // Dynamic half: mutable locs (trees, doors, rocks, …) at their cached
    // state. Chunk generation writes it as the baseline; the live overlay only
    // stores deviations from it.
    std::vector<Entry> dense_dyn;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid_dyn;
    std::vector<GroundColumn> ground;
};


int64_t voxel_grid_key( int x, int z ) {
    constexpr int cell = 8;
    const int gx = floor_div_pos( x, cell );
    const int gz = floor_div_pos( z, cell );
    return ( int64_t( uint32_t( gx ) ) << 32 ) | uint32_t( gz );
}

void index_entries( const EntryMap &entries, std::vector<Entry> &dense, std::unordered_map<int64_t, std::vector<uint32_t>> &grid ) {
    dense.reserve( entries.size() );
    for ( const auto &pair : entries ) dense.push_back( pair.second );
    for ( uint32_t i = 0; i < dense.size(); i++ ) {
        grid[ voxel_grid_key( dense[ i ].x, dense[ i ].z ) ].push_back( i );
    }
}

struct VoxelCache {
    std::mutex mutex;
    std::list<std::pair<int64_t, std::shared_ptr<const VoxelZone>>> lru;
    std::unordered_map<int64_t, std::list<std::pair<int64_t, std::shared_ptr<const VoxelZone>>>::iterator> index;
    std::unordered_map<int64_t, std::shared_ptr<std::mutex>> zone_mutexes;
};

VoxelCache &voxel_cache() {
    static VoxelCache c;
    return c;
}

int64_t scene_key( const Scene &scene ) {
    return ( int64_t( uint32_t( scene.zone_x ) ) << 32 ) | uint32_t( scene.zone_y );
}

std::shared_ptr<const VoxelZone> voxelize_zone_cached( const std::shared_ptr<const Scene> &scene ) {
    VoxelCache &c = voxel_cache();
    const int64_t key = scene_key( *scene );
    std::shared_ptr<std::mutex> zone_mutex;
    {
        std::lock_guard<std::mutex> lock( c.mutex );
        auto existing = c.index.find( key );
        if ( existing != c.index.end() ) {
            auto it = existing->second;
            c.lru.splice( c.lru.begin(), c.lru, it );
            return it->second;
        }
        zone_mutex = c.zone_mutexes[ key ];
        if ( zone_mutex == nullptr ) {
            zone_mutex = std::make_shared<std::mutex>();
            c.zone_mutexes[ key ] = zone_mutex;
        }
    }

    // Terrain workers voxelize distinct scene zones concurrently. The per-zone
    // mutex only deduplicates simultaneous requests for the same zone; holding
    // the global cache mutex across sampling would serialize the worker pool.
    std::lock_guard<std::mutex> zone_lock( *zone_mutex );
    {
        std::lock_guard<std::mutex> lock( c.mutex );
        auto existing = c.index.find( key );
        if ( existing != c.index.end() ) {
            auto it = existing->second;
            c.lru.splice( c.lru.begin(), c.lru, it );
            return it->second;
        }
    }

    auto zone = std::make_shared<VoxelZone>();
    EntryMap static_entries, dyn_entries;
    voxelize_terrain( *scene, static_entries, zone->ground, voxel_scale() );
    voxelize_scene_entries( *scene, static_entries, dyn_entries );
    index_entries( static_entries, zone->dense_static, zone->grid_static );
    index_entries( dyn_entries, zone->dense_dyn, zone->grid_dyn );
    std::shared_ptr<const VoxelZone> immutable = zone;
    std::lock_guard<std::mutex> lock( c.mutex );
    c.index.erase( key );
    c.lru.emplace_front( key, immutable );
    c.index[ key ] = c.lru.begin();
    constexpr size_t max_zones = 48;
    while ( c.lru.size() > max_zones ) {
        c.index.erase( c.lru.back().first );
        c.lru.pop_back();
    }
    return immutable;
}

// Non-blocking probe for the decoded VoxelZone — never voxelizes. The game
// thread uses this (with peek_zone) to defer live-scene application until the
// prefetch pool has warmed the zones it needs.
std::shared_ptr<const VoxelZone> peek_voxel_zone( const Scene &scene ) {
    VoxelCache &c = voxel_cache();
    std::lock_guard<std::mutex> lock( c.mutex );
    const auto existing = c.index.find( scene_key( scene ) );
    if ( existing == c.index.end() ) return nullptr;
    auto it = existing->second;
    c.lru.splice( c.lru.begin(), c.lru, it );
    return it->second;
}

// ---- live loc overlay ------------------------------------------------------
// The live scene (REPGAME_2009SCAPE_LIVE) carries the server's current loc
// state — varp/multi-loc swaps and zone-packet adds/removals. Each new record
// is voxelized here with the same loc_entries/mesh path the static zones use
// and diffed against the baked dynamic state. Only deviations become a
// world-cell overlay: unchanged cache scenery costs no writes, changed or
// server-added locs override the bake, and removed locs leave overlay
// tombstones restoring the static zone's non-dynamic content.

struct LiveLocEntries {
    EntryMap entries;
    bool door = false;
};

struct LiveOverlay {
    std::mutex mutex;
    // Live deviations from the baked dynamic state per world cell — what chunk
    // generation writes on top of the full baked scene. Guarded by mutex
    // (terrain workers read it during chunk generation).
    std::unordered_map<PosKey, BlockState, PosHash> cells;
    // cells bucketed by grid cell so chunk generation only scans its footprint.
    std::unordered_map<int64_t, std::vector<PosKey>> buckets;
    // Cells write_bulk_cell failed on — retried each poll against the current
    // target (the Python bridge's commit_observed 'failed' set).
    std::unordered_set<PosKey, PosHash> pending;
    // Game-thread-only: per-loc-entry cache keyed by the fields that feed
    // loc_entries + mesh sampling; cleared when the scene origin shifts.
    std::unordered_map<uint64_t, LiveLocEntries> loc_cache;
    int32_t cache_origin_x = INT32_MIN;
    int32_t cache_origin_y = 0;
    // Scene-origin settling: the Python mirror skipped diffing for a moment
    // after the scene frame shifted so half-streamed edges aren't mirrored.
    int32_t settle_origin_x = INT32_MIN;
    int32_t settle_origin_y = 0;
    std::chrono::steady_clock::time_point origin_changed_at;
    bool origin_pending = false;
    // Game-thread-only: a taken live scene whose zones aren't all cached yet —
    // retried every tick until live_apply_scene accepts it.
    std::shared_ptr<const Scene> deferred;
};

LiveOverlay &live_overlay() {
    static LiveOverlay ov;
    return ov;
}

uint64_t live_loc_key( const Scene &scene, const SceneLoc &loc ) {
    uint64_t h = 14695981039346656037ull;
    const int32_t fields[] = { scene.origin_x,   scene.origin_y,   loc.id,
        loc.type_id,          loc.level,          loc.tile_x,      loc.tile_y,
        loc.pos_x,            loc.pos_y,          loc.shape,       loc.rotation,
        loc.interactive ? 1 : 0, loc.animated ? 1 : 0,
        loc.min_bounds[ 0 ],  loc.min_bounds[ 1 ], loc.min_bounds[ 2 ],
        loc.max_bounds[ 0 ],  loc.max_bounds[ 1 ], loc.max_bounds[ 2 ],
        loc.color,            loc.tex,            loc.tex_color,   loc.fill,
        loc.blockwalk,        int32_t( atmosphere_tier( scene.atmosphere_ambient_at( loc.tile_x, loc.tile_y ) ) ),
        loc.geometry,         loc.geometry_pos[ 0 ], loc.geometry_pos[ 1 ], loc.geometry_pos[ 2 ] };
    h = fnv1a_update( h, fields, sizeof( fields ) );
    h = fnv1a_update( h, loc.name.data(), loc.name.size() );
    h = fnv1a_update( h, loc.options_joined.data(), loc.options_joined.size() );
    return h;
}

const LiveLocEntries &live_loc_entries( const Scene &scene, const SceneLoc &loc, LiveOverlay &ov, MeshOffsetCache &offset_cache ) {
    const uint64_t key = live_loc_key( scene, loc );
    const auto existing = ov.loc_cache.find( key );
    if ( existing != ov.loc_cache.end() ) return existing->second;
    LiveLocEntries computed;
    loc_entries( scene, loc, computed.entries );
    const std::string kind = classify_voxel_loc_impl( loc );
    computed.door = kind == "door";
    replace_with_mesh_voxels( scene, loc, kind, computed.entries, offset_cache );
    if ( kind == "roof" ) roof_stair_edges( computed.entries );
    thin_short_grass( computed.entries );
    return ov.loc_cache.emplace( key, std::move( computed ) ).first->second;
}

bool states_equal( const BlockState &a, const BlockState &b ) {
    return a.id == b.id && a.rotation == b.rotation && a.display_id == b.display_id;
}

// The fallback fill generation writes for cells no fetched zone covers.
BlockState flat_fallback_state( int y ) {
    return make_state( y <= flat_y() ? SANDSTONE : AIR );
}

// What chunk generation puts at this cell without the live overlay — the
// restore target when a live loc disappears: the covering zone's non-dynamic
// content, or the flat fallback when the cell is outside every fetched zone.

// Peek-only: reports the cached baked state without socket or voxelization
// work. Returns false when the covering zone (or its VoxelZone) isn't cached;
// callers either prefetch-and-defer (live apply) or skip the cell.
bool static_state_at( int x, int y, int z, BlockState &out ) {
    const int tx = int( std::floor( rs_tile_x_from_world_x( x ) ) );
    const int ty = int( std::floor( rs_tile_y_from_world_z( z ) ) );
    std::shared_ptr<const Scene> scene;
    if ( !peek_zone( zone_index_for_tile_x( tx ), zone_index_for_tile_y( ty ), scene ) ) return false;
    if ( scene == nullptr ) {
        out = flat_fallback_state( y );
        return true;
    }
    const std::shared_ptr<const VoxelZone> zone = peek_voxel_zone( *scene );
    if ( zone == nullptr ) return false;
    const auto bucket = zone->grid_static.find( voxel_grid_key( x, z ) );
    if ( bucket != zone->grid_static.end() ) {
        for ( const uint32_t index : bucket->second ) {
            const Entry &entry = zone->dense_static[ index ];
            if ( entry.x == x && entry.y == y && entry.z == z ) {
                out = entry.state;
                return true;
            }
        }
    }
    if ( !zone->ground.empty() ) {
        const int scale = voxel_scale();
        const int W = SCENE_SIZE * scale;
        const int off_x = ( scene->origin_x - BAKE_ANCHOR_X - SCENE_HALF ) * scale;
        const int off_z = ( BAKE_ANCHOR_Y - scene->origin_y + SCENE_HALF ) * scale;
        const int u = x - off_x;
        const int v = off_z - z;
        if ( u >= 0 && u < W && v >= 0 && v < W ) {
            const GroundColumn &col = zone->ground[ u * W + v ];
            out = make_state( y < col.top ? fill_block( col, y ) : AIR );
            return true;
        }
    }
    out = flat_fallback_state( y );
    return true;
}

// The zone lattice cells a live-scene apply touches: the stable interior
// padded by the live margin so edge-spanning models are part of the same
// baseline chunk writes. Also the set static_state_at lookups stay inside.
std::vector<std::pair<int, int>> live_covering_zones( int x1, int z1, int x2, int z2 ) {
    const int scale = voxel_scale();
    const int pad = 12 * scale;
    const double tx_a = rs_tile_x_from_world_x( x1 - pad );
    const double tx_b = rs_tile_x_from_world_x( x2 + pad );
    const double ty_a = rs_tile_y_from_world_z( z1 - pad );
    const double ty_b = rs_tile_y_from_world_z( z2 + pad );
    const int tx_lo = int( std::floor( std::min( tx_a, tx_b ) ) );
    const int tx_hi = int( std::floor( std::max( tx_a, tx_b ) ) );
    const int ty_lo = int( std::floor( std::min( ty_a, ty_b ) ) );
    const int ty_hi = int( std::floor( std::max( ty_a, ty_b ) ) );
    const int zx0 = zone_index_for_tile_x( tx_lo );
    const int zx1 = zone_index_for_tile_x( tx_hi );
    const int zy0 = zone_index_for_tile_y( ty_lo );
    const int zy1 = zone_index_for_tile_y( ty_hi );

    std::vector<std::pair<int, int>> zones;
    for ( int zx = std::min( zx0, zx1 ); zx <= std::max( zx0, zx1 ); zx += 13 ) {
        for ( int zy = std::min( zy0, zy1 ); zy <= std::max( zy0, zy1 ); zy += 13 ) {
            zones.emplace_back( zx, zy );
        }
    }
    return zones;
}

// Collect the baked dynamic-loc state covering the live scene's stable
// interior. Peek-only: zones not yet cached contribute nothing (live apply
// prefetches and defers until every covering zone is ready).
bool baked_dynamic_entries( int x1, int z1, int x2, int z2, EntryMap &baked ) {
    bool any = false;
    for ( const std::pair<int, int> &zone_coord : live_covering_zones( x1, z1, x2, z2 ) ) {
        std::shared_ptr<const Scene> zone_scene;
        // A zone that won't fetch contributes no baked entries; its cells
        // diff against the flat fallback via static_state_at instead.
        if ( !peek_zone( zone_coord.first, zone_coord.second, zone_scene ) || zone_scene == nullptr ) continue;
        const std::shared_ptr<const VoxelZone> zone = peek_voxel_zone( *zone_scene );
        if ( zone == nullptr ) continue;
        any = true;
        for ( const Entry &entry : zone->dense_dyn ) {
            const PosKey pos{ entry.x, entry.y, entry.z };
            if ( pos.x >= x1 && pos.x <= x2 && pos.z >= z1 && pos.z <= z2 ) merge_entry( baked, entry );
        }
    }
    return any;
}

// Returns false when the scene must be retried later: still settling after an
// origin shift, or some covering zone isn't fetched/voxelized yet (those are
// prefetched here so a retry never blocks the game thread on the socket).
bool live_apply_scene( World &world, const Scene &scene ) {
    LiveOverlay &ov = live_overlay();
    const auto now = std::chrono::steady_clock::now();
    if ( scene.origin_x != ov.settle_origin_x || scene.origin_y != ov.settle_origin_y ) {
        if ( ov.settle_origin_x != INT32_MIN ) {
            ov.origin_changed_at = now;
            ov.origin_pending = true;
        }
        ov.settle_origin_x = scene.origin_x;
        ov.settle_origin_y = scene.origin_y;
    }
    if ( ov.origin_pending ) {
        if ( now - ov.origin_changed_at < std::chrono::milliseconds( 2500 ) ) return false;
        ov.origin_pending = false;
    }

    const int scale = voxel_scale();
    // The outer map squares of the live scene oscillate while streaming — only
    // the stable interior is write-authoritative (Python: 12 * scale margin).
    const int margin = 12 * scale;
    const int x_lo = int( std::lround( world_x_from_rs_subtile( scene.origin_x, 0 ) ) );
    const int x_hi = int( std::lround( world_x_from_rs_subtile( scene.origin_x, SCENE_SIZE * scale - 1 ) ) );
    const int z_lo = int( std::lround( world_z_from_rs_subtile( scene.origin_y, SCENE_SIZE * scale - 1 ) ) );
    const int z_hi = int( std::lround( world_z_from_rs_subtile( scene.origin_y, 0 ) ) );
    const int x1 = std::min( x_lo, x_hi ) + margin, x2 = std::max( x_lo, x_hi ) - margin;
    const int z1 = std::min( z_lo, z_hi ) + margin, z2 = std::max( z_lo, z_hi ) - margin;
    const auto in_region = [x1, x2, z1, z2]( const PosKey &p ) { return p.x >= x1 && p.x <= x2 && p.z >= z1 && p.z <= z2; };

    // Readiness gate: every covering zone must already be fetched (peek_zone)
    // and, when present, voxelized (peek_voxel_zone) — everything below is
    // peek-only so the game thread never blocks on a socket round-trip or a
    // full zone voxelization. Missing pieces are queued on the prefetch pool
    // and the scene is deferred to a later tick.
    std::vector<std::pair<int, int>> missing;
    for ( const std::pair<int, int> &zone_coord : live_covering_zones( x1, z1, x2, z2 ) ) {
        std::shared_ptr<const Scene> zone_scene;
        if ( peek_zone( zone_coord.first, zone_coord.second, zone_scene ) &&
             ( zone_scene == nullptr || peek_voxel_zone( *zone_scene ) != nullptr ) ) {
            continue;
        }
        missing.push_back( zone_coord );
    }
    if ( !missing.empty() ) {
        prefetch_zones( missing );
        return false;
    }

    // loc_entries resolves against the scene origin; a frame shift re-keys
    // every loc.
    if ( scene.origin_x != ov.cache_origin_x || scene.origin_y != ov.cache_origin_y ) {
        ov.loc_cache.clear();
        ov.cache_origin_x = scene.origin_x;
        ov.cache_origin_y = scene.origin_y;
    }

    EntryMap desired;
    std::vector<const EntryMap *> door_maps;
    MeshOffsetCache offset_cache;
    for ( const SceneLoc &loc : scene.locs ) {
        if ( !dynamic_loc( loc ) ) continue;
        const LiveLocEntries &cached = live_loc_entries( scene, loc, ov, offset_cache );
        if ( cached.door ) {
            door_maps.push_back( &cached.entries );
        } else {
            for ( const auto &pair : cached.entries ) merge_entry( desired, pair.second );
        }
    }
    for ( const EntryMap *doors : door_maps ) {
        for ( const auto &pair : *doors ) merge_entry( desired, pair.second );
    }

    EntryMap baked;
    // No covering zone has map data: nothing to diff against, drop the scene.
    if ( !baked_dynamic_entries( x1, z1, x2, z2, baked ) ) return true;

    std::unordered_set<PosKey, PosHash> positions;
    for ( const auto &pair : desired ) {
        if ( in_region( pair.first ) ) positions.insert( pair.first );
    }
    for ( const auto &pair : baked ) positions.insert( pair.first );
    {
        std::lock_guard<std::mutex> lock( ov.mutex );
        for ( const auto &pair : ov.cells ) {
            if ( in_region( pair.first ) ) positions.insert( pair.first );
        }
        for ( const PosKey &pos : ov.pending ) {
            if ( in_region( pos ) ) positions.insert( pos );
        }
    }

    // Resolve every needed restore-target state before taking ov.mutex:
    // static_state_at is peek-only but still walks the zone caches, and terrain
    // workers block on this same mutex during chunk generation.
    std::unordered_map<PosKey, BlockState, PosHash> static_states;
    for ( const PosKey &pos : positions ) {
        if ( desired.find( pos ) != desired.end() && baked.find( pos ) != baked.end() ) continue;
        BlockState state;
        if ( static_state_at( pos.x, pos.y, pos.z, state ) ) static_states[ pos ] = state;
    }

    bool wrote = false;
    {
        std::lock_guard<std::mutex> lock( ov.mutex );

        const auto record = [&]( const PosKey &pos, const BlockState &state ) {
            if ( ov.cells.find( pos ) == ov.cells.end() ) {
                ov.buckets[ voxel_grid_key( pos.x, pos.z ) ].push_back( pos );
            }
            ov.cells[ pos ] = state;
        };
        const auto drop = [&]( const PosKey &pos ) {
            ov.cells.erase( pos );
            ov.pending.erase( pos );
            const int64_t key = voxel_grid_key( pos.x, pos.z );
            const auto bucket = ov.buckets.find( key );
            if ( bucket == ov.buckets.end() ) return;
            std::vector<PosKey> &keys = bucket->second;
            keys.erase( std::remove( keys.begin(), keys.end(), pos ), keys.end() );
            if ( keys.empty() ) ov.buckets.erase( bucket );
        };
        // Mirror a target state into a loaded chunk; failures queue for retry.
        // Unloaded chunks skip the write — chunk generation applies the
        // overlay (or the baked/static baseline, for removals) when they arrive.
        const auto apply = [&]( const PosKey &pos, const BlockState &state ) {
            const glm::ivec3 gpos( pos.x, pos.y, pos.z );
            const BlockState prev = world.get_loaded_block( gpos );
            if ( prev.id >= LAST_BLOCK_ID || states_equal( prev, state ) ) {
                ov.pending.erase( pos );
                return;
            }
            if ( world.write_bulk_cell( gpos, state ) ) {
                ov.pending.erase( pos );
                wrote = true;
            } else {
                ov.pending.insert( pos );
            }
        };

        const auto static_cached = [&]( const PosKey &pos, BlockState &out ) {
            const auto existing = static_states.find( pos );
            if ( existing == static_states.end() ) return false;
            out = existing->second;
            return true;
        };

        // Chunk generation starts with the cache's dynamic locs. The overlay
        // therefore only needs cells where the authoritative live scene
        // deviates from that bake: a live-only object, a changed object, or a
        // tombstone restoring non-dynamic content where a baked object was
        // removed. Cache-identical cells cost no writes at all.
        for ( const PosKey &pos : positions ) {
            BlockState final_state;
            const auto live = desired.find( pos );
            if ( live != desired.end() ) {
                final_state = live->second.state;
            } else if ( !static_cached( pos, final_state ) ) {
                continue;
            }

            BlockState baseline;
            const auto baked_entry = baked.find( pos );
            if ( baked_entry != baked.end() ) {
                baseline = baked_entry->second.state;
            } else if ( !static_cached( pos, baseline ) ) {
                continue;
            }

            const auto existing = ov.cells.find( pos );
            if ( states_equal( final_state, baseline ) ) {
                if ( existing != ov.cells.end() ) {
                    apply( pos, final_state );
                    drop( pos );
                }
                continue;
            }
            if ( existing != ov.cells.end() && states_equal( existing->second, final_state ) ) continue;
            apply( pos, final_state );
            record( pos, final_state );
        }
    }
    if ( wrote ) world.finish_bulk_writes();
    return true;
}

} // namespace

int pack_mesh_style( int color, int texture, int alpha ) {
    return ( color & 0xffff ) | ( texture >= 0 ? 0x10000 | ( ( texture + 1 ) & 0x1fff ) << 18 : 0 ) | ( alpha != 0 ? 0x20000 : 0 );
}

int tree_mesh_leaf_weight( int style ) {
    const int hsl = style & 0xffff;
    const int texture = ( style & 0x10000 ) != 0 ? ( ( style >> 18 ) & 0x1fff ) - 1 : -1;
    // Cache canopy textures: 8 for normal/oak, 29 for tropical, and 30
    // for the Tirannwn tree mesh. White-tinted faces lack a green hue.
    if ( texture == 8 || texture == 29 || texture == 30 ) return 2;
    if ( hsl == 0 ) return 1;
    const auto rgb = hsl16_to_rgb( hsl );
    return rgb[ 1 ] > rgb[ 0 ] * 1.20 && rgb[ 1 ] > rgb[ 2 ] * 1.10 ? 2 : 0;
}

std::string classify_voxel_loc( const SceneLoc &loc ) {
    return classify_voxel_loc_impl( loc );
}

// Reshape the raw bottom-slab roof sheet into the standard Minecraft roof
// look: each column's top cell facing a higher neighbour column becomes a
// bottom-half stair whose full-height step sits against the rise, so rows
// of them form a continuous half-step slope ascending toward the ridge;
// ridges, flat eaves and flat interior cells stay bottom slabs; and any
// roof cell buried under another roof cell in its own column becomes the
// roof's solid material, sealing the half-gap in stacked columns. Stair
// corner shapes (hip outer/inner corners) still derive live from the
// neighbouring stairs.
void roof_stair_edges( EntryMap &entries ) {
    std::unordered_map<int64_t, std::vector<int>> columns;
    columns.reserve( entries.size() );
    for ( const auto &pair : entries ) {
        columns[ ( int64_t( uint32_t( pair.first.x ) ) << 32 ) | uint32_t( pair.first.z ) ].push_back( pair.first.y );
    }
    // Direction index order matches the stair rotation bits: 0=-z, 1=+x, 2=+z, 3=-x.
    const int dxs[] = { 0, 1, 0, -1 };
    const int dzs[] = { -1, 0, 1, 0 };
    for ( auto &pair : entries ) {
        const Block *def = block_definition_get_definition( pair.second.state.id );
        if ( def == nullptr || !def->is_slab ) continue;
        const BlockID stair = stair_variant( pair.second.state.id );
        if ( stair == pair.second.state.id || !block_definition_get_definition( stair )->is_stairs ) continue;
        const PosKey &p = pair.first;
        const auto self = columns.find( ( int64_t( uint32_t( p.x ) ) << 32 ) | uint32_t( p.z ) );
        bool buried = false;
        for ( const int ny : self->second ) buried = buried || ny > p.y;
        if ( buried ) {
            // Lower cell in a stacked column: fill solid so no half-gap or
            // slab profile shows between the tiers.
            pair.second.state = make_state( roof_fill_block( pair.second.state.id ) );
            continue;
        }
        int uphill = -1, uphill_rise = 0;
        for ( int d = 0; d < 4; d++ ) {
            const int64_t key = ( int64_t( uint32_t( p.x + dxs[ d ] ) ) << 32 ) | uint32_t( p.z + dzs[ d ] );
            const auto column = columns.find( key );
            if ( column == columns.end() ) continue;
            int max_ny = -( 1 << 30 );
            for ( const int ny : column->second ) max_ny = std::max( max_ny, ny );
            if ( max_ny - p.y > uphill_rise ) {
                uphill_rise = max_ny - p.y;
                uphill = d;
            }
        }
        if ( uphill >= 0 ) {
            // Bottom stair ascending the slope: its tall step seals the
            // under-slab band of the higher neighbour.
            pair.second.state = make_state( stair, uphill );
        } else {
            pair.second.state = make_state( pair.second.state.id, 0 );
        }
    }
}

void voxelize_scene_entries( const Scene &scene, EntryMap &static_entries, EntryMap &dyn_entries ) {
    EntryMap roof_entries;
    std::vector<EntryMap> static_door_maps, dyn_door_maps;
    std::vector<std::pair<Entry, bool>> deferred_ground_stones;
    MeshOffsetCache offset_cache;
    for ( const SceneLoc &loc : scene.locs ) {
        EntryMap loc_map;
        loc_entries( scene, loc, loc_map );
        const std::string kind = classify_voxel_loc_impl( loc );
        replace_with_mesh_voxels( scene, loc, kind, loc_map, offset_cache );
        thin_short_grass( loc_map );
        const bool dyn = dynamic_loc( loc );
        // Dynamic roof locs get no union pass below — the static zone is only
        // their restore target — so they take the per-loc edge pass the live
        // overlay also produces.
        if ( kind == "roof" && dyn ) roof_stair_edges( loc_map );
        EntryMap &target = dyn ? dyn_entries : static_entries;
        if ( kind == "door" ) {
            ( dyn ? dyn_door_maps : static_door_maps ).push_back( std::move( loc_map ) );
        } else {
            const bool ground_stones = stone_button_loc( loc );
            for ( const auto &pair : loc_map ) {
                const Block *pair_def = block_definition_get_definition( pair.second.state.id );
                if ( ground_stones && pair_def != nullptr && pair_def->is_button ) {
                    deferred_ground_stones.emplace_back( pair.second, dyn );
                } else {
                    merge_entry( target, pair.second );
                }
            }
            if ( kind == "roof" && !dyn ) {
                for ( const auto &pair : loc_map ) merge_entry( roof_entries, pair.second );
            }
        }
    }
    // Roof tiers of one building are separate locs: re-run the edge pass on
    // their union so steps between locs get sealed too. Static roofs get only
    // this pass: an RS roof piece is one tile, so per-loc every side where a
    // neighbouring loc continues the roof reads as open and the stair would
    // face an arbitrary seam direction; the union sees the real eaves.
    if ( !roof_entries.empty() ) {
        roof_stair_edges( roof_entries );
        for ( const auto &pair : roof_entries ) merge_entry( static_entries, pair.second );
        eave_soffit_fill( static_entries, roof_entries, dyn_entries );
    }
    for ( const EntryMap &doors : static_door_maps ) {
        for ( const auto &pair : doors ) merge_entry( static_entries, pair.second );
    }
    for ( const EntryMap &doors : dyn_door_maps ) {
        for ( const auto &pair : doors ) merge_entry( dyn_entries, pair.second );
    }

    // Ground stones often share a tile with a column or wall in the cache.
    // Collision-bearing locs legitimately win that exact cell, but the whole
    // decoration should not vanish: nudge its floor button to a neighboring
    // cell in the same small tile area when the preferred center is occupied.
    const auto blocks_decoration = [ & ]( const PosKey &pos ) {
        const auto blocked_in = [ & ]( const EntryMap &entries ) {
            const auto it = entries.find( pos );
            if ( it == entries.end() || it->second.priority < 2 ) return false;
            const Block *def = block_definition_get_definition( it->second.state.id );
            return def != nullptr && def->collides_with_player;
        };
        return blocked_in( static_entries ) || blocked_in( dyn_entries );
    };
    for ( const auto &deferred : deferred_ground_stones ) {
        Entry entry = deferred.first;
        const PosKey original{ entry.x, entry.y, entry.z };
        bool place = !blocks_decoration( original );
        if ( !place ) {
            constexpr int offsets[][ 2 ] = { { 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 } };
            for ( const auto &offset : offsets ) {
                const PosKey candidate{ original.x + offset[ 0 ], original.y, original.z + offset[ 1 ] };
                if ( blocks_decoration( candidate ) ) continue;
                entry.x = candidate.x;
                entry.z = candidate.z;
                place = true;
                break;
            }
        }
        if ( place ) merge_entry( deferred.second ? dyn_entries : static_entries, entry );
    }
}

void voxelize_loc_entries( const Scene &scene, const SceneLoc &loc, EntryMap &entries ) {
    loc_entries( scene, loc, entries );
    const std::string kind = classify_voxel_loc_impl( loc );
    MeshOffsetCache offset_cache;
    replace_with_mesh_voxels( scene, loc, kind, entries, offset_cache );
    if ( kind == "roof" ) roof_stair_edges( entries );
}

void voxelize_terrain_entries( const Scene &scene, EntryMap &entries, int scale ) {
    std::vector<GroundColumn> ground;
    voxelize_terrain( scene, entries, ground, scale );
}

int ground_decor_block_id( const SceneLoc &loc, const GeometryModel *model, bool walk_surface ) {
    return ground_decor_block_impl( loc, model, walk_surface );
}

void register_dynamic_content() {
    (void)small_stones_block();
    (void)small_pebbles_block();
    (void)stone_shards_block();
    (void)debris_scatter_block();
    (void)leaf_litter_block();
    (void)wood_debris_block();
    // Prefetched scenes warm the VoxelZone cache on the pool thread so neither
    // terrain workers nor the live-apply gate pay for voxelization.
    set_zone_ready_hook( []( const std::shared_ptr<const Scene> &scene ) { (void)voxelize_zone_cached( scene ); } );
}

void live_tick( RepGameState &state ) {
    if ( !live_source_enabled() ) return;
    live_client_start();
    LiveOverlay &ov = live_overlay();
    std::shared_ptr<const Scene> scene = live_scene_take();
    // A newly taken scene supersedes a deferred one; a deferred scene retries
    // until live_apply_scene accepts it (settle done, zones cached).
    if ( scene == nullptr ) scene = ov.deferred;
    if ( scene == nullptr ) return;
    // Mirror semantics preserved from the Python bridge: live locs land as
    // ordinary world edits — single-player only, creative except bridge mode.
    // Bridge mode is the same single-player authoritative-write shape even
    // though it locks the visible game mode to survival for the hitpoints row.
    if ( state.multiplayer.is_active() || ( state.game_mode != GameMode_Creative && !state.bridge_mode ) ) return;
    if ( live_apply_scene( state.world, *scene ) ) {
        ov.deferred.reset();
    } else {
        ov.deferred = scene;
    }
}

bool load_chunk_from_scenes( Chunk &chunk ) {
    if ( !scene_source_enabled() ) return false;
    // The bridge fully determines this chunk's contents (zone data plus the
    // flat fallback fill): a recycled slot's stale cells must not leak into
    // cells no pass writes, e.g. above flat_y() in an uncovered column.
    chunk.free_block_storage();
    const glm::ivec3 chunk_pos = chunk.get_chunk_pos();
    const glm::ivec3 origin = chunk_pos * glm::ivec3( CHUNK_SIZE_X, CHUNK_SIZE_Y, CHUNK_SIZE_Z );
    const int min_x = origin.x - 1, max_x = origin.x + CHUNK_SIZE_X;
    const int min_z = origin.z - 1, max_z = origin.z + CHUNK_SIZE_Z;

    // A 64-cell chunk span covers at most 32 RS tiles at scale 2, so endpoints
    // identify the one or two zone lattice cells crossed on each axis.
    const int tx0 = int( floor( rs_tile_x_from_world_x( min_x ) ) );
    const int tx1 = int( floor( rs_tile_x_from_world_x( max_x ) ) );
    const int ty_far = int( floor( rs_tile_y_from_world_z( min_z ) ) );
    const int ty_near = int( floor( rs_tile_y_from_world_z( max_z ) ) );
    const int zx0 = zone_index_for_tile_x( std::min( tx0, tx1 ) );
    const int zx1 = zone_index_for_tile_x( std::max( tx0, tx1 ) );
    const int zy0 = zone_index_for_tile_y( std::min( ty_near, ty_far ) );
    const int zy1 = zone_index_for_tile_y( std::max( ty_near, ty_far ) );

    // Zones that fail to fetch leave their columns to the flat fallback below
    // rather than failing the whole chunk into procedural terrain. All but the
    // first zone are prefetch-queued so this worker mostly waits on per-zone
    // mutexes instead of fetching sequentially.
    std::vector<std::pair<int, int>> zone_coords;
    for ( int zx = zx0; zx <= zx1; zx += 13 ) {
        for ( int zy = zy0; zy <= zy1; zy += 13 ) {
            zone_coords.emplace_back( zx, zy );
        }
    }
    if ( zone_coords.size() > 1 ) {
        prefetch_zones( std::vector<std::pair<int, int>>( zone_coords.begin() + 1, zone_coords.end() ) );
    }
    std::vector<std::pair<std::shared_ptr<const Scene>, std::shared_ptr<const VoxelZone>>> zones;
    for ( const std::pair<int, int> &zone_coord : zone_coords ) {
        std::shared_ptr<const Scene> scene = load_zone( zone_coord.first, zone_coord.second );
        if ( scene != nullptr ) zones.push_back( { scene, voxelize_zone_cached( scene ) } );
    }
    const int scale = voxel_scale();
    const int W = SCENE_SIZE * scale;
    // Per-cell write precedence over the chunk's full internal footprint
    // (locals -1..CHUNK_SIZE per axis), flat instead of a ~260k-entry hash map.
    constexpr int prec_dim_x = CHUNK_SIZE_INTERNAL_X;
    constexpr int prec_dim_y = CHUNK_SIZE_INTERNAL_Y;
    constexpr int prec_dim_z = CHUNK_SIZE_INTERNAL_Z;
    thread_local std::vector<int16_t> written_precedence;
    written_precedence.assign( prec_dim_x * prec_dim_y * prec_dim_z, -1 );
    const auto write_cell = [&]( int wx, int wy, int wz, const BlockState &state, int precedence ) {
        const glm::ivec3 local( wx - origin.x, wy - origin.y, wz - origin.z );
        if ( local.x < -1 || local.x > CHUNK_SIZE_X || local.y < -1 || local.y > CHUNK_SIZE_Y || local.z < -1 || local.z > CHUNK_SIZE_Z ) return;
        const size_t index = size_t( local.y + 1 ) * prec_dim_x * prec_dim_z + size_t( local.x + 1 ) * prec_dim_z + size_t( local.z + 1 );
        if ( precedence < written_precedence[ index ] ) return;
        chunk.set_block( local, state );
        written_precedence[ index ] = int16_t( precedence );
    };
    // World-space rects each fetched zone's ground grid covers.
    struct GroundCover {
        int x0, x1, z0, z1;
    };
    std::vector<GroundCover> cover;
    for ( const auto &zone : zones ) {
        if ( zone.second->ground.empty() ) continue;
        const int off_x = ( zone.first->origin_x - BAKE_ANCHOR_X - SCENE_HALF ) * scale;
        const int off_z = ( BAKE_ANCHOR_Y - zone.first->origin_y + SCENE_HALF ) * scale;
        cover.push_back( { off_x, off_x + W - 1, off_z - W + 1, off_z } );
    }
    // Flat fallback: columns no fetched zone covers get a sandstone floor
    // (top cell at flat_y) down to the bottom of this chunk, like a superflat
    // world — so the streamed map's edge and unfetchable zones make a plain
    // slab instead of procedural mountains poking through the scene or holes
    // in the chunk sides.
    const int wy_flat = std::min( flat_y(), origin.y + CHUNK_SIZE_Y );
    if ( wy_flat >= origin.y - 1 ) {
        for ( int wx = min_x; wx <= max_x; wx++ ) {
            for ( int wz = min_z; wz <= max_z; wz++ ) {
                bool covered = false;
                for ( const GroundCover &c : cover ) {
                    if ( wx >= c.x0 && wx <= c.x1 && wz >= c.z0 && wz <= c.z1 ) {
                        covered = true;
                        break;
                    }
                }
                if ( covered ) continue;
                for ( int wy = wy_flat; wy >= origin.y - 1; wy-- ) {
                    write_cell( wx, wy, wz, make_state( SANDSTONE ), 0 );
                }
            }
        }
    }
    for ( const auto &pair : zones ) {
        const std::shared_ptr<const Scene> &scene = pair.first;
        const std::shared_ptr<const VoxelZone> &zone = pair.second;
        if ( !zone->ground.empty() ) {
            // Solid fill under every level-0 terrain column, down to the
            // bottom of this chunk — "lower than reasonable" chunks are pure
            // bedrock. Written before the entry pass so loc/mesh entries
            // (which can carve interiors) still win over the fill.
            const int off_x = ( scene->origin_x - BAKE_ANCHOR_X - SCENE_HALF ) * scale;
            const int off_z = ( BAKE_ANCHOR_Y - scene->origin_y + SCENE_HALF ) * scale;
            for ( int wx = min_x; wx <= max_x; wx++ ) {
                const int u = wx - off_x;
                if ( u < 0 || u >= W ) continue;
                for ( int wz = min_z; wz <= max_z; wz++ ) {
                    const int v = off_z - wz;
                    if ( v < 0 || v >= W ) continue;
                    const GroundColumn &col = zone->ground[ u * W + v ];
                    const int wy_max = std::min( col.top - 1, origin.y + CHUNK_SIZE_Y );
                    if ( wy_max < origin.y - 1 ) continue;
                    for ( int wy = wy_max; wy >= origin.y - 1; wy-- ) {
                        write_cell( wx, wy, wz, make_state( fill_block( col, wy ) ), 0 );
                    }
                }
            }
        }
        constexpr int grid_cell = 8;
        const int gx0 = floor_div_pos( min_x, grid_cell );
        const int gx1 = floor_div_pos( max_x, grid_cell );
        const int gz0 = floor_div_pos( min_z, grid_cell );
        const int gz1 = floor_div_pos( max_z, grid_cell );
        // The bake always includes the cache's dynamic locs. With the live
        // channel on, the overlay applied below carries only deviations from
        // this baseline, so an unchanged scene costs no mirror writes.
        const std::pair<const std::vector<Entry> *, const std::unordered_map<int64_t, std::vector<uint32_t>> *> layers[] = {
            { &zone->dense_static, &zone->grid_static },
            { &zone->dense_dyn, &zone->grid_dyn },
        };
        for ( size_t layer = 0; layer < 2; layer++ ) {
            for ( int gx = gx0; gx <= gx1; gx++ ) {
                for ( int gz = gz0; gz <= gz1; gz++ ) {
                    const int64_t key = ( int64_t( uint32_t( gx ) ) << 32 ) | uint32_t( gz );
                    const auto bucket = layers[ layer ].second->find( key );
                    if ( bucket == layers[ layer ].second->end() ) continue;
                    for ( const uint32_t index : bucket->second ) {
                        const Entry &entry = ( *layers[ layer ].first )[ index ];
                        const glm::ivec3 local( entry.x - origin.x, entry.y - origin.y, entry.z - origin.z );
                        if ( local.x < -1 || local.x > CHUNK_SIZE_X || local.y < -1 || local.y > CHUNK_SIZE_Y || local.z < -1 || local.z > CHUNK_SIZE_Z ) continue;
                        write_cell( entry.x, entry.y, entry.z, entry.state, int( layer + 1 ) * 10 + entry.priority );
                    }
                }
            }
        }
    }
    if ( live_source_enabled() ) {
        LiveOverlay &ov = live_overlay();
        std::lock_guard<std::mutex> lock( ov.mutex );
        constexpr int grid_cell = 8;
        const int gx0 = floor_div_pos( min_x, grid_cell );
        const int gx1 = floor_div_pos( max_x, grid_cell );
        const int gz0 = floor_div_pos( min_z, grid_cell );
        const int gz1 = floor_div_pos( max_z, grid_cell );
        for ( int gx = gx0; gx <= gx1; gx++ ) {
            for ( int gz = gz0; gz <= gz1; gz++ ) {
                const int64_t key = ( int64_t( uint32_t( gx ) ) << 32 ) | uint32_t( gz );
                const auto bucket = ov.buckets.find( key );
                if ( bucket == ov.buckets.end() ) continue;
                for ( const PosKey &pos : bucket->second ) {
                    const glm::ivec3 local( pos.x - origin.x, pos.y - origin.y, pos.z - origin.z );
                    if ( local.x < -1 || local.x > CHUNK_SIZE_X || local.y < -1 || local.y > CHUNK_SIZE_Y || local.z < -1 || local.z > CHUNK_SIZE_Z ) continue;
                    const auto cell = ov.cells.find( pos );
                    if ( cell == ov.cells.end() ) continue;
                    chunk.set_block( local, cell->second );
                }
            }
        }
    }
    // The bridge is authoritative for every chunk once enabled: the fallback
    // fill above covers whatever the fetched zones don't, so this path never
    // falls through to procedural mapgen.
    return true;
}

} // namespace bridge2009
