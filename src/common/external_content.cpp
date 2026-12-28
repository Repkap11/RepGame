#include "common/external_content.hpp"

#include <ctype.h>
#include <strings.h>

#include <mutex>
#include <unordered_map>

#include "common/block_definitions.hpp"

namespace {

std::mutex g_mutex;
std::unordered_map<std::string, BlockID> g_block_ids;
std::unordered_map<int, std::string> g_block_names;
int g_next_block_id = EXTERNAL_BLOCK_FIRST_ID;

struct ExternalItemRecord {
    std::string key;
    std::string name;
    TextureID icon_texture;
    unsigned char max_stack;
};

std::unordered_map<std::string, ItemID> g_item_ids;
std::unordered_map<ItemID, ExternalItemRecord> g_items;
ItemID g_next_item_id = EXTERNAL_ITEM_FIRST_ID;

bool valid_key( const std::string &key ) {
    if ( key.empty() || key.size() > 96 ) {
        return false;
    }
    for ( const unsigned char c : key ) {
        if ( !isalnum( c ) && c != ':' && c != '_' && c != '-' && c != '.' && c != '/' ) {
            return false;
        }
    }
    return true;
}

bool valid_name( const std::string &name ) {
    return !name.empty() && name.size() <= 64;
}

void set_err( std::string *err, const std::string &msg ) {
    if ( err != nullptr ) {
        *err = msg;
    }
}

} // namespace

bool external_texture_id_from_name( const std::string &name, TextureID *out ) {
    for ( unsigned int id = 0; id < TEXTURE_COUNT; id++ ) {
        const char *texture = texture_name( static_cast<TextureID>( id ) );
        if ( texture != nullptr && strcasecmp( texture, name.c_str() ) == 0 ) {
            if ( out != nullptr ) {
                *out = static_cast<TextureID>( id );
            }
            return true;
        }
    }
    return false;
}

bool external_block_is_external( const BlockID id ) {
    const int value = static_cast<int>( id );
    return value >= EXTERNAL_BLOCK_FIRST_ID && value < EXTERNAL_BLOCK_FIRST_ID + EXTERNAL_BLOCK_COUNT;
}

BlockID external_block_from_key( const std::string &key ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    const auto it = g_block_ids.find( key );
    return it == g_block_ids.end() ? LAST_BLOCK_ID : it->second;
}

const char *external_block_name( const BlockID id ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    const auto it = g_block_names.find( static_cast<int>( id ) );
    return it == g_block_names.end() ? nullptr : it->second.c_str();
}

BlockID external_block_register( const ExternalBlockSpec &spec, std::string *err ) {
    if ( !valid_key( spec.key ) ) {
        set_err( err, "external block key must be 1-96 chars of alnum/:_-." );
        return LAST_BLOCK_ID;
    }
    if ( !valid_name( spec.name ) ) {
        set_err( err, "external block name must be 1-64 chars" );
        return LAST_BLOCK_ID;
    }
    for ( const TextureID texture : spec.textures ) {
        if ( texture >= TEXTURE_COUNT ) {
            set_err( err, "external block texture is outside the static atlas" );
            return LAST_BLOCK_ID;
        }
    }
    if ( spec.icon_texture >= TEXTURE_COUNT ) {
        set_err( err, "external block icon texture is outside the static atlas" );
        return LAST_BLOCK_ID;
    }
    for ( int axis = 0; axis < 3; axis++ ) {
        if ( spec.scale[ axis ] < 1 || spec.scale[ axis ] > 16 || spec.offset[ axis ] < 0 || spec.offset[ axis ] > 15 ||
             spec.scale[ axis ] + spec.offset[ axis ] > 16 ) {
            set_err( err, "external block scale must be 1..16 and fit inside its cell" );
            return LAST_BLOCK_ID;
        }
    }
    if ( spec.custom_shape >= BLOCK_CUSTOM_SHAPE_COUNT ) {
        set_err( err, "external block custom shape is unknown" );
        return LAST_BLOCK_ID;
    }
    if ( block_definitions == nullptr ) {
        set_err( err, "block definitions are not initialized" );
        return LAST_BLOCK_ID;
    }

    std::lock_guard<std::mutex> lock( g_mutex );
    const auto existing = g_block_ids.find( spec.key );
    if ( existing != g_block_ids.end() ) {
        return existing->second;
    }
    if ( g_next_block_id >= EXTERNAL_BLOCK_FIRST_ID + EXTERNAL_BLOCK_COUNT ) {
        set_err( err, "external block id range exhausted" );
        return LAST_BLOCK_ID;
    }
    const BlockID id = static_cast<BlockID>( g_next_block_id++ );
    Block &block = block_definitions[ id ];
    block.id = id;
    for ( int face = 0; face < NUM_FACES_IN_CUBE; face++ ) {
        block.textures[ face ] = spec.textures[ face ];
    }
    block.icon_texture = spec.icon_texture;
    block.renderOrder = spec.render_order;
    block.scale = { spec.scale[ 0 ], spec.scale[ 1 ], spec.scale[ 2 ] };
    block.offset = { spec.offset[ 0 ], spec.offset[ 1 ], spec.offset[ 2 ] };
    block.tex_offset = { spec.tex_offset[ 0 ], spec.tex_offset[ 1 ], spec.tex_offset[ 2 ] };
    block.custom_shape = spec.custom_shape;
    block.casts_shadow = spec.casts_shadow;
    block.is_seethrough = spec.is_seethrough;
    block.collides_with_player = spec.collides_with_player;
    block.breaks_in_liquid = spec.breaks_in_liquid;
    block.waterloggable = spec.waterloggable;
    block.hardness = spec.hardness;
    block.mineable = spec.mineable;
    block.is_pickable = false;
    block.can_be_placed_in = false;
    block.affected_by_redstone_power = false;
    block.transmits_redstone_power = false;
    block.icon_is_isometric = true;
    block_definitions_finalize_block( id );

    g_block_ids[ spec.key ] = id;
    g_block_names[ static_cast<int>( id ) ] = spec.name;
    return id;
}

ItemID external_item_from_key( const std::string &key ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    const auto it = g_item_ids.find( key );
    return it == g_item_ids.end() ? static_cast<ItemID>( LAST_BLOCK_ID ) : it->second;
}

ItemID external_item_register( const ExternalItemSpec &spec, std::string *err ) {
    if ( !valid_key( spec.key ) ) {
        set_err( err, "external item key must be 1-96 chars of alnum/:_-." );
        return LAST_BLOCK_ID;
    }
    if ( !valid_name( spec.name ) ) {
        set_err( err, "external item name must be 1-64 chars" );
        return LAST_BLOCK_ID;
    }
    if ( spec.icon_texture >= TEXTURE_COUNT ) {
        set_err( err, "external item icon texture is outside the static atlas" );
        return LAST_BLOCK_ID;
    }
    if ( spec.max_stack < 1 || spec.max_stack > 127 ) {
        set_err( err, "external item max_stack must be 1..127" );
        return LAST_BLOCK_ID;
    }

    std::lock_guard<std::mutex> lock( g_mutex );
    const auto existing = g_item_ids.find( spec.key );
    if ( existing != g_item_ids.end() ) {
        return existing->second;
    }
    for ( const auto &pair : g_items ) {
        if ( strcasecmp( pair.second.name.c_str(), spec.name.c_str() ) == 0 ) {
            set_err( err, "external item name already registered" );
            return LAST_BLOCK_ID;
        }
    }
    if ( g_next_item_id >= EXTERNAL_ITEM_FIRST_ID + EXTERNAL_ITEM_COUNT ) {
        set_err( err, "external item id range exhausted" );
        return LAST_BLOCK_ID;
    }
    const ItemID id = g_next_item_id++;
    g_item_ids[ spec.key ] = id;
    g_items[ id ] = ExternalItemRecord{ spec.key, spec.name, spec.icon_texture, spec.max_stack };
    return id;
}

ItemID external_item_lookup_name( const char *name ) {
    if ( name == nullptr ) {
        return LAST_BLOCK_ID;
    }
    std::lock_guard<std::mutex> lock( g_mutex );
    for ( const auto &pair : g_items ) {
        if ( strcasecmp( pair.second.name.c_str(), name ) == 0 || strcasecmp( pair.second.key.c_str(), name ) == 0 ) {
            return pair.first;
        }
    }
    return LAST_BLOCK_ID;
}

int external_item_defined_id( const uint32_t id ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    return g_items.find( id ) != g_items.end();
}

unsigned char external_item_max_stack_id( const uint32_t id ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    const auto it = g_items.find( id );
    return it == g_items.end() ? MAX_STACK_SIZE : it->second.max_stack;
}

TextureID external_item_icon_texture_id( const uint32_t id ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    const auto it = g_items.find( id );
    return it == g_items.end() ? 0 : it->second.icon_texture;
}

const char *external_item_name_id( const uint32_t id ) {
    std::lock_guard<std::mutex> lock( g_mutex );
    const auto it = g_items.find( id );
    return it == g_items.end() ? nullptr : it->second.name.c_str();
}
