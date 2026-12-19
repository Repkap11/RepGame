// vr projection / brightness / angle-wrap / teleport-parse tests —
// split out of rep_tests.cpp.
#include "test_util.hpp"
#include "common/utils/angles.hpp"
#include "common/harness/run_policy.hpp"
#include "common/world_draw_quality.hpp"

// A symmetric ±45° horizontal/vertical FOV through the off-axis OpenXR
// projection helper must equal glm::perspective(90°, 1, n, f).
int test_vr_projection( ) {
    const float n = 0.1f, f = 1000.0f;
    const float half = glm::radians( 45.0f );
    const glm::mat4 got = RepGame::projection_from_fov( -half, half, half, -half, n, f );
    const glm::mat4 want = glm::perspective( glm::radians( 90.0f ), 1.0f, n, f );
    float worst = 0.0f;
    for ( int c = 0; c < 4; c++ ) {
        for ( int r = 0; r < 4; r++ ) {
            worst = glm::max( worst, fabsf( got[ c ][ r ] - want[ c ][ r ] ) );
        }
    }
    pr_test( "  %-55s worst=%g  %s", "symmetric fov == glm::perspective", worst, worst < 1e-5f ? "PASS" : "FAIL" );
    return worst < 1e-5f ? 0 : 1;
}

// Pause-menu stepper for the night/cave brightness values: snaps to the
// nearest entry of the non-linear brightness_step table (off-grid inputs
// snap first) and clamps at the table ends. Also covers
// cave_ratio_from_saved's player.dat migration.
int test_brightness_step( ) {
    int failures = 0;
    auto check_near = [ & ]( const char *name, float actual, float expected ) {
        const bool ok = fabsf( actual - expected ) <= 1e-6f;
        pr_test( "  %-55s value=%-9.4f expected=%-9.4f  %s", name, actual, expected, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };
    check_near( "brightness_step: 5% +1 -> 7%", brightness_step( 0.05f, 1 ), 0.07f );
    check_near( "brightness_step: 5% -1 -> 4%", brightness_step( 0.05f, -1 ), 0.04f );
    check_near( "brightness_step: 0% -1 clamps at 0%", brightness_step( 0.0f, -1 ), 0.0f );
    check_near( "brightness_step: 100% +1 clamps at 100%", brightness_step( 1.0f, 1 ), 1.0f );
    check_near( "brightness_step: 10% -1 -> 7%", brightness_step( 0.10f, -1 ), 0.07f );
    check_near( "brightness_step: off-grid 6.5% +1 -> 10%", brightness_step( 0.065f, 1 ), 0.10f );
    check_near( "brightness_step: off-grid 5.5% -1 -> 4%", brightness_step( 0.055f, -1 ), 0.04f );
    check_near( "brightness_step: off-grid 33% +1 -> 40%", brightness_step( 0.33f, 1 ), 0.40f );
    check_near( "cave_ratio_from_saved: saved ratio wins", cave_ratio_from_saved( 0.6f, 0.3f, 0.2f ), 0.6f );
    check_near( "cave_ratio_from_saved: migrate 0.05/0.10 -> 0.5", cave_ratio_from_saved( -1.0f, 0.05f, 0.10f ), 0.5f );
    check_near( "cave_ratio_from_saved: min > night clamps to 1", cave_ratio_from_saved( -1.0f, 0.5f, 0.2f ), 1.0f );
    check_near( "cave_ratio_from_saved: night 0 -> default", cave_ratio_from_saved( -1.0f, 0.05f, 0.0f ), CAVE_RATIO_DEFAULT );
    check_near( "cave_ratio_from_saved: both absent -> default", cave_ratio_from_saved( -1.0f, -1.0f, 0.2f ), CAVE_RATIO_DEFAULT );
    return failures;
}

// Draw-quality stepping wraps in both directions within the platform's
// supported quality count (framebuffer-less platforms expose LOW only).
int test_world_draw_quality_step( ) {
    int failures = 0;
    auto check = [ & ]( const char *name, WorldDrawQuality actual, WorldDrawQuality expected ) {
        const bool ok = actual == expected;
        pr_test( "  %-55s value=%-9d expected=%-9d  %s", name, static_cast<int>( actual ), static_cast<int>( expected ), ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };
    const WorldDrawQuality last_supported = static_cast<WorldDrawQuality>( WORLD_DRAW_QUALITY_COUNT - 1 );
    const WorldDrawQuality after_low = WORLD_DRAW_QUALITY_COUNT > 1 ? WorldDrawQuality::MEDIUM : WorldDrawQuality::LOW;
    check( "draw quality: LOW +1", world_draw_quality_step( WorldDrawQuality::LOW, 1 ), after_low );
    check( "draw quality: LOW -1 wraps", world_draw_quality_step( WorldDrawQuality::LOW, -1 ), last_supported );
    check( "draw quality: last +1 wraps", world_draw_quality_step( last_supported, 1 ), WorldDrawQuality::LOW );
    check( "draw quality: large negative wraps", world_draw_quality_step( WorldDrawQuality::LOW, -WORLD_DRAW_QUALITY_COUNT ), WorldDrawQuality::LOW );
    return failures;
}

// wrap_degrees_360 lands in [0,360) at the boundaries; wrap_degrees_180 lands
// in [-180,180] (shortest-path deltas).
int test_angle_wrap( ) {
    int failures = 0;
    auto check_near = [ & ]( const char *name, float actual, float expected ) {
        const bool ok = fabsf( actual - expected ) <= 1e-6f;
        pr_test( "  %-55s value=%-9.4f expected=%-9.4f  %s", name, actual, expected, ok ? "PASS" : "FAIL" );
        if ( !ok ) {
            failures++;
        }
    };
    check_near( "wrap360: 0", wrap_degrees_360( 0.0f ), 0.0f );
    check_near( "wrap360: 360 -> 0", wrap_degrees_360( 360.0f ), 0.0f );
    check_near( "wrap360: -0.5 -> 359.5", wrap_degrees_360( -0.5f ), 359.5f );
    check_near( "wrap360: 719.5 -> 359.5", wrap_degrees_360( 719.5f ), 359.5f );
    check_near( "wrap360: -540 -> 180", wrap_degrees_360( -540.0f ), 180.0f );
    check_near( "wrap180: 0", wrap_degrees_180( 0.0f ), 0.0f );
    check_near( "wrap180: 180", wrap_degrees_180( 180.0f ), 180.0f );
    check_near( "wrap180: -180", wrap_degrees_180( -180.0f ), -180.0f );
    check_near( "wrap180: 540 -> 180", wrap_degrees_180( 540.0f ), 180.0f );
    check_near( "wrap180: -540 -> -180", wrap_degrees_180( -540.0f ), -180.0f );
    check_near( "wrap180: 719.5 -> -0.5", wrap_degrees_180( 719.5f ), -0.5f );
    return failures;
}

// REPGAME_TELEPORT spec parsing: >=4 fields valid; spin/pitch/sprint default
// to 0, walk defaults to 1 (also for missing/invalid specs).
int test_teleport_parse( ) {
    int failures = 0;
    auto check = [ & ]( const char *name, bool cond ) {
        pr_test( "  %-55s %s", name, cond ? "PASS" : "FAIL" );
        if ( !cond ) {
            failures++;
        }
    };
    TeleportSpec tp = parse_teleport( "1,2,3,4" );
    check( "4 fields: valid", tp.valid && tp.pos == glm::dvec3( 1, 2, 3 ) && tp.angle == 4.0f );
    check( "4 fields: defaults", tp.spin == 0.0f && tp.pitch == 0.0f && !tp.sprint && tp.walk == 1 );
    tp = parse_teleport( "1,2,3,4,1,0.5" );
    check( "6 fields: sprint + spin", tp.valid && tp.sprint && tp.spin == 0.5f && tp.pitch == 0.0f && tp.walk == 1 );
    tp = parse_teleport( "1,2,3,4,0,0.5,-10" );
    check( "7 fields: pitch, walk default", tp.valid && tp.pitch == -10.0f && tp.walk == 1 );
    tp = parse_teleport( "0.5,80,0.5,45,1,0.5,-10,0" );
    check( "8 fields: walk=0", tp.valid && tp.walk == 0 && tp.pos == glm::dvec3( 0.5, 80, 0.5 ) && tp.angle == 45.0f );
    tp = parse_teleport( "1,2,3" );
    check( "3 fields: invalid, walk still 1", !tp.valid && tp.walk == 1 );
    tp = parse_teleport( nullptr );
    check( "nullptr: invalid, walk still 1", !tp.valid && tp.walk == 1 );
    return failures;
}

