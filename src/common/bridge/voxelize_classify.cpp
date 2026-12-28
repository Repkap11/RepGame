#include "voxelize_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

namespace bridge2009 {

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

namespace {

bool any_option_prefix( const std::vector<std::string> &ops, const char *prefix ) {
    const size_t n = strlen( prefix );
    return std::any_of( ops.begin(), ops.end(), [prefix, n]( const std::string &op ) { return op.compare( 0, n, prefix ) == 0; } );
}

bool any_option_contains( const std::vector<std::string> &ops, const char *text ) {
    return std::any_of( ops.begin(), ops.end(), [text]( const std::string &op ) { return contains( op, text ); } );
}

} // namespace

bool option_in( const std::vector<std::string> &ops, std::initializer_list<const char *> values ) {
    for ( const std::string &op : ops ) {
        for ( const char *value : values ) {
            if ( op == value ) return true;
        }
    }
    return false;
}

namespace {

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

} // namespace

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

namespace {

bool bluish( int color ) {
    if ( color < 0 ) return false;
    const auto rgb = rgb_parts( color );
    const int high = std::max( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } ), low = std::min( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } );
    return high - low >= 18 && rgb[ 2 ] >= rgb[ 0 ] * 1.08 && rgb[ 2 ] >= rgb[ 1 ] * 0.95;
}

} // namespace

std::array<double, 3> loc_tile_dims( const SceneLoc &loc ) {
    return { ( loc.max_bounds[ 0 ] - loc.min_bounds[ 0 ] ) / 128.0, ( loc.max_bounds[ 1 ] - loc.min_bounds[ 1 ] ) / 128.0, ( loc.max_bounds[ 2 ] - loc.min_bounds[ 2 ] ) / 128.0 };
}

std::string classify_voxel_loc_impl( const SceneLoc &loc ) {
    static const std::unordered_map<int, const char *> overrides = {
        { 21785, "furniture" }, { 34796, "rock" }, { 38665, "decor" }, { 2634, "decor" }, { 12564, "decor" }, { 3149, "ground_decor" },
        { 16940, "wall" }, { 16943, "wall" }, { 3111, "post" }, { 3112, "post" }, { 3113, "post" }, { 3114, "post" },
        { 38815, "hole" }, { 30073, "pillar" }, { 35402, "rock" }, { 35403, "rock" }, { 35404, "rock" },
        { 35405, "rock" }, { 35406, "rock" }, { 35407, "rock" }, { 36842, "door" },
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
    if ( greenish( loc.color ) || greenish( texture_modulated_color( loc.color, loc.tex_color ) ) ) return dims[ 1 ] >= 1.35 ? "tree" : "plant";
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

std::string classify_voxel_loc( const SceneLoc &loc ) {
    return classify_voxel_loc_impl( loc );
}

} // namespace bridge2009
