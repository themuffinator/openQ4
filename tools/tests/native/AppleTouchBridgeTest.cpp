// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
// Native tests for Apple mobile touch/gyro/HUD coordinate helpers.

#include "src/sys/macos/AppleTouchBridge.h"

#include <cmath>
#include <cstdio>
#include <limits>

using namespace openq4::apple;

static int g_failures = 0;

static bool Near( float a, float b, float eps = 1e-4f ) {
	return std::fabs( a - b ) <= eps;
}

#define CHECK( cond )                                                                 \
	do {                                                                              \
		if ( !( cond ) ) {                                                            \
			std::fprintf( stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #cond ); \
			++g_failures;                                                             \
		}                                                                             \
	} while ( 0 )

static void TestFloatingStick() {
	// Zero movement -> neutral axes.
	const TouchStickAxes center = ComputeFloatingStick( 100.0f, 200.0f, 100.0f, 200.0f, 60.0f );
	CHECK( Near( center.side, 0.0f ) );
	CHECK( Near( center.forward, 0.0f ) );

	// Dragging straight up (-Y in UIKit) -> full forward (+1).
	const TouchStickAxes fwd = ComputeFloatingStick( 100.0f, 200.0f, 100.0f, 140.0f, 60.0f );
	CHECK( Near( fwd.side, 0.0f ) );
	CHECK( Near( fwd.forward, 1.0f ) );

	// Dragging past max radius clamps onto the unit circle.
	const TouchStickAxes diag = ComputeFloatingStick( 100.0f, 200.0f, 220.0f, 80.0f, 60.0f );
	CHECK( Near( diag.side, 0.70710678f, 1e-3f ) );
	CHECK( Near( diag.forward, 0.70710678f, 1e-3f ) );

	// Optional deadzone suppresses micro-jitter and remaps remainder smoothly.
	const TouchStickAxes insideDz = ComputeFloatingStick( 100.0f, 100.0f, 105.0f, 100.0f, 100.0f, 0.1f );
	CHECK( Near( insideDz.side, 0.0f ) );
	const TouchStickAxes halfOut = ComputeFloatingStick( 100.0f, 100.0f, 155.0f, 100.0f, 100.0f, 0.1f );
	CHECK( Near( halfOut.side, 0.5f, 1e-3f ) );

	// NaN / invalid radius returns zero.
	const float nanVal = std::numeric_limits<float>::quiet_NaN();
	const TouchStickAxes bad = ComputeFloatingStick( nanVal, 0.0f, 10.0f, 10.0f, 60.0f );
	CHECK( Near( bad.side, 0.0f ) && Near( bad.forward, 0.0f ) );
	const TouchStickAxes zeroRad = ComputeFloatingStick( 0.0f, 0.0f, 10.0f, 10.0f, 0.0f );
	CHECK( Near( zeroRad.side, 0.0f ) && Near( zeroRad.forward, 0.0f ) );
}

static void TestTouchLook() {
	// Dragging right (+100 pt) at 45 deg/100pt turns right (-45 yaw in Quake).
	const LookAnglesDelta rightDrag = ComputeTouchLookDegrees( 100.0f, 50.0f, 45.0f, false );
	CHECK( Near( rightDrag.yawDegrees, -45.0f ) );
	CHECK( Near( rightDrag.pitchDegrees, 22.5f ) );

	// Invert Y flips pitch only.
	const LookAnglesDelta invDrag = ComputeTouchLookDegrees( 100.0f, 50.0f, 45.0f, true );
	CHECK( Near( invDrag.yawDegrees, -45.0f ) );
	CHECK( Near( invDrag.pitchDegrees, -22.5f ) );

	// Huge swipe clamps safely.
	const LookAnglesDelta clampDrag = ComputeTouchLookDegrees( 5000.0f, 5000.0f, 90.0f, false );
	CHECK( Near( clampDrag.yawDegrees, -180.0f ) );
	CHECK( Near( clampDrag.pitchDegrees, 89.0f ) );
}

static void TestGyroLook() {
	// Motion below deadzone produces zero output.
	const LookAnglesDelta quiet = ComputeGyroLookDegrees( 0.01f, 0.01f, 0.016f, 1.0f, 2.0f, false );
	CHECK( Near( quiet.yawDegrees, 0.0f ) && Near( quiet.pitchDegrees, 0.0f ) );

	// 1 rad/s (~57.2958 deg/s) for 0.1s with 0 deadzone and sensitivity 1.0 -> ~5.7296 deg.
	const LookAnglesDelta turn = ComputeGyroLookDegrees( 1.0f, 0.0f, 0.1f, 1.0f, 0.0f, false );
	CHECK( Near( turn.yawDegrees, 5.729578f, 1e-3f ) );
	CHECK( Near( turn.pitchDegrees, 0.0f ) );

	// Large dt spike is clamped to 0.1s so wake-from-background never spins camera.
	const LookAnglesDelta dtClamped = ComputeGyroLookDegrees( 1.0f, 0.0f, 5.0f, 1.0f, 0.0f, false );
	CHECK( Near( dtClamped.yawDegrees, turn.yawDegrees, 1e-3f ) );

	// Invert Y reverses pitch only.
	const LookAnglesDelta pitchNorm = ComputeGyroLookDegrees( 0.0f, 1.0f, 0.05f, 1.0f, 0.0f, false );
	const LookAnglesDelta pitchInv = ComputeGyroLookDegrees( 0.0f, 1.0f, 0.05f, 1.0f, 0.0f, true );
	CHECK( Near( pitchNorm.pitchDegrees, -pitchInv.pitchDegrees, 1e-4f ) );
}

static void TestScreenTapNDC() {
	// Center of screen must reproduce crosshair (0, 0) exactly.
	const ScreenTapNDC center = ViewPointToScreenTapNDC( 422.0f, 195.0f, 844.0f, 390.0f );
	CHECK( Near( center.x, 0.0f ) );
	CHECK( Near( center.y, 0.0f ) );

	// Top-left -> (-1, +1), bottom-right -> (+1, -1).
	const ScreenTapNDC tl = ViewPointToScreenTapNDC( 0.0f, 0.0f, 844.0f, 390.0f );
	CHECK( Near( tl.x, -1.0f ) && Near( tl.y, 1.0f ) );
	const ScreenTapNDC br = ViewPointToScreenTapNDC( 844.0f, 390.0f, 844.0f, 390.0f );
	CHECK( Near( br.x, 1.0f ) && Near( br.y, -1.0f ) );

	// Out-of-bounds tap clamps cleanly.
	const ScreenTapNDC oob = ViewPointToScreenTapNDC( -50.0f, 999.0f, 844.0f, 390.0f );
	CHECK( Near( oob.x, -1.0f ) && Near( oob.y, -1.0f ) );
}

static void TestTouchHudInsets() {
	// Landscape: chrome at 54 pt below top beats 0 pt top safe area; no portrait thumb deck.
	const TouchHudInsets landscape = ComputeTouchHudInsets( 0.0f, 54.0f, 21.0f, 0.0f, 390.0f );
	CHECK( Near( landscape.topWindowPoints, 54.0f ) );
	CHECK( Near( landscape.bottomEdgeWindowPoints, 0.0f ) );

	// Portrait with thumb deck at y=600 on 844 pt screen keeps bottom readouts above 600.
	const TouchHudInsets portrait = ComputeTouchHudInsets( 59.0f, 44.0f, 34.0f, 600.0f, 844.0f );
	CHECK( Near( portrait.topWindowPoints, 59.0f ) );
	CHECK( Near( portrait.bottomEdgeWindowPoints, 600.0f ) );

	// Top inset is clamped to 40% of view height against pathological inputs.
	const TouchHudInsets clamped = ComputeTouchHudInsets( 300.0f, 350.0f, 0.0f, 0.0f, 400.0f );
	CHECK( Near( clamped.topWindowPoints, 160.0f ) );
}

int main() {
	TestFloatingStick();
	TestTouchLook();
	TestGyroLook();
	TestScreenTapNDC();
	TestTouchHudInsets();

	if ( g_failures != 0 ) {
		std::fprintf( stderr, "AppleTouchBridgeTest FAILED (%d failure(s))\n", g_failures );
		return 1;
	}
	std::printf( "AppleTouchBridgeTest PASS\n" );
	return 0;
}
