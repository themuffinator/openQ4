// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#ifndef OPENQ4_SCREEN_TOUCH_CORE_H
#define OPENQ4_SCREEN_TOUCH_CORE_H

#include <cmath>

/*
A tap on a touch screen's free area operates the world screen under the finger
(single player). The engine publishes the tap's point (in_touchTap*); the game
casts its focus ray through that point instead of the crosshair, and if a world
screen takes focus the tap clicks it. A tap never fires the weapon: in Quake 4
fire and use are one button, so a tap that asserted attack would shoot the wall
whenever it missed a screen. From openQ4-ios (its game patch 0001), with the
press shared in shape with VR fingertip touch.

Pure functions, so tools/tests/native/ScreenTouchCoreTest.cpp checks them
without the engine.
*/
namespace openq4 {
namespace screentouch {

// A window pixel to normalized device coordinates: -1..1, +x right, +y up.
// False for a point outside the window or a window with no area.
inline bool PixelToNdc( float x, float y, float width, float height, float &ndcX, float &ndcY ) {
	if ( !( width > 0.0f ) || !( height > 0.0f ) || !std::isfinite( x ) || !std::isfinite( y )
			|| x < 0.0f || y < 0.0f || x > width || y > height ) {
		return false;
	}
	ndcX = x / width * 2.0f - 1.0f;
	ndcY = 1.0f - y / height * 2.0f;
	return true;
}

// The view direction through a screen point: forward, right and up are the
// view basis, fovX and fovY the full horizontal and vertical fields of view in
// degrees. The centre (0, 0) gives forward itself, so a tap at the crosshair
// focuses exactly what the crosshair does. out is normalized.
inline void RayDirection( const float forward[3], const float right[3], const float up[3],
		float fovX, float fovY, float ndcX, float ndcY, float out[3] ) {
	const float degreesToRadians = 3.14159265358979323846f / 180.0f;
	const float tx = std::tan( fovX * 0.5f * degreesToRadians ) * ndcX;
	const float ty = std::tan( fovY * 0.5f * degreesToRadians ) * ndcY;
	float length = 0.0f;
	for ( int i = 0; i < 3; i++ ) {
		out[i] = forward[i] + right[i] * tx + up[i] * ty;
		length += out[i] * out[i];
	}
	length = std::sqrt( length );
	if ( length > 0.0f ) {
		for ( int i = 0; i < 3; i++ ) {
			out[i] /= length;
		}
	}
}

// The click a tap makes on the screen it focused: the button goes down on the
// tic the focus lands and up on the next, so the screen sees a whole press. A
// tap that focuses no screen within kAimTics is dropped.
enum Step {
	STEP_NONE,		// nothing to send this tic
	STEP_DOWN,		// send a button-down to the focused screen
	STEP_UP			// send the button-up; the tap is done
};

static const int kAimTics = 2;

struct Tap {
	int seenSeq = -1;		// the last published tap this player took, -1 before the first look
	bool aiming = false;	// the focus ray goes through the tap point this tic
	bool down = false;		// the button is down on the focused screen
	int tics = 0;			// tics aimed without a focused screen
	float ndcX = 0.0f, ndcY = 0.0f;
};

// Takes a newly published tap. The first look only adopts the sequence, so a
// tap from before this player existed (another map, a save) is never replayed.
inline bool Take( Tap &tap, int publishedSeq, float ndcX, float ndcY ) {
	if ( tap.seenSeq < 0 ) {
		tap.seenSeq = publishedSeq;
		return false;
	}
	if ( publishedSeq == tap.seenSeq ) {
		return false;
	}
	tap.seenSeq = publishedSeq;
	if ( tap.down ) {
		return false;	// a press in progress finishes first; the newer tap is dropped
	}
	tap.aiming = true;
	tap.tics = 0;
	tap.ndcX = ndcX;
	tap.ndcY = ndcY;
	return true;
}

// After the focus trace: whether the tap's ray focused a screen this tic.
inline Step Advance( Tap &tap, bool focusedScreen ) {
	if ( !tap.aiming ) {
		return STEP_NONE;
	}
	if ( tap.down ) {
		tap.down = false;
		tap.aiming = false;
		return STEP_UP;
	}
	if ( focusedScreen ) {
		tap.down = true;
		return STEP_DOWN;
	}
	if ( ++tap.tics >= kAimTics ) {
		tap.aiming = false;
	}
	return STEP_NONE;
}

// A press the focus left mid-way (the screen went away): forget it. The
// caller sends the button-up only if the screen is still the focus.
inline void Cancel( Tap &tap ) {
	tap.aiming = false;
	tap.down = false;
	tap.tics = 0;
}

} // namespace screentouch
} // namespace openq4

#endif
