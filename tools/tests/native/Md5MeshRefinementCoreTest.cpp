// Copyright (C) 2026 DarkMatter Productions
//
// Native unit tests for Md5MeshRefinementCore.h (REN-14):
//   - Level 0 rollback preserves geometry verbatim.
//   - Original vertices never move at Levels 1 and 2.
//   - Hard-edged cubes and flat panels stay exact (zero displacement, auto-skipped).
//   - Curved spheres and cylinders round cleanly without bulging (strength < 1).
//   - Six-sided barrels stay sharp under default 45-degree creases and round cleanly
//     under MD5_REFINE_MODE_SMOOTH_FULLY while keeping flat end caps planar.
//   - UV seams and cross-submesh material seams produce bit-identical 3D positions
//     and bit-identical joint weights on both sides (zero cracks).
//   - Floating offset decal patches curve in lockstep with their host mesh, also
//     when more than one host mesh lies close enough to match.
//   - Blended joint weights cap to 4 normalized influences for GPU skinning.
//   - Preserved shading normals stay unchanged at original vertices.
//   - Override policy resolves character scope, KEEP_SHARP, and SMOOTH_FULLY rules.

#include "src/renderer/Md5MeshRefinementCore.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace Md5RefinementCoreDetail;

static int g_failures = 0;

static void Check( bool condition, const char *message ) {
	if ( condition ) {
		return;
	}
	std::fprintf( stderr, "Md5MeshRefinementCoreTest FAIL: %s\n", message );
	++g_failures;
}

static void AddSingleWeightVert(
	md5RefinementMeshInput_t &mesh,
	float x, float y, float z,
	float s, float t,
	int jointIndex = 0 ) {
	mesh.positions.push_back( MakeVec3( x, y, z ) );
	md5RefinementVec2_t uv;
	uv.s = s;
	uv.t = t;
	mesh.texCoords.push_back( uv );
	mesh.firstWeight.push_back( static_cast<int>( mesh.weights.size() ) );
	mesh.numWeights.push_back( 1 );
	md5RefinementWeight_t w;
	w.jointIndex = jointIndex;
	w.weight = 1.0f;
	mesh.weights.push_back( w );
}

static md5RefinementMeshInput_t BuildCube( float halfSize ) {
	md5RefinementMeshInput_t m;
	m.eligible = true;
	m.mode = MD5_REFINE_MODE_DEFAULT;
	const float h = halfSize;
	const float coords[8][3] = {
		{ -h, -h, -h }, {  h, -h, -h }, {  h,  h, -h }, { -h,  h, -h },
		{ -h, -h,  h }, {  h, -h,  h }, {  h,  h,  h }, { -h,  h,  h },
	};
	for ( int i = 0; i < 8; ++i ) {
		AddSingleWeightVert( m, coords[i][0], coords[i][1], coords[i][2], float( i & 1 ), float( ( i >> 1 ) & 1 ), 0 );
	}
	const int tris[36] = {
		0, 2, 1,  0, 3, 2,
		4, 5, 6,  4, 6, 7,
		0, 1, 5,  0, 5, 4,
		2, 3, 7,  2, 7, 6,
		0, 4, 7,  0, 7, 3,
		1, 2, 6,  1, 6, 5,
	};
	m.indexes.assign( tris, tris + 36 );
	return m;
}

// Builds a closed UV sphere with an explicit longitude UV seam (s = 0 and s = 1
// duplicate vertices at phi = 0) so seam crack immunity is exercised directly.
static md5RefinementMeshInput_t BuildSeamedSphere( int slices, int stacks, float radius ) {
	md5RefinementMeshInput_t m;
	m.eligible = true;
	m.mode = MD5_REFINE_MODE_DEFAULT;

	const int ringStride = slices + 1; // extra column duplicates phi = 0 with s = 1.0
	for ( int st = 0; st <= stacks; ++st ) {
		const float v = static_cast<float>( st ) / static_cast<float>( stacks );
		const float theta = v * kPi;
		const float sinT = std::sin( theta );
		const float cosT = std::cos( theta );
		for ( int sl = 0; sl <= slices; ++sl ) {
			const float u = static_cast<float>( sl ) / static_cast<float>( slices );
			const float phi = ( sl == slices ? 0.0f : u ) * 2.0f * kPi;
			const float x = radius * sinT * std::cos( phi );
			const float y = radius * sinT * std::sin( phi );
			const float z = radius * cosT;
			AddSingleWeightVert( m, x, y, z, u, v, st < stacks / 2 ? 0 : 1 );
			const md5RefinementVec3_t n = VecNormalizeSafe( MakeVec3( x, y, z ) );
			m.shadingNormals.push_back( n );
		}
	}

	for ( int st = 0; st < stacks; ++st ) {
		for ( int sl = 0; sl < slices; ++sl ) {
			const int a = st * ringStride + sl;
			const int b = st * ringStride + sl + 1;
			const int c = ( st + 1 ) * ringStride + sl + 1;
			const int d = ( st + 1 ) * ringStride + sl;
			if ( st > 0 ) {
				m.indexes.push_back( a );
				m.indexes.push_back( d );
				m.indexes.push_back( b );
			}
			if ( st + 1 < stacks ) {
				m.indexes.push_back( b );
				m.indexes.push_back( d );
				m.indexes.push_back( c );
			}
		}
	}
	return m;
}

static md5RefinementMeshInput_t BuildCappedCylinder( int sides, int rings, float radius, float height ) {
	md5RefinementMeshInput_t m;
	m.eligible = true;
	m.mode = MD5_REFINE_MODE_DEFAULT;

	for ( int r = 0; r < rings; ++r ) {
		const float t = static_cast<float>( r ) / static_cast<float>( rings - 1 );
		const float z = -height * 0.5f + height * t;
		for ( int s = 0; s < sides; ++s ) {
			const float ang = 2.0f * kPi * static_cast<float>( s ) / static_cast<float>( sides );
			AddSingleWeightVert( m, radius * std::cos( ang ), radius * std::sin( ang ), z,
				static_cast<float>( s ) / static_cast<float>( sides ), t, 0 );
		}
	}
	for ( int r = 0; r < rings - 1; ++r ) {
		for ( int s = 0; s < sides; ++s ) {
			const int s2 = ( s + 1 ) % sides;
			const int a = r * sides + s;
			const int b = r * sides + s2;
			const int c = ( r + 1 ) * sides + s2;
			const int d = ( r + 1 ) * sides + s;
			m.indexes.push_back( a ); m.indexes.push_back( b ); m.indexes.push_back( c );
			m.indexes.push_back( a ); m.indexes.push_back( c ); m.indexes.push_back( d );
		}
	}
	const int botCenter = static_cast<int>( m.positions.size() );
	AddSingleWeightVert( m, 0.0f, 0.0f, -height * 0.5f, 0.5f, 0.0f, 0 );
	const int topCenter = static_cast<int>( m.positions.size() );
	AddSingleWeightVert( m, 0.0f, 0.0f, height * 0.5f, 0.5f, 1.0f, 0 );
	for ( int s = 0; s < sides; ++s ) {
		const int s2 = ( s + 1 ) % sides;
		m.indexes.push_back( botCenter ); m.indexes.push_back( s2 ); m.indexes.push_back( s );
		m.indexes.push_back( topCenter ); m.indexes.push_back( ( rings - 1 ) * sides + s ); m.indexes.push_back( ( rings - 1 ) * sides + s2 );
	}
	return m;
}

static void TestLevelZeroAndCubeExactness() {
	std::vector<md5RefinementMeshInput_t> inputs;
	inputs.push_back( BuildSeamedSphere( 10, 6, 10.0f ) );

	md5RefinementParams_t p0;
	p0.level = 0;
	std::vector<md5RefinementMeshOutput_t> out0;
	Md5RefinementCore_RefineModel( inputs, p0, out0 );
	Check( out0.size() == 1 && !out0[0].refined, "level 0 does not refine" );
	Check( out0[0].positions.size() == inputs[0].positions.size(), "level 0 preserves vertex count" );
	Check( out0[0].indexes == inputs[0].indexes, "level 0 preserves exact indexes" );

	// A hard-edged cube must have zero curvature and be auto-skipped at both levels.
	std::vector<md5RefinementMeshInput_t> cubeIn;
	cubeIn.push_back( BuildCube( 10.0f ) );
	md5RefinementParams_t p2;
	p2.level = 2;
	std::vector<md5RefinementMeshOutput_t> cubeOut;
	Md5RefinementCore_RefineModel( cubeIn, p2, cubeOut );
	Check( cubeOut.size() == 1 && !cubeOut[0].refined, "hard-edged cube auto-skips refinement" );
	Check( cubeOut[0].maxDisplacement == 0.0f, "cube has zero displacement" );
	Check( cubeOut[0].positions.size() == 8 && cubeOut[0].indexes.size() == 36, "cube topology stays exact" );
}

static void TestSphereRoundingSeamIntegrityAndNormals() {
	const float R = 10.0f;
	const int slices = 10;
	const int stacks = 6;
	std::vector<md5RefinementMeshInput_t> inputs;
	inputs.push_back( BuildSeamedSphere( slices, stacks, R ) );

	for ( int level = 1; level <= 2; ++level ) {
		md5RefinementParams_t params;
		params.level = level;
		params.creaseAngleDeg = 45.0f;
		params.strength = 0.55f;

		std::vector<md5RefinementMeshOutput_t> outputs;
		Md5RefinementCore_RefineModel( inputs, params, outputs );
		const md5RefinementMeshOutput_t &out = outputs[0];
		const int expectedFactor = ( level == 1 ) ? 4 : 16;

		Check( out.refined && out.effectiveLevel == level, "sphere refines at requested level" );
		Check( static_cast<int>( out.indexes.size() ) == static_cast<int>( inputs[0].indexes.size() ) * expectedFactor,
			"sphere triangle count scales by 4^level" );

		// Original vertices never move and keep exact shading normals.
		const size_t baseV = inputs[0].positions.size();
		for ( size_t i = 0; i < baseV; ++i ) {
			const float d = VecLen( VecSub( out.positions[i], inputs[0].positions[i] ) );
			Check( d == 0.0f, "original sphere vertex stays fixed" );
			const float nd = VecLen( VecSub( out.shadingNormals[i], inputs[0].shadingNormals[i] ) );
			Check( nd == 0.0f, "original sphere shading normal stays unchanged" );
		}

		// New vertices move outward toward radius R without bulging beyond R.
		float minNewRadius = 1.0e9f;
		float maxNewRadius = 0.0f;
		for ( size_t i = baseV; i < out.positions.size(); ++i ) {
			const float r = VecLen( out.positions[i] );
			if ( r < minNewRadius ) minNewRadius = r;
			if ( r > maxNewRadius ) maxNewRadius = r;
		}
		// Base sphere chord midpoint on 10-slice sphere has r ~ R*cos(18 deg) = 9.51;
		// refined midpoints must move significantly closer to 10.0 without overshooting.
		Check( minNewRadius > 9.55f, "refined sphere vertices move outward toward true sphere" );
		Check( maxNewRadius <= R * 1.02f, "strength < 1 prevents bulging past sphere radius" );

		// Verify every new vertex on the longitude UV seam (phi == 0: x > 0, y == 0)
		// has an opposite-side twin with a different UV coordinate and BIT-IDENTICAL
		// 3D position and joint weights (zero crack on every latitude and pole edge).
		std::vector<int> seamVerts;
		for ( size_t i = baseV; i < out.positions.size(); ++i ) {
			const md5RefinementVec3_t &p = out.positions[i];
			if ( p.x > 1.0e-3f && std::fabs( p.y ) < 1.0e-3f ) {
				seamVerts.push_back( static_cast<int>( i ) );
			}
		}
		Check( !seamVerts.empty() && ( seamVerts.size() % 2 ) == 0, "UV seam produces paired vertices on both sides" );
		for ( size_t li = 0; li < seamVerts.size(); ++li ) {
			const int lv = seamVerts[li];
			bool matchedExact = false;
			for ( size_t ri = 0; ri < seamVerts.size(); ++ri ) {
				if ( li == ri ) {
					continue;
				}
				const int rv = seamVerts[ri];
				if ( std::fabs( out.texCoords[lv].s - out.texCoords[rv].s ) < 0.25f ) {
					continue;
				}
				if ( out.positions[lv].x == out.positions[rv].x
					&& out.positions[lv].y == out.positions[rv].y
					&& out.positions[lv].z == out.positions[rv].z
					&& out.numWeights[lv] == out.numWeights[rv] ) {
					bool weightsExact = true;
					for ( int k = 0; k < out.numWeights[lv]; ++k ) {
						const md5RefinementWeight_t &wl = out.weights[out.firstWeight[lv] + k];
						const md5RefinementWeight_t &wr = out.weights[out.firstWeight[rv] + k];
						if ( wl.jointIndex != wr.jointIndex || wl.weight != wr.weight ) {
							weightsExact = false;
							break;
						}
					}
					if ( weightsExact ) {
						matchedExact = true;
						break;
					}
				}
			}
			Check( matchedExact, "UV seam vertex has bit-identical position and weights on opposite side" );
		}
	}
}

static void TestSixSidedBarrelOverrideAndPlanarCaps() {
	const float R = 10.0f;
	const float H = 30.0f;
	std::vector<md5RefinementMeshInput_t> inputs;
	inputs.push_back( BuildCappedCylinder( 6, 2, R, H ) );

	// Under default 45-degree crease threshold, a 6-sided (60-degree) barrel stays sharp.
	md5RefinementParams_t params;
	params.level = 2;
	params.creaseAngleDeg = 45.0f;
	params.strength = 0.55f;

	std::vector<md5RefinementMeshOutput_t> defaultOut;
	Md5RefinementCore_RefineModel( inputs, params, defaultOut );
	Check( !defaultOut[0].refined, "6-sided barrel stays sharp under default 45-degree threshold" );

	// Under SMOOTH_FULLY override, the 6-sided barrel rounds into a circle while
	// both flat end caps stay strictly planar at z = +/- H/2.
	inputs[0].mode = MD5_REFINE_MODE_SMOOTH_FULLY;
	std::vector<md5RefinementMeshOutput_t> smoothOut;
	Md5RefinementCore_RefineModel( inputs, params, smoothOut );
	Check( smoothOut[0].refined, "6-sided barrel refines under SMOOTH_FULLY override" );

	// Check radial rounding on rim vertices and flatness of cap vertices.
	float maxRimRadius = 0.0f;
	float maxCapPlaneError = 0.0f;
	const size_t baseV = inputs[0].positions.size();
	for ( size_t i = baseV; i < smoothOut[0].positions.size(); ++i ) {
		const md5RefinementVec3_t &p = smoothOut[0].positions[i];
		const float xyR = std::sqrt( p.x * p.x + p.y * p.y );
		if ( std::fabs( std::fabs( p.z ) - H * 0.5f ) < 0.5f ) {
			const float capErr = std::fabs( std::fabs( p.z ) - H * 0.5f );
			if ( capErr > maxCapPlaneError ) maxCapPlaneError = capErr;
			if ( xyR > maxRimRadius ) maxRimRadius = xyR;
		}
	}
	// On a 6-sided hexagon of radius 10, linear midpoint radius is 10*cos(30 deg) = 8.66.
	// Rounded rim must expand cleanly toward 10.0 while keeping cap plane error near 0.
	Check( maxRimRadius > 9.5f && maxRimRadius <= R * 1.02f, "SMOOTH_FULLY 6-sided barrel rim rounds toward true circle" );
	Check( maxCapPlaneError < 1.0e-5f, "SMOOTH_FULLY 6-sided barrel keeps flat end caps strictly planar" );

	// KEEP_SHARP override forces skip even on a smooth sphere.
	std::vector<md5RefinementMeshInput_t> sharpSphere;
	sharpSphere.push_back( BuildSeamedSphere( 10, 6, 10.0f ) );
	sharpSphere[0].mode = MD5_REFINE_MODE_KEEP_SHARP;
	std::vector<md5RefinementMeshOutput_t> sharpOut;
	Md5RefinementCore_RefineModel( sharpSphere, params, sharpOut );
	Check( !sharpOut[0].refined, "KEEP_SHARP override skips refinement on curved sphere" );
}

static void TestCrossSubMeshSeamAndDecalPatchLockstep() {
	// Split a sphere into upper and lower sub-meshes sharing an equator seam,
	// plus add a tiny offset decal patch hovering 0.03 units above one quad.
	md5RefinementMeshInput_t fullSphere = BuildSeamedSphere( 12, 6, 10.0f );
	md5RefinementMeshInput_t upper, lower;
	upper.eligible = true;
	lower.eligible = true;

	auto addTriToSub = [&]( md5RefinementMeshInput_t &dst, int i0, int i1, int i2 ) {
		const int src[3] = { i0, i1, i2 };
		for ( int k = 0; k < 3; ++k ) {
			const int v = src[k];
			int found = -1;
			for ( size_t j = 0; j < dst.positions.size(); ++j ) {
				if ( dst.positions[j].x == fullSphere.positions[v].x
					&& dst.positions[j].y == fullSphere.positions[v].y
					&& dst.positions[j].z == fullSphere.positions[v].z
					&& dst.texCoords[j].s == fullSphere.texCoords[v].s
					&& dst.texCoords[j].t == fullSphere.texCoords[v].t ) {
					found = static_cast<int>( j );
					break;
				}
			}
			if ( found < 0 ) {
				found = static_cast<int>( dst.positions.size() );
				AddSingleWeightVert( dst, fullSphere.positions[v].x, fullSphere.positions[v].y, fullSphere.positions[v].z,
					fullSphere.texCoords[v].s, fullSphere.texCoords[v].t, 0 );
			}
			dst.indexes.push_back( found );
		}
	};

	for ( size_t t = 0; t < fullSphere.indexes.size(); t += 3 ) {
		const int a = fullSphere.indexes[t + 0];
		const int b = fullSphere.indexes[t + 1];
		const int c = fullSphere.indexes[t + 2];
		const float cz = ( fullSphere.positions[a].z + fullSphere.positions[b].z + fullSphere.positions[c].z ) / 3.0f;
		addTriToSub( cz >= 0.0f ? upper : lower, a, b, c );
	}

	// Create a 4-vertex (2-tri) decal patch hovering 0.03 units radially outward over one upper quad.
	md5RefinementMeshInput_t patch;
	patch.eligible = true;
	// Pick a non-polar triangle from upper and offset its 3 vertices radially outward by 0.03 units.
	int chosenTri = -1;
	for ( size_t t = 0; t < upper.indexes.size(); t += 3 ) {
		const int a = upper.indexes[t + 0];
		const int b = upper.indexes[t + 1];
		const int c = upper.indexes[t + 2];
		if ( std::fabs( upper.positions[a].z ) < 9.0f
			&& std::fabs( upper.positions[b].z ) < 9.0f
			&& std::fabs( upper.positions[c].z ) < 9.0f ) {
			chosenTri = static_cast<int>( t );
			break;
		}
	}
	Check( chosenTri >= 0, "found non-polar host triangle for patch test" );
	for ( int k = 0; k < 3; ++k ) {
		const md5RefinementVec3_t &hp = upper.positions[upper.indexes[chosenTri + k]];
		const md5RefinementVec3_t n = VecNormalizeSafe( hp );
		const md5RefinementVec3_t pp = VecAdd( hp, VecScale( n, 0.03f ) );
		AddSingleWeightVert( patch, pp.x, pp.y, pp.z, float( k == 1 ), float( k == 2 ), 0 );
		patch.indexes.push_back( k );
	}

	std::vector<md5RefinementMeshInput_t> inputs;
	inputs.push_back( upper );
	inputs.push_back( lower );
	inputs.push_back( patch );

	md5RefinementParams_t params;
	params.level = 1;
	params.creaseAngleDeg = 45.0f;
	params.strength = 0.55f;

	std::vector<md5RefinementMeshOutput_t> outputs;
	Md5RefinementCore_RefineModel( inputs, params, outputs );

	Check( outputs[0].refined && outputs[1].refined, "both upper and lower hemispheres refine" );
	Check( outputs[2].refined && outputs[2].matchedAsPatch, "offset decal patch detected and refined in lockstep" );

	// Every new vertex on the equator (z == 0) in upper must exist bit-identically in lower (zero cross-submesh crack!).
	int equatorMatched = 0;
	for ( size_t i = inputs[0].positions.size(); i < outputs[0].positions.size(); ++i ) {
		if ( std::fabs( outputs[0].positions[i].z ) > 1.0e-4f ) {
			continue;
		}
		bool found = false;
		for ( size_t j = inputs[1].positions.size(); j < outputs[1].positions.size(); ++j ) {
			if ( outputs[0].positions[i].x == outputs[1].positions[j].x
				&& outputs[0].positions[i].y == outputs[1].positions[j].y
				&& outputs[0].positions[i].z == outputs[1].positions[j].z ) {
				found = true;
				break;
			}
		}
		Check( found, "cross-submesh equator vertex matches bit-identically across material boundary" );
		if ( found ) ++equatorMatched;
	}
	Check( equatorMatched >= 12, "equator seam generated matched refined vertices across sub-meshes" );

	// Every new midpoint of the offset decal patch must stay outside the curved host sphere (no poke-through!).
	for ( size_t i = 3; i < outputs[2].positions.size(); ++i ) {
		const float rPatch = VecLen( outputs[2].positions[i] );
		// Host midpoints sit around ~9.98; patch must stay at least +0.025 outside host.
		Check( rPatch > 9.95f, "offset decal patch curves outward with host instead of sinking beneath it" );
	}
}

static void TestDecalPatchWithTwoMatchingHosts() {
	// Regression: the host search reuses one vertex-map buffer per candidate and
	// swaps it into the best match, which leaves it empty after the first match.
	// A second host near the patch then wrote into the empty buffer and crashed
	// model loading with r_md5Subdivision on.
	md5RefinementMeshInput_t farHost = BuildSeamedSphere( 12, 6, 9.95f );
	md5RefinementMeshInput_t nearHost = BuildSeamedSphere( 12, 6, 10.0f );

	md5RefinementMeshInput_t patch;
	patch.eligible = true;
	int chosenTri = -1;
	for ( size_t t = 0; t < nearHost.indexes.size() && chosenTri < 0; t += 3 ) {
		bool nonPolar = true;
		for ( int k = 0; k < 3; ++k ) {
			if ( std::fabs( nearHost.positions[nearHost.indexes[t + k]].z ) >= 9.0f ) {
				nonPolar = false;
			}
		}
		if ( nonPolar ) {
			chosenTri = static_cast<int>( t );
		}
	}
	Check( chosenTri >= 0, "found non-polar host triangle for two-host patch test" );
	if ( chosenTri < 0 ) {
		return;
	}
	for ( int k = 0; k < 3; ++k ) {
		const md5RefinementVec3_t &hp = nearHost.positions[nearHost.indexes[chosenTri + k]];
		const md5RefinementVec3_t pp = VecAdd( hp, VecScale( VecNormalizeSafe( hp ), 0.03f ) );
		AddSingleWeightVert( patch, pp.x, pp.y, pp.z, float( k == 1 ), float( k == 2 ), 0 );
		patch.indexes.push_back( k );
	}

	// Both hosts sit inside the patch band (0.08 and 0.03 away). The farther one
	// comes first, so the search matches twice and keeps the nearer host.
	std::vector<md5RefinementMeshInput_t> inputs;
	inputs.push_back( farHost );
	inputs.push_back( nearHost );
	inputs.push_back( patch );

	md5RefinementParams_t params;
	params.level = 1;
	params.creaseAngleDeg = 45.0f;
	params.strength = 0.55f;

	std::vector<md5RefinementMeshOutput_t> outputs;
	Md5RefinementCore_RefineModel( inputs, params, outputs );

	Check( outputs.size() == inputs.size(), "two-host patch test produced one output per mesh" );
	if ( outputs.size() != inputs.size() ) {
		return;
	}
	Check( outputs[0].refined && outputs[1].refined, "both host spheres refine" );
	Check( outputs[2].refined && outputs[2].matchedAsPatch, "decal patch near two hosts is matched and refined" );
	for ( size_t i = 3; i < outputs[2].positions.size(); ++i ) {
		Check( VecLen( outputs[2].positions[i] ) > 9.95f, "two-host patch midpoints curve with the host" );
	}
}

static void TestJointWeightBlendingTopFourCap() {
	// Create a smooth mesh where adjacent vertices use disjoint sets of 3 joints each (6 total),
	// verifying that newly created midpoint vertices cap cleanly to 4 normalized weights.
	md5RefinementMeshInput_t sphere = BuildSeamedSphere( 10, 6, 10.0f );
	sphere.weights.clear();
	for ( size_t v = 0; v < sphere.positions.size(); ++v ) {
		sphere.firstWeight[v] = static_cast<int>( sphere.weights.size() );
		sphere.numWeights[v] = 3;
		const int baseJoint = ( v & 1 ) ? 3 : 0;
		const float wvals[3] = { 0.50f, 0.30f, 0.20f };
		for ( int k = 0; k < 3; ++k ) {
			md5RefinementWeight_t w;
			w.jointIndex = baseJoint + k;
			w.weight = wvals[k];
			sphere.weights.push_back( w );
		}
	}

	std::vector<md5RefinementMeshInput_t> inputs;
	inputs.push_back( sphere );
	md5RefinementParams_t params;
	params.level = 2;
	params.maxWeightsPerNewVert = 4;

	std::vector<md5RefinementMeshOutput_t> outputs;
	Md5RefinementCore_RefineModel( inputs, params, outputs );
	const md5RefinementMeshOutput_t &out = outputs[0];
	Check( out.refined, "multi-joint sphere refines" );

	bool sawCapped = false;
	for ( size_t v = sphere.positions.size(); v < out.positions.size(); ++v ) {
		const int nw = out.numWeights[v];
		Check( nw >= 1 && nw <= 4, "new vertex keeps at most 4 joint influences for GPU skinning" );
		if ( nw == 4 ) sawCapped = true;
		float sum = 0.0f;
		for ( int k = 0; k < nw; ++k ) {
			const md5RefinementWeight_t &w = out.weights[out.firstWeight[v] + k];
			Check( w.weight > 0.0f && std::isfinite( w.weight ), "new vertex weight is positive and finite" );
			sum += w.weight;
			if ( k > 0 ) {
				Check( out.weights[out.firstWeight[v] + k - 1].weight >= w.weight - 1.0e-6f,
					"new vertex weights are sorted descending" );
			}
		}
		Check( std::fabs( sum - 1.0f ) < 1.0e-5f, "new vertex weights renormalize to 1.0" );
	}
	Check( sawCapped, "test actually exercised >4 joint capping" );
}

static void TestOverridePolicyResolution() {
	md5RefinementMode_t mode = MD5_REFINE_MODE_DEFAULT;

	Check( Md5RefinementCore_ResolveSubMeshPolicy(
		"models/characters/marine/newmarine_mesh.md5mesh", "models/characters/marine/body",
		MD5_REFINE_SCOPE_CHARACTERS, mode ) && mode == MD5_REFINE_MODE_DEFAULT,
		"marine body refines in character scope" );

	Check( !Md5RefinementCore_ResolveSubMeshPolicy(
		"models/characters/marine/newmarine_mesh.md5mesh", "models/characters/marine/teeth",
		MD5_REFINE_SCOPE_CHARACTERS, mode ) && mode == MD5_REFINE_MODE_KEEP_SHARP,
		"marine teeth match KEEP_SHARP override" );

	Check( !Md5RefinementCore_ResolveSubMeshPolicy(
		"models/monsters/troopcarrier/mesh.md5mesh", "models/vehicles/strogg_troopcarrier/strogg_troopcarrier",
		MD5_REFINE_SCOPE_CHARACTERS, mode ) && mode == MD5_REFINE_MODE_KEEP_SHARP,
		"troopcarrier ship matches KEEP_SHARP override" );

	Check( !Md5RefinementCore_ResolveSubMeshPolicy(
		"models/mapobjects/marine/mcc_ship/mcc_ship.md5mesh", "models/vehicles/mcc_ship/mcc_ship_top",
		MD5_REFINE_SCOPE_CHARACTERS, mode ),
		"MCC ship excluded from character scope" );

	Check( Md5RefinementCore_ResolveSubMeshPolicy(
		"models/mapobjects/strogg/barrels/green_barrel.md5mesh", "models/mapobjects/strogg/barrels/stroyent",
		MD5_REFINE_SCOPE_ALL_MD5, mode ) && mode == MD5_REFINE_MODE_SMOOTH_FULLY,
		"6-sided Stroyent barrel resolves to SMOOTH_FULLY override" );

	Check( Md5RefinementCore_ResolveSubMeshPolicy(
		"models/weapons/machinegun/view.md5mesh", "models/characters/marine/inview_arms",
		MD5_REFINE_SCOPE_CHARACTERS, mode ) && mode == MD5_REFINE_MODE_DEFAULT,
		"first-person marine arms included in character scope" );
}

int main() {
	TestLevelZeroAndCubeExactness();
	TestSphereRoundingSeamIntegrityAndNormals();
	TestSixSidedBarrelOverrideAndPlanarCaps();
	TestCrossSubMeshSeamAndDecalPatchLockstep();
	TestDecalPatchWithTwoMatchingHosts();
	TestJointWeightBlendingTopFourCap();
	TestOverridePolicyResolution();

	if ( g_failures != 0 ) {
		std::fprintf( stderr, "Md5MeshRefinementCoreTest FAILED (%d failures)\n", g_failures );
		return 1;
	}
	std::printf( "Md5MeshRefinementCoreTest PASS\n" );
	return 0;
}
