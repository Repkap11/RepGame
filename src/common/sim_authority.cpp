#include "common/sim_authority.hpp"

#include "common/game/game_state.hpp"
#include "common/multiplayer.hpp"
#include "common/world.hpp"

bool sim_owns_chunk( const RepGameState &state, const glm::ivec3 &chunk_pos ) {
    if ( !state.multiplayer.multiplayer_mode( ) ) {
        return true;
    }
    return state.multiplayer.entities.owns_chunk( chunk_pos );
}

bool sim_owns_cell( const RepGameState &state, const glm::ivec3 &pos ) {
    return sim_owns_chunk( state, chunk_pos_of( pos ) );
}

bool sim_write_block( RepGameState &state, const glm::ivec3 &pos, const BlockState &bs, const SimWrite authority, const uint8_t net_flags,
                      const WriteKind kind ) {
    if ( authority == SimWrite::Owner && !sim_owns_cell( state, pos ) ) {
        return false;
    }
    if ( kind == WriteKind::Natural ) {
        state.world.set_loaded_block_natural( pos, bs );
    } else {
        state.world.set_loaded_block( pos, bs );
    }
    state.multiplayer.set_block( pos, bs, net_flags );
    return true;
}
