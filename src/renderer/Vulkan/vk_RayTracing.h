// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VK_RAY_TRACING_H__
#define __VK_RAY_TRACING_H__

/*
===============================================================================

	Vulkan Hardware Ray Tracing Subsystem (RT-02 .. RT-06).

	Manages:
	- Bindless 2D image descriptor array (generation-tracked, PARTIALLY_BOUND)
	- Persistent device-local static geometry pool & per-frame dynamic pool
	- Static BLAS cache with asynchronous compaction & LRU memory budgeting
	- Dynamic/skinned BLAS pool with refit/rebuild selection
	- Per-view TLAS + material/light/emissive tables + Rule 6 calibration
	- RT-03 Hybrid effects (RT shadows, RTAO, RTR)
	- RT-04 Multi-bounce path tracer & converged reference mode
	- RT-05 ReSTIR-DI light sampling, SVGF denoiser, GPLv3 spatial upscaler

	Zero GPU allocations or commands run while r_rayTracing == 0.

===============================================================================
*/

#include "volk.h"
#include "VulkanDevice.h"

struct viewDef_s;
struct viewLight_s;
struct drawSurf_s;

// Instance visibility masks (must match rt_common.glsl)
// Hardware 8-bit TLAS masks filter invisible shadow-proxy brushes and
// noSelfShadow casters directly in BVH traversal with zero shader any-hit cost.
static const uint32_t RT_MASK_OPAQUE_CASTER      = 0x01u;
static const uint32_t RT_MASK_NOSELF_CASTER      = 0x02u;
static const uint32_t RT_MASK_SHADOW_ONLY        = 0x04u;
static const uint32_t RT_MASK_SHADOW_ONLY_NOSELF = 0x08u;
static const uint32_t RT_MASK_PLAYER_BODY        = 0x10u;
static const uint32_t RT_MASK_VIEW_WEAPON        = 0x20u;
static const uint32_t RT_MASK_EMISSIVE           = 0x40u;
static const uint32_t RT_MASK_NO_SHADOW          = 0x80u;
static const uint32_t RT_SHADOW_MASK             = RT_MASK_OPAQUE_CASTER | RT_MASK_NOSELF_CASTER
	| RT_MASK_SHADOW_ONLY | RT_MASK_SHADOW_ONLY_NOSELF | RT_MASK_PLAYER_BODY;
static const uint32_t RT_SHADOW_MASK_SKIP_NOSELF = RT_MASK_OPAQUE_CASTER
	| RT_MASK_SHADOW_ONLY | RT_MASK_PLAYER_BODY;

// Instance flags (RTInstanceDesc.geo.w bits 16..23)
static const uint32_t RT_INST_DYNAMIC        = 1u << 0u;
static const uint32_t RT_INST_NO_SELF_SHADOW = 1u << 1u;
static const uint32_t RT_INST_TWO_SIDED      = 1u << 2u;
static const uint32_t RT_INST_TRANSLUCENT    = 1u << 3u;
static const uint32_t RT_INST_EMISSIVE       = 1u << 4u;
static const uint32_t RT_INST_WEAPON         = 1u << 5u;
static const uint32_t RT_INST_PLAYER_BODY    = 1u << 6u;
static const uint32_t RT_INST_ALPHA_TEST     = 1u << 7u;

// Material flags (RTMaterial.uvMatrixS.w)
static const uint32_t RT_MAT_PBR             = 1u << 0u;
static const uint32_t RT_MAT_NORMAL_XYZ      = 1u << 1u;
static const uint32_t RT_MAT_NORMAL_RG       = 1u << 2u;
static const uint32_t RT_MAT_GLASS           = 1u << 3u;
static const uint32_t RT_MAT_WATER           = 1u << 4u;
static const uint32_t RT_MAT_SKY             = 1u << 5u;
static const uint32_t RT_MAT_ALPHA_TEST      = 1u << 6u;
static const uint32_t RT_MAT_EMISSIVE        = 1u << 7u;
static const uint32_t RT_MAT_REFLECTIVE      = 1u << 8u;
static const uint32_t RT_MAT_TRANSLUCENT     = 1u << 9u;
static const uint32_t RT_MAT_ORM_PACKED      = 1u << 10u;
static const uint32_t RT_MAT_SHADOW_ONLY     = 1u << 11u;
static const uint32_t RT_MAT_SVC_MODULATE      = 1u << 12u;
static const uint32_t RT_MAT_SVC_INVERSE       = 1u << 13u;
static const uint32_t RT_MAT_MIRROR            = 1u << 14u;
static const uint32_t RT_MAT_ALBEDO_LINEAR_TEX       = 1u << 15u;
static const uint32_t RT_MAT_EMIS_LINEAR_TEX         = 1u << 16u;
static const uint32_t RT_MAT_BLEND_ALBEDO_LINEAR_TEX = 1u << 17u;

// Light flags (RTLight.colorFlags.w)
static const uint32_t RT_LIGHT_POINT         = 1u << 0u;
static const uint32_t RT_LIGHT_PARALLEL      = 1u << 1u;
static const uint32_t RT_LIGHT_AMBIENT       = 1u << 2u;
static const uint32_t RT_LIGHT_NO_SHADOWS    = 1u << 3u;
static const uint32_t RT_LIGHT_OFFSCREEN     = 1u << 4u;

// Frame flags (RTFrameParams.counts.w)
static const uint32_t RT_FLAG_HYBRID         = 1u << 0u;
static const uint32_t RT_FLAG_PATHTRACE      = 1u << 1u;
static const uint32_t RT_FLAG_RESTIR         = 1u << 2u;
static const uint32_t RT_FLAG_DENOISE        = 1u << 3u;
static const uint32_t RT_FLAG_PRIMARY_RAYS   = 1u << 4u;
static const uint32_t RT_FLAG_REFERENCE_ACC  = 1u << 5u;
static const uint32_t RT_FLAG_LINEAR_TARGET  = 1u << 6u;
static const uint32_t RT_FLAG_LOWER_ORIGIN   = 1u << 7u;
static const uint32_t RT_FLAG_HAS_MOTION     = 1u << 8u;
static const uint32_t RT_FLAG_SHADOWS        = 1u << 9u;
static const uint32_t RT_FLAG_AO             = 1u << 10u;
static const uint32_t RT_FLAG_REFLECTIONS    = 1u << 11u;
static const uint32_t RT_FLAG_LIGHT_GRID     = 1u << 12u;
static const uint32_t RT_FLAG_IRRAD_CACHE    = 1u << 13u;
static const uint32_t RT_FLAG_SH1_DETAIL     = 1u << 14u;
static const uint32_t RT_FLAG_HYBRID_GI      = 1u << 15u;

static const uint32_t RT_TEX_INVALID         = 0xFFFFFFFFu;

// Cascaded GPU spatial light grid (RT-09): 3 cascades x 16 x 16 x 8 = 6144 cells
static const uint32_t RT_LIGHT_GRID_CASCADES = 3u;
static const uint32_t RT_LIGHT_GRID_DIM_X    = 16u;
static const uint32_t RT_LIGHT_GRID_DIM_Y    = 16u;
static const uint32_t RT_LIGHT_GRID_DIM_Z    = 8u;
static const uint32_t RT_LIGHT_GRID_CELLS    = RT_LIGHT_GRID_CASCADES * RT_LIGHT_GRID_DIM_X * RT_LIGHT_GRID_DIM_Y * RT_LIGHT_GRID_DIM_Z;
static const uint32_t RT_LIGHT_GRID_CELL_BYTES = 128u; // header(16) + 16 lightIdx(64) + 12 emissiveIdx(48)

// Camera-adaptive hashed world-space irradiance cache (RT-10, SHARC-style clean-room)
static const uint32_t RT_IRRAD_CACHE_ENTRIES = 262144u; // 2^18 entries: 4 MiB accum + 8 MiB resolved = 12 MiB

// Exact GPU-matching structs (verified by static_assert in vk_RayTracing.cpp)
struct vkRTVertex_t {
	float posU[ 4 ];       // xyz = local pos, w = st.x
	float normV[ 4 ];      // xyz = local normal, w = st.y
	float tangentS[ 4 ];   // xyz = local tangent0, w = bitangent sign
	float prevPosCol[ 4 ]; // xyz = previous local pos, w = packed RGBA8 color
};

struct vkRTInstanceDesc_t {
	uint32_t geo[ 4 ];     // x=vertOffset, y=indexOffset, z=matIdx, w=(entityId&0xFFFF)|(flags<<16)
	float    modelRow0[ 4 ];
	float    modelRow1[ 4 ];
	float    modelRow2[ 4 ];
};

struct vkRTMaterial_t {
	uint32_t texIndices[ 4 ];    // diffuse, bump, spec/ORM, emissive
	float    diffuseColor[ 4 ];  // rgb, alphaTestThreshold (<0 opaque)
	float    specularColor[ 4 ]; // rgb, roughness
	float    emissiveColor[ 4 ]; // rgb, metallic
	float    uvMatrixS[ 4 ];     // xy, w, uintBitsToFloat(matFlags)
	float    uvMatrixT[ 4 ];     // xy, w, IOR
	float    bumpUvS[ 4 ];       // xy, w, opacity
	float    bumpUvT[ 4 ];       // xy, w, indirectEmissiveWeight
};

struct vkRTLight_t {
	float originRadius[ 4 ];
	float colorFlags[ 4 ];
	float boxRadius[ 4 ];
	float projTex[ 4 ];
	float lightProj0[ 4 ];
	float lightProj1[ 4 ];
	float lightProj2[ 4 ];
	float lightProj3[ 4 ];
	float projUvS[ 4 ]; // xy, z=offset, w=hasStageMatrix (>0.5)
	float projUvT[ 4 ]; // xy, z=offset, w=reserved
};

struct vkRTEmissiveTri_t {
	float v0Area[ 4 ];
	float v1Weight[ 4 ];
	float v2Cdf[ 4 ];
	float radiance[ 4 ];
};

struct vkRTFrameParams_t {
	float    viewProj[ 16 ];
	float    invViewProj[ 16 ];
	float    prevViewProj[ 16 ];
	float    viewMatrix[ 16 ];
	float    cameraOrigin[ 4 ];
	float    cameraForward[ 4 ];
	float    cameraRight[ 4 ];
	float    cameraUp[ 4 ];
	uint32_t viewportInfo[ 4 ]; // x=rtW, y=rtH, z=frameIndex, w=accumFrame
	uint32_t counts[ 4 ];       // x=(numDirect)|(numTotal<<16), y=numEmissives, z=numInstances, w=flags
	float    calibration[ 4 ];  // x=indirectGain, y=emissiveGain, z=ambientCarry, w=lightRadiusScale
	float    skyInfo[ 4 ];      // rgb=skyColor, w=hasSkyCube
	float    tuning[ 4 ];       // x=bounces, y=spp, z=debugMode, w=rngSeed
	float    vpRect[ 4 ];       // xy=vpOrigin, zw=nativeW, nativeH
	float    gridCenter[ 4 ];   // xyz=snapped cascade0 center, w=baseCellSize (RT-09)
	float    cacheInfo[ 4 ];    // x=voxelBaseSize, y=frameCount, z=giScale, w=rtScale (RT-10/11)
	float    jitterInfo[ 4 ];   // xy=curJitterPx, zw=prevJitterPx (in trace pixels, top-down; 0 when TAAU inactive)
};

// Cascaded GPU spatial light grid cell (128 bytes, matches GLSL RTLightGridCell)
struct vkRTLightGridCell_t {
	uint32_t header[ 4 ];       // x=numLights(<=16), y=numEmissives(<=12), z=totalOverlappingLights, w=reserved
	uint32_t lightIdx[ 16 ];
	uint32_t emissiveIdx[ 12 ];
};

// World-space irradiance cache resolved entry (32 bytes, matches GLSL RTIrradCacheCell)
struct vkRTIrradCacheCell_t {
	uint32_t keyLo;
	uint32_t keyHi;
	uint32_t ageCooldown;       // low 16=lastFrameAge, high 16=resetCooldown
	uint32_t sampleCount;
	float    radiance[ 4 ];     // rgb=resolved linear irradiance, a=variance/confidence
};

struct vkRTShadowDrawBlock_t {
	float    modelRow0[ 4 ];
	float    modelRow1[ 4 ];
	float    modelRow2[ 4 ];
	float    lightOriginRadius[ 4 ];
	uint32_t shadowFlags[ 4 ];
	float    shadowBias[ 4 ];
	float    lightProjS[ 4 ];	// the light's own box (point and parallel lights), for the
	float    lightProjT[ 4 ];	// classic shadow-caster clip: s, t and falloff in [0, 1]
	float    lightProjF[ 4 ];
};

// Per-frame immutable snapshot of RT CVars and main-thread tr.* flags captured
// before threaded execution so mid-frame console edits never tear layouts or modes.
struct vkRTFrameSnapshot_t {
	int    rayTracing;
	bool   forceFallback;
	bool   shadows;
	bool   ao;
	bool   reflections;
	bool   gi;
	bool   restir;
	bool   denoise;
	bool   primaryRays;
	bool   referenceAccumulate;
	bool   lightGrid;
	bool   irradianceCache;
	bool   sh1Detail;
	bool   upscale;
	int    taau;
	bool   litParticles;
	bool   halfResEffects;
	bool   deterministic;
	bool   pbrMaterials;
	bool   rShadows;
	bool   skipDecals;
	bool   skipDynamicTextures;
	bool   stereoActive;
	bool   takingScreenshot;
	bool   tiledScreenshot;
	int    bounces;
	int    samplesPerPixel;
	int    debug;
	int    memoryBudgetMB;
	float  scale;
	float  lightRadius;
	float  indirectScale;
	float  emissiveScale;
	float  lightScale;
	float  znear;
	float  offsetUnits;
	float  offsetFactor;
};

// Lifecycle & availability
void	VK_RayTracing_Init( void );
void	VK_RayTracing_Shutdown( void );
void	VK_RayTracing_PrebuildWorldBLAS( const class idRenderWorldLocal *world );
void	VK_RayTracing_SnapshotFrameState( void );
const vkRTFrameSnapshot_t &VK_RT_FrameSnapshot( void );
bool	VK_RayTracing_HasPendingRetirements( void );
void	VK_RayTracing_BeginFrame( int slot );
void	VK_RayTracing_OnWorldChanged( void );
void	VK_RayTracing_OnImagesReloaded( void );
void	VK_RayTracing_ResetAccumulation( void );
bool	VK_RayTracing_IsAvailable( void );
int		VK_RayTracing_ActiveMode( void );
void	VK_RayTracing_PublishAvailabilityCVars( void );

// Per-view scene, BLAS/TLAS, G-buffer, and passes
void	VK_RayTracing_MarkPortalSkyDrawn( void );
// A sky the raster draws over the RT composite: the `sky` keyword, or the
// skybox and wobblesky cube texgens that stock Quake 4 skies use without it.
bool	VK_RayTracing_MaterialIsSky( const class idMaterial *material );
bool	VK_RayTracing_SurfaceOwnedByPathTracer( const struct drawSurf_s *surf );
bool	VK_RayTracing_PrepareView( const struct viewDef_s *viewDef );
bool	VK_RayTracing_ViewReady( const struct viewDef_s *viewDef );

// RT-03 Hybrid Shadows, RT-13 Volumetrics & RT Lit Particles hooks (consumed by vk_Interactions.cpp / vk_PostProcess.cpp / vk_GuiExecutor.cpp)
bool				VK_RayTracing_HybridShadowsActive( const struct viewDef_s *viewDef );
VkPipelineLayout	VK_RayTracing_ShadowInteractionPipelineLayout( bool pbrBlend = false );
VkPipeline			VK_RayTracing_ShadowInteractionPipeline( bool transparent, bool pbrBlend = false );
bool				VK_RayTracing_VolumetricReady( void );
VkPipeline			VK_RayTracing_VolumetricPipeline( VkShaderModule vertModule );
bool				VK_RayTracing_LitParticlesActive( const struct viewDef_s *viewDef );
VkPipeline			VK_RayTracing_LitParticlePipeline( int drawStateBits );
VkDescriptorSet		VK_RayTracing_SceneDescriptorSet( int slot );
int					VK_RayTracing_AllocShadowDrawBlock( const struct viewDef_s *viewDef,
						const struct viewLight_s *vLight, const struct drawSurf_s *surf, bool localReceiver );
void				VK_RayTracing_FlushShadowDrawRing( void );

// RT-03 Hybrid RTAO + RTR pass & RT-04/05 Path Traced pass
bool	VK_RayTracing_RunHybridEffects( const struct viewDef_s *viewDef );
bool	VK_RayTracing_RunPathTracedView( const struct viewDef_s *viewDef );

// Diagnostics & memory telemetry (VK-06 / RT-02 / gfxInfo)
void	VK_RayTracing_PrintInfo( void );

// Material surface classification cache bits (shared between core & G-buffer pass)
static const uint8_t RT_CLASS_GLASS          = 1u << 0u;
static const uint8_t RT_CLASS_WATER          = 1u << 1u;
static const uint8_t RT_CLASS_METAL          = 1u << 2u;
static const uint8_t RT_CLASS_MIRROR         = 1u << 3u;
static const uint8_t RT_CLASS_LIT_DECAL      = 1u << 4u;
static const uint8_t RT_CLASS_LIVE_SCREEN    = 1u << 5u;

// Internal pass-layer hooks shared between vk_RayTracing.cpp and vk_RayTracingPasses.cpp
VkDescriptorSetLayout	VK_RT_GetSceneSetLayout( void );
const vkRTFrameParams_t &VK_RT_GetLastFrameParams( void );
bool					VK_RT_GetViewCameraChanged( void );
bool					VK_RT_ViewHasPortalSky( void );
int						VK_RT_ActiveEye( void );
bool					VK_RT_EyeReusedSharedScene( void );
uint64_t				VK_RT_FrameCounter( void );
void					VK_RT_RequestIrradCacheClear( void );
uint8_t					VK_RT_ClassifyMaterial( const class idMaterial *material );
bool					VK_RT_InitPasses( void );
void					VK_RT_ShutdownPasses( void );
void					VK_RT_BeginPassFrame( int slot );
bool					VK_RT_RenderGBuffer( const struct viewDef_s *viewDef );
bool					VK_RT_HasMotionHistory( const struct viewDef_s *viewDef );
void					VK_RT_GetTraceExtent( const struct viewDef_s *viewDef, uint32_t &outW, uint32_t &outH, float &outScale );
bool					VK_RT_WantTaau( const struct viewDef_s *viewDef );
void					VK_RT_BeginViewJitter( const struct viewDef_s *viewDef, int eyeIdx );
void					VK_RT_GetJitterPx( int eyeIdx, float outCur[ 2 ], float outPrev[ 2 ] );
void					VK_RT_ResetPassHistory( void );
bool					VK_RT_HasPendingPassRetirements( void );
void					VK_RT_GetPassMemoryBytes( uint64_t &outImageBytes, uint64_t &outReservoirBytes );
void					VK_RT_InvalidateShadowPipelines( void );
struct vkRTGpuPackJob_t {
	uint32_t srcWordOffset; // uint32 offset into vkExec.vertexRings[slot] (idDrawVert = 16 uints)
	uint32_t dstVertOffset; // vkRTVertex_t element offset into vkRT.dynVertBufs[slot]
	uint32_t numVerts;
};

void					VK_RT_RunLightGridBuild( VkCommandBuffer cmd, int slot, bool emitBarrier = true );
void					VK_RT_RunIrradianceCacheResolve( VkCommandBuffer cmd, int slot, bool emitTrailingBarrier = true, bool emitLeadingBarrier = true );
bool					VK_RT_LightGridAvailable( void );
bool					VK_RT_IrradianceCacheAvailable( void );
bool					VK_RT_LightGridBuiltInPrepare( void );
void					VK_RT_RunSkinPackJobs( VkCommandBuffer cmd, int slot, VkBuffer srcVertexRing,
							uint32_t srcRingGen, VkBuffer dstDynVertBuf,
							const vkRTGpuPackJob_t *jobs, uint32_t count );

#endif /* !__VK_RAY_TRACING_H__ */
