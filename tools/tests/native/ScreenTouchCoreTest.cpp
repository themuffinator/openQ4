// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
// A tap on a world screen (ScreenTouchCore.h): the ray through the tap point
// and the press it makes on the screen it focuses.
#include "../../../src/framework/ScreenTouchCore.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace openq4::screentouch;

namespace {

int checks = 0;
void Check( bool condition, const char *message ) {
	if ( !condition ) {
		std::fprintf( stderr, "ScreenTouchCoreTest: %s\n", message );
		std::exit( 1 );
	}
	checks++;
}

bool Near( float a, float b, float epsilon = 1e-5f ) {
	return std::fabs( a - b ) <= epsilon;
}

float Dot( const float a[3], const float b[3] ) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

}

int main() {
	// Quake 4's axes: forward +x, right -y (left is +y), up +z.
	const float forward[3] = { 1, 0, 0 };
	const float right[3] = { 0, -1, 0 };
	const float up[3] = { 0, 0, 1 };
	float dir[3];

	float nx = 0, ny = 0;
	Check( PixelToNdc( 640, 360, 1280, 720, nx, ny ) && Near( nx, 0 ) && Near( ny, 0 ), "the window centre is NDC 0,0" );
	Check( PixelToNdc( 0, 0, 1280, 720, nx, ny ) && Near( nx, -1 ) && Near( ny, 1 ), "the top-left corner is -1,+1" );
	Check( PixelToNdc( 1280, 720, 1280, 720, nx, ny ) && Near( nx, 1 ) && Near( ny, -1 ), "the bottom-right corner is +1,-1" );
	Check( !PixelToNdc( -1, 10, 1280, 720, nx, ny ) && !PixelToNdc( 10, 721, 1280, 720, nx, ny ), "a point off the window is refused" );
	Check( !PixelToNdc( 10, 10, 0, 720, nx, ny ) && !PixelToNdc( NAN, 10, 1280, 720, nx, ny ), "no area or no number is refused" );

	RayDirection( forward, right, up, 90, 73.74f, 0, 0, dir );
	Check( dir[0] == 1.0f && dir[1] == 0.0f && dir[2] == 0.0f, "a centre tap is the crosshair ray exactly" );

	RayDirection( forward, right, up, 90, 73.74f, 1, 0, dir );
	Check( Dot( dir, right ) > 0 && Near( Dot( dir, up ), 0 ), "a tap on the right edge turns right only" );
	Check( Near( std::atan2( Dot( dir, right ), Dot( dir, forward ) ) * 180.0f / 3.14159265f, 45.0f, 1e-3f ),
		"the right edge of a 90 degree view is 45 degrees off the crosshair" );

	RayDirection( forward, right, up, 90, 73.74f, 0, 1, dir );
	Check( Dot( dir, up ) > 0 && Near( Dot( dir, right ), 0 ), "a tap at the top turns up only" );
	Check( Near( std::atan2( Dot( dir, up ), Dot( dir, forward ) ) * 180.0f / 3.14159265f, 36.87f, 1e-2f ),
		"the top edge is half the vertical field of view up" );

	RayDirection( forward, right, up, 90, 73.74f, -0.5f, -0.5f, dir );
	Check( Dot( dir, right ) < 0 && Dot( dir, up ) < 0 && Dot( dir, forward ) > 0, "a lower-left tap points lower left" );
	Check( Near( Dot( dir, dir ), 1.0f ), "the direction is normalized" );

	{
		Tap tap;
		Check( !Take( tap, 7, 0, 0 ), "the first look adopts the published sequence instead of replaying it" );
		Check( Advance( tap, true ) == STEP_NONE, "with no tap nothing is pressed, whatever has focus" );
		Check( Take( tap, 8, 0.2f, -0.1f ) && tap.aiming && Near( tap.ndcX, 0.2f ), "a new tap aims at its point" );
		Check( Advance( tap, true ) == STEP_DOWN, "the tic the tap focuses a screen presses it" );
		Check( tap.aiming, "the ray stays on the tap point for the release" );
		Check( Advance( tap, true ) == STEP_UP && !tap.aiming, "the next tic releases it, and the tap is done" );
		Check( Advance( tap, true ) == STEP_NONE, "one tap is one click" );
		Check( !Take( tap, 8, 0, 0 ), "the same tap is not taken twice" );
	}
	{
		Tap tap;
		Take( tap, 0, 0, 0 );
		Check( Take( tap, 1, 0.9f, 0.9f ), "a tap away from any screen is taken" );
		Check( Advance( tap, false ) == STEP_NONE && tap.aiming, "it keeps aiming while the focus trace catches up" );
		Check( Advance( tap, false ) == STEP_NONE && !tap.aiming, "and is dropped after two tics without a screen" );
	}
	{
		Tap tap;
		Take( tap, 3, 0, 0 );
		Take( tap, 4, 0, 0 );
		Check( Advance( tap, true ) == STEP_DOWN, "pressed" );
		Check( !Take( tap, 5, 0.5f, 0.5f ), "a tap during a press is dropped, not stacked" );
		Check( Advance( tap, true ) == STEP_UP, "the press in progress still releases" );
		Cancel( tap );
		Check( !tap.aiming && !tap.down && Advance( tap, true ) == STEP_NONE, "a cancelled tap sends nothing more" );
	}
	std::printf( "ScreenTouchCoreTest: %d checks passed\n", checks );
	return 0;
}
