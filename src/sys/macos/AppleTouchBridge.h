// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

/*
===============================================================================

	Portable math & coordinate bridge for Apple mobile touch/gyro controls.

	Header-only C++17/20 helpers shared by mobile/apple/shell/ and native unit
	tests so floating-stick mapping, absolute-degree touch/gyro look, world-GUI
	screen tap NDC conversion, and HUD inset calculation are verified on CI.

===============================================================================
*/

#include <algorithm>
#include <cmath>

namespace openq4::apple {

struct TouchStickAxes {
	float side = 0.0f;    // -1 left .. +1 right
	float forward = 0.0f; // -1 back .. +1 forward
};

struct LookAnglesDelta {
	float yawDegrees = 0.0f;
	float pitchDegrees = 0.0f;
};

struct ScreenTapNDC {
	float x = 0.0f; // -1 left .. +1 right
	float y = 0.0f; // -1 bottom .. +1 top
};

struct TouchHudInsets {
	float topWindowPoints = 0.0f;
	float bottomEdgeWindowPoints = 0.0f;
};

// Floating movement stick (zero deadzone by default so glass controls respond
// immediately from wherever the finger landed). UIKit +Y is downward, so
// upward finger movement (dy < 0) maps to positive forward movement.
inline TouchStickAxes ComputeFloatingStick(
	float originX,
	float originY,
	float currentX,
	float currentY,
	float maxRadiusPt,
	float deadzoneFraction = 0.0f ) noexcept {
	TouchStickAxes out;
	if ( !std::isfinite( originX ) || !std::isfinite( originY ) ||
		 !std::isfinite( currentX ) || !std::isfinite( currentY ) ||
		 !std::isfinite( maxRadiusPt ) || maxRadiusPt <= 1.0f ) {
		return out;
	}

	const float dx = currentX - originX;
	const float dy = currentY - originY;
	const float dist = std::hypot( dx, dy );
	if ( !( dist > 0.0f ) ) {
		return out;
	}

	const float dz = std::clamp( std::isfinite( deadzoneFraction ) ? deadzoneFraction : 0.0f, 0.0f, 0.9f );
	const float rawMag = std::min( dist / maxRadiusPt, 1.0f );
	if ( rawMag <= dz ) {
		return out;
	}
	const float scaledMag = ( dz > 0.0f ) ? ( ( rawMag - dz ) / ( 1.0f - dz ) ) : rawMag;
	const float invDist = 1.0f / dist;
	out.side = std::clamp( ( dx * invDist ) * scaledMag, -1.0f, 1.0f );
	out.forward = std::clamp( ( -dy * invDist ) * scaledMag, -1.0f, 1.0f );
	return out;
}

// Convert UIKit right-thumb drag deltas (points) directly to absolute view
// degrees before zoom scaling. Dragging right (+dx) turns right (-yaw in Quake
// coordinates); dragging down (+dy) pitches down (+pitch unless inverted).
inline LookAnglesDelta ComputeTouchLookDegrees(
	float deltaPtX,
	float deltaPtY,
	float sensitivityDegPer100Pt,
	bool invertY ) noexcept {
	LookAnglesDelta out;
	if ( !std::isfinite( deltaPtX ) || !std::isfinite( deltaPtY ) ||
		 !std::isfinite( sensitivityDegPer100Pt ) ) {
		return out;
	}
	const float sens = std::clamp( sensitivityDegPer100Pt, 1.0f, 180.0f ) * 0.01f;
	out.yawDegrees = std::clamp( -deltaPtX * sens, -180.0f, 180.0f );
	const float pitchSign = invertY ? -1.0f : 1.0f;
	out.pitchDegrees = std::clamp( deltaPtY * sens * pitchSign, -89.0f, 89.0f );
	return out;
}

// Convert CoreMotion rotation rates (rad/s) into absolute view degrees with
// deadzone, dt clamp, and optional vertical inversion.
inline LookAnglesDelta ComputeGyroLookDegrees(
	float yawRadPerSec,
	float pitchRadPerSec,
	float dtSeconds,
	float sensitivity,
	float deadzoneDegPerSec,
	bool invertY ) noexcept {
	LookAnglesDelta out;
	if ( !std::isfinite( yawRadPerSec ) || !std::isfinite( pitchRadPerSec ) ||
		 !std::isfinite( dtSeconds ) || !std::isfinite( sensitivity ) ||
		 !std::isfinite( deadzoneDegPerSec ) || dtSeconds <= 0.0f ) {
		return out;
	}

	constexpr float kRadToDeg = 57.29577951308232f;
	const float dt = std::min( dtSeconds, 0.1f );
	const float sens = std::clamp( sensitivity, 0.0f, 5.0f );
	const float dz = std::clamp( deadzoneDegPerSec, 0.0f, 45.0f );

	float yawDegSec = yawRadPerSec * kRadToDeg;
	float pitchDegSec = pitchRadPerSec * kRadToDeg;
	const float speed = std::hypot( yawDegSec, pitchDegSec );
	if ( speed <= dz ) {
		return out;
	}
	const float scale = ( speed - dz ) / speed;
	yawDegSec *= scale;
	pitchDegSec *= scale;

	const float pitchSign = invertY ? -1.0f : 1.0f;
	out.yawDegrees = std::clamp( yawDegSec * dt * sens, -90.0f, 90.0f );
	out.pitchDegrees = std::clamp( -pitchDegSec * dt * sens * pitchSign, -60.0f, 60.0f );
	return out;
}

// Convert a UIKit view tap (origin top-left) to openQ4's Sys_SetTouchScreenTap
// NDC coordinates (-1..1, +x right, +y up). Center of view maps to (0, 0).
inline ScreenTapNDC ViewPointToScreenTapNDC(
	float xPt,
	float yPt,
	float widthPt,
	float heightPt ) noexcept {
	ScreenTapNDC out;
	if ( !std::isfinite( xPt ) || !std::isfinite( yPt ) ||
		 !std::isfinite( widthPt ) || !std::isfinite( heightPt ) ||
		 widthPt <= 0.0f || heightPt <= 0.0f ) {
		return out;
	}
	const float nx = std::clamp( xPt / widthPt, 0.0f, 1.0f );
	const float ny = std::clamp( yPt / heightPt, 0.0f, 1.0f );
	out.x = std::clamp( nx * 2.0f - 1.0f, -1.0f, 1.0f );
	out.y = std::clamp( 1.0f - ny * 2.0f, -1.0f, 1.0f );
	return out;
}

// Compute retained HUD clearance insets in UIKit window points.
inline TouchHudInsets ComputeTouchHudInsets(
	float safeTopPt,
	float chromeBottomPt,
	float safeBottomPt,
	float thumbDeckTopPt,
	float viewHeightPt ) noexcept {
	TouchHudInsets out;
	if ( !std::isfinite( viewHeightPt ) || viewHeightPt <= 0.0f ) {
		return out;
	}
	const float topSafe = ( std::isfinite( safeTopPt ) && safeTopPt > 0.0f ) ? safeTopPt : 0.0f;
	const float chromeBottom = ( std::isfinite( chromeBottomPt ) && chromeBottomPt > 0.0f ) ? chromeBottomPt : 0.0f;
	out.topWindowPoints = std::clamp( std::max( topSafe, chromeBottom ), 0.0f, viewHeightPt * 0.4f );

	const float bottomSafe = ( std::isfinite( safeBottomPt ) && safeBottomPt > 0.0f ) ? safeBottomPt : 0.0f;
	if ( std::isfinite( thumbDeckTopPt ) && thumbDeckTopPt > 0.0f && thumbDeckTopPt < viewHeightPt ) {
		const float safeEdge = viewHeightPt - bottomSafe;
		out.bottomEdgeWindowPoints = std::clamp( std::min( thumbDeckTopPt, safeEdge ), viewHeightPt * 0.5f, viewHeightPt );
	} else {
		out.bottomEdgeWindowPoints = 0.0f;
	}
	return out;
}

} // namespace openq4::apple
