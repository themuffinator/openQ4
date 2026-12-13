// Copyright (C) 2004 Id Software, Inc.
//

#include "tr_local.h"
#include "ModernClusteredLighting.h"
#include "AdvancedLightingCore.h"
#include "GLDebugScope.h"
#include "GLPixelTransferScope.h"
#include "GLStateCache.h"
#include "ModernLightImageAtlas.h"
#include "ModernShadowPlanner.h"
#include "ModernSpecularProbeAtlas.h"
#include "RendererBenchmarks.h"
#include "RendererMetrics.h"
#include "ShadowMapProjected.h"
#include "ShadowMapArb2Parity.h"

#include <cmath>

const int MODERN_CLUSTER_MAX_GRIDS = 16;
const int MODERN_CLUSTER_MAX_LIGHTS_UBO = 256;
const int MODERN_CLUSTER_MAX_LIGHTS_SSBO = 1024;
const int MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_UBO = 64;
const int MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_SSBO = 1024;
const int MODERN_CLUSTER_MAX_TILES_X = 16;
const int MODERN_CLUSTER_MAX_TILES_Y = 9;
const int MODERN_CLUSTER_MAX_SLICES_Z = 24;
const int MODERN_CLUSTER_MAX_LIGHTS_PER_CLUSTER = 32;
const int MODERN_CLUSTER_MAX_INDEX_RECORDS_UBO = 1024;
const int MODERN_CLUSTER_MAX_INDEX_RECORDS_SSBO = 32768;
const int MODERN_CLUSTER_MAX_CLUSTERS = 8192;
const int MODERN_CLUSTER_COMPUTE_WORKGROUP_SIZE = 64;
const int MODERN_CLUSTER_UBO_BINDING_PARAMS = 3;
const int MODERN_CLUSTER_UBO_BINDING_LIGHTS = 4;
const int MODERN_CLUSTER_UBO_BINDING_INDICES = 5;
const int MODERN_CLUSTER_UBO_BINDING_SHADOW_DESCRIPTORS = 6;
const int MODERN_CLUSTER_UBO_BINDING_SPECULAR_PROBES = 7;
const int MODERN_CLUSTER_SSBO_BINDING_LIGHTS = 6;
const int MODERN_CLUSTER_SSBO_BINDING_INDICES = 7;
const int MODERN_CLUSTER_SSBO_BINDING_SHADOW_DESCRIPTORS = 8;
const int MODERN_CLUSTER_LIGHT_FLAG_VIEW_INSIDE = 1 << 0;
const int MODERN_CLUSTER_LIGHT_FLAG_GLOBAL_ORIGIN_VISIBLE = 1 << 1;
const int MODERN_CLUSTER_LIGHT_FLAG_PARALLEL = 1 << 2;
const int MODERN_CLUSTER_LIGHT_FLAG_FULL_DEPTH = 1 << 3;
const int MODERN_CLUSTER_LIGHT_FLAG_SHADOW_MAPPED = 1 << 4;
const int MODERN_CLUSTER_LIGHT_FLAG_SHADOW_FALLBACK = 1 << 5;
const int MODERN_CLUSTER_LIGHT_FLAG_SHADOW_CASCADE = 1 << 6;
const int MODERN_CLUSTER_LIGHT_FLAG_SHADOW_POINT = 1 << 7;
const int MODERN_CLUSTER_LIGHT_FLAG_BLEND = 1 << 8;

static_assert( RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER == ADVANCED_LIGHTING_PROBES_PER_CLUSTER,
	"cluster probe selection width must match the device-independent contract" );
static_assert( RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS == 32,
	"cluster probe producer must match the fixed shader ABI" );

typedef struct modernClusterGridRecord_s {
	const viewDef_t *	viewDef;
	char				debugName[64];
	int					sceneIndex;
	int					tileCountX;
	int					tileCountY;
	int					sliceCountZ;
	int					clusterOffset;
	int					clusterRecordOffset;
	int					clusterCount;
	int					indexRecordOffset;
	int					firstLightReference;
	int					uploadedLightReferences;
	int					maxLightsPerCluster;
	int					indexGroupsPerCluster;
	int					firstLight;
	int					lightCount;
	int					firstProbe;
	int					probeCount;
	int					width;
	int					height;
	float				nearZ;
	float				farZ;
} modernClusterGridRecord_t;

typedef struct modernClusterLightRecord_s {
	char				debugName[64];
	rendererModernLightType_t type;
	int					sceneIndex;
	int					lightDefIndex;
	int					areaNum;
	int					flags;
	int					shadowDescriptorIndex;
	int					shadowPolicy;
	int					shadowFallbackReason;
	rendererModernLightDescriptor_t descriptor;
	idVec3				worldOrigin;
	idVec3				cameraOrigin;
	idVec3				color;
	float				radius;
	float				depthMin;
	float				depthMax;
	float				falloffScale;
	float				falloffBias;
	idPlane				viewLightProject[4];
	idScreenRect		scissor;
	bool				fullDepthRange;
	// Cluster bin bounds computed in the counting pass and reused in the fill
	// pass (CPU-CSR path); not uploaded to the GPU. Zero-initialized, which the
	// compute-binning path leaves untouched.
	int					binTileMinX;
	int					binTileMaxX;
	int					binTileMinY;
	int					binTileMaxY;
	int					binSliceMinZ;
	int					binSliceMaxZ;
} modernClusterLightRecord_t;

typedef struct modernSpecularProbeRecord_s {
	int					sceneIndex;
	int					stableLightIdentity;
	int					priority;
	idVec3				cameraOrigin;
	idVec3				axisX;
	idVec3				axisY;
	idVec3				axisZ;
	idVec3				tint;
	float				intensity;
	float				radius;
	float				blendFraction;
	float				depthMin;
	float				depthMax;
	idScreenRect			scissor;
	modernSpecularProbeAtlasPlacement_t placement;
	bool				boxParallax;
	idVec3				boxExtents;	// half extents along axisX/Y/Z
} modernSpecularProbeRecord_t;

typedef struct modernClusterRecord_s {
	int					firstLightIndex;
	int					lightCount;
	int					uploadedLightCount;
	int					writeLightCount;
	bool				overflow;
	advancedLightingProbeCandidate_t probes[RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER];
} modernClusterRecord_t;

typedef struct modernClusterGridGpuParams_s {
	float				grid[4];
	float				depth[4];
	float				viewport[4];
	float				counts[4];
	float				viewToWorldX[4];
	float				viewToWorldY[4];
	float				viewToWorldZ[4];
	// x=proj[0][0], y=proj[1][1], z=proj[2][0], w=proj[2][1]: the terms the
	// deferred resolve needs for a real inverse-projection reconstruction
	float				projection[4];
	// x=proj[2][2], y=proj[3][2]: the actual depth mapping written by the
	// scene projection (id's infinite-far crunch), so the deferred resolve
	// inverts what the depth buffer really holds instead of assuming a
	// finite-far frustum
	float				projectionDepth[4];
} modernClusterGridGpuParams_t;

// hand-synced with the GLSL ModernClusterGridParams UBO block
assert_sizeof( modernClusterGridGpuParams_t, 9 * 4 * sizeof( float ) );
assert_offsetof( modernClusterGridGpuParams_t, viewToWorldZ, 96 );
assert_offsetof( modernClusterGridGpuParams_t, projection, 112 );
assert_offsetof( modernClusterGridGpuParams_t, projectionDepth, 128 );

typedef struct modernClusterLightGpuRecord_s {
	float				positionRadius[4];
	float				worldOriginRadius[4];
	float				colorType[4];
	float				scissorDepth[4];
	float				flags[4];
	float				depthRange[4];
	float				falloff[4];
	float				projectS[4];
	float				projectT[4];
	float				projectQ[4];
	// atlas cells for this light's own falloff and projection images, as
	// { uOffset, vOffset, uScale, vScale }. Zero scale means the image is not
	// resident and the shader must not sample it.
	float				falloffRect[4];
	float				projectionRect[4];
} modernClusterLightGpuRecord_t;

// hand-synced with GLSL struct ModernClusterLightRecord; all-vec4 layout
// keeps tight C packing identical to std140/std430
assert_sizeof( modernClusterLightGpuRecord_t, 12 * 4 * sizeof( float ) );
assert_offsetof( modernClusterLightGpuRecord_t, flags, 64 );
assert_offsetof( modernClusterLightGpuRecord_t, projectQ, 144 );

typedef rendererSpecularProbeRecord_t modernSpecularProbeGpuRecord_t;

assert_sizeof( modernSpecularProbeGpuRecord_t, 7 * 4 * sizeof( float ) );
assert_offsetof( modernSpecularProbeGpuRecord_t, tintIntensity, 16 );
assert_offsetof( modernSpecularProbeGpuRecord_t, identity, 80 );
assert_offsetof( modernSpecularProbeGpuRecord_t, boxExtents, 96 );

typedef struct modernClusterIndexGpuRecord_s {
	GLuint				indices[4];
} modernClusterIndexGpuRecord_t;

typedef struct modernClusterShadowDescriptorGpuRecord_s {
	float				identity[4];
	float				policy[4];
	float				layout[4];
	float				counts[4];
	// freshness (I7): x = descriptor build frame modulo 2^20 (compared in
	// the shader against the same modular stamp uploaded per bind, so a
	// stale buffer fails visibly; ages baked at fill time would always read
	// zero), y = atlas slot valid, z = atlas cell content age in frames,
	// w = reserved
	float				freshness[4];
	float				shadowMatrix[RENDERER_MODERN_SHADOW_DESCRIPTOR_MAX_CASCADES][16];
	float				cascadeSplitDepths[4];
	float				cascadeBiasScale[4];
	float				texelDepthBias[4];
	float				worldTexelSize[4];
	float				bias[4];
	float				projection[4];
	float				projectedAtlasRect[RENDERER_MODERN_SHADOW_DESCRIPTOR_MAX_CASCADES][4];
	// rendererModernShadowDescriptor_t::projectedFilter. Appended so every
	// earlier offset holds; 64 UBO records are now exactly 32 KiB.
	float				filterParams[4];
} modernClusterShadowDescriptorGpuRecord_t;

// The GLSL twin (struct ModernClusterShadowDescriptor in
// ModernGLShaderLibrary.cpp) is hand-synced; every member is a vec4/mat4
// multiple so tight C packing equals std140/std430. These pins turn silent
// layout drift into a compile error.
assert_sizeof( modernClusterShadowDescriptorGpuRecord_t, ( 5 * 4 + 4 * 16 + 6 * 4 + 4 * 4 + 4 ) * sizeof( float ) );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, identity, 0 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, policy, 16 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, layout, 32 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, counts, 48 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, freshness, 64 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, shadowMatrix, 80 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, cascadeSplitDepths, 336 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, cascadeBiasScale, 352 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, texelDepthBias, 368 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, worldTexelSize, 384 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, bias, 400 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, projection, 416 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, projectedAtlasRect, 432 );
assert_offsetof( modernClusterShadowDescriptorGpuRecord_t, filterParams, 496 );

typedef struct modernClusterDebugPixel_s {
	unsigned char		r;
	unsigned char		g;
	unsigned char		b;
	unsigned char		a;
} modernClusterDebugPixel_t;

typedef struct modernClusterFrameData_s {
	idList<modernClusterGridRecord_t> grids;
	idList<modernClusterLightRecord_t> lights;
	idList<modernSpecularProbeRecord_t> probes;
	idList<modernClusterRecord_t> clusters;
	idList<GLuint> clusterLightIndices;
	idList<modernClusterLightGpuRecord_t> lightGpuRecords;
	idList<modernSpecularProbeGpuRecord_t> probeGpuRecords;
	idList<modernClusterIndexGpuRecord_t> indexGpuRecords;
	idList<rendererModernShadowDescriptor_t> shadowDescriptors;
	idList<modernClusterShadowDescriptorGpuRecord_t> shadowGpuRecords;
	int					gridCount;
	int					lightCount;
	int					probeCount;
	int					shadowDescriptorCount;
	int					clusterCount;
	int					clusterRecordCount;
	int					flatIndexRecordCount;
	int					flatIndexReferenceCapacity;
	int					indexRecordCount;
	int					lightCapacity;
	int					indexRecordCapacity;
	int					shadowDescriptorCapacity;
	bool				shaderStoragePath;
	bool				probeSetComplete;
	unsigned int		probeFrameGeneration;
} modernClusterFrameData_t;

typedef struct modernClusterDecalRecord_s {
	rendererClusteredDecalSource_t source;
	int				gridIndex;
	int				tileMinX;
	int				tileMaxX;
	int				tileMinY;
	int				tileMaxY;
	int				sliceMinZ;
	int				sliceMaxZ;
	int				clusterReferenceCount;
	unsigned long long	hash;
} modernClusterDecalRecord_t;

typedef struct modernClusterDecalClusterRecord_s {
	int				firstReference;
	int				referenceCount;
	int				writeCount;
} modernClusterDecalClusterRecord_t;

typedef struct modernClusterDecalViewRecord_s {
	const viewDef_t *	viewDef;
	int				gridIndex;
	int				recordCount;
	int				firstCommandOrder;
	int				lastCommandOrder;
	int				clusterReferences;
	unsigned long long	gridHash;
	unsigned long long	sourceOrderHash;
	bool				owned;
} modernClusterDecalViewRecord_t;

typedef struct modernClusterDecalFrameData_s {
	idList<modernClusterDecalRecord_t> records;
	idList<modernClusterDecalClusterRecord_t> clusters;
	idList<int>		clusterReferences;
	idList<modernClusterDecalViewRecord_t> views;
	idHashIndex		surfaceHash;
	idHashIndex		commandHash;
	unsigned int		generation;
	unsigned long long	sourceOrderHash;
	int				viewCount;
	bool				valid;
} modernClusterDecalFrameData_t;

typedef struct modernClusterDecalRejectInfo_s {
	rendererClusteredDecalReject_t reason;
	int				sourceIndex;
	int				viewIndex;
} modernClusterDecalRejectInfo_t;

static void R_ModernClusteredLighting_ViewPlaneForLightProject( const viewDef_t *viewDef, const idPlane &worldPlane, float out[4] );

static rendererClusteredLightingStats_t rg_clusteredLightingStats;
static modernClusterFrameData_t rg_clusteredLightingFrame;
static rendererClusteredDecalStats_t rg_clusteredDecalStats;
static modernClusterDecalFrameData_t rg_clusteredDecalFrame;
static modernClusterDecalFrameData_t rg_clusteredDecalPrepareScratch;
static modernClusterDecalFrameData_t rg_clusteredDecalSealScratch;
static renderBackendCaps_t rg_clusteredLightingCaps;
static renderFeatureSet_t rg_clusteredLightingFeatures;
static GLuint rg_clusteredLightingParamsUBO = 0;
static GLuint rg_clusteredLightingLightsUBO = 0;
static GLuint rg_clusteredLightingIndicesUBO = 0;
static GLuint rg_clusteredLightingShadowDescriptorsUBO = 0;
static GLuint rg_clusteredLightingSpecularProbesUBO = 0;
static GLuint rg_clusteredLightingLightsSSBO = 0;
static GLuint rg_clusteredLightingIndicesSSBO = 0;
static GLuint rg_clusteredLightingShadowDescriptorsSSBO = 0;
static GLuint rg_clusteredLightingComputeProgram = 0;
static GLuint rg_clusteredLightingDebugTexture = 0;
static GLuint rg_clusteredLightingDebugProgram = 0;
static GLuint rg_clusteredLightingDebugVAO = 0;
static GLint rg_clusteredLightingComputeModeLocation = -1;
static GLint rg_clusteredLightingComputeLightRangeLocation = -1;
static GLint rg_clusteredLightingComputeFlatRangeLocation = -1;
static GLint rg_clusteredLightingDebugTextureLocation = -1;
static GLint rg_clusteredLightingDebugParamsLocation = -1;
static int rg_clusteredLightingDebugTextureWidth = 0;
static int rg_clusteredLightingDebugTextureHeight = 0;
static bool rg_clusteredLightingInitialized = false;
static bool rg_clusteredLightingAvailable = false;
static bool rg_clusteredLightingShaderStorageAvailable = false;
static int rg_clusteredLightingBoundGridIndex = -1;

// The ordinary clustered entry point owns GL resources. Vulkan uses the
// CPU-only PrepareProbes export and supplies its resident-atlas callback;
// it must never fall through to the GL resource owner below.
static modernSpecularProbeAtlasReject_t R_ModernClusteredLighting_AcquireProbeAtlas(
		const idImage *image, modernSpecularProbeAtlasPlacement_t *placement ) {
#if defined( OPENQ4_RENDERER_VK_MODULE )
	( void )image;
	if ( placement != NULL ) {
		ModernSpecularProbeAtlas_ClearPlacement( *placement );
	}
	return MODERN_SPECULAR_PROBE_ATLAS_REJECT_UNAVAILABLE;
#else
	return R_ModernSpecularProbeAtlas_Acquire( image, placement );
#endif
}

static bool R_ModernClusteredLighting_ProbeAtlasReady( void ) {
#if defined( OPENQ4_RENDERER_VK_MODULE )
	return false;
#else
	return R_ModernSpecularProbeAtlas_Ready();
#endif
}

static bool R_ModernClusteredLighting_ProbeAtlasFrameReady( void ) {
#if defined( OPENQ4_RENDERER_VK_MODULE )
	return false;
#else
	return R_ModernSpecularProbeAtlas_FrameReady();
#endif
}

static std::uint64_t R_ModernClusteredLighting_ProbeAtlasFrameGeneration( void ) {
#if defined( OPENQ4_RENDERER_VK_MODULE )
	return 0;
#else
	return R_ModernSpecularProbeAtlas_Stats().frameGeneration;
#endif
}

static void R_ModernClusteredLighting_ClearDecalStorage( modernClusterDecalFrameData_t &frame ) {
	frame.records.SetNum( 0, false );
	frame.clusters.SetNum( 0, false );
	frame.clusterReferences.SetNum( 0, false );
	frame.views.SetNum( 0, false );
	frame.surfaceHash.Clear();
	frame.commandHash.Clear();
	frame.generation = 0;
	frame.sourceOrderHash = 0;
	frame.viewCount = 0;
	frame.valid = false;
}

static int R_ModernClusteredLighting_DecalSurfaceKey( int gridIndex, const void *sourceSurface ) {
	const std::uintptr_t bits = reinterpret_cast<std::uintptr_t>( sourceSurface );
	return static_cast<int>( ( ( bits >> 4 ) ^ ( bits >> 15 ) ^ static_cast<std::uintptr_t>( gridIndex * 2654435761u ) ) & 0x7fffffffu );
}

static int R_ModernClusteredLighting_DecalCommandKey( int gridIndex, int commandIndex ) {
	// Unsigned: commandIndex * 73856093 passes INT_MAX from command 30.
	const std::uint32_t key = static_cast<std::uint32_t>( gridIndex ) * 31337u
		^ static_cast<std::uint32_t>( commandIndex ) * 73856093u;
	return static_cast<int>( key & 0x7fffffffu );
}

static void R_ModernClusteredLighting_ResetDecalTransaction( void ) {
	R_ModernClusteredLighting_ClearDecalStorage( rg_clusteredDecalFrame );
	memset( &rg_clusteredDecalStats, 0, sizeof( rg_clusteredDecalStats ) );
	rg_clusteredDecalStats.recordCapacity = RENDERER_CLUSTER_DECAL_MAX_RECORDS;
	rg_clusteredDecalStats.referenceCapacity = RENDERER_CLUSTER_DECAL_MAX_REFERENCES;
	rg_clusteredDecalStats.lastReject = RENDERER_CLUSTER_DECAL_REJECT_NONE;
	rg_clusteredDecalStats.lastRejectSource = -1;
	rg_clusteredDecalStats.lastRejectView = -1;
	idStr::Copynz( rg_clusteredDecalStats.status, "empty", sizeof( rg_clusteredDecalStats.status ) );
}

void R_ModernClusteredLighting_ResetDecalsForFrame( void ) {
	R_ModernClusteredLighting_ResetDecalTransaction();
}

static unsigned int R_ModernClusteredLighting_CurrentDecalGeneration( void ) {
	unsigned int generation = static_cast<unsigned int>( backEnd.frameCount ) + 1u;
	return generation != 0u ? generation : 1u;
}

static void R_ModernClusteredLighting_SetStatus( rendererClusteredLightingStats_t &stats, const char *status ) {
	idStr::Copynz( stats.status, status ? status : "unknown", sizeof( stats.status ) );
}

static void R_ModernClusteredLighting_RecordDebugStringTruncation( rendererClusteredLightingStats_t &stats, const char *source ) {
	stats.debugStringTruncations++;
	if ( stats.debugStringTruncationSource[0] == '\0' ) {
		idStr::Copynz( stats.debugStringTruncationSource, source ? source : "unknown", sizeof( stats.debugStringTruncationSource ) );
	}
}

static bool R_ModernClusteredLighting_FormatDebugString( char *dest, int destSize, const char *fmt, ... ) {
	va_list argptr;
	va_start( argptr, fmt );
	const int result = idStr::vsnPrintf( dest, destSize, fmt, argptr );
	va_end( argptr );
	return result >= 0;
}

static bool R_ModernClusteredLighting_UseShaderStoragePath( void ) {
	return rg_clusteredLightingShaderStorageAvailable
		&& rg_clusteredLightingLightsSSBO != 0
		&& rg_clusteredLightingIndicesSSBO != 0
		&& rg_clusteredLightingShadowDescriptorsSSBO != 0
		&& glBindBufferBase != NULL;
}

static bool R_ModernClusteredLighting_ComputeBinningCapable( void ) {
	return R_ModernClusteredLighting_UseShaderStoragePath()
		&& rg_clusteredLightingCaps.hasCompute
		&& rg_clusteredLightingComputeProgram != 0
		&& glDispatchCompute != NULL
		&& glMemoryBarrier != NULL;
}

static bool R_ModernClusteredLighting_UseComputeBinningPath( void ) {
	// Header z/w carry authored-probe ownership. The existing compute builder
	// writes all four header lanes, so probe frames stay on deterministic CPU
	// CSR until the compute contract can preserve those lanes exactly.
	return R_ModernClusteredLighting_ComputeBinningCapable()
		&& rg_clusteredLightingFrame.probeCount == 0;
}

static int R_ModernClusteredLighting_LightCapacity( void ) {
	return R_ModernClusteredLighting_UseShaderStoragePath() ? MODERN_CLUSTER_MAX_LIGHTS_SSBO : MODERN_CLUSTER_MAX_LIGHTS_UBO;
}

static int R_ModernClusteredLighting_IndexRecordCapacity( void ) {
	return R_ModernClusteredLighting_UseShaderStoragePath() ? MODERN_CLUSTER_MAX_INDEX_RECORDS_SSBO : MODERN_CLUSTER_MAX_INDEX_RECORDS_UBO;
}

static int R_ModernClusteredLighting_ShadowDescriptorCapacity( void ) {
	return R_ModernClusteredLighting_UseShaderStoragePath() ? MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_SSBO : MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_UBO;
}

static bool R_ModernClusteredLighting_UseDirectBufferUpdates( void ) {
	return rg_clusteredLightingFeatures.directStateAccess
		&& rg_clusteredLightingCaps.hasDSA
		&& glNamedBufferSubData != NULL;
}

static void R_ModernClusteredLighting_UpdateBuffer( GLenum target, GLuint buffer, GLintptr offset, GLsizeiptr bytes, const void *data ) {
	if ( buffer == 0 || bytes <= 0 ) {
		return;
	}
	if ( R_ModernClusteredLighting_UseDirectBufferUpdates() ) {
		glNamedBufferSubData( buffer, offset, bytes, data );
		return;
	}
	R_GLStateCache().BindBuffer( target, buffer );
	glBufferSubData( target, offset, bytes, data );
}

static void R_ModernClusteredLighting_BindGpuBuffers( bool useShaderStorage ) {
	if ( useShaderStorage ) {
		R_GLStateCache().BindBufferBase( GL_UNIFORM_BUFFER, MODERN_CLUSTER_UBO_BINDING_PARAMS, rg_clusteredLightingParamsUBO );
		R_GLStateCache().BindBufferBase( GL_UNIFORM_BUFFER, MODERN_CLUSTER_UBO_BINDING_SPECULAR_PROBES, rg_clusteredLightingSpecularProbesUBO );
		const GLuint ssboBuffers[3] = { rg_clusteredLightingLightsSSBO, rg_clusteredLightingIndicesSSBO, rg_clusteredLightingShadowDescriptorsSSBO };
		R_GLStateCache().BindBuffersBase( GL_SHADER_STORAGE_BUFFER, MODERN_CLUSTER_SSBO_BINDING_LIGHTS, 3, ssboBuffers );
		return;
	}

	const GLuint uboBuffers[5] = { rg_clusteredLightingParamsUBO, rg_clusteredLightingLightsUBO, rg_clusteredLightingIndicesUBO, rg_clusteredLightingShadowDescriptorsUBO, rg_clusteredLightingSpecularProbesUBO };
	R_GLStateCache().BindBuffersBase( GL_UNIFORM_BUFFER, MODERN_CLUSTER_UBO_BINDING_PARAMS, 5, uboBuffers );
}

static void R_ModernClusteredLighting_ResetFrameData( void ) {
	R_ModernClusteredLighting_ResetDecalTransaction();
	rg_clusteredLightingFrame.grids.SetNum( 0, false );
	rg_clusteredLightingFrame.lights.SetNum( 0, false );
	rg_clusteredLightingFrame.probes.SetNum( 0, false );
	rg_clusteredLightingFrame.clusters.SetNum( 0, false );
	rg_clusteredLightingFrame.clusterLightIndices.SetNum( 0, false );
	rg_clusteredLightingFrame.lightGpuRecords.SetNum( 0, false );
	rg_clusteredLightingFrame.probeGpuRecords.SetNum( 0, false );
	rg_clusteredLightingFrame.indexGpuRecords.SetNum( 0, false );
	rg_clusteredLightingFrame.shadowDescriptors.SetNum( 0, false );
	rg_clusteredLightingFrame.shadowGpuRecords.SetNum( 0, false );
	rg_clusteredLightingFrame.gridCount = 0;
	rg_clusteredLightingFrame.lightCount = 0;
	rg_clusteredLightingFrame.probeCount = 0;
	rg_clusteredLightingFrame.shadowDescriptorCount = 0;
	rg_clusteredLightingFrame.clusterCount = 0;
	rg_clusteredLightingFrame.clusterRecordCount = 0;
	rg_clusteredLightingFrame.flatIndexRecordCount = 0;
	rg_clusteredLightingFrame.flatIndexReferenceCapacity = 0;
	rg_clusteredLightingFrame.indexRecordCount = 0;
	rg_clusteredLightingFrame.shaderStoragePath = R_ModernClusteredLighting_UseShaderStoragePath();
	rg_clusteredLightingFrame.lightCapacity = R_ModernClusteredLighting_LightCapacity();
	rg_clusteredLightingFrame.indexRecordCapacity = R_ModernClusteredLighting_IndexRecordCapacity();
	rg_clusteredLightingFrame.shadowDescriptorCapacity = R_ModernClusteredLighting_ShadowDescriptorCapacity();
	rg_clusteredLightingFrame.probeSetComplete = true;
	rg_clusteredLightingFrame.probeFrameGeneration = 0;
	rg_clusteredLightingBoundGridIndex = -1;
}

static const char *R_ModernClusteredLighting_TypeName( rendererModernLightType_t type ) {
	switch ( type ) {
	case RENDERER_MODERN_LIGHT_POINT: return "point";
	case RENDERER_MODERN_LIGHT_PROJECTED: return "projected";
	case RENDERER_MODERN_LIGHT_FOG: return "fog";
	case RENDERER_MODERN_LIGHT_AMBIENT: return "ambient";
	case RENDERER_MODERN_LIGHT_BLEND: return "blend";
	case RENDERER_MODERN_LIGHT_SPECIAL: return "special";
	default: return "unknown";
	}
}

static int R_ModernClusteredLighting_ViewWidth( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return Max( 1, glConfig.vidWidth );
	}
	const int viewportWidth = viewDef->viewport.x2 >= viewDef->viewport.x1 ? viewDef->viewport.x2 + 1 - viewDef->viewport.x1 : 0;
	if ( viewportWidth > 0 ) {
		return viewportWidth;
	}
	return Max( 1, viewDef->renderView.width );
}

static int R_ModernClusteredLighting_ViewHeight( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return Max( 1, glConfig.vidHeight );
	}
	const int viewportHeight = viewDef->viewport.y2 >= viewDef->viewport.y1 ? viewDef->viewport.y2 + 1 - viewDef->viewport.y1 : 0;
	if ( viewportHeight > 0 ) {
		return viewportHeight;
	}
	return Max( 1, viewDef->renderView.height );
}

static void R_ModernClusteredLighting_ClampRectToView( idScreenRect &rect, const viewDef_t *viewDef ) {
	const int width = R_ModernClusteredLighting_ViewWidth( viewDef );
	const int height = R_ModernClusteredLighting_ViewHeight( viewDef );
	if ( rect.IsEmpty() ) {
		rect.x1 = 0;
		rect.y1 = 0;
		rect.x2 = static_cast<short>( width - 1 );
		rect.y2 = static_cast<short>( height - 1 );
		return;
	}
	if ( rect.x2 < 0 || rect.x1 >= width || rect.y2 < 0 || rect.y1 >= height ) {
		rect.Clear();
		return;
	}
	rect.x1 = static_cast<short>( idMath::ClampInt( 0, width - 1, rect.x1 ) );
	rect.x2 = static_cast<short>( idMath::ClampInt( 0, width - 1, rect.x2 ) );
	rect.y1 = static_cast<short>( idMath::ClampInt( 0, height - 1, rect.y1 ) );
	rect.y2 = static_cast<short>( idMath::ClampInt( 0, height - 1, rect.y2 ) );
}

static int R_ModernClusteredLighting_CeilDiv( int value, int divisor ) {
	return divisor > 0 ? ( value + divisor - 1 ) / divisor : value;
}

static int R_ModernClusteredLighting_DepthSliceForZ( const modernClusterGridRecord_t &grid, float z ) {
	if ( grid.sliceCountZ <= 1 ) {
		return 0;
	}
	const float nearZ = Max( 0.01f, grid.nearZ );
	const float farZ = Max( nearZ + 1.0f, grid.farZ );
	const float clampedZ = idMath::ClampFloat( nearZ, farZ, z );
	const float denom = Max( 0.0001f, idMath::Log( farZ / nearZ ) );
	const float normalized = idMath::ClampFloat( 0.0f, 1.0f, idMath::Log( clampedZ / nearZ ) / denom );
	// truncation floors here because normalized >= 0; must match the floor() in the GLSL binning shaders, FtoiFast rounds to nearest on some platforms
	return idMath::ClampInt( 0, grid.sliceCountZ - 1, static_cast<int>( normalized * static_cast<float>( grid.sliceCountZ ) ) );
}

static void R_ModernClusteredLighting_CameraPoint( const viewDef_t *viewDef, const idVec3 &worldPoint, idVec3 &cameraPoint ) {
	if ( viewDef == NULL ) {
		cameraPoint = worldPoint;
		return;
	}
	const idVec3 delta = worldPoint - viewDef->renderView.vieworg;
	cameraPoint.x = delta * viewDef->renderView.viewaxis[1];
	cameraPoint.y = delta * viewDef->renderView.viewaxis[2];
	cameraPoint.z = delta * viewDef->renderView.viewaxis[0];
}

static float R_ModernClusteredLighting_LightRadius( const viewLight_t *vLight ) {
	if ( vLight == NULL ) {
		return 1.0f;
	}
	float radius = vLight->lightRadius.Length();
	if ( radius <= 1.0f && vLight->lightDef != NULL ) {
		radius = vLight->lightDef->parms.lightRadius.Length();
	}
	if ( radius <= 1.0f ) {
		radius = vLight->pointLight ? 256.0f : 1024.0f;
	}
	return idMath::ClampFloat( 1.0f, 32768.0f, radius );
}

static rendererModernLightType_t R_ModernClusteredLighting_ClassifyLight( const viewLight_t *vLight ) {
	if ( vLight == NULL ) {
		return RENDERER_MODERN_LIGHT_SPECIAL;
	}
	const idMaterial *shader = vLight->lightShader;
	if ( shader == NULL && vLight->lightDef != NULL ) {
		shader = vLight->lightDef->lightShader;
	}
	if ( shader != NULL ) {
		if ( shader->IsFogLight() ) {
			return RENDERER_MODERN_LIGHT_FOG;
		}
		if ( shader->IsAmbientLight() ) {
			return RENDERER_MODERN_LIGHT_AMBIENT;
		}
		if ( shader->IsBlendLight() ) {
			return RENDERER_MODERN_LIGHT_BLEND;
		}
	}
	if ( vLight->pointLight ) {
		return RENDERER_MODERN_LIGHT_POINT;
	}
	if ( vLight->parallel ) {
		return RENDERER_MODERN_LIGHT_SPECIAL;
	}
	return RENDERER_MODERN_LIGHT_PROJECTED;
}

static const idMaterial *R_ModernClusteredLighting_ResolvedLightShader( const viewLight_t *vLight );

static const idMaterial *R_ModernClusteredLighting_LightShader( const viewLight_t *vLight ) {
	return R_ModernClusteredLighting_ResolvedLightShader( vLight );
}

static idVec3 R_ModernClusteredLighting_LightColor( const viewLight_t *vLight ) {
	idVec3 color( 0.0f, 0.0f, 0.0f );
	const idMaterial *lightShader = R_ModernClusteredLighting_LightShader( vLight );
	const float *lightRegs = vLight != NULL ? vLight->shaderRegisters : NULL;

	if ( lightShader != NULL && lightRegs != NULL ) {
		const int stageCount = lightShader->GetNumStages();
		for ( int stageIndex = 0; stageIndex < stageCount; ++stageIndex ) {
			const shaderStage_t *stage = lightShader->GetStage( stageIndex );
			if ( stage == NULL || lightRegs[ stage->conditionRegister ] == 0.0f ) {
				continue;
			}

			color.x += Max( 0.0f, r_lightScale.GetFloat() * lightRegs[ stage->color.registers[0] ] );
			color.y += Max( 0.0f, r_lightScale.GetFloat() * lightRegs[ stage->color.registers[1] ] );
			color.z += Max( 0.0f, r_lightScale.GetFloat() * lightRegs[ stage->color.registers[2] ] );
		}
		return color;
	}

	if ( vLight != NULL && vLight->lightDef != NULL ) {
		color.x = Max( 0.0f, r_lightScale.GetFloat() * vLight->lightDef->parms.shaderParms[SHADERPARM_RED] );
		color.y = Max( 0.0f, r_lightScale.GetFloat() * vLight->lightDef->parms.shaderParms[SHADERPARM_GREEN] );
		color.z = Max( 0.0f, r_lightScale.GetFloat() * vLight->lightDef->parms.shaderParms[SHADERPARM_BLUE] );
	}
	return color;
}

static bool R_ModernClusteredLighting_LightAreaVisible( const viewDef_t *viewDef, const viewLight_t *vLight ) {
	if ( viewDef == NULL || vLight == NULL || vLight->lightDef == NULL || viewDef->connectedAreas == NULL ) {
		return true;
	}
	const int areaNum = vLight->lightDef->areaNum;
	if ( areaNum < 0 ) {
		return true;
	}
	return viewDef->connectedAreas[areaNum];
}

static void R_ModernClusteredLighting_CountLightType( rendererModernLightType_t type, rendererClusteredLightingStats_t &stats ) {
	switch ( type ) {
	case RENDERER_MODERN_LIGHT_POINT: stats.pointLights++; break;
	case RENDERER_MODERN_LIGHT_PROJECTED: stats.projectedLights++; break;
	case RENDERER_MODERN_LIGHT_FOG: stats.fogLights++; break;
	case RENDERER_MODERN_LIGHT_AMBIENT: stats.ambientLights++; break;
	case RENDERER_MODERN_LIGHT_BLEND: stats.blendLights++; break;
	case RENDERER_MODERN_LIGHT_SPECIAL: stats.specialLights++; break;
	default: stats.specialLights++; break;
	}
}

static int R_ModernClusteredLighting_ShadowDescriptorFlags( const modernShadowLightDescriptor_t &shadow ) {
	int flags = 0;
	if ( shadow.policy == MODERN_SHADOW_POLICY_MAPPED ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_MAPPED;
	}
	if ( shadow.policy == MODERN_SHADOW_POLICY_CACHE_REUSE ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_CACHE_REUSE;
	}
	if ( shadow.policy == MODERN_SHADOW_POLICY_STENCIL_FALLBACK || shadow.stencilFallback ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_STENCIL_FALLBACK;
	}
	if ( shadow.policy == MODERN_SHADOW_POLICY_SKIPPED ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_SKIPPED;
	}
	if ( ( shadow.policy == MODERN_SHADOW_POLICY_MAPPED || shadow.policy == MODERN_SHADOW_POLICY_CACHE_REUSE ) && !shadow.modernReceiverSamplingReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_RECEIVER_BLOCKED;
	}
	if ( shadow.mapType == MODERN_SHADOW_MAP_PROJECTED ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_PROJECTED;
	} else if ( shadow.mapType == MODERN_SHADOW_MAP_POINT ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_POINT;
	} else if ( shadow.mapType == MODERN_SHADOW_MAP_CASCADE ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_CASCADE;
	}
	if ( shadow.translucentMoments ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_TRANSLUCENT;
	}
	if ( shadow.atlasTileReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_ATLAS_READY;
	}
	if ( shadow.casterPassReady || shadow.cutoutCasterReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_CASTER_READY;
	}
	if ( shadow.receiverGuardReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_RECEIVER_GUARD_READY;
	}
	if ( shadow.modernReceiverSamplingReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_SAMPLING_READY;
	}
	if ( shadow.arb2AtlasSlotReady || shadow.arb2PointCubeReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_ATLAS_SLOT;
	}
	if ( shadow.currentFrameMapReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_CURRENT_FRAME_MAP;
	}
	if ( shadow.stableCascadeReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_STABLE_CASCADE;
	}
	if ( shadow.projectedStateReady ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_PROJECTED_STATE_READY;
	}
	if ( shadow.projectedCascadeFallback ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_PROJECTED_FALLBACK;
	}
	if ( r_shadowMapReceiverPlaneBias.GetBool() ) {
		flags |= RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_RECEIVER_PLANE_BIAS;
	}
	return flags;
}

static void R_ModernClusteredLighting_SetIdentityMatrix( float matrix[16] ) {
	for ( int i = 0; i < 16; ++i ) {
		matrix[i] = ( i == 0 || i == 5 || i == 10 || i == 15 ) ? 1.0f : 0.0f;
	}
}

static void R_ModernClusteredLighting_BuildViewShadowMatrix( float matrix[16], const viewDef_t *viewDef, const float srcPlanes[4][4] ) {
	float viewClipPlanes[4][4];
	for ( int planeIndex = 0; planeIndex < 4; ++planeIndex ) {
		idPlane worldPlane;
		worldPlane[0] = srcPlanes[planeIndex][0];
		worldPlane[1] = srcPlanes[planeIndex][1];
		worldPlane[2] = srcPlanes[planeIndex][2];
		worldPlane[3] = srcPlanes[planeIndex][3];

		R_ModernClusteredLighting_ViewPlaneForLightProject( viewDef, worldPlane, viewClipPlanes[planeIndex] );
	}

	matrix[0] = viewClipPlanes[0][0];
	matrix[4] = viewClipPlanes[0][1];
	matrix[8] = viewClipPlanes[0][2];
	matrix[12] = viewClipPlanes[0][3];
	matrix[1] = viewClipPlanes[1][0];
	matrix[5] = viewClipPlanes[1][1];
	matrix[9] = viewClipPlanes[1][2];
	matrix[13] = viewClipPlanes[1][3];
	matrix[2] = viewClipPlanes[2][0];
	matrix[6] = viewClipPlanes[2][1];
	matrix[10] = viewClipPlanes[2][2];
	matrix[14] = viewClipPlanes[2][3];
	matrix[3] = viewClipPlanes[3][0];
	matrix[7] = viewClipPlanes[3][1];
	matrix[11] = viewClipPlanes[3][2];
	matrix[15] = viewClipPlanes[3][3];
}

static void R_ModernClusteredLighting_CopyPlannerShadowDescriptor( rendererModernShadowDescriptor_t &dst, const modernShadowLightDescriptor_t &src, const viewDef_t *viewDef ) {
	memset( &dst, 0, sizeof( dst ) );
	dst.descriptorIndex = src.descriptorIndex;
	dst.sceneIndex = src.sceneIndex;
	dst.lightDefIndex = src.lightDefIndex;
	dst.mapType = static_cast<int>( src.mapType );
	dst.policy = static_cast<int>( src.policy );
	dst.fallbackReason = static_cast<int>( src.fallbackReason );
	dst.compareMode = src.compareMode;
	dst.biasModel = src.biasModel;
	dst.depthFormat = src.depthFormat;
	dst.pcfKernel = src.pcfKernel;
	dst.tileCount = src.tileCount;
	dst.cascadeCount = src.cascadeCount;
	dst.requestedCascadeCount = src.requestedCascadeCount;
	dst.atlasDiv = src.atlasDiv;
	dst.faceIndex = src.faceIndex;
	dst.cascadeIndex = src.cascadeIndex;
	dst.projectedFallbackCascade = src.projectedFallbackCascade;
	dst.projectedFallbackReason = src.projectedFallbackReason;
	dst.wholeLightCascadeSlot = src.wholeLightCascadeSlot;
	dst.projectedSampleCount = src.projectedSampleCount;
	dst.projectedValidSampleCount = src.projectedValidSampleCount;
	dst.projectedSkippedSampleCount = src.projectedSkippedSampleCount;
	dst.flags = R_ModernClusteredLighting_ShadowDescriptorFlags( src );
	dst.updateFrame = src.updateFrame;
	dst.atlasContentFrame = src.pointLight
		? src.arb2PointCubeContentFrame : src.arb2AtlasContentFrame;
	dst.atlasCellX = src.arb2AtlasCellX;
	dst.atlasCellY = src.arb2AtlasCellY;
	dst.atlasCellSpan = src.arb2AtlasCellSpan;
	dst.atlasSlotValid = src.arb2AtlasSlotReady || src.arb2PointCubeReady;
	memcpy( dst.shadowMatrix, src.shadowMatrix, sizeof( dst.shadowMatrix ) );
	for ( int cascadeIndex = 0; cascadeIndex < RENDERER_MODERN_SHADOW_DESCRIPTOR_MAX_CASCADES; ++cascadeIndex ) {
		R_ModernClusteredLighting_SetIdentityMatrix( dst.viewShadowMatrix[cascadeIndex] );
	}
	if ( src.pointLight ) {
		dst.projection[0] = R_ShadowMapPointFarDistance( src.viewLight );
		dst.projection[1] = 2.0f / static_cast<float>( Max( 1, src.resolution ) );
		dst.projection[2] = static_cast<float>( src.depthFormat );
		dst.projection[3] = static_cast<float>( src.compareMode );
		if ( src.currentFrameMapReady ) {
			dst.projection[2] = static_cast<float>( src.currentPointFirstTile );
			dst.projection[3] = static_cast<float>( src.currentPointAtlasColumns );
		}
	} else {
		dst.projection[0] = src.projectionPad;
		dst.projection[1] = src.projectionScale;
		dst.projection[2] = static_cast<float>( src.projectedFallbackCascade );
		dst.projection[3] = static_cast<float>( src.projectedFallbackReason );
		// The receivers filter as the classic shader and Vulkan do: the same
		// contact radius, taps, rotation and PCSS-lite blocker search.
		const shadowMapProjectedFilterSettings_t filter = R_ShadowMapProjectedFilterSettings( src.viewLight );
		const bool pcss = filter.filterMode == 2;
		dst.projectedFilter[0] = filter.filterRadius;
		dst.projectedFilter[1] = static_cast<float>( filter.filterTaps + 32 * filter.filterMode );
		dst.projectedFilter[2] = pcss ? filter.pcssLightRadius : 0.0f;
		dst.projectedFilter[3] = pcss ? filter.pcssMaxRadius : 0.0f;
	}
	memcpy( dst.bias, src.bias, sizeof( dst.bias ) );
	dst.normalOffsetScale = src.normalOffsetScale;
	memcpy( dst.projectedBaseClipPlanes, src.projectedBaseClipPlanes, sizeof( dst.projectedBaseClipPlanes ) );

	const int cascadeCount = Min( RENDERER_MODERN_SHADOW_DESCRIPTOR_MAX_CASCADES, MODERN_SHADOW_DESCRIPTOR_MAX_CASCADES );
	for ( int cascadeIndex = 0; cascadeIndex < cascadeCount; ++cascadeIndex ) {
		dst.cascadeSplitDepths[cascadeIndex] = src.cascadeSplitDepths[cascadeIndex];
		dst.cascadeBiasScale[cascadeIndex] = src.cascadeBiasScale[cascadeIndex];
		dst.texelDepthBias[cascadeIndex] = src.texelDepthBias[cascadeIndex];
		// The receivers read the texel for two things, the normal offset and
		// the bias of their off-centre taps, and the classic receivers scale
		// both by the light's receiver bias scale
		// (R_ShadowMapProjectedNormalOffsetWorld, R_ShadowMapProjectedTexelDepthSteps).
		// Unscaled, a far-shell sun kept a whole-light texel of each here, the
		// leak behind the shell that the scale was added to remove.
		dst.worldTexelSize[cascadeIndex] = src.worldTexelSize[cascadeIndex]
			* ( src.projectedStateReady ? src.receiverBiasScale : 1.0f );
		dst.sliceNear[cascadeIndex] = src.sliceNear[cascadeIndex];
		dst.sliceFar[cascadeIndex] = src.sliceFar[cascadeIndex];
		dst.depthRange[cascadeIndex] = src.depthRange[cascadeIndex];
		dst.clipZExtent[cascadeIndex] = src.clipZExtent[cascadeIndex];
		memcpy( dst.projectedClipPlanes[cascadeIndex], src.projectedClipPlanes[cascadeIndex], sizeof( dst.projectedClipPlanes[cascadeIndex] ) );
		if ( src.arb2AtlasSlotReady ) {
			// the one true rect convention (5c): min/max UVs into the
			// PERSISTENT atlas, composed from the light's live cache cell -
			// the texture the modern receiver actually binds
			memcpy( dst.projectedAtlasRect[cascadeIndex], src.arb2AtlasCascadeRect[cascadeIndex], sizeof( dst.projectedAtlasRect[cascadeIndex] ) );
		} else {
			// per-light convention rects; not consumable without a slot (the
			// ATLAS_SLOT flag stays clear so the shader never samples these)
			memcpy( dst.projectedAtlasRect[cascadeIndex], src.projectedAtlasRect[cascadeIndex], sizeof( dst.projectedAtlasRect[cascadeIndex] ) );
		}
		if ( !src.pointLight && src.projectedStateReady ) {
			R_ModernClusteredLighting_BuildViewShadowMatrix( dst.viewShadowMatrix[cascadeIndex], viewDef, src.projectedClipPlanes[cascadeIndex] );
		}
	}
}

static void R_ModernClusteredLighting_BuildShadowDescriptors( const idScenePacketFrame &packetFrame, rendererClusteredLightingStats_t &stats ) {
	const int descriptorCount = R_ModernShadowPlanner_NumDescriptors();
	rg_clusteredLightingFrame.shadowDescriptors.SetNum( descriptorCount, false );
	for ( int descriptorIndex = 0; descriptorIndex < descriptorCount; ++descriptorIndex ) {
		rendererModernShadowDescriptor_t &dst = rg_clusteredLightingFrame.shadowDescriptors[descriptorIndex];
		const modernShadowLightDescriptor_t *src = R_ModernShadowPlanner_DescriptorByIndex( descriptorIndex );
		if ( src != NULL ) {
			const viewDef_t *viewDef = NULL;
			if ( src->sceneIndex >= 0 && src->sceneIndex < packetFrame.NumScenes() ) {
				viewDef = packetFrame.Scene( src->sceneIndex ).viewDef;
			}
			R_ModernClusteredLighting_CopyPlannerShadowDescriptor( dst, *src, viewDef );
		} else {
			memset( &dst, 0, sizeof( dst ) );
			dst.descriptorIndex = descriptorIndex;
			dst.lightDefIndex = -1;
		}
	}
	rg_clusteredLightingFrame.shadowDescriptorCount = descriptorCount;
	stats.shadowDescriptorCount = Max( stats.shadowDescriptorCount, descriptorCount );
	stats.shadowDescriptorCapacity = rg_clusteredLightingFrame.shadowDescriptorCapacity;
	if ( descriptorCount > rg_clusteredLightingFrame.shadowDescriptorCapacity ) {
		stats.overflow = true;
	}
}

static void R_ModernClusteredLighting_FillShadowDescriptorGpuRecord( modernClusterShadowDescriptorGpuRecord_t &dst, const rendererModernShadowDescriptor_t &src ) {
	memset( &dst, 0, sizeof( dst ) );
	dst.identity[0] = static_cast<float>( src.descriptorIndex );
	dst.identity[1] = static_cast<float>( src.sceneIndex );
	dst.identity[2] = static_cast<float>( src.lightDefIndex );
	dst.identity[3] = static_cast<float>( src.mapType );
	dst.policy[0] = static_cast<float>( src.policy );
	dst.policy[1] = static_cast<float>( src.fallbackReason );
	dst.policy[2] = static_cast<float>( src.flags );
	dst.policy[3] = static_cast<float>( src.compareMode );
	dst.layout[0] = static_cast<float>( src.biasModel );
	dst.layout[1] = static_cast<float>( src.depthFormat );
	dst.layout[2] = static_cast<float>( src.pcfKernel );
	dst.layout[3] = static_cast<float>( src.tileCount );
	dst.counts[0] = static_cast<float>( src.cascadeCount );
	dst.counts[1] = static_cast<float>( src.requestedCascadeCount );
	dst.counts[2] = static_cast<float>( src.atlasDiv );
	// was the diagnostic sample count, which no shader read; the receivers
	// need the whole-light cascade (ModernClusterSampleProjectedShadow)
	dst.counts[3] = static_cast<float>( src.wholeLightCascadeSlot );
	// modular stamp instead of raw frame number: frame counts overflow
	// float precision on long soaks, the 2^20 residue stays exact
	dst.freshness[0] = static_cast<float>( src.updateFrame & 0xFFFFF );
	dst.freshness[1] = src.atlasSlotValid ? 1.0f : 0.0f;
	dst.freshness[2] = src.atlasSlotValid ? static_cast<float>( idMath::ClampInt( 0, 1 << 20, backEnd.frameCount - src.atlasContentFrame ) ) : -1.0f;
	// Previously reserved component; preserve the GPU record/block layout.
	dst.freshness[3] = src.normalOffsetScale;
	memcpy( dst.shadowMatrix, src.viewShadowMatrix, sizeof( dst.shadowMatrix ) );
	memcpy( dst.cascadeSplitDepths, src.cascadeSplitDepths, sizeof( dst.cascadeSplitDepths ) );
	memcpy( dst.cascadeBiasScale, src.cascadeBiasScale, sizeof( dst.cascadeBiasScale ) );
	memcpy( dst.texelDepthBias, src.texelDepthBias, sizeof( dst.texelDepthBias ) );
	memcpy( dst.worldTexelSize, src.worldTexelSize, sizeof( dst.worldTexelSize ) );
	memcpy( dst.bias, src.bias, sizeof( dst.bias ) );
	memcpy( dst.projection, src.projection, sizeof( dst.projection ) );
	memcpy( dst.projectedAtlasRect, src.projectedAtlasRect, sizeof( dst.projectedAtlasRect ) );
	memcpy( dst.filterParams, src.projectedFilter, sizeof( dst.filterParams ) );
}

static void R_ModernClusteredLighting_ApplyShadowDescriptor( modernClusterLightRecord_t &record, const viewLight_t *vLight, rendererClusteredLightingStats_t &stats ) {
	record.shadowDescriptorIndex = -1;
	record.shadowPolicy = MODERN_SHADOW_POLICY_NONE;
	record.shadowFallbackReason = MODERN_SHADOW_FALLBACK_NONE;

	const modernShadowLightDescriptor_t *shadow = R_ModernShadowPlanner_DescriptorForLight( vLight );
	if ( shadow == NULL ) {
		return;
	}

	record.shadowDescriptorIndex = shadow->descriptorIndex;
	record.shadowPolicy = shadow->policy;
	record.shadowFallbackReason = shadow->fallbackReason;
	stats.shadowDescriptorCount = Max( stats.shadowDescriptorCount, shadow->descriptorIndex + 1 );

	// Per-light physical-resource gating (5c): projected lights require a live
	// persistent-atlas cell and point lights require the exact cache cube which
	// is currently bound. Missing provenance blocks only that light.
	const bool mappedOrReused = shadow->policy == MODERN_SHADOW_POLICY_MAPPED
		|| shadow->policy == MODERN_SHADOW_POLICY_CACHE_REUSE;
	bool projectedSlotReady = shadow->arb2AtlasSlotReady;
	if ( !shadow->pointLight && mappedOrReused
			&& shadow->modernReceiverSamplingReady && projectedSlotReady && !shadow->currentFrameMapReady ) {
		projectedSlotReady = RB_ShadowMapProjectedAtlasSlotMarkUsed(
			shadow->lightDefIndex, shadow->arb2AtlasSignature,
			shadow->arb2AtlasStorageGeneration,
			shadow->arb2AtlasCellX, shadow->arb2AtlasCellY,
			shadow->arb2AtlasCellSpan );
	}
	const bool projectedSlotBlocked = !shadow->pointLight
		&& mappedOrReused
		&& shadow->modernReceiverSamplingReady
		&& !projectedSlotReady;
	const bool pointCubeBlocked = shadow->pointLight
		&& mappedOrReused
		&& shadow->modernReceiverSamplingReady
		&& !shadow->arb2PointCubeReady;

	bool mappedShadowForModernReceiver = false;
	if ( shadow->policy == MODERN_SHADOW_POLICY_MAPPED && !shadow->modernReceiverSamplingReady ) {
		// Keep the modern light contribution renderable until deferred/forward+
		// can sample the shadow atlas; full visible ownership is gated elsewhere.
		record.shadowDescriptorIndex = -1;
		record.shadowPolicy = MODERN_SHADOW_POLICY_NONE;
		record.shadowFallbackReason = MODERN_SHADOW_FALLBACK_RECEIVER_SAMPLING_UNAVAILABLE;
		stats.shadowReceiverBlockedLights++;
	} else if ( projectedSlotBlocked || pointCubeBlocked ) {
		record.shadowDescriptorIndex = -1;
		record.shadowPolicy = MODERN_SHADOW_POLICY_NONE;
		record.shadowFallbackReason = MODERN_SHADOW_FALLBACK_RESOURCE_UNAVAILABLE;
		stats.shadowAtlasSlotBlockedLights++;
	} else if ( shadow->policy == MODERN_SHADOW_POLICY_MAPPED ) {
		record.flags |= MODERN_CLUSTER_LIGHT_FLAG_SHADOW_MAPPED;
		stats.shadowMappedLights++;
		mappedShadowForModernReceiver = true;
	} else if ( shadow->policy == MODERN_SHADOW_POLICY_CACHE_REUSE ) {
		if ( !shadow->modernReceiverSamplingReady ) {
			record.shadowDescriptorIndex = -1;
			record.shadowPolicy = MODERN_SHADOW_POLICY_NONE;
			record.shadowFallbackReason = MODERN_SHADOW_FALLBACK_RECEIVER_SAMPLING_UNAVAILABLE;
			stats.shadowReceiverBlockedLights++;
		} else {
			record.flags |= MODERN_CLUSTER_LIGHT_FLAG_SHADOW_MAPPED;
			stats.shadowMappedLights++;
			mappedShadowForModernReceiver = true;
		}
	} else if ( shadow->policy == MODERN_SHADOW_POLICY_STENCIL_FALLBACK ) {
		record.flags |= MODERN_CLUSTER_LIGHT_FLAG_SHADOW_FALLBACK;
		stats.shadowFallbackLights++;
	} else if ( shadow->policy == MODERN_SHADOW_POLICY_SKIPPED ) {
		stats.shadowSkippedLights++;
	}

	if ( mappedShadowForModernReceiver && shadow->pointLight && shadow->arb2PointCubeReady && !shadow->currentFrameMapReady ) {
		RB_ShadowMapPointCubeMarkUsed( shadow->lightDefIndex );
	}

	if ( mappedShadowForModernReceiver && shadow->mapType == MODERN_SHADOW_MAP_CASCADE ) {
		record.flags |= MODERN_CLUSTER_LIGHT_FLAG_SHADOW_CASCADE;
	} else if ( mappedShadowForModernReceiver && shadow->mapType == MODERN_SHADOW_MAP_POINT ) {
		record.flags |= MODERN_CLUSTER_LIGHT_FLAG_SHADOW_POINT;
	}
}

static const idMaterial *R_ModernClusteredLighting_ResolvedLightShader( const viewLight_t *vLight ) {
	if ( vLight == NULL ) {
		return NULL;
	}
	if ( vLight->lightShader != NULL ) {
		return vLight->lightShader;
	}
	if ( vLight->lightDef != NULL ) {
		return vLight->lightDef->lightShader;
	}
	return NULL;
}

static bool R_ModernClusteredLighting_IsSpecularProbe( const viewLight_t *vLight ) {
	const idMaterial *lightShader = R_ModernClusteredLighting_ResolvedLightShader( vLight );
	return lightShader != NULL && lightShader->HasSpecularProbe();
}

static bool R_ModernClusteredLighting_UsePerStageDescriptors( const viewLight_t *vLight, const idMaterial *lightShader ) {
	if ( vLight == NULL || lightShader == NULL || vLight->shaderRegisters == NULL ) {
		return false;
	}
	// Ambient lights split like every other additive light: classic draws one
	// interaction per stage, and PBR encodes each stage's draw on its own.
	if ( lightShader->IsFogLight() || lightShader->IsBlendLight() ) {
		return false;
	}
	if ( !vLight->pointLight && vLight->parallel ) {
		return false;
	}
	return lightShader->GetNumStages() > 0;
}

static bool R_ModernClusteredLighting_StageContributionColor( const shaderStage_t *stage, const float *lightRegs, idVec3 &color ) {
	color.Zero();
	if ( stage == NULL || lightRegs == NULL || lightRegs[ stage->conditionRegister ] == 0.0f ) {
		return false;
	}

	const float lightScale = r_lightScale.GetFloat();
	color.x = Max( 0.0f, lightScale * lightRegs[ stage->color.registers[0] ] );
	color.y = Max( 0.0f, lightScale * lightRegs[ stage->color.registers[1] ] );
	color.z = Max( 0.0f, lightScale * lightRegs[ stage->color.registers[2] ] );
	return color.x > 0.0f || color.y > 0.0f || color.z > 0.0f;
}

static int R_ModernClusteredLighting_CountViewLights( const viewDef_t *viewDef ) {
	int count = 0;
	if ( viewDef == NULL ) {
		return count;
	}
	for ( const viewLight_t *vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
		const idMaterial *lightShader = R_ModernClusteredLighting_ResolvedLightShader( vLight );
		if ( lightShader != NULL && lightShader->HasSpecularProbe() ) {
			continue;
		}
		if ( R_ModernClusteredLighting_UsePerStageDescriptors( vLight, lightShader ) ) {
			const int stageCount = lightShader->GetNumStages();
			for ( int stageIndex = 0; stageIndex < stageCount; ++stageIndex ) {
				idVec3 stageColor;
				if ( R_ModernClusteredLighting_StageContributionColor( lightShader->GetStage( stageIndex ), vLight->shaderRegisters, stageColor ) ) {
					count++;
				}
			}
		} else {
			count++;
		}
	}
	return count;
}

static void R_ModernClusteredLighting_ClampGridToIndexBudget( int &tilesX, int &tilesY, int &slicesZ, int targetIndexGroups, int indexRecordCapacity ) {
	targetIndexGroups = Max( 1, targetIndexGroups );
	indexRecordCapacity = Max( 1, indexRecordCapacity );
	while ( tilesX * tilesY * slicesZ * targetIndexGroups > indexRecordCapacity && ( tilesX > 1 || tilesY > 1 || slicesZ > 1 ) ) {
		if ( slicesZ >= tilesX && slicesZ >= tilesY && slicesZ > 1 ) {
			slicesZ--;
		} else if ( tilesX >= tilesY && tilesX > 1 ) {
			tilesX--;
		} else if ( tilesY > 1 ) {
			tilesY--;
		} else if ( slicesZ > 1 ) {
			slicesZ--;
		}
	}
}

static int R_ModernClusteredLighting_TargetLightsPerCluster( int estimatedLights, const rendererBenchmarkBudget_t &budget ) {
	int target = 8;
	if ( estimatedLights > budget.lightBatchTarget ) {
		target = 16;
	} else if ( estimatedLights > Max( 8, budget.lightBatchTarget / 2 ) ) {
		target = 12;
	}
	if ( rg_clusteredLightingFeatures.gpuDriven ) {
		target = Max( target, 16 );
	}
	if ( rg_clusteredLightingFeatures.lowOverhead ) {
		target = Max( target, 24 );
	}
	return idMath::ClampInt( 4, MODERN_CLUSTER_MAX_LIGHTS_PER_CLUSTER, target );
}

static void R_ModernClusteredLighting_InitGrid( modernClusterGridRecord_t &grid, const viewDef_t *viewDef, int sceneIndex, int clusterOffset, int availableIndexRecords, int estimatedLights, const rendererBenchmarkBudget_t &budget ) {
	memset( &grid, 0, sizeof( grid ) );
	grid.viewDef = viewDef;
	grid.sceneIndex = sceneIndex;
	grid.width = R_ModernClusteredLighting_ViewWidth( viewDef );
	grid.height = R_ModernClusteredLighting_ViewHeight( viewDef );
	int targetTilesX = idMath::ClampInt( 1, MODERN_CLUSTER_MAX_TILES_X, budget.clusterTilesX );
	int targetTilesY = idMath::ClampInt( 1, MODERN_CLUSTER_MAX_TILES_Y, budget.clusterTilesY );
	int targetSlicesZ = idMath::ClampInt( 1, MODERN_CLUSTER_MAX_SLICES_Z, budget.clusterSlicesZ );
	if ( RendererBenchmarks_AdaptiveClusterGridEnabled() ) {
		targetTilesX = idMath::ClampInt( targetTilesX, MODERN_CLUSTER_MAX_TILES_X, Max( targetTilesX, R_ModernClusteredLighting_CeilDiv( grid.width, 160 ) ) );
		targetTilesY = idMath::ClampInt( targetTilesY, MODERN_CLUSTER_MAX_TILES_Y, Max( targetTilesY, R_ModernClusteredLighting_CeilDiv( grid.height, 160 ) ) );
		if ( estimatedLights > budget.lightBatchTarget ) {
			targetSlicesZ = idMath::ClampInt( targetSlicesZ, MODERN_CLUSTER_MAX_SLICES_Z, targetSlicesZ + 4 );
		}
	}
	const int requestedLightsPerCluster = R_ModernClusteredLighting_TargetLightsPerCluster( estimatedLights, budget );
	R_ModernClusteredLighting_ClampGridToIndexBudget( targetTilesX, targetTilesY, targetSlicesZ, 1, availableIndexRecords );
	const int targetTileWidth = Max( 1, grid.width / targetTilesX );
	const int targetTileHeight = Max( 1, grid.height / targetTilesY );
	grid.tileCountX = idMath::ClampInt( 1, targetTilesX, R_ModernClusteredLighting_CeilDiv( grid.width, targetTileWidth ) );
	grid.tileCountY = idMath::ClampInt( 1, targetTilesY, R_ModernClusteredLighting_CeilDiv( grid.height, targetTileHeight ) );
	grid.sliceCountZ = targetSlicesZ;
	grid.clusterOffset = clusterOffset;
	grid.clusterRecordOffset = clusterOffset;
	grid.clusterCount = grid.tileCountX * grid.tileCountY * grid.sliceCountZ;
	grid.indexRecordOffset = 0;
	grid.firstLightReference = 0;
	grid.uploadedLightReferences = 0;
	grid.maxLightsPerCluster = requestedLightsPerCluster;
	grid.indexGroupsPerCluster = R_ModernClusteredLighting_CeilDiv( requestedLightsPerCluster, 4 );
	grid.firstLight = rg_clusteredLightingFrame.lightCount;
	grid.lightCount = 0;
	grid.firstProbe = rg_clusteredLightingFrame.probeCount;
	grid.probeCount = 0;
	grid.nearZ = viewDef != NULL && viewDef->renderView.cramZNear ? 0.25f : Max( 0.01f, r_znear.GetFloat() );
	grid.farZ = 4096.0f;
	R_ModernClusteredLighting_FormatDebugString( grid.debugName, sizeof( grid.debugName ), "scene%d_%dx%dx%d", sceneIndex, grid.tileCountX, grid.tileCountY, grid.sliceCountZ );
}

static int R_ModernClusteredLighting_ClusterIndex( const modernClusterGridRecord_t &grid, int tileX, int tileY, int sliceZ ) {
	return grid.clusterOffset + ( sliceZ * grid.tileCountY + tileY ) * grid.tileCountX + tileX;
}

static const unsigned long long MODERN_CLUSTER_DECAL_HASH_OFFSET = 1469598103934665603ull;
static const unsigned long long MODERN_CLUSTER_DECAL_HASH_PRIME = 1099511628211ull;

static void R_ModernClusteredLighting_DecalHashByte( unsigned long long &hash, unsigned int value ) {
	hash ^= value & 0xffu;
	hash *= MODERN_CLUSTER_DECAL_HASH_PRIME;
}

static void R_ModernClusteredLighting_DecalHashU32( unsigned long long &hash, unsigned int value ) {
	for ( int byteIndex = 0; byteIndex < 4; ++byteIndex ) {
		R_ModernClusteredLighting_DecalHashByte( hash, value >> ( byteIndex * 8 ) );
	}
}

static void R_ModernClusteredLighting_DecalHashU64( unsigned long long &hash, unsigned long long value ) {
	for ( int byteIndex = 0; byteIndex < 8; ++byteIndex ) {
		R_ModernClusteredLighting_DecalHashByte( hash, static_cast<unsigned int>( value >> ( byteIndex * 8 ) ) );
	}
}

static void R_ModernClusteredLighting_DecalHashInt( unsigned long long &hash, int value ) {
	R_ModernClusteredLighting_DecalHashU32( hash, static_cast<unsigned int>( value ) );
}

static unsigned int R_ModernClusteredLighting_DecalFloatBits( float value ) {
	unsigned int bits = 0;
	memcpy( &bits, &value, sizeof( bits ) );
	return bits;
}

static void R_ModernClusteredLighting_DecalHashFloat( unsigned long long &hash, float value ) {
	R_ModernClusteredLighting_DecalHashU32( hash, R_ModernClusteredLighting_DecalFloatBits( value ) );
}

static unsigned long long R_ModernClusteredLighting_DecalGridHash( const modernClusterGridRecord_t &grid ) {
	unsigned long long hash = MODERN_CLUSTER_DECAL_HASH_OFFSET;
	R_ModernClusteredLighting_DecalHashInt( hash, grid.sceneIndex );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.tileCountX );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.tileCountY );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.sliceCountZ );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.clusterOffset );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.clusterCount );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.width );
	R_ModernClusteredLighting_DecalHashInt( hash, grid.height );
	R_ModernClusteredLighting_DecalHashFloat( hash, grid.nearZ );
	R_ModernClusteredLighting_DecalHashFloat( hash, grid.farZ );
	return hash;
}

static unsigned long long R_ModernClusteredLighting_DecalSourceHash( const rendererClusteredDecalSource_t &source ) {
	// Pointer values deliberately stay out of the stable hash.  Seal compares
	// both pointers exactly, while the immutable resource IDs make this hash
	// deterministic across executions.
	unsigned long long hash = MODERN_CLUSTER_DECAL_HASH_OFFSET;
	R_ModernClusteredLighting_DecalHashInt( hash, source.commandIndex );
	R_ModernClusteredLighting_DecalHashInt( hash, source.commandOrder );
	R_ModernClusteredLighting_DecalHashU32( hash, source.materialStableId );
	R_ModernClusteredLighting_DecalHashU32( hash, source.geometryStableId );
	R_ModernClusteredLighting_DecalHashU32( hash, source.instanceStableId );
	R_ModernClusteredLighting_DecalHashInt( hash, source.screenX1 );
	R_ModernClusteredLighting_DecalHashInt( hash, source.screenY1 );
	R_ModernClusteredLighting_DecalHashInt( hash, source.screenX2 );
	R_ModernClusteredLighting_DecalHashInt( hash, source.screenY2 );
	R_ModernClusteredLighting_DecalHashFloat( hash, source.depthMin );
	R_ModernClusteredLighting_DecalHashFloat( hash, source.depthMax );
	R_ModernClusteredLighting_DecalHashU32( hash, source.generation );
	return hash;
}

static int R_ModernClusteredLighting_ExactGridIndexForView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return -1;
	}
	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		if ( rg_clusteredLightingFrame.grids[gridIndex].viewDef == viewDef ) {
			return gridIndex;
		}
	}
	return -1;
}

static void R_ModernClusteredLighting_SetDecalReject( modernClusterDecalRejectInfo_t &reject,
		rendererClusteredDecalReject_t reason, int sourceIndex, int viewIndex ) {
	if ( reject.reason == RENDERER_CLUSTER_DECAL_REJECT_NONE ) {
		reject.reason = reason;
		reject.sourceIndex = sourceIndex;
		reject.viewIndex = viewIndex;
	}
}

static bool R_ModernClusteredLighting_DecalSourceIdentityEqual(
		const rendererClusteredDecalSource_t &a, const rendererClusteredDecalSource_t &b ) {
	return a.viewDef == b.viewDef
		&& a.sourceSurface == b.sourceSurface
		&& a.commandIndex == b.commandIndex
		&& a.commandOrder == b.commandOrder
		&& a.materialStableId == b.materialStableId
		&& a.geometryStableId == b.geometryStableId
		&& a.instanceStableId == b.instanceStableId
		&& a.screenX1 == b.screenX1
		&& a.screenY1 == b.screenY1
		&& a.screenX2 == b.screenX2
		&& a.screenY2 == b.screenY2
		&& R_ModernClusteredLighting_DecalFloatBits( a.depthMin ) == R_ModernClusteredLighting_DecalFloatBits( b.depthMin )
		&& R_ModernClusteredLighting_DecalFloatBits( a.depthMax ) == R_ModernClusteredLighting_DecalFloatBits( b.depthMax )
		&& a.generation == b.generation;
}

static bool R_ModernClusteredLighting_BuildDecalCandidate(
		const rendererClusteredDecalSource_t *sources, int sourceCount, unsigned int generation,
		modernClusterDecalFrameData_t &candidate, modernClusterDecalRejectInfo_t &reject ) {
	R_ModernClusteredLighting_ClearDecalStorage( candidate );
	reject.reason = RENDERER_CLUSTER_DECAL_REJECT_NONE;
	reject.sourceIndex = -1;
	reject.viewIndex = -1;

	if ( sourceCount < 0 ) {
		R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_INVALID_ARGUMENT, -1, -1 );
		return false;
	}
	if ( sourceCount > RENDERER_CLUSTER_DECAL_MAX_RECORDS ) {
		R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_RECORD_CAPACITY, RENDERER_CLUSTER_DECAL_MAX_RECORDS, -1 );
		return false;
	}
	if ( sourceCount > 0 && sources == NULL ) {
		R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_INVALID_ARGUMENT, 0, -1 );
		return false;
	}
	if ( rg_clusteredLightingFrame.gridCount <= 0
			|| rg_clusteredLightingFrame.grids.Num() != rg_clusteredLightingFrame.gridCount
			|| rg_clusteredLightingFrame.clusterCount <= 0
			|| rg_clusteredLightingFrame.clusters.Num() != rg_clusteredLightingFrame.clusterCount ) {
		R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE, -1, -1 );
		return false;
	}

	candidate.generation = generation;
	candidate.views.SetNum( rg_clusteredLightingFrame.gridCount, false );
	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		modernClusterDecalViewRecord_t &view = candidate.views[gridIndex];
		memset( &view, 0, sizeof( view ) );
		view.viewDef = rg_clusteredLightingFrame.grids[gridIndex].viewDef;
		view.gridIndex = gridIndex;
		view.firstCommandOrder = -1;
		view.lastCommandOrder = -1;
		view.gridHash = R_ModernClusteredLighting_DecalGridHash( rg_clusteredLightingFrame.grids[gridIndex] );
		view.sourceOrderHash = MODERN_CLUSTER_DECAL_HASH_OFFSET;
		R_ModernClusteredLighting_DecalHashU64( view.sourceOrderHash, view.gridHash );
	}

	int totalReferences = 0;
	idHashIndex decalCmdHash( 128, Max( 1, sourceCount ) );
	idHashIndex decalSurfHash( 128, Max( 1, sourceCount ) );
	for ( int sourceIndex = 0; sourceIndex < sourceCount; ++sourceIndex ) {
		const rendererClusteredDecalSource_t &source = sources[sourceIndex];
		const int gridIndex = R_ModernClusteredLighting_ExactGridIndexForView( source.viewDef );
		if ( gridIndex < 0 ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE, sourceIndex, -1 );
			return false;
		}
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		modernClusterDecalViewRecord_t &view = candidate.views[gridIndex];
		if ( source.generation != generation ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_STALE_GENERATION, sourceIndex, gridIndex );
			return false;
		}
		if ( source.sourceSurface == NULL
				|| source.materialStableId == RENDERER_CLUSTER_DECAL_INVALID_STABLE_ID
				|| source.geometryStableId == RENDERER_CLUSTER_DECAL_INVALID_STABLE_ID
				|| source.instanceStableId == RENDERER_CLUSTER_DECAL_INVALID_STABLE_ID ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE, sourceIndex, gridIndex );
			return false;
		}
		if ( source.commandIndex < 0 || source.commandOrder < 0
				|| ( view.recordCount > 0 && source.commandOrder <= view.lastCommandOrder ) ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_ORDER, sourceIndex, gridIndex );
			return false;
		}
		const int cmdHashKey = ( gridIndex * 1315423911u ^ static_cast<unsigned int>( source.commandIndex ) ) & 0x7fffffff;
		for ( int prevIdx = decalCmdHash.First( cmdHashKey ); prevIdx != -1; prevIdx = decalCmdHash.Next( prevIdx ) ) {
			const modernClusterDecalRecord_t &previous = candidate.records[prevIdx];
			if ( previous.gridIndex == gridIndex && previous.source.commandIndex == source.commandIndex ) {
				R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_ORDER, sourceIndex, gridIndex );
				return false;
			}
		}
		const int surfHashKey = static_cast<int>( ( reinterpret_cast<uintptr_t>( source.sourceSurface ) >> 4 ) ^ static_cast<uintptr_t>( gridIndex * 2654435761u ) ) & 0x7fffffff;
		for ( int prevIdx = decalSurfHash.First( surfHashKey ); prevIdx != -1; prevIdx = decalSurfHash.Next( prevIdx ) ) {
			const modernClusterDecalRecord_t &previous = candidate.records[prevIdx];
			if ( previous.gridIndex == gridIndex && previous.source.sourceSurface == source.sourceSurface ) {
				R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_ORDER, sourceIndex, gridIndex );
				return false;
			}
		}
		if ( source.screenX1 < 0 || source.screenY1 < 0
				|| source.screenX2 < source.screenX1 || source.screenY2 < source.screenY1
				|| source.screenX2 >= grid.width || source.screenY2 >= grid.height ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_RECT, sourceIndex, gridIndex );
			return false;
		}
		if ( !std::isfinite( static_cast<double>( source.depthMin ) )
				|| !std::isfinite( static_cast<double>( source.depthMax ) )
				|| source.depthMin <= 0.0f || source.depthMax < source.depthMin ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_DEPTH, sourceIndex, gridIndex );
			return false;
		}

		modernClusterDecalRecord_t record;
		memset( &record, 0, sizeof( record ) );
		record.source = source;
		record.gridIndex = gridIndex;
		record.tileMinX = idMath::ClampInt( 0, grid.tileCountX - 1, ( source.screenX1 * grid.tileCountX ) / Max( 1, grid.width ) );
		record.tileMaxX = idMath::ClampInt( 0, grid.tileCountX - 1, ( source.screenX2 * grid.tileCountX ) / Max( 1, grid.width ) );
		record.tileMinY = idMath::ClampInt( 0, grid.tileCountY - 1, ( source.screenY1 * grid.tileCountY ) / Max( 1, grid.height ) );
		record.tileMaxY = idMath::ClampInt( 0, grid.tileCountY - 1, ( source.screenY2 * grid.tileCountY ) / Max( 1, grid.height ) );
		record.sliceMinZ = R_ModernClusteredLighting_DepthSliceForZ( grid, source.depthMin );
		record.sliceMaxZ = R_ModernClusteredLighting_DepthSliceForZ( grid, source.depthMax );
		const long long referenceCount =
			static_cast<long long>( record.tileMaxX + 1 - record.tileMinX )
			* static_cast<long long>( record.tileMaxY + 1 - record.tileMinY )
			* static_cast<long long>( record.sliceMaxZ + 1 - record.sliceMinZ );
		if ( referenceCount <= 0
				|| referenceCount > RENDERER_CLUSTER_DECAL_MAX_REFERENCES
				|| static_cast<long long>( totalReferences ) + referenceCount > RENDERER_CLUSTER_DECAL_MAX_REFERENCES ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_REFERENCE_CAPACITY, sourceIndex, gridIndex );
			return false;
		}
		record.clusterReferenceCount = static_cast<int>( referenceCount );
		record.hash = R_ModernClusteredLighting_DecalSourceHash( source );
		const int appendedRecordIdx = candidate.records.Append( record );
		decalCmdHash.Add( cmdHashKey, appendedRecordIdx );
		decalSurfHash.Add( surfHashKey, appendedRecordIdx );
		totalReferences += record.clusterReferenceCount;

		if ( view.recordCount == 0 ) {
			view.firstCommandOrder = source.commandOrder;
			candidate.viewCount++;
		}
		view.lastCommandOrder = source.commandOrder;
		view.recordCount++;
		view.clusterReferences += record.clusterReferenceCount;
		R_ModernClusteredLighting_DecalHashU64( view.sourceOrderHash, record.hash );
	}

	candidate.clusters.SetNum( rg_clusteredLightingFrame.clusterCount, false );
	if ( candidate.clusters.Num() > 0 ) {
		memset( candidate.clusters.Ptr(), 0, sizeof( modernClusterDecalClusterRecord_t ) * candidate.clusters.Num() );
	}
	for ( int recordIndex = 0; recordIndex < candidate.records.Num(); ++recordIndex ) {
		const modernClusterDecalRecord_t &record = candidate.records[recordIndex];
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[record.gridIndex];
		for ( int z = record.sliceMinZ; z <= record.sliceMaxZ; ++z ) {
			for ( int y = record.tileMinY; y <= record.tileMaxY; ++y ) {
				for ( int x = record.tileMinX; x <= record.tileMaxX; ++x ) {
					const int clusterIndex = R_ModernClusteredLighting_ClusterIndex( grid, x, y, z );
					if ( clusterIndex < 0 || clusterIndex >= candidate.clusters.Num() ) {
						R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_INTERNAL, recordIndex, record.gridIndex );
						return false;
					}
					candidate.clusters[clusterIndex].referenceCount++;
				}
			}
		}
	}

	int referenceOffset = 0;
	for ( int clusterIndex = 0; clusterIndex < candidate.clusters.Num(); ++clusterIndex ) {
		modernClusterDecalClusterRecord_t &cluster = candidate.clusters[clusterIndex];
		cluster.firstReference = referenceOffset;
		referenceOffset += cluster.referenceCount;
		if ( referenceOffset > RENDERER_CLUSTER_DECAL_MAX_REFERENCES ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_REFERENCE_CAPACITY, -1, -1 );
			return false;
		}
	}
	if ( referenceOffset != totalReferences ) {
		R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_INTERNAL, -1, -1 );
		return false;
	}
	candidate.clusterReferences.SetNum( referenceOffset, false );
	for ( int recordIndex = 0; recordIndex < candidate.records.Num(); ++recordIndex ) {
		const modernClusterDecalRecord_t &record = candidate.records[recordIndex];
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[record.gridIndex];
		for ( int z = record.sliceMinZ; z <= record.sliceMaxZ; ++z ) {
			for ( int y = record.tileMinY; y <= record.tileMaxY; ++y ) {
				for ( int x = record.tileMinX; x <= record.tileMaxX; ++x ) {
					const int clusterIndex = R_ModernClusteredLighting_ClusterIndex( grid, x, y, z );
					modernClusterDecalClusterRecord_t &cluster = candidate.clusters[clusterIndex];
					const int destination = cluster.firstReference + cluster.writeCount;
					if ( cluster.writeCount >= cluster.referenceCount
							|| destination < 0 || destination >= candidate.clusterReferences.Num() ) {
						R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_INTERNAL, recordIndex, record.gridIndex );
						return false;
					}
					candidate.clusterReferences[destination] = recordIndex;
					cluster.writeCount++;
				}
			}
		}
	}
	for ( int clusterIndex = 0; clusterIndex < candidate.clusters.Num(); ++clusterIndex ) {
		if ( candidate.clusters[clusterIndex].writeCount != candidate.clusters[clusterIndex].referenceCount ) {
			R_ModernClusteredLighting_SetDecalReject( reject, RENDERER_CLUSTER_DECAL_REJECT_INTERNAL, -1, -1 );
			return false;
		}
	}

	candidate.sourceOrderHash = MODERN_CLUSTER_DECAL_HASH_OFFSET;
	R_ModernClusteredLighting_DecalHashU32( candidate.sourceOrderHash, generation );
	for ( int viewIndex = 0; viewIndex < candidate.views.Num(); ++viewIndex ) {
		modernClusterDecalViewRecord_t &view = candidate.views[viewIndex];
		if ( view.recordCount <= 0 ) {
			continue;
		}
		R_ModernClusteredLighting_DecalHashInt( view.sourceOrderHash, view.recordCount );
		R_ModernClusteredLighting_DecalHashInt( view.sourceOrderHash, view.firstCommandOrder );
		R_ModernClusteredLighting_DecalHashInt( view.sourceOrderHash, view.lastCommandOrder );
		R_ModernClusteredLighting_DecalHashInt( candidate.sourceOrderHash, viewIndex );
		R_ModernClusteredLighting_DecalHashU64( candidate.sourceOrderHash, view.sourceOrderHash );
	}
	candidate.valid = true;
	return true;
}

const char *R_ModernClusteredLighting_DecalRejectName( rendererClusteredDecalReject_t reject ) {
	switch ( reject ) {
	case RENDERER_CLUSTER_DECAL_REJECT_NONE: return "none";
	case RENDERER_CLUSTER_DECAL_REJECT_NOT_PREPARED: return "not-prepared";
	case RENDERER_CLUSTER_DECAL_REJECT_INVALID_ARGUMENT: return "invalid-argument";
	case RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE: return "resource-unavailable";
	case RENDERER_CLUSTER_DECAL_REJECT_RECORD_CAPACITY: return "record-capacity";
	case RENDERER_CLUSTER_DECAL_REJECT_REFERENCE_CAPACITY: return "reference-capacity";
	case RENDERER_CLUSTER_DECAL_REJECT_STALE_GENERATION: return "stale-generation";
	case RENDERER_CLUSTER_DECAL_REJECT_STALE_IDENTITY: return "stale-identity";
	case RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_RECT: return "malformed-rect";
	case RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_DEPTH: return "malformed-depth";
	case RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_ORDER: return "malformed-order";
	case RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE: return "view-incomplete";
	case RENDERER_CLUSTER_DECAL_REJECT_ORDER_MISMATCH: return "order-mismatch";
	case RENDERER_CLUSTER_DECAL_REJECT_HASH_MISMATCH: return "hash-mismatch";
	case RENDERER_CLUSTER_DECAL_REJECT_INTERNAL: return "internal";
	default: return "unknown";
	}
}

static bool R_ModernClusteredLighting_RejectDecals( rendererClusteredDecalReject_t reason,
		int sourceIndex, int viewIndex, bool seal, int submittedRecords, unsigned int generation ) {
	R_ModernClusteredLighting_ClearDecalStorage( rg_clusteredDecalFrame );
	memset( &rg_clusteredDecalStats, 0, sizeof( rg_clusteredDecalStats ) );
	rg_clusteredDecalStats.generation = generation;
	rg_clusteredDecalStats.submittedRecords = Max( 0, submittedRecords );
	rg_clusteredDecalStats.recordCapacity = RENDERER_CLUSTER_DECAL_MAX_RECORDS;
	rg_clusteredDecalStats.referenceCapacity = RENDERER_CLUSTER_DECAL_MAX_REFERENCES;
	rg_clusteredDecalStats.prepareRejects = seal ? 0 : 1;
	rg_clusteredDecalStats.sealRejects = seal ? 1 : 0;
	rg_clusteredDecalStats.lastReject = reason;
	rg_clusteredDecalStats.lastRejectSource = sourceIndex;
	rg_clusteredDecalStats.lastRejectView = viewIndex;
	idStr::snPrintf( rg_clusteredDecalStats.status, sizeof( rg_clusteredDecalStats.status ),
		"%s-rejected:%s", seal ? "seal" : "prepare", R_ModernClusteredLighting_DecalRejectName( reason ) );
	return false;
}

bool R_ModernClusteredLighting_RejectDecalsForFrame( rendererClusteredDecalReject_t reason,
		int sourceIndex, int submittedRecords, unsigned int generation ) {
	if ( reason == RENDERER_CLUSTER_DECAL_REJECT_NONE ) {
		reason = RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE;
	}
	return R_ModernClusteredLighting_RejectDecals(
		reason, sourceIndex, -1, false, submittedRecords, generation );
}

bool R_ModernClusteredLighting_PrepareDecals( const rendererClusteredDecalSource_t *sources,
		int sourceCount, unsigned int generation ) {
	R_ModernClusteredLighting_ResetDecalTransaction();
	modernClusterDecalFrameData_t &candidate = rg_clusteredDecalPrepareScratch;
	modernClusterDecalRejectInfo_t reject;
	if ( !R_ModernClusteredLighting_BuildDecalCandidate( sources, sourceCount, generation, candidate, reject ) ) {
		return R_ModernClusteredLighting_RejectDecals( reject.reason, reject.sourceIndex,
			reject.viewIndex, false, sourceCount, generation );
	}
	rg_clusteredDecalStats.prepared = true;
	rg_clusteredDecalStats.csrReady = true;
	rg_clusteredDecalStats.generation = generation;
	rg_clusteredDecalStats.submittedRecords = sourceCount;
	rg_clusteredDecalStats.stagedRecords = candidate.records.Num();
	rg_clusteredDecalStats.viewCount = candidate.viewCount;
	rg_clusteredDecalStats.clusterCount = candidate.clusters.Num();
	rg_clusteredDecalStats.clusterReferences = candidate.clusterReferences.Num();
	rg_clusteredDecalStats.sourceOrderHash = candidate.sourceOrderHash;
	rg_clusteredDecalFrame.generation = candidate.generation;
	rg_clusteredDecalFrame.sourceOrderHash = candidate.sourceOrderHash;
	rg_clusteredDecalFrame.viewCount = candidate.viewCount;
	rg_clusteredDecalFrame.valid = candidate.valid;
	rg_clusteredDecalFrame.records.Swap( candidate.records );
	rg_clusteredDecalFrame.clusters.Swap( candidate.clusters );
	rg_clusteredDecalFrame.clusterReferences.Swap( candidate.clusterReferences );
	rg_clusteredDecalFrame.views.Swap( candidate.views );
	idStr::Copynz( rg_clusteredDecalStats.status, "prepared", sizeof( rg_clusteredDecalStats.status ) );
	return true;
}

static rendererClusteredDecalReject_t R_ModernClusteredLighting_DecalRecordMismatch(
		const modernClusterDecalRecord_t &prepared, const modernClusterDecalRecord_t &sealed ) {
	if ( prepared.source.generation != sealed.source.generation ) {
		return RENDERER_CLUSTER_DECAL_REJECT_STALE_GENERATION;
	}
	if ( prepared.source.viewDef != sealed.source.viewDef
			|| prepared.source.sourceSurface != sealed.source.sourceSurface
			|| prepared.source.materialStableId != sealed.source.materialStableId
			|| prepared.source.geometryStableId != sealed.source.geometryStableId
			|| prepared.source.instanceStableId != sealed.source.instanceStableId ) {
		return RENDERER_CLUSTER_DECAL_REJECT_STALE_IDENTITY;
	}
	if ( prepared.source.commandIndex != sealed.source.commandIndex
			|| prepared.source.commandOrder != sealed.source.commandOrder ) {
		return RENDERER_CLUSTER_DECAL_REJECT_ORDER_MISMATCH;
	}
	return RENDERER_CLUSTER_DECAL_REJECT_HASH_MISMATCH;
}

bool R_ModernClusteredLighting_SealDecals( const rendererClusteredDecalSource_t *sources,
		int sourceCount, unsigned int generation ) {
	if ( !rg_clusteredDecalStats.prepared || !rg_clusteredDecalFrame.valid ) {
		return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_NOT_PREPARED,
			-1, -1, true, sourceCount, generation );
	}
	if ( generation != rg_clusteredDecalFrame.generation ) {
		return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_STALE_GENERATION,
			-1, -1, true, sourceCount, generation );
	}

	modernClusterDecalFrameData_t &candidate = rg_clusteredDecalSealScratch;
	modernClusterDecalRejectInfo_t reject;
	if ( !R_ModernClusteredLighting_BuildDecalCandidate( sources, sourceCount, generation, candidate, reject ) ) {
		return R_ModernClusteredLighting_RejectDecals( reject.reason, reject.sourceIndex,
			reject.viewIndex, true, sourceCount, generation );
	}
	if ( candidate.records.Num() != rg_clusteredDecalFrame.records.Num()
			|| candidate.views.Num() != rg_clusteredDecalFrame.views.Num() ) {
		return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
			-1, -1, true, sourceCount, generation );
	}
	// Compare exact source identity before aggregate view hashes so stale
	// pointer/resource identity receives a useful diagnostic rather than being
	// collapsed into a generic hash mismatch.
	for ( int recordIndex = 0; recordIndex < candidate.records.Num(); ++recordIndex ) {
		const modernClusterDecalRecord_t &prepared = rg_clusteredDecalFrame.records[recordIndex];
		const modernClusterDecalRecord_t &sealed = candidate.records[recordIndex];
		if ( !R_ModernClusteredLighting_DecalSourceIdentityEqual( prepared.source, sealed.source )
				|| prepared.gridIndex != sealed.gridIndex || prepared.hash != sealed.hash ) {
			return R_ModernClusteredLighting_RejectDecals(
				R_ModernClusteredLighting_DecalRecordMismatch( prepared, sealed ),
				recordIndex, prepared.gridIndex, true, sourceCount, generation );
		}
	}
	for ( int viewIndex = 0; viewIndex < candidate.views.Num(); ++viewIndex ) {
		const modernClusterDecalViewRecord_t &prepared = rg_clusteredDecalFrame.views[viewIndex];
		const modernClusterDecalViewRecord_t &sealed = candidate.views[viewIndex];
		if ( prepared.viewDef != sealed.viewDef || prepared.gridIndex != sealed.gridIndex
				|| prepared.gridHash != sealed.gridHash ) {
			return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_STALE_IDENTITY,
				-1, viewIndex, true, sourceCount, generation );
		}
		if ( prepared.recordCount != sealed.recordCount ) {
			return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
				-1, viewIndex, true, sourceCount, generation );
		}
		if ( prepared.firstCommandOrder != sealed.firstCommandOrder
				|| prepared.lastCommandOrder != sealed.lastCommandOrder ) {
			return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_ORDER_MISMATCH,
				-1, viewIndex, true, sourceCount, generation );
		}
		if ( prepared.sourceOrderHash != sealed.sourceOrderHash
				|| prepared.clusterReferences != sealed.clusterReferences ) {
			return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_HASH_MISMATCH,
				-1, viewIndex, true, sourceCount, generation );
		}
	}
	if ( candidate.clusters.Num() != rg_clusteredDecalFrame.clusters.Num()
			|| candidate.clusterReferences.Num() != rg_clusteredDecalFrame.clusterReferences.Num()
			|| candidate.sourceOrderHash != rg_clusteredDecalFrame.sourceOrderHash ) {
		return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_HASH_MISMATCH,
			-1, -1, true, sourceCount, generation );
	}
	for ( int clusterIndex = 0; clusterIndex < candidate.clusters.Num(); ++clusterIndex ) {
		const modernClusterDecalClusterRecord_t &prepared = rg_clusteredDecalFrame.clusters[clusterIndex];
		const modernClusterDecalClusterRecord_t &sealed = candidate.clusters[clusterIndex];
		if ( prepared.firstReference != sealed.firstReference
				|| prepared.referenceCount != sealed.referenceCount
				|| prepared.writeCount != sealed.writeCount ) {
			return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_HASH_MISMATCH,
				-1, -1, true, sourceCount, generation );
		}
	}
	for ( int referenceIndex = 0; referenceIndex < candidate.clusterReferences.Num(); ++referenceIndex ) {
		if ( candidate.clusterReferences[referenceIndex] != rg_clusteredDecalFrame.clusterReferences[referenceIndex] ) {
			return R_ModernClusteredLighting_RejectDecals( RENDERER_CLUSTER_DECAL_REJECT_HASH_MISMATCH,
				-1, -1, true, sourceCount, generation );
		}
	}

	int ownedViews = 0;
	for ( int viewIndex = 0; viewIndex < rg_clusteredDecalFrame.views.Num(); ++viewIndex ) {
		modernClusterDecalViewRecord_t &view = rg_clusteredDecalFrame.views[viewIndex];
		view.owned = view.recordCount > 0;
		if ( view.owned ) {
			ownedViews++;
		}
	}
	rg_clusteredDecalFrame.surfaceHash.Clear();
	rg_clusteredDecalFrame.commandHash.Clear();
	for ( int recordIndex = 0; recordIndex < rg_clusteredDecalFrame.records.Num(); ++recordIndex ) {
		const modernClusterDecalRecord_t &record = rg_clusteredDecalFrame.records[recordIndex];
		if ( record.source.sourceSurface != NULL ) {
			rg_clusteredDecalFrame.surfaceHash.Add(
				R_ModernClusteredLighting_DecalSurfaceKey( record.gridIndex, record.source.sourceSurface ),
				recordIndex );
		}
		if ( record.source.commandIndex >= 0 ) {
			rg_clusteredDecalFrame.commandHash.Add(
				R_ModernClusteredLighting_DecalCommandKey( record.gridIndex, record.source.commandIndex ),
				recordIndex );
		}
	}
	rg_clusteredDecalStats.sealed = true;
	rg_clusteredDecalStats.ownershipReady = true;
	rg_clusteredDecalStats.publishedRecords = rg_clusteredDecalFrame.records.Num();
	rg_clusteredDecalStats.ownedViews = ownedViews;
	idStr::Copynz( rg_clusteredDecalStats.status, "sealed", sizeof( rg_clusteredDecalStats.status ) );
	return true;
}

const rendererClusteredDecalStats_t &R_ModernClusteredLighting_DecalStats( void ) {
	return rg_clusteredDecalStats;
}

bool R_ModernClusteredLighting_DecalViewStats( const viewDef_t *viewDef,
		rendererClusteredDecalViewStats_t &stats ) {
	memset( &stats, 0, sizeof( stats ) );
	stats.viewDef = viewDef;
	stats.firstCommandOrder = -1;
	stats.lastCommandOrder = -1;
	if ( !rg_clusteredDecalStats.prepared || !rg_clusteredDecalFrame.valid || viewDef == NULL ) {
		return false;
	}
	for ( int viewIndex = 0; viewIndex < rg_clusteredDecalFrame.views.Num(); ++viewIndex ) {
		const modernClusterDecalViewRecord_t &view = rg_clusteredDecalFrame.views[viewIndex];
		if ( view.viewDef != viewDef ) {
			continue;
		}
		stats.prepared = true;
		stats.owned = rg_clusteredDecalStats.ownershipReady && view.owned;
		stats.recordCount = view.recordCount;
		stats.firstCommandOrder = view.firstCommandOrder;
		stats.lastCommandOrder = view.lastCommandOrder;
		stats.clusterReferences = view.clusterReferences;
		stats.sourceOrderHash = view.sourceOrderHash;
		return true;
	}
	return false;
}

bool R_ModernClusteredLighting_DecalOwnsSurface( const viewDef_t *viewDef, const void *sourceSurface ) {
	if ( !r_rendererModernQuality.GetBool()
			|| !r_rendererClusteredDecals.GetBool()
			|| r_skipDecals.GetBool()
			|| r_showOverDraw.GetInteger() != 0
			|| r_rendererSharedWorldAmbient.GetBool()
			|| !rg_clusteredDecalStats.ownershipReady
			|| rg_clusteredDecalStats.generation != R_ModernClusteredLighting_CurrentDecalGeneration()
			|| viewDef == NULL || sourceSurface == NULL ) {
		return false;
	}
	const int viewIndex = R_ModernClusteredLighting_ExactGridIndexForView( viewDef );
	if ( viewIndex < 0 || viewIndex >= rg_clusteredDecalFrame.views.Num()
			|| !rg_clusteredDecalFrame.views[viewIndex].owned ) {
		return false;
	}
	const int key = R_ModernClusteredLighting_DecalSurfaceKey( viewIndex, sourceSurface );
	for ( int recordIndex = rg_clusteredDecalFrame.surfaceHash.First( key ); recordIndex != -1;
			recordIndex = rg_clusteredDecalFrame.surfaceHash.Next( recordIndex ) ) {
		if ( recordIndex < 0 || recordIndex >= rg_clusteredDecalFrame.records.Num() ) {
			continue;
		}
		const modernClusterDecalRecord_t &record = rg_clusteredDecalFrame.records[recordIndex];
		if ( record.gridIndex == viewIndex && record.source.sourceSurface == sourceSurface ) {
			return true;
		}
	}
	return false;
}

bool R_ModernClusteredLighting_DecalOwnsCommand( const viewDef_t *viewDef, int commandIndex ) {
	if ( !r_rendererModernQuality.GetBool()
			|| !r_rendererClusteredDecals.GetBool()
			|| r_skipDecals.GetBool()
			|| r_showOverDraw.GetInteger() != 0
			|| r_rendererSharedWorldAmbient.GetBool()
			|| !rg_clusteredDecalStats.ownershipReady
			|| rg_clusteredDecalStats.generation != R_ModernClusteredLighting_CurrentDecalGeneration()
			|| viewDef == NULL || commandIndex < 0 ) {
		return false;
	}
	const int viewIndex = R_ModernClusteredLighting_ExactGridIndexForView( viewDef );
	if ( viewIndex < 0 || viewIndex >= rg_clusteredDecalFrame.views.Num()
			|| !rg_clusteredDecalFrame.views[viewIndex].owned ) {
		return false;
	}
	const int key = R_ModernClusteredLighting_DecalCommandKey( viewIndex, commandIndex );
	for ( int recordIndex = rg_clusteredDecalFrame.commandHash.First( key ); recordIndex != -1;
			recordIndex = rg_clusteredDecalFrame.commandHash.Next( recordIndex ) ) {
		if ( recordIndex < 0 || recordIndex >= rg_clusteredDecalFrame.records.Num() ) {
			continue;
		}
		const modernClusterDecalRecord_t &record = rg_clusteredDecalFrame.records[recordIndex];
		if ( record.gridIndex == viewIndex && record.source.commandIndex == commandIndex ) {
			return true;
		}
	}
	return false;
}

int R_ModernClusteredLighting_DecalSealedCommandForSurface( const viewDef_t *viewDef,
		const void *sourceSurface, bool &duplicate ) {
	duplicate = false;
	if ( !R_ModernClusteredLighting_DecalOwnsSurface( viewDef, sourceSurface ) ) {
		return -1;
	}
	const int viewIndex = R_ModernClusteredLighting_ExactGridIndexForView( viewDef );
	int commandIndex = -1;
	const int key = R_ModernClusteredLighting_DecalSurfaceKey( viewIndex, sourceSurface );
	for ( int recordIndex = rg_clusteredDecalFrame.surfaceHash.First( key ); recordIndex != -1;
			recordIndex = rg_clusteredDecalFrame.surfaceHash.Next( recordIndex ) ) {
		if ( recordIndex < 0 || recordIndex >= rg_clusteredDecalFrame.records.Num() ) {
			continue;
		}
		const modernClusterDecalRecord_t &record = rg_clusteredDecalFrame.records[recordIndex];
		if ( record.gridIndex != viewIndex || record.source.sourceSurface != sourceSurface ) {
			continue;
		}
		if ( commandIndex >= 0 ) {
			duplicate = true;
			return -1;
		}
		commandIndex = record.source.commandIndex;
	}
	return commandIndex;
}

static void R_ModernClusteredLighting_CountClusterReference( modernClusterRecord_t &cluster, rendererClusteredLightingStats_t &stats ) {
	cluster.lightCount++;
	stats.lightReferences++;
	stats.maxLightsInCluster = Max( stats.maxLightsInCluster, cluster.lightCount );
}

static void R_ModernClusteredLighting_FillClusterReference( modernClusterRecord_t &cluster, int lightIndex ) {
	if ( cluster.firstLightIndex < 0 || cluster.writeLightCount >= cluster.uploadedLightCount ) {
		return;
	}
	const int dstIndex = cluster.firstLightIndex + cluster.writeLightCount;
	if ( dstIndex < 0 || dstIndex >= rg_clusteredLightingFrame.clusterLightIndices.Num() ) {
		return;
	}
	rg_clusteredLightingFrame.clusterLightIndices[dstIndex] = static_cast<GLuint>( lightIndex );
	cluster.writeLightCount++;
}

static void R_ModernClusteredLighting_BinLight( const modernClusterGridRecord_t &grid, int lightIndex, modernClusterLightRecord_t &light, rendererClusteredLightingStats_t &stats, bool fillReferences ) {
	int tileMinX, tileMaxX, tileMinY, tileMaxY, sliceMinZ, sliceMaxZ;
	if ( fillReferences ) {
		// The counting pass (which always runs first on this CPU path) already
		// derived these bounds from the same immutable grid/light inputs.
		tileMinX = light.binTileMinX;
		tileMaxX = light.binTileMaxX;
		tileMinY = light.binTileMinY;
		tileMaxY = light.binTileMaxY;
		sliceMinZ = light.binSliceMinZ;
		sliceMaxZ = light.binSliceMaxZ;
	} else {
		tileMinX = idMath::ClampInt( 0, grid.tileCountX - 1, ( light.scissor.x1 * grid.tileCountX ) / Max( 1, grid.width ) );
		tileMaxX = idMath::ClampInt( 0, grid.tileCountX - 1, ( light.scissor.x2 * grid.tileCountX ) / Max( 1, grid.width ) );
		tileMinY = idMath::ClampInt( 0, grid.tileCountY - 1, ( light.scissor.y1 * grid.tileCountY ) / Max( 1, grid.height ) );
		tileMaxY = idMath::ClampInt( 0, grid.tileCountY - 1, ( light.scissor.y2 * grid.tileCountY ) / Max( 1, grid.height ) );
		sliceMinZ = light.fullDepthRange ? 0 : R_ModernClusteredLighting_DepthSliceForZ( grid, light.depthMin );
		sliceMaxZ = light.fullDepthRange ? grid.sliceCountZ - 1 : R_ModernClusteredLighting_DepthSliceForZ( grid, light.depthMax );
		light.binTileMinX = tileMinX;
		light.binTileMaxX = tileMaxX;
		light.binTileMinY = tileMinY;
		light.binTileMaxY = tileMaxY;
		light.binSliceMinZ = sliceMinZ;
		light.binSliceMaxZ = sliceMaxZ;
	}

	for ( int z = sliceMinZ; z <= sliceMaxZ; ++z ) {
		for ( int y = tileMinY; y <= tileMaxY; ++y ) {
			for ( int x = tileMinX; x <= tileMaxX; ++x ) {
				const int clusterIndex = R_ModernClusteredLighting_ClusterIndex( grid, x, y, z );
				if ( clusterIndex >= 0 && clusterIndex < rg_clusteredLightingFrame.clusterCount ) {
					if ( fillReferences ) {
						R_ModernClusteredLighting_FillClusterReference( rg_clusteredLightingFrame.clusters[clusterIndex], lightIndex );
					} else {
						R_ModernClusteredLighting_CountClusterReference( rg_clusteredLightingFrame.clusters[clusterIndex], stats );
					}
				}
			}
		}
	}
}

static unsigned int R_ModernClusteredLighting_ImageHandle( const idImage *image ) {
	if ( image == NULL || !image->IsLoaded() ) {
		return 0;
	}
	return const_cast<idImage *>( image )->GetDeviceHandle();
}

static const idImage *R_ModernClusteredLighting_FirstStageImage( const viewLight_t *vLight ) {
	const idMaterial *material = R_ModernClusteredLighting_LightShader( vLight );
	if ( material == NULL ) {
		return NULL;
	}
	const float *lightRegs = vLight != NULL ? vLight->shaderRegisters : NULL;
	const idImage *fallbackImage = NULL;
	const int stageCount = material->GetNumStages();
	for ( int stageIndex = 0; stageIndex < stageCount; ++stageIndex ) {
		const shaderStage_t *stage = material->GetStage( stageIndex );
		if ( stage == NULL || stage->texture.image == NULL ) {
			continue;
		}
		if ( fallbackImage == NULL ) {
			fallbackImage = stage->texture.image;
		}
		if ( lightRegs == NULL || lightRegs[ stage->conditionRegister ] != 0.0f ) {
			return stage->texture.image;
		}
	}
	return fallbackImage;
}

static const idImage *R_ModernClusteredLighting_ProjectionImageForStage( const viewLight_t *vLight, const shaderStage_t *lightStage ) {
	if ( lightStage != NULL && lightStage->texture.image != NULL ) {
		return lightStage->texture.image;
	}
	return R_ModernClusteredLighting_FirstStageImage( vLight );
}

static void R_ModernClusteredLighting_BakeTextureMatrixIntoTexgen( idPlane lightProject[3], const float textureMatrix[16] ) {
	float genMatrix[16];
	float final[16];

	genMatrix[0] = lightProject[0][0];
	genMatrix[4] = lightProject[0][1];
	genMatrix[8] = lightProject[0][2];
	genMatrix[12] = lightProject[0][3];

	genMatrix[1] = lightProject[1][0];
	genMatrix[5] = lightProject[1][1];
	genMatrix[9] = lightProject[1][2];
	genMatrix[13] = lightProject[1][3];

	genMatrix[2] = 0.0f;
	genMatrix[6] = 0.0f;
	genMatrix[10] = 0.0f;
	genMatrix[14] = 0.0f;

	genMatrix[3] = lightProject[2][0];
	genMatrix[7] = lightProject[2][1];
	genMatrix[11] = lightProject[2][2];
	genMatrix[15] = lightProject[2][3];

	myGlMultMatrix( genMatrix, textureMatrix, final );

	lightProject[0][0] = final[0];
	lightProject[0][1] = final[4];
	lightProject[0][2] = final[8];
	lightProject[0][3] = final[12];

	lightProject[1][0] = final[1];
	lightProject[1][1] = final[5];
	lightProject[1][2] = final[9];
	lightProject[1][3] = final[13];

	lightProject[2][0] = final[3];
	lightProject[2][1] = final[7];
	lightProject[2][2] = final[11];
	lightProject[2][3] = final[15];
}

static void R_ModernClusteredLighting_LightProjectionForStage( const viewLight_t *vLight, const shaderStage_t *lightStage, idPlane lightProject[3] ) {
	lightProject[0].Zero();
	lightProject[1].Zero();
	lightProject[2].Zero();
	if ( vLight == NULL ) {
		return;
	}

	lightProject[0] = vLight->lightProject[0];
	lightProject[1] = vLight->lightProject[1];
	lightProject[2] = vLight->lightProject[2];
	if ( lightStage == NULL || !lightStage->texture.hasMatrix || vLight->shaderRegisters == NULL ) {
		return;
	}

	float lightTextureMatrix[16];
	RB_GetShaderTextureMatrix( vLight->shaderRegisters, &lightStage->texture, lightTextureMatrix );
	R_ModernClusteredLighting_BakeTextureMatrixIntoTexgen( lightProject, lightTextureMatrix );
}

static void R_ModernClusteredLighting_ViewPlaneForLightProject( const viewDef_t *viewDef, const idPlane &worldPlane, float out[4] ) {
	if ( viewDef == NULL ) {
		out[0] = worldPlane[0];
		out[1] = worldPlane[1];
		out[2] = worldPlane[2];
		out[3] = worldPlane[3];
		return;
	}
	const idVec3 &normal = worldPlane.Normal();
	out[0] = normal * viewDef->renderView.viewaxis[1];
	out[1] = normal * viewDef->renderView.viewaxis[2];
	out[2] = normal * viewDef->renderView.viewaxis[0];
	out[3] = worldPlane.Distance( viewDef->renderView.vieworg );
}

static void R_ModernClusteredLighting_CopyPlane( const float src[4], idPlane &dst ) {
	dst[0] = src[0];
	dst[1] = src[1];
	dst[2] = src[2];
	dst[3] = src[3];
}

static void R_ModernClusteredLighting_FillDescriptor( modernClusterLightRecord_t &record, const modernClusterGridRecord_t &grid, const viewLight_t *vLight, const shaderStage_t *lightStage ) {
	rendererModernLightDescriptor_t &descriptor = record.descriptor;
	memset( &descriptor, 0, sizeof( descriptor ) );
	descriptor.type = record.type;
	descriptor.descriptorIndex = rg_clusteredLightingFrame.lightCount;
	descriptor.sceneIndex = record.sceneIndex;
	descriptor.lightDefIndex = record.lightDefIndex;
	descriptor.areaNum = record.areaNum;
	descriptor.flags = record.flags;
	descriptor.shadowDescriptorIndex = record.shadowDescriptorIndex;
	descriptor.shadowPolicy = record.shadowPolicy;
	descriptor.shadowFallbackReason = record.shadowFallbackReason;
	descriptor.portalVisible = true;
	descriptor.fullDepthRange = record.fullDepthRange;
	descriptor.worldOrigin[0] = record.worldOrigin.x;
	descriptor.worldOrigin[1] = record.worldOrigin.y;
	descriptor.worldOrigin[2] = record.worldOrigin.z;
	descriptor.worldOrigin[3] = 1.0f;
	descriptor.viewOriginRadius[0] = record.cameraOrigin.x;
	descriptor.viewOriginRadius[1] = record.cameraOrigin.y;
	descriptor.viewOriginRadius[2] = record.cameraOrigin.z;
	descriptor.viewOriginRadius[3] = record.radius;
	descriptor.color[0] = record.color.x;
	descriptor.color[1] = record.color.y;
	descriptor.color[2] = record.color.z;
	descriptor.color[3] = ( lightStage != NULL && vLight != NULL && vLight->shaderRegisters != NULL ) ? Max( 0.0f, vLight->shaderRegisters[ lightStage->color.registers[3] ] ) : 1.0f;
	descriptor.scissorDepth[0] = static_cast<float>( record.scissor.x1 );
	descriptor.scissorDepth[1] = static_cast<float>( record.scissor.y1 );
	descriptor.scissorDepth[2] = static_cast<float>( record.scissor.x2 );
	descriptor.scissorDepth[3] = static_cast<float>( record.scissor.y2 );
	descriptor.depthRange[0] = record.depthMin;
	descriptor.depthRange[1] = record.depthMax;
	descriptor.depthRange[2] = grid.nearZ;
	descriptor.depthRange[3] = grid.farZ;
	// The shader dots this against a cluster-space position. Radius/bias
	// metadata is not a plane: using it here extinguished one side of a view.
	// Quake 4's four-plane order is S, T, Q, falloff.
	R_ModernClusteredLighting_ViewPlaneForLightProject( grid.viewDef, vLight->lightProject[3], descriptor.falloff );
	R_ModernClusteredLighting_CopyPlane( descriptor.falloff, record.viewLightProject[3] );
	idPlane stageLightProject[3];
	R_ModernClusteredLighting_LightProjectionForStage( vLight, lightStage, stageLightProject );
	R_ModernClusteredLighting_ViewPlaneForLightProject( grid.viewDef, stageLightProject[0], descriptor.projectS );
	R_ModernClusteredLighting_ViewPlaneForLightProject( grid.viewDef, stageLightProject[1], descriptor.projectT );
	R_ModernClusteredLighting_ViewPlaneForLightProject( grid.viewDef, stageLightProject[2], descriptor.projectQ );
	R_ModernClusteredLighting_CopyPlane( descriptor.projectS, record.viewLightProject[0] );
	R_ModernClusteredLighting_CopyPlane( descriptor.projectT, record.viewLightProject[1] );
	R_ModernClusteredLighting_CopyPlane( descriptor.projectQ, record.viewLightProject[2] );

	const idMaterial *lightShader = R_ModernClusteredLighting_LightShader( vLight );
	const idImage *projectionImage = R_ModernClusteredLighting_ProjectionImageForStage( vLight, lightStage );
	const idImage *falloffImage = vLight->falloffImage != NULL ? vLight->falloffImage : ( lightShader != NULL ? lightShader->LightFalloffImage() : NULL );
	descriptor.projectionImageHandle = R_ModernClusteredLighting_ImageHandle( projectionImage );
	descriptor.falloffImageHandle = R_ModernClusteredLighting_ImageHandle( falloffImage );
	descriptor.cubeImageHandle = vLight->pointLight ? descriptor.projectionImageHandle : 0;
	descriptor.projectionFilter = projectionImage != NULL ? projectionImage->GetFilter() : TF_DEFAULT;
	descriptor.projectionRepeat = projectionImage != NULL ? projectionImage->GetRepeat() : TR_CLAMP;
	descriptor.falloffFilter = falloffImage != NULL ? falloffImage->GetFilter() : TF_DEFAULT;
	descriptor.falloffRepeat = falloffImage != NULL ? falloffImage->GetRepeat() : TR_CLAMP;

	// Pack this light's own falloff and projection images into the shared atlas
	// so the clustered shader can sample them per record instead of needing a
	// texture pair bound per light. Both must land, or the light is not
	// shadeable from the atlas and stays on the ARB2 bridge.
	const modernLightAtlasReject_t falloffReject =
		R_ModernLightImageAtlas_Acquire( falloffImage, descriptor.falloffAtlasRect );
	const modernLightAtlasReject_t projectionReject =
		R_ModernLightImageAtlas_Acquire( projectionImage, descriptor.projectionAtlasRect );
	descriptor.atlasReady =
		falloffReject == MODERN_LIGHT_ATLAS_REJECT_NONE &&
		projectionReject == MODERN_LIGHT_ATLAS_REJECT_NONE;

	idStr::Copynz( descriptor.debugName, record.debugName, sizeof( descriptor.debugName ) );
}

static bool R_ModernClusteredLighting_AppendLightRecord( modernClusterGridRecord_t &grid, const viewLight_t *vLight, const idScreenRect &scissor,
		rendererModernLightType_t type, const shaderStage_t *lightStage, int stageIndex, const idVec3 &lightColor, rendererClusteredLightingStats_t &stats ) {
	if ( rg_clusteredLightingFrame.lightCount >= rg_clusteredLightingFrame.lightCapacity ) {
		stats.overflow = true;
		stats.overflowLights++;
		return false;
	}

	rg_clusteredLightingFrame.lights.SetNum( rg_clusteredLightingFrame.lightCount + 1, false );
	modernClusterLightRecord_t &record = rg_clusteredLightingFrame.lights[rg_clusteredLightingFrame.lightCount];
	memset( &record, 0, sizeof( record ) );
	record.type = type;
	record.sceneIndex = grid.sceneIndex;
	record.lightDefIndex = vLight->lightDef != NULL ? vLight->lightDef->index : -1;
	record.areaNum = vLight->lightDef != NULL ? vLight->lightDef->areaNum : -1;
	record.worldOrigin = vLight->globalLightOrigin;
	record.color = lightColor;
	record.radius = R_ModernClusteredLighting_LightRadius( vLight );
	record.scissor = scissor;
	// Scissor is an optimization, not part of the authored light function.
	// Match native interactions when it is disabled (including tiled captures).
	// The descriptor and CPU/compute bins must agree, otherwise the shader
	// still clips light even though the native path no longer does.
	if ( !r_useScissor.GetBool() ) {
		record.scissor.x1 = record.scissor.y1 = 0;
		record.scissor.x2 = static_cast<short>( grid.width - 1 );
		record.scissor.y2 = static_cast<short>( grid.height - 1 );
	}
	R_ModernClusteredLighting_CameraPoint( grid.viewDef, record.worldOrigin, record.cameraOrigin );
	record.fullDepthRange = type == RENDERER_MODERN_LIGHT_FOG || type == RENDERER_MODERN_LIGHT_AMBIENT || type == RENDERER_MODERN_LIGHT_BLEND || type == RENDERER_MODERN_LIGHT_SPECIAL;
	// cull on the raw extent only when the light is entirely behind the near plane; lights beyond
	// farZ must clamp into the last depth slice instead of being dropped from the clustered list
	if ( !record.fullDepthRange && record.cameraOrigin.z + record.radius < grid.nearZ ) {
		stats.culledLights++;
		return false;
	}
	record.depthMin = record.fullDepthRange ? grid.nearZ : idMath::ClampFloat( grid.nearZ, grid.farZ, record.cameraOrigin.z - record.radius );
	record.depthMax = record.fullDepthRange ? grid.farZ : idMath::ClampFloat( grid.nearZ, grid.farZ, record.cameraOrigin.z + record.radius );
	record.falloffScale = record.radius > 1.0f ? 1.0f / record.radius : 1.0f;
	record.falloffBias = 0.0f;
	record.flags =
		( vLight->viewInsideLight ? MODERN_CLUSTER_LIGHT_FLAG_VIEW_INSIDE : 0 ) |
		( vLight->viewSeesGlobalLightOrigin ? MODERN_CLUSTER_LIGHT_FLAG_GLOBAL_ORIGIN_VISIBLE : 0 ) |
		( vLight->parallel ? MODERN_CLUSTER_LIGHT_FLAG_PARALLEL : 0 ) |
		( record.fullDepthRange ? MODERN_CLUSTER_LIGHT_FLAG_FULL_DEPTH : 0 ) |
		( type == RENDERER_MODERN_LIGHT_BLEND ? MODERN_CLUSTER_LIGHT_FLAG_BLEND : 0 );
	R_ModernClusteredLighting_ApplyShadowDescriptor( record, vLight, stats );
	if ( r_rendererMetrics.GetInteger() >= 2 || r_rendererClusterDebug.GetInteger() > 0 ) {
		const idMaterial *lightShader = R_ModernClusteredLighting_LightShader( vLight );
		const char *shaderName = lightShader != NULL ? lightShader->GetName() : "<light>";
		if ( stageIndex >= 0 ) {
			if ( !R_ModernClusteredLighting_FormatDebugString( record.debugName, sizeof( record.debugName ), "%s:%d:s%d:%s", R_ModernClusteredLighting_TypeName( record.type ), record.lightDefIndex, stageIndex, shaderName != NULL ? shaderName : "<null>" ) ) {
				R_ModernClusteredLighting_RecordDebugStringTruncation( stats, "cluster stage light debugName" );
			}
		} else if ( !R_ModernClusteredLighting_FormatDebugString( record.debugName, sizeof( record.debugName ), "%s:%d:%s", R_ModernClusteredLighting_TypeName( record.type ), record.lightDefIndex, shaderName != NULL ? shaderName : "<null>" ) ) {
			R_ModernClusteredLighting_RecordDebugStringTruncation( stats, "cluster light debugName" );
		}
	} else if ( r_shadowMapReport.GetInteger() >= 2 ) {
		// The only consumer of debugName outside the metrics/clusterDebug overlays
		// is the shadow-map join report (also gated on r_shadowMapReport >= 2), and
		// it substitutes "<unnamed>" for an empty name. When no diagnostic wants
		// names, skip the per-record vsnPrintf entirely; debugName stays empty from
		// the record memset.
		if ( stageIndex >= 0 ) {
			if ( !R_ModernClusteredLighting_FormatDebugString( record.debugName, sizeof( record.debugName ), "%s:%d:s%d", R_ModernClusteredLighting_TypeName( record.type ), record.lightDefIndex, stageIndex ) ) {
				R_ModernClusteredLighting_RecordDebugStringTruncation( stats, "cluster stage light shortName" );
			}
		} else if ( !R_ModernClusteredLighting_FormatDebugString( record.debugName, sizeof( record.debugName ), "%s:%d", R_ModernClusteredLighting_TypeName( record.type ), record.lightDefIndex ) ) {
			R_ModernClusteredLighting_RecordDebugStringTruncation( stats, "cluster light shortName" );
		}
	}
	R_ModernClusteredLighting_FillDescriptor( record, grid, vLight, lightStage );

	grid.lightCount++;
	stats.lightCount++;
	R_ModernClusteredLighting_CountLightType( record.type, stats );
	++rg_clusteredLightingFrame.lightCount;
	return true;
}

static bool R_ModernClusteredLighting_AddLight( modernClusterGridRecord_t &grid, const viewLight_t *vLight, rendererClusteredLightingStats_t &stats ) {
	if ( vLight == NULL ) {
		return false;
	}
	if ( R_ModernClusteredLighting_IsSpecularProbe( vLight ) ) {
		return false;
	}
	if ( !R_ModernClusteredLighting_LightAreaVisible( grid.viewDef, vLight ) ) {
		stats.culledLights++;
		return false;
	}
	idScreenRect scissor = vLight->scissorRect;
	if ( scissor.IsEmpty() ) {
		stats.clippedLights++;
		return false;
	}
	R_ModernClusteredLighting_ClampRectToView( scissor, grid.viewDef );
	if ( scissor.IsEmpty() ) {
		stats.clippedLights++;
		return false;
	}

	const rendererModernLightType_t type = R_ModernClusteredLighting_ClassifyLight( vLight );
	const idMaterial *lightShader = R_ModernClusteredLighting_LightShader( vLight );
	if ( R_ModernClusteredLighting_UsePerStageDescriptors( vLight, lightShader ) ) {
		int appendedStages = 0;
		const int stageCount = lightShader->GetNumStages();
		for ( int stageIndex = 0; stageIndex < stageCount; ++stageIndex ) {
			const shaderStage_t *lightStage = lightShader->GetStage( stageIndex );
			idVec3 stageColor;
			if ( !R_ModernClusteredLighting_StageContributionColor( lightStage, vLight->shaderRegisters, stageColor ) ) {
				continue;
			}
			if ( R_ModernClusteredLighting_AppendLightRecord( grid, vLight, scissor, type, lightStage, stageIndex, stageColor, stats ) ) {
				appendedStages++;
			}
		}
		return appendedStages > 0;
	}

	return R_ModernClusteredLighting_AppendLightRecord( grid, vLight, scissor, type, NULL, -1, R_ModernClusteredLighting_LightColor( vLight ), stats );
}

static bool R_ModernClusteredLighting_FiniteVec3( const idVec3 &value ) {
	return std::isfinite( value.x ) && std::isfinite( value.y )
		&& std::isfinite( value.z );
}

static bool R_ModernClusteredLighting_NormalizeProbeAxis( idVec3 &axis ) {
	if ( !R_ModernClusteredLighting_FiniteVec3( axis ) ) {
		return false;
	}
	const float lengthSquared = axis * axis;
	if ( !std::isfinite( lengthSquared ) || lengthSquared <= 0.000001f ) {
		return false;
	}
	axis *= 1.0f / std::sqrt( lengthSquared );
	return R_ModernClusteredLighting_FiniteVec3( axis );
}

static void R_ModernClusteredLighting_ProbeAxisInView( const viewDef_t *viewDef,
		const idVec3 &worldAxis, idVec3 &viewAxis ) {
	if ( viewDef == NULL ) {
		viewAxis = worldAxis;
		return;
	}
	viewAxis.x = worldAxis * viewDef->renderView.viewaxis[1];
	viewAxis.y = worldAxis * viewDef->renderView.viewaxis[2];
	viewAxis.z = worldAxis * viewDef->renderView.viewaxis[0];
}

static unsigned int R_ModernClusteredLighting_ProbeGenerationExact( std::uint64_t generation ) {
	unsigned int exact = static_cast<unsigned int>( generation & 0x00ffffffull );
	return exact != 0 ? exact : 1u;
}

static unsigned int R_ModernClusteredLighting_PublishedProbeFrameGeneration(
		bool recordsComplete, int uploadedRecords, int totalRecords,
		bool atlasReady, bool atlasFrameReady, std::uint64_t frameGeneration ) {
	if ( !recordsComplete || totalRecords <= 0 || uploadedRecords != totalRecords
			|| !atlasReady || !atlasFrameReady || frameGeneration == 0 ) {
		return 0u;
	}
	return R_ModernClusteredLighting_ProbeGenerationExact( frameGeneration );
}

static bool R_ModernClusteredLighting_AppendSpecularProbe( modernClusterGridRecord_t &grid,
		const viewLight_t *vLight, rendererClusteredLightingStats_t &stats,
		rendererProbeAtlasAcquire_t acquire = R_ModernClusteredLighting_AcquireProbeAtlas ) {
	if ( vLight == NULL || !R_ModernClusteredLighting_IsSpecularProbe( vLight ) ) {
		return false;
	}
	if ( !R_ModernClusteredLighting_LightAreaVisible( grid.viewDef, vLight ) ) {
		return false;
	}
	idScreenRect scissor = vLight->scissorRect;
	if ( scissor.IsEmpty() ) {
		return false;
	}
	R_ModernClusteredLighting_ClampRectToView( scissor, grid.viewDef );
	if ( scissor.IsEmpty() ) {
		return false;
	}
	if ( rg_clusteredLightingFrame.probeCount >= RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS ) {
		stats.probeOverflow++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}

	const idMaterial *material = R_ModernClusteredLighting_ResolvedLightShader( vLight );
	if ( material == NULL || !material->HasSpecularProbe() ) {
		stats.probeRejectedMaterial++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}
	const specularProbeMaterialInfo_t &info = material->GetSpecularProbeInfo();
	bool materialValid = info.enabled && info.cubeImage != NULL
		&& info.cubeConvention != SPECULAR_PROBE_CUBE_NONE
		&& std::isfinite( info.intensity ) && info.intensity > 0.0f && info.intensity <= 64.0f
		&& std::isfinite( info.blendFraction ) && info.blendFraction > 0.0f && info.blendFraction <= 1.0f
		&& info.priority >= 0 && info.priority <= 255;
	for ( int component = 0; component < 3; ++component ) {
		materialValid = materialValid && std::isfinite( info.tint[component] )
			&& info.tint[component] >= 0.0f && info.tint[component] <= 64.0f;
	}
	if ( !materialValid ) {
		stats.probeRejectedMaterial++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}

	const idVec3 radii = vLight->lightRadius;
	const float radiusMin = Min( radii.x, Min( radii.y, radii.z ) );
	const float radiusMax = Max( radii.x, Max( radii.y, radii.z ) );
	const int stableIdentity = vLight->lightDef != NULL ? vLight->lightDef->index : -1;
	// A spherical probe needs equal radii. A box-parallax probe's volume is
	// the room box itself, so its radii may differ per axis.
	if ( !vLight->pointLight || vLight->parallel || stableIdentity < 0
			|| !R_ModernClusteredLighting_FiniteVec3( vLight->globalLightOrigin )
			|| !R_ModernClusteredLighting_FiniteVec3( radii )
			|| radiusMin <= 0.0f || radiusMax > 32768.0f
			|| ( !info.boxParallax && radiusMax - radiusMin > Max( 0.01f, radiusMax * 0.01f ) ) ) {
		stats.probeRejectedVolume++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}

	idVec3 axisX;
	idVec3 axisY;
	idVec3 axisZ;
	R_ModernClusteredLighting_ProbeAxisInView( grid.viewDef, vLight->lightAxis[0], axisX );
	R_ModernClusteredLighting_ProbeAxisInView( grid.viewDef, vLight->lightAxis[1], axisY );
	R_ModernClusteredLighting_ProbeAxisInView( grid.viewDef, vLight->lightAxis[2], axisZ );
	if ( !R_ModernClusteredLighting_NormalizeProbeAxis( axisX )
			|| !R_ModernClusteredLighting_NormalizeProbeAxis( axisY )
			|| !R_ModernClusteredLighting_NormalizeProbeAxis( axisZ ) ) {
		stats.probeRejectedVolume++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}
	const float determinant =
		( axisX.y * axisY.z - axisX.z * axisY.y ) * axisZ.x
		+ ( axisX.z * axisY.x - axisX.x * axisY.z ) * axisZ.y
		+ ( axisX.x * axisY.y - axisX.y * axisY.x ) * axisZ.z;
	if ( idMath::Fabs( axisX * axisY ) >= 0.01f
			|| idMath::Fabs( axisX * axisZ ) >= 0.01f
			|| idMath::Fabs( axisY * axisZ ) >= 0.01f
			|| idMath::Fabs( determinant ) <= 0.99f ) {
		stats.probeRejectedVolume++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}

	modernSpecularProbeAtlasPlacement_t placement;
	const modernSpecularProbeAtlasReject_t atlasReject =
		acquire( info.cubeImage, &placement );
	if ( atlasReject != MODERN_SPECULAR_PROBE_ATLAS_REJECT_NONE
			|| !placement.valid
			|| placement.slot < 0 || placement.slot >= MODERN_SPECULAR_PROBE_ATLAS_MAX_ENTRIES
			|| placement.faceSize <= 0 || placement.faceSize > MODERN_SPECULAR_PROBE_ATLAS_FACE_SIZE
			|| placement.sourceStorageGeneration == 0
			|| placement.residencyGeneration == 0 ) {
		stats.probeRejectedAtlas++;
		rg_clusteredLightingFrame.probeSetComplete = false;
		return false;
	}

	rg_clusteredLightingFrame.probes.SetNum( rg_clusteredLightingFrame.probeCount + 1, false );
	modernSpecularProbeRecord_t &record = rg_clusteredLightingFrame.probes[rg_clusteredLightingFrame.probeCount];
	memset( &record, 0, sizeof( record ) );
	record.sceneIndex = grid.sceneIndex;
	record.stableLightIdentity = stableIdentity & 0x00ffffff;
	record.priority = info.priority;
	R_ModernClusteredLighting_CameraPoint( grid.viewDef, vLight->globalLightOrigin, record.cameraOrigin );
	record.axisX = axisX;
	record.axisY = axisY;
	record.axisZ = axisZ;
	record.tint.Set( info.tint[0], info.tint[1], info.tint[2] );
	record.intensity = info.intensity;
	// A box probe clusters by its bounding sphere and weighs itself by the box.
	record.boxParallax = info.boxParallax;
	record.boxExtents = radii;
	record.radius = info.boxParallax ? radii.Length() : ( radii.x + radii.y + radii.z ) / 3.0f;
	record.blendFraction = info.blendFraction;
	record.depthMin = idMath::ClampFloat( grid.nearZ, grid.farZ, record.cameraOrigin.z - record.radius );
	record.depthMax = idMath::ClampFloat( grid.nearZ, grid.farZ, record.cameraOrigin.z + record.radius );
	record.scissor = scissor;
	record.placement = placement;
	grid.probeCount++;
	rg_clusteredLightingFrame.probeCount++;
	stats.probeCount = rg_clusteredLightingFrame.probeCount;
	return true;
}

static void R_ModernClusteredLighting_BinSpecularProbes( rendererClusteredLightingStats_t &stats ) {
	stats.probeReferences = 0;
	if ( rg_clusteredLightingFrame.probeCount <= 0 ) {
		return;
	}
	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		if ( grid.probeCount <= 0 ) {
			continue;
		}
		const float nearZ = Max( 0.01f, grid.nearZ );
		const float farZ = Max( nearZ + 1.0f, grid.farZ );
		const float logRatio = std::log( farZ / nearZ );
		const float invSlices = 1.0f / static_cast<float>( Max( 1, grid.sliceCountZ ) );
		const float invTilesX = 1.0f / static_cast<float>( Max( 1, grid.tileCountX ) );
		const float invTilesY = 1.0f / static_cast<float>( Max( 1, grid.tileCountY ) );
		const bool hasProjX = grid.viewDef != NULL && idMath::Fabs( grid.viewDef->projectionMatrix[0] ) > 0.0001f;
		const bool hasProjY = grid.viewDef != NULL && idMath::Fabs( grid.viewDef->projectionMatrix[5] ) > 0.0001f;
		const float invProjX = hasProjX ? ( 1.0f / grid.viewDef->projectionMatrix[0] ) : 0.0f;
		const float invProjY = hasProjY ? ( 1.0f / grid.viewDef->projectionMatrix[5] ) : 0.0f;
		const float projOffsetX = grid.viewDef != NULL ? grid.viewDef->projectionMatrix[8] : 0.0f;
		const float projOffsetY = grid.viewDef != NULL ? grid.viewDef->projectionMatrix[9] : 0.0f;

		// Precompute per-slice depth and per-tile NDC coordinates once per grid
		// rather than evaluating exp() and affine transforms inside the triple
		// loop for every probe. Reuse static buffers to avoid per-frame allocations.
		static idList<float> sliceCenterZ;
		sliceCenterZ.SetNum( Max( 1, grid.sliceCountZ ), false );
		for ( int z = 0; z < grid.sliceCountZ; ++z ) {
			const float sliceFraction = ( static_cast<float>( z ) + 0.5f ) * invSlices;
			sliceCenterZ[z] = nearZ * std::exp( logRatio * sliceFraction );
		}
		static idList<float> tileCoordY;
		tileCoordY.SetNum( Max( 1, grid.tileCountY ), false );
		for ( int y = 0; y < grid.tileCountY; ++y ) {
			const float ndcY = ( static_cast<float>( y ) + 0.5f ) * invTilesY * 2.0f - 1.0f;
			tileCoordY[y] = hasProjY ? ( ndcY + projOffsetY ) * invProjY : 0.0f;
		}
		static idList<float> tileCoordX;
		tileCoordX.SetNum( Max( 1, grid.tileCountX ), false );
		for ( int x = 0; x < grid.tileCountX; ++x ) {
			const float ndcX = ( static_cast<float>( x ) + 0.5f ) * invTilesX * 2.0f - 1.0f;
			tileCoordX[x] = hasProjX ? ( ndcX + projOffsetX ) * -invProjX : 0.0f;
		}

		for ( int localProbeIndex = 0; localProbeIndex < grid.probeCount; ++localProbeIndex ) {
			const int probeIndex = grid.firstProbe + localProbeIndex;
			if ( probeIndex < 0 || probeIndex >= rg_clusteredLightingFrame.probeCount ) {
				continue;
			}
			const modernSpecularProbeRecord_t &probe = rg_clusteredLightingFrame.probes[probeIndex];
			const int tileMinX = idMath::ClampInt( 0, grid.tileCountX - 1, ( probe.scissor.x1 * grid.tileCountX ) / Max( 1, grid.width ) );
			const int tileMaxX = idMath::ClampInt( 0, grid.tileCountX - 1, ( probe.scissor.x2 * grid.tileCountX ) / Max( 1, grid.width ) );
			const int tileMinY = idMath::ClampInt( 0, grid.tileCountY - 1, ( probe.scissor.y1 * grid.tileCountY ) / Max( 1, grid.height ) );
			const int tileMaxY = idMath::ClampInt( 0, grid.tileCountY - 1, ( probe.scissor.y2 * grid.tileCountY ) / Max( 1, grid.height ) );
			const int sliceMinZ = R_ModernClusteredLighting_DepthSliceForZ( grid, probe.depthMin );
			const int sliceMaxZ = R_ModernClusteredLighting_DepthSliceForZ( grid, probe.depthMax );
			const float origin[3] = { probe.cameraOrigin.x, probe.cameraOrigin.y, probe.cameraOrigin.z };
			const float blendDistance = probe.radius * probe.blendFraction;
			for ( int z = sliceMinZ; z <= sliceMaxZ; ++z ) {
				const float centerZ = sliceCenterZ[z];
				for ( int y = tileMinY; y <= tileMaxY; ++y ) {
					const float centerY = tileCoordY[y] * centerZ;
					for ( int x = tileMinX; x <= tileMaxX; ++x ) {
						const int clusterIndex = R_ModernClusteredLighting_ClusterIndex( grid, x, y, z );
						if ( clusterIndex < 0 || clusterIndex >= rg_clusteredLightingFrame.clusterCount ) {
							continue;
						}
						const float center[3] = {
							tileCoordX[x] * centerZ,
							centerY,
							centerZ
						};
						advancedLightingProbeCandidate_t candidate;
						candidate.probeIndex = probeIndex;
						candidate.stableId = probe.stableLightIdentity;
						const float sphericalWeight = AdvancedLightingCore_SphericalProbeWeight(
							origin, probe.radius, center, blendDistance );
						// A cluster AABB can intersect a probe while its center lies exactly
						// outside the sphere. Keep that conservative reference, but rank it
						// below every positive center contributor so an authored high-priority
						// edge cannot crowd a valid third probe out of the bounded top-two set.
						candidate.priority = sphericalWeight > 0.0f ? probe.priority : -1;
						candidate.weight = sphericalWeight > 0.0f
							? sphericalWeight
							: static_cast<float>( probe.priority + 1 ) * 0.000001f;
						AdvancedLightingCore_SelectProbe( rg_clusteredLightingFrame.clusters[clusterIndex].probes, candidate );
					}
				}
			}
		}
	}
	for ( int clusterIndex = 0; clusterIndex < rg_clusteredLightingFrame.clusterCount; ++clusterIndex ) {
		for ( int candidateIndex = 0; candidateIndex < RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER; ++candidateIndex ) {
			if ( rg_clusteredLightingFrame.clusters[clusterIndex].probes[candidateIndex].probeIndex >= 0 ) {
				stats.probeReferences++;
			}
		}
	}
}

static void R_ModernClusteredLighting_BinFrameReferences( rendererClusteredLightingStats_t &stats, bool fillReferences ) {
	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		for ( int i = 0; i < grid.lightCount; ++i ) {
			const int lightIndex = grid.firstLight + i;
			if ( lightIndex < 0 || lightIndex >= rg_clusteredLightingFrame.lightCount ) {
				continue;
			}
			R_ModernClusteredLighting_BinLight( grid, lightIndex, rg_clusteredLightingFrame.lights[lightIndex], stats, fillReferences );
		}
	}
}

static void R_ModernClusteredLighting_BuildClusterLayout( rendererClusteredLightingStats_t &stats ) {
	stats.clusterCount = rg_clusteredLightingFrame.clusterCount;
	stats.activeClusters = 0;
	stats.overflowClusters = 0;
	stats.spillClusters = 0;
	stats.spillReferences = 0;
	stats.unsampledSpillReferences = 0;
	stats.lossyClusters = 0;
	stats.lossyReferences = 0;
	stats.overflowReferences = 0;
	stats.maxLightsPerCluster = 0;
	stats.indexGroupsPerCluster = 0;

	rg_clusteredLightingFrame.clusterRecordCount = rg_clusteredLightingFrame.clusterCount;
	rg_clusteredLightingFrame.flatIndexReferenceCapacity = Max( 0, ( rg_clusteredLightingFrame.indexRecordCapacity - rg_clusteredLightingFrame.clusterRecordCount ) * 4 );

	int uploadedReferences = 0;
	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		grid.clusterRecordOffset = grid.clusterOffset;
		grid.indexRecordOffset = rg_clusteredLightingFrame.clusterRecordCount;
		grid.firstLightReference = uploadedReferences;
		grid.uploadedLightReferences = 0;

		int gridMaxLights = 0;
		for ( int localClusterIndex = 0; localClusterIndex < grid.clusterCount; ++localClusterIndex ) {
			const int clusterIndex = grid.clusterOffset + localClusterIndex;
			if ( clusterIndex < 0 || clusterIndex >= rg_clusteredLightingFrame.clusterCount ) {
				continue;
			}
			modernClusterRecord_t &cluster = rg_clusteredLightingFrame.clusters[clusterIndex];
			cluster.firstLightIndex = -1;
			cluster.uploadedLightCount = 0;
			cluster.writeLightCount = 0;
			cluster.overflow = false;
			gridMaxLights = Max( gridMaxLights, cluster.lightCount );
			if ( cluster.lightCount > 0 ) {
				stats.activeClusters++;
			}

			const int remainingReferences = Max( 0, rg_clusteredLightingFrame.flatIndexReferenceCapacity - uploadedReferences );
			const int clusterUploadedReferences = Min( cluster.lightCount, remainingReferences );
			if ( clusterUploadedReferences > 0 ) {
				cluster.firstLightIndex = uploadedReferences;
				cluster.uploadedLightCount = clusterUploadedReferences;
				uploadedReferences += clusterUploadedReferences;
				grid.uploadedLightReferences += clusterUploadedReferences;
			}
			if ( clusterUploadedReferences < cluster.lightCount ) {
				cluster.overflow = true;
				stats.overflow = true;
				stats.overflowClusters++;
				stats.overflowReferences += cluster.lightCount - clusterUploadedReferences;
				stats.lossyClusters++;
				stats.lossyReferences += cluster.lightCount - clusterUploadedReferences;
			}
		}
		grid.maxLightsPerCluster = Max( grid.maxLightsPerCluster, gridMaxLights );
		grid.indexGroupsPerCluster = Max( 1, R_ModernClusteredLighting_CeilDiv( gridMaxLights, 4 ) );
		stats.maxLightsPerCluster = Max( stats.maxLightsPerCluster, grid.maxLightsPerCluster );
		stats.indexGroupsPerCluster = Max( stats.indexGroupsPerCluster, grid.indexGroupsPerCluster );
	}

	rg_clusteredLightingFrame.flatIndexRecordCount = R_ModernClusteredLighting_CeilDiv( uploadedReferences, 4 );
	rg_clusteredLightingFrame.indexRecordCount = rg_clusteredLightingFrame.clusterRecordCount + rg_clusteredLightingFrame.flatIndexRecordCount;
	if ( rg_clusteredLightingFrame.indexRecordCount > rg_clusteredLightingFrame.indexRecordCapacity ) {
		stats.overflow = true;
		stats.overflowReferences += ( rg_clusteredLightingFrame.indexRecordCount - rg_clusteredLightingFrame.indexRecordCapacity ) * 4;
		stats.lossyReferences += ( rg_clusteredLightingFrame.indexRecordCount - rg_clusteredLightingFrame.indexRecordCapacity ) * 4;
	}

	rg_clusteredLightingFrame.clusterLightIndices.SetNum( uploadedReferences, false );
	if ( uploadedReferences > 0 ) {
		memset( rg_clusteredLightingFrame.clusterLightIndices.Ptr(), 0xff, sizeof( GLuint ) * uploadedReferences );
	}

	stats.clusterRecordCount = rg_clusteredLightingFrame.clusterRecordCount;
	stats.flatIndexRecordCount = rg_clusteredLightingFrame.flatIndexRecordCount;
	stats.flatIndexReferenceCapacity = rg_clusteredLightingFrame.flatIndexReferenceCapacity;
	stats.uploadedReferences = uploadedReferences;
	stats.uploadedGridIndexRecords = rg_clusteredLightingFrame.indexRecordCount;
	stats.csrReady = true;
}

static void R_ModernClusteredLighting_FillClusterIndexList( rendererClusteredLightingStats_t &stats ) {
	for ( int i = 0; i < rg_clusteredLightingFrame.clusterCount; ++i ) {
		rg_clusteredLightingFrame.clusters[i].writeLightCount = 0;
	}
	R_ModernClusteredLighting_BinFrameReferences( stats, true );
	int filledReferences = 0;
	for ( int i = 0; i < rg_clusteredLightingFrame.clusterCount; ++i ) {
		const modernClusterRecord_t &cluster = rg_clusteredLightingFrame.clusters[i];
		filledReferences += cluster.writeLightCount;
		if ( cluster.lightCount > 0 ) {
			stats.maxLightsInCluster = Max( stats.maxLightsInCluster, cluster.lightCount );
		}
	}
	stats.uploadedReferences = filledReferences;
	if ( filledReferences != rg_clusteredLightingFrame.clusterLightIndices.Num() ) {
		stats.overflow = true;
		stats.overflowReferences += Max( 0, rg_clusteredLightingFrame.clusterLightIndices.Num() - filledReferences );
		stats.lossyReferences += Max( 0, rg_clusteredLightingFrame.clusterLightIndices.Num() - filledReferences );
		stats.lossyClusters = Max( stats.lossyClusters, 1 );
	}
}

static void R_ModernClusteredLighting_FinalizeClusterStats( rendererClusteredLightingStats_t &stats ) {
	R_ModernClusteredLighting_BuildClusterLayout( stats );
	// The CPU fill pass exists solely to populate clusterLightIndices for the
	// non-compute upload branch. When compute binning owns the CSR the GPU
	// rebuilds the flat list from scratch and the upload path never reads the
	// CPU-filled contents (headers are zero-seeded and flat records seeded to
	// 0xffffffff in R_ModernClusteredLighting_UploadBuffers), so skip the
	// second full binning pass. stats.maxLightsInCluster already comes from
	// the counting pass and stats.uploadedReferences from the layout pass, and
	// the fill pass reproduces both bit-identically when it does run. The
	// predicate is stable through this frame's upload: it depends only on
	// init-time GL state and probeCount, which is final before finalize.
	if ( !R_ModernClusteredLighting_UseComputeBinningPath() ) {
		R_ModernClusteredLighting_FillClusterIndexList( stats );
	}
	stats.lossless = stats.overflowReferences == 0
		&& stats.overflowLights == 0
		&& stats.unsampledSpillReferences == 0
		&& stats.uploadedReferences == stats.lightReferences
		&& rg_clusteredLightingFrame.shadowDescriptorCount <= rg_clusteredLightingFrame.shadowDescriptorCapacity
		&& rg_clusteredLightingFrame.indexRecordCount <= rg_clusteredLightingFrame.indexRecordCapacity;
	stats.frameValid = true;
}

static void R_ModernClusteredLighting_BuildFrame( const idScenePacketFrame &packetFrame, bool requested, rendererClusteredLightingStats_t &stats, rendererProbeAtlasAcquire_t probeAcquire = NULL ) {
	R_ModernClusteredLighting_ResetFrameData();
	const bool probesOnly = probeAcquire != NULL;
	if ( probesOnly ) {
		// Native storage uses the GL SSBO grid budget without GL allocations.
		rg_clusteredLightingFrame.indexRecordCapacity = MODERN_CLUSTER_MAX_INDEX_RECORDS_SSBO;
	}
	memset( &stats, 0, sizeof( stats ) );
	stats.available = probesOnly || rg_clusteredLightingAvailable;
	stats.initialized = probesOnly || rg_clusteredLightingInitialized;
	stats.requested = requested;
	stats.debugMode = r_rendererClusterDebug.GetInteger();
	stats.debugOverlayReady = rg_clusteredLightingDebugProgram != 0 && rg_clusteredLightingDebugVAO != 0;
	stats.debugTextureReady = rg_clusteredLightingDebugTexture != 0;
	stats.shaderStorageReady = R_ModernClusteredLighting_UseShaderStoragePath();
	stats.computeBinningReady = R_ModernClusteredLighting_UseComputeBinningPath();
	stats.lightCapacity = rg_clusteredLightingFrame.lightCapacity;
	stats.indexRecordCapacity = rg_clusteredLightingFrame.indexRecordCapacity;
	stats.shadowDescriptorCapacity = rg_clusteredLightingFrame.shadowDescriptorCapacity;
	stats.probeCapacity = RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
	stats.probeUBOBytes = sizeof( modernSpecularProbeGpuRecord_t ) * RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
	stats.probeBufferReady = rg_clusteredLightingSpecularProbesUBO != 0;
	const int sceneCount = packetFrame.NumScenes();
	stats.sceneCount = sceneCount;
	R_ModernClusteredLighting_SetStatus( stats, requested ? "unavailable" : "off" );

	if ( !requested ) {
		return;
	}
	if ( !stats.available ) {
		return;
	}
	if ( !stats.initialized ) {
		R_ModernClusteredLighting_SetStatus( stats, "not-initialized" );
		return;
	}

	const int startMsec = Sys_Milliseconds();
	const rendererBenchmarkBudget_t &budget = RendererBenchmarks_CurrentBudget();
	for ( int sceneIndex = 0; sceneIndex < sceneCount; ++sceneIndex ) {
		const scenePacket_t &scene = packetFrame.Scene( sceneIndex );
		if ( scene.viewDef == NULL ) {
			continue;
		}
		// GUI and post views have no clustered receivers or lights. Reserving
		// a full grid for each of them can exhaust the GL 3.3 UBO before the
		// world's light indices are packed, particularly with HDR/MSAA post.
		if ( scene.viewDef->viewEntitys == NULL && scene.viewDef->viewLights == NULL ) {
			continue;
		}
		if ( rg_clusteredLightingFrame.gridCount >= MODERN_CLUSTER_MAX_GRIDS ) {
			stats.overflow = true;
			break;
		}
		if ( rg_clusteredLightingFrame.clusterCount >= MODERN_CLUSTER_MAX_CLUSTERS ) {
			stats.overflow = true;
			break;
		}
		const int estimatedLights = R_ModernClusteredLighting_CountViewLights( scene.viewDef );
		rg_clusteredLightingFrame.grids.SetNum( rg_clusteredLightingFrame.gridCount + 1, false );
		modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[rg_clusteredLightingFrame.gridCount];
		const int remainingIndexRecords = Max( 1, rg_clusteredLightingFrame.indexRecordCapacity - rg_clusteredLightingFrame.clusterCount );
		R_ModernClusteredLighting_InitGrid( grid, scene.viewDef, sceneIndex, rg_clusteredLightingFrame.clusterCount, remainingIndexRecords, estimatedLights, budget );
		if ( rg_clusteredLightingFrame.clusterCount + grid.clusterCount > MODERN_CLUSTER_MAX_CLUSTERS ) {
			rg_clusteredLightingFrame.grids.SetNum( rg_clusteredLightingFrame.gridCount, false );
			stats.overflow = true;
			break;
		}
		if ( rg_clusteredLightingFrame.clusterCount + grid.clusterCount > rg_clusteredLightingFrame.indexRecordCapacity ) {
			rg_clusteredLightingFrame.grids.SetNum( rg_clusteredLightingFrame.gridCount, false );
			stats.overflow = true;
			break;
		}
		rg_clusteredLightingFrame.clusters.SetNum( rg_clusteredLightingFrame.clusterCount + grid.clusterCount, false );
		for ( int i = 0; i < grid.clusterCount; ++i ) {
			modernClusterRecord_t &cluster = rg_clusteredLightingFrame.clusters[rg_clusteredLightingFrame.clusterCount + i];
			memset( &cluster, 0, sizeof( cluster ) );
			cluster.firstLightIndex = -1;
			for ( int probeIndex = 0; probeIndex < RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER; ++probeIndex ) {
				cluster.probes[probeIndex].probeIndex = -1;
				cluster.probes[probeIndex].stableId = -1;
			}
		}
		rg_clusteredLightingFrame.gridCount++;
		rg_clusteredLightingFrame.clusterCount += grid.clusterCount;
		stats.gridCount++;
		stats.maxLightsPerCluster = Max( stats.maxLightsPerCluster, grid.maxLightsPerCluster );
		stats.indexGroupsPerCluster = Max( stats.indexGroupsPerCluster, grid.indexGroupsPerCluster );
		if ( stats.gridCount == 1 ) {
			stats.tileCountX = grid.tileCountX;
			stats.tileCountY = grid.tileCountY;
			stats.sliceCountZ = grid.sliceCountZ;
			stats.nearZ = idMath::FtoiFast( grid.nearZ );
			stats.farZ = idMath::FtoiFast( grid.farZ );
		}
	}

	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		grid.firstLight = rg_clusteredLightingFrame.lightCount;
		grid.firstProbe = rg_clusteredLightingFrame.probeCount;
		if ( grid.sceneIndex < 0 || grid.sceneIndex >= packetFrame.NumScenes() ) {
			continue;
		}
		const scenePacket_t &scene = packetFrame.Scene( grid.sceneIndex );
		if ( scene.viewDef == NULL ) {
			continue;
		}
		const bool probesRequested = r_rendererModernQuality.GetBool()
			&& r_rendererReflectionProbes.GetBool();
		for ( const viewLight_t *vLight = scene.viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
			if ( R_ModernClusteredLighting_IsSpecularProbe( vLight ) ) {
				if ( probesRequested ) {
					R_ModernClusteredLighting_AppendSpecularProbe( grid, vLight, stats,
						probesOnly ? probeAcquire : R_ModernClusteredLighting_AcquireProbeAtlas );
				}
				continue;
			}
			if ( !probesOnly ) {
				R_ModernClusteredLighting_AddLight( grid, vLight, stats );
			}
		}
		if ( grid.lightCount > 0 ) {
			stats.scenesWithLights++;
		}
	}
	stats.probeCount = rg_clusteredLightingFrame.probeCount;
	stats.probeCpuCSRForced = rg_clusteredLightingFrame.probeCount > 0
		&& R_ModernClusteredLighting_ComputeBinningCapable();
	stats.computeBinningReady = R_ModernClusteredLighting_UseComputeBinningPath();
	R_ModernClusteredLighting_BinSpecularProbes( stats );
	if ( probesOnly ) {
		stats.clusterCount = rg_clusteredLightingFrame.clusterCount;
		stats.frameValid = !stats.overflow && rg_clusteredLightingFrame.probeSetComplete;
		stats.buildMsec = Sys_Milliseconds() - startMsec;
		return;
	}
	R_ModernClusteredLighting_BuildShadowDescriptors( packetFrame, stats );
	R_ModernClusteredLighting_BinFrameReferences( stats, false );
	stats.buildMsec = Sys_Milliseconds() - startMsec;
	R_ModernClusteredLighting_FinalizeClusterStats( stats );
	R_ModernClusteredLighting_SetStatus( stats, stats.overflow ? "prepared-csr-overflow" : "prepared-csr" );
}

static GLuint R_ModernClusteredLighting_CompileShaderStage( GLenum stage, const char *source, const char *label ) {
	GLuint shader = glCreateShader( stage );
	if ( shader == 0 ) {
		return 0;
	}
	glShaderSource( shader, 1, &source, NULL );
	glCompileShader( shader );
	GLint compiled = GL_FALSE;
	glGetShaderiv( shader, GL_COMPILE_STATUS, &compiled );
	if ( compiled != GL_TRUE ) {
		char log[2048];
		memset( log, 0, sizeof( log ) );
		if ( glGetShaderInfoLog != NULL ) {
			glGetShaderInfoLog( shader, sizeof( log ) - 1, NULL, log );
		}
		common->Printf( "Modern clustered lighting: %s shader compile failed: %s\n", label ? label : "debug", log );
		glDeleteShader( shader );
		return 0;
	}
	return shader;
}

static GLuint R_ModernClusteredLighting_CompileDebugProgram( void ) {
	static const char *vertexSource =
		"#version 330\n"
		"out vec2 vTexCoord;\n"
		"void main() {\n"
		"	vec2 positions[4] = vec2[]( vec2(-0.96, -0.46), vec2(-0.46, -0.46), vec2(-0.96, -0.96), vec2(-0.46, -0.96) );\n"
		"	vec2 texcoords[4] = vec2[]( vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0) );\n"
		"	vTexCoord = texcoords[gl_VertexID];\n"
		"	gl_Position = vec4( positions[gl_VertexID], 0.0, 1.0 );\n"
		"}\n";
	static const char *fragmentSource =
		"#version 330\n"
		"in vec2 vTexCoord;\n"
		"layout(location = 0) out vec4 out_Color;\n"
		"uniform sampler2D uClusterTexture;\n"
		"uniform vec4 uParams;\n"
		"void main() {\n"
		"	vec4 value = texture( uClusterTexture, vTexCoord );\n"
		"	out_Color = vec4( value.rgb, 1.0 );\n"
		"}\n";

	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return 0;
	}
	GLuint vertexShader = R_ModernClusteredLighting_CompileShaderStage( GL_VERTEX_SHADER, vertexSource, "cluster debug vertex" );
	if ( vertexShader == 0 ) {
		return 0;
	}
	GLuint fragmentShader = R_ModernClusteredLighting_CompileShaderStage( GL_FRAGMENT_SHADER, fragmentSource, "cluster debug fragment" );
	if ( fragmentShader == 0 ) {
		glDeleteShader( vertexShader );
		return 0;
	}
	GLuint program = glCreateProgram();
	if ( program == 0 ) {
		glDeleteShader( vertexShader );
		glDeleteShader( fragmentShader );
		return 0;
	}
	glAttachShader( program, vertexShader );
	glAttachShader( program, fragmentShader );
	glLinkProgram( program );
	glDetachShader( program, vertexShader );
	glDetachShader( program, fragmentShader );
	glDeleteShader( vertexShader );
	glDeleteShader( fragmentShader );
	GLint linked = GL_FALSE;
	glGetProgramiv( program, GL_LINK_STATUS, &linked );
	if ( linked != GL_TRUE ) {
		char log[2048];
		memset( log, 0, sizeof( log ) );
		if ( glGetProgramInfoLog != NULL ) {
			glGetProgramInfoLog( program, sizeof( log ) - 1, NULL, log );
		}
		common->Printf( "Modern clustered lighting: debug overlay program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}
	rg_clusteredLightingDebugTextureLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uClusterTexture" ) : -1;
	rg_clusteredLightingDebugParamsLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uParams" ) : -1;
	return program;
}

static GLuint R_ModernClusteredLighting_CompileComputeBinningProgram( void ) {
	if ( !rg_clusteredLightingCaps.hasCompute || glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glDispatchCompute == NULL || glMemoryBarrier == NULL ) {
		return 0;
	}

	static const char *computeSource =
		"#version 430\n"
		"layout(local_size_x = 64) in;\n"
		"struct ModernClusterLightRecord {\n"
		"	vec4 positionRadius;\n"
		"	vec4 worldOriginRadius;\n"
		"	vec4 colorType;\n"
		"	vec4 scissorDepth;\n"
		"	vec4 flags;\n"
		"	vec4 depthRange;\n"
		"	vec4 falloff;\n"
		"	vec4 projectS;\n"
		"	vec4 projectT;\n"
		"	vec4 projectQ;\n"
		"	vec4 falloffRect;\n"
		"	vec4 projectionRect;\n"
		"};\n"
		"layout(std140, binding = 3) uniform ModernClusterGridParams {\n"
		"	vec4 grid;\n"
		"	vec4 depth;\n"
		"	vec4 viewport;\n"
		"	vec4 counts;\n"
		"	vec4 viewToWorldX;\n"
		"	vec4 viewToWorldY;\n"
		"	vec4 viewToWorldZ;\n"
		"} uClusterGrid;\n"
		"layout(std430, binding = 6) readonly buffer ModernLightRecords {\n"
		"	ModernClusterLightRecord lights[];\n"
		"} uClusterLights;\n"
		"layout(std430, binding = 7) buffer ModernClusterIndexRecordsSSBO {\n"
		"	uvec4 indices[];\n"
		"} uClusterIndices;\n"
		"uniform int u_mode;\n"
		"uniform vec4 u_lightRange;\n"
		"uniform vec4 u_flatRange;\n"
		"uint HeaderBase() { return uint(max(uClusterGrid.viewport.w, 0.0)); }\n"
		"uint FlatBase() { return uint(max(uClusterGrid.viewport.z, 0.0)); }\n"
		"uint ClusterCount() { return uint(max(uClusterGrid.counts.y, 0.0)); }\n"
		"uint HeaderRecord(uint localCluster) { return HeaderBase() + localCluster; }\n"
		"int DepthSliceForZ(float z) {\n"
		"	ivec3 grid = ivec3(max(uClusterGrid.grid.xyz, vec3(1.0)));\n"
		"	float nearZ = max(uClusterGrid.depth.x, 0.01);\n"
		"	float farZ = max(uClusterGrid.depth.y, nearZ + 1.0);\n"
		"	float denom = max(uClusterGrid.depth.w, 0.0001);\n"
		"	float normalized = clamp(log(max(clamp(z, nearZ, farZ), nearZ) / nearZ) / denom, 0.0, 0.999999);\n"
		"	return clamp(int(floor(normalized * float(grid.z))), 0, grid.z - 1);\n"
		"}\n"
		"uint LocalClusterIndex(int x, int y, int z) {\n"
		"	ivec3 grid = ivec3(max(uClusterGrid.grid.xyz, vec3(1.0)));\n"
		"	return uint((z * grid.y + y) * grid.x + x);\n"
		"}\n"
		"void StoreFlatIndex(uint scalarOffset, uint lightIndex) {\n"
		"	uint recordIndex = FlatBase() + (scalarOffset >> 2u);\n"
		"	if (recordIndex >= uint(uClusterIndices.indices.length())) { return; }\n"
		"	uint lane = scalarOffset & 3u;\n"
		"	if (lane == 0u) { atomicExchange(uClusterIndices.indices[recordIndex].x, lightIndex); }\n"
		"	else if (lane == 1u) { atomicExchange(uClusterIndices.indices[recordIndex].y, lightIndex); }\n"
		"	else if (lane == 2u) { atomicExchange(uClusterIndices.indices[recordIndex].z, lightIndex); }\n"
		"	else { atomicExchange(uClusterIndices.indices[recordIndex].w, lightIndex); }\n"
		"}\n"
		"void BinLight(uint lightIndex, bool fill) {\n"
		"	if (lightIndex >= uint(uClusterLights.lights.length())) { return; }\n"
		"	ModernClusterLightRecord light = uClusterLights.lights[lightIndex];\n"
		"	ivec3 grid = ivec3(max(uClusterGrid.grid.xyz, vec3(1.0)));\n"
		"	vec2 viewport = max(uClusterGrid.viewport.xy, vec2(1.0));\n"
		"	int tileMinX = clamp(int(floor(light.scissorDepth.x * float(grid.x) / viewport.x)), 0, grid.x - 1);\n"
		"	int tileMaxX = clamp(int(floor(light.scissorDepth.z * float(grid.x) / viewport.x)), 0, grid.x - 1);\n"
		"	int tileMinY = clamp(int(floor(light.scissorDepth.y * float(grid.y) / viewport.y)), 0, grid.y - 1);\n"
		"	int tileMaxY = clamp(int(floor(light.scissorDepth.w * float(grid.y) / viewport.y)), 0, grid.y - 1);\n"
		"	bool fullDepth = (int(light.flags.x + 0.5) & 8) != 0;\n"
		"	int sliceMinZ = fullDepth ? 0 : DepthSliceForZ(light.depthRange.x);\n"
		"	int sliceMaxZ = fullDepth ? grid.z - 1 : DepthSliceForZ(light.depthRange.y);\n"
		"	for (int z = sliceMinZ; z <= sliceMaxZ; ++z) {\n"
		"		for (int y = tileMinY; y <= tileMaxY; ++y) {\n"
		"			for (int x = tileMinX; x <= tileMaxX; ++x) {\n"
		"				uint header = HeaderRecord(LocalClusterIndex(x, y, z));\n"
		"				if (header >= uint(uClusterIndices.indices.length())) { continue; }\n"
		"				if (fill) {\n"
		"					uint slot = atomicAdd(uClusterIndices.indices[header].w, 1u);\n"
		"					uint count = uClusterIndices.indices[header].y;\n"
		"					if (slot < count) { StoreFlatIndex(uClusterIndices.indices[header].x + slot, lightIndex); }\n"
		"				} else {\n"
		"					atomicAdd(uClusterIndices.indices[header].y, 1u);\n"
		"				}\n"
		"			}\n"
		"		}\n"
		"	}\n"
		"}\n"
		"void PrefixClusters() {\n"
		"	uint headerBase = HeaderBase();\n"
		"	uint clusterCount = ClusterCount();\n"
		"	uint running = uint(max(u_flatRange.x, 0.0));\n"
		"	uint limit = running + uint(max(u_flatRange.y, 0.0));\n"
		"	for (uint i = 0u; i < clusterCount; ++i) {\n"
		"		uint header = headerBase + i;\n"
		"		if (header >= uint(uClusterIndices.indices.length())) { return; }\n"
		"		uint count = uClusterIndices.indices[header].y;\n"
		"		uint available = running < limit ? limit - running : 0u;\n"
		"		uint uploaded = min(count, available);\n"
		"		uClusterIndices.indices[header] = uvec4(running, uploaded, count > uploaded ? 1u : 0u, 0u);\n"
		"		running += uploaded;\n"
		"	}\n"
		"}\n"
		"void main() {\n"
		"	if (u_mode == 1) {\n"
		"		if (gl_GlobalInvocationID.x == 0u) { PrefixClusters(); }\n"
		"		return;\n"
		"	}\n"
		"	uint localLight = gl_GlobalInvocationID.x;\n"
		"	uint lightCount = uint(max(u_lightRange.y, 0.0));\n"
		"	if (localLight >= lightCount) { return; }\n"
		"	uint lightIndex = uint(max(u_lightRange.x, 0.0)) + localLight;\n"
		"	BinLight(lightIndex, u_mode == 2);\n"
		"}\n";

	GLuint shader = R_ModernClusteredLighting_CompileShaderStage( GL_COMPUTE_SHADER, computeSource, "cluster compute binning" );
	if ( shader == 0 ) {
		return 0;
	}
	GLuint program = glCreateProgram();
	if ( program == 0 ) {
		glDeleteShader( shader );
		return 0;
	}
	glAttachShader( program, shader );
	glLinkProgram( program );
	glDetachShader( program, shader );
	glDeleteShader( shader );

	GLint linked = GL_FALSE;
	glGetProgramiv( program, GL_LINK_STATUS, &linked );
	if ( linked != GL_TRUE ) {
		char log[2048];
		memset( log, 0, sizeof( log ) );
		if ( glGetProgramInfoLog != NULL ) {
			glGetProgramInfoLog( program, sizeof( log ) - 1, NULL, log );
		}
		common->Printf( "Modern clustered lighting: compute binning program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_clusteredLightingComputeModeLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_mode" ) : -1;
	rg_clusteredLightingComputeLightRangeLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_lightRange" ) : -1;
	rg_clusteredLightingComputeFlatRangeLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_flatRange" ) : -1;
	return program;
}

static bool R_ModernClusteredLighting_CreateBuffer( GLenum target, int bytes, GLuint &buffer, const char *label ) {
	buffer = 0;
	if ( bytes <= 0 || glGenBuffers == NULL || glBindBuffer == NULL || glBufferData == NULL ) {
		return false;
	}
	glGenBuffers( 1, &buffer );
	if ( buffer == 0 ) {
		return false;
	}
	R_GLStateCache().BindBuffer( target, buffer );
	glBufferData( target, bytes, NULL, GL_DYNAMIC_DRAW );
	R_GLStateCache().BindBuffer( target, 0 );
	R_GLDebug_LabelBuffer( buffer, label );
	return true;
}

static bool R_ModernClusteredLighting_EnsureDebugTexture( int width, int height ) {
	if ( width <= 0 || height <= 0 || glGenTextures == NULL || glBindTexture == NULL || glTexImage2D == NULL ) {
		return false;
	}
	if ( rg_clusteredLightingDebugTexture == 0 ) {
		glGenTextures( 1, &rg_clusteredLightingDebugTexture );
		R_GLDebug_LabelTexture( rg_clusteredLightingDebugTexture, "Modern clustered lighting debug texture" );
	}
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, rg_clusteredLightingDebugTexture );
	if ( rg_clusteredLightingDebugTextureWidth != width || rg_clusteredLightingDebugTextureHeight != height ) {
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		rg_clusteredLightingDebugTextureWidth = width;
		rg_clusteredLightingDebugTextureHeight = height;
	}
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	return rg_clusteredLightingDebugTexture != 0;
}

static void R_ModernClusteredLighting_BuildGridParams( const modernClusterGridRecord_t &grid, const rendererClusteredLightingStats_t &stats, modernClusterGridGpuParams_t &params );

static void R_ModernClusteredLighting_DispatchComputeBinning( rendererClusteredLightingStats_t &stats ) {
	if ( !R_ModernClusteredLighting_UseComputeBinningPath() || rg_clusteredLightingFrame.gridCount <= 0
			|| glDispatchCompute == NULL || glMemoryBarrier == NULL ) {
		return;
	}
	idGLDebugScope computeScope( "Modern clustered lighting compute binning" );
	R_ModernClusteredLighting_BindGpuBuffers( true );
	R_GLStateCache().UseProgram( rg_clusteredLightingComputeProgram );

	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		if ( grid.clusterCount <= 0 ) {
			continue;
		}
		modernClusterGridGpuParams_t params;
		R_ModernClusteredLighting_BuildGridParams( grid, stats, params );
		// A client-side buffer update is ordered with later commands without a
		// barrier; glMemoryBarrier orders only shader writes.
		R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingParamsUBO, 0, sizeof( params ), &params );

		if ( rg_clusteredLightingComputeLightRangeLocation >= 0 && glUniform4f != NULL ) {
			glUniform4f(
				rg_clusteredLightingComputeLightRangeLocation,
				static_cast<float>( grid.firstLight ),
				static_cast<float>( grid.lightCount ),
				0.0f,
				0.0f );
		}
		if ( rg_clusteredLightingComputeFlatRangeLocation >= 0 && glUniform4f != NULL ) {
			glUniform4f(
				rg_clusteredLightingComputeFlatRangeLocation,
				static_cast<float>( grid.firstLightReference ),
				static_cast<float>( grid.uploadedLightReferences ),
				0.0f,
				0.0f );
		}

		if ( grid.lightCount > 0 ) {
			if ( rg_clusteredLightingComputeModeLocation >= 0 && glUniform1i != NULL ) {
				glUniform1i( rg_clusteredLightingComputeModeLocation, 0 );
			}
			glDispatchCompute( static_cast<GLuint>( ( grid.lightCount + MODERN_CLUSTER_COMPUTE_WORKGROUP_SIZE - 1 ) / MODERN_CLUSTER_COMPUTE_WORKGROUP_SIZE ), 1, 1 );
			glMemoryBarrier( GL_SHADER_STORAGE_BARRIER_BIT );
			stats.computeBinningDispatches++;
		}

		if ( rg_clusteredLightingComputeModeLocation >= 0 && glUniform1i != NULL ) {
			glUniform1i( rg_clusteredLightingComputeModeLocation, 1 );
		}
		glDispatchCompute( 1, 1, 1 );
		glMemoryBarrier( GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT );
		stats.computeBinningDispatches++;

		if ( grid.lightCount > 0 ) {
			if ( rg_clusteredLightingComputeModeLocation >= 0 && glUniform1i != NULL ) {
				glUniform1i( rg_clusteredLightingComputeModeLocation, 2 );
			}
			glDispatchCompute( static_cast<GLuint>( ( grid.lightCount + MODERN_CLUSTER_COMPUTE_WORKGROUP_SIZE - 1 ) / MODERN_CLUSTER_COMPUTE_WORKGROUP_SIZE ), 1, 1 );
			// The binning shaders write only the storage buffers; no uniform
			// block reads shader-written data, so no uniform barrier.
			glMemoryBarrier( GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT );
			stats.computeBinningDispatches++;
		}
	}

	R_GLStateCache().UseProgram( 0 );
	if ( rg_clusteredLightingFrame.gridCount > 0 ) {
		modernClusterGridGpuParams_t params;
		R_ModernClusteredLighting_BuildGridParams( rg_clusteredLightingFrame.grids[0], stats, params );
		R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingParamsUBO, 0, sizeof( params ), &params );
		rg_clusteredLightingBoundGridIndex = 0;
	}
	stats.computeBinningExecuted = stats.computeBinningDispatches > 0;
	if ( stats.computeBinningExecuted ) {
		R_ModernClusteredLighting_SetStatus( stats, stats.lossless ? "uploaded-compute-csr" : "uploaded-compute-csr-lossy" );
	}
}

static void R_ModernClusteredLighting_FillProbeHeader(
		modernClusterIndexGpuRecord_t &header, const modernClusterRecord_t &cluster ) {
	header.indices[2] = cluster.probes[0].probeIndex >= 0
		? static_cast<GLuint>( cluster.probes[0].probeIndex ) : 0xffffffffu;
	header.indices[3] = cluster.probes[1].probeIndex >= 0
		? static_cast<GLuint>( cluster.probes[1].probeIndex ) : 0xffffffffu;
}

static void R_ModernClusteredLighting_PackProbe( const modernSpecularProbeRecord_t &src,
		unsigned int generation, modernSpecularProbeGpuRecord_t &dst ) {
	dst.positionRadius[0] = src.cameraOrigin.x;
	dst.positionRadius[1] = src.cameraOrigin.y;
	dst.positionRadius[2] = src.cameraOrigin.z;
	dst.positionRadius[3] = src.radius;
	dst.tintIntensity[0] = src.tint.x;
	dst.tintIntensity[1] = src.tint.y;
	dst.tintIntensity[2] = src.tint.z;
	dst.tintIntensity[3] = src.intensity;
	dst.axisXPriority[0] = src.axisX.x;
	dst.axisXPriority[1] = src.axisX.y;
	dst.axisXPriority[2] = src.axisX.z;
	dst.axisXPriority[3] = static_cast<float>( src.priority );
	dst.axisYBlend[0] = src.axisY.x;
	dst.axisYBlend[1] = src.axisY.y;
	dst.axisYBlend[2] = src.axisY.z;
	dst.axisYBlend[3] = src.blendFraction;
	dst.axisZSlot[0] = src.axisZ.x;
	dst.axisZSlot[1] = src.axisZ.y;
	dst.axisZSlot[2] = src.axisZ.z;
	dst.axisZSlot[3] = static_cast<float>( src.placement.slot );
	dst.identity[0] = static_cast<float>( src.stableLightIdentity );
	dst.identity[1] = static_cast<float>( R_ModernClusteredLighting_ProbeGenerationExact( src.placement.sourceStorageGeneration ) );
	dst.identity[2] = static_cast<float>( R_ModernClusteredLighting_ProbeGenerationExact( src.placement.residencyGeneration ) );
	dst.identity[3] = static_cast<float>( generation );
	dst.boxExtents[0] = src.boxExtents.x;
	dst.boxExtents[1] = src.boxExtents.y;
	dst.boxExtents[2] = src.boxExtents.z;
	dst.boxExtents[3] = src.boxParallax ? 1.0f : 0.0f;
}

static bool R_ModernClusteredLighting_UploadBuffers( rendererClusteredLightingStats_t &stats ) {
	rg_clusteredLightingBoundGridIndex = -1;
	stats.paramsUBOBytes = sizeof( modernClusterGridGpuParams_t );
	const bool useShaderStorage = R_ModernClusteredLighting_UseShaderStoragePath();
	const int lightCapacity = useShaderStorage ? MODERN_CLUSTER_MAX_LIGHTS_SSBO : MODERN_CLUSTER_MAX_LIGHTS_UBO;
	const int indexRecordCapacity = useShaderStorage ? MODERN_CLUSTER_MAX_INDEX_RECORDS_SSBO : MODERN_CLUSTER_MAX_INDEX_RECORDS_UBO;
	const int shadowDescriptorCapacity = useShaderStorage ? MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_SSBO : MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_UBO;
	stats.lightsUBOBytes = sizeof( modernClusterLightGpuRecord_t ) * lightCapacity;
	stats.indicesUBOBytes = sizeof( modernClusterIndexGpuRecord_t ) * indexRecordCapacity;
	stats.shadowDescriptorBytes = sizeof( modernClusterShadowDescriptorGpuRecord_t ) * shadowDescriptorCapacity;
	stats.probeUBOBytes = sizeof( modernSpecularProbeGpuRecord_t ) * RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
	stats.shaderStorageReady = useShaderStorage;
	stats.computeBinningReady = R_ModernClusteredLighting_UseComputeBinningPath();
	stats.shadowDescriptorBufferReady = false;
	stats.probeBufferReady = false;
	stats.shadowDescriptorCapacity = shadowDescriptorCapacity;
	stats.probeCapacity = RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
	stats.shadowDescriptorCount = rg_clusteredLightingFrame.shadowDescriptorCount;
	stats.probeCount = rg_clusteredLightingFrame.probeCount;
	stats.clusterRecordCount = rg_clusteredLightingFrame.clusterRecordCount;
	stats.flatIndexRecordCount = rg_clusteredLightingFrame.flatIndexRecordCount;
	stats.flatIndexReferenceCapacity = rg_clusteredLightingFrame.flatIndexReferenceCapacity;
	if ( !stats.requested || !stats.frameValid || rg_clusteredLightingParamsUBO == 0
			|| rg_clusteredLightingSpecularProbesUBO == 0
			|| glBufferSubData == NULL || glBindBufferBase == NULL ) {
		return false;
	}
	if ( useShaderStorage ) {
		if ( rg_clusteredLightingLightsSSBO == 0 || rg_clusteredLightingIndicesSSBO == 0 || rg_clusteredLightingShadowDescriptorsSSBO == 0 ) {
			return false;
		}
	} else if ( rg_clusteredLightingLightsUBO == 0 || rg_clusteredLightingIndicesUBO == 0 || rg_clusteredLightingShadowDescriptorsUBO == 0 ) {
		return false;
	}

	const int uploadedLights = Min( rg_clusteredLightingFrame.lightCount, lightCapacity );
	const int uploadedProbes = Min( rg_clusteredLightingFrame.probeCount, RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS );
	const int uploadedShadowDescriptors = Min( rg_clusteredLightingFrame.shadowDescriptorCount, shadowDescriptorCapacity );
	stats.uploadedLights = uploadedLights;
	stats.uploadedProbes = uploadedProbes;
	stats.uploadedShadowDescriptors = uploadedShadowDescriptors;
	stats.probeFrameGeneration = R_ModernClusteredLighting_PublishedProbeFrameGeneration(
		rg_clusteredLightingFrame.probeSetComplete, uploadedProbes,
		rg_clusteredLightingFrame.probeCount, R_ModernClusteredLighting_ProbeAtlasReady(),
		R_ModernClusteredLighting_ProbeAtlasFrameReady(),
		R_ModernClusteredLighting_ProbeAtlasFrameGeneration() );
	stats.probeFrameReady = stats.probeFrameGeneration != 0u;
	rg_clusteredLightingFrame.probeFrameGeneration = stats.probeFrameGeneration;
	stats.uploadedClusters = Min( rg_clusteredLightingFrame.clusterCount, MODERN_CLUSTER_MAX_CLUSTERS );
	stats.uploadedGridIndexRecords = Min( rg_clusteredLightingFrame.indexRecordCount, indexRecordCapacity );
	modernClusterGridGpuParams_t params;
	if ( rg_clusteredLightingFrame.gridCount > 0 ) {
		R_ModernClusteredLighting_BuildGridParams( rg_clusteredLightingFrame.grids[0], stats, params );
	} else {
		memset( &params, 0, sizeof( params ) );
	}

	idList<modernClusterLightGpuRecord_t> &lightRecords = rg_clusteredLightingFrame.lightGpuRecords;
	// Prefix-sized fills and uploads on both paths: the full-capacity UBO/SSBO
	// storage allocated at init keeps its binding ranges, glBufferSubData just
	// writes this frame's prefix. Records beyond the counts are unreachable by
	// contract (headers carry first/count, flat light indices are filtered
	// against uploadedLights at fill time, and the GLSL fetch helpers clamp to
	// capacity) - the SSBO path has always worked this way over a stale tail.
	const int lightUploadRecords = Max( uploadedLights, 1 );
	lightRecords.SetNum( lightUploadRecords, false );
	memset( lightRecords.Ptr(), 0, sizeof( modernClusterLightGpuRecord_t ) * lightUploadRecords );
	for ( int i = 0; i < uploadedLights; ++i ) {
		const modernClusterLightRecord_t &src = rg_clusteredLightingFrame.lights[i];
		modernClusterLightGpuRecord_t &dst = lightRecords[i];
		dst.positionRadius[0] = src.cameraOrigin.x;
		dst.positionRadius[1] = src.cameraOrigin.y;
		dst.positionRadius[2] = src.cameraOrigin.z;
		dst.positionRadius[3] = src.radius;
		dst.worldOriginRadius[0] = src.worldOrigin.x;
		dst.worldOriginRadius[1] = src.worldOrigin.y;
		dst.worldOriginRadius[2] = src.worldOrigin.z;
		dst.worldOriginRadius[3] = src.radius;
		dst.colorType[0] = src.color.x;
		dst.colorType[1] = src.color.y;
		dst.colorType[2] = src.color.z;
		dst.colorType[3] = static_cast<float>( src.type );
		dst.scissorDepth[0] = static_cast<float>( src.scissor.x1 );
		dst.scissorDepth[1] = static_cast<float>( src.scissor.y1 );
		dst.scissorDepth[2] = static_cast<float>( src.scissor.x2 );
		dst.scissorDepth[3] = static_cast<float>( src.scissor.y2 );
		dst.flags[0] = static_cast<float>( src.flags );
		dst.flags[1] = static_cast<float>( src.lightDefIndex );
		dst.flags[2] = static_cast<float>( src.shadowDescriptorIndex );
		dst.flags[3] = static_cast<float>( src.shadowPolicy );
		dst.depthRange[0] = src.descriptor.depthRange[0];
		dst.depthRange[1] = src.descriptor.depthRange[1];
		dst.depthRange[2] = src.descriptor.depthRange[2];
		dst.depthRange[3] = src.descriptor.depthRange[3];
		dst.falloff[0] = src.descriptor.falloff[0];
		dst.falloff[1] = src.descriptor.falloff[1];
		dst.falloff[2] = src.descriptor.falloff[2];
		dst.falloff[3] = src.descriptor.falloff[3];
		memcpy( dst.projectS, src.descriptor.projectS, sizeof( dst.projectS ) );
		memcpy( dst.projectT, src.descriptor.projectT, sizeof( dst.projectT ) );
		memcpy( dst.projectQ, src.descriptor.projectQ, sizeof( dst.projectQ ) );
		memcpy( dst.falloffRect, src.descriptor.falloffAtlasRect, sizeof( dst.falloffRect ) );
		memcpy( dst.projectionRect, src.descriptor.projectionAtlasRect, sizeof( dst.projectionRect ) );
	}

	idList<modernSpecularProbeGpuRecord_t> &probeRecords = rg_clusteredLightingFrame.probeGpuRecords;
	probeRecords.SetNum( RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS, false );
	memset( probeRecords.Ptr(), 0,
		sizeof( modernSpecularProbeGpuRecord_t ) * RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS );
	for ( int i = 0; i < uploadedProbes; ++i ) {
		const modernSpecularProbeRecord_t &src = rg_clusteredLightingFrame.probes[i];
		modernSpecularProbeGpuRecord_t &dst = probeRecords[i];
		R_ModernClusteredLighting_PackProbe( src, stats.probeFrameGeneration, dst );
	}

	idList<modernClusterShadowDescriptorGpuRecord_t> &shadowRecords = rg_clusteredLightingFrame.shadowGpuRecords;
	const int shadowUploadRecords = Max( uploadedShadowDescriptors, 1 );
	shadowRecords.SetNum( shadowUploadRecords, false );
	// FillShadowDescriptorGpuRecord memsets each record it fills, so only clear
	// the padding tail (present only when no shadow descriptors were uploaded).
	if ( shadowUploadRecords > uploadedShadowDescriptors ) {
		memset( shadowRecords.Ptr() + uploadedShadowDescriptors, 0,
			sizeof( modernClusterShadowDescriptorGpuRecord_t ) * ( shadowUploadRecords - uploadedShadowDescriptors ) );
	}
	for ( int i = 0; i < uploadedShadowDescriptors; ++i ) {
		R_ModernClusteredLighting_FillShadowDescriptorGpuRecord( shadowRecords[i], rg_clusteredLightingFrame.shadowDescriptors[i] );
	}

	idList<modernClusterIndexGpuRecord_t> &indexRecords = rg_clusteredLightingFrame.indexGpuRecords;
	const int indexUploadRecords = Max( stats.uploadedGridIndexRecords, 1 );
	indexRecords.SetNum( indexUploadRecords, false );
	// The record is exactly four GLuint lanes; 0xff in every byte is the
	// all-lanes-invalid (0xffffffff) sentinel, so one memset seeds them all.
	memset( indexRecords.Ptr(), 0xff, sizeof( modernClusterIndexGpuRecord_t ) * indexUploadRecords );
	stats.uploadedReferences = 0;
	const bool seedComputeBinning = R_ModernClusteredLighting_UseComputeBinningPath();
	for ( int gridIndex = 0; gridIndex < rg_clusteredLightingFrame.gridCount; ++gridIndex ) {
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[gridIndex];
		for ( int localClusterIndex = 0; localClusterIndex < grid.clusterCount; ++localClusterIndex ) {
			const int globalClusterIndex = grid.clusterOffset + localClusterIndex;
			if ( globalClusterIndex < 0 || globalClusterIndex >= rg_clusteredLightingFrame.clusterCount ) {
				continue;
			}
			const modernClusterRecord_t &cluster = rg_clusteredLightingFrame.clusters[globalClusterIndex];
			const int headerRecord = grid.clusterRecordOffset + localClusterIndex;
			if ( headerRecord < 0 || headerRecord >= indexUploadRecords ) {
				continue;
			}
			if ( seedComputeBinning ) {
				indexRecords[headerRecord].indices[0] = 0u;
				indexRecords[headerRecord].indices[1] = 0u;
				indexRecords[headerRecord].indices[2] = 0u;
				indexRecords[headerRecord].indices[3] = 0u;
			} else {
				indexRecords[headerRecord].indices[0] = static_cast<GLuint>( Max( 0, cluster.firstLightIndex ) );
				indexRecords[headerRecord].indices[1] = static_cast<GLuint>( Max( 0, cluster.uploadedLightCount ) );
				R_ModernClusteredLighting_FillProbeHeader( indexRecords[headerRecord], cluster );
			}
		}
	}
	if ( seedComputeBinning ) {
		stats.uploadedReferences = rg_clusteredLightingFrame.clusterLightIndices.Num();
	} else {
		for ( int i = 0; i < rg_clusteredLightingFrame.clusterLightIndices.Num(); ++i ) {
			const int recordIndex = rg_clusteredLightingFrame.clusterRecordCount + i / 4;
			if ( recordIndex < 0 || recordIndex >= indexUploadRecords ) {
				continue;
			}
			const GLuint lightIndex = rg_clusteredLightingFrame.clusterLightIndices[i];
			if ( lightIndex < static_cast<GLuint>( uploadedLights ) ) {
				indexRecords[recordIndex].indices[i & 3] = lightIndex;
				stats.uploadedReferences++;
			}
		}
	}
	stats.lossless = stats.lossless
		&& stats.uploadedLights == stats.lightCount
		&& stats.uploadedReferences == stats.lightReferences
		&& stats.uploadedShadowDescriptors == stats.shadowDescriptorCount
		&& stats.uploadedGridIndexRecords == rg_clusteredLightingFrame.indexRecordCount;

	R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingParamsUBO, 0, sizeof( params ), &params );
	R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingSpecularProbesUBO, 0,
		sizeof( modernSpecularProbeGpuRecord_t ) * RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS,
		probeRecords.Ptr() );
	rg_clusteredLightingBoundGridIndex = rg_clusteredLightingFrame.gridCount > 0 ? 0 : -1;
	if ( useShaderStorage ) {
		R_ModernClusteredLighting_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_clusteredLightingLightsSSBO, 0, sizeof( modernClusterLightGpuRecord_t ) * lightUploadRecords, lightRecords.Ptr() );
		R_ModernClusteredLighting_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_clusteredLightingIndicesSSBO, 0, sizeof( modernClusterIndexGpuRecord_t ) * indexUploadRecords, indexRecords.Ptr() );
		R_ModernClusteredLighting_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_clusteredLightingShadowDescriptorsSSBO, 0, sizeof( modernClusterShadowDescriptorGpuRecord_t ) * shadowUploadRecords, shadowRecords.Ptr() );
	} else {
		R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingLightsUBO, 0, sizeof( modernClusterLightGpuRecord_t ) * lightUploadRecords, lightRecords.Ptr() );
		R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingIndicesUBO, 0, sizeof( modernClusterIndexGpuRecord_t ) * indexUploadRecords, indexRecords.Ptr() );
		R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingShadowDescriptorsUBO, 0, sizeof( modernClusterShadowDescriptorGpuRecord_t ) * shadowUploadRecords, shadowRecords.Ptr() );
	}
	R_ModernClusteredLighting_BindGpuBuffers( useShaderStorage );
	if ( seedComputeBinning ) {
		R_ModernClusteredLighting_DispatchComputeBinning( stats );
	} else {
		R_ModernClusteredLighting_SetStatus( stats, stats.lossless ? "uploaded-csr" : "uploaded-csr-lossy" );
	}

	stats.bufferUploads += 5;
	stats.buffersReady = true;
	stats.shadowDescriptorBufferReady = true;
	stats.probeBufferReady = true;
	stats.uboFallbackReady = !useShaderStorage;
	return true;
}

static void R_ModernClusteredLighting_ColorForCluster( const modernClusterRecord_t &cluster, int debugMode, modernClusterDebugPixel_t &pixel ) {
	const int count = cluster.lightCount;
	pixel.r = pixel.g = pixel.b = 0;
	pixel.a = 255;
	if ( debugMode == RENDERER_CLUSTER_DEBUG_OVERFLOW ) {
		pixel.r = cluster.overflow ? 255 : 18;
		pixel.g = cluster.overflow ? 32 : 18;
		pixel.b = cluster.overflow ? 32 : 18;
		return;
	}
	if ( debugMode == RENDERER_CLUSTER_DEBUG_OCCUPANCY ) {
		const unsigned char v = static_cast<unsigned char>( idMath::ClampInt( 0, 255, count * 64 ) );
		pixel.r = count > 0 ? 16 : 0;
		pixel.g = v;
		pixel.b = count > 0 ? 80 : 0;
		return;
	}
	const int scaled = idMath::ClampInt( 0, 255, count * 64 );
	pixel.r = static_cast<unsigned char>( scaled );
	pixel.g = static_cast<unsigned char>( count > 1 ? Min( 255, 64 + scaled / 2 ) : scaled / 2 );
	pixel.b = static_cast<unsigned char>( count == 0 ? 32 : Max( 0, 192 - scaled ) );
}

static bool R_ModernClusteredLighting_UpdateDebugTexture( rendererClusteredLightingStats_t &stats ) {
	if ( r_rendererClusterDebug.GetInteger() <= 0 || rg_clusteredLightingFrame.gridCount <= 0 ) {
		return false;
	}
	const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[0];
	const int width = grid.tileCountX * grid.sliceCountZ;
	const int height = grid.tileCountY;
	if ( width <= 0 || height <= 0 || !R_ModernClusteredLighting_EnsureDebugTexture( width, height ) ) {
		return false;
	}
	static idList<modernClusterDebugPixel_t> pixels;
	pixels.SetNum( width * height, false );
	memset( pixels.Ptr(), 0, sizeof( modernClusterDebugPixel_t ) * width * height );
	const int debugMode = idMath::ClampInt( RENDERER_CLUSTER_DEBUG_OCCUPANCY, RENDERER_CLUSTER_DEBUG_OVERFLOW, r_rendererClusterDebug.GetInteger() );
	for ( int z = 0; z < grid.sliceCountZ; ++z ) {
		for ( int y = 0; y < grid.tileCountY; ++y ) {
			for ( int x = 0; x < grid.tileCountX; ++x ) {
				const int clusterIndex = R_ModernClusteredLighting_ClusterIndex( grid, x, y, z );
				const int pixelIndex = y * width + z * grid.tileCountX + x;
				R_ModernClusteredLighting_ColorForCluster( rg_clusteredLightingFrame.clusters[clusterIndex], debugMode, pixels[pixelIndex] );
			}
		}
	}
	{
		idGLPixelTransferScope pixelTransfer;
		R_GLStateCache().ActiveTextureUnit( 0 );
		R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, rg_clusteredLightingDebugTexture );
		glTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.Ptr() );
		R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	}
	stats.debugTextureReady = true;
	return true;
}

static void R_ModernClusteredLighting_BuildGridParams( const modernClusterGridRecord_t &grid, const rendererClusteredLightingStats_t &stats, modernClusterGridGpuParams_t &params ) {
	memset( &params, 0, sizeof( params ) );
	params.grid[0] = static_cast<float>( grid.tileCountX );
	params.grid[1] = static_cast<float>( grid.tileCountY );
	params.grid[2] = static_cast<float>( grid.sliceCountZ );
	params.grid[3] = static_cast<float>( Max( 1, grid.maxLightsPerCluster ) );
	params.depth[0] = grid.nearZ;
	params.depth[1] = grid.farZ;
	params.depth[2] = grid.farZ > grid.nearZ ? 1.0f / ( grid.farZ - grid.nearZ ) : 1.0f;
	params.depth[3] = Max( 0.0001f, idMath::Log( grid.farZ / Max( 0.01f, grid.nearZ ) ) );
	params.viewport[0] = static_cast<float>( grid.width );
	params.viewport[1] = static_cast<float>( grid.height );
	params.viewport[2] = static_cast<float>( grid.indexRecordOffset );
	params.viewport[3] = static_cast<float>( grid.clusterRecordOffset );
	params.counts[0] = static_cast<float>( stats.uploadedLights );
	params.counts[1] = static_cast<float>( grid.clusterCount );
	params.counts[2] = static_cast<float>( stats.activeClusters );
	params.counts[3] = static_cast<float>( stats.uploadedShadowDescriptors );
	if ( grid.viewDef != NULL ) {
		params.viewToWorldX[0] = grid.viewDef->renderView.viewaxis[1].x;
		params.viewToWorldX[1] = grid.viewDef->renderView.viewaxis[1].y;
		params.viewToWorldX[2] = grid.viewDef->renderView.viewaxis[1].z;
		params.viewToWorldY[0] = grid.viewDef->renderView.viewaxis[2].x;
		params.viewToWorldY[1] = grid.viewDef->renderView.viewaxis[2].y;
		params.viewToWorldY[2] = grid.viewDef->renderView.viewaxis[2].z;
		params.viewToWorldZ[0] = grid.viewDef->renderView.viewaxis[0].x;
		params.viewToWorldZ[1] = grid.viewDef->renderView.viewaxis[0].y;
		params.viewToWorldZ[2] = grid.viewDef->renderView.viewaxis[0].z;
		// column-major GL projection: [0]=m00, [5]=m11, [8]=m20, [9]=m21,
		// [10]=m22, [14]=m32
		params.projection[0] = grid.viewDef->projectionMatrix[0];
		params.projection[1] = grid.viewDef->projectionMatrix[5];
		params.projection[2] = grid.viewDef->projectionMatrix[8];
		params.projection[3] = grid.viewDef->projectionMatrix[9];
		params.projectionDepth[0] = grid.viewDef->projectionMatrix[10];
		params.projectionDepth[1] = grid.viewDef->projectionMatrix[14];
	} else {
		params.viewToWorldX[0] = 1.0f;
		params.viewToWorldY[1] = 1.0f;
		params.viewToWorldZ[2] = 1.0f;
		params.projection[0] = 1.0f;
		params.projection[1] = 1.0f;
		params.projectionDepth[0] = -1.0f;
		params.projectionDepth[1] = -2.0f * Max( 0.25f, grid.nearZ );
	}
	params.projectionDepth[2] = static_cast<float>( stats.uploadedProbes );
	params.projectionDepth[3] = static_cast<float>( stats.probeFrameGeneration );
}

static void R_ModernClusteredLighting_PackProbeViews( unsigned int exactGeneration,
		std::vector<rendererSpecularProbeView_t> &views );

bool R_ModernClusteredLighting_PrepareProbes( const idScenePacketFrame &packetFrame,
		rendererProbeAtlasAcquire_t acquire, std::uint64_t generation,
		std::vector<rendererSpecularProbeView_t> &views, rendererClusteredLightingStats_t &stats ) {
	views.clear();
	memset( &stats, 0, sizeof( stats ) );
	if ( acquire == NULL || generation == 0 ) { return false; }
	R_ModernClusteredLighting_BuildFrame( packetFrame, true, stats, acquire );
	if ( !stats.frameValid ) { return false; }
	const unsigned int exactGeneration = R_ModernClusteredLighting_ProbeGenerationExact( generation );
	stats.uploadedProbes = stats.probeCount;
	stats.probeFrameGeneration = exactGeneration;
	stats.probeFrameReady = true;
	R_ModernClusteredLighting_PackProbeViews( exactGeneration, views );
	return true;
}

bool R_ModernClusteredLighting_ExportProbeViews( std::uint64_t generation,
		std::vector<rendererSpecularProbeView_t> &views ) {
	views.clear();
	// A frame stays valid for its lights when its probe set is incomplete or
	// overflows; the executor then publishes no probe frame and every view
	// falls back to the analytic environment. Adopters follow that verdict.
	if ( generation == 0 || !rg_clusteredLightingStats.frameValid || rg_clusteredLightingStats.probeCount <= 0
			|| !rg_clusteredLightingStats.probeFrameReady ) {
		return false;
	}
	R_ModernClusteredLighting_PackProbeViews( R_ModernClusteredLighting_ProbeGenerationExact( generation ), views );
	return true;
}

static void R_ModernClusteredLighting_PackProbeViews( unsigned int exactGeneration,
		std::vector<rendererSpecularProbeView_t> &views ) {
	for ( int g = 0; g < rg_clusteredLightingFrame.gridCount; ++g ) {
		const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[g];
		if ( grid.viewDef == NULL || grid.probeCount <= 0 || grid.clusterCount <= 0 ) { continue; }
		const int maxGridProbes = Min( grid.probeCount, RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS );
		if ( grid.firstProbe < 0 || grid.firstProbe + maxGridProbes > rg_clusteredLightingFrame.probeCount
				|| grid.clusterOffset < 0
				|| grid.clusterOffset + grid.clusterCount > rg_clusteredLightingFrame.clusters.Num() ) {
			continue;
		}
		rendererSpecularProbeView_t view = {};
		view.viewDef = grid.viewDef;
		view.grid[0] = float( grid.tileCountX );
		view.grid[1] = float( grid.tileCountY );
		view.grid[2] = float( grid.sliceCountZ );
		view.grid[3] = float( maxGridProbes );
		view.depth[0] = grid.nearZ;
		view.depth[1] = grid.farZ;
		view.depth[2] = Max( 0.0001f, idMath::Log( grid.farZ / Max( 0.01f, grid.nearZ ) ) );
		view.depth[3] = float( exactGeneration );
		memcpy( view.viewOrigin, grid.viewDef->renderView.vieworg.ToFloatPtr(), 3 * sizeof( float ) );
		for ( int axis = 0; axis < 3; ++axis ) {
			memcpy( view.worldToView[axis], grid.viewDef->renderView.viewaxis[( axis + 1 ) % 3].ToFloatPtr(), 3 * sizeof( float ) );
		}
		view.projection[0] = grid.viewDef->projectionMatrix[0];
		view.projection[1] = grid.viewDef->projectionMatrix[5];
		view.projection[2] = grid.viewDef->projectionMatrix[8];
		view.projection[3] = grid.viewDef->projectionMatrix[9];
		for ( int i = 0; i < maxGridProbes; ++i ) {
			R_ModernClusteredLighting_PackProbe( rg_clusteredLightingFrame.probes[grid.firstProbe + i],
				exactGeneration, view.records[i] );
		}
		view.indices.resize( grid.clusterCount * RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER );
		for ( int c = 0; c < grid.clusterCount; ++c ) {
			const modernClusterRecord_t &cluster = rg_clusteredLightingFrame.clusters[grid.clusterOffset + c];
			for ( int i = 0; i < RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER; ++i ) {
				const int index = cluster.probes[i].probeIndex - grid.firstProbe;
				view.indices[c * 2 + i] = index >= 0 && index < maxGridProbes ? std::uint32_t( index ) : 0xffffffffu;
			}
		}
		views.push_back( view );
	}
}

void R_ModernClusteredLighting_Init( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	rg_clusteredLightingCaps = caps;
	rg_clusteredLightingFeatures = features;
	rg_clusteredLightingAvailable = features.modernBaseline && caps.hasUBO && caps.hasVAO && glBindBufferBase != NULL;
	rg_clusteredLightingShaderStorageAvailable = rg_clusteredLightingAvailable && features.gpuDriven && caps.hasSSBO;
	if ( !rg_clusteredLightingAvailable ) {
		memset( &rg_clusteredLightingStats, 0, sizeof( rg_clusteredLightingStats ) );
		R_ModernClusteredLighting_SetStatus( rg_clusteredLightingStats, "unavailable" );
		return;
	}

	const int paramsBytes = sizeof( modernClusterGridGpuParams_t );
	const int lightBytes = sizeof( modernClusterLightGpuRecord_t ) * MODERN_CLUSTER_MAX_LIGHTS_UBO;
	const int indexBytes = sizeof( modernClusterIndexGpuRecord_t ) * MODERN_CLUSTER_MAX_INDEX_RECORDS_UBO;
	const int shadowDescriptorBytes = sizeof( modernClusterShadowDescriptorGpuRecord_t ) * MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_UBO;
	const int probeBytes = sizeof( modernSpecularProbeGpuRecord_t ) * RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
	if ( !R_ModernClusteredLighting_CreateBuffer( GL_UNIFORM_BUFFER, paramsBytes, rg_clusteredLightingParamsUBO, "Modern clustered lighting grid params UBO" ) ||
		!R_ModernClusteredLighting_CreateBuffer( GL_UNIFORM_BUFFER, lightBytes, rg_clusteredLightingLightsUBO, "Modern clustered lighting light records UBO" ) ||
		!R_ModernClusteredLighting_CreateBuffer( GL_UNIFORM_BUFFER, indexBytes, rg_clusteredLightingIndicesUBO, "Modern clustered lighting indices UBO" ) ||
		!R_ModernClusteredLighting_CreateBuffer( GL_UNIFORM_BUFFER, shadowDescriptorBytes, rg_clusteredLightingShadowDescriptorsUBO, "Modern clustered lighting shadow descriptors UBO" ) ||
		!R_ModernClusteredLighting_CreateBuffer( GL_UNIFORM_BUFFER, probeBytes, rg_clusteredLightingSpecularProbesUBO, "Modern clustered lighting specular probe records UBO" ) ) {
		R_ModernClusteredLighting_Shutdown();
		R_ModernClusteredLighting_SetStatus( rg_clusteredLightingStats, "buffer-init-failed" );
		return;
	}
	if ( rg_clusteredLightingShaderStorageAvailable ) {
		const int ssboLightBytes = sizeof( modernClusterLightGpuRecord_t ) * MODERN_CLUSTER_MAX_LIGHTS_SSBO;
		const int ssboIndexBytes = sizeof( modernClusterIndexGpuRecord_t ) * MODERN_CLUSTER_MAX_INDEX_RECORDS_SSBO;
		const int ssboShadowDescriptorBytes = sizeof( modernClusterShadowDescriptorGpuRecord_t ) * MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_SSBO;
		if ( !R_ModernClusteredLighting_CreateBuffer( GL_SHADER_STORAGE_BUFFER, ssboLightBytes, rg_clusteredLightingLightsSSBO, "Modern clustered lighting light records SSBO" ) ||
			!R_ModernClusteredLighting_CreateBuffer( GL_SHADER_STORAGE_BUFFER, ssboIndexBytes, rg_clusteredLightingIndicesSSBO, "Modern clustered lighting indices SSBO" ) ||
			!R_ModernClusteredLighting_CreateBuffer( GL_SHADER_STORAGE_BUFFER, ssboShadowDescriptorBytes, rg_clusteredLightingShadowDescriptorsSSBO, "Modern clustered lighting shadow descriptors SSBO" ) ) {
			R_ModernClusteredLighting_Shutdown();
			R_ModernClusteredLighting_SetStatus( rg_clusteredLightingStats, "ssbo-init-failed" );
			return;
		}
		rg_clusteredLightingComputeProgram = R_ModernClusteredLighting_CompileComputeBinningProgram();
		if ( rg_clusteredLightingComputeProgram != 0 ) {
			R_GLDebug_LabelProgram( rg_clusteredLightingComputeProgram, "Modern clustered lighting compute binning" );
		}
	}
	if ( glGenVertexArrays != NULL ) {
		glGenVertexArrays( 1, &rg_clusteredLightingDebugVAO );
		if ( rg_clusteredLightingDebugVAO != 0 ) {
			R_GLDebug_LabelVertexArray( rg_clusteredLightingDebugVAO, "Modern clustered lighting debug VAO" );
		}
	}
	rg_clusteredLightingDebugProgram = R_ModernClusteredLighting_CompileDebugProgram();
	if ( rg_clusteredLightingDebugProgram != 0 ) {
		R_GLDebug_LabelProgram( rg_clusteredLightingDebugProgram, "Modern clustered lighting debug overlay" );
	}
	rg_clusteredLightingInitialized = true;
	memset( &rg_clusteredLightingStats, 0, sizeof( rg_clusteredLightingStats ) );
	rg_clusteredLightingStats.available = true;
	rg_clusteredLightingStats.initialized = true;
	rg_clusteredLightingStats.buffersReady = true;
	rg_clusteredLightingStats.shadowDescriptorBufferReady = true;
	rg_clusteredLightingStats.probeBufferReady = true;
	rg_clusteredLightingStats.shaderStorageReady = R_ModernClusteredLighting_UseShaderStoragePath();
	rg_clusteredLightingStats.computeBinningReady = R_ModernClusteredLighting_UseComputeBinningPath();
	rg_clusteredLightingStats.uboFallbackReady = !rg_clusteredLightingStats.shaderStorageReady;
	rg_clusteredLightingStats.lightCapacity = R_ModernClusteredLighting_LightCapacity();
	rg_clusteredLightingStats.indexRecordCapacity = R_ModernClusteredLighting_IndexRecordCapacity();
	rg_clusteredLightingStats.shadowDescriptorCapacity = R_ModernClusteredLighting_ShadowDescriptorCapacity();
	rg_clusteredLightingStats.probeCapacity = RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
	rg_clusteredLightingStats.debugOverlayReady = rg_clusteredLightingDebugProgram != 0 && rg_clusteredLightingDebugVAO != 0;
	rg_clusteredLightingStats.paramsUBOBytes = paramsBytes;
	rg_clusteredLightingStats.lightsUBOBytes = sizeof( modernClusterLightGpuRecord_t ) * rg_clusteredLightingStats.lightCapacity;
	rg_clusteredLightingStats.indicesUBOBytes = sizeof( modernClusterIndexGpuRecord_t ) * rg_clusteredLightingStats.indexRecordCapacity;
	rg_clusteredLightingStats.shadowDescriptorBytes = sizeof( modernClusterShadowDescriptorGpuRecord_t ) * rg_clusteredLightingStats.shadowDescriptorCapacity;
	rg_clusteredLightingStats.probeUBOBytes = probeBytes;
	R_ModernClusteredLighting_SetStatus( rg_clusteredLightingStats, "initialized" );
}

void R_ModernClusteredLighting_Shutdown( void ) {
	GLuint buffers[8];
	int numBuffers = 0;
	if ( rg_clusteredLightingParamsUBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingParamsUBO;
	}
	if ( rg_clusteredLightingLightsUBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingLightsUBO;
	}
	if ( rg_clusteredLightingIndicesUBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingIndicesUBO;
	}
	if ( rg_clusteredLightingShadowDescriptorsUBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingShadowDescriptorsUBO;
	}
	if ( rg_clusteredLightingSpecularProbesUBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingSpecularProbesUBO;
	}
	if ( rg_clusteredLightingLightsSSBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingLightsSSBO;
	}
	if ( rg_clusteredLightingIndicesSSBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingIndicesSSBO;
	}
	if ( rg_clusteredLightingShadowDescriptorsSSBO != 0 ) {
		buffers[numBuffers++] = rg_clusteredLightingShadowDescriptorsSSBO;
	}
	if ( numBuffers > 0 ) {
		if ( glConfig.isInitialized && glDeleteBuffers != NULL ) {
			glDeleteBuffers( numBuffers, buffers );
		}
		for ( int i = 0; i < numBuffers; ++i ) {
			R_GLStateCache().NotifyBufferDeleted( buffers[i] );
		}
	}
	if ( rg_clusteredLightingDebugTexture != 0 ) {
		if ( glConfig.isInitialized && glDeleteTextures != NULL ) {
			glDeleteTextures( 1, &rg_clusteredLightingDebugTexture );
		}
		R_GLStateCache().NotifyTextureDeleted( rg_clusteredLightingDebugTexture );
	}
	if ( rg_clusteredLightingDebugProgram != 0 ) {
		if ( glConfig.isInitialized && glDeleteProgram != NULL ) {
			glDeleteProgram( rg_clusteredLightingDebugProgram );
		}
		R_GLStateCache().NotifyProgramDeleted( rg_clusteredLightingDebugProgram );
	}
	if ( rg_clusteredLightingComputeProgram != 0 ) {
		if ( glConfig.isInitialized && glDeleteProgram != NULL ) {
			glDeleteProgram( rg_clusteredLightingComputeProgram );
		}
		R_GLStateCache().NotifyProgramDeleted( rg_clusteredLightingComputeProgram );
	}
	if ( rg_clusteredLightingDebugVAO != 0 ) {
		if ( glConfig.isInitialized && glDeleteVertexArrays != NULL ) {
			glDeleteVertexArrays( 1, &rg_clusteredLightingDebugVAO );
		}
		R_GLStateCache().NotifyVertexArrayDeleted( rg_clusteredLightingDebugVAO );
	}
	R_ModernClusteredLighting_ClearDecalStorage( rg_clusteredDecalFrame );
	R_ModernClusteredLighting_ClearDecalStorage( rg_clusteredDecalPrepareScratch );
	R_ModernClusteredLighting_ClearDecalStorage( rg_clusteredDecalSealScratch );
	rg_clusteredLightingParamsUBO = 0;
	rg_clusteredLightingLightsUBO = 0;
	rg_clusteredLightingIndicesUBO = 0;
	rg_clusteredLightingShadowDescriptorsUBO = 0;
	rg_clusteredLightingSpecularProbesUBO = 0;
	rg_clusteredLightingLightsSSBO = 0;
	rg_clusteredLightingIndicesSSBO = 0;
	rg_clusteredLightingShadowDescriptorsSSBO = 0;
	rg_clusteredLightingComputeProgram = 0;
	rg_clusteredLightingDebugTexture = 0;
	rg_clusteredLightingDebugProgram = 0;
	rg_clusteredLightingDebugVAO = 0;
	rg_clusteredLightingComputeModeLocation = -1;
	rg_clusteredLightingComputeLightRangeLocation = -1;
	rg_clusteredLightingComputeFlatRangeLocation = -1;
	rg_clusteredLightingDebugTextureWidth = 0;
	rg_clusteredLightingDebugTextureHeight = 0;
	rg_clusteredLightingInitialized = false;
	rg_clusteredLightingAvailable = false;
	rg_clusteredLightingShaderStorageAvailable = false;
	R_ModernClusteredLighting_ResetFrameData();
	memset( &rg_clusteredLightingStats, 0, sizeof( rg_clusteredLightingStats ) );
	R_ModernClusteredLighting_SetStatus( rg_clusteredLightingStats, "off" );
}

void R_ModernClusteredLighting_PrepareFrame( const idScenePacketFrame &packetFrame, bool requested ) {
	R_ModernClusteredLighting_BuildFrame( packetFrame, requested || r_rendererClusterDebug.GetInteger() > 0, rg_clusteredLightingStats );
	R_ModernClusteredLighting_UploadBuffers( rg_clusteredLightingStats );
	R_ModernClusteredLighting_UpdateDebugTexture( rg_clusteredLightingStats );
	R_RendererMetrics_RecordClusteredLighting( rg_clusteredLightingStats );
	if ( r_rendererMetrics.GetInteger() >= 2 && rg_clusteredLightingStats.requested ) {
		common->Printf(
			"clusteredLighting status=%s requested=%d valid=%d grids=%d scenes=%d lights=%d point=%d projected=%d fog=%d ambient=%d blend=%d special=%d shadow(mapped=%d fallback=%d skipped=%d descriptors=%d uploaded=%d buffer=%d receiverBlocked=%d) clusters=%d active=%d refs=%d uploaded(l=%d c=%d r=%d idx=%d) csr=%d records(h=%d flat=%d cap=%d) compute=%d/%d dispatch=%d spill=%d/%d unsampled=%d lossy=%d/%d lossless=%d overflow=%d/%d overflowRefs=%d maxCluster=%d/%d groups=%d grid=%dx%dx%d z=%d..%d ubo=%d ssbo=%d buffers=%d caps(l=%d idx=%d sh=%d) bytes(params=%d lights=%d indices=%d shadow=%d) switches=%d bindFail=%d debug=%d/%d debugTrunc=%d source='%s' build=%dms uploads=%d\n",
			rg_clusteredLightingStats.status,
			rg_clusteredLightingStats.requested ? 1 : 0,
			rg_clusteredLightingStats.frameValid ? 1 : 0,
			rg_clusteredLightingStats.gridCount,
			rg_clusteredLightingStats.sceneCount,
			rg_clusteredLightingStats.lightCount,
			rg_clusteredLightingStats.pointLights,
			rg_clusteredLightingStats.projectedLights,
			rg_clusteredLightingStats.fogLights,
			rg_clusteredLightingStats.ambientLights,
			rg_clusteredLightingStats.blendLights,
			rg_clusteredLightingStats.specialLights,
			rg_clusteredLightingStats.shadowMappedLights,
			rg_clusteredLightingStats.shadowFallbackLights,
			rg_clusteredLightingStats.shadowSkippedLights,
			rg_clusteredLightingStats.shadowDescriptorCount,
			rg_clusteredLightingStats.uploadedShadowDescriptors,
			rg_clusteredLightingStats.shadowDescriptorBufferReady ? 1 : 0,
			rg_clusteredLightingStats.shadowReceiverBlockedLights,
			rg_clusteredLightingStats.clusterCount,
			rg_clusteredLightingStats.activeClusters,
			rg_clusteredLightingStats.lightReferences,
			rg_clusteredLightingStats.uploadedLights,
			rg_clusteredLightingStats.uploadedClusters,
			rg_clusteredLightingStats.uploadedReferences,
			rg_clusteredLightingStats.uploadedGridIndexRecords,
			rg_clusteredLightingStats.csrReady ? 1 : 0,
			rg_clusteredLightingStats.clusterRecordCount,
			rg_clusteredLightingStats.flatIndexRecordCount,
			rg_clusteredLightingStats.flatIndexReferenceCapacity,
			rg_clusteredLightingStats.computeBinningReady ? 1 : 0,
			rg_clusteredLightingStats.computeBinningExecuted ? 1 : 0,
			rg_clusteredLightingStats.computeBinningDispatches,
			rg_clusteredLightingStats.spillClusters,
			rg_clusteredLightingStats.spillReferences,
			rg_clusteredLightingStats.unsampledSpillReferences,
			rg_clusteredLightingStats.lossyClusters,
			rg_clusteredLightingStats.lossyReferences,
			rg_clusteredLightingStats.lossless ? 1 : 0,
			rg_clusteredLightingStats.overflow ? 1 : 0,
			rg_clusteredLightingStats.overflowClusters,
			rg_clusteredLightingStats.overflowReferences,
			rg_clusteredLightingStats.maxLightsInCluster,
			rg_clusteredLightingStats.maxLightsPerCluster,
			rg_clusteredLightingStats.indexGroupsPerCluster,
			rg_clusteredLightingStats.tileCountX,
			rg_clusteredLightingStats.tileCountY,
			rg_clusteredLightingStats.sliceCountZ,
			rg_clusteredLightingStats.nearZ,
			rg_clusteredLightingStats.farZ,
			rg_clusteredLightingStats.uboFallbackReady ? 1 : 0,
			rg_clusteredLightingStats.shaderStorageReady ? 1 : 0,
			rg_clusteredLightingStats.buffersReady ? 1 : 0,
			rg_clusteredLightingStats.lightCapacity,
			rg_clusteredLightingStats.indexRecordCapacity,
			rg_clusteredLightingStats.shadowDescriptorCapacity,
			rg_clusteredLightingStats.paramsUBOBytes,
			rg_clusteredLightingStats.lightsUBOBytes,
			rg_clusteredLightingStats.indicesUBOBytes,
			rg_clusteredLightingStats.shadowDescriptorBytes,
			rg_clusteredLightingStats.gridSwitches,
			rg_clusteredLightingStats.gridBindFailures,
			rg_clusteredLightingStats.debugOverlayReady ? 1 : 0,
			rg_clusteredLightingStats.debugMode,
			rg_clusteredLightingStats.debugStringTruncations,
			rg_clusteredLightingStats.debugStringTruncationSource,
			rg_clusteredLightingStats.buildMsec,
			rg_clusteredLightingStats.bufferUploads );
	}
}

void R_ModernClusteredLighting_DrawDebugOverlay( void ) {
	const int debugMode = r_rendererClusterDebug.GetInteger();
	if ( debugMode <= 0 || rg_clusteredLightingDebugProgram == 0 || rg_clusteredLightingDebugTexture == 0 || rg_clusteredLightingDebugVAO == 0 || !rg_clusteredLightingStats.debugTextureReady ) {
		return;
	}
	idGLDebugScope overlayScope( "Modern clustered lighting debug overlay" );
	R_GLStateCache_InvalidateAll( "modern clustered lighting debug overlay" );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	R_GLStateCache().BindVertexArray( rg_clusteredLightingDebugVAO );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().UseProgram( rg_clusteredLightingDebugProgram );
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, rg_clusteredLightingDebugTexture );
	if ( rg_clusteredLightingDebugTextureLocation >= 0 ) {
		glUniform1i( rg_clusteredLightingDebugTextureLocation, 0 );
	}
	if ( rg_clusteredLightingDebugParamsLocation >= 0 ) {
		glUniform4f( rg_clusteredLightingDebugParamsLocation, static_cast<float>( debugMode ), static_cast<float>( rg_clusteredLightingStats.tileCountX ), static_cast<float>( rg_clusteredLightingStats.tileCountY ), static_cast<float>( rg_clusteredLightingStats.sliceCountZ ) );
	}
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
	rg_clusteredLightingStats.debugOverlayDraws++;
	R_RendererMetrics_RecordClusteredLighting( rg_clusteredLightingStats );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	GL_ClearStateDelta();
}

void R_ModernClusteredLighting_PrintGfxInfo( void ) {
	common->Printf(
		"Modern clustered lighting: %s, requested=%d, cvarDebug=%d, grids=%d scenes=%d lights=%d(point=%d projected=%d fog=%d ambient=%d blend=%d special=%d shadowMapped=%d shadowFallback=%d shadowSkipped=%d shadowDescriptors=%d uploadedShadow=%d shadowBuffer=%d receiverBlocked=%d) clusters=%d active=%d refs=%d uploaded(l=%d c=%d r=%d idx=%d) csr=%d records(h=%d flat=%d cap=%d) compute=%d/%d dispatch=%d spill=%d/%d unsampled=%d lossy=%d/%d lossless=%d overflow=%d/%d overflowRefs=%d maxCluster=%d/%d groups=%d grid=%dx%dx%d z=%d..%d ubo=%d ssbo=%d buffers=%d caps(l=%d idx=%d sh=%d) bytes(params=%d lights=%d indices=%d shadow=%d) switches=%d bindFail=%d overlay=%d/%d texture=%d debugTrunc=%d source='%s' build=%dms uploads=%d\n",
		rg_clusteredLightingStats.available ? "available" : "unavailable",
		rg_clusteredLightingStats.requested ? 1 : 0,
		r_rendererClusterDebug.GetInteger(),
		rg_clusteredLightingStats.gridCount,
		rg_clusteredLightingStats.sceneCount,
		rg_clusteredLightingStats.lightCount,
		rg_clusteredLightingStats.pointLights,
		rg_clusteredLightingStats.projectedLights,
		rg_clusteredLightingStats.fogLights,
		rg_clusteredLightingStats.ambientLights,
		rg_clusteredLightingStats.blendLights,
		rg_clusteredLightingStats.specialLights,
		rg_clusteredLightingStats.shadowMappedLights,
		rg_clusteredLightingStats.shadowFallbackLights,
		rg_clusteredLightingStats.shadowSkippedLights,
		rg_clusteredLightingStats.shadowDescriptorCount,
		rg_clusteredLightingStats.uploadedShadowDescriptors,
		rg_clusteredLightingStats.shadowDescriptorBufferReady ? 1 : 0,
		rg_clusteredLightingStats.shadowReceiverBlockedLights,
		rg_clusteredLightingStats.clusterCount,
		rg_clusteredLightingStats.activeClusters,
		rg_clusteredLightingStats.lightReferences,
		rg_clusteredLightingStats.uploadedLights,
		rg_clusteredLightingStats.uploadedClusters,
		rg_clusteredLightingStats.uploadedReferences,
		rg_clusteredLightingStats.uploadedGridIndexRecords,
		rg_clusteredLightingStats.csrReady ? 1 : 0,
		rg_clusteredLightingStats.clusterRecordCount,
		rg_clusteredLightingStats.flatIndexRecordCount,
		rg_clusteredLightingStats.flatIndexReferenceCapacity,
		rg_clusteredLightingStats.computeBinningReady ? 1 : 0,
		rg_clusteredLightingStats.computeBinningExecuted ? 1 : 0,
		rg_clusteredLightingStats.computeBinningDispatches,
		rg_clusteredLightingStats.spillClusters,
		rg_clusteredLightingStats.spillReferences,
		rg_clusteredLightingStats.unsampledSpillReferences,
		rg_clusteredLightingStats.lossyClusters,
		rg_clusteredLightingStats.lossyReferences,
		rg_clusteredLightingStats.lossless ? 1 : 0,
		rg_clusteredLightingStats.overflow ? 1 : 0,
		rg_clusteredLightingStats.overflowClusters,
		rg_clusteredLightingStats.overflowReferences,
		rg_clusteredLightingStats.maxLightsInCluster,
		rg_clusteredLightingStats.maxLightsPerCluster,
		rg_clusteredLightingStats.indexGroupsPerCluster,
		rg_clusteredLightingStats.tileCountX,
		rg_clusteredLightingStats.tileCountY,
		rg_clusteredLightingStats.sliceCountZ,
		rg_clusteredLightingStats.nearZ,
		rg_clusteredLightingStats.farZ,
		rg_clusteredLightingStats.uboFallbackReady ? 1 : 0,
		rg_clusteredLightingStats.shaderStorageReady ? 1 : 0,
		rg_clusteredLightingStats.buffersReady ? 1 : 0,
		rg_clusteredLightingStats.lightCapacity,
		rg_clusteredLightingStats.indexRecordCapacity,
		rg_clusteredLightingStats.shadowDescriptorCapacity,
		rg_clusteredLightingStats.paramsUBOBytes,
		rg_clusteredLightingStats.lightsUBOBytes,
		rg_clusteredLightingStats.indicesUBOBytes,
		rg_clusteredLightingStats.shadowDescriptorBytes,
		rg_clusteredLightingStats.gridSwitches,
		rg_clusteredLightingStats.gridBindFailures,
		rg_clusteredLightingStats.debugOverlayReady ? 1 : 0,
		rg_clusteredLightingStats.debugOverlayDraws,
		rg_clusteredLightingStats.debugTextureReady ? 1 : 0,
		rg_clusteredLightingStats.debugStringTruncations,
		rg_clusteredLightingStats.debugStringTruncationSource,
		rg_clusteredLightingStats.buildMsec,
		rg_clusteredLightingStats.bufferUploads );
	common->Printf(
		"Modern clustered specular probes: records=%d/%d uploaded=%d refs=%d buffer=%d bytes=%d frameReady=%d generation=%u cpuCSRForced=%d rejected(material=%d volume=%d atlas=%d overflow=%d)\n",
		rg_clusteredLightingStats.probeCount,
		rg_clusteredLightingStats.probeCapacity,
		rg_clusteredLightingStats.uploadedProbes,
		rg_clusteredLightingStats.probeReferences,
		rg_clusteredLightingStats.probeBufferReady ? 1 : 0,
		rg_clusteredLightingStats.probeUBOBytes,
		rg_clusteredLightingStats.probeFrameReady ? 1 : 0,
		rg_clusteredLightingStats.probeFrameGeneration,
		rg_clusteredLightingStats.probeCpuCSRForced ? 1 : 0,
		rg_clusteredLightingStats.probeRejectedMaterial,
		rg_clusteredLightingStats.probeRejectedVolume,
		rg_clusteredLightingStats.probeRejectedAtlas,
		rg_clusteredLightingStats.probeOverflow );
	common->Printf(
		"Modern clustered decals: status=%s prepared=%d sealed=%d owned=%d generation=%u records=%d/%d refs=%d/%d views=%d/%d rejects=%d/%d last=%s source=%d view=%d hash=%llu\n",
		rg_clusteredDecalStats.status,
		rg_clusteredDecalStats.prepared ? 1 : 0,
		rg_clusteredDecalStats.sealed ? 1 : 0,
		rg_clusteredDecalStats.ownershipReady ? 1 : 0,
		rg_clusteredDecalStats.generation,
		rg_clusteredDecalStats.publishedRecords,
		rg_clusteredDecalStats.recordCapacity,
		rg_clusteredDecalStats.clusterReferences,
		rg_clusteredDecalStats.referenceCapacity,
		rg_clusteredDecalStats.ownedViews,
		rg_clusteredDecalStats.viewCount,
		rg_clusteredDecalStats.prepareRejects,
		rg_clusteredDecalStats.sealRejects,
		R_ModernClusteredLighting_DecalRejectName( rg_clusteredDecalStats.lastReject ),
		rg_clusteredDecalStats.lastRejectSource,
		rg_clusteredDecalStats.lastRejectView,
		rg_clusteredDecalStats.sourceOrderHash );
}

const rendererClusteredLightingStats_t &R_ModernClusteredLighting_Stats( void ) {
	return rg_clusteredLightingStats;
}

static int R_ModernClusteredLighting_GridIndexForView( const viewDef_t *viewDef ) {
	if ( rg_clusteredLightingFrame.gridCount <= 0 ) {
		return -1;
	}
	if ( viewDef == NULL ) {
		return 0;
	}
	for ( int i = 0; i < rg_clusteredLightingFrame.gridCount; ++i ) {
		if ( rg_clusteredLightingFrame.grids[i].viewDef == viewDef ) {
			return i;
		}
	}
	return rg_clusteredLightingFrame.gridCount == 1 ? 0 : -1;
}

bool R_ModernClusteredLighting_FrameLossless( bool requireShadowAtlas ) {
	return rg_clusteredLightingStats.frameValid
		&& rg_clusteredLightingStats.buffersReady
		&& rg_clusteredLightingStats.csrReady
		&& rg_clusteredLightingStats.lossless
		&& !rg_clusteredLightingStats.overflow
		&& rg_clusteredLightingStats.overflowLights == 0
		&& rg_clusteredLightingStats.overflowReferences == 0
		&& rg_clusteredLightingStats.unsampledSpillReferences == 0
		&& ( !requireShadowAtlas || rg_clusteredLightingStats.shadowAtlasSlotBlockedLights == 0 )
		&& rg_clusteredLightingStats.uploadedLights == rg_clusteredLightingStats.lightCount
		&& rg_clusteredLightingStats.uploadedReferences == rg_clusteredLightingStats.lightReferences
		&& rg_clusteredLightingStats.uploadedShadowDescriptors == rg_clusteredLightingStats.shadowDescriptorCount;
}

bool R_ModernClusteredLighting_BindGridForView( const viewDef_t *viewDef ) {
	if ( !rg_clusteredLightingStats.frameValid || !rg_clusteredLightingStats.buffersReady
			|| rg_clusteredLightingParamsUBO == 0 || rg_clusteredLightingSpecularProbesUBO == 0
			|| glBufferSubData == NULL || glBindBufferBase == NULL ) {
		rg_clusteredLightingStats.gridBindFailures++;
		return false;
	}
	const int gridIndex = R_ModernClusteredLighting_GridIndexForView( viewDef );
	if ( gridIndex < 0 ) {
		rg_clusteredLightingStats.gridBindFailures++;
		return false;
	}

	if ( rg_clusteredLightingBoundGridIndex != gridIndex ) {
		modernClusterGridGpuParams_t params;
		R_ModernClusteredLighting_BuildGridParams( rg_clusteredLightingFrame.grids[gridIndex], rg_clusteredLightingStats, params );
		R_ModernClusteredLighting_UpdateBuffer( GL_UNIFORM_BUFFER, rg_clusteredLightingParamsUBO, 0, sizeof( params ), &params );
		rg_clusteredLightingBoundGridIndex = gridIndex;
		rg_clusteredLightingStats.gridSwitches++;
		// grid switches are the only stats mutation on this path; snapshotting the
		// ~460-byte struct per accepted forward+ draw was pure memcpy overhead
		R_RendererMetrics_RecordClusteredLighting( rg_clusteredLightingStats );
	}
	R_ModernClusteredLighting_BindGpuBuffers( R_ModernClusteredLighting_UseShaderStoragePath() );
	return true;
}

int R_ModernClusteredLighting_NumLightDescriptors( void ) {
	return rg_clusteredLightingFrame.lightCount;
}

const rendererModernLightDescriptor_t *R_ModernClusteredLighting_LightDescriptor( int index ) {
	if ( index < 0 || index >= rg_clusteredLightingFrame.lightCount ) {
		return NULL;
	}
	return &rg_clusteredLightingFrame.lights[index].descriptor;
}

int R_ModernClusteredLighting_NumShadowDescriptors( void ) {
	return rg_clusteredLightingFrame.shadowDescriptorCount;
}

const rendererModernShadowDescriptor_t *R_ModernClusteredLighting_ShadowDescriptor( int index ) {
	if ( index < 0 || index >= rg_clusteredLightingFrame.shadowDescriptorCount ) {
		return NULL;
	}
	return &rg_clusteredLightingFrame.shadowDescriptors[index];
}

int R_ModernClusteredLighting_ShadowDescriptorUboBlockBytes( void ) {
	return static_cast<int>( sizeof( modernClusterShadowDescriptorGpuRecord_t ) ) * MODERN_CLUSTER_MAX_SHADOW_DESCRIPTORS_UBO;
}

int R_ModernClusteredLighting_ProbeUboBlockBytes( void ) {
	return static_cast<int>( sizeof( modernSpecularProbeGpuRecord_t ) )
		* RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS;
}

static void R_ModernClusteredLighting_SetupSelfTestView( viewDef_t &view, viewLight_t *lights, idRenderLightLocal *lightDefs, int lightCount ) {
	memset( &view, 0, sizeof( view ) );
	view.renderView.width = 1280;
	view.renderView.height = 720;
	view.renderView.fov_x = 90.0f;
	view.renderView.fov_y = 70.0f;
	view.renderView.vieworg.Zero();
	view.renderView.viewaxis = mat3_identity;
	view.viewport.x1 = 0;
	view.viewport.y1 = 0;
	view.viewport.x2 = 1279;
	view.viewport.y2 = 719;
	view.scissor.x1 = 0;
	view.scissor.y1 = 0;
	view.scissor.x2 = 1279;
	view.scissor.y2 = 719;
	for ( int i = 0; i < lightCount; ++i ) {
		memset( &lights[i], 0, sizeof( lights[i] ) );
		lightDefs[i].index = i;
		lightDefs[i].areaNum = -1;
		lightDefs[i].parms.origin.Set( 128.0f + 16.0f * i, 0.0f, 0.0f );
		lightDefs[i].parms.lightRadius.Set( 160.0f, 160.0f, 160.0f );
		lightDefs[i].parms.shaderParms[SHADERPARM_RED] = 1.0f;
		lightDefs[i].parms.shaderParms[SHADERPARM_GREEN] = 0.75f;
		lightDefs[i].parms.shaderParms[SHADERPARM_BLUE] = 0.5f;
		lights[i].lightDef = &lightDefs[i];
		lights[i].next = i + 1 < lightCount ? &lights[i + 1] : NULL;
		lights[i].scissorRect.x1 = 120;
		lights[i].scissorRect.y1 = 120;
		lights[i].scissorRect.x2 = 360;
		lights[i].scissorRect.y2 = 300;
		lights[i].globalLightOrigin = lightDefs[i].parms.origin;
		lights[i].lightRadius = lightDefs[i].parms.lightRadius;
		lights[i].pointLight = ( i & 1 ) == 0;
		lights[i].parallel = false;
		lights[i].viewInsideLight = i == 0;
		lights[i].viewSeesGlobalLightOrigin = true;
	}
	view.viewLights = lightCount > 0 ? &lights[0] : NULL;
}

static void R_ModernClusteredLighting_SetupSelfTestDecal( rendererClusteredDecalSource_t &source,
		const viewDef_t *viewDef, const void *surface, int commandIndex, int commandOrder,
		unsigned int generation ) {
	memset( &source, 0, sizeof( source ) );
	source.viewDef = viewDef;
	source.sourceSurface = surface;
	source.commandIndex = commandIndex;
	source.commandOrder = commandOrder;
	source.materialStableId = static_cast<unsigned int>( 100 + commandIndex );
	source.geometryStableId = static_cast<unsigned int>( 200 + commandIndex );
	source.instanceStableId = static_cast<unsigned int>( 300 + commandIndex );
	source.screenX1 = 48 + commandIndex * 8;
	source.screenY1 = 64 + commandIndex * 4;
	source.screenX2 = source.screenX1 + 95;
	source.screenY2 = source.screenY1 + 63;
	source.depthMin = 24.0f + static_cast<float>( commandIndex * 8 );
	source.depthMax = source.depthMin + 128.0f;
	source.generation = generation;
}

static bool R_ModernClusteredLighting_DecalOwnershipIsZero( const viewDef_t *viewDef,
		const void *surface, int commandIndex ) {
	const rendererClusteredDecalStats_t &stats = R_ModernClusteredLighting_DecalStats();
	return !stats.ownershipReady
		&& stats.publishedRecords == 0
		&& stats.ownedViews == 0
		&& !R_ModernClusteredLighting_DecalOwnsSurface( viewDef, surface )
		&& !R_ModernClusteredLighting_DecalOwnsCommand( viewDef, commandIndex );
}

static bool R_ModernClusteredLighting_RunDecalSelfTest( viewDef_t &view ) {
	if ( rg_clusteredLightingFrame.gridCount != 1 || rg_clusteredLightingFrame.clusterCount <= 0 ) {
		common->Printf( "RendererClusterGrid self-test failed: decal grid unavailable\n" );
		return false;
	}

	struct decalGateRestore_t {
		bool oldMaster;
		bool oldLeaf;
		bool oldSharedAmbient;
		decalGateRestore_t()
			: oldMaster( r_rendererModernQuality.GetBool() ),
			  oldLeaf( r_rendererClusteredDecals.GetBool() ),
			  oldSharedAmbient( r_rendererSharedWorldAmbient.GetBool() ) {
			r_rendererModernQuality.SetBool( true );
			r_rendererClusteredDecals.SetBool( true );
			r_rendererSharedWorldAmbient.SetBool( false );
		}
		~decalGateRestore_t() {
			r_rendererModernQuality.SetBool( oldMaster );
			r_rendererClusteredDecals.SetBool( oldLeaf );
			r_rendererSharedWorldAmbient.SetBool( oldSharedAmbient );
		}
	} restoreDecalGates;

	const unsigned int generation = R_ModernClusteredLighting_CurrentDecalGeneration();
	int surfaceIdentities[4] = { 0, 1, 2, 3 };
	rendererClusteredDecalSource_t sources[3];
	for ( int sourceIndex = 0; sourceIndex < 3; ++sourceIndex ) {
		R_ModernClusteredLighting_SetupSelfTestDecal( sources[sourceIndex], &view,
			&surfaceIdentities[sourceIndex], sourceIndex, 10 + sourceIndex * 10, generation );
	}

	if ( !R_ModernClusteredLighting_PrepareDecals( sources, 3, generation ) ) {
		const rendererClusteredDecalStats_t &failed = R_ModernClusteredLighting_DecalStats();
		common->Printf( "RendererClusterGrid self-test failed: decal prepare rejected (%s source=%d view=%d)\n",
			R_ModernClusteredLighting_DecalRejectName( failed.lastReject ),
			failed.lastRejectSource, failed.lastRejectView );
		return false;
	}
	const rendererClusteredDecalStats_t prepared = R_ModernClusteredLighting_DecalStats();
	rendererClusteredDecalViewStats_t preparedView;
	if ( !prepared.prepared || prepared.sealed || prepared.ownershipReady || !prepared.csrReady
			|| prepared.stagedRecords != 3 || prepared.publishedRecords != 0
			|| prepared.viewCount != 1 || prepared.clusterReferences <= 0
			|| prepared.clusterReferences > RENDERER_CLUSTER_DECAL_MAX_REFERENCES
			|| prepared.sourceOrderHash == 0
			|| !R_ModernClusteredLighting_DecalViewStats( &view, preparedView )
			|| !preparedView.prepared || preparedView.owned || preparedView.recordCount != 3
			|| preparedView.firstCommandOrder != 10 || preparedView.lastCommandOrder != 30
			|| preparedView.clusterReferences != prepared.clusterReferences
			|| preparedView.sourceOrderHash == 0
			|| R_ModernClusteredLighting_DecalOwnsSurface( &view, &surfaceIdentities[0] )
			|| R_ModernClusteredLighting_DecalOwnsCommand( &view, sources[0].commandIndex ) ) {
		common->Printf(
			"RendererClusterGrid self-test failed: decal prepared contract invalid (prepared=%d sealed=%d owned=%d csr=%d staged=%d published=%d views=%d refs=%d hash=%llu viewPrepared=%d viewOwned=%d viewCount=%d order=%d..%d viewRefs=%d viewHash=%llu)\n",
			prepared.prepared ? 1 : 0, prepared.sealed ? 1 : 0,
			prepared.ownershipReady ? 1 : 0, prepared.csrReady ? 1 : 0,
			prepared.stagedRecords, prepared.publishedRecords, prepared.viewCount,
			prepared.clusterReferences, prepared.sourceOrderHash,
			preparedView.prepared ? 1 : 0, preparedView.owned ? 1 : 0,
			preparedView.recordCount, preparedView.firstCommandOrder,
			preparedView.lastCommandOrder, preparedView.clusterReferences,
			preparedView.sourceOrderHash );
		return false;
	}
	for ( int clusterIndex = 0; clusterIndex < rg_clusteredDecalFrame.clusters.Num(); ++clusterIndex ) {
		const modernClusterDecalClusterRecord_t &cluster = rg_clusteredDecalFrame.clusters[clusterIndex];
		int previousRecord = -1;
		for ( int localReference = 0; localReference < cluster.referenceCount; ++localReference ) {
			const int referenceIndex = cluster.firstReference + localReference;
			if ( referenceIndex < 0 || referenceIndex >= rg_clusteredDecalFrame.clusterReferences.Num()
					|| rg_clusteredDecalFrame.clusterReferences[referenceIndex] <= previousRecord ) {
				common->Printf( "RendererClusterGrid self-test failed: decal CSR order invalid (cluster=%d ref=%d)\n",
					clusterIndex, referenceIndex );
				return false;
			}
			previousRecord = rg_clusteredDecalFrame.clusterReferences[referenceIndex];
		}
	}
	idList<int> referenceSnapshot = rg_clusteredDecalFrame.clusterReferences;
	const unsigned long long preparedHash = prepared.sourceOrderHash;
	if ( !R_ModernClusteredLighting_SealDecals( sources, 3, generation ) ) {
		const rendererClusteredDecalStats_t &failed = R_ModernClusteredLighting_DecalStats();
		common->Printf( "RendererClusterGrid self-test failed: decal seal rejected (%s source=%d view=%d)\n",
			R_ModernClusteredLighting_DecalRejectName( failed.lastReject ),
			failed.lastRejectSource, failed.lastRejectView );
		return false;
	}
	const rendererClusteredDecalStats_t sealed = R_ModernClusteredLighting_DecalStats();
	rendererClusteredDecalViewStats_t sealedView;
	if ( !sealed.sealed || !sealed.ownershipReady || sealed.publishedRecords != 3
			|| sealed.ownedViews != 1 || sealed.sourceOrderHash != preparedHash
			|| !R_ModernClusteredLighting_DecalViewStats( &view, sealedView )
			|| !sealedView.owned || sealedView.recordCount != 3
			|| !R_ModernClusteredLighting_DecalOwnsSurface( &view, &surfaceIdentities[0] )
			|| !R_ModernClusteredLighting_DecalOwnsSurface( &view, &surfaceIdentities[2] )
			|| !R_ModernClusteredLighting_DecalOwnsCommand( &view, sources[1].commandIndex )
			|| R_ModernClusteredLighting_DecalOwnsSurface( &view, &surfaceIdentities[3] )
			|| R_ModernClusteredLighting_DecalOwnsCommand( &view, 999 ) ) {
		common->Printf( "RendererClusterGrid self-test failed: decal sealed membership invalid (sealed=%d ready=%d published=%d ownedViews=%d hash=%llu)\n",
			sealed.sealed ? 1 : 0, sealed.ownershipReady ? 1 : 0,
			sealed.publishedRecords, sealed.ownedViews, sealed.sourceOrderHash );
		return false;
	}

	if ( !R_ModernClusteredLighting_PrepareDecals( sources, 3, generation )
			|| R_ModernClusteredLighting_DecalStats().sourceOrderHash != preparedHash
			|| rg_clusteredDecalFrame.clusterReferences.Num() != referenceSnapshot.Num() ) {
		common->Printf( "RendererClusterGrid self-test failed: decal deterministic rebuild rejected\n" );
		return false;
	}
	for ( int referenceIndex = 0; referenceIndex < referenceSnapshot.Num(); ++referenceIndex ) {
		if ( rg_clusteredDecalFrame.clusterReferences[referenceIndex] != referenceSnapshot[referenceIndex] ) {
			common->Printf( "RendererClusterGrid self-test failed: decal deterministic CSR mismatch at %d\n", referenceIndex );
			return false;
		}
	}
	if ( !R_ModernClusteredLighting_SealDecals( sources, 3, generation ) ) {
		common->Printf( "RendererClusterGrid self-test failed: decal deterministic reseal rejected\n" );
		return false;
	}

	if ( R_ModernClusteredLighting_PrepareDecals( &sources[0], RENDERER_CLUSTER_DECAL_MAX_RECORDS + 1, generation )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_RECORD_CAPACITY
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &surfaceIdentities[0], sources[0].commandIndex ) ) {
		common->Printf( "RendererClusterGrid self-test failed: decal record overflow did not fail closed\n" );
		return false;
	}

	const modernClusterGridRecord_t &grid = rg_clusteredLightingFrame.grids[0];
	const int referenceOverflowCount = RENDERER_CLUSTER_DECAL_MAX_REFERENCES / Max( 1, grid.clusterCount ) + 1;
	if ( referenceOverflowCount <= 0 || referenceOverflowCount > RENDERER_CLUSTER_DECAL_MAX_RECORDS ) {
		common->Printf( "RendererClusterGrid self-test failed: decal reference overflow fixture invalid (%d records, %d clusters)\n",
			referenceOverflowCount, grid.clusterCount );
		return false;
	}
	idList<int> overflowSurfaceIdentities;
	idList<rendererClusteredDecalSource_t> referenceOverflowSources;
	overflowSurfaceIdentities.SetNum( referenceOverflowCount, false );
	referenceOverflowSources.SetNum( referenceOverflowCount, false );
	for ( int sourceIndex = 0; sourceIndex < referenceOverflowCount; ++sourceIndex ) {
		overflowSurfaceIdentities[sourceIndex] = sourceIndex;
		R_ModernClusteredLighting_SetupSelfTestDecal( referenceOverflowSources[sourceIndex], &view,
			&overflowSurfaceIdentities[sourceIndex], sourceIndex, sourceIndex, generation );
		referenceOverflowSources[sourceIndex].screenX1 = 0;
		referenceOverflowSources[sourceIndex].screenY1 = 0;
		referenceOverflowSources[sourceIndex].screenX2 = grid.width - 1;
		referenceOverflowSources[sourceIndex].screenY2 = grid.height - 1;
		referenceOverflowSources[sourceIndex].depthMin = Max( 0.01f, grid.nearZ );
		referenceOverflowSources[sourceIndex].depthMax = grid.farZ;
	}
	if ( R_ModernClusteredLighting_PrepareDecals( referenceOverflowSources.Ptr(), referenceOverflowCount, generation )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_REFERENCE_CAPACITY
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &overflowSurfaceIdentities[0], 0 ) ) {
		common->Printf( "RendererClusterGrid self-test failed: decal reference overflow did not fail closed (records=%d clusters=%d reject=%s)\n",
			referenceOverflowCount, grid.clusterCount,
			R_ModernClusteredLighting_DecalRejectName( R_ModernClusteredLighting_DecalStats().lastReject ) );
		return false;
	}

	rendererClusteredDecalSource_t staleSources[3];
	memcpy( staleSources, sources, sizeof( staleSources ) );
	staleSources[1].geometryStableId++;
	if ( !R_ModernClusteredLighting_PrepareDecals( sources, 3, generation )
			|| R_ModernClusteredLighting_SealDecals( staleSources, 3, generation )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_STALE_IDENTITY
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &surfaceIdentities[0], sources[0].commandIndex ) ) {
		common->Printf( "RendererClusterGrid self-test failed: stale decal identity did not fail closed (reject=%s)\n",
			R_ModernClusteredLighting_DecalRejectName( R_ModernClusteredLighting_DecalStats().lastReject ) );
		return false;
	}

	rendererClusteredDecalSource_t malformed = sources[0];
	malformed.screenX2 = malformed.screenX1 - 1;
	if ( R_ModernClusteredLighting_PrepareDecals( &malformed, 1, generation )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_RECT
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &surfaceIdentities[0], sources[0].commandIndex ) ) {
		common->Printf( "RendererClusterGrid self-test failed: malformed decal rect did not fail closed\n" );
		return false;
	}
	malformed = sources[0];
	malformed.depthMin = malformed.depthMax + 1.0f;
	if ( R_ModernClusteredLighting_PrepareDecals( &malformed, 1, generation )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_MALFORMED_DEPTH
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &surfaceIdentities[0], sources[0].commandIndex ) ) {
		common->Printf( "RendererClusterGrid self-test failed: malformed decal depth did not fail closed\n" );
		return false;
	}

	if ( !R_ModernClusteredLighting_PrepareDecals( sources, 3, generation )
			|| R_ModernClusteredLighting_SealDecals( sources, 3, generation + 1 )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_STALE_GENERATION
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &surfaceIdentities[0], sources[0].commandIndex ) ) {
		common->Printf( "RendererClusterGrid self-test failed: stale decal generation did not fail closed\n" );
		return false;
	}
	if ( !R_ModernClusteredLighting_PrepareDecals( sources, 3, generation )
			|| R_ModernClusteredLighting_SealDecals( sources, 2, generation )
			|| R_ModernClusteredLighting_DecalStats().lastReject != RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE
			|| !R_ModernClusteredLighting_DecalOwnershipIsZero( &view, &surfaceIdentities[0], sources[0].commandIndex ) ) {
		common->Printf( "RendererClusterGrid self-test failed: incomplete decal seal retained ownership (reject=%s)\n",
			R_ModernClusteredLighting_DecalRejectName( R_ModernClusteredLighting_DecalStats().lastReject ) );
		return false;
	}

	R_ModernClusteredLighting_ResetDecalTransaction();
	return true;
}

static bool R_ModernClusteredLighting_RunProbeRecordSelfTest( void ) {
	if ( sizeof( modernSpecularProbeGpuRecord_t ) != 112
			|| R_ModernClusteredLighting_ProbeUboBlockBytes()
				!= 112 * RENDERER_CLUSTER_SPECULAR_PROBE_MAX_RECORDS ) {
		common->Printf( "RendererClusterGrid self-test failed: specular probe std140 size drifted\n" );
		return false;
	}

	modernClusterRecord_t cluster;
	memset( &cluster, 0, sizeof( cluster ) );
	for ( int index = 0; index < RENDERER_CLUSTER_SPECULAR_PROBES_PER_CLUSTER; ++index ) {
		cluster.probes[index].probeIndex = -1;
		cluster.probes[index].stableId = -1;
	}
	modernClusterIndexGpuRecord_t header;
	memset( &header, 0, sizeof( header ) );
	R_ModernClusteredLighting_FillProbeHeader( header, cluster );
	if ( header.indices[2] != 0xffffffffu || header.indices[3] != 0xffffffffu ) {
		common->Printf( "RendererClusterGrid self-test failed: empty probe header was not sentinel-filled\n" );
		return false;
	}
	cluster.probes[0].probeIndex = 4;
	cluster.probes[1].probeIndex = 7;
	R_ModernClusteredLighting_FillProbeHeader( header, cluster );
	if ( header.indices[2] != 4u || header.indices[3] != 7u ) {
		common->Printf( "RendererClusterGrid self-test failed: top-two probe header order drifted\n" );
		return false;
	}

	if ( R_ModernClusteredLighting_PublishedProbeFrameGeneration(
			false, 2, 2, true, true, 17 ) != 0u
			|| R_ModernClusteredLighting_PublishedProbeFrameGeneration(
				true, 1, 2, true, true, 17 ) != 0u
			|| R_ModernClusteredLighting_PublishedProbeFrameGeneration(
				true, 2, 2, true, false, 17 ) != 0u
			|| R_ModernClusteredLighting_PublishedProbeFrameGeneration(
				true, 2, 2, true, true, 0 ) != 0u
			|| R_ModernClusteredLighting_PublishedProbeFrameGeneration(
				true, 2, 2, true, true, 17 ) != 17u ) {
		common->Printf( "RendererClusterGrid self-test failed: probe generation gate did not fail closed\n" );
		return false;
	}

	modernClusterGridRecord_t grid;
	memset( &grid, 0, sizeof( grid ) );
	grid.tileCountX = 1;
	grid.tileCountY = 1;
	grid.sliceCountZ = 1;
	grid.clusterCount = 1;
	grid.width = 1;
	grid.height = 1;
	grid.nearZ = 1.0f;
	grid.farZ = 64.0f;
	grid.maxLightsPerCluster = 1;
	rendererClusteredLightingStats_t stats;
	memset( &stats, 0, sizeof( stats ) );
	stats.uploadedProbes = 2;
	stats.probeFrameGeneration = 17;
	modernClusterGridGpuParams_t params;
	R_ModernClusteredLighting_BuildGridParams( grid, stats, params );
	if ( params.projectionDepth[2] != 2.0f || params.projectionDepth[3] != 17.0f ) {
		common->Printf( "RendererClusterGrid self-test failed: probe count/generation grid ABI drifted\n" );
		return false;
	}
	return true;
}

bool RendererClusterGrid_RunSelfTest( void ) {
	if ( !R_ModernClusteredLighting_RunProbeRecordSelfTest() ) {
		return false;
	}
	if ( !rg_clusteredLightingAvailable ) {
		common->Printf( "RendererClusterGrid self-test skipped: modern clustered lighting unavailable\n" );
		return true;
	}
	if ( !r_rendererModernExecutor.GetBool() && r_rendererClusterDebug.GetInteger() <= 0 ) {
		common->Printf( "RendererClusterGrid self-test passed (disabled)\n" );
		return true;
	}

	// the self-test rebuilds the global frame state from stack-allocated views and lights; restore
	// the globals on every exit path so no synthetic stats or dangling viewDef/viewLight pointers
	// outlive the test, and invalidate the frame so stale grid binds are refused
	struct rendererClusterSelfTestStateRestore_t {
		rendererClusteredLightingStats_t oldStats;
		rendererClusterSelfTestStateRestore_t( void ) : oldStats( rg_clusteredLightingStats ) {}
		~rendererClusterSelfTestStateRestore_t() {
			R_ModernClusteredLighting_ResetFrameData();
			rg_clusteredLightingStats = oldStats;
			rg_clusteredLightingStats.frameValid = false;
			R_ModernClusteredLighting_SetStatus( rg_clusteredLightingStats, "selftest-complete" );
			const std::unique_ptr<idScenePacketFrame> emptyFrameStorage( new idScenePacketFrame );
			idScenePacketFrame &emptyFrame = *emptyFrameStorage;
			emptyFrame.Clear();
			R_ModernShadowPlanner_PrepareFrame( emptyFrame, false );
		}
	} restoreClusterState;

	viewDef_t view;
	viewLight_t lights[6];
	idRenderLightLocal lightDefs[6];
	R_ModernClusteredLighting_SetupSelfTestView( view, lights, lightDefs, 6 );
	// Authored falloff coordinates must survive a translated, rotated camera.
	// Exercise the same transform as the GPU producer against world-space dots.
	const idPlane testFalloff( 0.013f, 0.017f, 0.029f, 0.43f );
	view.renderView.vieworg.Set( 71.0f, -39.0f, 125.0f );
	view.renderView.viewaxis = idAngles( 13.0f, 47.0f, 9.0f ).ToMat3();
	float transformedFalloff[4];
	R_ModernClusteredLighting_ViewPlaneForLightProject( &view, testFalloff, transformedFalloff );
	for ( int i = 0; i < 5; ++i ) {
		const idVec3 worldPoint( -80.0f + i * 47.0f, 135.0f - i * 29.0f, i * 61.0f );
		idVec3 cameraPoint;
		R_ModernClusteredLighting_CameraPoint( &view, worldPoint, cameraPoint );
		const float sample = cameraPoint.x * transformedFalloff[0] + cameraPoint.y * transformedFalloff[1]
			+ cameraPoint.z * transformedFalloff[2] + transformedFalloff[3];
		if ( idMath::Fabs( sample - testFalloff.Distance( worldPoint ) ) > 0.00001f ) {
			common->Printf( "RendererClusterGrid self-test failed: camera-dependent light falloff\n" );
			return false;
		}
	}
	view.renderView.vieworg.Zero();
	view.renderView.viewaxis = mat3_identity;
	lights[0].lightProject[3] = testFalloff;
	lights[0].lightProject[2] = idPlane( 0.0f, 0.0f, 0.0f, 1.0f );

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	packetFrame.Clear();
	if ( !packetFrame.AddScene( &view, true ) ) {
		common->Printf( "RendererClusterGrid self-test failed: could not add scene\n" );
		return false;
	}
	packetFrame.FinishScene();

	rendererClusteredLightingStats_t stats;
	R_ModernClusteredLighting_BuildFrame( packetFrame, true, stats );
	if ( !stats.frameValid || !stats.lossless || !stats.csrReady || stats.gridCount != 1 || stats.lightCount != 6 || stats.pointLights != 3 || stats.projectedLights != 3 || stats.clusterCount <= 0 || stats.activeClusters <= 0 || stats.maxLightsInCluster < 6 || stats.overflowClusters != 0 || stats.overflowReferences != 0 || stats.clusterRecordCount != stats.clusterCount || stats.flatIndexRecordCount <= 0 || stats.flatIndexReferenceCapacity < stats.uploadedReferences || stats.uploadedGridIndexRecords != stats.clusterRecordCount + stats.flatIndexRecordCount ) {
		common->Printf(
			"RendererClusterGrid self-test failed: grid=%d valid=%d lossless=%d csr=%d lights=%d point=%d projected=%d clusters=%d active=%d maxCluster=%d records=%d+%d cap=%d overflow=%d refs=%d indexRecords=%d\n",
			stats.gridCount,
			stats.frameValid ? 1 : 0,
			stats.lossless ? 1 : 0,
			stats.csrReady ? 1 : 0,
			stats.lightCount,
			stats.pointLights,
			stats.projectedLights,
			stats.clusterCount,
			stats.activeClusters,
			stats.maxLightsInCluster,
			stats.clusterRecordCount,
			stats.flatIndexRecordCount,
			stats.flatIndexReferenceCapacity,
			stats.overflowClusters,
			stats.overflowReferences,
			stats.uploadedGridIndexRecords );
		return false;
	}
	const rendererModernLightDescriptor_t *firstDescriptor = rg_clusteredLightingFrame.lightCount > 0 ? &rg_clusteredLightingFrame.lights[0].descriptor : NULL;
	if ( firstDescriptor == NULL
		|| firstDescriptor->type != RENDERER_MODERN_LIGHT_POINT
		|| firstDescriptor->viewOriginRadius[3] <= 1.0f
		|| firstDescriptor->color[0] <= 0.0f
		|| firstDescriptor->scissorDepth[2] <= firstDescriptor->scissorDepth[0]
		|| firstDescriptor->depthRange[1] <= firstDescriptor->depthRange[0] ) {
		common->Printf( "RendererClusterGrid self-test failed: shared descriptor contract invalid\n" );
		return false;
	}
	const float expectedFalloff[4] = { 0.017f, 0.029f, 0.013f, 0.43f };
	for ( int i = 0; i < 4; ++i ) {
		if ( firstDescriptor->falloff[i] != expectedFalloff[i]
				|| firstDescriptor->projectQ[i] != ( i == 3 ? 1.0f : 0.0f ) ) {
			common->Printf( "RendererClusterGrid self-test failed: authored falloff plane lost\n" );
			return false;
		}
	}
	const int sliceA = R_ModernClusteredLighting_DepthSliceForZ( rg_clusteredLightingFrame.grids[0], 32.0f );
	const int sliceB = R_ModernClusteredLighting_DepthSliceForZ( rg_clusteredLightingFrame.grids[0], 512.0f );
	const int sliceC = R_ModernClusteredLighting_DepthSliceForZ( rg_clusteredLightingFrame.grids[0], 2048.0f );
	if ( sliceA > sliceB || sliceB > sliceC ) {
		common->Printf( "RendererClusterGrid self-test failed: depth slices not monotonic (%d %d %d)\n", sliceA, sliceB, sliceC );
		return false;
	}
	if ( !R_ModernClusteredLighting_RunDecalSelfTest( view ) ) {
		return false;
	}

	if ( rg_clusteredLightingAvailable && rg_clusteredLightingInitialized ) {
		if ( !R_ModernClusteredLighting_UploadBuffers( stats ) ) {
			common->Printf( "RendererClusterGrid self-test failed: clustered CSR upload unavailable\n" );
			return false;
		}
		if ( !stats.buffersReady || !stats.shadowDescriptorBufferReady || !stats.probeBufferReady
				|| stats.probeUBOBytes != R_ModernClusteredLighting_ProbeUboBlockBytes()
				|| stats.uploadedProbes != 0 || stats.probeFrameGeneration != 0
				|| !stats.lossless || !stats.csrReady || stats.uploadedLights != 6 || stats.uploadedClusters <= 0 || stats.uploadedReferences != stats.lightReferences || stats.uploadedGridIndexRecords <= 0 || stats.shadowDescriptorCapacity <= 0 || stats.shadowDescriptorBytes <= 0 || ( stats.computeBinningReady && ( !stats.computeBinningExecuted || stats.computeBinningDispatches <= 0 ) ) ) {
			common->Printf( "RendererClusterGrid self-test failed: upload stats invalid (buffers=%d shadowBuffer=%d lossless=%d csr=%d lights=%d clusters=%d refs=%d/%d indexRecords=%d shadowDesc=%d/%d bytes=%d compute=%d/%d dispatch=%d)\n", stats.buffersReady ? 1 : 0, stats.shadowDescriptorBufferReady ? 1 : 0, stats.lossless ? 1 : 0, stats.csrReady ? 1 : 0, stats.uploadedLights, stats.uploadedClusters, stats.uploadedReferences, stats.lightReferences, stats.uploadedGridIndexRecords, stats.uploadedShadowDescriptors, stats.shadowDescriptorCapacity, stats.shadowDescriptorBytes, stats.computeBinningReady ? 1 : 0, stats.computeBinningExecuted ? 1 : 0, stats.computeBinningDispatches );
			return false;
		}
		rg_clusteredLightingStats = stats;
		if ( !R_ModernClusteredLighting_BindGridForView( &view ) ) {
			common->Printf( "RendererClusterGrid self-test failed: grid bind unavailable\n" );
			return false;
		}
		stats = rg_clusteredLightingStats;
		if ( r_rendererClusterDebug.GetInteger() > 0 && !R_ModernClusteredLighting_UpdateDebugTexture( stats ) ) {
			common->Printf( "RendererClusterGrid self-test failed: debug texture update unavailable\n" );
			return false;
		}
	}

	int selfTestShadowDescriptorCount = 0;
	int selfTestUploadedShadowDescriptors = 0;
	int selfTestShadowDescriptorBytes = 0;
	bool selfTestShadowDescriptorBufferReady = false;
	{
		struct rendererClusterShadowBoolCVarRestore_t {
			idCVar &cvar;
			bool oldValue;
			rendererClusterShadowBoolCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
			~rendererClusterShadowBoolCVarRestore_t() { cvar.SetBool( oldValue ); }
		};
		rendererClusterShadowBoolCVarRestore_t restoreShadows( r_shadows );
		rendererClusterShadowBoolCVarRestore_t restoreShadowMap( r_useShadowMap );
		rendererClusterShadowBoolCVarRestore_t restoreCSM( r_shadowMapCSM );
		r_shadows.SetBool( true );
		r_useShadowMap.SetBool( true );
		r_shadowMapCSM.SetBool( false );

		viewDef_t shadowView;
		viewLight_t shadowLights[2];
		idRenderLightLocal shadowLightDefs[2];
		// The planner keeps this block's view and lights; clear it before they
		// leave scope, or the stress pass below copies descriptors whose
		// viewLight points at reused stack (CopyPlannerShadowDescriptor reads
		// it for the projected filter).
		struct rendererClusterShadowPlannerRestore_t {
			idScenePacketFrame &frame;
			explicit rendererClusterShadowPlannerRestore_t( idScenePacketFrame &value ) : frame( value ) {}
			~rendererClusterShadowPlannerRestore_t() {
				frame.Clear();
				R_ModernShadowPlanner_PrepareFrame( frame, false );
			}
		} restoreShadowPlanner( packetFrame );
		R_ModernClusteredLighting_SetupSelfTestView( shadowView, shadowLights, shadowLightDefs, 2 );
		const idMaterial *projectedLightShader = R_ModernShadowPlanner_SelfTestLightShader( "lights/defaultProjectedLight" );
		if ( projectedLightShader == NULL ) {
			projectedLightShader = tr.defaultMaterial;
		}
		drawSurf_t casterSurfs[2];
		drawSurf_t receiverSurfs[2];
		memset( casterSurfs, 0, sizeof( casterSurfs ) );
		memset( receiverSurfs, 0, sizeof( receiverSurfs ) );
		casterSurfs[0].nextOnLight = &casterSurfs[1];
		receiverSurfs[0].nextOnLight = &receiverSurfs[1];
		for ( int i = 0; i < 2; ++i ) {
			shadowLights[i].pointLight = false;
			shadowLights[i].lightShader = projectedLightShader;
			shadowLightDefs[i].lightShader = projectedLightShader;
			shadowLights[i].globalShadowMapCasters = &casterSurfs[0];
			shadowLights[i].localShadowMapCasters = &casterSurfs[1];
			shadowLights[i].globalInteractions = &receiverSurfs[0];
			shadowLights[i].localInteractions = &receiverSurfs[1];
		}
		packetFrame.Clear();
		if ( !packetFrame.AddScene( &shadowView, true ) ) {
			common->Printf( "RendererClusterGrid self-test failed: could not add shadow handoff scene\n" );
			return false;
		}
		packetFrame.FinishScene();
		R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
		const modernShadowPlannerStats_t &shadowStats = R_ModernShadowPlanner_Stats();
		rendererClusteredLightingStats_t shadowClusterStats;
		R_ModernClusteredLighting_BuildFrame( packetFrame, true, shadowClusterStats );
		const modernClusterLightRecord_t *shadowRecord = rg_clusteredLightingFrame.lightCount > 0 ? &rg_clusteredLightingFrame.lights[0] : NULL;
		const rendererModernShadowDescriptor_t *shadowDescriptor = R_ModernClusteredLighting_ShadowDescriptor( 0 );
		const bool samplingReady = shadowStats.modernReceiverSamplingReady;
		const bool descriptorCommonValid =
			shadowDescriptor != NULL
			&& shadowDescriptor->descriptorIndex == 0
			&& shadowDescriptor->policy == MODERN_SHADOW_POLICY_MAPPED
			&& shadowDescriptor->fallbackReason == MODERN_SHADOW_FALLBACK_NONE
			&& shadowDescriptor->mapType == MODERN_SHADOW_MAP_PROJECTED
			&& shadowDescriptor->compareMode > MODERN_SHADOW_COMPARE_NONE
			&& shadowDescriptor->biasModel > MODERN_SHADOW_BIAS_NONE
			&& shadowDescriptor->tileCount > 0
			&& ( shadowDescriptor->flags & ( RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_MAPPED | RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_PROJECTED ) ) == ( RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_MAPPED | RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_PROJECTED );
		const bool blockedHandoffValid =
			!samplingReady
			&& shadowStats.receiverSamplingBlockedLights > 0
			&& shadowClusterStats.shadowReceiverBlockedLights > 0
			&& shadowClusterStats.shadowMappedLights == 0
			&& shadowRecord != NULL
			&& shadowDescriptor != NULL
			&& shadowRecord->shadowPolicy == MODERN_SHADOW_POLICY_NONE
			&& shadowRecord->shadowFallbackReason == MODERN_SHADOW_FALLBACK_RECEIVER_SAMPLING_UNAVAILABLE
			&& ( shadowDescriptor->flags & RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_RECEIVER_BLOCKED ) != 0
			&& ( shadowRecord->flags & ( MODERN_CLUSTER_LIGHT_FLAG_SHADOW_MAPPED | MODERN_CLUSTER_LIGHT_FLAG_SHADOW_FALLBACK | MODERN_CLUSTER_LIGHT_FLAG_SHADOW_CASCADE | MODERN_CLUSTER_LIGHT_FLAG_SHADOW_POINT ) ) == 0;
		const bool sampledHandoffValid =
			samplingReady
			&& shadowStats.receiverSamplingBlockedLights == 0
			&& shadowClusterStats.shadowReceiverBlockedLights == 0
			&& shadowClusterStats.shadowMappedLights > 0
			&& shadowRecord != NULL
			&& shadowDescriptor != NULL
			&& shadowRecord->shadowPolicy == MODERN_SHADOW_POLICY_MAPPED
			&& shadowRecord->shadowFallbackReason == MODERN_SHADOW_FALLBACK_NONE
			&& ( shadowDescriptor->flags & ( RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_RECEIVER_BLOCKED | RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_SAMPLING_READY ) ) == RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_SAMPLING_READY
			&& ( shadowRecord->flags & MODERN_CLUSTER_LIGHT_FLAG_SHADOW_MAPPED ) != 0;
		// live receiver sampling without a persistent-atlas slot (5c): the
		// synthetic light can never have a real ARB2 cache cell, so its
		// cluster record is individually slot-blocked while the planner
		// descriptor stays MAPPED - the designed per-light gating state
		const bool slotBlockedHandoffValid =
			samplingReady
			&& shadowClusterStats.shadowAtlasSlotBlockedLights > 0
			&& shadowClusterStats.shadowMappedLights == 0
			&& shadowRecord != NULL
			&& shadowDescriptor != NULL
			&& shadowRecord->shadowPolicy == MODERN_SHADOW_POLICY_NONE
			&& shadowRecord->shadowFallbackReason == MODERN_SHADOW_FALLBACK_RESOURCE_UNAVAILABLE
			&& ( shadowDescriptor->flags & RENDERER_MODERN_SHADOW_DESCRIPTOR_FLAG_ATLAS_SLOT ) == 0
			&& ( shadowRecord->flags & ( MODERN_CLUSTER_LIGHT_FLAG_SHADOW_MAPPED | MODERN_CLUSTER_LIGHT_FLAG_SHADOW_FALLBACK | MODERN_CLUSTER_LIGHT_FLAG_SHADOW_CASCADE | MODERN_CLUSTER_LIGHT_FLAG_SHADOW_POINT ) ) == 0;
		if ( shadowStats.available
			&& ( shadowClusterStats.shadowFallbackLights != 0
				|| shadowClusterStats.shadowDescriptorCount != shadowStats.descriptorCount
				|| shadowClusterStats.shadowDescriptorCapacity <= 0
				|| !descriptorCommonValid
				|| ( !blockedHandoffValid && !sampledHandoffValid && !slotBlockedHandoffValid ) ) ) {
			common->Printf(
				"RendererClusterGrid self-test failed: shadow receiver handoff invalid (sampling=%d plannerBlocked=%d clusterBlocked=%d mapped=%d fallback=%d descriptors=%d/%d cap=%d policy=%d reason=%d flags=0x%x descPolicy=%d descReason=%d descMap=%d descCompare=%d descBias=%d descTiles=%d descFlags=0x%x)\n",
				samplingReady ? 1 : 0,
				shadowStats.receiverSamplingBlockedLights,
				shadowClusterStats.shadowReceiverBlockedLights,
				shadowClusterStats.shadowMappedLights,
				shadowClusterStats.shadowFallbackLights,
				shadowClusterStats.shadowDescriptorCount,
				shadowStats.descriptorCount,
				shadowClusterStats.shadowDescriptorCapacity,
				shadowRecord != NULL ? static_cast<int>( shadowRecord->shadowPolicy ) : -1,
				shadowRecord != NULL ? static_cast<int>( shadowRecord->shadowFallbackReason ) : -1,
				shadowRecord != NULL ? shadowRecord->flags : 0,
				shadowDescriptor != NULL ? shadowDescriptor->policy : -1,
				shadowDescriptor != NULL ? shadowDescriptor->fallbackReason : -1,
				shadowDescriptor != NULL ? shadowDescriptor->mapType : -1,
				shadowDescriptor != NULL ? shadowDescriptor->compareMode : -1,
				shadowDescriptor != NULL ? shadowDescriptor->biasModel : -1,
				shadowDescriptor != NULL ? shadowDescriptor->tileCount : -1,
				shadowDescriptor != NULL ? shadowDescriptor->flags : 0 );
			return false;
		}
		if ( shadowStats.available && rg_clusteredLightingAvailable && rg_clusteredLightingInitialized ) {
			if ( !R_ModernClusteredLighting_UploadBuffers( shadowClusterStats )
				|| !shadowClusterStats.shadowDescriptorBufferReady
				|| shadowClusterStats.shadowDescriptorCount <= 0
				|| shadowClusterStats.uploadedShadowDescriptors != shadowClusterStats.shadowDescriptorCount
				|| shadowClusterStats.shadowDescriptorBytes <= 0 ) {
				common->Printf(
					"RendererClusterGrid self-test failed: shadow descriptor upload invalid (upload=%d ready=%d descriptors=%d/%d bytes=%d)\n",
					shadowClusterStats.buffersReady ? 1 : 0,
					shadowClusterStats.shadowDescriptorBufferReady ? 1 : 0,
					shadowClusterStats.uploadedShadowDescriptors,
					shadowClusterStats.shadowDescriptorCount,
					shadowClusterStats.shadowDescriptorBytes );
				return false;
			}
		}
		selfTestShadowDescriptorCount = shadowClusterStats.shadowDescriptorCount;
		selfTestUploadedShadowDescriptors = shadowClusterStats.uploadedShadowDescriptors;
		selfTestShadowDescriptorBytes = shadowClusterStats.shadowDescriptorBytes;
		selfTestShadowDescriptorBufferReady = shadowClusterStats.shadowDescriptorBufferReady;
	}

	viewLight_t stressLights[40];
	idRenderLightLocal stressDefs[40];
	R_ModernClusteredLighting_SetupSelfTestView( view, stressLights, stressDefs, 40 );
	packetFrame.Clear();
	if ( !packetFrame.AddScene( &view, true ) ) {
		common->Printf( "RendererClusterGrid self-test failed: could not add stress scene\n" );
		return false;
	}
	packetFrame.FinishScene();
	rendererClusteredLightingStats_t stressStats;
	R_ModernClusteredLighting_BuildFrame( packetFrame, true, stressStats );
	if ( !stressStats.frameValid || !stressStats.csrReady || !stressStats.lossless || stressStats.lightCount != 40 || stressStats.spillReferences != 0 || stressStats.unsampledSpillReferences != 0 || stressStats.lossyReferences != 0 || stressStats.overflowReferences != 0 || stressStats.maxLightsInCluster < 40 || stressStats.uploadedReferences != stressStats.lightReferences ) {
		common->Printf(
			"RendererClusterGrid self-test failed: CSR dense path invalid (valid=%d csr=%d lossless=%d lights=%d refs=%d/%d spill=%d/%d unsampled=%d lossy=%d overflow=%d/%d maxCluster=%d records=%d+%d cap=%d)\n",
			stressStats.frameValid ? 1 : 0,
			stressStats.csrReady ? 1 : 0,
			stressStats.lossless ? 1 : 0,
			stressStats.lightCount,
			stressStats.uploadedReferences,
			stressStats.lightReferences,
			stressStats.spillClusters,
			stressStats.spillReferences,
			stressStats.unsampledSpillReferences,
			stressStats.lossyReferences,
			stressStats.overflowClusters,
			stressStats.overflowReferences,
			stressStats.maxLightsInCluster,
			stressStats.clusterRecordCount,
			stressStats.flatIndexRecordCount,
			stressStats.flatIndexReferenceCapacity );
		return false;
	}

	common->Printf(
		"RendererClusterGrid self-test passed (grid=%dx%dx%d lights=%d point=%d projected=%d clusters=%d active=%d refs=%d uploaded=%d/%d indexRecords=%d csr=%d records=%d+%d cap=%d shadowDesc=%d/%d shadowBuffer=%d shadowBytes=%d compute=%d/%d dispatch=%d lossless=%d stressRefs=%d/%d stressMax=%d spill=%d/%d overflow=%d/%d maxCluster=%d/%d groups=%d ubo=%d ssbo=%d overlay=%d)\n",
		stats.tileCountX,
		stats.tileCountY,
		stats.sliceCountZ,
		stats.lightCount,
		stats.pointLights,
		stats.projectedLights,
		stats.clusterCount,
		stats.activeClusters,
		stats.lightReferences,
		stats.uploadedLights,
		stats.uploadedReferences,
		stats.uploadedGridIndexRecords,
		stats.csrReady ? 1 : 0,
		stats.clusterRecordCount,
		stats.flatIndexRecordCount,
		stats.flatIndexReferenceCapacity,
		selfTestUploadedShadowDescriptors,
		selfTestShadowDescriptorCount,
		selfTestShadowDescriptorBufferReady ? 1 : 0,
		selfTestShadowDescriptorBytes,
		stats.computeBinningReady ? 1 : 0,
		stats.computeBinningExecuted ? 1 : 0,
		stats.computeBinningDispatches,
		stats.lossless ? 1 : 0,
		stressStats.uploadedReferences,
		stressStats.lightReferences,
		stressStats.maxLightsInCluster,
		stressStats.spillClusters,
		stressStats.spillReferences,
		stats.overflowClusters,
		stats.overflowReferences,
		stats.maxLightsInCluster,
		stats.maxLightsPerCluster,
		stats.indexGroupsPerCluster,
		stats.uboFallbackReady ? 1 : 0,
		stats.shaderStorageReady ? 1 : 0,
		rg_clusteredLightingDebugProgram != 0 ? 1 : 0 );
	return true;
}
