// Copyright (C) 2026 DarkMatter Productions
#ifndef __DIAGNOSTIC_SAFE_AREA_H__
#define __DIAGNOSTIC_SAFE_AREA_H__

#include <cmath>

/*
Shared safe-area projection for 640x480 console diagnostic overlays (SCR_DrawFPS,
SCR_DrawTextRightAlign). Maps framebuffer pixel safe-area insets (cutouts,
Dynamic Island, rounded corners, system bars) into console coordinates without
double-counting insets already absorbed by uiViewport.
Adapted from openQ4-ios (IOS-02/IOS-03) and shared with Android cutouts.
*/
namespace openq4 {

struct DiagnosticSafeArea {
	float	left = 0.0f;
	float	right = 0.0f;
	float	top = 0.0f;
	float	bottom = 0.0f;
	bool	leftAligned = false;
	bool	compactFps = false;
};

inline float ClampDiagnosticFloat( float value, float lo, float hi ) {
	if ( !std::isfinite( value ) || value < lo ) {
		return lo;
	}
	return value > hi ? hi : value;
}

inline DiagnosticSafeArea ComputeDiagnosticSafeArea(
		int vidWidth, int vidHeight,
		int uiViewportX, int uiViewportY,
		int uiViewportWidth, int uiViewportHeight,
		int safeLeftPx, int safeTopPx,
		int safeRightPx, int safeBottomPx,
		bool leftCorner, bool compactFps ) {
	DiagnosticSafeArea out;
	out.leftAligned = leftCorner;
	out.compactFps = compactFps;

	const int effW = uiViewportWidth > 0 ? uiViewportWidth : vidWidth;
	const int effH = uiViewportHeight > 0 ? uiViewportHeight : vidHeight;
	if ( effW <= 0 || effH <= 0 ) {
		if ( leftCorner ) {
			out.left = 6.4f;
			out.top = 2.88f;
		}
		return out;
	}

	const int absorbedLeft = uiViewportX > 0 ? uiViewportX : 0;
	const int absorbedTop = uiViewportY > 0 ? uiViewportY : 0;
	int absorbedRight = 0;
	int absorbedBottom = 0;
	if ( vidWidth > 0 && uiViewportWidth > 0 ) {
		const int rightEdge = uiViewportX + uiViewportWidth;
		if ( rightEdge < vidWidth ) {
			absorbedRight = vidWidth - rightEdge;
		}
	}
	if ( vidHeight > 0 && uiViewportHeight > 0 ) {
		const int bottomEdge = uiViewportY + uiViewportHeight;
		if ( bottomEdge < vidHeight ) {
			absorbedBottom = vidHeight - bottomEdge;
		}
	}

	const int remLeft = safeLeftPx > absorbedLeft ? ( safeLeftPx - absorbedLeft ) : 0;
	const int remTop = safeTopPx > absorbedTop ? ( safeTopPx - absorbedTop ) : 0;
	const int remRight = safeRightPx > absorbedRight ? ( safeRightPx - absorbedRight ) : 0;
	const int remBottom = safeBottomPx > absorbedBottom ? ( safeBottomPx - absorbedBottom ) : 0;

	out.left = ClampDiagnosticFloat( static_cast<float>( remLeft ) * 640.0f / static_cast<float>( effW ), 0.0f, 240.0f );
	out.right = ClampDiagnosticFloat( static_cast<float>( remRight ) * 640.0f / static_cast<float>( effW ), 0.0f, 240.0f );
	out.top = ClampDiagnosticFloat( static_cast<float>( remTop ) * 480.0f / static_cast<float>( effH ), 0.0f, 180.0f );
	out.bottom = ClampDiagnosticFloat( static_cast<float>( remBottom ) * 480.0f / static_cast<float>( effH ), 0.0f, 180.0f );

	if ( leftCorner ) {
		// Small breathing margin clear of rounded display corners / top-left chrome.
		out.left = ClampDiagnosticFloat( out.left + 6.4f, 0.0f, 240.0f );
		out.top = ClampDiagnosticFloat( out.top + 2.88f, 0.0f, 180.0f );
	}
	return out;
}

} // namespace openq4

#endif /* !__DIAGNOSTIC_SAFE_AREA_H__ */
