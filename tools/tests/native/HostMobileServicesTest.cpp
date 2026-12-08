// Copyright (C) 2026 DarkMatter Productions

#include "src/framework/DiagnosticSafeArea.h"
#include "src/sys/HostMobileServices.h"

#include <cmath>
#include <cstdio>
#include <limits>

static int failures = 0;

static void Expect( bool condition, const char *name ) {
	if ( !condition ) {
		std::fprintf( stderr, "FAIL: %s\n", name );
		++failures;
	}
}

static bool Near( float a, float b, float eps = 0.05f ) {
	return std::fabs( a - b ) <= eps;
}

int main() {
	// 1. Desktop with zero safe-area insets: exact identity, zero shift.
	{
		const auto s = openq4::ComputeDiagnosticSafeArea(
			1920, 1080, 0, 0, 1920, 1080, 0, 0, 0, 0, false, false );
		Expect( !s.leftAligned && !s.compactFps, "desktop flags default off" );
		Expect( Near( s.left, 0.0f ) && Near( s.right, 0.0f ) && Near( s.top, 0.0f ) && Near( s.bottom, 0.0f ),
			"desktop zero safe area produces zero offsets" );
	}

	// 2. Android phone with top-right camera cutout in landscape, full-framebuffer UI viewport.
	{
		const auto s = openq4::ComputeDiagnosticSafeArea(
			2400, 1080, 0, 0, 2400, 1080, 0, 36, 120, 0, false, false );
		Expect( Near( s.right, 120.0f * 640.0f / 2400.0f ), "right cutout mapped to 640 space" );
		Expect( Near( s.top, 36.0f * 480.0f / 1080.0f ), "top bar mapped to 480 space" );
		Expect( Near( s.left, 0.0f ), "left stays zero" );
	}

	// 3. iPhone landscape with Dynamic Island on the left, full-framebuffer viewport + mobile top-left corner.
	{
		const auto s = openq4::ComputeDiagnosticSafeArea(
			2556, 1179, 0, 0, 2556, 1179, 186, 0, 0, 63, true, true );
		Expect( s.leftAligned && s.compactFps, "mobile flags set" );
		Expect( Near( s.left, 186.0f * 640.0f / 2556.0f + 6.4f ), "Dynamic Island left inset plus breathing margin" );
		Expect( Near( s.top, 2.88f ), "mobile top breathing margin" );
	}

	// 4. Already-inset UI viewport (r_guiSafeInsets / iOS D-085) must not double-count safe area.
	{
		const auto s = openq4::ComputeDiagnosticSafeArea(
			2556, 1179, 186, 0, 2370, 1116, 186, 0, 0, 63, true, true );
		Expect( Near( s.left, 6.4f ), "already-inset left viewport avoids double counting" );
		Expect( Near( s.bottom, 0.0f ), "already-inset bottom viewport avoids double counting" );
	}

	// 5. Partial absorption by UI viewport leaves only the unabsorbed remainder.
	{
		const auto s = openq4::ComputeDiagnosticSafeArea(
			2000, 1000, 50, 10, 1900, 980, 150, 30, 100, 0, false, false );
		// absorbedLeft=50 -> remLeft=100; absorbedRight=50 -> remRight=50; absorbedTop=10 -> remTop=20
		Expect( Near( s.left, 100.0f * 640.0f / 1900.0f ), "partial left remainder" );
		Expect( Near( s.right, 50.0f * 640.0f / 1900.0f ), "partial right remainder" );
		Expect( Near( s.top, 20.0f * 480.0f / 980.0f ), "partial top remainder" );
	}

	// 6. Degenerate dimensions and extreme safe area clamp safely.
	{
		const auto zero = openq4::ComputeDiagnosticSafeArea( 0, 0, 0, 0, 0, 0, 500, 500, 500, 500, true, false );
		Expect( Near( zero.left, 6.4f ) && Near( zero.top, 2.88f ), "zero dimensions return safe defaults" );
		const auto extreme = openq4::ComputeDiagnosticSafeArea( 800, 600, 0, 0, 800, 600, 790, 590, 790, 590, false, false );
		Expect( extreme.left <= 240.0f && extreme.right <= 240.0f && extreme.top <= 180.0f && extreme.bottom <= 180.0f,
			"extreme insets clamp inside readable bounds" );
	}

	// 7. HostMobileServicesState: audio ducking gain and touch HUD insets.
	{
		openq4::HostMobileServicesState state;
		Expect( Near( state.GetAudioDuckGain(), 1.0f ), "default duck gain is 1.0" );
		Expect( Near( state.GetTouchHudTopInset(), 0.0f ) && Near( state.GetTouchHudBottomEdge(), 0.0f ),
			"default touch HUD insets are 0" );

		state.SetAudioDuckGain( 0.25f );
		Expect( Near( state.GetAudioDuckGain(), 0.25f ), "normal duck gain stored" );
		state.SetAudioDuckGain( -5.0f );
		Expect( Near( state.GetAudioDuckGain(), 0.0f ), "negative duck gain clamps to 0" );
		state.SetAudioDuckGain( 3.5f );
		Expect( Near( state.GetAudioDuckGain(), 1.0f ), "duck gain above 1 clamps to 1" );
		state.SetAudioDuckGain( std::numeric_limits<float>::quiet_NaN() );
		Expect( Near( state.GetAudioDuckGain(), 0.0f ), "NaN duck gain clamps safely to 0" );

		state.SetTouchHudInsets( 56.5f, 340.0f );
		Expect( Near( state.GetTouchHudTopInset(), 56.5f ) && Near( state.GetTouchHudBottomEdge(), 340.0f ),
			"positive touch HUD insets stored" );
		state.SetTouchHudInsets( -12.0f, std::numeric_limits<float>::infinity() );
		Expect( Near( state.GetTouchHudTopInset(), 0.0f ) && Near( state.GetTouchHudBottomEdge(), 0.0f ),
			"negative and non-finite touch insets clamp to 0" );
	}

	if ( failures != 0 ) {
		std::fprintf( stderr, "HostMobileServicesTest: %d failure(s)\n", failures );
		return 1;
	}
	std::printf( "HostMobileServicesTest: all checks passed\n" );
	return 0;
}
