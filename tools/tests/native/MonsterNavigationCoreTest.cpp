// Copyright (C) 2026 DarkMatter Productions.
// Native regression tests exercising the real production implementations of:
// - idWinding2D::ExpandForAxialBox (degenerate/collinear winding safety + axial bevels)
// - SegmentIntersectsWinding2D & LineIntersectsWall (Cyrus-Beck clipping & sign preservation)
// - SaturatingTravelTime (no 16-bit AAS travel-time wraparound)
// - idAASFileLocal::PushPointIntoAreaNum (multi-pass convergence in acute corners)
// - idActor::CheckFOV (ang == -1.0f close-range peripheral vision vs explicit attack cones)
// - idAI::GetPredictedAimDirOffset (quadratic + |a|<1e-4 linear fallback + 2.5s lead clamp)
// - idAI::PredictPath (step-ups: two raises per slide climb short-riser stairs, a tall face
//   still blocks, and a blocked climb stops on the tread it reached)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#define ID_INLINE inline
#define ON_EPSILON 0.1f
#define CM_BOX_EPSILON 1.0f

static inline int FLOATSIGNBITSET( float f ) {
	uint32_t bits = 0;
	std::memcpy( &bits, &f, sizeof( bits ) );
	return static_cast<int>( bits >> 31 );
}
static inline int FLOATSIGNBITNOTSET( float f ) {
	return FLOATSIGNBITSET( f ) ^ 1;
}
static inline int INTSIGNBITSET( int i ) {
	return static_cast<int>( static_cast<uint32_t>( i ) >> 31 );
}

template <typename T> static inline T Min( T a, T b ) { return a < b ? a : b; }
template <typename T> static inline T Max( T a, T b ) { return a > b ? a : b; }
template <typename T> static inline T Square( T x ) { return x * x; }

static constexpr float DEG2RAD( float a ) { return a * ( 3.14159265358979323846f / 180.0f ); }

#ifdef INFINITY
#undef INFINITY
#endif

struct idMath {
	static constexpr float INFINITY = 1e30f;
	static inline float Fabs( float f ) { return std::fabs( f ); }
	static inline float Sqrt( float f ) { return std::sqrt( f ); }
	static inline float Cos( float f ) { return std::cos( f ); }
	static inline float ClampFloat( float minVal, float maxVal, float val ) {
		return val < minVal ? minVal : ( val > maxVal ? maxVal : val );
	}
};

struct idVec2 {
	float x = 0.0f, y = 0.0f;
	idVec2() = default;
	idVec2( float x_, float y_ ) : x( x_ ), y( y_ ) {}
	idVec2 operator+( const idVec2 &o ) const { return { x + o.x, y + o.y }; }
	idVec2 operator-( const idVec2 &o ) const { return { x - o.x, y - o.y }; }
	idVec2 operator*( float s ) const { return { x * s, y * s }; }
	float operator*( const idVec2 &o ) const { return x * o.x + y * o.y; }
	float LengthSqr() const { return x * x + y * y; }
	float Normalize() {
		const float len = std::sqrt( LengthSqr() );
		if ( len > 0.0f ) {
			const float inv = 1.0f / len;
			x *= inv;
			y *= inv;
		}
		return len;
	}
};

struct idVec3 {
	float x = 0.0f, y = 0.0f, z = 0.0f;
	idVec3() = default;
	idVec3( float x_, float y_, float z_ ) : x( x_ ), y( y_ ), z( z_ ) {}
	void Zero() { x = y = z = 0.0f; }
	idVec2 &ToVec2() { return *reinterpret_cast<idVec2 *>( this ); }
	const idVec2 &ToVec2() const { return *reinterpret_cast<const idVec2 *>( this ); }
	idVec3 operator+( const idVec3 &o ) const { return { x + o.x, y + o.y, z + o.z }; }
	idVec3 operator-( const idVec3 &o ) const { return { x - o.x, y - o.y, z - o.z }; }
	idVec3 &operator-=( const idVec3 &o ) { x -= o.x; y -= o.y; z -= o.z; return *this; }
	idVec3 &operator+=( const idVec3 &o ) { x += o.x; y += o.y; z += o.z; return *this; }
	idVec3 &operator*=( float s ) { x *= s; y *= s; z *= s; return *this; }
	idVec3 operator*( float s ) const { return { x * s, y * s, z * s }; }
	float operator*( const idVec3 &o ) const { return x * o.x + y * o.y + z * o.z; }
	float LengthSqr() const { return x * x + y * y + z * z; }
	float LengthFast() const { return std::sqrt( LengthSqr() ); }
	float Normalize() {
		const float len = std::sqrt( LengthSqr() );
		if ( len > 0.0f ) {
			const float inv = 1.0f / len;
			x *= inv;
			y *= inv;
			z *= inv;
		}
		return len;
	}
	// as idVec3::ProjectOntoPlane in idlib
	void ProjectOntoPlane( const idVec3 &normal, const float overBounce = 1.0f ) {
		float backoff = *this * normal;
		if ( overBounce != 1.0f ) {
			if ( backoff < 0.0f ) {
				backoff *= overBounce;
			} else {
				backoff /= overBounce;
			}
		}
		*this -= normal * backoff;
	}
};

static inline idVec3 operator*( float s, const idVec3 &v ) { return { v.x * s, v.y * s, v.z * s }; }

struct idPlane {
	float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f;
	idPlane() = default;
	idPlane( const idVec3 &n, float dist ) : a( n.x ), b( n.y ), c( n.z ), d( -dist ) {}
	idVec3 Normal() const { return { a, b, c }; }
	float Distance( const idVec3 &v ) const { return a * v.x + b * v.y + c * v.z + d; }
};

#include "src/idlib/geometry/Winding2D.h"

struct idTypeInfo {};

struct StubEntityPhysics {
	idVec3 gravity = { 0.0f, 0.0f, -1066.0f };
	const idVec3 &GetGravity() const { return gravity; }
};

struct idEntity {
	StubEntityPhysics entityPhysics;
	const StubEntityPhysics *GetPhysics() const { return &entityPhysics; }
	bool IsType( const idTypeInfo & ) const { return false; }
};
struct obstacle_t {
	idVec2 bounds[2];
	idWinding2D winding;
	idEntity *entity = nullptr;
	bool fakePlayerForwardObstacle = false;
};

struct aasArea_t {
	int numFaces = 0;
	int firstFace = 0;
};
struct aasFace_t {
	int planeNum = 0;
};

// idList stand-in: the extracted code calls Num() exactly as production does.
template <typename T>
struct TestList : std::vector<T> {
	int Num() const { return static_cast<int>( this->size() ); }
};

class idAASFileLocal {
public:
	TestList<aasArea_t> areas;
	std::vector<int> faceIndex;
	std::vector<aasFace_t> faces;
	std::vector<idPlane> planeList;
	void PushPointIntoAreaNum( int areaNum, idVec3 &point ) const;
};

struct StubPhysics {
	idVec3 gravityNormal = { 0.0f, 0.0f, -1.0f };
	const idVec3 &GetGravityNormal() const { return gravityNormal; }
};

class idActor {
public:
	StubPhysics physics;
	bool hasPhysics = true;
	idVec3 eyePos = { 0.0f, 0.0f, 64.0f };
	idVec3 viewAxis[3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
	float fovDot = 0.70710678f;			// 90 deg cone (+/-45 deg)
	float fovCloseDot = 0.0f;			// 180 deg close peripheral cone (+/-90 deg)
	float fovCloseRange = 200.0f;
	const StubPhysics *GetPhysics() const { return hasPhysics ? &physics : nullptr; }
	idVec3 GetEyePosition() const { return eyePos; }
	bool CheckFOV( const idVec3 &pos, float ang = -1.0f ) const;
};

// idAI::PredictPath stand-ins, with the same names and fields as production.
enum moveType_t { MOVETYPE_ANIM, MOVETYPE_FLY };

struct StubMoveFlags {
	bool noGravity = false;
};

struct StubMove {
	moveType_t moveType = MOVETYPE_ANIM;
	StubMoveFlags fl;
};

struct idAASSettings {
	idVec3 gravity = { 0.0f, 0.0f, -1066.0f };
	idVec3 gravityDir = { 0.0f, 0.0f, -1.0f };
	idVec3 invGravityDir = { 0.0f, 0.0f, 1.0f };
	float maxStepHeight = 16.0f;		// every stock AAS type in aas.def
	float minFloorCos = 0.7f;
};

class idAAS {
public:
	idAASSettings settings;
	const idAASSettings *GetSettings() const { return &settings; }
};

enum {
	SE_BLOCKED			= 1 << 0,
	SE_ENTER_LEDGE_AREA	= 1 << 1,
	SE_ENTER_OBSTACLE	= 1 << 2,
	SE_FALL				= 1 << 3,
	SE_LAND				= 1 << 4
};

struct predictedPath_t {
	idVec3 endPos;
	idVec3 endVelocity;
	idVec3 endNormal;
	int endTime = 0;
	int endEvent = 0;
	const idEntity *blockingEntity = nullptr;
};

struct pathTrace_t {
	float fraction = 1.0f;
	idVec3 endPos;
	idVec3 normal;
	const idEntity *blockingEntity = nullptr;
};

const float OVERCLIP = 1.001f;		// as in AI_pathing.cpp
const int MAX_FRAME_SLIDE = 5;
static const idVec3 DEFAULT_GRAVITY_VEC3( 0.0f, 0.0f, -1066.0f );

struct StubCVarBool {
	bool GetBool() const { return false; }
};
static StubCVarBool ai_debugMove;

struct idVec4 {
	float x, y, z, w;
};
static const idVec4 colorRed = { 1.0f, 0.0f, 0.0f, 1.0f };

struct StubRenderWorld {
	void DebugLine( const idVec4 &, const idVec3 &, const idVec3 & ) {}
};
static StubRenderWorld gStubRenderWorld;
static StubRenderWorld *gameRenderWorld = &gStubRenderWorld;

// The test world: solid axial boxes already grown by the monster's bounds, so the trace sweeps
// the origin as a point. Moving along a face is not a hit, as with a clip trace resting on it.
struct TestSolid {
	idVec3 mins;
	idVec3 maxs;
};
static std::vector<TestSolid> gPathWorld;
static int gPathStartSolid = 0;
static idEntity gPathWorldEntity;

static float AxisValue( const idVec3 &v, int axis ) {
	return axis == 0 ? v.x : ( axis == 1 ? v.y : v.z );
}

static void SetAxisValue( idVec3 &v, int axis, float value ) {
	( axis == 0 ? v.x : ( axis == 1 ? v.y : v.z ) ) = value;
}

bool PathTrace( const idEntity *, const idAAS *, const idVec3 &start, const idVec3 &end, int, pathTrace_t &trace, predictedPath_t &, const idEntity * = nullptr ) {
	const float touchEpsilon = 1e-3f;
	const idVec3 dir = end - start;

	trace.fraction = 1.0f;
	trace.endPos = end;
	trace.normal.Zero();
	trace.blockingEntity = nullptr;

	for ( const TestSolid &solid : gPathWorld ) {
		float enter = -std::numeric_limits<float>::infinity();
		float leave = std::numeric_limits<float>::infinity();
		int enterAxis = -1;
		float enterNormal = 0.0f;
		bool miss = false;
		for ( int axis = 0; axis < 3 && !miss; axis++ ) {
			const float s = AxisValue( start, axis );
			const float d = AxisValue( dir, axis );
			const float lo = AxisValue( solid.mins, axis );
			const float hi = AxisValue( solid.maxs, axis );
			if ( std::fabs( d ) < 1e-6f ) {
				miss = ( s <= lo + touchEpsilon || s >= hi - touchEpsilon );
				continue;
			}
			float t0 = ( lo - s ) / d;
			float t1 = ( hi - s ) / d;
			float normal = -1.0f;
			if ( t0 > t1 ) {
				std::swap( t0, t1 );
				normal = 1.0f;
			}
			if ( t0 > enter ) {
				enter = t0;
				enterAxis = axis;
				enterNormal = normal;
			}
			leave = std::min( leave, t1 );
		}
		// a hit must enter before the best one so far and before the end point
		if ( miss || enterAxis < 0 || enter >= leave || leave <= 1e-6f || enter >= trace.fraction ) {
			continue;
		}
		trace.normal.Zero();
		SetAxisValue( trace.normal, enterAxis, enterNormal );
		trace.blockingEntity = &gPathWorldEntity;
		if ( enter < -1e-4f ) {
			gPathStartSolid++;
			trace.fraction = 0.0f;
			trace.endPos = start;
			continue;
		}
		trace.fraction = enter > 0.0f ? enter : 0.0f;
		trace.endPos = start + dir * trace.fraction;
		SetAxisValue( trace.endPos, enterAxis, AxisValue( enterNormal < 0.0f ? solid.mins : solid.maxs, enterAxis ) );
	}
	return false;
}

class idAI : public idEntity {
public:
	StubMove move;
	static const idTypeInfo &GetClassType() {
		static const idTypeInfo info{};
		return info;
	}
	void GetPredictedAimDirOffset( const idVec3 &source, const idVec3 &target, float projectileSpeed, const idVec3 &targetVelocity, idVec3 &offset ) const;
	static bool PredictPath( const idEntity *ent, const idAAS *aas, const idVec3 &start, const idVec3 &velocity, int totalTime, int frameTime, int stopEvent, predictedPath_t &path, const idEntity *ignore = nullptr );
};

#ifndef MONSTER_NAV_TEST_INCLUDE
#define MONSTER_NAV_TEST_INCLUDE "MonsterNavUnderTest.inc"
#endif
#include MONSTER_NAV_TEST_INCLUDE

static int gFailures = 0;
static void Check( bool cond, const char *label ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", label );
		++gFailures;
	}
}

static idWinding2D MakeCWBox( float minX, float minY, float maxX, float maxY ) {
	idWinding2D w;
	w.AddPoint( { minX, minY } );
	w.AddPoint( { minX, maxY } );
	w.AddPoint( { maxX, maxY } );
	w.AddPoint( { maxX, minY } );
	return w;
}

static void TestWinding2DExpand() {
	const idVec2 box[2] = { { -16.0f, -16.0f }, { 16.0f, 16.0f } };

	// Empty, single-point, and duplicate-point windings must clear cleanly without OOB.
	{
		idWinding2D empty;
		empty.ExpandForAxialBox( box );
		Check( empty.GetNumPoints() == 0, "ExpandForAxialBox: empty winding" );

		idWinding2D single;
		single.AddPoint( { 5.0f, 5.0f } );
		single.ExpandForAxialBox( box );
		Check( single.GetNumPoints() == 0, "ExpandForAxialBox: 1-point winding" );

		idWinding2D dup;
		dup.AddPoint( { 5.0f, 5.0f } );
		dup.AddPoint( { 5.0f, 5.0f } );
		dup.AddPoint( { 5.01f, 5.0f } );
		dup.ExpandForAxialBox( box );
		Check( dup.GetNumPoints() == 0, "ExpandForAxialBox: coincident vertices" );
	}

	// Axis-aligned CW square [0..10] x [0..10] expanded by [-16..16] -> [-16..26] x [-16..26].
	{
		idWinding2D sq = MakeCWBox( 0.0f, 0.0f, 10.0f, 10.0f );
		sq.ExpandForAxialBox( box );
		Check( sq.GetNumPoints() == 4, "ExpandForAxialBox: square point count" );
		float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
		for ( int i = 0; i < sq.GetNumPoints(); ++i ) {
			minX = Min( minX, sq[i].x );
			minY = Min( minY, sq[i].y );
			maxX = Max( maxX, sq[i].x );
			maxY = Max( maxY, sq[i].y );
		}
		Check( std::fabs( minX - ( -16.0f ) ) < 1e-3f && std::fabs( maxX - 26.0f ) < 1e-3f &&
			std::fabs( minY - ( -16.0f ) ) < 1e-3f && std::fabs( maxY - 26.0f ) < 1e-3f,
			"ExpandForAxialBox: square expanded bounds" );
	}

	// Rotated 45-deg diamond produces 8 beveled vertices without overflowing MAX_POINTS_ON_WINDING_2D.
	{
		idWinding2D diamond;
		diamond.AddPoint( { 0.0f, 10.0f } );
		diamond.AddPoint( { 10.0f, 0.0f } );
		diamond.AddPoint( { 0.0f, -10.0f } );
		diamond.AddPoint( { -10.0f, 0.0f } );
		diamond.ExpandForAxialBox( box );
		Check( diamond.GetNumPoints() == 8, "ExpandForAxialBox: diamond axial bevel count" );
	}
}

static void TestCyrusBeckAndWalls() {
	idWinding2D quad = MakeCWBox( 10.0f, -5.0f, 20.0f, 5.0f );
	float s1 = 0.0f, s2 = 0.0f;
	int edges[2] = { -1, -1 };

	// Segment straight through quad from x=0 to x=40: enter at 0.25 (edge 0), exit at 0.50 (edge 2).
	Check( SegmentIntersectsWinding2D( quad, { 0.0f, 0.0f }, { 40.0f, 0.0f }, s1, s2, edges ),
		"SegmentIntersectsWinding2D: pass-through hit" );
	Check( std::fabs( s1 - 0.25f ) < 1e-4f && std::fabs( s2 - 0.50f ) < 1e-4f,
		"SegmentIntersectsWinding2D: pass-through scales" );
	Check( edges[0] == 0 && edges[1] == 2, "SegmentIntersectsWinding2D: pass-through edge indices" );

	// Segment starting INSIDE quad (x=15) going right to x=25: s1 must stay negative (-0.5), s2=+0.5.
	Check( SegmentIntersectsWinding2D( quad, { 15.0f, 0.0f }, { 10.0f, 0.0f }, s1, s2, edges ),
		"SegmentIntersectsWinding2D: interior start hit" );
	Check( s1 < 0.0f && std::fabs( s1 - ( -0.5f ) ) < 1e-4f && std::fabs( s2 - 0.5f ) < 1e-4f,
		"SegmentIntersectsWinding2D: negative entry scale preserved (no Fabs flip)" );

	// Segment outside quad pointing away (x=25 -> x=35): both scales negative -> LineIntersectsWall false.
	obstacle_t obs[2];
	obs[0].winding = quad;
	obs[0].bounds[0] = { 10.0f, -5.0f };
	obs[0].bounds[1] = { 20.0f, 5.0f };
	obs[0].entity = nullptr; // wall

	idEntity dummyEnt;
	obs[1].winding = MakeCWBox( 50.0f, -5.0f, 60.0f, 5.0f );
	obs[1].bounds[0] = { 50.0f, -5.0f };
	obs[1].bounds[1] = { 60.0f, 5.0f };
	obs[1].entity = &dummyEnt; // dynamic entity, not a wall

	Check( LineIntersectsWall( obs, 2, { 0.0f, 0.0f }, { 30.0f, 0.0f } ), "LineIntersectsWall: detects wall" );
	Check( !LineIntersectsWall( obs, 2, { 25.0f, 0.0f }, { 35.0f, 0.0f } ), "LineIntersectsWall: segment away from wall" );
	Check( !LineIntersectsWall( obs, 2, { 45.0f, 0.0f }, { 65.0f, 0.0f } ), "LineIntersectsWall: ignores entity obstacle" );

	// Tangent skim along an exterior face (y = 5.0) and single-point vertex graze at (10, 5)
	// must NOT count as blocking intersections.
	Check( !SegmentIntersectsWinding2D( quad, { 0.0f, 5.0f }, { 30.0f, 0.0f }, s1, s2, edges ),
		"SegmentIntersectsWinding2D: tangent exterior edge skim ignored" );
	Check( !SegmentIntersectsWinding2D( quad, { 0.0f, -5.0f }, { 20.0f, 20.0f }, s1, s2, edges ),
		"SegmentIntersectsWinding2D: single-point corner graze ignored" );
}

static void TestSaturatingTravelTime() {
	Check( SaturatingTravelTime( 0u ) == 0u, "SaturatingTravelTime: zero" );
	Check( SaturatingTravelTime( 1234u ) == 1234u, "SaturatingTravelTime: in-range" );
	Check( SaturatingTravelTime( 65535u ) == 65535u, "SaturatingTravelTime: max uint16" );
	Check( SaturatingTravelTime( 65536u ) == 65535u, "SaturatingTravelTime: 65536 saturates instead of wrapping to 0" );
	Check( SaturatingTravelTime( 100000u ) == 65535u, "SaturatingTravelTime: large sum saturates" );
	Check( SaturatingTravelTime( 0xFFFFFFFFu ) == 65535u, "SaturatingTravelTime: max uint32 saturates" );
}

static void TestPushPointIntoAcuteCorner() {
	// Construct a sharp 30-degree wedge:
	// Plane 0 (inward normal pointing up-right): (-sin(15), cos(15), 0), dist 0
	// Plane 1 (inward normal pointing down-right): (-sin(15), -cos(15), 0), dist 0
	// Wait: inward normals should point INTO the wedge (+x region, |y| <= x * tan(15)):
	// For y <= x*tan(15): x*sin(15) - y*cos(15) >= 0 -> normal (sin(15), -cos(15), 0)
	// For y >= -x*tan(15): x*sin(15) + y*cos(15) >= 0 -> normal (sin(15), +cos(15), 0)
	const float s15 = std::sin( DEG2RAD( 15.0f ) );
	const float c15 = std::cos( DEG2RAD( 15.0f ) );

	idAASFileLocal aas;
	aas.planeList.resize( 4 );
	// Note: PushPointIntoAreaNum indexes planeList[face->planeNum ^ INTSIGNBITSET(faceNum)],
	// and pushes point so plane.Distance(point) >= 0.
	aas.planeList[0] = idPlane( { s15, -c15, 0.0f }, 0.0f );
	aas.planeList[1] = idPlane( { -s15, c15, 0.0f }, 0.0f );
	aas.planeList[2] = idPlane( { s15, c15, 0.0f }, 0.0f );
	aas.planeList[3] = idPlane( { -s15, -c15, 0.0f }, 0.0f );

	aas.faces.resize( 2 );
	aas.faces[0].planeNum = 0;
	aas.faces[1].planeNum = 2;

	aas.faceIndex = { 0, 1 };
	aas.areas.resize( 2 );
	aas.areas[1].firstFace = 0;
	aas.areas[1].numFaces = 2;

	// Point outside the apex at (-10, 20): a single projection pass pushes it across plane 1,
	// whereas multi-pass converges cleanly inside both planes.
	idVec3 pt( -10.0f, 20.0f, 0.0f );
	aas.PushPointIntoAreaNum( 1, pt );
	const float d0 = aas.planeList[0].Distance( pt );
	const float d1 = aas.planeList[2].Distance( pt );
	Check( d0 >= -1e-2f && d1 >= -1e-2f, "PushPointIntoAreaNum: converges inside acute 30-deg wedge" );

	// Point already strictly inside stays untouched.
	idVec3 inside( 100.0f, 0.0f, 0.0f );
	aas.PushPointIntoAreaNum( 1, inside );
	Check( std::fabs( inside.x - 100.0f ) < 1e-5f && std::fabs( inside.y ) < 1e-5f,
		"PushPointIntoAreaNum: interior point unchanged" );
}

static void TestCheckFOV() {
	idActor actor;
	// Default FOV (ang == -1): 90 deg normal (+/-45), 180 deg close (<200u, +/-90).
	// Target at 80 deg off-axis, close (100u): accepted via fovCloseDot.
	const idVec3 closeSide( 100.0f * std::cos( DEG2RAD( 80.0f ) ), 100.0f * std::sin( DEG2RAD( 80.0f ) ), 64.0f );
	Check( actor.CheckFOV( closeSide ), "CheckFOV: default ang=-1 allows close peripheral target" );

	// Target at 80 deg off-axis, far (400u): rejected by normal 90-deg fovDot.
	const idVec3 farSide( 400.0f * std::cos( DEG2RAD( 80.0f ) ), 400.0f * std::sin( DEG2RAD( 80.0f ) ), 64.0f );
	Check( !actor.CheckFOV( farSide ), "CheckFOV: default ang=-1 rejects far peripheral target" );

	// Explicit melee cone (ang = 60 -> +/-30 deg) at close range (100u): MUST NOT widen to fovCloseDot!
	Check( !actor.CheckFOV( closeSide, 60.0f ), "CheckFOV: explicit 60-deg cone rejects 80-deg target even when close" );

	// Explicit 270-deg rear-exclusion check (Harvester): target directly behind (180 deg, close 80u) rejected.
	const idVec3 closeBehind( -80.0f, 0.0f, 64.0f );
	Check( !actor.CheckFOV( closeBehind, 270.0f ), "CheckFOV: explicit 270-deg cone rejects target behind even when close" );
	Check( actor.CheckFOV( closeSide, 270.0f ), "CheckFOV: explicit 270-deg cone accepts target at 80 deg" );
}

static void TestPredictedAim() {
	idAI ai;
	idVec3 offset;

	// Stationary target -> zero offset.
	ai.GetPredictedAimDirOffset( { 0, 0, 0 }, { 500, 0, 0 }, 1000.0f, { 0, 0, 0 }, offset );
	Check( offset.LengthSqr() == 0.0f, "GetPredictedAimDirOffset: stationary target zero offset" );

	// Lateral mover (|v| < projSpeed): verify exact intercept equation |target + offset - source| == v_proj * t.
	{
		const idVec3 src( 0, 0, 0 ), tgt( 600, 0, 0 ), vel( 0, 300, 0 );
		const float speed = 1000.0f;
		ai.GetPredictedAimDirOffset( src, tgt, speed, vel, offset );
		const float t = offset.y / vel.y;
		const idVec3 aimPt = tgt + offset;
		Check( t > 0.0f && t <= 2.5f && std::fabs( ( aimPt - src ).LengthFast() - speed * t ) < 1e-2f,
			"GetPredictedAimDirOffset: exact quadratic intercept" );
	}

	// Linear degenerate case: |v| == projSpeed (a == 0) moving inward -> must NOT divide by zero / NaN!
	{
		const idVec3 src( 0, 0, 0 ), tgt( 500, 500, 0 ), vel( -500, 0, 0 );
		const float speed = 500.0f;
		ai.GetPredictedAimDirOffset( src, tgt, speed, vel, offset );
		Check( std::isfinite( offset.x ) && std::isfinite( offset.y ) && std::isfinite( offset.z ),
			"GetPredictedAimDirOffset: |v|==projSpeed finite (no div-by-zero)" );
		// Exact solution: |r + v*t| = speed*t -> t = -c/b = (500^2+500^2) / (2*500*500) = 1.0s -> offset = (-500, 0, 0)
		Check( std::fabs( offset.x - ( -500.0f ) ) < 1e-2f && std::fabs( offset.y ) < 1e-2f,
			"GetPredictedAimDirOffset: |v|==projSpeed exact linear solution" );
	}

	// Unreachable receding target (|v| > projSpeed moving away): zero offset, finite.
	{
		ai.GetPredictedAimDirOffset( { 0, 0, 0 }, { 500, 0, 0 }, 400.0f, { 600, 0, 0 }, offset );
		Check( std::isfinite( offset.x ) && offset.LengthSqr() == 0.0f,
			"GetPredictedAimDirOffset: fast receding target produces zero offset" );
	}

	// Extreme lead time clamps cleanly to 2.5s.
	{
		const idVec3 vel( 0, 200, 0 );
		ai.GetPredictedAimDirOffset( { 0, 0, 0 }, { 10000, 0, 0 }, 500.0f, vel, offset );
		Check( std::fabs( offset.y - 200.0f * 2.5f ) < 1e-2f,
			"GetPredictedAimDirOffset: clamps lead time to 2.5s" );
	}
}

// A floor below z = 0 and stacked step boxes; the boxes reach 64 units below the floor, the
// monster's height, so a riser blocks an origin resting on the floor.
static void BuildStairs( float firstRiserX, float riserHeight, float treadDepth, int count ) {
	gPathWorld.clear();
	gPathWorld.push_back( { { -1024.0f, -1024.0f, -64.0f }, { 1024.0f, 1024.0f, 0.0f } } );
	for ( int i = 0; i < count; i++ ) {
		gPathWorld.push_back( { { firstRiserX + treadDepth * i, -1024.0f, -64.0f }, { 1024.0f, 1024.0f, riserHeight * ( i + 1 ) } } );
	}
}

// The 48-unit probe a ground monster makes in idAI::StepDirection.
static bool PredictStepProbe( predictedPath_t &path ) {
	idAI monster;
	idAAS aas;
	return idAI::PredictPath( &monster, &aas, idVec3( 0.0f, 0.0f, 0.0f ), idVec3( 48.0f, 0.0f, 0.0f ), 1000, 1000,
		SE_ENTER_OBSTACLE | SE_BLOCKED | SE_ENTER_LEDGE_AREA, path );
}

static bool NearlyAt( const idVec3 &v, float x, float y, float z ) {
	return std::fabs( v.x - x ) < 1e-2f && std::fabs( v.y - y ) < 1e-2f && std::fabs( v.z - z ) < 1e-2f;
}

static void TestPredictPathStepUps() {
	predictedPath_t path;
	gPathStartSolid = 0;

	// 8-unit risers on 16-unit treads: the probe crosses three risers in one slide, which
	// takes two raises, and lands on the third tread.
	BuildStairs( 8.0f, 8.0f, 16.0f, 6 );
	bool stopped = PredictStepProbe( path );
	Check( !stopped && path.endEvent == 0 && NearlyAt( path.endPos, 48.0f, 0.0f, 24.0f ),
		"PredictPath: short-riser stairs within the step probe are climbed" );

	// A riser of maxStepHeight is climbed; a taller one blocks at its foot.
	BuildStairs( 8.0f, 16.0f, 64.0f, 1 );
	stopped = PredictStepProbe( path );
	Check( !stopped && path.endEvent == 0 && NearlyAt( path.endPos, 48.0f, 0.0f, 16.0f ),
		"PredictPath: a maxStepHeight riser is climbed" );
	BuildStairs( 8.0f, 17.0f, 64.0f, 1 );
	stopped = PredictStepProbe( path );
	Check( stopped && path.endEvent == SE_BLOCKED && NearlyAt( path.endPos, 8.0f, 0.0f, 0.0f ),
		"PredictPath: a riser above maxStepHeight blocks at its foot" );

	// 8-unit risers on 8-unit treads: the forward trace after the second raise still hits a
	// riser, so the climb stops against it on the fourth tread, not at a raised point.
	BuildStairs( 8.0f, 8.0f, 8.0f, 8 );
	stopped = PredictStepProbe( path );
	Check( stopped && path.endEvent == SE_BLOCKED && NearlyAt( path.endPos, 40.0f, 0.0f, 32.0f ),
		"PredictPath: a blocked climb stops on the tread it reached" );

	Check( gPathStartSolid == 0, "PredictPath: no test trace starts inside a solid" );
	gPathWorld.clear();
}

int main() {
	TestWinding2DExpand();
	TestCyrusBeckAndWalls();
	TestSaturatingTravelTime();
	TestPushPointIntoAcuteCorner();
	TestCheckFOV();
	TestPredictedAim();
	TestPredictPathStepUps();
	if ( gFailures != 0 ) {
		std::fprintf( stderr, "MonsterNavigationCoreTest: %d failure(s)\n", gFailures );
		return 1;
	}
	std::printf( "MonsterNavigationCoreTest: all checks passed\n" );
	return 0;
}
