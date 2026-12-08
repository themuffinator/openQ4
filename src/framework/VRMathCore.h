// Copyright (C) 2026 DarkMatter Productions
#ifndef __VR_MATH_CORE_H__
#define __VR_MATH_CORE_H__

#include <cmath>

/*
===============================================================================

	Dependency-light head-mounted display math shared by the OpenXR layer, the
	renderer and the game modules.

	OpenXR reports poses in a right-handed space with +X right, +Y up and -Z
	forward, in metres. The engine works in a right-handed space with +X
	forward, +Y left and +Z up, in game units. The two bases are related by a
	proper rotation, so a direction converts by permuting its components, an
	orientation by permuting its quaternion's vector part, and a position by
	the permutation plus the world scale.

	Engine angles follow idAngles: yaw turns counter-clockwise seen from above
	(towards +Y, the player's left), and a positive pitch looks down.

===============================================================================
*/

struct vrVec3_t {
	float x, y, z;
};

struct vrQuat_t {
	float x, y, z, w;
};

// A frustum as the four half-angle tangents measured from the view axis. A
// frustum containing its own axis has negative left and down tangents, which
// is what an OpenXR XrFovf converts to; the eyes of most headsets are not
// symmetric about their axis.
struct vrFovTangents_t {
	float left, right, up, down;
};

const float VR_PI = 3.14159265358979323846f;
const float VR_DEG2RAD = VR_PI / 180.0f;
const float VR_RAD2DEG = 180.0f / VR_PI;

inline vrVec3_t VR_Vec3( float x, float y, float z ) {
	vrVec3_t v = { x, y, z };
	return v;
}

inline vrVec3_t VR_Add( const vrVec3_t &a, const vrVec3_t &b ) {
	return VR_Vec3( a.x + b.x, a.y + b.y, a.z + b.z );
}

inline vrVec3_t VR_Sub( const vrVec3_t &a, const vrVec3_t &b ) {
	return VR_Vec3( a.x - b.x, a.y - b.y, a.z - b.z );
}

inline vrVec3_t VR_Scale( const vrVec3_t &v, float s ) {
	return VR_Vec3( v.x * s, v.y * s, v.z * s );
}

inline float VR_Dot( const vrVec3_t &a, const vrVec3_t &b ) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline vrVec3_t VR_Cross( const vrVec3_t &a, const vrVec3_t &b ) {
	return VR_Vec3( a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x );
}

inline float VR_Length( const vrVec3_t &v ) {
	return std::sqrt( VR_Dot( v, v ) );
}

inline bool VR_IsFinite( const vrVec3_t &v ) {
	return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z );
}

inline bool VR_IsFinite( const vrQuat_t &q ) {
	return std::isfinite( q.x ) && std::isfinite( q.y ) && std::isfinite( q.z ) && std::isfinite( q.w );
}

inline vrQuat_t VR_QuatIdentity( void ) {
	vrQuat_t q = { 0.0f, 0.0f, 0.0f, 1.0f };
	return q;
}

// Returns identity for a zero or non-finite quaternion, so a runtime that
// reports garbage for a lost device never poisons the view.
inline vrQuat_t VR_QuatNormalize( const vrQuat_t &q ) {
	const float lengthSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
	if ( !std::isfinite( lengthSq ) || lengthSq < 1e-12f ) {
		return VR_QuatIdentity();
	}
	const float inv = 1.0f / std::sqrt( lengthSq );
	vrQuat_t n = { q.x * inv, q.y * inv, q.z * inv, q.w * inv };
	return n;
}

// a * b applies b first, then a
inline vrQuat_t VR_QuatMultiply( const vrQuat_t &a, const vrQuat_t &b ) {
	vrQuat_t r;
	r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
	r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
	r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
	r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
	return r;
}

inline vrQuat_t VR_QuatConjugate( const vrQuat_t &q ) {
	vrQuat_t c = { -q.x, -q.y, -q.z, q.w };
	return c;
}

inline vrVec3_t VR_RotateVector( const vrQuat_t &q, const vrVec3_t &v ) {
	const vrVec3_t u = VR_Vec3( q.x, q.y, q.z );
	const vrVec3_t t = VR_Scale( VR_Cross( u, v ), 2.0f );
	return VR_Add( VR_Add( v, VR_Scale( t, q.w ) ), VR_Cross( u, t ) );
}

// rotation about the engine's +Z (up) axis; positive yaw turns left
inline vrQuat_t VR_YawQuat( float yawDegrees ) {
	const float half = yawDegrees * VR_DEG2RAD * 0.5f;
	vrQuat_t q = { 0.0f, 0.0f, std::sin( half ), std::cos( half ) };
	return q;
}

/*
====================
OpenXR to engine conversion

The engine basis expressed in OpenXR axes: forward = -Z, left = -X, up = +Y.
====================
*/
inline vrVec3_t VR_XrToEngineDirection( const vrVec3_t &xr ) {
	return VR_Vec3( -xr.z, -xr.x, xr.y );
}

inline vrVec3_t VR_EngineToXrDirection( const vrVec3_t &engine ) {
	return VR_Vec3( -engine.y, engine.z, -engine.x );
}

inline vrVec3_t VR_XrToEnginePosition( const vrVec3_t &xrMetres, float unitsPerMetre ) {
	return VR_Scale( VR_XrToEngineDirection( xrMetres ), unitsPerMetre );
}

// The same rotation about the converted axis, so only the vector part moves.
inline vrQuat_t VR_XrToEngineOrientation( const vrQuat_t &xr ) {
	const vrQuat_t n = VR_QuatNormalize( xr );
	vrQuat_t q = { -n.z, -n.x, n.y, n.w };
	return q;
}

inline vrQuat_t VR_EngineToXrOrientation( const vrQuat_t &engine ) {
	const vrQuat_t n = VR_QuatNormalize( engine );
	vrQuat_t q = { -n.y, n.z, -n.x, n.w };
	return q;
}

// Rows of an idMat3 view axis: forward, left, up.
inline void VR_QuatToAxis( const vrQuat_t &q, vrVec3_t axis[3] ) {
	axis[0] = VR_RotateVector( q, VR_Vec3( 1.0f, 0.0f, 0.0f ) );
	axis[1] = VR_RotateVector( q, VR_Vec3( 0.0f, 1.0f, 0.0f ) );
	axis[2] = VR_RotateVector( q, VR_Vec3( 0.0f, 0.0f, 1.0f ) );
}

// Inverse of VR_QuatToAxis: an orthonormal right-handed engine basis (rows
// forward, left, up) back to a unit quaternion, so VR_QuatToAxis reproduces it.
inline vrQuat_t VR_AxisToQuat( const vrVec3_t axis[3] ) {
	if ( !VR_IsFinite( axis[0] ) || !VR_IsFinite( axis[1] ) || !VR_IsFinite( axis[2] ) ) {
		return VR_QuatIdentity();
	}
	// Column j of the rotation matrix R is axis[j]: R[i][j] = axis[j][i].
	const float r00 = axis[0].x, r01 = axis[1].x, r02 = axis[2].x;
	const float r10 = axis[0].y, r11 = axis[1].y, r12 = axis[2].y;
	const float r20 = axis[0].z, r21 = axis[1].z, r22 = axis[2].z;
	const float trace = r00 + r11 + r22;
	vrQuat_t q;
	if ( trace > 0.0f ) {
		const float s = std::sqrt( trace + 1.0f ) * 2.0f;
		q.w = 0.25f * s;
		q.x = ( r21 - r12 ) / s;
		q.y = ( r02 - r20 ) / s;
		q.z = ( r10 - r01 ) / s;
	} else if ( r00 > r11 && r00 > r22 ) {
		const float s = std::sqrt( 1.0f + r00 - r11 - r22 ) * 2.0f;
		q.w = ( r21 - r12 ) / s;
		q.x = 0.25f * s;
		q.y = ( r01 + r10 ) / s;
		q.z = ( r02 + r20 ) / s;
	} else if ( r11 > r22 ) {
		const float s = std::sqrt( 1.0f + r11 - r00 - r22 ) * 2.0f;
		q.w = ( r02 - r20 ) / s;
		q.x = ( r01 + r10 ) / s;
		q.y = 0.25f * s;
		q.z = ( r12 + r21 ) / s;
	} else {
		const float s = std::sqrt( 1.0f + r22 - r00 - r11 ) * 2.0f;
		q.w = ( r10 - r01 ) / s;
		q.x = ( r02 + r20 ) / s;
		q.y = ( r12 + r21 ) / s;
		q.z = 0.25f * s;
	}
	return VR_QuatNormalize( q );
}

// Local weapon aim angle offset in engine axes: pitch in degrees (positive
// tilts down, right-handed about +Y) and yaw in degrees (positive turns left,
// right-handed about +Z), matching idAngles( pitch, yaw, 0 ).
inline vrQuat_t VR_AimAngleQuat( float pitchDegrees, float yawDegrees ) {
	if ( !std::isfinite( pitchDegrees ) ) {
		pitchDegrees = 0.0f;
	}
	if ( !std::isfinite( yawDegrees ) ) {
		yawDegrees = 0.0f;
	}
	const float halfPitch = pitchDegrees * VR_DEG2RAD * 0.5f;
	const float halfYaw = yawDegrees * VR_DEG2RAD * 0.5f;
	const vrQuat_t qPitch = { 0.0f, std::sin( halfPitch ), 0.0f, std::cos( halfPitch ) };
	const vrQuat_t qYaw = { 0.0f, 0.0f, std::sin( halfYaw ), std::cos( halfYaw ) };
	return VR_QuatNormalize( VR_QuatMultiply( qYaw, qPitch ) );
}

// Rotates a controller's aim basis (rows forward, left, up) by vr_weaponPitch
// and vr_weaponYaw in the controller's own frame, so shots, laser sight, world
// GUI pointing and the drawn view weapon all tilt together.
inline void VR_ApplyAimAngles( const vrVec3_t axis[3], float pitchDegrees, float yawDegrees, vrVec3_t outAxis[3] ) {
	if ( ( !std::isfinite( pitchDegrees ) || pitchDegrees == 0.0f )
			&& ( !std::isfinite( yawDegrees ) || yawDegrees == 0.0f ) ) {
		for ( int i = 0; i < 3; i++ ) {
			outAxis[i] = axis[i];
		}
		return;
	}
	vrVec3_t local[3];
	VR_QuatToAxis( VR_AimAngleQuat( pitchDegrees, yawDegrees ), local );
	vrVec3_t result[3];
	for ( int i = 0; i < 3; i++ ) {
		result[i] = VR_Add( VR_Add( VR_Scale( axis[0], local[i].x ), VR_Scale( axis[1], local[i].y ) ),
			VR_Scale( axis[2], local[i].z ) );
	}
	for ( int i = 0; i < 3; i++ ) {
		outAxis[i] = result[i];
	}
}

inline float VR_YawDegrees( const vrVec3_t &forward ) {
	if ( forward.x == 0.0f && forward.y == 0.0f ) {
		return 0.0f;
	}
	return std::atan2( forward.y, forward.x ) * VR_RAD2DEG;
}

// Engine convention: positive pitch looks down.
inline float VR_PitchDegrees( const vrVec3_t &forward ) {
	const float horizontal = std::sqrt( forward.x * forward.x + forward.y * forward.y );
	return -std::atan2( forward.z, horizontal ) * VR_RAD2DEG;
}

// The heading of a tracked head or controller, from its forward and up axes.
// A forward axis gives it while it has a horizontal part to speak of. Near
// the vertical that part shrinks to nothing and its yaw to noise, flipping
// half a turn as the axis crosses the vertical, so there the up axis takes
// over: a controller pointing at the floor heads where its top faces, and
// one pointing at the sky where its underside does. Between about 65 and 85
// degrees of pitch the two blend, so the heading never jumps. It is where a
// body faces, not where a shot goes: an aim keeps its forward axis's own yaw.
inline float VR_HeadingDegrees( const vrVec3_t &forward, const vrVec3_t &up ) {
	const float steep = std::fabs( forward.z );
	float blend = ( steep - 0.906f ) / ( 0.996f - 0.906f );
	blend = blend < 0.0f ? 0.0f : ( blend > 1.0f ? 1.0f : blend );
	blend = blend * blend * ( 3.0f - 2.0f * blend );
	float fx = forward.x, fy = forward.y;
	const float flat = std::sqrt( fx * fx + fy * fy );
	if ( flat > 1e-5f ) {
		fx /= flat;
		fy /= flat;
	} else {
		fx = fy = 0.0f;
		blend = 1.0f;
	}
	const float sign = forward.z < 0.0f ? 1.0f : -1.0f;
	float ux = up.x * sign, uy = up.y * sign;
	const float upFlat = std::sqrt( ux * ux + uy * uy );
	if ( upFlat > 1e-5f ) {
		ux /= upFlat;
		uy /= upFlat;
	} else {
		ux = uy = 0.0f;
		blend = 0.0f;
	}
	const float x = fx * ( 1.0f - blend ) + ux * blend;
	const float y = fy * ( 1.0f - blend ) + uy * blend;
	if ( x == 0.0f && y == 0.0f ) {
		return 0.0f;
	}
	return std::atan2( y, x ) * VR_RAD2DEG;
}

// Yaw of the direction an orientation faces, in engine degrees.
inline float VR_QuatYawDegrees( const vrQuat_t &engineOrientation ) {
	return VR_YawDegrees( VR_RotateVector( engineOrientation, VR_Vec3( 1.0f, 0.0f, 0.0f ) ) );
}

// Wraps an angle into [-180, 180).
inline float VR_NormalizeDegrees180( float degrees ) {
	if ( !std::isfinite( degrees ) ) {
		return 0.0f;
	}
	degrees = std::fmod( degrees + 180.0f, 360.0f );
	if ( degrees < 0.0f ) {
		degrees += 360.0f;
	}
	return degrees - 180.0f;
}

/*
====================
Projection

OpenXR XrFovf angles are radians from the view axis, negative to the left
and downwards. The renderer builds its projection from near-plane extents;
the horizontal extent maps to clip-space +X (screen right), which is the
engine's -Y, and the vertical extent to clip-space +Y (screen up).
====================
*/
inline vrFovTangents_t VR_FovTangentsFromAngles( float angleLeft, float angleRight, float angleUp, float angleDown ) {
	vrFovTangents_t fov;
	fov.left = std::tan( angleLeft );
	fov.right = std::tan( angleRight );
	fov.up = std::tan( angleUp );
	fov.down = std::tan( angleDown );
	return fov;
}

// Tangents beyond about 88 degrees off axis would make the projection
// degenerate; a runtime never reports them for a real display.
inline bool VR_FovTangentsValid( const vrFovTangents_t &fov ) {
	const float limit = 30.0f;
	if ( !std::isfinite( fov.left ) || !std::isfinite( fov.right ) || !std::isfinite( fov.up ) || !std::isfinite( fov.down ) ) {
		return false;
	}
	if ( std::fabs( fov.left ) > limit || std::fabs( fov.right ) > limit || std::fabs( fov.up ) > limit || std::fabs( fov.down ) > limit ) {
		return false;
	}
	return fov.left < fov.right && fov.down < fov.up;
}

// The symmetric field of view, in degrees, that encloses an off-axis one.
// Consumers that only estimate (LOD, effects, the light grid) keep working
// from fov_x/fov_y while culling and projection use the exact tangents.
inline void VR_EnclosingFovDegrees( const vrFovTangents_t &fov, float &fovX, float &fovY ) {
	const float halfX = std::fabs( fov.left ) > std::fabs( fov.right ) ? std::fabs( fov.left ) : std::fabs( fov.right );
	const float halfY = std::fabs( fov.down ) > std::fabs( fov.up ) ? std::fabs( fov.down ) : std::fabs( fov.up );
	fovX = 2.0f * std::atan( halfX ) * VR_RAD2DEG;
	fovY = 2.0f * std::atan( halfY ) * VR_RAD2DEG;
}

inline void VR_ProjectionExtents( const vrFovTangents_t &fov, float zNear, float &xmin, float &xmax, float &ymin, float &ymax ) {
	xmin = zNear * fov.left;
	xmax = zNear * fov.right;
	ymin = zNear * fov.down;
	ymax = zNear * fov.up;
}

/*
====================
Eye-image projection

A point seen from an eye, given in the eye's own engine axes (x forward,
y left, z up), lies along tangents x right and y up of the view axis; the
eye's signed fov tangents then place it on that eye's image, with u running
left to right and v top to bottom over 0..1 (the 640x480 GUI convention).
Each eye projecting the same world point gives the stereo pair that fuses
at the point's depth. Points at or behind the eye plane do not project.
====================
*/
struct vrEyeTangent_t {
	bool	inFront;
	float	x, y;		// tangents right and up of the view axis
	float	depth;		// distance along the view axis
};

inline vrEyeTangent_t VR_EyeTangentOf( const vrVec3_t &eyeLocal ) {
	vrEyeTangent_t result = { false, 0.0f, 0.0f, 0.0f };
	const float minimumDepth = 1e-3f;
	if ( !VR_IsFinite( eyeLocal ) || eyeLocal.x < minimumDepth ) {
		return result;
	}
	result.inFront = true;
	result.x = -eyeLocal.y / eyeLocal.x;
	result.y = eyeLocal.z / eyeLocal.x;
	result.depth = eyeLocal.x;
	return result;
}

inline void VR_TangentToImage( const vrFovTangents_t &fov, float tangentX, float tangentY, float &u, float &v ) {
	const float spanX = fov.right - fov.left;
	const float spanY = fov.up - fov.down;
	if ( !( spanX > 1e-6f ) || !( spanY > 1e-6f ) || !std::isfinite( spanX ) || !std::isfinite( spanY )
			|| !std::isfinite( tangentX ) || !std::isfinite( tangentY ) ) {
		u = v = 0.5f;
		return;
	}
	u = ( tangentX - fov.left ) / spanX;
	v = ( fov.up - tangentY ) / spanY;
}

/*
====================
Rotation between directions

The shortest rotation that turns unit vector a onto unit vector b, about
a x b, as the rows of a matrix in the engine's row-vector convention, so
a * m == b. Nearly parallel vectors give the identity; opposite ones have no
single shortest turn and also give the identity, which callers reject.
====================
*/
inline void VR_RotationBetween( const vrVec3_t &a, const vrVec3_t &b, vrVec3_t rows[3] ) {
	const vrVec3_t k = VR_Cross( a, b );
	const float sineSquared = VR_Dot( k, k );
	const float cosine = VR_Dot( a, b );
	float m[3][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
	if ( sineSquared > 1e-12f && cosine > -0.9999f ) {
		// column form R = I + [k]x + [k]x^2 (1 - cos) / sin^2; the rows are its transpose
		const float f = ( 1.0f - cosine ) / sineSquared;
		const float kv[3] = { k.x, k.y, k.z };
		const float cross[3][3] = { { 0.0f, -k.z, k.y }, { k.z, 0.0f, -k.x }, { -k.y, k.x, 0.0f } };
		for ( int i = 0; i < 3; i++ ) {
			for ( int j = 0; j < 3; j++ ) {
				const float squared = kv[i] * kv[j] - ( i == j ? sineSquared : 0.0f );
				m[j][i] = ( i == j ? 1.0f : 0.0f ) + cross[i][j] + f * squared;
			}
		}
	}
	for ( int i = 0; i < 3; i++ ) {
		rows[i] = VR_Vec3( m[i][0], m[i][1], m[i][2] );
	}
}

// v * rows, in the engine's row-vector convention
inline vrVec3_t VR_MultiplyRows( const vrVec3_t &v, const vrVec3_t rows[3] ) {
	return VR_Add( VR_Add( VR_Scale( rows[0], v.x ), VR_Scale( rows[1], v.y ) ), VR_Scale( rows[2], v.z ) );
}

/*
====================
Comfort vignette

How much artificial motion should narrow the view, 0..1: from the player's
speed in units per second (Quake 4 walks at 80 and runs at 160, so a run is
full strength and a slow drift nothing) and from a smooth turn's rate in
degrees per second (120, the default smooth-turn speed, is full strength).
====================
*/
inline float VR_ComfortMotion( float speed, float turnDegreesPerSecond ) {
	const float move = ( speed - 15.0f ) / 145.0f;
	const float turn = ( std::fabs( turnDegreesPerSecond ) - 10.0f ) / 110.0f;
	const float strongest = move > turn ? move : turn;
	return strongest < 0.0f ? 0.0f : ( strongest > 1.0f ? 1.0f : strongest );
}

/*
====================
Zoom

A headset's field of view is fixed, so a weapon's zoom magnifies by narrowing
each eye's frustum instead: its tangents scale by tan(zoomed / 2) over
tan(normal / 2), both horizontal fields of view in degrees. 1 leaves the eye
alone; the scale stops at a third, 3x magnification.
====================
*/
inline float VR_ZoomTangentScale( float zoomedFovDegrees, float normalFovDegrees ) {
	if ( !( zoomedFovDegrees > 0.0f ) || !( normalFovDegrees > 0.0f ) || zoomedFovDegrees >= normalFovDegrees ) {
		return 1.0f;
	}
	const float scale = std::tan( zoomedFovDegrees * 0.5f * VR_DEG2RAD ) / std::tan( normalFovDegrees * 0.5f * VR_DEG2RAD );
	return scale < ( 1.0f / 3.0f ) ? ( 1.0f / 3.0f ) : scale;
}

// Eases the vignette towards its target: in within about a tenth of a second,
// so it is there as motion starts, and out over about a third, so a stop does
// not flash the edges open.
inline float VR_ComfortEase( float current, float target, float seconds ) {
	if ( seconds <= 0.0f ) {
		return current;
	}
	const float settle = target > current ? 0.08f : 0.35f;
	return current + ( target - current ) * ( 1.0f - std::exp( -seconds / settle ) );
}

/*
====================
Room-scale walking through the usercmd

A multiplayer server moves bodies only from usercmds, so there the body
walks after the head the way a stick would move it: towards the head's
horizontal offset from the body (tracking space, units), at up to half of
full input 12 units out. A body moved by usercmds coasts after its input
stops, so the walk starts only beyond 6 units and runs until the head is
within 2: the coast then ends inside the free zone instead of setting off a
walk back. walking carries that state between calls. forward and right are
in the aim frame the usercmd moves along, given the aim's yaw in tracking
space.
====================
*/
inline bool VR_RoomScaleWalkInput( float headX, float headY, float aimYawDegrees, bool &walking, float &forward, float &right ) {
	forward = right = 0.0f;
	const float startRadius = 6.0f;
	const float stopRadius = 2.0f;
	const float ramp = 12.0f;
	const float strongest = 0.5f;
	if ( !std::isfinite( headX ) || !std::isfinite( headY ) || !std::isfinite( aimYawDegrees ) ) {
		walking = false;
		return false;
	}
	const float distance = std::sqrt( headX * headX + headY * headY );
	if ( !std::isfinite( distance ) ) {
		walking = false;
		return false;
	}
	if ( walking ? distance < stopRadius : !( distance > startRadius ) ) {
		walking = false;
		return false;
	}
	walking = true;
	float strength = ( distance - stopRadius ) / ramp;
	strength = ( strength > 1.0f ? 1.0f : strength ) * strongest;
	const float dx = headX / distance;
	const float dy = headY / distance;
	const float c = std::cos( aimYawDegrees * VR_DEG2RAD );
	const float s = std::sin( aimYawDegrees * VR_DEG2RAD );
	// the engine's left is +y; the usercmd moves right
	forward = strength * ( dx * c + dy * s );
	right = -strength * ( -dx * s + dy * c );
	return true;
}

/*
====================
Room-scale catch-up (single player)

How far the body walks after the head this tic: what lies beyond the free
lean radius, but no more than maxStep. A player who walked about the room
while the game was paused, or while the tracking was lost, left the head
metres from the body; walked in one tic, that step skipped the ground
between (a pit, a trigger) and showed as a jump. Capped, the body catches up
over a few tics at a run.
====================
*/
inline float VR_RoomScaleCatchUp( float distance, float freeRadius, float maxStep ) {
	const float beyond = distance - freeRadius;
	if ( !( beyond > 0.0f ) ) {
		return 0.0f;
	}
	return ( maxStep > 0.0f && beyond > maxStep ) ? maxStep : beyond;
}

/*
====================
The third-person model's heading under a tracked aim

The model faces the usercmd yaw, which a hand-held gun sets. Aimed near
straight up or down, that yaw is the hand's roll and swings with every
twitch, and the model in mirrors and shadows spun round. The model follows
the aim's yaw fully up to 55 degrees of pitch, less and less beyond, and not
at all past 80; returns its new yaw, degrees. Shots still follow the aim.
====================
*/
inline float VR_ModelYawFollow( float modelYaw, float aimYaw, float aimPitch ) {
	const float pitch = std::fabs( aimPitch );
	float follow = ( 80.0f - pitch ) / 25.0f;
	follow = follow < 0.0f ? 0.0f : ( follow > 1.0f ? 1.0f : follow );
	return VR_NormalizeDegrees180( modelYaw + VR_NormalizeDegrees180( aimYaw - modelYaw ) * follow );
}

/*
====================
Touchpads pressed by region

Controllers with a touchpad in place of face buttons (Vive wands, Windows
Mixed Reality) press it as one of several buttons by where the thumb rests:
a centre within centreRadius (0 for none), then the nearest of up, down, left
and right. x and y are the pad's -1..1 axes, y up.
====================
*/
enum vrPadRegion_t {
	VR_PAD_NONE = -1,
	VR_PAD_CENTRE,
	VR_PAD_UP,
	VR_PAD_DOWN,
	VR_PAD_LEFT,
	VR_PAD_RIGHT
};

inline int VR_TrackpadRegion( float x, float y, float centreRadius ) {
	if ( !std::isfinite( x ) || !std::isfinite( y ) || !std::isfinite( centreRadius )
			|| ( x == 0.0f && y == 0.0f )
			|| ( centreRadius > 0.0f && x * x + y * y <= centreRadius * centreRadius ) ) {
		return VR_PAD_CENTRE;
	}
	if ( std::fabs( y ) >= std::fabs( x ) ) {
		return y >= 0.0f ? VR_PAD_UP : VR_PAD_DOWN;
	}
	return x > 0.0f ? VR_PAD_RIGHT : VR_PAD_LEFT;
}

/*
====================
Physical crouch

The tracked head lowered well below where it was recentred crouches the
body: from 0.4 m down, and it stands again above 0.3 m, so a head hovering
near the line does not flicker between the two. headDropMetres is positive
downwards.
====================
*/
inline bool VR_PhysicalCrouch( float headDropMetres, bool crouching ) {
	return crouching ? headDropMetres > 0.3f : headDropMetres > 0.4f;
}

/*
====================
Play space (vr_playSpace)

Seated play measures the head from where it was recentred: the head's
height at the recentre becomes the game's standing eye. Standing play
measures it from the floor of a floor-level reference space (STAGE, or
XR_EXT_local_floor's LOCAL_FLOOR) against the player's standing eye height,
so recentring turns and moves the origin but never moves the floor: a
recentre while crouched, sitting or leaning keeps the standing height. A
runtime with neither floor-level space leaves standing play head-relative,
as seated play is. Auto stands when a floor is known and sits otherwise.
====================
*/
enum vrPlaySpaceMode_t {
	VR_PLAY_SPACE_AUTO = 0,
	VR_PLAY_SPACE_SEATED = 1,
	VR_PLAY_SPACE_STANDING = 2
};

enum vrBaseSpace_t {
	VR_BASE_SPACE_LOCAL = 0,		// head-height origin, no floor
	VR_BASE_SPACE_LOCAL_FLOOR,		// XR_EXT_local_floor: LOCAL with its origin on the floor
	VR_BASE_SPACE_STAGE				// the room's floor-level play area
};

typedef struct vrPlaySpaceChoice_s {
	vrBaseSpace_t	space;
	bool			standing;		// heights measured from the floor
	bool			fallback;		// standing was asked for and no floor is known
} vrPlaySpaceChoice_t;

inline vrPlaySpaceChoice_t VR_ChoosePlaySpace( int mode, bool haveStage, bool haveLocalFloor ) {
	vrPlaySpaceChoice_t choice;
	choice.space = VR_BASE_SPACE_LOCAL;
	choice.standing = false;
	choice.fallback = false;
	if ( mode == VR_PLAY_SPACE_SEATED ) {
		return choice;
	}
	if ( haveStage ) {
		choice.space = VR_BASE_SPACE_STAGE;
	} else if ( haveLocalFloor ) {
		choice.space = VR_BASE_SPACE_LOCAL_FLOOR;
	} else {
		choice.fallback = mode == VR_PLAY_SPACE_STANDING;
		return choice;
	}
	choice.standing = true;
	return choice;
}

// The plausible range of a standing eye height, in metres.
static const float VR_STANDING_HEIGHT_MIN = 0.8f;
static const float VR_STANDING_HEIGHT_MAX = 2.3f;
// The lowest head a standing eye height is learned from.
static const float VR_STANDING_LEARN_MIN = 1.0f;

/*
====================
VR_StandingReference

The height, in the base space's metres, that the game's standing eye stands
for. Head-relative play (no floor) takes the head's height at the recentre.
Standing play takes the calibrated standing eye height (vr_standingHeight);
an uncalibrated one (outside the plausible range, 0 by default) is learned
from the head at this recentre, and *learned reports that the caller should
store it. A head below a metre is nobody standing: a headset on a desk, or
a player still sitting down. That recentre stands where the head is, as
seated play does, and leaves the height to be learned by a later one.
====================
*/
inline float VR_StandingReference( bool standing, float headHeight, float calibrated, bool &learned ) {
	learned = false;
	const bool headFinite = std::isfinite( headHeight );
	if ( !standing ) {
		return headFinite ? headHeight : 0.0f;
	}
	if ( std::isfinite( calibrated ) && calibrated >= VR_STANDING_HEIGHT_MIN && calibrated <= VR_STANDING_HEIGHT_MAX ) {
		return calibrated;
	}
	if ( !headFinite ) {
		return 0.0f;
	}
	if ( !( headHeight >= VR_STANDING_LEARN_MIN ) ) {
		return headHeight;
	}
	learned = true;
	return headHeight > VR_STANDING_HEIGHT_MAX ? VR_STANDING_HEIGHT_MAX : headHeight;
}

/*
====================
Two-handed aim

The off hand steadies the gun when its palm closes in front of the weapon
hand, close to the line the gun points along: a foregrip's reach, up to
0.65 m ahead and within 0.2 m of the aim (both in metres, scaled to units).
====================
*/
inline bool VR_OffHandOnForegrip( const vrVec3_t &weaponPalm, const vrVec3_t &aimForward,
		const vrVec3_t &offPalm, float unitsPerMetre ) {
	if ( !VR_IsFinite( weaponPalm ) || !VR_IsFinite( aimForward ) || !VR_IsFinite( offPalm )
			|| !std::isfinite( unitsPerMetre ) || !( unitsPerMetre > 0.0f ) ) {
		return false;
	}
	const vrVec3_t reach = VR_Sub( offPalm, weaponPalm );
	const float along = VR_Dot( reach, aimForward );
	if ( along < 0.05f * unitsPerMetre || along > 0.65f * unitsPerMetre ) {
		return false;
	}
	return VR_Length( VR_Sub( reach, VR_Scale( aimForward, along ) ) ) < 0.2f * unitsPerMetre;
}

// The gun held in both hands points from the rear palm through the front
// one. It keeps the weapon hand's roll: left comes from that hand's up, so
// tilting the rear wrist still cants the gun. Rows are forward, left, up.
// False when the palms coincide.
inline bool VR_TwoHandedAxis( const vrVec3_t &rearPalm, const vrVec3_t &frontPalm, const vrVec3_t &rearUp, vrVec3_t rows[3] ) {
	vrVec3_t forward = VR_Sub( frontPalm, rearPalm );
	const float length = VR_Length( forward );
	if ( length < 1e-3f ) {
		return false;
	}
	forward = VR_Scale( forward, 1.0f / length );
	vrVec3_t left = VR_Cross( rearUp, forward );
	float leftLength = VR_Length( left );
	if ( leftLength < 1e-3f ) {
		// the rear hand's up runs along the gun: take the world's
		left = VR_Cross( VR_Vec3( 0.0f, 0.0f, 1.0f ), forward );
		leftLength = VR_Length( left );
		if ( leftLength < 1e-3f ) {
			left = VR_Vec3( 0.0f, 1.0f, 0.0f );
			leftLength = 1.0f;
		}
	}
	left = VR_Scale( left, 1.0f / leftLength );
	rows[0] = forward;
	rows[1] = left;
	rows[2] = VR_Cross( forward, left );
	return true;
}

/*
====================
Two-handed pistol grip (Blaster)

Unlike a rifle whose foregrip lies ahead of the trigger hand, a pistol is
steadied with the off hand cupped right around or beneath the weapon hand's
grip (within ~22 cm to account for controller rings). Pointing rear-palm to
front-palm would twist the pistol sideways, so instead we capture the
relative orientation between the two hands at the instant the off hand closes
on the grip and blend both hands' rotations (zero snap on grab, 1:1 tracking
when both wrists move together, half the single-hand tremor).
====================
*/
inline bool VR_OffHandOnPistolGrip( const vrVec3_t &weaponPalm, const vrVec3_t &offPalm, float unitsPerMetre ) {
	if ( !VR_IsFinite( weaponPalm ) || !VR_IsFinite( offPalm )
			|| !std::isfinite( unitsPerMetre ) || !( unitsPerMetre > 0.0f ) ) {
		return false;
	}
	return VR_Length( VR_Sub( offPalm, weaponPalm ) ) <= 0.22f * unitsPerMetre;
}

inline vrQuat_t VR_PistolGripOffset( const vrVec3_t weaponAxis[3], const vrVec3_t offAxis[3] ) {
	const vrQuat_t wq = VR_AxisToQuat( weaponAxis );
	const vrQuat_t oq = VR_AxisToQuat( offAxis );
	return VR_QuatNormalize( VR_QuatMultiply( VR_QuatConjugate( oq ), wq ) );
}

inline bool VR_PistolTwoHandedAxis( const vrVec3_t weaponAxis[3], const vrVec3_t offAxis[3],
		const vrQuat_t &gripOffset, vrVec3_t outAxis[3], float offHandWeight = 0.5f ) {
	for ( int i = 0; i < 3; i++ ) {
		if ( !VR_IsFinite( weaponAxis[i] ) || !VR_IsFinite( offAxis[i] ) ) {
			return false;
		}
	}
	const vrQuat_t wq = VR_AxisToQuat( weaponAxis );
	const vrQuat_t oq = VR_AxisToQuat( offAxis );
	const vrQuat_t driven = VR_QuatNormalize( VR_QuatMultiply( oq, VR_QuatNormalize( gripOffset ) ) );
	const float w = !std::isfinite( offHandWeight ) ? 0.5f : ( offHandWeight < 0.0f ? 0.0f : ( offHandWeight > 1.0f ? 1.0f : offHandWeight ) );
	const float dot = wq.x * driven.x + wq.y * driven.y + wq.z * driven.z + wq.w * driven.w;
	const float sign = dot < 0.0f ? -1.0f : 1.0f;
	const vrQuat_t blended = VR_QuatNormalize( {
		wq.x + ( sign * driven.x - wq.x ) * w,
		wq.y + ( sign * driven.y - wq.y ) * w,
		wq.z + ( sign * driven.z - wq.z ) * w,
		wq.w + ( sign * driven.w - wq.w ) * w
	} );
	VR_QuatToAxis( blended, outAxis );
	return true;
}

/*
====================
Turning

A snap turn fires once when the stick passes the press threshold and re-arms
only after it falls back below the release threshold, so holding the stick
turns exactly once. Pushing the stick right (positive X) turns right, which
is a negative engine yaw.
====================
*/
struct vrSnapTurnState_t {
	bool latched;
};

inline float VR_SnapTurn( vrSnapTurnState_t &state, float stickX, float stepDegrees,
		float pressThreshold = 0.75f, float releaseThreshold = 0.35f ) {
	if ( !std::isfinite( stickX ) ) {
		return 0.0f;
	}
	const float magnitude = std::fabs( stickX );
	if ( state.latched ) {
		if ( magnitude < releaseThreshold ) {
			state.latched = false;
		}
		return 0.0f;
	}
	if ( magnitude < pressThreshold ) {
		return 0.0f;
	}
	state.latched = true;
	return stickX > 0.0f ? -stepDegrees : stepDegrees;
}

inline float VR_ApplyDeadzone( float value, float deadzone ) {
	if ( !std::isfinite( value ) ) {
		return 0.0f;
	}
	const float magnitude = std::fabs( value );
	if ( magnitude <= deadzone || deadzone >= 1.0f ) {
		return 0.0f;
	}
	const float scaled = ( magnitude - deadzone ) / ( 1.0f - deadzone );
	const float clamped = scaled > 1.0f ? 1.0f : scaled;
	return value < 0.0f ? -clamped : clamped;
}

inline float VR_SmoothTurn( float stickX, float degreesPerSecond, float deltaSeconds, float deadzone ) {
	if ( !std::isfinite( deltaSeconds ) || deltaSeconds <= 0.0f ) {
		return 0.0f;
	}
	return -VR_ApplyDeadzone( stickX, deadzone ) * degreesPerSecond * deltaSeconds;
}

/*
====================
Head offset

Limits how far the tracked head may move horizontally away from the
player's collision centre, in engine units; vertical motion (leaning,
crouching in place) is kept.
====================
*/
inline vrVec3_t VR_ClampHorizontalOffset( const vrVec3_t &offset, float maxRadius ) {
	if ( !VR_IsFinite( offset ) ) {
		return VR_Vec3( 0.0f, 0.0f, 0.0f );
	}
	const float radius = std::sqrt( offset.x * offset.x + offset.y * offset.y );
	if ( maxRadius < 0.0f || radius <= maxRadius || radius <= 0.0f ) {
		return offset;
	}
	const float scale = maxRadius / radius;
	return VR_Vec3( offset.x * scale, offset.y * scale, offset.z );
}

/*
====================
Eye composition

Places a tracked pose (engine axes and units, relative to the tracking
origin) in the world, given the world position of the tracking origin and
the yaw of the player's body.
====================
*/
inline void VR_ComposeWorldPose( const vrVec3_t &originWorld, float bodyYawDegrees,
		const vrVec3_t &poseOffset, const vrQuat_t &poseOrientation,
		vrVec3_t &outPosition, vrQuat_t &outOrientation ) {
	const vrQuat_t body = VR_YawQuat( bodyYawDegrees );
	outPosition = VR_Add( originWorld, VR_RotateVector( body, poseOffset ) );
	outOrientation = VR_QuatNormalize( VR_QuatMultiply( body, poseOrientation ) );
}

/*
====================
Quad intersection

Intersects a ray with a quad layer, both in the same space (OpenXR axes).
The quad faces its local +Z; u runs left to right and v top to bottom, which
is the 640x480 GUI convention.
====================
*/
struct vrQuadHit_t {
	bool	hit;
	float	u, v;
	float	distance;
};

inline vrQuadHit_t VR_RayQuadIntersect( const vrVec3_t &rayOrigin, const vrVec3_t &rayDirection,
		const vrVec3_t &quadCenter, const vrQuat_t &quadOrientation, float width, float height ) {
	vrQuadHit_t result = { false, 0.0f, 0.0f, 0.0f };
	if ( !VR_IsFinite( rayOrigin ) || !VR_IsFinite( rayDirection ) || width <= 0.0f || height <= 0.0f ) {
		return result;
	}
	const vrQuat_t orientation = VR_QuatNormalize( quadOrientation );
	const vrVec3_t normal = VR_RotateVector( orientation, VR_Vec3( 0.0f, 0.0f, 1.0f ) );
	const float denominator = VR_Dot( rayDirection, normal );
	// only rays travelling into the visible face count
	if ( denominator > -1e-6f ) {
		return result;
	}
	const float t = VR_Dot( VR_Sub( quadCenter, rayOrigin ), normal ) / denominator;
	if ( !std::isfinite( t ) || t < 0.0f ) {
		return result;
	}
	const vrVec3_t point = VR_Add( rayOrigin, VR_Scale( rayDirection, t ) );
	const vrVec3_t local = VR_RotateVector( VR_QuatConjugate( orientation ), VR_Sub( point, quadCenter ) );
	const float u = local.x / width + 0.5f;
	const float v = 0.5f - local.y / height;
	if ( u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f ) {
		return result;
	}
	result.hit = true;
	result.u = u;
	result.v = v;
	result.distance = t;
	return result;
}

/*
====================
Headset services

vr_refreshRate asks for the fastest refresh rate the headset offers up to the
player's choice; a choice below every offered rate takes the slowest, and 0
(or a non-finite value) asks for nothing, keeping the headset's own rate.
Offered rates come from the runtime in any order. Returns 0 when nothing is
asked for.
====================
*/
inline float VR_ChooseRefreshRate( float requested, const float *offered, int count ) {
	if ( !std::isfinite( requested ) || requested <= 0.0f || offered == 0 || count <= 0 ) {
		return 0.0f;
	}
	float best = 0.0f;
	float slowest = 0.0f;
	for ( int i = 0; i < count; i++ ) {
		const float rate = offered[i];
		if ( !std::isfinite( rate ) || rate <= 0.0f ) {
			continue;
		}
		if ( slowest <= 0.0f || rate < slowest ) {
			slowest = rate;
		}
		// a rate within half a hertz of the choice counts as it (90 asks for 90.0003)
		if ( rate <= requested + 0.5f && rate > best ) {
			best = rate;
		}
	}
	return best > 0.0f ? best : slowest;
}

// vr_performanceLevel as an XrPerfSettingsLevelEXT (0 power savings, 25
// sustained low, 50 sustained high), or -1 for 0: the runtime decides.
// Boost is for short bursts and is never held.
inline int VR_PerformanceSettingsLevel( int choice ) {
	switch ( choice ) {
		case 1: return 0;
		case 2: return 25;
		case 3: return 50;
		default: return -1;
	}
}

/*
====================
The player's own body (vr_body)

The headset shows the player a body under the tracked head: a torso that
hangs from the neck, legs that reach the floor and arms that reach the hands.
The pieces below are the geometry of it, free of any model.
====================
*/

// How a limb of two bones reaches from start to end. joint is where the
// bones meet (the elbow or knee), on the side pole points to. A target
// farther than both bones stretches the first one: the joint stays the second
// bone's length from the end, so whatever is fixed to the end (a hand on a
// gun, a foot on the floor) keeps its place. A target nearer than the bones'
// difference folds the limb as far as it goes.
struct vrTwoBone_t {
	vrVec3_t joint;
	bool reached;		// false when the limb had to stretch or could not fold
};

inline vrTwoBone_t VR_SolveTwoBone( const vrVec3_t &start, const vrVec3_t &end, const vrVec3_t &pole, float length0, float length1 ) {
	vrTwoBone_t result;
	result.reached = true;
	if ( !VR_IsFinite( start ) || !VR_IsFinite( end ) || !std::isfinite( length0 ) || !std::isfinite( length1 )
			|| !( length0 > 0.0f ) || !( length1 > 0.0f ) ) {
		result.joint = VR_IsFinite( end ) ? end : VR_Vec3( 0.0f, 0.0f, 0.0f );
		result.reached = false;
		return result;
	}
	const vrVec3_t safePole = VR_IsFinite( pole ) ? pole : VR_Vec3( 0.0f, 0.0f, -1.0f );
	vrVec3_t along = VR_Sub( end, start );
	float distance = VR_Length( along );
	if ( !( distance > 1e-4f ) || !std::isfinite( distance ) ) {
		// start and end coincide: fold along the pole
		const float poleLength = VR_Length( safePole );
		const vrVec3_t direction = poleLength > 1e-6f ? VR_Scale( safePole, 1.0f / poleLength ) : VR_Vec3( 0.0f, 0.0f, -1.0f );
		result.joint = VR_Add( end, VR_Scale( direction, length1 ) );
		result.reached = false;
		return result;
	}
	along = VR_Scale( along, 1.0f / distance );
	if ( distance >= length0 + length1 ) {
		result.joint = VR_Sub( end, VR_Scale( along, length1 ) );
		result.reached = distance <= length0 + length1 + 1e-3f;
		return result;
	}
	const float folded = std::fabs( length0 - length1 );
	float reach = distance;
	if ( reach < folded + 1e-3f ) {
		reach = folded + 1e-3f;
		result.reached = false;
	}
	// the joint lies on the circle both bones' spheres share
	const float a = ( length0 * length0 - length1 * length1 + reach * reach ) / ( 2.0f * reach );
	const float heightSquared = length0 * length0 - a * a;
	const float height = heightSquared > 0.0f ? std::sqrt( heightSquared ) : 0.0f;
	vrVec3_t bend = VR_Sub( safePole, VR_Scale( along, VR_Dot( safePole, along ) ) );
	float bendLength = VR_Length( bend );
	if ( !( bendLength >= 1e-4f ) ) {
		// the pole runs along the limb: any side will do, so take the one nearest straight down
		bend = VR_Sub( VR_Vec3( 0.0f, 0.0f, -1.0f ), VR_Scale( along, -along.z ) );
		bendLength = VR_Length( bend );
		if ( !( bendLength >= 1e-4f ) ) {
			bend = VR_Vec3( 1.0f, 0.0f, 0.0f );
			bendLength = 1.0f;
		}
	}
	bend = VR_Scale( bend, 1.0f / bendLength );
	// measured from the end when the limb could not fold far enough, so the end keeps its place
	if ( result.reached ) {
		result.joint = VR_Add( VR_Add( start, VR_Scale( along, a ) ), VR_Scale( bend, height ) );
	} else {
		result.joint = VR_Add( VR_Sub( end, VR_Scale( along, reach - a ) ), VR_Scale( bend, height ) );
	}
	return result;
}

// The torso's heading after the head's. A neck turns freely to either side;
// beyond freeDegrees the torso comes round with the head. While the player
// walks, the torso lines up with the head at alignDegreesPerSecond, as a
// walking body faces where it goes.
inline float VR_BodyYawFollow( float bodyYaw, float headYaw, float freeDegrees, float alignDegreesPerSecond, float seconds ) {
	if ( !std::isfinite( bodyYaw ) || !std::isfinite( headYaw ) ) {
		return 0.0f;
	}
	float delta = VR_NormalizeDegrees180( headYaw - bodyYaw );
	if ( delta > freeDegrees ) {
		bodyYaw += delta - freeDegrees;
		delta = freeDegrees;
	} else if ( delta < -freeDegrees ) {
		bodyYaw += delta + freeDegrees;
		delta = -freeDegrees;
	}
	if ( alignDegreesPerSecond > 0.0f && seconds > 0.0f ) {
		const float step = alignDegreesPerSecond * seconds;
		if ( std::fabs( delta ) <= step ) {
			bodyYaw += delta;
		} else {
			bodyYaw += delta > 0.0f ? step : -step;
		}
	}
	return VR_NormalizeDegrees180( bodyYaw );
}

// Where the neck turns, from the tracked head (the point between the eyes
// and its forward and up axes): the eyes sit ahead of and above the top of
// the spine, so a head that looks down swings forward over a chest that
// stays where it was.
const float VR_NECK_BEHIND_EYES_METRES = 0.08f;
const float VR_NECK_BELOW_EYES_METRES = 0.075f;
// How far behind the neck it hangs from the body is drawn, in metres, from
// the head's forward axis. Without a head on its shoulders, a body exactly
// under the eyes shows the player the inside of its own collar, and a chest
// in armour reaches further forward than the eyes above it, so a look
// straight down met the chest plate and never the feet. The body therefore
// stands a little back, and eases further back as the head tips from about
// 25 to 65 degrees down, where a look down finds a chest, a belt and feet.
const float VR_BODY_SETBACK_METRES = 0.10f;
const float VR_BODY_SETBACK_DOWN_METRES = 0.26f;

inline float VR_BodySetback( const vrVec3_t &headForward ) {
	float down = ( -headForward.z - 0.42f ) / ( 0.90f - 0.42f );
	if ( !std::isfinite( down ) || down < 0.0f ) {
		down = 0.0f;
	} else if ( down > 1.0f ) {
		down = 1.0f;
	}
	down = down * down * ( 3.0f - 2.0f * down );
	return VR_BODY_SETBACK_METRES + ( VR_BODY_SETBACK_DOWN_METRES - VR_BODY_SETBACK_METRES ) * down;
}

inline vrVec3_t VR_NeckFromHead( const vrVec3_t &head, const vrVec3_t &forward, const vrVec3_t &up, float unitsPerMetre ) {
	return VR_Sub( VR_Sub( head, VR_Scale( forward, VR_NECK_BEHIND_EYES_METRES * unitsPerMetre ) ),
		VR_Scale( up, VR_NECK_BELOW_EYES_METRES * unitsPerMetre ) );
}

// The scale that brings a character model's eyes to the game's eye height.
// Quake 4's marine stands taller than the camera that plays him; drawn full
// size under a headset he would have to squat to fit beneath the player's
// eyes. modelEyeHeight is the model's own eye height above its feet.
inline float VR_BodyScale( float eyeHeight, float modelEyeHeight ) {
	if ( !( eyeHeight > 0.0f ) || !( modelEyeHeight > 0.0f ) ) {
		return 1.0f;
	}
	const float scale = eyeHeight / modelEyeHeight;
	return scale < 0.6f ? 0.6f : ( scale > 1.2f ? 1.2f : scale );
}

#endif /* !__VR_MATH_CORE_H__ */
