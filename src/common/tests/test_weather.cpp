// test_weather.cpp — weather profile table, WeatherState transitions,
// blended WeatherEffects and the fog band; test_sky covers sky_resolve's
// sun/star/palette behaviour. See weather.hpp and sky.cpp.

#include <cmath>

#include <glm/gtc/constants.hpp>

#include "test_util.hpp"
#include "common/weather.hpp"
#include "common/precipitation.hpp"
#include "common/sky.hpp"
#include "common/dimension.hpp"
#include "common/dimension_profile.hpp"
#include "common/light.hpp"
#include "common/constants_sim.hpp"

static int check_failures;

static void check_bool( const char *name, const bool cond ) {
    pr_test( "  %-58s %s", name, cond ? "PASS" : "FAIL" );
    if ( !cond ) {
        check_failures++;
    }
}

static void check_near( const char *name, const float got, const float want, const float eps ) {
    const bool ok = fabsf( got - want ) <= eps;
    pr_test( "  %-58s %s (%.4f vs %.4f)", name, ok ? "PASS" : "FAIL", got, want );
    if ( !ok ) {
        check_failures++;
    }
}

static bool effects_equal( const WeatherEffects &a, const WeatherEffects &b ) {
    return a.cloud_cover == b.cloud_cover && a.sky_desaturate == b.sky_desaturate && a.sky_brightness == b.sky_brightness &&
           a.sun_visibility == b.sun_visibility && a.daylight_scale == b.daylight_scale && a.fog_range_scale == b.fog_range_scale &&
           a.fog_max_frac == b.fog_max_frac && a.precipitation == b.precipitation && a.mob_daylight_scale == b.mob_daylight_scale &&
           a.thunder == b.thunder && a.wind == b.wind;
}

static bool effects_near( const WeatherEffects &a, const WeatherEffects &b, const float eps ) {
    const float ea[ 11 ] = { a.cloud_cover, a.sky_desaturate, a.sky_brightness, a.sun_visibility, a.daylight_scale,
                             a.fog_range_scale, a.fog_max_frac, a.precipitation, a.mob_daylight_scale, a.thunder, a.wind };
    const float eb[ 11 ] = { b.cloud_cover, b.sky_desaturate, b.sky_brightness, b.sun_visibility, b.daylight_scale,
                             b.fog_range_scale, b.fog_max_frac, b.precipitation, b.mob_daylight_scale, b.thunder, b.wind };
    for ( int i = 0; i < 11; i++ ) {
        if ( fabsf( ea[ i ] - eb[ i ] ) > eps ) {
            return false;
        }
    }
    return true;
}

static WeatherEffects profile_effects( const WeatherKind kind ) {
    const WeatherProfile *p = weather_profile( kind );
    return WeatherEffects{ p->cloud_cover,     p->sky_desaturate,    p->sky_brightness,     p->sun_visibility,       p->daylight_scale,
                           p->fog_range_scale, p->fog_max_frac,      p->precipitation,      p->mob_daylight_scale,   p->thunder,
                           p->wind };
}

int test_weather( ) {
    check_failures = 0;
    pr_test( "Weather profiles" );

    // Table sanity: every kind has a row with sane scheduling.
    check_bool( "every kind has a profile row", [] {
        for ( int i = 0; i < WEATHER_COUNT; i++ ) {
            const WeatherProfile *p = weather_profile( static_cast<WeatherKind>( i ) );
            if ( p->name == nullptr || p->min_ticks > p->max_ticks || p->transition_ticks == 0 || p->roll_weight <= 0 ) {
                return false;
            }
        }
        return true;
    }( ) );
    check_bool( "invalid kind clamps to CLEAR", weather_profile( static_cast<WeatherKind>( 99 ) ) == weather_profile( WEATHER_CLEAR ) );
    check_bool( "names parse round-trip",
                weather_kind_from_name( "clear" ) == WEATHER_CLEAR && weather_kind_from_name( "overcast" ) == WEATHER_OVERCAST &&
                    weather_kind_from_name( "cloudy" ) == WEATHER_CLOUDY && weather_kind_from_name( "rain" ) == WEATHER_RAIN &&
                    weather_kind_from_name( "thunderstorm" ) == WEATHER_THUNDERSTORM && weather_kind_from_name( "bogus" ) == WEATHER_COUNT );
    { // Cloudy reads as "between" clear and overcast on its effect columns.
        const WeatherEffects cl = profile_effects( WEATHER_CLEAR );
        const WeatherEffects cy = profile_effects( WEATHER_CLOUDY );
        const WeatherEffects oc = profile_effects( WEATHER_OVERCAST );
        check_bool( "cloudy between clear and overcast",
                    cy.cloud_cover > cl.cloud_cover && cy.cloud_cover < oc.cloud_cover &&
                        cy.sky_desaturate > cl.sky_desaturate && cy.sky_desaturate < oc.sky_desaturate &&
                        cy.sky_brightness < cl.sky_brightness && cy.sky_brightness > oc.sky_brightness &&
                        cy.sun_visibility < cl.sun_visibility && cy.sun_visibility > oc.sun_visibility &&
                        cy.daylight_scale < cl.daylight_scale && cy.daylight_scale > oc.daylight_scale &&
                        cy.fog_range_scale > cl.fog_range_scale && cy.fog_range_scale < oc.fog_range_scale &&
                        cy.fog_max_frac > cl.fog_max_frac && cy.fog_max_frac < oc.fog_max_frac );
    }
    { // Rain/thunderstorm: wet rows vs dry, storm is the heavier row.
        const WeatherEffects cl = profile_effects( WEATHER_CLEAR );
        const WeatherEffects rn = profile_effects( WEATHER_RAIN );
        const WeatherEffects ts = profile_effects( WEATHER_THUNDERSTORM );
        check_bool( "only wet rows precipitate",
                    cl.precipitation == 0.0f && profile_effects( WEATHER_CLOUDY ).precipitation == 0.0f &&
                        profile_effects( WEATHER_OVERCAST ).precipitation == 0.0f &&
                        rn.precipitation > 0.0f && rn.precipitation < ts.precipitation && ts.precipitation == 1.0f );
        check_bool( "only the storm thunders", ts.thunder == 1.0f && rn.thunder == 0.0f && cl.thunder == 0.0f );
        check_bool( "wet rows hide daylight from mobs",
                    cl.mob_daylight_scale == 1.0f && rn.mob_daylight_scale == 0.0f && ts.mob_daylight_scale == 0.0f );
        check_bool( "storm darker than rain",
                    ts.sky_brightness < rn.sky_brightness && ts.daylight_scale < rn.daylight_scale &&
                        ts.cloud_cover >= rn.cloud_cover );
    }

    check_bool( "wind rises clear < cloudy < overcast < rain < storm",
                profile_effects( WEATHER_CLEAR ).wind < profile_effects( WEATHER_CLOUDY ).wind &&
                    profile_effects( WEATHER_CLOUDY ).wind < profile_effects( WEATHER_OVERCAST ).wind &&
                    profile_effects( WEATHER_OVERCAST ).wind < profile_effects( WEATHER_RAIN ).wind &&
                    profile_effects( WEATHER_RAIN ).wind < profile_effects( WEATHER_THUNDERSTORM ).wind &&
                    profile_effects( WEATHER_CLEAR ).wind == 0.0f && profile_effects( WEATHER_THUNDERSTORM ).wind == 1.0f );

    // weather_effects endpoints: progress 0 is exactly the prev row,
    // progress 1 exactly the kind row.
    WeatherState w;
    weather_set( w, WEATHER_OVERCAST, 1000 );
    check_bool( "progress 0 == prev row", effects_equal( weather_effects( w, DIM_OVERWORLD ), profile_effects( WEATHER_CLEAR ) ) );
    w.transition_elapsed = w.transition_ticks;
    check_bool( "progress 1 == kind row", effects_equal( weather_effects( w, DIM_OVERWORLD ), profile_effects( WEATHER_OVERCAST ) ) );
    // Weatherless dimensions always resolve CLEAR, even mid-transition.
    check_bool( "nether resolves CLEAR", effects_equal( weather_effects( w, DIM_NETHER ), profile_effects( WEATHER_CLEAR ) ) );
    check_bool( "end resolves CLEAR", effects_equal( weather_effects( w, DIM_END ), profile_effects( WEATHER_CLEAR ) ) );
    // Mid-transition is between the two rows.
    w.transition_elapsed = w.transition_ticks / 2;
    const WeatherEffects mid = weather_effects( w, DIM_OVERWORLD );
    check_bool( "mid-transition sun_visibility between rows",
                mid.sun_visibility > profile_effects( WEATHER_OVERCAST ).sun_visibility && mid.sun_visibility < 1.0f );

    pr_test( "Weather tick" );
    {
        // Deterministic for a fixed seed: run two identical sequences.
        WeatherState a, b;
        uint32_t rng_a = 12345, rng_b = 12345;
        for ( int i = 0; i < 200000; i++ ) {
            weather_tick( a, rng_a );
            weather_tick( b, rng_b );
        }
        check_bool( "weather_tick deterministic", a.kind == b.kind && a.remaining == b.remaining && a.transition_elapsed == b.transition_elapsed );
        // Force rolls each tick (remaining = 0 before every tick): the
        // weighted roll must pick OVERCAST at least once, and every
        // transition must restart from the previous kind.
        WeatherState r;
        uint32_t rng_r = 999;
        int transitions = 0;
        bool sane = true;
        for ( int i = 0; i < 200; i++ ) {
            const WeatherKind before = r.kind;
            r.remaining = 0;
            weather_tick( r, rng_r );
            if ( r.kind != before ) {
                transitions++;
                // Either a fresh transition (elapsed <= 1) or a mirrored
                // mid-transition reversal (elapsed near the new kind's
                // transition_ticks) — prev is the pre-roll kind both ways.
                sane &= r.prev == before && r.transition_elapsed <= weather_profile( r.kind )->transition_ticks;
            }
        }
        check_bool( "forced rolls change kind", transitions > 0 );
        check_bool( "transitions track prev kind", sane );
        // Natural rolls never jump directly between a wet kind and
        // clear/cloudy — the dry side of such a change is OVERCAST.
        WeatherState w2;
        uint32_t rng_w = 4242;
        bool bracketed = true;
        bool reached_wet = false;
        for ( int i = 0; i < 2000; i++ ) {
            const WeatherKind before = w2.kind;
            w2.remaining = 0;
            weather_tick( w2, rng_w );
            if ( w2.kind != before ) {
                const float pa = weather_profile( before )->precipitation;
                const float pb = weather_profile( w2.kind )->precipitation;
                if ( ( pa > 0.0f ) != ( pb > 0.0f ) ) {
                    const WeatherKind dry = pa > 0.0f ? w2.kind : before;
                    bracketed &= dry == WEATHER_OVERCAST;
                }
                reached_wet |= pb > 0.0f;
            }
        }
        check_bool( "rain always bracketed by overcast", bracketed );
        check_bool( "bracket test reached rain/thunderstorm", reached_wet );
        // No kind change until `remaining` first reaches 0.
        WeatherState c;
        c.remaining = 10;
        uint32_t rng = 7;
        bool changed_early = false;
        for ( int i = 0; i < 9; i++ ) {
            weather_tick( c, rng );
            changed_early |= c.kind != WEATHER_CLEAR;
        }
        check_bool( "kind holds until remaining hits 0", !changed_early );
        check_bool( "count_down never rolls", [] {
            WeatherState d;
            d.remaining = 3;
            for ( int i = 0; i < 100; i++ ) {
                weather_count_down( d );
            }
            return d.kind == WEATHER_CLEAR && d.remaining == 0;
        }( ) );
        // Reversing mid-transition mirrors the fade — no pop to the
        // fully-arrived row (both profiles share the transition length).
        WeatherState v;
        weather_set( v, WEATHER_OVERCAST, 100000 );
        uint32_t rng_v = 3;
        for ( int i = 0; i < 10 * UPS_RATE; i++ ) {
            weather_tick( v, rng_v );
        }
        const WeatherEffects before_rev = weather_effects( v, DIM_OVERWORLD );
        weather_set( v, WEATHER_CLEAR, 100000 );
        const WeatherEffects after_rev = weather_effects( v, DIM_OVERWORLD );
        check_bool( "mid-transition reversal has no pop", effects_near( before_rev, after_rev, 1e-5f ) );
        check_bool( "reversal keeps prev as the departed kind", v.kind == WEATHER_CLEAR && v.prev == WEATHER_OVERCAST );

        // Command fade: a set with an explicit 5 s transition lands exactly
        // on the target row after 5*UPS_RATE ticks (the state field, not
        // the profile length, drives the blend).
        WeatherState f;
        weather_set( f, WEATHER_OVERCAST, 100000, WEATHER_COMMAND_FADE_TICKS );
        check_bool( "command fade stores its length", f.transition_ticks == WEATHER_COMMAND_FADE_TICKS );
        uint32_t rng_f = 5;
        for ( uint32_t i = 0; i < WEATHER_COMMAND_FADE_TICKS - 1; i++ ) {
            weather_tick( f, rng_f );
        }
        check_bool( "command fade not done early", !effects_equal( weather_effects( f, DIM_OVERWORLD ), profile_effects( WEATHER_OVERCAST ) ) );
        weather_tick( f, rng_f );
        check_bool( "command fade lands on the kind row",
                    effects_equal( weather_effects( f, DIM_OVERWORLD ), profile_effects( WEATHER_OVERCAST ) ) );
        // Reversal 2 s into the 5 s fade: effects stay continuous even
        // though the two transitions used different lengths.
        WeatherState g;
        weather_set( g, WEATHER_OVERCAST, 100000, WEATHER_COMMAND_FADE_TICKS );
        uint32_t rng_g = 5;
        for ( uint32_t i = 0; i < 2 * UPS_RATE; i++ ) {
            weather_tick( g, rng_g );
        }
        const WeatherEffects before_short_rev = weather_effects( g, DIM_OVERWORLD );
        weather_set( g, WEATHER_CLEAR, 100000, WEATHER_COMMAND_FADE_TICKS );
        check_bool( "mixed-length reversal has no pop",
                    effects_near( before_short_rev, weather_effects( g, DIM_OVERWORLD ), 1e-5f ) );
    }

    pr_test( "Lightning schedule" );
    {
        // Deterministic: same tick -> same answer, strike included.
        WeatherStrike s1, s2;
        const bool a1 = weather_lightning_at( 500000, 1.0f, &s1 );
        const bool a2 = weather_lightning_at( 500000, 1.0f, &s2 );
        check_bool( "schedule deterministic",
                    a1 == a2 && s1.variant == s2.variant && s1.distance == s2.distance );
        // thunder 0 -> never a strike, over a full simulated day.
        bool any0 = false;
        for ( long t = 0; t < DAY_LENGTH_TICKS; t++ ) {
            any0 |= weather_lightning_at( t, 0.0f, nullptr );
        }
        check_bool( "no strikes at thunder 0", !any0 );
        // thunder 1: ~1 strike per ~8 s -> 10 simulated minutes in [40, 100].
        int strikes = 0;
        bool dist_ok = true;
        for ( long t = 0; t < 10 * 60 * UPS_RATE; t++ ) {
            WeatherStrike s;
            if ( weather_lightning_at( t, 1.0f, &s ) ) {
                strikes++;
                dist_ok &= s.distance >= 70.0f && s.distance <= 1400.0f;
            }
        }
        check_bool( "strike rate in range", strikes >= 40 && strikes <= 100 );
        check_bool( "strike distances in range", dist_ok );
        // Distance curves: flash peak and thunder gain fall off with
        // distance, the delay grows.
        const float ds[] = { 70.0f, 150.0f, 300.0f, 700.0f, 1400.0f };
        bool mono = true;
        for ( int i = 1; i < 5; i++ ) {
            mono &= weather_lightning_flash_peak( ds[ i ] ) <= weather_lightning_flash_peak( ds[ i - 1 ] );
            mono &= weather_lightning_thunder_gain( ds[ i ] ) <= weather_lightning_thunder_gain( ds[ i - 1 ] );
            mono &= weather_lightning_thunder_delay_s( ds[ i ] ) >= weather_lightning_thunder_delay_s( ds[ i - 1 ] );
        }
        check_bool( "distance curves monotonic", mono );
        check_bool( "far thunder audible", weather_lightning_thunder_gain( 1400.0f ) >= 0.05f );
        check_bool( "near strike full strength",
                    weather_lightning_flash_peak( 70.0f ) == 1.0f &&
                        weather_lightning_thunder_gain( 70.0f ) == 1.0f );
        // Thunder clip bands: <300 near, <800 mid, else far.
        check_bool( "thunder sfx bands",
                    strcmp( weather_lightning_thunder_sfx( 70.0f ), "weather_thunder_near" ) == 0 &&
                        strcmp( weather_lightning_thunder_sfx( 299.0f ), "weather_thunder_near" ) == 0 &&
                        strcmp( weather_lightning_thunder_sfx( 300.0f ), "weather_thunder_mid" ) == 0 &&
                        strcmp( weather_lightning_thunder_sfx( 799.0f ), "weather_thunder_mid" ) == 0 &&
                        strcmp( weather_lightning_thunder_sfx( 800.0f ), "weather_thunder_far" ) == 0 &&
                        strcmp( weather_lightning_thunder_sfx( 1400.0f ), "weather_thunder_far" ) == 0 );
        // Flash peaks at a strike tick and decays inside ~2 s. Pick a
        // strike whose preceding 100 ticks carry no other strike, so the
        // pre-strike probe can't catch a neighbouring strike's tail.
        long strike = -1;
        WeatherStrike strike_info;
        for ( long t = 0; t < 10 * 60 * UPS_RATE; t++ ) {
            if ( weather_lightning_at( t, 1.0f, &strike_info ) &&
                 weather_lightning_flash( t - 1, 0.0f, 1.0f ) < 0.05f ) {
                strike = t;
                break;
            }
        }
        check_bool( "found an isolated strike", strike >= 0 );
        if ( strike >= 0 ) {
            check_bool( "flash at strike tick = distance peak",
                        fabsf( weather_lightning_flash( strike, 0.0f, 1.0f ) -
                               weather_lightning_flash_peak( strike_info.distance ) ) < 0.05f );
            check_bool( "no flash right before", weather_lightning_flash( strike - 1, 0.0f, 1.0f ) < 0.05f );
            check_bool( "flash decayed after 2 s",
                        weather_lightning_flash( strike + 2 * UPS_RATE, 0.0f, 1.0f ) < 0.02f );
        }
        check_bool( "no flash at thunder 0", weather_lightning_flash( 500000, 0.0f, 0.0f ) == 0.0f );
    }

    pr_test( "Precipitation builders" );
    {
        // Synthetic columns in the test world: a stone roof cell blocks the
        // scan, leaves block it too, tall grass does not, an all-air column
        // is open (PRECIP_COLUMN_OPEN). Columns sit mid-chunk (x/z 4..11) so placing them
        // needs no neighbour-chunk fixups.
        if ( block_definitions == nullptr ) {
            block_definitions_initilize_definitions( nullptr );
        }
        RepGameState &gs = *new RepGameState( );
        gs.camera.pos = glm::dvec3( 0, 0, 0 );
        test_setup_world( gs.world );
        World &w = gs.world;
        const BlockState stone = { STONE, 0, 0, STONE, 0 };
        const BlockState leaves = { OAK_LEAVES, 0, 0, OAK_LEAVES, 0 };
        const BlockState grass_plant = { TALL_GRASS, 0, 0, TALL_GRASS, 0 };
        const BlockState grass_block = { GRASS, 0, 0, GRASS, 0 };
        // Column 1: grass floor + stone roof at y=12.
        w.set_loaded_block( glm::ivec3( 5, 1, 5 ), grass_block );
        w.set_loaded_block( glm::ivec3( 5, 12, 5 ), stone );
        // Column 2: leaves canopy at y=14.
        w.set_loaded_block( glm::ivec3( 7, 14, 5 ), leaves );
        // Column 3: tall grass at y=6 (non-colliding decor — rain falls through).
        w.set_loaded_block( glm::ivec3( 9, 6, 5 ), grass_plant );
        check_bool( "roof cell blocks the scan", precip_column_top( w, 5, 5, 0, 20 ) == 12 );
        check_bool( "leaves block the scan", precip_column_top( w, 7, 5, 0, 20 ) == 14 );
        check_bool( "tall grass does not block", precip_column_top( w, 9, 5, 0, 20 ) == PRECIP_COLUMN_OPEN );
        check_bool( "empty column is open", precip_column_top( w, 11, 5, 0, 20 ) == PRECIP_COLUMN_OPEN );
        // Negative-y roofs (nether, Repheim's low band, overworld caves)
        // must not read as open — -1 used to be the "open" sentinel.
        test_setup_chunk( w, glm::ivec3( 0, -1, 0 ) );
        w.set_loaded_block( glm::ivec3( 5, -1, 7 ), stone );
        w.set_loaded_block( glm::ivec3( 7, -5, 7 ), stone );
        check_bool( "roof at y=-1 blocks the scan", precip_column_top( w, 5, 7, -20, 0 ) == -1 );
        check_bool( "roof at y=-5 blocks the scan", precip_column_top( w, 7, 7, -20, 0 ) == -5 );
        check_bool( "empty negative column is open", precip_column_top( w, 9, 7, -20, 0 ) == PRECIP_COLUMN_OPEN );
        check_bool( "stone is a blocker", precip_is_blocker( stone ) );
        check_bool( "tall grass is not a blocker", !precip_is_blocker( grass_plant ) );
        // Snow factor: overworld lowland is rain, high mountain is snow;
        // repheim cold biome snows at sea level, warm heights differ.
        check_bool( "overworld low y -> rain", precip_snow_factor( DIM_OVERWORLD, 0, 0, 10 ) == 0.0f );
        check_bool( "overworld high y -> snow", precip_snow_factor( DIM_OVERWORLD, 0, 0, 80 ) == 1.0f );
        // Find a repheim column that is actually cold (biome < 0.22) to
        // prove the biome rule. Biomes are continent-scale, so scan a wide
        // grid (coarse step — the check only needs one hit).
        int cold_x = -1, cold_z = -1;
        for ( int x = -8192; x <= 8192 && cold_x < 0; x += 64 ) {
            for ( int z = -8192; z <= 8192; z += 64 ) {
                if ( map_gen_biome( x, z ) < 0.22f ) {
                    cold_x = x;
                    cold_z = z;
                    break;
                }
            }
        }
        check_bool( "found a cold repheim biome", cold_x >= 0 );
        if ( cold_x >= 0 ) {
            check_bool( "repheim cold biome snows at sea level",
                        precip_snow_factor( DIM_REPHEIM, cold_x, cold_z, repheim_encoded_block_y( 0 ) ) == 1.0f );
        }
        check_bool( "nether has no precipitation", precip_snow_factor( DIM_NETHER, 0, 0, 400 ) == 0.0f );

        // Dry factor: the ramp is centred on the desert edge (biome 0.68 /
        // weird 0.64 — mg_desert's thresholds; -0.045 outside, +0.015 inside), so the desert
        // interior is fully dry and the border band is partial.
        // Deserts are continent-scale like biomes — same coarse grid
        // search.
        int desert_x = -1, desert_z = -1;
        for ( int x = -8192; x <= 8192 && desert_x < 0; x += 64 ) {
            for ( int z = -8192; z <= 8192; z += 64 ) {
                if ( map_gen_desert( x, z ) > 0.0f && map_gen_biome( x, z ) >= 0.70f && map_gen_weird( x, z ) <= 0.62f ) {
                    desert_x = x;
                    desert_z = z;
                    break;
                }
            }
        }
        check_bool( "found a repheim desert", desert_x >= 0 );
        if ( desert_x >= 0 ) {
            check_bool( "repheim desert is fully dry", precip_dry_factor( DIM_REPHEIM, desert_x, desert_z ) == 1.0f );
        }
        // Border band: biome inside (0.645, 0.685) with clearly-dry weird
        // (< 0.58) is mid-ramp — partially dry on both sides of the edge.
        int edge_x = -1, edge_z = -1;
        for ( int x = -8192; x <= 8192 && edge_x < 0; x += 32 ) {
            for ( int z = -8192; z <= 8192; z += 32 ) {
                const float b = map_gen_biome( x, z );
                if ( b > 0.645f && b < 0.685f && map_gen_weird( x, z ) < 0.58f ) {
                    edge_x = x;
                    edge_z = z;
                    break;
                }
            }
        }
        check_bool( "found a desert-edge column", edge_x >= 0 );
        if ( edge_x >= 0 ) {
            const float d = precip_dry_factor( DIM_REPHEIM, edge_x, edge_z );
            check_bool( "desert edge partially dry", d > 0.0f && d < 1.0f );
        }
        // Far from the desert (biome < 0.6) the ramp is fully open.
        int green_x = -1, green_z = -1;
        for ( int x = -8192; x <= 8192 && green_x < 0; x += 64 ) {
            for ( int z = -8192; z <= 8192; z += 64 ) {
                if ( map_gen_biome( x, z ) < 0.6f ) {
                    green_x = x;
                    green_z = z;
                    break;
                }
            }
        }
        check_bool( "found a cool repheim column", green_x >= 0 );
        if ( green_x >= 0 ) {
            check_bool( "cool column is not dry", precip_dry_factor( DIM_REPHEIM, green_x, green_z ) == 0.0f );
        }
        if ( cold_x >= 0 ) {
            check_bool( "repheim cold biome is not dry", precip_dry_factor( DIM_REPHEIM, cold_x, cold_z ) == 0.0f );
        }
        check_bool( "overworld is never dry", precip_dry_factor( DIM_OVERWORLD, desert_x < 0 ? 0 : desert_x, desert_z < 0 ? 0 : desert_z ) == 0.0f );
        check_bool( "nether is never dry", precip_dry_factor( DIM_NETHER, 0, 0 ) == 0.0f );

        // precip_remap_map: recentre shifts texels by (-dx,-dz) and
        // re-encodes blocker offsets against the new base y; uncovered
        // texels and open columns stay 0, offsets clamp to 1..255.
        {
            unsigned char old_map[ PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4 ] = { 0 };
            unsigned char out_map[ PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4 ] = { 0 };
            const auto set_t = [&old_map]( const int x, const int z, const int r, const int g, const int b = 0 ) {
                old_map[ ( z * PRECIP_MAP_SIZE + x ) * 4 ] = static_cast<unsigned char>( r );
                old_map[ ( z * PRECIP_MAP_SIZE + x ) * 4 + 1 ] = static_cast<unsigned char>( g );
                old_map[ ( z * PRECIP_MAP_SIZE + x ) * 4 + 2 ] = static_cast<unsigned char>( b );
            };
            const int dx = 1, dz = -2, old_base = 10, new_base = 12;
            // Sources land at (x-dx, z-dz): (6,10)->(5,12), (2,4)->(1,6) open.
            set_t( 6, 10, 128 + 5, 200, 90 );
            set_t( 2, 4, 0, 100 );
            set_t( 63, 3, 128 + 20, 255 ); // lands at (62,5), inside frame
            set_t( 10, 40, 255, 50 ); // max offset: blocker 137 -> re-encodes 128+125
            precip_remap_map( old_map, out_map, dx, dz, old_base, new_base );
            const auto get_t = [&out_map]( const int x, const int z ) {
                return out_map + ( z * PRECIP_MAP_SIZE + x ) * 4;
            };
            // Old r=128+5 (offset +5) re-encoded against a base 2 higher -> 128+3.
            check_bool( "remap re-encodes blocker offset", get_t( 5, 12 )[ 0 ] == 128 + 3 );
            check_bool( "remap keeps snow g", get_t( 5, 12 )[ 1 ] == 200 );
            check_bool( "remap keeps dry b", get_t( 5, 12 )[ 2 ] == 90 );
            check_bool( "remap keeps open columns open", get_t( 1, 6 )[ 0 ] == 0 && get_t( 1, 6 )[ 1 ] == 100 );
            check_bool( "remap re-encodes far-edge texel", get_t( 62, 5 )[ 0 ] == 128 + 18 );
            check_bool( "remap clears texels sourced outside x", get_t( 63, 5 )[ 0 ] == 0 && get_t( 63, 5 )[ 1 ] == 0 );
            check_bool( "remap clears texels sourced outside z", get_t( 5, 0 )[ 0 ] == 0 && get_t( 5, 0 )[ 1 ] == 0 );
            check_bool( "remap re-encodes max offset", get_t( 9, 42 )[ 0 ] == 253 );
            // Clamps need a big base jump (stored offsets only span +-127):
            // high clamp at 255, low clamp at 1 (not 0 = open).
            unsigned char cl_map[ PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4 ] = { 0 };
            cl_map[ 0 ] = 200; // blocker = 200-128+10 = 82
            cl_map[ 4 ] = 123; // blocker = 123-128+10 = 5
            unsigned char cl_out[ PRECIP_MAP_SIZE * PRECIP_MAP_SIZE * 4 ] = { 0 };
            precip_remap_map( cl_map, cl_out, 0, 0, 10, -60 );
            check_bool( "remap clamps offset at 255", cl_out[ 0 ] == 255 );
            precip_remap_map( cl_map, cl_out, 0, 0, 10, 140 );
            check_bool( "remap clamps offset at 1", cl_out[ 4 ] == 1 );
        }

        // Recentre: a small camera move remaps the kept texels AND
        // synchronously encodes the newly exposed strips (the remap
        // zeroes them), so the map matches a from-scratch encode at the
        // new position exactly — no rain/dry flicker while moving.
        {
            Precipitation moved_p;
            moved_p.update_map( w, glm::dvec3( 31.5, 10.5, 31.5 ) ); // first fill: full synchronous encode
            const glm::dvec3 moved_pos( 34.5, 10.5, 29.5 );          // dx=3, dz=-2, same base_y
            moved_p.update_map( w, moved_pos );
            Precipitation fresh_p;
            fresh_p.update_map( w, moved_pos );
            check_bool( "recentre map matches a fresh encode",
                        memcmp( moved_p.map_data( ), fresh_p.map_data( ), Precipitation::map_bytes ) == 0 );
        }
    }

    pr_test( "Weather fog band" );
    {
        const float render_distance = 384.0f;
        float fn, ff;
        weather_fog_band( render_distance, 96.0f, profile_effects( WEATHER_CLEAR ), fn, ff );
        // CLEAR reproduces the historical world_draw.cpp formula exactly:
        // far = render*0.98, near = far - min(96, render*0.38).
        check_near( "CLEAR fog_far", ff, render_distance * 0.98f, 1e-4f );
        check_near( "CLEAR fog_near", fn, ff - fminf( 96.0f, render_distance * 0.38f ), 1e-4f );
        float fn_oc, ff_oc;
        weather_fog_band( render_distance, 96.0f, profile_effects( WEATHER_OVERCAST ), fn_oc, ff_oc );
        check_bool( "OVERCAST keeps fog_far", ff_oc == ff );
        check_bool( "OVERCAST pulls fog_near closer", fn_oc < fn );
    }
    return check_failures;
}

int test_sky( ) {
    check_failures = 0;
    pr_test( "Sky resolve" );
    const WeatherEffects clear = profile_effects( WEATHER_CLEAR );
    const WeatherEffects overcast = profile_effects( WEATHER_OVERCAST );

    const SkyParams noon = sky_resolve( DAY_LENGTH_TICKS / 4, 0.0f, DIM_OVERWORLD, clear );
    check_near( "noon sun elevation ~45", noon.sun_dir.y, sinf( glm::radians( 45.0f ) ), 0.01f );
    check_bool( "noon sun transits south", noon.sun_dir.z > 0.0f );
    check_near( "noon sun_height ~1", noon.sun_height, 1.0f, 1e-4f );
    check_bool( "noon stars hidden", noon.star_alpha < 0.01f );
    check_bool( "noon style procedural", noon.style == SKY_PROCEDURAL );

    const SkyParams midnight = sky_resolve( DAY_LENGTH_TICKS * 3 / 4, 0.0f, DIM_OVERWORLD, clear );
    check_bool( "midnight sun below horizon", midnight.sun_dir.y < 0.0f );
    check_bool( "midnight moon is up", midnight.moon_dir.y > 0.0f );
    check_near( "midnight star_alpha ~1", midnight.star_alpha, 1.0f, 0.05f );

    const SkyParams sunrise = sky_resolve( 0, 0.0f, DIM_OVERWORLD, clear );
    check_bool( "sunrise sun due east on horizon",
                sunrise.sun_dir.x > 0.99f && fabsf( sunrise.sun_dir.y ) < 0.02f && fabsf( sunrise.sun_dir.z ) < 0.02f );
    const SkyParams sunset = sky_resolve( DAY_LENGTH_TICKS / 2, 0.0f, DIM_OVERWORLD, clear );
    check_bool( "sunset sun due west on horizon",
                sunset.sun_dir.x < -0.99f && fabsf( sunset.sun_dir.y ) < 0.02f && fabsf( sunset.sun_dir.z ) < 0.02f );
    check_bool( "dawn and dusk keys differ", sunrise.horizon != sunset.horizon );

    // sky_light_tint: hue only (luminance ~1), warm at sunrise, cool at
    // midnight, weather pulls it neutral, weatherless dims are white.
    {
        const float ntl = 0.2126f * noon.sky_light_tint.r + 0.7152f * noon.sky_light_tint.g + 0.0722f * noon.sky_light_tint.b;
        check_near( "noon tint luminance ~1", ntl, 1.0f, 0.02f );
        check_bool( "noon tint near-neutral",
                    fabsf( noon.sky_light_tint.r - 1.0f ) < 0.1f && fabsf( noon.sky_light_tint.g - 1.0f ) < 0.1f &&
                        fabsf( noon.sky_light_tint.b - 1.0f ) < 0.1f );
        check_bool( "sunrise tint warm", sunrise.sky_light_tint.r > sunrise.sky_light_tint.b + 0.15f );
        check_bool( "midnight tint cool", midnight.sky_light_tint.b > midnight.sky_light_tint.r + 0.1f );
        const SkyParams sunrise_oc = sky_resolve( 0, 0.0f, DIM_OVERWORLD, overcast );
        check_bool( "overcast tint less warm",
                    sunrise_oc.sky_light_tint.r - sunrise_oc.sky_light_tint.b <
                        sunrise.sky_light_tint.r - sunrise.sky_light_tint.b );
    }

    // Directional twilight: the warm horizon lives on the sun side; the
    // anti-sun side is dusky blue-violet. Day/night rows keep
    // horizon_away == horizon so noon and midnight stay azimuth-uniform.
    check_bool( "noon horizon_away == horizon", noon.horizon_away == noon.horizon );
    check_bool( "midnight horizon_away == horizon", midnight.horizon_away == midnight.horizon );
    check_bool( "sunrise warm side is warmer",
                sunrise.horizon.r - sunrise.horizon.b > sunrise.horizon_away.r - sunrise.horizon_away.b + 0.3f );
    check_bool( "dusk warm side is warmer",
                sunset.horizon.r - sunset.horizon.b > sunset.horizon_away.r - sunset.horizon_away.b + 0.3f );

    const SkyParams noon_oc = sky_resolve( DAY_LENGTH_TICKS / 4, 0.0f, DIM_OVERWORLD, overcast );
    check_bool( "overcast lowers sun_visibility", noon_oc.sun_visibility < noon.sun_visibility );
    const auto saturation = []( const glm::vec3 &c ) {
        const float mx = fmaxf( c.r, fmaxf( c.g, c.b ) );
        const float mn = fminf( c.r, fminf( c.g, c.b ) );
        return mx > 0.0f ? ( mx - mn ) / mx : 0.0f;
    };
    check_bool( "overcast fog_color less saturated", saturation( noon_oc.fog_color ) < saturation( noon.fog_color ) );
    check_bool( "overcast fog_color darker", noon_oc.fog_color.r + noon_oc.fog_color.g + noon_oc.fog_color.b <
                                               noon.fog_color.r + noon.fog_color.g + noon.fog_color.b );

    // Weatherless dims still resolve (they keep their own styles) but run
    // on CLEAR effects.
    WeatherState w_dummy;
    weather_set( w_dummy, WEATHER_OVERCAST, 1000 );
    const SkyParams nether = sky_resolve( DAY_LENGTH_TICKS / 4, 0.0f, DIM_NETHER, weather_effects( w_dummy, DIM_NETHER ) );
    check_bool( "nether style fog-void", nether.style == SKY_FOG_VOID );
    const SkyParams end = sky_resolve( DAY_LENGTH_TICKS / 4, 0.0f, DIM_END, weather_effects( w_dummy, DIM_END ) );
    check_bool( "end style noise", end.style == SKY_END_NOISE );
    check_bool( "nether tint is white", nether.sky_light_tint == glm::vec3( 1.0f ) );
    check_bool( "end tint is white", end.sky_light_tint == glm::vec3( 1.0f ) );

    // Lunar phase: 8-day cycle, midnight day 0 is full, day 4 is new, and
    // the quarter midnights are half-lit with opposite phases.
    {
        const long DAY = DAY_LENGTH_TICKS;
        const long midnight0 = DAY * 3 / 4;
        check_near( "day 0 midnight is full moon", sky_moon_phase( midnight0, 0.0f ), 0.5f, 1e-4f );
        check_near( "day 0 illumination ~1", sky_moon_illumination( sky_moon_phase( midnight0, 0.0f ) ), 1.0f, 1e-3f );
        check_near( "day 4 midnight is new moon", sky_moon_illumination( sky_moon_phase( 4 * DAY + midnight0, 0.0f ) ), 0.0f, 1e-3f );
        const float ph2 = sky_moon_phase( 2 * DAY + midnight0, 0.0f );
        const float ph6 = sky_moon_phase( 6 * DAY + midnight0, 0.0f );
        check_near( "day 2 quarter illumination ~0.5", sky_moon_illumination( ph2 ), 0.5f, 1e-3f );
        check_near( "day 6 quarter illumination ~0.5", sky_moon_illumination( ph6 ), 0.5f, 1e-3f );
        check_bool( "quarters are waxing vs waning", fabsf( ph2 - ph6 ) > 0.4f );
        // Continuous across ticks, including the 8-day wrap.
        check_near( "phase continuous across a tick",
                    sky_moon_phase( midnight0, 0.99f ), sky_moon_phase( midnight0 + 1, 0.0f ), 1e-4f );
        check_near( "phase continuous across the 8-day wrap",
                    sky_moon_phase( 8 * DAY - 1, 0.99f ), sky_moon_phase( 8 * DAY, 0.0f ), 1e-4f );
        // Negative and very large clocks stay finite and in [0,1).
        const float ph_neg = sky_moon_phase( -DAY, 0.0f );
        check_bool( "negative clock phase in [0,1)", ph_neg >= 0.0f && ph_neg < 1.0f );
        const long far_t = 1000 * 8 * DAY + midnight0;
        check_near( "far-future phase equals day 0", sky_moon_phase( far_t, 0.0f ),
                    sky_moon_phase( midnight0, 0.0f ), 1e-4f );
        // SkyParams carries the resolved pair.
        check_near( "SkyParams moon_phase at day-0 midnight", midnight.moon_phase, 0.5f, 1e-4f );
        check_near( "SkyParams moon_illumination at day-0 midnight", midnight.moon_illumination, 1.0f, 1e-3f );
    }

    // star_limit: faintest magnitude drawn — 0 by day, ~1 at full
    // darkness, washed out by a full moon, graded through twilight so dim
    // stars come in late at dusk and leave early before sunrise.
    {
        const long DAY = DAY_LENGTH_TICKS;
        // Solve world_time for a time-of-day height: sun_height = sin(a);
        // dusk is the falling side of midnight, dawn the rising side.
        const auto t_for_sun_y = []( const float sy, const bool dusk_side ) {
            const float a = asinf( glm::clamp( sy, -1.0f, 1.0f ) );
            const float ang = dusk_side ? glm::pi<float>( ) - a : 2.0f * glm::pi<float>( ) + a;
            return static_cast<long>( ang / ( 2.0f * glm::pi<float>( ) ) * static_cast<float>( DAY_LENGTH_TICKS ) );
        };
        const SkyParams midnight_new = sky_resolve( 4 * DAY + DAY * 3 / 4, 0.0f, DIM_OVERWORLD, clear );
        check_near( "day-4 midnight is new moon", midnight_new.moon_illumination, 0.0f, 1e-3f );
        check_bool( "noon star_limit <= 0", noon.star_limit <= 0.0f );
        const SkyParams dusk = sky_resolve( 4 * DAY + t_for_sun_y( -0.1f, true ), 0.0f, DIM_OVERWORLD, clear );
        check_bool( "dusk limit below midnight limit", dusk.star_limit < midnight_new.star_limit );
        // End of civil twilight (~-6°): only the brightest stars (fraction
        // visible is limit^2.5 for m = pow(u, 0.4)).
        const SkyParams civil = sky_resolve( 4 * DAY + t_for_sun_y( -0.15f, true ), 0.0f, DIM_OVERWORLD, clear );
        check_bool( "civil-twilight limit shows only bright stars", civil.star_limit < 0.25f );
        const SkyParams nautical = sky_resolve( 4 * DAY + t_for_sun_y( -0.30f, true ), 0.0f, DIM_OVERWORLD, clear );
        check_bool( "nautical-twilight limit still sparse", nautical.star_limit < 0.2f );
        const SkyParams astro = sky_resolve( 4 * DAY + t_for_sun_y( -0.65f, true ), 0.0f, DIM_OVERWORLD, clear );
        check_bool( "full night shows the full field", astro.star_limit > 0.95f );
        check_bool( "full-moon limit below new-moon limit", midnight.star_limit < midnight_new.star_limit );
        check_bool( "full moon hides the red/orange band", midnight.star_limit < 0.7f );
        const SkyParams dawn = sky_resolve( 4 * DAY + t_for_sun_y( -0.1f, false ), 0.0f, DIM_OVERWORLD, clear );
        check_near( "pre-dawn limit mirrors dusk", dawn.star_limit, dusk.star_limit, 0.05f );
        const SkyParams midnight_oc = sky_resolve( 4 * DAY + DAY * 3 / 4, 0.0f, DIM_OVERWORLD, overcast );
        check_near( "overcast star_alpha ~0", midnight_oc.star_alpha, 0.0f, 1e-4f );
    }

    // Moon path: exactly opposite the sun on the same 45° equator track —
    // midnight transits due south at 45°, rises due east at sunset, sets
    // due west at sunrise, at every phase.
    {
        const long DAY = DAY_LENGTH_TICKS;
        const long midn = DAY * 3 / 4;
        for ( const long t : { midn, 2 * DAY + midn, 4 * DAY + midn, 6 * DAY + midn,
                               2 * DAY + DAY / 2, 0L } ) {
            const SkyParams s = sky_resolve( t, 0.0f, DIM_OVERWORLD, clear );
            check_near( "moon always opposite the sun", glm::length( s.moon_dir + s.sun_dir ), 0.0f, 1e-5f );
        }
        const SkyParams m_full = sky_resolve( midn, 0.0f, DIM_OVERWORLD, clear );
        check_near( "midnight moon elevation ~45", m_full.moon_dir.y, sinf( glm::radians( 45.0f ) ), 0.01f );
        check_bool( "midnight moon transits south", m_full.moon_dir.z > 0.0f );
        const SkyParams sunset_q = sky_resolve( 2 * DAY + DAY / 2, 0.0f, DIM_OVERWORLD, clear );
        check_bool( "sunset moon rises due east",
                    sunset_q.moon_dir.x > 0.99f && fabsf( sunset_q.moon_dir.y ) < 0.02f );
    }

    // Star frame: orthonormal rotating axes plus a fixed pole; the moon
    // sits at the fixed frame coordinate (1, 0, 0) — locked to the stars.
    {
        const long DAY = DAY_LENGTH_TICKS;
        const glm::vec3 pole0 = sky_resolve( 0, 0.0f, DIM_OVERWORLD, clear ).sky_pole;
        for ( const long t : { 0L, DAY / 8, DAY / 2, DAY * 3 / 4, 3 * DAY + DAY / 3 } ) {
            const SkyParams s = sky_resolve( t, 0.0f, DIM_OVERWORLD, clear );
            check_near( "star axis x unit", glm::length( s.star_axis_x ), 1.0f, 1e-4f );
            check_near( "star axis y unit", glm::length( s.star_axis_y ), 1.0f, 1e-4f );
            check_near( "star axes orthonormal", glm::dot( s.star_axis_x, s.star_axis_y ), 0.0f, 1e-4f );
            check_near( "star axis x perpendicular to pole", glm::dot( s.star_axis_x, s.sky_pole ), 0.0f, 1e-4f );
            check_near( "star axis y perpendicular to pole", glm::dot( s.star_axis_y, s.sky_pole ), 0.0f, 1e-4f );
            check_near( "pole constant over time", glm::length( s.sky_pole - pole0 ), 0.0f, 1e-6f );
            const glm::vec3 moon_q( glm::dot( s.moon_dir, s.star_axis_x ),
                                    glm::dot( s.moon_dir, s.star_axis_y ),
                                    glm::dot( s.moon_dir, s.sky_pole ) );
            check_near( "moon star-frame == (1,0,0)", glm::length( moon_q - glm::vec3( 1.0f, 0.0f, 0.0f ) ), 0.0f, 1e-4f );
            // The sun rides the same frame on the equator at the opposite
            // hour angle: frame coordinate (-1, 0, 0).
            check_near( "sun on the celestial equator", glm::dot( s.sun_dir, s.sky_pole ), 0.0f, 1e-4f );
        }
    }

    // sun_height parity: the day/night timing input is sin(day angle),
    // not the geometric elevation — every consumer keys on it, so
    // star_alpha/star_limit are unchanged from the pre-tilt behaviour
    // (which keyed on the old ~sin(ang) sun_dir.y).
    {
        const long DAY = DAY_LENGTH_TICKS;
        for ( const long t : { 0L, DAY / 4, DAY / 2, DAY * 3 / 4, DAY * 3 / 10, DAY * 7 / 10 } ) {
            const SkyParams s = sky_resolve( t, 0.0f, DIM_OVERWORLD, clear );
            const float frac = static_cast<float>( t % DAY ) / static_cast<float>( DAY );
            check_near( "sun_height == sin(day angle)", s.sun_height, sinf( 2.0f * glm::pi<float>( ) * frac ), 1e-4f );
            check_near( "star_alpha keyed on sun_height", s.star_alpha,
                        1.0f - glm::smoothstep( -0.02f, 0.06f, s.sun_height ), 1e-4f );
            check_near( "star_limit keyed on sun_height", s.star_limit,
                        sky_star_limit( s.sun_height, s.moon_illumination, s.moon_dir.y ), 1e-4f );
        }
    }

    // render_daylight: weather scales the factor; the night floor survives.
    const float dl_clear = render_daylight( DAY_LENGTH_TICKS / 4, 0.2f, clear );
    const float dl_oc = render_daylight( DAY_LENGTH_TICKS / 4, 0.2f, overcast );
    check_bool( "overcast daylight dimmer", dl_oc < dl_clear );
    check_near( "night floor", render_daylight( DAY_LENGTH_TICKS * 3 / 4, 0.2f, clear ), 0.2f, 1e-4f );

    pr_test( "Sky cloud offsets" );
    {
        check_bool( "sky_resolve cloud_wind follows weather wind",
                    sky_resolve( 1000, 0.0f, DIM_OVERWORLD, clear ).cloud_wind == clear.wind &&
                        sky_resolve( 1000, 0.0f, DIM_OVERWORLD, profile_effects( WEATHER_RAIN ) ).cloud_wind ==
                            profile_effects( WEATHER_RAIN ).wind );
        check_bool( "sky_resolve cloud_storm follows weather thunder",
                    sky_resolve( 1000, 0.0f, DIM_OVERWORLD, profile_effects( WEATHER_RAIN ) ).cloud_storm == 0.0f &&
                        sky_resolve( 1000, 0.0f, DIM_OVERWORLD, profile_effects( WEATHER_THUNDERSTORM ) ).cloud_storm == 1.0f );
        // Offsets are fract()ed tiles: compare by the short way around.
        const auto wrap_d = [ ]( const glm::vec2 a, const glm::vec2 b ) {
            glm::vec2 d = a - b;
            d -= glm::floor( d + 0.5f );
            return d;
        };
        const auto layers = [ ]( const SkyCloudOffsets &o, glm::vec2 *out ) {
            out[ 0 ] = o.calm_base;
            out[ 1 ] = o.calm_detail;
            out[ 2 ] = o.calm_bank;
            out[ 3 ] = o.storm_base;
            out[ 4 ] = o.storm_detail;
            out[ 5 ] = o.storm_bank;
        };
        const long P = SKY_CLOUD_PERIOD_TICKS;
        {
            glm::vec2 a[ 6 ], b[ 6 ];
            layers( sky_cloud_offsets( 123456, 0.25f ), a );
            layers( sky_cloud_offsets( 123456, 0.25f ), b );
            bool same = true;
            for ( int i = 0; i < 6; i++ ) {
                same &= a[ i ] == b[ i ];
            }
            check_bool( "cloud offsets are a pure function", same );
        }
        {
            // One period later is the same sky (integer drift per period).
            glm::vec2 a[ 6 ], b[ 6 ];
            float worst = 0.0f;
            for ( long t = 0; t < P; t += P / 37 ) {
                layers( sky_cloud_offsets( t, 0.5f ), a );
                layers( sky_cloud_offsets( t + 3 * P, 0.5f ), b );
                for ( int i = 0; i < 6; i++ ) {
                    worst = glm::max( worst, glm::length( wrap_d( a[ i ], b[ i ] ) ) );
                }
            }
            check_near( "cloud offsets periodic over the cycle", worst, 0.0f, 1e-4f );
        }
        {
            // Continuity: no tick-to-tick jump anywhere, including across
            // the period wrap and at a large real-world clock.
            const long starts[] = { 0, P / 3, P - 50, 24541920 - 50, 7 * P - 50, -50 };
            float worst = 0.0f;
            glm::vec2 prev[ 6 ], cur[ 6 ];
            for ( const long s0 : starts ) {
                layers( sky_cloud_offsets( s0, 0.0f ), prev );
                for ( long t = s0 + 1; t < s0 + 100; t++ ) {
                    layers( sky_cloud_offsets( t, 0.0f ), cur );
                    for ( int i = 0; i < 6; i++ ) {
                        worst = glm::max( worst, glm::length( wrap_d( cur[ i ], prev[ i ] ) ) );
                        prev[ i ] = cur[ i ];
                    }
                }
            }
            // Fastest layer (storm detail) peaks around 37 tiles/day.
            check_bool( "cloud offsets continuous tick to tick", worst < 1e-3f );
        }
        {
            // Wind veers but never reverses: every step moves forward along
            // the layer's mean heading; storm sets outpace calm ones.
            glm::vec2 a[ 6 ], b[ 6 ], total[ 6 ] = { };
            const long step = P / 2000;
            // Mean heading = net displacement over a period (sum of steps).
            for ( long t = 0; t < P; t += step ) {
                layers( sky_cloud_offsets( t, 0.0f ), a );
                layers( sky_cloud_offsets( t + step, 0.0f ), b );
                for ( int i = 0; i < 6; i++ ) {
                    total[ i ] += wrap_d( b[ i ], a[ i ] );
                }
            }
            bool forward = true;
            for ( long t = 0; t < P; t += step ) {
                layers( sky_cloud_offsets( t, 0.0f ), a );
                layers( sky_cloud_offsets( t + step, 0.0f ), b );
                for ( int i = 0; i < 6; i++ ) {
                    forward &= glm::dot( wrap_d( b[ i ], a[ i ] ), total[ i ] ) > 0.0f;
                }
            }
            check_bool( "cloud layers never reverse", forward );
            // Rigid decks: detail/bank drift, mapped back to base tiles,
            // stays within ~0.5 base tiles/day of the base (slow morph).
            const float days = static_cast<float>( P ) / DAY_LENGTH_TICKS;
            const float rel_detail = glm::length( total[ 1 ] / 1.5f - total[ 0 ] ) / days;
            const float rel_bank = glm::length( total[ 2 ] / 0.1f - total[ 0 ] ) / days;
            const float rel_detail_s = glm::length( total[ 4 ] / 1.5f - total[ 3 ] ) / days;
            const float rel_bank_s = glm::length( total[ 5 ] / 0.1f - total[ 3 ] ) / days;
            check_bool( "cloud layers drift together (slow morph)",
                        rel_detail < 0.5f && rel_bank < 0.6f && rel_detail_s < 0.5f && rel_bank_s < 0.9f );
            check_bool( "storm clouds outpace calm",
                        glm::length( total[ 3 ] ) > 2.5f * glm::length( total[ 0 ] ) &&
                            glm::length( total[ 4 ] ) > 2.5f * glm::length( total[ 1 ] ) &&
                            glm::length( total[ 5 ] ) > 2.5f * glm::length( total[ 2 ] ) );
        }
    }
    return check_failures;
}
