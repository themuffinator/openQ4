// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//
// Arithmetic the particle draw runs once or more per particle per view. Free of
// engine types so tools/tests/native/BSEParticleMathTest.cpp can hold it to the
// C library and to the scalar code it replaces.
#ifndef OPENQ4_BSE_PARTICLE_MATH_H
#define OPENQ4_BSE_PARTICLE_MATH_H

#include <cmath>
#include <cstddef>
#include <cstring>

#if ( defined( _MSC_VER ) && ( defined( _M_X64 ) || defined( _M_IX86 ) ) ) || defined( __SSE__ )
#include <xmmintrin.h>
#define OPENQ4_BSE_SSE 1
#endif

namespace openq4::bse {

// Angles at or past this many radians go to the C library: the three-part
// reduction below keeps its precision only while the octant count is small.
constexpr float SIN_COS_KERNEL_LIMIT = 8192.0f;

/*
Sine and cosine of one angle from a shared range reduction (the Cephes
single-precision kernels). Within 2 units in the last place of sinf and cosf;
about half the cost of the two library calls.
*/
inline void SinCos( float a, float &s, float &c ) {
	const float x = std::fabs( a );
	if ( !( x < SIN_COS_KERNEL_LIMIT ) ) {
		s = std::sin( a );
		c = std::cos( a );
		return;
	}

	// the octant, rounded up to even so the remainder lies within pi/4 of zero
	int j = static_cast<int>( x * 1.27323954473516f );
	j = ( j + 1 ) & ~1;
	const float y = static_cast<float>( j );
	// pi/4 in three parts, so the subtraction keeps its low bits
	const float r = ( ( x - y * 0.78515625f ) - y * 2.4187564849853515625e-4f ) - y * 3.77489497744594108e-8f;
	const float z = r * r;

	const float sinPoly = ( ( -1.9515295891e-4f * z + 8.3321608736e-3f ) * z - 1.6666654611e-1f ) * z * r + r;
	const float cosPoly = ( ( 2.443315711809948e-5f * z - 1.388731625493765e-3f ) * z + 4.166664568298827e-2f ) * z * z - 0.5f * z + 1.0f;

	// j is 0, 2, 4 or 6 (mod 8): quarter turns
	float sinValue, cosValue;
	if ( j & 2 ) {
		sinValue = cosPoly;
		cosValue = -sinPoly;
	}
	else {
		sinValue = sinPoly;
		cosValue = cosPoly;
	}
	if ( j & 4 ) {
		sinValue = -sinValue;
		cosValue = -cosValue;
	}
	s = ( a < 0.0f ) ? -sinValue : sinValue;
	c = cosValue;
}

/*
The low byte of lrintf( x ): round to nearest, ties to even, in the default
rounding mode. Visual C++ reaches the conversion through two library calls; this
is the instruction itself. Out of long's range the two differ (0 and
0x80000000), but not in the low byte.
*/
inline unsigned char RoundToByte( float x ) {
#if defined( _MSC_VER ) && defined( OPENQ4_BSE_SSE )
	return static_cast<unsigned char>( _mm_cvtss_si32( _mm_set_ss( x ) ) );
#else
	return static_cast<unsigned char>( std::lrint( x ) );
#endif
}

/*
Bounds of count positions, three floats each, strideBytes apart. mins and maxs
come in holding the empty bounds and are tightened exactly as
"if ( p < min ) min = p; if ( p > max ) max = p;" would, operand for operand, so
a position that is not a number leaves them alone. Each position must be
followed by at least four more readable bytes (in a vertex, its next member).
*/
inline void BoundPositions( const float *positions, std::size_t strideBytes, int count, float mins[3], float maxs[3] ) {
	const unsigned char *cursor = reinterpret_cast<const unsigned char *>( positions );
#if defined( OPENQ4_BSE_SSE )
	if ( count <= 0 ) {
		return;
	}
	__m128 lo = _mm_set_ps( 0.0f, mins[2], mins[1], mins[0] );
	__m128 hi = _mm_set_ps( 0.0f, maxs[2], maxs[1], maxs[0] );
	for ( int i = 0; i < count; ++i, cursor += strideBytes ) {
		// the fourth lane holds whatever follows the position and is never stored
		const __m128 v = _mm_loadu_ps( reinterpret_cast<const float *>( cursor ) );
		lo = _mm_min_ps( v, lo );
		hi = _mm_max_ps( v, hi );
	}
	float out[4];
	_mm_storeu_ps( out, lo );
	mins[0] = out[0]; mins[1] = out[1]; mins[2] = out[2];
	_mm_storeu_ps( out, hi );
	maxs[0] = out[0]; maxs[1] = out[1]; maxs[2] = out[2];
#else
	for ( int i = 0; i < count; ++i, cursor += strideBytes ) {
		float p[3];
		std::memcpy( p, cursor, sizeof( p ) );
		for ( int axis = 0; axis < 3; ++axis ) {
			if ( p[axis] < mins[axis] ) {
				mins[axis] = p[axis];
			}
			if ( p[axis] > maxs[axis] ) {
				maxs[axis] = p[axis];
			}
		}
	}
#endif
}

}
#endif
