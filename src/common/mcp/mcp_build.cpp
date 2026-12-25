// The MCP tool implementations (docs/mcp.md): the read tools
// (get_player/get_blocks/get_heights/list_blocks), the write path
// (place_blocks/fill/undo/teleport — creative free, survival consumes
// items), `say`, and the undo journal. place_blocks/fill go through
// schedule_block_update<PlayerBlockPlacedEvent> exactly like
// dbgcmd::setblock, so pair-block logic, survive rules and multiplayer
// intent semantics all come along — the reply waits for the drain after
// the schedule tick and reports what actually landed. set_blocks (and
// undo restores) writes chunk storage directly instead: no event-queue
// cost or cap, but no placement/pair rules either.

#include "mcp_internal.hpp"

#include "common/mcp/mcp.hpp"

#if defined( REPGAME_MCP )

#include "common/game/game_state.hpp"
#include "common/block.hpp"
#include "common/block_update_events/PlayerBlockPlacedEvent.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/harness/debug_commands.hpp"
#include "common/dimension.hpp"
#include "common/chunk_dimensions.hpp"
#include "common/constants_inventory.hpp"
#include "common/constants_player.hpp"
#include "common/item.hpp"
#include "common/external_content.hpp"
#include "common/mcp/mcp_tools.hpp"
#include "common/mob_types.hpp"
#include "common/mobs.hpp"
#include "common/arrows.hpp"
#include "common/multiplayer.hpp"
#include "common/natural_terrain.hpp"
#include "common/sim_authority.hpp"
#include "common/world.hpp"
#include "common/chunk.hpp"
#include "common/Logging.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/gtx/hash.hpp>

#include <nlohmann/json.hpp>
using nlohmann::json;

// ---- shared helpers --------------------------------------------------------

static glm::dvec3 agent_feet( const RepGameState &state ) {
    return glm::dvec3( state.camera.pos.x, state.camera.pos.y - state.camera.eye_height, state.camera.pos.z );
}

// Display-frame y -> encoded block y inside the player's dimension band
// (the same folding chat_parse_pos3 applies).
static int agent_block_y( const RepGameState &state, double display_y ) {
    const DimensionId dim = dimension_of_pos( agent_feet( state ) );
    return static_cast<int>( glm::floor( dim_encode_block_y( dim, display_y ) ) );
}

static glm::ivec3 agent_block_pos( const RepGameState &state, const json &cell, bool relative ) {
    const glm::dvec3 feet = agent_feet( state );
    const DimensionId dim = dimension_of_pos( feet );
    const double display_y = cell.value( "y", 0.0 ) + ( relative ? dim_display_block_y( feet.y ) : 0.0 );
    return glm::ivec3(
        static_cast<int>( glm::floor( cell.value( "x", 0.0 ) + ( relative ? feet.x : 0.0 ) ) ),
        static_cast<int>( glm::floor( dim_encode_block_y( dim, display_y ) ) ),
        static_cast<int>( glm::floor( cell.value( "z", 0.0 ) + ( relative ? feet.z : 0.0 ) ) ) );
}

static bool cell_unloaded( const BlockState &bs ) {
    return bs.id >= LAST_BLOCK_ID;
}

static bool state_equal( const BlockState &a, const BlockState &b ) {
    return a.id == b.id && a.rotation == b.rotation && a.display_id == b.display_id;
}

// ---- undo groups -------------------------------------------------------------

// Writes land in the active request's group, or the implicit "direct"
// group (id 0) outside one — opened lazily, reopened after a request
// seals it.
McpUndoGroup *mcp::group_for_writes( RepGameState &state ) {
    if ( state.mcp.active_request_id != 0 ) {
        for ( McpUndoGroup &g : state.mcp.undo_groups ) {
            if ( g.id == state.mcp.active_request_id ) {
                return &g;
            }
        }
        // Evicted by the 16-group cap — defensive fallthrough to direct.
    }
    if ( state.mcp.undo_groups.empty( ) || state.mcp.undo_groups.back( ).id != 0 || state.mcp.undo_groups.back( ).closed ) {
        if ( state.mcp.undo_groups.size( ) >= 16 ) {
            state.mcp.undo_groups.pop_front( );
        }
        state.mcp.undo_groups.push_back( McpUndoGroup{ 0, "direct", false, 0, {} } );
    }
    return &state.mcp.undo_groups.back( );
}

McpUndoGroup *mcp::open_request_group( RepGameState &state, const McpRequest &req ) {
    for ( McpUndoGroup &g : state.mcp.undo_groups ) {
        if ( g.id == 0 ) {
            g.closed = true; // the direct group closes when a request starts
        }
    }
    if ( state.mcp.undo_groups.size( ) >= 16 ) {
        state.mcp.undo_groups.pop_front( );
    }
    std::string label = req.prompt;
    if ( label.size( ) > 24 ) {
        label = label.substr( 0, 24 ) + "...";
    }
    state.mcp.undo_groups.push_back( McpUndoGroup{ req.id, label, false, 0, {} } );
    return &state.mcp.undo_groups.back( );
}

void mcp::close_group( RepGameState &state, int group_id ) {
    for ( McpUndoGroup &g : state.mcp.undo_groups ) {
        if ( g.id == group_id ) {
            g.closed = true;
            return;
        }
    }
}

static McpUndoGroup *find_group( RepGameState &state, int group_id ) {
    for ( McpUndoGroup &g : state.mcp.undo_groups ) {
        if ( g.id == group_id ) {
            return &g;
        }
    }
    return nullptr;
}

// facing -> the yaw the player would have looking that way (angle_H: 0
// faces -z north, 90 +x east).
static bool facing_yaw( const std::string &facing, float &yaw ) {
    if ( facing == "north" ) {
        yaw = 0.0f;
    } else if ( facing == "east" ) {
        yaw = 90.0f;
    } else if ( facing == "south" ) {
        yaw = 180.0f;
    } else if ( facing == "west" ) {
        yaw = 270.0f;
    } else {
        return false;
    }
    return true;
}

// attach -> (mount_dir, face): the direction of the supporting neighbour
// maps onto the mouse path's pos_create-pos_destroy and the face of the
// support block a click would have hit (the face pointing at the new
// cell).
static bool attach_mount( const std::string &attach, glm::ivec3 &mount_dir, int &face ) {
    if ( attach == "north" ) {
        mount_dir = glm::ivec3( 0, 0, 1 );
        face = FACE_FRONT;
    } else if ( attach == "east" ) {
        mount_dir = glm::ivec3( -1, 0, 0 );
        face = FACE_LEFT;
    } else if ( attach == "south" ) {
        mount_dir = glm::ivec3( 0, 0, -1 );
        face = FACE_BACK;
    } else if ( attach == "west" ) {
        mount_dir = glm::ivec3( 1, 0, 0 );
        face = FACE_RIGHT;
    } else if ( attach == "top" ) {
        mount_dir = glm::ivec3( 0, -1, 0 );
        face = FACE_BOTTOM;
    } else if ( attach == "bottom" ) {
        mount_dir = glm::ivec3( 0, 1, 0 );
        face = FACE_TOP;
    } else {
        return false;
    }
    return true;
}

// A write entry's rotation: an explicit `rotation` wins; otherwise the
// fields map onto the player's placement inputs and the shared helper
// (block_placement_rotation in block.hpp) decides, exactly like a mouse
// click would.
static bool entry_rotation( const RepGameState &state, const Block *def, const json &cell, unsigned char &rotation, std::string &err ) {
    if ( cell.contains( "rotation" ) ) {
        rotation = static_cast<unsigned char>( cell.value( "rotation", 0 ) & 0xff );
        return true;
    }
    float yaw = state.camera.angle_H;
    float pitch = 0.0f;
    // "up"/"down" keep the camera yaw and steepen the pitch — pistons and
    // observers use it to pick their vertical rotation.
    const std::string facing = cell.value( "facing", "" );
    if ( facing == "up" ) {
        pitch = -90.0f;
    } else if ( facing == "down" ) {
        pitch = 90.0f;
    } else if ( !facing.empty( ) && !facing_yaw( facing, yaw ) ) {
        err = "bad facing";
        return false;
    }
    glm::ivec3 mount_dir( 0, 1, 0 );
    int face = FACE_TOP;
    double hit_y = 0.5;
    if ( cell.contains( "attach" ) && !attach_mount( cell.value( "attach", "" ), mount_dir, face ) ) {
        err = "bad attach";
        return false;
    }
    // half:'top' emulates a click on the upper half of a side face — the
    // stairs/slab rule in block_placement_rotation flips on hit_y > 0.5.
    const std::string half = cell.value( "half", "" );
    if ( half == "top" ) {
        if ( face == FACE_TOP ) {
            face = FACE_FRONT;
            mount_dir = glm::ivec3( 0, 0, -1 );
        }
        if ( face != FACE_BOTTOM ) {
            hit_y = 0.75;
        }
    }
    rotation = block_placement_rotation( def, yaw, pitch, mount_dir, face, hit_y );
    return true;
}

// Journal the partner cell a pair block will also write (the event does
// the actual write — we only record prev so undo can restore it). The
// partner's `wrote` is filled at verify time from the live cell.
static void journal_partner( RepGameState &state, McpUndoGroup *grp, const glm::ivec3 &pos, const Block *def, const BlockState &bs ) {
    glm::ivec3 partner;
    if ( def->is_door && !def->is_door_upper && def->door_partner != LAST_BLOCK_ID ) {
        partner = pos + glm::ivec3( 0, 1, 0 );
    } else if ( def->tall_plant_partner != LAST_BLOCK_ID && !def->is_tall_plant_upper ) {
        partner = pos + glm::ivec3( 0, 1, 0 );
    } else if ( def->bed_partner != LAST_BLOCK_ID && !def->is_bed_head ) {
        partner = pos + block_bed_partner_dir( def, bs.rotation );
    } else {
        return;
    }
    grp->cells.push_back( McpJournalCell{ partner, state.world.get_loaded_block( partner ), BlockState{ AIR, 0, 0, AIR, 0 }, false,
                                          LAST_BLOCK_ID } );
}

// One scheduled write: journal prev (+ partner prev), schedule the
// player-placement event, and queue the post-drain verification. Same
// call dbgcmd::setblock makes, container-loot marker included; survival
// removals drop like a player's (BreakDrops::Survival).
static void schedule_cell_write( RepGameState &state, McpUndoGroup *grp, McpPendingCall &call, const glm::ivec3 &pos,
                                 const BlockState &bs, int item, long delay ) {
    const BlockState prev = state.world.get_loaded_block( pos );
    if ( bs.id == AIR && state.multiplayer.is_active( ) &&
         net_container_kind_of_block( prev.id ) != nullptr ) {
        state.pending_container_loot.insert( pos );
    }
    const BreakDrops drops = ( bs.id == AIR && state.game_mode == GameMode_Survival && !state.bridge_mode ) ? BreakDrops::Survival : BreakDrops::None;
    grp->cells.push_back( McpJournalCell{ pos, prev, bs, true, LAST_BLOCK_ID } );
    const size_t journal_idx = grp->cells.size( ) - 1;
    journal_partner( state, grp, pos, block_definition_get_definition( bs.id ), bs );
    schedule_block_update<PlayerBlockPlacedEvent>( state, delay, pos, bs, false, drops, BreakDebris::None, true );
    call.cells.push_back( McpPendingCall::Cell{ pos, bs, journal_idx, item, 0 } );
}

// ---- read tools ------------------------------------------------------------

std::string mcp::player_json( RepGameState &state ) {
    const glm::dvec3 feet = agent_feet( state );
    const glm::ivec3 block( static_cast<int>( floor( feet.x ) ), static_cast<int>( floor( feet.y ) ),
                            static_cast<int>( floor( feet.z ) ) );
    const float yaw = fmodf( fmodf( state.camera.angle_H, 360.0f ) + 360.0f, 360.0f );
    static const char *dirs[ 8 ] = { "north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west" };
    json out;
    out[ "pos" ] = { feet.x, dim_display_block_y( feet.y ), feet.z };
    out[ "block" ] = { block.x, dim_display_block_y( block.y ), block.z };
    out[ "dimension" ] = dim_name( dimension_of_pos( feet ) );
    out[ "yaw" ] = yaw;
    out[ "facing" ] = dirs[ static_cast<int>( floorf( ( yaw + 22.5f ) / 45.0f ) ) % 8 ];
    out[ "game_mode" ] = state.game_mode == GameMode_Survival ? "survival" : "creative";
    out[ "health" ] = state.vitals.health;
    out[ "flying" ] = state.input.player_flying;
    out[ "input" ] = { { "left", state.input.mouse.buttons.left != 0 },
                       { "right", state.input.mouse.buttons.right != 0 },
                       { "middle", state.input.mouse.buttons.middle != 0 },
                       { "left_press_count", state.input.mouse.buttons.left_press_count },
                       { "right_press_count", state.input.mouse.buttons.right_press_count },
                       { "middle_press_count", state.input.mouse.buttons.middle_press_count },
                       { "left_click_delay", state.input.click_delay_left },
                       { "right_click_delay", state.input.click_delay_right },
                       { "middle_click_delay", state.input.click_delay_middle },
                       { "mining_progress", state.block_mining.progress_ticks } };
    if ( state.block_selection.selectionInBounds ) {
        out[ "target" ] = { { "block", { state.block_selection.pos_destroy.x, dim_display_block_y( state.block_selection.pos_destroy.y ),
                                         state.block_selection.pos_destroy.z } },
                            { "face", state.block_selection.face },
                            { "place_cell",
                              { state.block_selection.pos_create.x, dim_display_block_y( state.block_selection.pos_create.y ),
                                state.block_selection.pos_create.z } } };
    } else {
        out[ "target" ] = nullptr;
    }
    out[ "target_mob" ] = nullptr;
    if ( state.block_selection.target_mob >= 0 && state.block_selection.target_mob < static_cast<int>( state.world.mobs.count( ) ) ) {
        const uint32_t uid = state.world.mobs.remote_uid_at( state.block_selection.target_mob );
        std::string key;
        for ( const auto &pair : state.mcp.synced_mobs ) {
            if ( pair.second.uid == uid ) {
                key = pair.first;
                break;
            }
        }
        out[ "target_mob" ] = { { "uid", uid },
                                { "key", key },
                                { "type", state.world.mobs.def_at( state.block_selection.target_mob ).name },
                                { "dist", state.block_selection.target_mob_dist },
                                { "interactable", state.world.mobs.remote_interactable_at( state.block_selection.target_mob ) } };
    }
    out[ "target_item" ] = nullptr;
    if ( const ItemEntities::ItemEntity *target_item = state.world.items.entity_at( state.block_selection.target_item ) ) {
        std::string key;
        for ( const auto &pair : state.mcp.synced_items ) {
            if ( pair.second.id == target_item->id ) {
                key = pair.first;
                break;
            }
        }
        out[ "target_item" ] = { { "id", target_item->id },
                                 { "key", key },
                                 { "item", item_name( target_item->item ) },
                                 { "count", target_item->count },
                                 { "dist", state.block_selection.target_item_dist } };
    }
    out[ "selected_slot" ] = state.hotbar.getSelectedSlot( );
    const ItemID held = state.hotbar.getSelectedItem( );
    out[ "selected_item" ] = held == LAST_BLOCK_ID ? json( nullptr ) : json( item_name( held ) );
    auto inv = []( auto slot_at, int n ) {
        json arr = json::array( );
        for ( int i = 0; i < n; i++ ) {
            const InventorySlot s = slot_at( i );
            if ( s.item_id == LAST_BLOCK_ID || s.quantity <= 0 ) {
                continue;
            }
            const char *name = item_name( static_cast<ItemID>( s.item_id ) );
            arr.push_back( { { "slot", i }, { "item", name != nullptr ? name : "?" }, { "count", s.quantity } } );
        }
        return arr;
    };
    out[ "hotbar" ] = inv( [ & ]( int i ) { return state.hotbar.getSlotContents( i ); }, HOTBAR_WIDTH * HOTBAR_HEIGHT );
    out[ "survival_inventory" ] = inv( [ & ]( int i ) { return state.survival_inventory.getSlots( )[ i ]; },
                                       SURVIVAL_INVENTORY_WIDTH * SURVIVAL_INVENTORY_HEIGHT );
    out[ "armor" ] = inv( [ & ]( int i ) { return state.armor[ i ]; }, ARMOR_SLOT_COUNT );
    return out.dump( );
}

static json tool_get_blocks( RepGameState &state, const json &args, std::string &err ) {
    const glm::ivec3 a = agent_block_pos( state, { { "x", args.value( "x1", 0.0 ) }, { "y", args.value( "y1", 0.0 ) }, { "z", args.value( "z1", 0.0 ) } },
                                          args.value( "relative", false ) );
    const glm::ivec3 b = agent_block_pos( state, { { "x", args.value( "x2", 0.0 ) }, { "y", args.value( "y2", 0.0 ) }, { "z", args.value( "z2", 0.0 ) } },
                                          args.value( "relative", false ) );
    const glm::ivec3 lo = glm::min( a, b ), hi = glm::max( a, b );
    const glm::ivec3 size = hi - lo + glm::ivec3( 1 );
    const long long cells_total = static_cast<long long>( size.x ) * size.y * size.z;
    if ( cells_total <= 0 ) {
        err = "empty box";
        return json( );
    }
    std::vector<std::string> palette;
    std::unordered_map<BlockID, int> palette_idx;
    json entries = json::array( );
    long long visited = 0, unloaded = 0;
    bool truncated = false;
    bool done = false;
    for ( int x = lo.x; x <= hi.x && !done; x++ ) {
        for ( int y = lo.y; y <= hi.y && !done; y++ ) {
            for ( int z = lo.z; z <= hi.z && !done; z++ ) {
                if ( visited >= 32768 ) {
                    truncated = true;
                    done = true;
                    break;
                }
                visited++;
                const glm::ivec3 pos( x, y, z );
                const BlockState bs = state.world.get_loaded_block( pos );
                if ( cell_unloaded( bs ) ) {
                    unloaded++;
                    continue;
                }
                if ( bs.id == AIR ) {
                    continue;
                }
                auto it = palette_idx.find( bs.id );
                if ( it == palette_idx.end( ) ) {
                    const char *name = block_definition_get_name( bs.id );
                    it = palette_idx.emplace( bs.id, static_cast<int>( palette.size( ) ) ).first;
                    palette.push_back( name != nullptr ? name : "?" );
                }
                entries.push_back( { x, dim_display_block_y( y ), z, it->second, bs.rotation } );
            }
        }
    }
    return json{ { "palette", palette }, { "blocks", entries }, { "unloaded", unloaded }, { "truncated", truncated } };
}

// Natural terrain over a box: like get_blocks but the cells come from
// NaturalTerrain (CPU regen, works for unloaded chunks). Caps are hard
// errors — regenerating a chunk is far pricier than reading a live one.
static json tool_get_natural_blocks( RepGameState &state, const json &args, std::string &err ) {
    const glm::ivec3 a = agent_block_pos( state, { { "x", args.value( "x1", 0.0 ) }, { "y", args.value( "y1", 0.0 ) }, { "z", args.value( "z1", 0.0 ) } },
                                          args.value( "relative", false ) );
    const glm::ivec3 b = agent_block_pos( state, { { "x", args.value( "x2", 0.0 ) }, { "y", args.value( "y2", 0.0 ) }, { "z", args.value( "z2", 0.0 ) } },
                                          args.value( "relative", false ) );
    const glm::ivec3 lo = glm::min( a, b ), hi = glm::max( a, b );
    const glm::ivec3 size = hi - lo + glm::ivec3( 1 );
    const long long cells_total = static_cast<long long>( size.x ) * size.y * size.z;
    if ( cells_total <= 0 ) {
        err = "empty box";
        return json( );
    }
    if ( cells_total > 32768 ) {
        err = "box exceeds 32768 cells";
        return json( );
    }
    const long long chunks = NaturalTerrain::chunks_spanned( lo, hi );
    if ( chunks > 8 ) {
        char buf[ 96 ];
        snprintf( buf, sizeof( buf ), "box spans %lld chunks (max 8); query a smaller box", chunks );
        err = buf;
        return json( );
    }
    const bool changed_only = args.value( "changed_only", false );
    NaturalTerrain natural;
    std::vector<std::string> palette;
    std::unordered_map<BlockID, int> palette_idx;
    json entries = json::array( );
    long long unloaded = 0, changed = 0;
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++ ) {
                const glm::ivec3 pos( x, y, z );
                const BlockState live = state.world.get_loaded_block( pos );
                const bool is_unloaded = cell_unloaded( live );
                unloaded += is_unloaded ? 1 : 0;
                if ( changed_only && is_unloaded ) {
                    continue;
                }
                const BlockState nat = natural.get_block( pos );
                if ( changed_only ) {
                    if ( state_equal( live, nat ) ) {
                        continue;
                    }
                } else {
                    if ( !is_unloaded && !state_equal( live, nat ) ) {
                        changed++;
                    }
                    if ( nat.id == AIR ) {
                        continue;
                    }
                }
                auto it = palette_idx.find( nat.id );
                if ( it == palette_idx.end( ) ) {
                    const char *name = block_definition_get_name( nat.id );
                    it = palette_idx.emplace( nat.id, static_cast<int>( palette.size( ) ) ).first;
                    palette.push_back( name != nullptr ? name : "?" );
                }
                entries.push_back( { x, dim_display_block_y( y ), z, it->second, nat.rotation } );
            }
        }
    }
    if ( changed_only ) {
        changed = static_cast<long long>( entries.size( ) );
    }
    return json{ { "palette", palette }, { "blocks", entries }, { "unloaded", unloaded }, { "changed", changed } };
}

static json tool_get_heights( RepGameState &state, const json &args, std::string &err ) {
    const glm::dvec3 feet = agent_feet( state );
    const bool relative = args.value( "relative", false );
    const int x1 = static_cast<int>( floor( args.value( "x1", 0.0 ) + ( relative ? feet.x : 0.0 ) ) );
    const int z1 = static_cast<int>( floor( args.value( "z1", 0.0 ) + ( relative ? feet.z : 0.0 ) ) );
    const int x2 = static_cast<int>( floor( args.value( "x2", 0.0 ) + ( relative ? feet.x : 0.0 ) ) );
    const int z2 = static_cast<int>( floor( args.value( "z2", 0.0 ) + ( relative ? feet.z : 0.0 ) ) );
    const int lox = std::min( x1, x2 ), hix = std::max( x1, x2 );
    const int loz = std::min( z1, z2 ), hiz = std::max( z1, z2 );
    if ( hix - lox + 1 > 128 || hiz - loz + 1 > 128 ) {
        err = "height scan exceeds 128x128 columns";
        return json( );
    }
    // Bound the top-down scan to the loaded vertical window: the chunk
    // torus spans CHUNK_RADIUS_Y chunks each way from the player's chunk.
    const int cy = static_cast<int>( glm::floor( feet.y / CHUNK_SIZE_Y ) );
    const int y_top = ( cy + CHUNK_RADIUS_Y + 1 ) * CHUNK_SIZE_Y - 1;
    const int y_bot = ( cy - CHUNK_RADIUS_Y ) * CHUNK_SIZE_Y;
    const int probe_y = static_cast<int>( glm::floor( feet.y ) );
    json heights = json::array( );
    int unloaded_cols = 0;
    for ( int x = lox; x <= hix; x++ ) {
        for ( int z = loz; z <= hiz; z++ ) {
            if ( cell_unloaded( state.world.get_loaded_block( glm::ivec3( x, probe_y, z ) ) ) ) {
                heights.push_back( { x, z, nullptr } );
                unloaded_cols++;
                continue;
            }
            int top = -1;
            for ( int y = y_top; y >= y_bot; y-- ) {
                const BlockState bs = state.world.get_loaded_block( glm::ivec3( x, y, z ) );
                if ( cell_unloaded( bs ) ) {
                    continue;
                }
                if ( bs.id != AIR ) {
                    top = dim_display_block_y( y );
                    break;
                }
            }
            heights.push_back( { x, z, top >= 0 ? json( top ) : json( nullptr ) } );
        }
    }
    return json{ { "heights", heights }, { "unloaded", unloaded_cols } };
}

static json tool_list_blocks( RepGameState &state, const json &args ) {
    const std::string filter = args.value( "filter", "" );
    const int limit = std::min( args.value( "limit", 200 ), 200 );
    json out = json::array( );
    for ( unsigned int id = 0; id < static_cast<unsigned int>( LAST_BLOCK_ID ) && static_cast<int>( out.size( ) ) < limit; id++ ) {
        if ( id == AIR || !block_id_defined( id ) ) {
            continue;
        }
        const char *name = block_definition_get_name( static_cast<BlockID>( id ) );
        if ( name == nullptr ) {
            continue;
        }
        if ( !filter.empty( ) ) {
            // Case-insensitive substring match (no strcasestr under -std=c++17).
            const size_t nl = strlen( name ), fl = filter.size( );
            bool hit = false;
            for ( size_t i = 0; i + fl <= nl && !hit; i++ ) {
                hit = strncasecmp( name + i, filter.c_str( ), fl ) == 0;
            }
            if ( !hit ) {
                continue;
            }
        }
        const Block *def = block_definition_get_definition( static_cast<BlockID>( id ) );
        out.push_back( { { "name", name },
                         { "rotates", def->rotate_on_placement },
                         { "pair", ( def->is_door && !def->is_door_upper ) || ( def->bed_partner != LAST_BLOCK_ID && !def->is_bed_head ) ||
                                       ( def->tall_plant_partner != LAST_BLOCK_ID && !def->is_tall_plant_upper ) },
                         { "half", def->is_stairs || def->is_slab } } );
    }
    return json{ { "blocks", out } };
}

// ---- say --------------------------------------------------------------------

// Split `text` into <=240-char chunks on word boundaries — whitespace
// runs (incl. newlines) collapse to single spaces, words longer than a
// line are hard-split. The wire text cap is 256 including the "[AI] "
// prefix.
static std::vector<std::string> say_wrap( const std::string &text ) {
    std::vector<std::string> lines;
    std::string cur;
    auto is_ws = []( char c ) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; };
    size_t i = 0;
    while ( i < text.size( ) ) {
        while ( i < text.size( ) && is_ws( text[ i ] ) ) {
            i++;
        }
        const size_t start = i;
        while ( i < text.size( ) && !is_ws( text[ i ] ) ) {
            i++;
        }
        if ( start == i ) {
            break;
        }
        std::string word = text.substr( start, i - start );
        while ( word.size( ) > 240 ) {
            if ( !cur.empty( ) ) {
                lines.push_back( cur );
                cur.clear( );
            }
            lines.push_back( word.substr( 0, 240 ) );
            word.erase( 0, 240 );
        }
        if ( !cur.empty( ) && cur.size( ) + 1 + word.size( ) > 240 ) {
            lines.push_back( cur );
            cur.clear( );
        }
        cur += ( cur.empty( ) ? "" : " " ) + word;
    }
    if ( !cur.empty( ) ) {
        lines.push_back( cur );
    }
    if ( lines.empty( ) ) {
        lines.push_back( "" );
    }
    return lines;
}

// The 20-line cap counts against the group the agent is speaking in
// (the active request's, or the direct group).
std::string mcp::say_send( RepGameState &state, const std::string &text ) {
    const std::vector<std::string> chunks = say_wrap( text );
    McpUndoGroup *grp = mcp::group_for_writes( state );
    int sent = 0, dropped = 0;
    for ( const std::string &chunk : chunks ) {
        if ( grp != nullptr && grp->say_used >= 20 ) {
            dropped++;
            continue;
        }
        if ( grp != nullptr ) {
            grp->say_used++;
        }
        sent++;
        if ( state.multiplayer.is_active( ) ) {
            // The server broadcasts player chat back to the sender, so the
            // line lands in our own log through the echo.
            state.multiplayer.send_chat( CHAT_KIND_PLAYER, "", "[AI] " + chunk );
        } else {
            state.chat.push( CHAT_KIND_AI, "", "", chunk, state.tick_number );
        }
    }
    return json{ { "lines", sent }, { "dropped", dropped } }.dump( );
}

// ---- write tools -----------------------------------------------------------

// Parse, journal and schedule one place_blocks/fill batch. Survival
// budgets the batch per item in list order — cells past the inventory's
// stock come out missing_material. On success the McpPendingCall sits in
// state.mcp.pending_calls and mcp::tick replies after the drain.
static bool schedule_batch( RepGameState &state, int gen, long long sock_id, bool chat_report, const std::vector<glm::ivec3> &positions,
                            const std::vector<BlockState> &wanted, const std::vector<int> &pre_status, std::unordered_map<int, int> &missing,
                            std::string &err ) {
    // Bridge MCP writes are world-mirror maintenance, not player crafting:
    // they must not consume the mirrored authoritative inventory even though
    // the visible game mode is survival.
    const bool survival = state.game_mode == GameMode_Survival && !state.bridge_mode;
    std::unordered_map<int, int> used, scheduled;
    McpUndoGroup *grp = mcp::group_for_writes( state );
    McpPendingCall call;
    call.sock_id = sock_id;
    call.gen = gen;
    call.no_reply = false;
    call.chat_report = chat_report;
    call.scheduled_tick = state.tick_number;
    call.is_undo = false;
    call.group_id = grp->id;
    call.journal_start = grp->cells.size( );
    // The queue orders only by tick, so same-cell writes in one batch are
    // spaced a tick apart: the k-th write to a position (k counting the
    // earlier ones) lands at tick +k and the last write wins.
    std::unordered_map<glm::ivec3, long> writes_at;
    long max_delay = 0;
    for ( size_t i = 0; i < positions.size( ); i++ ) {
        if ( pre_status[ i ] != 0 ) {
            call.cells.push_back( McpPendingCall::Cell{ positions[ i ], wanted[ i ], SIZE_MAX, LAST_BLOCK_ID, pre_status[ i ] } );
            continue;
        }
        int item = LAST_BLOCK_ID;
        if ( survival && wanted[ i ].id != AIR ) {
            item = wanted[ i ].id;
            // Concurrent calls reserve their spend at schedule time;
            // what the inventory still shows isn't all spendable.
            const auto res = state.mcp.reserved_items.find( item );
            const int have = state.hotbar.countItem( item ) + state.survival_inventory.countItem( item ) -
                             ( res != state.mcp.reserved_items.end( ) ? res->second : 0 );
            const int spend = ++used[ item ];
            if ( spend > have ) {
                missing[ item ]++;
                call.cells.push_back( McpPendingCall::Cell{ positions[ i ], wanted[ i ], SIZE_MAX, item, 2 } );
                continue;
            }
        }
        const long delay = writes_at[ positions[ i ] ]++;
        max_delay = std::max( max_delay, delay );
        schedule_cell_write( state, grp, call, positions[ i ], wanted[ i ], item, delay );
        if ( item != LAST_BLOCK_ID ) {
            scheduled[ item ]++;
        }
    }
    // Verify once the drain holding the last delayed write has run.
    call.scheduled_tick = state.tick_number + max_delay;
    // Reserve this batch's spend only now — `used` already carried it for
    // the budget checks above; the map guards the NEXT concurrent batch
    // (adding mid-loop would double-count `spend` against `have`).
    for ( const auto &kv : scheduled ) {
        state.mcp.reserved_items[ kv.first ] += kv.second;
    }
    state.mcp.pending_calls.push_back( std::move( call ) );
    (void)err;
    return true;
}

// MCP-local name resolution on top of dbgcmd::block_from_name —
// SLIME_BLOCK is plain SLIME, so retry that shape before giving up.
static BlockID mcp_block_from_name( const std::string &name ) {
    BlockID id = dbgcmd::block_from_name( name.c_str( ) );
    std::string upper = name;
    for ( char &ch : upper ) {
        ch = static_cast<char>( toupper( ch ) );
    }
    if ( id == LAST_BLOCK_ID && upper.size( ) > 6 && upper.compare( upper.size( ) - 6, 6, "_BLOCK" ) == 0 ) {
        id = dbgcmd::block_from_name( name.substr( 0, name.size( ) - 6 ).c_str( ) );
    }
    return id;
}

// The name -> err path of mcp_block_from_name: on a miss, suggest up to
// five defined block names sharing an '_'-separated token (case
// insensitive, length >= 3, ignoring the token BLOCK).
static BlockID mcp_block_from_name( const std::string &name, std::string &err ) {
    const BlockID id = mcp_block_from_name( name );
    if ( id != LAST_BLOCK_ID ) {
        return id;
    }
    std::vector<std::string> tokens;
    for ( size_t start = 0; start < name.size( ); ) {
        const size_t under = name.find( '_', start );
        std::string tok = name.substr( start, under == std::string::npos ? under : under - start );
        for ( char &ch : tok ) {
            ch = static_cast<char>( toupper( ch ) );
        }
        if ( tok.size( ) >= 3 && tok != "BLOCK" ) {
            tokens.push_back( tok );
        }
        if ( under == std::string::npos ) {
            break;
        }
        start = under + 1;
    }
    std::vector<std::pair<int, std::string>> scored;
    for ( unsigned int bid = 0; bid < static_cast<unsigned int>( LAST_BLOCK_ID ); bid++ ) {
        if ( bid == AIR || !block_id_defined( bid ) ) {
            continue;
        }
        const char *bname = block_definition_get_name( static_cast<BlockID>( bid ) );
        if ( bname == nullptr ) {
            continue;
        }
        int shared = 0;
        for ( const std::string &tok : tokens ) {
            // Token match: the candidate name split on '_' contains tok.
            const std::string hay( bname );
            for ( size_t s2 = 0; s2 <= hay.size( ); ) {
                const size_t u2 = hay.find( '_', s2 );
                const std::string btok = hay.substr( s2, u2 == std::string::npos ? u2 : u2 - s2 );
                if ( btok == tok ) {
                    shared++;
                    break;
                }
                if ( u2 == std::string::npos ) {
                    break;
                }
                s2 = u2 + 1;
            }
        }
        if ( shared > 0 ) {
            scored.push_back( { -shared, bname } );
        }
    }
    std::sort( scored.begin( ), scored.end( ),
               []( const std::pair<int, std::string> &a, const std::pair<int, std::string> &b ) {
                   return a.first != b.first ? a.first < b.first : a.second.size() < b.second.size();
               } );
    err = "unknown block " + name;
    if ( !scored.empty( ) ) {
        err += " — similar:";
        for ( size_t i = 0; i < scored.size( ) && i < 5; i++ ) {
            err += " " + scored[ i ].second + ( i + 1 < scored.size( ) && i + 1 < 5 ? "," : "" );
        }
        err += " (call list_blocks for exact names)";
    }
    return LAST_BLOCK_ID;
}

static bool edits_refused( RepGameState &state, std::string &err ) {
    if ( state.mcp.edits_cancelled ) {
        err = "cancelled by player";
        return true;
    }
    return false;
}

static bool tool_place_blocks( RepGameState &state, const json &args, int gen, long long sock_id, std::string &err ) {
    if ( edits_refused( state, err ) ) {
        return false;
    }
    if ( !args.contains( "blocks" ) || !args[ "blocks" ].is_array( ) ) {
        err = "blocks must be an array";
        return false;
    }
    if ( args[ "blocks" ].size( ) > 4096 ) {
        err = "place_blocks exceeds 4096 entries";
        return false;
    }
    const bool relative = args.value( "relative", false );
    std::vector<glm::ivec3> positions;
    std::vector<BlockState> wanted;
    std::vector<int> pre_status;
    for ( const json &cell : args[ "blocks" ] ) {
        const glm::ivec3 pos = agent_block_pos( state, cell, relative );
        const BlockID id = mcp_block_from_name( cell.value( "block", "" ), err );
        if ( id == LAST_BLOCK_ID ) {
            return false;
        }
        const Block *def = block_definition_get_definition( id );
        unsigned char rotation;
        if ( !entry_rotation( state, def, cell, rotation, err ) ) {
            return false;
        }
        positions.push_back( pos );
        wanted.push_back( BlockState{ id, rotation, 0, id, 0 } );
        pre_status.push_back( cell_unloaded( state.world.get_loaded_block( pos ) ) ? 1 : 0 );
    }
    std::unordered_map<int, int> missing;
    return schedule_batch( state, gen, sock_id, false, positions, wanted, pre_status, missing, err );
}

static bool tool_fill( RepGameState &state, const json &args, int gen, long long sock_id, std::string &err ) {
    if ( edits_refused( state, err ) ) {
        return false;
    }
    const bool relative = args.value( "relative", false );
    const glm::ivec3 a = agent_block_pos( state, { { "x", args.value( "x1", 0.0 ) }, { "y", args.value( "y1", 0.0 ) }, { "z", args.value( "z1", 0.0 ) } },
                                          relative );
    const glm::ivec3 b = agent_block_pos( state, { { "x", args.value( "x2", 0.0 ) }, { "y", args.value( "y2", 0.0 ) }, { "z", args.value( "z2", 0.0 ) } },
                                          relative );
    const glm::ivec3 lo = glm::min( a, b ), hi = glm::max( a, b );
    const glm::ivec3 size = hi - lo + glm::ivec3( 1 );
    if ( static_cast<long long>( size.x ) * size.y * size.z > 65536 ) {
        err = "fill exceeds 65536 cells";
        return false;
    }
    const BlockID id = mcp_block_from_name( args.value( "block", "" ), err );
    if ( id == LAST_BLOCK_ID ) {
        return false;
    }
    unsigned char rotation;
    if ( !entry_rotation( state, block_definition_get_definition( id ), args, rotation, err ) ) {
        return false;
    }
    const bool hollow = args.value( "hollow", false );
    const BlockState bs{ id, rotation, 0, id, 0 };
    std::vector<glm::ivec3> positions;
    std::vector<BlockState> wanted;
    std::vector<int> pre_status;
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++ ) {
                if ( hollow && x != lo.x && x != hi.x && y != lo.y && y != hi.y && z != lo.z && z != hi.z ) {
                    continue;
                }
                const glm::ivec3 pos( x, y, z );
                positions.push_back( pos );
                wanted.push_back( bs );
                pre_status.push_back( cell_unloaded( state.world.get_loaded_block( pos ) ) ? 1 : 0 );
            }
        }
    }
    std::unordered_map<int, int> missing;
    return schedule_batch( state, gen, sock_id, false, positions, wanted, pre_status, missing, err );
}

// ---- set_blocks: dense box straight into chunk storage -----------------

// place_blocks/fill route every cell through PlayerBlockPlacedEvent —
// placement rules, pair logic, one event per cell, and a hard abort past
// 100k events per drain. set_blocks is the bulk path (imports, scene
// mirrors): World::write_bulk_cell does the same storage mutation while
// finish_bulk_writes batches the per-cell bookkeeping per touched chunk.
// Creative only: nothing charges items, and no placement/pair/survive
// rules run — door uppers, bed heads and the like are the caller's cells
// to write.
static bool direct_write_cell( RepGameState &state, const glm::ivec3 &pos, const BlockState &bs ) {
    if ( !state.world.write_bulk_cell( pos, bs ) ) {
        return false;
    }
    if ( state.multiplayer.is_active( ) ) {
        state.multiplayer.set_block( pos, bs, 0 );
    }
    return true;
}

// Dense-box write: palette + a flat [palette_idx,rotation] pair per box
// cell in get_blocks order (x outer, y, z inner) — every cell in the box
// is written, so gaps need explicit air entries. Journaled for undo.
static bool tool_set_blocks( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( edits_refused( state, err ) ) {
        return true;
    }
    if ( state.game_mode != GameMode_Creative ) {
        err = "set_blocks is creative only";
        return true;
    }
    const bool relative = args.value( "relative", false );
    const glm::ivec3 a = agent_block_pos( state, { { "x", args.value( "x1", 0.0 ) }, { "y", args.value( "y1", 0.0 ) }, { "z", args.value( "z1", 0.0 ) } },
                                          relative );
    const glm::ivec3 b = agent_block_pos( state, { { "x", args.value( "x2", 0.0 ) }, { "y", args.value( "y2", 0.0 ) }, { "z", args.value( "z2", 0.0 ) } },
                                          relative );
    const glm::ivec3 lo = glm::min( a, b ), hi = glm::max( a, b );
    const glm::ivec3 size = hi - lo + glm::ivec3( 1 );
    const long long cells_total = static_cast<long long>( size.x ) * size.y * size.z;
    if ( cells_total <= 0 ) {
        err = "empty box";
        return true;
    }
    if ( cells_total > CHUNK_SIZE_X * CHUNK_SIZE_Y * CHUNK_SIZE_Z ) {
        err = "set_blocks box exceeds one chunk of cells";
        return true;
    }
    if ( !args.contains( "palette" ) || !args[ "palette" ].is_array( ) ) {
        err = "palette must be an array of block names";
        return true;
    }
    std::vector<BlockID> palette;
    for ( const json &p : args[ "palette" ] ) {
        if ( !p.is_string( ) ) {
            err = "palette entries must be block names";
            return true;
        }
        const BlockID id = mcp_block_from_name( p.get<std::string>( ), err );
        if ( id == LAST_BLOCK_ID ) {
            return true;
        }
        palette.push_back( id );
    }
    if ( !args.contains( "cells" ) || !args[ "cells" ].is_array( ) ) {
        err = "cells must be a flat [palette_idx,rotation] array";
        return true;
    }
    const json &cells = args[ "cells" ];
    if ( cells.size( ) != static_cast<size_t>( cells_total ) * 2 ) {
        err = "cells must hold a palette_idx,rotation pair for every box cell";
        return true;
    }
    McpUndoGroup *grp = mcp::group_for_writes( state );
    long long written = 0, skipped = 0, unloaded = 0;
    size_t ci = 0;
    for ( int x = lo.x; x <= hi.x; x++ ) {
        for ( int y = lo.y; y <= hi.y; y++ ) {
            for ( int z = lo.z; z <= hi.z; z++, ci += 2 ) {
                const int pi = cells[ ci ].get<int>( );
                if ( pi < 0 || static_cast<size_t>( pi ) >= palette.size( ) ) {
                    // Cells already written still need their chunk flags.
                    state.world.finish_bulk_writes( );
                    err = "cells palette index out of range";
                    return true;
                }
                const BlockID id = palette[ pi ];
                const BlockState bs{ id, static_cast<unsigned char>( cells[ ci + 1 ].get<int>( ) & 0xff ), 0, id, 0 };
                const glm::ivec3 pos( x, y, z );
                const BlockState prev = state.world.get_loaded_block( pos );
                if ( cell_unloaded( prev ) ) {
                    unloaded++;
                    continue;
                }
                if ( state_equal( prev, bs ) ) {
                    skipped++;
                    continue;
                }
                if ( grp != nullptr ) {
                    grp->cells.push_back( McpJournalCell{ pos, prev, bs, true, LAST_BLOCK_ID } );
                }
                direct_write_cell( state, pos, bs );
                if ( grp != nullptr ) {
                    // The stored state is what undo restores against —
                    // read it back so Chunk::set_block's waterlogging
                    // normalization lands in `wrote`.
                    grp->cells.back( ).wrote = state.world.get_loaded_block( pos );
                }
                written++;
            }
        }
    }
    state.world.finish_bulk_writes( );
    result_json = json{ { "written", written }, { "skipped", skipped }, { "unloaded", unloaded } }.dump( );
    return true;
}

// Sparse sibling of set_blocks: the same direct storage mutation, but for
// scattered cells listed individually instead of a dense box. Where
// place_blocks would queue one block-update event (and one light recheck)
// per entry, a whole call lands here as immediate writes plus a single
// finish_bulk_writes — one relight per touched chunk. Entries keep the
// place_blocks shape and last-write-wins ordering; occupants are replaced
// outright, so no air-clear entries are needed. Failed cells report like
// place_blocks so callers can retry them selectively.
static bool tool_set_sparse( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( edits_refused( state, err ) ) {
        return true;
    }
    if ( state.game_mode != GameMode_Creative ) {
        err = "set_sparse is creative only";
        return true;
    }
    if ( !args.contains( "blocks" ) || !args[ "blocks" ].is_array( ) ) {
        err = "blocks must be an array";
        return true;
    }
    if ( args[ "blocks" ].size( ) > 8192 ) {
        err = "set_sparse exceeds 8192 entries";
        return true;
    }
    const bool relative = args.value( "relative", false );
    McpUndoGroup *grp = mcp::group_for_writes( state );
    long long written = 0, skipped = 0, unloaded = 0, more = 0;
    json cells = json::array( );
    const auto note_unloaded = [ & ]( const glm::ivec3 &pos ) {
        unloaded++;
        if ( cells.size( ) < 50 ) {
            cells.push_back( json{ { "pos", { pos.x, dim_display_block_y( pos.y ), pos.z } }, { "status", "unloaded" } } );
        } else {
            more++;
        }
    };
    for ( const json &cell : args[ "blocks" ] ) {
        const glm::ivec3 pos = agent_block_pos( state, cell, relative );
        const BlockID id = mcp_block_from_name( cell.value( "block", "" ), err );
        if ( id == LAST_BLOCK_ID ) {
            state.world.finish_bulk_writes( );
            return true;
        }
        unsigned char rotation;
        if ( !entry_rotation( state, block_definition_get_definition( id ), cell, rotation, err ) ) {
            state.world.finish_bulk_writes( );
            return true;
        }
        const BlockState bs{ id, rotation, 0, id, 0 };
        const BlockState prev = state.world.get_loaded_block( pos );
        if ( cell_unloaded( prev ) ) {
            note_unloaded( pos );
            continue;
        }
        if ( state_equal( prev, bs ) ) {
            skipped++;
            continue;
        }
        if ( grp != nullptr ) {
            grp->cells.push_back( McpJournalCell{ pos, prev, bs, true, LAST_BLOCK_ID } );
        }
        if ( !direct_write_cell( state, pos, bs ) ) {
            if ( grp != nullptr ) {
                grp->cells.pop_back( );
            }
            note_unloaded( pos );
            continue;
        }
        if ( grp != nullptr ) {
            grp->cells.back( ).wrote = state.world.get_loaded_block( pos );
        }
        written++;
    }
    state.world.finish_bulk_writes( );
    result_json = json{ { "written", written }, { "skipped", skipped }, { "unloaded", unloaded }, { "cells", cells }, { "more", more } }.dump( );
    return true;
}

// Shared by the `undo` tool and `/ai undo` (chat_report routes the result
// into the local chat log instead of the socket).
bool mcp::undo( RepGameState &state, const std::string &args_json, int gen, long long sock_id, bool chat_report, std::string &err ) {
    json args;
    try {
        args = json::parse( args_json.empty( ) ? "{}" : args_json );
    } catch ( ... ) {
        err = "bad args JSON";
        return false;
    }
    if ( state.mcp.undo_groups.empty( ) ) {
        err = "nothing to undo";
        return false;
    }
    int group_id = 0;
    auto it = state.mcp.undo_groups.end( );
    if ( args.contains( "request_id" ) ) {
        group_id = args.value( "request_id", 0 );
        it = std::find_if( state.mcp.undo_groups.begin( ), state.mcp.undo_groups.end( ),
                           [ group_id ]( const McpUndoGroup &g ) { return g.id == group_id; } );
        if ( it == state.mcp.undo_groups.end( ) ) {
            err = "no undo group for request " + std::to_string( group_id );
            return false;
        }
    } else {
        it = state.mcp.undo_groups.end( ) - 1; // newest
    }
    const McpUndoGroup grp = *it; // copy — erased below before scheduling
    state.mcp.undo_groups.erase( it );

    McpPendingCall call;
    call.sock_id = sock_id;
    call.gen = gen;
    call.no_reply = false;
    call.chat_report = chat_report;
    call.scheduled_tick = state.tick_number;
    call.is_undo = true;
    call.group_id = grp.id;
    // Reverse order, only where the cell still holds what the agent wrote —
    // cells the player changed since are skipped, never wiped.
    for ( auto cit = grp.cells.rbegin( ); cit != grp.cells.rend( ); ++cit ) {
        const McpJournalCell &jc = *cit;
        const BlockState live = state.world.get_loaded_block( jc.pos );
        int status = 0;
        if ( cell_unloaded( live ) ) {
            status = 1;
        } else if ( !jc.has_wrote ) {
            status = state_equal( live, jc.prev ) ? 4 : 3;
        } else if ( !state_equal( live, jc.wrote ) ) {
            status = 3;
        }
        if ( status == 0 && state_equal( live, jc.prev ) ) {
            status = 4; // already reverted
        }
        call.cells.push_back( McpPendingCall::Cell{ jc.pos, jc.prev, SIZE_MAX, jc.consumed_item, status } );
        if ( status == 0 ) {
            // Direct-storage restore: a large group can't go through the
            // event queue (a drain aborts past 100k events), and it needs
            // no pair/replaceable handling — every journaled cell is
            // restored literally.
            if ( !direct_write_cell( state, jc.pos, jc.prev ) ) {
                call.cells.back( ).status = 1;
            }
        }
    }
    state.world.finish_bulk_writes( );
    call.scheduled_tick = state.tick_number;
    state.mcp.pending_calls.push_back( std::move( call ) );
    return true;
}

// ---- ephemeral remote-mob sync ---------------------------------------------

static bool json_number_or( const json &obj, const char *key, double fallback, double &out ) {
    if ( !obj.contains( key ) ) {
        out = fallback;
        return true;
    }
    if ( !obj[ key ].is_number( ) ) {
        return false;
    }
    out = obj[ key ].get<double>( );
    return std::isfinite( out );
}

static bool mob_type_from_name( const std::string &name, MobType &out ) {
    for ( int t = 0; t < MOB_TYPE_COUNT; t++ ) {
        if ( name == mob_types[ t ].name ) {
            out = static_cast<MobType>( t );
            return true;
        }
    }
    return false;
}

// sync_mobs is a complete-set replication primitive for external entity
// mirrors: each entry carries a stable caller key, and keys missing from the
// next call are removed by default. The entities are ephemeral remote mobs —
// never persisted, never raycast targets, and cleaned up when the MCP shim
// disconnects.
static bool tool_sync_mobs( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "mobs" ) || !args[ "mobs" ].is_array( ) ) {
        err = "sync_mobs requires a mobs array";
        return true;
    }
    const json &entries = args[ "mobs" ];
    if ( entries.size( ) > MAX_MOBS ) {
        err = "sync_mobs accepts at most " + std::to_string( MAX_MOBS ) + " entries";
        return true;
    }
    if ( args.contains( "remove_missing" ) && !args[ "remove_missing" ].is_boolean( ) ) {
        err = "remove_missing must be a boolean";
        return true;
    }
    const bool remove_missing = !args.contains( "remove_missing" ) || args[ "remove_missing" ].get<bool>( );
    std::unordered_set<std::string> seen;
    json failed = json::array( );
    int spawned = 0;
    int updated = 0;
    auto fail_entry = [ &failed ]( const std::string &key, const std::string &reason ) {
        failed.push_back( json{ { "key", key }, { "reason", reason } } );
    };
    const DimensionId dim = dimension_of_pos( agent_feet( state ) );
    for ( const json &entry : entries ) {
        const std::string key = entry.contains( "key" ) && entry[ "key" ].is_string( ) ? entry[ "key" ].get<std::string>( ) : "";
        const std::string type_name = entry.contains( "type" ) && entry[ "type" ].is_string( ) ? entry[ "type" ].get<std::string>( ) : "";
        if ( key.empty( ) || key.size( ) > 96 ) {
            fail_entry( key, "bad_key" );
            continue;
        }
        if ( seen.count( key ) != 0 ) {
            fail_entry( key, "duplicate_key" );
            continue;
        }
        seen.insert( key );
        MobType type = MOB_TYPE_COUNT;
        if ( !mob_type_from_name( type_name, type ) ) {
            fail_entry( key, "unknown_type" );
            continue;
        }
        if ( !entry.contains( "pos" ) || !entry[ "pos" ].is_array( ) || entry[ "pos" ].size( ) != 3 ) {
            fail_entry( key, "bad_pos" );
            continue;
        }
        glm::dvec3 feet( 0.0 );
        bool pos_ok = true;
        for ( int i = 0; i < 3; i++ ) {
            pos_ok &= entry[ "pos" ][ i ].is_number( );
            if ( pos_ok ) {
                feet[ i ] = entry[ "pos" ][ i ].get<double>( );
                pos_ok = std::isfinite( feet[ i ] );
            }
        }
        double yaw = 0.0;
        double pitch = 0.0;
        pos_ok &= json_number_or( entry, "yaw", 0.0, yaw ) && json_number_or( entry, "pitch", 0.0, pitch );
        if ( !pos_ok ) {
            fail_entry( key, "bad_pos" );
            continue;
        }
        std::string name;
        if ( entry.contains( "name" ) ) {
            if ( !entry[ "name" ].is_string( ) ) {
                fail_entry( key, "bad_name" );
                continue;
            }
            name = entry[ "name" ].get<std::string>( );
            if ( name.size( ) > 64 ) {
                fail_entry( key, "name_too_long" );
                continue;
            }
        }
        bool collides = true;
        if ( entry.contains( "collides" ) ) {
            if ( !entry[ "collides" ].is_boolean( ) ) {
                fail_entry( key, "bad_collides" );
                continue;
            }
            collides = entry[ "collides" ].get<bool>( );
        }
        bool interactable = false;
        if ( entry.contains( "interactable" ) ) {
            if ( !entry[ "interactable" ].is_boolean( ) ) {
                fail_entry( key, "bad_interactable" );
                continue;
            }
            interactable = entry[ "interactable" ].get<bool>( );
        }
        bool has_held = false;
        ItemID held = LAST_BLOCK_ID;
        if ( entry.contains( "held" ) ) {
            has_held = true;
            if ( entry[ "held" ].is_string( ) ) {
                held = item_id_from_name( entry[ "held" ].get<std::string>( ).c_str( ) );
                if ( held == LAST_BLOCK_ID ) {
                    fail_entry( key, "unknown_held" );
                    continue;
                }
            } else if ( !entry[ "held" ].is_null( ) ) {
                fail_entry( key, "bad_held" );
                continue;
            }
        }
        bool has_armor = false;
        ItemID armor[ ARMOR_SLOT_COUNT ];
        for ( int slot = 0; slot < ARMOR_SLOT_COUNT; slot++ ) {
            armor[ slot ] = LAST_BLOCK_ID;
        }
        bool bad_armor = false;
        bool unknown_armor = false;
        if ( entry.contains( "armor" ) ) {
            has_armor = true;
            if ( entry[ "armor" ].is_array( ) && entry[ "armor" ].size( ) == ARMOR_SLOT_COUNT ) {
                for ( int slot = 0; slot < ARMOR_SLOT_COUNT; slot++ ) {
                    armor[ slot ] = LAST_BLOCK_ID;
                    const json &piece = entry[ "armor" ][ slot ];
                    if ( piece.is_null( ) ) {
                        continue;
                    }
                    if ( !piece.is_string( ) ) {
                        bad_armor = true;
                        break;
                    }
                    armor[ slot ] = item_id_from_name( piece.get<std::string>( ).c_str( ) );
                    if ( armor[ slot ] == LAST_BLOCK_ID || item_armor_slot( armor[ slot ] ) != slot ) {
                        armor[ slot ] = LAST_BLOCK_ID;
                        unknown_armor = true;
                        break;
                    }
                }
            } else if ( !entry[ "armor" ].is_null( ) ) {
                bad_armor = true;
            }
            if ( bad_armor || unknown_armor ) {
                fail_entry( key, unknown_armor ? "unknown_armor" : "bad_armor" );
                continue;
            }
        }
        bool has_swinging = false;
        bool swinging = false;
        if ( entry.contains( "swinging" ) ) {
            if ( !entry[ "swinging" ].is_boolean( ) ) {
                fail_entry( key, "bad_swinging" );
                continue;
            }
            has_swinging = true;
            swinging = entry[ "swinging" ].get<bool>( );
        }
        auto it = state.mcp.synced_mobs.find( key );
        if ( it != state.mcp.synced_mobs.end( ) &&
             ( it->second.type != static_cast<int>( type ) || !state.world.mobs.has_remote( it->second.uid ) ) ) {
            if ( state.world.mobs.has_remote( it->second.uid ) ) {
                state.world.mobs.remove_remote( it->second.uid );
            }
            state.mcp.synced_mobs.erase( it );
            it = state.mcp.synced_mobs.end( );
        }
        if ( it == state.mcp.synced_mobs.end( ) ) {
            if ( state.mcp.synced_mobs.size( ) >= MAX_MOBS ) {
                fail_entry( key, "mob_cap" );
                continue;
            }
            const uint32_t uid = state.world.mobs.spawn_remote( type );
            if ( uid == 0 ) {
                fail_entry( key, "spawn_failed" );
                continue;
            }
            state.mcp.synced_mobs[ key ] = McpSyncedMob{ uid, static_cast<int>( type ) };
            it = state.mcp.synced_mobs.find( key );
            spawned++;
        } else {
            updated++;
        }
        const float eye_height = mob_types[ type ].eye_h;
        feet.y = dim_encode_block_y( dim, feet.y );
        state.world.mobs.set_remote_pose( it->second.uid, feet + glm::dvec3( 0.0, static_cast<double>( eye_height ), 0.0 ),
                                          static_cast<float>( yaw ), static_cast<float>( pitch ), eye_height );
        state.world.mobs.set_remote_name( it->second.uid, name );
        state.world.mobs.set_remote_crowd_collides( it->second.uid, collides );
        state.world.mobs.set_remote_interactable( it->second.uid, interactable );
        if ( has_held ) {
            state.world.mobs.set_remote_held_item( it->second.uid, held );
        }
        if ( has_armor ) {
            state.world.mobs.set_remote_armor( it->second.uid, armor );
        }
        if ( has_swinging ) {
            state.world.mobs.set_remote_swinging( it->second.uid, swinging );
        }
    }
    int removed = 0;
    if ( remove_missing ) {
        std::vector<std::string> stale;
        for ( const auto &pair : state.mcp.synced_mobs ) {
            if ( seen.count( pair.first ) == 0 ) {
                stale.push_back( pair.first );
            }
        }
        for ( const std::string &key : stale ) {
            const auto it = state.mcp.synced_mobs.find( key );
            if ( it != state.mcp.synced_mobs.end( ) ) {
                state.world.mobs.remove_remote( it->second.uid );
                state.mcp.synced_mobs.erase( it );
                removed++;
            }
        }
    }
    result_json = json{ { "ok", true }, { "spawned", spawned }, { "updated", updated }, { "removed", removed }, { "failed", failed } }.dump( );
    return true;
}

// RepGame item names are uppercase token names. External callers naturally
// send display text ("bronze pickaxe"), so normalize it rather than making
// every mirror duplicate the same sanitizing rule.
static std::string external_item_token_name( std::string text ) {
    std::string out;
    bool pending_separator = false;
    for ( const unsigned char c : text ) {
        if ( isalnum( c ) ) {
            if ( pending_separator && !out.empty() ) {
                out.push_back( '_' );
            }
            pending_separator = false;
            out.push_back( static_cast<char>( toupper( c ) ) );
        } else {
            pending_separator = !out.empty();
        }
    }
    while ( !out.empty() && out.back() == '_' ) out.pop_back();
    return out.empty() ? "EXTERNAL_ITEM" : out.substr( 0, 64 );
}

static bool tool_register_external_items( RepGameState &, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "items" ) || !args[ "items" ].is_array() ) {
        err = "register_external_items requires an items array";
        return true;
    }
    const json &entries = args[ "items" ];
    if ( entries.size() > 256 ) {
        err = "register_external_items accepts at most 256 entries";
        return true;
    }
    json registered = json::array();
    json failed = json::array();
    for ( const json &entry : entries ) {
        const std::string key = entry.contains( "key" ) && entry[ "key" ].is_string() ? entry[ "key" ].get<std::string>() : "";
        if ( key.empty() ) {
            failed.push_back( json{ { "key", key }, { "reason", "bad_key" } } );
            continue;
        }
        std::string name;
        if ( entry.contains( "name" ) && entry[ "name" ].is_string() && !entry[ "name" ].get<std::string>().empty() ) {
            name = entry[ "name" ].get<std::string>();
        } else {
            name = key.substr( key.find_last_of( ":/" ) == std::string::npos ? 0 : key.find_last_of( ":/" ) + 1 );
        }
        name = external_item_token_name( name );
        TextureID icon = TEX_STONE;
        if ( entry.contains( "icon" ) ) {
            const std::string icon_name = entry[ "icon" ].is_string() ? entry[ "icon" ].get<std::string>() : "";
            if ( !external_texture_id_from_name( icon_name, &icon ) ) {
                failed.push_back( json{ { "key", key }, { "reason", "unknown_icon" }, { "icon", icon_name } } );
                continue;
            }
        }
        int max_stack = entry.value( "max_stack", MAX_STACK_SIZE );
        if ( max_stack < 1 || max_stack > 127 ) {
            failed.push_back( json{ { "key", key }, { "reason", "bad_max_stack" } } );
            continue;
        }
        ExternalItemSpec spec;
        spec.key = key;
        spec.name = name;
        spec.icon_texture = icon;
        spec.max_stack = static_cast<unsigned char>( max_stack );
        std::string register_err;
        const ItemID id = external_item_register( spec, &register_err );
        if ( id == LAST_BLOCK_ID ) {
            failed.push_back( json{ { "key", key }, { "reason", register_err.empty() ? "register_failed" : register_err } } );
            continue;
        }
        registered.push_back( json{ { "key", key }, { "id", id }, { "name", name } } );
    }
    result_json = json{ { "ok", true }, { "registered", registered }, { "failed", failed } }.dump();
    return true;
}

// sync_items is the dropped-item counterpart of sync_mobs: a complete-set
// replication primitive for externally authoritative ground items. Mirrors
// are visual only — they never persist, merge, despawn, magnet or enter the
// player's inventory locally.
static bool tool_sync_items( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "items" ) || !args[ "items" ].is_array( ) ) {
        err = "sync_items requires an items array";
        return true;
    }
    const json &entries = args[ "items" ];
    if ( entries.size( ) > MAX_MOBS ) {
        err = "sync_items accepts at most " + std::to_string( MAX_MOBS ) + " entries";
        return true;
    }
    if ( args.contains( "remove_missing" ) && !args[ "remove_missing" ].is_boolean( ) ) {
        err = "remove_missing must be a boolean";
        return true;
    }
    const bool remove_missing = !args.contains( "remove_missing" ) || args[ "remove_missing" ].get<bool>( );
    std::unordered_set<std::string> seen;
    json failed = json::array( );
    int spawned = 0;
    int updated = 0;
    auto fail_entry = [ &failed ]( const std::string &key, const std::string &reason ) {
        failed.push_back( json{ { "key", key }, { "reason", reason } } );
    };
    const DimensionId dim = dimension_of_pos( agent_feet( state ) );
    for ( const json &entry : entries ) {
        const std::string key = entry.contains( "key" ) && entry[ "key" ].is_string( ) ? entry[ "key" ].get<std::string>( ) : "";
        const std::string item_name_text = entry.contains( "item" ) && entry[ "item" ].is_string( ) ? entry[ "item" ].get<std::string>( ) : "";
        if ( key.empty( ) || key.size( ) > 96 ) {
            fail_entry( key, "bad_key" );
            continue;
        }
        if ( seen.count( key ) != 0 ) {
            fail_entry( key, "duplicate_key" );
            continue;
        }
        seen.insert( key );
        const ItemID item = item_id_from_name( item_name_text.c_str( ) );
        if ( item == LAST_BLOCK_ID || !item_id_valid( item ) ) {
            fail_entry( key, "unknown_item" );
            continue;
        }
        if ( !entry.contains( "pos" ) || !entry[ "pos" ].is_array( ) || entry[ "pos" ].size( ) != 3 ) {
            fail_entry( key, "bad_pos" );
            continue;
        }
        glm::dvec3 pos( 0.0 );
        bool pos_ok = true;
        for ( int i = 0; i < 3; i++ ) {
            pos_ok &= entry[ "pos" ][ i ].is_number( );
            if ( pos_ok ) {
                pos[ i ] = entry[ "pos" ][ i ].get<double>( );
                pos_ok = std::isfinite( pos[ i ] );
            }
        }
        if ( !pos_ok ) {
            fail_entry( key, "bad_pos" );
            continue;
        }
        if ( !entry.contains( "count" ) || !entry[ "count" ].is_number_integer( ) ) {
            fail_entry( key, "bad_count" );
            continue;
        }
        const int count = entry[ "count" ].get<int>( );
        if ( count <= 0 || count > 4096 ) {
            fail_entry( key, "bad_count" );
            continue;
        }
        auto it = state.mcp.synced_items.find( key );
        if ( it != state.mcp.synced_items.end( ) &&
             ( it->second.item != static_cast<int>( item ) || !state.world.items.has_remote( it->second.id ) ) ) {
            if ( state.world.items.has_remote( it->second.id ) ) {
                state.world.items.remove_remote( it->second.id );
            }
            state.mcp.synced_items.erase( it );
            it = state.mcp.synced_items.end( );
        }
        if ( it == state.mcp.synced_items.end( ) ) {
            if ( state.mcp.synced_items.size( ) >= MAX_MOBS ) {
                fail_entry( key, "item_cap" );
                continue;
            }
            const uint32_t id = state.world.items.spawn_remote( item, count, glm::dvec3( pos.x, dim_encode_block_y( dim, pos.y ), pos.z ) );
            if ( id == 0 ) {
                fail_entry( key, "spawn_failed" );
                continue;
            }
            state.mcp.synced_items[ key ] = McpSyncedItem{ id, static_cast<int>( item ) };
            spawned++;
        } else {
            state.world.items.set_remote_pose( it->second.id, glm::dvec3( pos.x, dim_encode_block_y( dim, pos.y ), pos.z ), count );
            updated++;
        }
    }
    int removed = 0;
    if ( remove_missing ) {
        std::vector<std::string> stale;
        for ( const auto &pair : state.mcp.synced_items ) {
            if ( seen.count( pair.first ) == 0 ) {
                stale.push_back( pair.first );
            }
        }
        for ( const std::string &key : stale ) {
            const auto it = state.mcp.synced_items.find( key );
            if ( it != state.mcp.synced_items.end( ) ) {
                state.world.items.remove_remote( it->second.id );
                state.mcp.synced_items.erase( it );
                removed++;
            }
        }
    }
    result_json = json{ { "ok", true }, { "spawned", spawned }, { "updated", updated }, { "removed", removed }, { "failed", failed } }.dump( );
    return true;
}

static bool tool_sync_arrows( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "arrows" ) || !args[ "arrows" ].is_array( ) ) {
        err = "sync_arrows requires an arrows array";
        return true;
    }
    const json &entries = args[ "arrows" ];
    if ( entries.size( ) > ArrowEntities::MAX_ARROWS ) {
        err = "sync_arrows accepts at most " + std::to_string( ArrowEntities::MAX_ARROWS ) + " entries";
        return true;
    }
    if ( args.contains( "remove_missing" ) && !args[ "remove_missing" ].is_boolean( ) ) {
        err = "remove_missing must be a boolean";
        return true;
    }
    const bool remove_missing = !args.contains( "remove_missing" ) || args[ "remove_missing" ].get<bool>( );
    std::unordered_set<std::string> seen;
    json failed = json::array( );
    int spawned = 0;
    int updated = 0;
    auto fail_entry = [ &failed ]( const std::string &key, const std::string &reason ) {
        failed.push_back( json{ { "key", key }, { "reason", reason } } );
    };
    const DimensionId dim = dimension_of_pos( agent_feet( state ) );
    for ( const json &entry : entries ) {
        const std::string key = entry.contains( "key" ) && entry[ "key" ].is_string( ) ? entry[ "key" ].get<std::string>( ) : "";
        if ( key.empty( ) || key.size( ) > 96 ) {
            fail_entry( key, "bad_key" );
            continue;
        }
        if ( seen.count( key ) != 0 ) {
            fail_entry( key, "duplicate_key" );
            continue;
        }
        seen.insert( key );
        int kind = 0;
        if ( entry.contains( "kind" ) ) {
            const std::string kind_name = entry[ "kind" ].is_string( ) ? entry[ "kind" ].get<std::string>( ) : "";
            if ( kind_name == "arrow" ) {
                kind = 0;
            } else if ( kind_name == "fireball" ) {
                kind = 1;
            } else if ( kind_name == "ender_pearl" ) {
                kind = 2;
            } else {
                fail_entry( key, "unknown_kind" );
                continue;
            }
        }
        glm::dvec3 pos( 0.0 );
        glm::dvec3 vel( 0.0 );
        bool pos_ok = entry.contains( "pos" ) && entry[ "pos" ].is_array( ) && entry[ "pos" ].size( ) == 3;
        bool vel_ok = true;
        if ( pos_ok ) {
            for ( int i = 0; i < 3; i++ ) {
                pos_ok &= entry[ "pos" ][ i ].is_number( );
                if ( pos_ok ) {
                    pos[ i ] = entry[ "pos" ][ i ].get<double>( );
                    pos_ok = std::isfinite( pos[ i ] );
                }
            }
        }
        if ( entry.contains( "vel" ) ) {
            vel_ok = entry[ "vel" ].is_array( ) && entry[ "vel" ].size( ) == 3;
            if ( vel_ok ) {
                for ( int i = 0; i < 3; i++ ) {
                    vel_ok &= entry[ "vel" ][ i ].is_number( );
                    if ( vel_ok ) {
                        vel[ i ] = entry[ "vel" ][ i ].get<double>( );
                        vel_ok = std::isfinite( vel[ i ] );
                    }
                }
            }
        }
        if ( !pos_ok ) {
            fail_entry( key, "bad_pos" );
            continue;
        }
        if ( !vel_ok ) {
            fail_entry( key, "bad_vel" );
            continue;
        }
        auto it = state.mcp.synced_arrows.find( key );
        if ( it != state.mcp.synced_arrows.end( ) && ( it->second.kind != kind || !state.world.arrows.has_remote( it->second.id ) ) ) {
            if ( state.world.arrows.has_remote( it->second.id ) ) {
                state.world.arrows.remove_remote( it->second.id );
            }
            state.mcp.synced_arrows.erase( it );
            it = state.mcp.synced_arrows.end( );
        }
        pos.y = dim_encode_block_y( dim, pos.y );
        if ( it == state.mcp.synced_arrows.end( ) ) {
            if ( state.mcp.synced_arrows.size( ) >= ArrowEntities::MAX_ARROWS ) {
                fail_entry( key, "arrow_cap" );
                continue;
            }
            const uint32_t id = state.world.arrows.spawn_remote( pos, vel, kind == 1, kind == 2 );
            if ( id == 0 ) {
                fail_entry( key, "spawn_failed" );
                continue;
            }
            state.mcp.synced_arrows[ key ] = McpSyncedArrow{ id, kind };
            spawned++;
        } else {
            state.world.arrows.set_remote_pose( it->second.id, pos, vel );
            updated++;
        }
    }
    int removed = 0;
    if ( remove_missing ) {
        std::vector<std::string> stale;
        for ( const auto &pair : state.mcp.synced_arrows ) {
            if ( seen.count( pair.first ) == 0 ) {
                stale.push_back( pair.first );
            }
        }
        for ( const std::string &key : stale ) {
            const auto it = state.mcp.synced_arrows.find( key );
            if ( it != state.mcp.synced_arrows.end( ) ) {
                state.world.arrows.remove_remote( it->second.id );
                state.mcp.synced_arrows.erase( it );
                removed++;
            }
        }
    }
    result_json = json{ { "ok", true }, { "spawned", spawned }, { "updated", updated }, { "removed", removed }, { "failed", failed } }.dump( );
    return true;
}

static bool tool_sync_container( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "pos" ) || !args[ "pos" ].is_array( ) || args[ "pos" ].size( ) != 3 ) {
        err = "sync_container requires pos [x,y,z]";
        return true;
    }
    glm::ivec3 pos( 0 );
    for ( int i = 0; i < 3; i++ ) {
        if ( !args[ "pos" ][ i ].is_number( ) ) {
            err = "sync_container pos entries must be numbers";
            return true;
        }
        pos[ i ] = static_cast<int>( glm::floor( args[ "pos" ][ i ].get<double>( ) ) );
    }
    if ( !args.contains( "items" ) || !args[ "items" ].is_array( ) ) {
        err = "sync_container requires an items array";
        return true;
    }
    const json &entries = args[ "items" ];
    if ( entries.size( ) > CHEST_SLOTS ) {
        err = "sync_container accepts at most 27 entries";
        return true;
    }
    const DimensionId dim = dimension_of_pos( agent_feet( state ) );
    pos.y = static_cast<int>( dim_encode_block_y( dim, pos.y ) );
    const BlockState existing = state.world.get_loaded_block( pos );
    if ( cell_unloaded( existing ) ) {
        err = "container cell is unloaded";
        return true;
    }
    if ( !block_is_chest( existing.id ) ) {
        err = "container cell is not a chest";
        return true;
    }
    ChestContents contents;
    json failed = json::array( );
    int written = 0;
    std::unordered_set<int> used_slots;
    for ( const json &entry : entries ) {
        if ( !entry.is_object( ) ) {
            continue;
        }
        const int slot = entry.value( "slot", -1 );
        const std::string item_name = entry.contains( "item" ) && entry[ "item" ].is_string( ) ? entry[ "item" ].get<std::string>( ) : "";
        const int count = entry.value( "count", 1 );
        if ( slot < 0 || slot >= CHEST_SLOTS || used_slots.count( slot ) != 0 ) {
            failed.push_back( json{ { "slot", slot }, { "reason", "bad_slot" } } );
            continue;
        }
        const ItemID item = item_id_from_name( item_name.c_str( ) );
        if ( item == LAST_BLOCK_ID || count < 1 || count > 4096 ) {
            failed.push_back( json{ { "slot", slot }, { "item", item_name }, { "reason", item == LAST_BLOCK_ID ? "unknown_item" : "bad_count" } } );
            continue;
        }
        used_slots.insert( slot );
        contents.slots[ slot ].item_id = item;
        contents.slots[ slot ].quantity = count;
        written++;
    }
    state.world.set_chest_contents( pos, contents );
    if ( std::find( state.mcp.synced_containers.begin( ), state.mcp.synced_containers.end( ), pos ) == state.mcp.synced_containers.end( ) ) {
        state.mcp.synced_containers.push_back( pos );
    }
    result_json = json{ { "ok", true }, { "written", written }, { "failed", failed } }.dump( );
    return true;
}

// The flattened player-inventory slot space sync_player_inventory
// addresses: 0..9 is the hotbar, 10..36 the survival grid.
static const int MCP_PLAYER_INV_SLOTS = HOTBAR_WIDTH * HOTBAR_HEIGHT + SURVIVAL_INVENTORY_WIDTH * SURVIVAL_INVENTORY_HEIGHT;

// Write one flattened player-inventory slot, repainting its renderer.
static void player_inv_set_slot( RepGameState &state, int index, const InventorySlot &slot ) {
    if ( index < HOTBAR_WIDTH * HOTBAR_HEIGHT ) {
        state.hotbar.setSlotContents( index, slot );
    } else {
        const int i = index - HOTBAR_WIDTH * HOTBAR_HEIGHT;
        state.survival_inventory.getSlotsMut( )[ i ] = slot;
        state.survival_inventory.inventory_renderer.changeSlotItem( i, slot );
    }
}

static bool tool_sync_player_inventory( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "items" ) && !args.contains( "armor" ) ) {
        err = "sync_player_inventory requires items and/or armor";
        return true;
    }
    if ( args.contains( "items" ) && ( !args[ "items" ].is_array( ) || args[ "items" ].size( ) > static_cast<size_t>( MCP_PLAYER_INV_SLOTS ) ) ) {
        err = "sync_player_inventory items must be an array of at most 37 entries";
        return true;
    }
    if ( args.contains( "armor" ) && ( !args[ "armor" ].is_array( ) || args[ "armor" ].size( ) > static_cast<size_t>( ARMOR_SLOT_COUNT ) ) ) {
        err = "sync_player_inventory armor must be an array of at most 4 entries";
        return true;
    }
    // The first overwrite stashes the player's real contents: the stash is
    // restored when this shim generation retires, and a player.dat save
    // while mirrored writes the stash instead of the mirrored items.
    if ( !state.mcp.stashed_inventory.present ) {
        state.hotbar.saveInventory( state.mcp.stashed_inventory.hotbar );
        state.survival_inventory.saveInventory( state.mcp.stashed_inventory.survival );
        memcpy( state.mcp.stashed_inventory.armor, state.armor, sizeof( state.armor ) );
        state.mcp.stashed_inventory.present = true;
    }
    int written = 0;
    json failed = json::array( );
    if ( args.contains( "items" ) ) {
        const InventorySlot empty{ LAST_BLOCK_ID, 0 };
        for ( int i = 0; i < MCP_PLAYER_INV_SLOTS; i++ ) {
            player_inv_set_slot( state, i, empty );
        }
        std::unordered_set<int> used_slots;
        for ( const json &entry : args[ "items" ] ) {
            if ( !entry.is_object( ) ) {
                continue;
            }
            const int slot = entry.value( "slot", -1 );
            const std::string item_name = entry.contains( "item" ) && entry[ "item" ].is_string( ) ? entry[ "item" ].get<std::string>( ) : "";
            const int count = entry.value( "count", 1 );
            if ( slot < 0 || slot >= MCP_PLAYER_INV_SLOTS || used_slots.count( slot ) != 0 ) {
                failed.push_back( json{ { "slot", slot }, { "reason", "bad_slot" } } );
                continue;
            }
            const ItemID item = item_id_from_name( item_name.c_str( ) );
            if ( item == LAST_BLOCK_ID || count < 1 || count > 4096 ) {
                failed.push_back( json{ { "slot", slot }, { "item", item_name }, { "reason", item == LAST_BLOCK_ID ? "unknown_item" : "bad_count" } } );
                continue;
            }
            used_slots.insert( slot );
            player_inv_set_slot( state, slot, InventorySlot{ static_cast<uint32_t>( item ), count } );
            written++;
        }
    }
    if ( args.contains( "armor" ) ) {
        const InventorySlot empty{ LAST_BLOCK_ID, 0 };
        for ( int i = 0; i < ARMOR_SLOT_COUNT; i++ ) {
            state.armor[ i ] = empty;
        }
        std::unordered_set<int> used_slots;
        for ( const json &entry : args[ "armor" ] ) {
            if ( !entry.is_object( ) ) {
                continue;
            }
            const int slot = entry.value( "slot", -1 );
            const std::string piece = entry.contains( "item" ) && entry[ "item" ].is_string( ) ? entry[ "item" ].get<std::string>( ) : "";
            if ( slot < 0 || slot >= ARMOR_SLOT_COUNT || used_slots.count( slot ) != 0 ) {
                failed.push_back( json{ { "slot", slot }, { "reason", "bad_slot" } } );
                continue;
            }
            const ItemID item = item_id_from_name( piece.c_str( ) );
            if ( item == LAST_BLOCK_ID || item_armor_slot( item ) != slot ) {
                failed.push_back( json{ { "slot", slot },
                                        { "item", piece },
                                        { "reason", item == LAST_BLOCK_ID ? "unknown_item" : "not_slot_armor" } } );
                continue;
            }
            used_slots.insert( slot );
            state.armor[ slot ] = InventorySlot{ static_cast<uint32_t>( item ), 1 };
            written++;
        }
    }
    result_json = json{ { "ok", true }, { "written", written }, { "failed", failed } }.dump( );
    return true;
}

static bool tool_sync_player_health( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( !args.contains( "current" ) || !args[ "current" ].is_number( ) || !args.contains( "max" ) || !args[ "max" ].is_number( ) ) {
        err = "sync_player_health requires numeric current and max";
        return false;
    }
    const double current = args[ "current" ].get<double>( );
    const double maximum = args[ "max" ].get<double>( );
    if ( current < 0.0 || maximum <= 0.0 ) {
        err = "sync_player_health requires current >= 0 and max > 0";
        return false;
    }
    const double fraction = glm::clamp( current / maximum, 0.0, 1.0 );
    float health = static_cast<float>( floor( fraction * PLAYER_MAX_HEALTH + 0.5 ) );
    if ( current > 0.0 && health < 1.0f ) {
        health = 1.0f;
    }
    state.vitals.health = glm::clamp( health, 0.0f, PLAYER_MAX_HEALTH );
    result_json = json{ { "ok", true }, { "health", state.vitals.health }, { "max_health", PLAYER_MAX_HEALTH } }.dump( );
    return true;
}

static bool tool_teleport( RepGameState &state, const json &args, std::string &result_json, std::string &err ) {
    if ( edits_refused( state, err ) ) {
        return false;
    }
    if ( state.game_mode != GameMode_Creative && !state.bridge_mode ) {
        err = "teleport is creative only";
        return false;
    }
    const double y = agent_block_y( state, args.value( "y", 0.0 ) ) + ( args.value( "y", 0.0 ) - floor( args.value( "y", 0.0 ) ) );
    const glm::dvec3 eye( args.value( "x", 0.0 ), y + state.camera.eye_height, args.value( "z", 0.0 ) );
    dbgcmd::goto_( state, eye );
    state.camera.y_speed = 0.0;
    state.camera.horizontal_vel = glm::dvec2( 0.0 );
    state.vitals.fall_dist = 0.0;
    result_json = json{ { "ok", true }, { "pos", { args.value( "x", 0.0 ), args.value( "y", 0.0 ), args.value( "z", 0.0 ) } } }.dump( );
    return true;
}

// ---- dispatch + verification -----------------------------------------------

bool mcp::call_tool( RepGameState &state, const std::string &tool, const std::string &args_json, int gen, long long sock_id,
                     std::string &result_json, std::string &err ) {
    json args;
    try {
        args = json::parse( args_json.empty( ) ? "{}" : args_json );
    } catch ( ... ) {
        err = "bad args JSON";
        return true;
    }
    if ( tool == "get_player" ) {
        result_json = player_json( state );
        return true;
    }
    if ( tool == "get_blocks" ) {
        const json r = tool_get_blocks( state, args, err );
        if ( err.empty( ) ) {
            result_json = r.dump( );
        }
        return true;
    }
    if ( tool == "get_natural_blocks" ) {
        const json r = tool_get_natural_blocks( state, args, err );
        if ( err.empty( ) ) {
            result_json = r.dump( );
        }
        return true;
    }
    if ( tool == "get_heights" ) {
        const json r = tool_get_heights( state, args, err );
        if ( err.empty( ) ) {
            result_json = r.dump( );
        }
        return true;
    }
    if ( tool == "list_blocks" ) {
        result_json = tool_list_blocks( state, args ).dump( );
        return true;
    }
    if ( tool == "say" ) {
        result_json = say_send( state, args.value( "text", "" ) );
        return true;
    }
    if ( tool == "chat" ) {
        // A local-only chat line for external relays (the 2009scape
        // bridge mirrors the other game's chat with it): named lines
        // render "<name> text", nameless ones as plain system text.
        std::string name = args.value( "name", "" );
        chat_sanitize_name( name );
        std::string text = args.value( "text", "" );
        chat_sanitize_text( text );
        state.chat.push( name.empty( ) ? CHAT_KIND_SYSTEM : CHAT_KIND_PLAYER,
                         name, "", text, state.tick_number );
        result_json = json{ { "ok", true } }.dump( );
        return true;
    }
    if ( tool == "teleport" ) {
        return tool_teleport( state, args, result_json, err );
    }
    if ( tool == "sync_mobs" ) {
        return tool_sync_mobs( state, args, result_json, err );
    }
    if ( tool == "register_external_items" ) {
        return tool_register_external_items( state, args, result_json, err );
    }
    if ( tool == "sync_items" ) {
        return tool_sync_items( state, args, result_json, err );
    }
    if ( tool == "sync_arrows" ) {
        return tool_sync_arrows( state, args, result_json, err );
    }
    if ( tool == "sync_container" ) {
        return tool_sync_container( state, args, result_json, err );
    }
    if ( tool == "sync_player_inventory" ) {
        return tool_sync_player_inventory( state, args, result_json, err );
    }
    if ( tool == "sync_player_health" ) {
        return tool_sync_player_health( state, args, result_json, err );
    }
    if ( tool == "set_blocks" ) {
        return tool_set_blocks( state, args, result_json, err );
    }
    if ( tool == "set_sparse" ) {
        return tool_set_sparse( state, args, result_json, err );
    }
    // Deferred replies: the call completes after the drain verifies cells.
    if ( tool == "place_blocks" ) {
        tool_place_blocks( state, args, gen, sock_id, err );
        return err.empty( ) ? false : true;
    }
    if ( tool == "fill" ) {
        tool_fill( state, args, gen, sock_id, err );
        return err.empty( ) ? false : true;
    }
    if ( tool == "undo" ) {
        mcp::undo( state, args_json, gen, sock_id, false, err );
        return err.empty( ) ? false : true;
    }
    err = "unknown tool " + tool;
    return true;
}

// Refund a survival-consumed item: hotbar first (the player's draw
// order), then the survival inventory, leftovers drop at the feet.
static void refund_item( RepGameState &state, int item ) {
    if ( item == LAST_BLOCK_ID ) {
        return;
    }
    if ( state.hotbar.addItemWithQuantity( static_cast<ItemID>( item ), 1 ) ) {
        return;
    }
    const int left = state.survival_inventory.addItem( static_cast<ItemID>( item ), 1 );
    if ( left > 0 ) {
        const glm::dvec3 feet = agent_feet( state ) + glm::dvec3( 0.5 );
        state.world.items.spawn( static_cast<ItemID>( item ), left, feet, glm::dvec3( 0.0 ), 0 );
    }
}

void mcp::release_reservations( RepGameState &state, McpPendingCall &call ) {
    if ( call.is_undo ) {
        return; // undo cells never reserved
    }
    for ( const McpPendingCall::Cell &c : call.cells ) {
        if ( c.item == LAST_BLOCK_ID || c.status != 0 ) {
            continue; // only status-0 write cells reserved
        }
        auto it = state.mcp.reserved_items.find( c.item );
        if ( it != state.mcp.reserved_items.end( ) && --it->second <= 0 ) {
            state.mcp.reserved_items.erase( it );
        }
    }
}

bool mcp::verify_pending_call( RepGameState &state, McpPendingCall &call, std::string &result_json, std::string &err ) {
    // status: 0 ok/pending, 1 unloaded, 2 missing_material, 3 skipped
    // (undo: the cell no longer holds what the agent wrote), 4 unchanged
    // (undo: already reverted), 5 rejected (the drain's verdict differed).
    static const char *status_names[] = { "", "unloaded", "missing_material", "skipped", "unchanged", "rejected" };
    const char *placed_word = call.is_undo ? "restored" : "placed";
    const bool survival = state.game_mode == GameMode_Survival;
    McpUndoGroup *grp = find_group( state, call.group_id );
    json cells = json::array( );
    json missing = json::object( );
    int placed = 0, rejected = 0, unloaded = 0, missing_material = 0, skipped = 0, more = 0;
    bool consumed_any = false;
    mcp::release_reservations( state, call );
    // Same-cell batch writes are spaced a tick apart, so the last
    // scheduled write at a position always wins; an earlier cell there
    // reports that final cell's verdict rather than comparing its own
    // wanted state against a live state the later write already overwrote.
    std::unordered_map<glm::ivec3, size_t> final_at;
    for ( size_t i = 0; i < call.cells.size( ); i++ ) {
        if ( call.cells[ i ].status == 0 ) {
            final_at[ call.cells[ i ].pos ] = i;
        }
    }
    for ( size_t i = 0; i < call.cells.size( ); i++ ) {
        McpPendingCall::Cell &c = call.cells[ i ];
        const bool superseded = c.status == 0 && final_at[ c.pos ] != i;
        int status = c.status;
        const BlockState live = state.world.get_loaded_block( c.pos );
        if ( status == 0 && !superseded ) {
            if ( cell_unloaded( live ) ) {
                status = 1;
            } else if ( call.is_undo ? !state_equal( live, c.wanted ) : live.id != c.wanted.id ) {
                // Writes verify on the id alone: the placement event
                // legitimately rewrites rotation (door hinge/half bits,
                // rail shapes). The journaled `wrote` picks up the live
                // state below so undo still matches reality.
                status = call.is_undo ? 3 : 5;
            }
        }
        // The item was reserved at schedule time but the stock is gone
        // now (the player dropped or moved it): pull the write back like
        // an undo and bill the cell as missing_material.
        if ( status == 0 && !call.is_undo && survival && c.item != LAST_BLOCK_ID &&
             !( state.hotbar.consumeItem( c.item, 1 ) || state.survival_inventory.consumeItem( c.item, 1 ) ) ) {
            if ( grp != nullptr && c.journal_idx < grp->cells.size( ) ) {
                schedule_block_update<PlayerBlockPlacedEvent>( state, 0, c.pos, grp->cells[ c.journal_idx ].prev, false, BreakDrops::None,
                                                               BreakDebris::None, true );
            }
            status = 2;
        }
        if ( status == 0 ) {
            if ( call.is_undo ) {
                refund_item( state, c.item );
            } else if ( survival && c.item != LAST_BLOCK_ID ) {
                // Consume only what actually landed — hotbar first, then
                // the survival inventory, like the arrow draw.
                consumed_any = true;
                if ( grp != nullptr && c.journal_idx < grp->cells.size( ) ) {
                    grp->cells[ c.journal_idx ].consumed_item = c.item;
                }
            }
            // Record the live (possibly event-adjusted) state as what the
            // agent wrote, so undo's "still holds what was written" check
            // matches reality.
            if ( !call.is_undo && grp != nullptr && c.journal_idx < grp->cells.size( ) ) {
                grp->cells[ c.journal_idx ].wrote = live;
            }
        }
        c.status = status;
    }
    for ( size_t i = 0; i < call.cells.size( ); i++ ) {
        const McpPendingCall::Cell &c = call.cells[ i ];
        // Superseded cells (scheduled writes followed by a later write at
        // the same position) take the final same-position cell's verdict.
        const bool superseded = c.status == 0 && final_at.count( c.pos ) != 0 && final_at[ c.pos ] != i;
        const size_t vi = superseded ? final_at[ c.pos ] : i;
        const McpPendingCall::Cell &v = call.cells[ vi ];
        const int status = v.status;
        if ( status == 0 ) {
            placed++;
        } else if ( status == 1 ) {
            unloaded++;
        } else if ( status == 2 ) {
            missing_material++;
            const char *name = item_name( static_cast<ItemID>( v.item ) );
            const std::string key = name != nullptr ? name : std::to_string( v.item );
            missing[ key ] = missing.value( key, 0 ) + 1;
        } else if ( status == 3 || status == 4 ) {
            skipped++;
        } else {
            rejected++;
        }
        if ( status != 0 ) {
            if ( cells.size( ) < 50 ) {
                json entry{ { "pos", { c.pos.x, dim_display_block_y( c.pos.y ), c.pos.z } },
                            { "status", status_names[ status ] } };
                if ( status == 5 ) {
                    // Why the drain refused a non-undo write: still
                    // blocked by a non-replaceable occupant, or the
                    // survive/pair check failed.
                    const BlockState live = state.world.get_loaded_block( v.pos );
                    if ( v.wanted.id != AIR && live.id != AIR &&
                         !block_definition_get_definition( live.id )->can_be_placed_in ) {
                        entry[ "reason" ] = "occupied";
                        const char *by = block_definition_get_name( live.id );
                        if ( by != nullptr ) {
                            entry[ "by" ] = by;
                        }
                    } else if ( v.wanted.id != AIR ) {
                        entry[ "reason" ] = "no_support";
                    }
                }
                cells.push_back( entry );
            } else {
                more++;
            }
        }
    }
    if ( consumed_any ) {
        state.ui.overlay.set_holding_item( state.hotbar.getSelectedItem( ) );
    }
    // Fill pair-partner journal entries now that the event's write has
    // landed: `wrote` is whatever the cell actually became (prev when the
    // partner half was rejected — undo then treats it as already
    // reverted). Only this call's span is filled, in the group it wrote
    // to — the group may be gone (evicted or already undone), which is fine.
    if ( !call.is_undo && grp != nullptr ) {
        for ( size_t i = call.journal_start; i < grp->cells.size( ); i++ ) {
            McpJournalCell &jc = grp->cells[ i ];
            if ( !jc.has_wrote ) {
                jc.wrote = state.world.get_loaded_block( jc.pos );
                jc.has_wrote = true;
            }
        }
    }
    result_json = json{ { "cells", cells },
                        { "more", more },
                        { "placed", placed },
                        { "rejected", rejected },
                        { "unloaded", unloaded },
                        { "missing_material", missing_material },
                        { "missing", missing },
                        { "skipped", skipped } }
                      .dump( );
    (void)err;
    return true;
}

#else // !REPGAME_MCP

#include <string>
struct RepGameState;
struct McpPendingCall;
struct McpUndoGroup;
struct McpRequest;

bool mcp::call_tool( RepGameState &, const std::string &, const std::string &, int, long long, std::string &, std::string &err ) {
    err = "not implemented";
    return true;
}
bool mcp::verify_pending_call( RepGameState &, McpPendingCall &, std::string &, std::string & ) {
    return true;
}
bool mcp::undo( RepGameState &, const std::string &, int, long long, bool, std::string &err ) {
    err = "not implemented";
    return false;
}
std::string mcp::player_json( RepGameState & ) {
    return "{}";
}
std::string mcp::say_send( RepGameState &, const std::string & ) {
    return "{}";
}
McpUndoGroup *mcp::group_for_writes( RepGameState & ) {
    return nullptr;
}
McpUndoGroup *mcp::open_request_group( RepGameState &, const McpRequest & ) {
    return nullptr;
}
void mcp::close_group( RepGameState &, int ) {
}

#endif // REPGAME_MCP
