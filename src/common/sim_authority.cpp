#include "common/sim_authority.hpp"

#include "common/game/game_state.hpp"
#include "common/multiplayer.hpp"

bool sim_owns_chunk( const RepGameState &state, const glm::ivec3 &chunk_pos ) {
    if ( !state.multiplayer.multiplayer_mode( ) ) {
        return true;
    }
    return state.multiplayer.entities.owns_chunk( chunk_pos );
}

bool sim_owns_cell( const RepGameState &state, const glm::ivec3 &pos ) {
    return sim_owns_chunk( state, chunk_pos_of( pos ) );
}
