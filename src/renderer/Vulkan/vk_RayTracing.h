// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VK_RAY_TRACING_H__
#define __VK_RAY_TRACING_H__

/*
===============================================================================

	Vulkan Hardware Ray Tracing Subsystem (RT-02 .. RT-06).

	Manages:
	- Bindless 2D image descriptor array (generation-tracked, UPDATE_AFTER_BIND)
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

static const uint32_t RT_TEX_INVALID         = 0xFFFFFFFFu;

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
	uint32_t viewportInfo[ 4 ];
	uint32_t counts[ 4 ];
	float    calibration[ 4 ];
	float    skyInfo[ 4 ];
	float    tuning[ 4 ];
	float    vpRect[ 4 ];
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

// Lifecycle & availability
void	VK_RayTracing_Init( void );
void	VK_RayTracing_Shutdown( void );
void	VK_RayTracing_BeginFrame( int slot );
void	VK_RayTracing_OnWorldChanged( void );
void	VK_RayTracing_ResetAccumulation( void );
bool	VK_RayTracing_IsAvailable( void );
int		VK_RayTracing_ActiveMode( void );
void	VK_RayTracing_PublishAvailabilityCVars( void );

// Per-view scene, BLAS/TLAS, G-buffer, and passes
void	VK_RayTracing_MarkPortalSkyDrawn( void );
// A sky the raster draws over the RT composite: the `sky` keyword, or the
// skybox and wobblesky cube texgens that stock Quake 4 skies use without it.
bool	VK_RayTracing_MaterialIsSky( const class idMaterial *material );
bool	VK_RayTracing_PrepareView( const struct viewDef_s *viewDef );
bool	VK_RayTracing_ViewReady( const struct viewDef_s *viewDef );

// RT-03 Hybrid Shadows hooks (consumed by vk_Interactions.cpp)
bool				VK_RayTracing_HybridShadowsActive( const struct viewDef_s *viewDef );
VkPipelineLayout	VK_RayTracing_ShadowInteractionPipelineLayout( void );
VkPipeline			VK_RayTracing_ShadowInteractionPipeline( bool transparent );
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

// Internal pass-layer hooks shared between vk_RayTracing.cpp and vk_RayTracingPasses.cpp
VkDescriptorSetLayout	VK_RT_GetSceneSetLayout( void );
const vkRTFrameParams_t &VK_RT_GetLastFrameParams( void );
bool					VK_RT_GetViewCameraChanged( void );
bool					VK_RT_ViewHasPortalSky( void );
uint8_t					VK_RT_ClassifyMaterial( const class idMaterial *material );
void					VK_RT_InitPasses( void );
void					VK_RT_ShutdownPasses( void );
bool					VK_RT_RenderGBuffer( const struct viewDef_s *viewDef );
void					VK_RT_ResetPassHistory( void );
void					VK_RT_GetPassMemoryBytes( uint64_t &outImageBytes, uint64_t &outReservoirBytes );
void					VK_RT_InvalidateShadowPipelines( void );

#endif /* !__VK_RAY_TRACING_H__ */
