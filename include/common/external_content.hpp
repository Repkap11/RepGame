#pragma once

// Session-scoped external content registry. External blocks use the reserved
// high-id range below (visual/collision templates only; they are not persistent
// vanilla content), while external items use ids far above the compile-time
// item table. Registration is idempotent by caller-stable key.

#include <array>
#include <string>

#include "common/item.hpp"

#define EXTERNAL_BLOCK_FIRST_ID 1920
// Ids 1920..2046 are reserved for session-scoped external blocks. 2047 is
// LAST_BLOCK_ID/the empty-slot sentinel; 1249 remains the legacy sentinel.
#define EXTERNAL_BLOCK_COUNT 127

#define EXTERNAL_ITEM_FIRST_ID ( 1u << 20 )
#define EXTERNAL_ITEM_COUNT 4096

struct ExternalBlockSpec {
    std::string key;
    std::string name;
    std::array<TextureID, NUM_FACES_IN_CUBE> textures{ TEX_STONE, TEX_STONE, TEX_STONE, TEX_STONE, TEX_STONE, TEX_STONE };
    TextureID icon_texture = TEX_STONE;
    RenderOrder render_order = RenderOrder_Opaque;
    std::array<short, 3> scale{ 16, 16, 16 };
    std::array<short, 3> offset{ 0, 0, 0 };
    std::array<short, 3> tex_offset{ 0, 0, 0 };
    // Optional BLOCK_CUSTOM_SHAPE_* render-only multi-box template. scale/
    // offset remain the fallback pick shape; keep them non-full so merging
    // cannot collapse the extra emitted boxes.
    unsigned char custom_shape = BLOCK_CUSTOM_SHAPE_NONE;
    bool casts_shadow = false;
    bool is_seethrough = true;
    bool collides_with_player = false;
    bool breaks_in_liquid = true;
    bool waterloggable = false;
    float hardness = 0.5f;
    unsigned char mineable = MINEABLE_NONE;
};

struct ExternalItemSpec {
    std::string key;
    std::string name;
    TextureID icon_texture = TEX_STONE;
    unsigned char max_stack = MAX_STACK_SIZE;
};

// Register before terrain workers mesh chunks. Dynamic block rows are written
// into block_definitions; registration after meshing does not remesh existing
// chunks. LAST_BLOCK_ID means failure (err describes it when non-null).
BlockID external_block_register( const ExternalBlockSpec &spec, std::string *err = nullptr );
bool external_block_is_external( BlockID id );
BlockID external_block_from_key( const std::string &key );
const char *external_block_name( BlockID id );

// Texture lookup over the generated block atlas names (case-insensitive).
// Returns false when no layer has that name.
bool external_texture_id_from_name( const std::string &name, TextureID *out );

// Runtime items are display/inventory vocabulary only: no crafting, food,
// tools, planting, armor, or local gameplay behavior. LAST_BLOCK_ID means
// failure for consistency with item_id_from_name's empty sentinel.
ItemID external_item_register( const ExternalItemSpec &spec, std::string *err = nullptr );
ItemID external_item_from_key( const std::string &key );
ItemID external_item_lookup_name( const char *name );

// Small non-allocating accessors used by item.hpp/item.cpp hot paths.
int external_item_defined_id( uint32_t id );
unsigned char external_item_max_stack_id( uint32_t id );
TextureID external_item_icon_texture_id( uint32_t id );
const char *external_item_name_id( uint32_t id );
