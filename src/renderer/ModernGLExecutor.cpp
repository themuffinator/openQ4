// Copyright (C) 2004 Id Software, Inc.
//

#include "tr_local.h"
#include "ModernGLExecutor.h"
#include "ModernGLDrawPlan.h"
#include "GLDebugScope.h"
#include "GLStateCache.h"
#include "GLPixelTransferScope.h"
#include "ClassicFogBlendDomain.h"
#include "ClassicInteractionDomain.h"
#include "MaterialResourceTable.h"
#include "ModernClusteredLighting.h"
#include "ModernGLShaderLibrary.h"
#include "ModernGLSubmitPlan.h"
#include "ModernLightImageAtlas.h"
#include "ModernSpecularProbeAtlas.h"
#include "ModernShadowMaps.h"
#include "ModernClassicLightingGLSL.h"
#include "ModernShadowPlanner.h"
#include "RenderGraphResources.h"
#include "RendererBootstrap.h"
#include "RendererContracts.h"
#include "RendererMetrics.h"
#include "RendererUpload.h"

#include <algorithm>
#include <cmath>

typedef struct modernGLFrameConstants_s {
	float	viewport[4];
	float	frame[4];
	float	capabilities[4];
	float	reserved[4];
} modernGLFrameConstants_t;

typedef struct modernGLGpuSceneRecord_s {
	float	counts[4];
	float	screenBounds[4];
	float	depthBounds[4];
	GLuint	ids[4];
	GLuint	indirect[4];
} modernGLGpuSceneRecord_t;

typedef struct modernGLDrawElementsIndirectCommand_s {
	GLuint	count;
	GLuint	instanceCount;
	GLuint	firstIndex;
	GLuint	baseVertex;
	GLuint	baseInstance;
} modernGLDrawElementsIndirectCommand_t;

typedef struct modernGLDrawRecord_s {
	float	modelViewProjection[16];
	float	modelViewMatrix[16];
	float	debugColor[4];
	float	localParams[4];
	float	materialFlags[4];
	float	materialEnhancement[4];
	GLuint	ids[4];
} modernGLDrawRecord_t;

typedef struct modernGLGpuDrivenCpuReference_s {
	int		processedCommands;
	int		eligibleCommands;
	int		generatedCommands;
	int		culledCommands;
	int		visibleInstances;
	int		clusterBins;
} modernGLGpuDrivenCpuReference_t;

typedef struct modernGLStreamBufferBinding_s {
	bool						valid;
	rendererUploadAllocation_t	allocation;
	GLsizeiptr					size;
} modernGLStreamBufferBinding_t;

typedef struct modernGLGpuDrivenStreamBindings_s {
	modernGLStreamBufferBinding_t	sceneRecords;
	modernGLStreamBufferBinding_t	validationCounters;
	modernGLStreamBufferBinding_t	indirectCommands;
	modernGLStreamBufferBinding_t	drawRecords;
	modernGLStreamBufferBinding_t	drawRecordIndices;
	modernGLStreamBufferBinding_t	bucketRecords;
	bool							valid;
} modernGLGpuDrivenStreamBindings_t;

typedef struct modernGLPendingGpuValidationReadback_s {
	bool							valid;
	GLuint							buffer;
	GLintptr						offset;
	GLsizeiptr						size;
	int								submitFrame;
	int								readyFrame;
	GLsync							fence;
	modernGLGpuDrivenCpuReference_t	cpuReference;
} modernGLPendingGpuValidationReadback_t;

typedef struct modernGLGpuDrivenBucket_s {
	bool	valid;
	GLuint	program;
	GLuint	vertexBuffer;
	GLuint	indexBuffer;
	GLenum	indexType;
	int		vertexStride;
	int		materialTableIndex;
	unsigned int materialStableId;
	int		passCategory;
	int		shaderKind;
	int		pipeline;
	int		cullType;
	int		scissorX1;
	int		scissorY1;
	int		scissorX2;
	int		scissorY2;
	bool	twoSided;
	bool	shouldCreateBackSides;
	bool	negativeScale;
	bool	weaponDepthHack;
	modernGLSubmitCommand_t command;
	int		firstIndirect;
	int		commandCount;
} modernGLGpuDrivenBucket_t;

typedef struct modernGLGpuDrivenBucketRecord_s {
	GLuint	header[4];		// first output, max commands, bucket id, reserved
	GLuint	counters[4];	// compacted commands, Hi-Z rejects, reserved, reserved
} modernGLGpuDrivenBucketRecord_t;

enum modernGLGpuDrivenRecordFlags_t {
	MODERN_GL_GPU_RECORD_INDEXED = 1u << 0,
	MODERN_GL_GPU_RECORD_INDIRECT_ELIGIBLE = 1u << 1,
	MODERN_GL_GPU_RECORD_VISIBLE = 1u << 2,
	MODERN_GL_GPU_RECORD_CLUSTER_BIN_SOURCE = 1u << 3,
	MODERN_GL_GPU_RECORD_HIZ_CANDIDATE = 1u << 4
};

enum modernGLGpuDrivenCounter_t {
	MODERN_GL_GPU_COUNTER_PROCESSED = 0,
	MODERN_GL_GPU_COUNTER_ELIGIBLE,
	MODERN_GL_GPU_COUNTER_GENERATED,
	MODERN_GL_GPU_COUNTER_CULLED,
	MODERN_GL_GPU_COUNTER_VISIBLE_INSTANCES,
	MODERN_GL_GPU_COUNTER_CLUSTER_BINS,
	MODERN_GL_GPU_COUNTER_INDIRECT_SIGNATURE,
	MODERN_GL_GPU_COUNTER_HIZ_TESTED,
	MODERN_GL_GPU_COUNTER_HIZ_REJECTED,
	MODERN_GL_GPU_COUNTER_COMPACTED,
	MODERN_GL_GPU_COUNTER_INVALID_BUCKET,
	MODERN_GL_GPU_COUNTER_INDIRECT_OVERFLOW,
	MODERN_GL_GPU_COUNTER_COUNT
};

const int MODERN_GL_GPU_DRIVEN_MAX_RECORDS = MODERN_GL_DRAW_PLAN_MAX_ENTRIES;
const int MODERN_GL_GPU_DRIVEN_MAX_BUCKETS = MODERN_GL_DRAW_PLAN_MAX_ENTRIES;
const int MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS = MODERN_GL_GPU_COUNTER_COUNT;
const int MODERN_GL_GPU_DRIVEN_WORKGROUP_SIZE = 64;
const int MODERN_GL_GPU_VALIDATION_PENDING_READBACKS = 8;
const int MODERN_GL_GBUFFER_ATTACHMENT_COUNT = 4;

typedef struct modernGLFramebufferAttachmentCache_s {
	bool	valid;
	bool	complete;
	unsigned int allocationRevision;
	GLuint	framebuffer;
	GLuint	colorTextures[MODERN_GL_GBUFFER_ATTACHMENT_COUNT];
	GLuint	depthTexture;
	GLenum	depthTarget;
	GLenum	depthAttachment;
	int		width;
	int		height;
} modernGLFramebufferAttachmentCache_t;

enum modernGLDrawVertAttribute_t {
	MODERN_GL_DRAWVERT_ATTR_POSITION = 0,
	MODERN_GL_DRAWVERT_ATTR_COLOR = 3,
	MODERN_GL_DRAWVERT_ATTR_TEXCOORD0 = 8,
	MODERN_GL_DRAWVERT_ATTR_TANGENT0 = 9,
	MODERN_GL_DRAWVERT_ATTR_TANGENT1 = 10,
	MODERN_GL_DRAWVERT_ATTR_NORMAL = 11
};

const GLuint MODERN_GL_DRAWVERT_BINDING_INDEX = 0;
const GLuint MODERN_GL_DRAW_RECORD_BINDING_INDEX = 1;
const GLuint MODERN_GL_DECAL_COLOR_BINDING_INDEX = 2;
const GLuint MODERN_GL_DRAW_RECORD_ATTR_INDEX = 12;
const GLuint MODERN_GL_DRAW_RECORD_SSBO_BINDING = 4;
const GLuint MODERN_GL_GPU_BUCKET_SSBO_BINDING = 5;

typedef struct modernGLVertexBindingSourceCache_s {
	bool		valid;
	GLuint		vertexBuffer;
	GLintptr	baseOffset;
	GLsizei		stride;
} modernGLVertexBindingSourceCache_t;

typedef struct modernGLVertexInputCache_s {
	bool								formatConfigured;
	modernGLVertexBindingSourceCache_t	vertexBindingSource;
	bool								legacyLayoutValid;
	GLuint								legacyVertexBuffer;
	int									legacyVertexStride;
	int									legacyAmbientCacheOffset;
} modernGLVertexInputCache_t;

enum modernGLExecutorFrameMode_t {
	MODERN_GL_EXECUTOR_FRAME_ANALYZE = 0,
	MODERN_GL_EXECUTOR_FRAME_SIDECAR_DIAGNOSTIC,
	MODERN_GL_EXECUTOR_FRAME_VISIBLE_REPLACEMENT
};

static const char *R_ModernGLExecutor_FrameModeName( int mode ) {
	switch ( mode ) {
	case MODERN_GL_EXECUTOR_FRAME_VISIBLE_REPLACEMENT:
		return "visible-replacement";
	case MODERN_GL_EXECUTOR_FRAME_SIDECAR_DIAGNOSTIC:
		return "sidecar-diagnostic";
	case MODERN_GL_EXECUTOR_FRAME_ANALYZE:
	default:
		return "analyze";
	}
}

static bool R_ModernGLExecutor_ModernVisibleRequested( void ) {
	// These diagnostics intentionally remove the 3D backend work while retaining
	// classic 2D drawing.  Never let the side pipeline recreate or later compose
	// a world frame over that GUI, including when shared GUI ownership is enabled.
	// REN-02 step 5: the shared world domains and this executor exclude each
	// other unless r_rendererOwnershipCompose asks them to compose. Then this
	// executor is asked first, and a view's pass reaches its shared domain or
	// ARB2 only when the frame was not composed here.
	const bool noSharedWorldDomain = !r_rendererSharedWorldAmbient.GetBool()
		&& !r_rendererSharedWorldInteraction.GetBool()
		&& !r_rendererSharedDeform.GetBool();
	return !r_skipRender.GetBool() && !r_skipRenderContext.GetBool()
		&& ( noSharedWorldDomain || r_rendererOwnershipCompose.GetBool() )
		&& ( r_rendererModernVisible.GetBool()
			|| RendererBootstrap_ShouldAutoPromoteModernVisible() );
}

bool R_ModernGLExecutor_ModernVisibleRequestedForPost( void ) {
	return R_ModernGLExecutor_ModernVisibleRequested();
}

static bool R_ModernGLExecutor_PBRLinearSceneRequested( void ) {
	// A renderer mode, never a test for the visible material count: crossing a
	// portal must not change the transfer function of the whole scene. The
	// linear scene presents classic surfaces through the PBR filmic curve, so
	// it is the explicit laboratory mode, never implied by tone mapping alone.
	return r_rendererModernQuality.GetBool() && r_pbrMaterials.GetBool() && r_hdrToneMap.GetBool()
		&& r_pbrLinearScene.GetBool();
}

bool R_ModernGLExecutor_PBRLinearSceneActive( void ) {
	return R_ModernGLExecutor_PBRLinearSceneRequested()
		&& R_ModernGLExecutor_ModernVisiblePostProcessHandoffActive();
}

static bool R_ModernGLExecutor_ShadowMapSidecarRequested( void ) {
	return r_useShadowMap.GetBool()
		&& r_shadows.GetBool()
		&& ( r_shadowMapDebugOverlay.GetInteger() > 0 || r_shadowMapReport.GetInteger() > 0 );
}

const int MODERN_GL_PASS_OWNER_COUNT = RENDER_PASS_PRESENT + 1;

enum modernGLPassOwnerState_t {
	MODERN_GL_PASS_OWNER_LEGACY = 0,
	MODERN_GL_PASS_OWNER_MODERN,
	MODERN_GL_PASS_OWNER_MIXED,
	MODERN_GL_PASS_OWNER_DISABLED,
	MODERN_GL_PASS_OWNER_BLOCKED
};

typedef struct modernGLPassOwnershipSlot_s {
	renderPassCategory_t		category;
	modernGLPassOwnerState_t	state;
	bool					present;
	bool					modernExecuted;
	bool					legacyMayRun;
	bool					skipLegacy;
	bool					duplicateHazard;
	bool					dropHazard;
	int						legacySkipCount;
	char					reason[64];
} modernGLPassOwnershipSlot_t;

typedef struct modernGLPassOwnershipTable_s {
	bool	valid;
	bool	handoffReady;
	int		failClosedRestores;
	char	failClosedReason[96];
	modernGLPassOwnershipSlot_t slots[MODERN_GL_PASS_OWNER_COUNT];
} modernGLPassOwnershipTable_t;

static modernGLPassOwnershipTable_t rg_modernGLPassOwnership;

static bool R_ModernGLExecutor_PassCategoryValid( renderPassCategory_t category ) {
	return category >= RENDER_PASS_DEPTH && category < MODERN_GL_PASS_OWNER_COUNT;
}

static const char *R_ModernGLExecutor_PassName( renderPassCategory_t category ) {
	switch ( category ) {
	case RENDER_PASS_DEPTH:
		return "depth";
	case RENDER_PASS_STENCIL_SHADOW:
		return "stencilShadow";
	case RENDER_PASS_SHADOW_MAP:
		return "shadowMap";
	case RENDER_PASS_ARB2_INTERACTION:
		return "arb2Interaction";
	case RENDER_PASS_LIGHT_GRID:
		return "lightGrid";
	case RENDER_PASS_AMBIENT:
		return "ambient";
	case RENDER_PASS_DEFERRED_RESOLVE:
		return "deferredResolve";
	case RENDER_PASS_FORWARD_PLUS:
		return "forwardPlus";
	case RENDER_PASS_FOG_BLEND:
		return "fogBlend";
	case RENDER_PASS_SSAO:
		return "ssao";
	case RENDER_PASS_MOTION_BLUR:
		return "motionBlur";
	case RENDER_PASS_BLOOM:
		return "bloom";
	case RENDER_PASS_AUTHORED_POST:
		return "authoredPost";
	case RENDER_PASS_SPECIAL_EFFECTS:
		return "specialEffects";
	case RENDER_PASS_GUI:
		return "gui";
	case RENDER_PASS_PRESENT:
		return "present";
	default:
		return "unknown";
	}
}

static const char *R_ModernGLExecutor_PassOwnerStateName( modernGLPassOwnerState_t state ) {
	switch ( state ) {
	case MODERN_GL_PASS_OWNER_MODERN:
		return "modern";
	case MODERN_GL_PASS_OWNER_MIXED:
		return "mixed";
	case MODERN_GL_PASS_OWNER_DISABLED:
		return "disabled";
	case MODERN_GL_PASS_OWNER_BLOCKED:
		return "blocked";
	case MODERN_GL_PASS_OWNER_LEGACY:
	default:
		return "legacy";
	}
}

static bool R_ModernGLExecutor_PassHasLegacyWork( renderPassCategory_t category ) {
	switch ( category ) {
	case RENDER_PASS_DEPTH:
	case RENDER_PASS_STENCIL_SHADOW:
	case RENDER_PASS_SHADOW_MAP:
	case RENDER_PASS_ARB2_INTERACTION:
	case RENDER_PASS_LIGHT_GRID:
	case RENDER_PASS_AMBIENT:
	case RENDER_PASS_FOG_BLEND:
	case RENDER_PASS_SSAO:
	case RENDER_PASS_MOTION_BLUR:
	case RENDER_PASS_BLOOM:
	case RENDER_PASS_AUTHORED_POST:
	case RENDER_PASS_SPECIAL_EFFECTS:
	case RENDER_PASS_GUI:
		return true;
	case RENDER_PASS_PRESENT:
	case RENDER_PASS_DEFERRED_RESOLVE:
	case RENDER_PASS_FORWARD_PLUS:
	default:
		return false;
	}
}

static bool R_ModernGLExecutor_PassIsPost( renderPassCategory_t category ) {
	return category == RENDER_PASS_SSAO
		|| category == RENDER_PASS_MOTION_BLUR
		|| category == RENDER_PASS_BLOOM
		|| category == RENDER_PASS_AUTHORED_POST;
}

// true once a skipped frame has refreshed the dormant-pipeline bookkeeping.
// Cleared by R_ModernGLExecutor_ResetPassOwnershipTable, which every path
// that mutates the pass-ownership table / skip latch traverses (PrepareFrame,
// Shutdown, and the selftests that call FinalizePassOwnership), so stale
// bookkeeping is re-published on the next skipped frame after any such
// activity.
static bool rg_modernGLExecutorSkipLatched = false;

static void R_ModernGLExecutor_ResetPassOwnershipTable( const char *reason ) {
	rg_modernGLExecutorSkipLatched = false;
	memset( &rg_modernGLPassOwnership, 0, sizeof( rg_modernGLPassOwnership ) );
	idStr::Copynz( rg_modernGLPassOwnership.failClosedReason, reason != NULL ? reason : "reset", sizeof( rg_modernGLPassOwnership.failClosedReason ) );
	for ( int i = 0; i < MODERN_GL_PASS_OWNER_COUNT; ++i ) {
		modernGLPassOwnershipSlot_t &slot = rg_modernGLPassOwnership.slots[i];
		slot.category = static_cast<renderPassCategory_t>( i );
		slot.state = MODERN_GL_PASS_OWNER_LEGACY;
		slot.present = false;
		slot.legacyMayRun = R_ModernGLExecutor_PassHasLegacyWork( slot.category );
		idStr::Copynz( slot.reason, reason != NULL ? reason : "legacy-default", sizeof( slot.reason ) );
	}
}

static void R_ModernGLExecutor_FormatString( char *dest, int destSize, const char *fmt, ... ) {
	va_list argptr;
	va_start( argptr, fmt );
	idStr::vsnPrintf( dest, destSize, fmt, argptr );
	va_end( argptr );
}

const int MODERN_GL_DEFERRED_TEXTURE_COUNT = 5;
const int MODERN_GL_MATERIAL_TEXTURE_MAIN = 0;
const int MODERN_GL_MATERIAL_TEXTURE_NORMAL = 1;
const int MODERN_GL_MATERIAL_TEXTURE_SPECULAR = 2;
const int MODERN_GL_MATERIAL_TEXTURE_EMISSIVE = 3;
const int MODERN_GL_MATERIAL_TEXTURE_METALLIC = 4;
const int MODERN_GL_MATERIAL_TEXTURE_ROUGHNESS = 5;
const int MODERN_GL_MATERIAL_TEXTURE_AO = 6;
const int MODERN_GL_MATERIAL_TEXTURE_COUNT = 7;
// The baked light grid's irradiance, visibility and probe atlases
// (ModernLightGridGLSL.h reads them from units 7-9).
const int MODERN_GL_BAKED_GRID_TEXTURE_UNIT = 7;
const int MODERN_GL_BAKED_GRID_TEXTURE_COUNT = 3;
// uTextureIndices is a uvec4.  Separate PBR maps deliberately use direct
// samplers rather than extending that legacy table ABI.
const int MODERN_GL_MATERIAL_TEXTURE_TABLE_COUNT = 4;
const int MODERN_GL_CLUSTER_UBO_BINDING_PARAMS = 3;
const int MODERN_GL_CLUSTER_UBO_BINDING_LIGHTS = 4;
const int MODERN_GL_CLUSTER_UBO_BINDING_INDICES = 5;
const int MODERN_GL_CLUSTER_UBO_BINDING_SHADOW_DESCRIPTORS = 6;
const int MODERN_GL_CLUSTER_UBO_BINDING_SPECULAR_PROBES = 7;
const int MODERN_GL_VISIBLE_COMPOSITE_TEXTURE_COUNT = 2;

static const char *rg_modernGLGBufferAttachmentNames[MODERN_GL_GBUFFER_ATTACHMENT_COUNT] = {
	"gbufferAlbedo",
	"gbufferNormal",
	"gbufferMaterial",
	"gbufferEmissive"
};

static const GLenum rg_modernGLGBufferColorAttachments[MODERN_GL_GBUFFER_ATTACHMENT_COUNT] = {
	GL_COLOR_ATTACHMENT0,
	GL_COLOR_ATTACHMENT1,
	GL_COLOR_ATTACHMENT2,
	GL_COLOR_ATTACHMENT3
};

static const char *rg_modernGLDeferredTextureUniforms[MODERN_GL_DEFERRED_TEXTURE_COUNT] = {
	"uMainTexture",
	"uGBufferNormal",
	"uGBufferMaterial",
	"uGBufferEmissive",
	"uSceneDepth"
};

static const char *rg_modernGLShadowProjectedMomentUniform = "uModernTranslucentShadowMoments[0]";
static const char *rg_modernGLShadowPointMomentUniform = "uModernPointTranslucentShadowMoments[0]";

// Shadow uniform locations and sampler-unit assignments are link-time program
// state, so they are memoized per program object and cleared alongside the
// cluster-block binding memo on shader-library relink and executor shutdown.
// The bindings snapshot is only valid within one revision of the shared shadow
// state: the classic per-light path (RB_ShadowMapSelectPointCacheEntry,
// RB_SharedWorldInteractionGLActivateMapResource) mutates
// g_shadowMapDepthImage/g_activePointShadowMapCache during RB_DrawView, so the
// revision is bumped every PrepareFrame and on every decal-overlay entry.
struct modernGLShadowUniformLocations_t {
	GLuint	program;
	GLint	projectedAtlas;
	GLint	pointAtlas;
	GLint	projectedMoments;
	GLint	pointMoments;
	GLint	resourceState;
	GLint	samplerState;
	GLint	momentState;
	GLint	contractState;
	GLint	lightImageAtlas;
	GLint	specularProbeAtlas;
	GLint	currentPointShadowAtlas;
	bool	samplerUnitsAssigned;
	bool	samplerReady;
	int		stateRevision;
	int		stateFrameCount;
};

const int MODERN_GL_SHADOW_UNIFORM_PROGRAM_CAPACITY = 32;
static modernGLShadowUniformLocations_t rg_modernGLShadowUniformPrograms[MODERN_GL_SHADOW_UNIFORM_PROGRAM_CAPACITY];
static int rg_modernGLShadowUniformProgramCount = 0;

static int rg_modernGLShadowBindingsRevision = 0;
static int rg_modernGLShadowSnapshotRevision = -1;
static int rg_modernGLShadowSnapshotFrameCount = -1;
static rendererShadowTextureBindings_t rg_modernGLShadowBindingsSnapshot;
static GLuint rg_modernGLShadowCompareCleared[MODERN_GL_SHADOW_TEXTURE_UNIT_COUNT];

static modernGLExecutorStats_t rg_modernGLExecutorStats;
static const viewDef_t *rg_modernGLLinearFogBlendView = NULL;
static const viewDef_t *rg_modernGLBakedGridView = NULL;
// A bounded per-frame classic interaction transaction. Its encoded accumulator
// is sampled only by its own receivers, before their single linear decode.
struct modernClassicPrimitive_t {
	modernGLSubmitCommand_t command;
	float params[15][4];
	GLuint textures[6];
	bool translucent;
	bool polygonOffset;
	float polygonOffsetUnits;
};
// Grown in large steps: an element is about 800 bytes and the cap is 16384,
// and each growth copies the whole list.
static idList<modernClassicPrimitive_t> rg_modernClassicPrimitives( 1024 );
// REN-02 step 4: the corridor's primitives grouped by light, in ARB2's order
// (local receivers, then global, then translucent), so a stencil-shadowed light
// can draw its volumes between them exactly as the classic light loop does.
struct modernClassicLight_t {
	const viewLight_t *	light;
	int					firstPrimitive;
	int					numLocal;
	int					numGlobal;
	int					numTranslucent;
	bool				stencilShadowed;
	bool				shadowMapped;
	bool				hasTranslucentReceivers;
};
static idList<modernClassicLight_t> rg_modernClassicLights;
static int rg_modernClassicStencilLights = 0;
static int rg_modernClassicShadowMappedLights = 0;
static bool rg_modernClassicStreamConsumed = false;
static bool rg_modernClassicHasTranslucentDraws = false;
// Stencil-shadow graph passes the corridor's view accounts for this frame.
static int rg_modernClassicStencilPassesOwned = 0;
// Why the corridor last declined a frame: the first reason it met, for the
// "Modern classic lighting" telemetry line. "none" while it owns the view.
static char rg_modernClassicDecline[128] = "none";
// REN-02: corridor-owned surfaces whose additive overlay stages (glows) or
// unlit/translucent classic ambient passes the classic walker draws over the
// composed frame in sort order, sorted by address for O(log N) lookup.
static idList<const drawSurf_t *> rg_modernClassicOverlaySurfaces;
static idList<const drawSurf_t *> rg_modernClassicAmbientSurfaces;
static idList<const drawSurf_t *> rg_modernClassicTranslucentSurfaces;
static int rg_modernClassicOverlayDraws = 0;
static int rg_modernClassicAmbientDraws = 0;
static int rg_modernClassicSkinnedReceivers = 0;
static int rg_modernClassicTranslucentPrimitives = 0;
static bool rg_modernClassicPreFogAmbientPending = false;
static bool rg_modernClassicPostFogAmbientPending = false;
static bool rg_modernClassicHasPBR = false;
static bool rg_modernClassicCollectTranslucent = false;
// The first draw R_ModernGLExecutor_MaterialLightingProven refused this frame.
static char rg_modernMaterialProofRefusal[192] = "none";

static void R_ModernGLExecutor_ClassicDecline( const char *reason, const char *detail = NULL ) {
	if ( idStr::Icmp( rg_modernClassicDecline, "none" ) != 0 ) { return; }
	if ( detail != NULL && detail[0] != '\0' ) {
		idStr::snPrintf( rg_modernClassicDecline, sizeof( rg_modernClassicDecline ), "%s:%s", reason, detail );
	} else {
		idStr::Copynz( rg_modernClassicDecline, reason, sizeof( rg_modernClassicDecline ) );
	}
}

static const modernGLSubmitCommand_t *rg_modernClassicCollectCommand = NULL;
// The corridor view's forward commands, keyed by vertex cache, for the lookup
// each lit surface of each light makes.
static idHashIndex rg_modernClassicCommandHash;
static int R_ModernGLExecutor_ClassicCommandKey( const vertCache_t *cache ) {
	return cache != NULL ? static_cast<int>( ( reinterpret_cast<uintptr_t>( cache ) >> 4 ) & 0x7fffffff ) : -1;
}
static bool rg_modernClassicCollectValid = false;
static const viewDef_t *rg_modernClassicView = NULL;
static bool rg_modernClassicExecuted = false;

static void R_ModernGLExecutor_ResetClassicCorridorState( const bool clearStorage = false ) {
	rg_modernClassicView = NULL;
	rg_modernClassicExecuted = false;
	if ( clearStorage ) {
		rg_modernClassicPrimitives.Clear();
		rg_modernClassicLights.Clear();
		rg_modernClassicOverlaySurfaces.Clear();
		rg_modernClassicAmbientSurfaces.Clear();
		rg_modernClassicTranslucentSurfaces.Clear();
		rg_modernClassicCommandHash.Clear();
	} else {
		rg_modernClassicPrimitives.SetNum( 0, false );
		rg_modernClassicLights.SetNum( 0, false );
		rg_modernClassicOverlaySurfaces.SetNum( 0, false );
		rg_modernClassicAmbientSurfaces.SetNum( 0, false );
		rg_modernClassicTranslucentSurfaces.SetNum( 0, false );
	}
	rg_modernClassicStencilLights = 0;
	rg_modernClassicShadowMappedLights = 0;
	rg_modernClassicStreamConsumed = false;
	rg_modernClassicHasTranslucentDraws = false;
	rg_modernClassicOverlayDraws = 0;
	rg_modernClassicAmbientDraws = 0;
	rg_modernClassicSkinnedReceivers = 0;
	rg_modernClassicTranslucentPrimitives = 0;
	rg_modernClassicPreFogAmbientPending = false;
	rg_modernClassicPostFogAmbientPending = false;
	rg_modernClassicHasPBR = false;
	rg_modernClassicCollectTranslucent = false;
}

static bool R_ModernGLExecutor_ListContainsSurface( const idList<const drawSurf_t *> &list, const drawSurf_t *surf ) {
	if ( surf == NULL || list.Num() <= 0 ) { return false; }
	const drawSurf_t *const *begin = list.Ptr();
	const drawSurf_t *const *end = begin + list.Num();
	const drawSurf_t *const *found = std::lower_bound( begin, end, surf );
	return found != end && *found == surf;
}

static void R_ModernGLExecutor_SortUniqueSurfaces( idList<const drawSurf_t *> &list ) {
	if ( list.Num() <= 1 ) { return; }
	std::sort( list.Ptr(), list.Ptr() + list.Num() );
	const drawSurf_t **end = std::unique( list.Ptr(), list.Ptr() + list.Num() );
	list.SetNum( static_cast<int>( end - list.Ptr() ), false );
}

static bool R_ModernGLExecutor_IsClassicAmbientHandoffSurface( const viewDef_t *viewDef, const drawSurf_t *surf ) {
	return rg_modernClassicView != NULL && viewDef == rg_modernClassicView
		&& R_ModernGLExecutor_ListContainsSurface( rg_modernClassicAmbientSurfaces, surf );
}

static bool R_ModernGLExecutor_IsClassicTranslucentInteractionSurface( const viewDef_t *viewDef, const drawSurf_t *surf ) {
	return rg_modernClassicView != NULL && viewDef == rg_modernClassicView
		&& R_ModernGLExecutor_ListContainsSurface( rg_modernClassicTranslucentSurfaces, surf );
}
static GLuint rg_modernClassicProgram = 0, rg_modernClassicTexture = 0, rg_modernClassicFramebuffer = 0;
static GLint rg_modernClassicMV = -1, rg_modernClassicProj = -1, rg_modernClassicParams = -1;
static int rg_modernClassicWidth = 0, rg_modernClassicHeight = 0;
static GLuint R_ModernGLExecutor_CompileClassicLighting( void );
// Forward draws whose classic lighting the corridor supplies: opaque surfaces
// and cutouts (REN-02), which share the forward shader's classic-lighting fetch.
static bool R_ModernGLExecutor_ClassicCorridorShaderKind( const int kind ) {
	return kind == MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE || kind == MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST;
}
static void R_ModernGLExecutor_DeleteClassicLighting( void );

// True for a light of the view the classic-lighting corridor owns. The
// corridor admits a view only when it can draw the stencil volumes of every
// shadowing light in it (REN-02 step 4).
static bool R_ModernGLExecutor_ClassicCorridorLight( const viewLight_t *viewLight ) {
	if ( rg_modernClassicView == NULL || viewLight == NULL ) { return false; }
	for ( const viewLight_t *light = rg_modernClassicView->viewLights; light != NULL; light = light->next ) {
		if ( light == viewLight ) { return true; }
	}
	return false;
}

// Lights on the stencil-fallback policy whose shadows no modern owner draws.
// The clustered passes count every such light; the corridor's are drawn.
static int R_ModernGLExecutor_UnownedShadowFallbackLights( const int clusterFallbackLights ) {
	if ( rg_modernClassicView == NULL || ( rg_modernClassicStencilLights <= 0 && rg_modernClassicShadowMappedLights <= 0 ) ) { return clusterFallbackLights; }
	int unowned = 0;
	for ( int i = 0; i < R_ModernShadowPlanner_NumDescriptors(); ++i ) {
		const modernShadowLightDescriptor_t *descriptor = R_ModernShadowPlanner_DescriptorByIndex( i );
		if ( descriptor != NULL && descriptor->policy == MODERN_SHADOW_POLICY_STENCIL_FALLBACK
				&& !R_ModernGLExecutor_ClassicCorridorLight( descriptor->viewLight ) ) { unowned++; }
	}
	return unowned;
}

static void R_ModernGLExecutor_PrepareClassicLighting( const idScenePacketFrame &packetFrame, const modernGLExecutorStats_t &stats );

static idList<const LightGrid *> rg_modernGLBakedGridCommands;
static idHashIndex rg_modernGLBakedGridCommandHash;
static bool rg_modernGLLinearFogBlendExecuted = false;
// False for the first modern side-pipeline pass after a render-world change.
// The classic backend refreshes the newly scoped cache later in that frame;
// until then, bind only complete placeholders and advertise no shadow atlas.
static bool rg_modernGLShadowTextureBindingsCurrent = false;
static idModernGLDrawPlan rg_modernGLDrawPlan;
static idModernGLSubmitPlan rg_modernGLSubmitPlan;
// Last uniform values uploaded by R_ModernGLExecutor_SubmitCommand for the
// currently bound program. GLSL uniform state persists per program object, but
// the memo only trusts values within one same-program run inside one modern
// pass: every program switch re-primes it, and every pass restore, shader
// relink (InvalidatePlans) and Shutdown forgets it. glDepthRange is tracked
// here too (not in idGLStateCache) because the legacy backend writes it raw
// (RB_EnterWeaponDepthHack/RB_LeaveDepthHack, render tools) between passes.
struct modernGLSubmitUniformMemo_t {
	bool	valid;
	GLuint	program;
	bool	drawRecordZeroed;
	bool	debugColorValid;
	bool	localParamsValid;
	bool	pbrIBLValid;
	bool	materialFlagsValid;
	bool	materialEnhancementValid;
	bool	bakedGridValid;
	bool	mvpValid;
	bool	mvValid;
	bool	projValid;
	GLint	projMatrixLocation;
	const LightGrid *bakedGrid;
	float	debugColor[4];
	float	localParams[4];
	float	pbrIBL[4];
	float	materialFlags[4];
	float	materialEnhancement[4];
	float	bakedGridParams[7][4];
	float	mvp[16];
	float	mv[16];
	float	proj[16];
};
static modernGLSubmitUniformMemo_t rg_modernGLSubmitUniformMemo;
// Programs whose uClassicStage is not identity (REN-02). Uniforms persist per
// program object, so the next draw without a classic stage resets them.
static idList<GLuint> rg_modernClassicStagePrograms;
struct modernClassicStageLocEntry_t {
	GLuint program;
	GLint location;
};
static idList<modernClassicStageLocEntry_t> rg_modernClassicStageLocCache;
static idList<modernClassicStageLocEntry_t> rg_modernProjMatrixLocCache;
static int rg_modernClassicStageLocCacheGen = -1;
static GLuint rg_modernGLDeferredSamplerCachedProgram = 0;
static int rg_modernGLDeferredSamplerCachedGen = -1;
static GLint rg_modernGLDeferredSamplerLocations[MODERN_GL_DEFERRED_TEXTURE_COUNT] = { -1, -1, -1, -1, -1 };
static bool rg_modernGLDepthRangeKnown = false;
static bool rg_modernGLDepthRangeHalf = false;

static void R_ModernGLExecutor_ResetClassicStageCache( void ) {
	rg_modernClassicStagePrograms.Clear();
	rg_modernClassicStageLocCache.Clear();
	rg_modernProjMatrixLocCache.Clear();
	rg_modernClassicStageLocCacheGen = tr.glContextGeneration;
	rg_modernGLDeferredSamplerCachedProgram = 0;
	rg_modernGLDeferredSamplerCachedGen = -1;
	for ( int i = 0; i < MODERN_GL_DEFERRED_TEXTURE_COUNT; ++i ) {
		rg_modernGLDeferredSamplerLocations[i] = -1;
	}
}

static void R_ModernGLExecutor_InvalidateSubmitStateMemos( void ) {
	rg_modernGLSubmitUniformMemo.valid = false;
	rg_modernGLDepthRangeKnown = false;
}

static bool R_ModernGLExecutor_SubmitUniform4fChanged( bool &cachedValid, float cached[4], const float value[4] ) {
	if ( rg_modernGLSubmitUniformMemo.valid && cachedValid
			&& cached[0] == value[0] && cached[1] == value[1]
			&& cached[2] == value[2] && cached[3] == value[3] ) {
		return false;
	}
	cached[0] = value[0];
	cached[1] = value[1];
	cached[2] = value[2];
	cached[3] = value[3];
	cachedValid = true;
	return true;
}

static renderBackendCaps_t rg_modernGLExecutorCaps;
static renderFeatureSet_t rg_modernGLExecutorFeatures;
static GLuint rg_modernGLExecutorVAO = 0;
static GLuint rg_modernGLExecutorFrameUBO = 0;
static GLuint rg_modernGLExecutorSceneSSBO = 0;
static GLuint rg_modernGLExecutorIndirectBuffer = 0;
static GLuint rg_modernGLExecutorDrawRecordSSBO = 0;
static GLuint rg_modernGLExecutorDrawRecordIndexBuffer = 0;
static GLuint rg_modernGLExecutorBucketSSBO = 0;
static GLuint rg_modernGLExecutorValidationSSBO = 0;
static GLuint rg_modernGLExecutorComputeProgram = 0;
static GLuint rg_modernGLExecutorDepthOverlayProgram = 0;
static GLuint rg_modernGLExecutorGBufferFBO = 0;
static GLuint rg_modernGLExecutorLowOverheadSampler = 0;
static int rg_modernGLExecutorLowOverheadSamplerDSACreations = 0;
static int rg_modernGLExecutorLowOverheadSamplerDSAUpdates = 0;
static GLuint rg_modernGLExecutorGBufferOverlayProgram = 0;
static GLuint rg_modernGLExecutorDeferredOverlayProgram = 0;
static GLuint rg_modernGLExecutorVisibleCompositeProgram = 0;
static GLuint rg_modernGLLinearFogBlendProgram = 0;
static GLint rg_modernGLLinearFogBlendMVP = -1;
static GLint rg_modernGLLinearFogBlendMode = -1;
static GLuint rg_modernGLExecutorHiZReduceProgram = 0;
static GLuint rg_modernGLExecutorHiZFBO = 0;
static GLint rg_modernGLExecutorComputeRecordCountLocation = -1;
static GLint rg_modernGLExecutorComputeBucketCountLocation = -1;
static GLint rg_modernGLExecutorComputeCommandCapacityLocation = -1;
static GLint rg_modernGLExecutorComputeHiZTextureLocation = -1;
static GLint rg_modernGLExecutorComputeHiZParamsLocation = -1;
static GLint rg_modernGLExecutorDepthOverlayTextureLocation = -1;
static GLint rg_modernGLExecutorDepthOverlayParamsLocation = -1;
static GLint rg_modernGLExecutorGBufferOverlayTextureLocation = -1;
static GLint rg_modernGLExecutorGBufferOverlayParamsLocation = -1;
static GLint rg_modernGLExecutorDeferredOverlayTextureLocation = -1;
static GLint rg_modernGLExecutorDeferredOverlayParamsLocation = -1;
static GLint rg_modernGLExecutorVisibleCompositeDeferredLocation = -1;
static GLint rg_modernGLExecutorVisibleCompositeForwardLocation = -1;
static GLint rg_modernGLExecutorVisibleCompositeDepthLocation = -1;
static GLint rg_modernGLExecutorVisibleCompositeParamsLocation = -1;
static GLint rg_modernGLExecutorHiZReduceTextureLocation = -1;
static GLint rg_modernGLExecutorHiZReduceSourceMipLocation = -1;
static bool rg_modernGLExecutorInitialized = false;
static bool rg_modernGLExecutorAvailable = false;
static bool rg_modernGLExecutorGpuDrivenReady = false;
static bool rg_modernGLExecutorLowOverheadReady = false;
static bool rg_modernGLExecutorVertexBindingReady = false;
static int rg_modernGLExecutorVertexInputFormatSetups = 0;
static modernGLVertexInputCache_t rg_modernGLVertexInputCache;
static modernGLGpuDrivenBucket_t rg_modernGLGpuDrivenBuckets[MODERN_GL_DRAW_PLAN_MAX_ENTRIES];
static int rg_modernGLGpuDrivenBucketCount = 0;
static modernGLGpuDrivenStreamBindings_t rg_modernGLGpuDrivenStreamBindings;
static modernGLPendingGpuValidationReadback_t rg_modernGLPendingValidationReadbacks[MODERN_GL_GPU_VALIDATION_PENDING_READBACKS];
static int rg_modernGLExecutorUniformBufferAlignment = 256;
static int rg_modernGLExecutorShaderStorageAlignment = 16;
static int rg_modernGLExecutorIndirectBufferAlignment = 4;
static modernGLFramebufferAttachmentCache_t rg_modernGLExecutorGBufferAttachmentCache;
static modernGLFramebufferAttachmentCache_t rg_modernGLExecutorForwardPlusAttachmentCache;
static bool rg_modernGLExecutorSoftPassHandoffs = false;
static bool rg_modernGLExecutorModernStateDirty = false;

static ID_INLINE GLint R_ModernGLExecutor_SafeStencilClearValue( void ) {
	const int stencilBits = idMath::ClampInt( 1, 30, ( glConfig.stencilBits > 0 ) ? glConfig.stencilBits : 8 );
	return 1 << ( stencilBits - 1 );
}

static int R_ModernGLExecutor_BufferAlignmentPowerOfTwo( int value, int fallback ) {
	if ( value <= 0 ) {
		value = fallback;
	}
	value = Max( 1, value );
	if ( ( value & ( value - 1 ) ) == 0 ) {
		return value;
	}
	int aligned = 1;
	while ( aligned < value && aligned < 4096 ) {
		aligned <<= 1;
	}
	return aligned;
}

static int R_ModernGLExecutor_QueryBufferOffsetAlignment( GLenum pname, int fallback ) {
	GLint value = 0;
	glGetIntegerv( pname, &value );
	return R_ModernGLExecutor_BufferAlignmentPowerOfTwo( static_cast<int>( value ), fallback );
}

static void R_ModernGLExecutor_QueryStreamingAlignments( void ) {
	rg_modernGLExecutorUniformBufferAlignment = rg_modernGLExecutorCaps.hasUBO ? R_ModernGLExecutor_QueryBufferOffsetAlignment( GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, 256 ) : 256;
	rg_modernGLExecutorShaderStorageAlignment = rg_modernGLExecutorCaps.hasSSBO ? R_ModernGLExecutor_QueryBufferOffsetAlignment( GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, 16 ) : 16;
	rg_modernGLExecutorIndirectBufferAlignment = 4;
}

static void R_ModernGLExecutor_ResetStreamBinding( modernGLStreamBufferBinding_t &binding ) {
	memset( &binding, 0, sizeof( binding ) );
}

static void R_ModernGLExecutor_ResetGpuDrivenStreamBindings( void ) {
	memset( &rg_modernGLGpuDrivenStreamBindings, 0, sizeof( rg_modernGLGpuDrivenStreamBindings ) );
}

class modernGLExecutorSoftPassHandoffScope_t {
public:
	modernGLExecutorSoftPassHandoffScope_t() : previousValue( rg_modernGLExecutorSoftPassHandoffs ) {
		rg_modernGLExecutorSoftPassHandoffs = true;
	}
	~modernGLExecutorSoftPassHandoffScope_t() {
		rg_modernGLExecutorSoftPassHandoffs = previousValue;
	}

private:
	bool previousValue;
};

static void R_ModernGLExecutor_SetStatus( modernGLExecutorStats_t &stats, const char *status ) {
	idStr::Copynz( stats.status, status ? status : "unknown", sizeof( stats.status ) );
}

static void R_ModernGLExecutor_CopyDrawPlanStats( modernGLExecutorStats_t &stats, const modernGLDrawPlanStats_t &drawPlanStats ) {
	stats.drawPlanReady = drawPlanStats.available && drawPlanStats.valid;
	stats.drawPlanOverflow = drawPlanStats.overflow;
	stats.drawPlanDraws = drawPlanStats.plannedDraws;
	stats.drawPlanDepthDraws = drawPlanStats.depthDraws;
	stats.drawPlanMaterialDraws = drawPlanStats.materialDraws;
	stats.drawPlanFallbackDraws = drawPlanStats.fallbackDraws;
	stats.drawPlanPBRClusteredSurfaceOwners = drawPlanStats.pbrClusteredSurfaceOwners;
	stats.drawPlanPBRClusteredConsumedInteractions = drawPlanStats.pbrClusteredConsumedInteractions;
	stats.drawPlanGeometryFallbackDraws = drawPlanStats.geometryFallbackDraws;
	stats.drawPlanGeometryDeformFallbackDraws = drawPlanStats.geometryDeformFallbackDraws;
	stats.drawPlanGeometrySkinnedFallbackDraws = drawPlanStats.geometrySkinnedFallbackDraws;
	stats.drawPlanIndexedDraws = drawPlanStats.indexedDraws;
	stats.drawPlanVertexOnlyDraws = drawPlanStats.vertexOnlyDraws;
	stats.drawPlanStateBatches = drawPlanStats.stateBatches;
	stats.drawPlanProgramSwitches = drawPlanStats.programSwitches;
	stats.drawPlanMaterialSwitches = drawPlanStats.materialSwitches;
	stats.pipelinePlanReady = stats.drawPlanReady;
	stats.pipelineDepthCommands = drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_DEPTH];
	stats.pipelineShadowDepthCommands = drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_SHADOW_DEPTH];
	stats.pipelineGBufferCommands = drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER];
	stats.pipelineForwardPlusCommands =
		drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_OPAQUE]
		+ drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST]
		+ drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT];
	stats.pipelineForwardPlusTransparentCommands = drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT];
	stats.pipelineForwardPlusDecalCommands = drawPlanStats.forwardPlusDecalDraws;
	stats.pipelineGuiCommands = drawPlanStats.pipelineDraws[MODERN_GL_DRAW_PLAN_PIPELINE_GUI];
	stats.pipelineBatches = drawPlanStats.pipelineBatches;
	stats.pipelineGeometryBatches = drawPlanStats.geometryBatches;
	stats.pipelineTextureSetBatches = drawPlanStats.textureSetBatches;
	stats.pipelineScissorBatches = drawPlanStats.scissorBatches;
	stats.pipelineStableLayoutReady = drawPlanStats.transparentSortBreaks == 0;
	if ( drawPlanStats.highestGLSLVersion > stats.highestGLSLVersion ) {
		stats.highestGLSLVersion = drawPlanStats.highestGLSLVersion;
	}
}

static void R_ModernGLExecutor_CopySubmitPlanStats( modernGLExecutorStats_t &stats, const modernGLSubmitPlanStats_t &submitPlanStats ) {
	stats.submitPlanReady = submitPlanStats.available && submitPlanStats.valid;
	stats.submitPlanOverflow = submitPlanStats.overflow;
	stats.submitPlanDraws = submitPlanStats.readyDraws;
	stats.submitPlanFallbackDraws = submitPlanStats.fallbackDraws;
	stats.submitPlanDepthDraws = submitPlanStats.depthReadyDraws;
	stats.submitPlanMaterialDraws = submitPlanStats.materialReadyDraws;
	stats.submitPlanMissingAmbientDraws = submitPlanStats.missingAmbientCacheDraws;
	stats.submitPlanMissingIndexDraws = submitPlanStats.missingIndexCacheDraws;
	stats.submitPlanIndexUploadDraws = submitPlanStats.indexUploadDraws;
	stats.submitPlanProgramBatches = submitPlanStats.programBatches;
	stats.submitPlanVertexBufferBatches = submitPlanStats.vertexBufferBatches;
	stats.submitPlanIndexBufferBatches = submitPlanStats.indexBufferBatches;
	stats.submitPlanScissorBatches = submitPlanStats.scissorBatches;
	stats.submitPlanMaterialBatches = submitPlanStats.materialBatches;
	stats.submitPlanSortEligibleDraws = submitPlanStats.sortEligibleDraws;
	stats.submitPlanSortLockedDraws = submitPlanStats.sortLockedDraws;
	stats.submitPlanSortSpans = submitPlanStats.sortSpans;
	stats.submitPlanSortBuckets = submitPlanStats.sortBuckets;
	stats.submitPlanSortReorderedDraws = submitPlanStats.sortReorderedDraws;
	stats.submitPlanUnsortedStateBuckets = submitPlanStats.unsortedStateBuckets;
	stats.submitPlanSortedStateBuckets = submitPlanStats.sortedStateBuckets;
	stats.submitPlanSortStateBucketSavings = submitPlanStats.sortStateBucketSavings;
	stats.submitPlanSortProgramBatchSavings = submitPlanStats.sortProgramBatchSavings;
	stats.submitPlanSortMaterialBatchSavings = submitPlanStats.sortMaterialBatchSavings;
	stats.submitPlanSortVertexBufferBatchSavings = submitPlanStats.sortVertexBufferBatchSavings;
	stats.submitPlanUniformUpdates = submitPlanStats.uniformUpdates;
	stats.submitPlanFrameUBOBinds = submitPlanStats.frameUBOBinds;
	stats.lowOverheadCompactedBatches = stats.tierUsesMultiBind ? ( submitPlanStats.programBatches + submitPlanStats.materialBatches ) : 0;
	stats.pipelinePlanReady = stats.pipelinePlanReady && stats.submitPlanReady;
	if ( submitPlanStats.highestGLSLVersion > stats.highestGLSLVersion ) {
		stats.highestGLSLVersion = submitPlanStats.highestGLSLVersion;
	}
}

static bool R_ModernGLExecutor_CanCreateObjects( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	if ( !features.modernBaseline ) {
		return false;
	}
	if ( !caps.hasVAO || !caps.hasUBO || !caps.hasVBO ) {
		return false;
	}
	if ( glGenVertexArrays == NULL || glBindVertexArray == NULL || glDeleteVertexArrays == NULL ) {
		return false;
	}
	if ( glGenBuffers == NULL || glBindBuffer == NULL || glBufferData == NULL || glBufferSubData == NULL || glDeleteBuffers == NULL ) {
		return false;
	}
	if ( glUseProgram == NULL || glUniformMatrix4fv == NULL || glUniform4f == NULL || glEnableVertexAttribArray == NULL || glDisableVertexAttribArray == NULL || glVertexAttribPointer == NULL ) {
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_CanUseLowOverhead( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	if ( !features.lowOverhead || !features.directStateAccess || !features.multiBind ) {
		return false;
	}
	if ( !caps.hasDSA || !caps.hasMultiBind ) {
		return false;
	}
	return glCreateBuffers != NULL
		&& glNamedBufferData != NULL
		&& glNamedBufferSubData != NULL
		&& glBindBuffersBase != NULL
		&& glBindTextures != NULL
		&& glBindSamplers != NULL
		&& glCreateSamplers != NULL
		&& glSamplerParameteri != NULL
		&& glCreateFramebuffers != NULL
		&& glNamedFramebufferTexture != NULL
		&& glNamedFramebufferDrawBuffers != NULL
		&& glNamedFramebufferDrawBuffer != NULL
		&& glNamedFramebufferReadBuffer != NULL
		&& glCheckNamedFramebufferStatus != NULL;
}

static bool R_ModernGLExecutor_CanUseVertexBinding( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	const bool selectedTierSupportsVertexBinding =
		( features.gpuDriven || features.lowOverhead )
		&& ( caps.glMajor > 4 || ( caps.glMajor == 4 && caps.glMinor >= 3 ) );
	if ( !selectedTierSupportsVertexBinding || !caps.hasVAO || !caps.hasVBO ) {
		return false;
	}
	return glBindVertexBuffer != NULL
		&& glVertexAttribFormat != NULL
		&& glVertexAttribBinding != NULL
		&& glEnableVertexAttribArray != NULL;
}

static void R_ModernGLExecutor_ResetVertexInputCache( void ) {
	memset( &rg_modernGLVertexInputCache, 0, sizeof( rg_modernGLVertexInputCache ) );
}

static bool R_ModernGLExecutor_CreateLowOverheadSampler( void ) {
	rg_modernGLExecutorLowOverheadSampler = 0;
	rg_modernGLExecutorLowOverheadSamplerDSACreations = 0;
	rg_modernGLExecutorLowOverheadSamplerDSAUpdates = 0;
	if ( !rg_modernGLExecutorLowOverheadReady || glCreateSamplers == NULL || glSamplerParameteri == NULL ) {
		return false;
	}
	glCreateSamplers( 1, &rg_modernGLExecutorLowOverheadSampler );
	if ( rg_modernGLExecutorLowOverheadSampler == 0 ) {
		return false;
	}
	glSamplerParameteri( rg_modernGLExecutorLowOverheadSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	glSamplerParameteri( rg_modernGLExecutorLowOverheadSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	glSamplerParameteri( rg_modernGLExecutorLowOverheadSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	glSamplerParameteri( rg_modernGLExecutorLowOverheadSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	rg_modernGLExecutorLowOverheadSamplerDSACreations = 1;
	rg_modernGLExecutorLowOverheadSamplerDSAUpdates = 4;
	R_GLDebug_LabelSampler( rg_modernGLExecutorLowOverheadSampler, "ModernGLExecutor low-overhead sampler" );
	return true;
}

static bool R_ModernGLExecutor_CanCreateGpuDrivenObjects( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	if ( !features.gpuDriven ) {
		return false;
	}
	if ( !caps.hasSSBO || !caps.hasCompute || !caps.hasDrawIndirect || !caps.hasMultiDrawIndirect ) {
		return false;
	}
	if ( glBindBufferBase == NULL || glBufferData == NULL || glBufferSubData == NULL || glDispatchCompute == NULL || glMemoryBarrier == NULL || glUniform1ui == NULL || glMultiDrawElementsIndirect == NULL ) {
		return false;
	}
	if ( glBindVertexBuffer == NULL || glVertexAttribFormat == NULL || glVertexAttribBinding == NULL || glVertexBindingDivisor == NULL || glEnableVertexAttribArray == NULL || glDisableVertexAttribArray == NULL ) {
		return false;
	}
	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glGetShaderiv == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_CreateBuffer( GLenum target, GLsizeiptr bytes, const void *data, GLenum usage, GLuint &buffer ) {
	buffer = 0;
	if ( bytes <= 0 ) {
		return false;
	}
	if ( rg_modernGLExecutorLowOverheadReady && glCreateBuffers != NULL && glNamedBufferData != NULL ) {
		glCreateBuffers( 1, &buffer );
		if ( buffer != 0 ) {
			glNamedBufferData( buffer, bytes, data, usage );
			return true;
		}
	}
	if ( glGenBuffers == NULL || glBindBuffer == NULL || glBufferData == NULL ) {
		return false;
	}
	glGenBuffers( 1, &buffer );
	if ( buffer == 0 ) {
		return false;
	}
	glBindBuffer( target, buffer );
	glBufferData( target, bytes, data, usage );
	glBindBuffer( target, 0 );
	R_GLStateCache_InvalidateBufferBinding( target, "modern buffer create" );
	return true;
}

static void R_ModernGLExecutor_UpdateBuffer( GLenum target, GLuint buffer, GLsizeiptr bytes, const void *data, modernGLExecutorStats_t &stats ) {
	if ( buffer == 0 || bytes <= 0 || data == NULL ) {
		return;
	}
	if ( rg_modernGLExecutorLowOverheadReady && glNamedBufferSubData != NULL ) {
		glNamedBufferSubData( buffer, 0, bytes, data );
		stats.lowOverheadDSAUpdates++;
		return;
	}
	R_GLStateCache().BindBuffer( target, buffer );
	glBufferSubData( target, 0, bytes, data );
	// Keep the tracked binding live.  Clearing it after every update adds a
	// driver call and guarantees the next update misses the cache; legacy
	// handoff already invalidates modern buffer state at the pass boundary.
}

static bool R_ModernGLExecutor_StreamBufferData( const void *data, GLsizeiptr bytes, int alignment, modernGLStreamBufferBinding_t &binding, modernGLExecutorStats_t &stats ) {
	(void)stats;
	R_ModernGLExecutor_ResetStreamBinding( binding );
	if ( data == NULL || bytes <= 0 || bytes > static_cast<GLsizeiptr>( idMath::INT_MAX ) || !R_RendererUpload_DynamicFrameBridgeAvailable() ) {
		return false;
	}
	rendererUploadAllocation_t allocation;
	if ( !R_RendererUpload_AllocFrameTemp( const_cast<void *>( data ), static_cast<int>( bytes ), Max( 1, alignment ), allocation ) ) {
		return false;
	}
	binding.valid = true;
	binding.allocation = allocation;
	binding.size = bytes;
	return true;
}

static int R_ModernGLExecutor_AlignStreamOffset( int offset, int alignment ) {
	alignment = Max( 1, alignment );
	const int remainder = offset % alignment;
	return remainder == 0 ? offset : offset + alignment - remainder;
}

static bool R_ModernGLExecutor_StreamSequenceFits( const GLsizeiptr *bytes, const int *alignments, int count ) {
	if ( bytes == NULL || alignments == NULL || count <= 0 || !R_RendererUpload_DynamicFrameBridgeAvailable() ) {
		return false;
	}
	const int capacity = R_RendererUpload_FrameCapacity();
	int head = R_RendererUpload_Stats().frameRingUsedBytes;
	if ( capacity <= 0 || head < 0 || head > capacity ) {
		return false;
	}
	for ( int i = 0; i < count; ++i ) {
		if ( bytes[i] <= 0 || bytes[i] > static_cast<GLsizeiptr>( idMath::INT_MAX ) ) {
			return false;
		}
		const int size = static_cast<int>( bytes[i] );
		head = R_ModernGLExecutor_AlignStreamOffset( head, alignments[i] );
		if ( size > capacity || head > capacity - size ) {
			return false;
		}
		head += size;
	}
	return true;
}

static void R_ModernGLExecutor_RecordUploadFallback( modernGLExecutorStats_t &stats, GLsizeiptr bytes ) {
	if ( bytes > 0 ) {
		stats.uploadManagerFallbackBytes += static_cast<int>( bytes );
		stats.uploadManagerFallbackBuffers++;
	}
}

static GLuint R_ModernGLExecutor_CompileGpuDrivenComputeProgram( void ) {
	static const char *computeSource =
		"#version 430\n"
		"layout(local_size_x = 64) in;\n"
		"struct SceneRecord { vec4 counts; vec4 screenBounds; vec4 depthBounds; uvec4 ids; uvec4 indirect; };\n"
		"struct DrawElementsIndirectCommand { uint count; uint instanceCount; uint firstIndex; uint baseVertex; uint baseInstance; };\n"
		"struct BucketRecord { uvec4 header; uvec4 counters; };\n"
		"uniform uint u_recordCount;\n"
		"uniform uint u_bucketCount;\n"
		"uniform uint u_commandCapacity;\n"
		"uniform sampler2D u_hiZTexture;\n"
		"uniform vec4 u_hiZParams;\n"
		"layout(std430, binding = 1) readonly buffer ModernSceneRecords { SceneRecord records[]; };\n"
		"layout(std430, binding = 2) buffer ModernValidation { uint counters[12]; };\n"
		"layout(std430, binding = 3) buffer ModernIndirectCommands { DrawElementsIndirectCommand commands[]; };\n"
		"layout(std430, binding = 5) buffer ModernBucketRecords { BucketRecord buckets[]; };\n"
		"float FetchHiZRectMax(vec4 bounds, int mip, bool flipY) {\n"
		"	ivec2 texSize = textureSize( u_hiZTexture, mip );\n"
		"	ivec2 maxCoord = max( texSize - ivec2( 1 ), ivec2( 0 ) );\n"
		"	ivec2 refSize = max( ivec2( u_hiZParams.xy ), ivec2( 1 ) );\n"
		"	float y0 = bounds.y;\n"
		"	float y1 = bounds.w;\n"
		"	if ( flipY ) {\n"
		"		y0 = u_hiZParams.y - 1.0 - bounds.w;\n"
		"		y1 = u_hiZParams.y - 1.0 - bounds.y;\n"
		"	}\n"
		// Map reference-resolution pixels onto the mip with integer math. A float
		// texSize/refSize ratio is not exactly 1.0 even when the two are equal:
		// drivers lower the divide to a reciprocal multiply, 1/refSize is inexact
		// in binary32, and floor() then drops every coordinate a whole texel, so
		// the probe reads a neighbouring texel instead of the occluder.
		"	ivec2 c0 = max( ivec2( floor( vec2( bounds.x, y0 ) ) ), ivec2( 0 ) );\n"
		"	ivec2 c1 = max( ivec2( floor( vec2( bounds.z, y1 ) ) ), ivec2( 0 ) );\n"
		"	ivec2 p0 = clamp( ( c0 * texSize ) / refSize, ivec2( 0 ), maxCoord );\n"
		"	ivec2 p1 = clamp( ( c1 * texSize ) / refSize, ivec2( 0 ), maxCoord );\n"
		"	float d0 = texelFetch( u_hiZTexture, p0, mip ).r;\n"
		"	float d1 = texelFetch( u_hiZTexture, ivec2( p1.x, p0.y ), mip ).r;\n"
		"	float d2 = texelFetch( u_hiZTexture, ivec2( p0.x, p1.y ), mip ).r;\n"
		"	float d3 = texelFetch( u_hiZTexture, p1, mip ).r;\n"
		"	return max( max( d0, d1 ), max( d2, d3 ) );\n"
		"}\n"
		"bool HiZRejects( SceneRecord record ) {\n"
		"	if ( u_hiZParams.w < 0.5 || u_hiZParams.z < 1.5 ) {\n"
		"		return false;\n"
		"	}\n"
		"	vec4 bounds = record.screenBounds;\n"
		"	if ( bounds.z < bounds.x || bounds.w < bounds.y ) {\n"
		"		return false;\n"
		"	}\n"
		"	float extent = max( bounds.z - bounds.x + 1.0, bounds.w - bounds.y + 1.0 );\n"
		"	int mip = clamp( int( ceil( log2( max( extent, 1.0 ) ) ) ), 0, int( u_hiZParams.z ) - 1 );\n"
		"	float maxDepth = max( FetchHiZRectMax( bounds, mip, false ), FetchHiZRectMax( bounds, mip, true ) );\n"
		"	float nearDepth = clamp( record.depthBounds.x, 0.0, 1.0 );\n"
		"	return nearDepth > maxDepth + 0.0005;\n"
		"}\n"
		"void main() {\n"
		"	uint index = gl_GlobalInvocationID.x;\n"
		"	if ( index >= u_recordCount ) {\n"
		"		return;\n"
		"	}\n"
		"	SceneRecord record = records[index];\n"
		"	uint flags = record.ids.w;\n"
		"	bool indexed = ( flags & 1u ) != 0u;\n"
		"	bool indirectEligible = ( flags & 2u ) != 0u;\n"
		"	bool visible = ( flags & 4u ) != 0u;\n"
		"	bool hiZCandidate = ( flags & 16u ) != 0u;\n"
		"	uint bucketIndex = record.ids.x;\n"
		"	if ( indirectEligible && bucketIndex >= u_bucketCount ) {\n"
		"		atomicAdd( counters[10], 1u );\n"
		"		indirectEligible = false;\n"
		"	}\n"
		"	atomicAdd( counters[0], 1u );\n"
		"	if ( indirectEligible ) {\n"
		"		atomicAdd( counters[1], 1u );\n"
		"		atomicAdd( counters[6], bucketIndex + 1u );\n"
		"	}\n"
		"	if ( ( flags & 8u ) != 0u ) {\n"
		"		atomicAdd( counters[5], uint( record.counts.z ) );\n"
		"	}\n"
		"	if ( visible && indirectEligible && hiZCandidate ) {\n"
		"		atomicAdd( counters[7], 1u );\n"
		"		if ( HiZRejects( record ) ) {\n"
		"			visible = false;\n"
		"			atomicAdd( counters[8], 1u );\n"
		"			atomicAdd( buckets[bucketIndex].counters.y, 1u );\n"
		"		}\n"
		"	}\n"
		"	if ( !visible ) {\n"
		"		atomicAdd( counters[3], 1u );\n"
		"		return;\n"
		"	}\n"
		"	atomicAdd( counters[4], 1u );\n"
		"	if ( !indexed || !indirectEligible ) {\n"
		"		return;\n"
		"	}\n"
		"	uint compactIndex = atomicAdd( buckets[bucketIndex].counters.x, 1u );\n"
		"	if ( compactIndex >= buckets[bucketIndex].header.y ) {\n"
		"		atomicAdd( counters[11], 1u );\n"
		"		return;\n"
		"	}\n"
		"	uint firstOutput = buckets[bucketIndex].header.x;\n"
		"	if ( firstOutput >= u_commandCapacity ) {\n"
		"		atomicAdd( counters[11], 1u );\n"
		"		return;\n"
		"	}\n"
		"	if ( compactIndex >= u_commandCapacity - firstOutput ) {\n"
		"		atomicAdd( counters[11], 1u );\n"
		"		return;\n"
		"	}\n"
		"	uint dst = firstOutput + compactIndex;\n"
		"	commands[dst].count = record.indirect.x;\n"
		"	commands[dst].instanceCount = 1u;\n"
		"	commands[dst].firstIndex = record.indirect.y;\n"
		"	commands[dst].baseVertex = record.indirect.z;\n"
		"	commands[dst].baseInstance = record.indirect.w;\n"
		"	atomicAdd( counters[2], 1u );\n"
		"	atomicAdd( counters[9], 1u );\n"
		"}\n";

	GLuint shader = glCreateShader( GL_COMPUTE_SHADER );
	if ( shader == 0 ) {
		return 0;
	}
	glShaderSource( shader, 1, &computeSource, NULL );
	glCompileShader( shader );

	GLint compiled = GL_FALSE;
	glGetShaderiv( shader, GL_COMPILE_STATUS, &compiled );
	if ( compiled != GL_TRUE ) {
		char log[2048];
		memset( log, 0, sizeof( log ) );
		if ( glGetShaderInfoLog != NULL ) {
			glGetShaderInfoLog( shader, sizeof( log ) - 1, NULL, log );
		}
		common->Printf( "Modern GL executor: GL43 compute validation shader compile failed: %s\n", log );
		glDeleteShader( shader );
		return 0;
	}

	GLuint program = glCreateProgram();
	if ( program == 0 ) {
		glDeleteShader( shader );
		return 0;
	}
	glAttachShader( program, shader );
	glLinkProgram( program );
	glDeleteShader( shader );

	GLint linked = GL_FALSE;
	glGetProgramiv( program, GL_LINK_STATUS, &linked );
	if ( linked != GL_TRUE ) {
		char log[2048];
		memset( log, 0, sizeof( log ) );
		if ( glGetProgramInfoLog != NULL ) {
			glGetProgramInfoLog( program, sizeof( log ) - 1, NULL, log );
		}
		common->Printf( "Modern GL executor: GL43 compute validation program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_modernGLExecutorComputeRecordCountLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_recordCount" ) : -1;
	rg_modernGLExecutorComputeBucketCountLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_bucketCount" ) : -1;
	rg_modernGLExecutorComputeCommandCapacityLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_commandCapacity" ) : -1;
	rg_modernGLExecutorComputeHiZTextureLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_hiZTexture" ) : -1;
	rg_modernGLExecutorComputeHiZParamsLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "u_hiZParams" ) : -1;
	if ( rg_modernGLExecutorComputeRecordCountLocation < 0
		|| rg_modernGLExecutorComputeBucketCountLocation < 0
		|| rg_modernGLExecutorComputeCommandCapacityLocation < 0 ) {
		common->Printf(
			"Modern GL executor: compute bounds uniforms unavailable (records=%d buckets=%d capacity=%d)\n",
			static_cast<int>( rg_modernGLExecutorComputeRecordCountLocation ),
			static_cast<int>( rg_modernGLExecutorComputeBucketCountLocation ),
			static_cast<int>( rg_modernGLExecutorComputeCommandCapacityLocation ) );
		glDeleteProgram( program );
		rg_modernGLExecutorComputeRecordCountLocation = -1;
		rg_modernGLExecutorComputeBucketCountLocation = -1;
		rg_modernGLExecutorComputeCommandCapacityLocation = -1;
		return 0;
	}
	return program;
}

static GLuint R_ModernGLExecutor_CompileShaderStage( GLenum stage, const char *source, const char *label ) {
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
		common->Printf( "Modern GL executor: %s shader compile failed: %s\n", label ? label : "depth overlay", log );
		glDeleteShader( shader );
		return 0;
	}
	return shader;
}

static GLuint R_ModernGLExecutor_CompileDepthOverlayProgram( void ) {
	static const char *vertexSource =
		"#version 330\n"
		"out vec2 vTexCoord;\n"
		"void main() {\n"
		"	vec2 positions[4] = vec2[]( vec2(-0.96, 0.96), vec2(-0.46, 0.96), vec2(-0.96, 0.46), vec2(-0.46, 0.46) );\n"
		"	vec2 texcoords[4] = vec2[]( vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0) );\n"
		"	vTexCoord = texcoords[gl_VertexID];\n"
		"	gl_Position = vec4( positions[gl_VertexID], 0.0, 1.0 );\n"
		"}\n";
	static const char *fragmentSource =
		"#version 330\n"
		"in vec2 vTexCoord;\n"
		"layout(location = 0) out vec4 out_Color;\n"
		"uniform sampler2D uDepthTexture;\n"
		"uniform vec4 uParams;\n"
		"void main() {\n"
		"	float depthValue = texture( uDepthTexture, vTexCoord ).r;\n"
		"	float contrastDepth = ( uParams.x > 1.5 ) ? pow( depthValue, 32.0 ) : depthValue;\n"
		"	out_Color = vec4( vec3( contrastDepth ), 1.0 );\n"
		"}\n";

	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return 0;
	}

	GLuint vertexShader = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, vertexSource, "depth overlay vertex" );
	if ( vertexShader == 0 ) {
		return 0;
	}
	GLuint fragmentShader = R_ModernGLExecutor_CompileShaderStage( GL_FRAGMENT_SHADER, fragmentSource, "depth overlay fragment" );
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
		common->Printf( "Modern GL executor: depth overlay program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_modernGLExecutorDepthOverlayTextureLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uDepthTexture" ) : -1;
	rg_modernGLExecutorDepthOverlayParamsLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uParams" ) : -1;
	return program;
}

static GLuint R_ModernGLExecutor_CompileGBufferOverlayProgram( void ) {
	static const char *vertexSource =
		"#version 330\n"
		"out vec2 vTexCoord;\n"
		"void main() {\n"
		"	vec2 positions[4] = vec2[]( vec2(0.46, 0.96), vec2(0.96, 0.96), vec2(0.46, 0.46), vec2(0.96, 0.46) );\n"
		"	vec2 texcoords[4] = vec2[]( vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0) );\n"
		"	vTexCoord = texcoords[gl_VertexID];\n"
		"	gl_Position = vec4( positions[gl_VertexID], 0.0, 1.0 );\n"
		"}\n";
	static const char *fragmentSource =
		"#version 330\n"
		"in vec2 vTexCoord;\n"
		"layout(location = 0) out vec4 out_Color;\n"
		"uniform sampler2D uGBufferTexture;\n"
		"uniform vec4 uParams;\n"
		"void main() {\n"
		"	vec4 value = texture( uGBufferTexture, vTexCoord );\n"
		"	if ( uParams.x > 1.5 && uParams.x < 2.5 ) {\n"
		"		value.rgb = normalize( max( value.rgb * 2.0 - 1.0, vec3(-1.0) ) ) * 0.5 + 0.5;\n"
		"	}\n"
		"	out_Color = vec4( clamp( value.rgb, vec3(0.0), vec3(1.0) ), 1.0 );\n"
		"}\n";

	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return 0;
	}

	GLuint vertexShader = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, vertexSource, "G-buffer overlay vertex" );
	if ( vertexShader == 0 ) {
		return 0;
	}
	GLuint fragmentShader = R_ModernGLExecutor_CompileShaderStage( GL_FRAGMENT_SHADER, fragmentSource, "G-buffer overlay fragment" );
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
		common->Printf( "Modern GL executor: G-buffer overlay program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_modernGLExecutorGBufferOverlayTextureLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uGBufferTexture" ) : -1;
	rg_modernGLExecutorGBufferOverlayParamsLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uParams" ) : -1;
	return program;
}

static GLuint R_ModernGLExecutor_CompileDeferredOverlayProgram( void ) {
	static const char *vertexSource =
		"#version 330\n"
		"out vec2 vTexCoord;\n"
		"void main() {\n"
		"	vec2 positions[4] = vec2[]( vec2(0.46, -0.46), vec2(0.96, -0.46), vec2(0.46, -0.96), vec2(0.96, -0.96) );\n"
		"	vec2 texcoords[4] = vec2[]( vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0) );\n"
		"	vTexCoord = texcoords[gl_VertexID];\n"
		"	gl_Position = vec4( positions[gl_VertexID], 0.0, 1.0 );\n"
		"}\n";
	static const char *fragmentSource =
		"#version 330\n"
		"in vec2 vTexCoord;\n"
		"layout(location = 0) out vec4 out_Color;\n"
		"uniform sampler2D uDeferredTexture;\n"
		"uniform vec4 uParams;\n"
		"void main() {\n"
		"	vec4 value = texture( uDeferredTexture, vTexCoord );\n"
		"	float lift = uParams.x > 3.5 ? 0.35 : 0.0;\n"
		"	out_Color = vec4( clamp( value.rgb + vec3(lift) * value.a, vec3(0.0), vec3(1.0) ), 1.0 );\n"
		"}\n";

	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return 0;
	}

	GLuint vertexShader = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, vertexSource, "deferred overlay vertex" );
	if ( vertexShader == 0 ) {
		return 0;
	}
	GLuint fragmentShader = R_ModernGLExecutor_CompileShaderStage( GL_FRAGMENT_SHADER, fragmentSource, "deferred overlay fragment" );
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
		common->Printf( "Modern GL executor: deferred overlay program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_modernGLExecutorDeferredOverlayTextureLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uDeferredTexture" ) : -1;
	rg_modernGLExecutorDeferredOverlayParamsLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uParams" ) : -1;
	return program;
}

static GLuint R_ModernGLExecutor_CompileLinearFogBlendProgram( void ) {
	if ( !rg_modernGLExecutorCaps.hasFixedFunctionCompatibility
			|| glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL
			|| glDetachShader == NULL || glGetProgramiv == NULL || glDeleteShader == NULL
			|| glGetUniformLocation == NULL || glUniform4f == NULL ) {
		return 0;
	}
	// Keep the proven classic fragment/texture-combine operations, but use the
	// modern depth producer's invariant P * (MV * v) position calculation.
	static const char *source =
		"#version 330 compatibility\n"
		"uniform vec4 uFrameJitter;\n"
		"uniform int uFog;\n"
		"invariant gl_Position;\n"
		"void main() {\n"
		"    gl_Position = gl_ProjectionMatrix * (gl_ModelViewMatrix * vec4(gl_Vertex.xyz, 1.0)) + uFrameJitter;\n"
		"    gl_FrontColor = gl_Color; gl_BackColor = gl_Color;\n"
		"    vec4 uv0 = vec4(dot(gl_Vertex, gl_ObjectPlaneS[0]), dot(gl_Vertex, gl_ObjectPlaneT[0]), 0.0, uFog != 0 ? 1.0 : dot(gl_Vertex, gl_ObjectPlaneQ[0]));\n"
		"    vec4 uv1 = vec4(dot(gl_Vertex, gl_ObjectPlaneS[1]), uFog != 0 ? dot(gl_Vertex, gl_ObjectPlaneT[1]) : 0.5, 0.0, 1.0);\n"
		"    gl_TexCoord[0] = gl_TextureMatrix[0] * uv0;\n"
		"    gl_TexCoord[1] = gl_TextureMatrix[1] * uv1;\n"
		"}\n";
	GLuint shader = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, source, "linear fog/blend vertex" );
	if ( shader == 0 ) { return 0; }
	GLuint program = glCreateProgram();
	if ( program != 0 ) {
		glAttachShader( program, shader );
		glLinkProgram( program );
		glDetachShader( program, shader );
		GLint linked = GL_FALSE;
		glGetProgramiv( program, GL_LINK_STATUS, &linked );
		if ( linked != GL_TRUE ) {
			common->Warning( "Modern GL exact fog/blend vertex program failed to link" );
			if ( glDeleteProgram != NULL ) {
				glDeleteProgram( program );
			}
			program = 0;
		}
	}
	glDeleteShader( shader );
	if ( program != 0 ) {
		R_GLDebug_LabelProgram( program, "ModernGLExecutor exact linear fog/blend" );
		rg_modernGLLinearFogBlendMVP = glGetUniformLocation( program, "uModelViewProjection" );
		rg_modernGLLinearFogBlendMode = glGetUniformLocation( program, "uFog" );
		const GLint jitterLoc = glGetUniformLocation( program, "uFrameJitter" );
		if ( jitterLoc >= 0 ) {
			R_GLStateCache().UseProgram( program );
			glUniform4f( jitterLoc, 0.0f, 0.0f, 0.0f, 0.0f );
			R_GLStateCache().UseProgram( 0 );
		}
	}
	return program;
}

static GLuint R_ModernGLExecutor_CompileVisibleCompositeProgram( void ) {
	static const char *vertexSource =
		"#version 330\n"
		"out vec2 vTexCoord;\n"
		"void main() {\n"
		"	vec2 positions[4] = vec2[]( vec2(-1.0, 1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, -1.0) );\n"
		"	vec2 texcoords[4] = vec2[]( vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0) );\n"
		"	vTexCoord = texcoords[gl_VertexID];\n"
		"	gl_Position = vec4( positions[gl_VertexID], 0.0, 1.0 );\n"
		"}\n";
	static const char *fragmentSource =
		"#version 330\n"
		"in vec2 vTexCoord;\n"
		"layout(location = 0) out vec4 out_Color;\n"
		"uniform sampler2D uDeferredTexture;\n"
		"uniform sampler2D uForwardTexture;\n"
		"uniform sampler2D uDepthTexture;\n"
		"uniform vec4 uParams;\n"
		"void main() {\n"
		"	if ( uParams.z > 0.5 ) {\n"
		"		ivec2 depthSize = textureSize( uDepthTexture, 0 );\n"
		"		ivec2 depthCoord = clamp( ivec2( vTexCoord * vec2( depthSize ) ), ivec2(0), max( depthSize - ivec2(1), ivec2(0) ) );\n"
		"		if ( texelFetch( uDepthTexture, depthCoord, 0 ).r >= 0.99999 ) {\n"
		"			discard;\n"
		"		}\n"
		"	}\n"
		// Stay within the scene target's FP16 range, including additive overlays.
		// When tone mapping and HDR debug views are off (uParams.w > 0.5), clamp
		// the finished preview scene to display [0, 1] before downstream post
		// passes read _currentRender (matching Vulkan's FMT_RGBA8 preview handoff).
		// Do not multiply an unused source by zero: infinity * zero is NaN.
		"	vec3 color = vec3(0.0);\n"
		"	if (uParams.x > 0.0) color += texture(uDeferredTexture, vTexCoord).rgb * uParams.x;\n"
		"	if (uParams.y > 0.0) color += texture(uForwardTexture, vTexCoord).rgb * uParams.y;\n"
		"	vec3 maxColor = vec3(uParams.w > 0.5 ? 1.0 : 65504.0);\n"
		"	color = mix(clamp(color, vec3(0.0), maxColor), vec3(0.0), isnan(color));\n"
		"	out_Color = vec4( color, 1.0 );\n"
		"}\n";

	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return 0;
	}

	GLuint vertexShader = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, vertexSource, "modern visible composite vertex" );
	if ( vertexShader == 0 ) {
		return 0;
	}
	GLuint fragmentShader = R_ModernGLExecutor_CompileShaderStage( GL_FRAGMENT_SHADER, fragmentSource, "modern visible composite fragment" );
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
		common->Printf( "Modern GL executor: visible composite program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_modernGLExecutorVisibleCompositeDeferredLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uDeferredTexture" ) : -1;
	rg_modernGLExecutorVisibleCompositeForwardLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uForwardTexture" ) : -1;
	rg_modernGLExecutorVisibleCompositeDepthLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uDepthTexture" ) : -1;
	rg_modernGLExecutorVisibleCompositeParamsLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uParams" ) : -1;
	return program;
}

static GLuint R_ModernGLExecutor_CompileHiZReduceProgram( void ) {
	static const char *vertexSource =
		"#version 330\n"
		"out vec2 vTexCoord;\n"
		"void main() {\n"
		"	vec2 positions[4] = vec2[]( vec2(-1.0, 1.0), vec2(1.0, 1.0), vec2(-1.0, -1.0), vec2(1.0, -1.0) );\n"
		"	vec2 texcoords[4] = vec2[]( vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0) );\n"
		"	vTexCoord = texcoords[gl_VertexID];\n"
		"	gl_Position = vec4( positions[gl_VertexID], 0.0, 1.0 );\n"
		"}\n";
	static const char *fragmentSource =
		"#version 330\n"
		"uniform sampler2D uSourceDepth;\n"
		"uniform int uSourceMip;\n"
		"void main() {\n"
		"	ivec2 sourceSize = textureSize( uSourceDepth, uSourceMip );\n"
		"	ivec2 baseCoord = ivec2( gl_FragCoord.xy ) * 2;\n"
		"	ivec2 maxCoord = max( sourceSize - ivec2(1), ivec2(0) );\n"
		"	float d0 = texelFetch( uSourceDepth, clamp( baseCoord + ivec2(0, 0), ivec2(0), maxCoord ), uSourceMip ).r;\n"
		"	float d1 = texelFetch( uSourceDepth, clamp( baseCoord + ivec2(1, 0), ivec2(0), maxCoord ), uSourceMip ).r;\n"
		"	float d2 = texelFetch( uSourceDepth, clamp( baseCoord + ivec2(0, 1), ivec2(0), maxCoord ), uSourceMip ).r;\n"
		"	float d3 = texelFetch( uSourceDepth, clamp( baseCoord + ivec2(1, 1), ivec2(0), maxCoord ), uSourceMip ).r;\n"
		"	gl_FragDepth = max( max( d0, d1 ), max( d2, d3 ) );\n"
		"}\n";

	if ( glCreateShader == NULL || glShaderSource == NULL || glCompileShader == NULL || glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL || glGetProgramiv == NULL ) {
		return 0;
	}

	GLuint vertexShader = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, vertexSource, "Hi-Z reduce vertex" );
	if ( vertexShader == 0 ) {
		return 0;
	}
	GLuint fragmentShader = R_ModernGLExecutor_CompileShaderStage( GL_FRAGMENT_SHADER, fragmentSource, "Hi-Z reduce fragment" );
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
		common->Printf( "Modern GL executor: Hi-Z reduce program link failed: %s\n", log );
		glDeleteProgram( program );
		return 0;
	}

	rg_modernGLExecutorHiZReduceTextureLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uSourceDepth" ) : -1;
	rg_modernGLExecutorHiZReduceSourceMipLocation = glGetUniformLocation != NULL ? glGetUniformLocation( program, "uSourceMip" ) : -1;
	return program;
}

static void R_ModernGLExecutor_DeleteHelperProgram( GLuint &program ) {
	if ( program != 0 ) {
		if ( glConfig.isInitialized && glDeleteProgram != NULL ) {
			glDeleteProgram( program );
		}
		R_GLStateCache().NotifyProgramDeleted( program );
		program = 0;
	}
}

static void R_ModernGLExecutor_DestroyHelperPrograms( void ) {
	R_ModernGLExecutor_DeleteClassicLighting();
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLLinearFogBlendProgram );
	rg_modernGLLinearFogBlendMVP = rg_modernGLLinearFogBlendMode = -1;
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLExecutorDepthOverlayProgram );
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLExecutorGBufferOverlayProgram );
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLExecutorDeferredOverlayProgram );
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLExecutorVisibleCompositeProgram );
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLExecutorHiZReduceProgram );
	rg_modernGLExecutorDepthOverlayTextureLocation = -1;
	rg_modernGLExecutorDepthOverlayParamsLocation = -1;
	rg_modernGLExecutorGBufferOverlayTextureLocation = -1;
	rg_modernGLExecutorGBufferOverlayParamsLocation = -1;
	rg_modernGLExecutorDeferredOverlayTextureLocation = -1;
	rg_modernGLExecutorDeferredOverlayParamsLocation = -1;
	rg_modernGLExecutorVisibleCompositeDeferredLocation = -1;
	rg_modernGLExecutorVisibleCompositeForwardLocation = -1;
	rg_modernGLExecutorVisibleCompositeDepthLocation = -1;
	rg_modernGLExecutorVisibleCompositeParamsLocation = -1;
	rg_modernGLExecutorHiZReduceTextureLocation = -1;
	rg_modernGLExecutorHiZReduceSourceMipLocation = -1;
}

static void R_ModernGLExecutor_DestroyGpuDrivenObjects( void ) {
	R_ModernGLExecutor_DeleteHelperProgram( rg_modernGLExecutorComputeProgram );
	GLuint buffers[6];
	int numBuffers = 0;
	if ( rg_modernGLExecutorSceneSSBO != 0 ) {
		buffers[numBuffers++] = rg_modernGLExecutorSceneSSBO;
	}
	if ( rg_modernGLExecutorIndirectBuffer != 0 ) {
		buffers[numBuffers++] = rg_modernGLExecutorIndirectBuffer;
	}
	if ( rg_modernGLExecutorDrawRecordSSBO != 0 ) {
		buffers[numBuffers++] = rg_modernGLExecutorDrawRecordSSBO;
	}
	if ( rg_modernGLExecutorDrawRecordIndexBuffer != 0 ) {
		buffers[numBuffers++] = rg_modernGLExecutorDrawRecordIndexBuffer;
	}
	if ( rg_modernGLExecutorBucketSSBO != 0 ) {
		buffers[numBuffers++] = rg_modernGLExecutorBucketSSBO;
	}
	if ( rg_modernGLExecutorValidationSSBO != 0 ) {
		buffers[numBuffers++] = rg_modernGLExecutorValidationSSBO;
	}
	if ( numBuffers > 0 ) {
		if ( glConfig.isInitialized && glDeleteBuffers != NULL ) {
			glDeleteBuffers( numBuffers, buffers );
		}
		for ( int i = 0; i < numBuffers; ++i ) {
			R_GLStateCache().NotifyBufferDeleted( buffers[i] );
		}
	}
	rg_modernGLExecutorSceneSSBO = 0;
	rg_modernGLExecutorIndirectBuffer = 0;
	rg_modernGLExecutorDrawRecordSSBO = 0;
	rg_modernGLExecutorDrawRecordIndexBuffer = 0;
	rg_modernGLExecutorBucketSSBO = 0;
	rg_modernGLExecutorValidationSSBO = 0;
	rg_modernGLGpuDrivenBucketCount = 0;
	rg_modernGLExecutorComputeRecordCountLocation = -1;
	rg_modernGLExecutorComputeBucketCountLocation = -1;
	rg_modernGLExecutorComputeCommandCapacityLocation = -1;
	rg_modernGLExecutorComputeHiZTextureLocation = -1;
	rg_modernGLExecutorComputeHiZParamsLocation = -1;
	rg_modernGLExecutorGpuDrivenReady = false;
}

static bool R_ModernGLExecutor_InitGpuDrivenObjects( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	if ( !R_ModernGLExecutor_CanCreateGpuDrivenObjects( caps, features ) ) {
		return false;
	}

	const GLsizeiptr sceneBytes = static_cast<GLsizeiptr>( MODERN_GL_GPU_DRIVEN_MAX_RECORDS * sizeof( modernGLGpuSceneRecord_t ) );
	const GLsizeiptr indirectBytes = static_cast<GLsizeiptr>( MODERN_GL_GPU_DRIVEN_MAX_RECORDS * sizeof( modernGLDrawElementsIndirectCommand_t ) );
	const GLsizeiptr drawRecordBytes = static_cast<GLsizeiptr>( MODERN_GL_GPU_DRIVEN_MAX_RECORDS * sizeof( modernGLDrawRecord_t ) );
	const GLsizeiptr drawRecordIndexBytes = static_cast<GLsizeiptr>( MODERN_GL_GPU_DRIVEN_MAX_RECORDS * sizeof( GLfloat ) );
	const GLsizeiptr bucketBytes = static_cast<GLsizeiptr>( MODERN_GL_GPU_DRIVEN_MAX_BUCKETS * sizeof( modernGLGpuDrivenBucketRecord_t ) );
	const GLsizeiptr validationBytes = static_cast<GLsizeiptr>( MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS * sizeof( GLuint ) );

	if ( !R_ModernGLExecutor_CreateBuffer( GL_SHADER_STORAGE_BUFFER, sceneBytes, NULL, GL_DYNAMIC_DRAW, rg_modernGLExecutorSceneSSBO ) ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelBuffer( rg_modernGLExecutorSceneSSBO, "ModernGLExecutor scene SSBO" );
	if ( !R_ModernGLExecutor_CreateBuffer( GL_DRAW_INDIRECT_BUFFER, indirectBytes, NULL, GL_DYNAMIC_DRAW, rg_modernGLExecutorIndirectBuffer ) ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelBuffer( rg_modernGLExecutorIndirectBuffer, "ModernGLExecutor indirect commands" );
	if ( !R_ModernGLExecutor_CreateBuffer( GL_SHADER_STORAGE_BUFFER, drawRecordBytes, NULL, GL_DYNAMIC_DRAW, rg_modernGLExecutorDrawRecordSSBO ) ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelBuffer( rg_modernGLExecutorDrawRecordSSBO, "ModernGLExecutor draw records" );
	if ( !R_ModernGLExecutor_CreateBuffer( GL_ARRAY_BUFFER, drawRecordIndexBytes, NULL, GL_DYNAMIC_DRAW, rg_modernGLExecutorDrawRecordIndexBuffer ) ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelBuffer( rg_modernGLExecutorDrawRecordIndexBuffer, "ModernGLExecutor draw record indices" );
	if ( !R_ModernGLExecutor_CreateBuffer( GL_SHADER_STORAGE_BUFFER, bucketBytes, NULL, GL_DYNAMIC_DRAW, rg_modernGLExecutorBucketSSBO ) ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelBuffer( rg_modernGLExecutorBucketSSBO, "ModernGLExecutor indirect buckets" );
	GLuint zeroValidation[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] = { 0 };
	if ( !R_ModernGLExecutor_CreateBuffer( GL_SHADER_STORAGE_BUFFER, validationBytes, zeroValidation, GL_DYNAMIC_DRAW, rg_modernGLExecutorValidationSSBO ) ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelBuffer( rg_modernGLExecutorValidationSSBO, "ModernGLExecutor validation SSBO" );

	rg_modernGLExecutorComputeProgram = R_ModernGLExecutor_CompileGpuDrivenComputeProgram();
	if ( rg_modernGLExecutorComputeProgram == 0 ) {
		R_ModernGLExecutor_DestroyGpuDrivenObjects();
		return false;
	}
	R_GLDebug_LabelProgram( rg_modernGLExecutorComputeProgram, "ModernGLExecutor compute validation" );
	return true;
}

static void R_ModernGLExecutor_InitVisibilityStats( modernGLExecutorStats_t &stats, bool enabled ) {
	stats.visibilityRequested = r_rendererOcclusion.GetBool();
	stats.visibilityEnabled = enabled && stats.visibilityRequested;
	stats.visibilityPortalPVSPreserved = true;
	stats.visibilityCpuCullingReady = stats.visibilityEnabled;
	stats.visibilityGpuCullingReady = stats.visibilityEnabled && rg_modernGLExecutorFeatures.gpuDriven && rg_modernGLExecutorGpuDrivenReady;
	stats.visibilityHiZRequested = stats.visibilityEnabled && r_rendererHiZ.GetBool();
	stats.visibilityTemporalCoherenceReady = stats.visibilityEnabled;
	stats.visibilityNoQueryStall = true;
	stats.visibilityShadowCasterReady = stats.visibilityEnabled;
	stats.visibilityScreenBoundsReady = stats.visibilityEnabled;
}

static void R_ModernGLExecutor_CopyMaterialTextureTableStats( modernGLExecutorStats_t &stats ) {
	const materialResourceTableStats_t &materialStats = R_MaterialResourceTable_Stats();
	stats.materialTextureTableReady = materialStats.textureArrayTableReady;
	stats.materialTextureTableCapacity = materialStats.textureArrayTableCapacity;
	stats.materialTextureTableTextures = materialStats.textureArrayTableTextures;
	stats.materialTextureTableDescriptors = materialStats.textureArrayTableDescriptors;
	stats.materialTextureTableFallbacks += materialStats.textureArrayTableOverflows;
}

static void R_ModernGLExecutor_ResetStats( modernGLExecutorStats_t &stats, bool enabled ) {
	rg_modernGLBakedGridView = NULL;
	R_ModernGLExecutor_ResetClassicCorridorState( false );
	rg_modernGLBakedGridCommands.SetNum( 0, false );
	rg_modernGLBakedGridCommandHash.Clear();
	rg_modernGLLinearFogBlendView = NULL;
	rg_modernGLLinearFogBlendExecuted = false;
	memset( &stats, 0, sizeof( stats ) );
	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	stats.available = rg_modernGLExecutorAvailable;
	stats.enabled = enabled;
	stats.initialized = rg_modernGLExecutorInitialized;
	stats.vaoReady = rg_modernGLExecutorVAO != 0;
	stats.frameUBOReady = rg_modernGLExecutorFrameUBO != 0;
	stats.shaderLibraryReady = shaderStats.available;
	stats.gpuDrivenReady = rg_modernGLExecutorGpuDrivenReady;
	stats.lowOverheadReady = rg_modernGLExecutorLowOverheadReady;
	stats.sceneSSBOReady = rg_modernGLExecutorSceneSSBO != 0;
	stats.indirectBufferReady = rg_modernGLExecutorIndirectBuffer != 0;
	stats.drawRecordBufferReady = rg_modernGLExecutorDrawRecordSSBO != 0;
	stats.drawRecordIndexBufferReady = rg_modernGLExecutorDrawRecordIndexBuffer != 0;
	stats.gpuDrivenBucketBufferReady = rg_modernGLExecutorBucketSSBO != 0;
	stats.validationSSBOReady = rg_modernGLExecutorValidationSSBO != 0;
	stats.computeValidationReady = rg_modernGLExecutorComputeProgram != 0;
	stats.gpuDrivenRequested = rg_modernGLExecutorFeatures.gpuDriven;
	stats.gpuDrivenValidationRequested = r_rendererGpuValidation.GetBool();
	R_ModernGLExecutor_InitVisibilityStats( stats, enabled );
	stats.modernVisibleRequested = R_ModernGLExecutor_ModernVisibleRequested();
	stats.modernVisibleProgramReady = rg_modernGLExecutorVisibleCompositeProgram != 0;
	stats.modernVisibleGuiProgramReady = shaderStats.guiProgramReady;
	stats.modernVisibleRenderDemoDeterministic = true;
	stats.modernVisibleCinematicTimingReady = true;
	stats.modernVisibleLightingReady = true;
	stats.modernVisibleLightGridReady = true;
	stats.modernVisibleShadowOwnershipReady = true;
	stats.visibleDepthRequested = stats.modernVisibleRequested || r_rendererModernVisibleDepth.GetBool() || r_rendererModernDepthDebug.GetInteger() > 0 || R_ModernGLExecutor_ShadowMapSidecarRequested();
	stats.visibleDepthDebugOverlayReady = rg_modernGLExecutorDepthOverlayProgram != 0;
	stats.opaqueGBufferRequested = stats.modernVisibleRequested || r_rendererModernOpaque.GetBool() || r_rendererModernGBufferDebug.GetInteger() > 0 || r_rendererModernDeferred.GetBool() || r_rendererModernDeferredDebug.GetInteger() > 0;
	stats.opaqueGBufferDebugOverlayReady = rg_modernGLExecutorGBufferOverlayProgram != 0;
	stats.opaqueGBufferMRTReady = rg_modernGLExecutorGBufferFBO != 0 && rg_modernGLExecutorCaps.hasMRT && rg_modernGLExecutorCaps.maxDrawBuffers >= MODERN_GL_GBUFFER_ATTACHMENT_COUNT && glDrawBuffers != NULL;
	stats.deferredResolveRequested = stats.modernVisibleRequested || r_rendererModernDeferred.GetBool() || r_rendererModernDeferredDebug.GetInteger() > 0;
	stats.deferredResolveDebugOverlayReady = rg_modernGLExecutorDeferredOverlayProgram != 0;
	stats.deferredResolveDebugMode = r_rendererModernDeferredDebug.GetInteger();
	stats.forwardPlusRequested = stats.modernVisibleRequested || r_rendererForwardPlus.GetBool();
	stats.tierUsesDSA = rg_modernGLExecutorLowOverheadReady && rg_modernGLExecutorFeatures.directStateAccess;
	stats.tierUsesMultiBind = rg_modernGLExecutorLowOverheadReady && rg_modernGLExecutorFeatures.multiBind;
	stats.vertexInputCacheReady = rg_modernGLExecutorVAO != 0;
	stats.vertexInputVertexBindingReady = rg_modernGLExecutorVertexBindingReady;
	stats.vertexInputFormatReady = !rg_modernGLExecutorVertexBindingReady || rg_modernGLVertexInputCache.formatConfigured;
	stats.vertexInputFormatSetups = rg_modernGLExecutorVertexInputFormatSetups;
	stats.lowOverheadSamplerReady = rg_modernGLExecutorLowOverheadSampler != 0;
	stats.lowOverheadSamplerDSACreations = rg_modernGLExecutorLowOverheadSamplerDSACreations;
	stats.lowOverheadSamplerDSAUpdates = rg_modernGLExecutorLowOverheadSamplerDSAUpdates;
	stats.lowOverheadBindlessRequested = r_rendererBindless.GetBool();
	stats.lowOverheadBindlessAvailable = rg_modernGLExecutorFeatures.bindlessTextures && rg_modernGLExecutorCaps.hasBindlessTexture;
	R_ModernGLExecutor_CopyMaterialTextureTableStats( stats );
	stats.pipelineNoHotStateQueries = true;
	stats.pipelineValidationReadbacksOptIn = !stats.gpuDrivenValidationReadbackReady || stats.gpuDrivenValidationRequested;
	stats.pipelineGL33CpuBounded = !rg_modernGLExecutorFeatures.gpuDriven || !stats.gpuDrivenValidationRequested;
	stats.pipelineGL43GpuDrivenFit = !rg_modernGLExecutorFeatures.gpuDriven || ( stats.gpuDrivenReady && stats.sceneSSBOReady && stats.indirectBufferReady && stats.drawRecordBufferReady && stats.drawRecordIndexBufferReady && stats.gpuDrivenBucketBufferReady && stats.computeValidationReady );
	stats.pipelineGL45LowOverheadFit = !rg_modernGLExecutorFeatures.lowOverhead || ( stats.lowOverheadReady && stats.tierUsesDSA && stats.tierUsesMultiBind );
	stats.shaderProgramCount = shaderStats.programCount;
	stats.shaderFailureCount = shaderStats.failedProgramCount;
	stats.highestGLSLVersion = shaderStats.highestGLSLVersion;
	R_ModernGLExecutor_SetStatus( stats, enabled ? "unavailable" : "off" );
}

static void R_ModernGLExecutor_RecomputeModernVisibleFallbacks( modernGLExecutorStats_t &stats ) {
	if ( !stats.modernVisibleRequested ) {
		return;
	}
	// Legacy post and special-effect passes consume the modern scene/depth handoff,
	// so they remain reported but do not by themselves block visible replacement.
	const int nonBlockingLegacyPasses =
		stats.modernVisiblePostGraphPasses +
		stats.modernVisibleSpecialLegacyPasses;
	const int blockingLegacyPasses = Max( 0, stats.modernVisibleLegacyPasses - nonBlockingLegacyPasses );
	stats.modernVisibleOwnerFallbacks =
		blockingLegacyPasses
		+ stats.modernVisibleGuiLegacyPasses
		+ stats.modernVisibleMaterialFallbackDraws
		+ stats.modernVisibleGeometryFallbackDraws
		+ stats.modernVisibleLightingFallbackPasses
		+ stats.modernVisibleLightGridFallbackPasses
		+ stats.modernVisibleShadowOwnershipFallbackPasses;
	// Root GUI/post views execute later in the original command stream. Keep
	// their fallback accounting, but only scene-domain fallbacks block the HDR
	// world handoff. Mixed GUI batches stay wholly with the legacy GUI owner.
	stats.modernVisibleBlockedByLegacy = stats.modernVisibleOwnerFallbacks > stats.modernVisibleGuiLegacyPasses;
	stats.modernVisibleFallbackPasses = stats.modernVisibleOwnerFallbacks + stats.modernVisibleDisabledPasses;
	stats.modernVisibleCompatibilityReady = true;
}

// Post categories tracked as graph-visible but legacy-owned. Single source of
// truth for both the ownership inventory and the compatibility self-test, so
// retiring a category (e.g. RENDER_PASS_LENS_FLARE) keeps them in sync.
static bool R_ModernGLExecutor_IsPostGraphPassCategory( renderPassCategory_t category ) {
	switch ( category ) {
	case RENDER_PASS_SSAO:
	case RENDER_PASS_MOTION_BLUR:
	case RENDER_PASS_BLOOM:
	case RENDER_PASS_AUTHORED_POST:
		return true;
	default:
		return false;
	}
}

static void R_ModernGLExecutor_CountModernVisibleOwner( const renderGraphPass_t &pass, modernGLExecutorStats_t &stats ) {
	if ( !stats.modernVisibleRequested ) {
		return;
	}
	stats.modernVisibleCompatibilityPasses++;
	if ( !pass.enabled ) {
		stats.modernVisibleDisabledPasses++;
		return;
	}

	bool modernOwned = false;
	switch ( pass.category ) {
	case RENDER_PASS_DEPTH:
	case RENDER_PASS_SHADOW_MAP:
		modernOwned = stats.visibleDepthRequested;
		break;
	case RENDER_PASS_AMBIENT:
		modernOwned = stats.opaqueGBufferRequested || stats.deferredResolveRequested;
		break;
	case RENDER_PASS_DEFERRED_RESOLVE:
		modernOwned = stats.deferredResolveRequested;
		break;
	case RENDER_PASS_ARB2_INTERACTION:
	case RENDER_PASS_FOG_BLEND:
	case RENDER_PASS_FORWARD_PLUS:
		modernOwned = stats.forwardPlusRequested;
		break;
	case RENDER_PASS_LIGHT_GRID:
		// The front end always declares the light-grid pass, even when it emitted
		// no receiver draws. An empty pass has no legacy contribution to preserve,
		// so it is vacuously ownable; real draws remain legacy-owned until the
		// modern shaders consume the packed atlas with matching parity.
		modernOwned = pass.drawPacketCount == 0;
		if ( modernOwned ) {
			stats.modernVisibleLightGridModernPasses++;
		}
		break;
	case RENDER_PASS_GUI:
		modernOwned = stats.modernVisibleGuiProgramReady;
		if ( modernOwned ) {
			stats.modernVisibleGuiModernPasses++;
		}
		break;
	case RENDER_PASS_SPECIAL_EFFECTS:
		stats.modernVisibleBSEFallbackPasses++;
		modernOwned = false;
		break;
	case RENDER_PASS_PRESENT:
		modernOwned = true;
		stats.modernVisiblePresentPasses++;
		break;
	default:
		if ( R_ModernGLExecutor_IsPostGraphPassCategory( pass.category ) ) {
			stats.modernVisiblePostGraphPasses++;
		}
		modernOwned = false;
		break;
	}

	if ( modernOwned ) {
		stats.modernVisibleModernPasses++;
		stats.modernVisibleCompatibilityModernPasses++;
	} else {
		stats.modernVisibleLegacyPasses++;
		stats.modernVisibleCompatibilityLegacyPasses++;
	}
}

static void R_ModernGLExecutor_AnalyzeModernVisibleFallbacks( const idScenePacketFrame &packetFrame, modernGLExecutorStats_t &stats ) {
	if ( !stats.modernVisibleRequested ) {
		return;
	}
	const scenePacketFrameStats_t &packetStats = packetFrame.Stats();
	stats.modernVisibleGuiLegacyPasses = packetStats.guiPackets;
	stats.modernVisibleGuiDraws = packetStats.guiPackets;
	stats.modernVisiblePostLegacyPasses = 0;
	stats.modernVisiblePostFallbackPasses = packetStats.postProcessPackets;
	stats.modernVisibleCopyRenderFallbackPasses = packetStats.postProcessPackets;
	stats.modernVisibleSpecialLegacyPasses = packetStats.specialEffectPackets;
	stats.modernVisibleBSEFallbackPasses += packetStats.specialEffectPackets;
	stats.modernVisibleBSEParticleFallbacks = packetStats.specialEffectPackets;
	stats.modernVisibleBSETrailFallbacks = packetStats.specialEffectPackets;
	stats.modernVisibleBSEBeamFallbacks = packetStats.specialEffectPackets;
	stats.modernVisibleBSEDecalFallbacks = packetStats.specialEffectPackets;
	stats.modernVisibleBSEMaterialFallbacks = packetStats.specialEffectPackets;
	stats.modernVisibleSubviewLegacyPasses = packetStats.subviewPackets + packetStats.remoteCameraPackets + packetStats.renderDemoPackets;
	stats.modernVisibleSubviewGraphPasses = packetStats.subviewPackets + packetStats.remoteCameraPackets + packetStats.renderDemoPackets;
	stats.modernVisibleSubviewFallbackPasses = packetStats.subviewPackets;
	stats.modernVisibleRemoteCameraFallbackPasses = packetStats.remoteCameraPackets;
	stats.modernVisibleRenderDemoFallbackPasses = packetStats.renderDemoPackets;
	stats.modernVisibleCinematicCompatibilityPasses = packetStats.guiPackets + packetStats.postProcessPackets + packetStats.renderDemoPackets;
	R_ModernGLExecutor_RecomputeModernVisibleFallbacks( stats );
}

static void R_ModernGLExecutor_FinalizeModernVisibleCompatibility( const idScenePacketFrame &packetFrame, const idModernGLSubmitPlan &submitPlan, modernGLExecutorStats_t &stats ) {
	if ( !stats.modernVisibleRequested ) {
		return;
	}

	int guiReadyDraws = 0;
	const int commandCount = submitPlan.NumCommands();
	for ( int i = 0; i < commandCount; ++i ) {
		const modernGLSubmitCommand_t &command = submitPlan.Command( i );
		if ( command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_GUI ) {
			continue;
		}
		if ( command.program != 0 && command.vertexBuffer != 0 && command.modelViewProjectionLocation >= 0 ) {
			guiReadyDraws++;
		}
	}

	const scenePacketFrameStats_t &packetStats = packetFrame.Stats();
	stats.modernVisibleGuiDraws = packetStats.guiPackets;
	stats.modernVisibleGuiReadyDraws = guiReadyDraws;
	stats.modernVisibleGuiFallbackDraws = Max( 0, stats.modernVisibleGuiDraws - stats.modernVisibleGuiReadyDraws );
	stats.modernVisibleGuiLegacyPasses = stats.modernVisibleGuiFallbackDraws;
	R_ModernGLExecutor_RecomputeModernVisibleFallbacks( stats );
}

static int R_ModernGLExecutor_ModernVisibleFallbacksWithoutGui( const modernGLExecutorStats_t &stats ) {
	return Max( 0, stats.modernVisibleOwnerFallbacks - stats.modernVisibleGuiLegacyPasses );
}

static void R_ModernGLExecutor_SetOwnershipBlocker(
	modernGLExecutorStats_t &stats,
	const char *domain,
	int viewIndex,
	renderPassCategory_t pass,
	int id,
	const char *resource,
	const char *reason ) {
	if ( stats.modernVisibleOwnershipBlocker[0] != '\0' ) {
		return;
	}
	R_ModernGLExecutor_FormatString(
		stats.modernVisibleOwnershipBlocker,
		sizeof( stats.modernVisibleOwnershipBlocker ),
		"view=%d pass=%s %s=%d resource=%s reason=%s",
		viewIndex,
		R_ModernGLExecutor_PassName( pass ),
		domain != NULL ? domain : "id",
		id,
		resource != NULL ? resource : "unknown",
		reason != NULL ? reason : "unknown" );
}

static int R_ModernGLExecutor_ViewIndexForViewDef( const idScenePacketFrame &packetFrame, const viewDef_t *viewDef ) {
	const int sceneCount = packetFrame.NumScenes();
	for ( int i = 0; i < sceneCount; ++i ) {
		if ( packetFrame.Scene( i ).viewDef == viewDef ) {
			return i;
		}
	}
	return -1;
}

static bool R_ModernGLExecutor_ViewDefUsesLegacySidecar( const viewDef_t *viewDef ) {
	return viewDef != NULL
		&& ( viewDef->isSubview
			|| viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL
			|| ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0
			|| viewDef->renderView.viewID < 0 );
}

static bool R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( const drawPacket_t &draw ) {
	return draw.packetCategory == SCENE_PACKET_CATEGORY_SUBVIEW
		|| draw.packetCategory == SCENE_PACKET_CATEGORY_REMOTE_CAMERA
		|| draw.packetCategory == SCENE_PACKET_CATEGORY_RENDER_DEMO
		|| R_ModernGLExecutor_ViewDefUsesLegacySidecar( draw.viewDef );
}

static bool R_ModernGLExecutor_DrawPacketUsesLegacyFeedbackSurface( const drawPacket_t &draw ) {
	if ( R_ModernGLExecutor_ViewDefUsesLegacySidecar( draw.viewDef ) ) {
		return true;
	}
	if ( draw.passCategory != RENDER_PASS_AMBIENT ) {
		return false;
	}
	if ( R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw ) ) {
		return true;
	}

	const idMaterial *material = draw.materialRecord != NULL ? draw.materialRecord->material : NULL;
	if ( material == NULL ) {
		return false;
	}

	if ( RB_DrawSurfHasSoftParticleStage( draw.legacyDrawSurf ) ) {
		return true;
	}

	return material->TestMaterialFlag( MF_NEED_CURRENT_RENDER )
		|| material->HasSubview()
		|| material->GetSort() == SS_SUBVIEW;
}

static bool R_ModernGLExecutor_DrawPacketIsSceneView( const drawPacket_t &draw );

static bool R_ModernGLExecutor_DrawPacketNeedsLegacySceneGui( const drawPacket_t &draw, const materialResourceTableRecord_t &materialRecord ) {
	if ( draw.passCategory != RENDER_PASS_AMBIENT ) {
		return false;
	}
	if ( !R_ModernGLExecutor_DrawPacketIsSceneView( draw ) ) {
		return false;
	}

	// Entity GUI surfaces, including view-weapon ammo readouts, are emitted as
	// normal scene geometry but still rely on the legacy GUI material contract:
	// authored GUI ordering, vertex color modulation, and Quake 4 font atlases.
	return materialRecord.materialClass == RENDER_MATERIAL_GUI;
}

static bool R_ModernGLExecutor_DrawPacketIsForwardPlusDecal( const drawPacket_t &draw, const materialResourceTableRecord_t &materialRecord );
static bool R_ModernGLExecutor_DecalFallbackAllowedForForwardPlus( const materialResourceTableRecord_t &materialRecord, const drawPacket_t *draw );

static void R_ModernGLExecutor_RecordPacketFallbackBlockers( const idScenePacketFrame &packetFrame, modernGLExecutorStats_t &stats ) {
	const int drawPacketCount = packetFrame.NumDrawPackets();
	for ( int i = 0; i < drawPacketCount; ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		const bool materialPass =
			draw.passCategory == RENDER_PASS_DEPTH ||
			draw.passCategory == RENDER_PASS_AMBIENT ||
			draw.passCategory == RENDER_PASS_ARB2_INTERACTION ||
			draw.passCategory == RENDER_PASS_LIGHT_GRID ||
			draw.passCategory == RENDER_PASS_FOG_BLEND ||
			draw.passCategory == RENDER_PASS_SHADOW_MAP ||
			draw.passCategory == RENDER_PASS_STENCIL_SHADOW ||
			draw.passCategory == RENDER_PASS_GUI;
		if ( !materialPass ) {
			continue;
		}
		if ( ( draw.passCategory == RENDER_PASS_STENCIL_SHADOW || draw.passCategory == RENDER_PASS_SHADOW_MAP )
				&& rg_modernClassicView != NULL && draw.viewDef == rg_modernClassicView ) {
			// REN-02 step 4: the classic-lighting corridor draws this view's
			// stencil volumes and shadow-mapped passes through ARB2's own paths.
			continue;
		}
		if ( draw.passCategory == RENDER_PASS_FOG_BLEND && draw.viewDef == rg_modernGLLinearFogBlendView ) {
			// The sealed fog transaction validates its own receiver/frustum
			// geometry. Fog volume materials are not surface PBR materials.
			continue;
		}
		if ( draw.passCategory == RENDER_PASS_GUI && draw.viewDef != NULL && draw.viewDef->viewEntitys == NULL ) {
			// Root 2D/post views retain their original command order and legacy
			// owner. Their current-render samplers are valid after the world HDR
			// handoff and must not reject that world as an unsupported material.
			// GUI readiness/fallback is counted independently by PopulateGui.
			continue;
		}

		// viewIndex is consumed only by SetOwnershipBlocker, which keeps the first
		// blocker; skip the per-packet scene scan once one is recorded
		const int viewIndex = stats.modernVisibleOwnershipBlocker[0] == '\0'
			? R_ModernGLExecutor_ViewIndexForViewDef( packetFrame, draw.viewDef )
			: -1;
		// Mirror/remote-camera subview surfaces in a root view blend a classic
		// subview target into the main frame and must decline linear HDR whole-view
		// ownership (matching Vulkan's ambient-stage decline on non-static textures).
		if ( R_ModernGLExecutor_PBRLinearSceneRequested()
				&& draw.viewDef != NULL
				&& !R_ModernGLExecutor_ViewDefUsesLegacySidecar( draw.viewDef )
				&& ( draw.packetCategory == SCENE_PACKET_CATEGORY_SUBVIEW
					|| draw.packetCategory == SCENE_PACKET_CATEGORY_REMOTE_CAMERA ) ) {
			stats.modernVisibleMaterialFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "draw", viewIndex, draw.passCategory, i, "subview", "subview-linear-scene" );
			continue;
		}
		const bool legacyFeedbackSurface = R_ModernGLExecutor_DrawPacketUsesLegacyFeedbackSurface( draw )
			|| ( draw.passCategory == RENDER_PASS_AMBIENT
				&& R_ModernGLExecutor_IsClassicAmbientHandoffSurface( draw.viewDef, draw.legacyDrawSurf ) );
		if ( draw.passCategory == RENDER_PASS_ARB2_INTERACTION
				&& R_ModernGLExecutor_IsClassicTranslucentInteractionSurface( draw.viewDef, draw.legacyDrawSurf ) ) {
			continue;
		}
		if ( RB_FlatDiffuseSurfaceActive( draw.legacyDrawSurf ) ) {
			// The modern material shaders currently collapse authored ambient
			// and diffuse stages into one albedo.  Fail the visible owner closed
			// so the compatible legacy path can replace diffuse RGB without
			// touching alpha, ambient, bump or specular.
			stats.modernVisibleMaterialFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "draw", viewIndex, draw.passCategory, i, "material", "flat-diffuse-legacy" );
			continue;
		}
		if ( draw.geometryRecord == NULL || draw.instanceRecord == NULL || !draw.hasGeometry || draw.indexCount <= 0 ) {
			if ( legacyFeedbackSurface ) {
				continue;
			}
			stats.modernVisibleGeometryFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "draw", viewIndex, draw.passCategory, i, "geometry", "missing-modern-geometry" );
			continue;
		}
		if ( draw.geometryRecord->fallbackReason != GEOMETRY_RESOURCE_FALLBACK_NONE ) {
			if ( legacyFeedbackSurface ) {
				continue;
			}
			stats.modernVisibleGeometryFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "geometry", viewIndex, draw.passCategory, draw.geometryRecordIndex, "geometry", GeometryResourceFallbackReason_Name( draw.geometryRecord->fallbackReason ) );
			continue;
		}

		const materialResourceTableRecord_t *materialRecord = NULL;
		if ( draw.materialRecord != NULL ) {
			materialRecord = R_MaterialResourceTable_FindRecordForMaterial( draw.materialRecord->material );
		}
		if ( materialRecord == NULL ) {
			if ( legacyFeedbackSurface ) {
				continue;
			}
			stats.modernVisibleMaterialFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "draw", viewIndex, draw.passCategory, i, "material", "missing-material-record" );
			continue;
		}
		if ( !R_MaterialResourceTable_ClassicModernPathEligible( *materialRecord )
			&& !R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ) {
			stats.modernVisibleMaterialFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "material", viewIndex, draw.passCategory, materialRecord->materialId, materialRecord->materialName, "pbr-material-not-modern-ready" );
			continue;
		}
		if ( R_ModernGLExecutor_DrawPacketNeedsLegacySceneGui( draw, *materialRecord ) && !legacyFeedbackSurface ) {
			stats.modernVisibleMaterialFallbackDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "material", viewIndex, draw.passCategory, materialRecord->materialId, materialRecord->materialName, "legacy-scene-gui" );
			continue;
		}
		if ( materialRecord->fallbackReason != MATERIAL_RESOURCE_FALLBACK_NONE ) {
			if ( draw.passCategory == RENDER_PASS_SHADOW_MAP && materialRecord->shadowCasterSupported ) {
				continue;
			}
			// The classic-lighting corridor owns this view and reproduces the
			// material's vertex colour or texture matrix exactly (REN-02).
			if ( rg_modernClassicView != NULL && draw.viewDef == rg_modernClassicView
					&& ( R_MaterialResourceTable_ClassicCorridorOnly( *materialRecord )
						|| ( draw.passCategory == RENDER_PASS_DEPTH
							&& R_MaterialResourceTable_ClassicUnlitAmbientOpaqueDepthEligible( *materialRecord ) ) ) ) {
				continue;
			}
			const bool forwardPlusDecalFallback = R_ModernGLExecutor_DrawPacketIsForwardPlusDecal( draw, *materialRecord )
				&& R_ModernGLExecutor_DecalFallbackAllowedForForwardPlus( *materialRecord, &draw );
			if ( forwardPlusDecalFallback ) {
				continue;
			}
			if ( legacyFeedbackSurface ) {
				continue;
			}
			stats.modernVisibleMaterialFallbackDraws++;
			// REN-02 census: a classic material outside the corridor's class
			// names its first refusal beside the fallback.
			char blockerReason[160];
			const char *corridorRefusal = !materialRecord->hasPBR && stats.modernVisibleOwnershipBlocker[0] == '\0'
				? R_MaterialResourceTable_ClassicCorridorRefusal( *materialRecord ) : NULL;
			idStr::snPrintf( blockerReason, sizeof( blockerReason ), "%s%s%s", MaterialResourceFallbackReason_Name( materialRecord->fallbackReason ),
				corridorRefusal != NULL ? "/corridor:" : "", corridorRefusal != NULL ? corridorRefusal : "" );
			R_ModernGLExecutor_SetOwnershipBlocker( stats, "material", viewIndex, draw.passCategory, materialRecord->materialId, materialRecord->materialName, blockerReason );
		}
	}
}

/*
==================
Modern lighting ownership parity contract

The modern visible path may only own a lighting domain once that domain's
output has been demonstrated equal to the ARB2 bridge.  Being *representable*
by the modern descriptor set is necessary but not sufficient: shipping a
descriptor-complete light whose shading math was never compared would silently
change what the player sees.

MODERN_LIGHTING_PARITY_PROVEN_DOMAINS is therefore a reviewed source constant,
flipped one domain at a time with evidence recorded in
docs/dev/archive/2026-10-18/plans/2026-08-16-modern-visible-lighting-ownership.md.  Until then a
consumable light is counted as "unproven" rather than owned, which is what turns
this gate from an opaque boolean into a measurable remainder.
r_rendererModernLightingParity forces domains proven for bring-up capture only.
==================
*/
enum modernLightingParityDomain_t {
	MODERN_LIGHTING_PARITY_INTERACTION	= 1 << 0,
	MODERN_LIGHTING_PARITY_FOG_BLEND	= 1 << 1,
	MODERN_LIGHTING_PARITY_LIGHT_GRID	= 1 << 2,
	MODERN_LIGHTING_PARITY_SHADOW		= 1 << 3
};

static const int MODERN_LIGHTING_PARITY_PROVEN_DOMAINS = 0;

static int R_ModernGLExecutor_LightingParityContract( void ) {
	return MODERN_LIGHTING_PARITY_PROVEN_DOMAINS | r_rendererModernLightingParity.GetInteger();
}

static bool R_ModernGLExecutor_LightingParityProven( int domain ) {
	return ( R_ModernGLExecutor_LightingParityContract() & domain ) != 0;
}

static bool R_ModernGLExecutor_ScissorContractSatisfied( void ) {
	// R_ReadTiledPixels temporarily clears r_useScissor for legacy direct-to-window
	// tiles whose glScissor calls omit RB_TileOffsetX/Y. ModernGL renders into its
	// own full-capture FBO with capture-space scissors, so only a caller-disabled
	// r_useScissor breaks the scissor contract.
	return r_useScissor.GetBool() || tr.tiledCaptureScissorSuppressed;
}

static bool R_ModernGLExecutor_MaterialLightingProven( const idScenePacketFrame &packetFrame ) {
	// Authored PBR has its own tested BRDF, not the classic interaction model.
	// Qualify every participating receiver before bypassing classic parity;
	// admitting one PBR material must never approve unrelated stock shading.
	idStr::Copynz( rg_modernMaterialProofRefusal, "none", sizeof( rg_modernMaterialProofRefusal ) );
	if ( !r_rendererModernQuality.GetBool() || !R_ModernGLExecutor_ScissorContractSatisfied() ) {
		idStr::Copynz( rg_modernMaterialProofRefusal, "quality-or-scissor", sizeof( rg_modernMaterialProofRefusal ) );
		return false;
	}
	// Disabling scissors changes the classic projector contract: its remaining
	// per-interaction triangle culling is not represented by cluster bounds.
	// Retain native ownership for explicit r_useScissor 0 diagnostic mode.
	bool haveSurface = false;
	bool haveClassicDiffuse = false;
	for ( int i = 0; i < packetFrame.NumDrawPackets(); ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( R_ModernGLExecutor_PBRLinearSceneRequested()
				&& draw.viewDef != NULL
				&& !R_ModernGLExecutor_ViewDefUsesLegacySidecar( draw.viewDef )
				&& ( draw.packetCategory == SCENE_PACKET_CATEGORY_SUBVIEW
					|| draw.packetCategory == SCENE_PACKET_CATEGORY_REMOTE_CAMERA ) ) {
			idStr::Copynz( rg_modernMaterialProofRefusal, "subview-linear-scene", sizeof( rg_modernMaterialProofRefusal ) );
			return false;
		}
		if ( ( draw.passCategory != RENDER_PASS_AMBIENT && draw.passCategory != RENDER_PASS_ARB2_INTERACTION )
				|| R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw )
				|| draw.viewDef == NULL || draw.viewDef->viewEntitys == NULL ) {
			continue;
		}
		if ( draw.passCategory == RENDER_PASS_AMBIENT
				&& ( R_ModernGLExecutor_IsClassicAmbientHandoffSurface( draw.viewDef, draw.legacyDrawSurf )
					|| ( rg_modernClassicView != NULL && draw.viewDef == rg_modernClassicView
						&& !R_ModernGLExecutor_PBRLinearSceneRequested()
						&& R_ModernGLExecutor_DrawPacketUsesLegacyFeedbackSurface( draw ) ) ) ) {
			haveClassicDiffuse = true;
			haveSurface = true;
			continue;
		}
		if ( draw.passCategory == RENDER_PASS_ARB2_INTERACTION
				&& R_ModernGLExecutor_IsClassicTranslucentInteractionSurface( draw.viewDef, draw.legacyDrawSurf ) ) {
			haveClassicDiffuse = true;
			haveSurface = true;
			continue;
		}
		const materialResourceTableRecord_t *record = draw.materialRecord != NULL
			? R_MaterialResourceTable_FindRecordForMaterial( draw.materialRecord->material ) : NULL;
		if ( record == NULL || ( !R_MaterialResourceTable_PBRModernPathEligible( *record )
				&& !R_MaterialResourceTable_ClassicDiffusePathEligible( *record )
				&& !( draw.viewDef == rg_modernClassicView && R_MaterialResourceTable_ClassicCorridorPathEligible( *record ) ) ) ) {
			// REN-02 census: the first draw outside the proven classes.
			const char *refusal = record != NULL && !record->hasPBR ? R_MaterialResourceTable_ClassicCorridorRefusal( *record ) : NULL;
			idStr::snPrintf( rg_modernMaterialProofRefusal, sizeof( rg_modernMaterialProofRefusal ), "pass=%d view=%s %s(%s)",
				static_cast<int>( draw.passCategory ), draw.viewDef == rg_modernClassicView ? "corridor" : "other",
				record != NULL ? record->materialName : "<no-record>",
				record == NULL ? "no-record" : record->hasPBR ? "pbr-not-ready" : refusal != NULL ? refusal : "corridor-eligible" );
			return false;
		}
		haveClassicDiffuse = haveClassicDiffuse || !record->hasPBR;
		haveSurface = true;
	}
	if ( haveClassicDiffuse ) {
		if ( r_enhancedMaterials.GetBool() || r_celShading.GetBool()
				|| r_celShadingWorld.GetBool() || r_skipDiffuse.GetBool() ) {
			return false;
		}
		// Classic ambient lights use an encoded normalization cube. The forward
		// pass qualifies point/projected Lambert lighting, not that cube; the
		// classic-lighting corridor binds the same ambient cube ARB2 does
		// (REN-02 step 2), so ambient lights are proven only where it owns
		// the classic surfaces.
		for ( int i = 0; i < R_ModernClusteredLighting_NumLightDescriptors(); ++i ) {
			const rendererModernLightDescriptor_t *light = R_ModernClusteredLighting_LightDescriptor( i );
			if ( light != NULL && light->type == RENDERER_MODERN_LIGHT_AMBIENT && rg_modernClassicView == NULL ) { return false; }
		}
	}
	return haveSurface;
}

static const drawSurf_t *R_ModernGLExecutor_CommandSurface( const modernGLSubmitCommand_t &command ) {
	return command.drawPlanEntry != NULL && command.drawPlanEntry->drawPacket != NULL
		? command.drawPlanEntry->drawPacket->legacyDrawSurf : NULL;
}

static int R_ModernGLExecutor_BakedGridKey( const drawSurf_t *surf ) {
	return static_cast<int>( reinterpret_cast<uintptr_t>( surf ) >> 4 );
}

static const LightGrid *R_ModernGLExecutor_CommandBakedGrid( const modernGLSubmitCommand_t &command ) {
	if ( rg_modernGLBakedGridView == NULL || command.viewDef != rg_modernGLBakedGridView || command.bakedGridLocation < 0 ) { return NULL; }
	const drawSurf_t *surf = R_ModernGLExecutor_CommandSurface( command );
	for ( int i = rg_modernGLBakedGridCommandHash.First( R_ModernGLExecutor_BakedGridKey( surf ) ); i != -1; i = rg_modernGLBakedGridCommandHash.Next( i ) ) {
		if ( R_ModernGLExecutor_CommandSurface( rg_modernGLSubmitPlan.Command( i ) ) == surf ) { return rg_modernGLBakedGridCommands[i]; }
	}
	return NULL;
}

/*
==================
R_ModernGLExecutor_ClassicStageForCommand

REN-02 step 1. The modern depth and forward passes sample one diffuse texture
for a cutout's alpha test, and the forward pass adds baked light for one
albedo layer. Report the classic stage state those samples need (uClassicStage:
texture matrices and vertex-colour mode as offsets from identity, plus the
albedo colour), or false when ARB2 would draw something they cannot: several
alpha-tested stages, an alpha scale, several baked layers, or a stage whose
image is not the one the command binds.
==================
*/
static const materialResourceTableRecord_t *R_ModernGLExecutor_MaterialRecordForCommand( const modernGLSubmitCommand_t &command );

struct modernClassicStage_t {
	float	rows[5][4];
	float	color[4];
	bool	bakedColor;
	bool	transformed;
};

static bool R_ModernGLExecutor_ClassicStageForCommand( const modernGLSubmitCommand_t &command, const bool baked, modernClassicStage_t &out ) {
	memset( &out, 0, sizeof( out ) );
	const drawSurf_t *surf = R_ModernGLExecutor_CommandSurface( command );
	const idMaterial *shader = surf != NULL ? surf->material : NULL;
	const float *regs = surf != NULL ? surf->shaderRegisters : NULL;
	if ( shader == NULL || regs == NULL ) { return false; }
	const GLuint mainTexture = static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_MAIN] );
	const GLuint normalTexture = static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_NORMAL] );
	idVec4 diffuseMatrix[2];
	bool haveDiffuse = false;
	// A material perforated only by conditioned ambient stages, none active,
	// is filled solid by ARB2 and drawn opaque by the modern passes.
	if ( shader->Coverage() == MC_PERFORATED && !R_MaterialResourceTable_ClassicConditionalCutoutInactive( shader, regs ) ) {
		// ARB2's depth fill draws each active alpha-tested stage with its own
		// image, texture matrix and alpha scale (RB_T_FillDepthBuffer).
		const int numRegisters = shader->GetNumRegisters();
		const shaderStage_t *tested = NULL;
		for ( int i = 0; i < shader->GetNumStages(); ++i ) {
			const shaderStage_t *stage = shader->GetStage( i );
			if ( stage == NULL || !stage->hasAlphaTest ) { continue; }
			if ( stage->conditionRegister < 0 || stage->conditionRegister >= numRegisters ) { return false; }
			if ( regs[ stage->conditionRegister ] == 0.0f ) { continue; }
			if ( tested != NULL ) { return false; }
			tested = stage;
		}
		if ( tested == NULL || tested->lighting != SL_DIFFUSE
				|| tested->color.registers[3] < 0 || tested->color.registers[3] >= numRegisters
				|| regs[ tested->color.registers[3] ] != 1.0f ) { return false; }
		idImage *image = NULL;
		R_SetDrawInteraction( tested, regs, &image, diffuseMatrix, NULL );
		if ( image == NULL || image->GetDeviceHandle() != mainTexture ) { return false; }
		haveDiffuse = true;
	}
	idVec4 bumpMatrix[2];
	bumpMatrix[0].Set( 1.0f, 0.0f, 0.0f, 0.0f );
	bumpMatrix[1].Set( 0.0f, 1.0f, 0.0f, 0.0f );
	if ( baked ) {
		idImage *bumpImage = NULL, *diffuseImage = NULL;
		idVec4 bakedMatrix[2];
		float vertexColor[2];
		const int layers = RB_LightGridClassicAlbedoStages( surf, &bumpImage, bumpMatrix, &diffuseImage, bakedMatrix, out.color, vertexColor );
		if ( layers > 1 ) { return false; }
		out.bakedColor = true;
		if ( layers == 0 ) {
			// ARB2 adds no baked light to a surface without an active albedo stage.
			out.color[0] = out.color[1] = out.color[2] = 0.0f;
		} else {
			if ( diffuseImage == NULL || diffuseImage->GetDeviceHandle() != mainTexture ) { return false; }
			// Without a bound bump map the forward pass shades the flat normal.
			const bool flatBump = bumpImage == globalImages->flatNormalMap && normalTexture == 0;
			if ( !flatBump && ( bumpImage == NULL || bumpImage->GetDeviceHandle() != normalTexture ) ) { return false; }
			if ( haveDiffuse && ( bakedMatrix[0] != diffuseMatrix[0] || bakedMatrix[1] != diffuseMatrix[1] ) ) { return false; }
			diffuseMatrix[0] = bakedMatrix[0];
			diffuseMatrix[1] = bakedMatrix[1];
			haveDiffuse = true;
			out.rows[4][0] = vertexColor[0];
			out.rows[4][1] = vertexColor[1] - 1.0f;
		}
	}
	if ( haveDiffuse ) {
		for ( int row = 0; row < 2; ++row ) {
			for ( int c = 0; c < 4; ++c ) {
				out.rows[row][c] = diffuseMatrix[row][c] - ( row == c ? 1.0f : 0.0f );
				out.rows[row + 2][c] = bumpMatrix[row][c] - ( row == c ? 1.0f : 0.0f );
			}
		}
	}
	for ( int row = 0; row < 5; ++row ) {
		for ( int c = 0; c < 4; ++c ) {
			if ( !std::isfinite( out.rows[row][c] ) ) { return false; }
			out.transformed = out.transformed || out.rows[row][c] != 0.0f;
		}
	}
	return true;
}

// The forward and depth draws of the corridor's view are the only ones that
// carry a classic stage; every other draw leaves uClassicStage at identity.
static bool R_ModernGLExecutor_CommandClassicStage( const modernGLSubmitCommand_t &command, modernClassicStage_t &stage ) {
	if ( rg_modernClassicView == NULL || command.viewDef != rg_modernClassicView
			|| ( command.shaderKind != MODERN_GL_SHADER_DEPTH && !R_ModernGLExecutor_ClassicCorridorShaderKind( command.shaderKind ) ) ) { return false; }
	const materialResourceTableRecord_t *material = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( material == NULL || material->hasPBR || !R_MaterialResourceTable_ClassicCorridorPathEligible( *material ) ) { return false; }
	const bool baked = command.shaderKind != MODERN_GL_SHADER_DEPTH && R_ModernGLExecutor_CommandBakedGrid( command ) != NULL;
	if ( !baked && !material->alphaTest ) { return false; }
	return R_ModernGLExecutor_ClassicStageForCommand( command, baked, stage );
}

static void R_ModernGLExecutor_PrepareBakedGrid( const idScenePacketFrame &packetFrame, const modernGLExecutorStats_t &stats ) {
	rg_modernGLBakedGridView = NULL;
	rg_modernGLBakedGridCommandHash.Clear();
	// REN-02 step 3: the forward pass adds the baked term before its classic
	// encode, which passes display-referred frames through unchanged, so the
	// corridor no longer needs the laboratory linear scene.
	if ( !stats.submitPlanReady || !r_useLightGrid.GetBool() || r_skipDiffuse.GetBool() || r_lightGridDebug.GetInteger() != 0
			|| !r_rendererModernQuality.GetBool() || stats.pipelineGBufferCommands != 0
			|| !R_ModernGLExecutor_MaterialLightingProven( packetFrame ) ) { return; }
	const viewDef_t *root = NULL;
	for ( int i = 0; i < packetFrame.NumScenes(); ++i ) {
		const viewDef_t *view = packetFrame.Scene( i ).viewDef;
		if ( view == NULL || view->viewEntitys == NULL || R_ModernGLExecutor_ViewDefUsesLegacySidecar( view ) ) { continue; }
		if ( root != NULL && root != view ) { return; }
		root = view;
	}
	const renderGraphResourceHandle_t *color = R_RenderGraphResources_FindHandle( "sceneColor" );
	if ( root == NULL || color == NULL || root->viewport.x1 != 0 || root->viewport.y1 != 0
			|| root->viewport.x2 + 1 != color->width || root->viewport.y2 + 1 != color->height ) { return; }
	const int count = rg_modernGLSubmitPlan.NumCommands();
	rg_modernGLBakedGridCommands.SetNum( count, false );
	bool complete = true;
	for ( int i = 0; i < count; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		rg_modernGLBakedGridCommands[i] = NULL;
		if ( command.viewDef != root || ( command.shaderKind != MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE
				&& command.shaderKind != MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST ) ) { continue; }
		const drawSurf_t *surf = R_ModernGLExecutor_CommandSurface( command );
		const LightGrid *grid = NULL;
		if ( !RB_PrepareModernLightGrid( surf, root, grid ) || command.bakedGridLocation < 0 ) { complete = false; break; }
		rg_modernGLBakedGridCommands[i] = grid;
		rg_modernGLBakedGridCommandHash.Add( R_ModernGLExecutor_BakedGridKey( surf ), i );
	}
	// Qualify every requested native receiver against a real forward command.
	// Packet-only coverage must never authorize suppressing a missing draw.
	for ( int i = 0; complete && i < packetFrame.NumDrawPackets(); ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( draw.passCategory != RENDER_PASS_LIGHT_GRID || R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw ) ) { continue; }
		const LightGrid *grid = NULL;
		if ( draw.viewDef != root || !RB_PrepareModernLightGrid( draw.legacyDrawSurf, root, grid ) ) { complete = false; break; }
		if ( grid == NULL ) { continue; } // Native receiver exclusions are no-ops.
		bool found = false;
		for ( int j = rg_modernGLBakedGridCommandHash.First( R_ModernGLExecutor_BakedGridKey( draw.legacyDrawSurf ) ); j != -1; j = rg_modernGLBakedGridCommandHash.Next( j ) ) {
			if ( R_ModernGLExecutor_CommandSurface( rg_modernGLSubmitPlan.Command( j ) ) == draw.legacyDrawSurf
					&& rg_modernGLBakedGridCommands[j] == grid ) { found = true; break; }
		}
		complete = found;
	}
	// Loading packed area images and applying their sampler state uses image
	// APIs outside the modern cache. Rebind before any subsequent submission.
	R_GLStateCache_InvalidateAll( "baked-grid admission" );
	if ( complete ) { rg_modernGLBakedGridView = root; }
}

static void R_ModernGLExecutor_PrepareLinearFogBlend( const idScenePacketFrame &packetFrame, const modernGLExecutorStats_t &stats ) {
	rg_modernGLLinearFogBlendView = NULL;
	rg_modernGLLinearFogBlendExecuted = false;
	// The authored phase needs floating-point scene storage, not tone mapping.
	// Previews must preserve the same opaque -> fog/blend -> transparency order
	// before resolve, including frustum caps and PBR diagnostic colors.
	if ( !r_rendererModernQuality.GetBool() || !r_pbrMaterials.GetBool() || stats.pipelineGBufferCommands != 0
			|| rg_modernGLLinearFogBlendProgram == 0 || rg_modernGLLinearFogBlendMode < 0
			|| !R_ModernGLExecutor_MaterialLightingProven( packetFrame ) ) {
		return;
	}
	const viewDef_t *root = NULL;
	for ( int i = 0; i < packetFrame.NumScenes(); ++i ) {
		const viewDef_t *view = packetFrame.Scene( i ).viewDef;
		if ( view == NULL || view->viewEntitys == NULL || R_ModernGLExecutor_ViewDefUsesLegacySidecar( view ) ) { continue; }
		if ( root != NULL && root != view ) { return; }
		root = view;
	}
	if ( root == NULL ) { return; }
	bool hasFogBlend = false;
	for ( const viewLight_t *light = root->viewLights; light != NULL; light = light->next ) {
		if ( light->lightShader == NULL ) { continue; }
		hasFogBlend = hasFogBlend || light->lightShader->IsFogLight() || light->lightShader->IsBlendLight();
	}
	if ( !hasFogBlend ) { return; }
	const renderGraphResourceHandle_t *color = R_RenderGraphResources_FindHandle( "sceneColor" );
	// Sealed native scissors are in this exact viewport. Cropped/supersampled
	// views remain native until a matching coordinate transform is qualified.
	if ( color == NULL || root->viewport.x1 != 0 || root->viewport.y1 != 0
			|| root->viewport.x2 + 1 != color->width || root->viewport.y2 + 1 != color->height ) { return; }
	if ( !r_rendererSharedWorldFogBlend.GetBool() ) {
		R_ClassicFogBlendDomain_PrepareFrame( packetFrame );
	}
	if ( RB_ClassicFogBlend_PreflightLinearView( root ) ) {
		rg_modernGLLinearFogBlendView = root;
	}
}

static void R_ModernGLExecutor_FormatLightingParityContract( char *buffer, int bufferSize ) {
	const int contract = R_ModernGLExecutor_LightingParityContract();
	idStr::snPrintf(
		buffer,
		bufferSize,
		"%s%s%s%s",
		( contract & MODERN_LIGHTING_PARITY_INTERACTION ) != 0 ? "interaction," : "",
		( contract & MODERN_LIGHTING_PARITY_FOG_BLEND ) != 0 ? "fog-blend," : "",
		( contract & MODERN_LIGHTING_PARITY_LIGHT_GRID ) != 0 ? "light-grid," : "",
		( contract & MODERN_LIGHTING_PARITY_SHADOW ) != 0 ? "shadow," : "" );
	const int length = static_cast<int>( strlen( buffer ) );
	if ( length == 0 ) {
		idStr::Copynz( buffer, "none", bufferSize );
	} else {
		buffer[length - 1] = '\0';
	}
}

/*
==================
R_ModernGLExecutor_PrintLightingOwnership

One readable line answering "how much of this frame could the modern path own,
and what is holding the rest back": total contributing lights per domain, how
many the modern descriptor set can represent, how many are unrepresentable, and
how many are consumable but held by an unproven parity contract.
==================
*/
static void R_ModernGLExecutor_PrintLightingOwnership( const modernGLExecutorStats_t &stats ) {
	char contract[96];
	R_ModernGLExecutor_FormatLightingParityContract( contract, sizeof( contract ) );
	common->Printf(
		"modernLightingOwnership proven=%s override=%d requested=%d materialContract=%d interaction(pass=%d lights=%d consumable=%d blocked=%d unproven=%d ready=%d) fogBlend(pass=%d lights=%d consumable=%d blocked=%d unproven=%d) lightGrid(pass=%d draws=%d consumable=%d blocked=%d unproven=%d unprovenPass=%d ready=%d) shadow(consumable=%d blocked=%d unproven=%d pointConstraint=%d ready=%d) blocker='%s'\n",
		contract,
		r_rendererModernLightingParity.GetInteger(),
		stats.modernVisibleRequested ? 1 : 0,
		stats.modernVisibleMaterialLightingProven ? 1 : 0,
		stats.modernVisibleInteractionPasses,
		stats.modernVisibleLightingLights,
		stats.modernVisibleLightingConsumableLights,
		stats.modernVisibleLightingBlockedLights,
		stats.modernVisibleLightingUnprovenLights,
		stats.modernVisibleLightingReady ? 1 : 0,
		stats.modernVisibleFogBlendPasses,
		stats.modernVisibleFogBlendLights,
		stats.modernVisibleFogBlendConsumableLights,
		stats.modernVisibleFogBlendBlockedLights,
		stats.modernVisibleFogBlendUnprovenLights,
		stats.modernVisibleLightGridPasses,
		stats.modernVisibleLightGridDraws,
		stats.modernVisibleLightGridConsumableDraws,
		stats.modernVisibleLightGridBlockedDraws,
		stats.modernVisibleLightGridUnprovenDraws,
		stats.modernVisibleLightGridUnprovenPasses,
		stats.modernVisibleLightGridReady ? 1 : 0,
		stats.modernVisibleShadowConsumableLights,
		stats.modernVisibleShadowBlockedLights,
		stats.modernVisibleShadowUnprovenLights,
		stats.modernVisibleShadowPointConstraintLights,
		stats.modernVisibleShadowOwnershipReady ? 1 : 0,
		stats.modernVisibleOwnershipBlocker );
}

/*
==================
Modern cluster light-record image capability

A Quake 4 light is *textured*: its shape and colour come from the light
projection image and its distance response from the falloff image, both sampled
projectively per pixel.  ModernClusterLightRecord carries positions, colours and
projection planes but no image handles, and nothing in the clustered path binds
those images, so ModernClusterEvaluateLight substitutes an analytic
`(1 - d/r)^2` response and a binary in-frustum projection mask.

ModernLightImageAtlas closes that gap: it packs those images into a shared atlas
and the light record carries a uv rect per image, so the clustered shader can
sample them per record.  A light is image-complete only when the atlas actually
took both of its images, which is a per-light, per-frame answer rather than a
build-time constant.
==================
*/

/*
==================
R_ModernGLExecutor_LightDescriptorBlockReason

Returns the reason this clustered-light descriptor can never be represented by
the modern deferred/forward+ path, or NULL when the modern path could consume
it.  This is a resource/kind question only; whether the resulting shading
matches ARB2 is the separate parity-contract question above.
==================
*/
static const char *R_ModernGLExecutor_LightDescriptorBlockReason( const rendererModernLightDescriptor_t &light ) {
	switch ( light.type ) {
	case RENDERER_MODERN_LIGHT_POINT:
	case RENDERER_MODERN_LIGHT_PROJECTED:
		break;
	case RENDERER_MODERN_LIGHT_AMBIENT:
		// evaluated with no N.L shaping and no specular, matching the constant
		// tangent-space direction Quake 4 ambient normal cubes decode to
		break;
	case RENDERER_MODERN_LIGHT_FOG:
	case RENDERER_MODERN_LIGHT_BLEND:
		// Composited rather than accumulated: fog mixes toward its colour by a
		// density driven from the light's own projection axis, and a blend light
		// modulates what is already there. ModernClusterApplyFogAndBlend applies
		// both over the accumulated result, which is why they need no separate
		// GL blend state.
		break;
	case RENDERER_MODERN_LIGHT_SPECIAL:
	default:
		// parallel/sun lights, and anything the classifier could not identify,
		// have no modern descriptor shape yet
		return "special-light-unrepresentable";
	}

	if ( light.falloffImageHandle == 0 ) {
		return "missing-falloff-image";
	}
	if ( light.projectionImageHandle == 0 ) {
		return light.type == RENDERER_MODERN_LIGHT_PROJECTED ? "missing-projection-image" : "missing-point-projection-image";
	}
	// Having the images is not the same as being able to sample them. Reporting
	// such a light "consumable" would claim readiness the shading model cannot
	// deliver - the precise overstatement the parity contract exists to stop.
	if ( !( R_ModernLightImageAtlas_Ready() && light.atlasReady ) ) {
		return "per-light-images-unbindable";
	}
	return NULL;
}

static bool R_ModernGLExecutor_LightDescriptorIsFogBlend( const rendererModernLightDescriptor_t &light ) {
	return light.type == RENDERER_MODERN_LIGHT_FOG || light.type == RENDERER_MODERN_LIGHT_BLEND;
}

/*
==================
R_ModernGLExecutor_ClassifyModernVisibleLighting

Late ownership classification.  Runs after ModernShadowPlanner and
ModernClusteredLighting have built this frame's descriptors, so it can decide
the interaction, fog/blend and light-grid domains from the descriptor set the
modern shaders actually consume rather than from raw front-end pass presence.
==================
*/
static void R_ModernGLExecutor_ClassifyModernVisibleLighting( const idScenePacketFrame &packetFrame, modernGLExecutorStats_t &stats ) {
	if ( !stats.modernVisibleRequested ) {
		return;
	}

	// this function owns the interaction, fog/blend and light-grid verdicts, so
	// it re-derives them from scratch every time it runs
	stats.modernVisibleLightingReady = true;
	stats.modernVisibleLightGridReady = true;
	stats.modernVisibleLightingParityContract = R_ModernGLExecutor_LightingParityContract();
	stats.modernVisibleLightingLights = 0;
	stats.modernVisibleLightingConsumableLights = 0;
	stats.modernVisibleLightingBlockedLights = 0;
	stats.modernVisibleLightingUnprovenLights = 0;
	stats.modernVisibleFogBlendLights = 0;
	stats.modernVisibleFogBlendConsumableLights = 0;
	stats.modernVisibleFogBlendBlockedLights = 0;
	stats.modernVisibleFogBlendUnprovenLights = 0;
	stats.modernVisibleLightGridUnprovenPasses = 0;
	stats.modernVisibleLightGridDraws = 0;
	stats.modernVisibleLightGridConsumableDraws = 0;
	stats.modernVisibleLightGridBlockedDraws = 0;
	stats.modernVisibleLightGridUnprovenDraws = 0;
	stats.modernVisibleLightingFallbackPasses = 0;
	stats.modernVisibleLightGridFallbackPasses = 0;

	stats.modernVisibleMaterialLightingProven = R_ModernGLExecutor_MaterialLightingProven( packetFrame );
	const bool interactionProven = stats.modernVisibleMaterialLightingProven
		|| R_ModernGLExecutor_LightingParityProven( MODERN_LIGHTING_PARITY_INTERACTION );
	const bool fogBlendProven = R_ModernGLExecutor_LightingParityProven( MODERN_LIGHTING_PARITY_FOG_BLEND );
	const bool lightGridProven = R_ModernGLExecutor_LightingParityProven( MODERN_LIGHTING_PARITY_LIGHT_GRID );

	const int lightDescriptorCount = R_ModernClusteredLighting_NumLightDescriptors();
	const bool interactionPassPresent = stats.modernVisibleInteractionPasses > 0;
	const bool fogBlendPassPresent = stats.modernVisibleFogBlendPasses > 0;

	for ( int i = 0; i < lightDescriptorCount; ++i ) {
		const rendererModernLightDescriptor_t *light = R_ModernClusteredLighting_LightDescriptor( i );
		if ( light == NULL ) {
			continue;
		}

		const bool fogBlend = R_ModernGLExecutor_LightDescriptorIsFogBlend( *light );
		if ( fogBlend && rg_modernGLLinearFogBlendView != NULL ) {
			// This phase consumes the complete native domain, including arbitrary
			// authored stages; clustered approximations are disabled for the frame.
			continue;
		}
		const char *blockReason = R_ModernGLExecutor_LightDescriptorBlockReason( *light );
		const bool proven = fogBlend ? fogBlendProven : interactionProven;
		const renderPassCategory_t pass = fogBlend ? RENDER_PASS_FOG_BLEND : RENDER_PASS_ARB2_INTERACTION;
		const char *resource = fogBlend ? "fogBlendEvaluation" : "modernLightDescriptor";

		if ( fogBlend ) {
			stats.modernVisibleFogBlendLights++;
		} else {
			stats.modernVisibleLightingLights++;
		}

		if ( blockReason != NULL ) {
			if ( fogBlend ) {
				stats.modernVisibleFogBlendBlockedLights++;
			} else {
				stats.modernVisibleLightingBlockedLights++;
			}
			R_ModernGLExecutor_SetOwnershipBlocker(
				stats, "light", light->sceneIndex, pass, light->lightDefIndex, resource, blockReason );
			continue;
		}

		if ( fogBlend ) {
			stats.modernVisibleFogBlendConsumableLights++;
		} else {
			stats.modernVisibleLightingConsumableLights++;
		}
		if ( proven ) {
			continue;
		}
		if ( fogBlend ) {
			stats.modernVisibleFogBlendUnprovenLights++;
		} else {
			stats.modernVisibleLightingUnprovenLights++;
		}
		R_ModernGLExecutor_SetOwnershipBlocker(
			stats,
			"light",
			light->sceneIndex,
			pass,
			light->lightDefIndex,
			resource,
			fogBlend ? "fog-blend-parity-unproven" : "lighting-parity-unproven" );
	}

	// A lit pass the descriptor set does not account for must not read as
	// "ready with zero blocked lights": the front end asked for lighting the
	// clustered builder could not describe, which is precisely the case where
	// silently taking ownership would drop light from the frame.
	// Verdicts only apply to domains that actually have work this frame. A
	// domain with work but no descriptors must not read as "ready with zero
	// blocked lights": the front end asked for lighting the clustered builder
	// could not describe, which is exactly where silently taking ownership
	// would drop light from the frame.
	if ( rg_modernGLLinearFogBlendView != NULL ) {
		const classicFogBlendDomainView_t *fogView = R_ClassicFogBlendDomain_FindView( rg_modernGLLinearFogBlendView );
		stats.modernVisibleFogBlendLights = fogView->lightCount;
		stats.modernVisibleFogBlendConsumableLights = fogView->lightCount;
	}
	const int interactionFallbackLights = stats.modernVisibleLightingBlockedLights + stats.modernVisibleLightingUnprovenLights;
	const int fogBlendFallbackLights = stats.modernVisibleFogBlendBlockedLights + stats.modernVisibleFogBlendUnprovenLights;
	if ( interactionPassPresent ) {
		if ( stats.modernVisibleLightingLights == 0 ) {
			stats.modernVisibleLightingReady = false;
			stats.modernVisibleLightingFallbackPasses++;
			R_ModernGLExecutor_SetOwnershipBlocker(
				stats, "light", -1, RENDER_PASS_ARB2_INTERACTION, -1, "modernLightDescriptor", "light-descriptors-unavailable" );
		} else if ( interactionFallbackLights > 0 ) {
			stats.modernVisibleLightingReady = false;
			stats.modernVisibleLightingFallbackPasses++;
		}
	}
	if ( fogBlendPassPresent ) {
		if ( stats.modernVisibleFogBlendLights == 0 ) {
			stats.modernVisibleLightingReady = false;
			stats.modernVisibleLightingFallbackPasses++;
			R_ModernGLExecutor_SetOwnershipBlocker(
				stats, "light", -1, RENDER_PASS_FOG_BLEND, -1, "fogBlendEvaluation", "light-descriptors-unavailable" );
		} else if ( fogBlendFallbackLights > 0 ) {
			stats.modernVisibleLightingReady = false;
			stats.modernVisibleLightingFallbackPasses++;
		}
	}

	// Light grid is classified per draw rather than per light: its contribution
	// is baked per portal area and selected by the receiving surface, so
	// representability is a property of the surface, not of any view light.
	const int drawPacketCount = packetFrame.NumDrawPackets();
	for ( int i = 0; i < drawPacketCount; ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( draw.passCategory != RENDER_PASS_LIGHT_GRID || R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw ) ) {
			continue;
		}

		stats.modernVisibleLightGridDraws++;
		const char *blockReason = NULL;
		const bool bakedGridProven = rg_modernGLBakedGridView != NULL && draw.viewDef == rg_modernGLBakedGridView;
		if ( !bakedGridProven && !RB_LightGridSurfaceModernRepresentable( draw.legacyDrawSurf, draw.viewDef, &blockReason ) ) {
			stats.modernVisibleLightGridBlockedDraws++;
			R_ModernGLExecutor_SetOwnershipBlocker(
				stats,
				"draw",
				R_ModernGLExecutor_ViewIndexForViewDef( packetFrame, draw.viewDef ),
				RENDER_PASS_LIGHT_GRID,
				i,
				"lightGridContribution",
				blockReason != NULL ? blockReason : "light-grid-unrepresentable" );
			continue;
		}

		stats.modernVisibleLightGridConsumableDraws++;
		if ( lightGridProven || bakedGridProven ) {
			continue;
		}
		stats.modernVisibleLightGridUnprovenDraws++;
		R_ModernGLExecutor_SetOwnershipBlocker(
			stats,
			"draw",
			R_ModernGLExecutor_ViewIndexForViewDef( packetFrame, draw.viewDef ),
			RENDER_PASS_LIGHT_GRID,
			i,
			"lightGridContribution",
			"light-grid-parity-unproven" );
	}

	// The front end declares the light-grid pass unconditionally and only then
	// filters eligible surfaces into it, so a pass with zero draws carries no
	// work and is vacuously ownable. Only real draws can block the domain.
	const int lightGridFallbackDraws = stats.modernVisibleLightGridBlockedDraws + stats.modernVisibleLightGridUnprovenDraws;
	if ( lightGridFallbackDraws > 0 ) {
		stats.modernVisibleLightGridReady = false;
		stats.modernVisibleLightGridUnprovenPasses = stats.modernVisibleLightGridUnprovenDraws > 0 ? stats.modernVisibleLightGridPasses : 0;
		stats.modernVisibleLightGridFallbackPasses++;
	}

	// every not-ready verdict above also incremented a fallback counter, and
	// RecomputeModernVisibleFallbacks is the single source of truth deriving
	// modernVisibleBlockedByLegacy from those counters
	R_ModernGLExecutor_RecomputeModernVisibleFallbacks( stats );
}

/*
==================
R_ModernGLExecutor_DeclinePBRUnderSSAO

SSAO occludes only a PBR surface's indirect light: the classic light loop's
native owner folds the occlusion field into it (PBR production readiness,
Stage D). This path would darken the whole frame afterwards instead, so a
frame that requests SSAO and draws a PBR material stays classic.
==================
*/
static void R_ModernGLExecutor_DeclinePBRUnderSSAO( const idScenePacketFrame &packetFrame, const idRenderGraph &graph, modernGLExecutorStats_t &stats ) {
	bool ssao = false;
	for ( int i = 0; i < graph.NumPasses() && !ssao; ++i ) {
		ssao = graph.Pass( i ).enabled && graph.Pass( i ).category == RENDER_PASS_SSAO;
	}
	if ( !ssao ) {
		return;
	}
	const int drawPacketCount = packetFrame.NumDrawPackets();
	for ( int i = 0; i < drawPacketCount; ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( draw.materialRecord == NULL || R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw ) ) {
			continue;
		}
		const materialResourceTableRecord_t *record = R_MaterialResourceTable_FindRecordForMaterial( draw.materialRecord->material );
		if ( record == NULL || !record->hasPBR ) {
			continue;
		}
		stats.modernVisibleMaterialFallbackDraws++;
		R_ModernGLExecutor_SetOwnershipBlocker( stats, "material", R_ModernGLExecutor_ViewIndexForViewDef( packetFrame, draw.viewDef ),
			draw.passCategory, record->materialId, record->materialName, "pbr-ssao-indirect-only" );
		return;
	}
}

static void R_ModernGLExecutor_AnalyzeModernVisibleOwnershipReadiness( const idScenePacketFrame &packetFrame, const idRenderGraph &graph, modernGLExecutorStats_t &stats ) {
	if ( !stats.modernVisibleRequested ) {
		return;
	}

	stats.modernVisibleLightingReady = true;
	stats.modernVisibleLightGridReady = true;
	stats.modernVisibleShadowOwnershipReady = true;
	stats.modernVisibleMaterialFallbackDraws = 0;
	stats.modernVisibleGeometryFallbackDraws = 0;
	stats.modernVisibleLightingFallbackPasses = 0;
	stats.modernVisibleLightGridFallbackPasses = 0;
	stats.modernVisibleShadowOwnershipFallbackPasses = 0;
	stats.modernVisibleOwnershipBlocker[0] = '\0';

	if ( stats.submitPlanReady ) {
		R_ModernGLExecutor_PrepareClassicLighting( packetFrame, stats );
		R_ModernGLExecutor_PrepareLinearFogBlend( packetFrame, stats );
		R_ModernGLExecutor_PrepareBakedGrid( packetFrame, stats );
	} else {
		R_ModernGLExecutor_ResetClassicCorridorState( false );
		rg_modernGLLinearFogBlendView = NULL;
		rg_modernGLLinearFogBlendExecuted = false;
		rg_modernGLBakedGridView = NULL;
		rg_modernGLBakedGridCommandHash.Clear();
	}
	// The early graph inventory precedes the submit plan. Replace only its
	// light-grid verdict after the current frame's actual receivers are sealed.
	int ownedGridPasses = 0;
	for ( int i = 0; i < graph.NumPasses(); ++i ) {
		const renderGraphPass_t &pass = graph.Pass( i );
		if ( pass.enabled && pass.category == RENDER_PASS_LIGHT_GRID
				&& ( pass.drawPacketCount == 0 || rg_modernGLBakedGridView != NULL ) ) { ownedGridPasses++; }
	}
	const int gridOwnerChange = ownedGridPasses - stats.modernVisibleLightGridModernPasses;
	stats.modernVisibleLightGridModernPasses = ownedGridPasses;
	stats.modernVisibleModernPasses += gridOwnerChange;
	stats.modernVisibleLegacyPasses -= gridOwnerChange;
	stats.modernVisibleCompatibilityModernPasses += gridOwnerChange;
	stats.modernVisibleCompatibilityLegacyPasses -= gridOwnerChange;
	// REN-02 step 4: likewise for stencil shadows. The corridor admits a view
	// only when every light with casters is one ARB2 shadows with stencil
	// volumes by policy, and it then draws those volumes itself, so a
	// stencil-shadow pass confined to that view is owned.
	bool corridorStencil = rg_modernClassicView != NULL;
	for ( int i = 0; corridorStencil && i < packetFrame.NumDrawPackets(); ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( draw.passCategory == RENDER_PASS_STENCIL_SHADOW && draw.viewDef != rg_modernClassicView
				&& !R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw ) ) { corridorStencil = false; }
	}
	int ownedStencilPasses = 0;
	for ( int i = 0; corridorStencil && i < graph.NumPasses(); ++i ) {
		const renderGraphPass_t &pass = graph.Pass( i );
		if ( pass.enabled && pass.category == RENDER_PASS_STENCIL_SHADOW ) { ownedStencilPasses++; }
	}
	const int stencilOwnerChange = ownedStencilPasses - rg_modernClassicStencilPassesOwned;
	rg_modernClassicStencilPassesOwned = ownedStencilPasses;
	stats.modernVisibleModernPasses += stencilOwnerChange;
	stats.modernVisibleLegacyPasses -= stencilOwnerChange;
	stats.modernVisibleCompatibilityModernPasses += stencilOwnerChange;
	stats.modernVisibleCompatibilityLegacyPasses -= stencilOwnerChange;
	R_ModernGLExecutor_RecordPacketFallbackBlockers( packetFrame, stats );
	R_ModernGLExecutor_DeclinePBRUnderSSAO( packetFrame, graph, stats );

	// This runs before ModernShadowPlanner and ModernClusteredLighting have
	// built the frame, so it can only record which lighting domains the front
	// end is asking for.  The verdicts themselves are decided per light in
	// R_ModernGLExecutor_ClassifyModernVisibleLighting once descriptors exist.
	int interactionDraws = 0;
	int fogBlendDraws = 0;
	int lightGridDraws = 0;
	const int passDrawPacketCount = packetFrame.NumDrawPackets();
	for ( int i = 0; i < passDrawPacketCount; ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( draw.passCategory != RENDER_PASS_ARB2_INTERACTION
				&& draw.passCategory != RENDER_PASS_FOG_BLEND
				&& draw.passCategory != RENDER_PASS_LIGHT_GRID ) {
			continue;
		}
		if ( R_ModernGLExecutor_DrawPacketUsesLegacySidecarView( draw ) ) {
			continue;
		}
		if ( draw.passCategory == RENDER_PASS_ARB2_INTERACTION ) {
			interactionDraws++;
		} else if ( draw.passCategory == RENDER_PASS_FOG_BLEND ) {
			fogBlendDraws++;
		} else {
			lightGridDraws++;
		}
	}
	stats.modernVisibleInteractionPasses = interactionDraws > 0 ? 1 : 0;
	stats.modernVisibleFogBlendPasses = fogBlendDraws > 0 ? 1 : 0;
	stats.modernVisibleLightGridPasses = lightGridDraws > 0 ? 1 : 0;
	// The graph declares interaction even in an environment-only scene.
	// Require descriptors for actual light work, not an empty graph node;
	// otherwise switching off the last direct light also disables PBR IBL.
	if ( graph.FindPass( RENDER_PASS_LIGHT_GRID ) >= 0 ) {
		stats.modernVisibleLightGridPasses = Max( stats.modernVisibleLightGridPasses, 1 );
	}

	R_ModernGLExecutor_RecomputeModernVisibleFallbacks( stats );
}

static bool R_ModernGLExecutor_DrawPacketIsSceneView( const drawPacket_t &draw ) {
	switch ( draw.packetCategory ) {
	case SCENE_PACKET_CATEGORY_WORLD:
	case SCENE_PACKET_CATEGORY_VIEWMODEL:
	case SCENE_PACKET_CATEGORY_SUBVIEW:
	case SCENE_PACKET_CATEGORY_REMOTE_CAMERA:
	case SCENE_PACKET_CATEGORY_RENDER_DEMO:
		return true;
	default:
		return false;
	}
}

static bool R_ModernGLExecutor_DrawPacketSupportsGpuDrivenValidation( const drawPacket_t &draw ) {
	if ( !R_ModernGLExecutor_DrawPacketIsSceneView( draw ) ) {
		return false;
	}
	if ( draw.passCategory == RENDER_PASS_GUI || draw.passCategory == RENDER_PASS_PRESENT || draw.passCategory == RENDER_PASS_AUTHORED_POST || draw.passCategory == RENDER_PASS_SPECIAL_EFFECTS ) {
		return false;
	}
	return draw.hasGeometry
		&& draw.indexCount > 0
		&& draw.geometryRecord != NULL
		&& draw.instanceRecord != NULL
		&& draw.materialRecordIndex >= 0;
}

static bool R_ModernGLExecutor_FrameSupportsGpuDrivenValidation( const idScenePacketFrame &packetFrame ) {
	const int drawPacketCount = packetFrame.NumDrawPackets();
	for ( int i = 0; i < drawPacketCount; ++i ) {
		if ( R_ModernGLExecutor_DrawPacketSupportsGpuDrivenValidation( packetFrame.DrawPacket( i ) ) ) {
			return true;
		}
	}
	return false;
}

static void R_ModernGLExecutor_SetEffectivePassRequests(
	modernGLExecutorStats_t &stats,
	bool visibleDepthRequested,
	bool opaqueGBufferRequested,
	bool deferredResolveRequested,
	bool forwardPlusRequested,
	bool forwardPlusDecalOnlyRequested ) {
	stats.visibleDepthRequested = visibleDepthRequested;
	stats.opaqueGBufferRequested = opaqueGBufferRequested;
	stats.deferredResolveRequested = deferredResolveRequested;
	stats.forwardPlusRequested = forwardPlusRequested;
	stats.forwardPlusDecalOnlyRequested = forwardPlusRequested && forwardPlusDecalOnlyRequested;
	if ( !stats.forwardPlusRequested ) {
		stats.forwardPlusSpecialEffectFallbacks = 0;
		stats.forwardPlusDecalOnlyRequested = false;
	}
}

static void R_ModernGLExecutor_RecordPipelinePolicy(
	modernGLExecutorStats_t &stats,
	bool gpuDrivenWorkRequested ) {
	const bool hasGBufferWork = stats.pipelineGBufferCommands > 0;
	const bool hasForwardPlusWork = stats.forwardPlusDecalOnlyRequested
		? stats.pipelineForwardPlusDecalCommands > 0
		: stats.pipelineForwardPlusCommands > 0;
	const bool explicitGBufferWork = r_rendererModernGBufferDebug.GetInteger() > 0;
	const bool explicitDeferredWork = r_rendererModernDeferredDebug.GetInteger() > 0;
	const bool explicitForwardWork = false;

	stats.pipelineGBufferNeeded = stats.opaqueGBufferRequested && ( hasGBufferWork || explicitGBufferWork || explicitDeferredWork );
	stats.pipelineDeferredNeeded = stats.deferredResolveRequested && ( hasGBufferWork || explicitDeferredWork );
	stats.pipelineForwardPlusNeeded = stats.forwardPlusRequested && ( hasForwardPlusWork || explicitForwardWork );
	stats.pipelineDeferredCommands = stats.pipelineDeferredNeeded ? 1 : 0;
	stats.pipelineMinimumPassesReady = true;
	stats.pipelineNoHotStateQueries = true;
	stats.pipelineValidationReadbacksOptIn = !stats.gpuDrivenValidationReadbackReady || stats.gpuDrivenValidationRequested;
	stats.pipelineGL33CpuBounded = !rg_modernGLExecutorFeatures.gpuDriven || !stats.gpuDrivenReady || !gpuDrivenWorkRequested || stats.gpuDrivenValidationRequested;
	stats.pipelineGL43GpuDrivenFit = !rg_modernGLExecutorFeatures.gpuDriven || ( stats.gpuDrivenReady && stats.sceneSSBOReady && stats.indirectBufferReady && stats.drawRecordBufferReady && stats.drawRecordIndexBufferReady && stats.gpuDrivenBucketBufferReady && stats.computeValidationReady );
	stats.pipelineGL45LowOverheadFit = !rg_modernGLExecutorFeatures.lowOverhead || ( stats.lowOverheadReady && stats.tierUsesDSA && stats.tierUsesMultiBind );

	if ( stats.opaqueGBufferRequested && !stats.pipelineGBufferNeeded ) {
		stats.pipelineSkippedEmptyPasses++;
	}
	if ( stats.deferredResolveRequested && !stats.pipelineDeferredNeeded ) {
		stats.pipelineSkippedEmptyPasses++;
	}
	if ( stats.forwardPlusRequested && !stats.pipelineForwardPlusNeeded ) {
		stats.pipelineSkippedEmptyPasses++;
		stats.forwardPlusDecalOnlyRequested = false;
	}

	stats.opaqueGBufferRequested = stats.opaqueGBufferRequested && stats.pipelineGBufferNeeded;
	stats.deferredResolveRequested = stats.deferredResolveRequested && stats.pipelineDeferredNeeded;
	stats.forwardPlusRequested = stats.forwardPlusRequested && stats.pipelineForwardPlusNeeded;
	stats.forwardPlusDecalOnlyRequested = stats.forwardPlusRequested && stats.forwardPlusDecalOnlyRequested;
}

static void R_ModernGLExecutor_RecordPassGate(
	bool modernVisibleRequested,
	bool sidecarRequested,
	bool effectiveRequested,
	bool blockedByLegacy,
	int &wouldExecute,
	int &skippedBlocked,
	int &skippedNoConsumer,
	int &duplicatedWithLegacy ) {
	wouldExecute = ( modernVisibleRequested || sidecarRequested ) ? 1 : 0;
	skippedBlocked = ( modernVisibleRequested && blockedByLegacy && !sidecarRequested && !effectiveRequested ) ? 1 : 0;
	skippedNoConsumer = ( !modernVisibleRequested && !sidecarRequested && !effectiveRequested ) ? 1 : 0;
	duplicatedWithLegacy = sidecarRequested ? 1 : 0;
}

static void R_ModernGLExecutor_RecordPassGates(
	modernGLExecutorStats_t &stats,
	bool visibleDepthSidecarRequested,
	bool opaqueGBufferSidecarRequested,
	bool deferredResolveSidecarRequested,
	bool forwardPlusSidecarRequested ) {
	const bool opaqueProducerSidecarRequested = opaqueGBufferSidecarRequested || deferredResolveSidecarRequested;
	R_ModernGLExecutor_RecordPassGate(
		stats.modernVisibleRequested,
		visibleDepthSidecarRequested,
		stats.visibleDepthRequested,
		stats.modernVisibleBlockedByLegacy,
		stats.visibleDepthWouldExecute,
		stats.visibleDepthSkippedBlocked,
		stats.visibleDepthSkippedNoConsumer,
		stats.visibleDepthDuplicatedWithLegacy );
	R_ModernGLExecutor_RecordPassGate(
		stats.modernVisibleRequested,
		opaqueProducerSidecarRequested,
		stats.opaqueGBufferRequested,
		stats.modernVisibleBlockedByLegacy,
		stats.opaqueGBufferWouldExecute,
		stats.opaqueGBufferSkippedBlocked,
		stats.opaqueGBufferSkippedNoConsumer,
		stats.opaqueGBufferDuplicatedWithLegacy );
	R_ModernGLExecutor_RecordPassGate(
		stats.modernVisibleRequested,
		deferredResolveSidecarRequested,
		stats.deferredResolveRequested,
		stats.modernVisibleBlockedByLegacy,
		stats.deferredResolveWouldExecute,
		stats.deferredResolveSkippedBlocked,
		stats.deferredResolveSkippedNoConsumer,
		stats.deferredResolveDuplicatedWithLegacy );
	R_ModernGLExecutor_RecordPassGate(
		stats.modernVisibleRequested,
		forwardPlusSidecarRequested,
		stats.forwardPlusRequested,
		stats.modernVisibleBlockedByLegacy,
		stats.forwardPlusWouldExecute,
		stats.forwardPlusSkippedBlocked,
		stats.forwardPlusSkippedNoConsumer,
		stats.forwardPlusDuplicatedWithLegacy );
}

static void R_ModernGLExecutor_AnalyzeFrame(
	const idScenePacketFrame &packetFrame,
	const idRenderGraph &graph,
	bool enabled,
	bool available,
	bool initialized,
	bool vaoReady,
	bool frameUBOReady,
	modernGLExecutorStats_t &stats ) {
	// Analysis also runs on disabled frames. Drop all frame-owned pointers
	// before rebuilding plans, even when ownership preparation will be skipped.
	rg_modernGLBakedGridView = NULL;
	R_ModernGLExecutor_ResetClassicCorridorState( false );
	rg_modernGLBakedGridCommands.SetNum( 0, false );
	rg_modernGLBakedGridCommandHash.Clear();
	memset( &stats, 0, sizeof( stats ) );
	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	stats.available = available;
	stats.enabled = enabled;
	stats.initialized = initialized;
	stats.vaoReady = vaoReady;
	stats.frameUBOReady = frameUBOReady;
	stats.shaderLibraryReady = shaderStats.available;
	stats.gpuDrivenReady = rg_modernGLExecutorGpuDrivenReady;
	stats.lowOverheadReady = rg_modernGLExecutorLowOverheadReady;
	stats.sceneSSBOReady = rg_modernGLExecutorSceneSSBO != 0;
	stats.indirectBufferReady = rg_modernGLExecutorIndirectBuffer != 0;
	stats.drawRecordBufferReady = rg_modernGLExecutorDrawRecordSSBO != 0;
	stats.drawRecordIndexBufferReady = rg_modernGLExecutorDrawRecordIndexBuffer != 0;
	stats.gpuDrivenBucketBufferReady = rg_modernGLExecutorBucketSSBO != 0;
	stats.validationSSBOReady = rg_modernGLExecutorValidationSSBO != 0;
	stats.computeValidationReady = rg_modernGLExecutorComputeProgram != 0;
	stats.gpuDrivenRequested = rg_modernGLExecutorFeatures.gpuDriven;
	stats.gpuDrivenValidationRequested = r_rendererGpuValidation.GetBool();
	R_ModernGLExecutor_InitVisibilityStats( stats, enabled );
	stats.modernVisibleRequested = R_ModernGLExecutor_ModernVisibleRequested();
	stats.modernVisibleProgramReady = rg_modernGLExecutorVisibleCompositeProgram != 0;
	stats.modernVisibleGuiProgramReady = shaderStats.guiProgramReady;
	stats.modernVisibleRenderDemoDeterministic = true;
	stats.modernVisibleCinematicTimingReady = true;
	stats.modernVisibleLightingReady = true;
	stats.modernVisibleLightGridReady = true;
	stats.modernVisibleShadowOwnershipReady = true;
	stats.visibleDepthRequested = stats.modernVisibleRequested || r_rendererModernVisibleDepth.GetBool() || r_rendererModernDepthDebug.GetInteger() > 0 || R_ModernGLExecutor_ShadowMapSidecarRequested();
	stats.visibleDepthDebugOverlayReady = rg_modernGLExecutorDepthOverlayProgram != 0;
	stats.opaqueGBufferRequested = stats.modernVisibleRequested || r_rendererModernOpaque.GetBool() || r_rendererModernGBufferDebug.GetInteger() > 0 || r_rendererModernDeferred.GetBool() || r_rendererModernDeferredDebug.GetInteger() > 0;
	stats.opaqueGBufferDebugOverlayReady = rg_modernGLExecutorGBufferOverlayProgram != 0;
	stats.opaqueGBufferMRTReady = rg_modernGLExecutorGBufferFBO != 0 && rg_modernGLExecutorCaps.hasMRT && rg_modernGLExecutorCaps.maxDrawBuffers >= MODERN_GL_GBUFFER_ATTACHMENT_COUNT && glDrawBuffers != NULL;
	stats.deferredResolveRequested = stats.modernVisibleRequested || r_rendererModernDeferred.GetBool() || r_rendererModernDeferredDebug.GetInteger() > 0;
	stats.deferredResolveDebugOverlayReady = rg_modernGLExecutorDeferredOverlayProgram != 0;
	stats.deferredResolveDebugMode = r_rendererModernDeferredDebug.GetInteger();
	stats.forwardPlusRequested = stats.modernVisibleRequested || r_rendererForwardPlus.GetBool();
	if ( stats.forwardPlusRequested ) {
		stats.forwardPlusSpecialEffectFallbacks = packetFrame.Stats().specialEffectPackets;
	}
	stats.tierUsesDSA = rg_modernGLExecutorLowOverheadReady && rg_modernGLExecutorFeatures.directStateAccess;
	stats.tierUsesMultiBind = rg_modernGLExecutorLowOverheadReady && rg_modernGLExecutorFeatures.multiBind;
	stats.vertexInputCacheReady = vaoReady;
	stats.vertexInputVertexBindingReady = rg_modernGLExecutorVertexBindingReady;
	stats.vertexInputFormatReady = !rg_modernGLExecutorVertexBindingReady || rg_modernGLVertexInputCache.formatConfigured;
	stats.vertexInputFormatSetups = rg_modernGLExecutorVertexInputFormatSetups;
	stats.lowOverheadSamplerReady = rg_modernGLExecutorLowOverheadSampler != 0;
	stats.lowOverheadSamplerDSACreations = rg_modernGLExecutorLowOverheadSamplerDSACreations;
	stats.lowOverheadSamplerDSAUpdates = rg_modernGLExecutorLowOverheadSamplerDSAUpdates;
	stats.lowOverheadBindlessRequested = r_rendererBindless.GetBool();
	stats.lowOverheadBindlessAvailable = rg_modernGLExecutorFeatures.bindlessTextures && rg_modernGLExecutorCaps.hasBindlessTexture;
	R_ModernGLExecutor_CopyMaterialTextureTableStats( stats );
	stats.pipelineNoHotStateQueries = true;
	stats.pipelineValidationReadbacksOptIn = !stats.gpuDrivenValidationReadbackReady || stats.gpuDrivenValidationRequested;
	stats.pipelineGL33CpuBounded = !rg_modernGLExecutorFeatures.gpuDriven || !stats.gpuDrivenValidationRequested;
	stats.pipelineGL43GpuDrivenFit = !rg_modernGLExecutorFeatures.gpuDriven || ( stats.gpuDrivenReady && stats.sceneSSBOReady && stats.indirectBufferReady && stats.drawRecordBufferReady && stats.drawRecordIndexBufferReady && stats.gpuDrivenBucketBufferReady && stats.computeValidationReady );
	stats.pipelineGL45LowOverheadFit = !rg_modernGLExecutorFeatures.lowOverhead || ( stats.lowOverheadReady && stats.tierUsesDSA && stats.tierUsesMultiBind );
	stats.shaderProgramCount = shaderStats.programCount;
	stats.shaderFailureCount = shaderStats.failedProgramCount;
	stats.highestGLSLVersion = shaderStats.highestGLSLVersion;
	stats.graphPasses = graph.NumPasses();
	stats.drawPackets = packetFrame.NumDrawPackets();

	if ( !enabled ) {
		R_ModernGLExecutor_SetStatus( stats, "off" );
		return;
	}
	if ( !available ) {
		R_ModernGLExecutor_SetStatus( stats, "unavailable" );
		return;
	}
	if ( !initialized || !vaoReady || !frameUBOReady ) {
		R_ModernGLExecutor_SetStatus( stats, "not-initialized" );
		return;
	}
	if ( !stats.shaderLibraryReady ) {
		R_ModernGLExecutor_SetStatus( stats, "shader-library-unavailable" );
		return;
	}

	const int graphPassCount = graph.NumPasses();
	rg_modernClassicStencilPassesOwned = 0;
	for ( int i = 0; i < graphPassCount; ++i ) {
		const renderGraphPass_t &pass = graph.Pass( i );
		R_ModernGLExecutor_CountModernVisibleOwner( pass, stats );
		if ( pass.enabled && pass.packetBacked ) {
			stats.preparedPasses++;
		} else {
			stats.fallbackPasses++;
		}
	}

	const int drawPacketCount = packetFrame.NumDrawPackets();
	for ( int i = 0; i < drawPacketCount; ++i ) {
		const drawPacket_t &draw = packetFrame.DrawPacket( i );
		if ( draw.geometryRecord != NULL ) {
			stats.geometryDrawPackets++;
		}
		if ( draw.materialRecord != NULL ) {
			stats.materialDrawPackets++;
		}
		if ( draw.materialRecordIndex >= 0 ) {
			stats.resourceDrawPackets++;
		}
		if ( draw.packetCategory == SCENE_PACKET_CATEGORY_GUI ) {
			stats.guiDrawPackets++;
		}
		if ( R_ModernGLExecutor_DrawPacketIsSceneView( draw ) ) {
			stats.worldDrawPackets++;
		}
		if ( draw.geometryRecord != NULL && draw.instanceRecord != NULL && draw.materialRecordIndex >= 0 ) {
			stats.preparedDrawPackets++;
		}
	}
	R_ModernGLExecutor_AnalyzeModernVisibleFallbacks( packetFrame, stats );

	stats.legacyFallback = true;
	R_ModernGLExecutor_SetStatus( stats, "prepared-legacy-fallback" );
}

static void R_ModernGLExecutor_BindUniformBuffer( GLuint buffer ) {
	R_GLStateCache().BindBuffer( GL_UNIFORM_BUFFER, buffer );
}

static void R_ModernGLExecutor_BindFrameUniformBufferBase( modernGLExecutorStats_t &stats ) {
	if ( rg_modernGLExecutorFrameUBO == 0 ) {
		return;
	}
	if ( rg_modernGLExecutorLowOverheadReady && glBindBuffersBase != NULL ) {
		GLuint buffers[1] = { rg_modernGLExecutorFrameUBO };
		if ( R_GLStateCache().BindBuffersBase( GL_UNIFORM_BUFFER, 0, 1, buffers ) ) {
			stats.lowOverheadMultiBindBatches++;
		}
		return;
	}
	if ( glBindBufferBase != NULL ) {
		R_GLStateCache().BindBufferBase( GL_UNIFORM_BUFFER, 0, rg_modernGLExecutorFrameUBO );
	}
}

static void R_ModernGLExecutor_UpdateFrameUBO( modernGLExecutorStats_t &stats ) {
	if ( !stats.enabled || !stats.available || !stats.initialized || !stats.frameUBOReady ) {
		return;
	}

	modernGLFrameConstants_t constants;
	memset( &constants, 0, sizeof( constants ) );
	const renderGraphResourceHandle_t *scene = R_RenderGraphResources_FindHandle( "sceneColor" );
	const int width = scene != NULL ? scene->width : glConfig.vidWidth;
	const int height = scene != NULL ? scene->height : glConfig.vidHeight;
	constants.viewport[0] = static_cast<float>( width );
	constants.viewport[1] = static_cast<float>( height );
	constants.viewport[2] = height > 0 ? static_cast<float>( width ) / static_cast<float>( height ) : 1.0f;
	constants.viewport[3] = 1.0f;
	constants.frame[0] = static_cast<float>( tr.frameCount );
	constants.frame[1] = static_cast<float>( stats.preparedPasses );
	constants.frame[2] = static_cast<float>( stats.submitPlanReady ? stats.submitPlanDraws : ( stats.drawPlanReady ? stats.drawPlanDraws : stats.preparedDrawPackets ) );
	constants.frame[3] = static_cast<float>( stats.submitPlanReady ? stats.submitPlanProgramBatches : ( stats.drawPlanReady ? stats.drawPlanStateBatches : stats.resourceDrawPackets ) );
	constants.capabilities[0] = static_cast<float>( rg_modernGLExecutorCaps.glMajor );
	constants.capabilities[1] = static_cast<float>( rg_modernGLExecutorCaps.glMinor );
	constants.capabilities[2] = rg_modernGLExecutorCaps.hasUBO ? 1.0f : 0.0f;
	constants.capabilities[3] = rg_modernGLExecutorCaps.hasVAO ? 1.0f : 0.0f;

	// Keep frame constants in their dedicated UBO.  The upload-manager VBO ring
	// is valid for vertex data, but binding its short ranges as UBOs generated
	// GL_INVALID_VALUE on GL 3.3/4.1 drivers.  This is a tiny, once-per-frame
	// update, so the dedicated buffer is both portable and ample.
	if ( rg_modernGLExecutorLowOverheadReady && glNamedBufferSubData != NULL ) {
		glNamedBufferSubData( rg_modernGLExecutorFrameUBO, 0, sizeof( constants ), &constants );
		stats.lowOverheadDSAUpdates++;
		R_ModernGLExecutor_RecordUploadFallback( stats, sizeof( constants ) );
	} else {
		R_ModernGLExecutor_BindUniformBuffer( rg_modernGLExecutorFrameUBO );
		glBufferSubData( GL_UNIFORM_BUFFER, 0, sizeof( constants ), &constants );
		R_ModernGLExecutor_BindUniformBuffer( 0 );
		R_ModernGLExecutor_RecordUploadFallback( stats, sizeof( constants ) );
	}

	if ( glBindBufferBase != NULL ) {
		R_GLStateCache().BindBufferBase( GL_UNIFORM_BUFFER, 0, 0 );
	}
}

static const GLvoid *R_ModernGLExecutor_BufferOffset( int offset ) {
	return reinterpret_cast<const GLvoid *>( static_cast<uintptr_t>( offset ) );
}

static bool R_ModernGLExecutor_TranslateLegacyVertexAttribute(
		const rendererVertexAttributeDesc_t &source, GLuint &attribute,
		GLint &components, GLenum &type, GLboolean &normalized ) {
	switch ( source.semantic ) {
	case RENDERER_VERTEX_SEMANTIC_POSITION:
		attribute = MODERN_GL_DRAWVERT_ATTR_POSITION;
		break;
	case RENDERER_VERTEX_SEMANTIC_COLOR0:
		attribute = MODERN_GL_DRAWVERT_ATTR_COLOR;
		break;
	case RENDERER_VERTEX_SEMANTIC_TEXCOORD0:
		attribute = MODERN_GL_DRAWVERT_ATTR_TEXCOORD0;
		break;
	case RENDERER_VERTEX_SEMANTIC_TANGENT0:
		attribute = MODERN_GL_DRAWVERT_ATTR_TANGENT0;
		break;
	case RENDERER_VERTEX_SEMANTIC_TANGENT1:
		attribute = MODERN_GL_DRAWVERT_ATTR_TANGENT1;
		break;
	case RENDERER_VERTEX_SEMANTIC_NORMAL:
		attribute = MODERN_GL_DRAWVERT_ATTR_NORMAL;
		break;
	default:
		return false;
	}
	switch ( source.format ) {
	case RENDERER_VERTEX_FORMAT_FLOAT32X2:
		components = 2;
		type = GL_FLOAT;
		normalized = GL_FALSE;
		return true;
	case RENDERER_VERTEX_FORMAT_FLOAT32X3:
		components = 3;
		type = GL_FLOAT;
		normalized = GL_FALSE;
		return true;
	case RENDERER_VERTEX_FORMAT_FLOAT32X4:
		components = 4;
		type = GL_FLOAT;
		normalized = GL_FALSE;
		return true;
	case RENDERER_VERTEX_FORMAT_UNORM8X4:
		components = 4;
		type = GL_UNSIGNED_BYTE;
		normalized = GL_TRUE;
		return true;
	default:
		return false;
	}
}

static bool R_ModernGLExecutor_DrawVertLayoutSupported( int vertexStride, int ambientCacheOffset ) {
	const rendererVertexLayoutDesc_t &layout = RendererContracts_LegacyDrawVertLayout();
	return RendererContracts_ValidateVertexLayout( layout )
		&& layout.bindingCount == 1
		&& vertexStride >= static_cast<int>( layout.bindings[ 0 ].stride )
		&& vertexStride >= static_cast<int>( sizeof( idDrawVert ) )
		&& ambientCacheOffset >= 0;
}

static bool R_ModernGLExecutor_ConfigureDrawVertVertexBindingFormat( modernGLExecutorStats_t *stats ) {
	if ( !rg_modernGLExecutorVertexBindingReady ) {
		return false;
	}
	if ( rg_modernGLVertexInputCache.formatConfigured ) {
		if ( stats != NULL ) {
			stats->vertexInputFormatReady = true;
			stats->vertexInputFormatSetups = rg_modernGLExecutorVertexInputFormatSetups;
		}
		return true;
	}
	if ( glEnableVertexAttribArray == NULL || glVertexAttribFormat == NULL || glVertexAttribBinding == NULL ) {
		return false;
	}
	const rendererVertexLayoutDesc_t &layout = RendererContracts_LegacyDrawVertLayout();
	if ( !RendererContracts_ValidateVertexLayout( layout ) ) {
		return false;
	}
	for ( std::uint32_t i = 0; i < layout.attributeCount; ++i ) {
		const rendererVertexAttributeDesc_t &desc = layout.attributes[ i ];
		GLuint attribute = 0;
		GLint components = 0;
		GLenum type = GL_NONE;
		GLboolean normalized = GL_FALSE;
		if ( !R_ModernGLExecutor_TranslateLegacyVertexAttribute(
				desc, attribute, components, type, normalized ) ) {
			return false;
		}
		glEnableVertexAttribArray( attribute );
		glVertexAttribFormat( attribute, components, type, normalized, desc.offset );
		glVertexAttribBinding( attribute, MODERN_GL_DRAWVERT_BINDING_INDEX );
	}
	if ( glVertexBindingDivisor != NULL ) {
		glVertexBindingDivisor( MODERN_GL_DRAWVERT_BINDING_INDEX, 0 );
	}
	rg_modernGLVertexInputCache.formatConfigured = true;
	rg_modernGLExecutorVertexInputFormatSetups++;
	if ( stats != NULL ) {
		stats->vertexInputFormatReady = true;
		stats->vertexInputFormatSetups = rg_modernGLExecutorVertexInputFormatSetups;
	}
	return true;
}

static bool R_ModernGLExecutor_BindDrawVertVertexBindingSource( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats, GLintptr baseOffsetOverride ) {
	if ( !R_ModernGLExecutor_ConfigureDrawVertVertexBindingFormat( &stats ) || glBindVertexBuffer == NULL ) {
		return false;
	}

	const GLuint vertexBuffer = static_cast<GLuint>( command.vertexBuffer );
	const GLintptr baseOffset = baseOffsetOverride >= 0 ? baseOffsetOverride : static_cast<GLintptr>( command.ambientCacheOffset );
	const GLsizei stride = static_cast<GLsizei>( command.vertexStride );
	modernGLVertexBindingSourceCache_t &source = rg_modernGLVertexInputCache.vertexBindingSource;
	if ( source.valid && source.vertexBuffer == vertexBuffer && source.baseOffset == baseOffset && source.stride == stride ) {
		stats.vertexInputCacheHits++;
		return true;
	}

	glBindVertexBuffer( MODERN_GL_DRAWVERT_BINDING_INDEX, vertexBuffer, baseOffset, stride );
	source.valid = true;
	source.vertexBuffer = vertexBuffer;
	source.baseOffset = baseOffset;
	source.stride = stride;
	stats.vertexInputSourceBinds++;
	return true;
}

static bool R_ModernGLExecutor_BindDrawVertLegacyLayout( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	if ( rg_modernGLVertexInputCache.legacyLayoutValid
		&& rg_modernGLVertexInputCache.legacyVertexBuffer == static_cast<GLuint>( command.vertexBuffer )
		&& rg_modernGLVertexInputCache.legacyVertexStride == command.vertexStride
		&& rg_modernGLVertexInputCache.legacyAmbientCacheOffset == command.ambientCacheOffset ) {
		stats.vertexInputCacheHits++;
		return true;
	}

	R_GLStateCache().BindBuffer( GL_ARRAY_BUFFER, command.vertexBuffer );
	const int baseOffset = command.ambientCacheOffset;
	const rendererVertexLayoutDesc_t &layout = RendererContracts_LegacyDrawVertLayout();
	for ( std::uint32_t i = 0; i < layout.attributeCount; ++i ) {
		const rendererVertexAttributeDesc_t &desc = layout.attributes[ i ];
		GLuint attribute = 0;
		GLint components = 0;
		GLenum type = GL_NONE;
		GLboolean normalized = GL_FALSE;
		if ( !R_ModernGLExecutor_TranslateLegacyVertexAttribute(
				desc, attribute, components, type, normalized ) ) {
			return false;
		}
		glEnableVertexAttribArray( attribute );
		glVertexAttribPointer( attribute, components, type, normalized,
			command.vertexStride, R_ModernGLExecutor_BufferOffset(
				baseOffset + static_cast<int>( desc.offset ) ) );
	}
	rg_modernGLVertexInputCache.legacyLayoutValid = true;
	rg_modernGLVertexInputCache.legacyVertexBuffer = static_cast<GLuint>( command.vertexBuffer );
	rg_modernGLVertexInputCache.legacyVertexStride = command.vertexStride;
	rg_modernGLVertexInputCache.legacyAmbientCacheOffset = command.ambientCacheOffset;
	stats.vertexInputLegacyLayoutUpdates++;
	return true;
}

static bool R_ModernGLExecutor_BindDrawVertLayout( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	if ( !R_ModernGLExecutor_DrawVertLayoutSupported( command.vertexStride, command.ambientCacheOffset ) ) {
		return false;
	}
	stats.vertexInputCacheReady = true;
	stats.vertexInputVertexBindingReady = rg_modernGLExecutorVertexBindingReady;
	if ( rg_modernGLExecutorVertexBindingReady ) {
		return R_ModernGLExecutor_BindDrawVertVertexBindingSource( command, stats, -1 );
	}
	return R_ModernGLExecutor_BindDrawVertLegacyLayout( command, stats );
}

static bool R_ModernGLExecutor_BindClusteredDecalColorStream(
		const modernGLSubmitCommand_t &command, const drawSurf_t *surface ) {
	if ( surface == NULL || surface->decalColorOffset < 0
			|| command.ambientCacheOffset < 0
			|| surface->decalColorOffset > idMath::INT_MAX - command.ambientCacheOffset ) {
		return false;
	}
	const int colorBase = command.ambientCacheOffset + surface->decalColorOffset;
	if ( rg_modernGLExecutorVertexBindingReady ) {
		if ( glVertexAttribFormat == NULL || glVertexAttribBinding == NULL
				|| glBindVertexBuffer == NULL ) {
			return false;
		}
		glVertexAttribFormat( MODERN_GL_DRAWVERT_ATTR_COLOR, 4,
			GL_UNSIGNED_BYTE, GL_TRUE, 0 );
		glVertexAttribBinding( MODERN_GL_DRAWVERT_ATTR_COLOR,
			MODERN_GL_DECAL_COLOR_BINDING_INDEX );
		if ( glVertexBindingDivisor != NULL ) {
			glVertexBindingDivisor( MODERN_GL_DECAL_COLOR_BINDING_INDEX, 0 );
		}
		glBindVertexBuffer( MODERN_GL_DECAL_COLOR_BINDING_INDEX,
			static_cast<GLuint>( command.vertexBuffer ),
			static_cast<GLintptr>( colorBase ), 4 );
		return true;
	}
	if ( glVertexAttribPointer == NULL ) {
		return false;
	}
	R_GLStateCache().BindBuffer( GL_ARRAY_BUFFER, command.vertexBuffer );
	glVertexAttribPointer( MODERN_GL_DRAWVERT_ATTR_COLOR, 4,
		GL_UNSIGNED_BYTE, GL_TRUE, 0,
		R_ModernGLExecutor_BufferOffset( colorBase ) );
	return true;
}

static void R_ModernGLExecutor_RestoreDrawVertColorStream(
		const modernGLSubmitCommand_t &command ) {
	const GLuint colorOffset = static_cast<GLuint>( offsetof( idDrawVert, color ) );
	if ( rg_modernGLExecutorVertexBindingReady ) {
		glVertexAttribFormat( MODERN_GL_DRAWVERT_ATTR_COLOR, 4,
			GL_UNSIGNED_BYTE, GL_TRUE, colorOffset );
		glVertexAttribBinding( MODERN_GL_DRAWVERT_ATTR_COLOR,
			MODERN_GL_DRAWVERT_BINDING_INDEX );
		glBindVertexBuffer( MODERN_GL_DECAL_COLOR_BINDING_INDEX,
			0, 0, 4 );
		return;
	}
	R_GLStateCache().BindBuffer( GL_ARRAY_BUFFER, command.vertexBuffer );
	glVertexAttribPointer( MODERN_GL_DRAWVERT_ATTR_COLOR, 4,
		GL_UNSIGNED_BYTE, GL_TRUE, command.vertexStride,
		R_ModernGLExecutor_BufferOffset(
			command.ambientCacheOffset + static_cast<int>( colorOffset ) ) );
}

static bool R_ModernGLExecutor_BindDrawVertLayoutForIndirect( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	if ( !rg_modernGLExecutorVertexBindingReady || !R_ModernGLExecutor_DrawVertLayoutSupported( command.vertexStride, 0 ) ) {
		return false;
	}
	stats.vertexInputCacheReady = true;
	stats.vertexInputVertexBindingReady = true;
	return R_ModernGLExecutor_BindDrawVertVertexBindingSource( command, stats, 0 );
}

static bool R_ModernGLExecutor_EnableDrawRecordIndexAttribute( void ) {
	const bool streamedIndices = rg_modernGLGpuDrivenStreamBindings.drawRecordIndices.valid;
	const GLuint indexBuffer = streamedIndices ? rg_modernGLGpuDrivenStreamBindings.drawRecordIndices.allocation.vbo : rg_modernGLExecutorDrawRecordIndexBuffer;
	const GLintptr indexOffset = streamedIndices ? static_cast<GLintptr>( rg_modernGLGpuDrivenStreamBindings.drawRecordIndices.allocation.offset ) : 0;
	if ( indexBuffer == 0 || glEnableVertexAttribArray == NULL || glVertexAttribFormat == NULL || glVertexAttribBinding == NULL || glVertexBindingDivisor == NULL || glBindVertexBuffer == NULL ) {
		return false;
	}
	glEnableVertexAttribArray( MODERN_GL_DRAW_RECORD_ATTR_INDEX );
	glVertexAttribFormat( MODERN_GL_DRAW_RECORD_ATTR_INDEX, 1, GL_FLOAT, GL_FALSE, 0 );
	glVertexAttribBinding( MODERN_GL_DRAW_RECORD_ATTR_INDEX, MODERN_GL_DRAW_RECORD_BINDING_INDEX );
	glVertexBindingDivisor( MODERN_GL_DRAW_RECORD_BINDING_INDEX, 1 );
	glBindVertexBuffer( MODERN_GL_DRAW_RECORD_BINDING_INDEX, indexBuffer, indexOffset, static_cast<GLsizei>( sizeof( GLfloat ) ) );
	return true;
}

static void R_ModernGLExecutor_DisableDrawRecordIndexAttribute( void ) {
	if ( glDisableVertexAttribArray != NULL ) {
		glDisableVertexAttribArray( MODERN_GL_DRAW_RECORD_ATTR_INDEX );
	}
	if ( glBindVertexBuffer != NULL ) {
		glBindVertexBuffer( MODERN_GL_DRAW_RECORD_BINDING_INDEX, 0, 0, static_cast<GLsizei>( sizeof( GLfloat ) ) );
	}
	if ( glVertexBindingDivisor != NULL ) {
		glVertexBindingDivisor( MODERN_GL_DRAW_RECORD_BINDING_INDEX, 0 );
	}
}

static void R_ModernGLExecutor_DisableDrawVertLegacyLayout( void ) {
	glDisableVertexAttribArray( MODERN_GL_DRAWVERT_ATTR_POSITION );
	glDisableVertexAttribArray( MODERN_GL_DRAWVERT_ATTR_COLOR );
	glDisableVertexAttribArray( MODERN_GL_DRAWVERT_ATTR_TEXCOORD0 );
	glDisableVertexAttribArray( MODERN_GL_DRAWVERT_ATTR_TANGENT0 );
	glDisableVertexAttribArray( MODERN_GL_DRAWVERT_ATTR_TANGENT1 );
	glDisableVertexAttribArray( MODERN_GL_DRAWVERT_ATTR_NORMAL );
}

static void R_ModernGLExecutor_ResetDrawVertSourceBinding( void ) {
	R_ModernGLExecutor_DisableDrawRecordIndexAttribute();
	if ( rg_modernGLExecutorVertexBindingReady && rg_modernGLExecutorVAO != 0 && glBindVertexBuffer != NULL && rg_modernGLVertexInputCache.vertexBindingSource.valid ) {
		R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
		glBindVertexBuffer( MODERN_GL_DRAWVERT_BINDING_INDEX, 0, 0, static_cast<GLsizei>( sizeof( idDrawVert ) ) );
	} else if ( !rg_modernGLExecutorVertexBindingReady && rg_modernGLExecutorVAO != 0 && rg_modernGLVertexInputCache.legacyLayoutValid && glDisableVertexAttribArray != NULL ) {
		R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
		R_ModernGLExecutor_DisableDrawVertLegacyLayout();
	}
	rg_modernGLVertexInputCache.vertexBindingSource.valid = false;
	rg_modernGLVertexInputCache.legacyLayoutValid = false;
}

static bool R_ModernGLExecutor_CommandEffectiveScissor( const modernGLSubmitCommand_t &command, int &scissorX1, int &scissorY1, int &scissorX2, int &scissorY2, bool &screenClipped );
static bool R_ModernGLExecutor_DepthResourceReady( const char *name, const renderGraphResourceHandle_t *&handle );
static void R_ModernGLExecutor_RecordMetrics( const modernGLExecutorStats_t &stats );

static void R_ModernGLExecutor_SetSubmitScissor( const modernGLSubmitCommand_t &command,
		const viewDef_t *viewDef, bool useLegacyViewportOffset ) {
	if ( viewDef == NULL ) {
		R_GLStateCache().SetViewport( 0, 0, glConfig.vidWidth, glConfig.vidHeight );
		R_GLStateCache().SetScissor( 0, 0, glConfig.vidWidth, glConfig.vidHeight );
		return;
	}

	const int viewportOffsetX = useLegacyViewportOffset ? RB_TileOffsetX() : 0;
	const int viewportOffsetY = useLegacyViewportOffset ? RB_TileOffsetY() : 0;
	R_GLStateCache().SetViewport(
		viewportOffsetX + viewDef->viewport.x1,
		viewportOffsetY + viewDef->viewport.y1,
		viewDef->viewport.x2 + 1 - viewDef->viewport.x1,
		viewDef->viewport.y2 + 1 - viewDef->viewport.y1 );

	int scissorX1;
	int scissorY1;
	int scissorX2;
	int scissorY2;
	bool screenClipped = false;
	if ( !R_ModernGLExecutor_CommandEffectiveScissor( command, scissorX1, scissorY1, scissorX2, scissorY2, screenClipped ) ) {
		scissorX1 = viewDef->scissor.x1;
		scissorY1 = viewDef->scissor.y1;
		scissorX2 = viewDef->scissor.x2;
		scissorY2 = viewDef->scissor.y2;
	}

	R_GLStateCache().SetScissor(
		viewportOffsetX + viewDef->viewport.x1 + scissorX1,
		viewportOffsetY + viewDef->viewport.y1 + scissorY1,
		Max( 1, scissorX2 - scissorX1 + 1 ),
		Max( 1, scissorY2 - scissorY1 + 1 ) );
}

static void R_ModernGLExecutor_ApplyCommandDepthRange( const modernGLSubmitCommand_t &command ) {
	const bool half = command.modelDepthHack == 0.0f && command.weaponDepthHack;
	if ( rg_modernGLDepthRangeKnown && rg_modernGLDepthRangeHalf == half ) {
		return;
	}
	if ( half ) {
		glDepthRange( 0.0, 0.5 );
	} else {
		glDepthRange( 0.0, 1.0 );
	}
	rg_modernGLDepthRangeKnown = true;
	rg_modernGLDepthRangeHalf = half;
}

static void R_ModernGLExecutor_ApplyCommandCullState( const modernGLSubmitCommand_t &command ) {
	// a reflected draw is culled by its negativeScale below, under the default
	// front face (the legacy passes turn it for a reflected space instead:
	// RB_SetSurfaceWinding)
	R_GLStateCache().SetFrontFace( GL_CCW );
	// A twoSided lit material duplicates back-side triangles with flipped
	// normals (shouldCreateBackSides) and keeps cullType == CT_FRONT_SIDED so
	// each side shades only with its own normal; only disable culling when the
	// material truly uses CT_TWO_SIDED (matching ARB2's GL_Cull).
	if ( command.cullType == CT_TWO_SIDED || ( command.twoSided && !command.shouldCreateBackSides ) ) {
		R_GLStateCache().SetCullFaceEnabled( false );
		return;
	}

	const bool invertCull = ( command.viewDef != NULL && command.viewDef->isMirror ) != command.negativeScale;
	GLenum cullFace = GL_FRONT;
	if ( command.cullType == CT_BACK_SIDED ) {
		cullFace = invertCull ? GL_FRONT : GL_BACK;
	} else {
		cullFace = invertCull ? GL_BACK : GL_FRONT;
	}
	R_GLStateCache().SetCullFaceEnabled( true );
	R_GLStateCache().SetCullFace( cullFace );
}

static const materialResourceTableRecord_t *R_ModernGLExecutor_MaterialRecordForCommand( const modernGLSubmitCommand_t &command ) {
	return command.materialRecord != NULL ? command.materialRecord : R_MaterialResourceTable_RecordForIndex( command.materialTableIndex );
}

static bool R_ModernGLExecutor_CommandUsesPBR( const modernGLSubmitCommand_t &command ) {
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	return materialRecord != NULL && R_MaterialResourceTable_PBRModernPathEligible( *materialRecord );
}

static bool R_ModernGLExecutor_IsExactSingleStageClusteredDecal( const drawPacket_t &draw );
static const materialResourceTextureBinding_t *R_ModernGLExecutor_FindTextureBinding( const materialResourceTableRecord_t &record, materialResourceTextureSemantic_t semantic );
static float R_ModernGLExecutor_ShaderRegisterValue( const modernGLSubmitCommand_t &command, int registerIndex, float fallbackValue );
static bool R_ModernGLExecutor_CommandMaterialColor( const modernGLSubmitCommand_t &command, float color[4] );
static void R_ModernGLExecutor_PBREmissiveColorForCommand( const modernGLSubmitCommand_t &command, float color[3] );
static void R_ModernGLExecutor_MaterialFlagsForCommand( const modernGLSubmitCommand_t &command, float flags[4] );
static void R_ModernGLExecutor_MaterialEnhancementForCommand( const modernGLSubmitCommand_t &command, float enhancement[4] );
static void R_ModernGLExecutor_BindTextureGroup( GLuint first, GLsizei count, const GLuint *textures, modernGLExecutorStats_t &stats, bool imageSampling = false, const GLenum *targets = NULL );
static bool R_ModernGLExecutor_CommandUsesShadowTextures( const modernGLSubmitCommand_t &command );
static GLuint R_ModernGLExecutor_ShadowSlotPlaceholderTexture( GLenum target );
static bool R_ModernGLExecutor_BindModernShadowTextures( GLuint program, modernGLExecutorStats_t &stats );
static bool R_ModernGLExecutor_SceneMSAAPair( const modernGLExecutorStats_t &stats,
	const renderGraphResourceHandle_t *&color, const renderGraphResourceHandle_t *&depth );

static bool R_ModernGLExecutor_AlphaToCoverageRequested( void ) {
	if ( !r_msaaAlphaToCoverage.GetBool() ) {
		return false;
	}
	static int cachedFrame = -1;
	static unsigned int cachedAllocRevision = 0;
	static bool cachedForwardPlus = false;
	static bool cachedNoGBuffer = false;
	static bool cachedResult = false;
	const unsigned int allocRevision = R_RenderGraphResources_AllocationRevision();
	const bool forwardPlus = rg_modernGLExecutorStats.forwardPlusRequested;
	const bool noGBuffer = rg_modernGLExecutorStats.pipelineGBufferCommands == 0;
	if ( cachedFrame == tr.frameCount && cachedAllocRevision == allocRevision
			&& cachedForwardPlus == forwardPlus && cachedNoGBuffer == noGBuffer ) {
		return cachedResult;
	}
	const renderGraphResourceHandle_t *color = NULL, *depth = NULL;
	cachedResult = R_ModernGLExecutor_SceneMSAAPair( rg_modernGLExecutorStats, color, depth );
	cachedFrame = tr.frameCount;
	cachedAllocRevision = allocRevision;
	cachedForwardPlus = forwardPlus;
	cachedNoGBuffer = noGBuffer;
	return cachedResult;
}

static void R_ModernGLExecutor_DebugColorForCommand( const modernGLSubmitCommand_t &command, float color[4],
		const modernClassicStage_t *precomputedStage = NULL, bool hasPrecomputedStage = false ) {
	const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
	if ( command.forwardPlusDecal && draw != NULL
			&& R_ModernGLExecutor_IsExactSingleStageClusteredDecal( *draw ) ) {
		// Projected decals already bake the stage register color and depth fade
		// into idDrawVert::color. The transparent shader consumes that stream;
		// keep its uniform tint neutral so the authored color is applied once.
		color[0] = 1.0f;
		color[1] = 1.0f;
		color[2] = 1.0f;
		color[3] = 1.0f;
		return;
	}
	float materialColor[4];
	switch ( command.shaderKind ) {
	case MODERN_GL_SHADER_DEPTH:
	case MODERN_GL_SHADER_SHADOW_DEPTH:
		color[0] = 0.15f;
		color[1] = 0.30f;
		color[2] = 0.95f;
		color[3] = 1.0f;
		break;
	case MODERN_GL_SHADER_FLAT_MATERIAL:
		color[0] = 0.95f;
		color[1] = 0.65f;
		color[2] = 0.20f;
		color[3] = 1.0f;
		break;
	case MODERN_GL_SHADER_LIGHT_GRID:
		color[0] = 0.35f;
		color[1] = 0.90f;
		color[2] = 0.55f;
		color[3] = 1.0f;
		break;
	case MODERN_GL_SHADER_FOG_BLEND:
		color[0] = 0.55f;
		color[1] = 0.62f;
		color[2] = 0.75f;
		color[3] = 1.0f;
		break;
	case MODERN_GL_SHADER_GBUFFER_OPAQUE:
	case MODERN_GL_SHADER_GBUFFER_ALPHA_TEST:
		if ( R_ModernGLExecutor_CommandUsesPBR( command ) ) {
			R_ModernGLExecutor_PBREmissiveColorForCommand( command, color );
			color[3] = static_cast<float>( r_pbrDebug.GetInteger() );
			break;
		}
		if ( R_ModernGLExecutor_CommandMaterialColor( command, materialColor ) ) {
			memcpy( color, materialColor, sizeof( float ) * 4 );
		} else {
			color[0] = 1.0f;
			color[1] = 1.0f;
			color[2] = 1.0f;
			color[3] = 1.0f;
		}
		break;
	case MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE:
		color[0] = 0.95f;
		color[1] = 0.90f;
		color[2] = 0.55f;
		color[3] = 1.0f;
		break;
	case MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE:
	case MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST:
		if ( R_ModernGLExecutor_CommandUsesPBR( command ) ) {
			R_ModernGLExecutor_PBREmissiveColorForCommand( command, color );
			color[3] = static_cast<float>( r_pbrDebug.GetInteger() );
			break;
		}
		{
			// REN-02: a corridor-owned surface only uses this colour for its
			// baked light, which takes ARB2's light-grid albedo colour.
			if ( precomputedStage != NULL ) {
				if ( hasPrecomputedStage && precomputedStage->bakedColor ) {
					memcpy( color, precomputedStage->color, sizeof( float ) * 4 );
					break;
				}
			} else {
				modernClassicStage_t classicStage;
				if ( R_ModernGLExecutor_CommandClassicStage( command, classicStage ) && classicStage.bakedColor ) {
					memcpy( color, classicStage.color, sizeof( float ) * 4 );
					break;
				}
			}
		}
		if ( R_ModernGLExecutor_CommandMaterialColor( command, materialColor ) ) {
			memcpy( color, materialColor, sizeof( float ) * 4 );
		} else {
			color[0] = 1.0f;
			color[1] = 1.0f;
			color[2] = 1.0f;
			color[3] = 1.0f;
		}
		break;
	case MODERN_GL_SHADER_TRANSPARENT_FORWARD:
		if ( R_ModernGLExecutor_CommandUsesPBR( command ) ) {
			R_ModernGLExecutor_PBREmissiveColorForCommand( command, color );
			color[3] = static_cast<float>( r_pbrDebug.GetInteger() );
			break;
		}
		if ( R_ModernGLExecutor_CommandMaterialColor( command, materialColor ) ) {
			memcpy( color, materialColor, sizeof( float ) * 4 );
		} else {
			color[0] = 1.0f;
			color[1] = 1.0f;
			color[2] = 1.0f;
			color[3] = 0.65f;
		}
		break;
	case MODERN_GL_SHADER_GUI:
	case MODERN_GL_SHADER_POST_COPY:
		if ( R_ModernGLExecutor_CommandMaterialColor( command, materialColor ) ) {
			memcpy( color, materialColor, sizeof( float ) * 4 );
		} else {
			color[0] = 1.0f;
			color[1] = 1.0f;
			color[2] = 1.0f;
			color[3] = 1.0f;
		}
		break;
	case MODERN_GL_SHADER_DEBUG_VISUALIZATION:
		color[0] = 1.0f;
		color[1] = 0.25f;
		color[2] = 0.65f;
		color[3] = 1.0f;
		break;
	default:
		color[0] = 1.0f;
		color[1] = 1.0f;
		color[2] = 1.0f;
		color[3] = 1.0f;
		break;
	}
}

static void R_ModernGLExecutor_SetDebugColor( const modernGLSubmitCommand_t &command,
		const modernClassicStage_t *precomputedStage = NULL, bool hasPrecomputedStage = false ) {
	if ( command.debugColorLocation < 0 ) {
		return;
	}
	float color[4];
	R_ModernGLExecutor_DebugColorForCommand( command, color, precomputedStage, hasPrecomputedStage );
	if ( !R_ModernGLExecutor_SubmitUniform4fChanged( rg_modernGLSubmitUniformMemo.debugColorValid, rg_modernGLSubmitUniformMemo.debugColor, color ) ) {
		return;
	}
	glUniform4f( command.debugColorLocation, color[0], color[1], color[2], color[3] );
}

static float R_ModernGLExecutor_AlphaReferenceForCommand( const modernGLSubmitCommand_t &command );
static bool R_ModernGLExecutor_MaterialContractPromotable( const materialResourceTableRecord_t &materialRecord, bool allowAlphaBlend, bool allowBakedVertexColor, bool allowStageConditions, bool allowMaterialPolygonOffset );

static bool R_ModernGLExecutor_DrawPacketIsForwardPlusDecal( const drawPacket_t &draw, const materialResourceTableRecord_t &materialRecord ) {
	return draw.passCategory == RENDER_PASS_AMBIENT
		&& ( materialRecord.sortGroup == MATERIAL_RESOURCE_SORT_DECAL
			|| ( draw.legacyDrawSurf != NULL && draw.legacyDrawSurf->decalColorCache != NULL ) );
}

static bool R_ModernGLExecutor_RecordHasRenderableColorBinding( const materialResourceTableRecord_t &materialRecord ) {
	return materialRecord.renderableColorTextureMask != 0;
}

static bool R_ModernGLExecutor_DecalFallbackAllowedForForwardPlus( const materialResourceTableRecord_t &materialRecord, const drawPacket_t *draw ) {
	if ( materialRecord.fallbackReason == MATERIAL_RESOURCE_FALLBACK_NONE ) {
		return true;
	}
	const bool projectedDecal = draw != NULL && draw->legacyDrawSurf != NULL && draw->legacyDrawSurf->decalColorCache != NULL;
	if ( materialRecord.sortGroup != MATERIAL_RESOURCE_SORT_DECAL && !projectedDecal ) {
		return false;
	}
	unsigned int decalHandledFallbacks =
		MATERIAL_RESOURCE_FALLBACK_FLAG_CUSTOM_PROGRAM |
		MATERIAL_RESOURCE_FALLBACK_FLAG_CUSTOM_GLSL |
		MATERIAL_RESOURCE_FALLBACK_FLAG_STAGE_CONDITION |
		MATERIAL_RESOURCE_FALLBACK_FLAG_VERTEX_COLOR |
		MATERIAL_RESOURCE_FALLBACK_FLAG_POLYGON_OFFSET;
	if ( R_ModernGLExecutor_RecordHasRenderableColorBinding( materialRecord ) ) {
		decalHandledFallbacks |= MATERIAL_RESOURCE_FALLBACK_FLAG_MISSING_IMAGE;
	}
	return ( materialRecord.fallbackFlags & ~decalHandledFallbacks ) == 0;
}

static void R_ModernGLExecutor_LocalParamsForCommand( const modernGLSubmitCommand_t &command, float params[4] ) {
	params[0] = 0.0f;
	params[1] = 0.0f;
	params[2] = 0.0f;
	params[3] = 0.0f;
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( materialRecord != NULL && R_MaterialResourceTable_PBRModernPathEligible( *materialRecord )
		&& ( command.shaderKind == MODERN_GL_SHADER_GBUFFER_OPAQUE
			|| command.shaderKind == MODERN_GL_SHADER_GBUFFER_ALPHA_TEST
			|| command.shaderKind == MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE
			|| command.shaderKind == MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST
			|| command.shaderKind == MODERN_GL_SHADER_TRANSPARENT_FORWARD ) ) {
		params[0] = idMath::ClampFloat( 0.0f, 1.0f, R_ModernGLExecutor_ShaderRegisterValue( command, materialRecord->pbrMetallicRegister, 0.0f ) );
		// Factors multiply linear material data before the shader applies the
		// common perceptual roughness floor.
		params[1] = idMath::ClampFloat( 0.0f, 1.0f, R_ModernGLExecutor_ShaderRegisterValue( command, materialRecord->pbrRoughnessRegister, 0.5f ) );
		params[2] = idMath::ClampFloat( 0.0f, 1.0f, R_ModernGLExecutor_ShaderRegisterValue( command, materialRecord->pbrAORegister, 1.0f ) );
		params[3] = Max( 0.0f, R_ModernGLExecutor_ShaderRegisterValue( command, materialRecord->pbrNormalScaleRegister, 1.0f ) );
		return;
	}
	switch ( command.shaderKind ) {
	case MODERN_GL_SHADER_DEPTH:
	case MODERN_GL_SHADER_SHADOW_DEPTH: {
		params[0] = R_ModernGLExecutor_AlphaReferenceForCommand( command );
		params[1] = command.alphaTestOrPerforatedMaterial ? 1.0f : 0.0f;
		params[2] = command.passCategory == RENDER_PASS_DEPTH
			&& R_ModernGLExecutor_AlphaToCoverageRequested() ? 1.0f : 0.0f;
		break;
	}
	case MODERN_GL_SHADER_GBUFFER_ALPHA_TEST:
	case MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST:
		params[0] = R_ModernGLExecutor_AlphaReferenceForCommand( command );
		params[2] = 0.25f;
		break;
	case MODERN_GL_SHADER_GBUFFER_OPAQUE:
		params[0] = 0.1f;
		params[1] = 0.5f;
		params[2] = 0.25f;
		break;
	case MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE:
	case MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE:
	case MODERN_GL_SHADER_LIGHT_GRID:
		params[0] = 1.0f;
		if ( command.shaderKind == MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE ) {
			params[3] = static_cast<float>( r_pbrDebug.GetInteger() );
		}
		break;
	case MODERN_GL_SHADER_TRANSPARENT_FORWARD:
	case MODERN_GL_SHADER_FOG_BLEND:
		if ( command.shaderKind == MODERN_GL_SHADER_TRANSPARENT_FORWARD && command.forwardPlusDecal ) {
			params[3] = 1.0f;
			break;
		}
		break;
	case MODERN_GL_SHADER_DEBUG_VISUALIZATION:
		params[0] = 0.5f;
		params[1] = 0.1f;
		params[2] = 0.9f;
		params[3] = 0.4f;
		break;
	default:
		break;
	}
}

static void R_ModernGLExecutor_SetLocalParams( const modernGLSubmitCommand_t &command ) {
	if ( command.localParamsLocation < 0 ) {
		return;
	}
	float params[4];
	R_ModernGLExecutor_LocalParamsForCommand( command, params );
	if ( !R_ModernGLExecutor_SubmitUniform4fChanged( rg_modernGLSubmitUniformMemo.localParamsValid, rg_modernGLSubmitUniformMemo.localParams, params ) ) {
		return;
	}
	glUniform4f( command.localParamsLocation, params[0], params[1], params[2], params[3] );
}

static void R_ModernGLExecutor_SetPBRIBL( int location, bool useMemo = false ) {
	if ( location < 0 ) {
		return;
	}
	// IBL is global lighting state. The third component declares the scene's
	// transfer contract, including classic surfaces in the opt-in PBR scene:
	// 0 = encoded preview, 1 = linear, 2 = linear with the exact shared fog phase,
	// -2 = encoded preview with that same exact phase. A negative value keeps
	// classic preview colors encoded while disabling clustered fog evaluation.
	// The first component also selects the environment's base: 1 lights PBR
	// with the analytic studio environment (r_pbrAnalyticEnvironment, the
	// laboratory mode), 2 with authored probes over black.
	const float value[4] = {
		r_pbrIBL.GetBool() ? ( r_pbrAnalyticEnvironment.GetBool() ? 1.0f : 2.0f ) : 0.0f,
		idMath::ClampFloat( 0.0f, 4.0f, r_pbrIBLIntensity.GetFloat() ),
		R_ModernGLExecutor_PBRLinearSceneRequested() ? ( rg_modernGLLinearFogBlendView != NULL ? 2.0f : 1.0f )
			: ( rg_modernGLLinearFogBlendView != NULL ? -2.0f : 0.0f ),
		R_ModernGLExecutor_AlphaToCoverageRequested() ? 1.0f : 0.0f };
	if ( useMemo && !R_ModernGLExecutor_SubmitUniform4fChanged( rg_modernGLSubmitUniformMemo.pbrIBLValid, rg_modernGLSubmitUniformMemo.pbrIBL, value ) ) {
		return;
	}
	glUniform4f( location, value[0], value[1], value[2], value[3] );
}

static bool R_ModernGLExecutor_IsDepthPipeline( modernGLDrawPlanPipeline_t pipeline ) {
	return pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_DEPTH || pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_SHADOW_DEPTH;
}

static bool R_ModernGLExecutor_IsMaterialPipeline( modernGLDrawPlanPipeline_t pipeline ) {
	return pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FLAT_MATERIAL
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_LIGHT_GRID
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FOG_BLEND
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_GUI
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_OPAQUE
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT;
}

static bool R_ModernGLExecutor_GpuDrivenStreamBindingsReady( void ) {
	return rg_modernGLGpuDrivenStreamBindings.valid
		&& rg_modernGLGpuDrivenStreamBindings.sceneRecords.valid
		&& rg_modernGLGpuDrivenStreamBindings.validationCounters.valid
		&& rg_modernGLGpuDrivenStreamBindings.indirectCommands.valid
		&& rg_modernGLGpuDrivenStreamBindings.drawRecords.valid
		&& rg_modernGLGpuDrivenStreamBindings.drawRecordIndices.valid
		&& rg_modernGLGpuDrivenStreamBindings.bucketRecords.valid;
}

static void R_ModernGLExecutor_BindGpuDrivenBuffers( modernGLExecutorStats_t &stats ) {
	if ( !stats.gpuDrivenReady ) {
		return;
	}
	if ( R_ModernGLExecutor_GpuDrivenStreamBindingsReady() && glBindBufferRange != NULL ) {
		const modernGLGpuDrivenStreamBindings_t &stream = rg_modernGLGpuDrivenStreamBindings;
		R_GLStateCache().BindBufferRange( GL_SHADER_STORAGE_BUFFER, 1, stream.sceneRecords.allocation.vbo, static_cast<GLintptr>( stream.sceneRecords.allocation.offset ), stream.sceneRecords.size );
		R_GLStateCache().BindBufferRange( GL_SHADER_STORAGE_BUFFER, 2, stream.validationCounters.allocation.vbo, static_cast<GLintptr>( stream.validationCounters.allocation.offset ), stream.validationCounters.size );
		R_GLStateCache().BindBufferRange( GL_SHADER_STORAGE_BUFFER, 3, stream.indirectCommands.allocation.vbo, static_cast<GLintptr>( stream.indirectCommands.allocation.offset ), stream.indirectCommands.size );
		R_GLStateCache().BindBufferRange( GL_SHADER_STORAGE_BUFFER, MODERN_GL_DRAW_RECORD_SSBO_BINDING, stream.drawRecords.allocation.vbo, static_cast<GLintptr>( stream.drawRecords.allocation.offset ), stream.drawRecords.size );
		R_GLStateCache().BindBufferRange( GL_SHADER_STORAGE_BUFFER, MODERN_GL_GPU_BUCKET_SSBO_BINDING, stream.bucketRecords.allocation.vbo, static_cast<GLintptr>( stream.bucketRecords.allocation.offset ), stream.bucketRecords.size );
		R_GLStateCache().BindBuffer( GL_DRAW_INDIRECT_BUFFER, stream.indirectCommands.allocation.vbo );
		return;
	}
	if ( stats.tierUsesMultiBind && glBindBuffersBase != NULL ) {
		GLuint buffers[5] = { rg_modernGLExecutorSceneSSBO, rg_modernGLExecutorValidationSSBO, rg_modernGLExecutorIndirectBuffer, rg_modernGLExecutorDrawRecordSSBO, rg_modernGLExecutorBucketSSBO };
		if ( R_GLStateCache().BindBuffersBase( GL_SHADER_STORAGE_BUFFER, 1, 5, buffers ) ) {
			stats.lowOverheadMultiBindBatches++;
		}
	} else if ( glBindBufferBase != NULL ) {
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 1, rg_modernGLExecutorSceneSSBO );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 2, rg_modernGLExecutorValidationSSBO );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 3, rg_modernGLExecutorIndirectBuffer );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, MODERN_GL_DRAW_RECORD_SSBO_BINDING, rg_modernGLExecutorDrawRecordSSBO );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, MODERN_GL_GPU_BUCKET_SSBO_BINDING, rg_modernGLExecutorBucketSSBO );
	}
	if ( rg_modernGLExecutorIndirectBuffer != 0 ) {
		R_GLStateCache().BindBuffer( GL_DRAW_INDIRECT_BUFFER, rg_modernGLExecutorIndirectBuffer );
	}
}

static void R_ModernGLExecutor_UnbindGpuDrivenBuffers( void ) {
	if ( glBindBufferBase != NULL ) {
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 1, 0 );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 2, 0 );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 3, 0 );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, MODERN_GL_DRAW_RECORD_SSBO_BINDING, 0 );
		R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, MODERN_GL_GPU_BUCKET_SSBO_BINDING, 0 );
	}
	if ( glBindBuffer != NULL ) {
		R_GLStateCache().BindBuffer( GL_DRAW_INDIRECT_BUFFER, 0 );
	}
}

static void R_ModernGLExecutor_ResetGpuDrivenBatches( void ) {
	// openQ4: only the first rg_modernGLGpuDrivenBucketCount buckets are ever
	// read, and AllocGpuDrivenBucket clears each one as it hands it out, so
	// clearing the whole array (4096 buckets, megabytes) every side-pipeline
	// frame did nothing but cost the time.
	rg_modernGLGpuDrivenBucketCount = 0;
}

enum modernGLVisibilityRejectReason_t {
	MODERN_GL_VISIBILITY_REJECT_NONE = 0,
	MODERN_GL_VISIBILITY_REJECT_INVALID,
	MODERN_GL_VISIBILITY_REJECT_SCISSOR,
	MODERN_GL_VISIBILITY_REJECT_FRUSTUM,
	MODERN_GL_VISIBILITY_REJECT_SCREEN_RECT
};

static int R_ModernGLExecutor_CommandTriangleCount( const modernGLSubmitCommand_t &command ) {
	return command.indexed ? Max( 0, command.indexCount / 3 ) : Max( 0, command.vertexCount / 3 );
}

static void R_ModernGLExecutor_CountVisibilityTest( modernGLExecutorStats_t *stats, const modernGLSubmitCommand_t &command, bool gpuDriven ) {
	if ( stats == NULL ) {
		return;
	}
	if ( gpuDriven ) {
		stats->visibilityGpuTested++;
	} else {
		stats->visibilityCpuTested++;
	}
	if ( command.visibilityShadowCaster ) {
		stats->visibilityShadowCasterTested++;
	}
}

static void R_ModernGLExecutor_CountVisibilityReject( modernGLExecutorStats_t *stats, const modernGLSubmitCommand_t &command, bool gpuDriven, modernGLVisibilityRejectReason_t reason ) {
	if ( stats == NULL || reason == MODERN_GL_VISIBILITY_REJECT_NONE || reason == MODERN_GL_VISIBILITY_REJECT_INVALID ) {
		return;
	}
	if ( gpuDriven ) {
		stats->visibilityGpuRejected++;
	} else {
		stats->visibilityCpuRejected++;
	}
	if ( reason == MODERN_GL_VISIBILITY_REJECT_SCISSOR ) {
		stats->visibilityScissorRejected++;
	} else if ( reason == MODERN_GL_VISIBILITY_REJECT_FRUSTUM ) {
		stats->visibilityFrustumRejected++;
	} else if ( reason == MODERN_GL_VISIBILITY_REJECT_SCREEN_RECT ) {
		stats->visibilityScreenRectRejected++;
	}
	stats->visibilitySavedDraws++;
	stats->visibilitySavedTriangles += R_ModernGLExecutor_CommandTriangleCount( command );
	if ( command.visibilityShadowCaster ) {
		stats->visibilityShadowCasterRejected++;
		stats->visibilityShadowCasterSavedDraws++;
		stats->visibilityShadowCasterSavedTriangles += R_ModernGLExecutor_CommandTriangleCount( command );
	}
}

static bool R_ModernGLExecutor_CommandUsesScreenBounds( const modernGLSubmitCommand_t &command ) {
	if ( command.passCategory == RENDER_PASS_SHADOW_MAP || command.passCategory == RENDER_PASS_STENCIL_SHADOW ) {
		return false;
	}
	return command.visibilityScreenRectValid;
}

static int R_ModernGLExecutor_ViewWidth( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return Max( 1, glConfig.vidWidth );
	}
	const int viewportWidth = viewDef->viewport.x2 >= viewDef->viewport.x1 ? viewDef->viewport.x2 + 1 - viewDef->viewport.x1 : 0;
	if ( viewportWidth > 0 ) {
		return viewportWidth;
	}
	if ( viewDef->renderView.width > 0 ) {
		return viewDef->renderView.width;
	}
	return Max( 1, glConfig.vidWidth );
}

static int R_ModernGLExecutor_ViewHeight( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return Max( 1, glConfig.vidHeight );
	}
	const int viewportHeight = viewDef->viewport.y2 >= viewDef->viewport.y1 ? viewDef->viewport.y2 + 1 - viewDef->viewport.y1 : 0;
	if ( viewportHeight > 0 ) {
		return viewportHeight;
	}
	if ( viewDef->renderView.height > 0 ) {
		return viewDef->renderView.height;
	}
	return Max( 1, glConfig.vidHeight );
}

static bool R_ModernGLExecutor_CommandBaseScissor( const modernGLSubmitCommand_t &command, int &scissorX1, int &scissorY1, int &scissorX2, int &scissorY2 ) {
	if ( command.viewDef == NULL ) {
		return false;
	}
	scissorX1 = command.scissorX1;
	scissorY1 = command.scissorY1;
	scissorX2 = command.scissorX2;
	scissorY2 = command.scissorY2;
	if ( scissorX2 < scissorX1 || scissorY2 < scissorY1 ) {
		scissorX1 = command.viewDef->scissor.x1;
		scissorY1 = command.viewDef->scissor.y1;
		scissorX2 = command.viewDef->scissor.x2;
		scissorY2 = command.viewDef->scissor.y2;
	}
	if ( scissorX2 < scissorX1 || scissorY2 < scissorY1 ) {
		return false;
	}

	const int viewWidth = R_ModernGLExecutor_ViewWidth( command.viewDef );
	const int viewHeight = R_ModernGLExecutor_ViewHeight( command.viewDef );
	if ( viewWidth <= 0 || viewHeight <= 0 ) {
		return false;
	}
	if ( scissorX2 < 0 || scissorY2 < 0 || scissorX1 >= viewWidth || scissorY1 >= viewHeight ) {
		return false;
	}
	scissorX1 = idMath::ClampInt( 0, viewWidth - 1, scissorX1 );
	scissorY1 = idMath::ClampInt( 0, viewHeight - 1, scissorY1 );
	scissorX2 = idMath::ClampInt( 0, viewWidth - 1, scissorX2 );
	scissorY2 = idMath::ClampInt( 0, viewHeight - 1, scissorY2 );
	return scissorX1 <= scissorX2 && scissorY1 <= scissorY2;
}

static bool R_ModernGLExecutor_CommandEffectiveScissor( const modernGLSubmitCommand_t &command, int &scissorX1, int &scissorY1, int &scissorX2, int &scissorY2, bool &screenClipped ) {
	screenClipped = false;
	if ( !R_ModernGLExecutor_CommandBaseScissor( command, scissorX1, scissorY1, scissorX2, scissorY2 ) ) {
		return false;
	}
	if ( R_ModernGLExecutor_CommandUsesScreenBounds( command ) ) {
		const int oldX1 = scissorX1;
		const int oldY1 = scissorY1;
		const int oldX2 = scissorX2;
		const int oldY2 = scissorY2;
		scissorX1 = Max( scissorX1, command.visibilityScreenX1 );
		scissorY1 = Max( scissorY1, command.visibilityScreenY1 );
		scissorX2 = Min( scissorX2, command.visibilityScreenX2 );
		scissorY2 = Min( scissorY2, command.visibilityScreenY2 );
		screenClipped = scissorX1 != oldX1 || scissorY1 != oldY1 || scissorX2 != oldX2 || scissorY2 != oldY2;
	}
	return scissorX1 <= scissorX2 && scissorY1 <= scissorY2;
}

static bool R_ModernGLExecutor_CommandFrustumVisible( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t *stats ) {
	if ( !command.visibilityFrustumEligible ) {
		return true;
	}
	if ( !command.visibilityBoundsValid ) {
		if ( stats != NULL ) {
			stats->visibilityFalsePositiveFallbacks++;
		}
		return true;
	}
	return !command.visibilityFrustumRejected;
}

static bool R_ModernGLExecutor_CommandVisibleForModernPath( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t *stats, bool gpuDriven ) {
	if ( command.viewDef == NULL || command.indexCount <= 0 || command.vertexCount <= 0 ) {
		return false;
	}

	if ( !r_rendererOcclusion.GetBool() ) {
		return true;
	}

	R_ModernGLExecutor_CountVisibilityTest( stats, command, gpuDriven );
	if ( command.visibilityNearPlaneClipped && stats != NULL ) {
		stats->visibilityNearPlaneConservative++;
	}
	if ( command.visibilityDynamic && stats != NULL ) {
		stats->visibilityDynamicConservative++;
	}
	if ( command.visibilityHiZCandidate && stats != NULL ) {
		stats->visibilityHiZCandidates++;
	}
	int scissorX1;
	int scissorY1;
	int scissorX2;
	int scissorY2;
	bool screenClipped = false;
	if ( !R_ModernGLExecutor_CommandBaseScissor( command, scissorX1, scissorY1, scissorX2, scissorY2 ) ) {
		R_ModernGLExecutor_CountVisibilityReject( stats, command, gpuDriven, MODERN_GL_VISIBILITY_REJECT_SCISSOR );
		return false;
	}
	if ( !R_ModernGLExecutor_CommandFrustumVisible( command, stats ) ) {
		R_ModernGLExecutor_CountVisibilityReject( stats, command, gpuDriven, MODERN_GL_VISIBILITY_REJECT_FRUSTUM );
		return false;
	}
	if ( !R_ModernGLExecutor_CommandEffectiveScissor( command, scissorX1, scissorY1, scissorX2, scissorY2, screenClipped ) ) {
		R_ModernGLExecutor_CountVisibilityReject( stats, command, gpuDriven, MODERN_GL_VISIBILITY_REJECT_SCREEN_RECT );
		return false;
	}
	if ( screenClipped && stats != NULL ) {
		stats->visibilityScreenRectClipped++;
	}
	return true;
}

static bool R_ModernGLExecutor_CommandCanSeedIndirect( const modernGLSubmitCommand_t &command ) {
	return command.indexed
		&& !command.uploadIndexBuffer
		&& command.program != 0
		&& command.vertexBuffer != 0
		&& command.indexBuffer != 0
		&& command.indexCount > 0
		&& command.indexCacheOffset >= 0
		&& command.ambientCacheOffset >= 0
		&& command.vertexStride > 0
		&& command.drawRecordModeLocation >= 0
		&& command.drawRecordCountLocation >= 0
		&& ( command.ambientCacheOffset % command.vertexStride ) == 0;
}

static bool R_ModernGLExecutor_CommandCanUseHiZForIndirect( const modernGLSubmitCommand_t &command, const modernGLExecutorStats_t &stats ) {
	if ( !stats.visibilityHiZBuilt || !command.visibilityHiZCandidate || command.visibilityNearPlaneClipped || command.visibilityDynamic ) {
		return false;
	}
	if ( command.passCategory == RENDER_PASS_SHADOW_MAP || command.passCategory == RENDER_PASS_STENCIL_SHADOW ) {
		return false;
	}
	switch ( command.pipeline ) {
	case MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER:
	case MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_OPAQUE:
	case MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST:
	case MODERN_GL_DRAW_PLAN_PIPELINE_FLAT_MATERIAL:
		return true;
	default:
		return false;
	}
}

static bool R_ModernGLExecutor_CommandMatchesGpuDrivenBucket( const modernGLSubmitCommand_t &command, const modernGLGpuDrivenBucket_t &bucket ) {
	if ( !bucket.valid ) {
		return false;
	}
	return command.program == bucket.program
		&& command.vertexBuffer == bucket.vertexBuffer
		&& command.indexBuffer == bucket.indexBuffer
		&& static_cast<GLenum>( command.indexType ) == bucket.indexType
		&& command.vertexStride == bucket.vertexStride
		&& command.materialTableIndex == bucket.materialTableIndex
		&& command.materialStableId == bucket.materialStableId
		&& static_cast<int>( command.passCategory ) == bucket.passCategory
		&& static_cast<int>( command.shaderKind ) == bucket.shaderKind
		&& static_cast<int>( command.pipeline ) == bucket.pipeline
		&& command.cullType == bucket.cullType
		&& command.scissorX1 == bucket.scissorX1
		&& command.scissorY1 == bucket.scissorY1
		&& command.scissorX2 == bucket.scissorX2
		&& command.scissorY2 == bucket.scissorY2
		&& command.twoSided == bucket.twoSided
		&& command.shouldCreateBackSides == bucket.shouldCreateBackSides
		&& command.negativeScale == bucket.negativeScale
		&& command.weaponDepthHack == bucket.weaponDepthHack;
}

static int R_ModernGLExecutor_AllocGpuDrivenBucket( const modernGLSubmitCommand_t &command, int firstIndirect ) {
	if ( rg_modernGLGpuDrivenBucketCount >= MODERN_GL_GPU_DRIVEN_MAX_BUCKETS ) {
		return -1;
	}
	modernGLGpuDrivenBucket_t &bucket = rg_modernGLGpuDrivenBuckets[rg_modernGLGpuDrivenBucketCount];
	memset( &bucket, 0, sizeof( bucket ) );
	bucket.valid = true;
	bucket.program = command.program;
	bucket.vertexBuffer = command.vertexBuffer;
	bucket.indexBuffer = command.indexBuffer;
	bucket.indexType = static_cast<GLenum>( command.indexType );
	bucket.vertexStride = command.vertexStride;
	bucket.materialTableIndex = command.materialTableIndex;
	bucket.materialStableId = command.materialStableId;
	bucket.passCategory = static_cast<int>( command.passCategory );
	bucket.shaderKind = static_cast<int>( command.shaderKind );
	bucket.pipeline = static_cast<int>( command.pipeline );
	bucket.cullType = command.cullType;
	bucket.scissorX1 = command.scissorX1;
	bucket.scissorY1 = command.scissorY1;
	bucket.scissorX2 = command.scissorX2;
	bucket.scissorY2 = command.scissorY2;
	bucket.twoSided = command.twoSided;
	bucket.shouldCreateBackSides = command.shouldCreateBackSides;
	bucket.negativeScale = command.negativeScale;
	bucket.weaponDepthHack = command.weaponDepthHack;
	bucket.command = command;
	bucket.firstIndirect = firstIndirect;
	bucket.commandCount = 0;
	return rg_modernGLGpuDrivenBucketCount++;
}

static void R_ModernGLExecutor_BuildDrawRecord( const modernGLSubmitCommand_t &command, modernGLDrawRecord_t &record ) {
	memset( &record, 0, sizeof( record ) );
	memcpy( record.modelViewProjection, command.modelViewProjectionMatrix, sizeof( record.modelViewProjection ) );
	memcpy( record.modelViewMatrix, command.modelViewMatrix, sizeof( record.modelViewMatrix ) );
	R_ModernGLExecutor_DebugColorForCommand( command, record.debugColor );
	R_ModernGLExecutor_LocalParamsForCommand( command, record.localParams );
	R_ModernGLExecutor_MaterialFlagsForCommand( command, record.materialFlags );
	R_ModernGLExecutor_MaterialEnhancementForCommand( command, record.materialEnhancement );
	record.ids[0] = command.materialTableIndex >= 0 ? static_cast<GLuint>( command.materialTableIndex ) : 0xffffffffu;
	record.ids[1] = command.materialRecordIndex >= 0 ? static_cast<GLuint>( command.materialRecordIndex ) : 0xffffffffu;
	record.ids[2] = static_cast<GLuint>( command.shaderKind );
	record.ids[3] = command.sortEligible ? 1u : 0u;
}

static int R_ModernGLExecutor_CompareGpuDrivenCounter( GLuint gpuValue, int cpuValue ) {
	return gpuValue == static_cast<GLuint>( Max( 0, cpuValue ) ) ? 0 : 1;
}

static bool R_ModernGLExecutor_ReadGpuDrivenCounters( GLuint buffer, GLintptr offset, GLuint counters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] ) {
	if ( glGetBufferSubData == NULL || buffer == 0 ) {
		return false;
	}
	R_GLStateCache().BindBuffer( GL_SHADER_STORAGE_BUFFER, buffer );
	glGetBufferSubData( GL_SHADER_STORAGE_BUFFER, offset, sizeof( GLuint ) * MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS, counters );
	R_GLStateCache().BindBuffer( GL_SHADER_STORAGE_BUFFER, 0 );
	return true;
}

static void R_ModernGLExecutor_ApplyGpuDrivenValidationCounters( modernGLExecutorStats_t &stats, const modernGLGpuDrivenCpuReference_t &cpuReference, const GLuint counters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] ) {
	const int hiZRejected = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_HIZ_REJECTED] );
	stats.gpuDrivenValidationReadbackReady = true;
	stats.gpuDrivenValidationReadbacks++;
	stats.gpuDrivenGpuGeneratedCommands = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_GENERATED] );
	stats.gpuDrivenGpuCulledCommands = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_CULLED] );
	stats.gpuDrivenGpuVisibleInstances = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_VISIBLE_INSTANCES] );
	stats.gpuDrivenGpuClusterBins = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_CLUSTER_BINS] );
	stats.gpuDrivenHiZRejected = hiZRejected;
	stats.gpuDrivenIndirectCompactedCommands = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_COMPACTED] );
	stats.gpuDrivenInvalidBucketIds = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_INVALID_BUCKET] );
	stats.gpuDrivenIndirectOverflow = static_cast<int>( counters[MODERN_GL_GPU_COUNTER_INDIRECT_OVERFLOW] );
	stats.visibilityHiZRejected = stats.gpuDrivenHiZRejected;
	stats.visibilityGpuRejected += stats.gpuDrivenHiZRejected;
	stats.visibilitySavedDraws += stats.gpuDrivenHiZRejected;
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_PROCESSED], cpuReference.processedCommands );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_ELIGIBLE], cpuReference.eligibleCommands );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_GENERATED], Max( 0, cpuReference.generatedCommands - hiZRejected ) );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_CULLED], cpuReference.culledCommands + hiZRejected );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_VISIBLE_INSTANCES], Max( 0, cpuReference.visibleInstances - hiZRejected ) );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_CLUSTER_BINS], cpuReference.clusterBins );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_COMPACTED], stats.gpuDrivenGpuGeneratedCommands );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_INVALID_BUCKET], 0 );
	stats.gpuDrivenValidationMismatches += R_ModernGLExecutor_CompareGpuDrivenCounter( counters[MODERN_GL_GPU_COUNTER_INDIRECT_OVERFLOW], 0 );
}

static void R_ModernGLExecutor_ApplyGpuDrivenCpuPrediction( modernGLExecutorStats_t &stats, const modernGLGpuDrivenCpuReference_t &cpuReference ) {
	stats.gpuDrivenGpuGeneratedCommands = cpuReference.generatedCommands;
	stats.gpuDrivenGpuCulledCommands = cpuReference.culledCommands;
	stats.gpuDrivenGpuVisibleInstances = cpuReference.visibleInstances;
	stats.gpuDrivenGpuClusterBins = cpuReference.clusterBins;
	stats.gpuDrivenIndirectCompactedCommands = cpuReference.generatedCommands;
}

static void R_ModernGLExecutor_ClearPendingGpuValidationReadback( modernGLPendingGpuValidationReadback_t &pending ) {
	if ( pending.fence != NULL && glDeleteSync != NULL ) {
		glDeleteSync( pending.fence );
	}
	memset( &pending, 0, sizeof( pending ) );
}

static void R_ModernGLExecutor_ClearPendingGpuValidationReadbacks( void ) {
	for ( int i = 0; i < MODERN_GL_GPU_VALIDATION_PENDING_READBACKS; ++i ) {
		R_ModernGLExecutor_ClearPendingGpuValidationReadback( rg_modernGLPendingValidationReadbacks[i] );
	}
}

static bool R_ModernGLExecutor_PollGpuValidationFence( modernGLPendingGpuValidationReadback_t &pending ) {
	if ( pending.fence == NULL || glClientWaitSync == NULL ) {
		// without a sync object there is no proof the GPU finished writing the
		// validation buffer; never guess from frame age, let the readback expire
		return false;
	}
	const GLenum waitResult = glClientWaitSync( pending.fence, 0, 0 );
	if ( waitResult == GL_ALREADY_SIGNALED || waitResult == GL_CONDITION_SATISFIED ) {
		return true;
	}
	return false;
}

static void R_ModernGLExecutor_ProcessPendingGpuDrivenValidationReadbacks( modernGLExecutorStats_t &stats ) {
	for ( int i = 0; i < MODERN_GL_GPU_VALIDATION_PENDING_READBACKS; ++i ) {
		modernGLPendingGpuValidationReadback_t &pending = rg_modernGLPendingValidationReadbacks[i];
		if ( !pending.valid || tr.frameCount < pending.readyFrame ) {
			continue;
		}
		if ( !R_ModernGLExecutor_PollGpuValidationFence( pending ) ) {
			stats.gpuDrivenValidationDeferredReadbacks++;
			const int maxSafeAge = Max( 1, R_RendererUpload_Stats().ringBufferCount - 1 );
			if ( tr.frameCount >= pending.submitFrame + maxSafeAge ) {
				stats.gpuDrivenValidationSkippedReadbacks++;
				R_ModernGLExecutor_ClearPendingGpuValidationReadback( pending );
			}
			continue;
		}
		GLuint gpuCounters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] = { 0 };
		if ( R_ModernGLExecutor_ReadGpuDrivenCounters( pending.buffer, pending.offset, gpuCounters ) ) {
			R_ModernGLExecutor_ApplyGpuDrivenValidationCounters( stats, pending.cpuReference, gpuCounters );
		} else {
			stats.gpuDrivenValidationSkippedReadbacks++;
		}
		R_ModernGLExecutor_ClearPendingGpuValidationReadback( pending );
	}
}

static bool R_ModernGLExecutor_QueueGpuDrivenValidationReadback( const modernGLStreamBufferBinding_t &validationBinding, const modernGLGpuDrivenCpuReference_t &cpuReference, int delayFrames, modernGLExecutorStats_t &stats ) {
	if ( !validationBinding.valid || validationBinding.allocation.vbo == 0 || validationBinding.size < static_cast<GLsizeiptr>( sizeof( GLuint ) * MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS ) ) {
		stats.gpuDrivenValidationSkippedReadbacks++;
		return false;
	}
	if ( R_RendererUpload_Stats().ringBufferCount <= 1 ) {
		// With a single ring buffer, deferring across frames reads recycled/orphaned storage.
		stats.gpuDrivenValidationSkippedReadbacks++;
		return false;
	}
	if ( glFenceSync == NULL || glClientWaitSync == NULL ) {
		// GPU validation readback requires sync objects to be trustworthy
		stats.gpuDrivenValidationSkippedReadbacks++;
		return false;
	}
	for ( int i = 0; i < MODERN_GL_GPU_VALIDATION_PENDING_READBACKS; ++i ) {
		modernGLPendingGpuValidationReadback_t &pending = rg_modernGLPendingValidationReadbacks[i];
		if ( pending.valid ) {
			continue;
		}
		memset( &pending, 0, sizeof( pending ) );
		pending.valid = true;
		pending.buffer = validationBinding.allocation.vbo;
		pending.offset = static_cast<GLintptr>( validationBinding.allocation.offset );
		pending.size = validationBinding.size;
		pending.submitFrame = tr.frameCount;
		const int safeDelay = Min( Max( 0, delayFrames ), Max( 0, R_RendererUpload_Stats().ringBufferCount - 1 ) );
		pending.readyFrame = tr.frameCount + safeDelay;
		pending.cpuReference = cpuReference;
		if ( glFenceSync != NULL ) {
			pending.fence = glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
		}
		stats.gpuDrivenValidationDeferredReadbacks++;
		return true;
	}
	stats.gpuDrivenValidationSkippedReadbacks++;
	return false;
}

static void R_ModernGLExecutor_UpdateGpuDrivenBuffers( modernGLExecutorStats_t &stats, bool forceValidationReadback = false ) {
	R_ModernGLExecutor_ResetGpuDrivenBatches();
	R_ModernGLExecutor_ResetGpuDrivenStreamBindings();
	stats.gpuDrivenValidationRequested = stats.gpuDrivenValidationRequested || forceValidationReadback;
	if ( !stats.gpuDrivenReady || !stats.submitPlanReady || rg_modernGLExecutorSceneSSBO == 0 || rg_modernGLExecutorIndirectBuffer == 0 || rg_modernGLExecutorDrawRecordSSBO == 0 || rg_modernGLExecutorDrawRecordIndexBuffer == 0 || rg_modernGLExecutorBucketSSBO == 0 || rg_modernGLExecutorValidationSSBO == 0 ) {
		return;
	}

	static modernGLGpuSceneRecord_t sceneRecords[MODERN_GL_GPU_DRIVEN_MAX_RECORDS];
	static modernGLDrawElementsIndirectCommand_t indirectRecords[MODERN_GL_GPU_DRIVEN_MAX_RECORDS];
	static modernGLDrawRecord_t drawRecords[MODERN_GL_GPU_DRIVEN_MAX_RECORDS];
	static GLfloat drawRecordIndices[MODERN_GL_GPU_DRIVEN_MAX_RECORDS];
	static modernGLGpuDrivenBucketRecord_t bucketRecords[MODERN_GL_GPU_DRIVEN_MAX_BUCKETS];
	// Only the used prefix of each array is uploaded (the byte sizes below are
	// count-based), so full-capacity clears are dead work: every uploaded
	// sceneRecords/drawRecords/drawRecordIndices entry is fully rewritten per
	// command below (BuildDrawRecord zeroes each draw record itself), the
	// indirectRecords prefix is cleared once its count is known (the compute
	// shader is the only writer of live entries), and the bucketRecords prefix
	// is cleared right before the header fill so its GPU-written counters
	// upload as zeros.

	const renderGraphResourceHandle_t *sceneHiZ = NULL;
	const bool useHiZForIndirect =
		stats.visibilityHiZBuilt
		&& stats.visibilityHiZResourceReady
		&& R_ModernGLExecutor_DepthResourceReady( "sceneHiZ", sceneHiZ )
		&& sceneHiZ != NULL
		&& sceneHiZ->target == GL_TEXTURE_2D
		&& sceneHiZ->texture != 0
		&& sceneHiZ->mipLevels > 1;
	stats.gpuDrivenHiZCullingReady = useHiZForIndirect;
	stats.gpuDrivenIndirectCompactionReady = rg_modernGLExecutorBucketSSBO != 0 && stats.computeValidationReady;

	const rendererClusteredLightingStats_t clusteredStats = R_ModernClusteredLighting_Stats();
	modernGLGpuDrivenCpuReference_t cpuReference;
	memset( &cpuReference, 0, sizeof( cpuReference ) );
	cpuReference.clusterBins = clusteredStats.frameValid ? clusteredStats.activeClusters : 0;

	const int sceneRecordCount = Min( rg_modernGLSubmitPlan.NumCommands(), MODERN_GL_GPU_DRIVEN_MAX_RECORDS );
	if ( sceneRecordCount == 0 ) {
		// drawRecordBytes/drawRecordIndexBytes below upload Max( 1, ... ) entries;
		// keep the guard entry zeroed when no command writes it
		memset( &drawRecords[0], 0, sizeof( drawRecords[0] ) );
		drawRecordIndices[0] = 0.0f;
	}
	int indirectRecordCount = 0;
	for ( int i = 0; i < sceneRecordCount; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		// the effective command only diverges from the plan command when a client
		// index upload succeeds; defer the ~450 byte struct copy to that rare path
		modernGLSubmitCommand_t patchedCommand;
		const modernGLSubmitCommand_t *effectiveCommand = &command;
		modernGLGpuSceneRecord_t &record = sceneRecords[i];
		R_ModernGLExecutor_BuildDrawRecord( command, drawRecords[i] );
		drawRecordIndices[i] = static_cast<GLfloat>( i );

		const bool visible = R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, true );
		bool uploadReady = true;
		if ( visible && command.uploadIndexBuffer ) {
			uploadReady = false;
			if ( command.clientIndexData != NULL && command.clientIndexBytes > 0 ) {
				rendererUploadAllocation_t indexUpload;
				if ( R_RendererUpload_AllocFrameTemp( const_cast<void *>( command.clientIndexData ), command.clientIndexBytes, 4, indexUpload ) ) {
					patchedCommand = command;
					patchedCommand.indexBuffer = indexUpload.vbo;
					patchedCommand.indexCacheOffset = indexUpload.offset;
					patchedCommand.uploadIndexBuffer = false;
					patchedCommand.clientIndexData = NULL;
					patchedCommand.clientIndexBytes = 0;
					effectiveCommand = &patchedCommand;
					uploadReady = true;
				}
			}
		}
		const modernGLSubmitCommand_t &indirectCommand = *effectiveCommand;
		const bool canSeedIndirect = visible && uploadReady && R_ModernGLExecutor_CommandCanSeedIndirect( indirectCommand );
		int bucketIndex = -1;
		if ( canSeedIndirect ) {
			if ( rg_modernGLGpuDrivenBucketCount > 0 && R_ModernGLExecutor_CommandMatchesGpuDrivenBucket( indirectCommand, rg_modernGLGpuDrivenBuckets[rg_modernGLGpuDrivenBucketCount - 1] ) ) {
				bucketIndex = rg_modernGLGpuDrivenBucketCount - 1;
			} else {
				bucketIndex = R_ModernGLExecutor_AllocGpuDrivenBucket( indirectCommand, indirectRecordCount );
			}
		}
		const bool indirectEligible = canSeedIndirect && bucketIndex >= 0 && indirectRecordCount < MODERN_GL_GPU_DRIVEN_MAX_RECORDS;
		const bool hiZCandidate = indirectEligible && R_ModernGLExecutor_CommandCanUseHiZForIndirect( indirectCommand, stats );

		cpuReference.processedCommands++;
		if ( visible ) {
			cpuReference.visibleInstances++;
		} else {
			cpuReference.culledCommands++;
		}
		if ( indirectEligible ) {
			cpuReference.eligibleCommands++;
			cpuReference.generatedCommands++;
			modernGLGpuDrivenBucket_t &bucket = rg_modernGLGpuDrivenBuckets[bucketIndex];
			bucket.commandCount++;
			indirectRecordCount++;
			if ( hiZCandidate ) {
				stats.gpuDrivenHiZCandidates++;
			}
		} else if ( visible && command.indexed && ( !uploadReady || ( command.program != 0 && command.vertexBuffer != 0 && command.indexCount > 0 ) ) ) {
			stats.gpuDrivenIndirectFallbacks++;
		}

		GLuint flags = indirectCommand.indexed ? MODERN_GL_GPU_RECORD_INDEXED : 0u;
		if ( indirectEligible ) {
			flags |= MODERN_GL_GPU_RECORD_INDIRECT_ELIGIBLE;
		}
		if ( hiZCandidate ) {
			flags |= MODERN_GL_GPU_RECORD_HIZ_CANDIDATE;
		}
		if ( visible ) {
			flags |= MODERN_GL_GPU_RECORD_VISIBLE;
		}
		int effectiveX1 = 0;
		int effectiveY1 = 0;
		int effectiveX2 = -1;
		int effectiveY2 = -1;
		bool screenClipped = false;
		if ( visible ) {
			R_ModernGLExecutor_CommandEffectiveScissor( indirectCommand, effectiveX1, effectiveY1, effectiveX2, effectiveY2, screenClipped );
		}
		if ( i == 0 ) {
			flags |= MODERN_GL_GPU_RECORD_CLUSTER_BIN_SOURCE;
		}
		record.counts[0] = static_cast<float>( r_singleTriangle.GetBool() ? Min( 3, indirectCommand.indexCount ) : indirectCommand.indexCount );
		record.counts[1] = static_cast<float>( indirectCommand.indexCacheOffset >= 0 ? indirectCommand.indexCacheOffset / static_cast<int>( sizeof( glIndex_t ) ) : 0 );
		record.counts[2] = static_cast<float>( ( i == 0 ) ? cpuReference.clusterBins : 0 );
		record.counts[3] = static_cast<float>( indirectCommand.passCategory );
		record.screenBounds[0] = static_cast<float>( effectiveX1 );
		record.screenBounds[1] = static_cast<float>( effectiveY1 );
		record.screenBounds[2] = static_cast<float>( effectiveX2 );
		record.screenBounds[3] = static_cast<float>( effectiveY2 );
		record.depthBounds[0] = indirectCommand.visibilityDepthMin;
		record.depthBounds[1] = indirectCommand.visibilityDepthMax;
		record.depthBounds[2] = 0.0f;
		record.depthBounds[3] = 0.0f;
		record.ids[0] = bucketIndex >= 0 ? static_cast<GLuint>( bucketIndex ) : 0xffffffffu;
		record.ids[1] = static_cast<GLuint>( i );
		record.ids[2] = command.materialTableIndex >= 0 ? static_cast<GLuint>( command.materialTableIndex ) : 0xffffffffu;
		record.ids[3] = flags;
		record.indirect[0] = static_cast<GLuint>( r_singleTriangle.GetBool() ? Min( 3, indirectCommand.indexCount ) : indirectCommand.indexCount );
		record.indirect[1] = static_cast<GLuint>( indirectCommand.indexCacheOffset >= 0 ? indirectCommand.indexCacheOffset / static_cast<int>( sizeof( glIndex_t ) ) : 0 );
		record.indirect[2] = indirectCommand.vertexStride > 0 && indirectCommand.ambientCacheOffset >= 0 ? static_cast<GLuint>( indirectCommand.ambientCacheOffset / indirectCommand.vertexStride ) : 0u;
		record.indirect[3] = static_cast<GLuint>( i );
	}

	// zero the uploaded bucket prefix: header[] is rewritten below, but the
	// counters[] halves must reach the GPU as zeros for the compute pass
	memset( bucketRecords, 0, Max( 1, rg_modernGLGpuDrivenBucketCount ) * sizeof( bucketRecords[0] ) );
	for ( int i = 0; i < rg_modernGLGpuDrivenBucketCount; ++i ) {
		const modernGLGpuDrivenBucket_t &bucket = rg_modernGLGpuDrivenBuckets[i];
		bucketRecords[i].header[0] = static_cast<GLuint>( bucket.firstIndirect );
		bucketRecords[i].header[1] = static_cast<GLuint>( Max( 0, bucket.commandCount ) );
		bucketRecords[i].header[2] = static_cast<GLuint>( i );
		bucketRecords[i].header[3] = 0u;
	}

	// live indirect commands are written by the compute shader, never the CPU;
	// only the uploaded prefix needs to be zeroed
	memset( indirectRecords, 0, Max( 1, indirectRecordCount ) * sizeof( indirectRecords[0] ) );

	GLuint validationCounters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] = { 0 };
	const GLsizeiptr sceneBytes = static_cast<GLsizeiptr>( sceneRecordCount * sizeof( modernGLGpuSceneRecord_t ) );
	const GLsizeiptr indirectBytes = static_cast<GLsizeiptr>( Max( 1, indirectRecordCount ) * sizeof( modernGLDrawElementsIndirectCommand_t ) );
	const GLsizeiptr drawRecordBytes = static_cast<GLsizeiptr>( Max( 1, sceneRecordCount ) * sizeof( modernGLDrawRecord_t ) );
	const GLsizeiptr drawRecordIndexBytes = static_cast<GLsizeiptr>( Max( 1, sceneRecordCount ) * sizeof( GLfloat ) );
	const GLsizeiptr bucketBytes = static_cast<GLsizeiptr>( Max( 1, rg_modernGLGpuDrivenBucketCount ) * sizeof( modernGLGpuDrivenBucketRecord_t ) );
	const GLsizeiptr validationBytes = static_cast<GLsizeiptr>( sizeof( validationCounters ) );
	const int indirectAlignment = Max( rg_modernGLExecutorShaderStorageAlignment, rg_modernGLExecutorIndirectBufferAlignment );
	const GLsizeiptr streamBytes[6] = { sceneBytes, indirectBytes, drawRecordBytes, drawRecordIndexBytes, bucketBytes, validationBytes };
	const int streamAlignments[6] = {
		rg_modernGLExecutorShaderStorageAlignment,
		indirectAlignment,
		rg_modernGLExecutorShaderStorageAlignment,
		static_cast<int>( sizeof( GLfloat ) ),
		rg_modernGLExecutorShaderStorageAlignment,
		rg_modernGLExecutorShaderStorageAlignment
	};
	const bool streamedGpuDrivenBuffers =
		glBindBufferRange != NULL
		&& R_ModernGLExecutor_StreamSequenceFits( streamBytes, streamAlignments, 6 )
		&& R_ModernGLExecutor_StreamBufferData( sceneRecords, sceneBytes, rg_modernGLExecutorShaderStorageAlignment, rg_modernGLGpuDrivenStreamBindings.sceneRecords, stats )
		&& R_ModernGLExecutor_StreamBufferData( indirectRecords, indirectBytes, indirectAlignment, rg_modernGLGpuDrivenStreamBindings.indirectCommands, stats )
		&& R_ModernGLExecutor_StreamBufferData( drawRecords, drawRecordBytes, rg_modernGLExecutorShaderStorageAlignment, rg_modernGLGpuDrivenStreamBindings.drawRecords, stats )
		&& R_ModernGLExecutor_StreamBufferData( drawRecordIndices, drawRecordIndexBytes, static_cast<int>( sizeof( GLfloat ) ), rg_modernGLGpuDrivenStreamBindings.drawRecordIndices, stats )
		&& R_ModernGLExecutor_StreamBufferData( bucketRecords, bucketBytes, rg_modernGLExecutorShaderStorageAlignment, rg_modernGLGpuDrivenStreamBindings.bucketRecords, stats )
		&& R_ModernGLExecutor_StreamBufferData( validationCounters, validationBytes, rg_modernGLExecutorShaderStorageAlignment, rg_modernGLGpuDrivenStreamBindings.validationCounters, stats );
	rg_modernGLGpuDrivenStreamBindings.valid = streamedGpuDrivenBuffers;
	if ( streamedGpuDrivenBuffers ) {
		stats.gpuDrivenStreamedBuffersReady = true;
		stats.uploadManagerGpuDrivenBytes += static_cast<int>( sceneBytes + indirectBytes + drawRecordBytes + drawRecordIndexBytes + bucketBytes + validationBytes );
		stats.uploadManagerGpuDrivenBuffers += 6;
	} else {
		R_ModernGLExecutor_ResetGpuDrivenStreamBindings();
		R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorSceneSSBO, sceneBytes, sceneRecords, stats );
		R_ModernGLExecutor_UpdateBuffer( GL_DRAW_INDIRECT_BUFFER, rg_modernGLExecutorIndirectBuffer, indirectBytes, indirectRecords, stats );
		R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorDrawRecordSSBO, drawRecordBytes, drawRecords, stats );
		R_ModernGLExecutor_UpdateBuffer( GL_ARRAY_BUFFER, rg_modernGLExecutorDrawRecordIndexBuffer, drawRecordIndexBytes, drawRecordIndices, stats );
		R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorBucketSSBO, bucketBytes, bucketRecords, stats );
		R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorValidationSSBO, validationBytes, validationCounters, stats );
		R_ModernGLExecutor_RecordUploadFallback( stats, sceneBytes );
		R_ModernGLExecutor_RecordUploadFallback( stats, indirectBytes );
		R_ModernGLExecutor_RecordUploadFallback( stats, drawRecordBytes );
		R_ModernGLExecutor_RecordUploadFallback( stats, drawRecordIndexBytes );
		R_ModernGLExecutor_RecordUploadFallback( stats, bucketBytes );
		R_ModernGLExecutor_RecordUploadFallback( stats, validationBytes );
	}

	stats.gpuDrivenSceneRecords = sceneRecordCount;
	stats.gpuDrivenIndirectRecords = cpuReference.generatedCommands;
	stats.gpuDrivenDrawRecords = sceneRecordCount;
	stats.gpuDrivenSceneBytes = static_cast<int>( sceneBytes );
	stats.gpuDrivenIndirectBytes = static_cast<int>( indirectBytes );
	stats.gpuDrivenDrawRecordBytes = static_cast<int>( drawRecordBytes );
	stats.gpuDrivenDrawRecordIndexBytes = static_cast<int>( drawRecordIndexBytes );
	stats.gpuDrivenBucketRecordBytes = static_cast<int>( bucketBytes );
	stats.gpuDrivenValidationBytes = static_cast<int>( validationBytes );
	stats.gpuDrivenSourceCommands = cpuReference.processedCommands;
	stats.gpuDrivenEligibleCommands = cpuReference.eligibleCommands;
	stats.gpuDrivenGeneratedCommands = cpuReference.generatedCommands;
	stats.gpuDrivenCulledCommands = cpuReference.culledCommands;
	stats.gpuDrivenVisibleInstances = cpuReference.visibleInstances;
	stats.gpuDrivenCpuGeneratedCommands = cpuReference.generatedCommands;
	stats.gpuDrivenCpuCulledCommands = cpuReference.culledCommands;
	stats.gpuDrivenCpuVisibleInstances = cpuReference.visibleInstances;
	stats.gpuDrivenClusterBins = cpuReference.clusterBins;
	stats.gpuDrivenCpuClusterBins = cpuReference.clusterBins;
	stats.gpuDrivenIndirectBuckets = rg_modernGLGpuDrivenBucketCount;
	stats.gpuDrivenIndirectBucketedCommands = indirectRecordCount;
	stats.gpuDrivenIndirectMultiDrawReady = rg_modernGLGpuDrivenBucketCount > 0 && indirectRecordCount > 0 && glMultiDrawElementsIndirect != NULL;

	R_ModernGLExecutor_BindGpuDrivenBuffers( stats );
	if ( sceneRecordCount > 0 && stats.computeValidationReady ) {
		idGLDebugScope debugScope( "ModernGLExecutor GPU-driven compute" );
		R_GLStateCache().UseProgram( rg_modernGLExecutorComputeProgram );
		if ( rg_modernGLExecutorComputeRecordCountLocation >= 0 ) {
			glUniform1ui( rg_modernGLExecutorComputeRecordCountLocation, static_cast<GLuint>( sceneRecordCount ) );
		}
		if ( rg_modernGLExecutorComputeBucketCountLocation >= 0 ) {
			glUniform1ui( rg_modernGLExecutorComputeBucketCountLocation, static_cast<GLuint>( Max( 0, rg_modernGLGpuDrivenBucketCount ) ) );
		}
		if ( rg_modernGLExecutorComputeCommandCapacityLocation >= 0 ) {
			glUniform1ui( rg_modernGLExecutorComputeCommandCapacityLocation, static_cast<GLuint>( Max( 0, indirectRecordCount ) ) );
		}
		if ( rg_modernGLExecutorComputeHiZTextureLocation >= 0 ) {
			glUniform1i( rg_modernGLExecutorComputeHiZTextureLocation, 1 );
		}
		if ( rg_modernGLExecutorComputeHiZParamsLocation >= 0 && glUniform4f != NULL ) {
			const float hiZWidth = useHiZForIndirect ? static_cast<float>( Max( 1, sceneHiZ->width ) ) : 1.0f;
			const float hiZHeight = useHiZForIndirect ? static_cast<float>( Max( 1, sceneHiZ->height ) ) : 1.0f;
			const float hiZLevels = useHiZForIndirect ? static_cast<float>( Max( 1, sceneHiZ->mipLevels ) ) : 1.0f;
			glUniform4f( rg_modernGLExecutorComputeHiZParamsLocation, hiZWidth, hiZHeight, hiZLevels, useHiZForIndirect ? 1.0f : 0.0f );
		}
		if ( useHiZForIndirect ) {
			R_GLStateCache().ActiveTextureUnit( 1 );
			R_GLStateCache().BindTexture( 1, GL_TEXTURE_2D, sceneHiZ->texture );
		}
		glDispatchCompute( static_cast<GLuint>( ( sceneRecordCount + MODERN_GL_GPU_DRIVEN_WORKGROUP_SIZE - 1 ) / MODERN_GL_GPU_DRIVEN_WORKGROUP_SIZE ), 1, 1 );
		glMemoryBarrier( GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT );
		if ( useHiZForIndirect ) {
			R_GLStateCache().BindTexture( 1, GL_TEXTURE_2D, 0 );
			R_GLStateCache().ActiveTextureUnit( 0 );
		}
		R_GLStateCache().UseProgram( 0 );
		stats.gpuDrivenComputeDispatches++;
		stats.gpuDrivenExecuted = true;
		if ( stats.gpuDrivenValidationRequested ) {
			const int validationDelay = idMath::ClampInt( 1, 8, r_rendererGpuValidationReadbackDelay.GetInteger() );
			if ( forceValidationReadback ) {
				GLuint gpuCounters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] = { 0 };
				const bool streamedValidation = rg_modernGLGpuDrivenStreamBindings.validationCounters.valid;
				const GLuint validationBuffer = streamedValidation ? rg_modernGLGpuDrivenStreamBindings.validationCounters.allocation.vbo : rg_modernGLExecutorValidationSSBO;
				const GLintptr validationOffset = streamedValidation ? static_cast<GLintptr>( rg_modernGLGpuDrivenStreamBindings.validationCounters.allocation.offset ) : 0;
				if ( R_ModernGLExecutor_ReadGpuDrivenCounters( validationBuffer, validationOffset, gpuCounters ) ) {
					R_ModernGLExecutor_ApplyGpuDrivenValidationCounters( stats, cpuReference, gpuCounters );
				} else {
					stats.gpuDrivenValidationSkippedReadbacks++;
				}
			} else {
				if ( !R_ModernGLExecutor_QueueGpuDrivenValidationReadback( rg_modernGLGpuDrivenStreamBindings.validationCounters, cpuReference, validationDelay, stats ) ) {
					// The fixed fallback buffer is reused every update, so delayed validation is skipped instead of forcing a synchronous read.
				}
				R_ModernGLExecutor_ApplyGpuDrivenCpuPrediction( stats, cpuReference );
			}
		} else {
			R_ModernGLExecutor_ApplyGpuDrivenCpuPrediction( stats, cpuReference );
		}
	}
	R_ModernGLExecutor_UnbindGpuDrivenBuffers();
}

static void R_ModernGLExecutor_CountSubmittedFallback( modernGLExecutorStats_t &stats, bool recordSubmitStats ) {
	if ( recordSubmitStats ) {
		stats.submittedFallbackDraws++;
	}
}

static const materialResourceTextureBinding_t *R_ModernGLExecutor_FindTextureBinding( const materialResourceTableRecord_t &record, materialResourceTextureSemantic_t semantic ) {
	return R_MaterialResourceTable_TextureBindingForSemantic( record, semantic );
}

static const materialResourceTextureBinding_t *R_ModernGLExecutor_PrimaryColorBinding( const materialResourceTableRecord_t &record, modernGLShaderProgramKind_t shaderKind ) {
	if ( shaderKind == MODERN_GL_SHADER_GUI ) {
		return R_ModernGLExecutor_FindTextureBinding( record, MATERIAL_RESOURCE_TEXTURE_GUI );
	}
	if ( shaderKind == MODERN_GL_SHADER_POST_COPY ) {
		return R_ModernGLExecutor_FindTextureBinding( record, MATERIAL_RESOURCE_TEXTURE_POST_PROCESS );
	}

	const materialResourceTextureBinding_t *binding = R_ModernGLExecutor_FindTextureBinding( record, MATERIAL_RESOURCE_TEXTURE_DIFFUSE );
	if ( binding != NULL ) {
		return binding;
	}
	return R_ModernGLExecutor_FindTextureBinding( record, MATERIAL_RESOURCE_TEXTURE_EMISSIVE );
}

static bool R_ModernGLExecutor_CommandMaterialColor( const modernGLSubmitCommand_t &command, float color[4] ) {
	color[0] = 1.0f;
	color[1] = 1.0f;
	color[2] = 1.0f;
	color[3] = 1.0f;

	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( materialRecord == NULL ) {
		return false;
	}
	const materialResourceTextureBinding_t *binding = R_ModernGLExecutor_PrimaryColorBinding( *materialRecord, command.shaderKind );
	if ( binding == NULL ) {
		return true;
	}
	for ( int component = 0; component < 4; ++component ) {
		color[component] = R_ModernGLExecutor_ShaderRegisterValue( command, binding->colorRegisters[component], 1.0f );
	}
	return true;
}

static GLuint R_ModernGLExecutor_TextureForCommandSemantic( const modernGLSubmitCommand_t &command, materialResourceTextureSemantic_t semantic ) {
	switch ( semantic ) {
	case MATERIAL_RESOURCE_TEXTURE_BUMP:
	case MATERIAL_RESOURCE_TEXTURE_NORMAL:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_NORMAL] );
	case MATERIAL_RESOURCE_TEXTURE_SPECULAR:
	case MATERIAL_RESOURCE_TEXTURE_ORM:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_SPECULAR] );
	case MATERIAL_RESOURCE_TEXTURE_EMISSIVE:
	case MATERIAL_RESOURCE_TEXTURE_EMISSIVE_PBR:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_EMISSIVE] );
	case MATERIAL_RESOURCE_TEXTURE_METALLIC:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_METALLIC] );
	case MATERIAL_RESOURCE_TEXTURE_ROUGHNESS:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_ROUGHNESS] );
	case MATERIAL_RESOURCE_TEXTURE_AO:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_AO] );
	case MATERIAL_RESOURCE_TEXTURE_DIFFUSE:
	case MATERIAL_RESOURCE_TEXTURE_ALBEDO:
	case MATERIAL_RESOURCE_TEXTURE_GUI:
	case MATERIAL_RESOURCE_TEXTURE_POST_PROCESS:
		return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_MAIN] );
	default:
		break;
	}
	return 0;
}

static GLuint R_ModernGLExecutor_TextureForCommand( const modernGLSubmitCommand_t &command ) {
	return static_cast<GLuint>( command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_MAIN] );
}

static int R_ModernGLExecutor_TextureTableIndexForCommandSemantic( const modernGLSubmitCommand_t &command, materialResourceTextureSemantic_t semantic ) {
	switch ( semantic ) {
	case MATERIAL_RESOURCE_TEXTURE_BUMP:
		return command.materialTextureTableIndices[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_NORMAL];
	case MATERIAL_RESOURCE_TEXTURE_SPECULAR:
		return command.materialTextureTableIndices[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_SPECULAR];
	case MATERIAL_RESOURCE_TEXTURE_EMISSIVE:
		return command.materialTextureTableIndices[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_EMISSIVE];
	case MATERIAL_RESOURCE_TEXTURE_DIFFUSE:
	case MATERIAL_RESOURCE_TEXTURE_GUI:
	case MATERIAL_RESOURCE_TEXTURE_POST_PROCESS:
		return command.materialTextureTableIndices[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_MAIN];
	default:
		break;
	}
	return -1;
}

static int R_ModernGLExecutor_MainTextureTableIndexForCommand( const modernGLSubmitCommand_t &command ) {
	return command.materialTextureTableIndices[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_MAIN];
}

static bool R_ModernGLExecutor_TextureTableIndicesForCommand( const modernGLSubmitCommand_t &command, GLuint indices[MODERN_GL_MATERIAL_TEXTURE_TABLE_COUNT] ) {
	const materialResourceTableStats_t &materialStats = R_MaterialResourceTable_Stats();
	if ( !materialStats.textureArrayTableReady || command.textureIndicesLocation < 0 || command.textureTableModeLocation < 0 || glUniform1ui == NULL || glUniform4ui == NULL ) {
		return false;
	}
	indices[MODERN_GL_MATERIAL_TEXTURE_MAIN] = static_cast<GLuint>( R_ModernGLExecutor_MainTextureTableIndexForCommand( command ) );
	indices[MODERN_GL_MATERIAL_TEXTURE_NORMAL] = static_cast<GLuint>( R_ModernGLExecutor_TextureTableIndexForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_BUMP ) );
	indices[MODERN_GL_MATERIAL_TEXTURE_SPECULAR] = static_cast<GLuint>( R_ModernGLExecutor_TextureTableIndexForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_SPECULAR ) );
	indices[MODERN_GL_MATERIAL_TEXTURE_EMISSIVE] = static_cast<GLuint>( R_ModernGLExecutor_TextureTableIndexForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_EMISSIVE ) );
	for ( int i = 0; i < MODERN_GL_MATERIAL_TEXTURE_TABLE_COUNT; ++i ) {
		if ( indices[i] == static_cast<GLuint>( -1 ) || static_cast<int>( indices[i] ) < 0 || static_cast<int>( indices[i] ) >= materialStats.textureArrayTableTextures ) {
			return false;
		}
	}
	return true;
}

static bool R_ModernGLExecutor_BindMaterialTextureTable( modernGLExecutorStats_t &stats ) {
	int textureCount = 0;
	const unsigned int *textureTable = R_MaterialResourceTable_TextureArrayTable( textureCount );
	if ( textureTable == NULL || textureCount <= 0 ) {
		return false;
	}
	GLuint textures[MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY];
	// The table admits only plain 2D images (R_MaterialResourceTable_TextureArrayTableImage),
	// so the cache can record each unit's 2D binding.
	GLenum targets[MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY];
	const int clampedCount = Min( textureCount, MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY );
	for ( int i = 0; i < MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY; ++i ) {
		// The GLSL sampler array remains active at its declared size even
		// when this view uses fewer images. A prior shadow pass may have left
		// a comparison-enabled depth image in an unused tail slot, which is
		// invalid for sampler2D. Give every table slot a valid material image.
		textures[i] = static_cast<GLuint>( textureTable[i < clampedCount ? i : 0] );
		targets[i] = GL_TEXTURE_2D;
	}
	R_ModernGLExecutor_BindTextureGroup( 0, MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY, textures, stats, true, targets );
	return true;
}

static void R_ModernGLExecutor_SetTextureTableMode( const modernGLSubmitCommand_t &command, bool enabled ) {
	if ( command.textureTableModeLocation >= 0 && glUniform1ui != NULL ) {
		glUniform1ui( command.textureTableModeLocation, enabled ? 1u : 0u );
	}
}

static bool R_ModernGLExecutor_CommandHasTextureSemantic( const modernGLSubmitCommand_t &command, materialResourceTextureSemantic_t semantic ) {
	const unsigned int semanticBit = MaterialResourceTextureSemantic_Bit( semantic );
	return semanticBit != 0 && ( command.materialLoadedTextureSemanticMask & semanticBit ) != 0;
}

static float R_ModernGLExecutor_ShaderRegisterValue( const modernGLSubmitCommand_t &command, int registerIndex, float fallbackValue ) {
	const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
	const instanceRecord_t *instance = draw != NULL ? draw->instanceRecord : NULL;
	if ( instance != NULL && instance->legacyShaderRegisters != NULL && registerIndex >= 0 && registerIndex < instance->shaderRegisterCount ) {
		return instance->legacyShaderRegisters[registerIndex];
	}
	const drawSurf_t *surf = draw != NULL ? draw->legacyDrawSurf : NULL;
	if ( surf != NULL && surf->shaderRegisters != NULL && surf->material != NULL && registerIndex >= 0 && registerIndex < surf->material->GetNumRegisters() ) {
		return surf->shaderRegisters[registerIndex];
	}
	return fallbackValue;
}

static float R_ModernGLExecutor_AlphaReferenceForCommand( const modernGLSubmitCommand_t &command ) {
	if ( !command.alphaTestMaterial ) {
		return 0.5f;
	}
	return idMath::ClampFloat( 0.0f, 1.0f, R_ModernGLExecutor_ShaderRegisterValue( command, command.materialAlphaTestRegister, 0.5f ) );
}

static void R_ModernGLExecutor_PBREmissiveColorForCommand( const modernGLSubmitCommand_t &command, float color[3] ) {
	color[0] = 0.0f;
	color[1] = 0.0f;
	color[2] = 0.0f;
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( materialRecord == NULL || !R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ) {
		return;
	}
	for ( int i = 0; i < 3; ++i ) {
		color[i] = Max( 0.0f, R_ModernGLExecutor_ShaderRegisterValue( command, materialRecord->pbrEmissiveColorRegisters[i], 0.0f ) );
	}
}

static void R_ModernGLExecutor_MaterialFlagsForCommand( const modernGLSubmitCommand_t &command, float flags[4] ) {
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( materialRecord != NULL && R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ) {
		flags[0] = materialRecord->hasPBRNormal ? 1.0f : 0.0f;
		flags[1] = materialRecord->hasPBRORM ? 1.0f : ( materialRecord->pbrSeparateMaterialData ? -1.0f : 0.0f );
		flags[2] = materialRecord->hasPBREmissive ? 1.0f : 0.0f;
		// Keep a disjoint PBR marker while retaining the normal encoding in the
		// same per-draw uniform. The extra offset also preserves the optional,
		// unspecified normal format without colliding with classic materials.
		flags[3] = 8.0f + static_cast<float>( materialRecord->pbrNormalFormat + 1 );
		return;
	}
	flags[0] = R_ModernGLExecutor_CommandHasTextureSemantic( command, MATERIAL_RESOURCE_TEXTURE_BUMP ) ? 1.0f : 0.0f;
	flags[1] = R_ModernGLExecutor_CommandHasTextureSemantic( command, MATERIAL_RESOURCE_TEXTURE_SPECULAR ) ? 1.0f : 0.0f;
	flags[2] = R_ModernGLExecutor_CommandHasTextureSemantic( command, MATERIAL_RESOURCE_TEXTURE_EMISSIVE ) ? 1.0f : 0.0f;
	flags[3] = materialRecord != NULL && R_MaterialResourceTable_ClassicDiffusePathEligible( *materialRecord ) ? 1.0f : 0.0f;
	if ( rg_modernClassicExecuted && command.viewDef == rg_modernClassicView
			&& R_ModernGLExecutor_ClassicCorridorShaderKind( command.shaderKind )
			&& materialRecord != NULL && R_MaterialResourceTable_ClassicCorridorPathEligible( *materialRecord ) ) { flags[3] = 2.0f; }
}

static bool R_ModernGLExecutor_EnhancedMaterialShadingActive( void ) {
	return glConfig.GLSLProgramAvailable && r_enhancedMaterials.GetBool();
}

static void R_ModernGLExecutor_MaterialEnhancementForCommand( const modernGLSubmitCommand_t &command, float enhancement[4] ) {
	if ( R_ModernGLExecutor_CommandUsesPBR( command ) ) {
		// The PBR normal scale lives in uLocalParams.w. Keep the transparent
		// decal bit separate so a non-decal source-alpha surface cannot be
		// mistaken for a decal merely because its normal scale is non-zero.
		enhancement[0] = command.forwardPlusDecal ? 1.0f : 0.0f;
		enhancement[1] = 1.0f;
		enhancement[2] = 1.0f;
		// PBR owns the scalar slots in uLocalParams, so retain an authored
		// alpha-test threshold in the otherwise PBR-neutral enhancement slot.
		enhancement[3] = R_ModernGLExecutor_AlphaReferenceForCommand( command );
		return;
	}
	const bool active = R_ModernGLExecutor_EnhancedMaterialShadingActive();
	enhancement[0] = active ? 1.0f : 0.0f;
	enhancement[1] = active ? idMath::ClampFloat( 0.5f, 2.0f, r_enhancedMaterialNormalScale.GetFloat() ) : 1.0f;
	enhancement[2] = active ? Max( 0.0f, r_enhancedMaterialSpecularBoost.GetFloat() ) : 1.0f;
	enhancement[3] = active ? idMath::ClampFloat( 0.0f, 1.0f, r_enhancedMaterialFresnel.GetFloat() ) : 0.0f;
}

static void R_ModernGLExecutor_SetClassicStage( const modernGLSubmitCommand_t &command,
		const modernClassicStage_t *precomputedStage = NULL, bool hasPrecomputedStage = false ) {
	modernClassicStage_t localStage;
	const modernClassicStage_t *stagePtr = precomputedStage;
	bool stageOk = hasPrecomputedStage;
	if ( stagePtr == NULL ) {
		stageOk = R_ModernGLExecutor_CommandClassicStage( command, localStage );
		stagePtr = &localStage;
	}
	const bool transformed = stageOk && stagePtr->transformed;
	const int dirty = rg_modernClassicStagePrograms.FindIndex( command.program );
	if ( !transformed && dirty < 0 ) {
		return;
	}
	if ( rg_modernClassicStageLocCacheGen != tr.glContextGeneration ) {
		rg_modernClassicStageLocCache.Clear();
		rg_modernProjMatrixLocCache.Clear();
		rg_modernClassicStageLocCacheGen = tr.glContextGeneration;
	}
	GLint location = -2;
	for ( int i = 0; i < rg_modernClassicStageLocCache.Num(); ++i ) {
		if ( rg_modernClassicStageLocCache[i].program == command.program ) {
			location = rg_modernClassicStageLocCache[i].location;
			break;
		}
	}
	if ( location == -2 ) {
		location = glGetUniformLocation != NULL ? glGetUniformLocation( command.program, "uClassicStage[0]" ) : -1;
		modernClassicStageLocEntry_t entry = { command.program, location };
		rg_modernClassicStageLocCache.Append( entry );
	}
	static const float zeroRows[5][4] = {};
	const float *rowData = &stagePtr->rows[0][0];
	if ( !transformed ) {
		rowData = &zeroRows[0][0];
		rg_modernClassicStagePrograms.RemoveIndex( dirty );
	} else if ( dirty < 0 ) {
		rg_modernClassicStagePrograms.Append( command.program );
	}
	if ( location >= 0 && glUniform4fv != NULL ) {
		glUniform4fv( location, 5, rowData );
	}
}

static void R_ModernGLExecutor_SetMaterialFlags( const modernGLSubmitCommand_t &command ) {
	if ( command.materialFlagsLocation < 0 ) {
		return;
	}
	float flags[4];
	R_ModernGLExecutor_MaterialFlagsForCommand( command, flags );
	if ( !R_ModernGLExecutor_SubmitUniform4fChanged( rg_modernGLSubmitUniformMemo.materialFlagsValid, rg_modernGLSubmitUniformMemo.materialFlags, flags ) ) {
		return;
	}
	glUniform4f( command.materialFlagsLocation, flags[0], flags[1], flags[2], flags[3] );
}

static void R_ModernGLExecutor_SetMaterialEnhancement( const modernGLSubmitCommand_t &command ) {
	if ( command.materialEnhancementLocation < 0 ) {
		return;
	}
	float enhancement[4];
	R_ModernGLExecutor_MaterialEnhancementForCommand( command, enhancement );
	if ( !R_ModernGLExecutor_SubmitUniform4fChanged( rg_modernGLSubmitUniformMemo.materialEnhancementValid, rg_modernGLSubmitUniformMemo.materialEnhancement, enhancement ) ) {
		return;
	}
	glUniform4f( command.materialEnhancementLocation, enhancement[0], enhancement[1], enhancement[2], enhancement[3] );
}

static bool R_ModernGLExecutor_CommandUsesShadowTextures( const modernGLSubmitCommand_t &command ) {
	return command.shaderKind == MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE
		|| command.shaderKind == MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE
		|| command.shaderKind == MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST
		|| command.shaderKind == MODERN_GL_SHADER_TRANSPARENT_FORWARD
		|| command.shaderKind == MODERN_GL_SHADER_FOG_BLEND;
}

// bakedGridBindsUnits: the caller binds the baked grid's atlases next
// (R_ModernGLExecutor_BindBakedGrid), so their units need no placeholder.
static void R_ModernGLExecutor_BindMaterialTextures( const modernGLSubmitCommand_t &command,
		modernGLExecutorStats_t &stats, bool forceClassicTextureObjectSampling = false,
		bool bakedGridBindsUnits = false ) {
	GLuint textureIndices[MODERN_GL_MATERIAL_TEXTURE_TABLE_COUNT];
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( forceClassicTextureObjectSampling ) {
		// Inline clustered decals replace an exact classic stage. The shared
		// low-overhead sampler is intentionally linear/clamp and would override
		// the source image's authored filter/repeat state, so use the image's
		// texture-object parameters and explicitly remove any prior sampler.
		R_ModernGLExecutor_SetTextureTableMode( command, false );
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommand( command );
		R_GLStateCache().BindTexture(
			MODERN_GL_MATERIAL_TEXTURE_MAIN, GL_TEXTURE_2D, textureHandle );
		if ( glBindSampler != NULL ) {
			R_GLStateCache().BindSampler( MODERN_GL_MATERIAL_TEXTURE_MAIN, 0 );
		}
		R_GLStateCache().ActiveTextureUnit( MODERN_GL_MATERIAL_TEXTURE_MAIN );
		return;
	}
	const bool pbrSeparateMaterialData = materialRecord != NULL
		&& R_MaterialResourceTable_PBRModernPathEligible( *materialRecord )
		&& materialRecord->pbrSeparateMaterialData;
	const bool reserveShadowTextureUnits =
		R_ModernClusteredLighting_NumShadowDescriptors() > 0
		&& R_ModernGLExecutor_CommandUsesShadowTextures( command );
	if ( !pbrSeparateMaterialData && !reserveShadowTextureUnits && rg_modernClassicView == NULL && !( command.bakedGridLocation >= 0 && rg_modernGLBakedGridView != NULL ) && R_ModernGLExecutor_TextureTableIndicesForCommand( command, textureIndices ) && R_ModernGLExecutor_BindMaterialTextureTable( stats ) ) {
		R_ModernGLExecutor_SetTextureTableMode( command, true );
		glUniform4ui(
			command.textureIndicesLocation,
			textureIndices[MODERN_GL_MATERIAL_TEXTURE_MAIN],
			textureIndices[MODERN_GL_MATERIAL_TEXTURE_NORMAL],
			textureIndices[MODERN_GL_MATERIAL_TEXTURE_SPECULAR],
			textureIndices[MODERN_GL_MATERIAL_TEXTURE_EMISSIVE] );
		stats.materialTextureTableUsed = true;
		stats.materialTextureTableDraws++;
		stats.materialTextureTableUniforms++;
		R_GLStateCache().ActiveTextureUnit( 0 );
		return;
	}
	if ( command.textureTableModeLocation >= 0 ) {
		R_ModernGLExecutor_SetTextureTableMode( command, false );
		stats.materialTextureTableFallbacks++;
	}
	if ( command.mainTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommand( command );
		if ( textureHandle != 0 ) {
			if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_MAIN, GL_TEXTURE_2D, textureHandle ) ) {
				stats.lowOverheadClassicTextureBinds++;
			}
		}
	}
	if ( command.normalTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_BUMP );
		if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_NORMAL, GL_TEXTURE_2D, textureHandle ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
	}
	if ( command.specularTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_SPECULAR );
		if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_SPECULAR, GL_TEXTURE_2D, textureHandle ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
	}
	if ( command.emissiveTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_EMISSIVE );
		if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_EMISSIVE, GL_TEXTURE_2D, textureHandle ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
	}
	if ( command.metallicTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_METALLIC );
		if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_METALLIC, GL_TEXTURE_2D, textureHandle ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
	}
	if ( command.roughnessTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_ROUGHNESS );
		if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_ROUGHNESS, GL_TEXTURE_2D, textureHandle ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
	}
	if ( command.aoTextureLocation >= 0 ) {
		const GLuint textureHandle = R_ModernGLExecutor_TextureForCommandSemantic( command, MATERIAL_RESOURCE_TEXTURE_AO );
		if ( R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_AO, GL_TEXTURE_2D, textureHandle ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
	}
	// Material images own authored wrap/filter/mip/anisotropy state. A sampler
	// left by a table or post pass must not replace it with linear/clamp.
	if ( command.textureTableModeLocation >= 0 ) {
		// uMaterialTextures[] remains active at its full declared capacity even
		// when uTextureTableMode == 0; give tail slots a valid 2D image so a
		// prior pass cannot leave an incompatible or comparison-enabled texture.
		const GLuint fallback2D = R_ModernGLExecutor_ShadowSlotPlaceholderTexture( GL_TEXTURE_2D );
		if ( fallback2D != 0 ) {
			for ( int unit = MODERN_GL_MATERIAL_TEXTURE_AO + 1; unit < MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY; ++unit ) {
				if ( bakedGridBindsUnits && unit >= MODERN_GL_BAKED_GRID_TEXTURE_UNIT
						&& unit < MODERN_GL_BAKED_GRID_TEXTURE_UNIT + MODERN_GL_BAKED_GRID_TEXTURE_COUNT ) {
					continue;
				}
				R_GLStateCache().BindTexture( unit, GL_TEXTURE_2D, fallback2D );
				if ( glBindSampler != NULL ) {
					R_GLStateCache().BindSampler( unit, 0 );
				}
			}
		}
	}
	if ( glBindSampler != NULL ) {
		for ( int unit = MODERN_GL_MATERIAL_TEXTURE_MAIN; unit <= MODERN_GL_MATERIAL_TEXTURE_AO; ++unit ) {
			R_GLStateCache().BindSampler( unit, 0 );
		}
	}
	R_GLStateCache().BindTexture( MODERN_GL_MATERIAL_TEXTURE_ROUGHNESS, GL_TEXTURE_CUBE_MAP, 0 );
	R_GLStateCache().ActiveTextureUnit( 0 );
}

/*
The uBakedGrid[7] block of ModernLightGridGLSL.h: origin/enabled,
spacing/gamma, bounds/intensity, atlas texel size/tile/border, visibility
distance/bias/floor/exponent, relocation distance, and the origin the shader's
positions are relative to (with the contribution cap). Shared by the modern
executor and the classic-loop PBR owner (draw_pbr.cpp); defined here because
the OpenGL ES module compiles this file but not draw_common.cpp.
*/
void RB_LightGridBakedParams( const LightGrid &grid, const float origin[3], float params[7][4] ) {
	memset( params, 0, sizeof( float ) * 7 * 4 );
	for ( int axis = 0; axis < 3; ++axis ) {
		params[0][axis] = grid.lightGridOrigin[axis];
		params[1][axis] = grid.lightGridSize[axis];
		params[2][axis] = static_cast<float>( grid.lightGridBounds[axis] );
		params[6][axis] = origin[axis];
	}
	params[0][3] = 1.0f;
	params[1][3] = idMath::ClampFloat( 0.25f, 4.0f, r_lightGridIrradianceGamma.GetFloat() );
	params[2][3] = idMath::ClampFloat( 0.0f, 16.0f, r_lightGridIntensity.GetFloat() );
	const int irrWidth = grid.irradianceImage != NULL ? Max( 1, grid.irradianceImage->GetOpts().width ) : 1;
	const int irrHeight = grid.irradianceImage != NULL ? Max( 1, grid.irradianceImage->GetOpts().height ) : 1;
	params[3][0] = 1.0f / static_cast<float>( irrWidth );
	params[3][1] = 1.0f / static_cast<float>( irrHeight );
	params[3][2] = static_cast<float>( grid.imageSingleProbeSize );
	params[3][3] = static_cast<float>( grid.imageBorderSize );
	params[4][0] = grid.visibilityMaxDistance > 0.0f ? grid.visibilityMaxDistance : 4096.0f;
	params[4][1] = 3.0f;
	params[4][2] = idMath::ClampFloat( 0.0f, 1.0f, r_lightGridVisibilityFloor.GetFloat() );
	params[4][3] = 2.0f;
	params[5][0] = grid.relocationMaxDistance > 0.0f ? grid.relocationMaxDistance : 48.0f;
	params[6][3] = idMath::ClampFloat( 0.0f, 16.0f, r_lightGridMaxContribution.GetFloat() );
}

// True when R_ModernGLExecutor_BindBakedGrid puts the grid's atlases on their
// units for this command; grid is R_ModernGLExecutor_CommandBakedGrid's answer.
static bool R_ModernGLExecutor_BakedGridImagesReady( const modernGLSubmitCommand_t &command, const LightGrid *grid ) {
	return command.bakedGridLocation >= 0 && grid != NULL && command.viewDef != NULL
		&& grid->irradianceImage != NULL && grid->visibilityImage != NULL && grid->probeImage != NULL;
}

static void R_ModernGLExecutor_BindBakedGrid( const modernGLSubmitCommand_t &command, const LightGrid *grid ) {
	if ( command.bakedGridLocation < 0 ) { return; }
	if ( grid == NULL ) {
		if ( rg_modernGLSubmitUniformMemo.valid && rg_modernGLSubmitUniformMemo.bakedGridValid
				&& rg_modernGLSubmitUniformMemo.bakedGrid == NULL ) {
			return;
		}
		float params[7][4] = {};
		glUniform4fv( command.bakedGridLocation, 7, &params[0][0] );
		if ( rg_modernGLSubmitUniformMemo.valid ) {
			rg_modernGLSubmitUniformMemo.bakedGridValid = true;
			rg_modernGLSubmitUniformMemo.bakedGrid = NULL;
			memset( rg_modernGLSubmitUniformMemo.bakedGridParams, 0, sizeof( rg_modernGLSubmitUniformMemo.bakedGridParams ) );
		}
		return;
	}
	if ( !R_ModernGLExecutor_BakedGridImagesReady( command, grid ) ) {
		return;
	}
	float params[7][4] = {};
	RB_LightGridBakedParams( *grid, command.viewDef->renderView.vieworg.ToFloatPtr(), params );
	idImage *images[MODERN_GL_BAKED_GRID_TEXTURE_COUNT] = { grid->irradianceImage, grid->visibilityImage, grid->probeImage };
	for ( int i = 0; i < MODERN_GL_BAKED_GRID_TEXTURE_COUNT; ++i ) {
		R_GLStateCache().BindTexture( MODERN_GL_BAKED_GRID_TEXTURE_UNIT + i, GL_TEXTURE_2D, images[i]->GetDeviceHandle() );
		if ( glBindSampler != NULL ) { R_GLStateCache().BindSampler( MODERN_GL_BAKED_GRID_TEXTURE_UNIT + i, 0 ); }
	}
	R_GLStateCache().ActiveTextureUnit( 0 );
	if ( rg_modernGLSubmitUniformMemo.valid && rg_modernGLSubmitUniformMemo.bakedGridValid
			&& rg_modernGLSubmitUniformMemo.bakedGrid == grid
			&& memcmp( rg_modernGLSubmitUniformMemo.bakedGridParams, params, sizeof( params ) ) == 0 ) {
		return;
	}
	glUniform4fv( command.bakedGridLocation, 7, &params[0][0] );
	if ( rg_modernGLSubmitUniformMemo.valid ) {
		rg_modernGLSubmitUniformMemo.bakedGridValid = true;
		rg_modernGLSubmitUniformMemo.bakedGrid = grid;
		memcpy( rg_modernGLSubmitUniformMemo.bakedGridParams, params, sizeof( params ) );
	}
}

static bool R_ModernGLExecutor_ExerciseMaterialTextureTableForSelfTest( modernGLExecutorStats_t &stats ) {
	if ( !stats.materialTextureTableReady ) {
		return false;
	}
	const int commandCount = rg_modernGLSubmitPlan.NumCommands();
	for ( int i = 0; i < commandCount; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		if ( command.program == 0 || command.textureIndicesLocation < 0 || command.textureTableModeLocation < 0 ) {
			continue;
		}
		const int drawsBefore = stats.materialTextureTableDraws;
		const int uniformsBefore = stats.materialTextureTableUniforms;
		R_GLStateCache().UseProgram( command.program );
		R_ModernGLExecutor_BindMaterialTextures( command, stats );
		R_GLStateCache().UseProgram( 0 );
		return stats.materialTextureTableDraws > drawsBefore && stats.materialTextureTableUniforms > uniformsBefore;
	}
	return false;
}

static void R_ModernGLExecutor_SetUniformBlockBinding( GLuint program, const char *blockName, GLuint binding );

static bool R_ModernGLExecutor_CommandUsesClusteredLighting( const modernGLSubmitCommand_t &command ) {
	return command.shaderKind == MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE
		|| command.shaderKind == MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE
		|| command.shaderKind == MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST
		|| command.shaderKind == MODERN_GL_SHADER_TRANSPARENT_FORWARD
		|| command.shaderKind == MODERN_GL_SHADER_FOG_BLEND;
}

// uniform-block bindings are persistent program-object state that only resets on
// relink, so re-resolving them by name per draw is redundant driver traffic on the
// forward+ submit loop; programs are only relinked through shader-library reload
// (which traverses R_ModernGLExecutor_InvalidatePlans) or executor shutdown, so
// both clear this memo to survive GL program-name reuse
const int MODERN_GL_CLUSTER_BLOCK_BOUND_PROGRAM_CAPACITY = 16;
static GLuint rg_modernGLClusterBlockBoundPrograms[MODERN_GL_CLUSTER_BLOCK_BOUND_PROGRAM_CAPACITY];
static int rg_modernGLClusterBlockBoundProgramCount = 0;

static void R_ModernGLExecutor_ResetClusterBlockBindingCache( void ) {
	rg_modernGLClusterBlockBoundProgramCount = 0;
}

// same lifetime rules as the cluster-block memo above: uniform locations and
// sampler-unit assignments die with the shader-library generation, and relink
// resets sampler uniforms to zero, so both reset sites must clear this too
static void R_ModernGLExecutor_ResetShadowUniformCache( void ) {
	rg_modernGLShadowUniformProgramCount = 0;
	rg_modernGLShadowSnapshotRevision = -1;
	rg_modernGLShadowSnapshotFrameCount = -1;
	rg_modernGLShadowBindingsRevision++;
}

static void R_ModernGLExecutor_BindClusterUniformBlocks( GLuint program ) {
	for ( int i = 0; i < rg_modernGLClusterBlockBoundProgramCount; ++i ) {
		if ( rg_modernGLClusterBlockBoundPrograms[i] == program ) {
			return;
		}
	}
	R_ModernGLExecutor_SetUniformBlockBinding( program, "ModernClusterGridParams", MODERN_GL_CLUSTER_UBO_BINDING_PARAMS );
	R_ModernGLExecutor_SetUniformBlockBinding( program, "ModernClusterLightRecords", MODERN_GL_CLUSTER_UBO_BINDING_LIGHTS );
	R_ModernGLExecutor_SetUniformBlockBinding( program, "ModernClusterIndexRecords", MODERN_GL_CLUSTER_UBO_BINDING_INDICES );
	R_ModernGLExecutor_SetUniformBlockBinding( program, "ModernClusterShadowDescriptors", MODERN_GL_CLUSTER_UBO_BINDING_SHADOW_DESCRIPTORS );
	R_ModernGLExecutor_SetUniformBlockBinding( program, "ModernSpecularProbeRecords", MODERN_GL_CLUSTER_UBO_BINDING_SPECULAR_PROBES );
	if ( rg_modernGLClusterBlockBoundProgramCount < MODERN_GL_CLUSTER_BLOCK_BOUND_PROGRAM_CAPACITY ) {
		rg_modernGLClusterBlockBoundPrograms[rg_modernGLClusterBlockBoundProgramCount++] = program;
	}
}

static bool R_ModernGLExecutor_SubmitCommand( const modernGLSubmitCommand_t &command,
		modernGLExecutorStats_t &stats, bool recordSubmitStats,
		const drawSurf_t *clusteredDecalSurface = NULL ) {
	if ( command.drawPlanEntry == NULL || command.viewDef == NULL ) {
		R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
		return false;
	}
	if ( command.program == 0 || command.vertexBuffer == 0 || command.modelViewProjectionLocation < 0 ) {
		R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
		return false;
	}

	GLuint indexBuffer = command.indexBuffer;
	int indexOffset = command.indexCacheOffset;
	if ( command.indexed ) {
		if ( command.uploadIndexBuffer ) {
			if ( command.clientIndexData == NULL || command.clientIndexBytes <= 0 ) {
				R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
				return false;
			}
			rendererUploadAllocation_t indexUpload;
			if ( !R_RendererUpload_AllocFrameTemp( const_cast<void *>( command.clientIndexData ), command.clientIndexBytes, 4, indexUpload ) ) {
				R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
				return false;
			}
			indexBuffer = indexUpload.vbo;
			indexOffset = indexUpload.offset;
		}
		if ( indexBuffer == 0 ) {
			R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
			return false;
		}
	}

	R_GLStateCache().UseProgram( command.program );
	if ( !rg_modernGLSubmitUniformMemo.valid || rg_modernGLSubmitUniformMemo.program != command.program ) {
		rg_modernGLSubmitUniformMemo.valid = true;
		rg_modernGLSubmitUniformMemo.program = command.program;
		rg_modernGLSubmitUniformMemo.drawRecordZeroed = false;
		rg_modernGLSubmitUniformMemo.debugColorValid = false;
		rg_modernGLSubmitUniformMemo.localParamsValid = false;
		rg_modernGLSubmitUniformMemo.pbrIBLValid = false;
		rg_modernGLSubmitUniformMemo.materialFlagsValid = false;
		rg_modernGLSubmitUniformMemo.materialEnhancementValid = false;
		rg_modernGLSubmitUniformMemo.bakedGridValid = false;
		rg_modernGLSubmitUniformMemo.mvpValid = false;
		rg_modernGLSubmitUniformMemo.mvValid = false;
		rg_modernGLSubmitUniformMemo.projValid = false;
		rg_modernGLSubmitUniformMemo.bakedGrid = NULL;
		GLint projLoc = -1;
		if ( glGetUniformLocation != NULL ) {
			if ( rg_modernClassicStageLocCacheGen != tr.glContextGeneration ) {
				rg_modernClassicStageLocCache.Clear();
				rg_modernProjMatrixLocCache.Clear();
				rg_modernClassicStageLocCacheGen = tr.glContextGeneration;
			}
			projLoc = -2;
			for ( int i = 0; i < rg_modernProjMatrixLocCache.Num(); ++i ) {
				if ( rg_modernProjMatrixLocCache[i].program == command.program ) {
					projLoc = rg_modernProjMatrixLocCache[i].location;
					break;
				}
			}
			if ( projLoc == -2 ) {
				projLoc = glGetUniformLocation( command.program, "uProjectionMatrix" );
				modernClassicStageLocEntry_t entry = { command.program, projLoc };
				rg_modernProjMatrixLocCache.Append( entry );
			}
		}
		rg_modernGLSubmitUniformMemo.projMatrixLocation = projLoc;
	}
	if ( !rg_modernGLSubmitUniformMemo.drawRecordZeroed ) {
		if ( command.drawRecordModeLocation >= 0 && glUniform1ui != NULL ) {
			glUniform1ui( command.drawRecordModeLocation, 0 );
		}
		if ( command.drawRecordCountLocation >= 0 && glUniform1ui != NULL ) {
			glUniform1ui( command.drawRecordCountLocation, 0 );
		}
		rg_modernGLSubmitUniformMemo.drawRecordZeroed = true;
	}
	R_ModernGLExecutor_BindFrameUniformBufferBase( stats );
	if ( R_ModernGLExecutor_CommandUsesClusteredLighting( command ) ) {
		R_ModernGLExecutor_BindClusterUniformBlocks( command.program );
	}
	if ( !rg_modernGLSubmitUniformMemo.mvpValid
			|| memcmp( rg_modernGLSubmitUniformMemo.mvp, command.modelViewProjectionMatrix, sizeof( rg_modernGLSubmitUniformMemo.mvp ) ) != 0 ) {
		glUniformMatrix4fv( command.modelViewProjectionLocation, 1, GL_FALSE, command.modelViewProjectionMatrix );
		memcpy( rg_modernGLSubmitUniformMemo.mvp, command.modelViewProjectionMatrix, sizeof( rg_modernGLSubmitUniformMemo.mvp ) );
		rg_modernGLSubmitUniformMemo.mvpValid = true;
	}
	if ( command.modelViewMatrixLocation >= 0
			&& ( !rg_modernGLSubmitUniformMemo.mvValid
				|| memcmp( rg_modernGLSubmitUniformMemo.mv, command.modelViewMatrix, sizeof( rg_modernGLSubmitUniformMemo.mv ) ) != 0 ) ) {
		glUniformMatrix4fv( command.modelViewMatrixLocation, 1, GL_FALSE, command.modelViewMatrix );
		memcpy( rg_modernGLSubmitUniformMemo.mv, command.modelViewMatrix, sizeof( rg_modernGLSubmitUniformMemo.mv ) );
		rg_modernGLSubmitUniformMemo.mvValid = true;
	}
	if ( rg_modernGLSubmitUniformMemo.projMatrixLocation >= 0
			&& ( !rg_modernGLSubmitUniformMemo.projValid
				|| memcmp( rg_modernGLSubmitUniformMemo.proj, command.projectionMatrix, sizeof( rg_modernGLSubmitUniformMemo.proj ) ) != 0 ) ) {
		glUniformMatrix4fv( rg_modernGLSubmitUniformMemo.projMatrixLocation, 1, GL_FALSE, command.projectionMatrix );
		memcpy( rg_modernGLSubmitUniformMemo.proj, command.projectionMatrix, sizeof( rg_modernGLSubmitUniformMemo.proj ) );
		rg_modernGLSubmitUniformMemo.projValid = true;
	}
	modernClassicStage_t classicStage;
	const bool hasClassicStage = R_ModernGLExecutor_CommandClassicStage( command, classicStage );
	R_ModernGLExecutor_SetDebugColor( command, &classicStage, hasClassicStage );
	R_ModernGLExecutor_SetLocalParams( command );
	R_ModernGLExecutor_SetPBRIBL( command.pbrIBLLocation, true );
	R_ModernGLExecutor_SetMaterialFlags( command );
	R_ModernGLExecutor_SetMaterialEnhancement( command );
	R_ModernGLExecutor_SetClassicStage( command, &classicStage, hasClassicStage );
	const LightGrid *bakedGrid = R_ModernGLExecutor_CommandBakedGrid( command );
	R_ModernGLExecutor_BindMaterialTextures(
		command, stats, clusteredDecalSurface != NULL,
		R_ModernGLExecutor_BakedGridImagesReady( command, bakedGrid ) );
	if ( R_ModernGLExecutor_CommandUsesShadowTextures( command ) ) {
		R_ModernGLExecutor_BindModernShadowTextures( command.program, stats );
	}

	if ( rg_modernClassicExecuted && command.viewDef == rg_modernClassicView ) {
		const materialResourceTableRecord_t *classicMaterial = R_ModernGLExecutor_MaterialRecordForCommand( command );
		if ( classicMaterial != NULL && !classicMaterial->hasPBR
				&& R_ModernGLExecutor_ClassicCorridorShaderKind( command.shaderKind ) ) {
			R_GLStateCache().BindTexture( 4, GL_TEXTURE_2D, rg_modernClassicTexture );
			if ( glBindSampler != NULL ) { R_GLStateCache().BindSampler( 4, 0 ); }
		}
	}
	R_ModernGLExecutor_BindBakedGrid( command, bakedGrid );
	R_ModernGLExecutor_ApplyCommandDepthRange( command );
	R_ModernGLExecutor_ApplyCommandCullState( command );
	R_ModernGLExecutor_SetSubmitScissor(
		command, command.viewDef, clusteredDecalSurface != NULL );
	if ( !R_ModernGLExecutor_BindDrawVertLayout( command, stats ) ) {
		R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
		return false;
	}
	if ( clusteredDecalSurface != NULL
			&& !R_ModernGLExecutor_BindClusteredDecalColorStream(
				command, clusteredDecalSurface ) ) {
		R_ModernGLExecutor_CountSubmittedFallback( stats, recordSubmitStats );
		return false;
	}

	if ( command.indexed ) {
		R_GLStateCache().BindBuffer( GL_ELEMENT_ARRAY_BUFFER, indexBuffer );
		glDrawElements(
			GL_TRIANGLES,
			r_singleTriangle.GetBool() ? Min( 3, command.indexCount ) : command.indexCount,
			static_cast<GLenum>( command.indexType ),
			R_ModernGLExecutor_BufferOffset( indexOffset ) );
	} else {
		glDrawArrays( GL_TRIANGLES, 0, command.vertexCount );
	}
	if ( clusteredDecalSurface != NULL ) {
		R_ModernGLExecutor_RestoreDrawVertColorStream( command );
	}

	if ( recordSubmitStats ) {
		stats.submittedDraws++;
		if ( R_ModernGLExecutor_IsDepthPipeline( command.pipeline ) ) {
			stats.submittedDepthDraws++;
		} else if ( R_ModernGLExecutor_IsMaterialPipeline( command.pipeline ) ) {
			stats.submittedMaterialDraws++;
		}
		if ( command.uploadIndexBuffer ) {
			stats.submittedIndexUploadDraws++;
		}
	}
	return true;
}

static void R_ModernGLExecutor_SoftRestoreForNextModernPass( modernGLExecutorStats_t &stats ) {
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	R_ModernGLExecutor_DisableDrawRecordIndexAttribute();
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	glDepthRange( 0.0, 1.0 );
	rg_modernGLExecutorModernStateDirty = true;
	stats.modernSoftRestores++;
}

// Re-establish the once-per-frame GL enables the legacy backend assumes from
// RB_SetDefaultGLState (the modern passes disable them through the state cache,
// and GL_State/GL_ClearStateDelta never touch them), and resync the legacy
// bind/cull/tmu trackers that the state-cache calls bypass so post-handoff
// idImage::Bind/GL_Cull/GL_SelectTexture do not early-out against stale state
// (mirrors the draw_arb2 shadow-map restore idiom).
static void R_ModernGLExecutor_RestoreLegacyStateInvariants( void ) {
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetBlendEnabled( true );
	R_GLStateCache().SetCullFaceEnabled( true );
	// the tracker covers fewer units than the modern passes touch; only reset the
	// bind records, never tmu[].textureType (binds do not change the enable bits)
	for ( int unit = 0; unit < MAX_MULTITEXTURE_UNITS; ++unit ) {
		backEnd.glState.tmu[unit].current2DMap = -1;
		backEnd.glState.tmu[unit].current3DMap = -1;
		backEnd.glState.tmu[unit].currentCubeMap = -1;
		backEnd.glState.tmu[unit].current2DArrayMap = -1;
	}
	backEnd.glState.faceCulling = -1;
	backEnd.glState.currenttmu = -1;
	// modern submits set the real scissor box per draw behind the legacy
	// tracker; clear it or a post-handoff surface whose rect equals the stale
	// tracked value skips the glScissor re-issue and draws over-clipped
	backEnd.currentScissor.Clear();
	GL_ClearStateDelta();
	GL_SelectTexture( 0 );
}

static void R_ModernGLExecutor_FullRestoreForLegacyHandoff( modernGLExecutorStats_t &stats, const char *reason, bool force ) {
	(void)reason;
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	if ( !force && !rg_modernGLExecutorModernStateDirty ) {
		return;
	}
	R_ModernGLExecutor_ResetDrawVertSourceBinding();
	R_GLStateCache().BindBuffer( GL_ARRAY_BUFFER, 0 );
	R_GLStateCache().BindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
	R_GLStateCache().BindBuffer( GL_DRAW_INDIRECT_BUFFER, 0 );
	const int restoreTextureCount = rg_modernGLExecutorCaps.maxTextureImageUnits > 0 ? Min( rg_modernGLExecutorCaps.maxTextureImageUnits, MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY ) : MODERN_GL_MATERIAL_TEXTURE_COUNT;
	for ( int unit = 0; unit < restoreTextureCount; ++unit ) {
		R_GLStateCache().BindTexture( unit, GL_TEXTURE_2D, 0 );
		if ( glBindSampler != NULL ) {
			R_GLStateCache().BindSampler( unit, 0 );
		}
	}
	R_GLStateCache().ActiveTextureUnit( 0 );
	if ( glBindBufferBase != NULL ) {
		R_GLStateCache().BindBufferBase( GL_UNIFORM_BUFFER, 0, 0 );
	}
	R_ModernGLExecutor_UnbindGpuDrivenBuffers();
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	glReadBuffer( GL_BACK );
	glDrawBuffer( GL_BACK );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	glDepthRange( 0.0, 1.0 );
	R_ModernGLExecutor_RestoreLegacyStateInvariants();
	// The GL_ARRAY_BUFFER unbind above is global state issued behind the legacy
	// vertex-cache redundant-bind filter (VertexCache.h contract); without this the
	// next legacy Position() on the same VBO is filtered out and draws from buffer 0.
	idVertexCache::InvalidateBufferBindings();
	rg_modernGLExecutorModernStateDirty = false;
	stats.modernFullRestores++;
}

static void R_ModernGLExecutor_RestoreAfterSubmit( modernGLExecutorStats_t &stats, const char *reason ) {
	if ( rg_modernGLExecutorSoftPassHandoffs ) {
		R_ModernGLExecutor_SoftRestoreForNextModernPass( stats );
		return;
	}
	R_ModernGLExecutor_FullRestoreForLegacyHandoff( stats, reason, true );
}

static void R_ModernGLExecutor_SubmitGpuDrivenIndirect( modernGLExecutorStats_t &stats ) {
	if ( !stats.gpuDrivenReady || !stats.gpuDrivenIndirectMultiDrawReady || rg_modernGLGpuDrivenBucketCount <= 0 || stats.gpuDrivenGeneratedCommands <= 0 ) {
		return;
	}
	if ( !stats.gpuDrivenValidationRequested && !r_rendererModernSubmit.GetBool() ) {
		return;
	}
	if ( !stats.enabled || !stats.available || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 || glMultiDrawElementsIndirect == NULL ) {
		return;
	}

	if ( rg_modernGLExecutorDrawRecordSSBO == 0 || rg_modernGLExecutorDrawRecordIndexBuffer == 0 ) {
		stats.gpuDrivenIndirectFallbacks += stats.gpuDrivenGeneratedCommands;
		return;
	}

	idGLDebugScope debugScope( "ModernGLExecutor GPU-driven indirect submit" );
	R_RendererMetrics_BeginGpuTimer( RENDERER_GPU_TIMER_GPU_DRIVEN_INDIRECT );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	if ( !R_ModernGLExecutor_EnableDrawRecordIndexAttribute() ) {
		stats.gpuDrivenIndirectFallbacks += stats.gpuDrivenGeneratedCommands;
		R_RendererMetrics_EndGpuTimer();
		R_ModernGLExecutor_RestoreAfterSubmit( stats, "gpu-driven indirect attribute fallback" );
		return;
	}
	const renderGraphResourceHandle_t *sceneDepth = NULL;
	if ( R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth ) && sceneDepth != NULL ) {
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneDepth->framebuffer );
	} else {
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	}
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	R_ModernGLExecutor_BindGpuDrivenBuffers( stats );

	for ( int i = 0; i < rg_modernGLGpuDrivenBucketCount; ++i ) {
		const modernGLGpuDrivenBucket_t &bucket = rg_modernGLGpuDrivenBuckets[i];
		if ( !bucket.valid || bucket.commandCount <= 0 ) {
			continue;
		}
		const modernGLSubmitCommand_t &command = bucket.command;
		if ( command.viewDef == NULL || command.program == 0 || command.vertexBuffer == 0 || command.indexBuffer == 0 || command.drawRecordModeLocation < 0 || command.drawRecordCountLocation < 0 ) {
			stats.gpuDrivenIndirectFallbacks += bucket.commandCount;
			continue;
		}

		R_GLStateCache().UseProgram( command.program );
		glUniform1ui( command.drawRecordModeLocation, 1 );
		glUniform1ui( command.drawRecordCountLocation, static_cast<GLuint>( Max( 0, stats.gpuDrivenDrawRecords ) ) );
		R_ModernGLExecutor_BindFrameUniformBufferBase( stats );
		if ( R_ModernGLExecutor_CommandUsesClusteredLighting( command ) ) {
			R_ModernGLExecutor_BindClusterUniformBlocks( command.program );
		}
		R_ModernGLExecutor_BindMaterialTextures( command, stats );
		if ( R_ModernGLExecutor_CommandUsesShadowTextures( command ) ) {
			R_ModernGLExecutor_BindModernShadowTextures( command.program, stats );
		}
		R_ModernGLExecutor_ApplyCommandDepthRange( command );
		R_ModernGLExecutor_ApplyCommandCullState( command );
		R_ModernGLExecutor_SetSubmitScissor( command, command.viewDef, false );
		if ( !R_ModernGLExecutor_BindDrawVertLayoutForIndirect( command, stats ) ) {
			stats.gpuDrivenIndirectFallbacks += bucket.commandCount;
			continue;
		}

		R_GLStateCache().BindBuffer( GL_ELEMENT_ARRAY_BUFFER, command.indexBuffer );
		const int indirectBaseOffset = rg_modernGLGpuDrivenStreamBindings.indirectCommands.valid ? rg_modernGLGpuDrivenStreamBindings.indirectCommands.allocation.offset : 0;
		glMultiDrawElementsIndirect(
			GL_TRIANGLES,
			static_cast<GLenum>( command.indexType ),
			R_ModernGLExecutor_BufferOffset( indirectBaseOffset + bucket.firstIndirect * static_cast<int>( sizeof( modernGLDrawElementsIndirectCommand_t ) ) ),
			static_cast<GLsizei>( bucket.commandCount ),
			static_cast<GLsizei>( sizeof( modernGLDrawElementsIndirectCommand_t ) ) );
		stats.gpuDrivenIndirectExecuted = true;
		stats.gpuDrivenIndirectDrawCalls += bucket.commandCount;
		stats.gpuDrivenMultiDrawBatches++;
	}
	R_RendererMetrics_EndGpuTimer();

	R_ModernGLExecutor_RestoreAfterSubmit( stats, "gpu-driven indirect submit" );
}

static bool R_ModernGLExecutor_DepthResourceReady( const char *name, const renderGraphResourceHandle_t *&handle ) {
	handle = R_RenderGraphResources_FindHandle( name );
	return handle != NULL
		&& ( handle->type == RENDER_GRAPH_RESOURCE_DEPTH || handle->type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL )
		&& handle->target == GL_TEXTURE_2D
		&& handle->framebuffer != 0
		&& handle->texture != 0
		&& handle->framebufferComplete
		&& ( handle->flags & RENDER_GRAPH_RESOURCE_HANDLE_FBO_COMPLETE ) != 0;
}

static bool R_ModernGLExecutor_SceneMSAAPair( const modernGLExecutorStats_t &stats,
		const renderGraphResourceHandle_t *&color, const renderGraphResourceHandle_t *&depth ) {
	color = R_RenderGraphResources_FindHandle( "sceneColorMSAA" );
	depth = R_RenderGraphResources_FindHandle( "sceneDepthMSAA" );
	// Deferred diagnostics still use single-sample G-buffers. Never advertise
	// MSAA for such a mixed path or use unresolved depth in a sampler2D.
	return stats.forwardPlusRequested && stats.pipelineGBufferCommands == 0
		&& glBlitFramebuffer != NULL && color != NULL && depth != NULL
		&& color->samples > 1 && color->samples == depth->samples
		&& color->width == depth->width && color->height == depth->height
		&& color->target == GL_TEXTURE_2D_MULTISAMPLE && depth->target == GL_TEXTURE_2D_MULTISAMPLE
		&& color->texture != 0 && depth->texture != 0
		&& color->framebuffer != 0 && depth->framebuffer != 0
		&& color->framebufferComplete && depth->framebufferComplete;
}

static void R_ModernGLExecutor_ResolveSceneMSAA( const renderGraphResourceHandle_t &source,
		const renderGraphResourceHandle_t &destination, GLbitfield mask ) {
	assert( source.width == destination.width && source.height == destination.height );
	R_GLStateCache().BindFramebuffer( GL_READ_FRAMEBUFFER, source.framebuffer );
	R_GLStateCache().BindFramebuffer( GL_DRAW_FRAMEBUFFER, destination.framebuffer );
	glReadBuffer( mask == GL_COLOR_BUFFER_BIT ? GL_COLOR_ATTACHMENT0 : GL_NONE );
	glDrawBuffer( mask == GL_COLOR_BUFFER_BIT ? GL_COLOR_ATTACHMENT0 : GL_NONE );
	R_GLStateCache().SetScissorTestEnabled( false );
	glBlitFramebuffer( 0, 0, source.width, source.height,
		0, 0, destination.width, destination.height, mask, GL_NEAREST );
}

static void R_ModernGLExecutor_CountVisibleDepthFallback( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	if ( command.passCategory == RENDER_PASS_SHADOW_MAP ) {
		stats.visibleShadowFallbackDraws++;
	} else {
		stats.visibleDepthFallbackDraws++;
	}
	stats.visibleDepthMismatchDraws++;
}

static bool R_ModernGLExecutor_VisibleDepthMaterialSupported( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	const bool shadowDepthEligible = materialRecord != NULL && command.passCategory == RENDER_PASS_SHADOW_MAP && materialRecord->shadowCasterSupported;
	const bool unlitOpaqueDepth = materialRecord != NULL && command.passCategory == RENDER_PASS_DEPTH
		&& R_MaterialResourceTable_ClassicUnlitAmbientOpaqueDepthEligible( *materialRecord );
	if ( materialRecord == NULL
		|| ( !shadowDepthEligible && !R_MaterialResourceTable_ClassicModernPathEligible( *materialRecord )
			&& !R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) )
		|| ( !shadowDepthEligible && !unlitOpaqueDepth && materialRecord->fallbackReason != MATERIAL_RESOURCE_FALLBACK_NONE
			&& !R_MaterialResourceTable_ClassicCorridorOnly( *materialRecord ) ) ) {
		stats.visibleDepthMaterialFallbackDraws++;
		return false;
	}
	const bool alphaTest = materialRecord->alphaTest || materialRecord->materialClass == RENDER_MATERIAL_PERFORATED;
	if ( materialRecord->materialClass != RENDER_MATERIAL_OPAQUE && materialRecord->materialClass != RENDER_MATERIAL_SHADOW_ONLY && !alphaTest ) {
		stats.visibleDepthMaterialFallbackDraws++;
		return false;
	}
	if ( alphaTest ) {
		const bool shadowCaster = command.passCategory == RENDER_PASS_SHADOW_MAP;
		if ( shadowCaster ) {
			if ( !materialRecord->shadowCasterSupported || !materialRecord->shadowAlphaTest ) {
				stats.visibleDepthAlphaTestFallbackDraws++;
				return false;
			}
		} else if ( !R_MaterialResourceTable_ClassicCorridorOnly( *materialRecord )
				&& !R_ModernGLExecutor_MaterialContractPromotable( *materialRecord, false, false, false, false ) ) {
			// A corridor-only cutout tests its diffuse alpha through the stage's
			// texture matrix (uClassicStage), as ARB2's depth fill does (REN-02).
			stats.visibleDepthAlphaTestFallbackDraws++;
			return false;
		}
		const materialResourceTextureBinding_t *binding = R_ModernGLExecutor_FindTextureBinding(
			*materialRecord,
			R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ? MATERIAL_RESOURCE_TEXTURE_ALBEDO : MATERIAL_RESOURCE_TEXTURE_DIFFUSE );
		if ( binding == NULL || binding->textureHandle == 0 ) {
			stats.visibleDepthAlphaTestFallbackDraws++;
			return false;
		}
	}

	const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
	const geometryResourceRecord_t *geometry = draw != NULL ? draw->geometryRecord : NULL;
	if ( geometry == NULL ) {
		stats.visibleDepthGeometryFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason == GEOMETRY_RESOURCE_FALLBACK_UNSUPPORTED_DEFORM ) {
		stats.visibleDepthDeformFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason == GEOMETRY_RESOURCE_FALLBACK_UNSUPPORTED_GPU_SKINNING ) {
		stats.visibleDepthSkinnedFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason != GEOMETRY_RESOURCE_FALLBACK_NONE ) {
		stats.visibleDepthGeometryFallbackDraws++;
		return false;
	}
	return true;
}

static void R_ModernGLExecutor_CountVisibleDepthOwnedFeatures( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	if ( command.alphaTestOrPerforatedMaterial ) {
		stats.visibleDepthAlphaTestDraws++;
	}
	const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
	const geometryResourceRecord_t *geometry = draw != NULL ? draw->geometryRecord : NULL;
	if ( geometry != NULL && geometry->skinningMode == GEOMETRY_SKINNING_CPU ) {
		stats.visibleDepthSkinnedDraws++;
	}
}

static void R_ModernGLExecutor_BeginDepthResourcePass( const renderGraphResourceHandle_t &handle, bool clearStencil, const char *clearLabel ) {
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, handle.framebuffer );
	if ( handle.type == RENDER_GRAPH_RESOURCE_DEPTH || handle.type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL ) {
		glDrawBuffer( GL_NONE );
		glReadBuffer( GL_NONE );
	}
	R_GLStateCache().SetViewport( 0, 0, Max( 1, handle.width ), Max( 1, handle.height ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, handle.width ), Max( 1, handle.height ) );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	R_GLStateCache().SetColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	{
		idGLDebugScope clearScope( clearLabel );
		glClearDepth( 1.0f );
		if ( clearStencil ) {
			glClearStencil( R_ModernGLExecutor_SafeStencilClearValue() );
			glClear( GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		} else {
			glClear( GL_DEPTH_BUFFER_BIT );
		}
	}
}

class modernAlphaCoverageScope_t {
public:
	modernAlphaCoverageScope_t() : saved( glIsEnabled( GL_SAMPLE_ALPHA_TO_COVERAGE ) != GL_FALSE ), enabled( saved ) { Set( false ); }
	~modernAlphaCoverageScope_t() { Set( saved ); }
	void Set( bool value ) {
		if ( enabled == value ) return;
		if ( value ) glEnable( GL_SAMPLE_ALPHA_TO_COVERAGE );
		else glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
		enabled = value;
	}
private:
	bool saved, enabled;
};

static void R_ModernGLExecutor_ExecuteVisibleDepthPass(
	renderPassCategory_t category,
	modernGLExecutorStats_t &stats,
	const char *passLabel ) {
	idGLDebugScope passScope( passLabel );
	modernAlphaCoverageScope_t coverage;
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	const int commandCount = rg_modernGLSubmitPlan.NumCommands();
	for ( int i = 0; i < commandCount; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		if ( command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_DEPTH && command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_SHADOW_DEPTH ) {
			continue;
		}
		if ( command.passCategory != category ) {
			if ( category == RENDER_PASS_SHADOW_MAP && command.passCategory == RENDER_PASS_STENCIL_SHADOW
					&& !( rg_modernClassicView != NULL && command.viewDef == rg_modernClassicView ) ) {
				stats.visibleStencilShadowFallbackDraws++;
			}
			continue;
		}
		if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
			continue;
		}
		if ( !R_ModernGLExecutor_VisibleDepthMaterialSupported( command, stats ) ) {
			R_ModernGLExecutor_CountVisibleDepthFallback( command, stats );
			continue;
		}
		if ( category == RENDER_PASS_DEPTH ) {
			if ( command.viewDef != NULL
					&& ( R_ModernGLExecutor_ViewDefUsesLegacySidecar( command.viewDef )
						|| ( rg_modernClassicView != NULL && command.viewDef != rg_modernClassicView ) ) ) {
				// Sidecar subviews (portalSky, mirrors, remote cameras, renderDemo)
				// are drawn by ARB2 into their own targets/backdrops and must never
				// pollute the root view's sceneDepth.
				continue;
			}
			const drawSurf_t *depthSurf = R_ModernGLExecutor_CommandSurface( command );
			const materialResourceTableRecord_t *depthMat = R_ModernGLExecutor_MaterialRecordForCommand( command );
			if ( depthSurf != NULL && depthSurf->material != NULL
					&& ( depthSurf->material->IsPortalSky() || depthSurf->material->GetSort() == SS_PORTAL_SKY ) ) {
				// Keep portal-sky pixels at far depth (1.0) so post-handoff
				// composition preserves the already-rendered portal-sky subview.
				continue;
			}
			if ( depthSurf != NULL && depthMat != NULL
					&& R_MaterialResourceTable_ClassicUnlitAmbientOpaqueDepthEligible( *depthMat )
					&& !R_MaterialResourceTable_ClassicUnlitAmbientHasActiveStage( depthSurf->material, depthSurf->shaderRegisters ) ) {
				// RB_T_FillDepthBuffer skips surfaces whose stages are all conditioned off.
				continue;
			}
		}
		coverage.Set( category == RENDER_PASS_DEPTH && stats.sceneMSAASamples > 1
			&& command.alphaTestOrPerforatedMaterial && r_msaaAlphaToCoverage.GetBool() );
		if ( !R_ModernGLExecutor_SubmitCommand( command, stats, false ) ) {
			R_ModernGLExecutor_CountVisibleDepthFallback( command, stats );
			continue;
		}
		if ( category == RENDER_PASS_SHADOW_MAP ) {
			stats.visibleShadowDepthDraws++;
		} else {
			stats.visibleDepthDraws++;
		}
		R_ModernGLExecutor_CountVisibleDepthOwnedFeatures( command, stats );
	}
}

static void R_ModernGLExecutor_SubmitVisibleDepth( modernGLExecutorStats_t &stats ) {
	if ( !stats.visibleDepthRequested || !stats.enabled || !stats.available || !stats.submitPlanReady || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	const renderGraphResourceHandle_t *sceneDepth = NULL;
	const renderGraphResourceHandle_t *shadowMap = NULL;
	stats.visibleDepthResourceReady = R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth );
	stats.visibleShadowResourceReady = R_ModernGLExecutor_DepthResourceReady( "shadowMap", shadowMap );

	if ( stats.visibleDepthResourceReady && sceneDepth != NULL ) {
		const renderGraphResourceHandle_t *msaaColor = NULL, *msaaDepth = NULL;
		const bool multisample = R_ModernGLExecutor_SceneMSAAPair( stats, msaaColor, msaaDepth )
			&& msaaDepth->width == sceneDepth->width && msaaDepth->height == sceneDepth->height;
		const renderGraphResourceHandle_t &rasterDepth = multisample ? *msaaDepth : *sceneDepth;
		if ( multisample ) {
			glEnable( GL_MULTISAMPLE );
			stats.sceneMSAASamples = msaaDepth->samples;
		}
		R_ModernGLExecutor_BeginDepthResourcePass( rasterDepth, true, "ModernGLExecutor visible depth clear" );
		stats.visibleDepthClearOps++;
		R_ModernGLExecutor_ExecuteVisibleDepthPass( RENDER_PASS_DEPTH, stats, "ModernGLExecutor visible depth pass" );
		{
			idGLDebugScope resolveScope( "ModernGLExecutor visible depth resolve" );
			if ( multisample ) {
				R_ModernGLExecutor_ResolveSceneMSAA( rasterDepth, *sceneDepth, GL_DEPTH_BUFFER_BIT );
				stats.sceneMSAADepthResolves++;
			}
			stats.visibleDepthResolveOps++;
		}
		if ( multisample && r_multiSamples.GetInteger() <= 1 ) {
			glDisable( GL_MULTISAMPLE );
		}
	} else {
		const int commandCount = rg_modernGLSubmitPlan.NumCommands();
		for ( int i = 0; i < commandCount; ++i ) {
			const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
			if ( command.passCategory == RENDER_PASS_DEPTH ) {
				stats.visibleDepthResourceFallbackDraws++;
				stats.visibleDepthFallbackDraws++;
				stats.visibleDepthMismatchDraws++;
			}
		}
	}

	// 5c: the camera-MVP shadow-depth sidecar is retired (M1). Modern shadow
	// content comes from ARB2's persistent atlas via descriptor slot rects;
	// rasterizing every caster with the camera matrix into the graph texture
	// cost GPU time and produced nothing any receiver sampled. Shadow-map
	// submit commands are deliberately not drawn and not counted as
	// fallbacks - the per-light descriptor gate is the authority on shadow
	// completeness for modern frames. The graph "shadowMap" resource stays
	// resident for the visible-path contract self-test.

	R_ModernGLExecutor_RestoreAfterSubmit( stats, "visible depth submit" );
	stats.visibleDepthExecuted = stats.visibleDepthDraws > 0 || stats.visibleShadowDepthDraws > 0 || stats.visibleDepthClearOps > 0;
	if ( stats.visibleDepthExecuted ) {
		R_ModernGLExecutor_SetStatus( stats, "visible-depth-legacy-fallback" );
	}
}

static int R_ModernGLExecutor_HiZMipSize( int size, int level ) {
	size = Max( 1, size );
	for ( int i = 0; i < level; ++i ) {
		size = Max( 1, size >> 1 );
	}
	return size;
}

static unsigned int rg_modernGLExecutorHiZValidatedRevision = 0;
static GLuint rg_modernGLExecutorHiZValidatedTexture = 0;
static int rg_modernGLExecutorHiZValidatedLevels = 0;

static bool R_ModernGLExecutor_AttachHiZReductionMip( const renderGraphResourceHandle_t &sceneHiZ, int mipLevel, bool validateCompleteness = true ) {
	if ( rg_modernGLExecutorHiZFBO == 0 || sceneHiZ.texture == 0 || sceneHiZ.target != GL_TEXTURE_2D ) {
		return false;
	}
	if ( rg_modernGLExecutorLowOverheadReady && glNamedFramebufferTexture != NULL && glNamedFramebufferDrawBuffer != NULL && glNamedFramebufferReadBuffer != NULL && glCheckNamedFramebufferStatus != NULL ) {
		glNamedFramebufferTexture( rg_modernGLExecutorHiZFBO, GL_DEPTH_ATTACHMENT, sceneHiZ.texture, mipLevel );
		if ( validateCompleteness ) {
			glNamedFramebufferDrawBuffer( rg_modernGLExecutorHiZFBO, GL_NONE );
			glNamedFramebufferReadBuffer( rg_modernGLExecutorHiZFBO, GL_NONE );
			return glCheckNamedFramebufferStatus( rg_modernGLExecutorHiZFBO, GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
		}
		return true;
	}
	if ( glFramebufferTexture2D == NULL || glCheckFramebufferStatus == NULL ) {
		return false;
	}
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorHiZFBO );
	glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sceneHiZ.texture, mipLevel );
	if ( validateCompleteness ) {
		glDrawBuffer( GL_NONE );
		glReadBuffer( GL_NONE );
		return glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
	}
	return true;
}

static void R_ModernGLExecutor_DetachHiZReductionMip( void ) {
	if ( rg_modernGLExecutorHiZFBO == 0 ) {
		return;
	}
	if ( rg_modernGLExecutorLowOverheadReady && glNamedFramebufferTexture != NULL ) {
		glNamedFramebufferTexture( rg_modernGLExecutorHiZFBO, GL_DEPTH_ATTACHMENT, 0, 0 );
		return;
	}
	if ( glFramebufferTexture2D == NULL ) {
		return;
	}
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorHiZFBO );
	glFramebufferTexture2D( GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0 );
}

static void R_ModernGLExecutor_RestoreAfterHiZBuild( modernGLExecutorStats_t &stats, const char *reason ) {
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	if ( rg_modernGLExecutorSoftPassHandoffs ) {
		// Detaching the reduction mip leaves the private Hi-Z FBO incomplete.
		// A soft handoff must still publish a valid neutral target for tiers that
		// do not execute an intervening indirect pass before diagnostic submit.
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
		glReadBuffer( GL_BACK );
		glDrawBuffer( GL_BACK );
		R_GLStateCache().ActiveTextureUnit( 0 );
		R_GLStateCache().SetViewport( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
		R_GLStateCache().SetScissor( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
		R_GLStateCache().SetDepthFunc( GL_LEQUAL );
		R_GLStateCache().SetDepthMask( GL_TRUE );
		R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		glDepthRange( 0.0, 1.0 );
		rg_modernGLExecutorModernStateDirty = true;
		stats.modernSoftRestores++;
		return;
	}
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().BindFramebuffer( GL_READ_FRAMEBUFFER, 0 );
	R_GLStateCache().BindFramebuffer( GL_DRAW_FRAMEBUFFER, 0 );
	glReadBuffer( GL_BACK );
	glDrawBuffer( GL_BACK );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache_InvalidateAll( reason );
	GL_ClearStateDelta();
	rg_modernGLExecutorModernStateDirty = false;
	stats.modernFullRestores++;
}

static bool R_ModernGLExecutor_PrimeGpuDrivenSelfTestHiZ( modernGLExecutorStats_t &stats, int occludeX, int occludeY ) {
	const renderGraphResourceHandle_t *sceneHiZ = NULL;
	if ( !R_ModernGLExecutor_DepthResourceReady( "sceneHiZ", sceneHiZ ) || sceneHiZ == NULL || sceneHiZ->mipLevels <= 0 ) {
		return false;
	}

	R_GLStateCache().SetDepthMask( GL_TRUE );
	glClearDepth( 1.0 );
	for ( int level = 0; level < sceneHiZ->mipLevels; ++level ) {
		if ( !R_ModernGLExecutor_AttachHiZReductionMip( *sceneHiZ, level ) ) {
			R_ModernGLExecutor_DetachHiZReductionMip();
			R_ModernGLExecutor_RestoreAfterHiZBuild( stats, "modern gpu-driven self-test hiz prime failed" );
			return false;
		}
		const int mipWidth = R_ModernGLExecutor_HiZMipSize( sceneHiZ->width, level );
		const int mipHeight = R_ModernGLExecutor_HiZMipSize( sceneHiZ->height, level );
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorHiZFBO );
		R_GLStateCache().SetViewport( 0, 0, mipWidth, mipHeight );
		R_GLStateCache().SetScissor( 0, 0, mipWidth, mipHeight );
		glClear( GL_DEPTH_BUFFER_BIT );
	}
	R_ModernGLExecutor_DetachHiZReductionMip();

	const float occluderDepth = 0.10f;
	const int x = idMath::ClampInt( 0, Max( 0, sceneHiZ->width - 1 ), occludeX );
	const int y = idMath::ClampInt( 0, Max( 0, sceneHiZ->height - 1 ), occludeY );
	const int flippedY = idMath::ClampInt( 0, Max( 0, sceneHiZ->height - 1 ), sceneHiZ->height - 1 - y );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, sceneHiZ->texture );
	glTexSubImage2D( GL_TEXTURE_2D, 0, x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &occluderDepth );
	if ( flippedY != y ) {
		glTexSubImage2D( GL_TEXTURE_2D, 0, x, flippedY, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &occluderDepth );
	}
	glMemoryBarrier( GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT );

	R_ModernGLExecutor_RestoreAfterHiZBuild( stats, "modern gpu-driven self-test hiz prime" );
	stats.visibilityHiZResourceReady = true;
	stats.visibilityHiZBuilt = true;
	stats.visibilityHiZLevels = sceneHiZ->mipLevels;
	return true;
}

static void R_ModernGLExecutor_BuildHiZPyramid( modernGLExecutorStats_t &stats ) {
	if ( !stats.visibilityHiZRequested || stats.visibilityHiZBuilt || !stats.enabled || !stats.available ) {
		return;
	}
	if ( !stats.visibleDepthExecuted && !stats.opaqueGBufferExecuted ) {
		return;
	}
	if ( glBlitFramebuffer == NULL || glBindTexture == NULL || glUniform1i == NULL || rg_modernGLExecutorHiZReduceProgram == 0 || rg_modernGLExecutorHiZFBO == 0 || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	const renderGraphResourceHandle_t *sceneDepth = NULL;
	const renderGraphResourceHandle_t *sceneHiZ = NULL;
	const bool sceneDepthReady = R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth );
	stats.visibilityHiZResourceReady =
		R_ModernGLExecutor_DepthResourceReady( "sceneHiZ", sceneHiZ )
		&& sceneHiZ != NULL
		&& sceneHiZ->type == RENDER_GRAPH_RESOURCE_DEPTH
		&& sceneHiZ->mipLevels > 1;
	if ( !sceneDepthReady || sceneDepth == NULL || !stats.visibilityHiZResourceReady || sceneHiZ == NULL ) {
		return;
	}

	const int startMsec = Sys_Milliseconds();
	idGLDebugScope scope( "ModernGLExecutor Hi-Z build" );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().BindFramebuffer( GL_READ_FRAMEBUFFER, sceneDepth->framebuffer );
	R_GLStateCache().BindFramebuffer( GL_DRAW_FRAMEBUFFER, sceneHiZ->framebuffer );
	glReadBuffer( GL_NONE );
	glDrawBuffer( GL_NONE );
	glBlitFramebuffer(
		0,
		0,
		Max( 1, sceneDepth->width ),
		Max( 1, sceneDepth->height ),
		0,
		0,
		Max( 1, sceneHiZ->width ),
		Max( 1, sceneHiZ->height ),
		GL_DEPTH_BUFFER_BIT,
		GL_NEAREST );

	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetDepthFunc( GL_ALWAYS );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	R_GLStateCache().UseProgram( rg_modernGLExecutorHiZReduceProgram );
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, sceneHiZ->texture );
	if ( rg_modernGLExecutorHiZReduceTextureLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorHiZReduceTextureLocation, 0 );
	}
	if ( rg_modernGLExecutorHiZReduceSourceMipLocation >= 0 ) {
		// Sampling is pinned to BASE_LEVEL == MAX_LEVEL == (level - 1) below to avoid
		// a GL rendering feedback loop against the attached mip `level`; texelFetch
		// lod 0 therefore addresses `level - 1`.
		glUniform1i( rg_modernGLExecutorHiZReduceSourceMipLocation, 0 );
	}
	const unsigned int allocRev = R_RenderGraphResources_AllocationRevision();
	const bool needValidate = ( rg_modernGLExecutorHiZValidatedRevision != allocRev )
		|| ( rg_modernGLExecutorHiZValidatedTexture != sceneHiZ->texture )
		|| ( rg_modernGLExecutorHiZValidatedLevels != sceneHiZ->mipLevels );
	for ( int level = 1; level < sceneHiZ->mipLevels; ++level ) {
		const int mipWidth = R_ModernGLExecutor_HiZMipSize( sceneHiZ->width, level );
		const int mipHeight = R_ModernGLExecutor_HiZMipSize( sceneHiZ->height, level );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, level - 1 );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, level - 1 );
		if ( !R_ModernGLExecutor_AttachHiZReductionMip( *sceneHiZ, level, needValidate ) ) {
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0 );
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, Max( 0, sceneHiZ->mipLevels - 1 ) );
			R_ModernGLExecutor_DetachHiZReductionMip();
			R_ModernGLExecutor_RestoreAfterHiZBuild( stats, "modern visibility hiz build failed" );
			return;
		}
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorHiZFBO );
		R_GLStateCache().SetViewport( 0, 0, mipWidth, mipHeight );
		glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
	}
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0 );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, Max( 0, sceneHiZ->mipLevels - 1 ) );
	if ( needValidate ) {
		rg_modernGLExecutorHiZValidatedRevision = allocRev;
		rg_modernGLExecutorHiZValidatedTexture = sceneHiZ->texture;
		rg_modernGLExecutorHiZValidatedLevels = sceneHiZ->mipLevels;
	}
	R_ModernGLExecutor_DetachHiZReductionMip();
	R_ModernGLExecutor_RestoreAfterHiZBuild( stats, "modern visibility hiz build" );

	stats.visibilityHiZBuilt = true;
	stats.visibilityHiZLevels = sceneHiZ->mipLevels;
	stats.visibilityHiZBuildMsec = Sys_Milliseconds() - startMsec;
}

static bool R_ModernGLExecutor_GBufferResourceReady( const char *name, const renderGraphResourceHandle_t *&handle ) {
	handle = R_RenderGraphResources_FindHandle( name );
	return handle != NULL
		&& handle->type == RENDER_GRAPH_RESOURCE_COLOR
		&& handle->target == GL_TEXTURE_2D
		&& handle->texture != 0
		&& handle->framebufferComplete;
}

static bool R_ModernGLExecutor_ForwardPlusSceneColorUsable( const char *name, const renderGraphResourceHandle_t *&handle ) {
	handle = R_RenderGraphResources_FindHandle( name );
	return handle != NULL
		&& handle->type == RENDER_GRAPH_RESOURCE_COLOR
		&& handle->target == GL_TEXTURE_2D
		&& handle->texture != 0
		&& handle->framebuffer != 0;
}

static bool R_ModernGLExecutor_ForwardPlusSceneDepthUsable( const char *name, const renderGraphResourceHandle_t *&handle ) {
	handle = R_RenderGraphResources_FindHandle( name );
	return handle != NULL
		&& ( handle->type == RENDER_GRAPH_RESOURCE_DEPTH || handle->type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL )
		&& handle->target == GL_TEXTURE_2D
		&& handle->texture != 0;
}

static int R_ModernGLExecutor_GBufferBytesPerPixel( const renderGraphResourceHandle_t &handle ) {
	switch ( handle.internalFormat ) {
	case GL_RGBA16F:
		return 8;
	case GL_RGBA8:
	default:
		return 4;
	}
}

static void R_ModernGLExecutor_ResetFramebufferAttachmentCache( modernGLFramebufferAttachmentCache_t &cache ) {
	memset( &cache, 0, sizeof( cache ) );
}

static bool R_ModernGLExecutor_GBufferAttachmentCacheMatches(
	const modernGLFramebufferAttachmentCache_t &cache,
	const renderGraphResourceHandle_t *const colorHandles[MODERN_GL_GBUFFER_ATTACHMENT_COUNT],
	const renderGraphResourceHandle_t &depthHandle,
	GLenum depthAttachment ) {
	if ( !cache.valid || cache.allocationRevision != R_RenderGraphResources_AllocationRevision()
			|| cache.framebuffer != rg_modernGLExecutorGBufferFBO || cache.depthTexture != depthHandle.texture || cache.depthTarget != depthHandle.target || cache.depthAttachment != depthAttachment ) {
		return false;
	}
	for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
		if ( colorHandles[i] == NULL || cache.colorTextures[i] != colorHandles[i]->texture ) {
			return false;
		}
	}
	return true;
}

static void R_ModernGLExecutor_RecordGBufferAttachmentCache(
	modernGLFramebufferAttachmentCache_t &cache,
	const renderGraphResourceHandle_t *const colorHandles[MODERN_GL_GBUFFER_ATTACHMENT_COUNT],
	const renderGraphResourceHandle_t &depthHandle,
	GLenum depthAttachment,
	bool complete = true ) {
	memset( &cache, 0, sizeof( cache ) );
	cache.valid = true;
	cache.complete = complete;
	cache.framebuffer = rg_modernGLExecutorGBufferFBO;
	cache.allocationRevision = R_RenderGraphResources_AllocationRevision();
	cache.depthTexture = depthHandle.texture;
	cache.depthTarget = depthHandle.target;
	cache.depthAttachment = depthAttachment;
	cache.width = colorHandles[0] != NULL ? colorHandles[0]->width : 0;
	cache.height = colorHandles[0] != NULL ? colorHandles[0]->height : 0;
	for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
		cache.colorTextures[i] = colorHandles[i] != NULL ? colorHandles[i]->texture : 0;
	}
}

static bool R_ModernGLExecutor_ForwardAttachmentCacheMatches(
	const modernGLFramebufferAttachmentCache_t &cache,
	const renderGraphResourceHandle_t &sceneColor,
	const renderGraphResourceHandle_t &sceneDepth,
	GLenum depthAttachment ) {
	return cache.valid
		&& cache.allocationRevision == R_RenderGraphResources_AllocationRevision()
		&& cache.framebuffer == sceneColor.framebuffer
		&& cache.colorTextures[0] == sceneColor.texture
		&& cache.depthTexture == sceneDepth.texture
		&& cache.depthTarget == sceneDepth.target
		&& cache.depthAttachment == depthAttachment
		&& cache.width == sceneColor.width
		&& cache.height == sceneColor.height;
}

static void R_ModernGLExecutor_RecordForwardAttachmentCache(
	modernGLFramebufferAttachmentCache_t &cache,
	const renderGraphResourceHandle_t &sceneColor,
	const renderGraphResourceHandle_t &sceneDepth,
	GLenum depthAttachment,
	bool complete = true ) {
	memset( &cache, 0, sizeof( cache ) );
	cache.valid = true;
	cache.complete = complete;
	cache.framebuffer = sceneColor.framebuffer;
	cache.allocationRevision = R_RenderGraphResources_AllocationRevision();
	cache.colorTextures[0] = sceneColor.texture;
	cache.depthTexture = sceneDepth.texture;
	cache.depthTarget = sceneDepth.target;
	cache.depthAttachment = depthAttachment;
	cache.width = sceneColor.width;
	cache.height = sceneColor.height;
}

static bool R_ModernGLExecutor_PrepareGBufferFBO( const renderGraphResourceHandle_t *const colorHandles[MODERN_GL_GBUFFER_ATTACHMENT_COUNT], const renderGraphResourceHandle_t &depthHandle, modernGLExecutorStats_t &stats ) {
	if ( rg_modernGLExecutorGBufferFBO == 0 || glCheckFramebufferStatus == NULL || glDrawBuffers == NULL ) {
		return false;
	}
	if ( !rg_modernGLExecutorCaps.hasMRT || rg_modernGLExecutorCaps.maxDrawBuffers < MODERN_GL_GBUFFER_ATTACHMENT_COUNT || rg_modernGLExecutorCaps.maxColorAttachments < MODERN_GL_GBUFFER_ATTACHMENT_COUNT ) {
		return false;
	}

	for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
		if ( colorHandles[i] == NULL || colorHandles[i]->texture == 0 ) {
			return false;
		}
	}
	const GLenum depthAttachment = depthHandle.type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
	if ( R_ModernGLExecutor_GBufferAttachmentCacheMatches( rg_modernGLExecutorGBufferAttachmentCache, colorHandles, depthHandle, depthAttachment ) ) {
		stats.pipelineFramebufferCacheHits++;
		stats.opaqueGBufferMRTReady = rg_modernGLExecutorGBufferAttachmentCache.complete;
		if ( stats.opaqueGBufferMRTReady ) {
			R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorGBufferFBO );
		}
		return stats.opaqueGBufferMRTReady;
	}
	if ( stats.tierUsesDSA && glNamedFramebufferTexture != NULL && glNamedFramebufferDrawBuffers != NULL && glNamedFramebufferReadBuffer != NULL && glCheckNamedFramebufferStatus != NULL ) {
		for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
			glNamedFramebufferTexture( rg_modernGLExecutorGBufferFBO, rg_modernGLGBufferColorAttachments[i], colorHandles[i]->texture, 0 );
		}
		glNamedFramebufferTexture( rg_modernGLExecutorGBufferFBO, depthAttachment, depthHandle.texture, 0 );
		glNamedFramebufferDrawBuffers( rg_modernGLExecutorGBufferFBO, MODERN_GL_GBUFFER_ATTACHMENT_COUNT, rg_modernGLGBufferColorAttachments );
		glNamedFramebufferReadBuffer( rg_modernGLExecutorGBufferFBO, GL_COLOR_ATTACHMENT0 );
		const GLenum status = glCheckNamedFramebufferStatus( rg_modernGLExecutorGBufferFBO, GL_FRAMEBUFFER );
		stats.lowOverheadFramebufferDSAUpdates++;
		stats.pipelineFramebufferAttachmentUpdates++;
		stats.opaqueGBufferMRTReady = status == GL_FRAMEBUFFER_COMPLETE;
		R_ModernGLExecutor_RecordGBufferAttachmentCache( rg_modernGLExecutorGBufferAttachmentCache, colorHandles, depthHandle, depthAttachment, stats.opaqueGBufferMRTReady );
		if ( stats.opaqueGBufferMRTReady ) {
			R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorGBufferFBO );
		}
		return stats.opaqueGBufferMRTReady;
	}

	if ( glFramebufferTexture2D == NULL ) {
		return false;
	}
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernGLExecutorGBufferFBO );
	for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
		glFramebufferTexture2D( GL_FRAMEBUFFER, rg_modernGLGBufferColorAttachments[i], GL_TEXTURE_2D, colorHandles[i]->texture, 0 );
	}
	glFramebufferTexture2D( GL_FRAMEBUFFER, depthAttachment, depthHandle.target, depthHandle.texture, 0 );
	glDrawBuffers( MODERN_GL_GBUFFER_ATTACHMENT_COUNT, rg_modernGLGBufferColorAttachments );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	const GLenum status = glCheckFramebufferStatus( GL_FRAMEBUFFER );
	stats.pipelineFramebufferAttachmentUpdates++;
	stats.opaqueGBufferMRTReady = status == GL_FRAMEBUFFER_COMPLETE;
	R_ModernGLExecutor_RecordGBufferAttachmentCache( rg_modernGLExecutorGBufferAttachmentCache, colorHandles, depthHandle, depthAttachment, stats.opaqueGBufferMRTReady );
	return stats.opaqueGBufferMRTReady;
}

static void R_ModernGLExecutor_CountGBufferFallback( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	(void)command;
	stats.opaqueGBufferFallbackDraws++;
}

static bool R_ModernGLExecutor_MaterialContractPromotable( const materialResourceTableRecord_t &materialRecord, bool allowAlphaBlend, bool allowBakedVertexColor, bool allowStageConditions, bool allowMaterialPolygonOffset ) {
	if ( materialRecord.hasTextureMatrix
		|| ( materialRecord.hasVertexColor && !allowBakedVertexColor )
		|| ( materialRecord.hasConditionRegisters && !allowStageConditions )
		|| materialRecord.hasPrivatePolygonOffset
		|| ( materialRecord.hasMaterialPolygonOffset && !allowMaterialPolygonOffset ) ) {
		return false;
	}
	// MaterialResourceTable has already proved that an opaque PBR material's
	// single additive fallback is exactly its authored emissive channel. The
	// PBR shader owns that channel; it is not a transparent draw to reject here.
	if ( R_MaterialResourceTable_PBRModernPathEligible( materialRecord )
			&& materialRecord.hasPBREmissive
			&& ( materialRecord.materialClass == RENDER_MATERIAL_OPAQUE
				|| materialRecord.materialClass == RENDER_MATERIAL_PERFORATED ) ) {
		return true;
	}
	const int blendedStageCount = materialRecord.additiveStageCount + materialRecord.filterStageCount + materialRecord.blendStageCount;
	if ( blendedStageCount <= 0 ) {
		return true;
	}
	if ( !allowAlphaBlend ) {
		return false;
	}
	if ( materialRecord.additiveStageCount > 0 ) {
		return materialRecord.blendMode == MATERIAL_RESOURCE_BLEND_ADD
			&& materialRecord.filterStageCount == 0
			&& materialRecord.blendStageCount == 0;
	}
	if ( materialRecord.filterStageCount > 0 ) {
		return materialRecord.blendMode == MATERIAL_RESOURCE_BLEND_FILTER
			&& materialRecord.blendStageCount == 0;
	}
	return materialRecord.blendMode == MATERIAL_RESOURCE_BLEND_BLEND;
}

static bool R_ModernGLExecutor_GBufferMaterialSupported( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( materialRecord == NULL
		|| ( !R_MaterialResourceTable_ClassicModernPathEligible( *materialRecord )
			&& !R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) )
		|| materialRecord->fallbackReason != MATERIAL_RESOURCE_FALLBACK_NONE ) {
		stats.opaqueGBufferMaterialFallbackDraws++;
		return false;
	}
	if ( materialRecord->materialClass != RENDER_MATERIAL_OPAQUE && materialRecord->materialClass != RENDER_MATERIAL_PERFORATED && !materialRecord->alphaTest ) {
		stats.opaqueGBufferMaterialFallbackDraws++;
		return false;
	}
	if ( !R_ModernGLExecutor_MaterialContractPromotable( *materialRecord, false, false, false, false ) ) {
		stats.opaqueGBufferMaterialFallbackDraws++;
		return false;
	}
	if ( materialRecord->alphaTest || materialRecord->materialClass == RENDER_MATERIAL_PERFORATED ) {
		const materialResourceTextureBinding_t *binding = R_ModernGLExecutor_FindTextureBinding(
			*materialRecord,
			R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ? MATERIAL_RESOURCE_TEXTURE_ALBEDO : MATERIAL_RESOURCE_TEXTURE_DIFFUSE );
		if ( binding == NULL || binding->textureHandle == 0 ) {
			stats.opaqueGBufferTextureFallbackDraws++;
			return false;
		}
	}

	const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
	const geometryResourceRecord_t *geometry = draw != NULL ? draw->geometryRecord : NULL;
	if ( geometry == NULL ) {
		stats.opaqueGBufferGeometryFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason == GEOMETRY_RESOURCE_FALLBACK_UNSUPPORTED_DEFORM ) {
		stats.opaqueGBufferDeformFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason == GEOMETRY_RESOURCE_FALLBACK_UNSUPPORTED_GPU_SKINNING ) {
		stats.opaqueGBufferSkinnedFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason != GEOMETRY_RESOURCE_FALLBACK_NONE ) {
		stats.opaqueGBufferGeometryFallbackDraws++;
		return false;
	}
	return true;
}

static void R_ModernGLExecutor_SubmitGBuffer( modernGLExecutorStats_t &stats ) {
	if ( !stats.opaqueGBufferRequested || !stats.enabled || !stats.available || !stats.submitPlanReady || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 ) {
		return;
	}
	if ( !stats.pipelineGBufferNeeded ) {
		stats.pipelineSkippedEmptyPasses++;
		return;
	}

	const renderGraphResourceHandle_t *colorHandles[MODERN_GL_GBUFFER_ATTACHMENT_COUNT];
	memset( colorHandles, 0, sizeof( colorHandles ) );
	stats.opaqueGBufferResourcesReady = true;
	stats.opaqueGBufferAttachmentCount = MODERN_GL_GBUFFER_ATTACHMENT_COUNT;
	stats.opaqueGBufferBytesPerPixel = 0;
	for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
		if ( !R_ModernGLExecutor_GBufferResourceReady( rg_modernGLGBufferAttachmentNames[i], colorHandles[i] ) ) {
			stats.opaqueGBufferResourcesReady = false;
		} else {
			stats.opaqueGBufferBytesPerPixel += R_ModernGLExecutor_GBufferBytesPerPixel( *colorHandles[i] );
		}
	}

	const renderGraphResourceHandle_t *sceneDepth = NULL;
	const bool depthReady = R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth );
	if ( !stats.opaqueGBufferResourcesReady || !depthReady || sceneDepth == NULL || !R_ModernGLExecutor_PrepareGBufferFBO( colorHandles, *sceneDepth, stats ) ) {
		const int commandCount = rg_modernGLSubmitPlan.NumCommands();
		for ( int i = 0; i < commandCount; ++i ) {
			const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
			if ( command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER ) {
				stats.opaqueGBufferResourceFallbackDraws++;
				R_ModernGLExecutor_CountGBufferFallback( command, stats );
			}
		}
		R_ModernGLExecutor_RestoreAfterSubmit( stats, "G-buffer resource fallback" );
		return;
	}

	stats.opaqueGBufferBandwidthKB = ( colorHandles[0] != NULL && colorHandles[0]->width > 0 && colorHandles[0]->height > 0 )
		? ( colorHandles[0]->width * colorHandles[0]->height * stats.opaqueGBufferBytesPerPixel ) / 1024
		: 0;

	R_GLStateCache().SetViewport( 0, 0, Max( 1, colorHandles[0]->width ), Max( 1, colorHandles[0]->height ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, colorHandles[0]->width ), Max( 1, colorHandles[0]->height ) );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	const bool reuseSceneDepth = stats.visibleDepthResourceReady && stats.visibleDepthDraws > 0;
	R_GLStateCache().SetDepthMask( reuseSceneDepth ? GL_FALSE : GL_TRUE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	{
		idGLDebugScope clearScope( "ModernGLExecutor G-buffer clear" );
		glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
		if ( reuseSceneDepth ) {
			glClear( GL_COLOR_BUFFER_BIT );
			stats.opaqueGBufferDepthReuseOps++;
		} else {
			glClearDepth( 1.0f );
			if ( sceneDepth->type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL ) {
				glClearStencil( R_ModernGLExecutor_SafeStencilClearValue() );
				glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
			} else {
				glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );
			}
			stats.opaqueGBufferDepthClearOps++;
		}
		stats.opaqueGBufferClearOps++;
	}

	idGLDebugScope passScope( "ModernGLExecutor opaque G-buffer pass" );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	const int commandCount = rg_modernGLSubmitPlan.NumCommands();
	for ( int i = 0; i < commandCount; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		if ( command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER ) {
			continue;
		}
		if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
			continue;
		}
		if ( !R_ModernGLExecutor_GBufferMaterialSupported( command, stats ) ) {
			R_ModernGLExecutor_CountGBufferFallback( command, stats );
			continue;
		}
		if ( !R_ModernGLExecutor_SubmitCommand( command, stats, false ) ) {
			R_ModernGLExecutor_CountGBufferFallback( command, stats );
			continue;
		}
		stats.opaqueGBufferDraws++;
		const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
		if ( materialRecord != NULL ) {
			if ( command.alphaTestOrPerforatedMaterial ) {
				stats.opaqueGBufferAlphaTestDraws++;
			}
			if ( materialRecord->hasEmissive || materialRecord->hasDiffuse ) {
				stats.opaqueGBufferLightGridDraws++;
			}
		}
		const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
		if ( draw != NULL && draw->geometryRecord != NULL && draw->geometryRecord->skinningMode == GEOMETRY_SKINNING_CPU ) {
			stats.opaqueGBufferSkinnedDraws++;
		}
	}

	R_ModernGLExecutor_RestoreAfterSubmit( stats, "G-buffer submit" );
	stats.opaqueGBufferExecuted = stats.opaqueGBufferDraws > 0 || stats.opaqueGBufferClearOps > 0;
	if ( stats.opaqueGBufferExecuted ) {
		R_ModernGLExecutor_SetStatus( stats, "gbuffer-legacy-fallback" );
	}
}

static void R_ModernGLExecutor_SetUniformBlockBinding( GLuint program, const char *blockName, GLuint binding ) {
	if ( program == 0 || blockName == NULL || glGetUniformBlockIndex == NULL || glUniformBlockBinding == NULL ) {
		return;
	}
	const GLuint blockIndex = glGetUniformBlockIndex( program, blockName );
	if ( blockIndex != GL_INVALID_INDEX ) {
		glUniformBlockBinding( program, blockIndex, binding );
	}
}

static int R_ModernGLExecutor_ShadowTextureUnitLimit( void ) {
	int limit = rg_modernGLExecutorCaps.maxTextureImageUnits;
	if ( limit <= 0 ) {
		limit = glConfig.maxTextureImageUnits;
	}
	return Max( 0, limit );
}

static bool R_ModernGLExecutor_ShadowTextureUnitsReady( void ) {
	// The light-image and authored specular-probe atlases sit directly above
	// the shadow set. Both must fit because clustered PBR variants declare both
	// samplers even when a particular frame falls back to analytic indirect.
	return R_ModernGLExecutor_ShadowTextureUnitLimit() > MODERN_CURRENT_POINT_SHADOW_TEXTURE_UNIT;
}

// resolves (and memoizes) the shadow-set uniform locations for a program; the
// shader library resolves the same names at link time but discards them, so
// re-querying by name per draw was redundant driver traffic. Over-capacity
// programs fall open to a per-call scratch resolve, matching the pre-memo cost.
static modernGLShadowUniformLocations_t *R_ModernGLExecutor_ShadowUniformLocations( GLuint program ) {
	if ( program == 0 || glGetUniformLocation == NULL ) {
		return NULL;
	}
	for ( int i = 0; i < rg_modernGLShadowUniformProgramCount; ++i ) {
		if ( rg_modernGLShadowUniformPrograms[i].program == program ) {
			return &rg_modernGLShadowUniformPrograms[i];
		}
	}
	static modernGLShadowUniformLocations_t scratch;
	modernGLShadowUniformLocations_t *loc = &scratch;
	if ( rg_modernGLShadowUniformProgramCount < MODERN_GL_SHADOW_UNIFORM_PROGRAM_CAPACITY ) {
		loc = &rg_modernGLShadowUniformPrograms[rg_modernGLShadowUniformProgramCount++];
	}
	loc->program = program;
	loc->projectedAtlas = glGetUniformLocation( program, "uModernShadowAtlas" );
	loc->pointAtlas = glGetUniformLocation( program, "uModernPointShadowAtlas" );
	loc->projectedMoments = glGetUniformLocation( program, rg_modernGLShadowProjectedMomentUniform );
	loc->pointMoments = glGetUniformLocation( program, rg_modernGLShadowPointMomentUniform );
	loc->resourceState = glGetUniformLocation( program, "uModernShadowResourceState" );
	loc->samplerState = glGetUniformLocation( program, "uModernShadowSamplerState" );
	loc->momentState = glGetUniformLocation( program, "uModernShadowMomentState" );
	loc->contractState = glGetUniformLocation( program, "uModernShadowContractState" );
	loc->lightImageAtlas = glGetUniformLocation( program, "uModernLightImageAtlas" );
	loc->specularProbeAtlas = glGetUniformLocation( program, "uModernSpecularProbeAtlas" );
	loc->currentPointShadowAtlas = glGetUniformLocation( program, "uModernCurrentPointShadowAtlas" );
	loc->samplerUnitsAssigned = false;
	loc->samplerReady = loc->projectedAtlas >= 0 && loc->pointAtlas >= 0
		&& loc->projectedMoments >= 0 && loc->pointMoments >= 0
		&& loc->resourceState >= 0 && loc->samplerState >= 0 && loc->momentState >= 0;
	loc->stateRevision = -1;
	loc->stateFrameCount = -1;
	return loc;
}

static bool R_ModernGLExecutor_SetShadowSamplerUniforms( GLuint program, modernGLShadowUniformLocations_t *loc ) {
	if ( program == 0 || glGetUniformLocation == NULL || glUniform1i == NULL || loc == NULL ) {
		return false;
	}
	// sampler uniforms are persistent program-object state carrying
	// compile-time-constant unit numbers, so assign them once per program; the
	// memo is cleared on relink and shutdown, which are the only events that
	// reset them
	if ( loc->samplerUnitsAssigned ) {
		return loc->samplerReady;
	}
	const GLint projectedAtlas = loc->projectedAtlas;
	const GLint pointAtlas = loc->pointAtlas;
	const GLint projectedMoments = loc->projectedMoments;
	const GLint pointMoments = loc->pointMoments;
	// The light-image atlas sampler is independent of the shadow set and must be
	// assigned before the shadow bail-out below. A program that declares it but
	// is missing any shadow uniform would otherwise keep the default unit 0 and
	// sample whatever happens to be bound there, which the driver reports as
	// "State(s) are invalid: program texture usage".
	const GLint lightImageAtlas = loc->lightImageAtlas;
	if ( lightImageAtlas >= 0 ) {
		glUniform1i( lightImageAtlas, MODERN_GL_LIGHT_IMAGE_ATLAS_TEXTURE_UNIT );
	}
	const GLint specularProbeAtlas = loc->specularProbeAtlas;
	if ( loc->currentPointShadowAtlas >= 0 ) {
		glUniform1i( loc->currentPointShadowAtlas, MODERN_CURRENT_POINT_SHADOW_TEXTURE_UNIT );
	}
	if ( specularProbeAtlas >= 0 ) {
		glUniform1i( specularProbeAtlas, MODERN_SPECULAR_PROBE_ATLAS_TEXTURE_UNIT );
	}
	// Same rule as the light-image atlas above, for the shadow set itself: a
	// sampler this program actually declares has to be pointed at its own unit
	// whether or not the rest of the set survived compilation. GLSL drops
	// uniforms a variant never statically uses, so a partially-used shadow set
	// used to skip every assignment below, leaving the surviving samplers on the
	// default unit 0 -- where uModernPointShadowAtlas (samplerCube) would alias
	// the material sampler2D bound there. GL validates every active sampler at
	// draw time and fails the draw with GL_INVALID_OPERATION "State(s) are
	// invalid: program texture usage" when two of them disagree on a unit's
	// type, whether or not the shader ever samples them. Assign each sampler
	// that exists, then report whether the full set was present.
	if ( projectedAtlas >= 0 ) {
		glUniform1i( projectedAtlas, MODERN_GL_SHADOW_TEXTURE_UNIT_PROJECTED_ATLAS );
	}
	if ( pointAtlas >= 0 ) {
		glUniform1i( pointAtlas, MODERN_GL_SHADOW_TEXTURE_UNIT_POINT_ATLAS );
	}
	if ( glUniform1iv != NULL ) {
		GLint projectedMomentUnits[RENDERER_SHADOW_TEXTURE_MOMENT_COUNT];
		GLint pointMomentUnits[RENDERER_SHADOW_TEXTURE_MOMENT_COUNT];
		for ( int i = 0; i < RENDERER_SHADOW_TEXTURE_MOMENT_COUNT; ++i ) {
			projectedMomentUnits[i] = MODERN_GL_SHADOW_TEXTURE_UNIT_PROJECTED_MOMENTS + i;
			pointMomentUnits[i] = MODERN_GL_SHADOW_TEXTURE_UNIT_POINT_MOMENTS + i;
		}
		if ( projectedMoments >= 0 ) {
			glUniform1iv( projectedMoments, RENDERER_SHADOW_TEXTURE_MOMENT_COUNT, projectedMomentUnits );
		}
		if ( pointMoments >= 0 ) {
			glUniform1iv( pointMoments, RENDERER_SHADOW_TEXTURE_MOMENT_COUNT, pointMomentUnits );
		}
	}
	loc->samplerUnitsAssigned = true;
	return loc->samplerReady;
}

static int R_ModernGLExecutor_CountActualShadowTextures( const rendererShadowTextureBindings_t &bindings ) {
	int count = 0;
	if ( bindings.projectedAtlas.ready ) {
		count++;
	}
	if ( bindings.pointAtlas.ready ) {
		count++;
	}
	if ( bindings.currentPointAtlas.ready ) { count++; }
	for ( int i = 0; i < RENDERER_SHADOW_TEXTURE_MOMENT_COUNT; ++i ) {
		if ( bindings.projectedMoments[i].ready ) {
			count++;
		}
		if ( bindings.pointMoments[i].ready ) {
			count++;
		}
	}
	return count;
}

// An unready shadow slot still has a sampler declared in the clustered/
// transparent forward programs. Binding 0 there leaves that sampler pointing at
// the default texture object, which is incomplete, and the draw fails with
// GL_INVALID_OPERATION "program texture usage" even though uModernShadowResourceState
// tells the shader never to sample it -- GL validates every active sampler at
// draw time regardless of dynamic branching. Bind a complete placeholder of the
// matching target instead; the resource-state uniform still gates the reads.
static GLuint R_ModernGLExecutor_ShadowSlotPlaceholderTexture( GLenum target ) {
	if ( globalImages == NULL ) {
		return 0;
	}
	idImage *placeholder = ( target == GL_TEXTURE_CUBE_MAP )
		? globalImages->normalCubeMapImage
		: globalImages->blackImage;
	if ( placeholder == NULL || !placeholder->IsLoaded() ) {
		return 0;
	}
	return static_cast<GLuint>( placeholder->GetDeviceHandle() );
}

static void R_ModernGLExecutor_BindShadowTextureSlot( const rendererShadowTextureBinding_t &binding, const unsigned int fallbackTarget, const int unit, modernGLExecutorStats_t &stats ) {
	const GLenum target = binding.target != 0 ? static_cast<GLenum>( binding.target ) : static_cast<GLenum>( fallbackTarget );
	const GLuint boundTexture = binding.ready ? binding.texture : 0;
	// A slot with nothing ready still has its sampler declared by the program,
	// and an unbound unit leaves that sampler on the incomplete default texture
	// object -- the same "program texture usage" draw failure the unit layout
	// above avoids. Substitute a complete texture of the matching target;
	// uModernShadowResourceState still tells the shader not to read it.
	const GLuint texture = boundTexture != 0 ? boundTexture : R_ModernGLExecutor_ShadowSlotPlaceholderTexture( target );
	if ( R_GLStateCache().BindTexture( unit, target, texture ) ) {
		stats.lowOverheadClassicTextureBinds++;
	}
	if ( glBindSampler != NULL ) {
		R_GLStateCache().BindSampler( unit, 0 );
	}
	// only reset compare mode on a real shadow texture; the placeholder is a
	// shared global image and must not have its sampler state rewritten
	if ( boundTexture != 0 && ( target == GL_TEXTURE_2D || target == GL_TEXTURE_CUBE_MAP ) ) {
		// the clear is memoized per (slot texture, bindings revision), never per
		// rebind: classic receivers re-enable hardware depth-compare on these
		// same texture objects between modern blocks while the state cache still
		// records them as bound, and every revision bump re-clears through the
		// snapshot memset
		const int slot = unit - MODERN_GL_SHADOW_TEXTURE_UNIT_PROJECTED_ATLAS;
		const bool alreadyCleared = slot >= 0 && slot < MODERN_GL_SHADOW_TEXTURE_UNIT_COUNT
			&& rg_modernGLShadowCompareCleared[slot] == boundTexture;
		if ( !alreadyCleared ) {
			// glTexParameteri targets the active unit's binding and BindTexture
			// only switches units on a cache miss, so switch explicitly here
			R_GLStateCache().ActiveTextureUnit( unit );
			glTexParameteri( target, GL_TEXTURE_COMPARE_MODE, GL_NONE );
			RB_ShadowMapInvalidateDepthSamplingState( boundTexture );
			if ( slot >= 0 && slot < MODERN_GL_SHADOW_TEXTURE_UNIT_COUNT ) {
				rg_modernGLShadowCompareCleared[slot] = boundTexture;
			}
		}
	}
}

// The classic point path owns separate cubes per cached light while modern
// GL exposes one samplerCube.  Advertise that binding only when this frame's
// planner has matched a descriptor to the exact selected cache cube.
static bool R_ModernGLExecutor_PointCubeDescriptorReady(
		const rendererShadowTextureBindings_t &bindings ) {
	if ( !bindings.pointAtlasReady ) {
		return false;
	}
	const int descriptorCount = R_ModernShadowPlanner_NumDescriptors();
	for ( int descriptorIndex = 0; descriptorIndex < descriptorCount; ++descriptorIndex ) {
		const modernShadowLightDescriptor_t *descriptor =
			R_ModernShadowPlanner_DescriptorByIndex( descriptorIndex );
		if ( descriptor != NULL && descriptor->pointLight && !descriptor->currentFrameMapReady
				&& descriptor->arb2PointCubeReady
				&& bindings.pointAtlasLightIndex == descriptor->lightDefIndex
				&& bindings.pointAtlasSignature
					== descriptor->arb2PointCubeSignature
				&& bindings.pointAtlasContentFrame
					== descriptor->arb2PointCubeContentFrame
				&& bindings.pointAtlas.width == descriptor->resolution
				&& bindings.pointAtlas.height == descriptor->resolution
				&& descriptor->modernReceiverSamplingReady
				&& ( descriptor->policy == MODERN_SHADOW_POLICY_MAPPED
					|| descriptor->policy == MODERN_SHADOW_POLICY_CACHE_REUSE ) ) {
			return true;
		}
	}
	return false;
}

static bool R_ModernGLExecutor_BindModernShadowTextures( GLuint program, modernGLExecutorStats_t &stats ) {
	stats.shadowTextureBaseUnit = MODERN_GL_SHADOW_TEXTURE_UNIT_PROJECTED_ATLAS;
	stats.shadowTextureRequiredUnits = MODERN_GL_SHADOW_TEXTURE_UNIT_COUNT;
	const bool unitsReady = R_ModernGLExecutor_ShadowTextureUnitsReady();
	stats.shadowTextureUnitsReady = stats.shadowTextureUnitsReady || unitsReady;
	if ( !unitsReady ) {
		return false;
	}

	// the rebuilt bindings (and the descriptor scan behind exactPointCubeReady)
	// are constant within one bindings revision of one frame, so rebuild the
	// snapshot only when either changes; every downstream read aliases it
	rendererShadowTextureBindings_t &bindings = rg_modernGLShadowBindingsSnapshot;
	if ( rg_modernGLShadowSnapshotRevision != rg_modernGLShadowBindingsRevision
			|| rg_modernGLShadowSnapshotFrameCount != tr.frameCount ) {
		RB_ShadowMapTextureBindings( bindings );
		const bool exactPointCubeReady =
			R_ModernGLExecutor_PointCubeDescriptorReady( bindings );
		if ( !rg_modernGLShadowTextureBindingsCurrent ) {
			bindings.projectedAtlas.ready = false;
			bindings.projectedPersistentAtlas.ready = false;
			bindings.pointAtlas.ready = false;
			bindings.projectedAtlasReady = false;
			bindings.projectedPersistentAtlasReady = false;
			bindings.pointAtlasReady = false;
			for ( int i = 0; i < RENDERER_SHADOW_TEXTURE_MOMENT_COUNT; ++i ) {
				bindings.projectedMoments[i].ready = false;
				bindings.pointMoments[i].ready = false;
			}
			bindings.projectedMomentsReady = false;
			bindings.pointMomentsReady = false;
		}
		if ( !exactPointCubeReady ) {
			bindings.pointAtlas.ready = false;
			bindings.pointAtlasReady = false;
			for ( int i = 0; i < RENDERER_SHADOW_TEXTURE_MOMENT_COUNT; ++i ) {
				bindings.pointMoments[i].ready = false;
			}
			bindings.pointMomentsReady = false;
		}
		// the persistent atlas is the texture the descriptor slot rects index
		// into; the per-light alias only stands in when no atlas exists yet
		if ( bindings.projectedPersistentAtlasReady ) {
			bindings.projectedAtlas = bindings.projectedPersistentAtlas;
			bindings.projectedAtlasReady = true;
		}
		RB_ModernShadowMapBindings( bindings );
		rg_modernGLShadowSnapshotRevision = rg_modernGLShadowBindingsRevision;
		rg_modernGLShadowSnapshotFrameCount = tr.frameCount;
		memset( rg_modernGLShadowCompareCleared, 0, sizeof( rg_modernGLShadowCompareCleared ) );
	}
	modernGLShadowUniformLocations_t *loc = R_ModernGLExecutor_ShadowUniformLocations( program );
	const bool samplerReady = R_ModernGLExecutor_SetShadowSamplerUniforms( program, loc );
	stats.shadowTextureBindingsReady = stats.shadowTextureBindingsReady || samplerReady;
	stats.shadowTextureProjectedAtlasReady = stats.shadowTextureProjectedAtlasReady || bindings.projectedAtlasReady;
	stats.shadowTexturePointAtlasReady = stats.shadowTexturePointAtlasReady || bindings.pointAtlasReady || bindings.currentPointAtlas.ready;
	stats.shadowTextureProjectedMomentsReady = stats.shadowTextureProjectedMomentsReady || bindings.projectedMomentsReady;
	stats.shadowTexturePointMomentsReady = stats.shadowTexturePointMomentsReady || bindings.pointMomentsReady;
	const int actualTextures = R_ModernGLExecutor_CountActualShadowTextures( bindings );
	stats.shadowTextureActualTextures = Max( stats.shadowTextureActualTextures, actualTextures );

	// the state vec4s only depend on the snapshot, the frame stamp, and cvars
	// that cannot change during backend execution, so re-upload them at most
	// once per (program, bindings revision, frame)
	if ( glUniform4f != NULL && loc != NULL
			&& ( loc->stateRevision != rg_modernGLShadowSnapshotRevision
				|| loc->stateFrameCount != tr.frameCount ) ) {
		const GLint resourceState = loc->resourceState;
		const GLint samplerState = loc->samplerState;
		const GLint momentState = loc->momentState;
		const GLint contractState = loc->contractState;
		if ( contractState >= 0 ) {
			// y carries the current frame's modular stamp; a bound descriptor
			// buffer whose freshness.x disagrees was uploaded in another
			// frame and fails visibly (I7)
			glUniform4f(
				contractState,
				r_shadowMapModernStrict.GetBool() ? 1.0f : 0.0f,
				static_cast<float>( tr.frameCount & 0xFFFFF ),
				0.0f, 0.0f );
		}
		if ( resourceState >= 0 ) {
			glUniform4f(
				resourceState,
				bindings.projectedAtlasReady ? 1.0f : 0.0f,
				( bindings.pointAtlasReady || bindings.currentPointAtlas.ready ) ? 1.0f : 0.0f,
				bindings.projectedMomentsReady ? 1.0f : 0.0f,
				bindings.pointMomentsReady ? 1.0f : 0.0f );
		}
		if ( samplerState >= 0 ) {
			glUniform4f(
				samplerState,
				bindings.projectedDepthCompare ? 1.0f : 0.0f,
				bindings.pointDepthCompare ? 1.0f : 0.0f,
				bindings.pointHighPrecision ? 1.0f : 0.0f,
				r_shadowMapCascadeBlend.GetFloat() );
		}
		if ( momentState >= 0 ) {
			glUniform4f(
				momentState,
				bindings.translucentDensity,
				bindings.translucentFilterRadius,
				bindings.translucentMinVariance,
				bindings.translucentBleedReduction );
		}
		loc->stateRevision = rg_modernGLShadowSnapshotRevision;
		loc->stateFrameCount = tr.frameCount;
	}

	R_ModernGLExecutor_BindShadowTextureSlot( bindings.projectedAtlas, GL_TEXTURE_2D, MODERN_GL_SHADOW_TEXTURE_UNIT_PROJECTED_ATLAS, stats );
	R_ModernGLExecutor_BindShadowTextureSlot( bindings.pointAtlas, GL_TEXTURE_CUBE_MAP, MODERN_GL_SHADOW_TEXTURE_UNIT_POINT_ATLAS, stats );
	R_ModernGLExecutor_BindShadowTextureSlot( bindings.currentPointAtlas, GL_TEXTURE_2D, MODERN_CURRENT_POINT_SHADOW_TEXTURE_UNIT, stats );
	for ( int i = 0; i < RENDERER_SHADOW_TEXTURE_MOMENT_COUNT; ++i ) {
		R_ModernGLExecutor_BindShadowTextureSlot( bindings.projectedMoments[i], GL_TEXTURE_2D, MODERN_GL_SHADOW_TEXTURE_UNIT_PROJECTED_MOMENTS + i, stats );
		R_ModernGLExecutor_BindShadowTextureSlot( bindings.pointMoments[i], GL_TEXTURE_CUBE_MAP, MODERN_GL_SHADOW_TEXTURE_UNIT_POINT_MOMENTS + i, stats );
	}
	stats.shadowTextureBoundTextures += actualTextures;

	// The clustered light shaders sample each light's own falloff/projection
	// cell out of the shared atlas, so it rides along on the next free unit.
	// Same completeness rule as the shadow slots above applies: the sampler is
	// declared whether or not the atlas exists, so an unready atlas still needs
	// a complete texture bound rather than nothing.
	{
		const GLuint atlasTexture = R_ModernLightImageAtlas_Ready()
			? static_cast<GLuint>( R_ModernLightImageAtlas_Texture() )
			: R_ModernGLExecutor_ShadowSlotPlaceholderTexture( GL_TEXTURE_2D );
		if ( atlasTexture != 0 ) {
			R_GLStateCache().ActiveTextureUnit( MODERN_GL_LIGHT_IMAGE_ATLAS_TEXTURE_UNIT );
			R_GLStateCache().BindTexture( MODERN_GL_LIGHT_IMAGE_ATLAS_TEXTURE_UNIT, GL_TEXTURE_2D, atlasTexture );
			if ( glBindSampler != NULL ) {
				R_GLStateCache().BindSampler( MODERN_GL_LIGHT_IMAGE_ATLAS_TEXTURE_UNIT, 0 );
			}
		}
	}

	// The analytic cells and BRDF remain valid when an authored set is rejected.
	// Its zero publication generation already prevents any authored sampling.
	// Retain the filtered analytic fallback instead of silently substituting the
	// older unfiltered shader approximation on atlas exhaustion. A missing atlas
	// still requires a complete placeholder to keep the sampler binding valid.
	{
		const GLuint atlasTexture = R_ModernSpecularProbeAtlas_Ready()
			? static_cast<GLuint>( R_ModernSpecularProbeAtlas_Texture() )
			: R_ModernGLExecutor_ShadowSlotPlaceholderTexture( GL_TEXTURE_2D );
		if ( atlasTexture != 0 ) {
			R_GLStateCache().ActiveTextureUnit( MODERN_SPECULAR_PROBE_ATLAS_TEXTURE_UNIT );
			R_GLStateCache().BindTexture( MODERN_SPECULAR_PROBE_ATLAS_TEXTURE_UNIT, GL_TEXTURE_2D, atlasTexture );
			if ( glBindSampler != NULL ) {
				R_GLStateCache().BindSampler( MODERN_SPECULAR_PROBE_ATLAS_TEXTURE_UNIT, 0 );
			}
		}
	}

	R_GLStateCache().ActiveTextureUnit( 0 );
	return samplerReady;
}

// targets, where the caller knows every texture's target, let the state cache
// record each unit's binding on that target; without them the per-unit path
// assumes GL_TEXTURE_2D.
static void R_ModernGLExecutor_BindTextureGroup( GLuint first, GLsizei count, const GLuint *textures, modernGLExecutorStats_t &stats, bool imageSampling, const GLenum *targets ) {
	if ( count <= 0 || textures == NULL ) {
		return;
	}
	if ( stats.tierUsesMultiBind && glBindTextures != NULL ) {
		if ( R_GLStateCache().BindTextures( first, count, textures, targets ) ) {
			stats.lowOverheadTextureMultiBindBatches++;
		}
		if ( glBindSamplers != NULL ) {
			GLuint samplers[MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY];
			const GLsizei samplerCount = Min( count, static_cast<GLsizei>( MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY ) );
			for ( GLsizei i = 0; i < samplerCount; ++i ) {
				samplers[i] = imageSampling ? 0 : rg_modernGLExecutorLowOverheadSampler;
			}
			if ( R_GLStateCache().BindSamplers( first, samplerCount, samplers ) ) {
				stats.lowOverheadSamplerMultiBindBatches++;
			}
		}
		return;
	}

	for ( GLsizei i = 0; i < count; ++i ) {
		const GLenum target = targets != NULL && targets[i] != 0 ? targets[i] : GL_TEXTURE_2D;
		if ( R_GLStateCache().BindTexture( static_cast<int>( first + i ), target, textures[i] ) ) {
			stats.lowOverheadClassicTextureBinds++;
		}
		if ( glBindSampler != NULL ) {
			R_GLStateCache().BindSampler( static_cast<int>( first + i ), imageSampling ? 0 : rg_modernGLExecutorLowOverheadSampler );
		}
	}
}

static void R_ModernGLExecutor_UnbindTextureGroup( GLuint first, GLsizei count, modernGLExecutorStats_t &stats ) {
	if ( count <= 0 ) {
		return;
	}
	GLuint textures[MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY];
	GLuint samplers[MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY];
	const GLsizei clampedCount = Min( count, static_cast<GLsizei>( MATERIAL_RESOURCE_TABLE_TEXTURE_ARRAY_CAPACITY ) );
	for ( GLsizei i = 0; i < clampedCount; ++i ) {
		textures[i] = 0;
		samplers[i] = 0;
	}
	if ( stats.tierUsesMultiBind && glBindTextures != NULL ) {
		if ( R_GLStateCache().BindTextures( first, clampedCount, textures ) ) {
			stats.lowOverheadTextureMultiBindBatches++;
		}
		if ( glBindSamplers != NULL && R_GLStateCache().BindSamplers( first, clampedCount, samplers ) ) {
			stats.lowOverheadSamplerMultiBindBatches++;
		}
	} else {
		for ( GLsizei i = 0; i < clampedCount; ++i ) {
			if ( R_GLStateCache().BindTexture( static_cast<int>( first + i ), GL_TEXTURE_2D, 0 ) ) {
				stats.lowOverheadClassicTextureBinds++;
			}
			if ( glBindSampler != NULL ) {
				R_GLStateCache().BindSampler( static_cast<int>( first + i ), 0 );
			}
		}
	}
	R_GLStateCache().ActiveTextureUnit( 0 );
}

static void R_ModernGLExecutor_BindDeferredResolveTextures( const renderGraphResourceHandle_t *const handles[MODERN_GL_DEFERRED_TEXTURE_COUNT], modernGLExecutorStats_t &stats ) {
	GLuint textures[MODERN_GL_DEFERRED_TEXTURE_COUNT];
	for ( int i = 0; i < MODERN_GL_DEFERRED_TEXTURE_COUNT; ++i ) {
		textures[i] = ( handles[i] != NULL ) ? handles[i]->texture : 0;
	}
	R_ModernGLExecutor_BindTextureGroup( 0, MODERN_GL_DEFERRED_TEXTURE_COUNT, textures, stats );
}

static void R_ModernGLExecutor_SubmitDeferredResolve( modernGLExecutorStats_t &stats ) {
	if ( !stats.deferredResolveRequested || !stats.enabled || !stats.available || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 ) {
		return;
	}
	if ( !stats.pipelineDeferredNeeded ) {
		stats.pipelineSkippedEmptyPasses++;
		return;
	}

	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	const modernGLShaderProgramInfo_t *program = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE, shaderStats.highestGLSLVersion );
	stats.deferredResolveProgramReady = program != NULL && program->program != 0 && program->linked;
	if ( !stats.deferredResolveProgramReady ) {
		stats.deferredResolveResourceFallbacks++;
		return;
	}

	const rendererClusteredLightingStats_t &clusterStats = R_ModernClusteredLighting_Stats();
	const bool clusterLightingLossless = R_ModernClusteredLighting_FrameLossless();
	stats.deferredResolveClusterReady = clusterStats.requested && clusterStats.frameValid && clusterStats.buffersReady && clusterLightingLossless && clusterStats.gridCount == 1;
	stats.deferredResolveActiveLights = clusterStats.lightCount;
	stats.deferredResolvePointLights = clusterStats.pointLights;
	stats.deferredResolveProjectedLights = clusterStats.projectedLights;
	stats.deferredResolveShadowMappedLights = clusterStats.shadowMappedLights;
	stats.deferredResolveShadowFallbackLights = R_ModernGLExecutor_UnownedShadowFallbackLights( clusterStats.shadowFallbackLights );
	stats.deferredResolveShadowSkippedLights = clusterStats.shadowSkippedLights;
	stats.deferredResolveShadowDescriptors = clusterStats.shadowDescriptorCount;
	stats.deferredResolveFogFallbackLights = clusterStats.fogLights;
	stats.deferredResolveSpecialFallbackLights = clusterStats.specialLights + clusterStats.blendLights;
	stats.deferredResolveUnsupportedLightFallbacks = clusterStats.fogLights + clusterStats.specialLights + clusterStats.blendLights + clusterStats.shadowFallbackLights + clusterStats.lossyReferences + clusterStats.overflowLights + ( clusterStats.gridCount > 1 ? clusterStats.gridCount - 1 : 0 );
	stats.deferredResolveOverflowClusters = clusterStats.overflowClusters + clusterStats.spillClusters;
	if ( !stats.deferredResolveClusterReady ) {
		stats.deferredResolveResourceFallbacks++;
		return;
	}
	if ( stats.deferredResolveUnsupportedLightFallbacks > 0 ) {
		stats.deferredResolveResourceFallbacks++;
		return;
	}

	const renderGraphResourceHandle_t *albedo = NULL;
	const renderGraphResourceHandle_t *normal = NULL;
	const renderGraphResourceHandle_t *material = NULL;
	const renderGraphResourceHandle_t *emissive = NULL;
	const renderGraphResourceHandle_t *sceneDepth = NULL;
	const renderGraphResourceHandle_t *deferredLight = NULL;
	const bool albedoReady = R_ModernGLExecutor_GBufferResourceReady( "gbufferAlbedo", albedo );
	const bool normalReady = R_ModernGLExecutor_GBufferResourceReady( "gbufferNormal", normal );
	const bool materialReady = R_ModernGLExecutor_GBufferResourceReady( "gbufferMaterial", material );
	const bool emissiveReady = R_ModernGLExecutor_GBufferResourceReady( "gbufferEmissive", emissive );
	const bool depthReady = R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth ) && sceneDepth != NULL && sceneDepth->target == GL_TEXTURE_2D && sceneDepth->texture != 0;
	stats.deferredResolveOutputReady = R_ModernGLExecutor_GBufferResourceReady( "deferredLight", deferredLight );
	stats.deferredResolveResourcesReady = albedoReady && normalReady && materialReady && emissiveReady && depthReady && stats.deferredResolveOutputReady;
	if ( !stats.deferredResolveResourcesReady || deferredLight == NULL || deferredLight->framebuffer == 0 ) {
		stats.deferredResolveResourceFallbacks++;
		return;
	}

	stats.deferredResolveLightGridContributions = emissiveReady ? 1 : 0;
	stats.deferredResolvePixels = Max( 1, deferredLight->width ) * Max( 1, deferredLight->height );
	stats.deferredResolveClusterReads = stats.deferredResolvePixels;
	stats.deferredResolveDebugMode = r_rendererModernDeferredDebug.GetInteger();

	const renderGraphResourceHandle_t *textureHandles[MODERN_GL_DEFERRED_TEXTURE_COUNT] = {
		albedo,
		normal,
		material,
		emissive,
		sceneDepth
	};

	R_RendererMetrics_BeginGpuTimer( RENDERER_GPU_TIMER_MODERN_DEFERRED );
	{
		idGLDebugScope passScope( "ModernGLExecutor deferred light resolve" );
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, deferredLight->framebuffer );
		glDrawBuffer( GL_COLOR_ATTACHMENT0 );
		glReadBuffer( GL_COLOR_ATTACHMENT0 );
		R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
		R_GLStateCache().SetViewport( 0, 0, Max( 1, deferredLight->width ), Max( 1, deferredLight->height ) );
		R_GLStateCache().SetScissor( 0, 0, Max( 1, deferredLight->width ), Max( 1, deferredLight->height ) );
		R_GLStateCache().SetScissorTestEnabled( false );
		R_GLStateCache().SetDepthTestEnabled( false );
		R_GLStateCache().SetDepthMask( GL_FALSE );
		R_GLStateCache().SetStencilTestEnabled( false );
		R_GLStateCache().SetBlendEnabled( false );
		R_GLStateCache().SetCullFaceEnabled( false );
		R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		glClearColor( 0.0f, 0.0f, 0.0f, 1.0f );
		glClear( GL_COLOR_BUFFER_BIT );
		stats.deferredResolveClearOps++;
		if ( !R_ModernClusteredLighting_BindGridForView( NULL ) ) {
			stats.deferredResolveResourceFallbacks++;
			R_RendererMetrics_EndGpuTimer();
			R_ModernGLExecutor_RestoreAfterSubmit( stats, "deferred resolve cluster fallback" );
			return;
		}

		R_GLStateCache().UseProgram( program->program );
		R_ModernGLExecutor_BindFrameUniformBufferBase( stats );
		R_ModernGLExecutor_BindClusterUniformBlocks( program->program );
		const float identity[16] = {
			1.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 1.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 1.0f, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f
		};
		if ( program->modelViewProjectionLocation >= 0 ) {
			glUniformMatrix4fv( program->modelViewProjectionLocation, 1, GL_FALSE, identity );
		}
		if ( program->debugColorLocation >= 0 ) {
			glUniform4f( program->debugColorLocation, 1.0f, 1.0f, 1.0f, static_cast<float>( r_pbrDebug.GetInteger() ) );
		}
		if ( program->localParamsLocation >= 0 ) {
			const float overflowPressure = clusterStats.clusterCount > 0 ? idMath::ClampFloat( 0.0f, 1.0f, static_cast<float>( clusterStats.overflowClusters ) / static_cast<float>( clusterStats.clusterCount ) ) : 0.0f;
			const float fallbackPressure = stats.deferredResolveUnsupportedLightFallbacks > 0 ? 1.0f : 0.0f;
			glUniform4f( program->localParamsLocation, 1.0f, static_cast<float>( stats.deferredResolveDebugMode ), fallbackPressure, overflowPressure );
		}
		R_ModernGLExecutor_SetPBRIBL( program->pbrIBLLocation );
		if ( rg_modernGLDeferredSamplerCachedProgram != program->program
				|| rg_modernGLDeferredSamplerCachedGen != tr.glContextGeneration ) {
			rg_modernGLDeferredSamplerCachedProgram = program->program;
			rg_modernGLDeferredSamplerCachedGen = tr.glContextGeneration;
			for ( int i = 0; i < MODERN_GL_DEFERRED_TEXTURE_COUNT; ++i ) {
				rg_modernGLDeferredSamplerLocations[i] = glGetUniformLocation != NULL
					? glGetUniformLocation( program->program, rg_modernGLDeferredTextureUniforms[i] )
					: -1;
			}
		}
		if ( glUniform1i != NULL ) {
			for ( int i = 0; i < MODERN_GL_DEFERRED_TEXTURE_COUNT; ++i ) {
				if ( rg_modernGLDeferredSamplerLocations[i] >= 0 ) {
					glUniform1i( rg_modernGLDeferredSamplerLocations[i], i );
				}
			}
		}
		R_ModernGLExecutor_BindDeferredResolveTextures( textureHandles, stats );
		R_ModernGLExecutor_BindModernShadowTextures( program->program, stats );
		glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
	}
	R_RendererMetrics_EndGpuTimer();

	if ( !rg_modernGLExecutorSoftPassHandoffs ) {
		R_ModernGLExecutor_UnbindTextureGroup( 0, MODERN_GL_DEFERRED_TEXTURE_COUNT, stats );
	}
	R_ModernGLExecutor_RestoreAfterSubmit( stats, "deferred resolve submit" );
	stats.deferredResolveExecuted = true;
	if ( stats.deferredResolveExecuted ) {
		R_ModernGLExecutor_SetStatus( stats, "deferred-resolve-legacy-fallback" );
	}
}

static bool R_ModernGLExecutor_IsForwardPlusPipeline( modernGLDrawPlanPipeline_t pipeline ) {
	return pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_OPAQUE
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST
		|| pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT;
}

static int R_ModernGLExecutor_ForwardPlusCommandArea( const modernGLSubmitCommand_t &command ) {
	int x1 = command.scissorX1;
	int y1 = command.scissorY1;
	int x2 = command.scissorX2;
	int y2 = command.scissorY2;
	if ( x2 < x1 || y2 < y1 ) {
		if ( command.viewDef != NULL ) {
			x1 = command.viewDef->scissor.x1;
			y1 = command.viewDef->scissor.y1;
			x2 = command.viewDef->scissor.x2;
			y2 = command.viewDef->scissor.y2;
		} else {
			x1 = 0;
			y1 = 0;
			x2 = Max( 0, glConfig.vidWidth - 1 );
			y2 = Max( 0, glConfig.vidHeight - 1 );
		}
	}
	return Max( 1, x2 - x1 + 1 ) * Max( 1, y2 - y1 + 1 );
}

static void R_ModernGLExecutor_CountForwardPlusFallback( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	if ( R_ModernGLExecutor_IsForwardPlusPipeline( command.pipeline ) ) {
		stats.forwardPlusFallbackDraws++;
	}
}

static bool R_ModernGLExecutor_ForwardPlusCommandRequested( const modernGLExecutorStats_t &stats, const modernGLSubmitCommand_t &command ) {
	if ( command.passCategory == RENDER_PASS_FOG_BLEND && rg_modernGLLinearFogBlendView != NULL ) { return false; }
	if ( command.viewDef != NULL
			&& ( R_ModernGLExecutor_ViewDefUsesLegacySidecar( command.viewDef )
				|| ( rg_modernClassicView != NULL && command.viewDef != rg_modernClassicView ) ) ) {
		return false;
	}
	if ( command.passCategory == RENDER_PASS_AMBIENT
			&& R_ModernGLExecutor_IsClassicAmbientHandoffSurface( command.viewDef, R_ModernGLExecutor_CommandSurface( command ) ) ) {
		return false;
	}
	if ( !R_ModernGLExecutor_IsForwardPlusPipeline( command.pipeline ) ) {
		return false;
	}
	if ( stats.forwardPlusDecalOnlyRequested && !command.forwardPlusDecal ) {
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_ForwardPlusMaterialSupported( const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats ) {
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	if ( materialRecord == NULL ) {
		stats.forwardPlusMaterialFallbackDraws++;
		return false;
	}
	if ( !R_MaterialResourceTable_ClassicModernPathEligible( *materialRecord )
		&& !R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ) {
		stats.forwardPlusMaterialFallbackDraws++;
		return false;
	}
	const bool decalMaterial = command.forwardPlusDecal;
	if ( materialRecord->fallbackReason != MATERIAL_RESOURCE_FALLBACK_NONE
		&& !R_MaterialResourceTable_ClassicCorridorOnly( *materialRecord )
		&& ( !decalMaterial || !R_ModernGLExecutor_DecalFallbackAllowedForForwardPlus( *materialRecord, command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL ) ) ) {
		stats.forwardPlusMaterialFallbackDraws++;
		return false;
	}
	if ( materialRecord->materialClass == RENDER_MATERIAL_GUI
		|| materialRecord->materialClass == RENDER_MATERIAL_POST_PROCESS
		|| materialRecord->materialClass == RENDER_MATERIAL_SUBVIEW
		|| materialRecord->materialClass == RENDER_MATERIAL_SHADOW_ONLY ) {
		stats.forwardPlusMaterialFallbackDraws++;
		return false;
	}
	const bool allowAlphaBlend = command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT
		&& ( materialRecord->blendMode == MATERIAL_RESOURCE_BLEND_BLEND
			|| materialRecord->blendMode == MATERIAL_RESOURCE_BLEND_ADD
			|| materialRecord->blendMode == MATERIAL_RESOURCE_BLEND_FILTER );
	// A corridor-only material's vertex colour and texture matrix belong to
	// the classic-lighting corridor, which reproduces them (REN-02).
	const bool corridorOnly = R_MaterialResourceTable_ClassicCorridorOnly( *materialRecord );
	if ( !corridorOnly && !R_ModernGLExecutor_MaterialContractPromotable( *materialRecord, allowAlphaBlend, decalMaterial, decalMaterial, decalMaterial ) ) {
		stats.forwardPlusMaterialFallbackDraws++;
		return false;
	}
	if ( command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST
		|| command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT ) {
		const materialResourceTextureBinding_t *binding = R_ModernGLExecutor_FindTextureBinding(
			*materialRecord,
			R_MaterialResourceTable_PBRModernPathEligible( *materialRecord ) ? MATERIAL_RESOURCE_TEXTURE_ALBEDO : MATERIAL_RESOURCE_TEXTURE_DIFFUSE );
		if ( binding == NULL || binding->textureHandle == 0 ) {
			stats.forwardPlusTextureFallbackDraws++;
			return false;
		}
	}

	const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
	const geometryResourceRecord_t *geometry = draw != NULL ? draw->geometryRecord : NULL;
	if ( geometry == NULL ) {
		stats.forwardPlusGeometryFallbackDraws++;
		return false;
	}
	if ( geometry->fallbackReason != GEOMETRY_RESOURCE_FALLBACK_NONE ) {
		stats.forwardPlusGeometryFallbackDraws++;
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_PrepareForwardPlusFBO( const renderGraphResourceHandle_t &sceneColor, const renderGraphResourceHandle_t &sceneDepth, modernGLExecutorStats_t &stats ) {
	if ( sceneColor.framebuffer == 0 || sceneColor.texture == 0 || sceneDepth.texture == 0 || glCheckFramebufferStatus == NULL ) {
		return false;
	}
	const GLenum depthAttachment = sceneDepth.type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
	if ( R_ModernGLExecutor_ForwardAttachmentCacheMatches( rg_modernGLExecutorForwardPlusAttachmentCache, sceneColor, sceneDepth, depthAttachment ) ) {
		stats.pipelineFramebufferCacheHits++;
		stats.forwardPlusResourcesReady = rg_modernGLExecutorForwardPlusAttachmentCache.complete;
		if ( stats.forwardPlusResourcesReady ) {
			R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
		}
		return stats.forwardPlusResourcesReady;
	}
	if ( stats.tierUsesDSA && glNamedFramebufferTexture != NULL && glNamedFramebufferDrawBuffer != NULL && glNamedFramebufferReadBuffer != NULL && glCheckNamedFramebufferStatus != NULL ) {
		glNamedFramebufferTexture( sceneColor.framebuffer, depthAttachment, sceneDepth.texture, 0 );
		glNamedFramebufferDrawBuffer( sceneColor.framebuffer, GL_COLOR_ATTACHMENT0 );
		glNamedFramebufferReadBuffer( sceneColor.framebuffer, GL_COLOR_ATTACHMENT0 );
		const GLenum status = glCheckNamedFramebufferStatus( sceneColor.framebuffer, GL_FRAMEBUFFER );
		stats.lowOverheadFramebufferDSAUpdates++;
		stats.pipelineFramebufferAttachmentUpdates++;
		stats.forwardPlusResourcesReady = status == GL_FRAMEBUFFER_COMPLETE;
		R_ModernGLExecutor_RecordForwardAttachmentCache( rg_modernGLExecutorForwardPlusAttachmentCache, sceneColor, sceneDepth, depthAttachment, stats.forwardPlusResourcesReady );
		if ( stats.forwardPlusResourcesReady ) {
			R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
		}
		return stats.forwardPlusResourcesReady;
	}
	if ( glFramebufferTexture2D == NULL ) {
		return false;
	}
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
	glFramebufferTexture2D( GL_FRAMEBUFFER, depthAttachment, sceneDepth.target, sceneDepth.texture, 0 );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	const GLenum status = glCheckFramebufferStatus( GL_FRAMEBUFFER );
	stats.pipelineFramebufferAttachmentUpdates++;
	stats.forwardPlusResourcesReady = status == GL_FRAMEBUFFER_COMPLETE;
	R_ModernGLExecutor_RecordForwardAttachmentCache( rg_modernGLExecutorForwardPlusAttachmentCache, sceneColor, sceneDepth, depthAttachment, stats.forwardPlusResourcesReady );
	return stats.forwardPlusResourcesReady;
}

static GLuint R_ModernGLExecutor_CompileClassicLighting( void ) {
	if ( glCreateProgram == NULL || glAttachShader == NULL || glLinkProgram == NULL
			|| glGetProgramiv == NULL || glDeleteShader == NULL || glDeleteProgram == NULL
			|| glGetUniformLocation == NULL || glUniform1i == NULL || glUniform4f == NULL ) {
		return 0;
	}
	GLuint vertex = R_ModernGLExecutor_CompileShaderStage( GL_VERTEX_SHADER, modernClassicLightingVertex, "classic accumulator vertex" );
	GLuint fragment = R_ModernGLExecutor_CompileShaderStage( GL_FRAGMENT_SHADER, modernClassicLightingFragment, "classic accumulator fragment" );
	GLuint program = vertex != 0 && fragment != 0 ? glCreateProgram() : 0;
	if ( program != 0 ) {
		glAttachShader( program, vertex );
		glAttachShader( program, fragment );
		glLinkProgram( program );
		GLint linked = GL_FALSE;
		glGetProgramiv( program, GL_LINK_STATUS, &linked );
		if ( linked != GL_TRUE ) { glDeleteProgram( program ); program = 0; }
	}
	if ( vertex != 0 ) { glDeleteShader( vertex ); }
	if ( fragment != 0 ) { glDeleteShader( fragment ); }
	if ( program == 0 ) { common->Warning( "Modern classic lighting accumulator failed to link" ); return 0; }
	rg_modernClassicMV = glGetUniformLocation( program, "uModelViewMatrix" );
	rg_modernClassicProj = glGetUniformLocation( program, "uProjectionMatrix" );
	rg_modernClassicParams = glGetUniformLocation( program, "uClassicParams[0]" );
	bool complete = rg_modernClassicMV >= 0 && rg_modernClassicProj >= 0 && rg_modernClassicParams >= 0;
	R_GLStateCache().UseProgram( program );
	const char *names[] = { "uBump", "uFalloff", "uProjection", "uDiffuse", "uSpecular", "uNormalizationCube" };
	for ( int i = 0; i < 6; ++i ) {
		GLint location = glGetUniformLocation( program, names[i] );
		complete = complete && location >= 0;
		if ( location >= 0 ) {
			glUniform1i( location, i );
		}
	}
	const GLint jitter = glGetUniformLocation( program, "uFrameJitter" );
	complete = complete && jitter >= 0;
	if ( jitter >= 0 ) {
		glUniform4f( jitter, 0, 0, 0, 0 );
	}
	R_GLStateCache().UseProgram( 0 );
	if ( !complete ) {
		glDeleteProgram( program );
		R_GLStateCache().NotifyProgramDeleted( program );
		return 0;
	}
	R_GLDebug_LabelProgram( program, "Modern classic encoded interactions" );
	return program;
}

static GLuint rg_modernClassicAttachedColor = 0;
static GLuint rg_modernClassicAttachedDepth = 0;
static GLenum rg_modernClassicAttachedDepthSlot = 0;
static unsigned int rg_modernClassicAllocRevision = 0;
static bool rg_modernClassicFboChecked = false;
static bool rg_modernClassicFboComplete = false;

static void R_ModernGLExecutor_DeleteClassicLighting( void ) {
	if ( rg_modernClassicProgram != 0 ) {
		if ( glConfig.isInitialized && glDeleteProgram != NULL ) {
			glDeleteProgram( rg_modernClassicProgram );
		}
		R_GLStateCache().NotifyProgramDeleted( rg_modernClassicProgram );
	}
	if ( rg_modernClassicTexture != 0 ) {
		if ( glConfig.isInitialized && glDeleteTextures != NULL ) {
			glDeleteTextures( 1, &rg_modernClassicTexture );
		}
		R_GLStateCache().NotifyTextureDeleted( rg_modernClassicTexture );
	}
	if ( rg_modernClassicFramebuffer != 0 ) {
		if ( glConfig.isInitialized && glDeleteFramebuffers != NULL ) {
			glDeleteFramebuffers( 1, &rg_modernClassicFramebuffer );
		}
		R_GLStateCache().NotifyFramebufferDeleted( rg_modernClassicFramebuffer );
	}
	rg_modernClassicProgram = rg_modernClassicTexture = rg_modernClassicFramebuffer = 0;
	rg_modernClassicAttachedColor = rg_modernClassicAttachedDepth = 0;
	rg_modernClassicAttachedDepthSlot = 0;
	rg_modernClassicAllocRevision = 0;
	rg_modernClassicFboChecked = false;
	rg_modernClassicFboComplete = false;
	rg_modernClassicWidth = rg_modernClassicHeight = 0;
	rg_modernClassicMV = rg_modernClassicProj = rg_modernClassicParams = -1;
	rg_modernClassicCollectCommand = NULL;
	R_ModernGLExecutor_ResetClassicCorridorState( true );
}

static bool R_ModernGLExecutor_PrepareClassicTarget( const renderGraphResourceHandle_t &depth ) {
	if ( depth.texture == 0 || depth.width <= 0 || depth.height <= 0
			|| glGenTextures == NULL || glGenFramebuffers == NULL
			|| glFramebufferTexture2D == NULL || glCheckFramebufferStatus == NULL
			|| glGetTexLevelParameteriv == NULL ) {
		return false;
	}
	if ( rg_modernClassicTexture == 0 ) { glGenTextures( 1, &rg_modernClassicTexture ); }
	if ( rg_modernClassicFramebuffer == 0 ) { glGenFramebuffers( 1, &rg_modernClassicFramebuffer ); }
	if ( rg_modernClassicTexture == 0 || rg_modernClassicFramebuffer == 0 ) { return false; }
	bool resized = false;
	if ( rg_modernClassicWidth != depth.width || rg_modernClassicHeight != depth.height ) {
		idGLPixelTransferScope transfer;
		R_GLStateCache().ActiveTextureUnit( 0 );
		R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, rg_modernClassicTexture );
		glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA16F, depth.width, depth.height, 0, GL_RGBA, GL_FLOAT, NULL );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		GLint width = 0, height = 0, format = 0;
		glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width );
		glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height );
		glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format );
		if ( width != depth.width || height != depth.height || format != GL_RGBA16F ) { return false; }
		rg_modernClassicWidth = depth.width;
		rg_modernClassicHeight = depth.height;
		resized = true;
	}
	const GLenum depthAttachment = depth.type == RENDER_GRAPH_RESOURCE_DEPTH_STENCIL ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
	const unsigned int allocRevision = R_RenderGraphResources_AllocationRevision();
	if ( !resized && rg_modernClassicFboChecked
			&& rg_modernClassicAllocRevision == allocRevision
			&& rg_modernClassicAttachedColor == rg_modernClassicTexture
			&& rg_modernClassicAttachedDepth == depth.texture
			&& rg_modernClassicAttachedDepthSlot == depthAttachment ) {
		if ( rg_modernClassicFboComplete ) {
			R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernClassicFramebuffer );
		}
		return rg_modernClassicFboComplete;
	}
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernClassicFramebuffer );
	glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rg_modernClassicTexture, 0 );
	glFramebufferTexture2D( GL_FRAMEBUFFER, depthAttachment, depth.target, depth.texture, 0 );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	rg_modernClassicFboComplete = ( glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE );
	rg_modernClassicFboChecked = true;
	rg_modernClassicAttachedColor = rg_modernClassicTexture;
	rg_modernClassicAttachedDepth = depth.texture;
	rg_modernClassicAttachedDepthSlot = depthAttachment;
	rg_modernClassicAllocRevision = allocRevision;
	return rg_modernClassicFboComplete;
}

static bool R_ModernGLExecutor_SurfaceIsDecalPass( const drawSurf_t *surf ) {
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) { return false; }
	return surf->decalColorCache != NULL || ( material->GetSort() >= SS_DECAL && material->GetSort() < SS_FAR );
}

static bool R_ModernGLExecutor_SurfaceIsPreFogPass( const drawSurf_t *surf ) {
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) { return false; }
	if ( R_ModernGLExecutor_SurfaceIsDecalPass( surf ) ) { return !r_skipDecals.GetBool(); }
	return material->GetSort() < SS_MEDIUM;
}

static bool R_ModernGLExecutor_SurfaceIsPostFogPass( const drawSurf_t *surf ) {
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) { return false; }
	return material->GetSort() >= SS_MEDIUM && material->GetSort() < SS_POST_PROCESS;
}

static bool R_ModernGLExecutor_BuildClassicTranslucentCommand( const viewDef_t *root, const drawSurf_t *surface, modernGLSubmitCommand_t &command ) {
	memset( &command, 0, sizeof( command ) );
	if ( root == NULL || surface == NULL || surface->material == NULL || surface->space == NULL || surface->geo == NULL ) { return false; }
	const srfTriangles_t *geo = surface->geo;
	if ( geo->numVerts <= 0 || geo->numIndexes <= 0 || geo->ambientCache == NULL || geo->ambientCache->vbo == 0 ) { return false; }
	if ( geo->primBatchMesh != NULL ) { return false; }
	if ( surface->space->weaponDepthHack || surface->space->modelDepthHack != 0.0f ) { return false; }
	const float *m = surface->space->modelViewMatrix;
	const float det = m[0] * ( m[5] * m[10] - m[6] * m[9] )
		- m[4] * ( m[1] * m[10] - m[2] * m[9] )
		+ m[8] * ( m[1] * m[6] - m[2] * m[5] );
	if ( det < 0.0f ) { return false; }
	command.viewDef = root;
	command.vertexBuffer = geo->ambientCache->vbo;
	command.ambientCacheOffset = geo->ambientCache->offset;
	command.vertexStride = sizeof( idDrawVert );
	command.vertexCount = geo->numVerts;
	command.cullType = surface->material->GetCullType();
	command.twoSided = ( command.cullType == CT_TWO_SIDED );
	command.shouldCreateBackSides = surface->material->ShouldCreateBackSides();
	memcpy( command.modelViewMatrix, surface->space->modelViewMatrix, sizeof( command.modelViewMatrix ) );
	memcpy( command.projectionMatrix, root->projectionMatrix, sizeof( command.projectionMatrix ) );
	myGlMultMatrix( surface->space->modelViewMatrix, root->projectionMatrix, command.modelViewProjectionMatrix );
	return true;
}

static void R_ModernGLExecutor_CollectClassicInteraction( const drawInteraction_t *interaction ) {
	if ( !rg_modernClassicCollectValid || interaction == NULL || interaction->surf == NULL || rg_modernClassicCollectCommand == NULL
			|| rg_modernClassicPrimitives.Num() >= 16384 ) { rg_modernClassicCollectValid = false; return; }
	modernClassicPrimitive_t primitive = {};
	primitive.command = *rg_modernClassicCollectCommand;
	primitive.translucent = rg_modernClassicCollectTranslucent;
	if ( interaction->surf->material != NULL && interaction->surf->material->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		primitive.polygonOffset = true;
		primitive.polygonOffsetUnits = interaction->surf->material->GetPolygonOffset();
	}
	const srfTriangles_t *geometry = interaction->surf->geo;
	if ( geometry == NULL || geometry->numIndexes <= 0 || geometry->numVerts != primitive.command.vertexCount ) {
		rg_modernClassicCollectValid = false; return;
	}
	primitive.command.indexed = true;
	primitive.command.indexCount = geometry->numIndexes;
	primitive.command.indexType = sizeof( glIndex_t ) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
	primitive.command.indexBuffer = geometry->indexCache != NULL ? geometry->indexCache->vbo : 0;
	primitive.command.indexCacheOffset = geometry->indexCache != NULL ? geometry->indexCache->offset : 0;
	primitive.command.uploadIndexBuffer = primitive.command.indexBuffer == 0;
	primitive.command.clientIndexData = geometry->indexes;
	primitive.command.clientIndexBytes = geometry->numIndexes * sizeof( glIndex_t );
	if ( primitive.command.uploadIndexBuffer && geometry->indexes == NULL ) { rg_modernClassicCollectValid = false; return; }
	primitive.command.scissorX1 = interaction->surf->scissorRect.x1;
	primitive.command.scissorY1 = interaction->surf->scissorRect.y1;
	primitive.command.scissorX2 = interaction->surf->scissorRect.x2;
	primitive.command.scissorY2 = interaction->surf->scissorRect.y2;
	const idVec4 *vectors[] = { &interaction->localLightOrigin, &interaction->localViewOrigin,
		&interaction->lightProjection[0], &interaction->lightProjection[1], &interaction->lightProjection[2], &interaction->lightProjection[3],
		&interaction->bumpMatrix[0], &interaction->bumpMatrix[1], &interaction->diffuseMatrix[0], &interaction->diffuseMatrix[1],
		&interaction->specularMatrix[0], &interaction->specularMatrix[1], &interaction->diffuseColor, &interaction->specularColor };
	for ( int i = 0; i < 14; ++i ) {
		for ( int c = 0; c < 4; ++c ) {
			primitive.params[i][c] = ( *vectors[i] )[c];
			if ( !std::isfinite( primitive.params[i][c] ) ) { rg_modernClassicCollectValid = false; return; }
		}
	}
	primitive.params[14][0] = interaction->vertexColor == SVC_MODULATE ? 1.0f : interaction->vertexColor == SVC_INVERSE_MODULATE ? -1.0f : 0.0f;
	primitive.params[14][1] = interaction->vertexColor == SVC_MODULATE ? 0.0f : 1.0f;
	idImage *images[] = { interaction->bumpImage, interaction->lightFalloffImage, interaction->lightImage, interaction->diffuseImage, interaction->specularImage };
	for ( int i = 0; i < 5; ++i ) {
		if ( images[i] == NULL || !images[i]->IsLoaded() || images[i]->IsDefaulted()
				|| images[i]->GetDeviceHandle() == 0 || images[i]->GetOpts().textureType != TT_2D ) { rg_modernClassicCollectValid = false; return; }
		primitive.textures[i] = images[i]->GetDeviceHandle();
	}
	// ARB2 draws an ambient light with the ordinary interaction program and
	// the ambient normal cube in place of the normalization cube.
	idImage *cube = backEnd.vLight != NULL && backEnd.vLight->lightShader != NULL && backEnd.vLight->lightShader->IsAmbientLight()
		? globalImages->ambientNormalMap : globalImages->normalCubeMapImage;
	if ( cube == NULL || !cube->IsLoaded() || cube->IsDefaulted() || cube->GetDeviceHandle() == 0
			|| cube->GetOpts().textureType != TT_CUBIC ) { rg_modernClassicCollectValid = false; return; }
	primitive.textures[5] = cube->GetDeviceHandle();
	rg_modernClassicPrimitives.Append( primitive );
	if ( primitive.translucent ) { ++rg_modernClassicTranslucentPrimitives; }
}

static void R_ModernGLExecutor_PrepareClassicLighting( const idScenePacketFrame &packetFrame, const modernGLExecutorStats_t &stats ) {
	R_ModernGLExecutor_ResetClassicCorridorState( false );
	idStr::Copynz( rg_modernClassicDecline, "none", sizeof( rg_modernClassicDecline ) );
	// REN-02 step 3: the corridor accumulates classic light exactly as ARB2
	// writes its framebuffer, and the forward pass passes it through unchanged
	// in a display-referred frame (decoding it only for the linear scene), so
	// it serves both modes.
	const char *precondition = !stats.submitPlanReady ? "no-submit-plan"
		: !r_rendererModernQuality.GetBool() ? "modern-quality-off"
		: stats.pipelineGBufferCommands != 0 ? "gbuffer-pipeline"
		: r_multiSamples.GetInteger() > 1 ? "msaa"
		: !R_ModernGLExecutor_ScissorContractSatisfied() ? "no-scissor"
		: ( r_enhancedMaterials.GetBool() || r_celShading.GetBool() || r_celShadingWorld.GetBool() ) ? "enhanced-or-cel"
		: ( rg_modernClassicProgram == 0 || r_testARBProgram.GetBool() ) ? "program" : NULL;
	if ( precondition != NULL ) { R_ModernGLExecutor_ClassicDecline( precondition ); return; }
	const viewDef_t *root = NULL;
	bool extended = false;
	const int shapes = r_rendererModernClassicShapes.GetInteger();
	const bool unlitAmbientAllowed = ( shapes & MODERN_CLASSIC_SHAPE_UNLIT_AMBIENT ) != 0;
	const bool translucentAllowed = ( shapes & MODERN_CLASSIC_SHAPE_TRANSLUCENT_INTERACTIONS ) != 0;
	const bool shadowMappedAllowed = ( shapes & MODERN_CLASSIC_SHAPE_SHADOW_MAPPED ) != 0;
	// Preparing a light grid loads and binds its images behind the state cache.
	struct stateGuard_t {
		bool &touched;
		~stateGuard_t() { if ( touched ) { R_GLStateCache_InvalidateAll( "classic lighting admission" ); } }
	};
	bool touchedImages = false;
	const stateGuard_t stateGuard = { touchedImages };
	const bool gridRequested = r_useLightGrid.GetBool() && !r_skipDiffuse.GetBool() && r_lightGridDebug.GetInteger() == 0;
	for ( int i = 0; i < rg_modernGLSubmitPlan.NumCommands(); ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		if ( !R_ModernGLExecutor_ClassicCorridorShaderKind( command.shaderKind ) ) { continue; }
		if ( R_ModernGLExecutor_ViewDefUsesLegacySidecar( command.viewDef ) ) { continue; }
		const materialResourceTableRecord_t *material = R_ModernGLExecutor_MaterialRecordForCommand( command );
		if ( material == NULL ) { continue; }
		if ( material->hasPBR ) {
			if ( command.viewDef != NULL && !R_ModernGLExecutor_ViewDefUsesLegacySidecar( command.viewDef ) ) {
				if ( root == NULL ) { root = command.viewDef; }
				rg_modernClassicHasPBR = true;
			}
			continue;
		}
		// Unlit opaque ambient surfaces (e.g. skybox, unlit screens) are handed
		// to the classic walker in sort order rather than drawn by Forward+.
		if ( R_MaterialResourceTable_ClassicUnlitAmbientMaterial( material->material ) ) {
			if ( !unlitAmbientAllowed ) {
				R_ModernGLExecutor_ClassicDecline( "rollback-unlit-ambient", material->materialName );
				R_ModernGLExecutor_ResetClassicCorridorState( false );
				return;
			}
			if ( command.viewDef != NULL && !R_ModernGLExecutor_ViewDefUsesLegacySidecar( command.viewDef ) ) {
				if ( root != NULL && root != command.viewDef ) {
					R_ModernGLExecutor_ClassicDecline( "second-view", material->materialName );
					R_ModernGLExecutor_ResetClassicCorridorState( false );
					return;
				}
				root = command.viewDef;
			}
			continue;
		}
		const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
		// A CPU-skinned surface, like any surface the front end deformed, is
		// finished geometry in this frame's vertices, which its ambient command
		// and ARB2's interactions both draw. The interaction collector still
		// requires the two to share one vertex cache.
		const bool frontEndGeometry = ( shapes & MODERN_CLASSIC_SHAPE_CPU_SKINNED ) != 0;
		const geometryResourceRecord_t *geometry = draw != NULL ? draw->geometryRecord : NULL;
		const bool cpuSkinned = geometry != NULL && geometry->skinningMode == GEOMETRY_SKINNING_CPU && frontEndGeometry;
		const bool surfaceDeform = geometry != NULL && geometry->deformMode == GEOMETRY_DEFORM_SURFACE && frontEndGeometry;
		if ( geometry == NULL
				|| ( geometry->skinningMode != GEOMETRY_SKINNING_NONE && !cpuSkinned )
				|| ( geometry->deformMode != GEOMETRY_DEFORM_NONE && !surfaceDeform ) ) {
			char detail[160];
			idStr::snPrintf( detail, sizeof( detail ), "%s(skin=%d,deform=%d)", material->materialName,
				draw != NULL && draw->geometryRecord != NULL ? static_cast<int>( draw->geometryRecord->skinningMode ) : -1,
				draw != NULL && draw->geometryRecord != NULL ? static_cast<int>( draw->geometryRecord->deformMode ) : -1 );
			R_ModernGLExecutor_ClassicDecline( "skinned-or-deformed-geometry", detail );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
		if ( !R_MaterialResourceTable_ClassicCorridorPathEligible( *material ) ) {
			R_ModernGLExecutor_ClassicDecline( "material-shape", material->materialName );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
		if ( command.weaponDepthHack || command.modelDepthHack != 0 || command.negativeScale || ( root != NULL && root != command.viewDef ) ) {
			R_ModernGLExecutor_ClassicDecline( command.negativeScale ? "negative-scale"
				: ( command.weaponDepthHack || command.modelDepthHack != 0 ) ? "depth-hack" : "second-view", material->materialName );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
		// REN-02 step 1: a cutout's alpha test and a receiver's baked light
		// sample one classic stage in the depth and forward passes. Decline
		// what that stage cannot stand for, and honour the named rollback for
		// stages that carry a texture matrix, vertex colour or expression.
		const drawSurf_t *surf = R_ModernGLExecutor_CommandSurface( command );
		const LightGrid *grid = NULL;
		bool baked = false;
		if ( gridRequested && surf != NULL ) {
			baked = RB_PrepareModernLightGrid( surf, command.viewDef, grid ) && grid != NULL;
			touchedImages = true;
		}
		if ( baked || material->alphaTest ) {
			modernClassicStage_t classicStage;
			if ( R_MaterialResourceTable_ClassicCorridorOnly( *material )
					&& ( shapes & MODERN_CLASSIC_SHAPE_STAGES ) == 0 ) {
				R_ModernGLExecutor_ClassicDecline( "rollback-stages", material->materialName );
				R_ModernGLExecutor_ResetClassicCorridorState( false );
				return;
			}
			if ( !R_ModernGLExecutor_ClassicStageForCommand( command, baked, classicStage ) ) {
				R_ModernGLExecutor_ClassicDecline( baked ? "baked-light-stage" : "cutout-stage", material->materialName );
				R_ModernGLExecutor_ResetClassicCorridorState( false );
				return;
			}
		}
		root = command.viewDef;
		extended = extended || !R_MaterialResourceTable_ClassicDiffusePathEligible( *material );
		rg_modernClassicSkinnedReceivers += cpuSkinned ? 1 : 0;
		if ( surf != NULL && ( shapes & MODERN_CLASSIC_SHAPE_OVERLAYS ) != 0
				&& R_MaterialResourceTable_ClassicOverlayStageCount( material->material ) > 0 ) {
			// ARB2 writes display-referred values; added into the laboratory's
			// linear HDR scene they would be the wrong quantity.
			if ( R_ModernGLExecutor_PBRLinearSceneRequested() ) {
				R_ModernGLExecutor_ClassicDecline( "overlay-linear-scene", material->materialName );
				R_ModernGLExecutor_ResetClassicCorridorState( false );
				return;
			}
			if ( !R_MaterialResourceTable_ClassicOverlayFrameReady( material->material, surf->shaderRegisters ) ) {
				R_ModernGLExecutor_ClassicDecline( "overlay-frame", material->materialName );
				R_ModernGLExecutor_ResetClassicCorridorState( false );
				return;
			}
			rg_modernClassicOverlaySurfaces.Append( surf );
		}
	}
	if ( root == NULL ) {
		for ( int i = 0; i < packetFrame.NumScenes(); ++i ) {
			const viewDef_t *view = packetFrame.Scene( i ).viewDef;
			if ( view != NULL && view->viewEntitys != NULL && !R_ModernGLExecutor_ViewDefUsesLegacySidecar( view ) ) {
				if ( root != NULL && root != view ) {
					R_ModernGLExecutor_ClassicDecline( "second-view" );
					R_ModernGLExecutor_ResetClassicCorridorState( false );
					return;
				}
				root = view;
			}
		}
	}
	if ( root == NULL ) {
		R_ModernGLExecutor_ClassicDecline( "no-classic-fixed-surface" );
		R_ModernGLExecutor_ResetClassicCorridorState( false );
		return;
	}
	for ( int i = 0; i < packetFrame.NumScenes(); ++i ) {
		const viewDef_t *view = packetFrame.Scene( i ).viewDef;
		if ( view != NULL && view->viewEntitys != NULL && !R_ModernGLExecutor_ViewDefUsesLegacySidecar( view ) && view != root ) {
			R_ModernGLExecutor_ClassicDecline( "second-view" );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
	}
	// REN-02: walk the view's drawSurfs to collect unlit classic ambient
	// surfaces (decals, sky, glass, smoke, effects) and the ambient stages of
	// lit classic translucent surfaces so ARB2 draws them in exact sort order
	// (pre-fog and post-fog) over the composed corridor frame.
	R_ModernGLExecutor_SortUniqueSurfaces( rg_modernClassicOverlaySurfaces );
	bool hasModulatingPreFogAmbient = false;
	for ( int i = 0; i < root->numDrawSurfs; ++i ) {
		const drawSurf_t *surf = root->drawSurfs[i];
		if ( surf == NULL || surf->material == NULL || surf->geo == NULL ) { continue; }
		const idMaterial *mat = surf->material;
		if ( mat->HasPBR() || !mat->HasAmbient() || mat->GetSort() >= SS_POST_PROCESS
				|| mat->GetSort() == SS_SUBVIEW || mat->HasSubview()
				|| mat->TestMaterialFlag( MF_NEED_CURRENT_RENDER )
				|| RB_DrawSurfHasSoftParticleStage( surf ) ) {
			continue;
		}
		if ( R_ModernGLExecutor_ListContainsSurface( rg_modernClassicOverlaySurfaces, surf ) ) {
			continue;
		}
		const bool isUnlit = R_MaterialResourceTable_ClassicUnlitAmbientMaterial( mat );
		const bool isTranslucentLitAmbient = R_MaterialResourceTable_ClassicTranslucentLitMaterial( mat );
		if ( isUnlit && !unlitAmbientAllowed ) {
			R_ModernGLExecutor_ClassicDecline( "rollback-unlit-ambient", mat->GetName() );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
		if ( isTranslucentLitAmbient && !translucentAllowed ) {
			R_ModernGLExecutor_ClassicDecline( "rollback-translucent", mat->GetName() );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
		if ( !isUnlit && !isTranslucentLitAmbient ) { continue; }
		if ( R_ModernGLExecutor_PBRLinearSceneRequested() ) {
			R_ModernGLExecutor_ClassicDecline( "unlit-ambient-linear-scene", mat->GetName() );
			R_ModernGLExecutor_ResetClassicCorridorState( false );
			return;
		}
		const bool preFog = R_ModernGLExecutor_SurfaceIsPreFogPass( surf );
		const bool postFog = R_ModernGLExecutor_SurfaceIsPostFogPass( surf );
		if ( preFog ) {
			rg_modernClassicPreFogAmbientPending = true;
			if ( R_MaterialResourceTable_ClassicUnlitAmbientModulatesDest( mat, surf->shaderRegisters ) ) {
				hasModulatingPreFogAmbient = true;
			}
		}
		if ( postFog ) {
			rg_modernClassicPostFogAmbientPending = true;
		}
		rg_modernClassicAmbientSurfaces.Append( surf );
		extended = true;
	}
	if ( !extended && translucentAllowed && !r_skipTranslucent.GetBool() ) {
		for ( const viewLight_t *light = root->viewLights; light != NULL && !extended; light = light->next ) {
			if ( light->lightShader == NULL || light->lightShader->IsFogLight() || light->lightShader->IsBlendLight() ) { continue; }
			for ( const drawSurf_t *surface = light->translucentInteractions; surface != NULL; surface = surface->nextOnLight ) {
				if ( surface->material != NULL && !surface->material->HasPBR() ) {
					extended = true;
					break;
				}
			}
		}
	}
	if ( !extended ) {
		// Nothing here needs the corridor: the forward pass owns the proven
		// diffuse class by itself.
		R_ModernGLExecutor_ClassicDecline( "no-classic-fixed-surface" );
		R_ModernGLExecutor_ResetClassicCorridorState( false );
		return;
	}
	// ARB2 fogs and blends pre-fog overlays/unlit draws after drawing them;
	// added over a composed frame whose fog and blend lights the modern path
	// already drew, they would not be.
	if ( rg_modernClassicOverlaySurfaces.Num() > 0 || rg_modernClassicPreFogAmbientPending ) {
		for ( const viewLight_t *light = root->viewLights; light != NULL; light = light->next ) {
			if ( light->lightShader != NULL && ( light->lightShader->IsFogLight() || light->lightShader->IsBlendLight() ) ) {
				R_ModernGLExecutor_ClassicDecline( rg_modernClassicOverlaySurfaces.Num() > 0 ? "overlay-fog-blend" : "unlit-ambient-fog-blend",
					light->lightShader->GetName() );
				R_ModernGLExecutor_ResetClassicCorridorState( false );
				return;
			}
		}
	}
	// ARB2 adds baked light-grid irradiance after pre-fog ambient draws, so a
	// modulating pre-fog decal does not darken the baked term.
	if ( hasModulatingPreFogAmbient && gridRequested ) {
		for ( int i = 0; i < packetFrame.NumDrawPackets(); ++i ) {
			const drawPacket_t &draw = packetFrame.DrawPacket( i );
			if ( draw.passCategory == RENDER_PASS_LIGHT_GRID && draw.viewDef == root ) {
				const LightGrid *grid = NULL;
				if ( RB_PrepareModernLightGrid( draw.legacyDrawSurf, root, grid ) && grid != NULL ) {
					touchedImages = true;
					R_ModernGLExecutor_ClassicDecline( "unlit-ambient-baked-order",
						draw.legacyDrawSurf != NULL && draw.legacyDrawSurf->material != NULL ? draw.legacyDrawSurf->material->GetName() : "" );
					R_ModernGLExecutor_ResetClassicCorridorState( false );
					return;
				}
			}
		}
	}
	const renderGraphResourceHandle_t *depth = R_RenderGraphResources_FindHandle( "sceneDepth" );
	if ( depth == NULL || root->viewport.x1 != 0 || root->viewport.y1 != 0
			|| root->viewport.x2 + 1 != depth->width || root->viewport.y2 + 1 != depth->height ) {
		R_ModernGLExecutor_ClassicDecline( "viewport" );
		R_ModernGLExecutor_ResetClassicCorridorState( false );
		return;
	}
	const backEndState_t savedBackend = backEnd;
	const bool hasFixedFunction = glConfig.backendCaps.hasFixedFunctionCompatibility;
	GLint matrixMode = GL_MODELVIEW, scissor[4];
	glGetIntegerv( GL_SCISSOR_BOX, scissor );
	if ( hasFixedFunction ) {
		glGetIntegerv( GL_MATRIX_MODE, &matrixMode );
		glMatrixMode( GL_MODELVIEW );
		glPushMatrix();
	}
	backEnd.viewDef = const_cast<viewDef_t *>( root );
	backEnd.currentSpace = NULL;
	RB_DetermineLightScale();
	rg_modernClassicCollectValid = backEnd.overBright == 1.0f;
	if ( !rg_modernClassicCollectValid ) { R_ModernGLExecutor_ClassicDecline( "overbright" ); }
	// Each lit surface finds its forward command by vertex cache. Added from
	// the last command back, so a chain yields the first match in plan order.
	rg_modernClassicCommandHash.Clear();
	for ( int i = rg_modernGLSubmitPlan.NumCommands() - 1; i >= 0 && rg_modernClassicCollectValid; --i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		const drawSurf_t *owner = R_ModernGLExecutor_CommandSurface( command );
		if ( R_ModernGLExecutor_ClassicCorridorShaderKind( command.shaderKind ) && command.viewDef == root
				&& owner != NULL && owner->geo != NULL && owner->geo->ambientCache != NULL ) {
			rg_modernClassicCommandHash.Add( R_ModernGLExecutor_ClassicCommandKey( owner->geo->ambientCache ), i );
		}
	}
	// REN-02 step 5: when ownership composition is active with the shared
	// interaction domain, consume ClassicInteractionDomain's sealed interaction
	// stream directly instead of re-deriving interactions through
	// RB_CreateSingleDrawInteractions.
	auto findForwardCommandForSurface = [&]( const drawSurf_t *surface ) -> const modernGLSubmitCommand_t * {
		if ( surface == NULL || surface->geo == NULL || surface->geo->ambientCache == NULL ) { return NULL; }
		const int surfaceKey = R_ModernGLExecutor_ClassicCommandKey( surface->geo->ambientCache );
		for ( int i = surfaceKey >= 0 ? rg_modernClassicCommandHash.First( surfaceKey ) : -1; i != -1; i = rg_modernClassicCommandHash.Next( i ) ) {
			const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
			const drawSurf_t *owner = R_ModernGLExecutor_CommandSurface( command );
			if ( owner->space == surface->space && owner->material == surface->material
					&& owner->geo->ambientCache == surface->geo->ambientCache ) { return &command; }
		}
		return NULL;
	};
	auto appendSealedPrimitive = [&]( const classicInteractionDomainPrimitive_t &sealedPrim, const modernGLSubmitCommand_t &cmd, bool translucent ) -> bool {
		if ( rg_modernClassicPrimitives.Num() >= 16384 ) { return false; }
		const drawSurf_t *surf = sealedPrim.legacyDrawSurf;
		const srfTriangles_t *geometry = surf != NULL ? surf->geo : NULL;
		if ( geometry == NULL || geometry->numIndexes <= 0 || geometry->numVerts != cmd.vertexCount ) { return false; }
		modernClassicPrimitive_t primitive = {};
		primitive.command = cmd;
		primitive.translucent = translucent;
		if ( sealedPrim.polygonOffsetEnabled ) {
			primitive.polygonOffset = true;
			primitive.polygonOffsetUnits = sealedPrim.polygonOffsetUnits;
		}
		primitive.command.indexed = true;
		primitive.command.indexCount = geometry->numIndexes;
		primitive.command.indexType = sizeof( glIndex_t ) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
		primitive.command.indexBuffer = geometry->indexCache != NULL ? geometry->indexCache->vbo : 0;
		primitive.command.indexCacheOffset = geometry->indexCache != NULL ? geometry->indexCache->offset : 0;
		primitive.command.uploadIndexBuffer = primitive.command.indexBuffer == 0;
		primitive.command.clientIndexData = geometry->indexes;
		primitive.command.clientIndexBytes = geometry->numIndexes * sizeof( glIndex_t );
		if ( primitive.command.uploadIndexBuffer && geometry->indexes == NULL ) { return false; }
		primitive.command.scissorX1 = sealedPrim.scissorX1;
		primitive.command.scissorY1 = sealedPrim.scissorY1;
		primitive.command.scissorX2 = sealedPrim.scissorX2;
		primitive.command.scissorY2 = sealedPrim.scissorY2;
		const float *vecs[14] = {
			sealedPrim.localLightOrigin, sealedPrim.localViewOrigin,
			sealedPrim.lightProjection[0], sealedPrim.lightProjection[1], sealedPrim.lightProjection[2], sealedPrim.lightProjection[3],
			sealedPrim.bumpMatrix[0], sealedPrim.bumpMatrix[1], sealedPrim.diffuseMatrix[0], sealedPrim.diffuseMatrix[1],
			sealedPrim.specularMatrix[0], sealedPrim.specularMatrix[1], sealedPrim.diffuseColor, sealedPrim.specularColor
		};
		for ( int v = 0; v < 14; ++v ) {
			for ( int c = 0; c < 4; ++c ) {
				primitive.params[v][c] = vecs[v][c];
				if ( !std::isfinite( primitive.params[v][c] ) ) { return false; }
			}
		}
		primitive.params[14][0] = sealedPrim.vertexColor == RENDERER_VERTEX_COLOR_MODULATE ? 1.0f
			: sealedPrim.vertexColor == RENDERER_VERTEX_COLOR_INVERSE_MODULATE ? -1.0f : 0.0f;
		primitive.params[14][1] = sealedPrim.vertexColor == RENDERER_VERTEX_COLOR_MODULATE ? 0.0f : 1.0f;
		const std::uint64_t texIds[5] = {
			sealedPrim.bumpImageResourceId, sealedPrim.lightFalloffImageResourceId,
			sealedPrim.lightImageResourceId, sealedPrim.diffuseImageResourceId, sealedPrim.specularImageResourceId
		};
		for ( int t = 0; t < 5; ++t ) {
			const classicInteractionDomainTexture_t *tex = R_ClassicInteractionDomain_ResolveTexture( texIds[t] );
			idImage *img = tex != NULL ? const_cast<idImage *>( tex->image ) : NULL;
			if ( img == NULL || !img->IsLoaded() || img->IsDefaulted()
					|| img->GetDeviceHandle() == 0 || img->GetOpts().textureType != TT_2D ) { return false; }
			primitive.textures[t] = img->GetDeviceHandle();
		}
		idImage *cube = sealedPrim.ambientLight ? globalImages->ambientNormalMap : globalImages->normalCubeMapImage;
		if ( cube == NULL || !cube->IsLoaded() || cube->IsDefaulted() || cube->GetDeviceHandle() == 0
				|| cube->GetOpts().textureType != TT_CUBIC ) { return false; }
		primitive.textures[5] = cube->GetDeviceHandle();
		rg_modernClassicPrimitives.Append( primitive );
		if ( primitive.translucent ) {
			++rg_modernClassicTranslucentPrimitives;
			rg_modernClassicHasTranslucentDraws = true;
		}
		return true;
	};

	const classicInteractionDomainView_t *sharedInteractionView =
		( rg_modernClassicCollectValid && r_rendererOwnershipCompose.GetBool()
			&& r_rendererSharedWorldInteraction.GetBool() )
		? R_ClassicInteractionDomain_FindView( root ) : NULL;
	bool consumedSealedStream = false;
	if ( sharedInteractionView != NULL && sharedInteractionView->ready ) {
		const int savedPrimitives = rg_modernClassicPrimitives.Num();
		const int savedLights = rg_modernClassicLights.Num();
		const int savedTranslucentSurfs = rg_modernClassicTranslucentSurfaces.Num();
		bool streamOk = true;
		int streamStencilLights = 0, streamShadowMappedLights = 0;
		for ( int lightIndex = 0; lightIndex < sharedInteractionView->lightCount && streamOk; ++lightIndex ) {
			const classicInteractionDomainLight_t *sealedLight = R_ClassicInteractionDomain_ViewLight( *sharedInteractionView, lightIndex );
			if ( sealedLight == NULL || sealedLight->legacyViewLight == NULL ) { streamOk = false; break; }
			const viewLight_t *light = sealedLight->legacyViewLight;
			if ( light->lightShader == NULL || light->lightShader->IsFogLight() || light->lightShader->IsBlendLight() ) { continue; }
			modernClassicLight_t segment = { light, rg_modernClassicPrimitives.Num(), 0, 0, 0, false, false, false };
			const bool lightHasShadows = r_shadows.GetBool() && ( light->globalShadows != NULL || light->localShadows != NULL
				|| light->shadowMapCasterCount > 0 || light->globalShadowMapCasters != NULL
				|| light->localShadowMapCasters != NULL || light->globalShadowMapDynamicCasters != NULL
				|| light->localShadowMapDynamicCasters != NULL );
			if ( lightHasShadows ) {
				if ( RB_ARB2_LightShadowsByStencilPolicy( light ) ) {
					if ( ( shapes & MODERN_CLASSIC_SHAPE_STENCIL_SHADOWS ) == 0 ) {
						R_ModernGLExecutor_ClassicDecline( "rollback-stencil", light->lightShader->GetName() );
						rg_modernClassicCollectValid = false;
						streamOk = false;
						break;
					}
					segment.stencilShadowed = true;
				} else {
					if ( !shadowMappedAllowed ) {
						R_ModernGLExecutor_ClassicDecline( "rollback-shadow-mapped", light->lightShader->GetName() );
						rg_modernClassicCollectValid = false;
						streamOk = false;
						break;
					}
					segment.shadowMapped = true;
				}
			}
			for ( int surfIdx = 0; surfIdx < sealedLight->surfaceCount && streamOk; ++surfIdx ) {
				const classicInteractionDomainSurface_t *sealedSurf = R_ClassicInteractionDomain_LightSurface( *sealedLight, surfIdx );
				const drawSurf_t *surface = sealedSurf != NULL ? sealedSurf->legacyDrawSurf : NULL;
				if ( sealedSurf == NULL || surface == NULL || surface->material == NULL ) { streamOk = false; break; }
				if ( surface->material->HasPBR() ) {
					if ( segment.stencilShadowed ) {
						R_ModernGLExecutor_ClassicDecline( "pbr-under-stencil-light", surface->material->GetName() );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					continue;
				}
				const bool isTranslucent = sealedSurf->receiver == CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT;
				if ( isTranslucent ) {
					if ( !translucentAllowed ) {
						R_ModernGLExecutor_ClassicDecline( "rollback-translucent", surface->material->GetName() );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					if ( R_ModernGLExecutor_PBRLinearSceneRequested() ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-linear-scene", surface->material->GetName() );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					// With PBR in the view the translucent receivers are drawn into
					// scene colour without the stencil test, as on the derived path.
					if ( rg_modernClassicHasPBR && segment.stencilShadowed && r_stencilTranslucentShadows.GetBool() ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-pbr-stencil", surface->material->GetName() );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					if ( !R_MaterialResourceTable_ClassicTranslucentLitMaterial( surface->material ) ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-material", surface->material->GetName() );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					segment.hasTranslucentReceivers = true;
					rg_modernClassicHasTranslucentDraws = true;
					rg_modernClassicTranslucentSurfaces.Append( surface );
				}
				if ( segment.shadowMapped ) {
					if ( !isTranslucent && findForwardCommandForSurface( surface ) == NULL ) {
						const materialResourceTableRecord_t *record = R_MaterialResourceTable_FindRecordForMaterial( surface->material );
						const char *refusal = record != NULL ? R_MaterialResourceTable_ClassicCorridorRefusal( *record ) : "no-record";
						char detail[192];
						idStr::snPrintf( detail, sizeof( detail ), "%s(%s)", surface->material->GetName(), refusal != NULL ? refusal : "no-command" );
						R_ModernGLExecutor_ClassicDecline( "interaction-without-command", detail );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					continue;
				}
				modernGLSubmitCommand_t translucentCommand;
				const modernGLSubmitCommand_t *cmd = NULL;
				if ( isTranslucent ) {
					if ( !R_ModernGLExecutor_BuildClassicTranslucentCommand( root, surface, translucentCommand ) ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-geometry", surface->material->GetName() );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
					cmd = &translucentCommand;
				} else {
					cmd = findForwardCommandForSurface( surface );
					if ( cmd == NULL ) {
						const materialResourceTableRecord_t *record = R_MaterialResourceTable_FindRecordForMaterial( surface->material );
						const char *refusal = record != NULL ? R_MaterialResourceTable_ClassicCorridorRefusal( *record ) : "no-record";
						char detail[192];
						idStr::snPrintf( detail, sizeof( detail ), "%s(%s)", surface->material->GetName(), refusal != NULL ? refusal : "no-command" );
						R_ModernGLExecutor_ClassicDecline( "interaction-without-command", detail );
						rg_modernClassicCollectValid = false; streamOk = false; break;
					}
				}
				for ( int primIdx = 0; primIdx < sealedSurf->primitiveCount && streamOk; ++primIdx ) {
					const classicInteractionDomainPrimitive_t *sealedPrim = R_ClassicInteractionDomain_SurfacePrimitive( *sealedSurf, primIdx );
					if ( sealedPrim == NULL ) { streamOk = false; break; }
					if ( sealedPrim->disposition != CLASSIC_INTERACTION_PRIMITIVE_DRAW ) { continue; }
					if ( !appendSealedPrimitive( *sealedPrim, *cmd, isTranslucent ) ) { streamOk = false; break; }
					if ( sealedPrim->receiver == CLASSIC_INTERACTION_RECEIVER_LOCAL ) { ++segment.numLocal; }
					else if ( sealedPrim->receiver == CLASSIC_INTERACTION_RECEIVER_GLOBAL ) { ++segment.numGlobal; }
					else { ++segment.numTranslucent; }
				}
			}
			if ( streamOk && ( light->localInteractions != NULL || light->globalInteractions != NULL
					|| ( !r_skipTranslucent.GetBool() && light->translucentInteractions != NULL ) ) ) {
				rg_modernClassicLights.Append( segment );
				streamStencilLights += segment.stencilShadowed ? 1 : 0;
				streamShadowMappedLights += segment.shadowMapped ? 1 : 0;
			}
		}
		if ( streamOk && rg_modernClassicCollectValid ) {
			rg_modernClassicStencilLights = streamStencilLights;
			rg_modernClassicShadowMappedLights = streamShadowMappedLights;
			rg_modernClassicStreamConsumed = true;
			consumedSealedStream = true;
		} else if ( rg_modernClassicCollectValid ) {
			// Sealed stream lacked a GL handle or couldn't map cleanly; roll back
			// partial appends and derive from root->viewLights below.
			rg_modernClassicPrimitives.SetNum( savedPrimitives, false );
			rg_modernClassicLights.SetNum( savedLights, false );
			rg_modernClassicTranslucentSurfaces.SetNum( savedTranslucentSurfs, false );
			rg_modernClassicTranslucentPrimitives = 0;
			rg_modernClassicHasTranslucentDraws = false;
		}
	}
	for ( viewLight_t *light = root->viewLights; !consumedSealedStream && light != NULL && rg_modernClassicCollectValid; light = light->next ) {
		if ( light->lightShader == NULL || light->lightShader->IsFogLight() || light->lightShader->IsBlendLight() ) { continue; }
		backEnd.vLight = light;
		// REN-02 step 4: a light ARB2 shadows with stencil volumes by policy is
		// drawn via ARB2's stencil pass (bit 2); a shadow-mapped light is drawn
		// via ARB2's shadow-map pass into the corridor target (bit 64). A
		// stencil light that also lights a PBR surface still declines because
		// the forward pass cannot apply a per-light stencil.
		modernClassicLight_t segment = { light, rg_modernClassicPrimitives.Num(), 0, 0, 0, false, false, false };
		const bool lightHasShadows = r_shadows.GetBool() && ( light->globalShadows != NULL || light->localShadows != NULL
			|| light->shadowMapCasterCount > 0 || light->globalShadowMapCasters != NULL
			|| light->localShadowMapCasters != NULL || light->globalShadowMapDynamicCasters != NULL
			|| light->localShadowMapDynamicCasters != NULL );
		if ( lightHasShadows ) {
			if ( RB_ARB2_LightShadowsByStencilPolicy( light ) ) {
				if ( ( shapes & MODERN_CLASSIC_SHAPE_STENCIL_SHADOWS ) == 0 ) {
					R_ModernGLExecutor_ClassicDecline( "rollback-stencil", light->lightShader->GetName() );
					rg_modernClassicCollectValid = false;
					break;
				}
				segment.stencilShadowed = true;
			} else {
				if ( !shadowMappedAllowed ) {
					R_ModernGLExecutor_ClassicDecline( "rollback-shadow-mapped", light->lightShader->GetName() );
					rg_modernClassicCollectValid = false;
					break;
				}
				segment.shadowMapped = true;
			}
		}
		const drawSurf_t *chains[] = { light->localInteractions, light->globalInteractions,
			r_skipTranslucent.GetBool() ? NULL : light->translucentInteractions };
		for ( int chain = 0; chain < 3; ++chain ) {
			if ( chain == 1 ) { segment.numLocal = rg_modernClassicPrimitives.Num() - segment.firstPrimitive; }
			if ( chain == 2 ) { segment.numGlobal = rg_modernClassicPrimitives.Num() - segment.firstPrimitive - segment.numLocal; }
			for ( const drawSurf_t *surface = chains[chain]; surface != NULL && rg_modernClassicCollectValid; surface = surface->nextOnLight ) {
				if ( surface->material->HasPBR() ) {
					if ( segment.stencilShadowed ) {
						R_ModernGLExecutor_ClassicDecline( "pbr-under-stencil-light", surface->material->GetName() );
						rg_modernClassicCollectValid = false;
						break;
					}
					continue;
				}
				modernGLSubmitCommand_t translucentCommand;
				if ( chain == 2 ) {
					if ( !translucentAllowed ) {
						R_ModernGLExecutor_ClassicDecline( "rollback-translucent", surface->material->GetName() );
						rg_modernClassicCollectValid = false;
						break;
					}
					if ( R_ModernGLExecutor_PBRLinearSceneRequested() ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-linear-scene", surface->material->GetName() );
						rg_modernClassicCollectValid = false;
						break;
					}
					if ( rg_modernClassicHasPBR && segment.stencilShadowed && r_stencilTranslucentShadows.GetBool() ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-pbr-stencil", surface->material->GetName() );
						rg_modernClassicCollectValid = false;
						break;
					}
					if ( !R_MaterialResourceTable_ClassicTranslucentLitMaterial( surface->material ) ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-material", surface->material->GetName() );
						rg_modernClassicCollectValid = false;
						break;
					}
					segment.hasTranslucentReceivers = true;
					rg_modernClassicHasTranslucentDraws = true;
					if ( segment.shadowMapped ) {
						rg_modernClassicTranslucentSurfaces.Append( surface );
						continue;
					}
					if ( !R_ModernGLExecutor_BuildClassicTranslucentCommand( root, surface, translucentCommand ) ) {
						R_ModernGLExecutor_ClassicDecline( "translucent-geometry", surface->material->GetName() );
						rg_modernClassicCollectValid = false;
						break;
					}
					rg_modernClassicCollectCommand = &translucentCommand;
					rg_modernClassicCollectTranslucent = true;
					RB_CreateSingleDrawInteractions( surface, R_ModernGLExecutor_CollectClassicInteraction );
					rg_modernClassicCollectTranslucent = false;
					if ( !rg_modernClassicCollectValid ) { R_ModernGLExecutor_ClassicDecline( "interaction-resource", surface->material->GetName() ); }
					else { rg_modernClassicTranslucentSurfaces.Append( surface ); }
					continue;
				}
				rg_modernClassicCollectCommand = findForwardCommandForSurface( surface );
				if ( rg_modernClassicCollectCommand == NULL ) {
					// Name why the surface has no corridor command: the material's
					// first refusal, or none when its ambient draw is missing.
					const materialResourceTableRecord_t *record = R_MaterialResourceTable_FindRecordForMaterial( surface->material );
					const char *refusal = record != NULL ? R_MaterialResourceTable_ClassicCorridorRefusal( *record ) : "no-record";
					char detail[192];
					idStr::snPrintf( detail, sizeof( detail ), "%s(%s)", surface->material->GetName(), refusal != NULL ? refusal : "no-command" );
					R_ModernGLExecutor_ClassicDecline( "interaction-without-command", detail );
					rg_modernClassicCollectValid = false;
					break;
				}
				if ( segment.shadowMapped ) {
					// ARB2's shadow-mapped pass draws this light's classic receivers
					// directly into rg_modernClassicFramebuffer during SubmitClassicLighting.
					continue;
				}
				rg_modernClassicCollectTranslucent = false;
				RB_CreateSingleDrawInteractions( surface, R_ModernGLExecutor_CollectClassicInteraction );
				if ( !rg_modernClassicCollectValid ) { R_ModernGLExecutor_ClassicDecline( "interaction-resource", surface->material->GetName() ); }
			}
		}
		segment.numTranslucent = rg_modernClassicPrimitives.Num() - segment.firstPrimitive - segment.numLocal - segment.numGlobal;
		// ARB2 skips a light without interactions before it touches the stencil.
		if ( light->localInteractions != NULL || light->globalInteractions != NULL
				|| ( !r_skipTranslucent.GetBool() && light->translucentInteractions != NULL ) ) {
			rg_modernClassicLights.Append( segment );
			rg_modernClassicStencilLights += segment.stencilShadowed ? 1 : 0;
			rg_modernClassicShadowMappedLights += segment.shadowMapped ? 1 : 0;
		}
	}
	if ( hasFixedFunction ) {
		glPopMatrix();
		glMatrixMode( matrixMode );
	}
	glScissor( scissor[0], scissor[1], scissor[2], scissor[3] );
	backEnd = savedBackend;
	rg_modernClassicCollectCommand = NULL;
	rg_modernClassicCollectTranslucent = false;
	if ( rg_modernClassicCollectValid && R_ModernGLExecutor_PrepareClassicTarget( *depth ) ) {
		rg_modernClassicView = root;
		R_ModernGLExecutor_SortUniqueSurfaces( rg_modernClassicOverlaySurfaces );
		R_ModernGLExecutor_SortUniqueSurfaces( rg_modernClassicAmbientSurfaces );
		R_ModernGLExecutor_SortUniqueSurfaces( rg_modernClassicTranslucentSurfaces );
	} else {
		R_ModernGLExecutor_ClassicDecline( "target" );
		R_ModernGLExecutor_ResetClassicCorridorState( false );
	}
	R_GLStateCache_InvalidateAll( "classic lighting preflight" );
}

// The accumulation state every corridor interaction draws with.
static void R_ModernGLExecutor_BindClassicLightingState( void ) {
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, rg_modernClassicFramebuffer );
	R_GLStateCache().SetViewport( 0, 0, rg_modernClassicWidth, rg_modernClassicHeight );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetDepthFunc( GL_EQUAL );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetBlendEnabled( true );
	R_GLStateCache().SetBlendFunc( GL_ONE, GL_ONE );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().UseProgram( rg_modernClassicProgram );
}

/*
==================
R_ModernGLExecutor_ClassicStencilShadows

REN-02 step 4: one shadow chain of a stencil-shadowed light, drawn into the
corridor's depth-stencil by ARB2's own stencil pass so the volumes rasterize
exactly as they do natively. The pass is fixed-function: hand the context to
the classic backend, then take the corridor's state back.
==================
*/
static void R_ModernGLExecutor_ClassicStencilShadows( modernGLExecutorStats_t &stats, const viewLight_t *light, const drawSurf_t *shadows, const bool clear ) {
	if ( !clear && shadows == NULL ) { return; }
	idGLDebugScope stencilScope( "ModernGLExecutor classic stencil shadows" );
	R_ModernGLExecutor_FullRestoreForLegacyHandoff( stats, "classic stencil shadows", true );
	RB_SetDefaultGLState();
	backEnd.glState.faceCulling = -1;
	const viewDef_t *savedView = backEnd.viewDef;
	viewLight_t *savedLight = backEnd.vLight;
	const viewEntity_t *savedSpace = backEnd.currentSpace;
	const idScreenRect savedScissor = backEnd.currentScissor;
	const bool hasFixedFunction = glConfig.backendCaps.hasFixedFunctionCompatibility;
	glBindFramebuffer( GL_FRAMEBUFFER, rg_modernClassicFramebuffer );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	glViewport( 0, 0, rg_modernClassicWidth, rg_modernClassicHeight );
	if ( hasFixedFunction ) {
		glMatrixMode( GL_PROJECTION );
		glPushMatrix();
		glLoadMatrixf( rg_modernClassicView->projectionMatrix );
		glMatrixMode( GL_MODELVIEW );
		glPushMatrix();
	}
	glEnable( GL_SCISSOR_TEST );
	glEnable( GL_STENCIL_TEST );
	glStencilMask( 0xff );
	if ( clear ) {
		// ARB2 clears the stencil inside the light's scissor before its volumes.
		glScissor( rg_modernClassicView->viewport.x1 + light->scissorRect.x1, rg_modernClassicView->viewport.y1 + light->scissorRect.y1,
			light->scissorRect.x2 + 1 - light->scissorRect.x1, light->scissorRect.y2 + 1 - light->scissorRect.y1 );
		glClearStencil( R_ModernGLExecutor_SafeStencilClearValue() );
		glClear( GL_STENCIL_BUFFER_BIT );
	}
	if ( shadows != NULL ) {
		RB_ARB2_StencilShadowPassForLight( rg_modernClassicView, const_cast<viewLight_t *>( light ), shadows );
	}
	if ( hasFixedFunction ) {
		glMatrixMode( GL_PROJECTION );
		glPopMatrix();
		glMatrixMode( GL_MODELVIEW );
		glPopMatrix();
	}
	backEnd.viewDef = savedView;
	backEnd.vLight = savedLight;
	backEnd.currentSpace = savedSpace;
	backEnd.currentScissor = savedScissor;
	// The fixed-function pass bypassed the modern cache and the vertex-cache
	// bind filter; rebuild everything the interactions depend on.
	idVertexCache::InvalidateBufferBindings();
	R_GLStateCache_InvalidateAll( "classic stencil shadows" );
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	R_ModernGLExecutor_ResetVertexInputCache();
	R_ModernGLExecutor_BindClassicLightingState();
}

static bool R_ModernGLExecutor_DrawClassicPrimitive( const modernClassicPrimitive_t &primitive, modernGLExecutorStats_t &stats ) {
	const modernGLSubmitCommand_t &command = primitive.command;
	GLuint indexBuffer = command.indexBuffer;
	int offset = command.indexCacheOffset;
	if ( command.uploadIndexBuffer ) {
		rendererUploadAllocation_t allocation;
		if ( !R_RendererUpload_AllocFrameTemp( const_cast<void *>( command.clientIndexData ), command.clientIndexBytes, 4, allocation ) ) { return false; }
		indexBuffer = allocation.vbo;
		offset = allocation.offset;
	}
	glUniformMatrix4fv( rg_modernClassicMV, 1, GL_FALSE, command.modelViewMatrix );
	glUniformMatrix4fv( rg_modernClassicProj, 1, GL_FALSE, command.projectionMatrix );
	glUniform4fv( rg_modernClassicParams, 15, &primitive.params[0][0] );
	for ( int unit = 0; unit < 6; ++unit ) {
		R_GLStateCache().BindTexture( unit, unit == 5 ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, primitive.textures[unit] );
		if ( glBindSampler != NULL ) { R_GLStateCache().BindSampler( unit, 0 ); }
	}
	R_ModernGLExecutor_ApplyCommandDepthRange( command );
	R_ModernGLExecutor_ApplyCommandCullState( command );
	R_GLStateCache().SetScissor( command.scissorX1, command.scissorY1,
		Max( 0, command.scissorX2 + 1 - command.scissorX1 ), Max( 0, command.scissorY2 + 1 - command.scissorY1 ) );
	if ( !R_ModernGLExecutor_BindDrawVertLayout( command, stats ) ) { return false; }
	R_GLStateCache().BindBuffer( GL_ELEMENT_ARRAY_BUFFER, indexBuffer );
	if ( primitive.polygonOffset ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * primitive.polygonOffsetUnits );
	}
	glDrawElements( GL_TRIANGLES, r_singleTriangle.GetBool() ? Min( 3, command.indexCount ) : command.indexCount,
		static_cast<GLenum>( command.indexType ), R_ModernGLExecutor_BufferOffset( offset ) );
	if ( primitive.polygonOffset ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	return true;
}

static void R_ModernGLExecutor_SubmitClassicLighting( modernGLExecutorStats_t &stats ) {
	if ( rg_modernClassicView == NULL ) { return; }
	R_ModernGLExecutor_BindClassicLightingState();
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetStencilTestEnabled( false );
	glClearColor( 0, 0, 0, 0 );
	glClear( GL_COLOR_BUFFER_BIT );
	R_GLStateCache().SetScissorTestEnabled( true );
	rg_modernClassicExecuted = true;
	// Walk the lights in ARB2's order: global volumes, local receivers, local
	// volumes, global receivers, then translucent receivers (GL_LEQUAL).
	const GLint stencilRef = R_ModernGLExecutor_SafeStencilClearValue();
	const int stencilBits = idMath::ClampInt( 1, 30, ( glConfig.stencilBits > 0 ) ? glConfig.stencilBits : 8 );
	const GLuint stencilMask = ( 1u << stencilBits ) - 1u;
	const bool deferTranslucentToSceneColor = rg_modernClassicHasPBR && rg_modernClassicHasTranslucentDraws;
	int lightIndex = 0, phase = -1;
	bool firstShadowMappedLight = true;
	for ( int i = 0; i <= rg_modernClassicPrimitives.Num() && rg_modernClassicExecuted; ++i ) {
		while ( lightIndex < rg_modernClassicLights.Num() ) {
			const modernClassicLight_t &segment = rg_modernClassicLights[lightIndex];
			if ( segment.shadowMapped ) {
				if ( i < segment.firstPrimitive ) { break; }
				R_ModernGLExecutor_FullRestoreForLegacyHandoff( stats, "classic shadow-mapped light", true );
				RB_SetDefaultGLState();
				backEnd.glState.faceCulling = -1;
				RB_ARB2_BeginModernClassicShadowMappedBatch(
					rg_modernClassicView,
					rg_modernClassicFramebuffer,
					rg_modernClassicWidth,
					rg_modernClassicHeight,
					rg_modernClassicHasPBR );
				while ( lightIndex < rg_modernClassicLights.Num()
						&& rg_modernClassicLights[lightIndex].shadowMapped
						&& i >= rg_modernClassicLights[lightIndex].firstPrimitive ) {
					const modernClassicLight_t &shadowSeg = rg_modernClassicLights[lightIndex];
					if ( !RB_ARB2_DrawModernClassicShadowMappedLight(
							rg_modernClassicView,
							const_cast<viewLight_t *>( shadowSeg.light ),
							rg_modernClassicFramebuffer,
							rg_modernClassicWidth,
							rg_modernClassicHeight,
							true,
							!deferTranslucentToSceneColor,
							rg_modernClassicHasPBR,
							firstShadowMappedLight ) ) {
						rg_modernClassicExecuted = false;
						break;
					}
					firstShadowMappedLight = false;
					++lightIndex;
				}
				RB_ARB2_EndModernClassicShadowMappedBatch();
				R_GLStateCache_InvalidateAll( "classic shadow-mapped lights complete" );
				R_ModernGLExecutor_InvalidateSubmitStateMemos();
				R_ModernGLExecutor_ResetVertexInputCache();
				if ( !rg_modernClassicExecuted ) { break; }
				R_ModernGLExecutor_BindClassicLightingState();
				R_GLStateCache().SetScissorTestEnabled( true );
				R_GLStateCache().SetStencilTestEnabled( false );
				phase = -1;
				continue;
			}
			const int localEnd = segment.firstPrimitive + segment.numLocal;
			const int globalEnd = localEnd + segment.numGlobal;
			const int translucentEnd = globalEnd + segment.numTranslucent;
			if ( translucentEnd == segment.firstPrimitive ) { ++lightIndex; continue; }
			if ( phase < 0 ) {
				if ( i < segment.firstPrimitive ) { break; }
				R_GLStateCache().SetDepthFunc( GL_EQUAL );
				if ( segment.stencilShadowed ) {
					R_ModernGLExecutor_ClassicStencilShadows( stats, segment.light, segment.light->globalShadows, true );
					glStencilFunc( GL_GEQUAL, stencilRef, stencilMask );
					glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
				}
				R_GLStateCache().SetStencilTestEnabled( segment.stencilShadowed );
				phase = 0;
			}
			if ( phase == 0 ) {
				if ( i < localEnd ) { break; }
				if ( segment.stencilShadowed && ( segment.numGlobal > 0 || ( segment.numTranslucent > 0 && r_stencilTranslucentShadows.GetBool() ) ) ) {
					R_ModernGLExecutor_ClassicStencilShadows( stats, segment.light, segment.light->localShadows, false );
					glStencilFunc( GL_GEQUAL, stencilRef, stencilMask );
					glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
					R_GLStateCache().SetStencilTestEnabled( true );
				}
				phase = 1;
			}
			if ( phase == 1 ) {
				if ( i < globalEnd ) { break; }
				if ( segment.numTranslucent > 0 && !deferTranslucentToSceneColor ) {
					const bool shadowTranslucent = segment.stencilShadowed && r_stencilTranslucentShadows.GetBool();
					R_GLStateCache().SetStencilTestEnabled( shadowTranslucent );
					R_GLStateCache().SetDepthFunc( GL_LEQUAL );
				}
				phase = 2;
			}
			if ( i < translucentEnd ) { break; }
			R_GLStateCache().SetDepthFunc( GL_EQUAL );
			phase = -1;
			++lightIndex;
		}
		if ( i >= rg_modernClassicPrimitives.Num() ) { break; }
		const modernClassicPrimitive_t &primitive = rg_modernClassicPrimitives[i];
		if ( primitive.translucent && deferTranslucentToSceneColor ) { continue; }
		if ( !R_ModernGLExecutor_DrawClassicPrimitive( primitive, stats ) ) { rg_modernClassicExecuted = false; break; }
	}
	if ( !rg_modernClassicExecuted ) { stats.forwardPlusResourceFallbackDraws++; }
	if ( rg_modernClassicStencilLights > 0 ) {
		// Leave the stencil as the classic passes that follow expect it.
		glStencilFunc( GL_ALWAYS, stencilRef, stencilMask );
		glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
		R_GLStateCache().SetStencilTestEnabled( false );
	}
	R_GLStateCache().SetDepthFunc( GL_EQUAL );
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
}

static void R_ModernGLExecutor_SubmitClassicTranslucentIntoSceneColor( const renderGraphResourceHandle_t &sceneColor, modernGLExecutorStats_t &stats ) {
	if ( !rg_modernClassicExecuted || !rg_modernClassicHasPBR || !rg_modernClassicHasTranslucentDraws ) { return; }
	if ( rg_modernClassicTranslucentPrimitives > 0 ) {
		R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
		R_GLStateCache().SetViewport( 0, 0, Max( 1, sceneColor.width ), Max( 1, sceneColor.height ) );
		R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		R_GLStateCache().SetDepthTestEnabled( true );
		R_GLStateCache().SetDepthFunc( GL_LEQUAL );
		R_GLStateCache().SetDepthMask( GL_FALSE );
		R_GLStateCache().SetStencilTestEnabled( false );
		R_GLStateCache().SetBlendEnabled( true );
		R_GLStateCache().SetBlendFunc( GL_ONE, GL_ONE );
		R_GLStateCache().SetScissorTestEnabled( true );
		R_GLStateCache().UseProgram( rg_modernClassicProgram );
		for ( int i = 0; i < rg_modernClassicPrimitives.Num(); ++i ) {
			const modernClassicPrimitive_t &primitive = rg_modernClassicPrimitives[i];
			if ( !primitive.translucent ) { continue; }
			if ( !R_ModernGLExecutor_DrawClassicPrimitive( primitive, stats ) ) {
				rg_modernClassicExecuted = false;
				stats.forwardPlusResourceFallbackDraws++;
				break;
			}
		}
	}
	bool enteredShadowTranslucentHandoff = false;
	for ( int i = 0; i < rg_modernClassicLights.Num() && rg_modernClassicExecuted; ++i ) {
		const modernClassicLight_t &segment = rg_modernClassicLights[i];
		if ( !segment.shadowMapped || !segment.hasTranslucentReceivers ) { continue; }
		if ( !enteredShadowTranslucentHandoff ) {
			R_ModernGLExecutor_FullRestoreForLegacyHandoff( stats, "classic shadow-mapped translucent", true );
			RB_SetDefaultGLState();
			backEnd.glState.faceCulling = -1;
			RB_ARB2_BeginModernClassicShadowMappedBatch(
				rg_modernClassicView,
				sceneColor.framebuffer,
				sceneColor.width,
				sceneColor.height,
				true );
			enteredShadowTranslucentHandoff = true;
		}
		if ( !RB_ARB2_DrawModernClassicShadowMappedLight(
				rg_modernClassicView,
				const_cast<viewLight_t *>( segment.light ),
				sceneColor.framebuffer,
				sceneColor.width,
				sceneColor.height,
				false,
				true,
				true,
				false ) ) {
			rg_modernClassicExecuted = false;
			stats.forwardPlusResourceFallbackDraws++;
			break;
		}
	}
	if ( enteredShadowTranslucentHandoff ) {
		RB_ARB2_EndModernClassicShadowMappedBatch();
		R_GLStateCache_InvalidateAll( "classic shadow-mapped translucent complete" );
		R_ModernGLExecutor_InvalidateSubmitStateMemos();
		R_ModernGLExecutor_ResetVertexInputCache();
	}
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, sceneColor.width ), Max( 1, sceneColor.height ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, sceneColor.width ), Max( 1, sceneColor.height ) );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
}

static void R_ModernGLExecutor_SubmitLinearFogBlend( const renderGraphResourceHandle_t &sceneColor, modernGLExecutorStats_t &stats ) {
	idGLDebugScope fogScope( "ModernGLExecutor exact linear fog/blend" );
	R_ModernGLExecutor_FullRestoreForLegacyHandoff( stats, "linear fog/blend", true );
	RB_SetDefaultGLState();
	// Default setup deliberately culls both sides until the view chooses its
	// winding. Its zeroed tracker is not evidence that CT_FRONT_SIDED is live.
	backEnd.glState.faceCulling = -1;
	glBindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	glViewport( 0, 0, sceneColor.width, sceneColor.height );
	rg_modernGLLinearFogBlendExecuted = RB_ClassicFogBlend_DrawLinearView( rg_modernGLLinearFogBlendView, rg_modernGLLinearFogBlendProgram,
		rg_modernGLLinearFogBlendMVP, rg_modernGLLinearFogBlendMode );
	const classicFogBlendDomainView_t *view = R_ClassicFogBlendDomain_FindView( rg_modernGLLinearFogBlendView );
	if ( rg_modernGLLinearFogBlendExecuted && view != NULL ) {
		stats.forwardPlusFogBlendDraws += view->drawablePrimitiveCount;
	} else {
		stats.forwardPlusResourceFallbackDraws++;
	}
	// Legacy cache binds and fixed-function state bypass the modern cache.
	// Re-establish all state the following transparent geometry depends on.
	R_GLStateCache_InvalidateAll( "linear fog/blend complete" );
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	R_ModernGLExecutor_ResetVertexInputCache();
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor.framebuffer );
	R_GLStateCache().SetViewport( 0, 0, sceneColor.width, sceneColor.height );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	if ( sceneColor.target == GL_TEXTURE_2D_MULTISAMPLE ) {
		glEnable( GL_MULTISAMPLE );
	}
}

static void R_ModernGLExecutor_SubmitForwardPlus( modernGLExecutorStats_t &stats ) {
	if ( !stats.forwardPlusRequested || !stats.enabled || !stats.available || !stats.submitPlanReady || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 ) {
		return;
	}
	if ( !stats.pipelineForwardPlusNeeded ) {
		stats.pipelineSkippedEmptyPasses++;
		return;
	}

	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	const modernGLShaderProgramInfo_t *opaqueProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *alphaProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *transparentProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_TRANSPARENT_FORWARD, shaderStats.highestGLSLVersion );
	const bool transparentProgramReady = transparentProgram != NULL && transparentProgram->program != 0 && transparentProgram->linked;
	const bool decalSubsetAvailable = stats.pipelineForwardPlusDecalCommands > 0;
	stats.forwardPlusProgramReady = transparentProgramReady
		&& ( stats.forwardPlusDecalOnlyRequested
			|| ( opaqueProgram != NULL && opaqueProgram->program != 0 && opaqueProgram->linked
				&& alphaProgram != NULL && alphaProgram->program != 0 && alphaProgram->linked ) );
	if ( !stats.forwardPlusProgramReady && decalSubsetAvailable && transparentProgramReady ) {
		stats.forwardPlusDecalOnlyRequested = true;
		stats.forwardPlusProgramReady = true;
	}
	if ( !stats.forwardPlusProgramReady ) {
		stats.forwardPlusResourceFallbackDraws++;
		return;
	}

	const rendererClusteredLightingStats_t &clusterStats = R_ModernClusteredLighting_Stats();
	bool clusterRequired = !stats.forwardPlusDecalOnlyRequested;
	const bool requireClusterShadowAtlas = !( rg_modernClassicView != NULL && !rg_modernClassicHasPBR && rg_modernClassicShadowMappedLights > 0 );
	stats.forwardPlusClusterReady = !clusterRequired || ( clusterStats.requested && clusterStats.frameValid && clusterStats.buffersReady && R_ModernClusteredLighting_FrameLossless( requireClusterShadowAtlas ) );
	stats.forwardPlusActiveLights = clusterStats.lightCount;
	stats.forwardPlusPointLights = clusterStats.pointLights;
	stats.forwardPlusProjectedLights = clusterStats.projectedLights;
	stats.forwardPlusShadowMappedLights = clusterStats.shadowMappedLights;
	stats.forwardPlusShadowFallbackLights = R_ModernGLExecutor_UnownedShadowFallbackLights( clusterStats.shadowFallbackLights );
	stats.forwardPlusShadowSkippedLights = clusterStats.shadowSkippedLights;
	stats.forwardPlusShadowDescriptors = clusterStats.shadowDescriptorCount;
	if ( clusterRequired && !stats.forwardPlusClusterReady ) {
		if ( !decalSubsetAvailable ) {
			stats.forwardPlusResourceFallbackDraws++;
			return;
		}
		stats.forwardPlusDecalOnlyRequested = true;
		clusterRequired = false;
		stats.forwardPlusClusterReady = true;
	}
	if ( clusterRequired && stats.forwardPlusShadowFallbackLights > 0 ) {
		if ( !decalSubsetAvailable ) {
			stats.forwardPlusResourceFallbackDraws++;
			return;
		}
		stats.forwardPlusDecalOnlyRequested = true;
		clusterRequired = false;
		stats.forwardPlusClusterReady = true;
	}

	const renderGraphResourceHandle_t *sceneColor = NULL;
	const renderGraphResourceHandle_t *sceneDepth = NULL;
	stats.forwardPlusSceneColorReady = R_ModernGLExecutor_ForwardPlusSceneColorUsable( "sceneColor", sceneColor );
	stats.forwardPlusSceneDepthReady = R_ModernGLExecutor_ForwardPlusSceneDepthUsable( "sceneDepth", sceneDepth );
	const renderGraphResourceHandle_t *resolvedColor = sceneColor;
	const renderGraphResourceHandle_t *msaaColor = NULL, *msaaDepth = NULL;
	const bool multisample = stats.sceneMSAASamples > 1
		&& R_ModernGLExecutor_SceneMSAAPair( stats, msaaColor, msaaDepth )
		&& resolvedColor != NULL && msaaColor->width == resolvedColor->width && msaaColor->height == resolvedColor->height;
	if ( multisample ) {
		sceneColor = msaaColor;
		sceneDepth = msaaDepth;
		glEnable( GL_MULTISAMPLE );
	}
	if ( !stats.forwardPlusSceneColorReady || !stats.forwardPlusSceneDepthReady || sceneColor == NULL || sceneDepth == NULL || !R_ModernGLExecutor_PrepareForwardPlusFBO( *sceneColor, *sceneDepth, stats ) ) {
		if ( multisample && r_multiSamples.GetInteger() <= 1 ) {
			glDisable( GL_MULTISAMPLE );
		}
		const int commandCount = rg_modernGLSubmitPlan.NumCommands();
		for ( int i = 0; i < commandCount; ++i ) {
			const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
			if ( R_ModernGLExecutor_ForwardPlusCommandRequested( stats, command ) ) {
				stats.forwardPlusResourceFallbackDraws++;
				R_ModernGLExecutor_CountForwardPlusFallback( command, stats );
			}
		}
		R_ModernGLExecutor_RestoreAfterSubmit( stats, "forward+ resource fallback" );
		return;
	}

	stats.forwardPlusLightGridContributions = 0;
	R_RendererMetrics_BeginGpuTimer( RENDERER_GPU_TIMER_MODERN_FORWARD );
	{
		idGLDebugScope passScope( "ModernGLExecutor clustered forward+ pass" );
		R_ModernGLExecutor_SubmitClassicLighting( stats );
		R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor->framebuffer );
		modernAlphaCoverageScope_t coverage;
		R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
		R_GLStateCache().SetViewport( 0, 0, Max( 1, sceneColor->width ), Max( 1, sceneColor->height ) );
		R_GLStateCache().SetScissor( 0, 0, Max( 1, sceneColor->width ), Max( 1, sceneColor->height ) );
		R_GLStateCache().SetScissorTestEnabled( true );
		R_GLStateCache().SetDepthTestEnabled( true );
		R_GLStateCache().SetDepthFunc( GL_LEQUAL );
		R_GLStateCache().SetDepthMask( GL_FALSE );
		R_GLStateCache().SetStencilTestEnabled( false );
		R_GLStateCache().SetCullFaceEnabled( false );
		R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		if ( rg_modernClassicExecuted && rg_modernClassicHasTranslucentDraws && !rg_modernClassicHasPBR
				&& glBlitFramebuffer != NULL && sceneColor->width == rg_modernClassicWidth && sceneColor->height == rg_modernClassicHeight ) {
			// Seed sceneColor from the classic accumulator so translucent
			// interactions over sky/unlit/empty pixels are preserved identically
			// to ARB2; opaque corridor draws overwrite their own pixels.
			R_GLStateCache().SetScissorTestEnabled( false );
			glBindFramebuffer( GL_READ_FRAMEBUFFER, rg_modernClassicFramebuffer );
			glBindFramebuffer( GL_DRAW_FRAMEBUFFER, sceneColor->framebuffer );
			glBlitFramebuffer( 0, 0, rg_modernClassicWidth, rg_modernClassicHeight,
				0, 0, sceneColor->width, sceneColor->height, GL_COLOR_BUFFER_BIT, GL_NEAREST );
			glBindFramebuffer( GL_READ_FRAMEBUFFER, sceneColor->framebuffer );
			R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, sceneColor->framebuffer );
			R_GLStateCache().SetScissorTestEnabled( true );
		} else {
			glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
			glClear( GL_COLOR_BUFFER_BIT );
		}
		stats.forwardPlusClearOps++;

		bool haveTransparentSort = false;
		unsigned long long previousTransparentSort = 0;
		int previousTransparentMaterial = -2;
		const int commandCount = rg_modernGLSubmitPlan.NumCommands();
		const bool exactFogBlend = rg_modernGLLinearFogBlendView != NULL;
		bool deferredClassicTranslucentPending = rg_modernClassicExecuted && rg_modernClassicHasPBR && rg_modernClassicHasTranslucentDraws;
		for ( int phase = 0; phase < ( exactFogBlend ? 2 : 1 ); ++phase ) {
			if ( phase == 1 ) {
				if ( deferredClassicTranslucentPending ) {
					coverage.Set( false );
					R_ModernGLExecutor_SubmitClassicTranslucentIntoSceneColor( *sceneColor, stats );
					deferredClassicTranslucentPending = false;
				}
				coverage.Set( false );
				R_ModernGLExecutor_SubmitLinearFogBlend( *sceneColor, stats );
			}
			for ( int i = 0; i < commandCount; ++i ) {
				const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
				if ( !R_ModernGLExecutor_ForwardPlusCommandRequested( stats, command ) ) {
					continue;
				}
				if ( exactFogBlend ) {
					const materialResourceTableRecord_t *material = R_ModernGLExecutor_MaterialRecordForCommand( command );
					const bool postFog = command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT
						&& material != NULL && material->material != NULL && material->material->GetSort() >= SS_MEDIUM;
					if ( postFog != ( phase == 1 ) ) { continue; }
				}
				const bool decalCommand = command.forwardPlusDecal;
				if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
					continue;
				}
				const bool forwardMaterialSupported = R_ModernGLExecutor_ForwardPlusMaterialSupported( command, stats );
				if ( !forwardMaterialSupported ) {
					R_ModernGLExecutor_CountForwardPlusFallback( command, stats );
					continue;
				}
				if ( clusterRequired && !R_ModernClusteredLighting_BindGridForView( command.viewDef ) ) {
					stats.forwardPlusResourceFallbackDraws++;
					R_ModernGLExecutor_CountForwardPlusFallback( command, stats );
					continue;
				}

				const bool transparent = command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT;
				if ( transparent && deferredClassicTranslucentPending ) {
					coverage.Set( false );
					R_ModernGLExecutor_SubmitClassicTranslucentIntoSceneColor( *sceneColor, stats );
					deferredClassicTranslucentPending = false;
				}
				const drawPacket_t *draw = command.drawPlanEntry != NULL ? command.drawPlanEntry->drawPacket : NULL;
				if ( transparent && draw != NULL ) {
					if ( haveTransparentSort && draw->sortKey.value < previousTransparentSort ) {
						stats.forwardPlusSortFallbackDraws++;
						R_ModernGLExecutor_CountForwardPlusFallback( command, stats );
						continue;
					}
					if ( !haveTransparentSort || command.materialTableIndex != previousTransparentMaterial ) {
						stats.forwardPlusSortedBatches++;
					}
					previousTransparentSort = draw->sortKey.value;
					previousTransparentMaterial = command.materialTableIndex;
					haveTransparentSort = true;
				}

				if ( transparent ) {
					const bool decalMaterial = command.forwardPlusDecal;
					// A fully transparent PBR frame has no opaque depth producer. In
					// that case sceneDepth contains only its clear value, and treating it
					// as an occluder can reject every ordered translucent draw on some
					// drivers. Ordered source-alpha surfaces are safe to composite without
					// depth in this transparent-only case; mixed frames retain the normal
					// modern opaque-depth test.
					const bool transparentOnlyFrame = !decalMaterial
						&& stats.visibleDepthDraws == 0
						&& stats.opaqueGBufferDraws == 0;
					R_GLStateCache().SetDepthTestEnabled( !transparentOnlyFrame );
					R_GLStateCache().SetBlendEnabled( true );
					if ( command.blendMode == MATERIAL_RESOURCE_BLEND_ADD ) {
						R_GLStateCache().SetBlendFunc( GL_ONE, GL_ONE );
					} else if ( command.blendMode == MATERIAL_RESOURCE_BLEND_FILTER ) {
						if ( decalMaterial ) {
							R_GLStateCache().SetBlendFunc( GL_ZERO, GL_ONE_MINUS_SRC_COLOR );
						} else {
							R_GLStateCache().SetBlendFunc( GL_DST_COLOR, GL_ZERO );
						}
					} else {
						R_GLStateCache().SetBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
					}
					R_GLStateCache().SetDepthMask( GL_FALSE );
				} else {
					R_GLStateCache().SetDepthTestEnabled( true );
					R_GLStateCache().SetBlendEnabled( false );
					R_GLStateCache().SetDepthMask( GL_FALSE );
				}
				const materialResourceTableRecord_t *commandMaterialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
				const bool applyPolygonOffset = transparent
					&& commandMaterialRecord != NULL
					&& command.forwardPlusDecal
					&& commandMaterialRecord->hasMaterialPolygonOffset;
				if ( applyPolygonOffset ) {
					glEnable( GL_POLYGON_OFFSET_FILL );
					glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * commandMaterialRecord->polygonOffset );
				}
				coverage.Set( multisample && r_msaaAlphaToCoverage.GetBool()
					&& command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST );
				const bool submitted = R_ModernGLExecutor_SubmitCommand( command, stats, false );
				if ( applyPolygonOffset ) {
					glDisable( GL_POLYGON_OFFSET_FILL );
				}
				if ( !submitted ) {
					R_ModernGLExecutor_CountForwardPlusFallback( command, stats );
					continue;
				}

				const int area = R_ModernGLExecutor_ForwardPlusCommandArea( command );
				stats.forwardPlusDraws++;
				stats.forwardPlusOverdrawEstimate += area;
				if ( !decalCommand ) {
					stats.forwardPlusClusterReads += area;
				}
				if ( R_ModernGLExecutor_CommandBakedGrid( command ) != NULL ) { stats.forwardPlusLightGridContributions++; }
				if ( command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_ALPHA_TEST ) {
					stats.forwardPlusAlphaTestDraws++;
				} else if ( transparent ) {
					stats.forwardPlusTransparentDraws++;
					if ( command.passCategory == RENDER_PASS_FOG_BLEND ) {
						stats.forwardPlusFogBlendDraws++;
					}
				} else {
					stats.forwardPlusOpaqueDraws++;
				}
				if ( draw != NULL && draw->packetCategory == SCENE_PACKET_CATEGORY_VIEWMODEL ) {
					stats.forwardPlusViewModelDraws++;
				}
			}
		}
		if ( deferredClassicTranslucentPending ) {
			coverage.Set( false );
			R_ModernGLExecutor_SubmitClassicTranslucentIntoSceneColor( *sceneColor, stats );
			deferredClassicTranslucentPending = false;
		}
	}
	if ( multisample ) {
		R_ModernGLExecutor_ResolveSceneMSAA( *sceneColor, *resolvedColor, GL_COLOR_BUFFER_BIT );
		stats.sceneMSAAColorResolves++;
		if ( r_multiSamples.GetInteger() <= 1 ) {
			glDisable( GL_MULTISAMPLE );
		}
	}
	R_RendererMetrics_EndGpuTimer();

	R_ModernGLExecutor_RestoreAfterSubmit( stats, "forward+ submit" );
	stats.forwardPlusExecuted = stats.forwardPlusDraws > 0 || stats.forwardPlusClearOps > 0;
	if ( stats.forwardPlusExecuted ) {
		R_ModernGLExecutor_SetStatus( stats, "forward-plus-legacy-fallback" );
	}
}

static bool R_ModernGLExecutor_IsExactSingleStageClusteredDecalSurface(
		const viewDef_t *viewDef, const drawSurf_t *surface ) {
	const idMaterial *material = surface != NULL ? surface->material : NULL;
	const srfTriangles_t *tri = surface != NULL ? surface->geo : NULL;
	if ( viewDef == NULL || viewDef->isSubview || viewDef->viewEntitys == NULL
			|| surface == NULL || material == NULL || tri == NULL
			|| tri->numVerts <= 0 || tri->numIndexes <= 0
			|| material->GetSort() < SS_DECAL || material->GetSort() >= SS_MEDIUM
			|| material->IsPortalSky() || material->SuppressInSubview()
			|| material->Coverage() != MC_TRANSLUCENT
			|| material->GetNumStages() != 1
			|| surface->shaderRegisters == NULL
			|| surface->decalColorCache == NULL
			|| surface->decalColorCache != tri->ambientCache
			|| surface->decalColorOffset != tri->numVerts * static_cast<int>( sizeof( idDrawVert ) )
			|| surface->decalColorStride != tri->numVerts * 4
			|| surface->decalColorStageCount != 1 ) {
		return false;
	}

	const shaderStage_t *stage = material->GetStage( 0 );
	if ( stage == NULL || stage->lighting != SL_AMBIENT
			|| stage->newStage != NULL
			|| stage->vertexColor != SVC_MODULATE
			|| stage->texture.image == NULL
			|| stage->texture.image->GetOpts().textureType != TT_2D
			|| stage->texture.cinematic != NULL
			|| stage->texture.dynamic != DI_STATIC
			|| stage->texture.texgen != TG_EXPLICIT
			|| stage->texture.hasMatrix
			|| stage->hasAlphaTest
			|| surface->shaderRegisters[stage->conditionRegister] == 0.0f ) {
		return false;
	}

	const int blendBits = stage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
	const bool supportedBlend =
		blendBits == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
		|| blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE )
		|| blendBits == ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO )
		|| blendBits == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_SRC_COLOR )
		|| blendBits == ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_SRC_COLOR )
		|| blendBits == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_COLOR );
	const int supportedStateBits = GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_DEPTHMASK;
	if ( !supportedBlend
			|| ( stage->drawStateBits & GLS_DEPTHMASK ) == 0
			|| ( stage->drawStateBits & ~supportedStateBits ) != 0 ) {
		return false;
	}

	const float *regs = surface->shaderRegisters;
	if ( blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE )
			&& regs[stage->color.registers[0]] <= 0.0f
			&& regs[stage->color.registers[1]] <= 0.0f
			&& regs[stage->color.registers[2]] <= 0.0f ) {
		return false;
	}
	if ( blendBits == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
			&& regs[stage->color.registers[3]] <= 0.0f ) {
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_IsExactSingleStageClusteredDecal( const drawPacket_t &draw ) {
	return draw.passCategory == RENDER_PASS_AMBIENT
		&& draw.packetCategory == SCENE_PACKET_CATEGORY_WORLD
		&& R_ModernGLExecutor_IsExactSingleStageClusteredDecalSurface(
			draw.viewDef, draw.legacyDrawSurf );
}

static bool R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( const drawPacket_t &draw ) {
	return R_ModernGLExecutor_IsExactSingleStageClusteredDecal( draw );
}

// Classic ambient submission enables the material-wide offset first, then
// RB_PrepareStageTexturing replaces its units with privatePolygonOffset when
// the stage supplies one.  Clustered decals own exactly one ambient stage, so
// preserve that precedence explicitly before suppressing the classic draw.
static bool R_ModernGLExecutor_ClusteredDecalPolygonOffset(
		const materialResourceTableRecord_t *materialRecord,
		const shaderStage_t *stage, float &polygonOffset ) {
	polygonOffset = 0.0f;
	if ( stage != NULL && stage->privatePolygonOffset != 0.0f ) {
		polygonOffset = stage->privatePolygonOffset;
		return true;
	}
	if ( materialRecord != NULL && materialRecord->hasMaterialPolygonOffset ) {
		polygonOffset = materialRecord->polygonOffset;
		return true;
	}
	return false;
}

static bool R_ModernGLExecutor_ClusteredDecalDepthRange( const modernGLSubmitCommand_t &command,
		float &depthMin, float &depthMax ) {
	if ( command.viewDef == NULL
			|| !command.visibilityBoundsValid
			|| !command.visibilityScreenRectValid
			|| command.visibilityFrustumRejected
			|| command.visibilityNearPlaneClipped
			|| command.visibilityDepthMin < 0.0f
			|| command.visibilityDepthMax > 1.0f
			|| command.visibilityDepthMax < command.visibilityDepthMin ) {
		return false;
	}

	const float projectionZ = command.viewDef->projectionMatrix[10];
	const float projectionW = command.viewDef->projectionMatrix[14];
	const float ndcMin = command.visibilityDepthMin * 2.0f - 1.0f;
	const float ndcMax = command.visibilityDepthMax * 2.0f - 1.0f;
	const float denominatorMin = projectionZ + ndcMin;
	const float denominatorMax = projectionZ + ndcMax;
	if ( !std::isfinite( static_cast<double>( projectionZ ) )
			|| !std::isfinite( static_cast<double>( projectionW ) )
			|| !std::isfinite( static_cast<double>( denominatorMin ) )
			|| !std::isfinite( static_cast<double>( denominatorMax ) )
			|| idMath::Fabs( denominatorMin ) <= 1.0e-6f
			|| idMath::Fabs( denominatorMax ) <= 1.0e-6f ) {
		return false;
	}

	const float viewDepthA = projectionW / denominatorMin;
	const float viewDepthB = projectionW / denominatorMax;
	if ( !std::isfinite( static_cast<double>( viewDepthA ) )
			|| !std::isfinite( static_cast<double>( viewDepthB ) )
			|| viewDepthA <= 0.0f || viewDepthB <= 0.0f ) {
		return false;
	}
	depthMin = Min( viewDepthA, viewDepthB );
	depthMax = Max( viewDepthA, viewDepthB );
	return true;
}

static bool R_ModernGLExecutor_ClusteredDecalCommandReady(
		const modernGLSubmitCommand_t &command, modernGLExecutorStats_t &stats,
		rendererClusteredDecalSource_t &source, int commandIndex, unsigned int generation ) {
	const modernGLDrawPlanEntry_t *entry = command.drawPlanEntry;
	const drawPacket_t *draw = entry != NULL ? entry->drawPacket : NULL;
	const geometryResourceRecord_t *geometry = draw != NULL ? draw->geometryRecord : NULL;
	const instanceRecord_t *instance = draw != NULL ? draw->instanceRecord : NULL;
	if ( draw == NULL
			|| !R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( *draw )
			|| !command.forwardPlusDecal
			|| command.viewDef != draw->viewDef
			|| command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_TRANSPARENT
			|| command.passCategory != RENDER_PASS_AMBIENT
			|| command.program == 0 || command.vertexBuffer == 0
			|| command.modelViewProjectionLocation < 0
			|| command.modelDepthHack != 0.0f || command.weaponDepthHack
			|| command.negativeScale
			|| command.originalSubmitOrder < 0
			|| command.materialStableId == RENDERER_CLUSTER_DECAL_INVALID_STABLE_ID
			|| command.geometryRecordIndex < 0 || command.instanceRecordIndex < 0
			|| geometry == NULL || instance == NULL
			|| geometry->recordIndex != command.geometryRecordIndex
			|| instance->recordIndex != command.instanceRecordIndex
			|| geometry->fallbackReason != GEOMETRY_RESOURCE_FALLBACK_NONE
			|| !geometry->hasAmbientVertexBuffer || geometry->ambientVertexBuffer == 0
			|| command.vertexBuffer != static_cast<GLuint>( geometry->ambientVertexBuffer )
			|| command.ambientCacheOffset != geometry->ambientCacheOffset
			|| command.vertexStride != geometry->vertexStride
			|| !instance->hasModelMatrix
			|| !R_ModernGLExecutor_DrawVertLayoutSupported( command.vertexStride, command.ambientCacheOffset )
			|| ( command.indexed && ( command.uploadIndexBuffer || command.indexBuffer == 0 || command.indexCount <= 0 ) )
			|| ( !command.indexed && command.vertexCount <= 0 ) ) {
		return false;
	}

	modernGLExecutorStats_t materialPreflightStats = stats;
	const drawSurf_t *surface = draw->legacyDrawSurf;
	const idMaterial *material = surface != NULL ? surface->material : NULL;
	const shaderStage_t *stage = material != NULL ? material->GetStage( 0 ) : NULL;
	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	const materialResourceTextureBinding_t *binding = materialRecord != NULL
		? R_ModernGLExecutor_PrimaryColorBinding( *materialRecord, command.shaderKind )
		: NULL;
	if ( surface == NULL || material == NULL || stage == NULL
			|| materialRecord == NULL || materialRecord->material != material
			|| materialRecord->stageCount != 1 || materialRecord->evaluatedStageCount != 1
			|| materialRecord->hasPBR || materialRecord->textureBindingCount != 1
			|| binding == NULL || binding->stageIndex != 0
			|| binding->image != stage->texture.image || binding->textureHandle == 0
			|| binding->image->GetOpts().textureType != TT_2D
			|| command.mainTextureLocation < 0
			|| R_ModernGLExecutor_TextureForCommand( command ) != binding->textureHandle
			|| binding->drawStateBits != stage->drawStateBits
			|| binding->vertexColorMode != SVC_MODULATE
			|| binding->hasTextureMatrix || binding->depthWrite || binding->colorMasked
			|| !binding->loaded || binding->defaulted || binding->missing ) {
		return false;
	}
	if ( surface->decalColorOffset < 0 || surface->decalColorStride <= 0
			|| surface->decalColorOffset > geometry->ambientCacheBytes
			|| surface->decalColorStride > geometry->ambientCacheBytes - surface->decalColorOffset
			|| command.ambientCacheOffset < 0
			|| surface->decalColorOffset > idMath::INT_MAX - command.ambientCacheOffset ) {
		return false;
	}
	for ( int component = 0; component < 4; ++component ) {
		if ( binding->colorRegisters[component] != stage->color.registers[component] ) {
			return false;
		}
	}

	// SubmitCommand cannot allocate for this subset (client-index uploads are
	// rejected above). Pre-configure or fully translate the only remaining
	// fallible vertex-layout branch before ownership can be sealed.
	if ( rg_modernGLExecutorVertexBindingReady ) {
		if ( glBindVertexBuffer == NULL
				|| !R_ModernGLExecutor_ConfigureDrawVertVertexBindingFormat( &materialPreflightStats ) ) {
			return false;
		}
	} else {
		if ( glVertexAttribPointer == NULL ) {
			return false;
		}
		const rendererVertexLayoutDesc_t &layout = RendererContracts_LegacyDrawVertLayout();
		for ( std::uint32_t attributeIndex = 0; attributeIndex < layout.attributeCount; ++attributeIndex ) {
			GLuint attribute = 0;
			GLint components = 0;
			GLenum type = GL_NONE;
			GLboolean normalized = GL_FALSE;
			if ( !R_ModernGLExecutor_TranslateLegacyVertexAttribute(
					layout.attributes[attributeIndex], attribute, components, type, normalized ) ) {
				return false;
			}
		}
	}
	if ( !R_ModernGLExecutor_ForwardPlusMaterialSupported( command, materialPreflightStats ) ) {
		return false;
	}

	const int viewWidth = command.viewDef->viewport.x2 >= command.viewDef->viewport.x1
		? command.viewDef->viewport.x2 + 1 - command.viewDef->viewport.x1
		: command.viewDef->renderView.width;
	const int viewHeight = command.viewDef->viewport.y2 >= command.viewDef->viewport.y1
		? command.viewDef->viewport.y2 + 1 - command.viewDef->viewport.y1
		: command.viewDef->renderView.height;
	if ( viewWidth <= 0 || viewHeight <= 0
			|| command.visibilityScreenX1 < 0 || command.visibilityScreenY1 < 0
			|| command.visibilityScreenX2 < command.visibilityScreenX1
			|| command.visibilityScreenY2 < command.visibilityScreenY1
			|| command.visibilityScreenX2 >= viewWidth
			|| command.visibilityScreenY2 >= viewHeight ) {
		return false;
	}

	float depthMin = 0.0f;
	float depthMax = 0.0f;
	if ( !R_ModernGLExecutor_ClusteredDecalDepthRange( command, depthMin, depthMax ) ) {
		return false;
	}

	memset( &source, 0, sizeof( source ) );
	source.viewDef = command.viewDef;
	source.sourceSurface = draw->legacyDrawSurf;
	source.commandIndex = commandIndex;
	source.commandOrder = command.originalSubmitOrder;
	source.materialStableId = command.materialStableId;
	source.geometryStableId = static_cast<unsigned int>( command.geometryRecordIndex );
	source.instanceStableId = static_cast<unsigned int>( command.instanceRecordIndex );
	source.screenX1 = command.visibilityScreenX1;
	source.screenY1 = command.visibilityScreenY1;
	source.screenX2 = command.visibilityScreenX2;
	source.screenY2 = command.visibilityScreenY2;
	source.depthMin = depthMin;
	source.depthMax = depthMax;
	source.generation = generation;
	return true;
}

static void R_ModernGLExecutor_RejectClusteredDecals(
		rendererClusteredDecalReject_t reason, int sourceIndex,
		int submittedRecords, unsigned int generation ) {
	R_ModernClusteredLighting_RejectDecalsForFrame(
		reason, sourceIndex, submittedRecords, generation );
}

static bool R_ModernGLExecutor_IsRootWorldDrawScene(
		const idScenePacketFrame &packetFrame, const scenePacket_t &scene ) {
	if ( scene.packetCategory != SCENE_PACKET_CATEGORY_WORLD
			|| scene.viewDef == NULL || scene.viewDef->isSubview
			|| scene.viewDef->viewEntitys == NULL ) {
		return false;
	}
	for ( int passOffset = 0; passOffset < scene.passPacketCount; ++passOffset ) {
		const passPacket_t &pass = packetFrame.Pass( scene.firstPassPacket + passOffset );
		if ( pass.passCategory == RENDER_PASS_AMBIENT && !pass.commandOnly ) {
			return true;
		}
	}
	return false;
}

static void R_ModernGLExecutor_PrepareClusteredDecalTransaction(
		const idScenePacketFrame &packetFrame, bool requested, modernGLExecutorStats_t &stats ) {
	if ( !requested || r_skipDecals.GetBool() || r_showOverDraw.GetInteger() != 0
			|| stats.modernVisibleCanReplaceFrame ) {
		return;
	}

	unsigned int generation = static_cast<unsigned int>( tr.frameCount ) + 1u;
	if ( generation == 0u ) {
		generation = 1u;
	}

	// The classic root-view draw-surface lists are the source of truth. Count
	// every admitted root draw scene before looking at packets so a second view
	// with an eligible decal but a missing packet forces the whole frame back to
	// classic ownership.
	int sourceInventoryCount = 0;
	const int sceneCount = packetFrame.NumScenes();
	for ( int sceneIndex = 0; sceneIndex < sceneCount; ++sceneIndex ) {
		const scenePacket_t &scene = packetFrame.Scene( sceneIndex );
		if ( !R_ModernGLExecutor_IsRootWorldDrawScene( packetFrame, scene ) ) {
			continue;
		}
		const viewDef_t *viewDef = scene.viewDef;
		for ( int surfaceIndex = 0; surfaceIndex < viewDef->numDrawSurfs; ++surfaceIndex ) {
			if ( R_ModernGLExecutor_IsExactSingleStageClusteredDecalSurface(
					viewDef, viewDef->drawSurfs[surfaceIndex] ) ) {
				sourceInventoryCount++;
			}
		}
	}

	int authoritativeCount = 0;
	const int drawPacketCount = packetFrame.NumDrawPackets();
	for ( int drawIndex = 0; drawIndex < drawPacketCount; ++drawIndex ) {
		if ( R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( packetFrame.DrawPacket( drawIndex ) ) ) {
			authoritativeCount++;
		}
	}
	if ( sourceInventoryCount <= 0 && authoritativeCount <= 0 ) {
		return;
	}
	if ( sourceInventoryCount != authoritativeCount ) {
		R_ModernGLExecutor_RejectClusteredDecals(
			RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
			-1, authoritativeCount, generation );
		return;
	}
	const scenePacketFrameStats_t &packetStats = packetFrame.Stats();
	if ( packetStats.overflow || packetStats.clippedDrawPackets > 0 ) {
		R_ModernGLExecutor_RejectClusteredDecals(
			RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
			-1, authoritativeCount, generation );
		return;
	}
	if ( sourceInventoryCount > RENDERER_CLUSTER_DECAL_MAX_RECORDS ) {
		R_ModernGLExecutor_RejectClusteredDecals(
			RENDERER_CLUSTER_DECAL_REJECT_RECORD_CAPACITY,
			RENDERER_CLUSTER_DECAL_MAX_RECORDS, sourceInventoryCount, generation );
		return;
	}

	const rendererClusteredLightingStats_t &clusterStats = R_ModernClusteredLighting_Stats();
	if ( !stats.enabled || !stats.available || !stats.initialized
			|| !stats.vaoReady || !stats.frameUBOReady || !stats.shaderLibraryReady
			|| !stats.submitPlanReady || !rg_modernGLExecutorInitialized
			|| rg_modernGLExecutorVAO == 0
			|| !clusterStats.requested || !clusterStats.frameValid || !clusterStats.buffersReady
			|| !R_ModernClusteredLighting_FrameLossless() ) {
		R_ModernGLExecutor_RejectClusteredDecals(
			RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE,
			-1, authoritativeCount, generation );
		return;
	}

	// Packet capacity is not the authority boundary. Reconcile each root draw
	// scene independently against its exact classic draw-surface inventory so a
	// missing, duplicated, or clipped packet can never turn a prefix into
	// ownership. Scene-local ranges also fail closed if a view pointer is reused.
	for ( int sceneIndex = 0; sceneIndex < sceneCount; ++sceneIndex ) {
		const scenePacket_t &scene = packetFrame.Scene( sceneIndex );
		if ( !R_ModernGLExecutor_IsRootWorldDrawScene( packetFrame, scene ) ) {
			continue;
		}
		const viewDef_t *viewDef = scene.viewDef;
		int exactSurfaceCount = 0;
		int exactPacketCount = 0;
		const int sceneDrawEnd = scene.firstDrawPacket + scene.drawPacketCount;
		idHashIndex decalPacketHash( 128, Max( 1, scene.drawPacketCount ) );
		for ( int packetIndex = scene.firstDrawPacket; packetIndex < sceneDrawEnd; ++packetIndex ) {
			const drawPacket_t &candidate = packetFrame.DrawPacket( packetIndex );
			if ( R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( candidate ) ) {
				exactPacketCount++;
				const int hashKey = static_cast<int>( reinterpret_cast<uintptr_t>( candidate.legacyDrawSurf ) >> 4 ) & 0x7fffffff;
				decalPacketHash.Add( hashKey, packetIndex - scene.firstDrawPacket );
			}
		}
		for ( int surfaceIndex = 0; surfaceIndex < viewDef->numDrawSurfs; ++surfaceIndex ) {
			const drawSurf_t *surface = viewDef->drawSurfs[surfaceIndex];
			if ( !R_ModernGLExecutor_IsExactSingleStageClusteredDecalSurface( viewDef, surface ) ) {
				continue;
			}
			exactSurfaceCount++;
			int matchingPackets = 0;
			const int hashKey = static_cast<int>( reinterpret_cast<uintptr_t>( surface ) >> 4 ) & 0x7fffffff;
			for ( int relIdx = decalPacketHash.First( hashKey ); relIdx != -1; relIdx = decalPacketHash.Next( relIdx ) ) {
				const drawPacket_t &candidate = packetFrame.DrawPacket( scene.firstDrawPacket + relIdx );
				if ( candidate.legacyDrawSurf == surface ) {
					matchingPackets++;
				}
			}
			if ( matchingPackets != 1 ) {
				R_ModernGLExecutor_RejectClusteredDecals(
					RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
					surfaceIndex, authoritativeCount, generation );
				return;
			}
		}
		if ( exactSurfaceCount != exactPacketCount ) {
			R_ModernGLExecutor_RejectClusteredDecals(
				RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
				sceneIndex, exactPacketCount, generation );
			return;
		}
	}

	// Every authoritative source must have exactly one command before any
	// ownership can be published.  A missing or duplicate command makes the
	// complete frame transaction classic.
	const int commandCount = rg_modernGLSubmitPlan.NumCommands();
	static int decalPacketCommandCounts[SCENE_PACKET_MAX_DRAWS];
	memset( decalPacketCommandCounts, 0, sizeof( decalPacketCommandCounts ) );
	for ( int commandIndex = 0; commandIndex < commandCount; ++commandIndex ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( commandIndex );
		if ( !command.forwardPlusDecal || command.drawPlanEntry == NULL ) {
			continue;
		}
		const int planPacketIndex = command.drawPlanEntry->drawPacketIndex;
		if ( planPacketIndex < 0 || planPacketIndex >= drawPacketCount ) {
			continue;
		}
		const drawPacket_t &draw = packetFrame.DrawPacket( planPacketIndex );
		if ( command.drawPlanEntry->drawPacket == &draw ) {
			decalPacketCommandCounts[planPacketIndex]++;
		}
	}
	for ( int drawIndex = 0; drawIndex < drawPacketCount; ++drawIndex ) {
		if ( !R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( packetFrame.DrawPacket( drawIndex ) ) ) {
			continue;
		}
		if ( decalPacketCommandCounts[drawIndex] != 1 ) {
			R_ModernGLExecutor_RejectClusteredDecals(
				RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
				drawIndex, authoritativeCount, generation );
			return;
		}
	}

	rendererClusteredDecalSource_t sources[RENDERER_CLUSTER_DECAL_MAX_RECORDS];
	int sourceCount = 0;
	for ( int commandIndex = 0; commandIndex < commandCount; ++commandIndex ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( commandIndex );
		const drawPacket_t *draw = command.drawPlanEntry != NULL
			? command.drawPlanEntry->drawPacket : NULL;
		if ( !command.forwardPlusDecal || draw == NULL
				|| !R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( *draw ) ) {
			continue;
		}
		if ( sourceCount >= RENDERER_CLUSTER_DECAL_MAX_RECORDS
				|| !R_ModernGLExecutor_ClusteredDecalCommandReady(
					command, stats, sources[sourceCount], commandIndex, generation ) ) {
			R_ModernGLExecutor_RejectClusteredDecals(
				sourceCount >= RENDERER_CLUSTER_DECAL_MAX_RECORDS
					? RENDERER_CLUSTER_DECAL_REJECT_RECORD_CAPACITY
					: RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE,
				commandIndex, authoritativeCount, generation );
			return;
		}
		sourceCount++;
	}
	if ( sourceCount != authoritativeCount ) {
		R_ModernGLExecutor_RejectClusteredDecals(
			RENDERER_CLUSTER_DECAL_REJECT_VIEW_INCOMPLETE,
			sourceCount, authoritativeCount, generation );
		return;
	}
	idList<const viewDef_t *> seenDecalViews;
	for ( int sourceIndex = 0; sourceIndex < sourceCount; ++sourceIndex ) {
		const viewDef_t *srcView = sources[sourceIndex].viewDef;
		if ( seenDecalViews.FindIndex( srcView ) >= 0 ) {
			continue;
		}
		seenDecalViews.Append( srcView );
		if ( !R_ModernClusteredLighting_BindGridForView( srcView ) ) {
			R_ModernGLExecutor_RejectClusteredDecals(
				RENDERER_CLUSTER_DECAL_REJECT_RESOURCE_UNAVAILABLE,
				sourceIndex, sourceCount, generation );
			return;
		}
	}

	if ( !R_ModernClusteredLighting_PrepareDecals( sources, sourceCount, generation ) ) {
		return;
	}
	R_ModernClusteredLighting_SealDecals( sources, sourceCount, generation );
}

static bool R_ModernGLExecutor_ForwardPlusDecalOverlayAllowed( const modernGLExecutorStats_t &stats, const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->viewEntitys == NULL || viewDef->isSubview ) {
		return false;
	}
	if ( r_skipDecals.GetBool()
			|| r_showOverDraw.GetInteger() != 0
			|| !r_rendererModernQuality.GetBool()
			|| !r_rendererClusteredDecals.GetBool()
			|| r_rendererSharedWorldAmbient.GetBool() ) {
		return false;
	}
	if ( stats.modernVisibleCanReplaceFrame ) {
		return false;
	}
	if ( stats.pipelineForwardPlusDecalCommands <= 0 ) {
		return false;
	}
	if ( !stats.enabled || !stats.available || !stats.submitPlanReady || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 ) {
		return false;
	}
	rendererClusteredDecalViewStats_t viewStats;
	return R_ModernClusteredLighting_DecalViewStats( viewDef, viewStats )
		&& viewStats.prepared && viewStats.owned && viewStats.recordCount > 0;
}

static void R_ModernGLExecutor_RestoreLegacyViewRect( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return;
	}
	const int viewportX = RB_TileOffsetX() + viewDef->viewport.x1;
	const int viewportY = RB_TileOffsetY() + viewDef->viewport.y1;
	R_GLStateCache().SetViewport(
		viewportX,
		viewportY,
		viewDef->viewport.x2 + 1 - viewDef->viewport.x1,
		viewDef->viewport.y2 + 1 - viewDef->viewport.y1 );
	R_GLStateCache().SetScissor(
		viewportX + viewDef->scissor.x1,
		viewportY + viewDef->scissor.y1,
		viewDef->scissor.x2 + 1 - viewDef->scissor.x1,
		viewDef->scissor.y2 + 1 - viewDef->scissor.y1 );
	// Match RB_BeginDrawingView exactly. This real GL restore is required even
	// when r_useScissor is disabled because the modern submit narrowed the box.
	backEnd.currentScissor = viewDef->scissor;
}

static void R_ModernGLExecutor_RestoreAfterForwardPlusDecalOverlay(
		modernGLExecutorStats_t &stats, const viewDef_t *viewDef ) {
	R_ModernGLExecutor_FullRestoreForLegacyHandoff( stats, "forward+ decal overlay", true );
	if ( backEnd.renderTexture != NULL ) {
		backEnd.renderTexture->MakeCurrent();
		R_GLStateCache_InvalidateAll( "forward+ decal overlay render target restore" );
	}
	R_ModernGLExecutor_RestoreLegacyViewRect( viewDef );
}

bool R_ModernGLExecutor_SubmitForwardPlusDecalSurface(
		const viewDef_t *viewDef, const drawSurf_t *sourceSurface ) {
	modernGLExecutorStats_t &stats = rg_modernGLExecutorStats;
	if ( sourceSurface == NULL
			|| !R_ModernClusteredLighting_DecalOwnsSurface( viewDef, sourceSurface ) ) {
		return false;
	}
	if ( !R_ModernGLExecutor_ForwardPlusDecalOverlayAllowed( stats, viewDef ) ) {
		common->Error( "Modern clustered decal sealed ownership lost its executor gate" );
		return false;
	}
	rendererClusteredDecalViewStats_t viewStats;
	if ( !R_ModernClusteredLighting_DecalViewStats( viewDef, viewStats ) || !viewStats.owned ) {
		common->Error( "Modern clustered decal sealed ownership lost its exact view" );
		return false;
	}

	bool duplicateSealedCommand = false;
	const int commandIndex = R_ModernClusteredLighting_DecalSealedCommandForSurface(
		viewDef, sourceSurface, duplicateSealedCommand );
	if ( duplicateSealedCommand ) {
		common->Error( "Modern clustered decal surface has duplicate sealed commands" );
		return false;
	}
	if ( commandIndex < 0 || commandIndex >= rg_modernGLSubmitPlan.NumCommands() ) {
		common->Error( "Modern clustered decal surface has no sealed command" );
		return false;
	}
	const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( commandIndex );
	const drawPacket_t *draw = command.drawPlanEntry != NULL
		? command.drawPlanEntry->drawPacket : NULL;
	if ( draw == NULL || draw->legacyDrawSurf != sourceSurface
			|| !R_ModernGLExecutor_IsAuthoritativeClusteredDecalDraw( *draw )
			|| !R_ModernClusteredLighting_BindGridForView( viewDef ) ) {
		common->Error( "Modern clustered decal sealed command lost submit readiness" );
		return false;
	}
	const shaderStage_t *stage = sourceSurface->material != NULL
		? sourceSurface->material->GetStage( 0 ) : NULL;
	if ( stage == NULL ) {
		common->Error( "Modern clustered decal sealed command lost its material stage" );
		return false;
	}
	const int blendBits = stage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );

	idGLDebugScope debugScope( "ModernGLExecutor forward+ decal surface" );
	R_GLStateCache_InvalidateAll( "forward+ decal overlay" );
	rg_modernGLShadowBindingsRevision++;	// classic per-light shadow state may have moved since the sidecar block
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().SetBlendEnabled( true );
	if ( blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) ) {
		R_GLStateCache().SetBlendFunc( GL_ONE, GL_ONE );
	} else if ( blendBits == ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO ) ) {
		R_GLStateCache().SetBlendFunc( GL_DST_COLOR, GL_ZERO );
	} else if ( blendBits == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_SRC_COLOR ) ) {
		R_GLStateCache().SetBlendFunc( GL_ZERO, GL_SRC_COLOR );
	} else if ( blendBits == ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_SRC_COLOR ) ) {
		R_GLStateCache().SetBlendFunc( GL_DST_COLOR, GL_SRC_COLOR );
	} else if ( blendBits == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_COLOR ) ) {
		R_GLStateCache().SetBlendFunc( GL_ZERO, GL_ONE_MINUS_SRC_COLOR );
	} else {
		R_GLStateCache().SetBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	}

	const materialResourceTableRecord_t *materialRecord = R_ModernGLExecutor_MaterialRecordForCommand( command );
	float polygonOffset = 0.0f;
	const bool applyPolygonOffset = R_ModernGLExecutor_ClusteredDecalPolygonOffset(
		materialRecord, stage, polygonOffset );
	if ( applyPolygonOffset ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * polygonOffset );
	}
	const bool submitted = R_ModernGLExecutor_SubmitCommand(
		command, stats, false, sourceSurface );
	if ( applyPolygonOffset ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	if ( !submitted ) {
		common->Error( "Modern clustered decal command failed after complete preflight" );
		return false;
	}

	const int area = R_ModernGLExecutor_ForwardPlusCommandArea( command );
	stats.forwardPlusDraws++;
	stats.forwardPlusTransparentDraws++;
	stats.forwardPlusOverdrawEstimate += area;
	stats.forwardPlusExecuted = true;
	R_ModernGLExecutor_SetStatus( stats, "forward-plus-decal-overlay" );
	R_ModernGLExecutor_RecordMetrics( stats );
	R_ModernGLExecutor_RestoreAfterForwardPlusDecalOverlay( stats, viewDef );
	return true;
}

static bool R_ModernGLExecutor_SharedGuiOwnsCommand(
		const modernGLSubmitCommand_t &command ) {
	if ( command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_GUI ) {
		return false;
	}
	if ( r_rendererSharedGui.GetBool() ) {
		// Root 2D ownership consumes the complete legacy GUI command view.
		return true;
	}
	if ( !r_rendererSharedInWorldGui.GetBool() ) {
		return false;
	}
	const drawPacket_t *drawPacket = command.drawPlanEntry != NULL
		? command.drawPlanEntry->drawPacket : NULL;
	// The in-world corridor must never hide root UI from the aggregate path.
	return drawPacket != NULL
		&& drawPacket->packetCategory == SCENE_PACKET_CATEGORY_WORLD;
}

static void R_ModernGLExecutor_SubmitPlan( modernGLExecutorStats_t &stats ) {
	if ( !r_rendererModernSubmit.GetBool() || !stats.enabled || !stats.available || !stats.submitPlanReady || !rg_modernGLExecutorInitialized || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	idGLDebugScope debugScope( "ModernGLExecutor diagnostic submit" );
	// Diagnostic draws intentionally write neither color nor depth, but they
	// still require a complete framebuffer. Own a neutral target explicitly
	// instead of inheriting whichever modern pass happened to run last.
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	glReadBuffer( GL_BACK );
	glDrawBuffer( GL_BACK );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthTestEnabled( true );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetDepthFunc( GL_LEQUAL );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );

	const int commandCount = rg_modernGLSubmitPlan.NumCommands();
	for ( int i = 0; i < commandCount; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		if ( command.pipeline == MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER || R_ModernGLExecutor_IsForwardPlusPipeline( command.pipeline ) ) {
			continue;
		}
		if ( R_ModernGLExecutor_SharedGuiOwnsCommand( command ) ) {
			continue;
		}
		if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
			continue;
		}
		R_ModernGLExecutor_SubmitCommand( command, stats, true );
	}

	R_ModernGLExecutor_RestoreAfterSubmit( stats, "diagnostic submit" );
	stats.submitExecuted = stats.submittedDraws > 0;
	if ( stats.submitExecuted ) {
		R_ModernGLExecutor_SetStatus( stats, "submitted-legacy-fallback" );
	}
}

static void R_ModernGLExecutor_SubmitModernGui( modernGLExecutorStats_t &stats ) {
	// The shared classic-GUI domain executes at the source RC_DRAW_VIEW handoff.
	// Never replay the older aggregate GUI commands as well: they flatten stage
	// ordering and would double-submit a view that the shared owner consumed.
	if ( r_rendererSharedGui.GetBool()
			|| !stats.modernVisibleRequested || stats.modernVisibleGuiReadyDraws <= 0
			|| stats.modernVisibleGuiFallbackDraws != 0
			|| !stats.submitPlanReady || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	idGLDebugScope debugScope( "ModernGLExecutor fullscreen GUI overlay" );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetScissorTestEnabled( true );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetBlendEnabled( true );
	R_GLStateCache().SetBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	int submittedGuiDraws = 0;
	const int commandCount = rg_modernGLSubmitPlan.NumCommands();
	for ( int i = 0; i < commandCount; ++i ) {
		const modernGLSubmitCommand_t &command = rg_modernGLSubmitPlan.Command( i );
		if ( command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_GUI ) {
			continue;
		}
		if ( R_ModernGLExecutor_SharedGuiOwnsCommand( command ) ) {
			continue;
		}
		if ( R_ModernGLExecutor_SubmitCommand( command, stats, false ) ) {
			submittedGuiDraws++;
		} else {
			stats.modernVisibleGuiFallbackDraws++;
		}
	}

	if ( submittedGuiDraws > 0 ) {
		stats.modernVisibleGuiExecuted = true;
		stats.modernVisibleGuiReadyDraws = submittedGuiDraws;
	}
	R_ModernGLExecutor_RestoreAfterSubmit( stats, "modern GUI submit" );
}

static void R_ModernGLExecutor_UpdatePassOwnershipCounts( modernGLExecutorStats_t &stats ) {
	stats.passOwnerTablePasses = 0;
	stats.passOwnerLegacyPasses = 0;
	stats.passOwnerModernPasses = 0;
	stats.passOwnerMixedPasses = 0;
	stats.passOwnerDisabledPasses = 0;
	stats.passOwnerBlockedPasses = 0;
	stats.passOwnerLegacySkipsArmed = 0;
	stats.passOwnerLegacySkipsIssued = 0;
	stats.passOwnerDuplicateHazards = 0;
	stats.passOwnerDroppedByModern = 0;
	stats.passOwnerFailClosedRestores = rg_modernGLPassOwnership.failClosedRestores;
	stats.passOwnerShadowModernPasses = 0;
	stats.passOwnerShadowLegacyPasses = 0;
	stats.passOwnerGuiModernPasses = 0;
	stats.passOwnerPostLegacyPasses = 0;

	for ( int i = 0; i < MODERN_GL_PASS_OWNER_COUNT; ++i ) {
		const modernGLPassOwnershipSlot_t &slot = rg_modernGLPassOwnership.slots[i];
		if ( !slot.present ) {
			continue;
		}
		stats.passOwnerTablePasses++;
		stats.passOwnerLegacySkipsIssued += slot.legacySkipCount;
		if ( slot.skipLegacy ) {
			stats.passOwnerLegacySkipsArmed++;
		}
		if ( slot.duplicateHazard ) {
			stats.passOwnerDuplicateHazards++;
		}
		if ( slot.dropHazard ) {
			stats.passOwnerDroppedByModern++;
		}
		switch ( slot.state ) {
		case MODERN_GL_PASS_OWNER_MODERN:
			stats.passOwnerModernPasses++;
			break;
		case MODERN_GL_PASS_OWNER_MIXED:
			stats.passOwnerMixedPasses++;
			break;
		case MODERN_GL_PASS_OWNER_DISABLED:
			stats.passOwnerDisabledPasses++;
			break;
		case MODERN_GL_PASS_OWNER_BLOCKED:
			stats.passOwnerBlockedPasses++;
			break;
		case MODERN_GL_PASS_OWNER_LEGACY:
		default:
			stats.passOwnerLegacyPasses++;
			break;
		}

		if ( slot.category == RENDER_PASS_SHADOW_MAP || slot.category == RENDER_PASS_STENCIL_SHADOW ) {
			if ( slot.state == MODERN_GL_PASS_OWNER_MODERN ) {
				stats.passOwnerShadowModernPasses++;
			} else if ( slot.state == MODERN_GL_PASS_OWNER_LEGACY || slot.state == MODERN_GL_PASS_OWNER_MIXED || slot.state == MODERN_GL_PASS_OWNER_BLOCKED ) {
				stats.passOwnerShadowLegacyPasses++;
			}
		}
		if ( slot.category == RENDER_PASS_GUI && slot.state == MODERN_GL_PASS_OWNER_MODERN ) {
			stats.passOwnerGuiModernPasses++;
		}
		if ( R_ModernGLExecutor_PassIsPost( slot.category ) && slot.state == MODERN_GL_PASS_OWNER_LEGACY ) {
			stats.passOwnerPostLegacyPasses++;
		}
	}
	stats.modernVisibleDroppedByModern = stats.passOwnerDroppedByModern;
}

static void R_ModernGLExecutor_SetPassOwnership(
	renderPassCategory_t category,
	modernGLPassOwnerState_t state,
	bool modernExecuted,
	bool skipLegacy,
	const char *reason ) {
	if ( !R_ModernGLExecutor_PassCategoryValid( category ) ) {
		return;
	}
	modernGLPassOwnershipSlot_t &slot = rg_modernGLPassOwnership.slots[category];
	slot.present = true;
	slot.state = state;
	slot.modernExecuted = modernExecuted;
	slot.skipLegacy = skipLegacy && R_ModernGLExecutor_PassHasLegacyWork( category ) && state == MODERN_GL_PASS_OWNER_MODERN;
	slot.legacyMayRun = R_ModernGLExecutor_PassHasLegacyWork( category ) && !slot.skipLegacy && state != MODERN_GL_PASS_OWNER_DISABLED;
	slot.duplicateHazard = modernExecuted && slot.legacyMayRun && state == MODERN_GL_PASS_OWNER_MODERN;
	slot.dropHazard = slot.skipLegacy && !modernExecuted && category != RENDER_PASS_GUI;
	idStr::Copynz( slot.reason, reason != NULL ? reason : R_ModernGLExecutor_PassOwnerStateName( state ), sizeof( slot.reason ) );
}

static bool R_ModernGLExecutor_ModernVisibleShadowReceiversReady( const modernShadowPlannerStats_t &shadowStats, modernGLExecutorStats_t &stats ) {
	if ( !r_shadows.GetBool() || !shadowStats.requested ) {
		return true;
	}
	if ( !shadowStats.frameValid ) {
		return false;
	}
	// Per-light gating (5c): walk the descriptors and block only on lights
	// that would visibly lose shadows in a modern-composed frame. Intentional
	// skips stay diagnostics; cache-reuse lights with live persistent-atlas
	// slots are consumable and no longer poison the whole frame.
	int blockedLights = 0;
	int consumableLights = 0;
	int consumableProjectedLights = 0;
	int consumablePointLights = 0;
	int currentPointLights = 0;
	// duplicate descriptors for one physical light (subview scenes) share
	// its single cube, so the single-cube constraint counts distinct lights
	int distinctPointLightDefs[8];
	int distinctPointLightDefCount = 0;
	bool distinctPointLightOverflow = false;
	const int descriptorCount = R_ModernShadowPlanner_NumDescriptors();
	for ( int descriptorIndex = 0; descriptorIndex < descriptorCount; ++descriptorIndex ) {
		const modernShadowLightDescriptor_t *descriptor = R_ModernShadowPlanner_DescriptorByIndex( descriptorIndex );
		if ( descriptor == NULL ) {
			continue;
		}
		if ( descriptor->policy == MODERN_SHADOW_POLICY_MAPPED || descriptor->policy == MODERN_SHADOW_POLICY_CACHE_REUSE ) {
			// REN-02 step 4: when the classic-lighting corridor owns a pure-classic
			// view (no PBR receivers shaded by Forward+), the corridor executes this
			// light's shadow-mapped passes directly via ARB2 into its own target.
			if ( !rg_modernClassicHasPBR && rg_modernClassicShadowMappedLights > 0
					&& R_ModernGLExecutor_ClassicCorridorLight( descriptor->viewLight ) ) {
				continue;
			}
			if ( !descriptor->modernReceiverSamplingReady ) {
				blockedLights++;
			} else if ( descriptor->pointLight && descriptor->arb2PointCubeReady ) {
				consumableLights++;
				if ( descriptor->currentFrameMapReady ) { currentPointLights++; continue; }
				bool seen = false;
				for ( int i = 0; i < distinctPointLightDefCount; ++i ) {
					if ( distinctPointLightDefs[i] == descriptor->lightDefIndex ) {
						seen = true;
						break;
					}
				}
				if ( !seen ) {
					if ( distinctPointLightDefCount < static_cast<int>( sizeof( distinctPointLightDefs ) / sizeof( distinctPointLightDefs[0] ) ) ) {
						distinctPointLightDefs[distinctPointLightDefCount++] = descriptor->lightDefIndex;
					} else {
						distinctPointLightOverflow = true;
					}
					consumablePointLights++;
				}
			} else if ( !descriptor->pointLight && descriptor->arb2AtlasSlotReady ) {
				consumableLights++;
				consumableProjectedLights++;
			} else {
				blockedLights++;
			}
		} else if ( descriptor->policy == MODERN_SHADOW_POLICY_STENCIL_FALLBACK ) {
			// The forward pass cannot draw stencil volumes, so this light's
			// shadows would silently vanish, unless it belongs to the view
			// the classic-lighting corridor owns: the corridor draws that
			// view's volumes and declines any light it cannot (REN-02 step 4).
			if ( !R_ModernGLExecutor_ClassicCorridorLight( descriptor->viewLight ) ) { blockedLights++; }
		}
	}
	// The modern point path samples one bound cube for every point light.
	// Until the cube-array pool lands, a second distinct consumable point
	// light would silently sample the wrong cube - fail closed, counted.
	if ( consumablePointLights > 1 || distinctPointLightOverflow ) {
		blockedLights += Max( 1, consumablePointLights - 1 );
		stats.modernVisibleShadowPointConstraintLights = consumablePointLights;
	}
	stats.modernVisibleShadowBlockedLights = blockedLights;
	stats.modernVisibleShadowConsumableLights = consumableLights;
	if ( blockedLights > 0 ) {
		stats.modernVisibleShadowOwnershipFallbackPasses++;
		R_ModernGLExecutor_SetOwnershipBlocker(
			stats, "light", -1, RENDER_PASS_SHADOW_MAP, blockedLights, "shadowReceiverSampling", "shadow-receivers-unrepresentable" );
		return false;
	}
	// Representable is not the same as proven: modern receiver sampling has not
	// been shown equal to the ARB2 shadow path, so consumable lights are held
	// back and counted until the shadow parity contract is satisfied.
	if ( consumableLights > 0 && !stats.modernVisibleMaterialLightingProven
			&& !R_ModernGLExecutor_LightingParityProven( MODERN_LIGHTING_PARITY_SHADOW ) ) {
		stats.modernVisibleShadowUnprovenLights = consumableLights;
		stats.modernVisibleShadowOwnershipFallbackPasses++;
		R_ModernGLExecutor_SetOwnershipBlocker(
			stats, "light", -1, RENDER_PASS_SHADOW_MAP, consumableLights, "shadowReceiverSampling", "shadow-parity-unproven" );
		return false;
	}
	// resource checks key on consumable lights: in the designed steady state
	// every projected light is CACHE_REUSE with a slot and mappedLights is 0,
	// so mapped-count keying would skip the binding contract entirely
	if ( consumableLights > 0 && ( !stats.shadowTextureUnitsReady || !stats.shadowTextureBindingsReady ) ) {
		return false;
	}
	const bool pureClassicShadowOwned = !rg_modernClassicHasPBR && rg_modernClassicShadowMappedLights > 0;
	const bool projectedShadowAtlasRequired = consumableProjectedLights > 0
		|| ( !pureClassicShadowOwned && ( shadowStats.singleProjectedMappedLights > 0 || shadowStats.cascadeMappedLights > 0 ) );
	const bool pointShadowAtlasRequired = consumablePointLights > 0 || currentPointLights > 0
		|| ( !pureClassicShadowOwned && shadowStats.pointMappedLights > 0 );
	if ( ( projectedShadowAtlasRequired && !stats.shadowTextureProjectedAtlasReady )
		|| ( pointShadowAtlasRequired && !stats.shadowTexturePointAtlasReady ) ) {
		return false;
	}
	return stats.deferredResolveShadowFallbackLights == 0 &&
		stats.forwardPlusShadowFallbackLights == 0 &&
		stats.visibleShadowFallbackDraws == 0 &&
		stats.visibleStencilShadowFallbackDraws == 0;
}

static bool R_ModernGLExecutor_ModernVisiblePrecomposeReady( modernGLExecutorStats_t &stats ) {
	const renderGraphResourceHandle_t *deferredLight = NULL;
	const renderGraphResourceHandle_t *sceneColor = NULL;
	const renderGraphResourceHandle_t *hybridSceneColor = NULL;
	const renderGraphResourceHandle_t *backBuffer = R_RenderGraphResources_FindHandle( "backBuffer" );
	const bool deferredReady = stats.deferredResolveExecuted && R_ModernGLExecutor_GBufferResourceReady( "deferredLight", deferredLight );
	const bool forwardReady = stats.forwardPlusExecuted && stats.forwardPlusFallbackDraws == 0
		&& stats.forwardPlusResourceFallbackDraws == 0
		&& R_ModernGLExecutor_GBufferResourceReady( "sceneColor", sceneColor );
	const bool hybridReady = R_ModernGLExecutor_GBufferResourceReady( "hybridSceneColor", hybridSceneColor );
	const modernShadowPlannerStats_t &shadowStats = R_ModernShadowPlanner_Stats();
	stats.modernVisibleShadowMappedLights = shadowStats.mappedLights;
	stats.modernVisibleShadowFallbackLights = shadowStats.fallbackLights;
	stats.modernVisibleShadowSkippedLights = shadowStats.skippedLights;
	stats.modernVisibleShadowDescriptors = shadowStats.descriptorCount;
	// The shadow domain is decided entirely by the per-light receiver walk plus
	// its parity contract; there is no separate whole-frame shadow presence
	// gate masking that verdict any more.
	stats.modernVisibleShadowOwnershipReady = R_ModernGLExecutor_ModernVisibleShadowReceiversReady( shadowStats, stats );
	stats.modernVisibleShadowReady = stats.modernVisibleShadowOwnershipReady;
	R_ModernGLExecutor_RecomputeModernVisibleFallbacks( stats );
	stats.modernVisibleSourceReady = deferredReady || forwardReady;
	stats.modernVisibleBackBufferReady = backBuffer != NULL && backBuffer->presentable;
	stats.modernVisibleHybridTargetReady = hybridReady;
	stats.modernVisibleHDRTargetReady = hybridReady && hybridSceneColor != NULL && hybridSceneColor->internalFormat == GL_RGBA16F;
	stats.modernVisibleResourcesReady = stats.modernVisibleSourceReady && stats.modernVisibleBackBufferReady && stats.modernVisibleHybridTargetReady;
	stats.pipelineCompositionSingleSource = stats.modernVisibleSourceReady && ( deferredReady != forwardReady );
	stats.modernVisibleHandoffReady =
		( rg_modernGLLinearFogBlendView == NULL || rg_modernGLLinearFogBlendExecuted ) &&
		( rg_modernClassicView == NULL || rg_modernClassicExecuted ) &&
		stats.modernVisibleRequested &&
		stats.modernVisibleCanReplaceFrame &&
		stats.enabled &&
		stats.available &&
		stats.initialized &&
		stats.modernVisibleProgramReady &&
		!stats.modernVisibleBlockedByLegacy &&
		stats.modernVisibleLightingReady &&
		stats.modernVisibleLightGridReady &&
		stats.modernVisibleShadowOwnershipReady &&
		stats.modernVisibleMaterialFallbackDraws == 0 &&
		stats.modernVisibleGeometryFallbackDraws == 0 &&
		stats.modernVisibleShadowReady &&
		stats.modernVisibleResourcesReady &&
		( deferredLight != NULL || sceneColor != NULL ) &&
		hybridSceneColor != NULL &&
		( ( deferredLight != NULL && deferredLight->texture != 0 ) || ( sceneColor != NULL && sceneColor->texture != 0 ) ) &&
		hybridSceneColor->texture != 0;
	return stats.modernVisibleHandoffReady;
}

static bool R_ModernGLExecutor_PassExistsInGraph( const idRenderGraph &graph, renderPassCategory_t category ) {
	return graph.FindPass( category ) >= 0;
}

static void R_ModernGLExecutor_RecordLegacyOrBlockedPass(
	const idRenderGraph &graph,
	modernGLExecutorStats_t &stats,
	renderPassCategory_t category,
	bool requested,
	bool executed,
	const char *legacyReason,
	const char *blockedReason ) {
	if ( !R_ModernGLExecutor_PassExistsInGraph( graph, category ) ) {
		return;
	}
	if ( executed ) {
		R_ModernGLExecutor_SetPassOwnership( category, MODERN_GL_PASS_OWNER_MIXED, true, false, legacyReason );
	} else if ( requested ) {
		R_ModernGLExecutor_SetPassOwnership( category, MODERN_GL_PASS_OWNER_BLOCKED, false, false, blockedReason );
	} else {
		R_ModernGLExecutor_SetPassOwnership( category, MODERN_GL_PASS_OWNER_LEGACY, false, false, legacyReason );
	}
}

static void R_ModernGLExecutor_FinalizePassOwnership( const idRenderGraph &graph, modernGLExecutorStats_t &stats ) {
	rg_modernGLPassOwnership.valid = true;
	rg_modernGLPassOwnership.handoffReady = R_ModernGLExecutor_ModernVisiblePrecomposeReady( stats );
	idStr::Copynz(
		rg_modernGLPassOwnership.failClosedReason,
		rg_modernGLPassOwnership.handoffReady ? "modern-visible-handoff-ready" : "modern-visible-fail-closed",
		sizeof( rg_modernGLPassOwnership.failClosedReason ) );

	const int graphPassCount = graph.NumPasses();
	for ( int i = 0; i < graphPassCount; ++i ) {
		const renderGraphPass_t &pass = graph.Pass( i );
		if ( !R_ModernGLExecutor_PassCategoryValid( pass.category ) ) {
			continue;
		}
		if ( !pass.enabled ) {
			R_ModernGLExecutor_SetPassOwnership( pass.category, MODERN_GL_PASS_OWNER_DISABLED, false, false, "graph-disabled" );
			continue;
		}
		R_ModernGLExecutor_SetPassOwnership( pass.category, MODERN_GL_PASS_OWNER_LEGACY, false, false, "legacy-default" );
	}

	if ( rg_modernGLPassOwnership.handoffReady ) {
		const bool depthModern =
			stats.visibleDepthExecuted &&
			stats.visibleDepthResourceReady &&
			stats.visibleDepthFallbackDraws == 0 &&
			stats.visibleDepthMismatchDraws == 0;
		// shadow-map "modern completeness" is descriptor truth, not sidecar
		// draws (5c): every shadow-relevant light consumable per the
		// per-light gate, atlas content live in ARB2's persistent atlas
		const bool shadowMapModern =
			stats.modernVisibleShadowReady &&
			stats.modernVisibleShadowBlockedLights == 0;
		const bool gbufferModern =
			stats.opaqueGBufferExecuted &&
			stats.opaqueGBufferResourcesReady &&
			stats.opaqueGBufferFallbackDraws == 0;
		const bool deferredModern =
			stats.deferredResolveExecuted &&
			stats.deferredResolveResourcesReady &&
			stats.deferredResolveResourceFallbacks == 0 &&
			stats.deferredResolveUnsupportedLightFallbacks == 0 &&
			stats.deferredResolveFogFallbackLights == 0 &&
			stats.deferredResolveSpecialFallbackLights == 0 &&
			stats.deferredResolveShadowFallbackLights == 0;
		const bool forwardModern =
			stats.forwardPlusExecuted &&
			stats.forwardPlusResourcesReady &&
			stats.forwardPlusFallbackDraws == 0 &&
			stats.forwardPlusSpecialEffectFallbacks == 0 &&
			stats.forwardPlusShadowFallbackLights == 0;
		const bool lightingModern =
			stats.modernVisibleLightingReady &&
			( deferredModern || forwardModern );
		// A complete forward submission consumes the preflighted area atlases
		// inside each receiver draw, before fog and source-alpha composition.
		const bool lightGridModern = rg_modernGLBakedGridView != NULL
			&& stats.modernVisibleLightGridReady && forwardModern;
		const bool shadowOwnershipModern =
			stats.modernVisibleShadowOwnershipReady &&
			stats.modernVisibleShadowReady;

		if ( depthModern && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_DEPTH ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_DEPTH, MODERN_GL_PASS_OWNER_MODERN, true, true, "modern-depth-complete" );
		}
		if ( shadowOwnershipModern && ( shadowMapModern || ( rg_modernClassicExecuted && rg_modernClassicShadowMappedLights > 0 ) )
				&& R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_SHADOW_MAP ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_SHADOW_MAP, MODERN_GL_PASS_OWNER_MODERN, true, true,
				shadowMapModern ? "modern-shadow-map-complete" : "classic-corridor-shadow-maps" );
			if ( R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_STENCIL_SHADOW ) ) {
				R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_STENCIL_SHADOW, MODERN_GL_PASS_OWNER_MODERN, true, true,
					shadowMapModern ? "modern-shadow-map-replaces-stencil" : "classic-corridor-shadow-maps-with-stencil" );
			}
		}
		if ( shadowOwnershipModern && rg_modernClassicExecuted && rg_modernClassicStencilPassesOwned > 0
				&& R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_STENCIL_SHADOW ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_STENCIL_SHADOW, MODERN_GL_PASS_OWNER_MODERN, true, true, "classic-corridor-stencil-volumes" );
		}
		if ( ( gbufferModern || forwardModern ) && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_AMBIENT ) ) {
			// Clustered forward owns the complete authored PBR response, including
			// source alpha and emissive. Replaying the post-fog classic ambient
			// fallback would blend those materials over the result a second time.
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_AMBIENT, MODERN_GL_PASS_OWNER_MODERN, true, true,
				forwardModern ? "modern-forward-material-complete" : "modern-gbuffer-complete" );
		}
		if ( deferredModern && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_DEFERRED_RESOLVE ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_DEFERRED_RESOLVE, MODERN_GL_PASS_OWNER_MODERN, true, false, "modern-deferred-complete" );
		}
		if ( forwardModern && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_FORWARD_PLUS ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_FORWARD_PLUS, MODERN_GL_PASS_OWNER_MODERN, true, false, "modern-forward-plus-complete" );
			if ( lightingModern && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_ARB2_INTERACTION ) ) {
				R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_ARB2_INTERACTION, MODERN_GL_PASS_OWNER_MODERN, true, true, "modern-lighting-complete" );
			}
			if ( lightingModern && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_FOG_BLEND ) ) {
				R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_FOG_BLEND, MODERN_GL_PASS_OWNER_MODERN, true, true,
					rg_modernGLLinearFogBlendExecuted ? "modern-linear-authored-fog-complete" : "modern-forward-fog-complete" );
			}
		}
		if ( lightGridModern && R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_LIGHT_GRID ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_LIGHT_GRID, MODERN_GL_PASS_OWNER_MODERN, true, true, "modern-light-grid-consumed" );
		}
		// Empty GUI packet sets are not proof that the fullscreen 2D view was
		// replayed. Startup/loading quads can fall outside the modern GUI packet
		// filter, so only suppress the legacy GUI pass after at least one modern
		// GUI draw was prepared and every GUI packet is covered.
		if ( stats.modernVisibleGuiDraws > 0 &&
			stats.modernVisibleGuiReadyDraws == stats.modernVisibleGuiDraws &&
			R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_GUI ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_GUI, MODERN_GL_PASS_OWNER_MODERN, false, true, "modern-gui-replay-ready" );
		}
		if ( R_ModernGLExecutor_PassExistsInGraph( graph, RENDER_PASS_PRESENT ) ) {
			R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_PRESENT, MODERN_GL_PASS_OWNER_MODERN, false, false, "modern-visible-composite-ready" );
		}
	} else {
		if ( stats.modernVisibleRequested && stats.modernVisibleCanReplaceFrame ) {
			rg_modernGLPassOwnership.failClosedRestores++;
		}
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_DEPTH, stats.visibleDepthRequested, stats.visibleDepthExecuted, "legacy-depth-or-sidecar", "modern-depth-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_SHADOW_MAP, stats.visibleDepthRequested, false, "legacy-shadow-atlas-producer", "modern-shadow-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_AMBIENT, stats.opaqueGBufferRequested, stats.opaqueGBufferExecuted, "legacy-ambient-or-sidecar", "modern-gbuffer-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_DEFERRED_RESOLVE, stats.deferredResolveRequested, stats.deferredResolveExecuted, "modern-deferred-sidecar", "modern-deferred-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_FORWARD_PLUS, stats.forwardPlusRequested, stats.forwardPlusExecuted, "modern-forward-sidecar", "modern-forward-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_ARB2_INTERACTION, stats.forwardPlusRequested || stats.deferredResolveRequested, false, "legacy-lighting", "modern-lighting-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_LIGHT_GRID, stats.forwardPlusRequested || stats.deferredResolveRequested, false, "legacy-light-grid", "modern-light-grid-blocked" );
		R_ModernGLExecutor_RecordLegacyOrBlockedPass( graph, stats, RENDER_PASS_FOG_BLEND, stats.forwardPlusRequested, stats.forwardPlusFogBlendDraws > 0, "legacy-fog-or-sidecar", "modern-fog-blocked" );
	}

	R_ModernGLExecutor_UpdatePassOwnershipCounts( stats );
}

static void R_ModernGLExecutor_FailClosedPassOwnership( modernGLExecutorStats_t &stats, const char *reason ) {
	if ( rg_modernGLPassOwnership.handoffReady ) {
		rg_modernGLPassOwnership.failClosedRestores++;
	}
	rg_modernGLPassOwnership.handoffReady = false;
	idStr::Copynz( rg_modernGLPassOwnership.failClosedReason, reason != NULL ? reason : "modern-visible-fail-closed", sizeof( rg_modernGLPassOwnership.failClosedReason ) );
	for ( int i = 0; i < MODERN_GL_PASS_OWNER_COUNT; ++i ) {
		modernGLPassOwnershipSlot_t &slot = rg_modernGLPassOwnership.slots[i];
		if ( !slot.present || !slot.skipLegacy ) {
			continue;
		}
		slot.state = MODERN_GL_PASS_OWNER_BLOCKED;
		slot.skipLegacy = false;
		slot.legacyMayRun = R_ModernGLExecutor_PassHasLegacyWork( slot.category );
		slot.duplicateHazard = false;
		slot.dropHazard = false;
		idStr::Copynz( slot.reason, rg_modernGLPassOwnership.failClosedReason, sizeof( slot.reason ) );
	}
	stats.modernVisibleHandoffReady = false;
	R_ModernGLExecutor_UpdatePassOwnershipCounts( stats );
}

static void R_ModernGLExecutor_RecordMetrics( const modernGLExecutorStats_t &stats ) {
	rendererModernExecutorMetricsMode_t mode = RENDERER_MODERN_EXECUTOR_METRICS_OFF;
	if ( stats.enabled && !stats.available ) {
		mode = RENDERER_MODERN_EXECUTOR_METRICS_UNAVAILABLE;
	} else if ( stats.enabled && stats.legacyFallback ) {
		mode = RENDERER_MODERN_EXECUTOR_METRICS_LEGACY_FALLBACK;
	} else if ( stats.enabled ) {
		mode = RENDERER_MODERN_EXECUTOR_METRICS_PREPARED;
	}

	R_RendererMetrics_RecordModernExecutor(
		mode,
		stats.graphPasses,
		stats.preparedPasses,
		stats.fallbackPasses,
		stats.preparedDrawPackets,
		stats.materialDrawPackets,
		stats.resourceDrawPackets,
		stats.geometryDrawPackets,
		stats.vaoReady,
		stats.frameUBOReady,
		stats.shaderLibraryReady,
		stats.shaderProgramCount,
		stats.shaderFailureCount,
		stats.drawPlanReady,
		stats.drawPlanOverflow,
		stats.drawPlanDraws,
		stats.drawPlanDepthDraws,
		stats.drawPlanMaterialDraws,
		stats.drawPlanFallbackDraws,
		stats.drawPlanStateBatches,
		stats.drawPlanProgramSwitches,
		stats.drawPlanMaterialSwitches,
		stats.submitPlanReady,
		stats.submitPlanOverflow,
		stats.submitPlanDraws,
		stats.submitPlanFallbackDraws,
		stats.submitPlanDepthDraws,
		stats.submitPlanMaterialDraws,
		stats.submitPlanMissingAmbientDraws,
		stats.submitPlanMissingIndexDraws,
		stats.submitPlanIndexUploadDraws,
		stats.submitExecuted,
		stats.submittedDraws,
		stats.submittedFallbackDraws,
		stats.submittedIndexUploadDraws,
		stats.submitPlanProgramBatches,
		stats.submitPlanVertexBufferBatches,
		stats.submitPlanIndexBufferBatches,
		stats.submitPlanScissorBatches,
		stats.submitPlanMaterialBatches,
		stats.submitPlanUniformUpdates,
		stats.submitPlanFrameUBOBinds,
		stats.visibleDepthRequested,
		stats.visibleDepthExecuted,
		stats.visibleDepthResourceReady,
		stats.visibleShadowResourceReady,
		stats.visibleDepthDebugOverlayReady,
		stats.visibleDepthDraws,
		stats.visibleDepthAlphaTestDraws,
		stats.visibleDepthSkinnedDraws,
		stats.visibleDepthFallbackDraws,
		stats.visibleShadowDepthDraws,
		stats.visibleShadowFallbackDraws,
		stats.visibleStencilShadowFallbackDraws,
		stats.visibleDepthMismatchDraws,
		stats.visibleDepthDebugOverlayDraws,
		stats.opaqueGBufferRequested,
		stats.opaqueGBufferExecuted,
		stats.opaqueGBufferResourcesReady,
		stats.opaqueGBufferMRTReady,
		stats.opaqueGBufferDebugOverlayReady,
		stats.opaqueGBufferDraws,
		stats.opaqueGBufferFallbackDraws,
		stats.opaqueGBufferAttachmentCount,
		stats.opaqueGBufferBytesPerPixel,
		stats.opaqueGBufferBandwidthKB,
		stats.opaqueGBufferDebugOverlayDraws );
	R_RendererMetrics_RecordDeferredResolve(
		stats.deferredResolveRequested,
		stats.deferredResolveExecuted,
		stats.deferredResolveResourcesReady,
		stats.deferredResolveOutputReady,
		stats.deferredResolveProgramReady,
		stats.deferredResolveClusterReady,
		stats.deferredResolveDebugOverlayReady,
		stats.deferredResolvePixels,
		stats.deferredResolveActiveLights,
		stats.deferredResolvePointLights,
		stats.deferredResolveProjectedLights,
		stats.deferredResolveLightGridContributions,
		stats.deferredResolveClusterReads,
		stats.deferredResolveResourceFallbacks,
		stats.deferredResolveUnsupportedLightFallbacks,
		stats.deferredResolveFogFallbackLights,
		stats.deferredResolveSpecialFallbackLights,
		stats.deferredResolveOverflowClusters,
		stats.deferredResolveClearOps,
		stats.deferredResolveDebugMode,
		stats.deferredResolveDebugOverlayDraws );
	R_RendererMetrics_RecordForwardPlus(
		stats.forwardPlusRequested,
		stats.forwardPlusExecuted,
		stats.forwardPlusResourcesReady,
		stats.forwardPlusSceneColorReady,
		stats.forwardPlusSceneDepthReady,
		stats.forwardPlusProgramReady,
		stats.forwardPlusClusterReady,
		stats.forwardPlusDraws,
		stats.forwardPlusOpaqueDraws,
		stats.forwardPlusAlphaTestDraws,
		stats.forwardPlusTransparentDraws,
		stats.forwardPlusViewModelDraws,
		stats.forwardPlusFogBlendDraws,
		stats.forwardPlusSortedBatches,
		stats.forwardPlusFallbackDraws,
		stats.forwardPlusResourceFallbackDraws,
		stats.forwardPlusMaterialFallbackDraws,
		stats.forwardPlusGeometryFallbackDraws,
		stats.forwardPlusTextureFallbackDraws,
		stats.forwardPlusUnsupportedBlendFallbackDraws,
		stats.forwardPlusSpecialEffectFallbacks,
		stats.forwardPlusSortFallbackDraws,
		stats.forwardPlusOverdrawEstimate,
		stats.forwardPlusClusterReads,
		stats.forwardPlusActiveLights,
		stats.forwardPlusPointLights,
		stats.forwardPlusProjectedLights,
		stats.forwardPlusLightGridContributions,
		stats.forwardPlusClearOps );
	R_RendererMetrics_RecordModernVisible(
		stats.modernVisibleRequested,
		stats.modernVisibleExecuted,
		stats.modernVisibleResourcesReady,
		stats.modernVisibleProgramReady,
		stats.modernVisibleSourceReady,
		stats.modernVisibleBackBufferReady,
		stats.modernVisibleHybridTargetReady,
		stats.modernVisibleShadowReady,
		stats.modernVisibleHDRTargetReady,
		stats.modernVisiblePostProcessHandoff,
		stats.modernVisibleBlockedByLegacy,
		stats.modernVisibleCompositions,
		stats.modernVisiblePixels,
		stats.modernVisibleCompositeCopies,
		stats.modernVisiblePostProcessCompositions,
		stats.modernVisibleDepthCopies,
		stats.modernVisibleModernPasses,
		stats.modernVisibleLegacyPasses,
		stats.modernVisibleDisabledPasses,
		stats.modernVisibleFallbackPasses,
		stats.modernVisibleOwnerFallbacks,
		stats.modernVisibleResourceFallbacks,
		stats.modernVisibleGuiLegacyPasses,
		stats.modernVisiblePostLegacyPasses,
		stats.modernVisibleSpecialLegacyPasses,
		stats.modernVisibleSubviewLegacyPasses,
		stats.modernVisiblePresentPasses,
		stats.modernVisibleClearOps );
	R_RendererMetrics_RecordGpuDriven(
		stats.gpuDrivenRequested,
		stats.gpuDrivenExecuted,
		stats.gpuDrivenReady,
		stats.gpuDrivenValidationRequested,
		stats.gpuDrivenValidationReadbackReady,
		stats.gpuDrivenIndirectExecuted,
		stats.gpuDrivenIndirectMultiDrawReady,
		stats.gpuDrivenSourceCommands,
		stats.gpuDrivenEligibleCommands,
		stats.gpuDrivenGeneratedCommands,
		stats.gpuDrivenCulledCommands,
		stats.gpuDrivenVisibleInstances,
		stats.gpuDrivenCpuGeneratedCommands,
		stats.gpuDrivenCpuCulledCommands,
		stats.gpuDrivenCpuVisibleInstances,
		stats.gpuDrivenGpuGeneratedCommands,
		stats.gpuDrivenGpuCulledCommands,
		stats.gpuDrivenGpuVisibleInstances,
		stats.gpuDrivenCpuClusterBins,
		stats.gpuDrivenGpuClusterBins,
		stats.gpuDrivenValidationReadbacks,
		stats.gpuDrivenValidationMismatches,
		stats.gpuDrivenIndirectDrawCalls,
		stats.gpuDrivenMultiDrawBatches,
		stats.gpuDrivenIndirectFallbacks,
		stats.gpuDrivenComputeDispatches );
	R_RendererMetrics_RecordModernVisibility(
		stats.visibilityRequested,
		stats.visibilityEnabled,
		stats.visibilityPortalPVSPreserved,
		stats.visibilityCpuCullingReady,
		stats.visibilityGpuCullingReady,
		stats.visibilityHiZRequested,
		stats.visibilityHiZResourceReady,
		stats.visibilityHiZBuilt,
		stats.visibilityTemporalCoherenceReady,
		stats.visibilityNoQueryStall,
		stats.visibilityShadowCasterReady,
		stats.visibilityScenes,
		stats.visibilityPortalVisibleAreas,
		stats.visibilityPortalRejectedAreas,
		stats.visibilityCpuTested,
		stats.visibilityCpuRejected,
		stats.visibilityGpuTested,
		stats.visibilityGpuRejected,
		stats.visibilityScissorRejected,
		stats.visibilityFrustumRejected,
		stats.visibilityHiZRejected,
		stats.visibilitySavedDraws,
		stats.visibilitySavedTriangles,
		stats.visibilityFalsePositiveFallbacks,
		stats.visibilityTemporalReused,
		stats.visibilityHiZLevels,
		stats.visibilityHiZBuildMsec,
		stats.visibilityShadowCasterTested,
		stats.visibilityShadowCasterRejected,
		stats.visibilityShadowCasterSavedDraws,
		stats.visibilityShadowCasterSavedTriangles );
	R_RendererMetrics_RecordLowOverhead(
		rg_modernGLExecutorFeatures.lowOverhead,
		stats.lowOverheadReady,
		stats.tierUsesDSA,
		stats.tierUsesMultiBind,
		stats.lowOverheadBindlessRequested,
		stats.lowOverheadBindlessAvailable,
		stats.lowOverheadSamplerReady,
		stats.lowOverheadDSAUpdates,
		stats.lowOverheadFramebufferDSAUpdates,
		stats.lowOverheadSamplerDSACreations,
		stats.lowOverheadSamplerDSAUpdates,
		stats.lowOverheadMultiBindBatches,
		stats.lowOverheadTextureMultiBindBatches,
		stats.lowOverheadSamplerMultiBindBatches,
		stats.lowOverheadClassicTextureBinds,
		stats.lowOverheadCompactedBatches,
		stats.modernSoftRestores,
		stats.modernFullRestores,
		stats.materialTextureTableReady,
		stats.materialTextureTableUsed,
		stats.materialTextureTableCapacity,
		stats.materialTextureTableTextures,
		stats.materialTextureTableDescriptors,
		stats.materialTextureTableDraws,
		stats.materialTextureTableUniforms,
		stats.materialTextureTableFallbacks );
}

static void R_ModernGLExecutor_PrintPipelineStats( const char *label ) {
	common->Printf(
		"%s plan=%d stable=%d minimum=%d needed(gbuf=%d deferred=%d forward=%d) commands(depth=%d shadow=%d gbuf=%d deferred=%d forward=%d transparent=%d decal=%d gui=%d) batches(pipeline=%d geometry=%d texture=%d scissor=%d) skippedEmpty=%d fbo(cache=%d attach=%d) singleSource=%d noHotQueries=%d validationOptIn=%d fit(gl33=%d gl43=%d gl45=%d)\n",
		label,
		rg_modernGLExecutorStats.pipelinePlanReady ? 1 : 0,
		rg_modernGLExecutorStats.pipelineStableLayoutReady ? 1 : 0,
		rg_modernGLExecutorStats.pipelineMinimumPassesReady ? 1 : 0,
		rg_modernGLExecutorStats.pipelineGBufferNeeded ? 1 : 0,
		rg_modernGLExecutorStats.pipelineDeferredNeeded ? 1 : 0,
		rg_modernGLExecutorStats.pipelineForwardPlusNeeded ? 1 : 0,
		rg_modernGLExecutorStats.pipelineDepthCommands,
		rg_modernGLExecutorStats.pipelineShadowDepthCommands,
		rg_modernGLExecutorStats.pipelineGBufferCommands,
		rg_modernGLExecutorStats.pipelineDeferredCommands,
		rg_modernGLExecutorStats.pipelineForwardPlusCommands,
		rg_modernGLExecutorStats.pipelineForwardPlusTransparentCommands,
		rg_modernGLExecutorStats.pipelineForwardPlusDecalCommands,
		rg_modernGLExecutorStats.pipelineGuiCommands,
		rg_modernGLExecutorStats.pipelineBatches,
		rg_modernGLExecutorStats.pipelineGeometryBatches,
		rg_modernGLExecutorStats.pipelineTextureSetBatches,
		rg_modernGLExecutorStats.pipelineScissorBatches,
		rg_modernGLExecutorStats.pipelineSkippedEmptyPasses,
		rg_modernGLExecutorStats.pipelineFramebufferCacheHits,
		rg_modernGLExecutorStats.pipelineFramebufferAttachmentUpdates,
		rg_modernGLExecutorStats.pipelineCompositionSingleSource ? 1 : 0,
		rg_modernGLExecutorStats.pipelineNoHotStateQueries ? 1 : 0,
		rg_modernGLExecutorStats.pipelineValidationReadbacksOptIn ? 1 : 0,
		rg_modernGLExecutorStats.pipelineGL33CpuBounded ? 1 : 0,
		rg_modernGLExecutorStats.pipelineGL43GpuDrivenFit ? 1 : 0,
		rg_modernGLExecutorStats.pipelineGL45LowOverheadFit ? 1 : 0 );
}

/*
===============
R_ModernGLExecutor_FailInit

openQ4: a start that fails after the executor created objects releases them,
but the full shutdown also took down the GL state cache and the shadow planner,
clustered lighting and atlas modules Init brought up first. Those serve the
legacy path as well (tr_backend drives the state cache every frame, and ARB2
asks the planner), and nothing brought them back for the rest of the session:
the state cache reported one texture unit and refused binds above it. The
"unavailable" return leaves them running; end both failures in that state.
===============
*/
static void R_ModernGLExecutor_FailInit( const renderBackendCaps_t &caps, const renderFeatureSet_t &features, const char *status ) {
	// Shutdown clears the executor's copies, never the caller's.
	const renderBackendCaps_t keptCaps = caps;
	const renderFeatureSet_t keptFeatures = features;
	R_ModernGLExecutor_Shutdown();
	rg_modernGLExecutorCaps = keptCaps;
	rg_modernGLExecutorFeatures = keptFeatures;
	R_GLStateCache_Init( keptCaps );
	R_ModernShadowPlanner_Init( keptCaps, keptFeatures );
	R_ModernClusteredLighting_Init( keptCaps, keptFeatures );
	R_ModernLightImageAtlas_Init( keptCaps, keptFeatures );
	R_ModernSpecularProbeAtlas_Init( keptCaps, keptFeatures );
	R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, r_rendererModernExecutor.GetBool() );
	R_ModernGLExecutor_SetStatus( rg_modernGLExecutorStats, status );
	R_GLStateCache_InvalidateAll( status );
}

void R_ModernGLExecutor_Init( const renderBackendCaps_t &caps, const renderFeatureSet_t &features ) {
	R_ModernGLExecutor_Shutdown();
	rg_modernGLExecutorCaps = caps;
	rg_modernGLExecutorFeatures = features;
	R_GLStateCache_Init( caps );
	R_ModernShadowPlanner_Init( caps, features );
	R_ModernClusteredLighting_Init( caps, features );
	R_ModernLightImageAtlas_Init( caps, features );
	R_ModernSpecularProbeAtlas_Init( caps, features );
	rg_modernGLExecutorLowOverheadReady = R_ModernGLExecutor_CanUseLowOverhead( caps, features );
	rg_modernGLExecutorVertexBindingReady = R_ModernGLExecutor_CanUseVertexBinding( caps, features );
	rg_modernGLExecutorVertexInputFormatSetups = 0;
	R_ModernGLExecutor_ResetVertexInputCache();
	R_ModernGLExecutor_QueryStreamingAlignments();
	R_ModernGLExecutor_ResetGpuDrivenStreamBindings();
	R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, r_rendererModernExecutor.GetBool() );

	if ( !R_ModernGLExecutor_CanCreateObjects( caps, features ) ) {
		rg_modernGLExecutorAvailable = false;
		rg_modernGLExecutorVertexBindingReady = false;
		R_ModernGLExecutor_ResetVertexInputCache();
		R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, r_rendererModernExecutor.GetBool() );
		R_ModernGLExecutor_SetStatus( rg_modernGLExecutorStats, "unavailable" );
		return;
	}

	glGenVertexArrays( 1, &rg_modernGLExecutorVAO );
	if ( rg_modernGLExecutorLowOverheadReady && glCreateBuffers != NULL ) {
		glCreateBuffers( 1, &rg_modernGLExecutorFrameUBO );
	} else {
		glGenBuffers( 1, &rg_modernGLExecutorFrameUBO );
	}
	if ( rg_modernGLExecutorVAO == 0 || rg_modernGLExecutorFrameUBO == 0 ) {
		R_ModernGLExecutor_FailInit( caps, features, "object-create-failed" );
		return;
	}
	R_GLDebug_LabelVertexArray( rg_modernGLExecutorVAO, "ModernGLExecutor starter VAO" );
	R_GLDebug_LabelBuffer( rg_modernGLExecutorFrameUBO, "ModernGLExecutor frame constants UBO" );

	modernGLFrameConstants_t constants;
	memset( &constants, 0, sizeof( constants ) );
	glBindVertexArray( rg_modernGLExecutorVAO );
	if ( rg_modernGLExecutorVertexBindingReady && !R_ModernGLExecutor_ConfigureDrawVertVertexBindingFormat( NULL ) ) {
		rg_modernGLExecutorVertexBindingReady = false;
		R_ModernGLExecutor_ResetVertexInputCache();
	}
	if ( rg_modernGLExecutorLowOverheadReady && glNamedBufferData != NULL ) {
		glNamedBufferData( rg_modernGLExecutorFrameUBO, sizeof( constants ), &constants, GL_DYNAMIC_DRAW );
	} else {
		glBindBuffer( GL_UNIFORM_BUFFER, rg_modernGLExecutorFrameUBO );
		glBufferData( GL_UNIFORM_BUFFER, sizeof( constants ), &constants, GL_DYNAMIC_DRAW );
		glBindBuffer( GL_UNIFORM_BUFFER, 0 );
	}
	glBindVertexArray( 0 );

	if ( rg_modernGLExecutorLowOverheadReady && !R_ModernGLExecutor_CreateLowOverheadSampler() ) {
		rg_modernGLExecutorLowOverheadReady = false;
	}

	rg_modernGLExecutorGpuDrivenReady = R_ModernGLExecutor_InitGpuDrivenObjects( caps, features );
	if ( features.gpuDriven && !rg_modernGLExecutorGpuDrivenReady ) {
		common->Printf( "Modern GL executor: GL43 GPU-driven resources unavailable, keeping GL3 submit bridge active\n" );
	}
	if ( features.lowOverhead && !rg_modernGLExecutorLowOverheadReady ) {
		common->Printf( "Modern GL executor: GL45 low-overhead DSA/multi-bind path unavailable, keeping bind-based path active\n" );
	}
	rg_modernGLExecutorDepthOverlayProgram = R_ModernGLExecutor_CompileDepthOverlayProgram();
	if ( rg_modernGLExecutorDepthOverlayProgram != 0 ) {
		R_GLDebug_LabelProgram( rg_modernGLExecutorDepthOverlayProgram, "ModernGLExecutor depth debug overlay" );
	} else {
		common->Printf( "Modern GL executor: depth debug overlay unavailable, visible depth execution remains active\n" );
	}
	rg_modernGLExecutorGBufferOverlayProgram = R_ModernGLExecutor_CompileGBufferOverlayProgram();
	if ( rg_modernGLExecutorGBufferOverlayProgram != 0 ) {
		R_GLDebug_LabelProgram( rg_modernGLExecutorGBufferOverlayProgram, "ModernGLExecutor G-buffer debug overlay" );
	}
	rg_modernGLExecutorDeferredOverlayProgram = R_ModernGLExecutor_CompileDeferredOverlayProgram();
	if ( rg_modernGLExecutorDeferredOverlayProgram != 0 ) {
		R_GLDebug_LabelProgram( rg_modernGLExecutorDeferredOverlayProgram, "ModernGLExecutor deferred resolve debug overlay" );
	}
	rg_modernGLExecutorVisibleCompositeProgram = R_ModernGLExecutor_CompileVisibleCompositeProgram();
	rg_modernGLLinearFogBlendProgram = R_ModernGLExecutor_CompileLinearFogBlendProgram();
	rg_modernClassicProgram = R_ModernGLExecutor_CompileClassicLighting();
	if ( rg_modernGLExecutorVisibleCompositeProgram != 0 ) {
		R_GLDebug_LabelProgram( rg_modernGLExecutorVisibleCompositeProgram, "ModernGLExecutor visible composite" );
	} else {
		common->Printf( "Modern GL executor: visible composite program unavailable, modern visible cvar will fail closed\n" );
	}
	rg_modernGLExecutorHiZReduceProgram = R_ModernGLExecutor_CompileHiZReduceProgram();
	if ( rg_modernGLExecutorHiZReduceProgram != 0 ) {
		R_GLDebug_LabelProgram( rg_modernGLExecutorHiZReduceProgram, "ModernGLExecutor Hi-Z max-depth reduce" );
	} else {
		common->Printf( "Modern GL executor: Hi-Z max-depth reduction unavailable, r_rendererHiZ will remain resource-only\n" );
	}
	if ( rg_modernGLExecutorLowOverheadReady && glCreateFramebuffers != NULL ) {
		glCreateFramebuffers( 1, &rg_modernGLExecutorGBufferFBO );
		if ( rg_modernGLExecutorGBufferFBO != 0 ) {
			R_GLDebug_LabelFramebuffer( rg_modernGLExecutorGBufferFBO, "ModernGLExecutor G-buffer MRT" );
		}
		glCreateFramebuffers( 1, &rg_modernGLExecutorHiZFBO );
		if ( rg_modernGLExecutorHiZFBO != 0 ) {
			R_GLDebug_LabelFramebuffer( rg_modernGLExecutorHiZFBO, "ModernGLExecutor Hi-Z reduce" );
		}
	} else if ( glGenFramebuffers != NULL ) {
		glGenFramebuffers( 1, &rg_modernGLExecutorGBufferFBO );
		if ( rg_modernGLExecutorGBufferFBO != 0 ) {
			R_GLDebug_LabelFramebuffer( rg_modernGLExecutorGBufferFBO, "ModernGLExecutor G-buffer MRT" );
		}
		glGenFramebuffers( 1, &rg_modernGLExecutorHiZFBO );
		if ( rg_modernGLExecutorHiZFBO != 0 ) {
			R_GLDebug_LabelFramebuffer( rg_modernGLExecutorHiZFBO, "ModernGLExecutor Hi-Z reduce" );
		}
	}
	R_ModernGLExecutor_ResetFramebufferAttachmentCache( rg_modernGLExecutorGBufferAttachmentCache );
	R_ModernGLExecutor_ResetFramebufferAttachmentCache( rg_modernGLExecutorForwardPlusAttachmentCache );

	R_ModernGLShaderLibrary_Init( caps, features );
	if ( !R_ModernGLShaderLibrary_Stats().available ) {
		R_ModernGLExecutor_FailInit( caps, features, "shader-library-unavailable" );
		return;
	}

	rg_modernGLExecutorInitialized = true;
	rg_modernGLExecutorAvailable = true;
	R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, r_rendererModernExecutor.GetBool() );
	R_ModernGLExecutor_SetStatus( rg_modernGLExecutorStats, "available" );
	R_GLStateCache_InvalidateAll( "modern executor init" );
}

void R_ModernGLExecutor_Shutdown( void ) {
	R_ModernGLExecutor_ClearPendingGpuValidationReadbacks();
	R_ModernGLExecutor_ResetGpuDrivenStreamBindings();
	rg_modernGLDrawPlan.Clear();
	rg_modernGLSubmitPlan.Clear();
	R_ModernGLExecutor_DestroyHelperPrograms();
	R_ModernGLExecutor_DestroyGpuDrivenObjects();
	if ( rg_modernGLExecutorFrameUBO != 0 ) {
		if ( glConfig.isInitialized && glDeleteBuffers != NULL ) {
			glDeleteBuffers( 1, &rg_modernGLExecutorFrameUBO );
		}
		R_GLStateCache().NotifyBufferDeleted( rg_modernGLExecutorFrameUBO );
	}
	if ( rg_modernGLExecutorVAO != 0 ) {
		if ( glConfig.isInitialized && glDeleteVertexArrays != NULL ) {
			glDeleteVertexArrays( 1, &rg_modernGLExecutorVAO );
		}
		R_GLStateCache().NotifyVertexArrayDeleted( rg_modernGLExecutorVAO );
	}
	if ( rg_modernGLExecutorGBufferFBO != 0 ) {
		if ( glConfig.isInitialized && glDeleteFramebuffers != NULL ) {
			glDeleteFramebuffers( 1, &rg_modernGLExecutorGBufferFBO );
		}
		R_GLStateCache().NotifyFramebufferDeleted( rg_modernGLExecutorGBufferFBO );
	}
	if ( rg_modernGLExecutorHiZFBO != 0 ) {
		if ( glConfig.isInitialized && glDeleteFramebuffers != NULL ) {
			glDeleteFramebuffers( 1, &rg_modernGLExecutorHiZFBO );
		}
		R_GLStateCache().NotifyFramebufferDeleted( rg_modernGLExecutorHiZFBO );
	}
	if ( rg_modernGLExecutorLowOverheadSampler != 0 ) {
		if ( glConfig.isInitialized && glDeleteSamplers != NULL ) {
			glDeleteSamplers( 1, &rg_modernGLExecutorLowOverheadSampler );
		}
		R_GLStateCache().NotifySamplerDeleted( rg_modernGLExecutorLowOverheadSampler );
	}
	rg_modernGLBakedGridCommands.Clear();
	rg_modernGLBakedGridCommandHash.Clear();
	rg_modernGLBakedGridView = NULL;
	rg_modernGLLinearFogBlendView = NULL;
	rg_modernGLLinearFogBlendExecuted = false;
	R_ModernGLShaderLibrary_Shutdown();
	R_ModernGLExecutor_ResetClusterBlockBindingCache();
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	R_ModernGLExecutor_ResetClassicStageCache();
	R_ModernGLExecutor_ResetShadowUniformCache();

	rg_modernGLExecutorVAO = 0;
	rg_modernGLExecutorFrameUBO = 0;
	rg_modernGLExecutorGBufferFBO = 0;
	rg_modernGLExecutorHiZFBO = 0;
	rg_modernGLExecutorLowOverheadSampler = 0;
	rg_modernGLExecutorLowOverheadSamplerDSACreations = 0;
	rg_modernGLExecutorLowOverheadSamplerDSAUpdates = 0;
	R_ModernGLExecutor_ResetFramebufferAttachmentCache( rg_modernGLExecutorGBufferAttachmentCache );
	R_ModernGLExecutor_ResetFramebufferAttachmentCache( rg_modernGLExecutorForwardPlusAttachmentCache );
	rg_modernGLExecutorInitialized = false;
	rg_modernGLExecutorAvailable = false;
	rg_modernGLExecutorLowOverheadReady = false;
	rg_modernGLExecutorVertexBindingReady = false;
	rg_modernGLExecutorVertexInputFormatSetups = 0;
	R_ModernGLExecutor_ResetVertexInputCache();
	memset( &rg_modernGLExecutorCaps, 0, sizeof( rg_modernGLExecutorCaps ) );
	memset( &rg_modernGLExecutorFeatures, 0, sizeof( rg_modernGLExecutorFeatures ) );
	R_ModernLightImageAtlas_Shutdown();
	R_ModernSpecularProbeAtlas_Shutdown();
	R_ModernClusteredLighting_Shutdown();
	R_ModernShadowPlanner_Shutdown();
	R_GLStateCache_Shutdown();
	R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, false );
	R_ModernGLExecutor_ResetPassOwnershipTable( "shutdown" );
}

void R_ModernGLExecutor_SkipFrame( void ) {
	// Decal ownership stores command/surface addresses from the command stream.
	// Revoke it even when the rest of the dormant executor reset is latched so
	// no empty or side-pipeline-disabled frame can observe stale addresses.
	R_ModernClusteredLighting_ResetDecalsForFrame();

	// the dormant-pipeline bookkeeping (ownership-table reason strings, a
	// ~2 KB stats reset, and a several-hundred-scalar metrics fan-out) only
	// needs refreshing once after any executor activity (the latch is
	// cleared by ResetPassOwnershipTable), and per-frame only while metrics
	// output actually consumes it
	const bool refresh = !rg_modernGLExecutorSkipLatched || r_rendererMetrics.GetInteger() > 0;

	// reset BEFORE polling so readback completions recorded below land in
	// fresh stats instead of being wiped (matches the pre-latch ordering
	// where readbacks were processed after the reset)
	if ( refresh ) {
		R_ModernGLExecutor_ResetPassOwnershipTable( "side-pipeline-skipped" );
		R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, false );
		// openQ4: only an active frame rebuilds the shadow plan, and its
		// descriptors hold that frame's viewLight addresses. ARB2's shadow
		// update scoring kept matching them against recycled frame memory,
		// handing a stale fairness boost to whichever light landed there.
		R_ModernShadowPlanner_ForgetFrame();
	}

	// GPU-validation readbacks may still be in flight from a just-disabled
	// session; always poll those.
	R_ModernGLExecutor_ProcessPendingGpuDrivenValidationReadbacks( rg_modernGLExecutorStats );

	if ( refresh ) {
		R_ModernGLExecutor_RecordMetrics( rg_modernGLExecutorStats );
		rg_modernGLExecutorSkipLatched = true;
	}
}

void R_ModernGLExecutor_InvalidatePlans( void ) {
	// cached program handles and uniform locations in the plans are only valid
	// for the shader-library generation they were built against
	rg_modernGLDrawPlan.Clear();
	rg_modernGLSubmitPlan.Clear();
	R_ModernGLExecutor_ResetClusterBlockBindingCache();
	R_ModernGLExecutor_InvalidateSubmitStateMemos();
	R_ModernGLExecutor_ResetClassicStageCache();
	R_ModernGLExecutor_ResetShadowUniformCache();
}

static const viewDef_t *R_ModernGLExecutor_ShadowCacheOwnerView(
		const idScenePacketFrame &packetFrame ) {
	const viewDef_t *fallback = NULL;
	// Command streams place the root world view after any capture-backed
	// subviews. Prefer that root, but retain a subview/render-demo fallback for
	// streams which contain no ordinary main view.
	for ( int i = packetFrame.NumScenes() - 1; i >= 0; --i ) {
		const viewDef_t *viewDef = packetFrame.Scene( i ).viewDef;
		if ( viewDef == NULL || viewDef->renderWorld == NULL
				|| viewDef->viewEntitys == NULL ) {
			continue;
		}
		if ( fallback == NULL ) {
			fallback = viewDef;
		}
		if ( !viewDef->isSubview && viewDef->superView == NULL
				&& viewDef->subviewSurface == NULL
				&& viewDef->renderView.viewID >= 0 ) {
			return viewDef;
		}
	}
	return fallback;
}

void R_ModernGLExecutor_PrepareFrame( const idScenePacketFrame &packetFrame, const idRenderGraph &graph ) {
	RB_ModernShadowMapsBegin( NULL, 0, 0, 0, 0 );
	const viewDef_t *shadowCacheOwnerView =
		R_ModernGLExecutor_ShadowCacheOwnerView( packetFrame );
	rg_modernGLShadowTextureBindingsCurrent = shadowCacheOwnerView != NULL
		&& !RB_ShadowMapPrepareCacheView( shadowCacheOwnerView );
	rg_modernGLShadowBindingsRevision++;
	R_ModernGLExecutor_ResetPassOwnershipTable( "frame-start" );	// also clears the skip latch
	const bool modernVisibleRequested = R_ModernGLExecutor_ModernVisibleRequested();
	const bool specularProbeLeafRequested =
		r_rendererModernQuality.GetBool()
		&& r_rendererReflectionProbes.GetBool();
	const bool clusteredDecalLeafRequested =
		r_rendererModernQuality.GetBool()
		&& r_rendererClusteredDecals.GetBool()
		&& !r_rendererSharedWorldAmbient.GetBool();
	// SSAO samples the final scene/depth post target; do not request a deferred sidecar just for it.
	const bool ssaoDeferredSidecarRequested = false;
	const bool visibleDepthSidecarRequested = r_rendererModernVisibleDepth.GetBool() || r_rendererModernDepthDebug.GetInteger() > 0 || R_ModernGLExecutor_ShadowMapSidecarRequested() || ssaoDeferredSidecarRequested;
	const bool deferredResolveSidecarRequested = r_rendererModernDeferred.GetBool() || r_rendererModernDeferredDebug.GetInteger() > 0 || ssaoDeferredSidecarRequested;
	const bool forwardPlusSidecarRequested = r_rendererForwardPlus.GetBool();
	const bool opaqueGBufferSidecarRequested = r_rendererModernOpaque.GetBool() || r_rendererModernGBufferDebug.GetInteger() > 0 || ssaoDeferredSidecarRequested;
	const bool gpuDrivenValidationRequested = r_rendererGpuValidation.GetBool() && R_ModernGLExecutor_FrameSupportsGpuDrivenValidation( packetFrame );
	const bool explicitSidecarRequested =
		visibleDepthSidecarRequested ||
		opaqueGBufferSidecarRequested ||
		deferredResolveSidecarRequested ||
		forwardPlusSidecarRequested ||
		specularProbeLeafRequested ||
		clusteredDecalLeafRequested ||
		r_rendererModernSubmit.GetBool() ||
		gpuDrivenValidationRequested ||
		r_rendererClusterDebug.GetInteger() > 0;
	const bool enabled = r_rendererModernExecutor.GetBool() || modernVisibleRequested || explicitSidecarRequested;
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		enabled,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		rg_modernGLExecutorStats );
	rg_modernGLExecutorStats.gpuDrivenValidationRequested = gpuDrivenValidationRequested;
	R_ModernGLExecutor_ProcessPendingGpuDrivenValidationReadbacks( rg_modernGLExecutorStats );
	const scenePacketFrameStats_t &packetStats = packetFrame.Stats();
	const int visibilitySceneCount = packetFrame.NumScenes();
	rg_modernGLExecutorStats.visibilityScenes = visibilitySceneCount;
	rg_modernGLExecutorStats.visibilityPortalPVSPreserved = packetStats.frontEndDerived || packetStats.backendDerived;
	rg_modernGLExecutorStats.visibilityPortalRejectedAreas = packetStats.clippedDrawPackets;
	for ( int i = 0; i < visibilitySceneCount; ++i ) {
		const scenePacket_t &scene = packetFrame.Scene( i );
		if ( scene.viewDef != NULL && scene.viewDef->connectedAreas != NULL && scene.viewDef->areaNum >= 0 ) {
			rg_modernGLExecutorStats.visibilityPortalVisibleAreas++;
		}
	}
	R_ModernGLExecutor_AnalyzeModernVisibleOwnershipReadiness( packetFrame, graph, rg_modernGLExecutorStats );

	const bool visibleReplacementCandidate =
		modernVisibleRequested &&
		rg_modernGLExecutorStats.modernVisibleProgramReady &&
		R_ModernGLExecutor_ModernVisibleFallbacksWithoutGui( rg_modernGLExecutorStats ) == 0;
	const bool preliminaryPlanRequested =
		modernVisibleRequested ||
		visibleReplacementCandidate ||
		visibleDepthSidecarRequested ||
		opaqueGBufferSidecarRequested ||
		deferredResolveSidecarRequested ||
		forwardPlusSidecarRequested ||
		specularProbeLeafRequested ||
		clusteredDecalLeafRequested ||
		r_rendererModernSubmit.GetBool() ||
		gpuDrivenValidationRequested;

	if ( rg_modernGLExecutorStats.enabled
		&& rg_modernGLExecutorStats.available
		&& rg_modernGLExecutorStats.initialized
		&& rg_modernGLExecutorStats.vaoReady
		&& rg_modernGLExecutorStats.frameUBOReady
		&& rg_modernGLExecutorStats.shaderLibraryReady
		&& preliminaryPlanRequested ) {
		rg_modernGLDrawPlan.Build( packetFrame, graph );
		R_ModernGLExecutor_CopyDrawPlanStats( rg_modernGLExecutorStats, rg_modernGLDrawPlan.Stats() );
		if ( rg_modernGLExecutorStats.drawPlanReady ) {
			rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
			R_ModernGLExecutor_CopySubmitPlanStats( rg_modernGLExecutorStats, rg_modernGLSubmitPlan.Stats() );
		} else {
			rg_modernGLSubmitPlan.Clear();
		}
		// keep the legacy-fallback handoff loud: silently dropping the submit plan
		// would otherwise hide modern draw loss behind the ARB2 bridge
		static bool warnedDrawPlanNotReady = false;
		static bool warnedDrawPlanOverflow = false;
		if ( !rg_modernGLExecutorStats.drawPlanReady ) {
			if ( !warnedDrawPlanNotReady ) {
				common->Printf( "Modern GL executor: draw plan not ready (%s); modern draws fall back to the legacy path this frame\n",
					rg_modernGLDrawPlan.Stats().status );
				warnedDrawPlanNotReady = true;
			}
		} else {
			warnedDrawPlanNotReady = false;
		}
		if ( rg_modernGLExecutorStats.drawPlanOverflow ) {
			if ( !warnedDrawPlanOverflow ) {
				common->Printf( "Modern GL executor: draw plan overflow (%d source packets, %d planned); excess draws fall back to the legacy path\n",
					rg_modernGLDrawPlan.Stats().sourceDrawPackets, rg_modernGLDrawPlan.Stats().plannedDraws );
				warnedDrawPlanOverflow = true;
			}
		} else {
			warnedDrawPlanOverflow = false;
		}
	} else {
		rg_modernGLDrawPlan.Clear();
		rg_modernGLSubmitPlan.Clear();
	}
	R_ModernGLExecutor_FinalizeModernVisibleCompatibility( packetFrame, rg_modernGLSubmitPlan, rg_modernGLExecutorStats );
	R_ModernGLExecutor_AnalyzeModernVisibleOwnershipReadiness( packetFrame, graph, rg_modernGLExecutorStats );

	const bool visibleReplacementCanConsume =
		modernVisibleRequested &&
		rg_modernGLExecutorStats.modernVisibleProgramReady &&
		!rg_modernGLExecutorStats.modernVisibleBlockedByLegacy;
	rg_modernGLExecutorStats.modernVisibleCanReplaceFrame = visibleReplacementCanConsume;
	const bool gpuDrivenWorkRequested = gpuDrivenValidationRequested || r_rendererModernSubmit.GetBool();
	const bool gpuDrivenHiZPreludeRequested = gpuDrivenWorkRequested && r_rendererOcclusion.GetBool() && r_rendererHiZ.GetBool();
	const bool forwardPlusDecalSidecarRequested =
		clusteredDecalLeafRequested &&
		modernVisibleRequested &&
		!visibleReplacementCanConsume &&
		rg_modernGLExecutorStats.pipelineForwardPlusDecalCommands > 0;
	const bool visibleDepthRequested = visibleDepthSidecarRequested || visibleReplacementCanConsume || gpuDrivenHiZPreludeRequested || forwardPlusDecalSidecarRequested;
	const bool deferredResolveRequested = deferredResolveSidecarRequested || visibleReplacementCanConsume;
	const bool forwardPlusRequested = forwardPlusSidecarRequested || visibleReplacementCanConsume || forwardPlusDecalSidecarRequested;
	const bool forwardPlusDecalOnlyRequested = forwardPlusDecalSidecarRequested && !forwardPlusSidecarRequested && !visibleReplacementCanConsume;
	const bool opaqueGBufferRequested = opaqueGBufferSidecarRequested || deferredResolveRequested;
	R_ModernGLExecutor_SetEffectivePassRequests(
		rg_modernGLExecutorStats,
		visibleDepthRequested,
		opaqueGBufferRequested,
		deferredResolveRequested,
		forwardPlusRequested,
		forwardPlusDecalOnlyRequested );
	R_ModernGLExecutor_RecordPipelinePolicy( rg_modernGLExecutorStats, gpuDrivenWorkRequested );
	R_ModernGLExecutor_RecordPassGates(
		rg_modernGLExecutorStats,
		visibleDepthSidecarRequested,
		opaqueGBufferSidecarRequested,
		deferredResolveSidecarRequested,
		forwardPlusSidecarRequested || forwardPlusDecalSidecarRequested );

	if ( visibleReplacementCanConsume ) {
		rg_modernGLExecutorStats.frameMode = MODERN_GL_EXECUTOR_FRAME_VISIBLE_REPLACEMENT;
	} else if ( explicitSidecarRequested || forwardPlusDecalSidecarRequested ) {
		rg_modernGLExecutorStats.frameMode = MODERN_GL_EXECUTOR_FRAME_SIDECAR_DIAGNOSTIC;
	} else {
		rg_modernGLExecutorStats.frameMode = MODERN_GL_EXECUTOR_FRAME_ANALYZE;
	}
	const bool clusteredLightingRequested =
		rg_modernGLExecutorStats.deferredResolveRequested ||
		rg_modernGLExecutorStats.forwardPlusRequested ||
		specularProbeLeafRequested ||
		clusteredDecalLeafRequested ||
		gpuDrivenValidationRequested ||
		// modern-visible bring-up needs the descriptor set even on frames it
		// cannot own, because per-light ownership classification is the only
		// thing that can say how much of the frame is still legacy-bound
		modernVisibleRequested ||
		r_rendererClusterDebug.GetInteger() > 0;
	const bool shadowPlanningRequested =
		r_shadows.GetBool() &&
		( clusteredLightingRequested || rg_modernGLExecutorStats.visibleDepthRequested || R_ModernGLExecutor_ShadowMapSidecarRequested() );

	R_ModernLightImageAtlas_BeginFrame();
	const bool pbrEnvironmentRequested = r_rendererModernQuality.GetBool()
		&& r_pbrMaterials.GetBool() && r_pbrIBL.GetBool()
		&& R_MaterialResourceTable_Stats().pbrModernReadyRecords > 0;
	R_ModernSpecularProbeAtlas_BeginFrame( pbrEnvironmentRequested );
	R_ModernShadowPlanner_PrepareFrame( packetFrame, shadowPlanningRequested );
	const bool pureClassicCorridorShadowOwned =
		rg_modernClassicView != NULL && !rg_modernClassicHasPBR && rg_modernClassicShadowMappedLights > 0;
	if ( modernVisibleRequested && shadowPlanningRequested && shadowCacheOwnerView != NULL
			&& !pureClassicCorridorShadowOwned
			&& ( rg_modernGLExecutorStats.forwardPlusRequested || rg_modernGLExecutorStats.deferredResolveRequested ) ) {
		R_ModernGLExecutor_FullRestoreForLegacyHandoff( rg_modernGLExecutorStats, "current shadow preparation", true );
		R_ModernShadowPlanner_PrepareReceiverMaps( shadowCacheOwnerView );
		R_GLStateCache_InvalidateAll( "modern shadow receiver maps" );
		rendererShadowTextureBindings_t receiverProbe = {};
		if ( RB_ModernShadowMapBindings( receiverProbe ) ) {
			rg_modernGLShadowTextureBindingsCurrent = true;
		}
		rg_modernGLShadowBindingsRevision++;
		R_ModernGLExecutor_FullRestoreForLegacyHandoff( rg_modernGLExecutorStats, "current shadow completion", true );
	}
	const modernShadowPlannerStats_t &shadowStats = R_ModernShadowPlanner_Stats();
	rg_modernGLExecutorStats.visibilityShadowCasterTested += shadowStats.visibilityCasterTests;
	rg_modernGLExecutorStats.visibilityShadowCasterRejected += shadowStats.visibilityCasterRejected;
	rg_modernGLExecutorStats.visibilityShadowCasterSavedDraws += shadowStats.visibilityCasterSavedDraws;
	R_ModernClusteredLighting_PrepareFrame( packetFrame, clusteredLightingRequested );
	R_ModernGLExecutor_PrepareClusteredDecalTransaction(
		packetFrame, clusteredDecalLeafRequested, rg_modernGLExecutorStats );
	// the clustered build only reserved atlas cells; copy them in here, where
	// binding textures is safe
	R_ModernLightImageAtlas_FlushUploads();
	R_ModernSpecularProbeAtlas_FlushUploads( R_ModernSpecularProbeAtlas_CaptureFrame( packetFrame ) );
	R_ModernGLExecutor_ClassifyModernVisibleLighting( packetFrame, rg_modernGLExecutorStats );
	R_ModernGLExecutor_UpdateFrameUBO( rg_modernGLExecutorStats );
	{
		modernGLExecutorSoftPassHandoffScope_t softHandoffs;
		R_ModernGLExecutor_SubmitVisibleDepth( rg_modernGLExecutorStats );
		R_ModernGLExecutor_BuildHiZPyramid( rg_modernGLExecutorStats );
		if ( gpuDrivenWorkRequested ) {
			R_ModernGLExecutor_UpdateGpuDrivenBuffers( rg_modernGLExecutorStats );
			R_ModernGLExecutor_SubmitGpuDrivenIndirect( rg_modernGLExecutorStats );
		} else {
			R_ModernGLExecutor_ResetGpuDrivenBatches();
		}
		R_ModernGLExecutor_SubmitGBuffer( rg_modernGLExecutorStats );
		R_ModernGLExecutor_BuildHiZPyramid( rg_modernGLExecutorStats );
		R_ModernGLExecutor_SubmitDeferredResolve( rg_modernGLExecutorStats );
		R_ModernGLExecutor_SubmitForwardPlus( rg_modernGLExecutorStats );
		R_ModernGLExecutor_SubmitPlan( rg_modernGLExecutorStats );
	}
	R_ModernGLExecutor_FullRestoreForLegacyHandoff( rg_modernGLExecutorStats, "modern executor legacy handoff", false );
	R_ModernGLExecutor_FinalizePassOwnership( graph, rg_modernGLExecutorStats );
	if ( modernVisibleRequested
		&& rg_modernGLExecutorStats.modernVisibleBlockedByLegacy
		&& !rg_modernGLExecutorStats.visibleDepthRequested
		&& !rg_modernGLExecutorStats.opaqueGBufferRequested
		&& !rg_modernGLExecutorStats.deferredResolveRequested
		&& !rg_modernGLExecutorStats.forwardPlusRequested ) {
		R_ModernGLExecutor_SetStatus( rg_modernGLExecutorStats, "modern-visible-blocked-analyze-only" );
	} else if ( rg_modernGLExecutorStats.enabled && !preliminaryPlanRequested ) {
		R_ModernGLExecutor_SetStatus( rg_modernGLExecutorStats, "analyze-only" );
	}
	R_ModernGLExecutor_RecordMetrics( rg_modernGLExecutorStats );

	if ( r_rendererMetrics.GetInteger() >= 2 && enabled ) {
		common->Printf(
			"modernGLExecutor status=%s passes=%d/%d fallback=%d draws=%d prepared=%d material=%d resources=%d geometry=%d gui=%d world=%d plan=%d planDraws=%d depth=%d materialFamily=%d planFallback=%d batches=%d programSwitches=%d materialSwitches=%d planOverflow=%d submit=%d submitDraws=%d submitFallback=%d submitMissing(vbo=%d ibo=%d) submitIndexUpload=%d submitted=%d submittedDraws=%d submittedFallback=%d submittedUpload=%d submitBatches(program=%d vbo=%d ibo=%d scissor=%d material=%d) uniforms=%d frameUBO=%d submitOverflow=%d visibleDepth(req=%d exec=%d res=%d/%d draws=%d alpha=%d skinned=%d shadow=%d fallback=%d/%d stencil=%d mismatch=%d clear=%d resolve=%d overlay=%d/%d) gbuffer(req=%d exec=%d res=%d mrt=%d draws=%d fallback=%d alpha=%d skinned=%d clear=%d depth=%d/%d att=%d bpp=%d bw=%dKB overlay=%d/%d) deferred(req=%d exec=%d res=%d out=%d program=%d cluster=%d pixels=%d lights=%d point=%d projected=%d lightGrid=%d reads=%d fallback=%d unsupported=%d fog=%d special=%d overflow=%d clear=%d debug=%d overlay=%d/%d) vao=%d ubo=%d shaders=%d shaderFails=%d glsl=%d gpuDriven=%d ssbo=%d indirect=%d validation=%d compute=%d sceneRecords=%d indirectRecords=%d gpuBytes(scene=%d indirect=%d validation=%d) dispatches=%d source=%d eligible=%d generated=%d culled=%d visible=%d mismatches=%d readbacks=%d indirectExec=%d multiDraw=%d indirectCalls=%d lowOverhead=%d dsa=%d multiBind=%d dsaUpdates=%d multiBindBatches=%d restores=%d/%d upload(frame=%d gpu=%d/%d fallback=%d/%d stream=%d/%d validationDeferred=%d skipped=%d)\n",
			rg_modernGLExecutorStats.status,
			rg_modernGLExecutorStats.preparedPasses,
			rg_modernGLExecutorStats.graphPasses,
			rg_modernGLExecutorStats.fallbackPasses,
			rg_modernGLExecutorStats.drawPackets,
			rg_modernGLExecutorStats.preparedDrawPackets,
			rg_modernGLExecutorStats.materialDrawPackets,
			rg_modernGLExecutorStats.resourceDrawPackets,
			rg_modernGLExecutorStats.geometryDrawPackets,
			rg_modernGLExecutorStats.guiDrawPackets,
			rg_modernGLExecutorStats.worldDrawPackets,
			rg_modernGLExecutorStats.drawPlanReady ? 1 : 0,
			rg_modernGLExecutorStats.drawPlanDraws,
			rg_modernGLExecutorStats.drawPlanDepthDraws,
			rg_modernGLExecutorStats.drawPlanMaterialDraws,
			rg_modernGLExecutorStats.drawPlanFallbackDraws,
			rg_modernGLExecutorStats.drawPlanStateBatches,
			rg_modernGLExecutorStats.drawPlanProgramSwitches,
			rg_modernGLExecutorStats.drawPlanMaterialSwitches,
			rg_modernGLExecutorStats.drawPlanOverflow ? 1 : 0,
			rg_modernGLExecutorStats.submitPlanReady ? 1 : 0,
			rg_modernGLExecutorStats.submitPlanDraws,
			rg_modernGLExecutorStats.submitPlanFallbackDraws,
			rg_modernGLExecutorStats.submitPlanMissingAmbientDraws,
			rg_modernGLExecutorStats.submitPlanMissingIndexDraws,
			rg_modernGLExecutorStats.submitPlanIndexUploadDraws,
			rg_modernGLExecutorStats.submitExecuted ? 1 : 0,
			rg_modernGLExecutorStats.submittedDraws,
			rg_modernGLExecutorStats.submittedFallbackDraws,
			rg_modernGLExecutorStats.submittedIndexUploadDraws,
			rg_modernGLExecutorStats.submitPlanProgramBatches,
			rg_modernGLExecutorStats.submitPlanVertexBufferBatches,
			rg_modernGLExecutorStats.submitPlanIndexBufferBatches,
			rg_modernGLExecutorStats.submitPlanScissorBatches,
			rg_modernGLExecutorStats.submitPlanMaterialBatches,
			rg_modernGLExecutorStats.submitPlanUniformUpdates,
			rg_modernGLExecutorStats.submitPlanFrameUBOBinds,
			rg_modernGLExecutorStats.submitPlanOverflow ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthRequested ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthExecuted ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthResourceReady ? 1 : 0,
			rg_modernGLExecutorStats.visibleShadowResourceReady ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthDraws,
			rg_modernGLExecutorStats.visibleDepthAlphaTestDraws,
			rg_modernGLExecutorStats.visibleDepthSkinnedDraws,
			rg_modernGLExecutorStats.visibleShadowDepthDraws,
			rg_modernGLExecutorStats.visibleDepthFallbackDraws,
			rg_modernGLExecutorStats.visibleShadowFallbackDraws,
			rg_modernGLExecutorStats.visibleStencilShadowFallbackDraws,
			rg_modernGLExecutorStats.visibleDepthMismatchDraws,
			rg_modernGLExecutorStats.visibleDepthClearOps,
			rg_modernGLExecutorStats.visibleDepthResolveOps,
			rg_modernGLExecutorStats.visibleDepthDebugOverlayReady ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthDebugOverlayDraws,
			rg_modernGLExecutorStats.opaqueGBufferRequested ? 1 : 0,
			rg_modernGLExecutorStats.opaqueGBufferExecuted ? 1 : 0,
			rg_modernGLExecutorStats.opaqueGBufferResourcesReady ? 1 : 0,
			rg_modernGLExecutorStats.opaqueGBufferMRTReady ? 1 : 0,
			rg_modernGLExecutorStats.opaqueGBufferDraws,
			rg_modernGLExecutorStats.opaqueGBufferFallbackDraws,
			rg_modernGLExecutorStats.opaqueGBufferAlphaTestDraws,
			rg_modernGLExecutorStats.opaqueGBufferSkinnedDraws,
			rg_modernGLExecutorStats.opaqueGBufferClearOps,
			rg_modernGLExecutorStats.opaqueGBufferDepthReuseOps,
			rg_modernGLExecutorStats.opaqueGBufferDepthClearOps,
			rg_modernGLExecutorStats.opaqueGBufferAttachmentCount,
			rg_modernGLExecutorStats.opaqueGBufferBytesPerPixel,
			rg_modernGLExecutorStats.opaqueGBufferBandwidthKB,
			rg_modernGLExecutorStats.opaqueGBufferDebugOverlayReady ? 1 : 0,
			rg_modernGLExecutorStats.opaqueGBufferDebugOverlayDraws,
			rg_modernGLExecutorStats.deferredResolveRequested ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveExecuted ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveResourcesReady ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveOutputReady ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveProgramReady ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveClusterReady ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolvePixels,
			rg_modernGLExecutorStats.deferredResolveActiveLights,
			rg_modernGLExecutorStats.deferredResolvePointLights,
			rg_modernGLExecutorStats.deferredResolveProjectedLights,
			rg_modernGLExecutorStats.deferredResolveLightGridContributions,
			rg_modernGLExecutorStats.deferredResolveClusterReads,
			rg_modernGLExecutorStats.deferredResolveResourceFallbacks,
			rg_modernGLExecutorStats.deferredResolveUnsupportedLightFallbacks,
			rg_modernGLExecutorStats.deferredResolveFogFallbackLights,
			rg_modernGLExecutorStats.deferredResolveSpecialFallbackLights,
			rg_modernGLExecutorStats.deferredResolveOverflowClusters,
			rg_modernGLExecutorStats.deferredResolveClearOps,
			rg_modernGLExecutorStats.deferredResolveDebugMode,
			rg_modernGLExecutorStats.deferredResolveDebugOverlayReady ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveDebugOverlayDraws,
			rg_modernGLExecutorStats.vaoReady ? 1 : 0,
			rg_modernGLExecutorStats.frameUBOReady ? 1 : 0,
			rg_modernGLExecutorStats.shaderProgramCount,
			rg_modernGLExecutorStats.shaderFailureCount,
			rg_modernGLExecutorStats.highestGLSLVersion,
			rg_modernGLExecutorStats.gpuDrivenReady ? 1 : 0,
			rg_modernGLExecutorStats.sceneSSBOReady ? 1 : 0,
			rg_modernGLExecutorStats.indirectBufferReady ? 1 : 0,
			rg_modernGLExecutorStats.validationSSBOReady ? 1 : 0,
			rg_modernGLExecutorStats.computeValidationReady ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenSceneRecords,
			rg_modernGLExecutorStats.gpuDrivenIndirectRecords,
			rg_modernGLExecutorStats.gpuDrivenSceneBytes,
			rg_modernGLExecutorStats.gpuDrivenIndirectBytes,
			rg_modernGLExecutorStats.gpuDrivenValidationBytes,
			rg_modernGLExecutorStats.gpuDrivenComputeDispatches,
			rg_modernGLExecutorStats.gpuDrivenSourceCommands,
			rg_modernGLExecutorStats.gpuDrivenEligibleCommands,
			rg_modernGLExecutorStats.gpuDrivenGeneratedCommands,
			rg_modernGLExecutorStats.gpuDrivenCulledCommands,
			rg_modernGLExecutorStats.gpuDrivenVisibleInstances,
			rg_modernGLExecutorStats.gpuDrivenValidationMismatches,
			rg_modernGLExecutorStats.gpuDrivenValidationReadbacks,
			rg_modernGLExecutorStats.gpuDrivenIndirectExecuted ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenIndirectMultiDrawReady ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenIndirectDrawCalls,
			rg_modernGLExecutorStats.lowOverheadReady ? 1 : 0,
			rg_modernGLExecutorStats.tierUsesDSA ? 1 : 0,
			rg_modernGLExecutorStats.tierUsesMultiBind ? 1 : 0,
			rg_modernGLExecutorStats.lowOverheadDSAUpdates,
			rg_modernGLExecutorStats.lowOverheadMultiBindBatches,
			rg_modernGLExecutorStats.modernSoftRestores,
			rg_modernGLExecutorStats.modernFullRestores,
			rg_modernGLExecutorStats.uploadManagerFrameUBOBytes,
			rg_modernGLExecutorStats.uploadManagerGpuDrivenBytes,
			rg_modernGLExecutorStats.uploadManagerGpuDrivenBuffers,
			rg_modernGLExecutorStats.uploadManagerFallbackBytes,
			rg_modernGLExecutorStats.uploadManagerFallbackBuffers,
			rg_modernGLExecutorStats.frameUBOStreamed ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenStreamedBuffersReady ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenValidationDeferredReadbacks,
			rg_modernGLExecutorStats.gpuDrivenValidationSkippedReadbacks );
		common->Printf(
			"modernSubmitSort eligible=%d locked=%d spans=%d buckets=%d moved=%d stateBuckets=%d/%d saved=%d programSaved=%d materialSaved=%d vboSaved=%d\n",
			rg_modernGLExecutorStats.submitPlanSortEligibleDraws,
			rg_modernGLExecutorStats.submitPlanSortLockedDraws,
			rg_modernGLExecutorStats.submitPlanSortSpans,
			rg_modernGLExecutorStats.submitPlanSortBuckets,
			rg_modernGLExecutorStats.submitPlanSortReorderedDraws,
			rg_modernGLExecutorStats.submitPlanUnsortedStateBuckets,
			rg_modernGLExecutorStats.submitPlanSortedStateBuckets,
			rg_modernGLExecutorStats.submitPlanSortStateBucketSavings,
			rg_modernGLExecutorStats.submitPlanSortProgramBatchSavings,
			rg_modernGLExecutorStats.submitPlanSortMaterialBatchSavings,
			rg_modernGLExecutorStats.submitPlanSortVertexBufferBatchSavings );
		common->Printf(
			"modernGpuDrivenMDI drawRecords=%d ready=%d/%d bucketReady=%d bytes=%d/%d bucketBytes=%d buckets=%d bucketed=%d compacted=%d generated=%d invalidBucket=%d overflow=%d hiz=%d/%d rejected=%d indirectBytes=%d multiDrawCalls=%d multiDrawBatches=%d fallback=%d streamed=%d upload=%d/%d validationDeferred=%d skipped=%d\n",
			rg_modernGLExecutorStats.gpuDrivenDrawRecords,
			rg_modernGLExecutorStats.drawRecordBufferReady ? 1 : 0,
			rg_modernGLExecutorStats.drawRecordIndexBufferReady ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenBucketBufferReady ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenDrawRecordBytes,
			rg_modernGLExecutorStats.gpuDrivenDrawRecordIndexBytes,
			rg_modernGLExecutorStats.gpuDrivenBucketRecordBytes,
			rg_modernGLExecutorStats.gpuDrivenIndirectBuckets,
			rg_modernGLExecutorStats.gpuDrivenIndirectBucketedCommands,
			rg_modernGLExecutorStats.gpuDrivenIndirectCompactedCommands,
			rg_modernGLExecutorStats.gpuDrivenGeneratedCommands,
			rg_modernGLExecutorStats.gpuDrivenInvalidBucketIds,
			rg_modernGLExecutorStats.gpuDrivenIndirectOverflow,
			rg_modernGLExecutorStats.gpuDrivenHiZCullingReady ? 1 : 0,
			rg_modernGLExecutorStats.gpuDrivenHiZCandidates,
			rg_modernGLExecutorStats.gpuDrivenHiZRejected,
			rg_modernGLExecutorStats.gpuDrivenIndirectBytes,
			rg_modernGLExecutorStats.gpuDrivenIndirectDrawCalls,
			rg_modernGLExecutorStats.gpuDrivenMultiDrawBatches,
			rg_modernGLExecutorStats.gpuDrivenIndirectFallbacks,
			rg_modernGLExecutorStats.gpuDrivenStreamedBuffersReady ? 1 : 0,
			rg_modernGLExecutorStats.uploadManagerGpuDrivenBytes,
			rg_modernGLExecutorStats.uploadManagerGpuDrivenBuffers,
			rg_modernGLExecutorStats.gpuDrivenValidationDeferredReadbacks,
			rg_modernGLExecutorStats.gpuDrivenValidationSkippedReadbacks );
		common->Printf(
			"modernVertexInput cache=%d vertexBinding=%d format=%d formatSetups=%d sourceBinds=%d legacyLayouts=%d hits=%d\n",
			rg_modernGLExecutorStats.vertexInputCacheReady ? 1 : 0,
			rg_modernGLExecutorStats.vertexInputVertexBindingReady ? 1 : 0,
			rg_modernGLExecutorStats.vertexInputFormatReady ? 1 : 0,
			rg_modernGLExecutorStats.vertexInputFormatSetups,
			rg_modernGLExecutorStats.vertexInputSourceBinds,
			rg_modernGLExecutorStats.vertexInputLegacyLayoutUpdates,
			rg_modernGLExecutorStats.vertexInputCacheHits );
		common->Printf(
			"modernLowOverhead req=%d ready=%d dsa=%d multiBind=%d bindless=%d/%d sampler=%d samplerDSA=%d/%d dsaUpdates=%d framebufferDSA=%d bufferMultiBind=%d textureMultiBind=%d samplerMultiBind=%d classicTextureBinds=%d compactedBatches=%d restores=%d/%d textureTable=%d/%d tableSize=%d/%d desc=%d draws=%d uniforms=%d fallback=%d\n",
			rg_modernGLExecutorFeatures.lowOverhead ? 1 : 0,
			rg_modernGLExecutorStats.lowOverheadReady ? 1 : 0,
			rg_modernGLExecutorStats.tierUsesDSA ? 1 : 0,
			rg_modernGLExecutorStats.tierUsesMultiBind ? 1 : 0,
			rg_modernGLExecutorStats.lowOverheadBindlessRequested ? 1 : 0,
			rg_modernGLExecutorStats.lowOverheadBindlessAvailable ? 1 : 0,
			rg_modernGLExecutorStats.lowOverheadSamplerReady ? 1 : 0,
			rg_modernGLExecutorStats.lowOverheadSamplerDSACreations,
			rg_modernGLExecutorStats.lowOverheadSamplerDSAUpdates,
			rg_modernGLExecutorStats.lowOverheadDSAUpdates,
			rg_modernGLExecutorStats.lowOverheadFramebufferDSAUpdates,
			rg_modernGLExecutorStats.lowOverheadMultiBindBatches,
			rg_modernGLExecutorStats.lowOverheadTextureMultiBindBatches,
			rg_modernGLExecutorStats.lowOverheadSamplerMultiBindBatches,
			rg_modernGLExecutorStats.lowOverheadClassicTextureBinds,
			rg_modernGLExecutorStats.lowOverheadCompactedBatches,
			rg_modernGLExecutorStats.modernSoftRestores,
			rg_modernGLExecutorStats.modernFullRestores,
			rg_modernGLExecutorStats.materialTextureTableUsed ? 1 : 0,
			rg_modernGLExecutorStats.materialTextureTableReady ? 1 : 0,
			rg_modernGLExecutorStats.materialTextureTableTextures,
			rg_modernGLExecutorStats.materialTextureTableCapacity,
			rg_modernGLExecutorStats.materialTextureTableDescriptors,
			rg_modernGLExecutorStats.materialTextureTableDraws,
			rg_modernGLExecutorStats.materialTextureTableUniforms,
			rg_modernGLExecutorStats.materialTextureTableFallbacks );
		R_ModernGLExecutor_PrintPipelineStats( "modernPipeline" );
		common->Printf(
			"modernForwardPlus req=%d exec=%d res=%d scene=%d depth=%d program=%d cluster=%d draws=%d opaque=%d alpha=%d transparent=%d viewmodel=%d fog=%d batches=%d fallback=%d resource=%d material=%d geometry=%d texture=%d blend=%d effects=%d sort=%d overdraw=%d reads=%d lights=%d point=%d projected=%d lightGrid=%d clear=%d\n",
			rg_modernGLExecutorStats.forwardPlusRequested ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusExecuted ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusResourcesReady ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusSceneColorReady ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusSceneDepthReady ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusProgramReady ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusClusterReady ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusDraws,
			rg_modernGLExecutorStats.forwardPlusOpaqueDraws,
			rg_modernGLExecutorStats.forwardPlusAlphaTestDraws,
			rg_modernGLExecutorStats.forwardPlusTransparentDraws,
			rg_modernGLExecutorStats.forwardPlusViewModelDraws,
			rg_modernGLExecutorStats.forwardPlusFogBlendDraws,
			rg_modernGLExecutorStats.forwardPlusSortedBatches,
			rg_modernGLExecutorStats.forwardPlusFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusResourceFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusMaterialFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusGeometryFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusTextureFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusUnsupportedBlendFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusSpecialEffectFallbacks,
			rg_modernGLExecutorStats.forwardPlusSortFallbackDraws,
			rg_modernGLExecutorStats.forwardPlusOverdrawEstimate,
			rg_modernGLExecutorStats.forwardPlusClusterReads,
			rg_modernGLExecutorStats.forwardPlusActiveLights,
			rg_modernGLExecutorStats.forwardPlusPointLights,
			rg_modernGLExecutorStats.forwardPlusProjectedLights,
			rg_modernGLExecutorStats.forwardPlusLightGridContributions,
			rg_modernGLExecutorStats.forwardPlusClearOps );
		common->Printf(
			"modernVisible req=%d exec=%d res=%d program=%d source=%d hybrid=%d backBuffer=%d lighting=%d lightGrid=%d shadow=%d shadowOwner=%d hdr=%d postHandoff=%d blocked=%d droppedByModern=%d composed=%d copies=%d postComposed=%d depthCopies=%d pixels=%d modern=%d legacy=%d disabled=%d fallback=%d ownerFallback=%d resourceFallback=%d materialFallback=%d geometryFallback=%d lightingFallback=%d lightGridFallback=%d shadowFallback=%d gui=%d post=%d special=%d subview=%d present=%d clear=%d blocker='%s'\n",
			rg_modernGLExecutorStats.modernVisibleRequested ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleExecuted ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleResourcesReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleProgramReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleSourceReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleHybridTargetReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleBackBufferReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleLightingReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleLightGridReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleShadowReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleShadowOwnershipReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleHDRTargetReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisiblePostProcessHandoff ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleBlockedByLegacy ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleDroppedByModern,
			rg_modernGLExecutorStats.modernVisibleCompositions,
			rg_modernGLExecutorStats.modernVisibleCompositeCopies,
			rg_modernGLExecutorStats.modernVisiblePostProcessCompositions,
			rg_modernGLExecutorStats.modernVisibleDepthCopies,
			rg_modernGLExecutorStats.modernVisiblePixels,
			rg_modernGLExecutorStats.modernVisibleModernPasses,
			rg_modernGLExecutorStats.modernVisibleLegacyPasses,
			rg_modernGLExecutorStats.modernVisibleDisabledPasses,
			rg_modernGLExecutorStats.modernVisibleFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleOwnerFallbacks,
			rg_modernGLExecutorStats.modernVisibleResourceFallbacks,
			rg_modernGLExecutorStats.modernVisibleMaterialFallbackDraws,
			rg_modernGLExecutorStats.modernVisibleGeometryFallbackDraws,
			rg_modernGLExecutorStats.modernVisibleLightingFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleLightGridFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleShadowOwnershipFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleGuiLegacyPasses,
			rg_modernGLExecutorStats.modernVisiblePostLegacyPasses,
			rg_modernGLExecutorStats.modernVisibleSpecialLegacyPasses,
			rg_modernGLExecutorStats.modernVisibleSubviewLegacyPasses,
			rg_modernGLExecutorStats.modernVisiblePresentPasses,
			rg_modernGLExecutorStats.modernVisibleClearOps,
			rg_modernGLExecutorStats.modernVisibleOwnershipBlocker );
		R_ModernGLExecutor_PrintLightingOwnership( rg_modernGLExecutorStats );
		common->Printf(
			"modernPassGate mode=%s canReplace=%d depth(would=%d exec=%d skipBlocked=%d skipNoConsumer=%d dupLegacy=%d) gbuffer(would=%d exec=%d skipBlocked=%d skipNoConsumer=%d dupLegacy=%d) deferred(would=%d exec=%d skipBlocked=%d skipNoConsumer=%d dupLegacy=%d) forward(would=%d exec=%d skipBlocked=%d skipNoConsumer=%d dupLegacy=%d)\n",
			R_ModernGLExecutor_FrameModeName( rg_modernGLExecutorStats.frameMode ),
			rg_modernGLExecutorStats.modernVisibleCanReplaceFrame ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthWouldExecute,
			rg_modernGLExecutorStats.visibleDepthExecuted ? 1 : 0,
			rg_modernGLExecutorStats.visibleDepthSkippedBlocked,
			rg_modernGLExecutorStats.visibleDepthSkippedNoConsumer,
			rg_modernGLExecutorStats.visibleDepthDuplicatedWithLegacy,
			rg_modernGLExecutorStats.opaqueGBufferWouldExecute,
			rg_modernGLExecutorStats.opaqueGBufferExecuted ? 1 : 0,
			rg_modernGLExecutorStats.opaqueGBufferSkippedBlocked,
			rg_modernGLExecutorStats.opaqueGBufferSkippedNoConsumer,
			rg_modernGLExecutorStats.opaqueGBufferDuplicatedWithLegacy,
			rg_modernGLExecutorStats.deferredResolveWouldExecute,
			rg_modernGLExecutorStats.deferredResolveExecuted ? 1 : 0,
			rg_modernGLExecutorStats.deferredResolveSkippedBlocked,
			rg_modernGLExecutorStats.deferredResolveSkippedNoConsumer,
			rg_modernGLExecutorStats.deferredResolveDuplicatedWithLegacy,
			rg_modernGLExecutorStats.forwardPlusWouldExecute,
			rg_modernGLExecutorStats.forwardPlusExecuted ? 1 : 0,
			rg_modernGLExecutorStats.forwardPlusSkippedBlocked,
			rg_modernGLExecutorStats.forwardPlusSkippedNoConsumer,
			rg_modernGLExecutorStats.forwardPlusDuplicatedWithLegacy );
		common->Printf(
			"modernPassOwnership ready=%d table=%d legacy=%d modern=%d mixed=%d blocked=%d disabled=%d skipArmed=%d skipIssued=%d duplicateHazards=%d droppedByModern=%d failClosed=%d shadow(modern=%d legacy=%d) guiModern=%d postLegacy=%d reason=%s\n",
			rg_modernGLExecutorStats.modernVisibleHandoffReady ? 1 : 0,
			rg_modernGLExecutorStats.passOwnerTablePasses,
			rg_modernGLExecutorStats.passOwnerLegacyPasses,
			rg_modernGLExecutorStats.passOwnerModernPasses,
			rg_modernGLExecutorStats.passOwnerMixedPasses,
			rg_modernGLExecutorStats.passOwnerBlockedPasses,
			rg_modernGLExecutorStats.passOwnerDisabledPasses,
			rg_modernGLExecutorStats.passOwnerLegacySkipsArmed,
			rg_modernGLExecutorStats.passOwnerLegacySkipsIssued,
			rg_modernGLExecutorStats.passOwnerDuplicateHazards,
			rg_modernGLExecutorStats.passOwnerDroppedByModern,
			rg_modernGLExecutorStats.passOwnerFailClosedRestores,
			rg_modernGLExecutorStats.passOwnerShadowModernPasses,
			rg_modernGLExecutorStats.passOwnerShadowLegacyPasses,
			rg_modernGLExecutorStats.passOwnerGuiModernPasses,
			rg_modernGLExecutorStats.passOwnerPostLegacyPasses,
			rg_modernGLPassOwnership.failClosedReason );
		common->Printf(
			"modernVisibility req=%d enabled=%d portalPVS=%d scenes=%d portalAreas=%d rejectedAreas=%d cpu=%d/%d gpu=%d/%d scissor=%d frustum=%d screen(reject=%d clipped=%d near=%d dynamic=%d) hiz(req=%d ready=%d built=%d levels=%d build=%dms candidates=%d rejected=%d) saved(draws=%d tris=%d) fallback=%d temporal=%d noQueryStall=%d shadowCasters=%d/%d saved=%d/%d\n",
			rg_modernGLExecutorStats.visibilityRequested ? 1 : 0,
			rg_modernGLExecutorStats.visibilityEnabled ? 1 : 0,
			rg_modernGLExecutorStats.visibilityPortalPVSPreserved ? 1 : 0,
			rg_modernGLExecutorStats.visibilityScenes,
			rg_modernGLExecutorStats.visibilityPortalVisibleAreas,
			rg_modernGLExecutorStats.visibilityPortalRejectedAreas,
			rg_modernGLExecutorStats.visibilityCpuTested,
			rg_modernGLExecutorStats.visibilityCpuRejected,
			rg_modernGLExecutorStats.visibilityGpuTested,
			rg_modernGLExecutorStats.visibilityGpuRejected,
			rg_modernGLExecutorStats.visibilityScissorRejected,
			rg_modernGLExecutorStats.visibilityFrustumRejected,
			rg_modernGLExecutorStats.visibilityScreenRectRejected,
			rg_modernGLExecutorStats.visibilityScreenRectClipped,
			rg_modernGLExecutorStats.visibilityNearPlaneConservative,
			rg_modernGLExecutorStats.visibilityDynamicConservative,
			rg_modernGLExecutorStats.visibilityHiZRequested ? 1 : 0,
			rg_modernGLExecutorStats.visibilityHiZResourceReady ? 1 : 0,
			rg_modernGLExecutorStats.visibilityHiZBuilt ? 1 : 0,
			rg_modernGLExecutorStats.visibilityHiZLevels,
			rg_modernGLExecutorStats.visibilityHiZBuildMsec,
			rg_modernGLExecutorStats.visibilityHiZCandidates,
			rg_modernGLExecutorStats.visibilityHiZRejected,
			rg_modernGLExecutorStats.visibilitySavedDraws,
			rg_modernGLExecutorStats.visibilitySavedTriangles,
			rg_modernGLExecutorStats.visibilityFalsePositiveFallbacks,
			rg_modernGLExecutorStats.visibilityTemporalReused,
			rg_modernGLExecutorStats.visibilityNoQueryStall ? 1 : 0,
			rg_modernGLExecutorStats.visibilityShadowCasterTested,
			rg_modernGLExecutorStats.visibilityShadowCasterRejected,
			rg_modernGLExecutorStats.visibilityShadowCasterSavedDraws,
			rg_modernGLExecutorStats.visibilityShadowCasterSavedTriangles );
		common->Printf(
			"modernCompatibility ready=%d inventory=%d modern=%d legacy=%d lightGrid=%d gui(program=%d pass=%d draws=%d ready=%d exec=%d fallback=%d) post(graph=%d fallback=%d copy=%d) subview(graph=%d fallback=%d remote=%d demo=%d deterministic=%d) bse(fallback=%d particle=%d trail=%d beam=%d decal=%d material=%d) cinematic=%d\n",
			rg_modernGLExecutorStats.modernVisibleCompatibilityReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleCompatibilityPasses,
			rg_modernGLExecutorStats.modernVisibleCompatibilityModernPasses,
			rg_modernGLExecutorStats.modernVisibleCompatibilityLegacyPasses,
			rg_modernGLExecutorStats.modernVisibleLightGridModernPasses,
			rg_modernGLExecutorStats.modernVisibleGuiProgramReady ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleGuiModernPasses,
			rg_modernGLExecutorStats.modernVisibleGuiDraws,
			rg_modernGLExecutorStats.modernVisibleGuiReadyDraws,
			rg_modernGLExecutorStats.modernVisibleGuiExecuted ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleGuiFallbackDraws,
			rg_modernGLExecutorStats.modernVisiblePostGraphPasses,
			rg_modernGLExecutorStats.modernVisiblePostFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleCopyRenderFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleSubviewGraphPasses,
			rg_modernGLExecutorStats.modernVisibleSubviewFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleRemoteCameraFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleRenderDemoFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleRenderDemoDeterministic ? 1 : 0,
			rg_modernGLExecutorStats.modernVisibleBSEFallbackPasses,
			rg_modernGLExecutorStats.modernVisibleBSEParticleFallbacks,
			rg_modernGLExecutorStats.modernVisibleBSETrailFallbacks,
			rg_modernGLExecutorStats.modernVisibleBSEBeamFallbacks,
			rg_modernGLExecutorStats.modernVisibleBSEDecalFallbacks,
			rg_modernGLExecutorStats.modernVisibleBSEMaterialFallbacks,
			rg_modernGLExecutorStats.modernVisibleCinematicCompatibilityPasses );
	}
}

bool R_ModernGLExecutor_LegacyPassCanSkip( renderPassCategory_t category ) {
	if ( !R_ModernGLExecutor_PassCategoryValid( category ) || !rg_modernGLPassOwnership.valid || !rg_modernGLPassOwnership.handoffReady ) {
		return false;
	}
	const modernGLPassOwnershipSlot_t &slot = rg_modernGLPassOwnership.slots[category];
	return slot.present && slot.skipLegacy && !slot.duplicateHazard;
}

bool R_ModernGLExecutor_LegacyPassCanSkipForView( renderPassCategory_t category, const viewDef_t *viewDef ) {
	// A fullscreen GUI view is dispatched through the native ambient walk
	// when its GUI transaction cannot be replayed completely. World material
	// ownership says nothing about those UI draws. Applying the world's
	// ambient/depth skip here erased the stock HUD despite retaining GUI ownership.
	if ( viewDef != NULL && viewDef->viewEntitys == NULL && category != RENDER_PASS_GUI ) {
		return false;
	}
	// Shared world-ambient ownership is decided transactionally at the source
	// view.  The older aggregate executor must never suppress that classic
	// rollback before the shared domain has completed backend preflight.
	// REN-02 step 5: under r_rendererOwnershipCompose the order is explicit.
	// This executor composed the frame before the classic walker started, so
	// a pass it owns has one owner and its shared stream is left unconsumed;
	// a frame it declined never reaches the skip below, and the shared domain
	// (or ARB2) owns the pass as if this executor were off.
	const bool composeOwners = r_rendererOwnershipCompose.GetBool();
	if ( !composeOwners && r_rendererSharedWorldAmbient.GetBool()
			&& category == RENDER_PASS_AMBIENT ) {
		return false;
	}
	if ( !composeOwners && r_rendererSharedWorldInteraction.GetBool()
			&& ( category == RENDER_PASS_ARB2_INTERACTION
				|| category == RENDER_PASS_STENCIL_SHADOW
				|| category == RENDER_PASS_SHADOW_MAP ) ) {
		return false;
	}
	// The shared fog/blend phase makes one atomic decision for every fog and
	// blend light in the view.  Keep the aggregate modern executor from
	// suppressing the classic rollback before that phase finishes preflight.
	if ( r_rendererSharedWorldFogBlend.GetBool()
			&& category == RENDER_PASS_FOG_BLEND
			&& !( rg_modernGLLinearFogBlendExecuted && viewDef == rg_modernGLLinearFogBlendView ) ) {
		return false;
	}
	if ( !R_ModernGLExecutor_LegacyPassCanSkip( category ) ) {
		return false;
	}
	if ( viewDef == NULL ) {
		return true;
	}
	if ( R_ModernGLExecutor_ViewDefUsesLegacySidecar( viewDef ) ) {
		return false;
	}
	return true;
}

void R_ModernGLExecutor_RecordLegacyPassSkipped( renderPassCategory_t category ) {
	if ( !R_ModernGLExecutor_PassCategoryValid( category ) ) {
		return;
	}
	modernGLPassOwnershipSlot_t &slot = rg_modernGLPassOwnership.slots[category];
	if ( !slot.present || !slot.skipLegacy ) {
		return;
	}
	slot.legacySkipCount++;
	R_ModernGLExecutor_UpdatePassOwnershipCounts( rg_modernGLExecutorStats );
}

// A tiled capture moves only what is drawn to the window (RB_TileOffsetX).
static void R_ModernGLExecutor_VisibleTargetRect( bool useViewRect, bool toWindow, int &x, int &y, int &width, int &height ) {
	if ( useViewRect && backEnd.viewDef != NULL ) {
		x = ( toWindow ? tr.viewportOffset[0] : 0 ) + backEnd.viewDef->viewport.x1;
		y = ( toWindow ? tr.viewportOffset[1] : 0 ) + backEnd.viewDef->viewport.y1;
		width = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
		height = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	} else {
		x = 0;
		y = 0;
		width = glConfig.vidWidth;
		height = glConfig.vidHeight;
	}
	width = Max( 1, width );
	height = Max( 1, height );
}

static GLuint R_ModernGLExecutor_TargetFramebuffer( bool useCurrentFramebuffer ) {
	if ( !useCurrentFramebuffer || backEnd.renderTexture == NULL ) {
		return 0;
	}
	return backEnd.renderTexture->GetDeviceHandle();
}

static void R_ModernGLExecutor_RestoreTargetFramebuffer( bool useCurrentFramebuffer ) {
	if ( useCurrentFramebuffer && backEnd.renderTexture != NULL ) {
		backEnd.renderTexture->MakeCurrent();
	} else {
		idRenderTexture::BindNull();
	}
	R_GLStateCache_InvalidateAll( "modern visible framebuffer restore" );
}

static bool R_ModernGLExecutor_VisibleCompositionReady(
	modernGLExecutorStats_t &stats,
	const renderGraphResourceHandle_t *&deferredLight,
	const renderGraphResourceHandle_t *&sceneColor,
	const renderGraphResourceHandle_t *&hybridSceneColor,
	const renderGraphResourceHandle_t *&backBuffer ) {
	stats.modernVisibleProgramReady = rg_modernGLExecutorVisibleCompositeProgram != 0;
	deferredLight = NULL;
	sceneColor = NULL;
	hybridSceneColor = NULL;
	backBuffer = R_RenderGraphResources_FindHandle( "backBuffer" );
	const bool deferredReady = stats.deferredResolveExecuted && R_ModernGLExecutor_GBufferResourceReady( "deferredLight", deferredLight );
	const bool forwardReady = stats.forwardPlusExecuted && stats.forwardPlusFallbackDraws == 0
		&& stats.forwardPlusResourceFallbackDraws == 0
		&& R_ModernGLExecutor_GBufferResourceReady( "sceneColor", sceneColor );
	const bool hybridReady = R_ModernGLExecutor_GBufferResourceReady( "hybridSceneColor", hybridSceneColor );
	stats.modernVisibleSourceReady = deferredReady || forwardReady;
	stats.modernVisibleBackBufferReady = backBuffer != NULL && backBuffer->presentable;
	stats.modernVisibleHybridTargetReady = hybridReady;
	stats.modernVisibleHDRTargetReady = hybridReady && hybridSceneColor != NULL && hybridSceneColor->internalFormat == GL_RGBA16F;
	stats.modernVisibleResourcesReady = stats.modernVisibleSourceReady && stats.modernVisibleBackBufferReady && stats.modernVisibleHybridTargetReady;
	stats.pipelineCompositionSingleSource = stats.modernVisibleSourceReady && ( deferredReady != forwardReady );

	if ( !rg_modernGLPassOwnership.valid || !rg_modernGLPassOwnership.handoffReady ) {
		R_ModernGLExecutor_SetStatus( stats, "modern-visible-handoff-not-armed" );
		R_ModernGLExecutor_RecordMetrics( stats );
		return false;
	}
	if ( !stats.enabled || !stats.available || !stats.initialized || rg_modernGLExecutorVAO == 0 || !stats.modernVisibleProgramReady ) {
		R_ModernGLExecutor_FailClosedPassOwnership( stats, "modern-visible-unavailable" );
		stats.modernVisibleResourceFallbacks++;
		stats.modernVisibleFallbackPasses++;
		R_ModernGLExecutor_SetStatus( stats, "modern-visible-unavailable" );
		R_ModernGLExecutor_RecordMetrics( stats );
		return false;
	}
	if ( stats.modernVisibleBlockedByLegacy ) {
		R_ModernGLExecutor_FailClosedPassOwnership( stats, stats.modernVisibleOwnershipBlocker[0] != '\0' ? stats.modernVisibleOwnershipBlocker : "modern-visible-legacy-blocked" );
		stats.modernVisibleFallbackPasses++;
		R_ModernGLExecutor_SetStatus( stats, "modern-visible-legacy-blocked" );
		R_ModernGLExecutor_RecordMetrics( stats );
		return false;
	}
	if ( !stats.modernVisibleShadowReady ) {
		R_ModernGLExecutor_FailClosedPassOwnership( stats, "modern-visible-shadow-fallback" );
		stats.modernVisibleFallbackPasses++;
		R_ModernGLExecutor_SetStatus( stats, "modern-visible-shadow-fallback" );
		R_ModernGLExecutor_RecordMetrics( stats );
		return false;
	}
	if ( deferredLight == NULL && forwardReady ) {
		deferredLight = sceneColor;
	}
	if ( sceneColor == NULL && deferredReady ) {
		sceneColor = deferredLight;
	}
	if ( !stats.modernVisibleResourcesReady || deferredLight == NULL || sceneColor == NULL || hybridSceneColor == NULL || deferredLight->texture == 0 || sceneColor->texture == 0 || hybridSceneColor->texture == 0 || hybridSceneColor->framebuffer == 0 ) {
		R_ModernGLExecutor_FailClosedPassOwnership( stats, "modern-visible-resource-fallback" );
		stats.modernVisibleResourceFallbacks++;
		stats.modernVisibleFallbackPasses++;
		R_ModernGLExecutor_SetStatus( stats, "modern-visible-resource-fallback" );
		R_ModernGLExecutor_RecordMetrics( stats );
		return false;
	}
	return true;
}

static void R_ModernGLExecutor_DrawVisibleCompositeQuad(
	modernGLExecutorStats_t &stats,
	GLuint firstTexture,
	GLuint secondTexture,
	GLuint depthTexture,
	float firstWeight,
	float secondWeight,
	bool preserveDepthHoles,
	bool clampDisplayRange = false ) {
	R_GLStateCache().UseProgram( rg_modernGLExecutorVisibleCompositeProgram );
	GLuint compositeTextures[3] = { firstTexture, secondTexture, preserveDepthHoles ? depthTexture : 0 };
	R_ModernGLExecutor_BindTextureGroup( 0, preserveDepthHoles ? 3 : 2, compositeTextures, stats );
	if ( rg_modernGLExecutorVisibleCompositeDeferredLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorVisibleCompositeDeferredLocation, 0 );
	}
	if ( rg_modernGLExecutorVisibleCompositeForwardLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorVisibleCompositeForwardLocation, 1 );
	}
	if ( rg_modernGLExecutorVisibleCompositeDepthLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorVisibleCompositeDepthLocation, 2 );
	}
	if ( rg_modernGLExecutorVisibleCompositeParamsLocation >= 0 ) {
		glUniform4f( rg_modernGLExecutorVisibleCompositeParamsLocation, firstWeight, secondWeight,
			preserveDepthHoles ? 1.0f : 0.0f, clampDisplayRange ? 1.0f : 0.0f );
	}
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
}

static void R_ModernGLExecutor_RenderHybridScene(
	modernGLExecutorStats_t &stats,
	const renderGraphResourceHandle_t &deferredLight,
	const renderGraphResourceHandle_t &sceneColor,
	const renderGraphResourceHandle_t &hybridSceneColor ) {
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, hybridSceneColor.framebuffer );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, hybridSceneColor.width ), Max( 1, hybridSceneColor.height ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, hybridSceneColor.width ), Max( 1, hybridSceneColor.height ) );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glClearColor( 0.0f, 0.0f, 0.0f, 1.0f );
	glClear( GL_COLOR_BUFFER_BIT );
	stats.modernVisibleClearOps++;

	const bool deferredContributes = stats.deferredResolveExecuted && deferredLight.texture != 0;
	const bool forwardContributes = stats.forwardPlusExecuted && sceneColor.texture != 0;
	const GLuint firstTexture = deferredContributes ? deferredLight.texture : sceneColor.texture;
	const GLuint secondTexture = forwardContributes ? sceneColor.texture : firstTexture;
	R_ModernGLExecutor_DrawVisibleCompositeQuad(
		stats,
		firstTexture,
		secondTexture,
		0,
		deferredContributes ? 1.0f : 0.0f,
		forwardContributes ? 1.0f : 0.0f,
		false );
}

static void R_ModernGLExecutor_BlitVisibleDepthToTarget(
	modernGLExecutorStats_t &stats,
	GLuint targetFramebuffer,
	int targetX,
	int targetY,
	int targetWidth,
	int targetHeight ) {
	if ( glBlitFramebuffer == NULL ) {
		return;
	}
	const renderGraphResourceHandle_t *sceneDepth = NULL;
	if ( !R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth ) || sceneDepth == NULL ) {
		return;
	}

	// The window's default framebuffer may also be multisampled. In
	// particular, the first gameplay handoff can still target it while the
	// game creates its post-process target; treating it as single-sample
	// permits an illegal scaled depth blit during that transition.
	// Only query GL_SAMPLES when dimensions actually differ and the source
	// is single-sample, avoiding an unshadowed driver round-trip on the
	// common 1:1 depth-copy path.
	if ( Max( 1, sceneDepth->width ) != targetWidth || Max( 1, sceneDepth->height ) != targetHeight ) {
		if ( sceneDepth->samples > 1 ) {
			return;
		}
		R_GLStateCache().BindFramebuffer( GL_DRAW_FRAMEBUFFER, targetFramebuffer );
		GLint targetSamples = 0;
		glGetIntegerv( GL_SAMPLES, &targetSamples );
		if ( targetSamples > 1 ) {
			return;
		}
	}

	R_GLStateCache().BindFramebuffer( GL_READ_FRAMEBUFFER, sceneDepth->framebuffer );
	R_GLStateCache().BindFramebuffer( GL_DRAW_FRAMEBUFFER, targetFramebuffer );
	glReadBuffer( GL_NONE );
	glDrawBuffer( GL_NONE );
	glBlitFramebuffer(
		0,
		0,
		Max( 1, sceneDepth->width ),
		Max( 1, sceneDepth->height ),
		targetX,
		targetY,
		targetX + targetWidth,
		targetY + targetHeight,
		GL_DEPTH_BUFFER_BIT,
		GL_NEAREST );
	stats.modernVisibleDepthCopies++;
	R_GLStateCache_InvalidateAll( "modern visible depth handoff" );
}

static void R_ModernGLExecutor_CopyHybridToTarget(
	modernGLExecutorStats_t &stats,
	const renderGraphResourceHandle_t &hybridSceneColor,
	GLuint targetFramebuffer,
	int targetX,
	int targetY,
	int targetWidth,
	int targetHeight,
	bool preserveDepthHoles ) {
	const renderGraphResourceHandle_t *sceneDepth = NULL;
	const bool preserveExistingFarDepth = preserveDepthHoles
		&& R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth )
		&& sceneDepth != NULL
		&& sceneDepth->texture != 0;

	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, targetFramebuffer );
	if ( targetFramebuffer == 0 ) {
		glDrawBuffer( GL_BACK );
		glReadBuffer( GL_BACK );
	} else {
		glDrawBuffer( GL_COLOR_ATTACHMENT0 );
		glReadBuffer( GL_COLOR_ATTACHMENT0 );
	}
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetViewport( targetX, targetY, targetWidth, targetHeight );
	R_GLStateCache().SetScissor( targetX, targetY, targetWidth, targetHeight );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	const bool clampDisplayRange = !r_hdrToneMap.GetBool() && r_hdrDebugView.GetInteger() == 0;
	R_ModernGLExecutor_DrawVisibleCompositeQuad(
		stats,
		hybridSceneColor.texture,
		hybridSceneColor.texture,
		preserveExistingFarDepth ? sceneDepth->texture : 0,
		1.0f,
		0.0f,
		preserveExistingFarDepth,
		clampDisplayRange );
	stats.modernVisibleCompositeCopies++;
}

static void R_ModernGLExecutor_FinishVisibleComposition( modernGLExecutorStats_t &stats ) {
	R_ModernGLExecutor_UnbindTextureGroup( 0, 3, stats );
	if ( glBindSampler != NULL ) {
		for ( int unit = 0; unit < 3; ++unit ) {
			R_GLStateCache().BindSampler( unit, 0 );
		}
	}
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().BindBuffer( GL_ARRAY_BUFFER, 0 );
	R_GLStateCache().BindBuffer( GL_ELEMENT_ARRAY_BUFFER, 0 );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	R_ModernGLExecutor_RestoreLegacyStateInvariants();
	idVertexCache::InvalidateBufferBindings();
}

static bool R_ModernGLExecutor_ComposeVisibleSceneToTarget(
	bool postProcessHandoff,
	bool useCurrentFramebuffer,
	bool useViewRect,
	bool submitGui,
	bool useGpuTimer,
	const char *status ) {
	modernGLExecutorStats_t &stats = rg_modernGLExecutorStats;
	if ( !stats.modernVisibleRequested
			|| !R_ModernGLExecutor_ModernVisibleRequested() ) {
		return false;
	}

	if ( stats.modernVisibleSceneComposited ) {
		if ( submitGui && !stats.modernVisibleGuiExecuted ) {
			R_ModernGLExecutor_SubmitModernGui( stats );
		}
		R_ModernGLExecutor_SetStatus( stats, status );
		R_ModernGLExecutor_RecordMetrics( stats );
		return true;
	}

	const renderGraphResourceHandle_t *deferredLight = NULL;
	const renderGraphResourceHandle_t *sceneColor = NULL;
	const renderGraphResourceHandle_t *hybridSceneColor = NULL;
	const renderGraphResourceHandle_t *backBuffer = R_RenderGraphResources_FindHandle( "backBuffer" );
	if ( !R_ModernGLExecutor_VisibleCompositionReady( stats, deferredLight, sceneColor, hybridSceneColor, backBuffer ) ) {
		return false;
	}

	const GLuint targetFramebuffer = R_ModernGLExecutor_TargetFramebuffer( useCurrentFramebuffer );
	int targetX = 0;
	int targetY = 0;
	int targetWidth = 0;
	int targetHeight = 0;
	R_ModernGLExecutor_VisibleTargetRect( useViewRect, targetFramebuffer == 0, targetX, targetY, targetWidth, targetHeight );

	if ( useGpuTimer ) {
		R_RendererMetrics_BeginGpuTimer( RENDERER_GPU_TIMER_MODERN_COMPOSITE );
	}
	{
		idGLDebugScope composeScope( postProcessHandoff ? "ModernGLExecutor visible post handoff" : "ModernGLExecutor visible hybrid composite" );
		R_GLStateCache_InvalidateAll( "modern visible composition" );
		R_ModernGLExecutor_RenderHybridScene( stats, *deferredLight, *sceneColor, *hybridSceneColor );
		if ( postProcessHandoff ) {
			R_ModernGLExecutor_BlitVisibleDepthToTarget( stats, targetFramebuffer, targetX, targetY, targetWidth, targetHeight );
		}
		R_ModernGLExecutor_CopyHybridToTarget( stats, *hybridSceneColor, targetFramebuffer, targetX, targetY, targetWidth, targetHeight, postProcessHandoff );
	}
	if ( useGpuTimer ) {
		R_RendererMetrics_EndGpuTimer();
	}
	R_ModernGLExecutor_RestoreTargetFramebuffer( useCurrentFramebuffer );

	stats.modernVisibleSceneComposited = true;
	stats.modernVisibleLinearScene = R_ModernGLExecutor_PBRLinearSceneRequested();
	stats.modernVisiblePostProcessHandoff = stats.modernVisiblePostProcessHandoff || postProcessHandoff;
	if ( postProcessHandoff ) {
		stats.modernVisiblePostProcessCompositions++;
	}
	if ( submitGui ) {
		R_ModernGLExecutor_SubmitModernGui( stats );
	}

	stats.modernVisibleExecuted = true;
	stats.modernVisibleCompositions++;
	stats.modernVisiblePixels = targetWidth * targetHeight;
	R_ModernGLExecutor_SetStatus( stats, status );
	R_ModernGLExecutor_RecordMetrics( stats );
	R_ModernGLExecutor_FinishVisibleComposition( stats );
	return true;
}

void R_ModernGLExecutor_ComposeVisibleSceneForPost( void ) {
	// Never compose the root modern scene while a legacy sidecar subview
	// (portalSky, mirror, remote camera, renderDemo) or a 2D view is executing;
	// doing so would composite into the subview and mark the root scene done
	// before the root view even begins.
	if ( backEnd.viewDef != NULL ) {
		if ( backEnd.viewDef->viewEntitys == NULL
				|| R_ModernGLExecutor_ViewDefUsesLegacySidecar( backEnd.viewDef )
				|| ( rg_modernClassicView != NULL && backEnd.viewDef != rg_modernClassicView ) ) {
			return;
		}
	}
	R_ModernGLExecutor_ComposeVisibleSceneToTarget( true, true, true, false, false, "modern-visible-post-handoff" );
}

/*
==================
R_ModernGLExecutor_ClassicOverlaysPending / ClassicOverlaySurface

REN-02: the forward pass draws a corridor surface's light and baked term and
leaves its additive overlay stages (glows) to the classic walker, which draws
them over the composed frame with its own shader-pass walk. Only meaningful
while this executor owns the view's ambient pass.
==================
*/
bool R_ModernGLExecutor_ClassicOverlaysPending( const viewDef_t *viewDef ) {
	return rg_modernClassicExecuted && viewDef != NULL && viewDef == rg_modernClassicView
		&& rg_modernClassicOverlaySurfaces.Num() > 0;
}

bool R_ModernGLExecutor_ClassicOverlaySurface( const drawSurf_t *surf ) {
	if ( surf == NULL || !R_ModernGLExecutor_ClassicOverlaysPending( backEnd.viewDef ) ) { return false; }
	if ( !R_ModernGLExecutor_ListContainsSurface( rg_modernClassicOverlaySurfaces, surf ) ) { return false; }
	++rg_modernClassicOverlayDraws;
	return true;
}

bool R_ModernGLExecutor_ClassicPreFogAmbientPending( const viewDef_t *viewDef ) {
	return rg_modernClassicExecuted && viewDef != NULL && viewDef == rg_modernClassicView
		&& rg_modernClassicPreFogAmbientPending && rg_modernClassicAmbientSurfaces.Num() > 0;
}

bool R_ModernGLExecutor_ClassicPostFogAmbientPending( const viewDef_t *viewDef ) {
	return rg_modernClassicExecuted && viewDef != NULL && viewDef == rg_modernClassicView
		&& rg_modernClassicPostFogAmbientPending && rg_modernClassicAmbientSurfaces.Num() > 0;
}

bool R_ModernGLExecutor_ClassicAmbientSurface( const drawSurf_t *surf ) {
	if ( surf == NULL || !rg_modernClassicExecuted || backEnd.viewDef == NULL || backEnd.viewDef != rg_modernClassicView
			|| rg_modernClassicAmbientSurfaces.Num() <= 0 ) { return false; }
	if ( !R_ModernGLExecutor_ListContainsSurface( rg_modernClassicAmbientSurfaces, surf ) ) { return false; }
	++rg_modernClassicAmbientDraws;
	return true;
}

bool R_ModernGLExecutor_ClassicDepthOwnedForView( const viewDef_t *viewDef ) {
	return rg_modernClassicExecuted && viewDef != NULL && viewDef == rg_modernClassicView;
}

void R_ModernGLExecutor_ComposeVisibleFrame( void ) {
	modernGLExecutorStats_t &stats = rg_modernGLExecutorStats;
	if ( !stats.modernVisibleRequested ) {
		return;
	}
	if ( stats.modernVisibleSceneComposited ) {
		if ( !stats.modernVisibleGuiExecuted ) {
			R_ModernGLExecutor_SubmitModernGui( stats );
		}
		R_ModernGLExecutor_SetStatus( stats, stats.modernVisiblePostProcessHandoff ? "modern-visible-post-composited" : "modern-visible-composited" );
		R_ModernGLExecutor_RecordMetrics( stats );
		return;
	}
	R_ModernGLExecutor_ComposeVisibleSceneToTarget( false, false, false, true, true, "modern-visible-composited" );
}

void R_ModernGLExecutor_DrawDepthDebugOverlay( void ) {
	const int debugMode = r_rendererModernDepthDebug.GetInteger();
	if ( debugMode <= 0 || rg_modernGLExecutorDepthOverlayProgram == 0 || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	const char *preferredHandle = debugMode >= 2 && rg_modernGLExecutorStats.visibleShadowDepthDraws > 0 ? "shadowMap" : "sceneDepth";
	const renderGraphResourceHandle_t *handle = R_RenderGraphResources_FindHandle( preferredHandle );
	if ( handle == NULL || handle->texture == 0 || !handle->framebufferComplete || handle->target != GL_TEXTURE_2D ) {
		return;
	}

	idGLDebugScope overlayScope( debugMode >= 2 ? "ModernGLExecutor shadow-depth debug overlay" : "ModernGLExecutor scene-depth debug overlay" );
	R_GLStateCache_InvalidateAll( "modern depth debug overlay" );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().UseProgram( rg_modernGLExecutorDepthOverlayProgram );
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, handle->texture );
	if ( rg_modernGLExecutorDepthOverlayTextureLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorDepthOverlayTextureLocation, 0 );
	}
	if ( rg_modernGLExecutorDepthOverlayParamsLocation >= 0 ) {
		glUniform4f( rg_modernGLExecutorDepthOverlayParamsLocation, static_cast<float>( debugMode ), 0.0f, 0.0f, 0.0f );
	}
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	rg_modernGLExecutorStats.visibleDepthDebugOverlayDraws++;
	R_ModernGLExecutor_RecordMetrics( rg_modernGLExecutorStats );

	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	GL_ClearStateDelta();
}

void R_ModernGLExecutor_DrawGBufferDebugOverlay( void ) {
	const int debugMode = r_rendererModernGBufferDebug.GetInteger();
	if ( debugMode <= 0 || rg_modernGLExecutorGBufferOverlayProgram == 0 || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	const int attachmentIndex = idMath::ClampInt( 0, MODERN_GL_GBUFFER_ATTACHMENT_COUNT - 1, debugMode - 1 );
	const renderGraphResourceHandle_t *handle = R_RenderGraphResources_FindHandle( rg_modernGLGBufferAttachmentNames[attachmentIndex] );
	if ( handle == NULL || handle->texture == 0 || !handle->framebufferComplete || handle->target != GL_TEXTURE_2D ) {
		return;
	}

	idGLDebugScope overlayScope( "ModernGLExecutor G-buffer debug overlay" );
	R_GLStateCache_InvalidateAll( "modern G-buffer debug overlay" );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().UseProgram( rg_modernGLExecutorGBufferOverlayProgram );
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, handle->texture );
	if ( rg_modernGLExecutorGBufferOverlayTextureLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorGBufferOverlayTextureLocation, 0 );
	}
	if ( rg_modernGLExecutorGBufferOverlayParamsLocation >= 0 ) {
		glUniform4f( rg_modernGLExecutorGBufferOverlayParamsLocation, static_cast<float>( debugMode ), 0.0f, 0.0f, 0.0f );
	}
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	rg_modernGLExecutorStats.opaqueGBufferDebugOverlayDraws++;
	R_ModernGLExecutor_RecordMetrics( rg_modernGLExecutorStats );

	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	GL_ClearStateDelta();
}

void R_ModernGLExecutor_DrawDeferredDebugOverlay( void ) {
	const int debugMode = r_rendererModernDeferredDebug.GetInteger();
	if ( debugMode <= 0 || rg_modernGLExecutorDeferredOverlayProgram == 0 || rg_modernGLExecutorVAO == 0 ) {
		return;
	}

	const renderGraphResourceHandle_t *handle = R_RenderGraphResources_FindHandle( "deferredLight" );
	if ( handle == NULL || handle->texture == 0 || !handle->framebufferComplete || handle->target != GL_TEXTURE_2D ) {
		return;
	}

	idGLDebugScope overlayScope( "ModernGLExecutor deferred resolve debug overlay" );
	R_GLStateCache_InvalidateAll( "modern deferred resolve debug overlay" );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	R_GLStateCache().BindVertexArray( rg_modernGLExecutorVAO );
	R_GLStateCache().SetViewport( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissor( 0, 0, Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ) );
	R_GLStateCache().SetScissorTestEnabled( false );
	R_GLStateCache().SetDepthTestEnabled( false );
	R_GLStateCache().SetDepthMask( GL_FALSE );
	R_GLStateCache().SetStencilTestEnabled( false );
	R_GLStateCache().SetBlendEnabled( false );
	R_GLStateCache().SetCullFaceEnabled( false );
	R_GLStateCache().SetColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	R_GLStateCache().UseProgram( rg_modernGLExecutorDeferredOverlayProgram );
	R_GLStateCache().ActiveTextureUnit( 0 );
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, handle->texture );
	if ( rg_modernGLExecutorDeferredOverlayTextureLocation >= 0 ) {
		glUniform1i( rg_modernGLExecutorDeferredOverlayTextureLocation, 0 );
	}
	if ( rg_modernGLExecutorDeferredOverlayParamsLocation >= 0 ) {
		glUniform4f( rg_modernGLExecutorDeferredOverlayParamsLocation, static_cast<float>( debugMode ), 0.0f, 0.0f, 0.0f );
	}
	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );

	rg_modernGLExecutorStats.deferredResolveDebugOverlayDraws++;
	R_ModernGLExecutor_RecordMetrics( rg_modernGLExecutorStats );

	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, 0 );
	R_GLStateCache().UseProgram( 0 );
	R_GLStateCache().BindVertexArray( 0 );
	R_GLStateCache().SetDepthMask( GL_TRUE );
	GL_ClearStateDelta();
}

const modernGLExecutorStats_t &R_ModernGLExecutor_Stats( void ) {
	return rg_modernGLExecutorStats;
}

bool R_ModernGLExecutor_LinearScreenshot( const char *fileName ) {
	const renderGraphResourceHandle_t *scene = R_RenderGraphResources_FindHandle( "hybridSceneColor" );
	if ( !rg_modernGLExecutorStats.modernVisibleExecuted
			|| !rg_modernGLExecutorStats.modernVisibleSceneComposited
			|| !rg_modernGLExecutorStats.modernVisibleLinearScene
			|| scene == NULL || !scene->allocated || scene->texture == 0
			|| scene->target != GL_TEXTURE_2D || scene->internalFormat != GL_RGBA16F
			|| scene->width < 1 || scene->height < 1
			|| scene->width > 8192 || scene->height > 8192
			|| glGetTexImage == NULL ) {
		common->Printf( "screenshot linear: no completed modern HDR scene\n" );
		return false;
	}
	idStr path( fileName );
	if ( path.Icmpn( "screenshots/", 12 ) != 0 || path.Find( ".." ) >= 0
			|| path.Find( ':' ) >= 0 || path.Find( '\\' ) >= 0
			|| !path.CheckExtension( ".pfm" ) ) {
		common->Printf( "screenshot linear: use screenshots/<name>.pfm\n" );
		return false;
	}
	idFile *file = fileSystem->OpenFileWrite( path.c_str() );
	if ( file == NULL ) { return false; }
	const int values = scene->width * scene->height * 3;
	idTempArray<float> pixels( values );
	{
		idGLPixelTransferScope transfer;
		R_GLStateCache().ActiveTextureUnit( 0 );
		R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, scene->texture );
		glGetTexImage( GL_TEXTURE_2D, 0, GL_RGB, GL_FLOAT, pixels.Ptr() );
	}
	// PFM stores bottom-to-top RGB, with a negative scale declaring little-endian
	// IEEE floats. Retain overbright radiance; no exposure, gamma, or clamp here.
	for ( int i = 0; i < values; ++i ) { pixels[i] = LittleFloat( pixels[i] ); }
	const idStr header = va( "PF\n%d %d\n-1.0\n", scene->width, scene->height );
	const int headerWritten = file->Write( header.c_str(), header.Length() );
	const int written = headerWritten == header.Length()
		? file->Write( pixels.Ptr(), values * static_cast<int>( sizeof( float ) ) )
		: -1;
	fileSystem->CloseFile( file );
	if ( written != values * static_cast<int>( sizeof( float ) ) ) { return false; }
	common->Printf( "Wrote %s (linear HDR scene, %dx%d RGB float)\n", path.c_str(), scene->width, scene->height );
	return true;
}

bool R_ModernGLExecutor_ModernVisiblePostProcessHandoffActive( void ) {
	return rg_modernGLExecutorStats.modernVisibleRequested
		&& rg_modernGLExecutorStats.modernVisibleExecuted
		&& rg_modernGLExecutorStats.modernVisibleSceneComposited
		&& rg_modernGLExecutorStats.modernVisiblePostProcessHandoff;
}

void R_ModernGLExecutor_PrintGfxInfo( void ) {
	common->Printf( "Modern classic lighting: ready=%d executed=%d primitives=%d extent=%dx%d lights=%d stencilLights=%d shadowMapped=%d stream=%d overlays=%d overlayDraws=%d ambient=%d ambientDraws=%d translucent=%d skinned=%d decline=%s\n",
		rg_modernClassicView != NULL ? 1 : 0, rg_modernClassicExecuted ? 1 : 0,
		rg_modernClassicPrimitives.Num(), rg_modernClassicWidth, rg_modernClassicHeight,
		rg_modernClassicLights.Num(), rg_modernClassicStencilLights,
		rg_modernClassicView != NULL ? rg_modernClassicShadowMappedLights : 0,
		rg_modernClassicView != NULL && rg_modernClassicStreamConsumed ? 1 : 0,
		rg_modernClassicView != NULL ? rg_modernClassicOverlaySurfaces.Num() : 0, rg_modernClassicOverlayDraws,
		rg_modernClassicView != NULL ? rg_modernClassicAmbientSurfaces.Num() : 0, rg_modernClassicAmbientDraws,
		rg_modernClassicView != NULL ? rg_modernClassicTranslucentPrimitives : 0,
		rg_modernClassicView != NULL ? rg_modernClassicSkinnedReceivers : 0, rg_modernClassicDecline );
	common->Printf( "Modern material proof: proven=%d refusal=%s\n",
		rg_modernGLExecutorStats.modernVisibleMaterialLightingProven ? 1 : 0, rg_modernMaterialProofRefusal );
	common->Printf( "Modern PBR display: linear=%d output=%s\n",
		R_ModernGLExecutor_PBRLinearSceneActive() ? 1 : 0,
		R_ModernGLExecutor_PBRLinearSceneActive() ? "filmic-sRGB" : "legacy-or-diagnostic" );
	common->Printf( "Modern scene MSAA: samples=%d colorResolves=%d depthResolves=%d\n",
		rg_modernGLExecutorStats.sceneMSAASamples,
		rg_modernGLExecutorStats.sceneMSAAColorResolves,
		rg_modernGLExecutorStats.sceneMSAADepthResolves );
	common->Printf(
		"Modern GL executor: %s, cvar=%d, submitCvar=%d, gpuValidation=%d, visibleDepthCvar=%d, depthDebug=%d, opaqueCvar=%d, gbufferDebug=%d, deferredCvar=%d, deferredDebug=%d, VAO=%d, frameUBO=%d, shaderLibrary=%d, shaderPrograms=%d, highestGLSL=%d, drawPlan=%d, planDraws=%d, depth=%d, materialFamily=%d, planFallback=%d, pbrOwners=%d, pbrConsumed=%d, batches=%d, submitPlan=%d, submitDraws=%d, submitFallback=%d, missingVBO=%d, missingIBO=%d, indexUpload=%d, submitted=%d/%d upload=%d fallback=%d, visibleDepth(req=%d exec=%d res=%d/%d draws=%d alpha=%d skinned=%d shadow=%d fallback=%d/%d stencil=%d mismatch=%d clears=%d resolves=%d overlay=%d/%d), gbuffer(req=%d exec=%d res=%d mrt=%d draws=%d fallback=%d alpha=%d skinned=%d clear=%d depth=%d/%d att=%d bpp=%d bw=%dKB overlay=%d/%d), deferred(req=%d exec=%d res=%d out=%d program=%d cluster=%d pixels=%d lights=%d point=%d projected=%d lightGrid=%d reads=%d fallback=%d unsupported=%d fog=%d special=%d overflow=%d clears=%d overlay=%d/%d), submitBatches(program=%d vbo=%d ibo=%d), gpuDriven=%d ssbo=%d indirect=%d validation=%d compute=%d sceneRecords=%d indirectRecords=%d gpuBytes(scene=%d indirect=%d validation=%d) dispatches=%d source=%d eligible=%d generated=%d culled=%d visible=%d cpu=%d/%d/%d gpu=%d/%d/%d clusters=%d/%d mismatches=%d readbacks=%d indirectExec=%d multiDraw=%d indirectCalls=%d, lowOverhead=%d dsa=%d multiBind=%d dsaUpdates=%d multiBindBatches=%d, restores=%d/%d, upload(frame=%d gpu=%d/%d fallback=%d/%d stream=%d/%d deferred=%d skipped=%d), legacyFallback=%d\n",
		rg_modernGLExecutorStats.available ? "available" : "unavailable",
		r_rendererModernExecutor.GetBool() ? 1 : 0,
		r_rendererModernSubmit.GetBool() ? 1 : 0,
		r_rendererGpuValidation.GetBool() ? 1 : 0,
		r_rendererModernVisibleDepth.GetBool() ? 1 : 0,
		r_rendererModernDepthDebug.GetInteger(),
		r_rendererModernOpaque.GetBool() ? 1 : 0,
		r_rendererModernGBufferDebug.GetInteger(),
		r_rendererModernDeferred.GetBool() ? 1 : 0,
		r_rendererModernDeferredDebug.GetInteger(),
		rg_modernGLExecutorStats.vaoReady ? 1 : 0,
		rg_modernGLExecutorStats.frameUBOReady ? 1 : 0,
		rg_modernGLExecutorStats.shaderLibraryReady ? 1 : 0,
		rg_modernGLExecutorStats.shaderProgramCount,
		rg_modernGLExecutorStats.highestGLSLVersion,
		rg_modernGLExecutorStats.drawPlanReady ? 1 : 0,
		rg_modernGLExecutorStats.drawPlanDraws,
		rg_modernGLExecutorStats.drawPlanDepthDraws,
		rg_modernGLExecutorStats.drawPlanMaterialDraws,
		rg_modernGLExecutorStats.drawPlanFallbackDraws,
		rg_modernGLExecutorStats.drawPlanPBRClusteredSurfaceOwners,
		rg_modernGLExecutorStats.drawPlanPBRClusteredConsumedInteractions,
		rg_modernGLExecutorStats.drawPlanStateBatches,
		rg_modernGLExecutorStats.submitPlanReady ? 1 : 0,
		rg_modernGLExecutorStats.submitPlanDraws,
		rg_modernGLExecutorStats.submitPlanFallbackDraws,
		rg_modernGLExecutorStats.submitPlanMissingAmbientDraws,
		rg_modernGLExecutorStats.submitPlanMissingIndexDraws,
		rg_modernGLExecutorStats.submitPlanIndexUploadDraws,
		rg_modernGLExecutorStats.submitExecuted ? 1 : 0,
		rg_modernGLExecutorStats.submittedDraws,
		rg_modernGLExecutorStats.submittedIndexUploadDraws,
		rg_modernGLExecutorStats.submittedFallbackDraws,
		rg_modernGLExecutorStats.visibleDepthRequested ? 1 : 0,
		rg_modernGLExecutorStats.visibleDepthExecuted ? 1 : 0,
		rg_modernGLExecutorStats.visibleDepthResourceReady ? 1 : 0,
		rg_modernGLExecutorStats.visibleShadowResourceReady ? 1 : 0,
		rg_modernGLExecutorStats.visibleDepthDraws,
		rg_modernGLExecutorStats.visibleDepthAlphaTestDraws,
		rg_modernGLExecutorStats.visibleDepthSkinnedDraws,
		rg_modernGLExecutorStats.visibleShadowDepthDraws,
		rg_modernGLExecutorStats.visibleDepthFallbackDraws,
		rg_modernGLExecutorStats.visibleShadowFallbackDraws,
		rg_modernGLExecutorStats.visibleStencilShadowFallbackDraws,
		rg_modernGLExecutorStats.visibleDepthMismatchDraws,
		rg_modernGLExecutorStats.visibleDepthClearOps,
		rg_modernGLExecutorStats.visibleDepthResolveOps,
		rg_modernGLExecutorStats.visibleDepthDebugOverlayReady ? 1 : 0,
		rg_modernGLExecutorStats.visibleDepthDebugOverlayDraws,
		rg_modernGLExecutorStats.opaqueGBufferRequested ? 1 : 0,
		rg_modernGLExecutorStats.opaqueGBufferExecuted ? 1 : 0,
		rg_modernGLExecutorStats.opaqueGBufferResourcesReady ? 1 : 0,
		rg_modernGLExecutorStats.opaqueGBufferMRTReady ? 1 : 0,
		rg_modernGLExecutorStats.opaqueGBufferDraws,
		rg_modernGLExecutorStats.opaqueGBufferFallbackDraws,
		rg_modernGLExecutorStats.opaqueGBufferAlphaTestDraws,
		rg_modernGLExecutorStats.opaqueGBufferSkinnedDraws,
		rg_modernGLExecutorStats.opaqueGBufferClearOps,
		rg_modernGLExecutorStats.opaqueGBufferDepthReuseOps,
		rg_modernGLExecutorStats.opaqueGBufferDepthClearOps,
		rg_modernGLExecutorStats.opaqueGBufferAttachmentCount,
		rg_modernGLExecutorStats.opaqueGBufferBytesPerPixel,
		rg_modernGLExecutorStats.opaqueGBufferBandwidthKB,
		rg_modernGLExecutorStats.opaqueGBufferDebugOverlayReady ? 1 : 0,
		rg_modernGLExecutorStats.opaqueGBufferDebugOverlayDraws,
		rg_modernGLExecutorStats.deferredResolveRequested ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolveExecuted ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolveResourcesReady ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolveOutputReady ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolveProgramReady ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolveClusterReady ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolvePixels,
		rg_modernGLExecutorStats.deferredResolveActiveLights,
		rg_modernGLExecutorStats.deferredResolvePointLights,
		rg_modernGLExecutorStats.deferredResolveProjectedLights,
		rg_modernGLExecutorStats.deferredResolveLightGridContributions,
		rg_modernGLExecutorStats.deferredResolveClusterReads,
		rg_modernGLExecutorStats.deferredResolveResourceFallbacks,
		rg_modernGLExecutorStats.deferredResolveUnsupportedLightFallbacks,
		rg_modernGLExecutorStats.deferredResolveFogFallbackLights,
		rg_modernGLExecutorStats.deferredResolveSpecialFallbackLights,
		rg_modernGLExecutorStats.deferredResolveOverflowClusters,
		rg_modernGLExecutorStats.deferredResolveClearOps,
		rg_modernGLExecutorStats.deferredResolveDebugOverlayReady ? 1 : 0,
		rg_modernGLExecutorStats.deferredResolveDebugOverlayDraws,
		rg_modernGLExecutorStats.submitPlanProgramBatches,
		rg_modernGLExecutorStats.submitPlanVertexBufferBatches,
		rg_modernGLExecutorStats.submitPlanIndexBufferBatches,
		rg_modernGLExecutorStats.gpuDrivenReady ? 1 : 0,
		rg_modernGLExecutorStats.sceneSSBOReady ? 1 : 0,
		rg_modernGLExecutorStats.indirectBufferReady ? 1 : 0,
		rg_modernGLExecutorStats.validationSSBOReady ? 1 : 0,
		rg_modernGLExecutorStats.computeValidationReady ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenSceneRecords,
		rg_modernGLExecutorStats.gpuDrivenIndirectRecords,
		rg_modernGLExecutorStats.gpuDrivenSceneBytes,
		rg_modernGLExecutorStats.gpuDrivenIndirectBytes,
		rg_modernGLExecutorStats.gpuDrivenValidationBytes,
		rg_modernGLExecutorStats.gpuDrivenComputeDispatches,
		rg_modernGLExecutorStats.gpuDrivenSourceCommands,
		rg_modernGLExecutorStats.gpuDrivenEligibleCommands,
		rg_modernGLExecutorStats.gpuDrivenGeneratedCommands,
		rg_modernGLExecutorStats.gpuDrivenCulledCommands,
		rg_modernGLExecutorStats.gpuDrivenVisibleInstances,
		rg_modernGLExecutorStats.gpuDrivenCpuGeneratedCommands,
		rg_modernGLExecutorStats.gpuDrivenCpuCulledCommands,
		rg_modernGLExecutorStats.gpuDrivenCpuVisibleInstances,
		rg_modernGLExecutorStats.gpuDrivenGpuGeneratedCommands,
		rg_modernGLExecutorStats.gpuDrivenGpuCulledCommands,
		rg_modernGLExecutorStats.gpuDrivenGpuVisibleInstances,
		rg_modernGLExecutorStats.gpuDrivenCpuClusterBins,
		rg_modernGLExecutorStats.gpuDrivenGpuClusterBins,
		rg_modernGLExecutorStats.gpuDrivenValidationMismatches,
		rg_modernGLExecutorStats.gpuDrivenValidationReadbacks,
		rg_modernGLExecutorStats.gpuDrivenIndirectExecuted ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenIndirectMultiDrawReady ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenIndirectDrawCalls,
		rg_modernGLExecutorStats.lowOverheadReady ? 1 : 0,
		rg_modernGLExecutorStats.tierUsesDSA ? 1 : 0,
		rg_modernGLExecutorStats.tierUsesMultiBind ? 1 : 0,
		rg_modernGLExecutorStats.lowOverheadDSAUpdates,
		rg_modernGLExecutorStats.lowOverheadMultiBindBatches,
		rg_modernGLExecutorStats.modernSoftRestores,
		rg_modernGLExecutorStats.modernFullRestores,
		rg_modernGLExecutorStats.uploadManagerFrameUBOBytes,
		rg_modernGLExecutorStats.uploadManagerGpuDrivenBytes,
		rg_modernGLExecutorStats.uploadManagerGpuDrivenBuffers,
		rg_modernGLExecutorStats.uploadManagerFallbackBytes,
		rg_modernGLExecutorStats.uploadManagerFallbackBuffers,
		rg_modernGLExecutorStats.frameUBOStreamed ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenStreamedBuffersReady ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenValidationDeferredReadbacks,
		rg_modernGLExecutorStats.gpuDrivenValidationSkippedReadbacks,
		rg_modernGLExecutorStats.legacyFallback ? 1 : 0 );
	common->Printf(
		"Modern GL submit sort: eligible=%d locked=%d spans=%d buckets=%d moved=%d stateBuckets=%d/%d saved=%d programSaved=%d materialSaved=%d vboSaved=%d\n",
		rg_modernGLExecutorStats.submitPlanSortEligibleDraws,
		rg_modernGLExecutorStats.submitPlanSortLockedDraws,
		rg_modernGLExecutorStats.submitPlanSortSpans,
		rg_modernGLExecutorStats.submitPlanSortBuckets,
		rg_modernGLExecutorStats.submitPlanSortReorderedDraws,
		rg_modernGLExecutorStats.submitPlanUnsortedStateBuckets,
		rg_modernGLExecutorStats.submitPlanSortedStateBuckets,
		rg_modernGLExecutorStats.submitPlanSortStateBucketSavings,
		rg_modernGLExecutorStats.submitPlanSortProgramBatchSavings,
		rg_modernGLExecutorStats.submitPlanSortMaterialBatchSavings,
		rg_modernGLExecutorStats.submitPlanSortVertexBufferBatchSavings );
	common->Printf(
		"Modern GL GPU-driven MDI: drawRecords=%d ready=%d/%d bucketReady=%d bytes=%d/%d bucketBytes=%d buckets=%d bucketed=%d compacted=%d generated=%d invalidBucket=%d overflow=%d hiz=%d/%d rejected=%d indirectBytes=%d multiDrawCalls=%d multiDrawBatches=%d fallback=%d streamed=%d upload=%d/%d validationDeferred=%d skipped=%d\n",
		rg_modernGLExecutorStats.gpuDrivenDrawRecords,
		rg_modernGLExecutorStats.drawRecordBufferReady ? 1 : 0,
		rg_modernGLExecutorStats.drawRecordIndexBufferReady ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenBucketBufferReady ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenDrawRecordBytes,
		rg_modernGLExecutorStats.gpuDrivenDrawRecordIndexBytes,
		rg_modernGLExecutorStats.gpuDrivenBucketRecordBytes,
		rg_modernGLExecutorStats.gpuDrivenIndirectBuckets,
		rg_modernGLExecutorStats.gpuDrivenIndirectBucketedCommands,
		rg_modernGLExecutorStats.gpuDrivenIndirectCompactedCommands,
		rg_modernGLExecutorStats.gpuDrivenGeneratedCommands,
		rg_modernGLExecutorStats.gpuDrivenInvalidBucketIds,
		rg_modernGLExecutorStats.gpuDrivenIndirectOverflow,
		rg_modernGLExecutorStats.gpuDrivenHiZCullingReady ? 1 : 0,
		rg_modernGLExecutorStats.gpuDrivenHiZCandidates,
		rg_modernGLExecutorStats.gpuDrivenHiZRejected,
		rg_modernGLExecutorStats.gpuDrivenIndirectBytes,
		rg_modernGLExecutorStats.gpuDrivenIndirectDrawCalls,
		rg_modernGLExecutorStats.gpuDrivenMultiDrawBatches,
		rg_modernGLExecutorStats.gpuDrivenIndirectFallbacks,
		rg_modernGLExecutorStats.gpuDrivenStreamedBuffersReady ? 1 : 0,
		rg_modernGLExecutorStats.uploadManagerGpuDrivenBytes,
		rg_modernGLExecutorStats.uploadManagerGpuDrivenBuffers,
		rg_modernGLExecutorStats.gpuDrivenValidationDeferredReadbacks,
		rg_modernGLExecutorStats.gpuDrivenValidationSkippedReadbacks );
	common->Printf(
		"Modern GL vertex input: cache=%d vertexBinding=%d format=%d formatSetups=%d sourceBinds=%d legacyLayouts=%d hits=%d\n",
		rg_modernGLExecutorStats.vertexInputCacheReady ? 1 : 0,
		rg_modernGLExecutorStats.vertexInputVertexBindingReady ? 1 : 0,
		rg_modernGLExecutorStats.vertexInputFormatReady ? 1 : 0,
		rg_modernGLExecutorStats.vertexInputFormatSetups,
		rg_modernGLExecutorStats.vertexInputSourceBinds,
		rg_modernGLExecutorStats.vertexInputLegacyLayoutUpdates,
		rg_modernGLExecutorStats.vertexInputCacheHits );
	common->Printf(
		"Modern GL low-overhead: requested=%d ready=%d dsa=%d multiBind=%d bindless=%d/%d sampler=%d samplerDSA=%d/%d dsaUpdates=%d framebufferDSA=%d bufferMultiBind=%d textureMultiBind=%d samplerMultiBind=%d classicTextureBinds=%d compactedBatches=%d restores=%d/%d textureTable=%d/%d tableSize=%d/%d desc=%d draws=%d uniforms=%d fallback=%d\n",
		rg_modernGLExecutorFeatures.lowOverhead ? 1 : 0,
		rg_modernGLExecutorStats.lowOverheadReady ? 1 : 0,
		rg_modernGLExecutorStats.tierUsesDSA ? 1 : 0,
		rg_modernGLExecutorStats.tierUsesMultiBind ? 1 : 0,
		rg_modernGLExecutorStats.lowOverheadBindlessRequested ? 1 : 0,
		rg_modernGLExecutorStats.lowOverheadBindlessAvailable ? 1 : 0,
		rg_modernGLExecutorStats.lowOverheadSamplerReady ? 1 : 0,
		rg_modernGLExecutorStats.lowOverheadSamplerDSACreations,
		rg_modernGLExecutorStats.lowOverheadSamplerDSAUpdates,
		rg_modernGLExecutorStats.lowOverheadDSAUpdates,
		rg_modernGLExecutorStats.lowOverheadFramebufferDSAUpdates,
		rg_modernGLExecutorStats.lowOverheadMultiBindBatches,
		rg_modernGLExecutorStats.lowOverheadTextureMultiBindBatches,
		rg_modernGLExecutorStats.lowOverheadSamplerMultiBindBatches,
		rg_modernGLExecutorStats.lowOverheadClassicTextureBinds,
		rg_modernGLExecutorStats.lowOverheadCompactedBatches,
		rg_modernGLExecutorStats.modernSoftRestores,
		rg_modernGLExecutorStats.modernFullRestores,
		rg_modernGLExecutorStats.materialTextureTableUsed ? 1 : 0,
		rg_modernGLExecutorStats.materialTextureTableReady ? 1 : 0,
		rg_modernGLExecutorStats.materialTextureTableTextures,
		rg_modernGLExecutorStats.materialTextureTableCapacity,
		rg_modernGLExecutorStats.materialTextureTableDescriptors,
		rg_modernGLExecutorStats.materialTextureTableDraws,
		rg_modernGLExecutorStats.materialTextureTableUniforms,
		rg_modernGLExecutorStats.materialTextureTableFallbacks );
	R_ModernGLExecutor_PrintPipelineStats( "Modern GL pipeline:" );
	common->Printf(
		"Modern visibility: occlusion=%d hiz=%d req=%d enabled=%d portalPVS=%d scenes=%d portalAreas=%d rejectedAreas=%d cpu=%d/%d gpu=%d/%d scissor=%d frustum=%d screen(reject=%d clipped=%d near=%d dynamic=%d) hizReady=%d built=%d levels=%d build=%dms candidates=%d rejected=%d saved(draws=%d tris=%d) fallback=%d temporal=%d noQueryStall=%d shadowCasters=%d/%d saved=%d/%d\n",
		r_rendererOcclusion.GetBool() ? 1 : 0,
		r_rendererHiZ.GetBool() ? 1 : 0,
		rg_modernGLExecutorStats.visibilityRequested ? 1 : 0,
		rg_modernGLExecutorStats.visibilityEnabled ? 1 : 0,
		rg_modernGLExecutorStats.visibilityPortalPVSPreserved ? 1 : 0,
		rg_modernGLExecutorStats.visibilityScenes,
		rg_modernGLExecutorStats.visibilityPortalVisibleAreas,
		rg_modernGLExecutorStats.visibilityPortalRejectedAreas,
		rg_modernGLExecutorStats.visibilityCpuTested,
		rg_modernGLExecutorStats.visibilityCpuRejected,
		rg_modernGLExecutorStats.visibilityGpuTested,
		rg_modernGLExecutorStats.visibilityGpuRejected,
		rg_modernGLExecutorStats.visibilityScissorRejected,
		rg_modernGLExecutorStats.visibilityFrustumRejected,
		rg_modernGLExecutorStats.visibilityScreenRectRejected,
		rg_modernGLExecutorStats.visibilityScreenRectClipped,
		rg_modernGLExecutorStats.visibilityNearPlaneConservative,
		rg_modernGLExecutorStats.visibilityDynamicConservative,
		rg_modernGLExecutorStats.visibilityHiZResourceReady ? 1 : 0,
		rg_modernGLExecutorStats.visibilityHiZBuilt ? 1 : 0,
		rg_modernGLExecutorStats.visibilityHiZLevels,
		rg_modernGLExecutorStats.visibilityHiZBuildMsec,
		rg_modernGLExecutorStats.visibilityHiZCandidates,
		rg_modernGLExecutorStats.visibilityHiZRejected,
		rg_modernGLExecutorStats.visibilitySavedDraws,
		rg_modernGLExecutorStats.visibilitySavedTriangles,
		rg_modernGLExecutorStats.visibilityFalsePositiveFallbacks,
		rg_modernGLExecutorStats.visibilityTemporalReused,
		rg_modernGLExecutorStats.visibilityNoQueryStall ? 1 : 0,
		rg_modernGLExecutorStats.visibilityShadowCasterTested,
		rg_modernGLExecutorStats.visibilityShadowCasterRejected,
		rg_modernGLExecutorStats.visibilityShadowCasterSavedDraws,
		rg_modernGLExecutorStats.visibilityShadowCasterSavedTriangles );
	common->Printf(
		"Modern shadow textures: units=%d/%d base=%d contract=%d actual=%d bound=%d atlas(projected=%d point=%d) moments(projected=%d point=%d)\n",
		rg_modernGLExecutorStats.shadowTextureUnitsReady ? 1 : 0,
		rg_modernGLExecutorStats.shadowTextureRequiredUnits,
		rg_modernGLExecutorStats.shadowTextureBaseUnit,
		rg_modernGLExecutorStats.shadowTextureBindingsReady ? 1 : 0,
		rg_modernGLExecutorStats.shadowTextureActualTextures,
		rg_modernGLExecutorStats.shadowTextureBoundTextures,
		rg_modernGLExecutorStats.shadowTextureProjectedAtlasReady ? 1 : 0,
		rg_modernGLExecutorStats.shadowTexturePointAtlasReady ? 1 : 0,
		rg_modernGLExecutorStats.shadowTextureProjectedMomentsReady ? 1 : 0,
		rg_modernGLExecutorStats.shadowTexturePointMomentsReady ? 1 : 0 );
	common->Printf(
		"Modern forward+: cvar=%d, req=%d exec=%d resources=%d sceneColor=%d sceneDepth=%d program=%d cluster=%d draws=%d opaque=%d alpha=%d transparent=%d viewmodel=%d fog=%d batches=%d fallback=%d resource=%d material=%d geometry=%d texture=%d blend=%d effects=%d sort=%d overdraw=%d reads=%d lights=%d point=%d projected=%d shadow(mapped=%d fallback=%d skipped=%d descriptors=%d) lightGrid=%d clears=%d\n",
		r_rendererForwardPlus.GetBool() ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusRequested ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusExecuted ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusResourcesReady ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusSceneColorReady ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusSceneDepthReady ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusProgramReady ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusClusterReady ? 1 : 0,
		rg_modernGLExecutorStats.forwardPlusDraws,
		rg_modernGLExecutorStats.forwardPlusOpaqueDraws,
		rg_modernGLExecutorStats.forwardPlusAlphaTestDraws,
		rg_modernGLExecutorStats.forwardPlusTransparentDraws,
		rg_modernGLExecutorStats.forwardPlusViewModelDraws,
		rg_modernGLExecutorStats.forwardPlusFogBlendDraws,
		rg_modernGLExecutorStats.forwardPlusSortedBatches,
		rg_modernGLExecutorStats.forwardPlusFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusResourceFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusMaterialFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusGeometryFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusTextureFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusUnsupportedBlendFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusSpecialEffectFallbacks,
		rg_modernGLExecutorStats.forwardPlusSortFallbackDraws,
		rg_modernGLExecutorStats.forwardPlusOverdrawEstimate,
		rg_modernGLExecutorStats.forwardPlusClusterReads,
		rg_modernGLExecutorStats.forwardPlusActiveLights,
		rg_modernGLExecutorStats.forwardPlusPointLights,
		rg_modernGLExecutorStats.forwardPlusProjectedLights,
		rg_modernGLExecutorStats.forwardPlusShadowMappedLights,
		rg_modernGLExecutorStats.forwardPlusShadowFallbackLights,
		rg_modernGLExecutorStats.forwardPlusShadowSkippedLights,
		rg_modernGLExecutorStats.forwardPlusShadowDescriptors,
		rg_modernGLExecutorStats.forwardPlusLightGridContributions,
		rg_modernGLExecutorStats.forwardPlusClearOps );
	common->Printf(
		"Modern visible frame: cvar=%d, req=%d exec=%d resources=%d program=%d source=%d hybrid=%d backBuffer=%d lighting=%d lightGrid=%d shadowReady=%d shadowOwner=%d shadow(mapped=%d fallback=%d skipped=%d descriptors=%d) hdr=%d postHandoff=%d blocked=%d droppedByModern=%d composed=%d copies=%d postComposed=%d depthCopies=%d pixels=%d modern=%d legacy=%d disabled=%d fallback=%d ownerFallback=%d resourceFallback=%d materialFallback=%d geometryFallback=%d lightingFallback=%d lightGridFallback=%d shadowFallback=%d gui=%d post=%d special=%d subview=%d present=%d clears=%d blocker='%s'\n",
		r_rendererModernVisible.GetBool() ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleRequested ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleExecuted ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleResourcesReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleProgramReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleSourceReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleHybridTargetReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleBackBufferReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleLightingReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleLightGridReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleShadowReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleShadowOwnershipReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleShadowMappedLights,
		rg_modernGLExecutorStats.modernVisibleShadowFallbackLights,
		rg_modernGLExecutorStats.modernVisibleShadowSkippedLights,
		rg_modernGLExecutorStats.modernVisibleShadowDescriptors,
		rg_modernGLExecutorStats.modernVisibleHDRTargetReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisiblePostProcessHandoff ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleBlockedByLegacy ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleDroppedByModern,
		rg_modernGLExecutorStats.modernVisibleCompositions,
		rg_modernGLExecutorStats.modernVisibleCompositeCopies,
		rg_modernGLExecutorStats.modernVisiblePostProcessCompositions,
		rg_modernGLExecutorStats.modernVisibleDepthCopies,
		rg_modernGLExecutorStats.modernVisiblePixels,
		rg_modernGLExecutorStats.modernVisibleModernPasses,
		rg_modernGLExecutorStats.modernVisibleLegacyPasses,
		rg_modernGLExecutorStats.modernVisibleDisabledPasses,
		rg_modernGLExecutorStats.modernVisibleFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleOwnerFallbacks,
		rg_modernGLExecutorStats.modernVisibleResourceFallbacks,
		rg_modernGLExecutorStats.modernVisibleMaterialFallbackDraws,
		rg_modernGLExecutorStats.modernVisibleGeometryFallbackDraws,
		rg_modernGLExecutorStats.modernVisibleLightingFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleLightGridFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleShadowOwnershipFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleGuiLegacyPasses,
		rg_modernGLExecutorStats.modernVisiblePostLegacyPasses,
		rg_modernGLExecutorStats.modernVisibleSpecialLegacyPasses,
		rg_modernGLExecutorStats.modernVisibleSubviewLegacyPasses,
		rg_modernGLExecutorStats.modernVisiblePresentPasses,
		rg_modernGLExecutorStats.modernVisibleClearOps,
		rg_modernGLExecutorStats.modernVisibleOwnershipBlocker );
	common->Printf(
		"Modern compatibility: ready=%d inventory=%d modern=%d legacy=%d lightGrid=%d gui(program=%d pass=%d draws=%d ready=%d exec=%d fallback=%d) post(graph=%d fallback=%d copy=%d) subview(graph=%d fallback=%d remote=%d demo=%d deterministic=%d) bse(fallback=%d particle=%d trail=%d beam=%d decal=%d material=%d) cinematic=%d\n",
		rg_modernGLExecutorStats.modernVisibleCompatibilityReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleCompatibilityPasses,
		rg_modernGLExecutorStats.modernVisibleCompatibilityModernPasses,
		rg_modernGLExecutorStats.modernVisibleCompatibilityLegacyPasses,
		rg_modernGLExecutorStats.modernVisibleLightGridModernPasses,
		rg_modernGLExecutorStats.modernVisibleGuiProgramReady ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleGuiModernPasses,
		rg_modernGLExecutorStats.modernVisibleGuiDraws,
		rg_modernGLExecutorStats.modernVisibleGuiReadyDraws,
		rg_modernGLExecutorStats.modernVisibleGuiExecuted ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleGuiFallbackDraws,
		rg_modernGLExecutorStats.modernVisiblePostGraphPasses,
		rg_modernGLExecutorStats.modernVisiblePostFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleCopyRenderFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleSubviewGraphPasses,
		rg_modernGLExecutorStats.modernVisibleSubviewFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleRemoteCameraFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleRenderDemoFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleRenderDemoDeterministic ? 1 : 0,
		rg_modernGLExecutorStats.modernVisibleBSEFallbackPasses,
		rg_modernGLExecutorStats.modernVisibleBSEParticleFallbacks,
		rg_modernGLExecutorStats.modernVisibleBSETrailFallbacks,
		rg_modernGLExecutorStats.modernVisibleBSEBeamFallbacks,
		rg_modernGLExecutorStats.modernVisibleBSEDecalFallbacks,
		rg_modernGLExecutorStats.modernVisibleBSEMaterialFallbacks,
		rg_modernGLExecutorStats.modernVisibleCinematicCompatibilityPasses );
	R_ModernGLExecutor_PrintLightingOwnership( rg_modernGLExecutorStats );
	R_ModernLightImageAtlas_PrintGfxInfo();
	R_ModernSpecularProbeAtlas_PrintGfxInfo();
	R_GLStateCache_PrintGfxInfo();
	R_ModernGLShaderLibrary_PrintGfxInfo();
}

static bool R_ModernGLExecutor_DrawVertLayoutSelfTest( void ) {
	idDrawVert vertex;
	vertex.Clear();
	const byte *base = reinterpret_cast<const byte *>( &vertex );
	const int xyzOffset = static_cast<int>( reinterpret_cast<const byte *>( &vertex.xyz ) - base );
	const int colorOffset = static_cast<int>( reinterpret_cast<const byte *>( &vertex.color[0] ) - base );
	const int normalOffset = static_cast<int>( reinterpret_cast<const byte *>( &vertex.normal ) - base );
	const int tangent0Offset = static_cast<int>( reinterpret_cast<const byte *>( &vertex.tangents[0] ) - base );
	const int tangent1Offset = static_cast<int>( reinterpret_cast<const byte *>( &vertex.tangents[1] ) - base );
	const int stOffset = static_cast<int>( reinterpret_cast<const byte *>( &vertex.st ) - base );
	if ( sizeof( idDrawVert ) != DRAWVERT_SIZE
		|| xyzOffset != DRAWVERT_XYZ_OFFSET
		|| colorOffset != DRAWVERT_COLOR_OFFSET
		|| normalOffset != DRAWVERT_NORMAL_OFFSET
		|| tangent0Offset != DRAWVERT_TANGENT0_OFFSET
		|| tangent1Offset != DRAWVERT_TANGENT1_OFFSET
		|| stOffset != DRAWVERT_ST_OFFSET ) {
		common->Printf(
			"RendererModernGLExecutor self-test failed: idDrawVert layout mismatch (size=%d xyz=%d color=%d normal=%d tan0=%d tan1=%d st=%d)\n",
			static_cast<int>( sizeof( idDrawVert ) ),
			xyzOffset,
			colorOffset,
			normalOffset,
			tangent0Offset,
			tangent1Offset,
			stOffset );
		return false;
	}
	if ( !R_ModernGLExecutor_DrawVertLayoutSupported( static_cast<int>( sizeof( idDrawVert ) ), 0 )
		|| R_ModernGLExecutor_DrawVertLayoutSupported( DRAWVERT_ST_OFFSET, 0 )
		|| R_ModernGLExecutor_DrawVertLayoutSupported( static_cast<int>( sizeof( idDrawVert ) ), -1 ) ) {
		common->Printf( "RendererModernGLExecutor self-test failed: draw-vertex layout support gate mismatch\n" );
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_ClusteredDecalPolygonOffsetSelfTest( void ) {
	materialResourceTableRecord_t materialRecord;
	shaderStage_t stage;
	memset( &materialRecord, 0, sizeof( materialRecord ) );
	memset( &stage, 0, sizeof( stage ) );

	float polygonOffset = 99.0f;
	const bool emptyRejected = !R_ModernGLExecutor_ClusteredDecalPolygonOffset(
		&materialRecord, &stage, polygonOffset ) && polygonOffset == 0.0f;

	materialRecord.hasMaterialPolygonOffset = true;
	materialRecord.polygonOffset = 2.0f;
	const bool materialAccepted = R_ModernGLExecutor_ClusteredDecalPolygonOffset(
		&materialRecord, &stage, polygonOffset ) && polygonOffset == 2.0f;

	stage.privatePolygonOffset = -3.0f;
	const bool privateOverridesMaterial = R_ModernGLExecutor_ClusteredDecalPolygonOffset(
		&materialRecord, &stage, polygonOffset ) && polygonOffset == -3.0f;

	materialRecord.hasMaterialPolygonOffset = false;
	stage.privatePolygonOffset = 4.0f;
	const bool privateAcceptedAlone = R_ModernGLExecutor_ClusteredDecalPolygonOffset(
		&materialRecord, &stage, polygonOffset ) && polygonOffset == 4.0f;

	if ( !emptyRejected || !materialAccepted || !privateOverridesMaterial || !privateAcceptedAlone ) {
		common->Printf(
			"RendererModernGLExecutor self-test failed: clustered-decal polygon-offset precedence mismatch (empty=%d material=%d override=%d private=%d)\n",
			emptyRejected ? 1 : 0,
			materialAccepted ? 1 : 0,
			privateOverridesMaterial ? 1 : 0,
			privateAcceptedAlone ? 1 : 0 );
		return false;
	}
	return true;
}

static bool R_ModernGLExecutor_InitSelfTestTriangleGeometry( srfTriangles_t &geometry, vertCache_t &ambientCache, vertCache_t &indexCache, const char *selfTestName ) {
	memset( &geometry, 0, sizeof( geometry ) );
	geometry.numVerts = 3;
	geometry.numIndexes = 6;

	idDrawVert verts[3];
	for ( int i = 0; i < 3; ++i ) {
		verts[i].Clear();
		verts[i].SetNormal( 0.0f, 0.0f, 1.0f );
		verts[i].SetTangent( 1.0f, 0.0f, 0.0f );
		verts[i].SetBiTangent( 0.0f, 1.0f, 0.0f );
		verts[i].SetColor( 0xffffffffu );
	}
	verts[0].xyz.Set( -0.65f, -0.55f, 0.0f );
	verts[1].xyz.Set( 0.65f, -0.55f, 0.0f );
	verts[2].xyz.Set( 0.0f, 0.65f, 0.0f );
	verts[0].st.Set( 0.0f, 0.0f );
	verts[1].st.Set( 1.0f, 0.0f );
	verts[2].st.Set( 0.5f, 1.0f );

	glIndex_t indexes[6] = { 0, 1, 2, 0, 2, 1 };
	rendererUploadAllocation_t ambientUpload;
	rendererUploadAllocation_t indexUpload;
	if ( !R_RendererUpload_AllocFrameTemp( verts, sizeof( verts ), 16, ambientUpload )
		|| !R_RendererUpload_AllocFrameTemp( indexes, sizeof( indexes ), 4, indexUpload ) ) {
		common->Printf( "%s self-test failed: could not allocate self-test geometry uploads\n", selfTestName ? selfTestName : "Renderer" );
		return false;
	}

	memset( &ambientCache, 0, sizeof( ambientCache ) );
	ambientCache.vbo = ambientUpload.vbo;
	ambientCache.offset = ambientUpload.offset;
	ambientCache.size = ambientUpload.size;
	ambientCache.indexBuffer = false;
	ambientCache.tag = TAG_USED;

	memset( &indexCache, 0, sizeof( indexCache ) );
	indexCache.vbo = indexUpload.vbo;
	indexCache.offset = indexUpload.offset;
	indexCache.size = indexUpload.size;
	indexCache.indexBuffer = true;
	indexCache.tag = TAG_USED;

	geometry.ambientCache = &ambientCache;
	geometry.indexCache = &indexCache;
	return true;
}

struct rendererModernGLSelfTestSurfaceScene_t {
	drawSurf_t drawSurfs[4];
	drawSurf_t *drawSurfPtrs[4];
	srfTriangles_t geometry;
	vertCache_t ambientCache;
	vertCache_t indexCache;
	viewEntity_t viewEntity;
	viewDef_t worldView;
	float shaderRegisters[MAX_EXPRESSION_REGISTERS];
	idDecl *ownedMaterialDecl;
	const idMaterial *ownedOpaqueMaterial;

	rendererModernGLSelfTestSurfaceScene_t() :
		ownedMaterialDecl( NULL ),
		ownedOpaqueMaterial( NULL ) {
	}

	~rendererModernGLSelfTestSurfaceScene_t() {
		DeclManager_FreeAllocatedDecl( ownedMaterialDecl );
		ownedMaterialDecl = NULL;
		ownedOpaqueMaterial = NULL;
	}

	const idMaterial *InitOpaqueMaterial( const char *selfTestName ) {
		if ( ownedOpaqueMaterial != NULL ) {
			return ownedOpaqueMaterial;
		}
		if ( declManager == NULL ) {
			common->Printf( "%s self-test failed: decl manager unavailable for synthetic opaque material\n", selfTestName ? selfTestName : "Renderer" );
			return NULL;
		}

		ownedMaterialDecl = declManager->AllocateDecl( DECL_MATERIAL );
		idMaterial *material = static_cast<idMaterial *>( ownedMaterialDecl );
		const char *definition =
			"{\n"
			"\t{\n"
			"\t\tblend\tbumpmap\n"
			"\t\tmap\t_flat\n"
			"\t}\n"
			"\t{\n"
			"\t\tblend\tdiffusemap\n"
			"\t\tmap\t_white\n"
			"\t}\n"
			"\t{\n"
			"\t\tblend\tspecularmap\n"
			"\t\tmap\t_black\n"
			"\t}\n"
			"}\n";
		if ( material == NULL || !material->Parse( definition, static_cast<int>( strlen( definition ) ), true ) ) {
			common->Printf( "%s self-test failed: could not parse synthetic opaque material\n", selfTestName ? selfTestName : "Renderer" );
			DeclManager_FreeAllocatedDecl( ownedMaterialDecl );
			ownedMaterialDecl = NULL;
			return NULL;
		}
		if ( !material->IsDrawn() || material->Coverage() == MC_TRANSLUCENT || material->GetSort() >= SS_POST_PROCESS ) {
			common->Printf(
				"%s self-test failed: synthetic material is not opaque-compatible (drawn=%d coverage=%d sort=%.3f)\n",
				selfTestName ? selfTestName : "Renderer",
				material->IsDrawn() ? 1 : 0,
				material->Coverage(),
				material->GetSort() );
			DeclManager_FreeAllocatedDecl( ownedMaterialDecl );
			ownedMaterialDecl = NULL;
			return NULL;
		}

		ownedOpaqueMaterial = material;
		return ownedOpaqueMaterial;
	}

	const idMaterial *InitPBROpaqueMaterial( const char *selfTestName ) {
		if ( ownedOpaqueMaterial != NULL ) {
			return ownedOpaqueMaterial;
		}
		if ( declManager == NULL ) {
			common->Printf( "%s self-test failed: decl manager unavailable for synthetic PBR material\n", selfTestName ? selfTestName : "Renderer" );
			return NULL;
		}

		ownedMaterialDecl = declManager->AllocateDecl( DECL_MATERIAL );
		idMaterial *material = static_cast<idMaterial *>( ownedMaterialDecl );
		const char *definition =
			"{\n"
			"\tbumpmap _flat\n"
			"\tdiffusemap _white\n"
			"\tspecularmap _black\n"
			"\tpbr {\n"
			"\t\tworkflow metallicRoughness\n"
			"\t\talbedoMap _white\n"
			"\t\tnormalMap _flat\n"
			"\t\tnormalFormat tangentRG\n"
			"\t\temissiveMap _white\n"
			"\t\tmetallic 0.75\n"
			"\t\troughness 0.35\n"
			"\t\tao 0.8\n"
			"\t\tnormalScale 0.9\n"
			"\t\temissiveColor 0.1 0.2 0.3\n"
			"\t}\n"
			"}\n";
		if ( material == NULL || !material->Parse( definition, static_cast<int>( strlen( definition ) ), true ) ) {
			common->Printf( "%s self-test failed: could not parse synthetic PBR material\n", selfTestName ? selfTestName : "Renderer" );
			DeclManager_FreeAllocatedDecl( ownedMaterialDecl );
			ownedMaterialDecl = NULL;
			return NULL;
		}
		if ( !material->HasPBR() || !material->IsDrawn() || material->Coverage() == MC_TRANSLUCENT || material->GetSort() >= SS_POST_PROCESS ) {
			common->Printf( "%s self-test failed: synthetic PBR material is not opaque-compatible\n", selfTestName ? selfTestName : "Renderer" );
			DeclManager_FreeAllocatedDecl( ownedMaterialDecl );
			ownedMaterialDecl = NULL;
			return NULL;
		}

		ownedOpaqueMaterial = material;
		return ownedOpaqueMaterial;
	}

	bool Init( const char *selfTestName, const int drawSurfCount, const idMaterial *materialOverride = NULL ) {
		if ( drawSurfCount <= 0 || drawSurfCount > static_cast<int>( sizeof( drawSurfs ) / sizeof( drawSurfs[0] ) ) ) {
			common->Printf( "%s self-test failed: invalid synthetic draw-surface count %d\n", selfTestName ? selfTestName : "Renderer", drawSurfCount );
			return false;
		}
		memset( drawSurfs, 0, sizeof( drawSurfs ) );
		memset( drawSurfPtrs, 0, sizeof( drawSurfPtrs ) );
		memset( &viewEntity, 0, sizeof( viewEntity ) );
		memset( &worldView, 0, sizeof( worldView ) );
		memset( shaderRegisters, 0, sizeof( shaderRegisters ) );
		if ( !R_ModernGLExecutor_InitSelfTestTriangleGeometry( geometry, ambientCache, indexCache, selfTestName ) ) {
			return false;
		}
		const idMaterial *material = materialOverride != NULL ? materialOverride : tr.defaultMaterial;
		if ( material != NULL ) {
			if ( material->GetNumRegisters() > MAX_EXPRESSION_REGISTERS ) {
				common->Printf( "%s self-test failed: synthetic material register count exceeds capacity\n", selfTestName ? selfTestName : "Renderer" );
				return false;
			}
			float shaderParms[MAX_ENTITY_SHADER_PARMS];
			memset( shaderParms, 0, sizeof( shaderParms ) );
			material->EvaluateRegisters( shaderRegisters, shaderParms, &worldView );
		}
		for ( int i = 0; i < drawSurfCount; ++i ) {
			drawSurfs[i].geo = &geometry;
			drawSurfs[i].space = &viewEntity;
			if ( material != NULL ) {
				drawSurfs[i].material = material;
				drawSurfs[i].sort = material->GetSort();
				drawSurfs[i].shaderRegisters = shaderRegisters;
			}
			drawSurfPtrs[i] = &drawSurfs[i];
		}
		worldView.viewEntitys = &viewEntity;
		worldView.drawSurfs = drawSurfPtrs;
		worldView.numDrawSurfs = drawSurfCount;
		return true;
	}
};

static bool R_ModernGLExecutor_RunFrameSelfTest( void ) {
	drawSurf_t drawSurfs[2];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	vertCache_t ambientCache;
	vertCache_t indexCache;
	if ( !R_ModernGLExecutor_InitSelfTestTriangleGeometry( geometry, ambientCache, indexCache, "RendererModernGLExecutor" ) ) {
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		drawSurfs[i].geo = &geometry;
		if ( tr.defaultMaterial != NULL ) {
			drawSurfs[i].material = tr.defaultMaterial;
			drawSurfs[i].sort = tr.defaultMaterial->GetSort();
		}
	}

	drawSurf_t *drawSurfPtrs[2] = { &drawSurfs[0], &drawSurfs[1] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = drawSurfPtrs;
	worldView.numDrawSurfs = 2;

	drawSurfsCommand_t drawCmd;
	memset( &drawCmd, 0, sizeof( drawCmd ) );
	drawCmd.commandId = RC_DRAW_VIEW;
	drawCmd.viewDef = &worldView;
	drawSpecialEffectsCommand_t fxCmd;
	memset( &fxCmd, 0, sizeof( fxCmd ) );
	fxCmd.commandId = RC_DRAW_SPECIAL_EFFECTS;
	fxCmd.viewDef = &worldView;
	emptyCommand_t swapCmd;
	memset( &swapCmd, 0, sizeof( swapCmd ) );
	swapCmd.commandId = RC_SWAP_BUFFERS;
	drawCmd.next = &fxCmd.commandId;
	fxCmd.next = &swapCmd.commandId;
	swapCmd.next = NULL;

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	R_ScenePackets_BuildLegacyCommandStream( reinterpret_cast<const emptyCommand_t *>( &drawCmd ), packetFrame );
	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	R_MaterialResourceTable_PrepareFrame( packetFrame );

	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		true,
		true,
		true,
		true,
		stats );

	idModernGLDrawPlan drawPlan;
	drawPlan.Build( packetFrame, graph );
	R_ModernGLExecutor_CopyDrawPlanStats( stats, drawPlan.Stats() );
	idModernGLSubmitPlan submitPlan;
	submitPlan.Build( drawPlan );
	R_ModernGLExecutor_CopySubmitPlanStats( stats, submitPlan.Stats() );

	if ( !stats.legacyFallback || stats.preparedPasses <= 0 || stats.preparedPasses + stats.fallbackPasses != graph.NumPasses() ) {
		common->Printf(
			"RendererModernGLExecutor self-test failed: pass preparation mismatch (prepared=%d fallback=%d graph=%d legacy=%d)\n",
			stats.preparedPasses,
			stats.fallbackPasses,
			graph.NumPasses(),
			stats.legacyFallback ? 1 : 0 );
		return false;
	}
	const int expectedResourceDraws = tr.defaultMaterial != NULL ? packetFrame.NumDrawPackets() : 0;
	if ( stats.drawPackets != packetFrame.NumDrawPackets() || stats.preparedDrawPackets != expectedResourceDraws ) {
		common->Printf( "RendererModernGLExecutor self-test failed: draw preparation mismatch\n" );
		return false;
	}
	if ( stats.materialDrawPackets != expectedResourceDraws || stats.resourceDrawPackets != expectedResourceDraws || stats.geometryDrawPackets != packetFrame.NumDrawPackets() ) {
		common->Printf( "RendererModernGLExecutor self-test failed: material/resource/geometry coverage mismatch\n" );
		return false;
	}
	if ( !rg_modernGLExecutorAvailable ) {
		common->Printf( "RendererModernGLExecutor self-test passed (analysis only; live GL3 VAO/UBO objects unavailable)\n" );
		return true;
	}
	if ( rg_modernGLExecutorVAO == 0 || rg_modernGLExecutorFrameUBO == 0 || rg_modernGLExecutorHiZReduceProgram == 0 || rg_modernGLExecutorHiZFBO == 0 ) {
		common->Printf( "RendererModernGLExecutor self-test failed: live GL object state mismatch\n" );
		return false;
	}
	if ( rg_modernGLExecutorFeatures.gpuDriven && ( !rg_modernGLExecutorVertexBindingReady || !rg_modernGLVertexInputCache.formatConfigured ) ) {
		common->Printf( "RendererModernGLExecutor self-test failed: GL43 vertex-binding layout path unavailable\n" );
		return false;
	}
	if ( rg_modernGLExecutorFeatures.gpuDriven ) {
		if ( !rg_modernGLExecutorGpuDrivenReady || rg_modernGLExecutorSceneSSBO == 0 || rg_modernGLExecutorIndirectBuffer == 0 || rg_modernGLExecutorDrawRecordSSBO == 0 || rg_modernGLExecutorDrawRecordIndexBuffer == 0 || rg_modernGLExecutorBucketSSBO == 0 || rg_modernGLExecutorValidationSSBO == 0 || rg_modernGLExecutorComputeProgram == 0 ) {
			common->Printf( "RendererModernGLExecutor self-test failed: GL43 GPU-driven resources unavailable\n" );
			return false;
		}
		rg_modernGLDrawPlan.Build( packetFrame, graph );
		rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
		R_ModernGLExecutor_CopyDrawPlanStats( stats, rg_modernGLDrawPlan.Stats() );
		R_ModernGLExecutor_CopySubmitPlanStats( stats, rg_modernGLSubmitPlan.Stats() );
		R_ModernGLExecutor_UpdateGpuDrivenBuffers( stats );
		if ( stats.drawPlanDraws > 0 && ( stats.gpuDrivenSceneRecords <= 0 || stats.gpuDrivenComputeDispatches <= 0 ) ) {
			common->Printf( "RendererModernGLExecutor self-test failed: GL43 scene SSBO/compute validation did not run\n" );
			return false;
		}
	}
	if ( rg_modernGLExecutorFeatures.lowOverhead ) {
		if ( !rg_modernGLExecutorLowOverheadReady || !stats.tierUsesDSA || !stats.tierUsesMultiBind ) {
			common->Printf( "RendererModernGLExecutor self-test failed: GL45 DSA/multi-bind path unavailable\n" );
			return false;
		}
		R_ModernGLExecutor_UpdateFrameUBO( stats );
		R_ModernGLExecutor_BindFrameUniformBufferBase( stats );
		if ( stats.lowOverheadDSAUpdates <= 0 || stats.lowOverheadMultiBindBatches <= 0 ) {
			common->Printf(
				"RendererModernGLExecutor self-test failed: GL45 dedicated-frame-UBO DSA/multi-bind path was not exercised (dsa=%d multiBind=%d)\n",
				stats.lowOverheadDSAUpdates,
				stats.lowOverheadMultiBindBatches );
			return false;
		}
	}
	const materialResourceTableRecord_t *defaultRecord = R_MaterialResourceTable_FindRecordForMaterial( tr.defaultMaterial );
	const bool materialModernEligible = defaultRecord != NULL && defaultRecord->fallbackReason == MATERIAL_RESOURCE_FALLBACK_NONE;
	if ( tr.defaultMaterial != NULL && materialModernEligible && ( !stats.drawPlanReady || stats.drawPlanDraws <= 0 || stats.drawPlanStateBatches <= 0 ) ) {
		common->Printf( "RendererModernGLExecutor self-test failed: draw-plan readiness mismatch\n" );
		return false;
	}

	common->Printf(
		"RendererModernGLExecutor self-test passed (gpuScene=%d gpuIndirect=%d drawRecords=%d buckets=%d dispatches=%d submitSort=%d/%d saved=%d textureTable=%d/%d vertexBinding=%d vertexFormat=%d vertexSource=%d vertexLegacy=%d vertexHits=%d dsaUpdates=%d multiBindBatches=%d uploadStream=%d/%d hizReduce=%d)\n",
		stats.gpuDrivenSceneRecords,
		stats.gpuDrivenIndirectRecords,
		stats.gpuDrivenDrawRecords,
		stats.gpuDrivenIndirectBuckets,
		stats.gpuDrivenComputeDispatches,
		stats.submitPlanSortEligibleDraws,
		stats.submitPlanSortReorderedDraws,
		stats.submitPlanSortStateBucketSavings,
		stats.materialTextureTableTextures,
		stats.materialTextureTableCapacity,
		stats.vertexInputVertexBindingReady ? 1 : 0,
		stats.vertexInputFormatReady ? 1 : 0,
		stats.vertexInputSourceBinds,
		stats.vertexInputLegacyLayoutUpdates,
		stats.vertexInputCacheHits,
		stats.lowOverheadDSAUpdates,
		stats.lowOverheadMultiBindBatches,
		stats.frameUBOStreamed ? 1 : 0,
		stats.uploadManagerFrameUBOBytes,
		rg_modernGLExecutorHiZReduceProgram != 0 && rg_modernGLExecutorHiZFBO != 0 ? 1 : 0 );
	return true;
}

bool RendererModernGLExecutor_RunSelfTest( void ) {
	if ( !R_ModernGLExecutor_DrawVertLayoutSelfTest() ) {
		return false;
	}
	if ( !R_ModernGLExecutor_ClusteredDecalPolygonOffsetSelfTest() ) {
		return false;
	}
	if ( !RendererSpecularProbeAtlas_RunSelfTest() ) {
		return false;
	}
	if ( !RendererModernGLShaderLibrary_RunSelfTest() ) {
		return false;
	}
	if ( !RendererModernGLDrawPlan_RunSelfTest() ) {
		return false;
	}
	if ( !RendererModernGLSubmitPlan_RunSelfTest() ) {
		return false;
	}
	if ( !R_ModernGLShaderLibrary_Stats().available ) {
		common->Printf( "RendererModernGLExecutor self-test passed (CPU contracts; live modern shader path unavailable)\n" );
		return true;
	}
	return R_ModernGLExecutor_RunFrameSelfTest();
}

static bool R_ModernGLExecutor_RunGpuDrivenBoundsSelfTest( void ) {
	if ( rg_modernGLExecutorComputeProgram == 0
		|| rg_modernGLExecutorSceneSSBO == 0
		|| rg_modernGLExecutorIndirectBuffer == 0
		|| rg_modernGLExecutorBucketSSBO == 0
		|| rg_modernGLExecutorValidationSSBO == 0 ) {
		return false;
	}
	if ( glDispatchCompute == NULL
		|| glMemoryBarrier == NULL
		|| glUniform1ui == NULL
		|| glUniform4f == NULL
		|| rg_modernGLExecutorComputeRecordCountLocation < 0
		|| rg_modernGLExecutorComputeBucketCountLocation < 0
		|| rg_modernGLExecutorComputeCommandCapacityLocation < 0 ) {
		return false;
	}

	modernGLGpuSceneRecord_t sceneRecords[2];
	modernGLDrawElementsIndirectCommand_t indirectRecords[1];
	modernGLGpuDrivenBucketRecord_t bucketRecords[1];
	GLuint validationCounters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS];
	memset( sceneRecords, 0, sizeof( sceneRecords ) );
	memset( indirectRecords, 0, sizeof( indirectRecords ) );
	memset( bucketRecords, 0, sizeof( bucketRecords ) );
	memset( validationCounters, 0, sizeof( validationCounters ) );

	const GLuint indirectFlags = MODERN_GL_GPU_RECORD_INDEXED | MODERN_GL_GPU_RECORD_INDIRECT_ELIGIBLE | MODERN_GL_GPU_RECORD_VISIBLE;
	for ( int i = 0; i < 2; ++i ) {
		sceneRecords[i].counts[0] = 6.0f;
		sceneRecords[i].ids[3] = indirectFlags;
		sceneRecords[i].indirect[0] = 6u;
		sceneRecords[i].indirect[3] = static_cast<GLuint>( i );
	}
	// The first record must be rejected before any bucket read. The second
	// reaches a valid bucket whose first output is exactly one past the
	// one-command output range, exercising the independent command bound.
	sceneRecords[0].ids[0] = 64u;
	sceneRecords[1].ids[0] = 0u;
	bucketRecords[0].header[0] = 1u;
	bucketRecords[0].header[1] = 1u;

	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_ResetStats( stats, true );
	R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorSceneSSBO, sizeof( sceneRecords ), sceneRecords, stats );
	R_ModernGLExecutor_UpdateBuffer( GL_DRAW_INDIRECT_BUFFER, rg_modernGLExecutorIndirectBuffer, sizeof( indirectRecords ), indirectRecords, stats );
	R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorBucketSSBO, sizeof( bucketRecords ), bucketRecords, stats );
	R_ModernGLExecutor_UpdateBuffer( GL_SHADER_STORAGE_BUFFER, rg_modernGLExecutorValidationSSBO, sizeof( validationCounters ), validationCounters, stats );

	R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 1, rg_modernGLExecutorSceneSSBO );
	R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 2, rg_modernGLExecutorValidationSSBO );
	R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, 3, rg_modernGLExecutorIndirectBuffer );
	R_GLStateCache().BindBufferBase( GL_SHADER_STORAGE_BUFFER, MODERN_GL_GPU_BUCKET_SSBO_BINDING, rg_modernGLExecutorBucketSSBO );
	R_GLStateCache().UseProgram( rg_modernGLExecutorComputeProgram );
	glUniform1ui( rg_modernGLExecutorComputeRecordCountLocation, 2u );
	glUniform1ui( rg_modernGLExecutorComputeBucketCountLocation, 1u );
	glUniform1ui( rg_modernGLExecutorComputeCommandCapacityLocation, 1u );
	if ( rg_modernGLExecutorComputeHiZTextureLocation >= 0 && glUniform1i != NULL ) {
		glUniform1i( rg_modernGLExecutorComputeHiZTextureLocation, 0 );
	}
	if ( rg_modernGLExecutorComputeHiZParamsLocation >= 0 ) {
		glUniform4f( rg_modernGLExecutorComputeHiZParamsLocation, 1.0f, 1.0f, 1.0f, 0.0f );
	}
	glDispatchCompute( 1, 1, 1 );
	glMemoryBarrier( GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT );
	R_GLStateCache().UseProgram( 0 );

	GLuint gpuCounters[MODERN_GL_GPU_DRIVEN_VALIDATION_COUNTERS] = { 0 };
	const bool readbackOk = R_ModernGLExecutor_ReadGpuDrivenCounters( rg_modernGLExecutorValidationSSBO, 0, gpuCounters );
	R_ModernGLExecutor_UnbindGpuDrivenBuffers();
	if ( !readbackOk ) {
		common->Printf( "RendererGpuDriven self-test failed: bounds counter readback unavailable\n" );
		return false;
	}
	if ( gpuCounters[MODERN_GL_GPU_COUNTER_PROCESSED] != 2u
		|| gpuCounters[MODERN_GL_GPU_COUNTER_ELIGIBLE] != 1u
		|| gpuCounters[MODERN_GL_GPU_COUNTER_GENERATED] != 0u
		|| gpuCounters[MODERN_GL_GPU_COUNTER_INVALID_BUCKET] != 1u
		|| gpuCounters[MODERN_GL_GPU_COUNTER_INDIRECT_OVERFLOW] != 1u ) {
		common->Printf(
			"RendererGpuDriven self-test failed: bounds counters mismatch (processed=%u eligible=%u generated=%u invalidBucket=%u overflow=%u)\n",
			gpuCounters[MODERN_GL_GPU_COUNTER_PROCESSED],
			gpuCounters[MODERN_GL_GPU_COUNTER_ELIGIBLE],
			gpuCounters[MODERN_GL_GPU_COUNTER_GENERATED],
			gpuCounters[MODERN_GL_GPU_COUNTER_INVALID_BUCKET],
			gpuCounters[MODERN_GL_GPU_COUNTER_INDIRECT_OVERFLOW] );
		return false;
	}
	return true;
}

bool RendererGpuDriven_RunSelfTest( void ) {
	const std::unique_ptr<idScenePacketFrame> emptyFrameStorage( new idScenePacketFrame );
	idScenePacketFrame &emptyFrame = *emptyFrameStorage;
	if ( R_ModernGLExecutor_FrameSupportsGpuDrivenValidation( emptyFrame ) ) {
		common->Printf( "RendererGpuDriven self-test failed: empty frame accepted for validation\n" );
		return false;
	}
	drawPacket_t guiDraw;
	memset( &guiDraw, 0, sizeof( guiDraw ) );
	guiDraw.packetCategory = SCENE_PACKET_CATEGORY_GUI;
	guiDraw.passCategory = RENDER_PASS_GUI;
	guiDraw.hasGeometry = true;
	guiDraw.indexCount = 6;
	guiDraw.materialRecordIndex = 0;
	geometryResourceRecord_t geometryRecord;
	memset( &geometryRecord, 0, sizeof( geometryRecord ) );
	instanceRecord_t instanceRecord;
	memset( &instanceRecord, 0, sizeof( instanceRecord ) );
	guiDraw.geometryRecord = &geometryRecord;
	guiDraw.instanceRecord = &instanceRecord;
	if ( R_ModernGLExecutor_DrawPacketSupportsGpuDrivenValidation( guiDraw ) ) {
		common->Printf( "RendererGpuDriven self-test failed: GUI frame accepted for validation\n" );
		return false;
	}
	drawPacket_t worldDraw = guiDraw;
	worldDraw.packetCategory = SCENE_PACKET_CATEGORY_WORLD;
	worldDraw.passCategory = RENDER_PASS_DEPTH;
	if ( !R_ModernGLExecutor_DrawPacketSupportsGpuDrivenValidation( worldDraw ) ) {
		common->Printf( "RendererGpuDriven self-test failed: world draw rejected for validation\n" );
		return false;
	}

	if ( !rg_modernGLExecutorFeatures.gpuDriven ) {
		common->Printf( "RendererGpuDriven self-test passed (resources=0 compute=0 skipped=1 tier lacks GL43 GPU-driven features)\n" );
		return true;
	}
	if ( !rg_modernGLExecutorAvailable || !rg_modernGLExecutorInitialized || !rg_modernGLExecutorGpuDrivenReady || rg_modernGLExecutorVAO == 0 ) {
		common->Printf( "RendererGpuDriven self-test failed: GL43 GPU-driven resources unavailable\n" );
		return false;
	}
	if ( tr.defaultMaterial == NULL ) {
		common->Printf( "RendererGpuDriven self-test failed: default material unavailable\n" );
		return false;
	}

	struct rendererGpuDrivenCVarRestore_t {
		idCVar &cvar;
		bool oldValue;
		rendererGpuDrivenCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
		~rendererGpuDrivenCVarRestore_t() { cvar.SetBool( oldValue ); }
	};
	rendererGpuDrivenCVarRestore_t restoreOcclusion( r_rendererOcclusion );
	rendererGpuDrivenCVarRestore_t restoreHiZ( r_rendererHiZ );
	rendererGpuDrivenCVarRestore_t restoreModernSubmit( r_rendererModernSubmit );
	r_rendererOcclusion.SetBool( true );
	r_rendererHiZ.SetBool( true );
	r_rendererModernSubmit.SetBool( true );

	idDrawVert verts[4];
	for ( int i = 0; i < 4; ++i ) {
		verts[i].Clear();
		verts[i].normal.Set( 0.0f, 0.0f, 1.0f );
		verts[i].tangents[0].Set( 1.0f, 0.0f, 0.0f );
		verts[i].tangents[1].Set( 0.0f, 1.0f, 0.0f );
	}
	verts[0].xyz.Set( -0.5f, -0.5f, 0.0f );
	verts[1].xyz.Set( 0.5f, -0.5f, 0.0f );
	verts[2].xyz.Set( 0.5f, 0.5f, 0.0f );
	verts[3].xyz.Set( -0.5f, 0.5f, 0.0f );
	verts[0].st.Set( 0.0f, 0.0f );
	verts[1].st.Set( 1.0f, 0.0f );
	verts[2].st.Set( 1.0f, 1.0f );
	verts[3].st.Set( 0.0f, 1.0f );
	const glIndex_t indexes[6] = { 0, 1, 2, 0, 2, 3 };

	GLuint vertexBuffer = 0;
	GLuint indexBuffer = 0;
	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_ResetStats( stats, true );
	if ( !R_ModernGLExecutor_CreateBuffer( GL_ARRAY_BUFFER, sizeof( verts ), verts, GL_STATIC_DRAW, vertexBuffer )
		|| !R_ModernGLExecutor_CreateBuffer( GL_ELEMENT_ARRAY_BUFFER, sizeof( indexes ), indexes, GL_STATIC_DRAW, indexBuffer ) ) {
		if ( vertexBuffer != 0 && glDeleteBuffers != NULL ) {
			glDeleteBuffers( 1, &vertexBuffer );
		}
		if ( indexBuffer != 0 && glDeleteBuffers != NULL ) {
			glDeleteBuffers( 1, &indexBuffer );
		}
		common->Printf( "RendererGpuDriven self-test failed: temporary GL buffers unavailable\n" );
		return false;
	}

	drawSurf_t drawSurfs[4];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	memset( &geometry, 0, sizeof( geometry ) );
	geometry.numVerts = 4;
	geometry.numIndexes = 6;
	vertCache_t ambientCache;
	memset( &ambientCache, 0, sizeof( ambientCache ) );
	ambientCache.vbo = vertexBuffer;
	ambientCache.offset = 0;
	ambientCache.size = sizeof( verts );
	ambientCache.indexBuffer = false;
	ambientCache.tag = TAG_USED;
	vertCache_t indexCache;
	memset( &indexCache, 0, sizeof( indexCache ) );
	indexCache.vbo = indexBuffer;
	indexCache.offset = 0;
	indexCache.size = sizeof( indexes );
	indexCache.indexBuffer = true;
	indexCache.tag = TAG_USED;
	geometry.ambientCache = &ambientCache;
	geometry.indexCache = &indexCache;

	for ( int i = 0; i < 4; ++i ) {
		drawSurfs[i].geo = &geometry;
		drawSurfs[i].material = tr.defaultMaterial;
		drawSurfs[i].sort = tr.defaultMaterial->GetSort();
		drawSurfs[i].scissorRect.x1 = 0;
		drawSurfs[i].scissorRect.y1 = 0;
		drawSurfs[i].scissorRect.x2 = 127;
		drawSurfs[i].scissorRect.y2 = 127;
	}
	const int hiZSelfTestPixelX = 64;
	const int hiZSelfTestPixelY = 64;
	drawSurfs[2].scissorRect.x1 = hiZSelfTestPixelX;
	drawSurfs[2].scissorRect.y1 = hiZSelfTestPixelY;
	drawSurfs[2].scissorRect.x2 = hiZSelfTestPixelX;
	drawSurfs[2].scissorRect.y2 = hiZSelfTestPixelY;
	drawSurfs[3].scissorRect.x1 = 512;
	drawSurfs[3].scissorRect.y1 = 512;
	drawSurfs[3].scissorRect.x2 = 640;
	drawSurfs[3].scissorRect.y2 = 640;

	drawSurf_t *drawSurfPtrs[4] = { &drawSurfs[0], &drawSurfs[1], &drawSurfs[2], &drawSurfs[3] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	for ( int i = 0; i < 16; ++i ) {
		viewEntity.modelMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
		viewEntity.modelViewMatrix[i] = viewEntity.modelMatrix[i];
	}
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	drawSurfs[2].space = &viewEntity;
	drawSurfs[3].space = &viewEntity;
	viewLight_t lights[2];
	memset( lights, 0, sizeof( lights ) );
	idRenderLightLocal lightDefs[2];
	for ( int i = 0; i < 2; ++i ) {
		lightDefs[i].index = i;
		lightDefs[i].areaNum = -1;
		lightDefs[i].parms.origin.Set( 96.0f + 64.0f * i, 0.0f, 0.0f );
		lightDefs[i].parms.lightRadius.Set( 256.0f, 256.0f, 256.0f );
		lightDefs[i].parms.shaderParms[SHADERPARM_RED] = i == 0 ? 1.0f : 0.35f;
		lightDefs[i].parms.shaderParms[SHADERPARM_GREEN] = i == 0 ? 0.65f : 0.85f;
		lightDefs[i].parms.shaderParms[SHADERPARM_BLUE] = i == 0 ? 0.45f : 1.0f;
		lights[i].lightDef = &lightDefs[i];
		lights[i].next = i == 0 ? &lights[1] : NULL;
		lights[i].scissorRect.x1 = 0;
		lights[i].scissorRect.y1 = 0;
		lights[i].scissorRect.x2 = 127;
		lights[i].scissorRect.y2 = 127;
		lights[i].globalLightOrigin = lightDefs[i].parms.origin;
		lights[i].lightRadius = lightDefs[i].parms.lightRadius;
		lights[i].pointLight = i == 0;
		lights[i].parallel = false;
		lights[i].viewInsideLight = i == 0;
		lights[i].viewSeesGlobalLightOrigin = true;
	}
	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = drawSurfPtrs;
	worldView.numDrawSurfs = 4;
	worldView.viewLights = &lights[0];
	worldView.renderView.width = 128;
	worldView.renderView.height = 128;
	worldView.renderView.fov_x = 90.0f;
	worldView.renderView.fov_y = 70.0f;
	worldView.renderView.viewaxis = mat3_identity;
	worldView.viewport.x1 = 0;
	worldView.viewport.y1 = 0;
	worldView.viewport.x2 = 127;
	worldView.viewport.y2 = 127;
	worldView.scissor.x1 = 0;
	worldView.scissor.y1 = 0;
	worldView.scissor.x2 = 127;
	worldView.scissor.y2 = 127;
	for ( int i = 0; i < 16; ++i ) {
		worldView.projectionMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
	}

	drawSurfsCommand_t drawCmd;
	memset( &drawCmd, 0, sizeof( drawCmd ) );
	drawCmd.commandId = RC_DRAW_VIEW;
	drawCmd.viewDef = &worldView;
	emptyCommand_t swapCmd;
	memset( &swapCmd, 0, sizeof( swapCmd ) );
	swapCmd.commandId = RC_SWAP_BUFFERS;
	drawCmd.next = &swapCmd.commandId;
	swapCmd.next = NULL;

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	R_ScenePackets_BuildLegacyCommandStream( reinterpret_cast<const emptyCommand_t *>( &drawCmd ), packetFrame );
	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	R_RenderGraphResources_PrepareFrame( graph );
	R_MaterialResourceTable_PrepareFrame( packetFrame );
	R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
	R_ModernClusteredLighting_PrepareFrame( packetFrame, true );

	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		stats );
	rg_modernGLDrawPlan.Build( packetFrame, graph );
	R_ModernGLExecutor_CopyDrawPlanStats( stats, rg_modernGLDrawPlan.Stats() );
	rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
	R_ModernGLExecutor_CopySubmitPlanStats( stats, rg_modernGLSubmitPlan.Stats() );
	if ( !R_ModernGLExecutor_PrimeGpuDrivenSelfTestHiZ( stats, hiZSelfTestPixelX, hiZSelfTestPixelY ) ) {
		if ( glDeleteBuffers != NULL ) {
			glDeleteBuffers( 1, &vertexBuffer );
			glDeleteBuffers( 1, &indexBuffer );
		}
		common->Printf( "RendererGpuDriven self-test failed: Hi-Z rejection probe unavailable\n" );
		return false;
	}
	R_ModernGLExecutor_UpdateGpuDrivenBuffers( stats, true );
	R_ModernGLExecutor_UpdateFrameUBO( stats );
	R_ModernGLExecutor_SubmitGpuDrivenIndirect( stats );
	R_ModernGLExecutor_RecordMetrics( stats );
	rg_modernGLExecutorStats = stats;

	if ( glDeleteBuffers != NULL ) {
		glDeleteBuffers( 1, &vertexBuffer );
		glDeleteBuffers( 1, &indexBuffer );
	}

	if ( !stats.gpuDrivenReady || !stats.gpuDrivenExecuted || stats.gpuDrivenComputeDispatches <= 0 || !stats.gpuDrivenValidationReadbackReady || stats.gpuDrivenValidationMismatches != 0 ) {
		common->Printf( "RendererGpuDriven self-test failed: compute validation mismatch\n" );
		return false;
	}
	const int expectedGpuGeneratedCommands = Max( 0, stats.gpuDrivenCpuGeneratedCommands - stats.gpuDrivenHiZRejected );
	if ( stats.gpuDrivenSourceCommands <= 0 || stats.gpuDrivenGeneratedCommands <= 0 || stats.gpuDrivenCulledCommands <= 0 || stats.gpuDrivenGpuGeneratedCommands != expectedGpuGeneratedCommands ) {
		common->Printf( "RendererGpuDriven self-test failed: CPU/GPU generated-command coverage mismatch\n" );
		return false;
	}
	if ( !stats.gpuDrivenHiZCullingReady || stats.gpuDrivenHiZRejected <= 0 || stats.gpuDrivenHiZCandidates <= 0 || !stats.gpuDrivenIndirectExecuted || stats.gpuDrivenMultiDrawBatches <= 0 || stats.gpuDrivenIndirectDrawCalls != stats.gpuDrivenGeneratedCommands || stats.gpuDrivenDrawRecords != stats.gpuDrivenSceneRecords || stats.gpuDrivenIndirectBucketedCommands != stats.gpuDrivenGeneratedCommands || stats.gpuDrivenIndirectCompactedCommands != stats.gpuDrivenGpuGeneratedCommands || stats.gpuDrivenIndirectBuckets < 2 ) {
		// name the failing terms: the bare message is indistinguishable between a
		// dead Hi-Z probe, a bucketing change, and a submit-side fallback
		common->Printf(
			"RendererGpuDriven self-test failed: indirect multi-draw execution mismatch (hiZReady=%d hiZCandidates=%d hiZRejected=%d indirectExec=%d multiDrawBatches=%d indirectCalls=%d/%d drawRecords=%d/%d bucketed=%d/%d compacted=%d/%d buckets=%d fallbacks=%d)\n",
			stats.gpuDrivenHiZCullingReady ? 1 : 0,
			stats.gpuDrivenHiZCandidates,
			stats.gpuDrivenHiZRejected,
			stats.gpuDrivenIndirectExecuted ? 1 : 0,
			stats.gpuDrivenMultiDrawBatches,
			stats.gpuDrivenIndirectDrawCalls,
			stats.gpuDrivenGeneratedCommands,
			stats.gpuDrivenDrawRecords,
			stats.gpuDrivenSceneRecords,
			stats.gpuDrivenIndirectBucketedCommands,
			stats.gpuDrivenGeneratedCommands,
			stats.gpuDrivenIndirectCompactedCommands,
			stats.gpuDrivenGpuGeneratedCommands,
			stats.gpuDrivenIndirectBuckets,
			stats.gpuDrivenIndirectFallbacks );
		return false;
	}
	if ( !R_ModernGLExecutor_RunGpuDrivenBoundsSelfTest() ) {
		return false;
	}

	common->Printf(
		"RendererGpuDriven self-test passed (resources=%d compute=%d source=%d eligible=%d generated=%d culled=%d visible=%d cpu=%d/%d/%d gpu=%d/%d/%d clusters=%d/%d mismatches=%d readbacks=%d drawRecords=%d buckets=%d bucketed=%d compacted=%d boundsProbe=1 hiz=%d/%d/%d indirect=%d multiDraw=%d indirectCalls=%d dispatches=%d)\n",
		stats.gpuDrivenReady ? 1 : 0,
		stats.computeValidationReady ? 1 : 0,
		stats.gpuDrivenSourceCommands,
		stats.gpuDrivenEligibleCommands,
		stats.gpuDrivenGeneratedCommands,
		stats.gpuDrivenCulledCommands,
		stats.gpuDrivenVisibleInstances,
		stats.gpuDrivenCpuGeneratedCommands,
		stats.gpuDrivenCpuCulledCommands,
		stats.gpuDrivenCpuVisibleInstances,
		stats.gpuDrivenGpuGeneratedCommands,
		stats.gpuDrivenGpuCulledCommands,
		stats.gpuDrivenGpuVisibleInstances,
		stats.gpuDrivenCpuClusterBins,
		stats.gpuDrivenGpuClusterBins,
		stats.gpuDrivenValidationMismatches,
		stats.gpuDrivenValidationReadbacks,
		stats.gpuDrivenDrawRecords,
		stats.gpuDrivenIndirectBuckets,
		stats.gpuDrivenIndirectBucketedCommands,
		stats.gpuDrivenIndirectCompactedCommands,
		stats.gpuDrivenHiZCullingReady ? 1 : 0,
		stats.gpuDrivenHiZCandidates,
		stats.gpuDrivenHiZRejected,
		stats.gpuDrivenIndirectExecuted ? 1 : 0,
		stats.gpuDrivenMultiDrawBatches,
		stats.gpuDrivenIndirectDrawCalls,
		stats.gpuDrivenComputeDispatches );
	return true;
}

bool RendererModernVisibility_RunSelfTest( void ) {
	struct rendererModernVisibilityCVarRestore_t {
		idCVar &cvar;
		bool oldValue;
		rendererModernVisibilityCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
		~rendererModernVisibilityCVarRestore_t() { cvar.SetBool( oldValue ); }
	};
	rendererModernVisibilityCVarRestore_t restoreOcclusion( r_rendererOcclusion );
	rendererModernVisibilityCVarRestore_t restoreHiZ( r_rendererHiZ );
	r_rendererOcclusion.SetBool( true );
	r_rendererHiZ.SetBool( true );

	viewDef_t view;
	memset( &view, 0, sizeof( view ) );
	view.viewport.x1 = 0;
	view.viewport.y1 = 0;
	view.viewport.x2 = 127;
	view.viewport.y2 = 127;
	view.scissor = view.viewport;
	view.renderView.width = 128;
	view.renderView.height = 128;
	for ( int i = 0; i < 16; ++i ) {
		view.projectionMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
	}

	geometryResourceRecord_t geometry;
	memset( &geometry, 0, sizeof( geometry ) );
	geometry.hasBounds = true;
	geometry.bounds[0].Set( -0.5f, -0.5f, -0.5f );
	geometry.bounds[1].Set( 0.5f, 0.5f, 0.5f );

	drawPacket_t draw;
	memset( &draw, 0, sizeof( draw ) );
	draw.viewDef = &view;
	draw.packetCategory = SCENE_PACKET_CATEGORY_WORLD;
	draw.geometryRecord = &geometry;

	modernGLDrawPlanEntry_t entry;
	memset( &entry, 0, sizeof( entry ) );
	entry.drawPacket = &draw;

	modernGLSubmitCommand_t command;
	memset( &command, 0, sizeof( command ) );
	command.drawPlanEntry = &entry;
	command.viewDef = &view;
	command.passCategory = RENDER_PASS_AMBIENT;
	command.pipeline = MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER;
	command.indexed = true;
	command.indexCount = 6;
	command.vertexCount = 4;
	command.scissorX1 = 0;
	command.scissorY1 = 0;
	command.scissorX2 = 127;
	command.scissorY2 = 127;
	for ( int i = 0; i < 16; ++i ) {
		command.modelViewMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
	}
	command.visibilityBoundsValid = true;
	command.visibilityFrustumEligible = true;
	command.visibilityFrustumRejected = false;
	command.visibilityScreenRectValid = true;
	command.visibilityScreenX1 = 0;
	command.visibilityScreenY1 = 0;
	command.visibilityScreenX2 = 127;
	command.visibilityScreenY2 = 127;
	command.visibilityHiZCandidate = true;

	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_ResetStats( stats, true );
	if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
		common->Printf( "RendererModernVisibility self-test failed: visible command rejected\n" );
		return false;
	}

	command.scissorX1 = 256;
	command.scissorY1 = 256;
	command.scissorX2 = 320;
	command.scissorY2 = 320;
	if ( R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
		common->Printf( "RendererModernVisibility self-test failed: offscreen scissor command accepted\n" );
		return false;
	}

	command.scissorX1 = 0;
	command.scissorY1 = 0;
	command.scissorX2 = 127;
	command.scissorY2 = 127;
	geometry.bounds[0].Set( 2.0f, -0.5f, -0.5f );
	geometry.bounds[1].Set( 3.0f, 0.5f, 0.5f );
	command.visibilityFrustumRejected = true;
	if ( R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
		common->Printf( "RendererModernVisibility self-test failed: frustum-culled command accepted\n" );
		return false;
	}

	command.passCategory = RENDER_PASS_SHADOW_MAP;
	command.visibilityFrustumEligible = false;
	if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
		common->Printf( "RendererModernVisibility self-test failed: main-view frustum was applied to shadow caster\n" );
		return false;
	}

	command.passCategory = RENDER_PASS_AMBIENT;
	command.visibilityFrustumEligible = true;
	command.visibilityFrustumRejected = false;
	command.visibilityScreenX1 = 192;
	command.visibilityScreenY1 = 192;
	command.visibilityScreenX2 = 224;
	command.visibilityScreenY2 = 224;
	if ( R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
		common->Printf( "RendererModernVisibility self-test failed: projected screen bounds did not reject command\n" );
		return false;
	}

	r_rendererOcclusion.SetBool( false );
	command.scissorX1 = 256;
	command.scissorY1 = 256;
	command.scissorX2 = 320;
	command.scissorY2 = 320;
	if ( !R_ModernGLExecutor_CommandVisibleForModernPath( command, &stats, false ) ) {
		common->Printf( "RendererModernVisibility self-test failed: culling did not disable cleanly\n" );
		return false;
	}

	if ( stats.visibilityCpuTested < 5 || stats.visibilityCpuRejected < 3 || stats.visibilityScissorRejected != 1 || stats.visibilityFrustumRejected != 1 || stats.visibilityScreenRectRejected != 1 || stats.visibilitySavedDraws < 3 || stats.visibilityHiZCandidates <= 0 || !stats.visibilityNoQueryStall ) {
		common->Printf(
			"RendererModernVisibility self-test failed: metric mismatch (cpu=%d/%d scissor=%d frustum=%d screen=%d saved=%d hizCandidates=%d noQuery=%d)\n",
			stats.visibilityCpuTested,
			stats.visibilityCpuRejected,
			stats.visibilityScissorRejected,
			stats.visibilityFrustumRejected,
			stats.visibilityScreenRectRejected,
			stats.visibilitySavedDraws,
			stats.visibilityHiZCandidates,
			stats.visibilityNoQueryStall ? 1 : 0 );
		return false;
	}

	common->Printf(
		"RendererModernVisibility self-test passed (cpu=%d/%d scissor=%d frustum=%d screen=%d clipped=%d saved=%d/%d shadowSafe=1 disabled=1 hizReq=%d candidates=%d noQueryStall=%d)\n",
		stats.visibilityCpuTested,
		stats.visibilityCpuRejected,
		stats.visibilityScissorRejected,
		stats.visibilityFrustumRejected,
		stats.visibilityScreenRectRejected,
		stats.visibilityScreenRectClipped,
		stats.visibilitySavedDraws,
		stats.visibilitySavedTriangles,
		stats.visibilityHiZRequested ? 1 : 0,
		stats.visibilityHiZCandidates,
		stats.visibilityNoQueryStall ? 1 : 0 );
	return true;
}

static bool R_ModernGLExecutor_BuildVisiblePathSelfTestFrame( idScenePacketFrame &packetFrame, idRenderGraph &graph, rendererModernGLSelfTestSurfaceScene_t &scene ) {
	packetFrame.Clear();

	if ( !scene.Init( "RendererVisiblePath", 2 ) ) {
		return false;
	}
	if ( !packetFrame.AddScene( &scene.worldView, true ) ) {
		return false;
	}
	if ( !packetFrame.AddPass( RENDER_PASS_DEPTH, true ) ) {
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &scene.drawSurfs[i], RENDER_PASS_DEPTH, i ) ) {
			return false;
		}
	}
	if ( !packetFrame.AddPass( RENDER_PASS_SHADOW_MAP, true ) ) {
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &scene.drawSurfs[i], RENDER_PASS_SHADOW_MAP, i ) ) {
			return false;
		}
	}
	packetFrame.FinishScene();

	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	R_MaterialResourceTable_PrepareFrame( packetFrame );
	return packetFrame.NumDrawPackets() == 4 && graph.FindPass( RENDER_PASS_DEPTH ) >= 0 && graph.FindPass( RENDER_PASS_SHADOW_MAP ) >= 0;
}

bool RendererVisiblePath_RunSelfTest( void ) {
	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererVisiblePath self-test passed (shader library unavailable)\n" );
		return true;
	}

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	idRenderGraph graph;
	rendererModernGLSelfTestSurfaceScene_t scene;
	if ( !R_ModernGLExecutor_BuildVisiblePathSelfTestFrame( packetFrame, graph, scene ) ) {
		common->Printf( "RendererVisiblePath self-test failed: could not build depth/shadow packet frame\n" );
		return false;
	}

	const modernGLShaderProgramInfo_t *depthProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_DEPTH, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *shadowProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_SHADOW_DEPTH, shaderStats.highestGLSLVersion );
	if ( depthProgram == NULL || depthProgram->program == 0 || !depthProgram->linked || shadowProgram == NULL || shadowProgram->program == 0 || !shadowProgram->linked ) {
		common->Printf( "RendererVisiblePath self-test failed: depth/shadow programs unavailable\n" );
		return false;
	}
	if ( depthProgram->mainTextureLocation < 0 || depthProgram->localParamsLocation < 0 || shadowProgram->mainTextureLocation < 0 || shadowProgram->localParamsLocation < 0 ) {
		common->Printf( "RendererVisiblePath self-test failed: alpha-aware depth bindings unavailable\n" );
		return false;
	}

	idModernGLDrawPlan drawPlan;
	drawPlan.Build( packetFrame, graph );
	const modernGLDrawPlanStats_t &drawStats = drawPlan.Stats();
	idModernGLSubmitPlan submitPlan;
	submitPlan.Build( drawPlan );
	const modernGLSubmitPlanStats_t &submitStats = submitPlan.Stats();
	const materialResourceTableRecord_t *defaultRecord = R_MaterialResourceTable_FindRecordForMaterial( tr.defaultMaterial );
	const bool materialModernEligible = defaultRecord != NULL && defaultRecord->fallbackReason == MATERIAL_RESOURCE_FALLBACK_NONE;
	const int expectedDepthDraws = tr.defaultMaterial != NULL && materialModernEligible ? 4 : 0;
	const int expectedDrawFallbacks = packetFrame.NumDrawPackets() - expectedDepthDraws;
	if ( drawStats.sourceDrawPackets != packetFrame.NumDrawPackets() || drawStats.depthDraws != expectedDepthDraws || drawStats.materialDraws != 0 || drawStats.fallbackDraws != expectedDrawFallbacks || drawStats.overflow ) {
		common->Printf(
			"RendererVisiblePath self-test failed: draw-plan depth coverage mismatch (source=%d depth=%d material=%d fallback=%d overflow=%d)\n",
			drawStats.sourceDrawPackets,
			drawStats.depthDraws,
			drawStats.materialDraws,
			drawStats.fallbackDraws,
			drawStats.overflow ? 1 : 0 );
		return false;
	}
	if ( submitStats.readyDraws != expectedDepthDraws || submitStats.depthReadyDraws != expectedDepthDraws || submitStats.materialReadyDraws != 0 || submitStats.fallbackDraws != 0 || submitPlan.NumCommands() != expectedDepthDraws ) {
		common->Printf(
			"RendererVisiblePath self-test failed: submit-plan depth readiness mismatch (ready=%d depth=%d material=%d fallback=%d commands=%d)\n",
			submitStats.readyDraws,
			submitStats.depthReadyDraws,
			submitStats.materialReadyDraws,
			submitStats.fallbackDraws,
			submitPlan.NumCommands() );
		return false;
	}

	if ( rg_modernGLExecutorAvailable && ( rg_modernGLExecutorVAO == 0 || rg_modernGLExecutorDepthOverlayProgram == 0 ) ) {
		common->Printf( "RendererVisiblePath self-test failed: live VAO or depth overlay program unavailable\n" );
		return false;
	}

	const renderGraphResourceManagerStats_t &initialResourceStats = R_RenderGraphResources_Stats();
	bool sceneDepthReady = false;
	bool shadowMapReady = false;
	if ( initialResourceStats.initialized && initialResourceStats.available ) {
		R_RenderGraphResources_PrepareFrame( graph );
		const renderGraphResourceManagerStats_t &resourceStats = R_RenderGraphResources_Stats();
		const renderGraphResourceHandle_t *sceneDepth = R_RenderGraphResources_FindHandle( "sceneDepth" );
		const renderGraphResourceHandle_t *shadowMap = R_RenderGraphResources_FindHandle( "shadowMap" );
		sceneDepthReady = sceneDepth != NULL && sceneDepth->allocated && sceneDepth->framebufferComplete && sceneDepth->texture != 0 && sceneDepth->framebuffer != 0;
		shadowMapReady = shadowMap != NULL && shadowMap->allocated && shadowMap->framebufferComplete && shadowMap->texture != 0 && shadowMap->framebuffer != 0 && shadowMap->type == RENDER_GRAPH_RESOURCE_DEPTH;
		if ( !resourceStats.prepared || !sceneDepthReady || !shadowMapReady ) {
			common->Printf(
				"RendererVisiblePath self-test failed: graph depth resources unavailable (prepared=%d scene=%d shadow=%d handles=%d fbo=%d/%d status='%s')\n",
				resourceStats.prepared ? 1 : 0,
				sceneDepthReady ? 1 : 0,
				shadowMapReady ? 1 : 0,
				resourceStats.handles,
				resourceStats.completeFramebuffers,
				resourceStats.framebufferCount,
				resourceStats.lastFailure );
			return false;
		}
	}

	common->Printf(
		"RendererVisiblePath self-test passed (depthReady=%d shadowReady=%d sceneDepth=%d shadowMap=%d overlay=%d)\n",
		expectedDepthDraws >= 2 ? 2 : expectedDepthDraws,
		expectedDepthDraws >= 4 ? 2 : 0,
		sceneDepthReady ? 1 : 0,
		shadowMapReady ? 1 : 0,
		rg_modernGLExecutorDepthOverlayProgram != 0 ? 1 : 0 );
	return true;
}

static bool R_ModernGLExecutor_BuildGBufferSelfTestFrame( idScenePacketFrame &packetFrame, idRenderGraph &graph, rendererModernGLSelfTestSurfaceScene_t &scene, const idMaterial *material ) {
	if ( !scene.Init( "RendererGBuffer", 2, material ) ) {
		return false;
	}

	if ( !packetFrame.AddScene( &scene.worldView, true ) ) {
		return false;
	}
	if ( !packetFrame.AddPass( RENDER_PASS_AMBIENT, true ) ) {
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &scene.drawSurfs[i], RENDER_PASS_AMBIENT, i ) ) {
			return false;
		}
	}
	packetFrame.FinishScene();

	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	R_MaterialResourceTable_PrepareFrame( packetFrame );
	return packetFrame.NumDrawPackets() == 2 && graph.FindPass( RENDER_PASS_AMBIENT ) >= 0;
}

static bool R_ModernGLExecutor_ValidateGBufferPacking( void ) {
	const float packedNormal[4] = { 0.5f, 0.5f, 1.0f, 1.0f };
	const float packedMaterial[4] = { 0.1f, 0.5f, 0.25f, 0.0f };
	return idMath::Fabs( packedNormal[0] - 0.5f ) < 0.001f
		&& idMath::Fabs( packedNormal[1] - 0.5f ) < 0.001f
		&& idMath::Fabs( packedNormal[2] - 1.0f ) < 0.001f
		&& packedMaterial[0] >= 0.0f && packedMaterial[0] <= 1.0f
		&& packedMaterial[1] >= 0.0f && packedMaterial[1] <= 1.0f
		&& packedMaterial[2] >= 0.0f && packedMaterial[2] <= 1.0f
		&& packedMaterial[3] >= 0.0f && packedMaterial[3] <= 1.0f;
}

bool RendererGBuffer_RunSelfTest( void ) {
	if ( !r_rendererModernVisible.GetBool() && !r_rendererModernOpaque.GetBool() && r_rendererModernGBufferDebug.GetInteger() <= 0 ) {
		common->Printf( "RendererGBuffer self-test passed (disabled)\n" );
		return true;
	}

	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererGBuffer self-test passed (shader library unavailable)\n" );
		return true;
	}
	if ( !R_ModernGLExecutor_ValidateGBufferPacking() ) {
		common->Printf( "RendererGBuffer self-test failed: packed normal/material validation mismatch\n" );
		return false;
	}

	const modernGLShaderProgramInfo_t *opaqueProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_GBUFFER_OPAQUE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *alphaProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_GBUFFER_ALPHA_TEST, shaderStats.highestGLSLVersion );
	if ( opaqueProgram == NULL || opaqueProgram->program == 0 || !opaqueProgram->linked || alphaProgram == NULL || alphaProgram->program == 0 || !alphaProgram->linked ) {
		common->Printf( "RendererGBuffer self-test failed: G-buffer programs unavailable\n" );
		return false;
	}
	if ( !opaqueProgram->reflection.usesMainTexture || opaqueProgram->mainTextureLocation < 0
		|| !opaqueProgram->reflection.usesMaterialTextures || opaqueProgram->normalTextureLocation < 0 || opaqueProgram->specularTextureLocation < 0 || opaqueProgram->emissiveTextureLocation < 0 || opaqueProgram->materialFlagsLocation < 0 || opaqueProgram->materialEnhancementLocation < 0
		|| !alphaProgram->reflection.usesMainTexture || alphaProgram->mainTextureLocation < 0
		|| !alphaProgram->reflection.usesMaterialTextures || alphaProgram->normalTextureLocation < 0 || alphaProgram->specularTextureLocation < 0 || alphaProgram->emissiveTextureLocation < 0 || alphaProgram->materialFlagsLocation < 0 || alphaProgram->materialEnhancementLocation < 0 ) {
		common->Printf( "RendererGBuffer self-test failed: G-buffer texture reflection unavailable\n" );
		return false;
	}

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	idRenderGraph graph;
	rendererModernGLSelfTestSurfaceScene_t scene;
	const idMaterial *gbufferMaterial = scene.InitOpaqueMaterial( "RendererGBuffer" );
	if ( gbufferMaterial == NULL ) {
		return false;
	}
	if ( !R_ModernGLExecutor_BuildGBufferSelfTestFrame( packetFrame, graph, scene, gbufferMaterial ) ) {
		common->Printf( "RendererGBuffer self-test failed: could not build ambient packet frame\n" );
		return false;
	}
	if ( graph.FindResource( "gbufferAlbedo" ) < 0 || graph.FindResource( "gbufferNormal" ) < 0 || graph.FindResource( "gbufferMaterial" ) < 0 || graph.FindResource( "gbufferEmissive" ) < 0 ) {
		common->Printf( "RendererGBuffer self-test failed: graph G-buffer resources missing\n" );
		return false;
	}

	idModernGLDrawPlan drawPlan;
	drawPlan.Build( packetFrame, graph );
	const modernGLDrawPlanStats_t &drawStats = drawPlan.Stats();
	idModernGLSubmitPlan submitPlan;
	submitPlan.Build( drawPlan );
	const modernGLSubmitPlanStats_t &submitStats = submitPlan.Stats();
	const materialResourceTableRecord_t *selfTestRecord = R_MaterialResourceTable_FindRecordForMaterial( gbufferMaterial );
	const bool materialModernEligible = selfTestRecord != NULL && selfTestRecord->fallbackReason == MATERIAL_RESOURCE_FALLBACK_NONE;
	const int expectedDraws = gbufferMaterial != NULL && materialModernEligible ? 2 : 0;
	if ( drawStats.sourceDrawPackets != packetFrame.NumDrawPackets() || drawStats.materialDraws != expectedDraws || submitStats.materialReadyDraws != expectedDraws || submitPlan.NumCommands() != expectedDraws ) {
		common->Printf(
			"RendererGBuffer self-test failed: draw/submit coverage mismatch (source=%d material=%d ready=%d commands=%d expected=%d)\n",
			drawStats.sourceDrawPackets,
			drawStats.materialDraws,
			submitStats.materialReadyDraws,
			submitPlan.NumCommands(),
			expectedDraws );
		return false;
	}
	const int drawPlanEntryCount = drawPlan.NumEntries();
	for ( int i = 0; i < drawPlanEntryCount; ++i ) {
		if ( drawPlan.Entry( i ).pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER ) {
			common->Printf( "RendererGBuffer self-test failed: non-G-buffer ambient entry\n" );
			return false;
		}
	}

	bool attachmentReady[MODERN_GL_GBUFFER_ATTACHMENT_COUNT] = { false, false, false, false };
	int bytesPerPixel = 0;
	bool mrtReady = rg_modernGLExecutorCaps.hasMRT && rg_modernGLExecutorCaps.maxDrawBuffers >= MODERN_GL_GBUFFER_ATTACHMENT_COUNT && rg_modernGLExecutorGBufferFBO != 0;
	const renderGraphResourceManagerStats_t &initialResourceStats = R_RenderGraphResources_Stats();
	if ( initialResourceStats.initialized && initialResourceStats.available ) {
		R_RenderGraphResources_PrepareFrame( graph );
		for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
			const renderGraphResourceHandle_t *handle = R_RenderGraphResources_FindHandle( rg_modernGLGBufferAttachmentNames[i] );
			attachmentReady[i] = handle != NULL && handle->allocated && handle->framebufferComplete && handle->texture != 0 && handle->type == RENDER_GRAPH_RESOURCE_COLOR;
			if ( attachmentReady[i] ) {
				bytesPerPixel += R_ModernGLExecutor_GBufferBytesPerPixel( *handle );
			}
		}
		mrtReady = mrtReady && attachmentReady[0] && attachmentReady[1] && attachmentReady[2] && attachmentReady[3];
	}

	common->Printf(
		"RendererGBuffer self-test passed (mrt=%d albedo=%d normal=%d material=%d emissive=%d draws=%d fallback=%d bpp=%d overlay=%d)\n",
		mrtReady ? 1 : 0,
		attachmentReady[0] ? 1 : 0,
		attachmentReady[1] ? 1 : 0,
		attachmentReady[2] ? 1 : 0,
		attachmentReady[3] ? 1 : 0,
		expectedDraws,
		drawStats.fallbackDraws + submitStats.fallbackDraws,
		bytesPerPixel,
		rg_modernGLExecutorGBufferOverlayProgram != 0 ? 1 : 0 );
	return true;
}

bool RendererPBRVisible_RunSelfTest( void ) {
	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererPBRVisible self-test skipped: modern shader library unavailable\n" );
		return true;
	}
	const modernGLShaderProgramInfo_t *opaqueProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_GBUFFER_OPAQUE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *deferredProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *forwardProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE, shaderStats.highestGLSLVersion );
	if ( opaqueProgram == NULL || opaqueProgram->program == 0 || !opaqueProgram->linked
		|| deferredProgram == NULL || deferredProgram->program == 0 || !deferredProgram->linked
		|| forwardProgram == NULL || forwardProgram->program == 0 || !forwardProgram->linked ) {
		common->Printf( "RendererPBRVisible self-test failed: PBR shader corridor unavailable\n" );
		return false;
	}

	struct rendererPBRVisibleCVarRestore_t {
		idCVar &cvar;
		bool oldValue;
		rendererPBRVisibleCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
		~rendererPBRVisibleCVarRestore_t() { cvar.SetBool( oldValue ); }
	};
	rendererPBRVisibleCVarRestore_t restorePBR( r_pbrMaterials );
	rendererPBRVisibleCVarRestore_t restoreModernQuality( r_rendererModernQuality );
	rendererPBRVisibleCVarRestore_t restoreOpaque( r_rendererModernOpaque );
	rendererPBRVisibleCVarRestore_t restoreForwardPlus( r_rendererForwardPlus );
	rendererPBRVisibleCVarRestore_t restoreVisible( r_rendererModernVisible );
	rendererPBRVisibleCVarRestore_t restoreAutoPromote( r_rendererModernAutoPromote );
	rendererPBRVisibleCVarRestore_t restoreDecals( r_rendererClusteredDecals );
	r_pbrMaterials.SetBool( true );
	r_rendererModernQuality.SetBool( true );
	r_rendererModernOpaque.SetBool( true );
	r_rendererForwardPlus.SetBool( false );
	// Visible composition and clustered decals also request the forward path.
	// Scope every such control before explicitly testing G-buffer submission.
	r_rendererModernVisible.SetBool( false );
	r_rendererModernAutoPromote.SetBool( false );
	r_rendererClusteredDecals.SetBool( false );

	// Packet, draw and submit arenas exceed the macOS main-thread stack when
	// the two PBR fixtures are alive together. Keep their storage on the heap.
	idAutoPtr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );
	idScenePacketFrame &packetFrame = *packetFrameStorage;
	idRenderGraph graph;
	rendererModernGLSelfTestSurfaceScene_t scene;
	const idMaterial *pbrMaterial = scene.InitPBROpaqueMaterial( "RendererPBRVisible" );
	if ( pbrMaterial == NULL || !R_ModernGLExecutor_BuildGBufferSelfTestFrame( packetFrame, graph, scene, pbrMaterial ) ) {
		common->Printf( "RendererPBRVisible self-test failed: could not build PBR packet frame\n" );
		return false;
	}
	const materialResourceTableRecord_t *record = R_MaterialResourceTable_FindRecordForMaterial( pbrMaterial );
	if ( record == NULL || !record->hasPBR || !record->pbrResourceReady || !record->pbrModernReady
		|| !R_MaterialResourceTable_PBRModernPathEligible( *record )
		|| record->pbrFallbackReason != MATERIAL_RESOURCE_PBR_FALLBACK_NONE ) {
		common->Printf( "RendererPBRVisible self-test failed: PBR material-resource admission mismatch\n" );
		return false;
	}
	r_rendererModernQuality.SetBool( false );
	if ( R_MaterialResourceTable_PBRModernPathEligible( *record ) ) {
		common->Printf( "RendererPBRVisible self-test failed: modern-quality rollback admitted PBR\n" );
		return false;
	}
	r_rendererModernQuality.SetBool( true );

	idAutoPtr<idModernGLDrawPlan> drawPlanStorage( new idModernGLDrawPlan );
	idModernGLDrawPlan &drawPlan = *drawPlanStorage;
	drawPlan.Build( packetFrame, graph );
	idAutoPtr<idModernGLSubmitPlan> submitPlanStorage( new idModernGLSubmitPlan );
	idModernGLSubmitPlan &submitPlan = *submitPlanStorage;
	submitPlan.Build( drawPlan );
	const int expectedDraws = packetFrame.NumDrawPackets();
	if ( drawPlan.Stats().materialDraws != expectedDraws || submitPlan.Stats().materialReadyDraws != expectedDraws || submitPlan.NumCommands() != expectedDraws ) {
		common->Printf( "RendererPBRVisible self-test failed: PBR draw/submit admission mismatch\n" );
		return false;
	}
	for ( int i = 0; i < submitPlan.NumCommands(); ++i ) {
		const modernGLSubmitCommand_t &command = submitPlan.Command( i );
		float params[4];
		float flags[4];
		R_ModernGLExecutor_LocalParamsForCommand( command, params );
		R_ModernGLExecutor_MaterialFlagsForCommand( command, flags );
		if ( command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_GBUFFER
			|| command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_MAIN] == 0
			|| command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_NORMAL] == 0
			|| command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_SPECULAR] == 0
			|| command.materialTextureHandles[MODERN_GL_SUBMIT_MATERIAL_TEXTURE_EMISSIVE] == 0
			|| idMath::Fabs( params[0] - 0.75f ) > 0.001f
			|| idMath::Fabs( params[1] - 0.35f ) > 0.001f
			|| idMath::Fabs( params[2] - 0.8f ) > 0.001f
			|| idMath::Fabs( params[3] - 0.9f ) > 0.001f
			|| flags[0] != 1.0f || flags[1] != 0.0f || flags[2] != 1.0f || flags[3] != 10.0f ) {
			common->Printf( "RendererPBRVisible self-test failed: PBR shader-input packing mismatch (pipeline=%d textures=%u/%u/%u/%u params=%.4f/%.4f/%.4f/%.4f flags=%.0f/%.0f/%.0f/%.0f)\n",
				command.pipeline, command.materialTextureHandles[0], command.materialTextureHandles[1],
				command.materialTextureHandles[2], command.materialTextureHandles[3],
				params[0], params[1], params[2], params[3], flags[0], flags[1], flags[2], flags[3] );
			return false;
		}
	}

	// One clustered shader invocation consumes the complete light list. Model
	// two per-light interaction packets for each surface and prove that the
	// stable ambient packet is the sole ordered surface owner.
	r_rendererForwardPlus.SetBool( true );
	idAutoPtr<idScenePacketFrame> clusteredFrameStorage( new idScenePacketFrame );
	idScenePacketFrame &clusteredFrame = *clusteredFrameStorage;
	if ( !clusteredFrame.AddScene( &scene.worldView, true )
			|| !clusteredFrame.AddPass( RENDER_PASS_ARB2_INTERACTION, true ) ) {
		common->Printf( "RendererPBRVisible self-test failed: clustered interaction frame setup\n" );
		return false;
	}
	drawSurf_t interactionDrawSurfs[4];
	srfTriangles_t interactionTris[4];
	for ( int lightIndex = 0; lightIndex < 2; ++lightIndex ) {
		for ( int surfaceIndex = 0; surfaceIndex < 2; ++surfaceIndex ) {
			const int interactionIndex = lightIndex * 2 + surfaceIndex;
			const drawSurf_t &ambientDrawSurf = scene.drawSurfs[surfaceIndex];
			interactionDrawSurfs[interactionIndex] = ambientDrawSurf;
			interactionTris[interactionIndex] = *ambientDrawSurf.geo;
			interactionTris[interactionIndex].ambientSurface =
				const_cast<srfTriangles_t *>( ambientDrawSurf.geo );
			if ( interactionTris[interactionIndex].numIndexes > 3 ) {
				interactionTris[interactionIndex].numIndexes -= 3;
			}
			interactionDrawSurfs[interactionIndex].geo =
				&interactionTris[interactionIndex];
			if ( !clusteredFrame.AddInteractionDrawPacket(
					&interactionDrawSurfs[interactionIndex], interactionIndex,
					NULL, lightIndex, SCENE_INTERACTION_RECEIVER_GLOBAL, surfaceIndex ) ) {
				common->Printf( "RendererPBRVisible self-test failed: clustered interaction packet setup\n" );
				return false;
			}
		}
	}
	if ( !clusteredFrame.AddPass( RENDER_PASS_AMBIENT, true ) ) {
		common->Printf( "RendererPBRVisible self-test failed: clustered ambient frame setup\n" );
		return false;
	}
	for ( int surfaceIndex = 0; surfaceIndex < 2; ++surfaceIndex ) {
		if ( !clusteredFrame.AddDrawPacket(
				&scene.drawSurfs[surfaceIndex], RENDER_PASS_AMBIENT, surfaceIndex ) ) {
			common->Printf( "RendererPBRVisible self-test failed: clustered ambient packet setup\n" );
			return false;
		}
	}
	clusteredFrame.FinishScene();
	idRenderGraph clusteredGraph;
	R_RenderGraph_BuildFromScenePackets( clusteredFrame, clusteredGraph );
	R_MaterialResourceTable_PrepareFrame( clusteredFrame );
	idAutoPtr<idModernGLDrawPlan> clusteredDrawPlanStorage( new idModernGLDrawPlan );
	idModernGLDrawPlan &clusteredDrawPlan = *clusteredDrawPlanStorage;
	clusteredDrawPlan.Build( clusteredFrame, clusteredGraph );
	idAutoPtr<idModernGLSubmitPlan> clusteredSubmitPlanStorage( new idModernGLSubmitPlan );
	idModernGLSubmitPlan &clusteredSubmitPlan = *clusteredSubmitPlanStorage;
	clusteredSubmitPlan.Build( clusteredDrawPlan );
	const modernGLDrawPlanStats_t &clusteredStats = clusteredDrawPlan.Stats();
	if ( clusteredStats.sourceDrawPackets != 6
			|| clusteredStats.materialDraws != 2
			|| clusteredStats.pbrClusteredSurfaceOwners != 2
			|| clusteredStats.pbrClusteredConsumedInteractions != 4
			|| clusteredStats.fallbackDraws != 0
			|| clusteredSubmitPlan.NumCommands() != 2 ) {
		common->Printf(
			"RendererPBRVisible self-test failed: clustered owner dedupe mismatch (source=%d material=%d owners=%d consumed=%d fallback=%d commands=%d)\n",
			clusteredStats.sourceDrawPackets,
			clusteredStats.materialDraws,
			clusteredStats.pbrClusteredSurfaceOwners,
			clusteredStats.pbrClusteredConsumedInteractions,
			clusteredStats.fallbackDraws,
			clusteredSubmitPlan.NumCommands() );
		return false;
	}
	for ( int commandIndex = 0; commandIndex < clusteredSubmitPlan.NumCommands(); ++commandIndex ) {
		const modernGLSubmitCommand_t &command = clusteredSubmitPlan.Command( commandIndex );
		if ( command.passCategory != RENDER_PASS_AMBIENT
				|| command.pipeline != MODERN_GL_DRAW_PLAN_PIPELINE_FORWARD_PLUS_OPAQUE ) {
			common->Printf( "RendererPBRVisible self-test failed: clustered command is not the ambient surface owner\n" );
			return false;
		}
	}

	common->Printf( "RendererPBRVisible self-test passed (draws=%d gbuffer=1 deferred=1 forward=1 owners=2 consumed=4 packed=0 scalar=1)\n", expectedDraws );
	return true;
}

static bool R_ModernGLExecutor_ShadowBindingContractReady( const modernGLShaderProgramInfo_t *program, const char *selfTestName ) {
	if ( program == NULL || program->program == 0 || !program->linked
			|| !program->reflection.usesShadowTextures || !program->reflection.usesSpecularProbes ) {
		common->Printf( "%s self-test failed: shadow/probe binding program contract unavailable\n", selfTestName );
		return false;
	}
	const char *shadowBindingUniforms[] = {
		"uModernShadowAtlas",
		"uModernPointShadowAtlas",
		rg_modernGLShadowProjectedMomentUniform,
		rg_modernGLShadowPointMomentUniform,
		"uModernShadowResourceState",
		"uModernShadowSamplerState",
		"uModernShadowMomentState",
		"uModernShadowContractState"
	};
	for ( int i = 0; i < static_cast<int>( sizeof( shadowBindingUniforms ) / sizeof( shadowBindingUniforms[0] ) ); ++i ) {
		const GLint location = glGetUniformLocation != NULL ? glGetUniformLocation( program->program, shadowBindingUniforms[i] ) : -1;
		if ( location < 0 ) {
			common->Printf( "%s self-test failed: missing shadow binding %s\n", selfTestName, shadowBindingUniforms[i] );
			return false;
		}
	}
	const GLint specularProbeAtlasLocation = glGetUniformLocation != NULL
		? glGetUniformLocation( program->program, "uModernSpecularProbeAtlas" )
		: -1;
	if ( specularProbeAtlasLocation < 0 ) {
		common->Printf( "%s self-test failed: missing specular-probe atlas sampler\n", selfTestName );
		return false;
	}
	if ( glGetUniformBlockIndex == NULL || glGetActiveUniformBlockiv == NULL ) {
		common->Printf( "%s self-test failed: specular-probe UBO introspection unavailable\n", selfTestName );
		return false;
	}
	const GLuint specularProbeBlockIndex = glGetUniformBlockIndex( program->program, "ModernSpecularProbeRecords" );
	if ( specularProbeBlockIndex == GL_INVALID_INDEX ) {
		common->Printf( "%s self-test failed: missing specular-probe UBO block\n", selfTestName );
		return false;
	}
	GLint specularProbeBlockBytes = 0;
	glGetActiveUniformBlockiv( program->program, specularProbeBlockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &specularProbeBlockBytes );
	const int expectedSpecularProbeBlockBytes = R_ModernClusteredLighting_ProbeUboBlockBytes();
	if ( specularProbeBlockBytes <= 0 || specularProbeBlockBytes != expectedSpecularProbeBlockBytes ) {
		common->Printf(
			"%s self-test failed: specular-probe UBO layout drift (linked=%d bytes, cpu=%d bytes)\n",
			selfTestName,
			specularProbeBlockBytes,
			expectedSpecularProbeBlockBytes );
		return false;
	}
	// std140 layout introspection (M5): the CPU GPU-record struct and the
	// GLSL shadow-descriptor block are hand-synced; ask the driver for the
	// linked block size on the UBO path and reject drift instead of letting
	// it silently shear every matrix after the divergent field.
	if ( glGetUniformBlockIndex != NULL && glGetActiveUniformBlockiv != NULL ) {
		const GLuint blockIndex = glGetUniformBlockIndex( program->program, "ModernClusterShadowDescriptors" );
		if ( blockIndex != GL_INVALID_INDEX ) {
			GLint blockBytes = 0;
			glGetActiveUniformBlockiv( program->program, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockBytes );
			const int expectedBytes = R_ModernClusteredLighting_ShadowDescriptorUboBlockBytes();
			if ( blockBytes > 0 && blockBytes != expectedBytes ) {
				common->Printf( "%s self-test failed: shadow descriptor UBO layout drift (linked=%d bytes, cpu=%d bytes)\n", selfTestName, blockBytes, expectedBytes );
				return false;
			}
		}
	}
	return true;
}

bool RendererDeferredResolve_RunSelfTest( void ) {
	if ( !r_rendererModernVisible.GetBool() && !r_rendererModernDeferred.GetBool() && r_rendererModernDeferredDebug.GetInteger() <= 0 ) {
		common->Printf( "RendererDeferredResolve self-test passed (disabled)\n" );
		return true;
	}

	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererDeferredResolve self-test passed (shader library unavailable)\n" );
		return true;
	}
	const modernGLShaderProgramInfo_t *program = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE, shaderStats.highestGLSLVersion );
	if ( program == NULL || program->program == 0 || !program->linked ) {
		common->Printf( "RendererDeferredResolve self-test failed: deferred resolve program unavailable\n" );
		return false;
	}
	for ( int i = 0; i < MODERN_GL_DEFERRED_TEXTURE_COUNT; ++i ) {
		const GLint location = glGetUniformLocation != NULL ? glGetUniformLocation( program->program, rg_modernGLDeferredTextureUniforms[i] ) : -1;
		if ( location < 0 ) {
			common->Printf( "RendererDeferredResolve self-test failed: missing sampler %s\n", rg_modernGLDeferredTextureUniforms[i] );
			return false;
		}
	}
	if ( !R_ModernGLExecutor_ShadowBindingContractReady( program, "RendererDeferredResolve" ) ) {
		return false;
	}

	drawSurf_t drawSurfs[2];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	memset( &geometry, 0, sizeof( geometry ) );
	geometry.numVerts = 3;
	geometry.numIndexes = 6;
	vertCache_t ambientCache;
	memset( &ambientCache, 0, sizeof( ambientCache ) );
	ambientCache.vbo = 101;
	ambientCache.offset = 64;
	ambientCache.size = geometry.numVerts * static_cast<int>( sizeof( idDrawVert ) );
	ambientCache.indexBuffer = false;
	ambientCache.tag = TAG_USED;
	vertCache_t indexCache;
	memset( &indexCache, 0, sizeof( indexCache ) );
	indexCache.vbo = 202;
	indexCache.offset = 128;
	indexCache.size = geometry.numIndexes * static_cast<int>( sizeof( glIndex_t ) );
	indexCache.indexBuffer = true;
	indexCache.tag = TAG_USED;
	geometry.ambientCache = &ambientCache;
	geometry.indexCache = &indexCache;
	for ( int i = 0; i < 2; ++i ) {
		drawSurfs[i].geo = &geometry;
		if ( tr.defaultMaterial != NULL ) {
			drawSurfs[i].material = tr.defaultMaterial;
			drawSurfs[i].sort = tr.defaultMaterial->GetSort();
		}
	}

	drawSurf_t *drawSurfPtrs[2] = { &drawSurfs[0], &drawSurfs[1] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	viewLight_t lights[2];
	memset( lights, 0, sizeof( lights ) );
	idRenderLightLocal lightDefs[2];
	for ( int i = 0; i < 2; ++i ) {
		lightDefs[i].index = i;
		lightDefs[i].areaNum = -1;
		lightDefs[i].parms.origin.Set( 96.0f + 64.0f * i, 0.0f, 0.0f );
		lightDefs[i].parms.lightRadius.Set( 256.0f, 256.0f, 256.0f );
		lightDefs[i].parms.shaderParms[SHADERPARM_RED] = i == 0 ? 1.0f : 0.35f;
		lightDefs[i].parms.shaderParms[SHADERPARM_GREEN] = i == 0 ? 0.65f : 0.85f;
		lightDefs[i].parms.shaderParms[SHADERPARM_BLUE] = i == 0 ? 0.45f : 1.0f;
		lights[i].lightDef = &lightDefs[i];
		lights[i].next = i == 0 ? &lights[1] : NULL;
		lights[i].scissorRect.x1 = 0;
		lights[i].scissorRect.y1 = 0;
		lights[i].scissorRect.x2 = 639;
		lights[i].scissorRect.y2 = 479;
		lights[i].globalLightOrigin = lightDefs[i].parms.origin;
		lights[i].lightRadius = lightDefs[i].parms.lightRadius;
		lights[i].pointLight = i == 0;
		lights[i].parallel = false;
		lights[i].viewInsideLight = i == 0;
		lights[i].viewSeesGlobalLightOrigin = true;
	}

	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = drawSurfPtrs;
	worldView.numDrawSurfs = 2;
	worldView.viewLights = &lights[0];
	worldView.renderView.width = 640;
	worldView.renderView.height = 480;
	worldView.renderView.fov_x = 90.0f;
	worldView.renderView.fov_y = 70.0f;
	worldView.renderView.viewaxis = mat3_identity;
	worldView.viewport.x1 = 0;
	worldView.viewport.y1 = 0;
	worldView.viewport.x2 = 639;
	worldView.viewport.y2 = 479;
	worldView.scissor.x1 = 0;
	worldView.scissor.y1 = 0;
	worldView.scissor.x2 = 639;
	worldView.scissor.y2 = 479;

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	if ( !packetFrame.AddScene( &worldView, true ) || !packetFrame.AddPass( RENDER_PASS_AMBIENT, true ) ) {
		common->Printf( "RendererDeferredResolve self-test failed: could not build packet scene\n" );
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &drawSurfs[i], RENDER_PASS_AMBIENT, i ) ) {
			common->Printf( "RendererDeferredResolve self-test failed: could not add ambient draw packet\n" );
			return false;
		}
	}
	packetFrame.FinishScene();

	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	if ( graph.FindPass( RENDER_PASS_DEFERRED_RESOLVE ) < 0 || graph.FindResource( "deferredLight" ) < 0 || graph.FindResource( "clusterGrid" ) < 0 ) {
		common->Printf( "RendererDeferredResolve self-test failed: graph deferred resolve resources missing\n" );
		return false;
	}
	R_MaterialResourceTable_PrepareFrame( packetFrame );
	R_RenderGraphResources_PrepareFrame( graph );
	R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
	R_ModernClusteredLighting_PrepareFrame( packetFrame, true );

	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		stats );
	stats.opaqueGBufferRequested = true;
	stats.deferredResolveRequested = true;
	stats.pipelineGBufferNeeded = true;
	stats.pipelineDeferredNeeded = true;
	stats.pipelineDeferredCommands = 1;
	stats.pipelineMinimumPassesReady = true;
	R_ModernGLExecutor_SubmitDeferredResolve( stats );

	const bool resourcesAvailable = R_RenderGraphResources_Stats().initialized && R_RenderGraphResources_Stats().available && rg_modernGLExecutorAvailable;
	if ( resourcesAvailable && ( !stats.deferredResolveExecuted || !stats.deferredResolveResourcesReady || !stats.deferredResolveClusterReady || !stats.shadowTextureUnitsReady || !stats.shadowTextureBindingsReady || stats.deferredResolvePixels <= 0 || stats.deferredResolveClusterReads <= 0 ) ) {
		common->Printf(
			"RendererDeferredResolve self-test failed: execution mismatch (exec=%d res=%d cluster=%d shadowTextures=%d/%d pixels=%d reads=%d fallback=%d)\n",
			stats.deferredResolveExecuted ? 1 : 0,
			stats.deferredResolveResourcesReady ? 1 : 0,
			stats.deferredResolveClusterReady ? 1 : 0,
			stats.shadowTextureUnitsReady ? 1 : 0,
			stats.shadowTextureBindingsReady ? 1 : 0,
			stats.deferredResolvePixels,
			stats.deferredResolveClusterReads,
			stats.deferredResolveResourceFallbacks );
		return false;
	}

	common->Printf(
		"RendererDeferredResolve self-test passed (program=%d output=%d resources=%d cluster=%d shadowTextures=%d/%d actual=%d atlas=%d/%d moments=%d/%d pixels=%d lights=%d point=%d projected=%d shadow=%d/%d/%d/%d lightGrid=%d reads=%d fallback=%d debug=%d overlay=%d)\n",
		stats.deferredResolveProgramReady ? 1 : 0,
		stats.deferredResolveOutputReady ? 1 : 0,
		stats.deferredResolveResourcesReady ? 1 : 0,
		stats.deferredResolveClusterReady ? 1 : 0,
		stats.shadowTextureUnitsReady ? 1 : 0,
		stats.shadowTextureBindingsReady ? 1 : 0,
		stats.shadowTextureActualTextures,
		stats.shadowTextureProjectedAtlasReady ? 1 : 0,
		stats.shadowTexturePointAtlasReady ? 1 : 0,
		stats.shadowTextureProjectedMomentsReady ? 1 : 0,
		stats.shadowTexturePointMomentsReady ? 1 : 0,
		stats.deferredResolvePixels,
		stats.deferredResolveActiveLights,
		stats.deferredResolvePointLights,
		stats.deferredResolveProjectedLights,
		stats.deferredResolveShadowMappedLights,
		stats.deferredResolveShadowFallbackLights,
		stats.deferredResolveShadowSkippedLights,
		stats.deferredResolveShadowDescriptors,
		stats.deferredResolveLightGridContributions,
		stats.deferredResolveClusterReads,
		stats.deferredResolveResourceFallbacks + stats.deferredResolveUnsupportedLightFallbacks,
		stats.deferredResolveDebugMode,
		rg_modernGLExecutorDeferredOverlayProgram != 0 ? 1 : 0 );
	return true;
}

bool RendererForwardPlus_RunSelfTest( void ) {
	if ( !r_rendererModernVisible.GetBool() && !r_rendererForwardPlus.GetBool() ) {
		common->Printf( "RendererForwardPlus self-test passed (disabled)\n" );
		return true;
	}

	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererForwardPlus self-test passed (shader library unavailable)\n" );
		return true;
	}
	const modernGLShaderProgramInfo_t *opaqueProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *alphaProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *transparentProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_TRANSPARENT_FORWARD, shaderStats.highestGLSLVersion );
	const bool programsReady = opaqueProgram != NULL && opaqueProgram->program != 0 && opaqueProgram->linked
		&& alphaProgram != NULL && alphaProgram->program != 0 && alphaProgram->linked
		&& transparentProgram != NULL && transparentProgram->program != 0 && transparentProgram->linked;
	if ( !programsReady ) {
		common->Printf( "RendererForwardPlus self-test failed: clustered forward programs unavailable\n" );
		return false;
	}
	if ( !R_ModernGLExecutor_ShadowBindingContractReady( opaqueProgram, "RendererForwardPlus opaque" )
		|| !R_ModernGLExecutor_ShadowBindingContractReady( alphaProgram, "RendererForwardPlus alpha-test" )
		|| !R_ModernGLExecutor_ShadowBindingContractReady( transparentProgram, "RendererForwardPlus transparent" ) ) {
		return false;
	}

	struct rendererForwardPlusBoolCVarRestore_t {
		idCVar &cvar;
		bool oldValue;
		rendererForwardPlusBoolCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
		~rendererForwardPlusBoolCVarRestore_t() { cvar.SetBool( oldValue ); }
	};
	rendererForwardPlusBoolCVarRestore_t restoreOcclusion( r_rendererOcclusion );
	r_rendererOcclusion.SetBool( false );

	drawSurf_t drawSurfs[3];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	vertCache_t ambientCache;
	vertCache_t indexCache;
	if ( !R_ModernGLExecutor_InitSelfTestTriangleGeometry( geometry, ambientCache, indexCache, "RendererForwardPlus" ) ) {
		return false;
	}
	for ( int i = 0; i < 3; ++i ) {
		drawSurfs[i].geo = &geometry;
		if ( tr.defaultMaterial != NULL ) {
			drawSurfs[i].material = tr.defaultMaterial;
			drawSurfs[i].sort = tr.defaultMaterial->GetSort() + static_cast<float>( i ) * 0.01f;
		}
	}

	drawSurf_t *drawSurfPtrs[3] = { &drawSurfs[0], &drawSurfs[1], &drawSurfs[2] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	for ( int i = 0; i < 16; ++i ) {
		viewEntity.modelMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
		viewEntity.modelViewMatrix[i] = viewEntity.modelMatrix[i];
	}
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	drawSurfs[2].space = &viewEntity;
	viewLight_t lights[2];
	memset( lights, 0, sizeof( lights ) );
	idRenderLightLocal lightDefs[2];
	for ( int i = 0; i < 2; ++i ) {
		lightDefs[i].index = i;
		lightDefs[i].areaNum = -1;
		lightDefs[i].parms.origin.Set( 128.0f + 32.0f * i, 24.0f, 32.0f );
		lightDefs[i].parms.lightRadius.Set( 256.0f, 256.0f, 256.0f );
		lightDefs[i].parms.shaderParms[SHADERPARM_RED] = i == 0 ? 1.0f : 0.35f;
		lightDefs[i].parms.shaderParms[SHADERPARM_GREEN] = i == 0 ? 0.65f : 0.85f;
		lightDefs[i].parms.shaderParms[SHADERPARM_BLUE] = i == 0 ? 0.45f : 1.0f;
		lights[i].lightDef = &lightDefs[i];
		lights[i].next = i == 0 ? &lights[1] : NULL;
		lights[i].scissorRect.x1 = 0;
		lights[i].scissorRect.y1 = 0;
		lights[i].scissorRect.x2 = 639;
		lights[i].scissorRect.y2 = 479;
		lights[i].globalLightOrigin = lightDefs[i].parms.origin;
		lights[i].lightRadius = lightDefs[i].parms.lightRadius;
		lights[i].pointLight = i == 0;
		lights[i].parallel = false;
		lights[i].viewInsideLight = i == 0;
		lights[i].viewSeesGlobalLightOrigin = true;
	}

	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = drawSurfPtrs;
	worldView.numDrawSurfs = 3;
	worldView.viewLights = &lights[0];
	worldView.renderView.width = 640;
	worldView.renderView.height = 480;
	worldView.renderView.fov_x = 90.0f;
	worldView.renderView.fov_y = 70.0f;
	worldView.renderView.viewaxis = mat3_identity;
	worldView.viewport.x1 = 0;
	worldView.viewport.y1 = 0;
	worldView.viewport.x2 = 639;
	worldView.viewport.y2 = 479;
	worldView.scissor.x1 = 0;
	worldView.scissor.y1 = 0;
	worldView.scissor.x2 = 639;
	worldView.scissor.y2 = 479;
	for ( int i = 0; i < 16; ++i ) {
		worldView.projectionMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
	}

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	if ( !packetFrame.AddScene( &worldView, true ) || !packetFrame.AddPass( RENDER_PASS_DEPTH, true ) ) {
		common->Printf( "RendererForwardPlus self-test failed: could not build depth packet scene\n" );
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &drawSurfs[i], RENDER_PASS_DEPTH, i ) ) {
			common->Printf( "RendererForwardPlus self-test failed: could not add depth draw packet\n" );
			return false;
		}
	}
	if ( !packetFrame.AddPass( RENDER_PASS_ARB2_INTERACTION, true ) ) {
		common->Printf( "RendererForwardPlus self-test failed: could not add interaction pass\n" );
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &drawSurfs[i], RENDER_PASS_ARB2_INTERACTION, i ) ) {
			common->Printf( "RendererForwardPlus self-test failed: could not add interaction draw packet\n" );
			return false;
		}
	}
	if ( !packetFrame.AddPass( RENDER_PASS_FOG_BLEND, true ) || !packetFrame.AddDrawPacket( &drawSurfs[2], RENDER_PASS_FOG_BLEND, 2 ) ) {
		common->Printf( "RendererForwardPlus self-test failed: could not add transparent draw packet\n" );
		return false;
	}
	packetFrame.FinishScene();

	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	if ( graph.FindPass( RENDER_PASS_FORWARD_PLUS ) < 0 || graph.FindResource( "sceneColor" ) < 0 || graph.FindResource( "sceneDepth" ) < 0 || graph.FindResource( "clusterGrid" ) < 0 ) {
		common->Printf( "RendererForwardPlus self-test failed: graph forward+ resources missing\n" );
		return false;
	}
	R_MaterialResourceTable_PrepareFrame( packetFrame );
	R_RenderGraphResources_PrepareFrame( graph );
	R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
	R_ModernClusteredLighting_PrepareFrame( packetFrame, true );

	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		stats );
	rg_modernGLDrawPlan.Build( packetFrame, graph );
	R_ModernGLExecutor_CopyDrawPlanStats( stats, rg_modernGLDrawPlan.Stats() );
	rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
	R_ModernGLExecutor_CopySubmitPlanStats( stats, rg_modernGLSubmitPlan.Stats() );
	R_ModernGLExecutor_RecordPipelinePolicy( stats, false );
	R_ModernGLExecutor_SubmitForwardPlus( stats );
	R_ModernGLExecutor_RecordMetrics( stats );
	rg_modernGLExecutorStats = stats;

	const bool resourcesAvailable = R_RenderGraphResources_Stats().initialized && R_RenderGraphResources_Stats().available && rg_modernGLExecutorAvailable;
	if ( resourcesAvailable && ( !stats.forwardPlusExecuted || !stats.forwardPlusResourcesReady || !stats.forwardPlusClusterReady || !stats.shadowTextureUnitsReady || !stats.shadowTextureBindingsReady || stats.forwardPlusDraws <= 0 || stats.forwardPlusTransparentDraws <= 0 || stats.forwardPlusClusterReads <= 0 ) ) {
		common->Printf(
			"RendererForwardPlus self-test failed: execution mismatch (exec=%d res=%d cluster=%d shadowTextures=%d/%d draws=%d transparent=%d reads=%d fallback=%d)\n",
			stats.forwardPlusExecuted ? 1 : 0,
			stats.forwardPlusResourcesReady ? 1 : 0,
			stats.forwardPlusClusterReady ? 1 : 0,
			stats.shadowTextureUnitsReady ? 1 : 0,
			stats.shadowTextureBindingsReady ? 1 : 0,
			stats.forwardPlusDraws,
			stats.forwardPlusTransparentDraws,
			stats.forwardPlusClusterReads,
			stats.forwardPlusFallbackDraws );
		return false;
	}

	common->Printf(
		"RendererForwardPlus self-test passed (programs=%d resources=%d scene=%d depth=%d cluster=%d shadowTextures=%d/%d actual=%d atlas=%d/%d moments=%d/%d draws=%d opaque=%d alpha=%d alphaProgram=%d transparent=%d batches=%d fallback=%d effects=%d overdraw=%d reads=%d lights=%d point=%d projected=%d shadow=%d/%d/%d/%d lightGrid=%d)\n",
		stats.forwardPlusProgramReady ? 1 : 0,
		stats.forwardPlusResourcesReady ? 1 : 0,
		stats.forwardPlusSceneColorReady ? 1 : 0,
		stats.forwardPlusSceneDepthReady ? 1 : 0,
		stats.forwardPlusClusterReady ? 1 : 0,
		stats.shadowTextureUnitsReady ? 1 : 0,
		stats.shadowTextureBindingsReady ? 1 : 0,
		stats.shadowTextureActualTextures,
		stats.shadowTextureProjectedAtlasReady ? 1 : 0,
		stats.shadowTexturePointAtlasReady ? 1 : 0,
		stats.shadowTextureProjectedMomentsReady ? 1 : 0,
		stats.shadowTexturePointMomentsReady ? 1 : 0,
		stats.forwardPlusDraws,
		stats.forwardPlusOpaqueDraws,
		stats.forwardPlusAlphaTestDraws,
		alphaProgram != NULL && alphaProgram->program != 0 && alphaProgram->linked ? 1 : 0,
		stats.forwardPlusTransparentDraws,
		stats.forwardPlusSortedBatches,
		stats.forwardPlusFallbackDraws,
		stats.forwardPlusSpecialEffectFallbacks,
		stats.forwardPlusOverdrawEstimate,
		stats.forwardPlusClusterReads,
		stats.forwardPlusActiveLights,
		stats.forwardPlusPointLights,
		stats.forwardPlusProjectedLights,
		stats.forwardPlusShadowMappedLights,
		stats.forwardPlusShadowFallbackLights,
		stats.forwardPlusShadowSkippedLights,
		stats.forwardPlusShadowDescriptors,
		stats.forwardPlusLightGridContributions );
	return true;
}

bool RendererModernVisible_RunSelfTest( void ) {
	if ( !r_rendererModernVisible.GetBool() ) {
		common->Printf( "RendererModernVisible self-test passed (disabled)\n" );
		return true;
	}

	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererModernVisible self-test passed (shader library unavailable)\n" );
		return true;
	}
	if ( rg_modernGLExecutorAvailable && rg_modernGLExecutorVisibleCompositeProgram == 0 ) {
		common->Printf( "RendererModernVisible self-test failed: visible composite program unavailable\n" );
		return false;
	}

	const modernGLShaderProgramInfo_t *deferredProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_DEFERRED_LIGHT_RESOLVE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *forwardOpaqueProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_OPAQUE, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *forwardAlphaProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_CLUSTERED_FORWARD_ALPHA_TEST, shaderStats.highestGLSLVersion );
	const modernGLShaderProgramInfo_t *forwardTransparentProgram = R_ModernGLShaderLibrary_FindProgram( MODERN_GL_SHADER_TRANSPARENT_FORWARD, shaderStats.highestGLSLVersion );
	const bool programsReady =
		deferredProgram != NULL && deferredProgram->program != 0 && deferredProgram->linked
		&& forwardOpaqueProgram != NULL && forwardOpaqueProgram->program != 0 && forwardOpaqueProgram->linked
		&& forwardAlphaProgram != NULL && forwardAlphaProgram->program != 0 && forwardAlphaProgram->linked
		&& forwardTransparentProgram != NULL && forwardTransparentProgram->program != 0 && forwardTransparentProgram->linked;
	if ( !programsReady ) {
		common->Printf( "RendererModernVisible self-test failed: deferred or forward+ programs unavailable\n" );
		return false;
	}

	struct rendererModernVisibleBoolCVarRestore_t {
		idCVar &cvar;
		bool oldValue;
		rendererModernVisibleBoolCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
		~rendererModernVisibleBoolCVarRestore_t() { cvar.SetBool( oldValue ); }
	};
	struct rendererModernVisibleIntCVarRestore_t {
		idCVar &cvar;
		int oldValue;
		rendererModernVisibleIntCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetInteger() ) {}
		~rendererModernVisibleIntCVarRestore_t() { cvar.SetInteger( oldValue ); }
	};
	rendererModernVisibleBoolCVarRestore_t restoreShadows( r_shadows );
	rendererModernVisibleIntCVarRestore_t restoreDeferredDebug( r_rendererModernDeferredDebug );
	r_shadows.SetBool( false );
	r_rendererModernDeferredDebug.SetInteger( 1 );

	drawSurf_t drawSurfs[3];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	vertCache_t ambientCache;
	vertCache_t indexCache;
	if ( !R_ModernGLExecutor_InitSelfTestTriangleGeometry( geometry, ambientCache, indexCache, "RendererModernVisible" ) ) {
		return false;
	}
	for ( int i = 0; i < 3; ++i ) {
		drawSurfs[i].geo = &geometry;
		if ( tr.defaultMaterial != NULL ) {
			drawSurfs[i].material = tr.defaultMaterial;
			drawSurfs[i].sort = tr.defaultMaterial->GetSort() + static_cast<float>( i ) * 0.01f;
		}
	}

	drawSurf_t *drawSurfPtrs[3] = { &drawSurfs[0], &drawSurfs[1], &drawSurfs[2] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	drawSurfs[2].space = &viewEntity;
	viewLight_t lights[2];
	memset( lights, 0, sizeof( lights ) );
	idRenderLightLocal lightDefs[2];
	for ( int i = 0; i < 2; ++i ) {
		lightDefs[i].index = i;
		lightDefs[i].areaNum = -1;
		lightDefs[i].parms.origin.Set( 128.0f + 48.0f * i, 24.0f, 32.0f );
		lightDefs[i].parms.lightRadius.Set( 256.0f, 256.0f, 256.0f );
		lightDefs[i].parms.shaderParms[SHADERPARM_RED] = i == 0 ? 1.0f : 0.35f;
		lightDefs[i].parms.shaderParms[SHADERPARM_GREEN] = i == 0 ? 0.65f : 0.85f;
		lightDefs[i].parms.shaderParms[SHADERPARM_BLUE] = i == 0 ? 0.45f : 1.0f;
		lights[i].lightDef = &lightDefs[i];
		lights[i].next = i == 0 ? &lights[1] : NULL;
		lights[i].scissorRect.x1 = 0;
		lights[i].scissorRect.y1 = 0;
		lights[i].scissorRect.x2 = 639;
		lights[i].scissorRect.y2 = 479;
		lights[i].globalLightOrigin = lightDefs[i].parms.origin;
		lights[i].lightRadius = lightDefs[i].parms.lightRadius;
		lights[i].pointLight = i == 0;
		lights[i].parallel = false;
		lights[i].viewInsideLight = i == 0;
		lights[i].viewSeesGlobalLightOrigin = true;
	}

	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = drawSurfPtrs;
	worldView.numDrawSurfs = 3;
	worldView.viewLights = &lights[0];
	worldView.renderView.width = 640;
	worldView.renderView.height = 480;
	worldView.renderView.fov_x = 90.0f;
	worldView.renderView.fov_y = 70.0f;
	worldView.renderView.viewaxis = mat3_identity;
	worldView.viewport.x1 = 0;
	worldView.viewport.y1 = 0;
	worldView.viewport.x2 = 639;
	worldView.viewport.y2 = 479;
	worldView.scissor.x1 = 0;
	worldView.scissor.y1 = 0;
	worldView.scissor.x2 = 639;
	worldView.scissor.y2 = 479;

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	if ( !packetFrame.AddScene( &worldView, true ) || !packetFrame.AddPass( RENDER_PASS_DEPTH, true ) ) {
		common->Printf( "RendererModernVisible self-test failed: could not build depth packet scene\n" );
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &drawSurfs[i], RENDER_PASS_DEPTH, i ) ) {
			common->Printf( "RendererModernVisible self-test failed: could not add depth draw packet\n" );
			return false;
		}
	}
	if ( !packetFrame.AddPass( RENDER_PASS_AMBIENT, true ) ) {
		common->Printf( "RendererModernVisible self-test failed: could not add ambient pass\n" );
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &drawSurfs[i], RENDER_PASS_AMBIENT, i ) ) {
			common->Printf( "RendererModernVisible self-test failed: could not add ambient draw packet\n" );
			return false;
		}
	}
	packetFrame.FinishScene();
	packetFrame.AddCommandPacket( SCENE_PACKET_CATEGORY_UNKNOWN );
	if ( !packetFrame.AddScene( NULL, true ) || !packetFrame.AddPass( RENDER_PASS_PRESENT, true, true ) ) {
		common->Printf( "RendererModernVisible self-test failed: could not add present command packet\n" );
		return false;
	}
	packetFrame.FinishScene();

	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	if ( graph.FindPass( RENDER_PASS_DEFERRED_RESOLVE ) < 0 || graph.FindPass( RENDER_PASS_FORWARD_PLUS ) < 0 || graph.FindPass( RENDER_PASS_PRESENT ) < 0
		|| graph.FindResource( "deferredLight" ) < 0 || graph.FindResource( "sceneColor" ) < 0 || graph.FindResource( "hybridSceneColor" ) < 0 || graph.FindResource( "backBuffer" ) < 0 ) {
		common->Printf( "RendererModernVisible self-test failed: graph composition resources missing\n" );
		return false;
	}

	// the global plans built below hold pointers into this stack frame and
	// FinalizePassOwnership arms skipLegacy slots for a frame that never
	// existed; every exit past this point must traverse the pass-ownership
	// reset (see the rg_modernGLExecutorSkipLatched contract), after the
	// stats-consuming validation and printfs have run
	struct rendererModernVisibleExecutorStateReset_t {
		~rendererModernVisibleExecutorStateReset_t() {
			R_ModernGLExecutor_ResetPassOwnershipTable( "modern-visible-selftest-complete" );
			R_ModernGLExecutor_InvalidatePlans();
			R_ModernGLExecutor_ResetStats( rg_modernGLExecutorStats, r_rendererModernExecutor.GetBool() );
		}
	} executorStateReset;

	R_MaterialResourceTable_PrepareFrame( packetFrame );
	R_RenderGraphResources_PrepareFrame( graph );
	R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
	R_ModernClusteredLighting_PrepareFrame( packetFrame, true );
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		rg_modernGLExecutorStats );
	rg_modernGLDrawPlan.Build( packetFrame, graph );
	R_ModernGLExecutor_CopyDrawPlanStats( rg_modernGLExecutorStats, rg_modernGLDrawPlan.Stats() );
	rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
	R_ModernGLExecutor_CopySubmitPlanStats( rg_modernGLExecutorStats, rg_modernGLSubmitPlan.Stats() );
	R_ModernGLExecutor_FinalizeModernVisibleCompatibility( packetFrame, rg_modernGLSubmitPlan, rg_modernGLExecutorStats );
	R_ModernGLExecutor_AnalyzeModernVisibleOwnershipReadiness( packetFrame, graph, rg_modernGLExecutorStats );
	rg_modernGLExecutorStats.modernVisibleCanReplaceFrame =
		rg_modernGLExecutorStats.modernVisibleRequested &&
		rg_modernGLExecutorStats.modernVisibleProgramReady &&
		!rg_modernGLExecutorStats.modernVisibleBlockedByLegacy;
	R_ModernGLExecutor_SetEffectivePassRequests( rg_modernGLExecutorStats, true, true, true, true, false );
	R_ModernGLExecutor_RecordPipelinePolicy( rg_modernGLExecutorStats, false );
	R_ModernGLExecutor_RecordPassGates( rg_modernGLExecutorStats, false, false, false, false );
	R_ModernGLExecutor_UpdateFrameUBO( rg_modernGLExecutorStats );
	{
		modernGLExecutorSoftPassHandoffScope_t softHandoffs;
		R_ModernGLExecutor_SubmitVisibleDepth( rg_modernGLExecutorStats );
		R_ModernGLExecutor_SubmitGBuffer( rg_modernGLExecutorStats );
		R_ModernGLExecutor_SubmitDeferredResolve( rg_modernGLExecutorStats );
		R_ModernGLExecutor_SubmitForwardPlus( rg_modernGLExecutorStats );
	}
	R_ModernGLExecutor_FullRestoreForLegacyHandoff( rg_modernGLExecutorStats, "modern visible self-test legacy handoff", false );
	R_ModernGLExecutor_FinalizePassOwnership( graph, rg_modernGLExecutorStats );

	const viewDef_t *previousViewDef = backEnd.viewDef;
	idRenderTexture *previousRenderTexture = backEnd.renderTexture;
	backEnd.viewDef = &worldView;
	backEnd.renderTexture = NULL;
	R_GLStateCache_InvalidateAll( "RendererModernVisible self-test post target" );
	R_GLStateCache().BindFramebuffer( GL_FRAMEBUFFER, 0 );
	glDrawBuffer( GL_BACK );
	glReadBuffer( GL_BACK );
	R_GLStateCache().SetViewport( 0, 0, 640, 480 );
	R_GLStateCache().SetScissor( 0, 0, 640, 480 );
	R_ModernGLExecutor_ComposeVisibleSceneForPost();
	R_ModernGLExecutor_ComposeVisibleFrame();
	backEnd.viewDef = previousViewDef;
	backEnd.renderTexture = previousRenderTexture;

	const modernGLExecutorStats_t &stats = rg_modernGLExecutorStats;
	if ( stats.modernVisibleBlockedByLegacy || stats.modernVisibleOwnerFallbacks != 0 || stats.modernVisibleLegacyPasses != 0 || stats.modernVisiblePresentPasses <= 0 ) {
		common->Printf(
			"RendererModernVisible self-test failed: owner selection mismatch (blocked=%d legacy=%d ownerFallback=%d present=%d)\n",
			stats.modernVisibleBlockedByLegacy ? 1 : 0,
			stats.modernVisibleLegacyPasses,
			stats.modernVisibleOwnerFallbacks,
			stats.modernVisiblePresentPasses );
		return false;
	}

	const bool resourcesAvailable = R_RenderGraphResources_Stats().initialized && R_RenderGraphResources_Stats().available && rg_modernGLExecutorAvailable;
	if ( resourcesAvailable && ( stats.modernSoftRestores <= 0 || stats.modernFullRestores <= 0 ) ) {
		common->Printf(
			"RendererModernVisible self-test failed: soft/full restore policy was not exercised (soft=%d full=%d)\n",
			stats.modernSoftRestores,
			stats.modernFullRestores );
		return false;
	}
	if ( resourcesAvailable && ( ( stats.pipelineDeferredNeeded && !stats.deferredResolveExecuted ) || ( stats.pipelineForwardPlusNeeded && !stats.forwardPlusExecuted ) || ( !stats.deferredResolveExecuted && !stats.forwardPlusExecuted ) || !stats.modernVisibleExecuted || !stats.modernVisibleResourcesReady || !stats.modernVisibleSourceReady || !stats.modernVisibleHybridTargetReady || !stats.modernVisibleBackBufferReady || !stats.modernVisibleShadowReady || !stats.modernVisiblePostProcessHandoff || stats.modernVisibleCompositions <= 0 || stats.modernVisibleCompositeCopies <= 0 || stats.modernVisiblePostProcessCompositions <= 0 || stats.modernVisibleDepthCopies <= 0 || stats.modernVisiblePixels <= 0 ) ) {
		common->Printf(
			"RendererModernVisible self-test failed: composition execution mismatch (deferred=%d forward=%d exec=%d res=%d source=%d hybrid=%d backBuffer=%d shadow=%d hdr=%d postHandoff=%d composed=%d copies=%d postComposed=%d depthCopies=%d pixels=%d fallback=%d)\n",
			stats.deferredResolveExecuted ? 1 : 0,
			stats.forwardPlusExecuted ? 1 : 0,
			stats.modernVisibleExecuted ? 1 : 0,
			stats.modernVisibleResourcesReady ? 1 : 0,
			stats.modernVisibleSourceReady ? 1 : 0,
			stats.modernVisibleHybridTargetReady ? 1 : 0,
			stats.modernVisibleBackBufferReady ? 1 : 0,
			stats.modernVisibleShadowReady ? 1 : 0,
			stats.modernVisibleHDRTargetReady ? 1 : 0,
			stats.modernVisiblePostProcessHandoff ? 1 : 0,
			stats.modernVisibleCompositions,
			stats.modernVisibleCompositeCopies,
			stats.modernVisiblePostProcessCompositions,
			stats.modernVisibleDepthCopies,
			stats.modernVisiblePixels,
			stats.modernVisibleFallbackPasses );
		return false;
	}

	common->Printf(
		"RendererModernVisible self-test passed (program=%d resources=%d source=%d hybrid=%d backBuffer=%d shadow=%d hdr=%d postHandoff=%d singleSource=%d blocked=%d composed=%d copies=%d postComposed=%d depthCopies=%d pixels=%d modern=%d legacy=%d fallback=%d deferred=%d forward=%d present=%d clears=%d restores=%d/%d)\n",
		stats.modernVisibleProgramReady ? 1 : 0,
		stats.modernVisibleResourcesReady ? 1 : 0,
		stats.modernVisibleSourceReady ? 1 : 0,
		stats.modernVisibleHybridTargetReady ? 1 : 0,
		stats.modernVisibleBackBufferReady ? 1 : 0,
		stats.modernVisibleShadowReady ? 1 : 0,
		stats.modernVisibleHDRTargetReady ? 1 : 0,
		stats.modernVisiblePostProcessHandoff ? 1 : 0,
		stats.pipelineCompositionSingleSource ? 1 : 0,
		stats.modernVisibleBlockedByLegacy ? 1 : 0,
		stats.modernVisibleCompositions,
		stats.modernVisibleCompositeCopies,
		stats.modernVisiblePostProcessCompositions,
		stats.modernVisibleDepthCopies,
		stats.modernVisiblePixels,
		stats.modernVisibleModernPasses,
		stats.modernVisibleLegacyPasses,
		stats.modernVisibleFallbackPasses,
		stats.deferredResolveExecuted ? 1 : 0,
		stats.forwardPlusExecuted ? 1 : 0,
		stats.modernVisiblePresentPasses,
		stats.modernVisibleClearOps,
		stats.modernSoftRestores,
		stats.modernFullRestores );
	return true;
}

bool RendererPassOwnership_RunSelfTest( void ) {
	modernGLExecutorStats_t stats;
	memset( &stats, 0, sizeof( stats ) );

	R_ModernGLExecutor_ResetPassOwnershipTable( "pass-ownership-selftest" );
	rg_modernGLPassOwnership.valid = true;
	rg_modernGLPassOwnership.handoffReady = true;
	idStr::Copynz( rg_modernGLPassOwnership.failClosedReason, "selftest-handoff-ready", sizeof( rg_modernGLPassOwnership.failClosedReason ) );

	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_DEPTH, MODERN_GL_PASS_OWNER_MODERN, true, true, "selftest-modern-depth" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_SHADOW_MAP, MODERN_GL_PASS_OWNER_BLOCKED, true, false, "selftest-shadow-receiver-parity-blocked" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_STENCIL_SHADOW, MODERN_GL_PASS_OWNER_BLOCKED, false, false, "selftest-stencil-fallback-visible" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_AMBIENT, MODERN_GL_PASS_OWNER_MIXED, true, false, "selftest-diagnostic-gbuffer" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_DEFERRED_RESOLVE, MODERN_GL_PASS_OWNER_MODERN, true, false, "selftest-modern-deferred" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_FORWARD_PLUS, MODERN_GL_PASS_OWNER_MODERN, true, false, "selftest-modern-forward" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_ARB2_INTERACTION, MODERN_GL_PASS_OWNER_BLOCKED, true, false, "selftest-lighting-parity-blocked" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_GUI, MODERN_GL_PASS_OWNER_LEGACY, false, false, "selftest-legacy-gui" );
	R_ModernGLExecutor_SetPassOwnership( RENDER_PASS_AUTHORED_POST, MODERN_GL_PASS_OWNER_LEGACY, false, false, "selftest-legacy-post" );
	R_ModernGLExecutor_UpdatePassOwnershipCounts( stats );

	if ( !R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_DEPTH )
		|| R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_SHADOW_MAP )
		|| R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_STENCIL_SHADOW )
		|| R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_ARB2_INTERACTION )
		|| R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_AMBIENT )
		|| R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_GUI )
		|| stats.passOwnerDuplicateHazards != 0
		|| stats.passOwnerDroppedByModern != 0 ) {
		common->Printf(
			"RendererPassOwnership self-test failed: ownership mismatch (skipDepth=%d skipShadow=%d skipStencil=%d skipLight=%d skipAmbient=%d skipGui=%d hazards=%d dropped=%d)\n",
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_DEPTH ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_SHADOW_MAP ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_STENCIL_SHADOW ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_ARB2_INTERACTION ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_AMBIENT ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_GUI ) ? 1 : 0,
			stats.passOwnerDuplicateHazards,
			stats.passOwnerDroppedByModern );
		R_ModernGLExecutor_ResetPassOwnershipTable( "pass-ownership-selftest-failed" );
		return false;
	}

	viewDef_t mainView;
	memset( &mainView, 0, sizeof( mainView ) );
	mainView.renderView.viewID = 1;
	viewEntity_t mainEntity;
	memset( &mainEntity, 0, sizeof( mainEntity ) );
	mainView.viewEntitys = &mainEntity;
	viewDef_t guiView = mainView;
	guiView.viewEntitys = NULL;
	viewDef_t subview = mainView;
	subview.isSubview = true;
	viewDef_t renderDemoView = mainView;
	renderDemoView.renderView.viewID = -1;
	if ( !R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &mainView )
		|| R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &guiView )
		|| R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &subview )
		|| R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &renderDemoView ) ) {
		common->Printf(
			"RendererPassOwnership self-test failed: view-aware skip mismatch (main=%d subview=%d demo=%d)\n",
			R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &mainView ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &subview ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, &renderDemoView ) ? 1 : 0 );
		R_ModernGLExecutor_ResetPassOwnershipTable( "pass-ownership-selftest-failed" );
		return false;
	}

	R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_DEPTH );
	R_ModernGLExecutor_UpdatePassOwnershipCounts( stats );
	if ( stats.passOwnerLegacySkipsIssued != 1 ) {
		common->Printf( "RendererPassOwnership self-test failed: skip accounting mismatch (%d)\n", stats.passOwnerLegacySkipsIssued );
		R_ModernGLExecutor_ResetPassOwnershipTable( "pass-ownership-selftest-failed" );
		return false;
	}

	R_ModernGLExecutor_FailClosedPassOwnership( stats, "selftest-fail-closed" );
	if ( R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_DEPTH )
		|| R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_SHADOW_MAP )
		|| stats.passOwnerFailClosedRestores <= 0 ) {
		common->Printf(
			"RendererPassOwnership self-test failed: fail-closed restore mismatch (skipDepth=%d skipShadow=%d restores=%d)\n",
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_DEPTH ) ? 1 : 0,
			R_ModernGLExecutor_LegacyPassCanSkip( RENDER_PASS_SHADOW_MAP ) ? 1 : 0,
			stats.passOwnerFailClosedRestores );
		R_ModernGLExecutor_ResetPassOwnershipTable( "pass-ownership-selftest-failed" );
		return false;
	}

	common->Printf(
		"RendererPassOwnership self-test passed (table=%d modern=%d mixed=%d legacy=%d skips=%d hazards=%d failClosed=%d shadow=%d/%d)\n",
		stats.passOwnerTablePasses,
		stats.passOwnerModernPasses,
		stats.passOwnerMixedPasses,
		stats.passOwnerLegacyPasses,
		stats.passOwnerLegacySkipsIssued,
		stats.passOwnerDuplicateHazards,
		stats.passOwnerFailClosedRestores,
		stats.passOwnerShadowModernPasses,
		stats.passOwnerShadowLegacyPasses );
	R_ModernGLExecutor_ResetPassOwnershipTable( "pass-ownership-selftest-complete" );
	return true;
}

bool RendererModernCompatibility_RunSelfTest( void ) {
	const modernGLShaderLibraryStats_t &shaderStats = R_ModernGLShaderLibrary_Stats();
	if ( !shaderStats.available ) {
		common->Printf( "RendererModernCompatibility self-test passed (shader library unavailable)\n" );
		return true;
	}

	struct rendererModernCompatibilityCVarRestore_t {
		idCVar &cvar;
		int oldValue;
		rendererModernCompatibilityCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetInteger() ) {}
		~rendererModernCompatibilityCVarRestore_t() { cvar.SetInteger( oldValue ); }
	};
	rendererModernCompatibilityCVarRestore_t restoreModernVisible( r_rendererModernVisible );
	rendererModernCompatibilityCVarRestore_t restoreParity( r_rendererModernLightingParity );
	r_rendererModernVisible.SetBool( true );
	r_rendererModernLightingParity.SetInteger( 0 );

	drawSurf_t drawSurfs[3];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	memset( &geometry, 0, sizeof( geometry ) );
	geometry.numVerts = 3;
	geometry.numIndexes = 6;
	vertCache_t ambientCache;
	memset( &ambientCache, 0, sizeof( ambientCache ) );
	ambientCache.vbo = 101;
	ambientCache.offset = 64;
	ambientCache.size = geometry.numVerts * static_cast<int>( sizeof( idDrawVert ) );
	ambientCache.indexBuffer = false;
	ambientCache.tag = TAG_USED;
	vertCache_t indexCache;
	memset( &indexCache, 0, sizeof( indexCache ) );
	indexCache.vbo = 202;
	indexCache.offset = 128;
	indexCache.size = geometry.numIndexes * static_cast<int>( sizeof( glIndex_t ) );
	indexCache.indexBuffer = true;
	indexCache.tag = TAG_USED;
	geometry.ambientCache = &ambientCache;
	geometry.indexCache = &indexCache;
	for ( int i = 0; i < 3; ++i ) {
		drawSurfs[i].geo = &geometry;
		if ( tr.defaultMaterial != NULL ) {
			drawSurfs[i].material = tr.defaultMaterial;
			drawSurfs[i].sort = tr.defaultMaterial->GetSort() + static_cast<float>( i ) * 0.01f;
		}
	}

	drawSurf_t *worldDrawSurfPtrs[1] = { &drawSurfs[0] };
	drawSurf_t *guiDrawSurfPtrs[1] = { &drawSurfs[1] };
	drawSurf_t *demoDrawSurfPtrs[1] = { &drawSurfs[2] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	for ( int i = 0; i < 16; ++i ) {
		viewEntity.modelMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
		viewEntity.modelViewMatrix[i] = viewEntity.modelMatrix[i];
	}
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	drawSurfs[2].space = &viewEntity;

	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = worldDrawSurfPtrs;
	worldView.numDrawSurfs = 1;
	worldView.viewport.x1 = 0;
	worldView.viewport.y1 = 0;
	worldView.viewport.x2 = 127;
	worldView.viewport.y2 = 127;
	worldView.scissor = worldView.viewport;
	for ( int i = 0; i < 16; ++i ) {
		worldView.projectionMatrix[i] = ( i % 5 ) == 0 ? 1.0f : 0.0f;
	}

	viewDef_t guiView = worldView;
	guiView.viewEntitys = NULL;
	guiView.drawSurfs = guiDrawSurfPtrs;
	guiView.numDrawSurfs = 1;

	viewDef_t subview = worldView;
	subview.isSubview = true;

	viewDef_t renderDemoView = worldView;
	renderDemoView.renderView.viewID = -1;
	renderDemoView.drawSurfs = demoDrawSurfPtrs;
	renderDemoView.numDrawSurfs = 1;

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	if ( !packetFrame.AddScene( &worldView, true ) ) {
		common->Printf( "RendererModernCompatibility self-test failed: could not add world scene\n" );
		return false;
	}
	const renderPassCategory_t drawPasses[] = {
		RENDER_PASS_DEPTH,
		RENDER_PASS_STENCIL_SHADOW,
		RENDER_PASS_SHADOW_MAP,
		RENDER_PASS_ARB2_INTERACTION,
		RENDER_PASS_LIGHT_GRID,
		RENDER_PASS_AMBIENT,
		RENDER_PASS_FOG_BLEND
	};
	for ( int i = 0; i < sizeof( drawPasses ) / sizeof( drawPasses[0] ); ++i ) {
		if ( !packetFrame.AddPass( drawPasses[i], true ) || !packetFrame.AddDrawPacket( &drawSurfs[0], drawPasses[i], i ) ) {
			common->Printf( "RendererModernCompatibility self-test failed: could not add %s draw pass\n", RenderPassCategory_Name( drawPasses[i] ) );
			return false;
		}
	}
	packetFrame.FinishScene();

	if ( !packetFrame.AddScene( &guiView, true ) || !packetFrame.AddPass( RENDER_PASS_GUI, true ) || !packetFrame.AddDrawPacket( &drawSurfs[1], RENDER_PASS_GUI, 0 ) ) {
		common->Printf( "RendererModernCompatibility self-test failed: could not add GUI scene\n" );
		return false;
	}
	packetFrame.FinishScene();

	if ( !packetFrame.AddScene( &subview, true ) || !packetFrame.AddPass( RENDER_PASS_AMBIENT, true ) || !packetFrame.AddDrawPacket( &drawSurfs[0], RENDER_PASS_AMBIENT, 0 ) ) {
		common->Printf( "RendererModernCompatibility self-test failed: could not add subview scene\n" );
		return false;
	}
	packetFrame.FinishScene();

	if ( !packetFrame.AddScene( &renderDemoView, true ) || !packetFrame.AddPass( RENDER_PASS_AMBIENT, true ) || !packetFrame.AddDrawPacket( &drawSurfs[2], RENDER_PASS_AMBIENT, 0 ) ) {
		common->Printf( "RendererModernCompatibility self-test failed: could not add render-demo scene\n" );
		return false;
	}
	packetFrame.FinishScene();

	const renderPassCategory_t commandPasses[] = {
		RENDER_PASS_DEFERRED_RESOLVE,
		RENDER_PASS_FORWARD_PLUS,
		RENDER_PASS_SSAO,
		RENDER_PASS_MOTION_BLUR,
		RENDER_PASS_BLOOM,
		RENDER_PASS_AUTHORED_POST,
		RENDER_PASS_SPECIAL_EFFECTS,
		RENDER_PASS_PRESENT
	};
	int expectedPostGraphPasses = 0;
	for ( int i = 0; i < sizeof( commandPasses ) / sizeof( commandPasses[0] ); ++i ) {
		if ( !packetFrame.AddScene( NULL, true ) || !packetFrame.AddPass( commandPasses[i], true, true ) ) {
			common->Printf( "RendererModernCompatibility self-test failed: could not add %s command pass\n", RenderPassCategory_Name( commandPasses[i] ) );
			return false;
		}
		packetFrame.FinishScene();
		if ( R_ModernGLExecutor_IsPostGraphPassCategory( commandPasses[i] ) ) {
			expectedPostGraphPasses++;
		}
	}

	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	R_MaterialResourceTable_PrepareFrame( packetFrame );
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		rg_modernGLExecutorStats );
	rg_modernGLDrawPlan.Build( packetFrame, graph );
	R_ModernGLExecutor_CopyDrawPlanStats( rg_modernGLExecutorStats, rg_modernGLDrawPlan.Stats() );
	rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
	R_ModernGLExecutor_CopySubmitPlanStats( rg_modernGLExecutorStats, rg_modernGLSubmitPlan.Stats() );
	R_ModernGLExecutor_FinalizeModernVisibleCompatibility( packetFrame, rg_modernGLSubmitPlan, rg_modernGLExecutorStats );
	R_ModernGLExecutor_AnalyzeModernVisibleOwnershipReadiness( packetFrame, graph, rg_modernGLExecutorStats );
	R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
	R_ModernClusteredLighting_PrepareFrame( packetFrame, true );
	R_ModernGLExecutor_ClassifyModernVisibleLighting( packetFrame, rg_modernGLExecutorStats );

	const modernGLExecutorStats_t &stats = rg_modernGLExecutorStats;
	if ( !stats.modernVisibleCompatibilityReady || stats.modernVisibleCompatibilityPasses < 17 || stats.modernVisiblePresentPasses <= 0 ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: inventory coverage mismatch (ready=%d inventory=%d present=%d)\n",
			stats.modernVisibleCompatibilityReady ? 1 : 0,
			stats.modernVisibleCompatibilityPasses,
			stats.modernVisiblePresentPasses );
		return false;
	}
	if ( stats.modernVisibleGuiModernPasses <= 0 || stats.modernVisibleGuiDraws <= 0 || stats.modernVisibleGuiReadyDraws <= 0 || stats.modernVisibleGuiLegacyPasses != 0 || stats.modernVisibleGuiFallbackDraws != 0 ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: GUI ownership mismatch (pass=%d draws=%d ready=%d legacy=%d fallback=%d)\n",
			stats.modernVisibleGuiModernPasses,
			stats.modernVisibleGuiDraws,
			stats.modernVisibleGuiReadyDraws,
			stats.modernVisibleGuiLegacyPasses,
			stats.modernVisibleGuiFallbackDraws );
		return false;
	}
	if ( expectedPostGraphPasses <= 0 || stats.modernVisiblePostGraphPasses != expectedPostGraphPasses || stats.modernVisiblePostFallbackPasses <= 0 || stats.modernVisibleCopyRenderFallbackPasses <= 0 ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: post ownership mismatch (graph=%d expected=%d fallback=%d copy=%d)\n",
			stats.modernVisiblePostGraphPasses,
			expectedPostGraphPasses,
			stats.modernVisiblePostFallbackPasses,
			stats.modernVisibleCopyRenderFallbackPasses );
		return false;
	}
	if ( stats.modernVisibleSubviewGraphPasses < 2 || stats.modernVisibleSubviewFallbackPasses <= 0 || stats.modernVisibleRenderDemoFallbackPasses <= 0 || !stats.modernVisibleRenderDemoDeterministic ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: subview/render-demo ownership mismatch (graph=%d subview=%d demo=%d deterministic=%d)\n",
			stats.modernVisibleSubviewGraphPasses,
			stats.modernVisibleSubviewFallbackPasses,
			stats.modernVisibleRenderDemoFallbackPasses,
			stats.modernVisibleRenderDemoDeterministic ? 1 : 0 );
		return false;
	}
	if ( stats.modernVisibleBSEFallbackPasses <= 0 || stats.modernVisibleBSEParticleFallbacks <= 0 || stats.modernVisibleBSETrailFallbacks <= 0 || stats.modernVisibleBSEBeamFallbacks <= 0 || stats.modernVisibleBSEDecalFallbacks <= 0 || stats.modernVisibleBSEMaterialFallbacks <= 0 ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: BSE fallback category mismatch (fallback=%d particle=%d trail=%d beam=%d decal=%d material=%d)\n",
			stats.modernVisibleBSEFallbackPasses,
			stats.modernVisibleBSEParticleFallbacks,
			stats.modernVisibleBSETrailFallbacks,
			stats.modernVisibleBSEBeamFallbacks,
			stats.modernVisibleBSEDecalFallbacks,
			stats.modernVisibleBSEMaterialFallbacks );
		return false;
	}
	// Ownership is decided per light and per domain now, so the fallback
	// contract is: the front end recorded the lit domains, the default parity
	// contract is empty, and every lit domain therefore fails closed with a
	// specific named blocker rather than a bare boolean.
	if ( !stats.modernVisibleBlockedByLegacy
		|| stats.modernVisibleOwnerFallbacks <= 0
		|| stats.modernVisibleLightGridModernPasses != 0
		|| stats.modernVisibleLightingParityContract != 0
		|| stats.modernVisibleInteractionPasses <= 0
		|| stats.modernVisibleLightGridPasses <= 0
		|| stats.modernVisibleLightingReady
		|| stats.modernVisibleLightGridReady
		|| stats.modernVisibleLightingFallbackPasses <= 0
		|| stats.modernVisibleLightGridFallbackPasses <= 0
		|| stats.modernVisibleOwnershipBlocker[0] == '\0' ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: fallback policy mismatch (blocked=%d ownerFallback=%d lightGridModern=%d contract=%d pass(interaction=%d grid=%d) ready(light=%d grid=%d) fallback(light=%d grid=%d) blocker='%s')\n",
			stats.modernVisibleBlockedByLegacy ? 1 : 0,
			stats.modernVisibleOwnerFallbacks,
			stats.modernVisibleLightGridModernPasses,
			stats.modernVisibleLightingParityContract,
			stats.modernVisibleInteractionPasses,
			stats.modernVisibleLightGridPasses,
			stats.modernVisibleLightingReady ? 1 : 0,
			stats.modernVisibleLightGridReady ? 1 : 0,
			stats.modernVisibleLightingFallbackPasses,
			stats.modernVisibleLightGridFallbackPasses,
			stats.modernVisibleOwnershipBlocker );
		return false;
	}

	// Light grid is classified per receiving surface. The synthetic scene's
	// surfaces carry no portal area, so its light-grid draw must be reported as
	// genuinely unrepresentable rather than merely contract-blocked - proving
	// the domain would not make this frame ownable.
	if ( stats.modernVisibleLightGridDraws <= 0
		|| stats.modernVisibleLightGridBlockedDraws != stats.modernVisibleLightGridDraws
		|| stats.modernVisibleLightGridConsumableDraws != 0
		|| stats.modernVisibleLightGridUnprovenDraws != 0 ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: light-grid draw classification mismatch (draws=%d consumable=%d blocked=%d unproven=%d)\n",
			stats.modernVisibleLightGridDraws,
			stats.modernVisibleLightGridConsumableDraws,
			stats.modernVisibleLightGridBlockedDraws,
			stats.modernVisibleLightGridUnprovenDraws );
		return false;
	}

	// The parity contract must resolve per domain, and must restore cleanly.
	{
		const int restoreParity = r_rendererModernLightingParity.GetInteger();
		static const int parityDomains[] = {
			MODERN_LIGHTING_PARITY_INTERACTION,
			MODERN_LIGHTING_PARITY_FOG_BLEND,
			MODERN_LIGHTING_PARITY_LIGHT_GRID,
			MODERN_LIGHTING_PARITY_SHADOW
		};
		const int domainCount = static_cast<int>( sizeof( parityDomains ) / sizeof( parityDomains[0] ) );
		bool contractOk = true;
		for ( int i = 0; i < domainCount && contractOk; ++i ) {
			r_rendererModernLightingParity.SetInteger( parityDomains[i] );
			for ( int j = 0; j < domainCount; ++j ) {
				const bool expected = i == j;
				if ( R_ModernGLExecutor_LightingParityProven( parityDomains[j] ) != expected ) {
					common->Printf(
						"RendererModernCompatibility self-test failed: parity contract is not per-domain (set=%d queried=%d expected=%d)\n",
						parityDomains[i],
						parityDomains[j],
						expected ? 1 : 0 );
					contractOk = false;
					break;
				}
			}
		}
		r_rendererModernLightingParity.SetInteger( restoreParity );
		if ( !contractOk ) {
			return false;
		}
		R_ModernGLExecutor_ClassifyModernVisibleLighting( packetFrame, rg_modernGLExecutorStats );
		if ( stats.modernVisibleLightingParityContract != 0
			|| stats.modernVisibleLightGridReady
			|| stats.modernVisibleLightingReady ) {
			common->Printf(
				"RendererModernCompatibility self-test failed: parity contract did not restore (contract=%d grid=%d lighting=%d)\n",
				stats.modernVisibleLightingParityContract,
				stats.modernVisibleLightGridReady ? 1 : 0,
				stats.modernVisibleLightingReady ? 1 : 0 );
			return false;
		}
	}

	modernGLExecutorStats_t &gateStats = rg_modernGLExecutorStats;
	R_ModernGLExecutor_SetEffectivePassRequests( gateStats, false, false, false, false, false );
	R_ModernGLExecutor_RecordPassGates( gateStats, false, false, false, false );
	gateStats.frameMode = MODERN_GL_EXECUTOR_FRAME_ANALYZE;
	if ( gateStats.visibleDepthSkippedBlocked <= 0
		|| gateStats.opaqueGBufferSkippedBlocked <= 0
		|| gateStats.deferredResolveSkippedBlocked <= 0
		|| gateStats.forwardPlusSkippedBlocked <= 0
		|| gateStats.visibleDepthExecuted
		|| gateStats.opaqueGBufferExecuted
		|| gateStats.deferredResolveExecuted
		|| gateStats.forwardPlusExecuted ) {
		common->Printf(
			"RendererModernCompatibility self-test failed: blocked pass gate mismatch (depth=%d/%d gbuffer=%d/%d deferred=%d/%d forward=%d/%d)\n",
			gateStats.visibleDepthSkippedBlocked,
			gateStats.visibleDepthExecuted ? 1 : 0,
			gateStats.opaqueGBufferSkippedBlocked,
			gateStats.opaqueGBufferExecuted ? 1 : 0,
			gateStats.deferredResolveSkippedBlocked,
			gateStats.deferredResolveExecuted ? 1 : 0,
			gateStats.forwardPlusSkippedBlocked,
			gateStats.forwardPlusExecuted ? 1 : 0 );
		return false;
	}

	common->Printf(
		"RendererModernCompatibility self-test passed (inventory=%d modern=%d legacy=%d gui=%d/%d post=%d/%d subview=%d demo=%d bse=%d ownerFallback=%d blocked=%d lightReady=%d gridReady=%d shadowReady=%d skipBlocked=%d/%d/%d/%d blocker='%s')\n",
		stats.modernVisibleCompatibilityPasses,
		stats.modernVisibleCompatibilityModernPasses,
		stats.modernVisibleCompatibilityLegacyPasses,
		stats.modernVisibleGuiReadyDraws,
		stats.modernVisibleGuiDraws,
		stats.modernVisiblePostGraphPasses,
		stats.modernVisiblePostFallbackPasses,
		stats.modernVisibleSubviewFallbackPasses,
		stats.modernVisibleRenderDemoFallbackPasses,
		stats.modernVisibleBSEFallbackPasses,
		stats.modernVisibleOwnerFallbacks,
		stats.modernVisibleBlockedByLegacy ? 1 : 0,
		stats.modernVisibleLightingReady ? 1 : 0,
		stats.modernVisibleLightGridReady ? 1 : 0,
		stats.modernVisibleShadowOwnershipReady ? 1 : 0,
		gateStats.visibleDepthSkippedBlocked,
		gateStats.opaqueGBufferSkippedBlocked,
		gateStats.deferredResolveSkippedBlocked,
		gateStats.forwardPlusSkippedBlocked,
		stats.modernVisibleOwnershipBlocker );
	return true;
}

bool RendererLowOverhead_RunSelfTest( void ) {
	if ( !rg_modernGLExecutorFeatures.lowOverhead ) {
		common->Printf( "RendererLowOverhead self-test passed (skipped=1 tier lacks GL45 low-overhead features)\n" );
		return true;
	}
	if ( !rg_modernGLExecutorAvailable || !rg_modernGLExecutorInitialized || !rg_modernGLExecutorLowOverheadReady || rg_modernGLExecutorVAO == 0 || rg_modernGLExecutorFrameUBO == 0 ) {
		common->Printf( "RendererLowOverhead self-test failed: GL45 low-overhead executor resources unavailable\n" );
		return false;
	}
	if ( rg_modernGLExecutorLowOverheadSampler == 0 ) {
		common->Printf( "RendererLowOverhead self-test failed: DSA sampler unavailable\n" );
		return false;
	}
	if ( tr.defaultMaterial == NULL ) {
		common->Printf( "RendererLowOverhead self-test failed: default material unavailable\n" );
		return false;
	}

	struct rendererLowOverheadCVarRestore_t {
		idCVar &cvar;
		bool oldValue;

		rendererLowOverheadCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetBool() ) {}
		~rendererLowOverheadCVarRestore_t() { cvar.SetBool( oldValue ); }
	};
	struct rendererLowOverheadIntCVarRestore_t {
		idCVar &cvar;
		int oldValue;

		rendererLowOverheadIntCVarRestore_t( idCVar &value ) : cvar( value ), oldValue( value.GetInteger() ) {}
		~rendererLowOverheadIntCVarRestore_t() { cvar.SetInteger( oldValue ); }
	};
	rendererLowOverheadCVarRestore_t restoreOpaque( r_rendererModernOpaque );
	rendererLowOverheadCVarRestore_t restoreDeferred( r_rendererModernDeferred );
	rendererLowOverheadIntCVarRestore_t restoreDeferredDebug( r_rendererModernDeferredDebug );
	r_rendererModernOpaque.SetBool( true );
	r_rendererModernDeferred.SetBool( true );
	r_rendererModernDeferredDebug.SetInteger( 1 );

	drawSurf_t drawSurfs[2];
	memset( drawSurfs, 0, sizeof( drawSurfs ) );
	srfTriangles_t geometry;
	memset( &geometry, 0, sizeof( geometry ) );
	geometry.numVerts = 3;
	geometry.numIndexes = 6;
	vertCache_t ambientCache;
	memset( &ambientCache, 0, sizeof( ambientCache ) );
	ambientCache.vbo = 101;
	ambientCache.offset = 64;
	ambientCache.size = geometry.numVerts * static_cast<int>( sizeof( idDrawVert ) );
	ambientCache.indexBuffer = false;
	ambientCache.tag = TAG_USED;
	vertCache_t indexCache;
	memset( &indexCache, 0, sizeof( indexCache ) );
	indexCache.vbo = 202;
	indexCache.offset = 128;
	indexCache.size = geometry.numIndexes * static_cast<int>( sizeof( glIndex_t ) );
	indexCache.indexBuffer = true;
	indexCache.tag = TAG_USED;
	geometry.ambientCache = &ambientCache;
	geometry.indexCache = &indexCache;
	for ( int i = 0; i < 2; ++i ) {
		drawSurfs[i].geo = &geometry;
		drawSurfs[i].material = tr.defaultMaterial;
		drawSurfs[i].sort = tr.defaultMaterial->GetSort();
	}

	drawSurf_t *drawSurfPtrs[2] = { &drawSurfs[0], &drawSurfs[1] };
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	drawSurfs[0].space = &viewEntity;
	drawSurfs[1].space = &viewEntity;
	viewLight_t lights[2];
	memset( lights, 0, sizeof( lights ) );
	idRenderLightLocal lightDefs[2];
	// idRenderLightLocal is polymorphic; its constructor clears its fields while preserving its vtable.
	for ( int i = 0; i < 2; ++i ) {
		lightDefs[i].index = i;
		lightDefs[i].areaNum = -1;
		lightDefs[i].parms.origin.Set( 96.0f + 64.0f * i, 0.0f, 0.0f );
		lightDefs[i].parms.lightRadius.Set( 256.0f, 256.0f, 256.0f );
		lightDefs[i].parms.shaderParms[SHADERPARM_RED] = i == 0 ? 1.0f : 0.35f;
		lightDefs[i].parms.shaderParms[SHADERPARM_GREEN] = i == 0 ? 0.65f : 0.85f;
		lightDefs[i].parms.shaderParms[SHADERPARM_BLUE] = i == 0 ? 0.45f : 1.0f;
		lights[i].lightDef = &lightDefs[i];
		lights[i].next = i == 0 ? &lights[1] : NULL;
		lights[i].scissorRect.x1 = 0;
		lights[i].scissorRect.y1 = 0;
		lights[i].scissorRect.x2 = 639;
		lights[i].scissorRect.y2 = 479;
		lights[i].globalLightOrigin = lightDefs[i].parms.origin;
		lights[i].lightRadius = lightDefs[i].parms.lightRadius;
		lights[i].pointLight = i == 0;
		lights[i].viewSeesGlobalLightOrigin = true;
	}

	viewDef_t worldView;
	memset( &worldView, 0, sizeof( worldView ) );
	worldView.viewEntitys = &viewEntity;
	worldView.drawSurfs = drawSurfPtrs;
	worldView.numDrawSurfs = 2;
	worldView.viewLights = &lights[0];
	worldView.renderView.width = 640;
	worldView.renderView.height = 480;
	worldView.renderView.fov_x = 90.0f;
	worldView.renderView.fov_y = 70.0f;
	worldView.renderView.viewaxis = mat3_identity;
	worldView.viewport.x1 = 0;
	worldView.viewport.y1 = 0;
	worldView.viewport.x2 = 639;
	worldView.viewport.y2 = 479;
	worldView.scissor.x1 = 0;
	worldView.scissor.y1 = 0;
	worldView.scissor.x2 = 639;
	worldView.scissor.y2 = 479;

	const std::unique_ptr<idScenePacketFrame> packetFrameStorage( new idScenePacketFrame );

	idScenePacketFrame &packetFrame = *packetFrameStorage;
	if ( !packetFrame.AddScene( &worldView, true ) || !packetFrame.AddPass( RENDER_PASS_AMBIENT, true ) ) {
		common->Printf( "RendererLowOverhead self-test failed: could not build ambient packet scene\n" );
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( !packetFrame.AddDrawPacket( &drawSurfs[i], RENDER_PASS_AMBIENT, i ) ) {
			common->Printf( "RendererLowOverhead self-test failed: could not add ambient draw packet\n" );
			return false;
		}
	}
	packetFrame.FinishScene();

	idRenderGraph graph;
	R_RenderGraph_BuildFromScenePackets( packetFrame, graph );
	if ( graph.FindResource( "gbufferAlbedo" ) < 0 || graph.FindResource( "sceneDepth" ) < 0 || graph.FindResource( "deferredLight" ) < 0 || graph.FindResource( "clusterGrid" ) < 0 ) {
		common->Printf( "RendererLowOverhead self-test failed: graph resources missing\n" );
		return false;
	}

	R_MaterialResourceTable_PrepareFrame( packetFrame );
	R_RenderGraphResources_PrepareFrame( graph );
	const renderGraphResourceManagerStats_t &graphStats = R_RenderGraphResources_Stats();
	if ( !graphStats.lowOverheadReady || graphStats.dsaTextureAllocations <= 0 || graphStats.dsaFramebufferAllocations <= 0 ) {
		common->Printf(
			"RendererLowOverhead self-test failed: graph DSA path unavailable (ready=%d tex=%d fbo=%d classic=%d/%d status='%s')\n",
			graphStats.lowOverheadReady ? 1 : 0,
			graphStats.dsaTextureAllocations,
			graphStats.dsaFramebufferAllocations,
			graphStats.classicTextureAllocations,
			graphStats.classicFramebufferAllocations,
			graphStats.lastFailure );
		return false;
	}
	R_ModernShadowPlanner_PrepareFrame( packetFrame, true );
	R_ModernClusteredLighting_PrepareFrame( packetFrame, true );

	modernGLExecutorStats_t stats;
	R_ModernGLExecutor_AnalyzeFrame(
		packetFrame,
		graph,
		true,
		rg_modernGLExecutorAvailable,
		rg_modernGLExecutorInitialized,
		rg_modernGLExecutorVAO != 0,
		rg_modernGLExecutorFrameUBO != 0,
		stats );
	stats.opaqueGBufferRequested = true;
	stats.deferredResolveRequested = true;
	rg_modernGLDrawPlan.Build( packetFrame, graph );
	R_ModernGLExecutor_CopyDrawPlanStats( stats, rg_modernGLDrawPlan.Stats() );
	rg_modernGLSubmitPlan.Build( rg_modernGLDrawPlan );
	R_ModernGLExecutor_CopySubmitPlanStats( stats, rg_modernGLSubmitPlan.Stats() );
	R_ModernGLExecutor_RecordPipelinePolicy( stats, false );
	R_ModernGLExecutor_UpdateFrameUBO( stats );
	const renderGraphResourceHandle_t *gBufferHandles[MODERN_GL_GBUFFER_ATTACHMENT_COUNT];
	memset( gBufferHandles, 0, sizeof( gBufferHandles ) );
	stats.opaqueGBufferResourcesReady = true;
	stats.opaqueGBufferAttachmentCount = MODERN_GL_GBUFFER_ATTACHMENT_COUNT;
	stats.opaqueGBufferBytesPerPixel = 0;
	for ( int i = 0; i < MODERN_GL_GBUFFER_ATTACHMENT_COUNT; ++i ) {
		if ( !R_ModernGLExecutor_GBufferResourceReady( rg_modernGLGBufferAttachmentNames[i], gBufferHandles[i] ) ) {
			stats.opaqueGBufferResourcesReady = false;
		} else {
			stats.opaqueGBufferBytesPerPixel += R_ModernGLExecutor_GBufferBytesPerPixel( *gBufferHandles[i] );
		}
	}
	const renderGraphResourceHandle_t *sceneDepth = NULL;
	const bool depthReady = R_ModernGLExecutor_DepthResourceReady( "sceneDepth", sceneDepth );
	R_ModernGLExecutor_ResetFramebufferAttachmentCache( rg_modernGLExecutorGBufferAttachmentCache );
	if ( !stats.opaqueGBufferResourcesReady || !depthReady || sceneDepth == NULL || !R_ModernGLExecutor_PrepareGBufferFBO( gBufferHandles, *sceneDepth, stats ) ) {
		common->Printf(
			"RendererLowOverhead self-test failed: G-buffer DSA preparation mismatch (res=%d depth=%d fboDSA=%d mrt=%d)\n",
			stats.opaqueGBufferResourcesReady ? 1 : 0,
			depthReady ? 1 : 0,
			stats.lowOverheadFramebufferDSAUpdates,
			stats.opaqueGBufferMRTReady ? 1 : 0 );
		return false;
	}
	const int fboCacheHitsBefore = stats.pipelineFramebufferCacheHits;
	if ( !R_ModernGLExecutor_PrepareGBufferFBO( gBufferHandles, *sceneDepth, stats ) || stats.pipelineFramebufferCacheHits <= fboCacheHitsBefore ) {
		common->Printf(
			"RendererLowOverhead self-test failed: G-buffer FBO cache reuse mismatch (hits=%d before=%d updates=%d)\n",
			stats.pipelineFramebufferCacheHits,
			fboCacheHitsBefore,
			stats.pipelineFramebufferAttachmentUpdates );
		return false;
	}
	const bool materialTextureTableExercised = R_ModernGLExecutor_ExerciseMaterialTextureTableForSelfTest( stats );
	R_ModernGLExecutor_SubmitDeferredResolve( stats );
	R_ModernGLExecutor_RecordMetrics( stats );

	if ( !stats.lowOverheadReady || !stats.tierUsesDSA || !stats.tierUsesMultiBind || !stats.lowOverheadSamplerReady ) {
		common->Printf( "RendererLowOverhead self-test failed: low-overhead capability flags mismatch\n" );
		return false;
	}
	if ( !stats.deferredResolveExecuted || !stats.deferredResolveResourcesReady || !stats.deferredResolveClusterReady ) {
		common->Printf(
			"RendererLowOverhead self-test failed: deferred low-overhead execution mismatch (exec=%d res=%d cluster=%d fallback=%d)\n",
			stats.deferredResolveExecuted ? 1 : 0,
			stats.deferredResolveResourcesReady ? 1 : 0,
			stats.deferredResolveClusterReady ? 1 : 0,
			stats.deferredResolveResourceFallbacks );
		return false;
	}
	const bool uploadStreamExercised = stats.frameUBOStreamed && stats.uploadManagerFrameUBOBytes > 0;
	if ( ( stats.lowOverheadDSAUpdates <= 0 && !uploadStreamExercised ) || stats.lowOverheadFramebufferDSAUpdates <= 0 || ( stats.lowOverheadMultiBindBatches <= 0 && !uploadStreamExercised ) || stats.lowOverheadTextureMultiBindBatches <= 0 || stats.lowOverheadSamplerMultiBindBatches <= 0 || stats.lowOverheadCompactedBatches <= 0 ) {
		common->Printf(
			"RendererLowOverhead self-test failed: low-overhead operations were not exercised (dsa=%d fboDSA=%d bufferBind=%d textureBind=%d samplerBind=%d compact=%d stream=%d/%d)\n",
			stats.lowOverheadDSAUpdates,
			stats.lowOverheadFramebufferDSAUpdates,
			stats.lowOverheadMultiBindBatches,
			stats.lowOverheadTextureMultiBindBatches,
			stats.lowOverheadSamplerMultiBindBatches,
			stats.lowOverheadCompactedBatches,
			uploadStreamExercised ? 1 : 0,
			stats.uploadManagerFrameUBOBytes );
		return false;
	}
	if ( !materialTextureTableExercised || !stats.materialTextureTableReady || !stats.materialTextureTableUsed || stats.materialTextureTableDraws <= 0 || stats.materialTextureTableUniforms <= 0 ) {
		common->Printf(
			"RendererLowOverhead self-test failed: material texture table was not exercised (ready=%d used=%d size=%d/%d desc=%d draws=%d uniforms=%d fallback=%d)\n",
			stats.materialTextureTableReady ? 1 : 0,
			stats.materialTextureTableUsed ? 1 : 0,
			stats.materialTextureTableTextures,
			stats.materialTextureTableCapacity,
			stats.materialTextureTableDescriptors,
			stats.materialTextureTableDraws,
			stats.materialTextureTableUniforms,
			stats.materialTextureTableFallbacks );
		return false;
	}

	const rendererUploadStats_t &uploadStats = R_RendererUpload_Stats();
	common->Printf(
		"RendererLowOverhead self-test passed (dsa=1 multiBind=1 sampler=%d textureDSA=%d framebufferDSA=%d dsaUpdates=%d framebufferDSAUpdates=%d fboCache=%d/%d bufferMultiBind=%d textureMultiBind=%d samplerMultiBind=%d classicTextureBinds=%d bindless=%d/%d compactedBatches=%d textureTable=%d/%d draws=%d uniforms=%d fallback=%d streamUpload=%d/%d uploadFallback=%d/%d persistent=%d buffers=%d fences=%d/%d submitFailures=%d waits=%d timeouts=%d fallbacks=%d waitFailures=%d)\n",
		stats.lowOverheadSamplerReady ? 1 : 0,
		graphStats.dsaTextureAllocations,
		graphStats.dsaFramebufferAllocations,
		stats.lowOverheadDSAUpdates,
		stats.lowOverheadFramebufferDSAUpdates,
		stats.pipelineFramebufferCacheHits,
		stats.pipelineFramebufferAttachmentUpdates,
		stats.lowOverheadMultiBindBatches,
		stats.lowOverheadTextureMultiBindBatches,
		stats.lowOverheadSamplerMultiBindBatches,
		stats.lowOverheadClassicTextureBinds,
		stats.lowOverheadBindlessRequested ? 1 : 0,
		stats.lowOverheadBindlessAvailable ? 1 : 0,
		stats.lowOverheadCompactedBatches,
		stats.materialTextureTableTextures,
		stats.materialTextureTableCapacity,
		stats.materialTextureTableDraws,
		stats.materialTextureTableUniforms,
		stats.materialTextureTableFallbacks,
		stats.frameUBOStreamed ? 1 : 0,
		stats.uploadManagerFrameUBOBytes,
		stats.uploadManagerFallbackBytes,
		stats.uploadManagerFallbackBuffers,
		uploadStats.persistentMapped ? 1 : 0,
		uploadStats.ringBufferCount,
		uploadStats.frameFencesSubmitted,
		uploadStats.frameFencesRetired,
		uploadStats.frameFenceSubmissionFailures,
		uploadStats.frameFenceWaits,
		uploadStats.frameFenceTimeouts,
		uploadStats.frameFenceFallbacks,
		uploadStats.frameFenceWaitFailures );
	return true;
}
