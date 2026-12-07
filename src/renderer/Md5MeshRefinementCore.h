// Copyright (C) 2026 DarkMatter Productions
//
// Shape-preserving Phong-style mesh refinement for animated MD5 models (REN-14).
//
// Pure, engine-independent geometry core shared by idRenderModelMD5 (across all
// renderer backends: OpenGL, Vulkan, GLES) and the native unit test suite.
//
// Invariants enforced by construction:
//   1. Original vertices stay at indices [0 .. baseNumVerts - 1] with exact
//      original bind-pose positions, UVs, joint weights, and shading normals.
//   2. Cross-submesh and UV/smoothing-seam vertices sharing a 3D bind-pose
//      position are welded into one canonical vertex for geometric normals,
//      crease classification, displacement evaluation, and joint-weight
//      blending, so UV seams, smoothing splits, and multi-material seams can
//      never crack in bind pose or under animation.
//   3. Creases (boundary/non-manifold edges, face dihedral angles above the
//      threshold, or explicit shading-normal splits) refine linearly and
//      curvature fades smoothly to zero toward them, keeping hard corners,
//      flat panels, and straight edges exact.
//   4. Small floating decal/insignia patches hovering close to a host mesh
//      (such as marine shoulder decals) inherit the host edges' displacement
//      vectors so they curve in lockstep with the underlying surface without
//      poke-through or z-fighting.
//   5. Newly inserted vertices blend canonical endpoint joint weights and cap
//      to at most maxWeightsPerNewVert (4) normalized influences so GPU
//      skinning remains exact without residual-weight fallbacks.

#ifndef __MD5_MESH_REFINEMENT_CORE_H__
#define __MD5_MESH_REFINEMENT_CORE_H__

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

enum md5RefinementMode_t {
	MD5_REFINE_MODE_DEFAULT = 0,
	MD5_REFINE_MODE_KEEP_SHARP = 1,
	MD5_REFINE_MODE_SMOOTH_FULLY = 2
};

enum md5RefinementScope_t {
	MD5_REFINE_SCOPE_CHARACTERS = 0,
	MD5_REFINE_SCOPE_ALL_MD5 = 1
};

struct md5RefinementVec2_t {
	float s;
	float t;
};

struct md5RefinementVec3_t {
	float x;
	float y;
	float z;
};

struct md5RefinementWeight_t {
	int jointIndex;
	float weight;
};

struct md5RefinementParams_t {
	int level;
	float creaseAngleDeg;
	float strength;
	int maxSubMeshVerts;
	int maxSubMeshTris;
	int maxWeightsPerNewVert;

	md5RefinementParams_t()
		: level( 0 )
		, creaseAngleDeg( 45.0f )
		, strength( 0.55f )
		, maxSubMeshVerts( 196608 )
		, maxSubMeshTris( 262144 )
		, maxWeightsPerNewVert( 4 ) {}
};

struct md5RefinementMeshInput_t {
	bool eligible;
	md5RefinementMode_t mode;
	std::vector<md5RefinementVec3_t> positions;
	std::vector<md5RefinementVec2_t> texCoords;
	// Optional unrefined bind-pose shading normals (one per source vertex).
	// When present, original vertices keep their exact normal and newly
	// inserted vertices interpolate across their parent base triangle.
	std::vector<md5RefinementVec3_t> shadingNormals;
	std::vector<int> firstWeight;
	std::vector<int> numWeights;
	std::vector<md5RefinementWeight_t> weights;
	std::vector<int> indexes;

	md5RefinementMeshInput_t()
		: eligible( false )
		, mode( MD5_REFINE_MODE_DEFAULT ) {}
};

struct md5RefinementMeshOutput_t {
	bool refined;
	bool matchedAsPatch;
	int effectiveLevel;
	int baseNumVerts;
	int baseNumTris;
	int creaseEdges;
	int smoothEdges;
	int curvedEdges;
	float maxDisplacement;
	std::vector<md5RefinementVec3_t> positions;
	std::vector<md5RefinementVec2_t> texCoords;
	std::vector<md5RefinementVec3_t> shadingNormals;
	std::vector<int> firstWeight;
	std::vector<int> numWeights;
	std::vector<md5RefinementWeight_t> weights;
	std::vector<int> indexes;

	md5RefinementMeshOutput_t()
		: refined( false )
		, matchedAsPatch( false )
		, effectiveLevel( 0 )
		, baseNumVerts( 0 )
		, baseNumTris( 0 )
		, creaseEdges( 0 )
		, smoothEdges( 0 )
		, curvedEdges( 0 )
		, maxDisplacement( 0.0f ) {}
};

struct md5RefinementOverrideRule_t {
	const char *modelPattern;
	const char *materialPattern;
	md5RefinementMode_t mode;
};

namespace Md5RefinementCoreDetail {

static const float kPi = 3.14159265358979323846f;
static const float kDegToRad = kPi / 180.0f;
static const float kWeldEpsilon = 1.0e-4f;
static const float kWeldEpsilonSq = kWeldEpsilon * kWeldEpsilon;
static const float kWeldCellSize = 1.0e-3f;
static const float kUvMatchEpsilonSq = 1.0e-8f;
static const float kPatchMaxDist = 0.20f;
static const float kPatchMinDist = 1.0e-4f;
static const int kPatchMaxVerts = 48;
static const float kSmoothFullyMinCreaseDeg = 75.0f;
static const float kMinCurvatureSkipDisp = 1.0e-3f;
static const float kMaxEdgeVectorRatio = 0.90f;

inline md5RefinementVec3_t MakeVec3( float x, float y, float z ) {
	md5RefinementVec3_t v;
	v.x = x;
	v.y = y;
	v.z = z;
	return v;
}

inline md5RefinementVec3_t VecAdd( const md5RefinementVec3_t &a, const md5RefinementVec3_t &b ) {
	return MakeVec3( a.x + b.x, a.y + b.y, a.z + b.z );
}

inline md5RefinementVec3_t VecSub( const md5RefinementVec3_t &a, const md5RefinementVec3_t &b ) {
	return MakeVec3( a.x - b.x, a.y - b.y, a.z - b.z );
}

inline md5RefinementVec3_t VecScale( const md5RefinementVec3_t &a, float s ) {
	return MakeVec3( a.x * s, a.y * s, a.z * s );
}

inline float VecDot( const md5RefinementVec3_t &a, const md5RefinementVec3_t &b ) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline md5RefinementVec3_t VecCross( const md5RefinementVec3_t &a, const md5RefinementVec3_t &b ) {
	return MakeVec3(
		a.y * b.z - a.z * b.y,
		a.z * b.x - a.x * b.z,
		a.x * b.y - a.y * b.x );
}

inline float VecLenSq( const md5RefinementVec3_t &a ) {
	return VecDot( a, a );
}

inline float VecLen( const md5RefinementVec3_t &a ) {
	return std::sqrt( VecLenSq( a ) );
}

inline md5RefinementVec3_t VecNormalizeSafe( const md5RefinementVec3_t &a, bool *valid = nullptr ) {
	const float lenSq = VecLenSq( a );
	if ( lenSq <= 1.0e-20f || !std::isfinite( lenSq ) ) {
		if ( valid != nullptr ) {
			*valid = false;
		}
		return MakeVec3( 0.0f, 0.0f, 0.0f );
	}
	const float invLen = 1.0f / std::sqrt( lenSq );
	if ( valid != nullptr ) {
		*valid = true;
	}
	return VecScale( a, invLen );
}

inline float ClampFloat( float v, float lo, float hi ) {
	return v < lo ? lo : ( v > hi ? hi : v );
}

inline uint64_t PackCellKey( int64_t ix, int64_t iy, int64_t iz ) {
	const uint64_t ux = static_cast<uint64_t>( ix ) * 73856093ull;
	const uint64_t uy = static_cast<uint64_t>( iy ) * 19349663ull;
	const uint64_t uz = static_cast<uint64_t>( iz ) * 83492791ull;
	return ux ^ uy ^ uz;
}

inline uint64_t PackEdgeKey( int a, int b ) {
	const uint32_t lo = static_cast<uint32_t>( a < b ? a : b );
	const uint32_t hi = static_cast<uint32_t>( a < b ? b : a );
	return ( static_cast<uint64_t>( lo ) << 32 ) | static_cast<uint64_t>( hi );
}

inline bool ContainsAsciiNoCase( const char *haystack, const char *needle ) {
	if ( haystack == nullptr || needle == nullptr || needle[0] == '\0' ) {
		return false;
	}
	const size_t needleLen = std::strlen( needle );
	for ( const char *p = haystack; *p != '\0'; ++p ) {
		size_t i = 0;
		while ( i < needleLen && p[i] != '\0' ) {
			const unsigned char c1 = static_cast<unsigned char>( p[i] );
			const unsigned char c2 = static_cast<unsigned char>( needle[i] );
			const int l1 = ( c1 == '\\' ) ? '/' : std::tolower( c1 );
			const int l2 = ( c2 == '\\' ) ? '/' : std::tolower( c2 );
			if ( l1 != l2 ) {
				break;
			}
			++i;
		}
		if ( i == needleLen ) {
			return true;
		}
	}
	return false;
}

inline bool EqualsAsciiNoCase( const char *a, const char *b ) {
	if ( a == nullptr || b == nullptr ) {
		return false;
	}
	while ( *a != '\0' && *b != '\0' ) {
		const unsigned char c1 = static_cast<unsigned char>( *a++ );
		const unsigned char c2 = static_cast<unsigned char>( *b++ );
		const int l1 = ( c1 == '\\' ) ? '/' : std::tolower( c1 );
		const int l2 = ( c2 == '\\' ) ? '/' : std::tolower( c2 );
		if ( l1 != l2 ) {
			return false;
		}
	}
	return *a == '\0' && *b == '\0';
}

inline bool StartsWithAsciiNoCase( const char *str, const char *prefix ) {
	if ( str == nullptr || prefix == nullptr ) {
		return false;
	}
	while ( *prefix != '\0' ) {
		if ( *str == '\0' ) {
			return false;
		}
		const unsigned char c1 = static_cast<unsigned char>( *str++ );
		const unsigned char c2 = static_cast<unsigned char>( *prefix++ );
		const int l1 = ( c1 == '\\' ) ? '/' : std::tolower( c1 );
		const int l2 = ( c2 == '\\' ) ? '/' : std::tolower( c2 );
		if ( l1 != l2 ) {
			return false;
		}
	}
	return true;
}

inline bool MatchesRulePattern( const char *value, const char *pattern ) {
	if ( pattern == nullptr || pattern[0] == '\0' ) {
		return true;
	}
	if ( value == nullptr || value[0] == '\0' ) {
		return false;
	}
	const size_t patLen = std::strlen( pattern );
	if ( pattern[patLen - 1] == '/' ) {
		return StartsWithAsciiNoCase( value, pattern );
	}
	return EqualsAsciiNoCase( value, pattern );
}

inline void BlendAndCapWeights(
	const std::vector<md5RefinementWeight_t> *srcA, float factorA,
	const std::vector<md5RefinementWeight_t> *srcB, float factorB,
	const std::vector<md5RefinementWeight_t> *srcC, float factorC,
	int maxWeights,
	std::vector<md5RefinementWeight_t> &out ) {
	out.clear();
	if ( maxWeights <= 0 ) {
		maxWeights = 4;
	}

	auto accumulate = [&]( const std::vector<md5RefinementWeight_t> *src, float factor ) {
		if ( src == nullptr || factor <= 0.0f ) {
			return;
		}
		for ( size_t i = 0; i < src->size(); ++i ) {
			const md5RefinementWeight_t &w = ( *src )[i];
			const float contrib = w.weight * factor;
			if ( contrib <= 0.0f || !std::isfinite( contrib ) ) {
				continue;
			}
			bool merged = false;
			for ( size_t j = 0; j < out.size(); ++j ) {
				if ( out[j].jointIndex == w.jointIndex ) {
					out[j].weight += contrib;
					merged = true;
					break;
				}
			}
			if ( !merged ) {
				md5RefinementWeight_t entry;
				entry.jointIndex = w.jointIndex;
				entry.weight = contrib;
				out.push_back( entry );
			}
		}
	};

	accumulate( srcA, factorA );
	accumulate( srcB, factorB );
	accumulate( srcC, factorC );

	// Sort descending by weight, deterministic tie-break by joint index.
	std::sort( out.begin(), out.end(),
		[]( const md5RefinementWeight_t &a, const md5RefinementWeight_t &b ) {
			if ( a.weight != b.weight ) {
				return a.weight > b.weight;
			}
			return a.jointIndex < b.jointIndex;
		} );

	if ( static_cast<int>( out.size() ) > maxWeights ) {
		out.resize( static_cast<size_t>( maxWeights ) );
	}

	float sum = 0.0f;
	for ( size_t i = 0; i < out.size(); ++i ) {
		sum += out[i].weight;
	}
	if ( sum > 1.0e-12f ) {
		const float invSum = 1.0f / sum;
		for ( size_t i = 0; i < out.size(); ++i ) {
			out[i].weight *= invSum;
		}
	} else if ( srcA != nullptr && !srcA->empty() ) {
		out.clear();
		md5RefinementWeight_t fallback;
		fallback.jointIndex = ( *srcA )[0].jointIndex;
		fallback.weight = 1.0f;
		out.push_back( fallback );
	}
}

struct EdgeIncidentFace_t {
	int faceIndex;
	int meshIndex;
	int srcV0;
	int srcV1;
};

struct WeldedEdgeInfo_t {
	int w0;
	int w1;
	bool isCrease;
	bool smoothFully;
	float fade;
	md5RefinementVec3_t phongVec;
	std::vector<EdgeIncidentFace_t> faces;

	WeldedEdgeInfo_t()
		: w0( -1 )
		, w1( -1 )
		, isCrease( true )
		, smoothFully( false )
		, fade( 0.0f )
		, phongVec( MakeVec3( 0.0f, 0.0f, 0.0f ) ) {}
};

struct EdgeSubdivKey_t {
	int v0;
	int v1;
	int step;
	bool operator==( const EdgeSubdivKey_t &other ) const {
		return v0 == other.v0 && v1 == other.v1 && step == other.step;
	}
};

struct EdgeSubdivKeyHash_t {
	size_t operator()( const EdgeSubdivKey_t &k ) const {
		uint64_t h = static_cast<uint64_t>( static_cast<uint32_t>( k.v0 ) ) * 73856093ull;
		h ^= static_cast<uint64_t>( static_cast<uint32_t>( k.v1 ) ) * 19349663ull;
		h ^= static_cast<uint64_t>( static_cast<uint32_t>( k.step ) ) * 83492791ull;
		return static_cast<size_t>( h ^ ( h >> 33 ) );
	}
};

} // namespace Md5RefinementCoreDetail

// Default engine-side model/material override table (REN-14 item 3).
// Prefix entries end with '/'; exact entries have no trailing slash.
inline const md5RefinementOverrideRule_t *Md5RefinementCore_DefaultOverrides( int &outCount ) {
	static const md5RefinementOverrideRule_t kRules[] = {
		// Large vehicle/turret models stored under models/monsters/ are hard-surface machinery.
		{ "models/monsters/troopcarrier/", nullptr, MD5_REFINE_MODE_KEEP_SHARP },
		{ "models/monsters/air_defense_cannon/", nullptr, MD5_REFINE_MODE_KEEP_SHARP },
		{ "models/monsters/turret/", nullptr, MD5_REFINE_MODE_KEEP_SHARP },
		{ "models/monsters/turret_bunker01/", nullptr, MD5_REFINE_MODE_KEEP_SHARP },
		// Hard flat accessories, alpha cards, and muzzle quads on character rigs.
		{ nullptr, "models/monsters/gladiator/shield", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/monsters/gunner_gundoors_base", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/weapons/mp_guns/w_sg_mod_ammo", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/weapons/mp_guns/w_hb_battery", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/mapobjects/marine/equipment/comm", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/characters/marine/teeth", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/monsters/gladiator/glad_teeth_lo", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/monsters/strogg_marine/smv_teeth", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/characters/marine/hair", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/characters/marine/hair_mp", MD5_REFINE_MODE_KEEP_SHARP },
		{ nullptr, "models/weapons/blaster/flare", MD5_REFINE_MODE_KEEP_SHARP },
		// Low-sided (6-sided, 60-degree) cylindrical barrels and pipes that the
		// 45-degree dihedral crease test would otherwise classify as sharp.
		{ nullptr, "models/mapobjects/strogg/barrels/stroyent", MD5_REFINE_MODE_SMOOTH_FULLY },
		{ nullptr, "models/mapobjects/strogg/barrels/barrel_st_lo", MD5_REFINE_MODE_SMOOTH_FULLY },
		{ nullptr, "textures/common_misc/pipe1_1_red", MD5_REFINE_MODE_SMOOTH_FULLY },
		{ nullptr, "textures/common_misc/pipe1_1_black", MD5_REFINE_MODE_SMOOTH_FULLY },
	};
	outCount = static_cast<int>( sizeof( kRules ) / sizeof( kRules[0] ) );
	return kRules;
}

// Returns true when an MD5 model path belongs to the animated-character scope.
inline bool Md5RefinementCore_IsCharacterModelPath( const char *modelName ) {
	using namespace Md5RefinementCoreDetail;
	if ( modelName == nullptr || modelName[0] == '\0' ) {
		return false;
	}
	if ( StartsWithAsciiNoCase( modelName, "models/characters/" )
		|| StartsWithAsciiNoCase( modelName, "models/lipsync/" )
		|| StartsWithAsciiNoCase( modelName, "models/monsters/" )
		|| StartsWithAsciiNoCase( modelName, "models/players/" )
		|| StartsWithAsciiNoCase( modelName, "models/md5/characters/" )
		|| StartsWithAsciiNoCase( modelName, "models/md5/monsters/" )
		|| StartsWithAsciiNoCase( modelName, "models/md5/heads/" )
		|| StartsWithAsciiNoCase( modelName, "models/cinematics/mcc_makron/" )
		|| StartsWithAsciiNoCase( modelName, "models/levels/recomposition/grunt_jumping" )
		|| StartsWithAsciiNoCase( modelName, "models/mapobjects/strogg/bio_machines/crucified_guy/" )
		|| StartsWithAsciiNoCase( modelName, "models/mapobjects/strogg/bio_machines/human_battery_" ) ) {
		return true;
	}
	return false;
}

// Resolves eligibility and refinement mode for one MD5 sub-mesh.
inline bool Md5RefinementCore_ResolveSubMeshPolicy(
	const char *modelName,
	const char *materialName,
	md5RefinementScope_t scope,
	md5RefinementMode_t &outMode,
	const md5RefinementOverrideRule_t *customRules = nullptr,
	int customRuleCount = 0 ) {
	using namespace Md5RefinementCoreDetail;
	outMode = MD5_REFINE_MODE_DEFAULT;

	const md5RefinementOverrideRule_t *rules = customRules;
	int ruleCount = customRuleCount;
	if ( rules == nullptr ) {
		rules = Md5RefinementCore_DefaultOverrides( ruleCount );
	}

	bool matchedOverride = false;
	for ( int i = 0; i < ruleCount; ++i ) {
		const md5RefinementOverrideRule_t &rule = rules[i];
		if ( MatchesRulePattern( modelName, rule.modelPattern )
			&& MatchesRulePattern( materialName, rule.materialPattern ) ) {
			outMode = rule.mode;
			matchedOverride = true;
			break;
		}
	}

	if ( outMode == MD5_REFINE_MODE_KEEP_SHARP ) {
		return false;
	}

	if ( scope == MD5_REFINE_SCOPE_ALL_MD5 ) {
		return true;
	}

	if ( Md5RefinementCore_IsCharacterModelPath( modelName ) ) {
		return true;
	}

	// First-person character arms inside weapon models carry character materials.
	if ( materialName != nullptr && StartsWithAsciiNoCase( materialName, "models/characters/" ) ) {
		return true;
	}

	// Explicit SMOOTH_FULLY override on a model/material opts it in when scope == characters?
	// Keep character scope strictly on characters unless scope == ALL_MD5, unless the rule
	// explicitly matched a character model.
	(void)matchedOverride;
	return false;
}

// Refines a full MD5 model's sub-meshes jointly so cross-submesh seams and
// floating decal patches stay crack-free and lockstep-curved.
inline void Md5RefinementCore_RefineModel(
	const std::vector<md5RefinementMeshInput_t> &inputs,
	const md5RefinementParams_t &rawParams,
	std::vector<md5RefinementMeshOutput_t> &outputs ) {
	using namespace Md5RefinementCoreDetail;

	const size_t meshCount = inputs.size();
	outputs.clear();
	outputs.resize( meshCount );

	md5RefinementParams_t params = rawParams;
	params.level = params.level < 0 ? 0 : ( params.level > 2 ? 2 : params.level );
	params.creaseAngleDeg = ClampFloat( params.creaseAngleDeg, 5.0f, 180.0f );
	params.strength = ClampFloat( params.strength, 0.0f, 1.0f );
	if ( params.maxWeightsPerNewVert <= 0 ) {
		params.maxWeightsPerNewVert = 4;
	}

	auto copyUnrefined = [&]( size_t m ) {
		const md5RefinementMeshInput_t &in = inputs[m];
		md5RefinementMeshOutput_t &out = outputs[m];
		out.refined = false;
		out.matchedAsPatch = false;
		out.effectiveLevel = 0;
		out.baseNumVerts = static_cast<int>( in.positions.size() );
		out.baseNumTris = static_cast<int>( in.indexes.size() / 3 );
		out.positions = in.positions;
		out.texCoords = in.texCoords;
		out.shadingNormals = in.shadingNormals;
		out.firstWeight = in.firstWeight;
		out.numWeights = in.numWeights;
		out.weights = in.weights;
		out.indexes = in.indexes;
	};

	if ( params.level <= 0 || params.strength <= 0.0f || meshCount == 0 ) {
		for ( size_t m = 0; m < meshCount; ++m ) {
			copyUnrefined( m );
		}
		return;
	}

	// Validate each sub-mesh and collect eligibility.
	std::vector<bool> meshEligible( meshCount, false );
	for ( size_t m = 0; m < meshCount; ++m ) {
		const md5RefinementMeshInput_t &in = inputs[m];
		const size_t nv = in.positions.size();
		const size_t ni = in.indexes.size();
		if ( !in.eligible || in.mode == MD5_REFINE_MODE_KEEP_SHARP || nv == 0 || ni < 3 || ( ni % 3 ) != 0
			|| in.texCoords.size() != nv || in.firstWeight.size() != nv || in.numWeights.size() != nv ) {
			copyUnrefined( m );
			continue;
		}
		bool geometryValid = true;
		for ( size_t v = 0; v < nv; ++v ) {
			const md5RefinementVec3_t &p = in.positions[v];
			const md5RefinementVec2_t &uv = in.texCoords[v];
			if ( !std::isfinite( p.x ) || !std::isfinite( p.y ) || !std::isfinite( p.z )
				|| !std::isfinite( uv.s ) || !std::isfinite( uv.t ) ) {
				geometryValid = false;
				break;
			}
		}
		if ( geometryValid ) {
			for ( size_t idx = 0; idx < ni; ++idx ) {
				const int vi = in.indexes[idx];
				if ( vi < 0 || static_cast<size_t>( vi ) >= nv ) {
					geometryValid = false;
					break;
				}
			}
		}
		if ( !geometryValid ) {
			copyUnrefined( m );
			continue;
		}
		meshEligible[m] = true;
	}

	// Detect floating offset decal patches (e.g. marine shoulder decals hovering
	// 0.01-0.20 units above the underlying body mesh).
	std::vector<int> patchHostMesh( meshCount, -1 );
	std::vector<std::vector<int>> patchHostSrcVert( meshCount );
	std::vector<std::vector<md5RefinementVec3_t>> patchOffsets( meshCount );

	bool hasPatchCandidate = false;
	for ( size_t m = 0; m < meshCount; ++m ) {
		if ( meshEligible[m] && static_cast<int>( inputs[m].positions.size() ) <= kPatchMaxVerts ) {
			hasPatchCandidate = true;
			break;
		}
	}

	// Build each candidate host's spatial grid at most once instead of rebuilding
	// per (patch, host) pair.
	std::vector<std::unordered_map<uint64_t, std::vector<int>>> hostGrids;
	std::vector<bool> hostGridBuilt;
	if ( hasPatchCandidate ) {
		hostGrids.resize( meshCount );
		hostGridBuilt.assign( meshCount, false );
	}
	const float invPatchCell = 1.0f / kPatchMaxDist;

	for ( size_t m = 0; m < meshCount; ++m ) {
		if ( !meshEligible[m] ) {
			continue;
		}
		const md5RefinementMeshInput_t &cand = inputs[m];
		const size_t candVerts = cand.positions.size();
		if ( candVerts == 0 || static_cast<int>( candVerts ) > kPatchMaxVerts ) {
			continue;
		}

		// Find the largest eligible host mesh whose vertices all sit within
		// (kPatchMinDist, kPatchMaxDist] of every candidate vertex.
		int bestHost = -1;
		float bestMaxDist = kPatchMaxDist + 1.0f;
		std::vector<int> bestMap;
		std::vector<int> mapVerts( candVerts, -1 );

		for ( size_t h = 0; h < meshCount; ++h ) {
			if ( h == m || !meshEligible[h] ) {
				continue;
			}
			const md5RefinementMeshInput_t &host = inputs[h];
			if ( host.positions.size() <= candVerts ) {
				continue;
			}

			std::unordered_map<uint64_t, std::vector<int>> &hostGrid = hostGrids[h];
			if ( !hostGridBuilt[h] ) {
				hostGrid.reserve( host.positions.size() );
				for ( size_t hv = 0; hv < host.positions.size(); ++hv ) {
					const md5RefinementVec3_t &p = host.positions[hv];
					const int64_t ix = static_cast<int64_t>( std::floor( p.x * invPatchCell ) );
					const int64_t iy = static_cast<int64_t>( std::floor( p.y * invPatchCell ) );
					const int64_t iz = static_cast<int64_t>( std::floor( p.z * invPatchCell ) );
					hostGrid[PackCellKey( ix, iy, iz )].push_back( static_cast<int>( hv ) );
				}
				hostGridBuilt[h] = true;
			}

			std::fill( mapVerts.begin(), mapVerts.end(), -1 );
			float maxNearest = 0.0f;
			int offsetVertCount = 0;
			bool allMatched = true;

			for ( size_t cv = 0; cv < candVerts; ++cv ) {
				const md5RefinementVec3_t &cp = cand.positions[cv];
				const int64_t cx = static_cast<int64_t>( std::floor( cp.x * invPatchCell ) );
				const int64_t cy = static_cast<int64_t>( std::floor( cp.y * invPatchCell ) );
				const int64_t cz = static_cast<int64_t>( std::floor( cp.z * invPatchCell ) );

				int nearestHv = -1;
				float nearestDistSq = kPatchMaxDist * kPatchMaxDist;
				for ( int64_t dx = -1; dx <= 1; ++dx ) {
					for ( int64_t dy = -1; dy <= 1; ++dy ) {
						for ( int64_t dz = -1; dz <= 1; ++dz ) {
							auto it = hostGrid.find( PackCellKey( cx + dx, cy + dy, cz + dz ) );
							if ( it == hostGrid.end() ) {
								continue;
							}
							const std::vector<int> &bucket = it->second;
							for ( size_t bi = 0; bi < bucket.size(); ++bi ) {
								const int hv = bucket[bi];
								const float dSq = VecLenSq( VecSub( cp, host.positions[hv] ) );
								if ( dSq <= nearestDistSq ) {
									nearestDistSq = dSq;
									nearestHv = hv;
								}
							}
						}
					}
				}

				if ( nearestHv < 0 ) {
					allMatched = false;
					break;
				}
				const float dist = std::sqrt( nearestDistSq );
				if ( dist > kPatchMinDist ) {
					++offsetVertCount;
				}
				if ( dist > maxNearest ) {
					maxNearest = dist;
				}
				mapVerts[cv] = nearestHv;
			}

			// Require that every vertex maps closely AND at least half are strictly offset
			// (not an exact-coincident shared-seam mesh).
			if ( allMatched && offsetVertCount * 2 >= static_cast<int>( candVerts ) && maxNearest < bestMaxDist ) {
				bestMaxDist = maxNearest;
				bestHost = static_cast<int>( h );
				bestMap.swap( mapVerts );
				// The swap hands mapVerts bestMap's old buffer, which is empty after
				// the first match. Size it again for the next host; the fill at the
				// top of the loop resets the values.
				mapVerts.resize( candVerts );
			}
		}

		if ( bestHost >= 0 ) {
			patchHostMesh[m] = bestHost;
			patchHostSrcVert[m] = bestMap;
			patchOffsets[m].resize( candVerts );
			const md5RefinementMeshInput_t &host = inputs[bestHost];
			for ( size_t cv = 0; cv < candVerts; ++cv ) {
				patchOffsets[m][cv] = VecSub( cand.positions[cv], host.positions[bestMap[cv]] );
			}
		}
	}

	// Step 1: Weld bind-pose 3D positions across all eligible non-patch sub-meshes.
	std::vector<md5RefinementVec3_t> weldedPos;
	std::vector<std::vector<md5RefinementWeight_t>> weldedWeights;
	std::vector<std::vector<int>> srcToWelded( meshCount );
	std::unordered_map<uint64_t, std::vector<int>> weldGrid;
	const float invWeldCell = 1.0f / kWeldCellSize;

	for ( size_t m = 0; m < meshCount; ++m ) {
		if ( !meshEligible[m] || patchHostMesh[m] >= 0 ) {
			continue;
		}
		const md5RefinementMeshInput_t &in = inputs[m];
		const size_t nv = in.positions.size();
		srcToWelded[m].resize( nv, -1 );

		for ( size_t v = 0; v < nv; ++v ) {
			const md5RefinementVec3_t &p = in.positions[v];
			const int64_t ix = static_cast<int64_t>( std::floor( p.x * invWeldCell ) );
			const int64_t iy = static_cast<int64_t>( std::floor( p.y * invWeldCell ) );
			const int64_t iz = static_cast<int64_t>( std::floor( p.z * invWeldCell ) );

			int found = -1;
			for ( int64_t dx = -1; dx <= 1 && found < 0; ++dx ) {
				for ( int64_t dy = -1; dy <= 1 && found < 0; ++dy ) {
					for ( int64_t dz = -1; dz <= 1 && found < 0; ++dz ) {
						auto it = weldGrid.find( PackCellKey( ix + dx, iy + dy, iz + dz ) );
						if ( it == weldGrid.end() ) {
							continue;
						}
						const std::vector<int> &bucket = it->second;
						for ( size_t bi = 0; bi < bucket.size(); ++bi ) {
							const int wid = bucket[bi];
							if ( VecLenSq( VecSub( p, weldedPos[wid] ) ) <= kWeldEpsilonSq ) {
								found = wid;
								break;
							}
						}
					}
				}
			}

			if ( found < 0 ) {
				found = static_cast<int>( weldedPos.size() );
				weldedPos.push_back( p );
				std::vector<md5RefinementWeight_t> wlist;
				const int fw = in.firstWeight[v];
				const int nw = in.numWeights[v];
				if ( fw >= 0 && nw > 0 && static_cast<size_t>( fw + nw ) <= in.weights.size() ) {
					wlist.assign( in.weights.begin() + fw, in.weights.begin() + fw + nw );
				}
				weldedWeights.push_back( std::move( wlist ) );
				weldGrid[PackCellKey( ix, iy, iz )].push_back( found );
			}
			srcToWelded[m][v] = found;
		}
	}

	const size_t numWelded = weldedPos.size();
	if ( numWelded == 0 ) {
		for ( size_t m = 0; m < meshCount; ++m ) {
			copyUnrefined( m );
		}
		return;
	}

	// Step 2: Compute face normals, per-source unwelded normals (for split-normal
	// crease detection), angle-weighted welded geometric normals, and welded edges.
	struct GlobalFace_t {
		int meshIndex;
		md5RefinementVec3_t normal;
		int w[3];
		float cornerAngle[3];
		bool valid;
	};
	std::vector<GlobalFace_t> globalFaces;
	std::vector<std::vector<int>> weldedIncidentFaces( numWelded );
	std::vector<std::vector<md5RefinementVec3_t>> unweldedNormals( meshCount );
	std::vector<md5RefinementVec3_t> weldedNormals( numWelded, MakeVec3( 0.0f, 0.0f, 0.0f ) );
	std::unordered_map<uint64_t, WeldedEdgeInfo_t> weldedEdges;

	for ( size_t m = 0; m < meshCount; ++m ) {
		if ( !meshEligible[m] || patchHostMesh[m] >= 0 ) {
			continue;
		}
		const md5RefinementMeshInput_t &in = inputs[m];
		unweldedNormals[m].assign( in.positions.size(), MakeVec3( 0.0f, 0.0f, 0.0f ) );
		const size_t numTris = in.indexes.size() / 3;

		for ( size_t t = 0; t < numTris; ++t ) {
			const int i0 = in.indexes[t * 3 + 0];
			const int i1 = in.indexes[t * 3 + 1];
			const int i2 = in.indexes[t * 3 + 2];
			if ( i0 < 0 || i1 < 0 || i2 < 0
				|| static_cast<size_t>( i0 ) >= in.positions.size()
				|| static_cast<size_t>( i1 ) >= in.positions.size()
				|| static_cast<size_t>( i2 ) >= in.positions.size() ) {
				continue;
			}
			const int w0 = srcToWelded[m][i0];
			const int w1 = srcToWelded[m][i1];
			const int w2 = srcToWelded[m][i2];
			if ( w0 == w1 || w1 == w2 || w2 == w0 ) {
				continue;
			}

			const md5RefinementVec3_t &p0 = weldedPos[w0];
			const md5RefinementVec3_t &p1 = weldedPos[w1];
			const md5RefinementVec3_t &p2 = weldedPos[w2];
			const md5RefinementVec3_t rawCross = VecCross( VecSub( p1, p0 ), VecSub( p2, p0 ) );
			bool validNorm = false;
			const md5RefinementVec3_t fNorm = VecNormalizeSafe( rawCross, &validNorm );
			if ( !validNorm ) {
				continue;
			}

			// Accumulate area-weighted unwelded normals for split-normal detection.
			unweldedNormals[m][i0] = VecAdd( unweldedNormals[m][i0], rawCross );
			unweldedNormals[m][i1] = VecAdd( unweldedNormals[m][i1], rawCross );
			unweldedNormals[m][i2] = VecAdd( unweldedNormals[m][i2], rawCross );

			const md5RefinementVec3_t e01 = VecNormalizeSafe( VecSub( p1, p0 ) );
			const md5RefinementVec3_t e02 = VecNormalizeSafe( VecSub( p2, p0 ) );
			const md5RefinementVec3_t e12 = VecNormalizeSafe( VecSub( p2, p1 ) );
			const md5RefinementVec3_t e10 = VecScale( e01, -1.0f );
			const md5RefinementVec3_t e20 = VecScale( e02, -1.0f );
			const md5RefinementVec3_t e21 = VecScale( e12, -1.0f );

			const float ang0 = std::acos( ClampFloat( VecDot( e01, e02 ), -1.0f, 1.0f ) );
			const float ang1 = std::acos( ClampFloat( VecDot( e12, e10 ), -1.0f, 1.0f ) );
			const float ang2 = std::acos( ClampFloat( VecDot( e20, e21 ), -1.0f, 1.0f ) );

			weldedNormals[w0] = VecAdd( weldedNormals[w0], VecScale( fNorm, ang0 ) );
			weldedNormals[w1] = VecAdd( weldedNormals[w1], VecScale( fNorm, ang1 ) );
			weldedNormals[w2] = VecAdd( weldedNormals[w2], VecScale( fNorm, ang2 ) );

			const int faceIdx = static_cast<int>( globalFaces.size() );
			GlobalFace_t gf;
			gf.meshIndex = static_cast<int>( m );
			gf.normal = fNorm;
			gf.w[0] = w0;
			gf.w[1] = w1;
			gf.w[2] = w2;
			gf.cornerAngle[0] = ang0;
			gf.cornerAngle[1] = ang1;
			gf.cornerAngle[2] = ang2;
			gf.valid = true;
			globalFaces.push_back( gf );
			weldedIncidentFaces[w0].push_back( faceIdx );
			weldedIncidentFaces[w1].push_back( faceIdx );
			weldedIncidentFaces[w2].push_back( faceIdx );

			const int triSrc[3] = { i0, i1, i2 };
			const int triW[3] = { w0, w1, w2 };
			for ( int edgeIdx = 0; edgeIdx < 3; ++edgeIdx ) {
				const int aIdx = edgeIdx;
				const int bIdx = ( edgeIdx + 1 ) % 3;
				const int wa = triW[aIdx];
				const int wb = triW[bIdx];
				const uint64_t key = PackEdgeKey( wa, wb );
				WeldedEdgeInfo_t &edge = weldedEdges[key];
				if ( edge.w0 < 0 ) {
					edge.w0 = wa < wb ? wa : wb;
					edge.w1 = wa < wb ? wb : wa;
				}
				EdgeIncidentFace_t inc;
				inc.faceIndex = faceIdx;
				inc.meshIndex = static_cast<int>( m );
				inc.srcV0 = ( wa < wb ) ? triSrc[aIdx] : triSrc[bIdx];
				inc.srcV1 = ( wa < wb ) ? triSrc[bIdx] : triSrc[aIdx];
				edge.faces.push_back( inc );
			}
		}

		for ( size_t v = 0; v < unweldedNormals[m].size(); ++v ) {
			unweldedNormals[m][v] = VecNormalizeSafe( unweldedNormals[m][v] );
		}
	}

	for ( size_t w = 0; w < numWelded; ++w ) {
		weldedNormals[w] = VecNormalizeSafe( weldedNormals[w] );
	}

	// Step 3: Classify crease edges and track crease-incident vertices.
	const float cosDefaultCrease = std::cos( params.creaseAngleDeg * kDegToRad );
	const float smoothFullyDeg = params.creaseAngleDeg > kSmoothFullyMinCreaseDeg
		? params.creaseAngleDeg : kSmoothFullyMinCreaseDeg;
	const float cosSmoothFullyCrease = std::cos( smoothFullyDeg * kDegToRad );

	std::vector<int> vertexCreaseCount( numWelded, 0 );

	for ( auto &kv : weldedEdges ) {
		WeldedEdgeInfo_t &edge = kv.second;
		edge.smoothFully = false;
		for ( size_t fi = 0; fi < edge.faces.size(); ++fi ) {
			if ( inputs[edge.faces[fi].meshIndex].mode == MD5_REFINE_MODE_SMOOTH_FULLY ) {
				edge.smoothFully = true;
				break;
			}
		}

		const float cosThresh = edge.smoothFully ? cosSmoothFullyCrease : cosDefaultCrease;
		bool isCrease = false;
		if ( edge.faces.size() != 2 ) {
			isCrease = true;
		} else {
			const EdgeIncidentFace_t &inc0 = edge.faces[0];
			const EdgeIncidentFace_t &inc1 = edge.faces[1];
			const GlobalFace_t &f0 = globalFaces[inc0.faceIndex];
			const GlobalFace_t &f1 = globalFaces[inc1.faceIndex];
			const float faceDot = VecDot( f0.normal, f1.normal );
			if ( faceDot < cosThresh ) {
				isCrease = true;
			} else if ( !edge.smoothFully && inc0.meshIndex == inc1.meshIndex ) {
				// Check for explicit smoothing-normal splits within the same sub-mesh.
				// UV seams naturally split vertex indices without intending a hard crease,
				// so distinguish pure smoothing splits (identical UVs) or sharp normal
				// divergence across both endpoints from ordinary smooth UV seams.
				const bool split0 = ( inc0.srcV0 != inc1.srcV0 );
				const bool split1 = ( inc0.srcV1 != inc1.srcV1 );
				if ( split0 || split1 ) {
					const md5RefinementMeshInput_t &in = inputs[inc0.meshIndex];
					auto uvSame = [&]( int va, int vb ) -> bool {
						const float ds = in.texCoords[va].s - in.texCoords[vb].s;
						const float dt = in.texCoords[va].t - in.texCoords[vb].t;
						return ( ds * ds + dt * dt ) <= kUvMatchEpsilonSq;
					};
					const bool sameUv = uvSame( inc0.srcV0, inc1.srcV0 ) && uvSame( inc0.srcV1, inc1.srcV1 );
					if ( sameUv ) {
						// Split vertex indices with identical UVs exist solely to split shading normals.
						isCrease = true;
					} else if ( split0 && split1 ) {
						// If authored/unwelded shading normals diverge sharply at BOTH endpoints, treat as crease.
						const auto &nArr = in.shadingNormals.size() == in.positions.size()
							? in.shadingNormals
							: unweldedNormals[inc0.meshIndex];
						const float d0 = VecDot( nArr[inc0.srcV0], nArr[inc1.srcV0] );
						const float d1 = VecDot( nArr[inc0.srcV1], nArr[inc1.srcV1] );
						if ( d0 < cosThresh && d1 < cosThresh ) {
							isCrease = true;
						}
					}
				}
			}
		}

		edge.isCrease = isCrease;
		if ( isCrease ) {
			++vertexCreaseCount[edge.w0];
			++vertexCreaseCount[edge.w1];
		}
	}

	// Compute the smooth-sector geometric normal around welded vertex `w` for the
	// connected component of faces reachable from `seedFaceIdx` across non-crease
	// edges incident to `w`. This keeps curved cylinder walls and 90-degree flat
	// end-caps cleanly separated at rim vertices under SMOOTH_FULLY.
	std::vector<int> sectorQueue;
	std::vector<int> sectorVisited;
	sectorQueue.reserve( 32 );
	sectorVisited.reserve( 32 );
	auto computeSmoothSectorNormal = [&]( int w, int seedFaceIdx, bool &outValid ) -> md5RefinementVec3_t {
		outValid = false;
		if ( w < 0 || static_cast<size_t>( w ) >= numWelded || seedFaceIdx < 0 ) {
			return MakeVec3( 0.0f, 0.0f, 0.0f );
		}
		const std::vector<int> &incFaces = weldedIncidentFaces[w];
		if ( incFaces.empty() ) {
			return MakeVec3( 0.0f, 0.0f, 0.0f );
		}
		sectorQueue.clear();
		sectorVisited.clear();
		sectorQueue.push_back( seedFaceIdx );
		sectorVisited.push_back( seedFaceIdx );
		md5RefinementVec3_t accum = MakeVec3( 0.0f, 0.0f, 0.0f );

		for ( size_t qi = 0; qi < sectorQueue.size(); ++qi ) {
			const int curFace = sectorQueue[qi];
			const GlobalFace_t &gf = globalFaces[curFace];
			for ( int c = 0; c < 3; ++c ) {
				if ( gf.w[c] == w ) {
					accum = VecAdd( accum, VecScale( gf.normal, gf.cornerAngle[c] ) );
					break;
				}
			}
			// Walk across non-crease edges incident to `w` belonging to `curFace`.
			for ( int c = 0; c < 3; ++c ) {
				const int otherW = gf.w[c];
				if ( otherW == w ) {
					continue;
				}
				auto eit = weldedEdges.find( PackEdgeKey( w, otherW ) );
				if ( eit == weldedEdges.end() || eit->second.isCrease ) {
					continue;
				}
				const std::vector<EdgeIncidentFace_t> &efaces = eit->second.faces;
				for ( size_t ei = 0; ei < efaces.size(); ++ei ) {
					const int nf = efaces[ei].faceIndex;
					if ( std::find( sectorVisited.begin(), sectorVisited.end(), nf ) == sectorVisited.end() ) {
						sectorVisited.push_back( nf );
						sectorQueue.push_back( nf );
					}
				}
			}
		}
		return VecNormalizeSafe( accum, &outValid );
	};

	// Step 4: Compute per-edge Phong curvature vector E_ij and crease fade f_ij.
	// Using the exact quadratic Phong edge basis:
	//   P(u,v,w) = (u*p0 + v*p1 + w*p2) + alpha * (u*v*f01*E01 + v*w*f12*E12 + w*u*f20*E20)
	// guarantees:
	//   - original vertices never move (u*v = v*w = w*u = 0 at corners),
	//   - shared edges evaluate identically on both sides regardless of opposite vertex,
	//   - creases stay strictly linear (f = 0) and curvature fades quadratically toward them.
	for ( auto &kv : weldedEdges ) {
		WeldedEdgeInfo_t &edge = kv.second;
		const md5RefinementVec3_t &p0 = weldedPos[edge.w0];
		const md5RefinementVec3_t &p1 = weldedPos[edge.w1];
		const md5RefinementVec3_t chord = VecSub( p1, p0 );
		const float edgeLen = VecLen( chord );
		if ( edgeLen <= 1.0e-7f ) {
			edge.fade = 0.0f;
			edge.phongVec = MakeVec3( 0.0f, 0.0f, 0.0f );
			continue;
		}

		if ( !edge.isCrease ) {
			md5RefinementVec3_t n0;
			md5RefinementVec3_t n1;
			if ( edge.smoothFully && !edge.faces.empty() ) {
				const int seedFace = edge.faces[0].faceIndex;
				bool valid0 = false;
				bool valid1 = false;
				n0 = ( vertexCreaseCount[edge.w0] == 0 )
					? weldedNormals[edge.w0]
					: computeSmoothSectorNormal( edge.w0, seedFace, valid0 );
				n1 = ( vertexCreaseCount[edge.w1] == 0 )
					? weldedNormals[edge.w1]
					: computeSmoothSectorNormal( edge.w1, seedFace, valid1 );
				if ( ( vertexCreaseCount[edge.w0] > 0 && !valid0 ) || ( vertexCreaseCount[edge.w1] > 0 && !valid1 ) ) {
					edge.fade = 0.0f;
					edge.phongVec = MakeVec3( 0.0f, 0.0f, 0.0f );
					continue;
				}
			} else {
				if ( vertexCreaseCount[edge.w0] > 0 || vertexCreaseCount[edge.w1] > 0 ) {
					edge.fade = 0.0f;
					edge.phongVec = MakeVec3( 0.0f, 0.0f, 0.0f );
					continue;
				}
				n0 = weldedNormals[edge.w0];
				n1 = weldedNormals[edge.w1];
			}
			if ( VecLenSq( n0 ) < 0.25f || VecLenSq( n1 ) < 0.25f ) {
				edge.fade = 0.0f;
				edge.phongVec = MakeVec3( 0.0f, 0.0f, 0.0f );
				continue;
			}

			// E_ij = -((p1 - p0).n0)*n0 - ((p0 - p1).n1)*n1
			const float d0 = -VecDot( chord, n0 );
			const float d1 = VecDot( chord, n1 );
			md5RefinementVec3_t eVec = VecAdd( VecScale( n0, d0 ), VecScale( n1, d1 ) );
			const float eLen = VecLen( eVec );
			const float maxE = edgeLen * kMaxEdgeVectorRatio;
			if ( eLen > maxE && eLen > 1.0e-12f ) {
				eVec = VecScale( eVec, maxE / eLen );
			}
			edge.fade = 1.0f;
			edge.phongVec = eVec;
		} else if ( edge.smoothFully && edge.faces.size() == 2 ) {
			// For a SMOOTH_FULLY low-sided cylinder (e.g. a 6-sided barrel), a 90-degree
			// end-cap rim separates a flat planar cap sector from a curved cylinder wall
			// sector. Project the wall sector's radial curvature strictly into the cap
			// plane so the cap stays planar while the circular rim rounds smoothly.
			const int fIdx0 = edge.faces[0].faceIndex;
			const int fIdx1 = edge.faces[1].faceIndex;
			const GlobalFace_t &f0 = globalFaces[fIdx0];
			const GlobalFace_t &f1 = globalFaces[fIdx1];

			bool v0a = false, v1a = false, v0b = false, v1b = false;
			const md5RefinementVec3_t n0_f0 = computeSmoothSectorNormal( edge.w0, fIdx0, v0a );
			const md5RefinementVec3_t n1_f0 = computeSmoothSectorNormal( edge.w1, fIdx0, v1a );
			const md5RefinementVec3_t n0_f1 = computeSmoothSectorNormal( edge.w0, fIdx1, v0b );
			const md5RefinementVec3_t n1_f1 = computeSmoothSectorNormal( edge.w1, fIdx1, v1b );

			if ( v0a && v1a && v0b && v1b ) {
				const bool f0Flat = ( VecDot( n0_f0, f0.normal ) > 0.985f && VecDot( n1_f0, f0.normal ) > 0.985f );
				const bool f1Flat = ( VecDot( n0_f1, f1.normal ) > 0.985f && VecDot( n1_f1, f1.normal ) > 0.985f );
				const bool f0PerpToF1 = ( std::fabs( VecDot( f0.normal, n0_f1 ) ) < 0.35f
					&& std::fabs( VecDot( f0.normal, n1_f1 ) ) < 0.35f );
				const bool f1PerpToF0 = ( std::fabs( VecDot( f1.normal, n0_f0 ) ) < 0.35f
					&& std::fabs( VecDot( f1.normal, n1_f0 ) ) < 0.35f );

				const bool f0IsCap = f0Flat && f0PerpToF1 && !f1Flat;
				const bool f1IsCap = f1Flat && f1PerpToF0 && !f0Flat;
				if ( f0IsCap || f1IsCap ) {
					const md5RefinementVec3_t &capNormal = f0IsCap ? f0.normal : f1.normal;
					const md5RefinementVec3_t &wn0 = f0IsCap ? n0_f1 : n0_f0;
					const md5RefinementVec3_t &wn1 = f0IsCap ? n1_f1 : n1_f0;
					const float d0 = -VecDot( chord, wn0 );
					const float d1 = VecDot( chord, wn1 );
					md5RefinementVec3_t eVec = VecAdd( VecScale( wn0, d0 ), VecScale( wn1, d1 ) );
					// Remove any component out of the flat cap plane.
					eVec = VecSub( eVec, VecScale( capNormal, VecDot( eVec, capNormal ) ) );
					const float eLen = VecLen( eVec );
					const float maxE = edgeLen * kMaxEdgeVectorRatio;
					if ( eLen > maxE && eLen > 1.0e-12f ) {
						eVec = VecScale( eVec, maxE / eLen );
					}
					edge.fade = 1.0f;
					edge.phongVec = eVec;
				}
			}
		}
	}

	// Step 5: Subdivide each eligible sub-mesh independently using the shared
	// welded edge vectors (and inherited host edge vectors for decal patches).
	for ( size_t m = 0; m < meshCount; ++m ) {
		if ( !meshEligible[m] ) {
			continue;
		}

		const md5RefinementMeshInput_t &in = inputs[m];
		const bool isPatch = ( patchHostMesh[m] >= 0 );
		const int baseNumVerts = static_cast<int>( in.positions.size() );
		const int baseNumTris = static_cast<int>( in.indexes.size() / 3 );

		auto lookupEdge = [&]( int srcA, int srcB, md5RefinementVec3_t &outE, float &outFade, bool &outIsCrease ) {
			outE = MakeVec3( 0.0f, 0.0f, 0.0f );
			outFade = 0.0f;
			outIsCrease = true;
			const int wa = isPatch ? srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][srcA]] : srcToWelded[m][srcA];
			const int wb = isPatch ? srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][srcB]] : srcToWelded[m][srcB];
			if ( wa < 0 || wb < 0 || wa == wb ) {
				return;
			}
			auto it = weldedEdges.find( PackEdgeKey( wa, wb ) );
			if ( it != weldedEdges.end() ) {
				outE = it->second.phongVec;
				outFade = it->second.fade;
				outIsCrease = it->second.isCrease;
				return;
			}
			// If a floating decal patch triangulated a quad along the opposite
			// diagonal from its host mesh, evaluate the host surface's Phong edge
			// vector directly from the two smooth host welded vertices so the
			// patch center curves in lockstep with the host surface.
			if ( isPatch && vertexCreaseCount[wa] == 0 && vertexCreaseCount[wb] == 0 ) {
				const md5RefinementVec3_t &hp0 = weldedPos[wa];
				const md5RefinementVec3_t &hp1 = weldedPos[wb];
				const md5RefinementVec3_t chord = VecSub( hp1, hp0 );
				const float edgeLen = VecLen( chord );
				const md5RefinementVec3_t &hn0 = weldedNormals[wa];
				const md5RefinementVec3_t &hn1 = weldedNormals[wb];
				if ( edgeLen > 1.0e-7f && VecLenSq( hn0 ) >= 0.25f && VecLenSq( hn1 ) >= 0.25f ) {
					const float d0 = -VecDot( chord, hn0 );
					const float d1 = VecDot( chord, hn1 );
					md5RefinementVec3_t eVec = VecAdd( VecScale( hn0, d0 ), VecScale( hn1, d1 ) );
					const float eLen = VecLen( eVec );
					const float maxE = edgeLen * kMaxEdgeVectorRatio;
					if ( eLen > maxE && eLen > 1.0e-12f ) {
						eVec = VecScale( eVec, maxE / eLen );
					}
					outE = eVec;
					outFade = 1.0f;
					outIsCrease = false;
				}
			}
		};

		// Measure curvature across this sub-mesh; skip completely flat/sharp sub-meshes.
		int meshCreaseEdges = 0;
		int meshSmoothEdges = 0;
		int meshCurvedEdges = 0;
		float meshMaxDisp = 0.0f;
		std::unordered_map<uint64_t, bool> countedLocalEdges;
		for ( int t = 0; t < baseNumTris; ++t ) {
			const int tri[3] = {
				in.indexes[t * 3 + 0],
				in.indexes[t * 3 + 1],
				in.indexes[t * 3 + 2]
			};
			for ( int ei = 0; ei < 3; ++ei ) {
				const int va = tri[ei];
				const int vb = tri[( ei + 1 ) % 3];
				const uint64_t lkey = PackEdgeKey( va, vb );
				if ( countedLocalEdges.find( lkey ) != countedLocalEdges.end() ) {
					continue;
				}
				countedLocalEdges[lkey] = true;

				md5RefinementVec3_t eVec;
				float fade = 0.0f;
				bool isCrease = true;
				lookupEdge( va, vb, eVec, fade, isCrease );
				if ( isCrease && fade <= 0.0f ) {
					++meshCreaseEdges;
				} else {
					++meshSmoothEdges;
				}
				const float midDisp = 0.25f * params.strength * fade * VecLen( eVec );
				if ( midDisp > kMinCurvatureSkipDisp ) {
					++meshCurvedEdges;
					if ( midDisp > meshMaxDisp ) {
						meshMaxDisp = midDisp;
					}
				}
			}
		}

		if ( meshMaxDisp < kMinCurvatureSkipDisp ) {
			copyUnrefined( m );
			outputs[m].creaseEdges = meshCreaseEdges;
			outputs[m].smoothEdges = meshSmoothEdges;
			outputs[m].curvedEdges = 0;
			outputs[m].maxDisplacement = meshMaxDisp;
			continue;
		}

		// Choose subdivision factor N = 2 (level 1) or N = 4 (level 2), stepping down
		// if a huge mesh would exceed safe vertex/triangle bounds.
		int effectiveLevel = params.level;
		while ( effectiveLevel > 0 ) {
			const int n = ( effectiveLevel == 2 ) ? 4 : 2;
			const int64_t outTris = static_cast<int64_t>( baseNumTris ) * n * n;
			const int64_t estVerts = static_cast<int64_t>( baseNumVerts )
				+ static_cast<int64_t>( countedLocalEdges.size() ) * ( n - 1 )
				+ static_cast<int64_t>( baseNumTris ) * ( ( n - 1 ) * ( n - 2 ) / 2 );
			if ( outTris <= params.maxSubMeshTris && estVerts <= params.maxSubMeshVerts ) {
				break;
			}
			--effectiveLevel;
		}
		if ( effectiveLevel <= 0 ) {
			copyUnrefined( m );
			continue;
		}

		const int N = ( effectiveLevel == 2 ) ? 4 : 2;
		const float invN = 1.0f / static_cast<float>( N );
		const bool hasShadingNormals = ( in.shadingNormals.size() == in.positions.size() );

		md5RefinementMeshOutput_t &out = outputs[m];
		out.refined = true;
		out.matchedAsPatch = isPatch;
		out.effectiveLevel = effectiveLevel;
		out.baseNumVerts = baseNumVerts;
		out.baseNumTris = baseNumTris;
		out.creaseEdges = meshCreaseEdges;
		out.smoothEdges = meshSmoothEdges;
		out.curvedEdges = meshCurvedEdges;
		out.maxDisplacement = meshMaxDisp;

		// Preserve all original vertices at [0 .. baseNumVerts - 1] verbatim.
		out.positions = in.positions;
		out.texCoords = in.texCoords;
		if ( hasShadingNormals ) {
			out.shadingNormals = in.shadingNormals;
		}
		out.firstWeight = in.firstWeight;
		out.numWeights = in.numWeights;
		out.weights = in.weights;
		out.indexes.reserve( static_cast<size_t>( baseNumTris ) * N * N * 3 );

		std::unordered_map<EdgeSubdivKey_t, int, EdgeSubdivKeyHash_t> edgeVertCache;
		edgeVertCache.reserve( countedLocalEdges.size() * static_cast<size_t>( N ) );
		std::vector<md5RefinementWeight_t> blendedWeights;
		std::vector<md5RefinementWeight_t> weightScratch0;
		std::vector<md5RefinementWeight_t> weightScratch1;
		std::vector<md5RefinementWeight_t> weightScratch2;
		blendedWeights.reserve( 12 );
		weightScratch0.reserve( 8 );
		weightScratch1.reserve( 8 );
		weightScratch2.reserve( 8 );

		// Helper: get canonical welded weights (or source weights for patches).
		auto getVertWeights = [&]( int srcV, std::vector<md5RefinementWeight_t> &scratch ) -> const std::vector<md5RefinementWeight_t> * {
			if ( !isPatch ) {
				const int w = srcToWelded[m][srcV];
				if ( w >= 0 && static_cast<size_t>( w ) < weldedWeights.size() && !weldedWeights[w].empty() ) {
					return &weldedWeights[w];
				}
			}
			scratch.clear();
			const int fw = in.firstWeight[srcV];
			const int nw = in.numWeights[srcV];
			if ( fw >= 0 && nw > 0 && static_cast<size_t>( fw + nw ) <= in.weights.size() ) {
				scratch.assign( in.weights.begin() + fw, in.weights.begin() + fw + nw );
			}
			return &scratch;
		};

		auto appendVertex = [&]( const md5RefinementVec3_t &pos,
								 const md5RefinementVec2_t &uv,
								 const md5RefinementVec3_t *normal,
								 const std::vector<md5RefinementWeight_t> &wlist ) -> int {
			const int idx = static_cast<int>( out.positions.size() );
			out.positions.push_back( pos );
			out.texCoords.push_back( uv );
			if ( hasShadingNormals ) {
				out.shadingNormals.push_back( normal != nullptr ? *normal : MakeVec3( 0.0f, 0.0f, 1.0f ) );
			}
			out.firstWeight.push_back( static_cast<int>( out.weights.size() ) );
			out.numWeights.push_back( static_cast<int>( wlist.size() ) );
			for ( size_t k = 0; k < wlist.size(); ++k ) {
				out.weights.push_back( wlist[k] );
			}
			return idx;
		};

		// Evaluate canonical edge point at integer step s in [1 .. N-1] from vA toward vB.
		// Always orders welded endpoints canonically so UV seams produce bit-identical
		// 3D positions and bit-identical joint weights on both sides.
		auto getOrCreateEdgeVertex = [&]( int vA, int vB, int stepFromA ) -> int {
			int lo = vA;
			int hi = vB;
			int s = stepFromA;
			if ( lo > hi ) {
				std::swap( lo, hi );
				s = N - stepFromA;
			}
			EdgeSubdivKey_t key;
			key.v0 = lo;
			key.v1 = hi;
			key.step = s;
			auto it = edgeVertCache.find( key );
			if ( it != edgeVertCache.end() ) {
				return it->second;
			}

			// Canonical welded ordering for bit-identical seam evaluation.
			const int wLo = isPatch ? srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][lo]] : srcToWelded[m][lo];
			const int wHi = isPatch ? srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][hi]] : srcToWelded[m][hi];

			int c0 = lo;
			int c1 = hi;
			float t1 = static_cast<float>( s ) * invN;
			float t0 = 1.0f - t1;
			if ( wLo > wHi ) {
				std::swap( c0, c1 );
				std::swap( t0, t1 );
			}

			const md5RefinementVec3_t &p0 = isPatch
				? weldedPos[srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][c0]]]
				: weldedPos[srcToWelded[m][c0]];
			const md5RefinementVec3_t &p1 = isPatch
				? weldedPos[srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][c1]]]
				: weldedPos[srcToWelded[m][c1]];

			md5RefinementVec3_t eVec;
			float fade = 0.0f;
			bool isCrease = true;
			lookupEdge( c0, c1, eVec, fade, isCrease );

			md5RefinementVec3_t pos = VecAdd( VecScale( p0, t0 ), VecScale( p1, t1 ) );
			if ( fade > 0.0f ) {
				pos = VecAdd( pos, VecScale( eVec, params.strength * t0 * t1 * fade ) );
			}
			if ( isPatch ) {
				const md5RefinementVec3_t off = VecAdd(
					VecScale( patchOffsets[m][c0], t0 ),
					VecScale( patchOffsets[m][c1], t1 ) );
				pos = VecAdd( pos, off );
			}

			md5RefinementVec2_t uv;
			uv.s = in.texCoords[c0].s * t0 + in.texCoords[c1].s * t1;
			uv.t = in.texCoords[c0].t * t0 + in.texCoords[c1].t * t1;

			md5RefinementVec3_t norm = MakeVec3( 0.0f, 0.0f, 1.0f );
			if ( hasShadingNormals ) {
				norm = VecNormalizeSafe( VecAdd(
					VecScale( in.shadingNormals[c0], t0 ),
					VecScale( in.shadingNormals[c1], t1 ) ) );
			}

			const std::vector<md5RefinementWeight_t> *w0Ptr = getVertWeights( c0, weightScratch0 );
			const std::vector<md5RefinementWeight_t> *w1Ptr = getVertWeights( c1, weightScratch1 );
			BlendAndCapWeights( w0Ptr, t0, w1Ptr, t1, nullptr, 0.0f, params.maxWeightsPerNewVert, blendedWeights );

			const int newIdx = appendVertex( pos, uv, hasShadingNormals ? &norm : nullptr, blendedWeights );
			edgeVertCache[key] = newIdx;
			return newIdx;
		};

		// Barycentric grid per triangle: grid[r][c] for r in [0..N], c in [0..N-r]
		// where barycentrics are:
		//   v (for v1) = c / N
		//   w (for v2) = r / N
		//   u (for v0) = (N - r - c) / N
		int grid[5][5];
		for ( int t = 0; t < baseNumTris; ++t ) {
			const int v0 = in.indexes[t * 3 + 0];
			const int v1 = in.indexes[t * 3 + 1];
			const int v2 = in.indexes[t * 3 + 2];

			md5RefinementVec3_t e01, e12, e20;
			float f01 = 0.0f, f12 = 0.0f, f20 = 0.0f;
			bool c01 = true, c12 = true, c20 = true;
			lookupEdge( v0, v1, e01, f01, c01 );
			lookupEdge( v1, v2, e12, f12, c12 );
			lookupEdge( v2, v0, e20, f20, c20 );

			const md5RefinementVec3_t &bp0 = isPatch
				? weldedPos[srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][v0]]]
				: weldedPos[srcToWelded[m][v0]];
			const md5RefinementVec3_t &bp1 = isPatch
				? weldedPos[srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][v1]]]
				: weldedPos[srcToWelded[m][v1]];
			const md5RefinementVec3_t &bp2 = isPatch
				? weldedPos[srcToWelded[patchHostMesh[m]][patchHostSrcVert[m][v2]]]
				: weldedPos[srcToWelded[m][v2]];

			for ( int r = 0; r <= N; ++r ) {
				for ( int c = 0; c <= N - r; ++c ) {
					const int iU = N - r - c;
					const int iV = c;
					const int iW = r;

					if ( iU == N ) {
						grid[r][c] = v0;
					} else if ( iV == N ) {
						grid[r][c] = v1;
					} else if ( iW == N ) {
						grid[r][c] = v2;
					} else if ( iW == 0 ) {
						grid[r][c] = getOrCreateEdgeVertex( v0, v1, iV );
					} else if ( iU == 0 ) {
						grid[r][c] = getOrCreateEdgeVertex( v1, v2, iW );
					} else if ( iV == 0 ) {
						grid[r][c] = getOrCreateEdgeVertex( v2, v0, iU );
					} else {
						// Interior point (only exists for Level 2, N == 4).
						const float bu = static_cast<float>( iU ) * invN;
						const float bv = static_cast<float>( iV ) * invN;
						const float bw = static_cast<float>( iW ) * invN;

						md5RefinementVec3_t pos = VecAdd(
							VecAdd( VecScale( bp0, bu ), VecScale( bp1, bv ) ),
							VecScale( bp2, bw ) );
						const md5RefinementVec3_t disp = VecAdd(
							VecAdd(
								VecScale( e01, bu * bv * f01 ),
								VecScale( e12, bv * bw * f12 ) ),
							VecScale( e20, bw * bu * f20 ) );
						pos = VecAdd( pos, VecScale( disp, params.strength ) );
						if ( isPatch ) {
							const md5RefinementVec3_t off = VecAdd(
								VecAdd( VecScale( patchOffsets[m][v0], bu ), VecScale( patchOffsets[m][v1], bv ) ),
								VecScale( patchOffsets[m][v2], bw ) );
							pos = VecAdd( pos, off );
						}

						md5RefinementVec2_t uv;
						uv.s = in.texCoords[v0].s * bu + in.texCoords[v1].s * bv + in.texCoords[v2].s * bw;
						uv.t = in.texCoords[v0].t * bu + in.texCoords[v1].t * bv + in.texCoords[v2].t * bw;

						md5RefinementVec3_t norm = MakeVec3( 0.0f, 0.0f, 1.0f );
						if ( hasShadingNormals ) {
							norm = VecNormalizeSafe( VecAdd(
								VecAdd( VecScale( in.shadingNormals[v0], bu ), VecScale( in.shadingNormals[v1], bv ) ),
								VecScale( in.shadingNormals[v2], bw ) ) );
						}

						const std::vector<md5RefinementWeight_t> *w0Ptr = getVertWeights( v0, weightScratch0 );
						const std::vector<md5RefinementWeight_t> *w1Ptr = getVertWeights( v1, weightScratch1 );
						const std::vector<md5RefinementWeight_t> *w2Ptr = getVertWeights( v2, weightScratch2 );
						BlendAndCapWeights( w0Ptr, bu, w1Ptr, bv, w2Ptr, bw, params.maxWeightsPerNewVert, blendedWeights );

						grid[r][c] = appendVertex( pos, uv, hasShadingNormals ? &norm : nullptr, blendedWeights );
					}
				}
			}

			// Emit N*N sub-triangles matching the original (v0, v1, v2) winding.
			for ( int r = 0; r < N; ++r ) {
				for ( int c = 0; c < N - r; ++c ) {
					out.indexes.push_back( grid[r][c] );
					out.indexes.push_back( grid[r][c + 1] );
					out.indexes.push_back( grid[r + 1][c] );
					if ( c + 1 < N - r ) {
						out.indexes.push_back( grid[r][c + 1] );
						out.indexes.push_back( grid[r + 1][c + 1] );
						out.indexes.push_back( grid[r + 1][c] );
					}
				}
			}
		}
	}
}

#endif // __MD5_MESH_REFINEMENT_CORE_H__
