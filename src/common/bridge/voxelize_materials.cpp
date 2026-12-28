#include "voxelize_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>
#include "common/external_content.hpp"

namespace bridge2009 {

std::array<int, 3> rgb_parts( int rgb ) {
    return { ( rgb >> 16 ) & 0xff, ( rgb >> 8 ) & 0xff, rgb & 0xff };
}

// The scene export averages vertex tint and texture colour separately. Their
// product is only an approximation of the shader's per-pixel modulation, but
// it recovers the visible hue needed for coarse material evidence.
int texture_modulated_color( int color, int tex_color ) {
    if ( color < 0 || tex_color <= 0 ) return color;
    const auto rgb = rgb_parts( color ), tex = rgb_parts( tex_color );
    const int r = ( rgb[ 0 ] * tex[ 0 ] + 127 ) / 255;
    const int g = ( rgb[ 1 ] * tex[ 1 ] + 127 ) / 255;
    const int b = ( rgb[ 2 ] * tex[ 2 ] + 127 ) / 255;
    return ( r << 16 ) | ( g << 8 ) | b;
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

namespace {

int warmth( int color ) {
    return color >= 0 ? ( ( color >> 16 ) & 0xff ) - ( color & 0xff ) : 0;
}

int brightness( int color ) {
    return color >= 0 ? ( ( ( color >> 16 ) & 0xff ) + ( ( color >> 8 ) & 0xff ) + ( color & 0xff ) ) / 3 : 0;
}

double saturation( const std::array<int, 3> &rgb ) {
    const int mx = std::max( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } ), mn = std::min( { rgb[ 0 ], rgb[ 1 ], rgb[ 2 ] } );
    const int sum = mx + mn;
    return mx == mn ? 0.0 : ( sum <= 255 ? ( mx - mn ) / double( sum ) : ( mx - mn ) / double( 510 - sum ) );
}

// Multiplied cache colours are often much darker than the unmodulated vertex
// tint. Use the darker vanilla wood/stone families for those tones instead of
// flattening everything into oak and stone bricks.
BlockID visible_tone_block( BlockID block, int mean ) {
    if ( mean < 55 ) {
        const bool dark = mean < 25;
        switch ( block ) {
        case OAK_PLANKS: return dark ? DARK_OAK_PLANKS : SPRUCE_PLANKS;
        case OAK_LOG: return dark ? DARK_OAK_LOG : SPRUCE_LOG;
        case OAK_WOOD: return dark ? DARK_OAK_WOOD : SPRUCE_WOOD;
        case OAK_STAIRS: return dark ? DARK_OAK_STAIRS : SPRUCE_STAIRS;
        case OAK_SLAB: return dark ? DARK_OAK_SLAB : SPRUCE_SLAB;
        case OAK_FENCE: return dark ? DARK_OAK_FENCE : SPRUCE_FENCE;
        case SPRUCE_PLANKS: return dark ? DARK_OAK_PLANKS : block;
        case SPRUCE_LOG: return dark ? DARK_OAK_LOG : block;
        case SPRUCE_WOOD: return dark ? DARK_OAK_WOOD : block;
        case SPRUCE_STAIRS: return dark ? DARK_OAK_STAIRS : block;
        case SPRUCE_SLAB: return dark ? DARK_OAK_SLAB : block;
        case SPRUCE_FENCE: return dark ? DARK_OAK_FENCE : block;
        default: break;
        }
    }
    if ( mean < 65 ) {
        const bool deep = mean < 42;
        switch ( block ) {
        case STONE_BRICKS: return deep ? DEEPSLATE_BRICKS : COBBLESTONE;
        case STONE_BRICK_SLAB: return deep ? DEEPSLATE_BRICK_SLAB : COBBLESTONE_SLAB;
        case STONE_BRICK_STAIRS: return deep ? DEEPSLATE_BRICK_STAIRS : STONE_STAIRS;
        case STONE_BRICK_WALL: return deep ? DEEPSLATE_BRICK_WALL : COBBLESTONE_WALL;
        case STONE: return deep ? COBBLED_DEEPSLATE : block;
        case STONE_SLAB: return deep ? COBBLED_DEEPSLATE_SLAB : block;
        case STONE_STAIRS: return deep ? COBBLED_DEEPSLATE_STAIRS : block;
        case COBBLESTONE: return deep ? COBBLED_DEEPSLATE : block;
        case COBBLESTONE_SLAB: return deep ? COBBLED_DEEPSLATE_SLAB : block;
        case COBBLESTONE_WALL: return deep ? COBBLED_DEEPSLATE_WALL : block;
        default: break;
        }
    }
    return block;
}

} // namespace

BlockID material_by_color( int color, int tex_color, BlockID wood, BlockID stone, BlockID sand, BlockID pale ) {
    if ( color < 0 ) return MAGENTA_WOOL;
    const int visible_color = texture_modulated_color( color, tex_color );
    const int w = warmth( visible_color ), mean = brightness( visible_color );
    const auto rgb = rgb_parts( visible_color );
    const double sat = saturation( rgb );
    // Saturated warm colours are varnished/golden wood (e.g. Varrock bank
    // railings), not sandstone — real sand-toned walls stay below sat 0.36.
    if ( w >= 36 && mean > 90 ) return sat >= 0.42 ? visible_tone_block( wood, mean ) : sand;
    if ( w < 14 ) return visible_tone_block( stone, mean );
    if ( mean >= 145 && sat < 0.38 ) return pale;
    return visible_tone_block( wood, mean );
}

// Dominant cache textures that are masonry: rough fieldstone (72, 83, 104,
// 105 — e.g. Lumbridge castle and the dry-stone field walls by the Mill Lane
// windmill), ruined stone (23), and dressed stone (96 Varrock, 265 Falador).
// Their shaded mean colour is often warm enough to read as wood, so the
// texture wins.
bool fieldstone_texture( int tex ) {
    return tex == 72 || tex == 83 || tex == 104 || tex == 105;
}

namespace {

bool stone_texture( int tex ) {
    return fieldstone_texture( tex ) || tex == 23 || tex == 96 || tex == 265;
}

} // namespace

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
    if ( stone_texture( tex ) ) return material_by_color( color, tex_color, STONE_BRICKS, STONE_BRICKS, SANDSTONE, STONE_BRICKS );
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

namespace {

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

} // namespace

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

BlockID register_scatter_block( const char *key, const char *name, unsigned char custom_shape, TextureID texture ) {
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

namespace {

// RS collision: a loc blocks walking iff blockwalk != 0 and (shape != 22 or
// blockwalk == 1). Unknown (-1, no WALK section) keeps the legacy carpet path.
bool loc_blocks_walk( const SceneLoc &loc ) {
    return loc.blockwalk > 0 && ( loc.shape != 22 || loc.blockwalk == 1 );
}

bool loc_object_in( const SceneLoc &loc, std::initializer_list<int> ids ) {
    return std::any_of( ids.begin(), ids.end(), [ & ]( int id ) { return loc.id == id || loc.type_id == id; } );
}

} // namespace

// Ground stones become floor-mounted buttons: object 3149 ("Some small
// stones.") plus the pebble and shard clutter sets.
bool stone_button_loc( const SceneLoc &loc ) {
    return loc_object_in( loc, { 3149 } ) ||
           loc_object_in( loc, { 185, 336, 3614, 3949, 4343, 5520, 23100, 24230 } ) ||
           loc_object_in( loc, { 186, 3615, 3948, 3950, 4342, 4344, 5519, 5521, 23099, 23101, 24229, 24231 } );
}

// Lumbridge castle's hallway door-jamb trim: an ~11-unit floating sliver that
// any-overlap sampling would grow into a full column inside the doorway.
bool doorway_trim_loc( const SceneLoc &loc ) {
    return loc_object_in( loc, { 33886 } );
}

namespace {

BlockID stone_button_block( int color ) {
    return color >= 0 && brightness( color ) < 60 ? POLISHED_BLACKSTONE_BUTTON : STONE_BUTTON;
}

} // namespace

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

namespace {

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

} // namespace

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

BlockID full_variant( BlockID slab ) {
    switch ( slab ) {
    case OAK_SLAB: return OAK_PLANKS;
    case BIRCH_SLAB: return BIRCH_PLANKS;
    case SPRUCE_SLAB: return SPRUCE_PLANKS;
    case DARK_OAK_SLAB: return DARK_OAK_PLANKS;
    case STONE_BRICK_SLAB: return STONE_BRICKS;
    case SANDSTONE_SLAB: return SANDSTONE;
    case COBBLESTONE_SLAB: return COBBLESTONE;
    case COBBLED_DEEPSLATE_SLAB: return COBBLED_DEEPSLATE;
    case DEEPSLATE_BRICK_SLAB: return DEEPSLATE_BRICKS;
    case BRICK_SLAB: return BRICK_BLOCK;
    case STONE_SLAB: return STONE;
    case RED_WOOL_SLAB: return RED_WOOL;
    case WHITE_WOOL_SLAB: return WHITE_WOOL;
    default: return slab;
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

int ground_decor_block_id( const SceneLoc &loc, const GeometryModel *model, bool walk_surface ) {
    return ground_decor_block_impl( loc, model, walk_surface );
}

} // namespace bridge2009
