#include "common/item.hpp"

#include <strings.h>

#include "common/block_definitions.hpp"
#include "common/external_content.hpp"

const ItemGenDef ITEM_DEFINITIONS[ ITEM_ID_END - ITEM_ID_BASE ] = {
#include "item_definitions_gen.inc"
};

static const char *ITEM_NAMES[ ITEM_ID_END - ITEM_ID_BASE ] = {
#include "item_names_gen.inc"
};

TextureID item_icon_texture( ItemID id ) {
    if ( item_is_block( id ) ) {
        return block_definition_get_definition( static_cast<BlockID>( id ) )->icon_texture;
    }
    if ( item_id_defined( id ) ) {
        return ITEM_DEFINITIONS[ id - ITEM_ID_BASE ].icon_texture;
    }
    return external_item_defined_id( id ) ? external_item_icon_texture_id( id ) : 0;
}

int item_icon_is_isometric( ItemID id ) {
    if ( item_is_block( id ) ) {
        return block_definition_get_definition( static_cast<BlockID>( id ) )->icon_is_isometric;
    }
    return 0;
}

const char *item_name( ItemID id ) {
    if ( item_is_block( id ) ) {
        return block_definition_get_name( static_cast<BlockID>( id ) );
    }
    if ( item_id_defined( id ) ) {
        return ITEM_NAMES[ id - ITEM_ID_BASE ];
    }
    return external_item_name_id( id );
}

ItemID item_id_from_name( const char *name ) {
    for ( unsigned int id = 0; id < static_cast<unsigned int>( LAST_BLOCK_ID ); id++ ) {
        if ( !block_id_defined( id ) ) {
            continue;
        }
        const char *n = block_definition_get_name( static_cast<BlockID>( id ) );
        if ( n != nullptr && strcasecmp( n, name ) == 0 ) {
            return id;
        }
    }
    for ( ItemID id = ITEM_ID_BASE; id < ITEM_ID_END; id++ ) {
        const char *n = item_name( id );
        if ( n != nullptr && strcasecmp( n, name ) == 0 ) {
            return id;
        }
    }
    return external_item_lookup_name( name );
}

ItemID item_for_crop_block( BlockID id ) {
    for ( int i = 0; i < ITEM_ID_END - ITEM_ID_BASE; i++ ) {
        // The step cap keeps a malformed cyclic chain from hanging.
        BlockID b = ITEM_DEFINITIONS[ i ].plant_block;
        for ( int step = 0; step < 32 && b != LAST_BLOCK_ID; step++ ) {
            if ( b == id ) {
                return ITEM_ID_BASE + i;
            }
            b = block_definition_get_definition( b )->crop_next;
        }
    }
    return LAST_BLOCK_ID;
}

float item_mining_speed( ItemID id, BlockID block_id ) {
    if ( item_is_block( id ) || !item_id_defined( id ) || block_id >= LAST_BLOCK_ID ) {
        return 1.0f;
    }
    const ItemGenDef &def = ITEM_DEFINITIONS[ id - ITEM_ID_BASE ];
    if ( def.tool_class != MINEABLE_NONE && def.tool_class == block_definitions[ block_id ].mineable ) {
        return def.mine_speed;
    }
    return 1.0f;
}

#include "block_drops_gen.inc"

int block_roll_drops( BlockID id, uint32_t *rng_state, ItemStack *out, int max_out ) {
    // BLOCK_DROP_TABLE is sorted by block id — early exit past the match.
    const int table_len = sizeof( BLOCK_DROP_TABLE ) / sizeof( BLOCK_DROP_TABLE[ 0 ] );
    int entry_offset = -1;
    int entry_count = 0;
    for ( int i = 0; i < table_len; i++ ) {
        if ( BLOCK_DROP_TABLE[ i ].block_id == id ) {
            entry_offset = BLOCK_DROP_TABLE[ i ].offset;
            entry_count = BLOCK_DROP_TABLE[ i ].count;
            break;
        }
        if ( BLOCK_DROP_TABLE[ i ].block_id > id ) {
            break;
        }
    }
    if ( entry_offset < 0 ) {
        // No "drops" key: the block drops itself.
        if ( max_out > 0 ) {
            out[ 0 ].item_id = id;
            out[ 0 ].count = 1;
        }
        return max_out > 0 ? 1 : 0;
    }
    int written = 0;
    // Entries with chance < 1 are mutually exclusive: one roll picks the first
    // entry whose cumulative chance covers it; a shortfall past the total
    // drops none of them. Entries with chance == 1 always drop.
    const float exclusive_roll = static_cast<float>( item_rng_next( rng_state ) ) / 4294967296.0f;
    float cumulative = 0.0f;
    int exclusive_winner = -1;
    for ( int i = 0; i < entry_count; i++ ) {
        const BlockDropGen &d = BLOCK_DROP_ENTRIES[ entry_offset + i ];
        if ( d.chance >= 1.0f ) {
            continue;
        }
        cumulative += d.chance;
        if ( exclusive_winner < 0 && exclusive_roll < cumulative ) {
            exclusive_winner = i;
        }
    }
    for ( int i = 0; i < entry_count && written < max_out; i++ ) {
        const BlockDropGen &d = BLOCK_DROP_ENTRIES[ entry_offset + i ];
        if ( d.chance < 1.0f && i != exclusive_winner ) {
            continue;
        }
        const int count = d.min + static_cast<int>( item_rng_next( rng_state ) % static_cast<uint32_t>( d.max - d.min + 1 ) );
        if ( count <= 0 ) {
            continue;
        }
        out[ written ].item_id = d.item_id;
        out[ written ].count = count;
        written++;
    }
    return written;
}
