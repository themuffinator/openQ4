// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
//----------------------------------------------------------------
// HordeRadar.h
//
// openQ4 MP-26: dependency-free tactical radar math and 32-bit packed wire
// codec shared between Horde.cpp, ObjectiveMarkers.cpp, and the native
// openq4-horde-radar test.
//----------------------------------------------------------------

#ifndef __MP_HORDE_RADAR_H__
#define __MP_HORDE_RADAR_H__

#include <cmath>
#include <cstdint>

namespace horde {

constexpr int RADAR_MAX_BLIPS			= 40;		// 32 living monsters + up to 8 living Marine teammates
constexpr float RADAR_XY_QUANT			= 16.0f;	// 11-bit signed [-1024..1023] -> [-16384..+16368] units
constexpr float RADAR_Z_QUANT			= 32.0f;	// 8-bit signed [-128..127] -> [-4096..+4064] units
constexpr float RADAR_ELEVATION_THRESH	= 96.0f;	// vertical offset (units) to show above/below carat
constexpr float RADAR_CHAMFER_RATIO		= 0.30f;	// 45-degree corner cut fraction of half-width
constexpr float RADAR_TWO_PI			= 6.28318530717958647692f;
constexpr float RADAR_SWEEP_RAD_PER_MS	= 0.0020f;	// 1 full clockwise revolution every ~3.14s
constexpr int RADAR_ECHO_FADE_MSEC		= 2900;		// phosphor fade duration after a monster is scanned
constexpr int RADAR_ECHO_FLASH_MSEC		= 180;		// brief bright ping highlight when freshly scanned
constexpr int RADAR_ECHO_DEDUP_MSEC		= 1400;		// deduplicate rapid re-scans of a stationary spot
constexpr float RADAR_ECHO_DEDUP_DIST_SQR = 48.0f * 48.0f;
constexpr int RADAR_MAX_ECHOES			= 96;

struct radarEcho_t {
	float	x;
	float	y;
	float	z;
	int		kind;
	int		scanTime;
};

enum radarKind_t {
	RADAR_REGULAR	= 0,
	RADAR_CHAMPION	= 1,
	RADAR_BOSS		= 2,
	RADAR_ALLY		= 3,
};

enum radarElevation_t {
	RADAR_BELOW	= -1,
	RADAR_LEVEL	= 0,
	RADAR_ABOVE	= 1,
};

struct radarBlipProjection_t {
	float	nx;			// normalized [-1..+1] right in radar frame (clamped to chamfered octagon)
	float	ny;			// normalized [-1..+1] down in radar frame (forward is -1 = top)
	float	horizDist;	// horizontal world distance in units
	int		elevation;	// radarElevation_t: -1 below, 0 level, +1 above
	bool	clamped;	// true if outside radar range and pinned flush to the octagonal rim
};

inline int RadarClampInt( int v, int lo, int hi ) {
	return v < lo ? lo : ( v > hi ? hi : v );
}

inline float RadarMaxF( float a, float b ) {
	return a > b ? a : b;
}

inline float RadarAbsF( float v ) {
	return v < 0.0f ? -v : v;
}

// Packs world position (x, y, z) and 2-bit contact kind into a single 32-bit
// wire word: [31..21]=qx(11s), [20..10]=qy(11s), [9..2]=qz(8s), [1..0]=kind(2u).
inline uint32_t PackRadarContact( float x, float y, float z, int kind ) {
	const int qx = RadarClampInt( static_cast<int>( std::floor( x / RADAR_XY_QUANT + 0.5f ) ), -1024, 1023 );
	const int qy = RadarClampInt( static_cast<int>( std::floor( y / RADAR_XY_QUANT + 0.5f ) ), -1024, 1023 );
	const int qz = RadarClampInt( static_cast<int>( std::floor( z / RADAR_Z_QUANT + 0.5f ) ), -128, 127 );
	const uint32_t ux = static_cast<uint32_t>( qx ) & 0x7ffu;
	const uint32_t uy = static_cast<uint32_t>( qy ) & 0x7ffu;
	const uint32_t uz = static_cast<uint32_t>( qz ) & 0xffu;
	const uint32_t uk = static_cast<uint32_t>( RadarClampInt( kind, 0, 3 ) ) & 0x3u;
	return ( ux << 21 ) | ( uy << 10 ) | ( uz << 2 ) | uk;
}

inline void UnpackRadarContact( uint32_t packed, float &x, float &y, float &z, int &kind ) {
	// Sign-extend 11-bit qx/qy and 8-bit qz cleanly without UB.
	int32_t qx = static_cast<int32_t>( ( packed >> 21 ) & 0x7ffu );
	if ( qx & 0x400 ) {
		qx -= 0x800;
	}
	int32_t qy = static_cast<int32_t>( ( packed >> 10 ) & 0x7ffu );
	if ( qy & 0x400 ) {
		qy -= 0x800;
	}
	int32_t qz = static_cast<int32_t>( ( packed >> 2 ) & 0xffu );
	if ( qz & 0x80 ) {
		qz -= 0x100;
	}
	x = static_cast<float>( qx ) * RADAR_XY_QUANT;
	y = static_cast<float>( qy ) * RADAR_XY_QUANT;
	z = static_cast<float>( qz ) * RADAR_Z_QUANT;
	kind = static_cast<int>( packed & 0x3u );
}

// Heading-up projection into the 45-degree chamfered octagonal radar display.
// Quake 4 yaw: 0 deg = +X, 90 deg = +Y, right = (sin(yaw), -cos(yaw)).
// Screen coords: +nx is right, -ny is straight ahead (top of radar).
inline radarBlipProjection_t ProjectRadarBlip(
	float viewerX, float viewerY, float viewerZ, float viewerYawDeg,
	float targetX, float targetY, float targetZ,
	float radarRange, float chamferRatio = RADAR_CHAMFER_RATIO ) {
	radarBlipProjection_t out = {};
	const float range = RadarMaxF( 100.0f, radarRange );
	const float dx = targetX - viewerX;
	const float dy = targetY - viewerY;
	const float dz = targetZ - viewerZ;
	out.horizDist = std::sqrt( dx * dx + dy * dy );

	const float rad = viewerYawDeg * ( 3.14159265358979323846f / 180.0f );
	const float c = std::cos( rad );
	const float s = std::sin( rad );
	const float fwd = dx * c + dy * s;
	const float right = dx * s - dy * c;

	float nx = right / range;
	float ny = -fwd / range;

	// Chamfered octagon boundary: |x| <= 1, |y| <= 1, |x| + |y| <= (2 - chamferRatio).
	const float cut = ( chamferRatio < 0.0f ) ? 0.0f : ( chamferRatio > 0.75f ? 0.75f : chamferRatio );
	const float diagLimit = 2.0f - cut;
	const float edgeMetric = RadarMaxF(
		RadarMaxF( RadarAbsF( nx ), RadarAbsF( ny ) ),
		( RadarAbsF( nx ) + RadarAbsF( ny ) ) / diagLimit );

	if ( edgeMetric > 1.0f ) {
		nx /= edgeMetric;
		ny /= edgeMetric;
		out.clamped = true;
	} else {
		out.clamped = false;
	}
	out.nx = nx;
	out.ny = ny;
	if ( dz > RADAR_ELEVATION_THRESH ) {
		out.elevation = RADAR_ABOVE;
	} else if ( dz < -RADAR_ELEVATION_THRESH ) {
		out.elevation = RADAR_BELOW;
	} else {
		out.elevation = RADAR_LEVEL;
	}
	return out;
}

inline float RadarWrapAngle( float rad ) {
	float a = std::fmod( rad, RADAR_TWO_PI );
	if ( a < 0.0f ) {
		a += RADAR_TWO_PI;
	}
	return a;
}

inline float RadarWrapSignedAngle( float rad ) {
	const float pi = RADAR_TWO_PI * 0.5f;
	float a = RadarWrapAngle( rad + pi ) - pi;
	if ( a <= -pi ) {
		a += RADAR_TWO_PI;
	}
	return a;
}

inline float RadarSweepAngle( int timeMs ) {
	const double twoPi = 6.28318530717958647692;
	double a = std::fmod( static_cast<double>( timeMs ) * static_cast<double>( RADAR_SWEEP_RAD_PER_MS ), twoPi );
	if ( a < 0.0 ) {
		a += twoPi;
	}
	return static_cast<float>( a );
}

// Clockwise bearing [0, 2*pi) in radar screen space: 0 = top (-ny), pi/2 = right (+nx).
inline float RadarBlipAngle( float nx, float ny ) {
	return RadarWrapAngle( std::atan2( nx, -ny ) );
}

// True when the clockwise sweep from prevSweep to curSweep crosses blipAngle.
inline bool RadarAngleInSweep( float prevSweep, float curSweep, float blipAngle ) {
	const float a0 = RadarWrapAngle( prevSweep );
	const float a1 = RadarWrapAngle( curSweep );
	const float b = RadarWrapAngle( blipAngle );
	if ( a0 == a1 ) {
		return false;
	}
	if ( a1 > a0 ) {
		return b > a0 && b <= a1;
	}
	return b > a0 || b <= a1;
}

// True when the radar sweep line crosses a target's screen-space bearing
// between frames, accounting for viewer mouse rotation so fast turns never
// skip contacts across the beam while ignoring large snaps (>135 deg).
inline bool RadarBeamCrossed( float prevSweep, float curSweep, float prevBlipAngle, float curBlipAngle ) {
	constexpr float MAX_STEP_RAD = 2.35619449f;	// 135 degrees
	const float rel0 = RadarWrapSignedAngle( prevBlipAngle - prevSweep );
	const float rel1 = RadarWrapSignedAngle( curBlipAngle - curSweep );
	if ( rel0 > 0.0f && rel1 <= 0.0f ) {
		return ( rel0 - rel1 ) <= MAX_STEP_RAD;
	}
	if ( rel0 < 0.0f && rel1 >= 0.0f ) {
		return ( rel1 - rel0 ) <= MAX_STEP_RAD;
	}
	return false;
}

// Smooth phosphor decay from 1.0 right at scan time down to 0.0 at fadeMsec.
inline float RadarEchoFade( int ageMs, int fadeMsec = RADAR_ECHO_FADE_MSEC ) {
	if ( ageMs < 0 || fadeMsec <= 0 || ageMs >= fadeMsec ) {
		return 0.0f;
	}
	const float rem = 1.0f - static_cast<float>( ageMs ) / static_cast<float>( fadeMsec );
	return rem * std::sqrt( rem );
}

} // namespace horde

#endif // __MP_HORDE_RADAR_H__
