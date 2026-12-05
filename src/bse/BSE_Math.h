// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//
// openQ4: ParticleMath.h in the engine's types.

#ifndef _BSE_MATH_H_INC_
#define _BSE_MATH_H_INC_

#include "ParticleMath.h"

extern idCVar bse_fastTrig;

// idMath::SinCos, through the shared kernel unless fast is false (bse_fastTrig 0).
// A zero angle of either sign is exact either way: sin(+-0) is +-0 and cos is 1.
ID_INLINE void BSE_SinCos( float a, float &s, float &c, bool fast ) {
	if ( a == 0.0f ) {
		s = a;
		c = 1.0f;
	}
	else if ( fast ) {
		openq4::bse::SinCos( a, s, c );
	}
	else {
		s = sinf( a );
		c = cosf( a );
	}
}

// rvAngles::ToMat3 with BSE_SinCos.
ID_INLINE void BSE_AnglesToMat3( float pitch, float yaw, float roll, idMat3 &mat, bool fast ) {
	float sr, sp, sy, cr, cp, cy;

	BSE_SinCos( yaw, sy, cy, fast );
	BSE_SinCos( pitch, sp, cp, fast );
	BSE_SinCos( roll, sr, cr, fast );

	mat[0].Set( cp * cy, cp * sy, -sp );
	mat[1].Set( sr * sp * cy + cr * -sy, sr * sp * sy + cr * cy, sr * cp );
	mat[2].Set( cr * sp * cy + -sr * -sy, cr * sp * sy + -sr * cy, cr * cp );
}

// The low byte of lrintf( x ).
ID_INLINE byte BSE_RoundToByte( float x ) {
	return openq4::bse::RoundToByte( x );
}

// idBounds::Clear followed by AddPoint for every vertex, to the same bits.
ID_INLINE void BSE_BoundDrawVerts( const idDrawVert *verts, int numVerts, idBounds &bounds ) {
	bounds.Clear();
	if ( !verts || numVerts <= 0 ) {
		return;
	}
	// xyz is followed by the colour bytes inside the vertex
	openq4::bse::BoundPositions( verts->xyz.ToFloatPtr(), sizeof( idDrawVert ), numVerts, bounds[0].ToFloatPtr(), bounds[1].ToFloatPtr() );
}

#endif // _BSE_MATH_H_INC_
