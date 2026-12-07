// Desktop key input (src/linux/input.cpp — wasm includes that file, Android
// has its own): the keysInput -> movement.* mapping and the gates that keep
// keys pressed over an open screen from reaching gameplay.

#include "test_util.hpp"
#include "common/input.hpp"

int test_input( ) {
    int failures = 0;
    auto is_true = [ & ]( const char *what, bool ok ) {
        pr_test( "  %-58s %s", what, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };

#if defined( REPGAME_LINUX ) || defined( REPGAME_WINDOWS ) || defined( REPGAME_WASM )
    Input input = { };

    input.keysInput( SDLK_LSHIFT, true );
    is_true( "shift held: sneakPressed", input.movement.sneakPressed );

    // Shift doubles as the inventory shift-click modifier: opening the
    // inventory drops the sneak, and closing it while shift is still held
    // brings the sneak back.
    input.keysInput( 'e', true );
    input.keysInput( 'e', false );
    is_true( "e opens the inventory", input.inventory_open );
    is_true( "held shift inside inventory: no sneak", !input.movement.sneakPressed );
    input.keysInput( 'e', true );
    input.keysInput( 'e', false );
    is_true( "inventory closed, still held: sneak resumes", input.movement.sneakPressed );
    input.keysInput( SDLK_LSHIFT, false );
    is_true( "shift released: sneak drops", !input.movement.sneakPressed );

    input.keysInput( 'e', true );
    input.keysInput( 'e', false );
    input.keysInput( SDLK_LSHIFT, true );
    is_true( "pressed inside inventory: no sneak", !input.movement.sneakPressed );
    input.keysInput( SDLK_LSHIFT, false );
    input.keysInput( 'e', true );
    input.keysInput( 'e', false );
    is_true( "released inside inventory: still no sneak", !input.movement.sneakPressed );
#else
    is_true( "skipped: no keysInput on this platform", true );
#endif
    return failures;
}
