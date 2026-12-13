// Copyright (C) 2026 DarkMatter Productions
//

#include "src/renderer/ShadowMapAdaptiveCore.h"

#include <cmath>
#include <cstdio>

static int g_failures = 0;

static void Expect( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", msg );
		++g_failures;
	}
}

static void TestOffModeIdentity( void ) {
	const shadowMapAdaptiveConfig_t cfg = ShadowMapAdaptive_DefaultConfig( false, false, 512, 128, 12, 0.0f, 0.75f );
	shadowMapAdaptiveLightInput_t tinyFar = { 64.0f, 2048.0f, 1984.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeIdealSize( tinyFar, cfg ) == 512,
		"off mode preserves exact uniform maxSize for tiny far point light" );
	Expect( ShadowMapAdaptive_ComputeDistanceFade( tinyFar, cfg ) == 0.0f,
		"off mode distance fade is strictly 0.0" );
}

static void TestRadiusAndCoverageTiers( void ) {
	const shadowMapAdaptiveConfig_t cfg = ShadowMapAdaptive_DefaultConfig( true, false, 512, 128, 12, 0.0f, 0.75f );

	// Dominant light (sun / flashlight) stays full-res at any distance.
	shadowMapAdaptiveLightInput_t sun = { 128.0f, 4096.0f, 3968.0f, true, false };
	Expect( ShadowMapAdaptive_ComputeIdealSize( sun, cfg ) == 512,
		"dominant light stays at full maxSize" );

	// Large near hall light stays full-res.
	shadowMapAdaptiveLightInput_t nearHall = { 420.0f, 260.0f, 0.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeIdealSize( nearHall, cfg ) == 512,
		"near large hall light keeps full 512 resolution" );

	// Small wall sconce at medium distance steps down to match world texel density.
	shadowMapAdaptiveLightInput_t smallSconce = { 96.0f, 400.0f, 304.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeIdealSize( smallSconce, cfg ) == 128,
		"small 96u wall sconce steps down to 128 for consistent world texel density" );

	// Same small sconce right next to camera gets +1 near-light sharpness boost.
	shadowMapAdaptiveLightInput_t veryNearSconce = { 96.0f, 110.0f, 14.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeIdealSize( veryNearSconce, cfg ) == 256,
		"very near small sconce boosts one tier to preserve close-up sharpness" );

	// Large far hall light steps down cleanly with distance/angular coverage.
	shadowMapAdaptiveLightInput_t midHall = { 420.0f, 1100.0f, 680.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeIdealSize( midHall, cfg ) == 256,
		"mid-distance large light steps down to 256" );

	shadowMapAdaptiveLightInput_t farHall = { 420.0f, 3200.0f, 2780.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeIdealSize( farHall, cfg ) == 128,
		"far large light steps down to 128" );
}

static void TestHysteresisNoThrash( void ) {
	const shadowMapAdaptiveConfig_t cfg = ShadowMapAdaptive_DefaultConfig( true, false, 512, 128, 10, 0.0f, 0.75f );
	shadowMapAdaptiveHysteresisEntry_t state = {};

	// Start at 512.
	int s = ShadowMapAdaptive_ApplyHysteresis( state, 512, 0.80f, 100.0f, 1, cfg );
	Expect( s == 512, "initial tier commits immediately" );

	// Oscillate back and forth across boundary every 3 frames (< hysteresisFrames=10): zero transitions!
	int changes = 0;
	int prev = s;
	for ( int f = 2; f <= 100; ++f ) {
		const bool wantLow = ( ( f / 3 ) % 2 ) == 0;
		const int next = ShadowMapAdaptive_ApplyHysteresis(
			state, wantLow ? 256 : 512, wantLow ? 0.52f : 0.70f, wantLow ? 340.0f : 260.0f, f, cfg );
		if ( next != prev ) {
			++changes;
			prev = next;
		}
	}
	Expect( changes == 0, "oscillating across tier boundary causes zero cache thrash" );

	// Sustained move far away for >= 10 frames past cooldown transitions cleanly to 256.
	int finalSize = 512;
	for ( int f = 101; f <= 120; ++f ) {
		finalSize = ShadowMapAdaptive_ApplyHysteresis( state, 256, 0.40f, 600.0f, f, cfg );
	}
	Expect( finalSize == 256, "sustained move far away transitions cleanly to 256" );

	// Immediate bounce back during cooldown does NOT flip back to 512.
	const int duringCooldown = ShadowMapAdaptive_ApplyHysteresis( state, 512, 0.85f, 150.0f, 125, cfg );
	Expect( duringCooldown == 256, "direction-reversal cooldown holds 256 right after downgrade" );

	// Emergency teleport right inside the light upgrades immediately.
	const int teleportInside = ShadowMapAdaptive_ApplyHysteresis( state, 512, 4.0f, 0.0f, 126, cfg );
	Expect( teleportInside == 512, "stepping directly inside light volume upgrades immediately" );
}

static void TestDualWatermarkVramHysteresis( void ) {
	const shadowMapVramBudgetConfig_t cfg = ShadowMapVramBudget_DefaultConfig();
	shadowMapVramBudgetState_t state = {};
	const double budget = 1000.0 * 1048576.0;
	const double limit = 1000.0 * 1048576.0;
	const double cacheCfg = 512.0 * 1048576.0;

	// Below 80% occupancy -> 0 pressure.
	ShadowMapVramBudget_Update( state, 700.0 * 1048576.0, budget, limit, cacheCfg, cfg );
	Expect( state.pressureBias == 0.0f, "70% occupancy produces zero VRAM pressure" );
	Expect( std::fabs( state.effectiveCacheBudgetBytes - cacheCfg ) < 1.0,
		"70% occupancy keeps full configured cache budget" );

	// Spike to 85% occupancy (midway between 80% and 90%) -> pressure ramps toward 0.5.
	for ( int f = 0; f < 20; ++f ) {
		ShadowMapVramBudget_Update( state, 850.0 * 1048576.0, budget, limit, cacheCfg, cfg );
	}
	Expect( state.pressureBias > 0.45f && state.pressureBias < 0.55f,
		"85% occupancy ramps pressure smoothly to ~0.5" );

	// Spike to 95% occupancy -> ramps above 1.0 toward ~1.625.
	for ( int f = 0; f < 30; ++f ) {
		ShadowMapVramBudget_Update( state, 950.0 * 1048576.0, budget, limit, cacheCfg, cfg );
	}
	Expect( state.pressureBias > 1.4f && state.pressureBias <= 2.0f,
		"95% occupancy ramps pressure above 1.0" );
	const float peakPressure = state.pressureBias;

	// Drop to 76% (below 80%, but ABOVE 72% recovery watermark) -> pressure MUST hold!
	for ( int f = 0; f < 100; ++f ) {
		ShadowMapVramBudget_Update( state, 760.0 * 1048576.0, budget, limit, cacheCfg, cfg );
	}
	Expect( state.pressureBias == peakPressure,
		"occupancy in deadband (72%..80%) holds pressure without premature bounce-back" );

	// Drop to 65% (below 72% recovery watermark): holds for first 59 frames, then relaxes smoothly!
	for ( int f = 0; f < 55; ++f ) {
		ShadowMapVramBudget_Update( state, 650.0 * 1048576.0, budget, limit, cacheCfg, cfg );
	}
	Expect( state.pressureBias == peakPressure,
		"sustained headroom required before recovery begins" );
	for ( int f = 0; f < 60; ++f ) {
		ShadowMapVramBudget_Update( state, 650.0 * 1048576.0, budget, limit, cacheCfg, cfg );
	}
	Expect( state.pressureBias == 0.0f,
		"sustained headroom below recovery watermark relaxes pressure cleanly back to 0" );
}

static void TestExplicitLimitBudgetIsContinuous( void ) {
	const shadowMapVramBudgetConfig_t cfg = ShadowMapVramBudget_DefaultConfig();
	const double megs = 1048576.0;
	const double budget = 1000.0 * megs;
	const double cacheCfg = 512.0 * megs;

	// A limit at or above the cache size leaves the full cache without pressure,
	// and the first pressure step scales it by 0.5^bias instead of cutting it to
	// half the limit at once.
	shadowMapVramBudgetState_t wide = {};
	const double wideLimit = 768.0 * megs;
	ShadowMapVramBudget_Update( wide, 0.70 * wideLimit, budget, wideLimit, cacheCfg, cfg );
	Expect( wide.pressureBias == 0.0f && std::fabs( wide.effectiveCacheBudgetBytes - cacheCfg ) < 1.0,
		"limit above the cache size keeps the full cache budget without pressure" );
	ShadowMapVramBudget_Update( wide, 0.81 * wideLimit, budget, wideLimit, cacheCfg, cfg );
	const double scaled = cacheCfg * std::pow( 0.5, static_cast<double>( wide.pressureBias ) );
	Expect( wide.pressureBias > 0.0f && wide.pressureBias < 0.1f,
		"first step above the low watermark adds a little pressure" );
	Expect( std::fabs( wide.effectiveCacheBudgetBytes - scaled ) < 1.0 && wide.effectiveCacheBudgetBytes > wideLimit * 0.5,
		"first pressure step scales the cache budget smoothly instead of dropping to half the limit" );

	// A limit below the cache size keeps half of it, with or without pressure.
	shadowMapVramBudgetState_t narrow = {};
	const double narrowLimit = 400.0 * megs;
	ShadowMapVramBudget_Update( narrow, 0.70 * narrowLimit, budget, narrowLimit, cacheCfg, cfg );
	Expect( std::fabs( narrow.effectiveCacheBudgetBytes - narrowLimit * 0.5 ) < 1.0,
		"limit below the cache size gives half the limit without pressure" );
	ShadowMapVramBudget_Update( narrow, 0.81 * narrowLimit, budget, narrowLimit, cacheCfg, cfg );
	Expect( narrow.pressureBias > 0.0f && std::fabs( narrow.effectiveCacheBudgetBytes - narrowLimit * 0.5 ) < 1.0,
		"limit below the cache size keeps half the limit at the first pressure step" );
}

static void TestFarthestFirstPressureStepDown( void ) {
	shadowMapAdaptiveAssignItem_t items[5] = {
		{ 0, 512, 512, 100.0f, true },   // dominant: protected
		{ 1, 512, 512, 10.0f,  false },  // near non-dominant
		{ 2, 512, 512, 5.0f,   false },  // mid non-dominant
		{ 3, 512, 512, 2.0f,   false },  // far non-dominant
		{ 4, 512, 512, 0.5f,   false },  // farthest non-dominant
	};

	// At pressureBias = 0.5 -> farthest 50% (items 3 and 4) halve to 256; near/mid/dominant keep 512!
	ShadowMapAdaptive_ApplyPressureStepDown( items, 5, 0.5f, 128 );
	Expect( items[0].finalSize == 512 && items[1].finalSize == 512 && items[2].finalSize == 512,
		"0.5 pressure protects dominant and nearer lights at 512" );
	Expect( items[3].finalSize == 256 && items[4].finalSize == 256,
		"0.5 pressure steps down farthest 50% of non-dominant lights to 256" );

	// At pressureBias = 1.5 -> all non-dominant halve once, farthest 50% halve twice (128); dominant stays 512!
	ShadowMapAdaptive_ApplyPressureStepDown( items, 5, 1.5f, 128 );
	Expect( items[0].finalSize == 512, "1.5 pressure still protects dominant light at 512" );
	Expect( items[1].finalSize == 256 && items[2].finalSize == 256,
		"1.5 pressure halves nearer non-dominant lights once to 256" );
	Expect( items[3].finalSize == 128 && items[4].finalSize == 128,
		"1.5 pressure halves farthest non-dominant lights twice to 128" );
}

static void TestSmoothDistanceFade( void ) {
	const shadowMapAdaptiveConfig_t cfg = ShadowMapAdaptive_DefaultConfig( true, false, 512, 128, 12, 1.0f, 0.75f );

	shadowMapAdaptiveLightInput_t nearLight = { 200.0f, 300.0f, 100.0f, false, true };
	Expect( ShadowMapAdaptive_ComputeDistanceFade( nearLight, cfg ) == 0.0f,
		"near light never fades" );

	shadowMapAdaptiveLightInput_t dominantFar = { 64.0f, 5000.0f, 4936.0f, true, false };
	Expect( ShadowMapAdaptive_ComputeDistanceFade( dominantFar, cfg ) == 0.0f,
		"dominant light never fades" );

	shadowMapAdaptiveLightInput_t midFade = { 100.0f, 2222.0f, 2122.0f, false, true }; // coverage ~0.06
	const float fadeMid = ShadowMapAdaptive_ComputeDistanceFade( midFade, cfg );
	Expect( fadeMid > 0.1f && fadeMid < 0.9f,
		"tiny far light smoothly transitions between 0 and 1 in fade band" );

	shadowMapAdaptiveLightInput_t tinyBeyond = { 64.0f, 5000.0f, 4936.0f, false, true }; // coverage ~0.017
	Expect( ShadowMapAdaptive_ComputeDistanceFade( tinyBeyond, cfg ) == 1.0f,
		"sub-minimum-footprint light fades completely to 1.0" );
}

int main( void ) {
	TestOffModeIdentity();
	TestRadiusAndCoverageTiers();
	TestHysteresisNoThrash();
	TestDualWatermarkVramHysteresis();
	TestExplicitLimitBudgetIsContinuous();
	TestFarthestFirstPressureStepDown();
	TestSmoothDistanceFade();

	if ( g_failures != 0 ) {
		std::fprintf( stderr, "ShadowMapAdaptiveCoreTest: %d failure(s)\n", g_failures );
		return 1;
	}
	std::printf( "ShadowMapAdaptiveCoreTest: all checks passed\n" );
	return 0;
}
