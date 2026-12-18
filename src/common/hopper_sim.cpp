// Hopper simulation — see hopper_sim.hpp. Push then pull on the 20 Hz
// redstone clock, 8-game-tick cooldown on a successful transfer, item
// suction through the bowl when the cell above allows it, and the
// redstone lock (current_redstone_power > 0 freezes everything).

#include "common/hopper_sim.hpp"

#include "common/RepGame.hpp"
#include "common/world.hpp"
#include "common/chunk.hpp"
#include "common/chunk_loader.hpp"
#include "common/container.hpp"
#include "common/container_ops.hpp"
#include "common/hopper.hpp"
#include "common/item_entities.hpp"
#include "common/multiplayer.hpp"
#include "common/sim_authority.hpp"
#include "common/block_update_events/schedule.hpp"
#include "common/net/packet.hpp"

// MC hopper cooldown between successful transfers, in game ticks.
#define HOPPER_COOLDOWN_GT 8

bool container_authority( RepGameState &state, const glm::ivec3 &pos ) {
    if ( !state.multiplayer.is_active( ) ) {
        return true; // singleplayer owns every cell
    }
    // Multiplayer: the chunk's CONTAINER_LEASE holder simulates its
    // containers (docs/multiplayer.md).
    return state.multiplayer.containers.lease_held( chunk_pos_of( pos ) );
}

// The furnace lit/unlit block swap as a simulation write — the chunk owner
// relays it in multiplayer; singleplayer it is a plain write.
static void hopper_lit_swap( RepGameState &state, const glm::ivec3 &pos, const BlockState &bs ) {
    sim_write_block( state, pos, bs, SimWrite::Owner, NET_BU_FLAG_NO_DEBRIS );
}

// --- Blob helpers ------------------------------------------------------------
// Transfers run on generic ContainerContents blobs; a double chest reads as
// one combined inventory (left half first) and writes back split at
// CHEST_SLOTS.

struct ContainerTarget {
    NetContainerKind kind;
    glm::ivec3 pos;  // primary (left half for a double chest)
    glm::ivec3 pos2; // second half while paired (unused otherwise)
    bool paired;
    ContainerContents blob; // combined contents
};

// Fills `out` with the container at `pos`, or returns false when the cell
// holds no synced container kind.
static bool hopper_load_target( World &world, const glm::ivec3 &pos, ContainerTarget &out ) {
    const BlockState bs = world.get_loaded_block( pos );
    const NetContainerKindDef *def = net_container_kind_of_block( bs.id );
    if ( def == nullptr ) {
        return false;
    }
    out.kind = def->kind;
    out.paired = false;
    if ( out.kind == NetContainerKind::CHEST ) {
        glm::ivec3 left_pos, right_pos;
        if ( world.get_chest_pair( pos, left_pos, right_pos ) ) {
            // A consistent pair transfers as one inventory, left half first.
            out.pos = left_pos;
            out.pos2 = right_pos;
            out.paired = true;
            out.blob.slots.assign( 2 * CHEST_SLOTS, InventorySlot{ LAST_BLOCK_ID, 0 } );
            const ChestContents *left = world.get_chest_contents( left_pos );
            const ChestContents *right = world.get_chest_contents( right_pos );
            if ( left != nullptr ) {
                std::copy( left->slots, left->slots + CHEST_SLOTS, out.blob.slots.begin( ) );
            }
            if ( right != nullptr ) {
                std::copy( right->slots, right->slots + CHEST_SLOTS, out.blob.slots.begin( ) + CHEST_SLOTS );
            }
            return true;
        }
    }
    out.pos = pos;
    if ( !world.get_container_contents( out.kind, pos, out.blob ) ) {
        // No stored entry yet — still a valid transfer target; size the
        // blob to the kind's wire arity so inserts have slots to land in.
        out.blob.slots.assign( def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
        out.blob.aux.assign( def->aux, 0 );
    }
    return true;
}

static bool container_blob_empty( const ContainerContents &blob ) {
    for ( const InventorySlot &slot : blob.slots ) {
        if ( slot.item_id != LAST_BLOCK_ID && slot.quantity > 0 ) {
            return false;
        }
    }
    return true;
}

// Writes a (possibly mutated) target blob back into the World. A hopper
// target that went empty->non-empty charges its transfer cooldown (the
// chain rule), so the item advances one hop per 8 game ticks.
static void hopper_store_target( World &world, const ContainerTarget &t, bool was_empty ) {
    if ( t.paired ) {
        ContainerContents half;
        half.slots.assign( t.blob.slots.begin( ), t.blob.slots.begin( ) + CHEST_SLOTS );
        world.set_container_contents( NetContainerKind::CHEST, t.pos, half );
        half.slots.assign( t.blob.slots.begin( ) + CHEST_SLOTS, t.blob.slots.end( ) );
        world.set_container_contents( NetContainerKind::CHEST, t.pos2, half );
        return;
    }
    world.set_container_contents( t.kind, t.pos, t.blob );
    if ( t.kind == NetContainerKind::HOPPER && was_empty && !container_blob_empty( t.blob ) ) {
        if ( HopperContents *dst = world.get_or_create_hopper_contents( t.pos ) ) {
            if ( dst->cooldown_gt == 0 ) {
                dst->cooldown_gt = HOPPER_COOLDOWN_GT;
            }
        }
    }
}

// --- Suction ----------------------------------------------------------------

struct HopperSuction {
    World *world;
    const glm::ivec3 *pos;
    bool moved;
};

// accept callback for ItemEntities::collect_box: take as much of the stack
// as the hopper at `pos` fits (container_insert HOPPER/ANY), dirtying the
// chunk on success.
static int hopper_suck_accept( ItemID item, int count, void *ctx ) {
    HopperSuction &ctx_ = *static_cast<HopperSuction *>( ctx );
    HopperContents *h = ctx_.world->get_or_create_hopper_contents( *ctx_.pos );
    if ( h == nullptr ) {
        return 0;
    }
    ContainerContents blob = container_to_blob( *h );
    const int taken = container_insert( NetContainerKind::HOPPER, blob, item, count, InsertFrom::ANY );
    if ( taken <= 0 ) {
        return 0;
    }
    container_from_blob( blob, *h );
    // Writes back through the setter so the owning chunk is marked dirty.
    ctx_.world->set_hopper_contents( *ctx_.pos, *h );
    ctx_.moved = true;
    return taken;
}

// Free insert capacity for `item` in the hopper minus its in-flight pull
// reservation — the `room` sent with a MP PICKUP_REQUEST.
static int hopper_free_room( World &world, const glm::ivec3 &pos, ItemID item ) {
    HopperContents *h = world.get_or_create_hopper_contents( pos );
    if ( h == nullptr ) {
        return 0;
    }
    ContainerContents probe = container_to_blob( *h );
    return container_insert( NetContainerKind::HOPPER, probe, item, 64, InsertFrom::ANY ) - h->pending_in;
}

struct HopperSuctionMp {
    RepGameState *state;
    glm::ivec3 pos;
    bool moved;
};

// visit callback for ItemEntities::for_each_net_in_box (MP suction): one
// PICKUP_REQUEST per candidate, room = free space minus pending_in.
static void hopper_suck_visit( ItemEntities::ItemEntity &it, void *ctx ) {
    HopperSuctionMp &c = *static_cast<HopperSuctionMp *>( ctx );
    const int room = hopper_free_room( c.state->world, c.pos, it.item );
    if ( room <= 0 ) {
        return;
    }
    c.state->multiplayer.containers.request_pickup( *c.state, it.net.id, c.pos, room );
    c.moved = true;
}

// Suction under both authorities: local entities go through collect_box;
// net-owned entities (net.id != 0) need a PICKUP_REQUEST round trip —
// the result handler routes a recorded id into the hopper.
static void hopper_try_suction( RepGameState &state, const glm::ivec3 &pos, const glm::ivec3 &source_pos,
                                HopperContents &h, bool &moved ) {
    (void)h;
    const Block *above = block_definition_get_definition( state.world.get_loaded_block( source_pos ).id );
    // Suction box in world coords: px (0,11,0)-(16,32,16) — the inside
    // of the bowl plus the cell above — only while that cell isn't a
    // full collision block.
    if ( !( above->non_full_size || !above->collides_with_player ) ) {
        return;
    }
    const glm::dvec3 lo = glm::dvec3( pos ) + glm::dvec3( 0.0, 11.0 / 16.0, 0.0 );
    const glm::dvec3 hi = glm::dvec3( pos ) + glm::dvec3( 1.0, 2.0, 1.0 );
    HopperSuction ctx{ &state.world, &pos, false };
    state.world.items.collect_box( lo, hi, hopper_suck_accept, &ctx );
    moved = moved || ctx.moved;
    if ( state.multiplayer.is_active( ) ) {
        HopperSuctionMp mp_ctx{ &state, pos, false };
        state.world.items.for_each_net_in_box( lo, hi, hopper_suck_visit, &mp_ctx );
        moved = moved || mp_ctx.moved;
    }
}

// --- The per-hopper tick -----------------------------------------------------
// Returns true when the hopper's stored contents changed (the caller marks
// the chunk dirty for persistence).

// First pushable item id in the hopper, or LAST_BLOCK_ID.
// First slot item the target kind would accept from `insert_from` —
// probes an empty blob of the target's arity (the insert rules depend
// only on kind/face). LAST_BLOCK_ID when nothing qualifies.
static ItemID hopper_first_accepted_item( const HopperContents &h, const NetContainerKindDef *def, InsertFrom insert_from ) {
    for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
        if ( h.slots[ i ].item_id == LAST_BLOCK_ID || h.slots[ i ].quantity <= 0 ) {
            continue;
        }
        ContainerContents probe;
        probe.slots.assign( def->slots, InventorySlot{ LAST_BLOCK_ID, 0 } );
        probe.aux.assign( def->aux, 0 );
        if ( container_insert( def->kind, probe, h.slots[ i ].item_id, 1, insert_from ) == 1 ) {
            return h.slots[ i ].item_id;
        }
    }
    return LAST_BLOCK_ID;
}

bool hopper_tick_one( RepGameState &state, const glm::ivec3 &pos, HopperContents &h ) {
    if ( h.cooldown_gt > 0 ) {
        h.cooldown_gt--;
    }
    if ( h.cooldown_gt > 0 ) {
        return false;
    }
    const BlockState bs = state.world.get_loaded_block( pos );
    // is_redstone_mechanism gives the stored 0/1 activation level; powered
    // means locked — no push, pull, or suction.
    if ( bs.current_redstone_power > 0 ) {
        return false;
    }
    bool moved = false;

    // Push: the target is one cell along the spout direction — a down
    // hopper inserts through the target's top face, a side hopper through
    // a side face.
    const glm::ivec3 dir = piston_facing_dir( bs.rotation );
    const glm::ivec3 target_pos = pos + dir;
    const InsertFrom insert_from = dir.y < 0 ? InsertFrom::ABOVE : InsertFrom::SIDE;
    if ( container_authority( state, target_pos ) ) {
        ContainerTarget target;
        if ( hopper_load_target( state.world, target_pos, target ) ) {
            const bool target_was_empty = container_blob_empty( target.blob );
            for ( int i = 0; i < HOPPER_SLOTS; i++ ) {
                const InventorySlot &slot = h.slots[ i ];
                if ( slot.item_id == LAST_BLOCK_ID || slot.quantity <= 0 ) {
                    continue;
                }
                if ( container_insert( target.kind, target.blob, slot.item_id, 1, insert_from ) != 1 ) {
                    continue;
                }
                hopper_store_target( state.world, target, target_was_empty );
                InventorySlot &mine = h.slots[ i ];
                if ( --mine.quantity <= 0 ) {
                    mine.item_id = LAST_BLOCK_ID;
                    mine.quantity = 0;
                }
                moved = true;
                break;
            }
        }
    } else if ( !moved ) {
        // Foreign target: confirmed INSERT op (the item reserves out of
        // the hopper inside the send). A double chest straddling the
        // authority border alternates halves across attempts.
        const BlockState ts = state.world.get_loaded_block( target_pos );
        const NetContainerKindDef *def = net_container_kind_of_block( ts.id );
        if ( def != nullptr ) {
            const ItemID item = hopper_first_accepted_item( h, def, insert_from );
            if ( item != LAST_BLOCK_ID ) {
                glm::ivec3 half = target_pos;
                glm::ivec3 other = target_pos;
                if ( def->kind == NetContainerKind::CHEST ) {
                    glm::ivec3 left_pos, right_pos;
                    if ( state.world.get_chest_pair( target_pos, left_pos, right_pos ) ) {
                        half = left_pos;
                        other = right_pos;
                        if ( h.fail_backoff_gt & 1 ) {
                            half = right_pos;
                            other = left_pos;
                        }
                    }
                }
                if ( state.multiplayer.containers.send_hopper_insert( state, pos, def->kind, half, insert_from, item ) ||
                     ( other != half &&
                       state.multiplayer.containers.send_hopper_insert( state, pos, def->kind, other, insert_from, item ) ) ) {
                    moved = true; // reservation removed the item
                }
            }
        }
    }

    // Pull: the cell above is either a container (extract one item) or —
    // when it isn't a full collision block — a space item entities can
    // rest in (suction through the bowl's open top).
    const glm::ivec3 source_pos = pos + glm::ivec3( 0, 1, 0 );
    const BlockState above_state = state.world.get_loaded_block( source_pos );
    if ( net_container_kind_of_block( above_state.id ) != nullptr ) {
        if ( container_authority( state, source_pos ) ) {
            ContainerTarget source;
            if ( hopper_load_target( state.world, source_pos, source ) ) {
                ContainerTarget probe = source;
                InventorySlot taken;
                if ( container_extract_one( source.kind, probe.blob, taken ) ) {
                    ContainerContents mine = container_to_blob( h );
                    if ( container_insert( NetContainerKind::HOPPER, mine, taken.item_id, taken.quantity, InsertFrom::ANY ) == taken.quantity ) {
                        container_from_blob( mine, h );
                        hopper_store_target( state.world, probe, false );
                        moved = true;
                    }
                }
            }
        } else {
            // Foreign source: confirmed EXTRACT op; pending_in reserves
            // the room until the result lands.
            const NetContainerKindDef *def = net_container_kind_of_block( above_state.id );
            if ( state.multiplayer.containers.send_hopper_extract( state, pos, def->kind, source_pos ) ) {
                moved = true;
            }
        }
    } else {
        // Not a container: suction eligibility depends on the cell's
        // shape, not its authority — the PICKUP_REQUEST route covers
        // net-owned entities.
        hopper_try_suction( state, pos, source_pos, h, moved );
    }

    if ( moved ) {
        h.cooldown_gt = HOPPER_COOLDOWN_GT;
    }
    // A failed attempt sets no cooldown — MC retries next game tick. The
    // empty->non-empty chain rule lives in hopper_store_target (the
    // receiving hopper charges itself on the inbound write).
    return moved;
}

void repgame_tick_hoppers( RepGameState &state ) {
    state.world.tick_hoppers( state );
}

void repgame_tick_containers( RepGameState &state ) {
    // Furnaces tick on the physics clock under container_authority —
    // the lease holder simulates; everyone else gets the relays.
    state.world.tick_furnaces( &state, container_authority, hopper_lit_swap );
    // Hoppers run once per new MC game tick (the redstone clock).
    const long now_gt = redstone_tick_now( state );
    if ( now_gt != state.hopper_last_gt ) {
        state.hopper_last_gt = now_gt;
        repgame_tick_hoppers( state );
    }
}
