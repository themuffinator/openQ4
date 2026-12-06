// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.

#ifndef __SYS_SPLASH_FRAME_H__
#define __SYS_SPLASH_FRAME_H__

/*
The splash's activity bar (Sys_UpdateSplash) runs inside the dark frame along
the bottom of assets/splash/quake4_rt_bitmap_4001.bmp: a band across the bottom
that starts with a 45-degree edge, and three tabs that rise from it with
45-degree sides. The geometry is measured from that 512x384 bitmap, in its
pixels; the Windows and SDL splashes both scale it to the drawn bitmap.
*/

static const int SYS_SPLASH_FRAME_REF_WIDTH = 512;
static const int SYS_SPLASH_FRAME_REF_HEIGHT = 384;
static const int SYS_SPLASH_FRAME_TAB_TOP = 366;	// first row of the tabs
static const int SYS_SPLASH_FRAME_BAND_TOP = 377;	// first row of the band
static const int SYS_SPLASH_FRAME_BAND_LEFT = 162;	// band's left end on its first row
static const int SYS_SPLASH_FRAME_MAX_SPANS = 3;

// the tabs' top edges, [left, right), on SYS_SPLASH_FRAME_TAB_TOP
static const int SYS_SPLASH_FRAME_TABS[SYS_SPLASH_FRAME_MAX_SPANS][2] = {
	{ 173, 222 },
	{ 288, 341 },
	{ 408, 461 },
};

/*
==================
Sys_SplashFrameRowSpans

The frame's spans on one row of the reference bitmap, as [left, right) pairs
from left to right. Returns how many, 0 above the tabs.
==================
*/
static inline int Sys_SplashFrameRowSpans( int row, int spans[SYS_SPLASH_FRAME_MAX_SPANS][2] ) {
	if ( row < SYS_SPLASH_FRAME_TAB_TOP || row >= SYS_SPLASH_FRAME_REF_HEIGHT ) {
		return 0;
	}
	if ( row >= SYS_SPLASH_FRAME_BAND_TOP ) {
		// the band; its 45-degree left end carries on the first tab's left side
		spans[0][0] = SYS_SPLASH_FRAME_BAND_LEFT - ( row - SYS_SPLASH_FRAME_BAND_TOP );
		spans[0][1] = SYS_SPLASH_FRAME_REF_WIDTH;
		return 1;
	}
	const int widen = row - SYS_SPLASH_FRAME_TAB_TOP;
	for ( int i = 0; i < SYS_SPLASH_FRAME_MAX_SPANS; ++i ) {
		spans[i][0] = SYS_SPLASH_FRAME_TABS[i][0] - widen;
		spans[i][1] = SYS_SPLASH_FRAME_TABS[i][1] + widen;
	}
	return SYS_SPLASH_FRAME_MAX_SPANS;
}

/*
==================
Sys_SplashFrameSweep

Where the activity bar's segment is, in reference columns [left, right),
"phase" of the way through one sweep (0..1): it comes in at the band's left end
and leaves at the right edge.
==================
*/
static const int SYS_SPLASH_FRAME_SEGMENT = 128;

static inline void Sys_SplashFrameSweep( float phase, float &left, float &right ) {
	const float start = static_cast<float>( SYS_SPLASH_FRAME_BAND_LEFT - ( SYS_SPLASH_FRAME_REF_HEIGHT - 1 - SYS_SPLASH_FRAME_BAND_TOP ) );
	const float travel = static_cast<float>( SYS_SPLASH_FRAME_REF_WIDTH ) - start + SYS_SPLASH_FRAME_SEGMENT;
	const float x = start - SYS_SPLASH_FRAME_SEGMENT + phase * travel;
	left = x > start ? x : start;
	right = x + SYS_SPLASH_FRAME_SEGMENT;
	if ( right > SYS_SPLASH_FRAME_REF_WIDTH ) {
		right = static_cast<float>( SYS_SPLASH_FRAME_REF_WIDTH );
	}
}

/*
The name and version label (ENGINE_VERSION) sits in the bottom-right corner,
right-aligned to SYS_SPLASH_LABEL_RIGHT with its bottom on
SYS_SPLASH_LABEL_BOTTOM: just above the tabs, so a redraw of the activity bar's
strip never touches it. A dim cream, after the title lettering.
*/
static const int SYS_SPLASH_LABEL_RIGHT = 504;
static const int SYS_SPLASH_LABEL_BOTTOM = 362;
static const int SYS_SPLASH_LABEL_HEIGHT = 12;	// Windows font cell height
static const unsigned char SYS_SPLASH_LABEL_RGB[3] = { 186, 178, 146 };

#endif // !__SYS_SPLASH_FRAME_H__
