// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan 2D/GUI executor (Phase D,
	docs/dev/archive/2026-10-18/plans/2026-07-18-vulkan-phase-d.md).

	Draws the engine's 2D views (main menu, console, HUD overlays, ROQ
	cinematics) on the swapchain. The contract mirrors the GL reference
	(RB_STD_DrawShaderPasses): 2D views arrive as RC_DRAW_VIEW commands
	whose viewDef->viewEntitys is NULL, with a front-end-built ortho
	projection, pre-evaluated shader registers, paint-order drawSurfs, and
	CPU-resident geometry (the vertex cache runs CPU-backed under Vulkan).

	Frame shape: the first clear/draw of a frame opens the swapchain
	rendering; RC_SWAP_BUFFERS closes and presents. Geometry streams
	through per-frame-in-flight host-visible rings; images bind through a
	per-image descriptor cache keyed on the image generation.

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"
#include "../GaussianBlurCore.h"
#include "../LevelShotDepth.h"
#include "../Model_local.h"
#include "../RenderModuleAPI.h"
#include "../HDRExposureCore.h"
#include "../BuiltinModelPreviewShader.h"

#undef snprintf
#undef vsnprintf
#ifndef INT_MAX
#define INT_MAX		2147483647
#endif
#ifndef INT_MIN
#define INT_MIN		( -2147483647 - 1 )
#endif
#ifndef UINT_MAX
#define UINT_MAX	0xffffffffu
#endif
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include "volk.h"
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "VulkanPassTrace.h"
#include "VulkanStateCache.h"
#include "vk_PBRProbes.h"
#include "VulkanGpuFrameTiming.h"
#include "../ClassicGuiDomain.h"
#include "../ClassicCinematicPostDomain.h"
#include "../ClassicSpecialFrameDomain.h"
#include "../ClassicInteractionDomain.h"
#include "../ClassicWorldAmbientDomain.h"
#include "../ClassicFogBlendDomain.h"
#include "../GpuSkinning.h"
#include "../MaterialResourceTable.h"
#include "../RendererContracts.h"
#include "../RendererMetrics.h"
#include "../ScenePackets.h"
#include "vk_Image.h"
#include "vk_ProbeSource.h"
// vk_ShadowMap.h: VK_ShadowMap_Shutdown + the point cube pool size the
// descriptor pool budgets for (Phase F2a/F2b)
#include "vk_ShadowMap.h"
#include "vk_ExecutorHooks.h"
#include "vk_HDRScene.h"
#include "vk_MaterialPrograms.h"
#include "vk_RayTracing.h"
#include "shaders/gui_shaders_spv.h"
#include "shaders/pbr_blend_spv.h"
#include "shaders/pbr_blend_hdr_spv.h"
#include "shaders/temporal_resolve_spv.h"
#include "shaders/target_test_spv.h"
#include "shaders/color_resolve_spv.h"
#include "shaders/display_color_mapping_spv.h"
#include "shaders/hdr_output_spv.h"

extern idCVar r_skipDynamicTextures;
static idCVar r_vkCopyResolveScratchReference( "r_vkCopyResolveScratchReference", "0", CVAR_RENDERER | CVAR_BOOL,
	"resolve color captures through an intermediate image even when no conversion is needed" );
static idCVar r_vkDepthCaptureLayoutReference( "r_vkDepthCaptureLayoutReference", "0", CVAR_RENDERER | CVAR_BOOL,
	"move a multisampled depth target to the sampled layout and back around each depth capture, as before" );
static idCVar r_vkDepthTargetLayoutReference( "r_vkDepthTargetLayoutReference", "0", CVAR_RENDERER | CVAR_BOOL,
	"move a multisampled depth target to the sampled layout whenever its render target is unbound and after each depth resolve, as before" );
static idCVar r_vkResourceProfile( "r_vkResourceProfile", "0", CVAR_RENDERER | CVAR_BOOL,
	"count executor resource operations for rendererVulkanMemoryInfo; reset its interval with rendererVulkanMemoryInfo reset" );
static idCVar r_vkPassTrace( "r_vkPassTrace", "0", CVAR_RENDERER | CVAR_BOOL,
	"one-shot trace of every Vulkan dynamic-rendering pass in the next frame with load/store ops; resets to 0 after printing" );
static idCVar r_vkWindowViewMultisample( "r_vkWindowViewMultisample", "1", CVAR_RENDERER | CVAR_BOOL,
	"multisample 3D views drawn straight to the window (GUI renderDef windows, captures smaller than the window) at r_multiSamples, as OpenGL's multisampled window does" );
static idCVar r_vkStateCache( "r_vkStateCache", "1", CVAR_RENDERER | CVAR_BOOL,
	"deduplicate redundant Vulkan graphics pipeline, descriptor, geometry, and dynamic-state commands across view/light/space/material/stage scopes" );

// Opt-in operation counts, not timings. No GPU query, readback or wait is
// introduced. These cover this executor only, not upload/shadow command buffers.
static struct {
	uint64 frames, descriptorHits, descriptorUpdates, descriptorRetirements;
	uint64 ringBytes, ringAllocations, targetChanges, renderingScopes, barriers, submissions;
	uint64 renderingColorLoads, renderingDepthLoads, renderingDepthStores;
	// what the geometry rings were filled with: vertex streams that are not
	// resident, index lists, the index lists of surfaces whose vertices are
	// resident (and of those, the lists of the surfaces that own the resident
	// block: light interactions draw subsets of their own over it), the two
	// streams of stencil shadow volumes, and how much of the vertex streams
	// belonged to models generated anew each frame (skinned meshes, liquids):
	// those can never be resident
	uint64 vertexStreamBytes, indexBytes, residentSurfaceIndexBytes, ownedSurfaceIndexBytes, shadowVertexBytes, shadowIndexBytes;
	uint64 deformedVertexBytes;
	// Command-buffer bind deduplication counters (VK-06 / FPS-08).
	uint64 vertexBinds, skippedVertexBinds;
	uint64 indexBinds, skippedIndexBinds;
	uint64 ambientPipelineBinds, skippedAmbientPipelineBinds;
	uint64 ambientDesc0Binds, skippedAmbientDesc0Binds;
	vkStateCacheStats_t stateCache;
} vkResourceProfile;

static vkPassTrace_t vkPassTrace;

static vkPassLoadOp_t VK_PassTrace_FromVkLoadOp( VkAttachmentLoadOp op ) {
	switch ( op ) {
		case VK_ATTACHMENT_LOAD_OP_LOAD: return VK_PASS_LOAD_LOAD;
		case VK_ATTACHMENT_LOAD_OP_CLEAR: return VK_PASS_LOAD_CLEAR;
		case VK_ATTACHMENT_LOAD_OP_DONT_CARE: return VK_PASS_LOAD_DONT_CARE;
		default: return VK_PASS_LOAD_NONE;
	}
}

static vkPassStoreOp_t VK_PassTrace_FromVkStoreOp( VkAttachmentStoreOp op ) {
	switch ( op ) {
		case VK_ATTACHMENT_STORE_OP_STORE: return VK_PASS_STORE_STORE;
		case VK_ATTACHMENT_STORE_OP_DONT_CARE: return VK_PASS_STORE_DONT_CARE;
		default: return VK_PASS_STORE_NONE;
	}
}

static void VK_Exec_BeginRenderingTracked( VkCommandBuffer cmd, const VkRenderingInfo *ri, const char *site ) {
	if ( ri != NULL && ( r_vkResourceProfile.GetBool() || vkPassTrace.armed ) ) {
		vkPassLoadOp_t colorLoad = VK_PASS_LOAD_NONE;
		vkPassStoreOp_t colorStore = VK_PASS_STORE_NONE;
		if ( ri->colorAttachmentCount > 0 && ri->pColorAttachments != NULL
				&& ri->pColorAttachments[ 0 ].imageView != VK_NULL_HANDLE ) {
			colorLoad = VK_PassTrace_FromVkLoadOp( ri->pColorAttachments[ 0 ].loadOp );
			colorStore = VK_PassTrace_FromVkStoreOp( ri->pColorAttachments[ 0 ].storeOp );
		}
		vkPassLoadOp_t depthLoad = VK_PASS_LOAD_NONE;
		vkPassStoreOp_t depthStore = VK_PASS_STORE_NONE;
		if ( ri->pDepthAttachment != NULL && ri->pDepthAttachment->imageView != VK_NULL_HANDLE ) {
			depthLoad = VK_PassTrace_FromVkLoadOp( ri->pDepthAttachment->loadOp );
			depthStore = VK_PassTrace_FromVkStoreOp( ri->pDepthAttachment->storeOp );
		}
		const bool hasStencil = ri->pStencilAttachment != NULL && ri->pStencilAttachment->imageView != VK_NULL_HANDLE;
		if ( r_vkResourceProfile.GetBool() ) {
			++vkResourceProfile.renderingScopes;
			if ( ri->colorAttachmentCount > 0 && colorLoad == VK_PASS_LOAD_LOAD ) {
				vkResourceProfile.renderingColorLoads += ri->colorAttachmentCount;
			}
			if ( depthLoad == VK_PASS_LOAD_LOAD ) {
				++vkResourceProfile.renderingDepthLoads;
			}
			if ( depthStore == VK_PASS_STORE_STORE ) {
				++vkResourceProfile.renderingDepthStores;
			}
		}
		if ( vkPassTrace.armed ) {
			VK_PassTrace_RecordPass( vkPassTrace, site, ri->renderArea.extent.width, ri->renderArea.extent.height,
				ri->colorAttachmentCount, colorLoad, colorStore, depthLoad, depthStore, hasStencil );
		}
	}
	vkCmdBeginRendering( cmd, ri );
}

static void VK_Exec_PassTraceBeginFrame( void ) {
	if ( r_vkPassTrace.GetBool() ) {
		VK_PassTrace_Arm( vkPassTrace );
	} else if ( vkPassTrace.armed ) {
		VK_PassTrace_Reset( vkPassTrace );
	}
}

static void VK_Exec_PassTraceEndFrame( void ) {
	if ( !vkPassTrace.armed ) {
		return;
	}
	common->Printf( "Vulkan pass trace: %d pass(es) (colorLoads=%llu depthLoads=%llu depthStores=%llu dropped=%d)\n",
		vkPassTrace.count + vkPassTrace.dropped,
		static_cast<unsigned long long>( vkPassTrace.frameCounts.colorLoads ),
		static_cast<unsigned long long>( vkPassTrace.frameCounts.depthLoads ),
		static_cast<unsigned long long>( vkPassTrace.frameCounts.depthStores ),
		vkPassTrace.dropped );
	for ( int i = 0; i < vkPassTrace.count; ++i ) {
		const vkPassTraceEntry_t &e = vkPassTrace.entries[ i ];
		common->Printf( "  #%d %s %ux%u colors=%u color=%s/%s depth=%s/%s stencil=%s\n",
			i + 1, e.site, e.width, e.height, e.colorAttachmentCount,
			VK_PassTrace_LoadOpName( e.colorLoad ), VK_PassTrace_StoreOpName( e.colorStore ),
			VK_PassTrace_LoadOpName( e.depthLoad ), VK_PassTrace_StoreOpName( e.depthStore ),
			e.hasStencil ? "yes" : "no" );
	}
	VK_PassTrace_Reset( vkPassTrace );
	r_vkPassTrace.SetBool( false );
}

// vk_Interactions.cpp: the Phase F1 per-light interaction pass, inserted
// between the depth fill and the ambient walks
void VK_Interactions_DrawLights( const viewDef_t *viewDef );
bool VK_ClassicInteraction_Preflight( const viewDef_t *viewDef );
void VK_ClassicInteraction_DrawOwnedView( const viewDef_t *viewDef );
// vk_Interactions.cpp: the Phase G2 fog/blend light pass, inserted between
// the two ambient walks (RB_STD_DrawView's fog point)
void VK_Fog_DrawAllLights( const viewDef_t *viewDef );
bool VK_ClassicFogBlend_Preflight( const viewDef_t *viewDef );
void VK_ClassicFogBlend_DrawOwnedView( const viewDef_t *viewDef );

// frame-scope split (Phase F2a): the swapchain rendering scope can be
// suspended for the shadow atlas caster pass and resumed with loadOp LOAD
bool VK_Exec_BeginMainRendering( bool clearColorDepth );
void VK_Exec_EndMainRendering( void );
bool VK_GuiExecutor_EndFrameAndPresent( void );
void VK_PostProcess_Shutdown( void );
int VK_PostProcess_WorldDepthCaptures( const viewDef_t *viewDef );
int VK_PostProcess_DepthFillPhase( const drawSurf_t *surf, int captures );
void VK_PostProcess_CaptureWorldDepth( const viewDef_t *viewDef, int fillPhase, int captures,
		const int phaseDrawn[ 4 ] );
bool VK_PostProcess_PrepareSSAOField( const viewDef_t *viewDef );
bool VK_PostProcess_DrawSceneEffects( const viewDef_t *viewDef );
bool VK_SceneEffects_DrawPreFog( const viewDef_t *viewDef, int processed );
bool VK_SceneEffects_DrawPathTracedPreFog( const viewDef_t *viewDef );
void VK_PostProcess_DrawVolumetricLights( const viewDef_t *viewDef, const char *externalDecline );
bool VK_PostProcess_CompositeVolumetrics( const viewDef_t *viewDef );
bool VK_PostProcess_CompositeVolumetricFog( const viewDef_t *viewDef );
bool VK_PostProcess_DrawUnderwater( const viewDef_t *viewDef );
bool VK_DebugTools_DrawPortalFades( const viewDef_t *viewDef );
void VK_DebugTools_DrawView( const viewDef_t *viewDef );
static void VK_Exec_CaptureLevelshotDepth( const viewDef_t *viewDef );
#include "../SavePreviewCapture.h"
static void VK_ConsumeSavePreview( int slot );
static void VK_ConsumeVideoFrames( int slot );
static void VK_Exec_ReleaseStencilReadbacks( void );
static void VK_Exec_PrintStencilReadbacks( int slot );
static bool VK_Exec_PrepareColorResolve( void );
static void VK_Exec_ResolveColorImage( vkImageEntry_t *source, vkImageEntry_t *destination,
		VkImageView attachmentView, VkDescriptorSet descriptor, uint32_t width, uint32_t height );
static void VK_Exec_ReleaseHDRReadbacks( void );
static void VK_Exec_ConsumeHDRReadback( int slot );
static void VK_Exec_DiscardHDRReadback( int slot );
static bool VK_GuiExecutor_SubmitFrame( bool present );
static void VK_HDROutput_Shutdown( void );
static bool VK_HDROutput_RetirePipeline( void );
VkDescriptorSet VK_Exec_InteractionUniformSet( void );
int VK_Exec_InteractionUniformAlloc( const void *data, int bytes );
static bool VK_TemporalPresentation_DrawPendingSceneSpatial(
	const viewDef_t *viewDef, idImage *sceneImage, vkImageEntry_t *sceneEntry,
	idImage *depthImage, vkImageEntry_t *depthEntry,
	const VkViewport *outputViewport = NULL );
struct vkSceneScaleState_s;
static bool VK_WindowView_Begin( const viewDef_t *viewDef, struct vkSceneScaleState_s &state );
static void VK_WindowView_End( struct vkSceneScaleState_s &state );
static bool VK_TemporalPresentation_ResolveTargets(
	const resolveTemporalPresentationCommand_t &sourceCommand,
	bool trackExternalHistory, bool *historyAdvanced );

// no module-owned vertex-cache GPU state exists: the engine cache runs
// CPU-backed under Vulkan and the executor streams into its own rings
void VK_VertexCache_Shutdown( void ) {
}

/*
====================
Executor state
====================
*/
// World geometry and output-resolution vector UI share this frame-local ring.
// A locked 4K optic uses about 43 MiB after coverage/paint consolidation. World
// geometry, stencil volumes and composition passes need their own headroom;
// start compact (16 MiB per slot) so discrete GPUs with a 214-256 MiB PCIe BAR
// do not exhaust visible VRAM at startup, and grow on demand up to 96 MiB.
static const int VK_VERTEX_RING_INITIAL_BYTES = 16 * 1024 * 1024;
static const int VK_VERTEX_RING_4K_INITIAL_BYTES = 48 * 1024 * 1024;
static const int VK_VERTEX_RING_BYTES = 96 * 1024 * 1024;
static const int VK_INDEX_RING_INITIAL_BYTES = 8 * 1024 * 1024;
static const int VK_INDEX_RING_BYTES = 48 * 1024 * 1024;
static const int VK_GPU_SKINNING_WORKGROUP_SIZE = 64;
static const int VK_GPU_SKINNING_MEMO_SIZE = 2048; // power of two
static const int VK_MAX_GUI_PIPELINES = 256;
static const int VK_MAX_SCREEN_PIPELINES = 64;
static const int VK_MAX_CUBE_PIPELINES = 32;
static const int VK_MAX_ENV_PIPELINES = 32;
// Native ARB/GLSL families, glass warp and authored versions share this cache;
// evicted authored versions return their entries.
static const int VK_MAX_PROGRAM_PIPELINES = 512;
static const int VK_MAX_BLEND_LIGHT_PIPELINES = 32;
static const int VK_MAX_SPECIAL_PIPELINES = 128;
static const int VK_MAX_TEMPORAL_RESOLVE_PIPELINES = 8;
static const int VK_MAX_POST_PIPELINES = 128;
static const int VK_MAX_DESCRIPTOR_SETS = VK_MAX_IMAGES;
// rvspecial_depth.fs linearizes the Raven controller's depth texture with
// this historical near-plane convention.  The Vulkan path samples raw depth,
// so it must use the same value after translating normalized focus/range.
static const float VK_RVSPECIAL_DEPTH_ZNEAR = 0.25f;
// Descriptor sets displaced by a generation change during command recording
// cannot be rewritten until the slot fence completes. A bulk image reload may
// replace every cached image in one frame, in addition to feedback resizes.
// Keep a full image-table generation plus the ordinary per-frame reserve;
// descriptor-pool and rollback storage use this same capacity below.
static const int VK_MAX_RETIRED_SETS = VK_MAX_IMAGES + 128;
// Per-draw blocks share one dynamic uniform ring. Ordinary interaction
// blocks retain their 256-byte range; the projected CSM block gets a
// shadow-only 512-byte range. Dynamic offsets use the device-reported
// alignment rather than assuming 256.
static const int VK_UNIFORM_RING_BYTES = 4 * 1024 * 1024;
static const int VK_UNIFORM_SLICE_BYTES = 256;
static const int VK_SHADOW_UNIFORM_SLICE_BYTES = 512;

typedef struct vkRing_s {
	VkBuffer		buffer;
	VmaAllocation	allocation;
	unsigned char *	mapped;
	int				capacity;
	int				cursor;
	bool			overflowWarned;	// latched per frame so one oversized scene cannot emit a warning per failed surface allocation
	bool			growRequested;	// high-water mark or overflow asked for a larger ring on the next retirement of this slot
	// Frames in which the ring overflowed. Reported at the first and then at
	// each power of two, so a scene saturating it every frame stays readable.
	int				overflowFrames;
	uint32_t		generation;		// bumped on recreate/grow so descriptor caches never alias recycled handles
	const char *	label;			// vertex, index or uniform
} vkRing_t;

typedef struct vkPipelineTarget_s {
	bool                hdrAccumulation;
	bool                lowerOrigin;
	// the OpenXR virtual screen, a layer the compositor blends with
	// premultiplied alpha: "over" blends accumulate coverage in alpha and every
	// other blend leaves it, as R_PremultipliedDefaultTargetBound does for GL
	bool				premultipliedAlpha;
	uint32_t			colorCount;
	VkFormat			colorFormats[ VK_MAX_COLOR_ATTACHMENTS ];
	VkFormat			depthFormat;
	VkFormat			stencilFormat;
	VkSampleCountFlagBits samples;
} vkPipelineTarget_t;

typedef struct vkGuiPipeline_s {
	int				stateBits;		// GLS blend + per-channel write masks
	bool			separateColor;	// tightly-packed RGBA8 stream on binding 1
	bool			alphaToCoverage;	// multisampled targets only
	vkPipelineTarget_t target;
	VkPipeline		pipeline;
} vkGuiPipeline_t;

// full-screen post passes and the extra geometry passes (vk_PostProcess.cpp,
// vk_SceneEffects.cpp, vk_DebugTools.cpp), keyed by pass kind, blend state,
// vertex layout, VK_EXTRA_PIPELINE_* flags and target
typedef struct vkPostPipeline_s {
	int				kind;
	int				stateBits;
	int				vertexLayout;
	int				flags;
	vkPipelineTarget_t target;
	VkPipeline		pipeline;
} vkPostPipeline_t;

// VK_Exec_ExtraPipeline kinds used inside this file (vk_ExecutorHooks.h)
static const int VK_EXTRA_KIND_SOFT_PARTICLE = VK_EXTRA_KIND_EXECUTOR_BASE;

typedef struct vkProgramPipeline_s {
	int				family;			// ARB family, or 0x100 + vkGLSLProgramFamily_t
	int				stateBits;		// GLS blend + per-channel write masks
	bool			separateColor;	// stage-specific decal color stream on binding 1
	bool			alphaToCoverage;	// multisampled targets only (GL_SAMPLE_ALPHA_TO_COVERAGE)
	int				texCoordSource;	// 0: st, 1: normal (TG_DIFFUSE_CUBE), 2: dynamic vec3, 3: dynamic vec2
	vkPipelineTarget_t target;
	VkPipeline		pipeline;
} vkProgramPipeline_t;

typedef struct vkCubePipeline_s {
	int				stateBits;		// GLS blend + per-channel write masks
	bool			dirFromNormal;	// TG_DIFFUSE_CUBE: dir attribute reads the idDrawVert normal
	vkPipelineTarget_t target;
	VkPipeline		pipeline;
} vkCubePipeline_t;

enum vkSpecialPipelineKind_t {
	VK_SPECIAL_INTERACTION,
	VK_SPECIAL_PROBE_ENVIRONMENT,
	VK_SPECIAL_PROBE_ENVIRONMENT_TRANSPARENT,
	VK_SPECIAL_BAKED_ENVIRONMENT,
	VK_SPECIAL_BAKED_PROBE_ENVIRONMENT,
	VK_SPECIAL_SHADOW_INTERACTION,
	VK_SPECIAL_POINT_SHADOW_INTERACTION,
	// Two-layer vertex-color PBR terrain blend pipelines (set 0 carries
	// screen AO + Layer 2 albedo/normal/data samplers).
	VK_SPECIAL_PBR_BLEND_INTERACTION,
	VK_SPECIAL_PBR_BLEND_SHADOW_INTERACTION,
	VK_SPECIAL_PBR_BLEND_POINT_SHADOW_INTERACTION,
	VK_SPECIAL_PBR_BLEND_PROBE_ENVIRONMENT,
	VK_SPECIAL_PBR_BLEND_BAKED_ENVIRONMENT,
	VK_SPECIAL_PBR_BLEND_BAKED_PROBE_ENVIRONMENT,
	// Native ordered PBR transparency replays admitted interaction draws in
	// the material walk's sort position: the first composites through the
	// authored source alpha, the rest add through the same alpha.
	VK_SPECIAL_PBR_TRANSPARENT_COMPOSITE,
	VK_SPECIAL_PBR_TRANSPARENT_ADD,
	VK_SPECIAL_SHADOW_PBR_TRANSPARENT_COMPOSITE,
	VK_SPECIAL_SHADOW_PBR_TRANSPARENT_ADD,
	VK_SPECIAL_POINT_SHADOW_PBR_TRANSPARENT_COMPOSITE,
	VK_SPECIAL_POINT_SHADOW_PBR_TRANSPARENT_ADD,
	VK_SPECIAL_STENCIL_SHADOW,
	VK_SPECIAL_STENCIL_SHADOW_DEBUG_LINE,
	VK_SPECIAL_STENCIL_SHADOW_DEBUG_FILL,
	VK_SPECIAL_FOG,
	VK_SPECIAL_SHADOW_OVERLAY_PANEL,
	VK_SPECIAL_SHADOW_OVERLAY_POINT_PANEL,
	VK_SPECIAL_SHADOW_OVERLAY_TEXT,
	// REN-09 volumetric march through a projected, point, or RT TLAS shadow
	VK_SPECIAL_VOLUMETRIC_PROJECTED,
	VK_SPECIAL_VOLUMETRIC_POINT,
	VK_SPECIAL_VOLUMETRIC_RT,
	// RT-03 hybrid ray-traced shadow interactions (set 7 = RT scene set)
	VK_SPECIAL_RT_SHADOW_INTERACTION,
	VK_SPECIAL_RT_SHADOW_INTERACTION_TRANS,
	VK_SPECIAL_RT_SHADOW_INTERACTION_BLEND,
	// Post-TAAU zero-VRAM RCAS present & 3D world-space RT-lit translucent BSE particles
	VK_SPECIAL_RT_PRESENT_CAS,
	VK_SPECIAL_RT_LIT_PARTICLE
};

typedef struct vkSpecialPipeline_s {
	vkSpecialPipelineKind_t kind;
	vkPipelineTarget_t target;
	VkPipeline		pipeline;
} vkSpecialPipeline_t;

typedef struct vkGuiPushConstants_s {
	float			mvp[ 16 ];
	float			stageColor[ 4 ];
	float			texMatrixS[ 4 ];
	float			texMatrixT[ 4 ];
	float			params[ 4 ];	// x: vertexColorMode, y: alphaTest, z: alphaTestRef, w: texMatrix enable
} vkGuiPushConstants_t;

// r_shadowMapDebugOverlay: one axis-aligned rectangle per draw. Deliberately
// smaller than vkGuiPushConstants_t so it stays inside the 128-byte push
// range every Vulkan implementation guarantees.
typedef struct vkShadowOverlayPush_s {
	float			rect[ 4 ];		// x, y, w, h in framebuffer pixels (top-left origin)
	float			uvRect[ 4 ];	// u0, v0, u1, v1 of the sampled region
	float			color[ 4 ];		// solid/glyph/border color
	float			params[ 4 ];	// x: glyph slot (< 0 = solid), y: grid divisions, z: active tiles
	float			screen[ 4 ];	// x: framebuffer width, y: framebuffer height
} vkShadowOverlayPush_t;

typedef struct vkBumpyEnvironmentBlock_s {
	float			localViewOrigin[ 4 ];
	float			modelRow0[ 4 ];
	float			modelRow1[ 4 ];
	float			modelRow2[ 4 ];
} vkBumpyEnvironmentBlock_t;

// std140 layout of SoftParticleBlock in soft_particle.frag
typedef struct vkSoftParticleBlock_s {
	float			depthInfo[ 4 ];		// P[10], P[14], fade distance, additive blend
	float			viewInfo[ 4 ];		// viewport origin (OpenGL window space), 1 / depth texture size
	float			framebuffer[ 4 ];	// x: framebuffer height
} vkSoftParticleBlock_t;

// std140 layout of RTLitParticleBlock in soft_particle_rt.vert / soft_particle_rt.frag (96 bytes <= 256-byte set-6 slice)
typedef struct vkRTLitParticleBlock_s {
	float			depthInfo[ 4 ];		// P[10], P[14], fade distance (<=0 off), linear target (>0.5)
	float			viewInfo[ 4 ];		// viewport origin (OpenGL window space), 1 / depth texture size
	float			framebuffer[ 4 ];	// x: framebuffer height, y: lightStrength, z: shadowEnabled (>0.5), w: unused
	float			modelRow0[ 4 ];
	float			modelRow1[ 4 ];
	float			modelRow2[ 4 ];
} vkRTLitParticleBlock_t;

static_assert( sizeof( vkRTLitParticleBlock_t ) == 96,
	"vkRTLitParticleBlock_t must match 96-byte GLSL layout and fit in 256-byte set-6 slice" );

bool VK_SoftParticleStageSupported( const drawSurf_t *surf, const shaderStage_t *pStage );

// std140-compatible block consumed by temporal_resolve.frag. Keep this under
// the established 256-byte dynamic-uniform slice so the temporal pass can
// reuse the interaction ring without adding another allocator or descriptor
// ownership surface.
typedef struct vkTemporalResolveBlock_s {
	float		sceneOutputExtent[ 4 ];
	float		currentReconstruct[ 4 ];
	float		previousProject[ 4 ];
	float		depthFeedback[ 4 ];
	float		currentViewOrigin[ 4 ];
	float		currentViewAxis0[ 4 ];
	float		currentViewAxis1[ 4 ];
	float		currentViewAxis2[ 4 ];
	float		previousViewOrigin[ 4 ];
	float		previousViewAxis0[ 4 ];
	float		previousViewAxis1[ 4 ];
	float		previousViewAxis2[ 4 ];
	float		temporalParams[ 4 ];
	float		motionParams[ 4 ];
	float		reactiveRect0[ 4 ];
	float		reactiveRect1[ 4 ];
} vkTemporalResolveBlock_t;

static_assert( sizeof( vkTemporalResolveBlock_t ) == 16 * 16,
	"Vulkan temporal resolve block must fill one 256-byte uniform slice" );

typedef struct vkDescriptorCacheEntry_s {
	VkDescriptorSet	set;
	unsigned int	generation;
} vkDescriptorCacheEntry_t;

// per-frame memo of surfaces already streamed into the rings: the depth
// fill and the two ambient walks visit the same tris, and re-uploading
// triples ring traffic. Direct-mapped on the geometry pointers; a
// collision just re-uploads.
static const int VK_TRI_MEMO_SIZE = 4096;	// power of two
static ID_INLINE unsigned int VK_TriMemo_Index( const void *key ) {
	const uint64_t mixed = static_cast<uint64_t>( reinterpret_cast<uintptr_t>( key ) ) * 0x9E3779B97F4A7C15ull;
	return static_cast<unsigned int>( ( mixed >> 52 ) & static_cast<uint64_t>( VK_TRI_MEMO_SIZE - 1 ) );
}
typedef struct vkVertUpload_s {
	const void *	vertKey;
	int				vertexOffset;
} vkVertUpload_t;
typedef struct vkIdxUpload_s {
	const void *	idxKey;
	int				indexOffset;
} vkIdxUpload_t;

// GPU-skinned output is retained separately from the ordinary direct-mapped
// upload memo. Stencil volumes deliberately use the CPU shadow cache and must
// not evict a compute result that later ambient/interaction passes still need.
typedef struct vkGpuSkinningMemo_s {
	const void *	ambientKey;
	int				vertexOffset;
} vkGpuSkinningMemo_t;

typedef struct vkGpuSkinningPushConstants_s {
	uint32_t	sourceWordOffset;
	uint32_t	skinWordOffset;
	uint32_t	jointWordOffset;
	uint32_t	outputWordOffset;
	uint32_t	vertexCount;
	uint32_t	jointCount;
} vkGpuSkinningPushConstants_t;

typedef struct vkGpuSkinningDispatch_s {
	int				memoIndex;
	int				sourceOffset;
	int				skinOffset;
	int				jointOffset;
	int				outputOffset;
	int				sourceBytes;
	int				skinBytes;
	int				jointBytes;
	int				outputBytes;
	uint32_t	vertexCount;
	uint32_t	jointCount;
} vkGpuSkinningDispatch_t;

static const int VK_TEMPORAL_DEPTH_STAMP_COUNT = 16;
typedef struct vkTemporalDepthStamp_s {
	idRenderTexture *	target;
	unsigned long long	storageGeneration;
	int					frame;
	unsigned int		historyGeneration;
	bool				valid;
} vkTemporalDepthStamp_t;

typedef struct vkGuiExecutor_s {
	bool				initialized;

	VkShaderModule		vertModule;
	VkShaderModule		fragModule;
	VkShaderModule		colorResolveVertModule;
	VkShaderModule		colorResolveFragModule;
	VkPipeline			colorResolvePipeline;
	VkShaderModule		screenVertModule;
	VkShaderModule		screenFragModule;
	VkShaderModule		skyVertModule;
	VkShaderModule		skyFragModule;
	VkShaderModule		envVertModule;
	VkShaderModule		envFragModule;
	VkShaderModule		bumpyEnvVertModule;
	VkShaderModule		bumpyEnvFragModule;
	VkShaderModule		heatHazeVertModule;
	VkShaderModule		heatHazeFragModule;
	VkShaderModule		heatHazeMaskFragModule;
	VkShaderModule		heatHazeVertexVertModule;
	VkShaderModule		heatHazeMaskVertexFragModule;
	VkShaderModule		monochromeVertModule;
	VkShaderModule		monochromeFragModule;
	VkShaderModule		glassWarpVertModule;
	VkShaderModule		glassWarpFragModule;
	VkShaderModule		refractiveGlassVertModule;
	VkShaderModule		refractiveGlassFragModule;
	VkShaderModule		glslMaterialVertModules[ VK_GLSL_PROGRAM_FAMILY_COUNT ];
	VkShaderModule		glslMaterialFragModules[ VK_GLSL_PROGRAM_FAMILY_COUNT ];
	VkShaderModule		interactionVertModule;
	VkShaderModule		interactionFragModule;
	VkShaderModule		probeEnvironmentFragModule;
	VkShaderModule		bakedEnvironmentFragModule;
	VkShaderModule		bakedProbeEnvironmentFragModule;
	VkShaderModule		interactionShadowVertModule;
	VkShaderModule		interactionShadowFragModule;
	VkShaderModule		interactionShadowPointVertModule;
	VkShaderModule		interactionShadowPointFragModule;
	VkShaderModule		casterVertModule;
	VkShaderModule		casterFragModule;
	VkShaderModule		pointCasterVertModule;
	VkShaderModule		pointCasterLayeredVertModule;	// writes gl_Layer; NULL without the device extension
	VkShaderModule		pointCasterFragModule;
	VkShaderModule		momentCasterVertModule;
	VkShaderModule		momentCasterFragModule;
	VkShaderModule		pointMomentCasterVertModule;
	VkShaderModule		pointMomentCasterFragModule;
	VkShaderModule		stencilShadowVertModule;
	VkShaderModule		stencilShadowFragModule;
	VkShaderModule		shadowOverlayVertModule;
	VkShaderModule		shadowOverlayFragModule;
	VkShaderModule		shadowOverlayPointFragModule;
	VkShaderModule		shadowOverlayTextFragModule;
	VkShaderModule		fogVertModule;
	VkShaderModule		fogFragModule;
	VkShaderModule		blendLightVertModule;
	VkShaderModule		blendLightFragModule;
	VkShaderModule		softParticleFragModule;
	VkShaderModule		gpuSkinningModule;
	VkShaderModule		temporalResolveVertModule;
	VkShaderModule		temporalResolveFragModule;
	VkShaderModule		sceneScaleFragModule;	// r_resolutionScaleMode 2/3
	VkShaderModule		displayColorFragModule;
	VkPipeline			displayColorPipeline;
	idImage *			displayColorSourceImages[ VK_FRAMES_IN_FLIGHT ];
	bool				displayColorMapped;
	// r_brightness and r_gamma as the display mapping last read them, its one
	// reader; the HDR output pass maps its scene reference with the same pair.
	float				displayColorBrightness;
	float				displayColorGamma;
	// OpenXR targets (vk_VRPresentation.cpp) get their own mapping as the
	// frame leaves each one: an opaque-eye and a premultiplied-screen
	// pipeline in the targets' format, per-slot copies per target, and the
	// targets mapped this frame
	VkPipeline			displayColorVRPipelines[ 2 ];
	VkFormat			displayColorVRFormat;
	idImage *			displayColorVRSourceImages[ VK_FRAMES_IN_FLIGHT ][ VK_EXEC_VR_TARGETS ];
	unsigned int		displayColorVRMapped;
	bool				displayColorMappingWarned;
	VkDescriptorSetLayout setLayout;
	VkDescriptorSetLayout uboSetLayout;		// one dynamic uniform buffer (interaction block ring)
	// shadow receiver set: binding 0 = atlas + compare sampler (fragment),
	// binding 1 = dynamic uniform buffer (per-space shadow block ring slice)
	VkDescriptorSetLayout shadowSetLayout;
	VkDescriptorSetLayout gpuSkinningSetLayout;
	VkDescriptorPool	descriptorPool;
	VkPipelineLayout	pipelineLayout;
	VkPipelineLayout	gpuSkinningPipelineLayout;
	VkPipeline			gpuSkinningPipeline;
	// interactions: 6 single-combined-sampler sets (0=specTable, 1=bump,
	// 2=falloff, 3=lightProjection, 4=diffuse, 5=specular) + set 6 dynamic UBO
	VkPipelineLayout	interactionPipelineLayout;
	VkPipelineLayout	probeEnvironmentPipelineLayout;
	// shadow-receiving interactions add set 7 (atlas compare sampler + shadow UBO)
	VkPipelineLayout	shadowInteractionPipelineLayout;
	// r_shadowMapDebugOverlay: set 0 is the same shadow receiver layout, so the
	// atlas set and the point cube sets bind unchanged; the text variant
	// declares no sampler and binds no set at all
	VkPipelineLayout	shadowOverlayPipelineLayout;
	// fog/blend lights: 2 single-combined-sampler sets (0=fog/projection,
	// 1=fogEnter/falloff) + set 2 dynamic UBO (blend-light block ring)
	VkPipelineLayout	fogBlendPipelineLayout;
	VkPipeline			casterPipeline[2];			// lazily built; depth-only atlas caster
	VkPipeline			pointCasterPipeline[2];	// lazily built; depth-only cube-face caster
	VkPipeline			pointCasterLayeredPipeline[2];	// the same into a six-layer target
	VkPipeline			momentCasterPipeline;	// lazily built; translucent moments, projected
	VkPipeline			pointMomentCasterPipeline;	// lazily built; translucent moments, point faces
	// r_shadowMapTranslucentMoments: what bindings 3-5 of every shadow set
	// name, the moment atlas or vk_ShadowMap's cleared placeholder; binding 6
	// is the shared 64x64 periodic blue-noise tile (REN-17)
	VkImageView			shadowMomentViews[ 3 ];
	VkSampler			shadowMomentSampler;
	VkImageView			shadowBlueNoiseView;
	VkSampler			shadowBlueNoiseSampler;
	vkSpecialPipeline_t	specialPipelines[ VK_MAX_SPECIAL_PIPELINES ];
	int					numSpecialPipelines;
	vkGuiPipeline_t		pipelines[ VK_MAX_GUI_PIPELINES ];
	int					numPipelines;
	int					lastPipelineMRU;	// index of the last exact-key VK_GuiExecutor_GetPipeline result
	// the world walker sets this around a perforated surface
	// (RB_UseAlphaToCoverage); VK_GuiExecutor_GetPipeline honours it on
	// multisampled targets
	bool				alphaToCoverageSurface;
	vkGuiPipeline_t		screenPipelines[ VK_MAX_SCREEN_PIPELINES ];
	int					numScreenPipelines;
	vkCubePipeline_t	cubePipelines[ VK_MAX_CUBE_PIPELINES ];
	int					numCubePipelines;
	vkGuiPipeline_t		envPipelines[ VK_MAX_ENV_PIPELINES ];
	int					numEnvPipelines;
	vkProgramPipeline_t	programPipelines[ VK_MAX_PROGRAM_PIPELINES ];
	int					numProgramPipelines;
	vkGuiPipeline_t		blendLightPipelines[ VK_MAX_BLEND_LIGHT_PIPELINES ];	// per light-stage blend bits
	int					numBlendLightPipelines;
	vkGuiPipeline_t		temporalResolvePipelines[ VK_MAX_TEMPORAL_RESOLVE_PIPELINES ];
	int					numTemporalResolvePipelines;
	vkGuiPipeline_t		sceneScalePipelines[ VK_MAX_TEMPORAL_RESOLVE_PIPELINES ];
	int					numSceneScalePipelines;
	vkPostPipeline_t	postPipelines[ VK_MAX_POST_PIPELINES ];
	int					numPostPipelines;
	VkFormat			pipelineTargetFormat;	// swapchain format the pipelines were built for
	int					pipelineFlushFrame;		// backEnd.frameCount + 1 of the last retirement a full set asked for; 0 = none
	int					pipelineFlushCount;		// retirements a full set has asked for

	vkRing_t			vertexRings[ VK_FRAMES_IN_FLIGHT ];
	vkRing_t			indexRings[ VK_FRAMES_IN_FLIGHT ];
	vkRing_t			uniformRings[ VK_FRAMES_IN_FLIGHT ];
	VkDescriptorSet		uniformRingSets[ VK_FRAMES_IN_FLIGHT ];
	VkDescriptorSet		shadowSets[ VK_FRAMES_IN_FLIGHT ];
	VkDescriptorSet		gpuSkinningSets[ VK_FRAMES_IN_FLIGHT ];
	bool				shadowSetsHaveAtlas;	// compare + raw bindings written with a live atlas view
	bool				gpuSkinningAvailable;

	vkDescriptorCacheEntry_t descriptorCache[ VK_MAX_IMAGES ];	// parallel to the image table
	VkDescriptorSet		retiredSets[ VK_FRAMES_IN_FLIGHT ][ VK_MAX_RETIRED_SETS ];
	int					numRetiredSets[ VK_FRAMES_IN_FLIGHT ];

	// frame-in-progress state
	bool				frameOpen;
	// The acquire semaphore is consumed by the first submission that uses
	// this swapchain image. A synchronous screenshot readback can split one
	// logical engine frame into two submissions without reacquiring it.
	bool				acquireWaitPending;
	bool				mainScopeOpen;		// the swapchain dynamic-rendering scope is recording
	bool				hasPendingLoadOverride;
	VkAttachmentLoadOp	pendingColorLoadOp;
	VkAttachmentLoadOp	pendingDepthLoadOp;
	float				pendingClearColor[ 4 ];
	float				pendingClearDepth;
	int					frameSlot;
	uint32_t			swapImageIndex;
	// The frame's final color image and view: the acquired swapchain image,
	// or a hidden window's offscreen image (vkCtx.offscreenFrames), which
	// screenshots read the same way and which is never presented.
	VkImage				frameImage;
	VkImageView			frameImageView;
	bool				framePresentable;
	// The frame composes into an SDR composition image and the HDR output pass
	// writes what is presented (vkCtx.hdrOutput when the frame opened).
	bool				frameHDROutput;
	// a VR frame opened without the window's image (minimized, occluded, out
	// of date, r_vkVRWindowlessTest): frameImage is null, nothing binds, copies
	// or presents the window, and only VR targets are drawn into
	bool				windowless;
	VkCommandBuffer		cmd;
	float				clearColor[ 4 ];
	int					boundVertexOffset;	// binding-0 ring offset of the last VK_Exec_BindTriGeometry
	// Per-command-buffer vertex/index buffer bind cache (VK-06 / FPS-08), reset on
	// command-buffer begin and across dynamic-rendering scope transitions.
	VkBuffer			boundVertBuffers[ 2 ];
	VkDeviceSize		boundVertOffsets[ 2 ];
	VkBuffer			boundIndexBuffer;
	VkDeviceSize		boundIndexOffset;
	VkIndexType			boundIndexType;
	VkRect2D			boundScissor;
	bool				boundScissorValid;
	uint64				mainScopeGeneration;
	vkHierarchicalStateCache_t stateCache;
	idRenderTexture *	activeRenderTexture;
	int					activeCubeFace;
	vkImageEntry_t *	activeColorEntries[ VK_MAX_COLOR_ATTACHMENTS ];
	vkImageEntry_t *	activeDepthEntry;
	VkImageView			activeColorAttachmentViews[ VK_MAX_COLOR_ATTACHMENTS ];
	VkImageView			activeDepthAttachmentView;
	VkExtent2D			activeExtent;
	vkPipelineTarget_t	activePipelineTarget;
	// Direct 3D presentation is isolated from the native swapchain so dynamic
	// resolution never filters the HUD/menu views that follow it.  Game-owned
	// feedback render targets use the same coordinate mapper but keep their own
	// allocation and final-post ownership.
	idImage *			temporalSceneColorImage;
	idImage *			temporalSceneDepthImage;
	idRenderTexture *	temporalSceneRenderTexture;
	idImage *			temporalSceneResolveColorImage;
	idImage *			temporalSceneResolveDepthImage;
	idRenderTexture *	temporalSceneResolveRenderTexture;
	int					temporalSceneRequestedSamples;
	int				temporalSceneWidth;
	int				temporalSceneHeight;
	int				temporalNativeWidth;
	int				temporalNativeHeight;
	VkFormat			temporalSwapchainFormat;
	int				temporalSceneFrame;
	const viewDef_t *	temporalSceneRoot;
	bool				temporalScenePendingComposite;
	// The pending scene holds a whole larger-than-window capture, drawn at the
	// target's origin; its composite takes the tile offset (VK_TiledCapture_Rect).
	bool				temporalSceneTiled;
	bool				temporalSceneAllocationWarned;
	// Multisampled stand-in for the window while a 3D view that would draw
	// straight to it renders (VK_WindowView_Begin), and its single-sample
	// resolve, which also stages the window pixels that seed it.
	idImage *			windowViewColorImage;
	idImage *			windowViewDepthImage;
	idRenderTexture *	windowViewRenderTexture;
	idImage *			windowViewResolveColorImage;
	idImage *			windowViewResolveDepthImage;
	idRenderTexture *	windowViewResolveRenderTexture;
	int					windowViewWidth;
	int					windowViewHeight;
	int					windowViewSamples;
	bool				windowViewWarned;
	idImage *			temporalDirectHistoryImages[ 2 ];
	idRenderTexture *	temporalDirectHistoryRenderTextures[ 2 ];
	unsigned long long temporalDirectHistoryStorageGenerations[ 2 ];
	int				temporalDirectHistoryWidth;
	int				temporalDirectHistoryHeight;
	int				temporalDirectHistoryReadIndex;
	int				temporalDirectHistoryFrame;
	unsigned int		temporalDirectHistoryGeneration;
	unsigned long long temporalDirectHistoryViewIdentity;
	bool				temporalDirectHistoryValid;
	bool				temporalDirectHistoryAllocationWarned;
	// One proof per render target that its depth is this frame's, as OpenGL
	// keeps (draw_common.cpp RB_StampTemporalDepthResolved). A single shared
	// stamp let a later resolve of another target - a mirror or remote view's
	// own capture - retire the root scene's proof, so every temporal resolve
	// of that frame fell back to a spatial present.
	vkTemporalDepthStamp_t	temporalDepthStamps[ VK_TEMPORAL_DEPTH_STAMP_COUNT ];
	int				temporalDepthStampReplacement;
	// backEnd.frameCount whose image acquisition timed out (acquireTimedOut)
	int				acquireTimeoutFrame;
	bool			acquireTimedOut;
	unsigned int		temporalHistoryGenerationSeen;
	int				temporalCaptureInvalidatedFrame;
	int				temporalSceneCompositeInvalidatedFrame;
	// the game's history ping-pong: two images, or two per eye in VR (VR-05)
	idRenderTexture *	temporalHistoryTargets[ 4 ];
	unsigned long long temporalHistoryStorageGenerations[ 4 ];
	const viewDef_t *	pendingSpecialEffectsView;
	int					pendingSpecialEffectsMask;
	specialEffectsState_t pendingSpecialEffects;
	idRenderTexture *	pendingSpecialEffectsSource;
	bool				pendingSpecialEffectsNeedsResolve;

	vkVertUpload_t		vertMemo[ VK_TRI_MEMO_SIZE ];
	vkIdxUpload_t		idxMemo[ VK_TRI_MEMO_SIZE ];
	vkGpuSkinningMemo_t gpuSkinningMemo[ VK_GPU_SKINNING_MEMO_SIZE ];
	int					uploadMemoFrontEndFrame;	// the front-end frame the three memos above were filled in
	int					uploadMemoFrameChanges;		// times an open frame met another front-end frame and forgot them
	uint64				gpuSkinningDispatches;
	uint64				gpuSkinningVertices;
	uint64				gpuSkinningRingFallbacks;
	uint64				gpuSkinningMemoFallbacks;
	uint64				gpuSkinningValidationFallbacks;
	uint64				gpuSkinningDeferredSurfaces;
	uint64				gpuSkinningDeferredRepairs;

	// Clean _currentDepth capture tracking for zero-copy post-process reuse.
	bool				currentDepthClean;
	int					currentDepthFrame;
	const viewDef_t *	currentDepthView;
	idRenderTexture *	currentDepthTarget;
	int					currentDepthCubeFace;
	int					currentDepthWidth;
	int					currentDepthHeight;
	unsigned long long	currentDepthStorageGen;

	// Per-view cached soft-particle uniform ring offsets (0 = alpha, 1 = additive).
	int					softParticleUniformFrame;
	const viewDef_t *	softParticleUniformView;
	int					softParticleUniformFbHeight;
	unsigned long long	softParticleUniformDepthGen;
	int					softParticleUniformOffsets[ 2 ];
} vkGuiExecutor_t;

static vkGuiExecutor_t vkExec;
// VR-05: the waiting eye's direct temporal history (VK_TemporalPresentation_SelectDirectHistorySlot)
typedef struct vkDirectHistorySlot_s {
	idImage *			images[ 2 ];
	idRenderTexture *	renderTextures[ 2 ];
	unsigned long long	storageGenerations[ 2 ];
	int					width;
	int					height;
	int					readIndex;
	int					frame;
	unsigned int		generation;
	unsigned long long	viewIdentity;
	bool				valid;
	bool				allocationWarned;
} vkDirectHistorySlot_t;
static vkDirectHistorySlot_t vkDirectHistoryStoredSlot = { { NULL, NULL }, { NULL, NULL }, { 0, 0 }, 0, 0, 0, -1, 0, 0, false, false };
static int vkDirectHistoryActiveSlot = 0;

// Native PBR preparation may allocate image sets but never bind them. Retain
// both cache and retirement ownership until the complete view can commit.
static struct {
	bool active;
	int slot;
	int retiredCount;
	int allocatedCount;
	vkDescriptorCacheEntry_t cache[ VK_MAX_IMAGES ];
	VkDescriptorSet retired[ VK_MAX_RETIRED_SETS ];
	VkDescriptorSet allocated[ VK_MAX_IMAGES + VK_MAX_RETIRED_SETS ];
} vkPBRDescriptorCheckpoint;
static bool vkGpuSkinningBackendRequested = true;
// Set once the front end has handed any surface to the compute pass
// (R_BackendGpuSkinning_PrepareAmbientCache, the only place a surface becomes
// deferred). Until then a view has nothing to repair, and its surface and
// light lists are not walked to learn that: r_gpuSkinning is off by default.
static bool vkGpuSkinningEverDeferred = false;

typedef struct vkSceneScaleState_s {
	bool			active;
	bool			backendOwned;
	bool			projectionRecentered;
	bool			windowMultisample;	// VK_WindowView_Begin owns the target
	int			windowRect[ 4 ];	// x, GL y, width, height
	const viewDef_t *rootView;
	int			nativeWidth;
	int			nativeHeight;
	int			targetWidth;
	int			targetHeight;
	float			nativeProjectionOffsetX;
	float			nativeProjectionOffsetY;
	idScreenRect	nativeViewport;
	typedef struct rectRestore_s {
		idScreenRect *rect;
		idScreenRect original;
	} rectRestore_t;
	idList<rectRestore_t> rectRestores;
	idHashIndex rectRestoreHash;
} vkSceneScaleState_t;

// A shared classic domain may own work in a 3D view drawn straight to the
// window, into the backend-owned scene target, or into the game's forward
// scene target, provided it is at native size: there the view's viewport,
// scissors and projection are exactly the sealed records. A scaled scene
// rewrites those rectangles, and the multisampled window stand-in resolves on
// its own terms; those views keep the classic walker. The target itself is
// checked by VK_Exec_SharedInteractionTargetReady (REN-01).
static bool VK_SharedDomainSceneAllowed( const vkSceneScaleState_t &state ) {
	if ( state.windowMultisample ) {
		return false;
	}
	if ( !state.active ) {
		return true;
	}
	return state.targetWidth == state.nativeWidth
		&& state.targetHeight == state.nativeHeight;
}

// Shared-domain preflight is allowed to populate the ordinary geometry rings,
// but it has not taken framebuffer ownership yet. Snapshot the bounded upload
// state so any later rejection can return the established classic walker to
// the exact cursor/memo state it would have seen without the speculative walk.
typedef struct vkSharedGeometryCheckpoint_s {
	bool			active;
	int			frameSlot;
	int			vertexCursor;
	int			indexCursor;
	int			boundVertexOffset;
	vkVertUpload_t	vertMemo[ VK_TRI_MEMO_SIZE ];
	vkIdxUpload_t	idxMemo[ VK_TRI_MEMO_SIZE ];
	vkGpuSkinningMemo_t gpuSkinningMemo[ VK_GPU_SKINNING_MEMO_SIZE ];
} vkSharedGeometryCheckpoint_t;

static vkSharedGeometryCheckpoint_t vkSharedGeometryCheckpoint;

// Image attachments retain the canonical GL window origin. Presentation
// to the top-down swapchain normalizes the stored image at its consumer.
bool VK_Exec_ActiveLowerOrigin() {
	// The window-view target stands in for the window, so it keeps the
	// swapchain's top-down rows (VK_WindowView_Begin).
	return vkExec.activeRenderTexture != NULL
		&& vkExec.activeRenderTexture != vkExec.windowViewRenderTexture;
}

VkFrontFace VK_Exec_CanonicalFrontFace() {
	return VK_Exec_ActiveLowerOrigin() ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
}

// a surface placed by a reflection (vk_ExecutorHooks.h, vkSurfaceWinding_t)
bool VK_Exec_SurfaceMirrored( const drawSurf_t *drawSurf ) {
	if ( drawSurf == NULL || drawSurf->space == NULL ) {
		return false;
	}
	// a surface GUI turns only for a mirrored host (tr_local.h)
	return R_SpaceWindsReflected( drawSurf->space );
}

/*
====================
Default output

What the executor treats as the window: the frame's image (a swapchain
image, or this slot's offscreen image while the window is hidden) with this
slot's depth image, or, while a VR frame renders into an eye or the virtual
screen, that target's images (vk_VRPresentation.cpp). Everything that draws
to, copies from or reads back "the back buffer" goes through these; acquire,
the mirror and present always use the frame's own image.
====================
*/
static vkExecDefaultOutput_t	vkExecVROutput;
static bool						vkExecVROutputActive = false;

static VkImage VK_Exec_DefaultColorImage( void ) {
	return vkExecVROutputActive ? vkExecVROutput.color : vkExec.frameImage;
}

static VkImageView VK_Exec_DefaultColorView( void ) {
	return vkExecVROutputActive ? vkExecVROutput.colorView : vkExec.frameImageView;
}

static VkFormat VK_Exec_DefaultColorFormat( void ) {
	return vkExecVROutputActive ? vkExecVROutput.colorFormat : vkCtx.swapchainFormat;
}

static VkImage VK_Exec_DefaultDepthImage( void ) {
	return vkExecVROutputActive ? vkExecVROutput.depth : vkCtx.depthImages[ vkExec.frameSlot ];
}

static VkImageView VK_Exec_DefaultDepthView( void ) {
	return vkExecVROutputActive ? vkExecVROutput.depthView : vkCtx.depthViews[ vkExec.frameSlot ];
}

static VkExtent2D VK_Exec_DefaultExtent( void ) {
	return vkExecVROutputActive ? vkExecVROutput.extent : vkCtx.swapchainExtent;
}

// VR targets and hidden-window offscreen images are always created as
// transfer sources; a swapchain may not be, and a windowless VR frame has none
static bool VK_Exec_DefaultTransferSrc( void ) {
	return vkExecVROutputActive
		|| ( !vkExec.windowless && ( vkCtx.offscreenFrames || vkCtx.hdrOutput || vkCtx.swapchainTransferSrc ) );
}

static vkPipelineTarget_t VK_Exec_SwapchainPipelineTarget( void ) {
	vkPipelineTarget_t target = {};
	target.colorCount = 1;
	target.colorFormats[ 0 ] = VK_Exec_DefaultColorFormat();
	target.depthFormat = vkCtx.depthFormat;
	target.stencilFormat = vkCtx.depthFormat;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	target.premultipliedAlpha = vkExecVROutputActive && vkExecVROutput.premultipliedAlpha;
	return target;
}

static void VK_StaticGeo_PrintInfo( bool reset );

void VK_Exec_PrintResourceInfo( bool reset ) {
	int resident = 0, retired = 0;
	for ( int i = 0; i < VK_MAX_IMAGES; ++i ) {
		if ( vkExec.descriptorCache[i].set != VK_NULL_HANDLE ) { ++resident; }
	}
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; ++i ) { retired += vkExec.numRetiredSets[i]; }
	common->Printf( "Vulkan executor resources: enabled=%d frames=%llu imageHits=%llu imageUpdates=%llu imageRetirements=%llu residentSets=%d retiredSets=%d ringBytes=%llu ringAllocs=%llu targetChanges=%llu scopes=%llu colorLoads=%llu depthLoads=%llu depthStores=%llu barriers=%llu submits=%llu\n",
		r_vkResourceProfile.GetBool() ? 1 : 0,
		(unsigned long long)vkResourceProfile.frames, (unsigned long long)vkResourceProfile.descriptorHits,
		(unsigned long long)vkResourceProfile.descriptorUpdates, (unsigned long long)vkResourceProfile.descriptorRetirements,
		resident, retired, (unsigned long long)vkResourceProfile.ringBytes,
		(unsigned long long)vkResourceProfile.ringAllocations, (unsigned long long)vkResourceProfile.targetChanges,
		(unsigned long long)vkResourceProfile.renderingScopes,
		(unsigned long long)vkResourceProfile.renderingColorLoads,
		(unsigned long long)vkResourceProfile.renderingDepthLoads,
		(unsigned long long)vkResourceProfile.renderingDepthStores,
		(unsigned long long)vkResourceProfile.barriers,
		(unsigned long long)vkResourceProfile.submissions );
	common->Printf( "Vulkan executor pipelines: stage=%d/%d screen=%d cube=%d env=%d special=%d program=%d blendLight=%d temporal=%d sceneScale=%d post=%d fullSetRetirements=%d\n",
		vkExec.numPipelines, VK_MAX_GUI_PIPELINES, vkExec.numScreenPipelines, vkExec.numCubePipelines,
		vkExec.numEnvPipelines, vkExec.numSpecialPipelines, vkExec.numProgramPipelines,
		vkExec.numBlendLightPipelines, vkExec.numTemporalResolvePipelines, vkExec.numSceneScalePipelines,
		vkExec.numPostPipelines, vkExec.pipelineFlushCount );
	common->Printf( "Vulkan executor upload memos: frontEndFrameChanges=%d\n", vkExec.uploadMemoFrameChanges );
	common->Printf( "Vulkan executor geometry rings: vertexStreamBytes=%llu indexBytes=%llu residentSurfaceIndexBytes=%llu ownedSurfaceIndexBytes=%llu shadowVertexBytes=%llu shadowIndexBytes=%llu deformedVertexBytes=%llu\n",
		(unsigned long long)vkResourceProfile.vertexStreamBytes, (unsigned long long)vkResourceProfile.indexBytes,
		(unsigned long long)vkResourceProfile.residentSurfaceIndexBytes, (unsigned long long)vkResourceProfile.ownedSurfaceIndexBytes,
		(unsigned long long)vkResourceProfile.shadowVertexBytes, (unsigned long long)vkResourceProfile.shadowIndexBytes,
		(unsigned long long)vkResourceProfile.deformedVertexBytes );
	common->Printf( "Vulkan executor bind cache: vertexBinds=%llu skippedVertex=%llu indexBinds=%llu skippedIndex=%llu ambPipeBinds=%llu skippedAmbPipe=%llu ambSet0Binds=%llu skippedAmbSet0=%llu\n",
		(unsigned long long)vkResourceProfile.vertexBinds, (unsigned long long)vkResourceProfile.skippedVertexBinds,
		(unsigned long long)vkResourceProfile.indexBinds, (unsigned long long)vkResourceProfile.skippedIndexBinds,
		(unsigned long long)vkResourceProfile.ambientPipelineBinds, (unsigned long long)vkResourceProfile.skippedAmbientPipelineBinds,
		(unsigned long long)vkResourceProfile.ambientDesc0Binds, (unsigned long long)vkResourceProfile.skippedAmbientDesc0Binds );
	common->Printf( "Vulkan executor state cache: enabled=%d pipeBinds=%llu pipeSkips=%llu descBinds=%llu descSkips=%llu descSetSkips=%llu dynStateCalls=%llu dynStateSkips=%llu imgMemoHits=%llu scopeResets=%llu\n",
		r_vkStateCache.GetBool() ? 1 : 0,
		(unsigned long long)vkResourceProfile.stateCache.pipelineBinds,
		(unsigned long long)vkResourceProfile.stateCache.skippedPipelineBinds,
		(unsigned long long)vkResourceProfile.stateCache.descBinds,
		(unsigned long long)vkResourceProfile.stateCache.skippedDescBinds,
		(unsigned long long)vkResourceProfile.stateCache.skippedDescSets,
		(unsigned long long)vkResourceProfile.stateCache.dynStateCalls,
		(unsigned long long)vkResourceProfile.stateCache.skippedDynStateCalls,
		(unsigned long long)vkResourceProfile.stateCache.imgMemoHits,
		(unsigned long long)vkResourceProfile.stateCache.scopeResets );
	VK_StaticGeo_PrintInfo( reset );
	R_ShadowMapReceiverScanPrintInfo( reset );
	if ( reset ) { memset( &vkResourceProfile, 0, sizeof( vkResourceProfile ) ); }
}

/*
====================
VK_Exec_PipelineSetFull

The pipeline sets are keyed on the render target's formats and sample count
besides their own state, and nothing evicts: every anti-aliasing or HDR
setting tried in a session leaves its pipelines behind. A set that filled up
stayed full until the device restarted, and each surface that needed a
pipeline it could not add was dropped (the stage set feeds the depth fill, so
that is the whole world) or drawn with another key's pipeline.

A full set now asks for every pipeline to be retired at the next frame start,
the path a swapchain format change already takes; the pipelines in use are
rebuilt on demand from the pipeline cache. A frame that needs more than a set
holds would ask again at once, so a second request soon after the first is
left to the old behaviour.
====================
*/
static const int VK_PIPELINE_FLUSH_MIN_FRAMES = 600;

static void VK_Exec_PipelineSetFull( const char *setName ) {
	if ( vkExec.pipelineTargetFormat == VK_FORMAT_UNDEFINED ) {
		return;		// already asked for
	}
	if ( vkExec.pipelineFlushFrame != 0
			&& backEnd.frameCount + 1 - vkExec.pipelineFlushFrame < VK_PIPELINE_FLUSH_MIN_FRAMES ) {
		return;
	}
	vkExec.pipelineFlushFrame = backEnd.frameCount + 1;
	vkExec.pipelineFlushCount++;
	vkExec.pipelineTargetFormat = VK_FORMAT_UNDEFINED;
	common->Printf( "Vulkan: the %s pipeline set is full; retiring every pipeline at the next frame\n", setName );
}

static vkPipelineTarget_t VK_Exec_CurrentPipelineTarget( void ) {
	if ( vkExec.frameOpen ) {
		vkPipelineTarget_t target = vkExec.activePipelineTarget;
		target.hdrAccumulation = VK_HDRScene_Accumulating();
		return target;
	}
	return VK_Exec_SwapchainPipelineTarget();
}

static bool VK_Exec_PipelineTargetsMatch( const vkPipelineTarget_t &a, const vkPipelineTarget_t &b ) {
	return a.hdrAccumulation == b.hdrAccumulation && a.lowerOrigin == b.lowerOrigin
			&& a.premultipliedAlpha == b.premultipliedAlpha
			&& a.colorCount == b.colorCount
			&& memcmp( a.colorFormats, b.colorFormats, a.colorCount * sizeof( VkFormat ) ) == 0
			&& a.depthFormat == b.depthFormat
			&& a.stencilFormat == b.stencilFormat
			&& a.samples == b.samples;
}

/*
====================
VK_FixupClipSpaceZ

The front-end builds GL-convention projections (NDC z in [-1,1]; the 2D
ortho even lands gui verts at exactly -1). Vulkan clips to 0 <= z <= w, so
every MVP is remapped at assembly: row2 = (row2 + row3) / 2. Window depth
then matches GL's glDepthRange(0,1), keeping depth-compare parity for the
world passes. Column-major float[16]: row2 = elements 2,6,10,14.
====================
*/
void VK_FixupClipSpaceZ( float dst[ 16 ], const float src[ 16 ] ) {
	if ( vkCtx.depthClipNegativeOneToOne ) {
		// every pipeline clips GL-convention z (VK_Exec_CreatePipeline)
		if ( dst != src ) {
			memcpy( dst, src, 16 * sizeof( float ) );
		}
		return;
	}
	RendererContracts_ConvertClipMatrix( dst, src,
		RendererContracts_GLClipSpace(), RendererContracts_VulkanClipSpace() );
}

static bool VK_BuildCanonicalViewport( VkViewport &destination, float x, float y,
		float width, float height, float framebufferHeight,
		float minDepth = 0.0f, float maxDepth = 1.0f ) {
	const rendererCanonicalViewport_t source = {
		x, y, width, height, minDepth, maxDepth
	};
	rendererBackendViewport_t backend;
	if ( !RendererContracts_BuildViewport( backend, source, framebufferHeight,
			RendererContracts_VulkanClipSpace() ) ) {
		return false;
	}
	destination.x = backend.x;
	destination.y = backend.y;
	destination.width = backend.width;
	destination.height = backend.height;
	destination.minDepth = backend.minDepth;
	destination.maxDepth = backend.maxDepth;
	if ( VK_Exec_ActiveLowerOrigin() ) {
		destination.y = y;
		destination.height = height;
	}
	return true;
}

/*
====================
Rings
====================
*/
static bool VK_Ring_Create( vkRing_t &ring, int capacity, VkBufferUsageFlags usage ) {
	static uint32_t nextRingGeneration = 1u;
	ring.generation = nextRingGeneration++;
	if ( ring.generation == 0u ) {
		ring.generation = nextRingGeneration++;
	}
	ring.label = ( usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT ) != 0 ? "uniform"
			: ( usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT ) != 0 ? "index" : "vertex";
	VkBufferCreateInfo bci;
	memset( &bci, 0, sizeof( bci ) );
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = (VkDeviceSize)capacity;
	bci.usage = usage;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

	VmaAllocationInfo info;
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &ring.buffer, &ring.allocation, &info ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: ring buffer creation failed (%d bytes)", capacity );
		return false;
	}
	ring.mapped = (unsigned char *)info.pMappedData;
	ring.capacity = capacity;
	ring.cursor = 0;
	ring.growRequested = false;
	if ( vkCtx.debugUtilsEnabled ) {
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_BUFFER, (uint64_t)ring.buffer, va( "vk.%sRing", ring.label ) );
	}
	return true;
}

// The first failure of a frame counts that frame; the warning prints for the
// first such frame and at each power of two after it.
static bool VK_Ring_CountOverflowFrame( vkRing_t &ring ) {
	if ( ring.overflowWarned ) {
		return false;
	}
	ring.overflowWarned = true;
	const int frames = ++ring.overflowFrames;
	return ( frames & ( frames - 1 ) ) == 0;
}

static const char *VK_Ring_Label( const vkRing_t &ring ) {
	return ring.label != NULL ? ring.label : "geometry";
}

static int VK_Ring_Alloc( vkRing_t &ring, const void *data, size_t bytes, int alignment ) {
	if ( data == NULL || ring.mapped == NULL || bytes == 0 || ring.capacity <= 0 ||
			ring.cursor < 0 || ring.cursor > ring.capacity || alignment <= 0 ||
			( alignment & ( alignment - 1 ) ) != 0 ) {
		if ( VK_Ring_CountOverflowFrame( ring ) ) {
			common->Warning( "Vulkan: invalid frame %s ring allocation (%d frames so far)",
				VK_Ring_Label( ring ), ring.overflowFrames );
		}
		return -1;
	}

	const size_t capacity = static_cast<size_t>( ring.capacity );
	const size_t alignmentMask = static_cast<size_t>( alignment - 1 );
	const size_t offset = ( static_cast<size_t>( ring.cursor ) + alignmentMask ) & ~alignmentMask;
	if ( offset > capacity || bytes > capacity - offset ) {
		ring.growRequested = true;
		if ( VK_Ring_CountOverflowFrame( ring ) ) {
			common->Warning( "Vulkan: frame %s ring overflow (%zu + %zu > %zu; %d frames so far); the draw is skipped",
				VK_Ring_Label( ring ), offset, bytes, capacity, ring.overflowFrames );
		}
		return -1;
	}
	memcpy( ring.mapped + offset, data, bytes );
	if ( r_vkResourceProfile.GetBool() ) {
		vkResourceProfile.ringBytes += bytes;
		++vkResourceProfile.ringAllocations;
	}
	// Host writes are flushed once per ring in VK_GuiExecutor_SubmitFrame, before
	// the queue submit that consumes them, rather than once per allocation.
	ring.cursor = static_cast<int>( offset + bytes );
	return static_cast<int>( offset );
}

// Reserve device-written output without spending host bandwidth initializing
// it. The same bounds and power-of-two alignment contract as VK_Ring_Alloc is
// retained; the frame-slot fence protects the range until the next reuse.
static int VK_Ring_Reserve( vkRing_t &ring, size_t bytes, int alignment ) {
	if ( ring.mapped == NULL || bytes == 0 || ring.capacity <= 0
			|| ring.cursor < 0 || ring.cursor > ring.capacity || alignment <= 0
			|| ( alignment & ( alignment - 1 ) ) != 0 ) {
		if ( VK_Ring_CountOverflowFrame( ring ) ) {
			common->Warning( "Vulkan: invalid frame %s ring reservation (%d frames so far)",
				VK_Ring_Label( ring ), ring.overflowFrames );
		}
		return -1;
	}

	const size_t capacity = static_cast<size_t>( ring.capacity );
	const size_t alignmentMask = static_cast<size_t>( alignment - 1 );
	const size_t offset = ( static_cast<size_t>( ring.cursor ) + alignmentMask ) & ~alignmentMask;
	if ( offset > capacity || bytes > capacity - offset ) {
		ring.growRequested = true;
		if ( VK_Ring_CountOverflowFrame( ring ) ) {
			common->Warning( "Vulkan: frame %s ring reservation overflow (%zu + %zu > %zu; %d frames so far)",
				VK_Ring_Label( ring ), offset, bytes, capacity, ring.overflowFrames );
		}
		return -1;
	}
	ring.cursor = static_cast<int>( offset + bytes );
	return static_cast<int>( offset );
}

/*
===============================================================================

	Resident static geometry

	The frame rings hold everything a frame draws, copied in every frame.
	For a level's still scenery that copy is the same bytes each time, and it
	was the largest single cost of the back end: on Air Defense 1 at 1080p
	about 2.8 MB of vertices a frame, a fifth of the time spent executing the
	command list. OpenGL keeps the same streams in buffer objects that are
	uploaded once.

	A vertex stream of the vertex cache that outlives its frame is therefore
	copied once into a persistent buffer and drawn from there. Identity comes
	from the cache header and the serial of its allocation (vertCache_t): the
	header alone would not do, because the cache recycles headers at once.
	A stream becomes resident when it is still the same allocation
	VK_STATIC_GEO_PROMOTE_MSEC after it was first drawn, which keeps what an
	animated model rebuilds every game tic in the rings. Frame temporaries,
	the frame snapshot's copies (r_vkRenderThread 2) and surfaces the compute
	pass may skin never qualify.

	Nothing here is told when the cache frees a block: its headers are
	released on the front end, possibly while a frame is being drawn. A
	recycled header is recognised by its new serial at its next draw, and
	streams that are no longer drawn give their space back when the buffer
	fills. A released range returns to the allocator only once every frame
	slot has opened again, which is when the frames that could have read it
	have finished.

	VK_Exec_UploadTriGeometry reports a resident stream as its offset with
	VK_STATIC_GEO_FLAG set; VK_Exec_VertexStream turns either form into the
	buffer and offset to bind.

	Stencil shadow volumes are streams of the same kind, and at the presets
	that draw every shadow as a volume they were two thirds of everything
	the rings took. A volume's vertex stream is a block of the vertex cache
	like any other (the projected vertices of a prelight volume, or the
	paired vertices of the surface it is cast from, which every light's
	volume of that surface shares) and becomes resident the same way.

	An index list is not in the vertex cache and has no serial of its own.
	It becomes resident where it shares the life of a block: the index list
	of the surface that owns the block was allocated with that surface and
	is freed with it, and the surface frees its block when it goes
	(R_GeoFreeVertexCaches), so the block's header and serial identify the
	list as well. That is the case for a volume that owns its projected
	vertices (every prelight volume: half to three quarters of the volume
	bytes in hub2). It is not the case for a volume cast from a surface
	whose paired vertices it borrows: those lists stay in the ring, a new
	one for every light and every time the interaction is built again. A
	resident list is kept under its block's header with
	VK_STATIC_GEO_INDEX_KEY set, with the list's address and length beside
	the serial, so that a block whose surface were ever given another list
	would start again.
	VK_Exec_IndexStream decodes an index offset as VK_Exec_VertexStream
	does a vertex offset.

	A model surface's own index list shares the life of its vertex block in
	the same way: the surface owns the block (the block names the surface's
	ambientCache field) and the list alike, and whatever rebuilds a
	surface's geometry in place frees its vertex caches first, as OpenGL's
	buffer objects need it to. So once a surface's vertex stream is
	resident, the list it draws itself with becomes resident under that
	block. The lists of light interactions do not: they share the surface's
	block without owning it, each a subset of its own.

===============================================================================
*/
static idCVar r_vkStaticGeometry( "r_vkStaticGeometry", "1", CVAR_RENDERER | CVAR_INTEGER,
	"keep vertex streams that outlive a frame in a persistent buffer instead of copying them into the frame ring "
	"every frame: 0 = copy every frame, 1 = resident, 2 = resident and compare each one with its source at every "
	"draw (qualification)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
static idCVar r_vkStaticShadowVolumes( "r_vkStaticShadowVolumes", "1", CVAR_RENDERER | CVAR_BOOL,
	"with r_vkStaticGeometry: keep the vertex streams of stencil shadow volumes, and the index lists of the volumes "
	"that own their vertices, resident as well; 0 copies every volume into the frame rings every frame, as before" );
static idCVar r_vkStaticSurfaceIndexes( "r_vkStaticSurfaceIndexes", "1", CVAR_RENDERER | CVAR_BOOL,
	"with r_vkStaticGeometry: keep the index list of a surface whose vertex stream is resident there as well; "
	"0 copies every surface's index list into the frame ring every frame, as before" );
static idCVar r_vkStaticInteractionIndexes( "r_vkStaticInteractionIndexes", "1", CVAR_RENDERER | CVAR_BOOL,
	"with r_vkStaticGeometry: keep the index lists that belong to a lasting light interaction resident as well (the "
	"part of a surface a light reaches, a stencil volume cast from an entity's surface); 0 copies them into the "
	"frame ring every frame, as before, and gives no further list a block of its own" );
static idCVar r_vkStaticGeometryMegs( "r_vkStaticGeometryMegs", "96", CVAR_RENDERER | CVAR_INTEGER,
	"size in MiB of the buffer resident vertex streams live in; applies when the buffer is next created "
	"(vid_restart)", 8, 512 );
static idCVar r_vkStaticGeometryDeviceLocal( "r_vkStaticGeometryDeviceLocal", "-1", CVAR_RENDERER | CVAR_INTEGER,
	"placement of the resident static geometry buffer: -1 = automatic (host-mapped on ReBAR/UMA, pure device-local "
	"VRAM with staged uploads on small-BAR GPUs), 0 = host-mapped, 1 = device-local staged; applies when the buffer "
	"is next created (vid_restart)", -1, 1, idCmdSystem::ArgCompletion_Integer<-1,1> );

static const int VK_STATIC_GEO_FLAG = 0x40000000;		// the offset is in the resident buffer, not the frame ring
static const uintptr_t VK_STATIC_GEO_INDEX_KEY = 1;		// key: the index list of the surface that owns the block
static const int VK_STATIC_GEO_MAX_ENTRIES = 32768;
static const int VK_STATIC_GEO_HASH_SIZE = 32768;		// power of two
static const int VK_STATIC_GEO_PROMOTE_MSEC = 150;
static const unsigned int VK_STATIC_GEO_IDLE_FRAMES = 600;	// not drawn for this long: forgotten, or evicted under pressure
static const int VK_STATIC_GEO_SWEEP_PER_FRAME = 256;
static const unsigned int VK_STATIC_GEO_FULL_BACKOFF_FRAMES = 30;
static const int VK_STATIC_GEO_STAGING_BYTES = 8 * 1024 * 1024;
static const int VK_STATIC_GEO_MAX_PENDING_COPIES = 512;

typedef struct vkStaticGeoEntry_s {
	const void *			key;			// NULL: free; a block's header, or that with VK_STATIC_GEO_INDEX_KEY
	unsigned long long		serial;			// the allocation the entry describes
	const void *			list;			// an index list's address and length (NULL, 0 for the block's own bytes)
	int						listBytes;
	int						firstSeenMsec;
	unsigned int			lastUsedFrame;
	int						offset;			// in the resident buffer; -1 while streamed
	int						bytes;
	VmaVirtualAllocation	allocation;
	int						hashNext;		// next in its bucket, or in the free list
} vkStaticGeoEntry_t;

typedef struct vkStaticGeoRetired_s {
	VmaVirtualAllocation	allocation;
	unsigned int			frame;
} vkStaticGeoRetired_t;

static struct vkStaticGeo_s {
	VkBuffer				buffer;
	VmaAllocation			allocation;
	VmaVirtualBlock			block;
	unsigned char *			mapped;
	bool					deviceLocal;
	int						activeSlot;
	VkBuffer				stagingBuffers[ VK_FRAMES_IN_FLIGHT ];
	VmaAllocation			stagingAllocations[ VK_FRAMES_IN_FLIGHT ];
	unsigned char *			stagingMapped[ VK_FRAMES_IN_FLIGHT ];
	int						stagingCursor;
	VkBufferCopy			pendingCopies[ VK_STATIC_GEO_MAX_PENDING_COPIES ];
	int						numPendingCopies;
	int						capacity;
	bool					failed;			// no buffer this session: everything stays in the rings
	bool					tableReady;
	unsigned int			frame;			// executor frames begun
	unsigned int			slotFrame[ VK_FRAMES_IN_FLIGHT ];	// the frame each slot last opened for
	int						frameMsec;
	int						dirtyBegin;		// host-written range not yet flushed
	int						dirtyEnd;
	unsigned int			fullUntilFrame;	// no promotions before this frame: the buffer had no room
	int						pressureSlices;	// sweep slices left in which idle resident streams give way
	int						sweepCursor;
	int						freeHead;
	int						numEntries;
	int						numRetired;
	int						residentCount;
	long long				residentBytes;
	// since the last report reset
	uint64					hits, hitBytes, promotions, promotedBytes, recycled, evictions, declined, mismatches;
	uint64					volumeVertexHitBytes, volumeIndexHitBytes;	// of hitBytes: stencil shadow volumes
	uint64					surfaceIndexHitBytes;						// of hitBytes: surfaces' own index lists
	uint64					interactionIndexHitBytes;					// of hitBytes: interactions' index lists
	int						hash[ VK_STATIC_GEO_HASH_SIZE ];
	vkStaticGeoEntry_t		entries[ VK_STATIC_GEO_MAX_ENTRIES ];
	vkStaticGeoRetired_t	retired[ VK_STATIC_GEO_MAX_ENTRIES ];
} vkStaticGeo;

static void VK_StaticGeo_DestroyStaging( void ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( vkStaticGeo.stagingBuffers[ i ] != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkStaticGeo.stagingBuffers[ i ], vkStaticGeo.stagingAllocations[ i ] );
			vkStaticGeo.stagingBuffers[ i ] = VK_NULL_HANDLE;
			vkStaticGeo.stagingAllocations[ i ] = VK_NULL_HANDLE;
			vkStaticGeo.stagingMapped[ i ] = NULL;
		}
	}
	vkStaticGeo.stagingCursor = 0;
	vkStaticGeo.numPendingCopies = 0;
}

static void VK_StaticGeo_ResetTable( void ) {
	for ( int i = 0; i < VK_STATIC_GEO_HASH_SIZE; i++ ) {
		vkStaticGeo.hash[ i ] = -1;
	}
	for ( int i = 0; i < VK_STATIC_GEO_MAX_ENTRIES; i++ ) {
		vkStaticGeo.entries[ i ].key = NULL;
		vkStaticGeo.entries[ i ].offset = -1;
		vkStaticGeo.entries[ i ].hashNext = i + 1 < VK_STATIC_GEO_MAX_ENTRIES ? i + 1 : -1;
	}
	vkStaticGeo.freeHead = 0;
	vkStaticGeo.numEntries = 0;
	vkStaticGeo.numRetired = 0;
	vkStaticGeo.residentCount = 0;
	vkStaticGeo.residentBytes = 0;
	vkStaticGeo.sweepCursor = 0;
	vkStaticGeo.pressureSlices = 0;
	vkStaticGeo.fullUntilFrame = 0;
	vkStaticGeo.dirtyBegin = vkStaticGeo.dirtyEnd = 0;
	vkStaticGeo.stagingCursor = 0;
	vkStaticGeo.numPendingCopies = 0;
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		vkStaticGeo.slotFrame[ i ] = vkStaticGeo.frame;
	}
	vkStaticGeo.tableReady = true;
}

// With the executor: every range dies with the buffer, and no frame is in flight.
static void VK_StaticGeo_Shutdown( void ) {
	VK_StaticGeo_DestroyStaging();
	if ( vkStaticGeo.block != VK_NULL_HANDLE ) {
		vmaClearVirtualBlock( vkStaticGeo.block );
		vmaDestroyVirtualBlock( vkStaticGeo.block );
	}
	if ( vkStaticGeo.buffer != VK_NULL_HANDLE ) {
		vmaDestroyBuffer( vkCtx.allocator, vkStaticGeo.buffer, vkStaticGeo.allocation );
	}
	memset( &vkStaticGeo, 0, sizeof( vkStaticGeo ) );
}

static bool VK_StaticGeo_CreateStaging( void ) {
	VkBufferCreateInfo bci;
	memset( &bci, 0, sizeof( bci ) );
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = (VkDeviceSize)VK_STATIC_GEO_STAGING_BYTES;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VmaAllocationInfo info;
		memset( &info, 0, sizeof( info ) );
		if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &vkStaticGeo.stagingBuffers[ i ],
				&vkStaticGeo.stagingAllocations[ i ], &info ) != VK_SUCCESS || info.pMappedData == NULL ) {
			VK_StaticGeo_DestroyStaging();
			return false;
		}
		vkStaticGeo.stagingMapped[ i ] = (unsigned char *)info.pMappedData;
	}
	return true;
}

static bool VK_StaticGeo_EnsureBuffer( void ) {
	if ( vkStaticGeo.buffer != VK_NULL_HANDLE ) {
		return true;
	}
	if ( vkStaticGeo.failed ) {
		return false;
	}
	const int megs = idMath::ClampInt( 8, 512, r_vkStaticGeometryMegs.GetInteger() );
	const int capacity = megs * 1024 * 1024;
	const int policy = r_vkStaticGeometryDeviceLocal.GetInteger();
	// Qualification mode 2 reads back resident bytes with memcmp on the CPU, so
	// it requires a host-mapped buffer. Otherwise discrete GPUs with a small
	// PCIe BAR (<=512 MiB host-visible VRAM) place static geometry in pure
	// DEVICE_LOCAL VRAM with staged uploads so static vertices/indexes never
	// spill to PCIe system RAM or exhaust visible VRAM.
	const bool wantDeviceLocal = ( r_vkStaticGeometry.GetInteger() != 2 )
			&& ( policy == 1 || ( policy < 0 && !vkCtx.largeHostVisibleDeviceLocal ) );

	VmaVirtualBlockCreateInfo vbci;
	memset( &vbci, 0, sizeof( vbci ) );
	vbci.size = (VkDeviceSize)capacity;

	if ( wantDeviceLocal ) {
		VkBufferCreateInfo bci;
		memset( &bci, 0, sizeof( bci ) );
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = (VkDeviceSize)capacity;
		bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
				| VK_BUFFER_USAGE_TRANSFER_DST_BIT;

		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &vkStaticGeo.buffer, &vkStaticGeo.allocation, NULL ) == VK_SUCCESS
				&& VK_StaticGeo_CreateStaging()
				&& vmaCreateVirtualBlock( &vbci, &vkStaticGeo.block ) == VK_SUCCESS ) {
			vkStaticGeo.mapped = NULL;
			vkStaticGeo.deviceLocal = true;
			vkStaticGeo.capacity = capacity;
			common->Printf( "Vulkan: resident static geometry buffer: %d MiB (device-local VRAM, staged)\n", megs );
			return true;
		}
		VK_StaticGeo_DestroyStaging();
		if ( vkStaticGeo.buffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkStaticGeo.buffer, vkStaticGeo.allocation );
		}
		vkStaticGeo.buffer = VK_NULL_HANDLE;
		vkStaticGeo.allocation = VK_NULL_HANDLE;
		vkStaticGeo.block = VK_NULL_HANDLE;
	}

	VkBufferCreateInfo bci;
	memset( &bci, 0, sizeof( bci ) );
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = (VkDeviceSize)capacity;
	// vertex streams, and the index lists that share a block's life
	bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	// Written from the host once per stream and read by the device from then
	// on, like the rings it relieves.
	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo info;
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &vkStaticGeo.buffer, &vkStaticGeo.allocation, &info ) != VK_SUCCESS
			|| info.pMappedData == NULL
			|| vmaCreateVirtualBlock( &vbci, &vkStaticGeo.block ) != VK_SUCCESS ) {
		if ( vkStaticGeo.buffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkStaticGeo.buffer, vkStaticGeo.allocation );
		}
		vkStaticGeo.buffer = VK_NULL_HANDLE;
		vkStaticGeo.allocation = VK_NULL_HANDLE;
		vkStaticGeo.block = VK_NULL_HANDLE;
		vkStaticGeo.failed = true;
		common->Warning( "Vulkan: no %d MiB buffer for resident static geometry; every stream is copied each frame", megs );
		return false;
	}
	vkStaticGeo.mapped = (unsigned char *)info.pMappedData;
	vkStaticGeo.deviceLocal = false;
	vkStaticGeo.capacity = capacity;
	common->Printf( "Vulkan: resident static geometry buffer: %d MiB (host-mapped)\n", megs );
	return true;
}

// The key of a block's own bytes is its header; that of the index list riding
// on it sets the low bit, which no header's address has.
static ID_INLINE const void *VK_StaticGeo_IndexListKey( const vertCache_t *cache ) {
	return reinterpret_cast<const void *>( reinterpret_cast<uintptr_t>( cache ) | VK_STATIC_GEO_INDEX_KEY );
}

static ID_INLINE int VK_StaticGeo_Hash( const void *key ) {
	// headers are block-allocated 72 bytes apart: mix before masking. The low
	// bits are kept, so a block and its index list hash apart.
	const uintptr_t address = reinterpret_cast<uintptr_t>( key );
	const uintptr_t value = ( address >> 3 ) ^ ( ( address & 7 ) << 28 );
	return static_cast<int>( ( static_cast<unsigned int>( value ) * 2654435761u ) >> 17 ) & ( VK_STATIC_GEO_HASH_SIZE - 1 );
}

static vkStaticGeoEntry_t *VK_StaticGeo_Find( const void *key ) {
	for ( int index = vkStaticGeo.hash[ VK_StaticGeo_Hash( key ) ]; index >= 0;
			index = vkStaticGeo.entries[ index ].hashNext ) {
		if ( vkStaticGeo.entries[ index ].key == key ) {
			return &vkStaticGeo.entries[ index ];
		}
	}
	return NULL;
}

// The range may still be read by a frame in flight: it returns to the
// allocator from VK_StaticGeo_BeginFrame. False when the list is full, and
// the entry must then keep its range.
static bool VK_StaticGeo_RetireRange( vkStaticGeoEntry_t &entry ) {
	if ( entry.offset < 0 ) {
		return true;
	}
	if ( vkStaticGeo.numRetired >= VK_STATIC_GEO_MAX_ENTRIES ) {
		return false;
	}
	vkStaticGeoRetired_t &retired = vkStaticGeo.retired[ vkStaticGeo.numRetired++ ];
	retired.allocation = entry.allocation;
	retired.frame = vkStaticGeo.frame;
	vkStaticGeo.residentCount--;
	vkStaticGeo.residentBytes -= entry.bytes;
	entry.offset = -1;
	entry.bytes = 0;
	entry.allocation = VK_NULL_HANDLE;
	return true;
}

static void VK_StaticGeo_Remove( vkStaticGeoEntry_t &entry ) {
	const int index = static_cast<int>( &entry - vkStaticGeo.entries );
	int *link = &vkStaticGeo.hash[ VK_StaticGeo_Hash( entry.key ) ];
	while ( *link >= 0 && *link != index ) {
		link = &vkStaticGeo.entries[ *link ].hashNext;
	}
	if ( *link == index ) {
		*link = entry.hashNext;
	}
	entry.key = NULL;
	entry.hashNext = vkStaticGeo.freeHead;
	vkStaticGeo.freeHead = index;
	vkStaticGeo.numEntries--;
}

static vkStaticGeoEntry_t *VK_StaticGeo_Insert( const void *key, const unsigned long long serial,
		const void *list, const int listBytes ) {
	const int index = vkStaticGeo.freeHead;
	if ( index < 0 ) {
		return NULL;
	}
	vkStaticGeoEntry_t &entry = vkStaticGeo.entries[ index ];
	vkStaticGeo.freeHead = entry.hashNext;
	const int bucket = VK_StaticGeo_Hash( key );
	entry.key = key;
	entry.serial = serial;
	entry.list = list;
	entry.listBytes = listBytes;
	entry.firstSeenMsec = vkStaticGeo.frameMsec;
	entry.lastUsedFrame = vkStaticGeo.frame;
	entry.offset = -1;
	entry.bytes = 0;
	entry.allocation = VK_NULL_HANDLE;
	entry.hashNext = vkStaticGeo.hash[ bucket ];
	vkStaticGeo.hash[ bucket ] = index;
	vkStaticGeo.numEntries++;
	return &entry;
}

// Once per executor frame, after the frame slot's fence has been waited.
static void VK_StaticGeo_BeginFrame( const int slot ) {
	if ( !vkStaticGeo.tableReady ) {
		VK_StaticGeo_ResetTable();
	}
	vkStaticGeo.frame++;
	vkStaticGeo.frameMsec = Sys_Milliseconds();
	if ( slot >= 0 && slot < VK_FRAMES_IN_FLIGHT ) {
		vkStaticGeo.slotFrame[ slot ] = vkStaticGeo.frame;
		vkStaticGeo.activeSlot = slot;
	} else {
		vkStaticGeo.activeSlot = 0;
	}
	vkStaticGeo.stagingCursor = 0;
	vkStaticGeo.numPendingCopies = 0;

	// A range retired in frame R may have been drawn by R or by the frame in
	// flight before it. A slot's fence is waited when the slot opens again,
	// so the range is free once every slot has opened for a later frame.
	unsigned int settledFrame = vkStaticGeo.slotFrame[ 0 ];
	for ( int i = 1; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		settledFrame = Min( settledFrame, vkStaticGeo.slotFrame[ i ] );
	}
	int kept = 0;
	for ( int i = 0; i < vkStaticGeo.numRetired; i++ ) {
		const vkStaticGeoRetired_t &retired = vkStaticGeo.retired[ i ];
		if ( settledFrame > retired.frame ) {
			if ( vkStaticGeo.block != VK_NULL_HANDLE ) {
				vmaVirtualFree( vkStaticGeo.block, retired.allocation );
			}
		} else {
			vkStaticGeo.retired[ kept++ ] = retired;
		}
	}
	vkStaticGeo.numRetired = kept;

	// A slice of the table each frame: entries of blocks that are no longer
	// drawn (most were freed long ago) leave it, and under pressure so do
	// resident streams nothing has drawn for a while.
	const bool pressure = vkStaticGeo.pressureSlices > 0;
	if ( pressure ) {
		vkStaticGeo.pressureSlices--;
	}
	for ( int i = 0; i < VK_STATIC_GEO_SWEEP_PER_FRAME; i++ ) {
		vkStaticGeoEntry_t &entry = vkStaticGeo.entries[ vkStaticGeo.sweepCursor ];
		vkStaticGeo.sweepCursor = ( vkStaticGeo.sweepCursor + 1 ) & ( VK_STATIC_GEO_MAX_ENTRIES - 1 );
		if ( entry.key == NULL || vkStaticGeo.frame - entry.lastUsedFrame <= VK_STATIC_GEO_IDLE_FRAMES ) {
			continue;
		}
		if ( entry.offset >= 0 ) {
			if ( !pressure || !VK_StaticGeo_RetireRange( entry ) ) {
				continue;
			}
			vkStaticGeo.evictions++;
		}
		VK_StaticGeo_Remove( entry );
	}
}

typedef struct vkStaticGeoCopyBatch_s {
	VkBuffer				srcBuffer;
	VkBuffer				dstBuffer;
	const VkBufferCopy *	copies;
	int						copyCount;
} vkStaticGeoCopyBatch_t;

static void VK_StaticGeo_RecordStagedCopies( VkCommandBuffer cmd, void *user ) {
	const vkStaticGeoCopyBatch_t *batch = static_cast<const vkStaticGeoCopyBatch_t *>( user );
	vkCmdCopyBuffer( cmd, batch->srcBuffer, batch->dstBuffer,
			static_cast<uint32_t>( batch->copyCount ), batch->copies );

	VkBufferMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = batch->dstBuffer;
	barrier.offset = 0;
	barrier.size = VK_WHOLE_SIZE;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.bufferMemoryBarrierCount = 1;
	dep.pBufferMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2( cmd, &dep );
}

// Before the queue submit that reads what this frame wrote.
static bool VK_StaticGeo_Flush( void ) {
	if ( vkStaticGeo.buffer == VK_NULL_HANDLE ) {
		return true;
	}
	if ( vkStaticGeo.deviceLocal ) {
		if ( vkStaticGeo.numPendingCopies <= 0 ) {
			return true;
		}
		const int slot = vkStaticGeo.activeSlot;
		if ( vkStaticGeo.stagingCursor > 0
				&& vmaFlushAllocation( vkCtx.allocator, vkStaticGeo.stagingAllocations[ slot ],
					0, static_cast<VkDeviceSize>( vkStaticGeo.stagingCursor ) ) != VK_SUCCESS ) {
			vkStaticGeo.numPendingCopies = 0;
			return false;
		}
		vkStaticGeoCopyBatch_t batch;
		batch.srcBuffer = vkStaticGeo.stagingBuffers[ slot ];
		batch.dstBuffer = vkStaticGeo.buffer;
		batch.copies = vkStaticGeo.pendingCopies;
		batch.copyCount = vkStaticGeo.numPendingCopies;
		const bool recorded = VK_Device_BatchedUpload( VK_StaticGeo_RecordStagedCopies, &batch,
				VK_NULL_HANDLE, NULL, 0 );
		vkStaticGeo.numPendingCopies = 0;
		if ( !recorded ) {
			return false;
		}
		VK_Device_FlushUploadBatch();
		return !vkCtx.presentationBlocked;
	}
	if ( vkStaticGeo.dirtyEnd <= vkStaticGeo.dirtyBegin ) {
		return true;
	}
	const VkResult result = vmaFlushAllocation( vkCtx.allocator, vkStaticGeo.allocation,
			(VkDeviceSize)vkStaticGeo.dirtyBegin, (VkDeviceSize)( vkStaticGeo.dirtyEnd - vkStaticGeo.dirtyBegin ) );
	vkStaticGeo.dirtyBegin = vkStaticGeo.dirtyEnd = 0;
	return result == VK_SUCCESS;
}

static bool VK_StaticGeo_Promote( vkStaticGeoEntry_t &entry, const void *source, const int bytes ) {
	if ( vkStaticGeo.frame < vkStaticGeo.fullUntilFrame || bytes <= 0 || source == NULL || !VK_StaticGeo_EnsureBuffer()
			|| bytes > vkStaticGeo.capacity ) {
		return false;
	}
	int stagingOffset = 0;
	if ( vkStaticGeo.deviceLocal ) {
		stagingOffset = ( vkStaticGeo.stagingCursor + 63 ) & ~63;
		if ( vkStaticGeo.numPendingCopies >= VK_STATIC_GEO_MAX_PENDING_COPIES
				|| bytes > VK_STATIC_GEO_STAGING_BYTES - stagingOffset
				|| vkStaticGeo.stagingMapped[ vkStaticGeo.activeSlot ] == NULL ) {
			return false;
		}
	}
	VmaVirtualAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.size = (VkDeviceSize)bytes;
	vaci.alignment = 64;
	VmaVirtualAllocation allocation = VK_NULL_HANDLE;
	VkDeviceSize offset = 0;
	if ( vmaVirtualAllocate( vkStaticGeo.block, &vaci, &allocation, &offset ) != VK_SUCCESS ) {
		// Idle streams make room over the next sweeps; until then this one
		// is streamed like any other.
		vkStaticGeo.pressureSlices = VK_STATIC_GEO_MAX_ENTRIES / VK_STATIC_GEO_SWEEP_PER_FRAME;
		vkStaticGeo.fullUntilFrame = vkStaticGeo.frame + VK_STATIC_GEO_FULL_BACKOFF_FRAMES;
		vkStaticGeo.declined++;
		return false;
	}
	const int begin = static_cast<int>( offset );
	if ( vkStaticGeo.deviceLocal ) {
		memcpy( vkStaticGeo.stagingMapped[ vkStaticGeo.activeSlot ] + stagingOffset, source, static_cast<size_t>( bytes ) );
		VkBufferCopy &copy = vkStaticGeo.pendingCopies[ vkStaticGeo.numPendingCopies++ ];
		copy.srcOffset = static_cast<VkDeviceSize>( stagingOffset );
		copy.dstOffset = offset;
		copy.size = static_cast<VkDeviceSize>( bytes );
		vkStaticGeo.stagingCursor = stagingOffset + bytes;
	} else {
		memcpy( vkStaticGeo.mapped + offset, source, static_cast<size_t>( bytes ) );
		const int end = begin + bytes;
		if ( vkStaticGeo.dirtyEnd <= vkStaticGeo.dirtyBegin ) {
			vkStaticGeo.dirtyBegin = begin;
			vkStaticGeo.dirtyEnd = end;
		} else {
			vkStaticGeo.dirtyBegin = Min( vkStaticGeo.dirtyBegin, begin );
			vkStaticGeo.dirtyEnd = Max( vkStaticGeo.dirtyEnd, end );
		}
	}
	entry.offset = begin;
	entry.bytes = bytes;
	entry.allocation = allocation;
	vkStaticGeo.residentCount++;
	vkStaticGeo.residentBytes += bytes;
	vkStaticGeo.promotions++;
	vkStaticGeo.promotedBytes += bytes;
	return true;
}

// A stream whose bytes are about to change in place (the deferred-skinning
// repair) loses its resident copy.
static void VK_StaticGeo_Forget( const vertCache_t *cache ) {
	if ( cache == NULL || !vkStaticGeo.tableReady ) {
		return;
	}
	const vertCache_t *keyCache = ( cache->tag == TAG_USED ) ? cache : cache->snapshotSource;
	if ( keyCache == NULL ) {
		return;
	}
	vkStaticGeoEntry_t *entry = VK_StaticGeo_Find( keyCache );
	if ( entry != NULL && VK_StaticGeo_RetireRange( *entry ) ) {
		VK_StaticGeo_Remove( *entry );
	}
}

/*
====================
VK_StaticGeo_StreamOffset

The resident form of a stream that shares the life of a vertex cache block
(its offset with VK_STATIC_GEO_FLAG), or -1 when the caller must copy it into
the frame ring. With list NULL the stream is the block's own bytes, all of
them. Otherwise it is the listBytes at list: the index list of the surface
that owns the block. The caller has validated cache as a CPU-backed block and
passes the r_vkStaticGeometry mode it read.
====================
*/
static int VK_StaticGeo_StreamOffset( const vertCache_t *cache, const void *list, const int listBytes,
		const size_t requiredBytes, const int mode ) {
	const vertCache_t *keyCache = ( cache->tag == TAG_USED ) ? cache : cache->snapshotSource;
	if ( mode == 0 || vkStaticGeo.failed || !vkStaticGeo.tableReady
			|| keyCache == NULL || cache->serial == 0 ) {
		return -1;
	}
	const void *key = list != NULL ? VK_StaticGeo_IndexListKey( keyCache ) : static_cast<const void *>( keyCache );
	vkStaticGeoEntry_t *entry = VK_StaticGeo_Find( key );
	if ( entry == NULL ) {
		(void)VK_StaticGeo_Insert( key, cache->serial, list, listBytes );
		return -1;
	}
	if ( entry->serial != cache->serial || entry->list != list || entry->listBytes != listBytes ) {
		// the header was recycled, or its surface shows another index list:
		// another allocation, seen for the first time
		if ( !VK_StaticGeo_RetireRange( *entry ) ) {
			return -1;
		}
		entry->serial = cache->serial;
		entry->list = list;
		entry->listBytes = listBytes;
		entry->firstSeenMsec = vkStaticGeo.frameMsec;
		entry->lastUsedFrame = vkStaticGeo.frame;
		vkStaticGeo.recycled++;
		return -1;
	}
	entry->lastUsedFrame = vkStaticGeo.frame;
	const void *source = list != NULL ? list
			: static_cast<const void *>( static_cast<const byte *>( cache->virtMem ) + cache->offset );
	if ( entry->offset < 0 ) {
		if ( vkStaticGeo.frameMsec - entry->firstSeenMsec < VK_STATIC_GEO_PROMOTE_MSEC
				|| !VK_StaticGeo_Promote( *entry, source, list != NULL ? listBytes : cache->size ) ) {
			return -1;
		}
	} else if ( mode == 2 && vkStaticGeo.mapped != NULL
			&& memcmp( vkStaticGeo.mapped + entry->offset, source, static_cast<size_t>( entry->bytes ) ) != 0 ) {
		// qualification: a resident stream must equal its source for as long
		// as the allocation lives
		const uint64 count = ++vkStaticGeo.mismatches;
		if ( ( count & ( count - 1 ) ) == 0 ) {
			common->Warning( "Vulkan: resident %s of %d bytes differs from its source (%llu so far); it is streamed again",
				list != NULL ? "index list" : "stream", entry->bytes, static_cast<unsigned long long>( count ) );
		}
		if ( VK_StaticGeo_RetireRange( *entry ) ) {
			entry->firstSeenMsec = vkStaticGeo.frameMsec;
		}
		return -1;
	}
	if ( requiredBytes > static_cast<size_t>( entry->bytes ) ) {
		return -1;
	}
	vkStaticGeo.hits++;
	vkStaticGeo.hitBytes += requiredBytes;
	return VK_STATIC_GEO_FLAG | entry->offset;
}

/*
====================
VK_StaticGeo_VertexOffset

The resident form of tri's vertex stream (its offset with VK_STATIC_GEO_FLAG),
or -1 when the caller must stream it into the frame ring. The caller has
validated tri->ambientCache as a CPU-backed block of at least vertexBytes.
====================
*/
static int VK_StaticGeo_VertexOffset( const srfTriangles_t *tri, const size_t vertexBytes ) {
	const int mode = r_vkStaticGeometry.GetInteger();
	const vertCache_t *cache = tri->ambientCache;
	const vertCache_t *keyCache = ( cache->tag == TAG_USED ) ? cache : cache->snapshotSource;
	if ( mode == 0 || vkStaticGeo.failed || !vkStaticGeo.tableReady
			|| keyCache == NULL || cache->serial == 0 ) {
		return -1;
	}
	// The compute pass replaces such a surface's stream, or the repair after
	// it rewrites the block in place.
	if ( vkGpuSkinningEverDeferred ) {
		const srfTriangles_t *owner = tri->ambientSurface != NULL ? tri->ambientSurface : tri;
		if ( owner->gpuSkinningDeferred || R_GpuSkinning_IsCandidate( owner ) ) {
			return -1;
		}
	}
	return VK_StaticGeo_StreamOffset( cache, NULL, 0, vertexBytes, mode );
}

/*
====================
VK_StaticGeo_VolumeVertexOffset
VK_StaticGeo_VolumeIndexOffset

The resident forms of a stencil shadow volume's two streams, each -1 where it
has to be copied into the frame ring. The caller has validated
tri->shadowCache as a CPU-backed block of vertexBytes.

The vertex stream is the block. The index list is resident only for a volume
that owns its block: tri->shadowVertexes is what R_CreatePrivateShadowCache
copied into it, with &tri->shadowCache as the block's owner, so the block
lives exactly as long as this surface keeps this list. A volume without
projected vertices borrows the block of the surface it is cast from, and its
list is one of many over that block.
====================
*/
static int VK_StaticGeo_VolumeVertexOffset( const srfTriangles_t *tri, const size_t vertexBytes ) {
	const int mode = r_vkStaticGeometry.GetInteger();
	if ( mode == 0 || !r_vkStaticShadowVolumes.GetBool() ) {
		return -1;
	}
	const int offset = VK_StaticGeo_StreamOffset( tri->shadowCache, NULL, 0, vertexBytes, mode );
	if ( offset >= 0 ) {
		vkStaticGeo.volumeVertexHitBytes += vertexBytes;
	}
	return offset;
}

static int VK_StaticGeo_VolumeIndexOffset( const srfTriangles_t *tri, const size_t indexBytes ) {
	const int mode = r_vkStaticGeometry.GetInteger();
	if ( mode == 0 || !r_vkStaticShadowVolumes.GetBool()
			|| tri->shadowVertexes == NULL || tri->shadowCache->user != &tri->shadowCache ) {
		return -1;
	}
	const int offset = VK_StaticGeo_StreamOffset( tri->shadowCache, tri->indexes, static_cast<int>( indexBytes ), indexBytes, mode );
	if ( offset >= 0 ) {
		vkStaticGeo.volumeIndexHitBytes += indexBytes;
	}
	return offset;
}

/*
====================
VK_StaticGeo_SurfaceIndexOffset

The resident form of the index list a surface draws itself with, or -1 when
the caller must copy it into the frame ring. The caller has validated
tri->ambientCache and found the surface's vertex stream resident, which
already says that the block has lasted and that no compute pass rewrites it.

The list rides on that block only for the surface that owns it: the block
names the surface's own ambientCache field. Light interactions draw the same
block with index subsets of their own and are refused here; so is a copy of
the surface made for a frame.
====================
*/
static int VK_StaticGeo_SurfaceIndexOffset( const srfTriangles_t *tri, const size_t indexBytes ) {
	const int mode = r_vkStaticGeometry.GetInteger();
	if ( mode == 0 || !r_vkStaticSurfaceIndexes.GetBool()
			|| tri->indexes == NULL || tri->ambientCache->user != &tri->ambientCache ) {
		return -1;
	}
	const int offset = VK_StaticGeo_StreamOffset( tri->ambientCache, tri->indexes, static_cast<int>( indexBytes ), indexBytes, mode );
	if ( offset >= 0 ) {
		vkStaticGeo.surfaceIndexHitBytes += indexBytes;
	}
	return offset;
}

/*
====================
VK_StaticGeo_InteractionIndexOffset

The resident form of an index list that belongs to a light interaction, or -1
when the caller must copy it into the frame ring: the part of a surface a
light reaches, or a stencil volume cast from an entity's surface. Such a list
is one of many over its vertex block and no vertex block shares its life, so
the front end gives a lasting one an index cache block of its own
(R_InteractionIndexBlockDue). The block's serial is then the list's identity,
and the block is freed with the surface that holds the list.

Only the surface that owns the block is served: a copy of it made for a frame
is not. The block holds a copy of the list, so the comparison mode checks the
list drawn from against the block as well as the block against its resident
copy.
====================
*/
static int VK_StaticGeo_InteractionIndexOffset( const srfTriangles_t *tri, const size_t indexBytes ) {
	const int mode = r_vkStaticGeometry.GetInteger();
	const vertCache_t *cache = tri->indexCache;
	if ( mode == 0 || !r_vkStaticInteractionIndexes.GetBool() || tri->indexes == NULL || cache == NULL
			|| cache->user != &tri->indexCache || !cache->indexBuffer || cache->virtMem == NULL
			|| static_cast<size_t>( cache->size ) != indexBytes ) {
		return -1;
	}
	const int offset = VK_StaticGeo_StreamOffset( cache, NULL, 0, indexBytes, mode );
	if ( offset < 0 ) {
		return -1;
	}
	if ( mode == 2 && memcmp( tri->indexes, static_cast<const byte *>( cache->virtMem ) + cache->offset, indexBytes ) != 0 ) {
		const uint64 count = ++vkStaticGeo.mismatches;
		if ( ( count & ( count - 1 ) ) == 0 ) {
			common->Warning( "Vulkan: an interaction's index list of %d bytes differs from its block (%llu so far); it is streamed again",
				static_cast<int>( indexBytes ), static_cast<unsigned long long>( count ) );
		}
		VK_StaticGeo_Forget( cache );
		return -1;
	}
	vkStaticGeo.interactionIndexHitBytes += indexBytes;
	return offset;
}

// Whether the front end should give lasting interactions' lists their blocks:
// only while the lookup above would use them.
bool VK_StaticGeo_InteractionIndexesWanted( void ) {
	return r_vkStaticGeometry.GetInteger() != 0 && r_vkStaticInteractionIndexes.GetBool()
		&& vkStaticGeo.tableReady && !vkStaticGeo.failed;
}

// The buffer and offset to bind for a vertex stream VK_Exec_UploadTriGeometry
// reported: the resident buffer or this frame's ring.
static ID_INLINE VkBuffer VK_Exec_VertexStream( const int slot, const int vertexOffset, VkDeviceSize &bindOffset ) {
	if ( ( vertexOffset & VK_STATIC_GEO_FLAG ) != 0 ) {
		bindOffset = static_cast<VkDeviceSize>( vertexOffset & ~VK_STATIC_GEO_FLAG );
		return vkStaticGeo.buffer;
	}
	bindOffset = static_cast<VkDeviceSize>( vertexOffset );
	return vkExec.vertexRings[ slot ].buffer;
}

// The same for an index list: the resident buffer or this frame's index ring.
static ID_INLINE VkBuffer VK_Exec_IndexStream( const int slot, const int indexOffset, VkDeviceSize &bindOffset ) {
	if ( ( indexOffset & VK_STATIC_GEO_FLAG ) != 0 ) {
		bindOffset = static_cast<VkDeviceSize>( indexOffset & ~VK_STATIC_GEO_FLAG );
		return vkStaticGeo.buffer;
	}
	bindOffset = static_cast<VkDeviceSize>( indexOffset );
	return vkExec.indexRings[ slot ].buffer;
}

static void VK_StaticGeo_PrintInfo( const bool reset ) {
	common->Printf( "Vulkan static geometry: mode=%d storage=%s buffer=%dMiB resident=%d residentBytes=%lld tracked=%d retired=%d "
		"hits=%llu hitBytes=%llu promotions=%llu promotedBytes=%llu recycled=%llu evictions=%llu declined=%llu mismatches=%llu\n",
		r_vkStaticGeometry.GetInteger(), vkStaticGeo.deviceLocal ? "device-local" : "host-mapped",
		vkStaticGeo.capacity / ( 1024 * 1024 ),
		vkStaticGeo.residentCount, vkStaticGeo.residentBytes, vkStaticGeo.numEntries, vkStaticGeo.numRetired,
		static_cast<unsigned long long>( vkStaticGeo.hits ), static_cast<unsigned long long>( vkStaticGeo.hitBytes ),
		static_cast<unsigned long long>( vkStaticGeo.promotions ), static_cast<unsigned long long>( vkStaticGeo.promotedBytes ),
		static_cast<unsigned long long>( vkStaticGeo.recycled ), static_cast<unsigned long long>( vkStaticGeo.evictions ),
		static_cast<unsigned long long>( vkStaticGeo.declined ), static_cast<unsigned long long>( vkStaticGeo.mismatches ) );
	common->Printf( "Vulkan static shadow volumes: enabled=%d vertexHitBytes=%llu indexHitBytes=%llu\n",
		r_vkStaticShadowVolumes.GetBool() ? 1 : 0, static_cast<unsigned long long>( vkStaticGeo.volumeVertexHitBytes ),
		static_cast<unsigned long long>( vkStaticGeo.volumeIndexHitBytes ) );
	common->Printf( "Vulkan static surface indexes: enabled=%d hitBytes=%llu\n",
		r_vkStaticSurfaceIndexes.GetBool() ? 1 : 0, static_cast<unsigned long long>( vkStaticGeo.surfaceIndexHitBytes ) );
	common->Printf( "Vulkan static interaction indexes: enabled=%d hitBytes=%llu\n",
		r_vkStaticInteractionIndexes.GetBool() ? 1 : 0, static_cast<unsigned long long>( vkStaticGeo.interactionIndexHitBytes ) );
	if ( reset ) {
		vkStaticGeo.hits = vkStaticGeo.hitBytes = vkStaticGeo.promotions = vkStaticGeo.promotedBytes = 0;
		vkStaticGeo.recycled = vkStaticGeo.evictions = vkStaticGeo.declined = vkStaticGeo.mismatches = 0;
		vkStaticGeo.volumeVertexHitBytes = vkStaticGeo.volumeIndexHitBytes = 0;
		vkStaticGeo.surfaceIndexHitBytes = 0;
		vkStaticGeo.interactionIndexHitBytes = 0;
	}
}

static int VK_Exec_UniformSliceAlignment( const int sliceBytes ) {
	VkDeviceSize alignment =
			vkCtx.deviceProperties.limits.minUniformBufferOffsetAlignment;
	if ( alignment < (VkDeviceSize)sliceBytes ) {
		alignment = (VkDeviceSize)sliceBytes;
	}
	if ( alignment == 0 || alignment > (VkDeviceSize)INT_MAX ) {
		return 0;
	}
	const int intAlignment = (int)alignment;
	return ( intAlignment & ( intAlignment - 1 ) ) == 0
			? intAlignment : 0;
}

/*
====================
Pipelines
====================
*/
static VkBlendFactor VK_BlendFactorFromGLSSrc( int bits ) {
	switch ( bits & GLS_SRCBLEND_BITS ) {
		case GLS_SRCBLEND_ZERO:					return VK_BLEND_FACTOR_ZERO;
		case GLS_SRCBLEND_DST_COLOR:			return VK_BLEND_FACTOR_DST_COLOR;
		case GLS_SRCBLEND_ONE_MINUS_DST_COLOR:	return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
		case GLS_SRCBLEND_SRC_ALPHA:			return VK_BLEND_FACTOR_SRC_ALPHA;
		case GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA:	return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		case GLS_SRCBLEND_DST_ALPHA:			return VK_BLEND_FACTOR_DST_ALPHA;
		case GLS_SRCBLEND_ONE_MINUS_DST_ALPHA:	return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		case GLS_SRCBLEND_ALPHA_SATURATE:		return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
		case GLS_SRCBLEND_SRC_COLOR:			return VK_BLEND_FACTOR_SRC_COLOR;
		case GLS_SRCBLEND_ONE_MINUS_SRC_COLOR:	return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
		default:								return VK_BLEND_FACTOR_ONE;
	}
}

static VkBlendFactor VK_BlendFactorFromGLSDst( int bits ) {
	switch ( bits & GLS_DSTBLEND_BITS ) {
		case GLS_DSTBLEND_ONE:					return VK_BLEND_FACTOR_ONE;
		case GLS_DSTBLEND_SRC_COLOR:			return VK_BLEND_FACTOR_SRC_COLOR;
		case GLS_DSTBLEND_ONE_MINUS_SRC_COLOR:	return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
		case GLS_DSTBLEND_SRC_ALPHA:			return VK_BLEND_FACTOR_SRC_ALPHA;
		case GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA:	return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		case GLS_DSTBLEND_DST_ALPHA:			return VK_BLEND_FACTOR_DST_ALPHA;
		case GLS_DSTBLEND_ONE_MINUS_DST_ALPHA:	return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		default:								return VK_BLEND_FACTOR_ZERO;
	}
}

// shared graphics-pipeline assembly for the GUI, cube-texgen, interaction,
// shadow-caster, and stencil-shadow variants: everything except the shader
// modules, vertex input, and pipeline layout is identical (dynamic
// depth/cull/bias/stencil state, blend from the GLS bits, dynamic rendering
// against the swapchain + depth formats). depthOnly pipelines target the
// shadow atlas: zero color attachments and the separately probed sampled
// shadow-depth format. colorWriteOff keeps the swapchain color
// attachment but masks every channel (GLS_COLORMASK|GLS_ALPHAMASK for the
// stencil shadow volumes) — the write mask is not dynamic without EDS3, so
// it is a pipeline-level variant
static VkPipeline VK_Exec_CreatePipeline( VkShaderModule vertModule, VkShaderModule fragModule,
		const VkPipelineVertexInputStateCreateInfo *vertexInput, int blendBits, VkPipelineLayout layout,
		bool depthOnly, bool colorWriteOff, const vkPipelineTarget_t &target,
		bool enableDepthClamp = false,
		VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
		bool alphaToCoverage = false,
		VkPolygonMode polygonMode = VK_POLYGON_MODE_FILL,
		VkPipelineCache overrideCache = VK_NULL_HANDLE ) {
	const uint32_t colorCount = depthOnly ? 0 : target.colorCount;
	VkPipelineShaderStageCreateInfo stages[ 2 ];
	memset( stages, 0, sizeof( stages ) );
	stages[ 0 ].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[ 0 ].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[ 0 ].module = vertModule;
	stages[ 0 ].pName = "main";
	stages[ 1 ].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[ 1 ].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[ 1 ].module = fragModule;
	stages[ 1 ].pName = "main";
	const VkBool32 lowerOrigin = target.lowerOrigin ? VK_TRUE : VK_FALSE;
	const VkSpecializationMapEntry originEntry = { 15, 0, sizeof( lowerOrigin ) };
	const VkSpecializationInfo originInfo = { 1, &originEntry, sizeof( lowerOrigin ), &lowerOrigin };
	stages[ 1 ].pSpecializationInfo = &originInfo;

	VkPipelineInputAssemblyStateCreateInfo inputAssembly;
	memset( &inputAssembly, 0, sizeof( inputAssembly ) );
	inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	inputAssembly.topology = topology;

	VkPipelineViewportStateCreateInfo viewportState;
	memset( &viewportState, 0, sizeof( viewportState ) );
	viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewportState.viewportCount = 1;
	viewportState.scissorCount = 1;
	VkPipelineViewportDepthClipControlCreateInfoEXT depthClipControl;
	memset( &depthClipControl, 0, sizeof( depthClipControl ) );
	depthClipControl.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT;
	depthClipControl.negativeOneToOne = VK_TRUE;
	if ( vkCtx.depthClipNegativeOneToOne ) {
		viewportState.pNext = &depthClipControl;
	}

	VkPipelineRasterizationStateCreateInfo raster;
	memset( &raster, 0, sizeof( raster ) );
	raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	raster.polygonMode = polygonMode;
	raster.cullMode = VK_CULL_MODE_NONE;	// 2D
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.0f;
	raster.depthClampEnable = enableDepthClamp ? VK_TRUE : VK_FALSE;

	VkPipelineMultisampleStateCreateInfo multisample;
	memset( &multisample, 0, sizeof( multisample ) );
	multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisample.rasterizationSamples = target.samples;
	VkPipelineSampleLocationsStateCreateInfoEXT locations = {};
	if ( VK_Device_SampleLocations( target.samples, locations.sampleLocationsInfo ) ) {
		locations.sType = VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT;
		locations.sampleLocationsEnable = VK_TRUE;
		multisample.pNext = &locations;
	}
	// GL_SAMPLE_ALPHA_TO_COVERAGE only has an effect on a multisampled target
	multisample.alphaToCoverageEnable = alphaToCoverage && target.samples != VK_SAMPLE_COUNT_1_BIT
		? VK_TRUE : VK_FALSE;

	VkPipelineColorBlendAttachmentState blendAttachment;
	memset( &blendAttachment, 0, sizeof( blendAttachment ) );
	if ( !colorWriteOff ) {
		if ( !( blendBits & GLS_REDMASK ) ) {
			blendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_R_BIT;
		}
		if ( !( blendBits & GLS_GREENMASK ) ) {
			blendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_G_BIT;
		}
		if ( !( blendBits & GLS_BLUEMASK ) ) {
			blendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_B_BIT;
		}
		if ( !( blendBits & GLS_ALPHAMASK ) ) {
			blendAttachment.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
		}
	}
	const VkBlendFactor srcFactor = VK_BlendFactorFromGLSSrc( blendBits );
	const VkBlendFactor dstFactor = VK_BlendFactorFromGLSDst( blendBits );
	if ( !( srcFactor == VK_BLEND_FACTOR_ONE && dstFactor == VK_BLEND_FACTOR_ZERO ) ) {
		blendAttachment.blendEnable = VK_TRUE;
		blendAttachment.srcColorBlendFactor = srcFactor;
		blendAttachment.dstColorBlendFactor = dstFactor;
		blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
		blendAttachment.srcAlphaBlendFactor = (blendBits & GLS_ALPHA_COVERAGE) ? VK_BLEND_FACTOR_ONE : srcFactor;
		blendAttachment.dstAlphaBlendFactor = (blendBits & GLS_ALPHA_COVERAGE) ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : dstFactor;
		blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
		if ( target.premultipliedAlpha && !( blendBits & GLS_ALPHA_COVERAGE ) ) {
			// "over" accumulates the layer's coverage; additive glows and
			// modulation light or tint the world behind it instead of covering it
			const bool over = dstFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
				&& ( srcFactor == VK_BLEND_FACTOR_SRC_ALPHA || srcFactor == VK_BLEND_FACTOR_ONE );
			blendAttachment.srcAlphaBlendFactor = over ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ZERO;
			blendAttachment.dstAlphaBlendFactor = over ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
		}
	}

	VkPipelineColorBlendStateCreateInfo blendState;
	memset( &blendState, 0, sizeof( blendState ) );
	blendState.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	// Every draw buffer shares the public blend/mask state, as in OpenGL.
	// Identical entries also avoid requiring the optional independentBlend feature.
	VkPipelineColorBlendAttachmentState blendAttachments[ VK_MAX_COLOR_ATTACHMENTS ];
	for ( uint32_t i = 0; i < colorCount; i++ ) {
		blendAttachments[ i ] = blendAttachment;
	}
	blendState.attachmentCount = colorCount;
	blendState.pAttachments = colorCount != 0 ? blendAttachments : NULL;

	// depth/cull/bias are core-1.3 dynamic state, so one pipeline per blend
	// combination serves 2D (depth off) and the world passes (per-stage
	// depth func/write, per-material cull, polygon-offset). All five
	// stencil states are dynamic on EVERY pipeline (Phase G1): test enable
	// and op are core-1.3 promotions from extended_dynamic_state — the same
	// mandatory family as CULL_MODE/FRONT_FACE above — and the masks +
	// reference are core 1.0; the interaction pipelines can then toggle
	// per-light stencil without pipeline-cache growth. The frame baseline
	// (VK_Exec_BeginMainRendering) latches all five before any draw.
	VkDynamicState dynamicStates[ 18 ] = {
		VK_DYNAMIC_STATE_VIEWPORT,
		VK_DYNAMIC_STATE_SCISSOR,
		VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
		VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
		VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
		VK_DYNAMIC_STATE_CULL_MODE,
		VK_DYNAMIC_STATE_FRONT_FACE,
		VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE,
		VK_DYNAMIC_STATE_DEPTH_BIAS,
		VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,
		VK_DYNAMIC_STATE_STENCIL_OP,
		VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
		VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
		VK_DYNAMIC_STATE_STENCIL_REFERENCE,
	};
	uint32_t dynamicStateCount = 14;
	if ( vkCtx.depthBoundsSupported ) {
		dynamicStates[ dynamicStateCount++ ] = VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE;
		dynamicStates[ dynamicStateCount++ ] = VK_DYNAMIC_STATE_DEPTH_BOUNDS;
	}
	// only the debug tools draw lines, and they set the width per batch
	// (glLineWidth); every other pipeline keeps the static 1.0
	if ( topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST ) {
		dynamicStates[ dynamicStateCount++ ] = VK_DYNAMIC_STATE_LINE_WIDTH;
	}
	VkPipelineDynamicStateCreateInfo dynamicState;
	memset( &dynamicState, 0, sizeof( dynamicState ) );
	dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamicState.dynamicStateCount = dynamicStateCount;
	dynamicState.pDynamicStates = dynamicStates;

	VkPipelineDepthStencilStateCreateInfo depthStencil;
	memset( &depthStencil, 0, sizeof( depthStencil ) );
	depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	// depth test/write/compare and the whole stencil block are dynamic

	VkPipelineRenderingCreateInfo rendering;
	memset( &rendering, 0, sizeof( rendering ) );
	rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
	rendering.colorAttachmentCount = colorCount;
	rendering.pColorAttachmentFormats = colorCount != 0 ? target.colorFormats : NULL;
	rendering.depthAttachmentFormat = target.depthFormat;
	rendering.stencilAttachmentFormat = target.stencilFormat;

	VkGraphicsPipelineCreateInfo gpci;
	memset( &gpci, 0, sizeof( gpci ) );
	gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	gpci.pNext = &rendering;
	gpci.stageCount = 2;
	gpci.pStages = stages;
	gpci.pVertexInputState = vertexInput;
	gpci.pInputAssemblyState = &inputAssembly;
	gpci.pViewportState = &viewportState;
	gpci.pRasterizationState = &raster;
	gpci.pMultisampleState = &multisample;
	gpci.pDepthStencilState = &depthStencil;
	gpci.pColorBlendState = &blendState;
	gpci.pDynamicState = &dynamicState;
	gpci.layout = layout;

	VkPipeline pipeline = VK_NULL_HANDLE;
	const VkPipelineCache cacheHandle = overrideCache != VK_NULL_HANDLE ? overrideCache : vkCtx.pipelineCache;
	const std::chrono::steady_clock::time_point createStart = std::chrono::steady_clock::now();
	const VkResult createResult = vkCreateGraphicsPipelines( vkCtx.device, cacheHandle,
			1, &gpci, NULL, &pipeline );
	if ( overrideCache == VK_NULL_HANDLE ) {
		VK_Device_RecordPipelineCreation( static_cast<uint64>(
				std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - createStart ).count() ) );
	}
	if ( createResult != VK_SUCCESS ) {
		if ( overrideCache == VK_NULL_HANDLE ) {
			common->Warning( "Vulkan: pipeline creation failed (blend 0x%x)", blendBits );
		}
		return VK_NULL_HANDLE;
	}
	return pipeline;
}

// RB_UseAlphaToCoverage: perforated materials on a multisampled target. The
// swapchain is never multisampled, so like OpenGL this only applies inside a
// multisampled render texture (the game's forward target).
static bool VK_Exec_UseAlphaToCoverage( const idMaterial *shader ) {
	return r_msaaAlphaToCoverage.GetBool() && shader != NULL
		&& shader->Coverage() == MC_PERFORATED
		&& VK_Exec_CurrentPipelineTarget().samples != VK_SAMPLE_COUNT_1_BIT;
}

static VkPipeline VK_GuiExecutor_GetPipeline( int stateBits, bool separateColor = false ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	const bool alphaToCoverage = vkExec.alphaToCoverageSurface
			&& target.samples != VK_SAMPLE_COUNT_1_BIT;

	if ( vkExec.lastPipelineMRU >= 0 && vkExec.lastPipelineMRU < vkExec.numPipelines ) {
		const vkGuiPipeline_t &mru = vkExec.pipelines[ vkExec.lastPipelineMRU ];
		if ( mru.stateBits == pipelineBits && mru.separateColor == separateColor
				&& mru.alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( mru.target, target ) ) {
			return mru.pipeline;
		}
	}

	for ( int i = 0; i < vkExec.numPipelines; i++ ) {
		if ( vkExec.pipelines[ i ].stateBits == pipelineBits
				&& vkExec.pipelines[ i ].separateColor == separateColor
				&& vkExec.pipelines[ i ].alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( vkExec.pipelines[ i ].target, target ) ) {
			vkExec.lastPipelineMRU = i;
			return vkExec.pipelines[ i ].pipeline;
		}
	}
	if ( vkExec.numPipelines >= VK_MAX_GUI_PIPELINES ) {
		VK_Exec_PipelineSetFull( "stage" );
		static int warnedFrame = -1;
		if ( warnedFrame != backEnd.frameCount ) {
			warnedFrame = backEnd.frameCount;
			common->Warning( "Vulkan: GUI pipeline cache exhausted" );
		}
		return VK_NULL_HANDLE;
	}

	// idDrawVert: xyz@0, color ubyte4@12, st@56 (64-byte stride)
	VkVertexInputBindingDescription bindings[ 2 ];
	memset( bindings, 0, sizeof( bindings ) );
	bindings[ 0 ].binding = 0;
	bindings[ 0 ].stride = sizeof( idDrawVert );
	bindings[ 0 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[ 1 ].binding = 1;
	bindings[ 1 ].stride = 4;
	bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[ 3 ];
	memset( attrs, 0, sizeof( attrs ) );
	attrs[ 0 ].location = 0;
	attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ 0 ].offset = 0;
	attrs[ 1 ].location = 1;
	attrs[ 1 ].binding = separateColor ? 1 : 0;
	attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM;
	attrs[ 1 ].offset = separateColor ? 0 : 12;
	attrs[ 2 ].location = 2;
	attrs[ 2 ].format = VK_FORMAT_R32G32_SFLOAT;
	attrs[ 2 ].offset = 56;

	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = separateColor ? 2 : 1;
	vertexInput.pVertexBindingDescriptions = bindings;
	vertexInput.vertexAttributeDescriptionCount = 3;
	vertexInput.pVertexAttributeDescriptions = attrs;

	const VkShaderModule fragment = target.hdrAccumulation ? VK_HDRScene_Shader( VK_HDR_GUI ) : vkExec.fragModule;
	if ( fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	VkPipeline pipeline = VK_Exec_CreatePipeline( vkExec.vertModule, fragment,
			&vertexInput, pipelineBits, vkExec.pipelineLayout, false, false, target,
			false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, alphaToCoverage );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( alphaToCoverage ) {
		static bool loggedFirstAlphaToCoverage = false;
		if ( !loggedFirstAlphaToCoverage ) {
			loggedFirstAlphaToCoverage = true;
			common->Printf( "Vulkan: first alpha-to-coverage pipeline (%d-sample target)\n",
					(int)target.samples );
		}
	}
	vkExec.pipelines[ vkExec.numPipelines ].stateBits = pipelineBits;
	vkExec.pipelines[ vkExec.numPipelines ].separateColor = separateColor;
	vkExec.pipelines[ vkExec.numPipelines ].alphaToCoverage = alphaToCoverage;
	vkExec.pipelines[ vkExec.numPipelines ].target = target;
	vkExec.pipelines[ vkExec.numPipelines ].pipeline = pipeline;
	vkExec.numPipelines++;
	vkExec.lastPipelineMRU = vkExec.numPipelines - 1;
	return pipeline;
}

/*
====================
VK_GuiExecutor_GetPipelineStrict

The legacy material walker historically tolerates GUI-pipeline allocation or
cache exhaustion by returning the first cached pipeline.  Whole-view shared
ownership cannot: accepting a different blend/write-mask pipeline would make
the backend claim a view whose framebuffer result is known to be wrong.  Ask
the normal cache to populate the exact key, then prove that the returned
object is backed by that key before exposing it to the transactional path.
====================
*/
static VkPipeline VK_GuiExecutor_GetPipelineStrict( int stateBits ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	// VK_GuiExecutor_GetPipeline keys on alpha to coverage as well. Two entries
	// can share every other field (a perforated surface's depth fill beside a
	// solid one's), and taking whichever comes first could draw a sealed pass
	// with coverage from alpha.
	const bool alphaToCoverage = vkExec.alphaToCoverageSurface
			&& target.samples != VK_SAMPLE_COUNT_1_BIT;
	for ( int i = 0; i < vkExec.numPipelines; ++i ) {
		const vkGuiPipeline_t &entry = vkExec.pipelines[ i ];
		if ( entry.stateBits == pipelineBits && !entry.separateColor
				&& entry.alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.numPipelines >= VK_MAX_GUI_PIPELINES ) {
		return VK_NULL_HANDLE;
	}

	const VkPipeline candidate = VK_GuiExecutor_GetPipeline( stateBits, false );
	if ( candidate == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	for ( int i = 0; i < vkExec.numPipelines; ++i ) {
		const vkGuiPipeline_t &entry = vkExec.pipelines[ i ];
		if ( entry.pipeline == candidate && entry.stateBits == pipelineBits
				&& !entry.separateColor
				&& entry.alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return candidate;
		}
	}
	return VK_NULL_HANDLE;
}

static VkPipeline VK_GuiExecutor_GetScreenPipeline( int stateBits,
		bool separateColor = false ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();

	for ( int i = 0; i < vkExec.numScreenPipelines; i++ ) {
		if ( vkExec.screenPipelines[ i ].stateBits == pipelineBits
				&& vkExec.screenPipelines[ i ].separateColor == separateColor
				&& VK_Exec_PipelineTargetsMatch( vkExec.screenPipelines[ i ].target, target ) ) {
			return vkExec.screenPipelines[ i ].pipeline;
		}
	}
	if ( vkExec.screenVertModule == VK_NULL_HANDLE
			|| vkExec.screenFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( vkExec.numScreenPipelines >= VK_MAX_SCREEN_PIPELINES ) {
		VK_Exec_PipelineSetFull( "screen" );
		common->Warning( "Vulkan: screen pipeline cache exhausted" );
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription bindings[ 2 ];
	memset( bindings, 0, sizeof( bindings ) );
	bindings[ 0 ].binding = 0;
	bindings[ 0 ].stride = sizeof( idDrawVert );
	bindings[ 0 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[ 1 ].binding = 1;
	bindings[ 1 ].stride = 4;
	bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[ 2 ];
	memset( attrs, 0, sizeof( attrs ) );
	attrs[ 0 ].location = 0;
	attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
	attrs[ 1 ].location = 1;
	attrs[ 1 ].binding = separateColor ? 1 : 0;
	attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM;
	attrs[ 1 ].offset = separateColor ? 0 : (uint32_t)offsetof( idDrawVert, color );

	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = separateColor ? 2 : 1;
	vertexInput.pVertexBindingDescriptions = bindings;
	vertexInput.vertexAttributeDescriptionCount = 2;
	vertexInput.pVertexAttributeDescriptions = attrs;

	VkPipeline pipeline = VK_Exec_CreatePipeline( vkExec.screenVertModule,
			vkExec.screenFragModule, &vertexInput, pipelineBits,
			vkExec.pipelineLayout, false, false, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkGuiPipeline_t &entry = vkExec.screenPipelines[ vkExec.numScreenPipelines++ ];
	entry.stateBits = pipelineBits;
	entry.separateColor = separateColor;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

static VkPipeline VK_TemporalPresentation_GetResolvePipeline( void ) {
	const int pipelineBits = GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO;
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	for ( int i = 0; i < vkExec.numTemporalResolvePipelines; ++i ) {
		const vkGuiPipeline_t &entry = vkExec.temporalResolvePipelines[i];
		if ( VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.temporalResolveVertModule == VK_NULL_HANDLE
			|| vkExec.temporalResolveFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( vkExec.numTemporalResolvePipelines >= VK_MAX_TEMPORAL_RESOLVE_PIPELINES ) {
		VK_Exec_PipelineSetFull( "temporal resolve" );
		return VK_NULL_HANDLE;
	}

	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	const VkPipeline pipeline = VK_Exec_CreatePipeline(
		vkExec.temporalResolveVertModule, vkExec.temporalResolveFragModule,
		&vertexInput, pipelineBits, vkExec.interactionPipelineLayout,
		false, false, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkGuiPipeline_t &entry = vkExec.temporalResolvePipelines[
		vkExec.numTemporalResolvePipelines++ ];
	entry.stateBits = pipelineBits;
	entry.separateColor = false;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

// The scaled-scene presentation for r_resolutionScaleMode 2 and 3 shares the
// resolve pass's full-screen vertex stage and layout (scene_scale.frag).
static VkPipeline VK_TemporalPresentation_GetScalePipeline( void ) {
	const int pipelineBits = GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO;
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	for ( int i = 0; i < vkExec.numSceneScalePipelines; ++i ) {
		const vkGuiPipeline_t &entry = vkExec.sceneScalePipelines[i];
		if ( VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.temporalResolveVertModule == VK_NULL_HANDLE
			|| vkExec.sceneScaleFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( vkExec.numSceneScalePipelines >= VK_MAX_TEMPORAL_RESOLVE_PIPELINES ) {
		VK_Exec_PipelineSetFull( "scene scale" );
		return VK_NULL_HANDLE;
	}
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	const VkPipeline pipeline = VK_Exec_CreatePipeline(
		vkExec.temporalResolveVertModule, vkExec.sceneScaleFragModule,
		&vertexInput, pipelineBits, vkExec.interactionPipelineLayout,
		false, false, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkGuiPipeline_t &entry = vkExec.sceneScalePipelines[ vkExec.numSceneScalePipelines++ ];
	entry.stateBits = pipelineBits;
	entry.separateColor = false;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

// cube-texgen pipelines (TG_SKYBOX_CUBE / TG_WOBBLESKY_CUBE / TG_DIFFUSE_CUBE):
// position from the idDrawVert stream plus a vec3 direction attribute — the
// front-end texgen's tightly packed stream on binding 1 for the skies, or
// the idDrawVert normal straight off binding 0 for diffuse cube maps
static VkPipeline VK_GuiExecutor_GetCubePipeline( int stateBits, bool dirFromNormal ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();

	for ( int i = 0; i < vkExec.numCubePipelines; i++ ) {
		if ( vkExec.cubePipelines[ i ].stateBits == pipelineBits
				&& vkExec.cubePipelines[ i ].dirFromNormal == dirFromNormal
				&& VK_Exec_PipelineTargetsMatch( vkExec.cubePipelines[ i ].target, target ) ) {
			return vkExec.cubePipelines[ i ].pipeline;
		}
	}
	if ( vkExec.numCubePipelines >= VK_MAX_CUBE_PIPELINES ) {
		VK_Exec_PipelineSetFull( "cube" );
		common->Warning( "Vulkan: cube pipeline cache exhausted" );
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription bindings[ 2 ];
	memset( bindings, 0, sizeof( bindings ) );
	bindings[ 0 ].binding = 0;
	bindings[ 0 ].stride = sizeof( idDrawVert );
	bindings[ 0 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[ 1 ].binding = 1;
	bindings[ 1 ].stride = sizeof( idVec3 );
	bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[ 2 ];
	memset( attrs, 0, sizeof( attrs ) );
	attrs[ 0 ].location = 0;
	attrs[ 0 ].binding = 0;
	attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ 0 ].offset = 0;
	attrs[ 1 ].location = 1;
	attrs[ 1 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	if ( dirFromNormal ) {
		attrs[ 1 ].binding = 0;
		attrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, normal );
	} else {
		attrs[ 1 ].binding = 1;
		attrs[ 1 ].offset = 0;
	}

	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = dirFromNormal ? 1 : 2;
	vertexInput.pVertexBindingDescriptions = bindings;
	vertexInput.vertexAttributeDescriptionCount = 2;
	vertexInput.pVertexAttributeDescriptions = attrs;

	VkPipeline pipeline = VK_Exec_CreatePipeline( vkExec.skyVertModule, vkExec.skyFragModule,
			&vertexInput, pipelineBits, vkExec.pipelineLayout, false, false, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkExec.cubePipelines[ vkExec.numCubePipelines ].stateBits = pipelineBits;
	vkExec.cubePipelines[ vkExec.numCubePipelines ].dirFromNormal = dirFromNormal;
	vkExec.cubePipelines[ vkExec.numCubePipelines ].target = target;
	vkExec.cubePipelines[ vkExec.numCubePipelines ].pipeline = pipeline;
	vkExec.numCubePipelines++;
	return pipeline;
}

static void VK_Exec_InteractionVertexInput( VkVertexInputBindingDescription &binding,
		VkVertexInputAttributeDescription attrs[ 6 ],
		VkPipelineVertexInputStateCreateInfo &vertexInput );

// TG_REFLECT_CUBE follows Quake 4's environment.vfp or, when the material
// owns a bump stage, bumpyEnvironment.vfp with a second sampler and the
// model-space transform block.
static VkPipeline VK_GuiExecutor_GetEnvironmentPipeline( int stateBits, bool bumpy ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();

	for ( int i = 0; i < vkExec.numEnvPipelines; i++ ) {
		if ( vkExec.envPipelines[ i ].stateBits == pipelineBits
				&& vkExec.envPipelines[ i ].separateColor == bumpy
				&& VK_Exec_PipelineTargetsMatch( vkExec.envPipelines[ i ].target, target ) ) {
			return vkExec.envPipelines[ i ].pipeline;
		}
	}
	const VkShaderModule vertModule = bumpy ? vkExec.bumpyEnvVertModule : vkExec.envVertModule;
	const VkShaderModule fragModule = bumpy ? vkExec.bumpyEnvFragModule : vkExec.envFragModule;
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( vkExec.numEnvPipelines >= VK_MAX_ENV_PIPELINES ) {
		VK_Exec_PipelineSetFull( "environment" );
		common->Warning( "Vulkan: environment pipeline cache exhausted" );
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	if ( bumpy ) {
		VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
	} else {
		memset( &binding, 0, sizeof( binding ) );
		binding.stride = sizeof( idDrawVert );
		binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		memset( attrs, 0, sizeof( attrs ) );
		attrs[ 0 ].location = 0;
		attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
		attrs[ 1 ].location = 1;
		attrs[ 1 ].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, normal );
		attrs[ 2 ].location = 2;
		attrs[ 2 ].format = VK_FORMAT_R8G8B8A8_UNORM;
		attrs[ 2 ].offset = (uint32_t)offsetof( idDrawVert, color );
		memset( &vertexInput, 0, sizeof( vertexInput ) );
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = 1;
		vertexInput.pVertexBindingDescriptions = &binding;
		vertexInput.vertexAttributeDescriptionCount = 3;
		vertexInput.pVertexAttributeDescriptions = attrs;
	}

	const VkPipelineLayout layout = bumpy
			? vkExec.interactionPipelineLayout : vkExec.pipelineLayout;
	VkPipeline pipeline = VK_Exec_CreatePipeline( vertModule, fragModule,
			&vertexInput, pipelineBits, layout, false, false, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkExec.envPipelines[ vkExec.numEnvPipelines ].stateBits = pipelineBits;
	vkExec.envPipelines[ vkExec.numEnvPipelines ].separateColor = bumpy;
	vkExec.envPipelines[ vkExec.numEnvPipelines ].target = target;
	vkExec.envPipelines[ vkExec.numEnvPipelines ].pipeline = pipeline;
	vkExec.numEnvPipelines++;
	return pipeline;
}

// full idDrawVert vertex input shared by the interaction pipelines:
// xyz@0, color ubyte4@12, normal@16, tangent0@32, tangent1@44, st@56
// (64-byte stride, one binding)
static bool VK_Exec_TranslateInteractionVertexAttribute(
		const rendererVertexAttributeDesc_t &source, std::uint32_t &location,
		VkFormat &format ) {
	switch ( source.semantic ) {
	case RENDERER_VERTEX_SEMANTIC_POSITION:
		location = 0;
		break;
	case RENDERER_VERTEX_SEMANTIC_COLOR0:
		location = 1;
		break;
	case RENDERER_VERTEX_SEMANTIC_NORMAL:
		location = 2;
		break;
	case RENDERER_VERTEX_SEMANTIC_TANGENT0:
		location = 3;
		break;
	case RENDERER_VERTEX_SEMANTIC_TANGENT1:
		location = 4;
		break;
	case RENDERER_VERTEX_SEMANTIC_TEXCOORD0:
		location = 5;
		break;
	default:
		return false;
	}
	switch ( source.format ) {
	case RENDERER_VERTEX_FORMAT_FLOAT32X2:
		format = VK_FORMAT_R32G32_SFLOAT;
		return true;
	case RENDERER_VERTEX_FORMAT_FLOAT32X3:
		format = VK_FORMAT_R32G32B32_SFLOAT;
		return true;
	case RENDERER_VERTEX_FORMAT_FLOAT32X4:
		format = VK_FORMAT_R32G32B32A32_SFLOAT;
		return true;
	case RENDERER_VERTEX_FORMAT_UNORM8X4:
		format = VK_FORMAT_R8G8B8A8_UNORM;
		return true;
	case RENDERER_VERTEX_FORMAT_UINT32X4:
		format = VK_FORMAT_R32G32B32A32_UINT;
		return true;
	default:
		return false;
	}
}

static void VK_Exec_InteractionVertexInput( VkVertexInputBindingDescription &binding,
		VkVertexInputAttributeDescription attrs[ 6 ], VkPipelineVertexInputStateCreateInfo &vertexInput ) {
	memset( &binding, 0, sizeof( binding ) );
	memset( attrs, 0, 6 * sizeof( attrs[ 0 ] ) );
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

	const rendererVertexLayoutDesc_t &layout = RendererContracts_LegacyDrawVertLayout();
	if ( !RendererContracts_ValidateVertexLayout( layout )
			|| layout.bindingCount != 1 || layout.attributeCount != 6 ) {
		common->Warning( "Vulkan: shared idDrawVert layout contract is invalid" );
		return;
	}
	binding.binding = layout.bindings[ 0 ].binding;
	binding.stride = layout.bindings[ 0 ].stride;
	binding.inputRate = layout.bindings[ 0 ].inputRate == RENDERER_VERTEX_RATE_PER_INSTANCE
		? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
	for ( std::uint32_t i = 0; i < layout.attributeCount; ++i ) {
		const rendererVertexAttributeDesc_t &source = layout.attributes[ i ];
		std::uint32_t location = 0;
		VkFormat format = VK_FORMAT_UNDEFINED;
		if ( !VK_Exec_TranslateInteractionVertexAttribute( source, location, format ) ) {
			common->Warning( "Vulkan: shared idDrawVert attribute cannot be translated" );
			return;
		}
		attrs[ i ].location = location;
		attrs[ i ].binding = source.binding;
		attrs[ i ].format = format;
		attrs[ i ].offset = source.offset;
	}
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = layout.attributeCount;
	vertexInput.pVertexAttributeDescriptions = attrs;
}

static VkPipeline VK_Exec_FindSpecialPipeline( vkSpecialPipelineKind_t kind,
		const vkPipelineTarget_t &target ) {
	for ( int i = 0; i < vkExec.numSpecialPipelines; i++ ) {
		if ( vkExec.specialPipelines[ i ].kind == kind
				&& VK_Exec_PipelineTargetsMatch( vkExec.specialPipelines[ i ].target, target ) ) {
			return vkExec.specialPipelines[ i ].pipeline;
		}
	}
	return VK_NULL_HANDLE;
}

/*
====================
VK_Exec_SpecialPipelineSetFull

The special set holds the interaction, shadow, fog and volumetric pipelines,
one per kind and render target. It used to stay full for the rest of the
session: every light was dropped, and each getter still built a pipeline for
every draw, only to destroy it. A getter that misses now asks here first: a
full set requests the retirement the other sets take (VK_Exec_PipelineSetFull)
and the getter returns without building anything.
====================
*/
static idCVar r_vkPipelineSetTestLimit( "r_vkPipelineSetTestLimit", "0", CVAR_RENDERER | CVAR_INTEGER,
	"testing: treat the special and post pipeline sets as full at this many pipelines (0 = their real size), to exercise the recovery of a full set", 0, 4096 );

static int VK_Exec_PipelineSetCapacity( int capacity ) {
	const int limit = r_vkPipelineSetTestLimit.GetInteger();
	return limit > 0 && limit < capacity ? limit : capacity;
}

static bool VK_Exec_SpecialPipelineSetFull( void ) {
	if ( vkExec.numSpecialPipelines < VK_Exec_PipelineSetCapacity( VK_MAX_SPECIAL_PIPELINES ) ) {
		return false;
	}
	VK_Exec_PipelineSetFull( "special" );
	static int warnedFrame = -1;
	if ( warnedFrame != backEnd.frameCount ) {
		warnedFrame = backEnd.frameCount;
		common->Warning( "Vulkan: specialized pipeline cache exhausted" );
	}
	return true;
}

static VkPipeline VK_Exec_StoreSpecialPipeline( vkSpecialPipelineKind_t kind,
		const vkPipelineTarget_t &target, VkPipeline pipeline ) {
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( VK_Exec_SpecialPipelineSetFull() ) {
		vkDestroyPipeline( vkCtx.device, pipeline, NULL );
		return VK_NULL_HANDLE;
	}
	vkSpecialPipeline_t &entry = vkExec.specialPipelines[ vkExec.numSpecialPipelines++ ];
	entry.kind = kind;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

// interaction pipeline (Phase F1): full idDrawVert vertex input, fixed
// ONE/ONE additive blend (the only state the GL interaction batch ever
// uses), depth func/write and cull through the shared dynamic state.
// Lazily built and dropped with the other pipelines on format changes.
VkPipeline VK_Exec_InteractionPipeline( void ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_INTERACTION, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.interactionVertModule == VK_NULL_HANDLE || vkExec.interactionFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );

	const VkShaderModule fragment = target.hdrAccumulation ? VK_HDRScene_Shader( VK_HDR_INTERACTION ) : vkExec.interactionFragModule;
	if ( fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_INTERACTION, target,
			VK_Exec_CreatePipeline( vkExec.interactionVertModule, fragment,
				&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				vkExec.interactionPipelineLayout, false, false, target ) );
}

VkPipeline VK_Exec_ProbeEnvironmentPipeline( bool transparent ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	const vkSpecialPipelineKind_t kind = transparent ? VK_SPECIAL_PROBE_ENVIRONMENT_TRANSPARENT : VK_SPECIAL_PROBE_ENVIRONMENT;
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) { return cached; }
	if ( vkExec.probeEnvironmentFragModule == VK_NULL_HANDLE || vkExec.probeEnvironmentPipelineLayout == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[6];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
	const VkShaderModule fragment = target.hdrAccumulation ? VK_HDRScene_Shader( VK_HDR_PROBE_ENVIRONMENT ) : vkExec.probeEnvironmentFragModule;
	if ( fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	return VK_Exec_StoreSpecialPipeline( kind, target,
		VK_Exec_CreatePipeline( vkExec.interactionVertModule, fragment, &vertexInput,
			( transparent ? GLS_SRCBLEND_SRC_ALPHA : GLS_SRCBLEND_ONE ) | GLS_DSTBLEND_ONE,
			vkExec.probeEnvironmentPipelineLayout, false, false, target ) );
}

VkPipelineLayout VK_Exec_ProbeEnvironmentPipelineLayout() { return vkExec.probeEnvironmentPipelineLayout; }

// Baked receivers bind three grid images and another ring slice beside the
// optional authored-probe SSBO. Sets are immutable until the frame fence.
static const int VK_BAKED_MAX_SETS = 256;
struct vkBakedDescriptor_t {
	unsigned int handles[3], generations[3];
	VkDescriptorSet probes, set;
};
static VkDescriptorSetLayout vkBakedLayout;
static VkPipelineLayout vkBakedPipelineLayout;
static VkDescriptorPool vkBakedPools[VK_FRAMES_IN_FLIGHT];
static vkBakedDescriptor_t vkBakedDescriptors[VK_FRAMES_IN_FLIGHT][VK_BAKED_MAX_SETS];
static int vkBakedSetCounts[VK_FRAMES_IN_FLIGHT];
static bool vkBakedPoolReady[VK_FRAMES_IN_FLIGHT];

static void VK_Exec_BakedBeginFrame( int slot ) {
	vkBakedSetCounts[slot] = 0;
	vkBakedPoolReady[slot] = vkBakedPools[slot] == VK_NULL_HANDLE
		|| vkResetDescriptorPool( vkCtx.device, vkBakedPools[slot], 0 ) == VK_SUCCESS;
}

VkPipelineLayout VK_Exec_BakedEnvironmentPipelineLayout() { return vkBakedPipelineLayout; }

VkPipeline VK_Exec_BakedEnvironmentPipeline( bool probes ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	if ( vkBakedPipelineLayout == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	const vkSpecialPipelineKind_t kind = probes ? VK_SPECIAL_BAKED_PROBE_ENVIRONMENT : VK_SPECIAL_BAKED_ENVIRONMENT;
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) { return cached; }
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[6];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
	// The laboratory linear scene splits PBR into its own attachment; a
	// production frame composes every draw into the display-referred target.
	const VkShaderModule fragment = target.hdrAccumulation
		? VK_HDRScene_Shader( probes ? VK_HDR_BAKED_PROBE_ENVIRONMENT : VK_HDR_BAKED_ENVIRONMENT )
		: ( probes ? vkExec.bakedProbeEnvironmentFragModule : vkExec.bakedEnvironmentFragModule );
	if ( fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	return VK_Exec_StoreSpecialPipeline( kind, target,
		VK_Exec_CreatePipeline( vkExec.interactionVertModule, fragment, &vertexInput,
			GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, vkBakedPipelineLayout, false, false, target ) );
}

VkDescriptorSet VK_Exec_BakedDescriptor( idImage * const images[3], VkDescriptorSet probes ) {
	const int slot = vkExec.frameSlot;
	if ( !vkExec.frameOpen || slot < 0 || !vkBakedPoolReady[slot] || vkBakedLayout == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	vkBakedDescriptor_t item = {};
	item.probes = probes;
	VkDescriptorImageInfo infos[3] = {};
	for ( int i = 0; i < 3; ++i ) {
		if ( images[i] == NULL || !images[i]->IsLoaded() ) { return VK_NULL_HANDLE; }
		item.handles[i] = images[i]->GetDeviceHandle();
		const vkImageEntry_t *entry = VK_Image_GetEntry( item.handles[i] );
		if ( entry == NULL || entry->view == VK_NULL_HANDLE || entry->sampler == VK_NULL_HANDLE
				|| entry->isCube || entry->samples != VK_SAMPLE_COUNT_1_BIT || !entry->lastUploadSucceeded ) { return VK_NULL_HANDLE; }
		VK_Exec_TransitionImageForSampling( images[i] );
		item.generations[i] = entry->generation;
		infos[i].sampler = entry->sampler;
		infos[i].imageView = entry->view;
		infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	for ( int i = 0; i < vkBakedSetCounts[slot]; ++i ) {
		const vkBakedDescriptor_t &cached = vkBakedDescriptors[slot][i];
		if ( cached.probes == probes && memcmp( cached.handles, item.handles, sizeof( item.handles ) ) == 0
				&& memcmp( cached.generations, item.generations, sizeof( item.generations ) ) == 0 ) { return cached.set; }
	}
	if ( vkBakedSetCounts[slot] >= VK_BAKED_MAX_SETS ) {
		static bool warned = false;
		if ( !warned ) {
			warned = true;
			common->Warning( "Vulkan: more than %d baked-lighting image sets in a frame; the draws past it are skipped", VK_BAKED_MAX_SETS );
		}
		return VK_NULL_HANDLE;
	}
	if ( vkBakedPools[slot] == VK_NULL_HANDLE ) {
		VkDescriptorPoolSize sizes[] = {
			{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_BAKED_MAX_SETS },
			{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_BAKED_MAX_SETS * 3 },
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_BAKED_MAX_SETS }
		};
		VkDescriptorPoolCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		info.maxSets = VK_BAKED_MAX_SETS;
		info.poolSizeCount = 3;
		info.pPoolSizes = sizes;
		if ( vkCreateDescriptorPool( vkCtx.device, &info, NULL, &vkBakedPools[slot] ) != VK_SUCCESS ) { return VK_NULL_HANDLE; }
	}
	VkDescriptorSetAllocateInfo allocate = {};
	allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocate.descriptorPool = vkBakedPools[slot];
	allocate.descriptorSetCount = 1;
	allocate.pSetLayouts = &vkBakedLayout;
	if ( vkAllocateDescriptorSets( vkCtx.device, &allocate, &item.set ) != VK_SUCCESS ) { return VK_NULL_HANDLE; }
	VkDescriptorBufferInfo buffer = { vkExec.uniformRings[slot].buffer, 0, sizeof( float ) * 28 };
	VkWriteDescriptorSet writes[4] = {};
	for ( int i = 0; i < 4; ++i ) {
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = item.set;
		writes[i].dstBinding = i + 1;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		if ( i < 3 ) { writes[i].pImageInfo = &infos[i]; } else { writes[i].pBufferInfo = &buffer; }
	}
	VkCopyDescriptorSet copy = {};
	copy.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
	copy.srcSet = probes;
	copy.dstSet = item.set;
	copy.descriptorCount = 1;
	// Binding zero is statically unused by the non-probe shader variant.
	vkUpdateDescriptorSets( vkCtx.device, 4, writes, probes != VK_NULL_HANDLE ? 1 : 0, &copy );
	vkBakedDescriptors[slot][vkBakedSetCounts[slot]++] = item;
	return item.set;
}

static bool VK_Exec_BakedCreateLayout( VkDescriptorSetLayout layouts[8], VkPipelineLayoutCreateInfo info ) {
	VkDescriptorSetLayoutBinding bindings[5] = {};
	for ( int i = 0; i < 5; ++i ) {
		bindings[i].binding = i;
		bindings[i].descriptorCount = 1;
		bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		bindings[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
			: i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	}
	VkDescriptorSetLayoutCreateInfo layoutInfo = {};
	layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	layoutInfo.bindingCount = 5;
	layoutInfo.pBindings = bindings;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &layoutInfo, NULL, &vkBakedLayout ) != VK_SUCCESS ) { return false; }
	layouts[7] = vkBakedLayout;
	info.setLayoutCount = 8;
	info.pSetLayouts = layouts;
	return vkCreatePipelineLayout( vkCtx.device, &info, NULL, &vkBakedPipelineLayout ) == VK_SUCCESS;
}

static void VK_Exec_BakedShutdown() {
	if ( vkBakedPipelineLayout != VK_NULL_HANDLE ) { vkDestroyPipelineLayout( vkCtx.device, vkBakedPipelineLayout, NULL ); }
	if ( vkBakedLayout != VK_NULL_HANDLE ) { vkDestroyDescriptorSetLayout( vkCtx.device, vkBakedLayout, NULL ); }
	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; ++slot ) {
		if ( vkBakedPools[slot] != VK_NULL_HANDLE ) { vkDestroyDescriptorPool( vkCtx.device, vkBakedPools[slot], NULL ); }
		vkBakedPools[slot] = VK_NULL_HANDLE;
		vkBakedSetCounts[slot] = 0;
		vkBakedPoolReady[slot] = false;
	}
	vkBakedPipelineLayout = VK_NULL_HANDLE;
	vkBakedLayout = VK_NULL_HANDLE;
}

// Two-layer vertex-color PBR blend receivers reuse sets 1..7 from the standard
// interaction/environment layouts and widen set 0 to four combined image
// samplers (0=screenAO/unused, 1=blendAlbedo, 2=blendNormal, 3=blendData).
static const int VK_PBR_BLEND_MAX_SETS = 256;
struct vkPBRBlendDescriptor_t {
	unsigned int handles[4], generations[4];
	VkDescriptorSet set;
};
static VkDescriptorSetLayout vkPBRBlendSetLayout;
static VkPipelineLayout vkPBRBlendInteractionLayout;
static VkPipelineLayout vkPBRBlendShadowInteractionLayout;
static VkPipelineLayout vkPBRBlendProbeLayout;
static VkPipelineLayout vkPBRBlendBakedLayout;
static VkShaderModule vkPBRBlendModules[6];
static VkShaderModule vkPBRBlendHdrModules[6];
static VkDescriptorPool vkPBRBlendPools[VK_FRAMES_IN_FLIGHT];
static vkPBRBlendDescriptor_t vkPBRBlendDescriptors[VK_FRAMES_IN_FLIGHT][VK_PBR_BLEND_MAX_SETS];
static int vkPBRBlendSetCounts[VK_FRAMES_IN_FLIGHT];
static bool vkPBRBlendPoolReady[VK_FRAMES_IN_FLIGHT];

static void VK_Exec_PBRBlendBeginFrame( int slot ) {
	vkPBRBlendSetCounts[slot] = 0;
	vkPBRBlendPoolReady[slot] = vkPBRBlendPools[slot] == VK_NULL_HANDLE
		|| vkResetDescriptorPool( vkCtx.device, vkPBRBlendPools[slot], 0 ) == VK_SUCCESS;
}

VkPipelineLayout VK_Exec_PBRBlendInteractionPipelineLayout( bool shadowed ) {
	return shadowed ? vkPBRBlendShadowInteractionLayout : vkPBRBlendInteractionLayout;
}

VkPipelineLayout VK_Exec_PBRBlendProbeEnvironmentPipelineLayout() {
	return vkPBRBlendProbeLayout;
}

VkPipelineLayout VK_Exec_PBRBlendBakedEnvironmentPipelineLayout() {
	return vkPBRBlendBakedLayout;
}

VkPipeline VK_Exec_PBRBlendInteractionPipeline( int shadowMode ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	vkSpecialPipelineKind_t kind;
	VkShaderModule vertModule;
	VkShaderModule fragModule;
	VkPipelineLayout layout;
	switch ( shadowMode ) {
		case 1:
			kind = VK_SPECIAL_PBR_BLEND_SHADOW_INTERACTION;
			vertModule = vkExec.interactionShadowVertModule;
			fragModule = target.hdrAccumulation ? vkPBRBlendHdrModules[1] : vkPBRBlendModules[1];
			layout = vkPBRBlendShadowInteractionLayout;
			break;
		case 2:
			kind = VK_SPECIAL_PBR_BLEND_POINT_SHADOW_INTERACTION;
			vertModule = vkExec.interactionShadowPointVertModule;
			fragModule = target.hdrAccumulation ? vkPBRBlendHdrModules[2] : vkPBRBlendModules[2];
			layout = vkPBRBlendShadowInteractionLayout;
			break;
		default:
			kind = VK_SPECIAL_PBR_BLEND_INTERACTION;
			vertModule = vkExec.interactionVertModule;
			fragModule = target.hdrAccumulation ? vkPBRBlendHdrModules[0] : vkPBRBlendModules[0];
			layout = vkPBRBlendInteractionLayout;
			break;
	}
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) { return cached; }
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE || layout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[6];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
	return VK_Exec_StoreSpecialPipeline( kind, target,
		VK_Exec_CreatePipeline( vertModule, fragModule, &vertexInput,
			GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, layout, false, false, target ) );
}

VkPipeline VK_Exec_PBRBlendProbeEnvironmentPipeline() {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_PBR_BLEND_PROBE_ENVIRONMENT, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) { return cached; }
	const VkShaderModule fragment = target.hdrAccumulation ? vkPBRBlendHdrModules[3] : vkPBRBlendModules[3];
	if ( vkExec.interactionVertModule == VK_NULL_HANDLE || fragment == VK_NULL_HANDLE
			|| vkPBRBlendProbeLayout == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[6];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_PBR_BLEND_PROBE_ENVIRONMENT, target,
		VK_Exec_CreatePipeline( vkExec.interactionVertModule, fragment, &vertexInput,
			GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, vkPBRBlendProbeLayout, false, false, target ) );
}

VkPipeline VK_Exec_PBRBlendBakedEnvironmentPipeline( bool probes ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	if ( vkPBRBlendBakedLayout == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	const vkSpecialPipelineKind_t kind = probes
		? VK_SPECIAL_PBR_BLEND_BAKED_PROBE_ENVIRONMENT : VK_SPECIAL_PBR_BLEND_BAKED_ENVIRONMENT;
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) { return cached; }
	const int moduleIdx = probes ? 5 : 4;
	const VkShaderModule fragment = target.hdrAccumulation ? vkPBRBlendHdrModules[moduleIdx] : vkPBRBlendModules[moduleIdx];
	if ( vkExec.interactionVertModule == VK_NULL_HANDLE || fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[6];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
	return VK_Exec_StoreSpecialPipeline( kind, target,
		VK_Exec_CreatePipeline( vkExec.interactionVertModule, fragment, &vertexInput,
			GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, vkPBRBlendBakedLayout, false, false, target ) );
}

VkDescriptorSet VK_Exec_PBRBlendDescriptor( idImage * const images[4] ) {
	const int slot = vkExec.frameSlot;
	if ( !vkExec.frameOpen || slot < 0 || !vkPBRBlendPoolReady[slot] || vkPBRBlendSetLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkPBRBlendDescriptor_t item = {};
	VkDescriptorImageInfo infos[4] = {};
	for ( int i = 0; i < 4; ++i ) {
		if ( images[i] == NULL ) { return VK_NULL_HANDLE; }
		item.handles[i] = images[i]->GetDeviceHandle();
		const vkImageEntry_t *entry = VK_Image_GetEntry( item.handles[i] );
		if ( entry == NULL || entry->view == VK_NULL_HANDLE || entry->sampler == VK_NULL_HANDLE
				|| entry->isCube || entry->viewType == VK_IMAGE_VIEW_TYPE_3D
				|| entry->viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY
				|| entry->samples != VK_SAMPLE_COUNT_1_BIT ) { return VK_NULL_HANDLE; }
		item.generations[i] = entry->generation;
		infos[i].sampler = entry->sampler;
		infos[i].imageView = entry->view;
		infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	for ( int i = 0; i < vkPBRBlendSetCounts[slot]; ++i ) {
		const vkPBRBlendDescriptor_t &cached = vkPBRBlendDescriptors[slot][i];
		if ( memcmp( cached.handles, item.handles, sizeof( item.handles ) ) == 0
				&& memcmp( cached.generations, item.generations, sizeof( item.generations ) ) == 0 ) {
			return cached.set;
		}
	}
	if ( vkPBRBlendSetCounts[slot] >= VK_PBR_BLEND_MAX_SETS ) {
		static bool warned = false;
		if ( !warned ) {
			warned = true;
			common->Warning( "Vulkan: more than %d PBR blend image sets in a frame; extra draws are skipped", VK_PBR_BLEND_MAX_SETS );
		}
		return VK_NULL_HANDLE;
	}
	if ( vkPBRBlendPools[slot] == VK_NULL_HANDLE ) {
		VkDescriptorPoolSize poolSize = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_PBR_BLEND_MAX_SETS * 4 };
		VkDescriptorPoolCreateInfo poolInfo = {};
		poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		poolInfo.maxSets = VK_PBR_BLEND_MAX_SETS;
		poolInfo.poolSizeCount = 1;
		poolInfo.pPoolSizes = &poolSize;
		if ( vkCreateDescriptorPool( vkCtx.device, &poolInfo, NULL, &vkPBRBlendPools[slot] ) != VK_SUCCESS ) {
			return VK_NULL_HANDLE;
		}
	}
	VkDescriptorSetAllocateInfo allocate = {};
	allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	allocate.descriptorPool = vkPBRBlendPools[slot];
	allocate.descriptorSetCount = 1;
	allocate.pSetLayouts = &vkPBRBlendSetLayout;
	if ( vkAllocateDescriptorSets( vkCtx.device, &allocate, &item.set ) != VK_SUCCESS ) { return VK_NULL_HANDLE; }
	VkWriteDescriptorSet writes[4] = {};
	for ( int i = 0; i < 4; ++i ) {
		writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[i].dstSet = item.set;
		writes[i].dstBinding = (uint32_t)i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[i].pImageInfo = &infos[i];
	}
	vkUpdateDescriptorSets( vkCtx.device, 4, writes, 0, NULL );
	vkPBRBlendDescriptors[slot][vkPBRBlendSetCounts[slot]++] = item;
	return item.set;
}

static bool VK_Exec_PBRBlendCreateLayout( const VkDescriptorSetLayout baseLayouts[8],
		VkDescriptorSetLayout probeLayout, VkPipelineLayoutCreateInfo info ) {
	const struct {
		const unsigned char *code;
		unsigned int size;
		const unsigned char *hdrCode;
		unsigned int hdrSize;
	} spvTable[6] = {
		{ vk_pbr_blend_interaction_frag_spv, vk_pbr_blend_interaction_frag_spv_size,
		  vk_pbr_blend_hdr_interaction_frag_spv, vk_pbr_blend_hdr_interaction_frag_spv_size },
		{ vk_pbr_blend_interaction_shadow_frag_spv, vk_pbr_blend_interaction_shadow_frag_spv_size,
		  vk_pbr_blend_hdr_interaction_shadow_frag_spv, vk_pbr_blend_hdr_interaction_shadow_frag_spv_size },
		{ vk_pbr_blend_interaction_shadow_point_frag_spv, vk_pbr_blend_interaction_shadow_point_frag_spv_size,
		  vk_pbr_blend_hdr_interaction_shadow_point_frag_spv, vk_pbr_blend_hdr_interaction_shadow_point_frag_spv_size },
		{ vk_pbr_blend_pbr_probe_environment_frag_spv, vk_pbr_blend_pbr_probe_environment_frag_spv_size,
		  vk_pbr_blend_hdr_pbr_probe_environment_frag_spv, vk_pbr_blend_hdr_pbr_probe_environment_frag_spv_size },
		{ vk_pbr_blend_pbr_baked_environment_frag_spv, vk_pbr_blend_pbr_baked_environment_frag_spv_size,
		  vk_pbr_blend_hdr_pbr_baked_environment_frag_spv, vk_pbr_blend_hdr_pbr_baked_environment_frag_spv_size },
		{ vk_pbr_blend_pbr_baked_probe_environment_frag_spv, vk_pbr_blend_pbr_baked_probe_environment_frag_spv_size,
		  vk_pbr_blend_hdr_pbr_baked_probe_environment_frag_spv, vk_pbr_blend_hdr_pbr_baked_probe_environment_frag_spv_size },
	};
	VkShaderModuleCreateInfo smci = {};
	smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	for ( int i = 0; i < 6; ++i ) {
		smci.codeSize = spvTable[i].size;
		smci.pCode = (const uint32_t *)spvTable[i].code;
		if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkPBRBlendModules[i] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: PBR blend shader module %d creation failed", i );
			return false;
		}
		smci.codeSize = spvTable[i].hdrSize;
		smci.pCode = (const uint32_t *)spvTable[i].hdrCode;
		if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkPBRBlendHdrModules[i] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: PBR blend HDR shader module %d creation failed", i );
			return false;
		}
	}

	VkDescriptorSetLayoutBinding bindings[4] = {};
	for ( int i = 0; i < 4; ++i ) {
		bindings[i].binding = (uint32_t)i;
		bindings[i].descriptorCount = 1;
		bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	VkDescriptorSetLayoutCreateInfo dslci = {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 4;
	dslci.pBindings = bindings;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkPBRBlendSetLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: PBR blend descriptor set layout creation failed" );
		return false;
	}

	VkDescriptorSetLayout layouts[8];
	memcpy( layouts, baseLayouts, sizeof( layouts ) );
	layouts[0] = vkPBRBlendSetLayout;

	info.pSetLayouts = layouts;
	info.setLayoutCount = 7;
	if ( vkCreatePipelineLayout( vkCtx.device, &info, NULL, &vkPBRBlendInteractionLayout ) != VK_SUCCESS ) {
		return false;
	}
	info.setLayoutCount = 8;
	layouts[7] = vkExec.shadowSetLayout;
	if ( vkCreatePipelineLayout( vkCtx.device, &info, NULL, &vkPBRBlendShadowInteractionLayout ) != VK_SUCCESS ) {
		return false;
	}
	layouts[7] = probeLayout;
	if ( vkCreatePipelineLayout( vkCtx.device, &info, NULL, &vkPBRBlendProbeLayout ) != VK_SUCCESS ) {
		return false;
	}
	layouts[7] = vkBakedLayout;
	if ( vkCreatePipelineLayout( vkCtx.device, &info, NULL, &vkPBRBlendBakedLayout ) != VK_SUCCESS ) {
		return false;
	}
	return true;
}

static void VK_Exec_PBRBlendShutdown() {
	if ( vkPBRBlendBakedLayout != VK_NULL_HANDLE ) { vkDestroyPipelineLayout( vkCtx.device, vkPBRBlendBakedLayout, NULL ); }
	if ( vkPBRBlendProbeLayout != VK_NULL_HANDLE ) { vkDestroyPipelineLayout( vkCtx.device, vkPBRBlendProbeLayout, NULL ); }
	if ( vkPBRBlendShadowInteractionLayout != VK_NULL_HANDLE ) { vkDestroyPipelineLayout( vkCtx.device, vkPBRBlendShadowInteractionLayout, NULL ); }
	if ( vkPBRBlendInteractionLayout != VK_NULL_HANDLE ) { vkDestroyPipelineLayout( vkCtx.device, vkPBRBlendInteractionLayout, NULL ); }
	if ( vkPBRBlendSetLayout != VK_NULL_HANDLE ) { vkDestroyDescriptorSetLayout( vkCtx.device, vkPBRBlendSetLayout, NULL ); }
	for ( int i = 0; i < 6; ++i ) {
		if ( vkPBRBlendModules[i] != VK_NULL_HANDLE ) { vkDestroyShaderModule( vkCtx.device, vkPBRBlendModules[i], NULL ); }
		if ( vkPBRBlendHdrModules[i] != VK_NULL_HANDLE ) { vkDestroyShaderModule( vkCtx.device, vkPBRBlendHdrModules[i], NULL ); }
		vkPBRBlendModules[i] = VK_NULL_HANDLE;
		vkPBRBlendHdrModules[i] = VK_NULL_HANDLE;
	}
	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; ++slot ) {
		if ( vkPBRBlendPools[slot] != VK_NULL_HANDLE ) { vkDestroyDescriptorPool( vkCtx.device, vkPBRBlendPools[slot], NULL ); }
		vkPBRBlendPools[slot] = VK_NULL_HANDLE;
		vkPBRBlendSetCounts[slot] = 0;
		vkPBRBlendPoolReady[slot] = false;
	}
	vkPBRBlendBakedLayout = VK_NULL_HANDLE;
	vkPBRBlendProbeLayout = VK_NULL_HANDLE;
	vkPBRBlendShadowInteractionLayout = VK_NULL_HANDLE;
	vkPBRBlendInteractionLayout = VK_NULL_HANDLE;
	vkPBRBlendSetLayout = VK_NULL_HANDLE;
}


VkPipelineLayout VK_Exec_InteractionPipelineLayout( void ) {
	return vkExec.interactionPipelineLayout;
}

// shadow-receiving interaction variant (Phase F2a): same vertex input and
// additive blend, plus set 7 (atlas compare sampler + per-space shadow UBO)
VkPipeline VK_Exec_ShadowInteractionPipeline( void ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_SHADOW_INTERACTION, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.interactionShadowVertModule == VK_NULL_HANDLE || vkExec.interactionShadowFragModule == VK_NULL_HANDLE
			|| vkExec.shadowInteractionPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );

	const VkShaderModule fragment = target.hdrAccumulation ? VK_HDRScene_Shader( VK_HDR_SHADOW_INTERACTION ) : vkExec.interactionShadowFragModule;
	if ( fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_SHADOW_INTERACTION, target,
			VK_Exec_CreatePipeline( vkExec.interactionShadowVertModule, fragment,
				&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				vkExec.shadowInteractionPipelineLayout, false, false, target ) );
}

VkPipelineLayout VK_Exec_ShadowInteractionPipelineLayout( void ) {
	return vkExec.shadowInteractionPipelineLayout;
}

VkDescriptorSetLayout VK_Exec_SingleImageSetLayout( void ) {
	return vkExec.setLayout;
}

VkDescriptorSetLayout VK_Exec_PBRBlendSetLayout( void ) {
	return vkPBRBlendSetLayout;
}

VkDescriptorSetLayout VK_Exec_InteractionUniformSetLayout( void ) {
	return vkExec.uboSetLayout;
}

VkPipeline VK_Exec_CreateRTShadowInteractionPipeline( VkShaderModule vertModule,
		VkShaderModule fragModule, VkShaderModule hdrFragModule,
		VkPipelineLayout layout, bool transparent, bool pbrBlend ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	const vkSpecialPipelineKind_t kind = pbrBlend
			? VK_SPECIAL_RT_SHADOW_INTERACTION_BLEND
			: ( transparent ? VK_SPECIAL_RT_SHADOW_INTERACTION_TRANS : VK_SPECIAL_RT_SHADOW_INTERACTION );
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	VkShaderModule chosenFrag = ( target.hdrAccumulation && hdrFragModule != VK_NULL_HANDLE )
			? hdrFragModule : fragModule;
	if ( vertModule == VK_NULL_HANDLE || chosenFrag == VK_NULL_HANDLE || layout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );

	const int blendBits = ( transparent && !pbrBlend )
			? ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE )
			: ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
	return VK_Exec_StoreSpecialPipeline( kind, target,
			VK_Exec_CreatePipeline( vertModule, chosenFrag, &vertexInput, blendBits,
				layout, false, false, target ) );
}

VkPipeline VK_Exec_CreateRTVolumetricPipeline( VkShaderModule vertModule,
		VkShaderModule fragModule, VkPipelineLayout layout ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_VOLUMETRIC_RT, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE || layout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_VOLUMETRIC_RT, target,
			VK_Exec_CreatePipeline( vertModule, fragModule,
				&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				layout, false, false, target ) );
}

VkPipeline VK_Exec_CreateRTLitParticlePipeline( VkShaderModule vertModule,
		VkShaderModule fragModule, VkPipelineLayout layout, int stateBits ) {
	const int blendBits = stateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK );
	// The special set keys on kind and target only, so it holds one blend:
	// the alpha blend the lit-particle route admits. Refuse any other.
	if ( blendBits != ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA ) ) {
		return VK_NULL_HANDLE;
	}
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_RT_LIT_PARTICLE, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE || layout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkVertexInputBindingDescription binding = {};
	binding.binding = 0;
	binding.stride = sizeof( idDrawVert );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[ 3 ] = {};
	attrs[ 0 ].location = 0; attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT; attrs[ 0 ].offset = 0;
	attrs[ 1 ].location = 1; attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM;   attrs[ 1 ].offset = 12;
	attrs[ 2 ].location = 2; attrs[ 2 ].format = VK_FORMAT_R32G32_SFLOAT;    attrs[ 2 ].offset = 56;

	VkPipelineVertexInputStateCreateInfo vertexInput = {};
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 3;
	vertexInput.pVertexAttributeDescriptions = attrs;

	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_RT_LIT_PARTICLE, target,
			VK_Exec_CreatePipeline( vertModule, fragModule,
				&vertexInput, blendBits, layout, false, false, target ) );
}

static bool VK_Exec_CaptureCurrentRender( const viewDef_t *viewDef );

bool VK_Exec_CaptureViewColor( const viewDef_t *viewDef ) {
	return VK_Exec_CaptureCurrentRender( viewDef );
}

bool VK_Exec_DrawFullViewTexture( const viewDef_t *viewDef, VkDescriptorSet imageSet ) {
	if ( viewDef == NULL || imageSet == VK_NULL_HANDLE || vkExec.cmd == VK_NULL_HANDLE ) {
		return false;
	}
	if ( !vkExec.mainScopeOpen && !VK_Exec_BeginMainRendering( false ) ) {
		return false;
	}
	const VkPipeline pipeline = VK_GuiExecutor_GetPipeline( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO );
	if ( pipeline == VK_NULL_HANDLE ) {
		return false;
	}

	// Single fullscreen triangle mapping top-down RT image (st.y=0 top, st.y=1 bottom)
	// cleanly onto the active viewport under both swapchain and lower-origin targets.
	idDrawVert verts[ 3 ];
	memset( verts, 0, sizeof( verts ) );
	verts[ 0 ].xyz.Set( -1.0f, -1.0f, 0.5f ); verts[ 0 ].st.Set( 0.0f,  1.0f );
	verts[ 1 ].xyz.Set(  3.0f, -1.0f, 0.5f ); verts[ 1 ].st.Set( 2.0f,  1.0f );
	verts[ 2 ].xyz.Set( -1.0f,  3.0f, 0.5f ); verts[ 2 ].st.Set( 0.0f, -1.0f );
	for ( int i = 0; i < 3; ++i ) {
		verts[ i ].color[ 0 ] = verts[ i ].color[ 1 ] = verts[ i ].color[ 2 ] = verts[ i ].color[ 3 ] = 255;
	}
	if ( !VK_Exec_BindTransientVertices( vkExec.cmd, verts, sizeof( verts ) ) ) {
		return false;
	}

	const int fbHeight = VK_Exec_ActiveFramebufferHeight();
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	VkViewport vp;
	vp.x = (float)vpX;
	vp.y = (float)( VK_Exec_ActiveLowerOrigin() ? vpYGL : fbHeight - vpYGL );
	vp.width = (float)vpW;
	vp.height = VK_Exec_ActiveLowerOrigin() ? (float)vpH : -(float)vpH;
	vp.minDepth = 0.0f;
	vp.maxDepth = 1.0f;
	vkCmdSetViewport( vkExec.cmd, 0, 1, &vp );
	VK_Exec_SetViewScissor( vkExec.cmd, viewDef, fbHeight );
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );

	vkGuiPushConstants_t push;
	memset( &push, 0, sizeof( push ) );
	push.mvp[ 0 ] = push.mvp[ 5 ] = push.mvp[ 10 ] = push.mvp[ 15 ] = 1.0f;
	push.stageColor[ 0 ] = push.stageColor[ 1 ] = push.stageColor[ 2 ] = push.stageColor[ 3 ] = 1.0f;
	// P0-4: When the 2-MRT linear PBR laboratory scene is accumulating (r_pbrLinearScene 1),
	// rt_composite already writes linear HDR radiance. Setting params.x = 3.0 routes gui.frag
	// directly to linear attachment 1 (outPBRColor) and zeros sRGB attachment 0 so
	// hdr_scene_combine does not double-linearize the frame.
	if ( VK_HDRScene_Accumulating() ) {
		push.params[ 0 ] = 3.0f;
	}
	vkCmdPushConstants( vkExec.cmd, vkExec.pipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.pipelineLayout, 0, 1, &imageSet, 0, NULL );
	vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
	return true;
}

bool VK_Exec_DrawFullViewTextureCAS( const viewDef_t *viewDef, VkDescriptorSet imageSet,
		VkShaderModule casFragModule, float sharpness, bool linearInput ) {
	if ( viewDef == NULL || imageSet == VK_NULL_HANDLE || casFragModule == VK_NULL_HANDLE
			|| vkExec.cmd == VK_NULL_HANDLE || vkExec.vertModule == VK_NULL_HANDLE ) {
		return false;
	}
	if ( !vkExec.mainScopeOpen && !VK_Exec_BeginMainRendering( false ) ) {
		return false;
	}
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline pipeline = VK_Exec_FindSpecialPipeline( VK_SPECIAL_RT_PRESENT_CAS, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		if ( VK_Exec_SpecialPipelineSetFull() ) {
			return VK_Exec_DrawFullViewTexture( viewDef, imageSet );
		}
		VkVertexInputBindingDescription binding = {};
		binding.binding = 0;
		binding.stride = sizeof( idDrawVert );
		binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

		VkVertexInputAttributeDescription attrs[ 3 ] = {};
		attrs[ 0 ].location = 0; attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT; attrs[ 0 ].offset = 0;
		attrs[ 1 ].location = 1; attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM;   attrs[ 1 ].offset = 12;
		attrs[ 2 ].location = 2; attrs[ 2 ].format = VK_FORMAT_R32G32_SFLOAT;    attrs[ 2 ].offset = 56;

		VkPipelineVertexInputStateCreateInfo vertexInput = {};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = 1;
		vertexInput.pVertexBindingDescriptions = &binding;
		vertexInput.vertexAttributeDescriptionCount = 3;
		vertexInput.pVertexAttributeDescriptions = attrs;

		pipeline = VK_Exec_StoreSpecialPipeline( VK_SPECIAL_RT_PRESENT_CAS, target,
				VK_Exec_CreatePipeline( vkExec.vertModule, casFragModule,
					&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO,
					vkExec.pipelineLayout, false, false, target ) );
	}
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_Exec_DrawFullViewTexture( viewDef, imageSet );
	}

	idDrawVert verts[ 3 ];
	memset( verts, 0, sizeof( verts ) );
	verts[ 0 ].xyz.Set( -1.0f, -1.0f, 0.5f ); verts[ 0 ].st.Set( 0.0f,  1.0f );
	verts[ 1 ].xyz.Set(  3.0f, -1.0f, 0.5f ); verts[ 1 ].st.Set( 2.0f,  1.0f );
	verts[ 2 ].xyz.Set( -1.0f,  3.0f, 0.5f ); verts[ 2 ].st.Set( 0.0f, -1.0f );
	for ( int i = 0; i < 3; ++i ) {
		verts[ i ].color[ 0 ] = verts[ i ].color[ 1 ] = verts[ i ].color[ 2 ] = verts[ i ].color[ 3 ] = 255;
	}
	if ( !VK_Exec_BindTransientVertices( vkExec.cmd, verts, sizeof( verts ) ) ) {
		return false;
	}

	const int fbHeight = VK_Exec_ActiveFramebufferHeight();
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	VkViewport vp;
	vp.x = (float)vpX;
	vp.y = (float)( VK_Exec_ActiveLowerOrigin() ? vpYGL : fbHeight - vpYGL );
	vp.width = (float)vpW;
	vp.height = VK_Exec_ActiveLowerOrigin() ? (float)vpH : -(float)vpH;
	vp.minDepth = 0.0f;
	vp.maxDepth = 1.0f;
	vkCmdSetViewport( vkExec.cmd, 0, 1, &vp );
	VK_Exec_SetViewScissor( vkExec.cmd, viewDef, fbHeight );
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );

	vkGuiPushConstants_t push;
	memset( &push, 0, sizeof( push ) );
	push.mvp[ 0 ] = push.mvp[ 5 ] = push.mvp[ 10 ] = push.mvp[ 15 ] = 1.0f;
	push.stageColor[ 0 ] = push.stageColor[ 1 ] = push.stageColor[ 2 ] = push.stageColor[ 3 ] = 1.0f;
	push.params[ 1 ] = idMath::ClampFloat( 0.0f, 1.0f, sharpness );
	push.params[ 2 ] = linearInput ? 1.0f : 0.0f;
	vkCmdPushConstants( vkExec.cmd, vkExec.pipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.pipelineLayout, 0, 1, &imageSet, 0, NULL );
	vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
	return true;
}

/*
====================
VK_Exec_TransparentInteractionPipeline

The interaction shaders with a source-alpha blend instead of the additive
one. A translucent surface first composites black over its full mesh with
( SRC_ALPHA, ONE_MINUS_SRC_ALPHA ). Each light then adds through ( SRC_ALPHA,
ONE ) over its own receiver subset, and the environment adds over the full mesh:

  dst * ( 1 - a ) + a * environment + a * sum( Li )

Same modules, vertex input and layouts as the additive variants, so the
shadowed and point-shadowed receivers keep their set 7 bindings.
====================
*/
VkPipeline VK_Exec_TransparentInteractionPipeline( int shadowMode, bool composite ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	vkSpecialPipelineKind_t kind;
	VkShaderModule vertModule;
	VkShaderModule fragModule;
	VkPipelineLayout layout;
	switch ( shadowMode ) {
		case 1:
			kind = composite ? VK_SPECIAL_SHADOW_PBR_TRANSPARENT_COMPOSITE
					: VK_SPECIAL_SHADOW_PBR_TRANSPARENT_ADD;
			vertModule = vkExec.interactionShadowVertModule;
			fragModule = vkExec.interactionShadowFragModule;
			layout = vkExec.shadowInteractionPipelineLayout;
			break;
		case 2:
			kind = composite ? VK_SPECIAL_POINT_SHADOW_PBR_TRANSPARENT_COMPOSITE
					: VK_SPECIAL_POINT_SHADOW_PBR_TRANSPARENT_ADD;
			vertModule = vkExec.interactionShadowPointVertModule;
			fragModule = vkExec.interactionShadowPointFragModule;
			layout = vkExec.shadowInteractionPipelineLayout;
			break;
		default:
			kind = composite ? VK_SPECIAL_PBR_TRANSPARENT_COMPOSITE
					: VK_SPECIAL_PBR_TRANSPARENT_ADD;
			vertModule = vkExec.interactionVertModule;
			fragModule = vkExec.interactionFragModule;
			layout = vkExec.interactionPipelineLayout;
			break;
	}

	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE
			|| layout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );

	const int blendBits = composite
			? ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
			: ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE );
	return VK_Exec_StoreSpecialPipeline( kind, target,
			VK_Exec_CreatePipeline( vertModule, fragModule,
				&vertexInput, blendBits, layout, false, false, target ) );
}

// point-shadow-receiving interaction variant (Phase F2b): identical to the
// projected variant except the shaders sample samplerCubeShadow + samplerCube
// through set 7's compare/raw bindings (the layout is view-type agnostic)
VkPipeline VK_Exec_PointShadowInteractionPipeline( void ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_POINT_SHADOW_INTERACTION, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.interactionShadowPointVertModule == VK_NULL_HANDLE || vkExec.interactionShadowPointFragModule == VK_NULL_HANDLE
			|| vkExec.shadowInteractionPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );

	const VkShaderModule fragment = target.hdrAccumulation ? VK_HDRScene_Shader( VK_HDR_POINT_INTERACTION ) : vkExec.interactionShadowPointFragModule;
	if ( fragment == VK_NULL_HANDLE ) { return VK_NULL_HANDLE; }
	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_POINT_SHADOW_INTERACTION, target,
			VK_Exec_CreatePipeline( vkExec.interactionShadowPointVertModule,
				fragment,
				&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				vkExec.shadowInteractionPipelineLayout, false, false, target ) );
}

/*
====================
r_shadowMapDebugOverlay pipelines

Three variants over one vertex stage that builds its quad from
gl_VertexIndex, so the overlay needs no vertex ring, no index ring, and no
geometry state of its own. The two panel variants differ only in the view
type they declare for set 0 binding 2 (the raw shadow sampler), which the
shadow set layout leaves open; the text variant declares no sampler so the
"no map" readout can draw with nothing bound. All three are SRC_ALPHA /
ONE_MINUS_SRC_ALPHA over the live scene, matching the GL overlay's
GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA.
====================
*/
static VkPipeline VK_Exec_ShadowOverlayPipelineVariant( vkSpecialPipelineKind_t kind,
		VkShaderModule fragModule ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.shadowOverlayVertModule == VK_NULL_HANDLE
			|| fragModule == VK_NULL_HANDLE
			|| vkExec.shadowOverlayPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	// no vertex input at all: the quad corners come from gl_VertexIndex
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

	return VK_Exec_StoreSpecialPipeline( kind, target,
			VK_Exec_CreatePipeline( vkExec.shadowOverlayVertModule, fragModule,
				&vertexInput, GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
				vkExec.shadowOverlayPipelineLayout, false, false, target ) );
}

VkPipeline VK_Exec_ShadowOverlayPanelPipeline( bool pointLight ) {
	return pointLight
		? VK_Exec_ShadowOverlayPipelineVariant( VK_SPECIAL_SHADOW_OVERLAY_POINT_PANEL,
			vkExec.shadowOverlayPointFragModule )
		: VK_Exec_ShadowOverlayPipelineVariant( VK_SPECIAL_SHADOW_OVERLAY_PANEL,
			vkExec.shadowOverlayFragModule );
}

VkPipeline VK_Exec_ShadowOverlayTextPipeline( void ) {
	return VK_Exec_ShadowOverlayPipelineVariant( VK_SPECIAL_SHADOW_OVERLAY_TEXT,
			vkExec.shadowOverlayTextFragModule );
}

VkPipelineLayout VK_Exec_ShadowOverlayPipelineLayout( void ) {
	return vkExec.shadowOverlayPipelineLayout;
}

/*
====================
VK_Exec_VolumetricShadowPipeline

REN-09: the volumetric march of a shadow-mapped light into the scattering
target. One covering triangle from gl_VertexIndex (post_fullscreen.vert), no
vertex input, additive, on the shadow interaction layout so set 7 carries
the light's shadow map and its march block.
====================
*/
VkPipeline VK_Exec_VolumetricShadowPipeline( bool pointLight, VkShaderModule vertModule,
		VkShaderModule fragModule ) {
	const vkSpecialPipelineKind_t kind = pointLight
		? VK_SPECIAL_VOLUMETRIC_POINT : VK_SPECIAL_VOLUMETRIC_PROJECTED;
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE
			|| vkExec.shadowInteractionPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	return VK_Exec_StoreSpecialPipeline( kind, target,
			VK_Exec_CreatePipeline( vertModule, fragModule,
				&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				vkExec.shadowInteractionPipelineLayout, false, false, target ) );
}

// position + st off the idDrawVert stream, shared by the caster pipelines
// (perforated casters alpha-test; opaque draws ignore the texcoord)
static void VK_Exec_CasterVertexInput( VkVertexInputBindingDescription &binding,
		VkVertexInputAttributeDescription attrs[ 2 ], VkPipelineVertexInputStateCreateInfo &vertexInput ) {
	memset( &binding, 0, sizeof( binding ) );
	binding.stride = sizeof( idDrawVert );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	memset( attrs, 0, 2 * sizeof( attrs[ 0 ] ) );
	attrs[ 0 ].location = 0;
	attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
	attrs[ 1 ].location = 1;
	attrs[ 1 ].format = VK_FORMAT_R32G32_SFLOAT;
	attrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, st );

	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 2;
	vertexInput.pVertexAttributeDescriptions = attrs;
}

// Native replacements for Quake 4's closed ARB newStage program set.  Heat
// haze uses the compact position/ST stream; the AndVertex variant also reads
// the packed primary color from idDrawVert.
static VkPipeline VK_Exec_GetProgramPipeline( vkMaterialProgramFamily_t family,
		int stateBits, bool separateColor ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	const bool alphaToCoverage = vkExec.alphaToCoverageSurface
			&& target.samples != VK_SAMPLE_COUNT_1_BIT;

	for ( int i = 0; i < vkExec.numProgramPipelines; i++ ) {
		const vkProgramPipeline_t &entry = vkExec.programPipelines[ i ];
		if ( entry.family == family && entry.stateBits == pipelineBits
				&& entry.separateColor == separateColor
				&& entry.alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.numProgramPipelines >= VK_MAX_PROGRAM_PIPELINES ) {
		if ( VK_MaterialPrograms_ReportOnce( "program pipelines", "capacity" ) ) {
			common->Warning( "Vulkan: material-program pipeline cache exhausted (%d pipelines); further program stages are skipped",
				VK_MAX_PROGRAM_PIPELINES );
		}
		return VK_NULL_HANDLE;
	}

	VkShaderModule vertModule = VK_NULL_HANDLE;
	VkShaderModule fragModule = VK_NULL_HANDLE;
	bool vertexColorVariant = false;
	bool fullVertexInput = false;
	switch ( family ) {
		case VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE:
			vertModule = vkExec.heatHazeVertModule;
			fragModule = vkExec.heatHazeFragModule;
			break;
		case VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK:
		case VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_GRAY_WITH_MASK:
			vertModule = vkExec.heatHazeVertModule;
			fragModule = vkExec.heatHazeMaskFragModule;
			break;
		case VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK_AND_VERTEX:
			vertModule = vkExec.heatHazeVertexVertModule;
			fragModule = vkExec.heatHazeMaskVertexFragModule;
			vertexColorVariant = true;
			break;
		case VK_MATERIAL_PROGRAM_FAMILY_MONOCHROME:
			vertModule = vkExec.monochromeVertModule;
			fragModule = vkExec.monochromeFragModule;
			break;
		case VK_MATERIAL_PROGRAM_FAMILY_REFRACTIVE_GLASS:
			vertModule = vkExec.refractiveGlassVertModule;
			fragModule = vkExec.refractiveGlassFragModule;
			fullVertexInput = true;
			break;
		default:
			return VK_NULL_HANDLE;
	}
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription bindings[ 2 ];
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( bindings, 0, sizeof( bindings ) );
	memset( attrs, 0, sizeof( attrs ) );
	if ( fullVertexInput ) {
		VK_Exec_InteractionVertexInput( bindings[ 0 ], attrs, vertexInput );
	} else {
		VK_Exec_CasterVertexInput( bindings[ 0 ], attrs, vertexInput );
	}
	if ( vertexColorVariant && !fullVertexInput ) {
		attrs[ 2 ].location = 2;
		attrs[ 2 ].binding = separateColor ? 1 : 0;
		attrs[ 2 ].format = VK_FORMAT_R8G8B8A8_UNORM;
		attrs[ 2 ].offset = separateColor ? 0 : (uint32_t)offsetof( idDrawVert, color );
		vertexInput.vertexAttributeDescriptionCount = 3;
		if ( separateColor ) {
			bindings[ 1 ].binding = 1;
			bindings[ 1 ].stride = 4;
			bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			vertexInput.vertexBindingDescriptionCount = 2;
			vertexInput.pVertexBindingDescriptions = bindings;
		}
	}

	VkPipeline pipeline = VK_Exec_CreatePipeline( vertModule, fragModule,
			&vertexInput, pipelineBits, vkExec.interactionPipelineLayout,
			false, false, target, false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
			alphaToCoverage );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkProgramPipeline_t &entry =
			vkExec.programPipelines[ vkExec.numProgramPipelines++ ];
	entry.family = family;
	entry.stateBits = pipelineBits;
	entry.separateColor = separateColor;
	entry.alphaToCoverage = alphaToCoverage;
	entry.texCoordSource = 0;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

// Quake 4 GLSL material stages read family-specific subsets of idDrawVert.
// Their program-family key is kept disjoint from the legacy ARB family
// values in the shared cache.
static bool VK_Exec_GLSLFamilyUsesVertexColor(
		vkGLSLProgramFamily_t family ) {
	switch ( family ) {
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT:
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_TWO_STAGE:
		case VK_GLSL_PROGRAM_FAMILY_GHOST_PULLING:
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT2:
		case VK_GLSL_PROGRAM_FAMILY_MULTIPLY_BLEND:
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_CUBE:
			return true;
		default:
			return false;
	}
}

VkPipeline VK_Exec_AuthoredMaterialPipeline( int identity, VkShaderModule vertex,
        VkShaderModule fragment, VkPipelineLayout layout, int stateBits,
        bool separateColor, unsigned int vertexInputMask, int texCoordSource ) {
    const int key = 0x10000 + identity;
    separateColor = separateColor && ( vertexInputMask & ( 1u << 1 ) ) != 0;
    if ( ( vertexInputMask & ( 1u << 5 ) ) == 0 || texCoordSource < 0 || texCoordSource > 3 ) {
        texCoordSource = 0;
    }
    // Alpha to coverage follows both the blend flag (GLS_ALPHA_COVERAGE) and
    // hardware MSAA alpha-to-coverage (vkExec.alphaToCoverageSurface), matching OpenGL.
    const int bits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK );
    const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
    const bool alphaToCoverage = vkExec.alphaToCoverageSurface && target.samples != VK_SAMPLE_COUNT_1_BIT;
    for ( int i = 0; i < vkExec.numProgramPipelines; ++i ) {
        const vkProgramPipeline_t &entry = vkExec.programPipelines[i];
        if ( entry.family == key && entry.stateBits == bits && entry.separateColor == separateColor
            && entry.alphaToCoverage == alphaToCoverage && entry.texCoordSource == texCoordSource
            && VK_Exec_PipelineTargetsMatch( entry.target, target ) ) { return entry.pipeline; }
    }
    if ( vkExec.numProgramPipelines >= VK_MAX_PROGRAM_PIPELINES ) { return VK_NULL_HANDLE; }
    VkVertexInputBindingDescription bindings[3] = {};
    VkVertexInputAttributeDescription source[6] = {}, attributes[6] = {};
    VkPipelineVertexInputStateCreateInfo input = {};
    VK_Exec_InteractionVertexInput( bindings[0], source, input );
    uint32_t bindingCount = 1;
    if ( separateColor ) {
        bindings[bindingCount].binding = 1;
        bindings[bindingCount].stride = 4;
        bindings[bindingCount].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        ++bindingCount;
    }
    if ( texCoordSource == 2 || texCoordSource == 3 ) {
        bindings[bindingCount].binding = 2;
        bindings[bindingCount].stride = texCoordSource == 2 ? 12u : 8u;
        bindings[bindingCount].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        ++bindingCount;
    }
    int count = 0;
    for ( int i = 0; i < 6; ++i ) {
        if ( ( vertexInputMask & ( 1u << source[i].location ) ) == 0 ) { continue; }
        attributes[count] = source[i];
        if ( separateColor && source[i].location == 1 ) { attributes[count].binding = 1; attributes[count].offset = 0; }
        if ( source[i].location == 5 ) {
            if ( texCoordSource == 1 ) {
                // TG_DIFFUSE_CUBE reads idDrawVert::normal (source[2]) on binding 0.
                attributes[count].binding = 0;
                attributes[count].format = source[2].format;
                attributes[count].offset = source[2].offset;
            } else if ( texCoordSource == 2 ) {
                attributes[count].binding = 2;
                attributes[count].format = VK_FORMAT_R32G32B32_SFLOAT;
                attributes[count].offset = 0;
            } else if ( texCoordSource == 3 ) {
                attributes[count].binding = 2;
                attributes[count].format = VK_FORMAT_R32G32_SFLOAT;
                attributes[count].offset = 0;
            }
        }
        ++count;
    }
    input.vertexBindingDescriptionCount = bindingCount;
    input.pVertexBindingDescriptions = bindings;
    input.vertexAttributeDescriptionCount = count; input.pVertexAttributeDescriptions = attributes;
    VkPipeline pipeline = VK_Exec_CreatePipeline( vertex, fragment, &input, bits, layout, false, false, target,
        false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, alphaToCoverage );
    if ( pipeline == VK_NULL_HANDLE ) { return pipeline; }
    vkProgramPipeline_t &entry = vkExec.programPipelines[vkExec.numProgramPipelines++];
    entry.family = key; entry.stateBits = bits; entry.separateColor = separateColor;
    entry.alphaToCoverage = alphaToCoverage; entry.texCoordSource = texCoordSource;
    entry.target = target; entry.pipeline = pipeline;
    return pipeline;
}

bool VK_Exec_ProgramPipelineCapacityExhausted() {
    return vkExec.numProgramPipelines >= VK_MAX_PROGRAM_PIPELINES;
}

void VK_Exec_ReleaseAuthoredMaterialPipelines( int identity ) {
    const int key = 0x10000 + identity;
    int kept = 0;
    for ( int i = 0; i < vkExec.numProgramPipelines; ++i ) {
        vkProgramPipeline_t &entry = vkExec.programPipelines[i];
        if ( entry.family == key ) {
            if ( entry.pipeline != VK_NULL_HANDLE ) { vkDestroyPipeline( vkCtx.device, entry.pipeline, NULL ); }
            continue;
        }
        if ( kept != i ) { vkExec.programPipelines[kept] = entry; }
        ++kept;
    }
    vkExec.numProgramPipelines = kept;
}

static VkPipeline VK_Exec_GetGLSLMaterialPipeline( vkGLSLProgramFamily_t family,
		int stateBits, bool separateColor ) {
	if ( family <= VK_GLSL_PROGRAM_FAMILY_UNKNOWN
			|| family >= VK_GLSL_PROGRAM_FAMILY_COUNT ) {
		return VK_NULL_HANDLE;
	}
	const bool usesVertexColor =
			VK_Exec_GLSLFamilyUsesVertexColor( family );
	separateColor = separateColor && usesVertexColor;
	const int programKey = 0x100 + (int)family;
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	const bool alphaToCoverage = vkExec.alphaToCoverageSurface
			&& target.samples != VK_SAMPLE_COUNT_1_BIT;

	for ( int i = 0; i < vkExec.numProgramPipelines; i++ ) {
		const vkProgramPipeline_t &entry = vkExec.programPipelines[ i ];
		if ( entry.family == programKey && entry.stateBits == pipelineBits
				&& entry.separateColor == separateColor
				&& entry.alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.numProgramPipelines >= VK_MAX_PROGRAM_PIPELINES ) {
		if ( VK_MaterialPrograms_ReportOnce( "program pipelines", "capacity" ) ) {
			common->Warning( "Vulkan: material-program pipeline cache exhausted (%d pipelines); further program stages are skipped",
				VK_MAX_PROGRAM_PIPELINES );
		}
		return VK_NULL_HANDLE;
	}

	const VkShaderModule vertModule = vkExec.glslMaterialVertModules[ family ];
	const VkShaderModule fragModule = vkExec.glslMaterialFragModules[ family ];
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription bindings[ 2 ];
	memset( bindings, 0, sizeof( bindings ) );
	bindings[ 0 ].binding = 0;
	bindings[ 0 ].stride = sizeof( idDrawVert );
	bindings[ 0 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[ 1 ].binding = 1;
	bindings[ 1 ].stride = 4;
	bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[ 6 ];
	memset( attrs, 0, sizeof( attrs ) );
	int numAttributes = 0;
	attrs[ numAttributes ].location = 0;
	attrs[ numAttributes ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ numAttributes ].offset = (uint32_t)offsetof( idDrawVert, xyz );
	numAttributes++;
	if ( usesVertexColor ) {
		attrs[ numAttributes ].location = 1;
		attrs[ numAttributes ].binding = separateColor ? 1 : 0;
		attrs[ numAttributes ].format = VK_FORMAT_R8G8B8A8_UNORM;
		attrs[ numAttributes ].offset =
				separateColor ? 0 : (uint32_t)offsetof( idDrawVert, color );
		numAttributes++;
	}
	if ( family == VK_GLSL_PROGRAM_FAMILY_WATER ) {
		attrs[ numAttributes ].location = 2;
		attrs[ numAttributes ].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[ numAttributes ].offset =
				(uint32_t)offsetof( idDrawVert, normal );
		numAttributes++;
		attrs[ numAttributes ].location = 3;
		attrs[ numAttributes ].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[ numAttributes ].offset =
				(uint32_t)offsetof( idDrawVert, tangents );
		numAttributes++;
		attrs[ numAttributes ].location = 4;
		attrs[ numAttributes ].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[ numAttributes ].offset =
				(uint32_t)( offsetof( idDrawVert, tangents ) + sizeof( idVec3 ) );
		numAttributes++;
	} else if ( family == VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_CUBE ) {
		attrs[ numAttributes ].location = 2;
		attrs[ numAttributes ].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[ numAttributes ].offset =
				(uint32_t)offsetof( idDrawVert, normal );
		numAttributes++;
	}
	attrs[ numAttributes ].location = 5;
	attrs[ numAttributes ].format = VK_FORMAT_R32G32_SFLOAT;
	attrs[ numAttributes ].offset = (uint32_t)offsetof( idDrawVert, st );
	numAttributes++;

	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = separateColor ? 2 : 1;
	vertexInput.pVertexBindingDescriptions = bindings;
	vertexInput.vertexAttributeDescriptionCount = (uint32_t)numAttributes;
	vertexInput.pVertexAttributeDescriptions = attrs;

	VkPipeline pipeline = VK_Exec_CreatePipeline( vertModule, fragModule,
			&vertexInput, pipelineBits, vkExec.interactionPipelineLayout,
			false, false, target, false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
			alphaToCoverage );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkProgramPipeline_t &entry =
			vkExec.programPipelines[ vkExec.numProgramPipelines++ ];
	entry.family = programKey;
	entry.stateBits = pipelineBits;
	entry.separateColor = separateColor;
	entry.alphaToCoverage = alphaToCoverage;
	entry.texCoordSource = 0;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

static VkPipeline VK_Exec_GetGlassWarpPipeline( int stateBits ) {
	static const int programKey = 0x80;
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	const bool alphaToCoverage = vkExec.alphaToCoverageSurface
			&& target.samples != VK_SAMPLE_COUNT_1_BIT;
	for ( int i = 0; i < vkExec.numProgramPipelines; i++ ) {
		const vkProgramPipeline_t &entry = vkExec.programPipelines[ i ];
		if ( entry.family == programKey && entry.stateBits == pipelineBits
				&& !entry.separateColor
				&& entry.alphaToCoverage == alphaToCoverage
				&& VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.glassWarpVertModule == VK_NULL_HANDLE
			|| vkExec.glassWarpFragModule == VK_NULL_HANDLE
			|| vkExec.numProgramPipelines >= VK_MAX_PROGRAM_PIPELINES ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	memset( &binding, 0, sizeof( binding ) );
	binding.binding = 0;
	binding.stride = sizeof( idDrawVert );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	VkVertexInputAttributeDescription attrs[ 2 ];
	memset( attrs, 0, sizeof( attrs ) );
	attrs[ 0 ].location = 0;
	attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
	attrs[ 1 ].location = 5;
	attrs[ 1 ].format = VK_FORMAT_R32G32_SFLOAT;
	attrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, st );
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 2;
	vertexInput.pVertexAttributeDescriptions = attrs;

	const VkPipeline pipeline = VK_Exec_CreatePipeline(
			vkExec.glassWarpVertModule, vkExec.glassWarpFragModule,
			&vertexInput, pipelineBits, vkExec.interactionPipelineLayout,
			false, false, target, false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
			alphaToCoverage );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkProgramPipeline_t &entry =
			vkExec.programPipelines[ vkExec.numProgramPipelines++ ];
	entry.family = programKey;
	entry.stateBits = pipelineBits;
	entry.separateColor = false;
	entry.alphaToCoverage = alphaToCoverage;
	entry.texCoordSource = 0;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

// depth-only shadow-map caster (Phase F2a): zero color attachments,
// single-image layout (slot 0 = alpha map)
VkPipeline VK_Exec_CasterPipeline( void ) {
	const bool withStencil = VK_ShadowMap_UseStencilAttachment();
	VkPipeline &pipeline = vkExec.casterPipeline[withStencil ? 1 : 0];
	if ( pipeline != VK_NULL_HANDLE ) {
		return pipeline;
	}
	if ( vkExec.casterVertModule == VK_NULL_HANDLE || vkExec.casterFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 2 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_CasterVertexInput( binding, attrs, vertexInput );

	vkPipelineTarget_t target = {};
	target.depthFormat = vkCtx.shadowDepthFormat;
	target.stencilFormat = withStencil ? vkCtx.shadowDepthFormat : VK_FORMAT_UNDEFINED;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	pipeline = VK_Exec_CreatePipeline( vkExec.casterVertModule, vkExec.casterFragModule,
			&vertexInput, 0, vkExec.pipelineLayout, true, false, target );
	return pipeline;
}

// depth-only point cube-face caster (Phase F2b): same shape as the atlas
// caster, radial-depth shaders. Retain near clipping to avoid false radial
// depths from triangles crossing a cube face's origin. The point projection
// uses a tiny positive near plane independent of the radial depth precision.
VkPipeline VK_Exec_PointCasterPipeline( void ) {
	const bool withStencil = VK_ShadowMap_UseStencilAttachment();
	VkPipeline &pipeline = vkExec.pointCasterPipeline[withStencil ? 1 : 0];
	if ( pipeline != VK_NULL_HANDLE ) {
		return pipeline;
	}
	if ( vkExec.pointCasterVertModule == VK_NULL_HANDLE || vkExec.pointCasterFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 2 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_CasterVertexInput( binding, attrs, vertexInput );

	vkPipelineTarget_t target = {};
	target.depthFormat = vkCtx.shadowDepthFormat;
	target.stencilFormat = withStencil ? vkCtx.shadowDepthFormat : VK_FORMAT_UNDEFINED;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	pipeline = VK_Exec_CreatePipeline( vkExec.pointCasterVertModule, vkExec.pointCasterFragModule,
			&vertexInput, 0, vkExec.pipelineLayout, true, false, target );
	return pipeline;
}

// The point caster drawing into all six faces of a cube bound as one layered
// attachment: the same state and fragment stage, with a vertex stage that
// sends each draw to the face its push block names. NULL where the device
// cannot write gl_Layer from a vertex shader; the caller then draws the faces
// one rendering scope at a time.
VkPipeline VK_Exec_PointCasterLayeredPipeline( void ) {
	const bool withStencil = VK_ShadowMap_UseStencilAttachment();
	VkPipeline &pipeline = vkExec.pointCasterLayeredPipeline[withStencil ? 1 : 0];
	if ( pipeline != VK_NULL_HANDLE ) {
		return pipeline;
	}
	if ( vkExec.pointCasterLayeredVertModule == VK_NULL_HANDLE || vkExec.pointCasterFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attrs[ 2 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_CasterVertexInput( binding, attrs, vertexInput );

	vkPipelineTarget_t target = {};
	target.depthFormat = vkCtx.shadowDepthFormat;
	target.stencilFormat = withStencil ? vkCtx.shadowDepthFormat : VK_FORMAT_UNDEFINED;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	pipeline = VK_Exec_CreatePipeline( vkExec.pointCasterLayeredVertModule, vkExec.pointCasterFragModule,
			&vertexInput, 0, vkExec.pipelineLayout, true, false, target );
	return pipeline;
}

// Translucent shadow moments (r_shadowMapTranslucentMoments, GL
// RB_RenderTranslucentShadowMap / RB_RenderPointTranslucentShadowMap): three
// RGBA16F moment targets with ONE/ONE blending and no depth attachment. The
// casters read the vertex color, unlike the depth-only casters. The
// fog/blend layout already has the two image sets and the ring UBO set the
// stage analysis needs, plus the shared 128B push block.
bool VK_Exec_MomentCasterModulesReady( void ) {
	return vkExec.momentCasterVertModule != VK_NULL_HANDLE
		&& vkExec.momentCasterFragModule != VK_NULL_HANDLE
		&& vkExec.pointMomentCasterVertModule != VK_NULL_HANDLE
		&& vkExec.pointMomentCasterFragModule != VK_NULL_HANDLE
		&& vkExec.fogBlendPipelineLayout != VK_NULL_HANDLE;
}

VkPipelineLayout VK_Exec_MomentCasterPipelineLayout( void ) {
	return vkExec.fogBlendPipelineLayout;
}

VkPipeline VK_Exec_MomentCasterPipeline( bool pointLight ) {
	VkPipeline &pipeline = pointLight ? vkExec.pointMomentCasterPipeline : vkExec.momentCasterPipeline;
	if ( pipeline != VK_NULL_HANDLE ) {
		return pipeline;
	}
	if ( !VK_Exec_MomentCasterModulesReady() ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	memset( &binding, 0, sizeof( binding ) );
	binding.stride = sizeof( idDrawVert );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	VkVertexInputAttributeDescription attrs[ 3 ];
	memset( attrs, 0, sizeof( attrs ) );
	attrs[ 0 ].location = 0;
	attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
	attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
	attrs[ 1 ].location = 1;
	attrs[ 1 ].format = VK_FORMAT_R32G32_SFLOAT;
	attrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, st );
	attrs[ 2 ].location = 2;
	attrs[ 2 ].format = VK_FORMAT_R8G8B8A8_UNORM;
	attrs[ 2 ].offset = (uint32_t)offsetof( idDrawVert, color );
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 3;
	vertexInput.pVertexAttributeDescriptions = attrs;

	vkPipelineTarget_t target = {};
	target.colorCount = 3;
	for ( int i = 0; i < 3; i++ ) {
		target.colorFormats[ i ] = VK_FORMAT_R16G16B16A16_SFLOAT;
	}
	target.depthFormat = VK_FORMAT_UNDEFINED;
	target.stencilFormat = VK_FORMAT_UNDEFINED;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	pipeline = VK_Exec_CreatePipeline(
			pointLight ? vkExec.pointMomentCasterVertModule : vkExec.momentCasterVertModule,
			pointLight ? vkExec.pointMomentCasterFragModule : vkExec.momentCasterFragModule,
			&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, vkExec.fogBlendPipelineLayout,
			false, false, target );
	return pipeline;
}

// stencil shadow volume pipeline (Phase G1): the shadowCache_t vec4 stream
// (one attribute, stride 16), color writes masked off (GLS_COLORMASK |
// GLS_ALPHAMASK — a pipeline-level variant), blend irrelevant. Depth
// LEQUAL/no-write, the two-sided wrap-op stencil sequencing, and the
// r_shadowPolygonFactor/-Offset bias all ride the shared dynamic state.
// Uses the base 128B-push layout; the shaders bind no descriptor sets.
VkPipeline VK_Exec_StencilShadowPipeline( void ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_STENCIL_SHADOW, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.stencilShadowVertModule == VK_NULL_HANDLE || vkExec.stencilShadowFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	memset( &binding, 0, sizeof( binding ) );
	binding.stride = sizeof( shadowCache_t );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attr;
	memset( &attr, 0, sizeof( attr ) );
	attr.location = 0;
	attr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
	attr.offset = 0;

	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 1;
	vertexInput.pVertexAttributeDescriptions = &attr;

	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_STENCIL_SHADOW, target,
			VK_Exec_CreatePipeline( vkExec.stencilShadowVertModule, vkExec.stencilShadowFragModule,
				&vertexInput, 0, vkExec.pipelineLayout, false, true, target ) );
}

// r_showShadows: the stencil-volume geometry drawn in color. Lines match
// RB_StencilShadowPass's ONE/ZERO GLS_POLYMODE_LINE state (modes 1 and 3);
// the fill variant is its additive ONE/ONE state (mode 2). Devices without
// fillModeNonSolid draw the line modes filled.
VkPipeline VK_Exec_StencilShadowDebugPipeline( bool lines ) {
	lines = lines && vkCtx.fillModeNonSolidSupported;
	const vkSpecialPipelineKind_t kind = lines ? VK_SPECIAL_STENCIL_SHADOW_DEBUG_LINE : VK_SPECIAL_STENCIL_SHADOW_DEBUG_FILL;
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( kind, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.stencilShadowVertModule == VK_NULL_HANDLE || vkExec.stencilShadowFragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkVertexInputBindingDescription binding;
	memset( &binding, 0, sizeof( binding ) );
	binding.stride = sizeof( shadowCache_t );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	VkVertexInputAttributeDescription attr;
	memset( &attr, 0, sizeof( attr ) );
	attr.location = 0;
	attr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 1;
	vertexInput.pVertexAttributeDescriptions = &attr;
	const int blendBits = lines ? 0 : ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
	return VK_Exec_StoreSpecialPipeline( kind, target,
			VK_Exec_CreatePipeline( vkExec.stencilShadowVertModule, vkExec.stencilShadowFragModule,
				&vertexInput, blendBits, vkExec.pipelineLayout, false, false, target, false,
				VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, lines ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL ) );
}

VkPipelineLayout VK_Exec_BasePipelineLayout( void ) {
	return vkExec.pipelineLayout;
}

// position-only idDrawVert stream shared by the fog/blend pipelines (the
// GL fog/blend draws are fixed-function glVertexPointer(xyz)-only —
// RB_T_RenderTriangleSurface / RB_T_BlendLight)
static void VK_Exec_PositionVertexInput( VkVertexInputBindingDescription &binding,
		VkVertexInputAttributeDescription &attr, VkPipelineVertexInputStateCreateInfo &vertexInput ) {
	memset( &binding, 0, sizeof( binding ) );
	binding.stride = sizeof( idDrawVert );
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	memset( &attr, 0, sizeof( attr ) );
	attr.location = 0;
	attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	attr.offset = (uint32_t)offsetof( idDrawVert, xyz );

	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = 1;
	vertexInput.pVertexBindingDescriptions = &binding;
	vertexInput.vertexAttributeDescriptionCount = 1;
	vertexInput.pVertexAttributeDescriptions = &attr;
}

// fog light pipeline (Phase G2): fixed SRC_ALPHA/ONE_MINUS_SRC_ALPHA blend
// (the only state RB_FogPass ever uses), position-only input; depth EQUAL
// for the surface chains and LEQUAL for the frustumTris cap ride the
// shared dynamic state. The fog shaders bind only sets 0/1 of the
// fog/blend layout.
VkPipeline VK_Exec_FogPipeline( void ) {
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	VkPipeline cached = VK_Exec_FindSpecialPipeline( VK_SPECIAL_FOG, target );
	if ( cached == VK_NULL_HANDLE && VK_Exec_SpecialPipelineSetFull() ) { return VK_NULL_HANDLE; }
	if ( cached != VK_NULL_HANDLE ) {
		return cached;
	}
	if ( vkExec.fogVertModule == VK_NULL_HANDLE || vkExec.fogFragModule == VK_NULL_HANDLE
			|| vkExec.fogBlendPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attr;
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_PositionVertexInput( binding, attr, vertexInput );

	return VK_Exec_StoreSpecialPipeline( VK_SPECIAL_FOG, target,
			VK_Exec_CreatePipeline( vkExec.fogVertModule, vkExec.fogFragModule,
				&vertexInput, GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
				vkExec.fogBlendPipelineLayout, false, false, target ) );
}

// blend-light pipelines (Phase G2): one per light-stage blend combination —
// GL_State( GLS_DEPTHMASK | stage->drawStateBits | GLS_DEPTHFUNC_EQUAL ),
// where only the blend factors are pipeline-level state
VkPipeline VK_Exec_BlendLightPipeline( int stateBits ) {
	const int pipelineBits = stateBits & ( GLS_ALPHA_COVERAGE | GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS
			| GLS_COLORMASK | GLS_ALPHAMASK );
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();

	for ( int i = 0; i < vkExec.numBlendLightPipelines; i++ ) {
		if ( vkExec.blendLightPipelines[ i ].stateBits == pipelineBits
				&& VK_Exec_PipelineTargetsMatch( vkExec.blendLightPipelines[ i ].target, target ) ) {
			return vkExec.blendLightPipelines[ i ].pipeline;
		}
	}
	if ( vkExec.blendLightVertModule == VK_NULL_HANDLE || vkExec.blendLightFragModule == VK_NULL_HANDLE
			|| vkExec.fogBlendPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( vkExec.numBlendLightPipelines >= VK_MAX_BLEND_LIGHT_PIPELINES ) {
		VK_Exec_PipelineSetFull( "blend-light" );
		common->Warning( "Vulkan: blend-light pipeline cache exhausted" );
		// The requested blend/color-mask key has no exact pipeline.  Returning
		// an arbitrary cached variant would corrupt the sealed light-stage
		// contract; shared preflight must reject the complete view instead.
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription binding;
	VkVertexInputAttributeDescription attr;
	VkPipelineVertexInputStateCreateInfo vertexInput;
	VK_Exec_PositionVertexInput( binding, attr, vertexInput );

	VkPipeline pipeline = VK_Exec_CreatePipeline( vkExec.blendLightVertModule, vkExec.blendLightFragModule,
			&vertexInput, pipelineBits, vkExec.fogBlendPipelineLayout, false, false, target );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkExec.blendLightPipelines[ vkExec.numBlendLightPipelines ].stateBits = pipelineBits;
	vkExec.blendLightPipelines[ vkExec.numBlendLightPipelines ].target = target;
	vkExec.blendLightPipelines[ vkExec.numBlendLightPipelines ].pipeline = pipeline;
	vkExec.numBlendLightPipelines++;
	return pipeline;
}

VkPipelineLayout VK_Exec_FogBlendPipelineLayout( void ) {
	return vkExec.fogBlendPipelineLayout;
}

/*
====================
Descriptors
====================
*/
bool VK_Exec_PBRDescriptorCheckpoint() {
	if ( vkPBRDescriptorCheckpoint.active || !vkExec.frameOpen
			|| vkExec.frameSlot < 0 || vkExec.frameSlot >= VK_FRAMES_IN_FLIGHT
			|| vkExec.descriptorPool == VK_NULL_HANDLE ) {
		return false;
	}
	vkPBRDescriptorCheckpoint.slot = vkExec.frameSlot;
	vkPBRDescriptorCheckpoint.retiredCount = vkExec.numRetiredSets[ vkExec.frameSlot ];
	vkPBRDescriptorCheckpoint.allocatedCount = 0;
	memcpy( vkPBRDescriptorCheckpoint.cache, vkExec.descriptorCache, sizeof( vkExec.descriptorCache ) );
	memcpy( vkPBRDescriptorCheckpoint.retired, vkExec.retiredSets[ vkExec.frameSlot ],
		sizeof( vkPBRDescriptorCheckpoint.retired ) );
	vkPBRDescriptorCheckpoint.active = true;
	return true;
}

int VK_Exec_PBRDescriptorRestore() {
	if ( !vkPBRDescriptorCheckpoint.active ) {
		return 0;
	}
	const int count = vkPBRDescriptorCheckpoint.allocatedCount;
	if ( count > 0 ) {
		vkFreeDescriptorSets( vkCtx.device, vkExec.descriptorPool, uint32_t( count ),
			vkPBRDescriptorCheckpoint.allocated );
	}
	memcpy( vkExec.descriptorCache, vkPBRDescriptorCheckpoint.cache, sizeof( vkExec.descriptorCache ) );
	const int slot = vkPBRDescriptorCheckpoint.slot;
	vkExec.numRetiredSets[ slot ] = vkPBRDescriptorCheckpoint.retiredCount;
	memcpy( vkExec.retiredSets[ slot ], vkPBRDescriptorCheckpoint.retired,
		sizeof( vkPBRDescriptorCheckpoint.retired ) );
	vkPBRDescriptorCheckpoint.active = false;
	return count;
}

void VK_Exec_PBRDescriptorCommit() {
	vkPBRDescriptorCheckpoint.active = false;
}

static VkDescriptorSet VK_GuiExecutor_GetImageDescriptor( unsigned int texnum, bool require2D = false ) {
	if ( texnum >= sizeof( vkExec.descriptorCache )
			/ sizeof( vkExec.descriptorCache[0] ) ) {
		return VK_NULL_HANDLE;
	}
	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry == NULL || entry->view == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	if ( require2D && entry->isCube ) {
		return VK_NULL_HANDLE;
	}
	// Every shader behind this cache samples 2D or cube
	// images; a volume or array reaches only authored material programs.
	if ( entry->viewType == VK_IMAGE_VIEW_TYPE_3D || entry->viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY ) {
		return VK_NULL_HANDLE;
	}

	vkDescriptorCacheEntry_t &cached = vkExec.descriptorCache[ texnum ];
	if ( cached.set != VK_NULL_HANDLE && cached.generation == entry->generation ) {
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.descriptorHits; }
		return cached.set;
	}

	// A generation bump can occur mid-frame when a feedback image is resized
	// or re-backed. Already-recorded draws may still reference the old set, so
	// allocate a fresh one and retire the old set with this recording slot.
	if ( cached.set != VK_NULL_HANDLE ) {
		if ( vkExec.numRetiredSets[ vkExec.frameSlot ] >= VK_MAX_RETIRED_SETS ) {
			static bool warnedRetiredSetOverflow = false;
			if ( !warnedRetiredSetOverflow ) {
				warnedRetiredSetOverflow = true;
				common->Warning( "Vulkan: descriptor retirement budget exhausted; image draw skipped" );
			}
			return VK_NULL_HANDLE;
		}
		vkExec.retiredSets[ vkExec.frameSlot ]
				[ vkExec.numRetiredSets[ vkExec.frameSlot ]++ ] = cached.set;
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.descriptorRetirements; }
		cached.set = VK_NULL_HANDLE;
	}

	if ( cached.set == VK_NULL_HANDLE ) {
		if ( vkPBRDescriptorCheckpoint.active && vkPBRDescriptorCheckpoint.allocatedCount
				>= VK_MAX_IMAGES + VK_MAX_RETIRED_SETS ) {
			return VK_NULL_HANDLE;
		}
		VkDescriptorSetAllocateInfo dsai;
		memset( &dsai, 0, sizeof( dsai ) );
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkExec.descriptorPool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &vkExec.setLayout;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, &cached.set ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: descriptor set allocation failed" );
			cached.set = VK_NULL_HANDLE;
			return VK_NULL_HANDLE;
		}
		if ( vkPBRDescriptorCheckpoint.active ) {
			vkPBRDescriptorCheckpoint.allocated[ vkPBRDescriptorCheckpoint.allocatedCount++ ] = cached.set;
		}
	}

	VkDescriptorImageInfo imageInfo;
	memset( &imageInfo, 0, sizeof( imageInfo ) );
	imageInfo.sampler = entry->sampler;
	imageInfo.imageView = entry->view;
	imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet write;
	memset( &write, 0, sizeof( write ) );
	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.dstSet = cached.set;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &imageInfo;
	vkUpdateDescriptorSets( vkCtx.device, 1, &write, 0, NULL );
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.descriptorUpdates; }

	cached.generation = entry->generation;
	return cached.set;
}

/*
====================
VK_GuiExecutor_GetResidentImageDescriptor

The OpenGL backend's idImage::Bind path loads purged images on demand. Vulkan
binds descriptors directly, so preserve that residency contract here before
looking up the image's device handle. This is required while a level load is
active: BeginLevelLoad deliberately purges non-persistent GUI images and the
loading GUI must be able to draw them before EndLevelLoad reloads map media.
====================
*/
static VkDescriptorSet VK_GuiExecutor_GetResidentImageDescriptor( idImage *image ) {
	if ( image == NULL ) {
		return VK_NULL_HANDLE;
	}
	if ( !image->IsLoaded() ) {
		image->ActuallyLoadImage( true );
	}
	if ( !image->IsLoaded() ) {
		return VK_NULL_HANDLE;
	}
	return VK_GuiExecutor_GetImageDescriptor( image->GetDeviceHandle() );
}

/*
====================
VK_GpuSkinning_DestroyResources
====================
*/
static void VK_GpuSkinning_DestroyResources( void ) {
	vkExec.gpuSkinningAvailable = false;
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		vkExec.gpuSkinningPipeline = VK_NULL_HANDLE;
		vkExec.gpuSkinningPipelineLayout = VK_NULL_HANDLE;
		vkExec.gpuSkinningSetLayout = VK_NULL_HANDLE;
		vkExec.gpuSkinningModule = VK_NULL_HANDLE;
		memset( vkExec.gpuSkinningSets, 0, sizeof( vkExec.gpuSkinningSets ) );
		return;
	}
	if ( vkExec.gpuSkinningPipeline != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkExec.gpuSkinningPipeline, NULL );
		vkExec.gpuSkinningPipeline = VK_NULL_HANDLE;
	}
	if ( vkExec.gpuSkinningPipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.gpuSkinningPipelineLayout, NULL );
		vkExec.gpuSkinningPipelineLayout = VK_NULL_HANDLE;
	}
	if ( vkExec.gpuSkinningSetLayout != VK_NULL_HANDLE ) {
		vkDestroyDescriptorSetLayout( vkCtx.device, vkExec.gpuSkinningSetLayout, NULL );
		vkExec.gpuSkinningSetLayout = VK_NULL_HANDLE;
	}
	if ( vkExec.gpuSkinningModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.gpuSkinningModule, NULL );
		vkExec.gpuSkinningModule = VK_NULL_HANDLE;
	}
	memset( vkExec.gpuSkinningSets, 0, sizeof( vkExec.gpuSkinningSets ) );
}

/*
====================
VK_GpuSkinning_InitResources

GPU skinning is optional. Any unsupported limit or object-creation failure
leaves the existing CPU deformation/cache path authoritative without taking
down the Vulkan renderer.
====================
*/
static bool VK_GpuSkinning_InitResources( void ) {
	VK_GpuSkinning_DestroyResources();

	const VkPhysicalDeviceLimits &limits = vkCtx.deviceProperties.limits;
	if ( sizeof( idDrawVert ) != 64
			|| offsetof( idDrawVert, xyz ) != 0
			|| offsetof( idDrawVert, color ) != 12
			|| offsetof( idDrawVert, normal ) != 16
			|| offsetof( idDrawVert, color2 ) != 28
			|| offsetof( idDrawVert, tangents ) != 32
			|| offsetof( idDrawVert, st ) != 56
			|| sizeof( gpuSkinningVertex_t ) != 32
			|| offsetof( gpuSkinningVertex_t, jointIndices ) != 0
			|| offsetof( gpuSkinningVertex_t, jointWeights ) != 16
			|| limits.maxStorageBufferRange < static_cast<uint32_t>( VK_VERTEX_RING_BYTES )
			|| limits.maxPushConstantsSize < sizeof( vkGpuSkinningPushConstants_t )
			|| limits.maxComputeWorkGroupInvocations < VK_GPU_SKINNING_WORKGROUP_SIZE
			|| limits.maxComputeWorkGroupSize[ 0 ] < VK_GPU_SKINNING_WORKGROUP_SIZE ) {
		common->Warning( "Vulkan: GPU skinning unavailable because device/ABI limits are insufficient" );
		return false;
	}

	VkShaderModuleCreateInfo smci;
	memset( &smci, 0, sizeof( smci ) );
	smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smci.codeSize = vk_gpu_skinning_comp_spv_size;
	smci.pCode = reinterpret_cast<const uint32_t *>( vk_gpu_skinning_comp_spv );
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
			&vkExec.gpuSkinningModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: GPU skinning compute shader module creation failed" );
		VK_GpuSkinning_DestroyResources();
		return false;
	}

	VkDescriptorSetLayoutBinding bindings[ 4 ];
	memset( bindings, 0, sizeof( bindings ) );
	for ( uint32_t binding = 0; binding < 4; ++binding ) {
		bindings[ binding ].binding = binding;
		bindings[ binding ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		bindings[ binding ].descriptorCount = 1;
		bindings[ binding ].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}
	VkDescriptorSetLayoutCreateInfo dslci;
	memset( &dslci, 0, sizeof( dslci ) );
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 4;
	dslci.pBindings = bindings;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL,
			&vkExec.gpuSkinningSetLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: GPU skinning descriptor layout creation failed" );
		VK_GpuSkinning_DestroyResources();
		return false;
	}

	VkPushConstantRange pushRange;
	memset( &pushRange, 0, sizeof( pushRange ) );
	pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	pushRange.size = sizeof( vkGpuSkinningPushConstants_t );
	VkPipelineLayoutCreateInfo plci;
	memset( &plci, 0, sizeof( plci ) );
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &vkExec.gpuSkinningSetLayout;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pushRange;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL,
			&vkExec.gpuSkinningPipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: GPU skinning pipeline layout creation failed" );
		VK_GpuSkinning_DestroyResources();
		return false;
	}

	VkPipelineShaderStageCreateInfo stage;
	memset( &stage, 0, sizeof( stage ) );
	stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	stage.module = vkExec.gpuSkinningModule;
	stage.pName = "main";
	VkComputePipelineCreateInfo cpci;
	memset( &cpci, 0, sizeof( cpci ) );
	cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
	cpci.stage = stage;
	cpci.layout = vkExec.gpuSkinningPipelineLayout;
	const std::chrono::steady_clock::time_point createStart = std::chrono::steady_clock::now();
	const VkResult createResult = vkCreateComputePipelines( vkCtx.device, vkCtx.pipelineCache,
			1, &cpci, NULL, &vkExec.gpuSkinningPipeline );
	VK_Device_RecordPipelineCreation( static_cast<uint64>(
			std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - createStart ).count() ) );
	if ( createResult != VK_SUCCESS ) {
		common->Warning( "Vulkan: GPU skinning compute pipeline creation failed" );
		VK_GpuSkinning_DestroyResources();
		return false;
	}

	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; ++slot ) {
		VkDescriptorSetAllocateInfo dsai;
		memset( &dsai, 0, sizeof( dsai ) );
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkExec.descriptorPool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &vkExec.gpuSkinningSetLayout;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai,
				&vkExec.gpuSkinningSets[ slot ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: GPU skinning frame descriptor allocation failed" );
			VK_GpuSkinning_DestroyResources();
			return false;
		}

		VkDescriptorBufferInfo bufferInfos[ 4 ];
		VkWriteDescriptorSet writes[ 4 ];
		memset( bufferInfos, 0, sizeof( bufferInfos ) );
		memset( writes, 0, sizeof( writes ) );
		for ( uint32_t binding = 0; binding < 4; ++binding ) {
			bufferInfos[ binding ].buffer = vkExec.vertexRings[ slot ].buffer;
			bufferInfos[ binding ].range = static_cast<VkDeviceSize>(
					vkExec.vertexRings[ slot ].capacity );
			writes[ binding ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ binding ].dstSet = vkExec.gpuSkinningSets[ slot ];
			writes[ binding ].dstBinding = binding;
			writes[ binding ].descriptorCount = 1;
			writes[ binding ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[ binding ].pBufferInfo = &bufferInfos[ binding ];
		}
		vkUpdateDescriptorSets( vkCtx.device, 4, writes, 0, NULL );
	}

	vkExec.gpuSkinningAvailable = true;
	common->Printf( "Vulkan: GPU skinning compute initialized\n" );
	return true;
}

static void VK_GpuSkinning_BindVertexRingDescriptor( int slot ) {
	if ( !vkExec.gpuSkinningAvailable || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT
			|| vkExec.gpuSkinningSets[ slot ] == VK_NULL_HANDLE
			|| vkExec.vertexRings[ slot ].buffer == VK_NULL_HANDLE ) {
		return;
	}
	VkDescriptorBufferInfo bufferInfos[ 4 ];
	VkWriteDescriptorSet writes[ 4 ];
	memset( bufferInfos, 0, sizeof( bufferInfos ) );
	memset( writes, 0, sizeof( writes ) );
	for ( uint32_t binding = 0; binding < 4; ++binding ) {
		bufferInfos[ binding ].buffer = vkExec.vertexRings[ slot ].buffer;
		bufferInfos[ binding ].range = static_cast<VkDeviceSize>(
				vkExec.vertexRings[ slot ].capacity );
		writes[ binding ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ binding ].dstSet = vkExec.gpuSkinningSets[ slot ];
		writes[ binding ].dstBinding = binding;
		writes[ binding ].descriptorCount = 1;
		writes[ binding ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[ binding ].pBufferInfo = &bufferInfos[ binding ];
	}
	vkUpdateDescriptorSets( vkCtx.device, 4, writes, 0, NULL );
}

static void VK_Ring_MaybeGrowVertexRing( int slot ) {
	vkRing_t &ring = vkExec.vertexRings[ slot ];
	if ( !ring.growRequested || ring.capacity >= VK_VERTEX_RING_BYTES ) {
		ring.growRequested = false;
		return;
	}
	ring.growRequested = false;
	const uint64_t maxAllowed = vkExec.gpuSkinningAvailable
			? Min( static_cast<uint64_t>( VK_VERTEX_RING_BYTES ),
					static_cast<uint64_t>( vkCtx.deviceProperties.limits.maxStorageBufferRange ) )
			: static_cast<uint64_t>( VK_VERTEX_RING_BYTES );
	const int nextCapacity = static_cast<int>( Min( maxAllowed, static_cast<uint64_t>( ring.capacity ) * 2 ) );
	if ( nextCapacity <= ring.capacity ) {
		return;
	}
	vkRing_t grown;
	memset( &grown, 0, sizeof( grown ) );
	if ( !VK_Ring_Create( grown, nextCapacity,
			VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT ) ) {
		return;
	}
	const int prevOverflowFrames = ring.overflowFrames;
	const char *prevLabel = ring.label;
	if ( ring.buffer != VK_NULL_HANDLE ) {
		vmaDestroyBuffer( vkCtx.allocator, ring.buffer, ring.allocation );
	}
	ring = grown;
	ring.overflowFrames = prevOverflowFrames;
	ring.label = prevLabel;
	VK_GpuSkinning_BindVertexRingDescriptor( slot );
	common->Printf( "Vulkan: grew frame slot %d vertex ring to %d MiB\n", slot, nextCapacity / ( 1024 * 1024 ) );
}

static void VK_Ring_MaybeGrowIndexRing( int slot ) {
	vkRing_t &ring = vkExec.indexRings[ slot ];
	if ( !ring.growRequested || ring.capacity >= VK_INDEX_RING_BYTES ) {
		ring.growRequested = false;
		return;
	}
	ring.growRequested = false;
	const int nextCapacity = static_cast<int>( Min(
			static_cast<uint64_t>( VK_INDEX_RING_BYTES ),
			static_cast<uint64_t>( ring.capacity ) * 2 ) );
	if ( nextCapacity <= ring.capacity ) {
		return;
	}
	vkRing_t grown;
	memset( &grown, 0, sizeof( grown ) );
	if ( !VK_Ring_Create( grown, nextCapacity, VK_BUFFER_USAGE_INDEX_BUFFER_BIT ) ) {
		return;
	}
	const int prevOverflowFrames = ring.overflowFrames;
	const char *prevLabel = ring.label;
	if ( ring.buffer != VK_NULL_HANDLE ) {
		vmaDestroyBuffer( vkCtx.allocator, ring.buffer, ring.allocation );
	}
	ring = grown;
	ring.overflowFrames = prevOverflowFrames;
	ring.label = prevLabel;
	common->Printf( "Vulkan: grew frame slot %d index ring to %d MiB\n", slot, nextCapacity / ( 1024 * 1024 ) );
}

/*
====================
Init / Shutdown
====================
*/
void VK_GuiExecutor_Shutdown( void );

class vkGuiExecutorInitGuard_t {
public:
	vkGuiExecutorInitGuard_t() : committed( false ) {
	}

	~vkGuiExecutorInitGuard_t() {
		if ( !committed ) {
			VK_GuiExecutor_Shutdown();
		}
	}

	void Commit( void ) {
		committed = true;
	}

private:
	bool committed;
};

static bool VK_GuiExecutor_Init( void ) {
	if ( vkExec.initialized ) {
		return true;
	}
	memset( &vkResourceProfile, 0, sizeof( vkResourceProfile ) );
	memset( &vkExec, 0, sizeof( vkExec ) );
	vkGuiExecutorInitGuard_t initGuard;
	if ( vkCtx.deviceProperties.limits.maxUniformBufferRange
				< VK_SHADOW_UNIFORM_SLICE_BYTES
			|| VK_Exec_UniformSliceAlignment( VK_UNIFORM_SLICE_BYTES ) == 0
			|| VK_Exec_UniformSliceAlignment(
					VK_SHADOW_UNIFORM_SLICE_BYTES ) == 0 ) {
		common->Warning(
				"Vulkan: dynamic uniform limits cannot represent shadow receiver blocks" );
		return false;
	}

	VkShaderModuleCreateInfo smci;
	memset( &smci, 0, sizeof( smci ) );
	smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	smci.codeSize = vk_gui_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_gui_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.vertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: GUI vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_gui_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_gui_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.fragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: GUI fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_screen_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_screen_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.screenVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: screen vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_screen_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_screen_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.screenFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: screen fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_temporal_resolve_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_temporal_resolve_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
			&vkExec.temporalResolveVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: temporal resolve vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_temporal_resolve_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_temporal_resolve_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
			&vkExec.temporalResolveFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: temporal resolve fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_scene_scale_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_scene_scale_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
			&vkExec.sceneScaleFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: scene scale fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_sky_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_sky_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.skyVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: sky vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_sky_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_sky_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.skyFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: sky fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_environment_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_environment_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.envVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: environment vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_environment_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_environment_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.envFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: environment fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_bumpy_environment_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_bumpy_environment_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.bumpyEnvVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: bumpy-environment vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_bumpy_environment_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_bumpy_environment_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.bumpyEnvFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: bumpy-environment fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_heathaze_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_heathaze_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.heatHazeVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: heat-haze vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_heathaze_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_heathaze_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.heatHazeFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: heat-haze fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_heathaze_mask_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_heathaze_mask_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.heatHazeMaskFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: masked heat-haze fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_heathaze_vertex_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_heathaze_vertex_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.heatHazeVertexVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: vertex-colored heat-haze vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_heathaze_mask_vertex_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_heathaze_mask_vertex_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.heatHazeMaskVertexFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: vertex-colored heat-haze fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_monochrome_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_monochrome_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.monochromeVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: monochrome compatibility vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_monochrome_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_monochrome_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.monochromeFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: monochrome compatibility fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_glasswarp_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_glasswarp_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.glassWarpVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: glass-warp vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_glasswarp_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_glasswarp_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.glassWarpFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: glass-warp fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_refractive_glass_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_refractive_glass_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
			&vkExec.refractiveGlassVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: refractive-glass vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_refractive_glass_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_refractive_glass_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
			&vkExec.refractiveGlassFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: refractive-glass fragment shader module creation failed" );
		return false;
	}

	struct embeddedMaterialProgram_t {
		vkGLSLProgramFamily_t family;
		const unsigned char *vertCode;
		unsigned int vertSize;
		const unsigned char *fragCode;
		unsigned int fragSize;
		const char *name;
	};
	static const embeddedMaterialProgram_t materialPrograms[] = {
		{ VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT,
			vk_material_displacement_vert_spv, vk_material_displacement_vert_spv_size,
			vk_material_displacement_frag_spv, vk_material_displacement_frag_spv_size,
			"Displacement" },
		{ VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_TWO_STAGE,
			vk_material_displacement_two_stage_vert_spv, vk_material_displacement_two_stage_vert_spv_size,
			vk_material_displacement_two_stage_frag_spv, vk_material_displacement_two_stage_frag_spv_size,
			"DisplacementTwoStage" },
		{ VK_GLSL_PROGRAM_FAMILY_GHOST_PULLING,
			vk_material_ghost_pulling_vert_spv, vk_material_ghost_pulling_vert_spv_size,
			vk_material_ghost_pulling_frag_spv, vk_material_ghost_pulling_frag_spv_size,
			"GhostPulling" },
		{ VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT2,
			vk_material_displacement2_vert_spv, vk_material_displacement2_vert_spv_size,
			vk_material_displacement2_frag_spv, vk_material_displacement2_frag_spv_size,
			"Displacement2" },
		{ VK_GLSL_PROGRAM_FAMILY_MULTIPLY_BLEND,
			vk_material_multiply_blend_vert_spv, vk_material_multiply_blend_vert_spv_size,
			vk_material_multiply_blend_frag_spv, vk_material_multiply_blend_frag_spv_size,
			"MultiplyBlend" },
		{ VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_CUBE,
			vk_material_displacement_cube_vert_spv, vk_material_displacement_cube_vert_spv_size,
			vk_material_displacement_cube_frag_spv, vk_material_displacement_cube_frag_spv_size,
			"DisplacementCube" },
		{ VK_GLSL_PROGRAM_FAMILY_SNIPER_STRETCH2,
			vk_material_sniper_stretch2_vert_spv, vk_material_sniper_stretch2_vert_spv_size,
			vk_material_sniper_stretch2_frag_spv, vk_material_sniper_stretch2_frag_spv_size,
			"SniperStretch2" },
		{ VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE,
			vk_material_depth_texture_vert_spv, vk_material_depth_texture_vert_spv_size,
			vk_material_depth_texture_frag_spv, vk_material_depth_texture_frag_spv_size,
			"DepthTexture" },
		{ VK_GLSL_PROGRAM_FAMILY_BLUR,
			vk_material_blur_vert_spv, vk_material_blur_vert_spv_size,
			vk_material_blur_frag_spv, vk_material_blur_frag_spv_size,
			"Blur" },
		{ VK_GLSL_PROGRAM_FAMILY_MEDLABS,
			vk_material_medlabs_vert_spv, vk_material_medlabs_vert_spv_size,
			vk_material_medlabs_frag_spv, vk_material_medlabs_frag_spv_size,
			"MedLabs" },
		{ VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE2,
			vk_material_depth_texture2_vert_spv, vk_material_depth_texture2_vert_spv_size,
			vk_material_depth_texture2_frag_spv, vk_material_depth_texture2_frag_spv_size,
			"DepthTexture2" },
		{ VK_GLSL_PROGRAM_FAMILY_AL,
			vk_material_al_vert_spv, vk_material_al_vert_spv_size,
			vk_material_al_frag_spv, vk_material_al_frag_spv_size,
			"AL" },
		{ VK_GLSL_PROGRAM_FAMILY_WATER,
			vk_material_water_vert_spv, vk_material_water_vert_spv_size,
			vk_material_water_frag_spv, vk_material_water_frag_spv_size,
			"Water" },
		{ VK_GLSL_PROGRAM_FAMILY_DEPTH_AWARE_BLUR,
			vk_material_depth_aware_blur_vert_spv, vk_material_depth_aware_blur_vert_spv_size,
			vk_material_depth_aware_blur_frag_spv, vk_material_depth_aware_blur_frag_spv_size,
			"depth-aware blur" },
		{ VK_GLSL_PROGRAM_FAMILY_SMAA_EDGE,
			vk_material_smaa_edge_vert_spv, vk_material_smaa_edge_vert_spv_size,
			vk_material_smaa_edge_frag_spv, vk_material_smaa_edge_frag_spv_size,
			"SMAA edge" },
		{ VK_GLSL_PROGRAM_FAMILY_SMAA_WEIGHTS,
			vk_material_smaa_weights_vert_spv, vk_material_smaa_weights_vert_spv_size,
			vk_material_smaa_weights_frag_spv, vk_material_smaa_weights_frag_spv_size,
			"SMAA weights" },
		{ VK_GLSL_PROGRAM_FAMILY_SMAA_BLEND,
			vk_material_smaa_blend_vert_spv, vk_material_smaa_blend_vert_spv_size,
			vk_material_smaa_blend_frag_spv, vk_material_smaa_blend_frag_spv_size,
			"SMAA blend" },
	};
	const int numMaterialPrograms =
			(int)( sizeof( materialPrograms ) / sizeof( materialPrograms[ 0 ] ) );
	for ( int i = 0; i < numMaterialPrograms; i++ ) {
		const embeddedMaterialProgram_t &program = materialPrograms[ i ];
		smci.codeSize = program.vertSize;
		smci.pCode = (const uint32_t *)program.vertCode;
		if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
				&vkExec.glslMaterialVertModules[ program.family ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: %s material vertex shader module creation failed",
					program.name );
			return false;
		}
		smci.codeSize = program.fragSize;
		smci.pCode = (const uint32_t *)program.fragCode;
		if ( vkCreateShaderModule( vkCtx.device, &smci, NULL,
				&vkExec.glslMaterialFragModules[ program.family ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: %s material fragment shader module creation failed",
					program.name );
			return false;
		}
	}
	smci.codeSize = vk_interaction_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_interaction_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.interactionVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: interaction vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_interaction_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_interaction_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.interactionFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: interaction fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_pbr_probe_environment_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_pbr_probe_environment_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.probeEnvironmentFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: probe environment shader creation failed" );
		return false;
	}
	smci.codeSize = vk_pbr_baked_environment_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_pbr_baked_environment_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.bakedEnvironmentFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: baked environment shader creation failed" );
		return false;
	}
	smci.codeSize = vk_pbr_baked_probe_environment_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_pbr_baked_probe_environment_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.bakedProbeEnvironmentFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: baked probe environment shader creation failed" );
		return false;
	}
	smci.codeSize = vk_interaction_shadow_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_interaction_shadow_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.interactionShadowVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow interaction vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_interaction_shadow_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_interaction_shadow_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.interactionShadowFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow interaction fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_interaction_shadow_point_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_interaction_shadow_point_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.interactionShadowPointVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: point shadow interaction vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_interaction_shadow_point_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_interaction_shadow_point_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.interactionShadowPointFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: point shadow interaction fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_caster_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_caster_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.casterVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow caster vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_caster_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_caster_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.casterFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow caster fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_point_caster_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_point_caster_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.pointCasterVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: point shadow caster vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_point_caster_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_point_caster_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.pointCasterFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: point shadow caster fragment shader module creation failed" );
		return false;
	}
	// optional: the module declares a capability only the extension allows,
	// and a cube without it is drawn face by face
	vkExec.pointCasterLayeredVertModule = VK_NULL_HANDLE;
	if ( vkCtx.shaderViewportIndexLayer ) {
		smci.codeSize = vk_shadow_point_caster_layered_vert_spv_size;
		smci.pCode = (const uint32_t *)vk_shadow_point_caster_layered_vert_spv;
		if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.pointCasterLayeredVertModule ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: layered point shadow caster vertex shader module creation failed" );
			vkExec.pointCasterLayeredVertModule = VK_NULL_HANDLE;
		}
	}
	// translucent shadow moments (r_shadowMapTranslucentMoments): optional,
	// so a failure only leaves translucent casters on the binary path
	{
		const struct {
			const unsigned char *code;
			unsigned int size;
			VkShaderModule *module;
		} momentModules[] = {
			{ vk_shadow_moment_caster_vert_spv, vk_shadow_moment_caster_vert_spv_size, &vkExec.momentCasterVertModule },
			{ vk_shadow_moment_caster_frag_spv, vk_shadow_moment_caster_frag_spv_size, &vkExec.momentCasterFragModule },
			{ vk_shadow_point_moment_caster_vert_spv, vk_shadow_point_moment_caster_vert_spv_size, &vkExec.pointMomentCasterVertModule },
			{ vk_shadow_point_moment_caster_frag_spv, vk_shadow_point_moment_caster_frag_spv_size, &vkExec.pointMomentCasterFragModule },
		};
		for ( int i = 0; i < (int)( sizeof( momentModules ) / sizeof( momentModules[ 0 ] ) ); i++ ) {
			smci.codeSize = momentModules[ i ].size;
			smci.pCode = (const uint32_t *)momentModules[ i ].code;
			if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, momentModules[ i ].module ) != VK_SUCCESS ) {
				common->Warning( "Vulkan: translucent shadow moment shader module creation failed" );
				*momentModules[ i ].module = VK_NULL_HANDLE;
			}
		}
	}
	smci.codeSize = vk_shadow_volume_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_volume_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.stencilShadowVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: stencil shadow vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_volume_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_volume_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.stencilShadowFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: stencil shadow fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_debug_overlay_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_debug_overlay_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.shadowOverlayVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow overlay vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_debug_overlay_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_debug_overlay_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.shadowOverlayFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow overlay panel fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_debug_overlay_point_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_debug_overlay_point_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.shadowOverlayPointFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow overlay point panel fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_shadow_debug_overlay_text_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_shadow_debug_overlay_text_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.shadowOverlayTextFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow overlay text fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_fog_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_fog_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.fogVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: fog vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_fog_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_fog_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.fogFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: fog fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_blend_light_vert_spv_size;
	smci.pCode = (const uint32_t *)vk_blend_light_vert_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.blendLightVertModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: blend light vertex shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_blend_light_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_blend_light_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.blendLightFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: blend light fragment shader module creation failed" );
		return false;
	}
	smci.codeSize = vk_soft_particle_frag_spv_size;
	smci.pCode = (const uint32_t *)vk_soft_particle_frag_spv;
	if ( vkCreateShaderModule( vkCtx.device, &smci, NULL, &vkExec.softParticleFragModule ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: soft particle fragment shader module creation failed" );
		return false;
	}

	VkDescriptorSetLayoutBinding bindingInfo;
	memset( &bindingInfo, 0, sizeof( bindingInfo ) );
	bindingInfo.binding = 0;
	bindingInfo.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	bindingInfo.descriptorCount = 1;
	bindingInfo.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

	VkDescriptorSetLayoutCreateInfo dslci;
	memset( &dslci, 0, sizeof( dslci ) );
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 1;
	dslci.pBindings = &bindingInfo;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkExec.setLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: descriptor set layout creation failed" );
		return false;
	}

	// interaction block ring: one dynamic uniform buffer, both stages
	VkDescriptorSetLayoutBinding uboBindingInfo;
	memset( &uboBindingInfo, 0, sizeof( uboBindingInfo ) );
	uboBindingInfo.binding = 0;
	uboBindingInfo.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
	uboBindingInfo.descriptorCount = 1;
	uboBindingInfo.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	dslci.pBindings = &uboBindingInfo;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkExec.uboSetLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: uniform descriptor set layout creation failed" );
		return false;
	}

	// shadow receiver set: compare sampler, per-space shadow block, and raw
	// depth sampler. Both sampler families are always valid so a cvar can
	// choose hardware or manual comparisons without a pipeline variant.
	// Bindings 3-5 are the translucent moment atlas (R, G, B), or a cleared
	// placeholder, and binding 6 is the 64x64 Void-and-Cluster blue-noise tile
	// (REN-17), so every binding is valid in every set as well.
	VkDescriptorSetLayoutBinding shadowBindings[ 7 ];
	memset( shadowBindings, 0, sizeof( shadowBindings ) );
	shadowBindings[ 0 ].binding = 0;
	shadowBindings[ 0 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	shadowBindings[ 0 ].descriptorCount = 1;
	shadowBindings[ 0 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	shadowBindings[ 1 ].binding = 1;
	shadowBindings[ 1 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
	shadowBindings[ 1 ].descriptorCount = 1;
	shadowBindings[ 1 ].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	shadowBindings[ 2 ].binding = 2;
	shadowBindings[ 2 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	shadowBindings[ 2 ].descriptorCount = 1;
	shadowBindings[ 2 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	for ( int momentBinding = 3; momentBinding < 6; momentBinding++ ) {
		shadowBindings[ momentBinding ].binding = (uint32_t)momentBinding;
		shadowBindings[ momentBinding ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		shadowBindings[ momentBinding ].descriptorCount = 1;
		shadowBindings[ momentBinding ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	shadowBindings[ 6 ].binding = 6;
	shadowBindings[ 6 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	shadowBindings[ 6 ].descriptorCount = 1;
	shadowBindings[ 6 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	dslci.bindingCount = 7;
	dslci.pBindings = shadowBindings;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkExec.shadowSetLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow descriptor set layout creation failed" );
		return false;
	}
	dslci.bindingCount = 1;

	// Shadow-set budget: the atlas set plus scratch and identity-resident
	// point-cache cubes and resident projected tiles per frame slot. Each set
	// is six combined image samplers (compare, raw, three moment maps, blue
	// noise) plus one dynamic UBO.
	const int shadowSetBudget = ( 1 + VK_SHADOW_MAX_POINT_CUBES
			+ 2 * VK_SHADOW_MAX_CACHE_SLOTS ) * VK_FRAMES_IN_FLIGHT;
	const int composeSetBudget = VK_SHADOW_MAX_COMPOSE_TILES * VK_FRAMES_IN_FLIGHT;
	const int retiredSetBudget = VK_MAX_RETIRED_SETS * VK_FRAMES_IN_FLIGHT;
	VkDescriptorPoolSize poolSizes[ 3 ];
	poolSizes[ 0 ].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	// + the HDR output pass's composition set of each frame slot
	poolSizes[ 0 ].descriptorCount = VK_MAX_DESCRIPTOR_SETS + 6 * shadowSetBudget + retiredSetBudget
		+ VK_FRAMES_IN_FLIGHT;
	poolSizes[ 0 ].descriptorCount += 6 * composeSetBudget;
	poolSizes[ 1 ].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
	poolSizes[ 1 ].descriptorCount = VK_FRAMES_IN_FLIGHT + shadowSetBudget;
	poolSizes[ 1 ].descriptorCount += composeSetBudget;
	poolSizes[ 2 ].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	poolSizes[ 2 ].descriptorCount = 4 * VK_FRAMES_IN_FLIGHT;
	VkDescriptorPoolCreateInfo dpci;
	memset( &dpci, 0, sizeof( dpci ) );
	dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
	dpci.maxSets = VK_MAX_DESCRIPTOR_SETS + 3 * VK_FRAMES_IN_FLIGHT + shadowSetBudget + retiredSetBudget;
	dpci.maxSets += composeSetBudget;
	dpci.poolSizeCount = 3;
	dpci.pPoolSizes = poolSizes;
	if ( vkCreateDescriptorPool( vkCtx.device, &dpci, NULL, &vkExec.descriptorPool ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: descriptor pool creation failed" );
		return false;
	}

	VkPushConstantRange pushRange;
	pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	pushRange.offset = 0;
	pushRange.size = sizeof( vkGuiPushConstants_t );

	VkPipelineLayoutCreateInfo plci;
	memset( &plci, 0, sizeof( plci ) );
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &vkExec.setLayout;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pushRange;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkExec.pipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: pipeline layout creation failed" );
		return false;
	}

	// interaction layout: slots 0..5 reuse the per-image single-sampler
	// layout (cached per-image sets bind directly), slot 6 is the ring UBO;
	// the push range keeps the shared 128B block
	VkDescriptorSetLayout interactionSetLayouts[ 8 ];
	for ( int i = 0; i < 6; i++ ) {
		interactionSetLayouts[ i ] = vkExec.setLayout;
	}
	interactionSetLayouts[ 6 ] = vkExec.uboSetLayout;
	plci.setLayoutCount = 7;
	plci.pSetLayouts = interactionSetLayouts;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkExec.interactionPipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: interaction pipeline layout creation failed" );
		return false;
	}

	if ( !VK_Exec_BakedCreateLayout( interactionSetLayouts, plci ) ) { return false; }
	const VkDescriptorSetLayout probeSetLayout = VK_PBRProbes_CreateLayout();
	interactionSetLayouts[7] = probeSetLayout;
	if ( interactionSetLayouts[7] == VK_NULL_HANDLE ) { return false; }
	plci.setLayoutCount = 8;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkExec.probeEnvironmentPipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: probe environment pipeline layout creation failed" );
		return false;
	}

	// shadow-receiving interactions: the same seven slots plus set 7 (atlas
	// compare sampler + shadow block); dynamic offsets bind in set order,
	// so offset 0 = interaction slice, offset 1 = shadow slice
	interactionSetLayouts[ 7 ] = vkExec.shadowSetLayout;
	plci.setLayoutCount = 8;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkExec.shadowInteractionPipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow interaction pipeline layout creation failed" );
		return false;
	}
	if ( !VK_Exec_PBRBlendCreateLayout( interactionSetLayouts, probeSetLayout, plci ) ) {
		common->Warning( "Vulkan: PBR blend pipeline layout creation failed" );
		return false;
	}

	// r_shadowMapDebugOverlay: the shadow receiver set layout at slot 0, so
	// the published atlas set and any point cube set bind straight into the
	// overlay's panel pipelines. Its own smaller push range keeps every
	// overlay rectangle inside the guaranteed 128 bytes.
	VkPushConstantRange overlayPushRange;
	overlayPushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	overlayPushRange.offset = 0;
	overlayPushRange.size = sizeof( vkShadowOverlayPush_t );
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &vkExec.shadowSetLayout;
	plci.pPushConstantRanges = &overlayPushRange;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkExec.shadowOverlayPipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow overlay pipeline layout creation failed" );
		return false;
	}
	plci.pPushConstantRanges = &pushRange;

	// fog/blend lights (Phase G2): sets 0/1 reuse the per-image
	// single-sampler layout (fog binds _fog + _fogEnter, blend binds the
	// stage projection + falloff), set 2 is the ring UBO for the
	// blend-light block (the fog shaders bind only sets 0/1); the push
	// range keeps the shared 128B block
	VkDescriptorSetLayout fogBlendSetLayouts[ 3 ];
	fogBlendSetLayouts[ 0 ] = vkExec.setLayout;
	fogBlendSetLayouts[ 1 ] = vkExec.setLayout;
	fogBlendSetLayouts[ 2 ] = vkExec.uboSetLayout;
	plci.setLayoutCount = 3;
	plci.pSetLayouts = fogBlendSetLayouts;
	if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkExec.fogBlendPipelineLayout ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: fog/blend pipeline layout creation failed" );
		return false;
	}
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_PIPELINE_LAYOUT, (uint64_t)vkExec.pipelineLayout, "vk.guiPipelineLayout" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_PIPELINE_LAYOUT, (uint64_t)vkExec.interactionPipelineLayout, "vk.interactionPipelineLayout" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_PIPELINE_LAYOUT, (uint64_t)vkExec.probeEnvironmentPipelineLayout, "vk.probeEnvPipelineLayout" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_PIPELINE_LAYOUT, (uint64_t)vkExec.shadowInteractionPipelineLayout, "vk.shadowInteractionPipelineLayout" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_PIPELINE_LAYOUT, (uint64_t)vkExec.shadowOverlayPipelineLayout, "vk.shadowOverlayPipelineLayout" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_PIPELINE_LAYOUT, (uint64_t)vkExec.fogBlendPipelineLayout, "vk.fogBlendPipelineLayout" );

	const uint64_t initialPixels = static_cast<uint64_t>( vkCtx.swapchainExtent.width )
			* static_cast<uint64_t>( vkCtx.swapchainExtent.height );
	const int initialVertexRingBytes =
			( vkCtx.largeHostVisibleDeviceLocal && initialPixels > ( 2560ull * 1440ull ) )
			? VK_VERTEX_RING_4K_INITIAL_BYTES : VK_VERTEX_RING_INITIAL_BYTES;
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( !VK_Ring_Create( vkExec.vertexRings[ i ], initialVertexRingBytes,
				VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT )
				|| !VK_Ring_Create( vkExec.indexRings[ i ], VK_INDEX_RING_INITIAL_BYTES, VK_BUFFER_USAGE_INDEX_BUFFER_BIT )
				|| !VK_Ring_Create( vkExec.uniformRings[ i ], VK_UNIFORM_RING_BYTES, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT ) ) {
			return false;
		}

		// one descriptor set per slot, written once: dynamic offsets select
		// the 256B slice at bind time
		VkDescriptorSetAllocateInfo dsai;
		memset( &dsai, 0, sizeof( dsai ) );
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkExec.descriptorPool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &vkExec.uboSetLayout;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, &vkExec.uniformRingSets[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: uniform ring descriptor set allocation failed" );
			return false;
		}
		VkDescriptorBufferInfo bufferInfo;
		bufferInfo.buffer = vkExec.uniformRings[ i ].buffer;
		bufferInfo.offset = 0;
		bufferInfo.range = VK_UNIFORM_SLICE_BYTES;
		VkWriteDescriptorSet write;
		memset( &write, 0, sizeof( write ) );
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = vkExec.uniformRingSets[ i ];
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		write.pBufferInfo = &bufferInfo;
		vkUpdateDescriptorSets( vkCtx.device, 1, &write, 0, NULL );

		// shadow set per slot: the ring binding is written once here; the
		// atlas image binding is (re)written when the atlas is created
		dsai.pSetLayouts = &vkExec.shadowSetLayout;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, &vkExec.shadowSets[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: shadow descriptor set allocation failed" );
			return false;
		}
		bufferInfo.range = VK_SHADOW_UNIFORM_SLICE_BYTES;
		write.dstSet = vkExec.shadowSets[ i ];
		write.dstBinding = 1;
		vkUpdateDescriptorSets( vkCtx.device, 1, &write, 0, NULL );
	}

	// Optional: failures leave the authoritative CPU deformation/cache path in
	// place and do not prevent the Vulkan renderer from starting.
	if ( !VK_GpuSkinning_InitResources() ) {
		R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_BACKEND_UNAVAILABLE );
	}

	vkExec.pipelineTargetFormat = vkCtx.swapchainFormat;
	vkExec.clearColor[ 0 ] = 0.0f;
	vkExec.clearColor[ 1 ] = 0.0f;
	vkExec.clearColor[ 2 ] = 0.0f;
	vkExec.clearColor[ 3 ] = 1.0f;
	vkExec.temporalSceneFrame = -1;
	vkExec.temporalDirectHistoryFrame = -1;
	memset( vkExec.temporalDepthStamps, 0, sizeof( vkExec.temporalDepthStamps ) );
	vkExec.temporalDepthStampReplacement = 0;
	vkExec.temporalDirectHistoryGeneration =
		R_TemporalPresentation_HistoryGeneration();
	vkExec.temporalCaptureInvalidatedFrame = -1;
	vkExec.temporalSceneCompositeInvalidatedFrame = -1;
	vkExec.temporalHistoryGenerationSeen =
		R_TemporalPresentation_HistoryGeneration();
	if ( VK_Device_InjectStartupFailure( 4 ) ) {
		return false;
	}
	vkExec.initialized = true;
	initGuard.Commit();
	common->Printf( "Vulkan: GUI executor initialized\n" );
	return true;
}

static idCVar r_vkAsyncPipelineWarmup( "r_vkAsyncPipelineWarmup", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE,
	"pre-warm core Vulkan graphics pipelines on a background worker thread into a secondary VkPipelineCache and merge via vkMergePipelineCaches" );

struct vkAsyncPipelineWarmupState_t {
	std::thread			worker;
	std::mutex			mutex;
	std::atomic<bool>	cancel{ false };
	std::atomic<bool>	running{ false };
	std::atomic<bool>	ready{ false };
	VkPipelineCache		secondaryCache = VK_NULL_HANDLE;
	int					warmedCount = 0;
	int					elapsedMs = 0;
};
static vkAsyncPipelineWarmupState_t vkAsyncPipelineWarmup;

struct vkAsyncWarmupSnapshot_t {
	VkDevice			device;
	VkFormat			swapchainFormat;
	VkFormat			depthFormat;
	VkFormat			shadowDepthFormat;
	bool				shadowDepthHasStencil;
	VkShaderModule		vertModule;
	VkShaderModule		fragModule;
	VkShaderModule		skyVertModule;
	VkShaderModule		skyFragModule;
	VkShaderModule		interactionVertModule;
	VkShaderModule		interactionFragModule;
	VkShaderModule		interactionShadowVertModule;
	VkShaderModule		interactionShadowFragModule;
	VkShaderModule		interactionShadowPointVertModule;
	VkShaderModule		interactionShadowPointFragModule;
	VkShaderModule		casterVertModule;
	VkShaderModule		casterFragModule;
	VkShaderModule		pointCasterVertModule;
	VkShaderModule		pointCasterLayeredVertModule;
	VkShaderModule		pointCasterFragModule;
	VkShaderModule		stencilShadowVertModule;
	VkShaderModule		stencilShadowFragModule;
	VkShaderModule		fogVertModule;
	VkShaderModule		fogFragModule;
	VkShaderModule		blendLightVertModule;
	VkShaderModule		blendLightFragModule;
	VkPipelineLayout	pipelineLayout;
	VkPipelineLayout	interactionPipelineLayout;
	VkPipelineLayout	shadowInteractionPipelineLayout;
	VkPipelineLayout	fogBlendPipelineLayout;
	std::string			retainedBlurVertSrc;
	std::string			retainedBlurFragSrc;
};

static void VK_GuiExecutor_StartAsyncPipelineWarmup( void ) {
	if ( !r_vkAsyncPipelineWarmup.GetBool() || vkCtx.device == VK_NULL_HANDLE
			|| vkCtx.pipelineCache == VK_NULL_HANDLE || vkAsyncPipelineWarmup.running.load() ) {
		return;
	}
	if ( vkAsyncPipelineWarmup.worker.joinable() ) {
		vkAsyncPipelineWarmup.worker.join();
	}
	vkAsyncWarmupSnapshot_t snap = {};
	snap.device = vkCtx.device;
	snap.swapchainFormat = vkCtx.swapchainFormat;
	snap.depthFormat = vkCtx.depthFormat;
	snap.shadowDepthFormat = vkCtx.shadowDepthFormat;
	snap.shadowDepthHasStencil = vkCtx.shadowDepthHasStencil;
	snap.vertModule = vkExec.vertModule;
	snap.fragModule = vkExec.fragModule;
	snap.skyVertModule = vkExec.skyVertModule;
	snap.skyFragModule = vkExec.skyFragModule;
	snap.interactionVertModule = vkExec.interactionVertModule;
	snap.interactionFragModule = vkExec.interactionFragModule;
	snap.interactionShadowVertModule = vkExec.interactionShadowVertModule;
	snap.interactionShadowFragModule = vkExec.interactionShadowFragModule;
	snap.interactionShadowPointVertModule = vkExec.interactionShadowPointVertModule;
	snap.interactionShadowPointFragModule = vkExec.interactionShadowPointFragModule;
	snap.casterVertModule = vkExec.casterVertModule;
	snap.casterFragModule = vkExec.casterFragModule;
	snap.pointCasterVertModule = vkExec.pointCasterVertModule;
	snap.pointCasterLayeredVertModule = vkExec.pointCasterLayeredVertModule;
	snap.pointCasterFragModule = vkExec.pointCasterFragModule;
	snap.stencilShadowVertModule = vkExec.stencilShadowVertModule;
	snap.stencilShadowFragModule = vkExec.stencilShadowFragModule;
	snap.fogVertModule = vkExec.fogVertModule;
	snap.fogFragModule = vkExec.fogFragModule;
	snap.blendLightVertModule = vkExec.blendLightVertModule;
	snap.blendLightFragModule = vkExec.blendLightFragModule;
	snap.pipelineLayout = vkExec.pipelineLayout;
	snap.interactionPipelineLayout = vkExec.interactionPipelineLayout;
	snap.shadowInteractionPipelineLayout = vkExec.shadowInteractionPipelineLayout;
	snap.fogBlendPipelineLayout = vkExec.fogBlendPipelineLayout;
	{
		idStr vpPath, fpPath;
		(void)R_FindGLSLSourcePair( "glsl/retained_blur.glsl", vpPath, fpPath,
				snap.retainedBlurVertSrc, snap.retainedBlurFragSrc );
	}

	vkAsyncPipelineWarmup.cancel.store( false );
	vkAsyncPipelineWarmup.ready.store( false );
	vkAsyncPipelineWarmup.running.store( true );
	vkAsyncPipelineWarmup.worker = std::thread( [snap]() {
		const auto t0 = std::chrono::steady_clock::now();
		VkPipelineCacheCreateInfo pcci = {};
		pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
		VkPipelineCache localCache = VK_NULL_HANDLE;
		if ( vkCreatePipelineCache( snap.device, &pcci, NULL, &localCache ) != VK_SUCCESS ) {
			vkAsyncPipelineWarmup.running.store( false );
			return;
		}

		int built = 0;
		auto warmOne = [&]( VkShaderModule v, VkShaderModule f, const VkPipelineVertexInputStateCreateInfo *vi,
				int blendBits, VkPipelineLayout layout, bool depthOnly, bool colorWriteOff,
				const vkPipelineTarget_t &target ) {
			if ( vkAsyncPipelineWarmup.cancel.load( std::memory_order_relaxed ) ) {
				return;
			}
			if ( v == VK_NULL_HANDLE || f == VK_NULL_HANDLE || layout == VK_NULL_HANDLE ) {
				return;
			}
			VkPipeline pipe = VK_Exec_CreatePipeline( v, f, vi, blendBits, layout, depthOnly, colorWriteOff,
					target, false, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, VK_POLYGON_MODE_FILL, localCache );
			if ( pipe != VK_NULL_HANDLE ) {
				vkDestroyPipeline( snap.device, pipe, NULL );
				built++;
			}
		};

		// Main SDR swapchain/scene target
		vkPipelineTarget_t sceneTarget = {};
		sceneTarget.colorCount = 1;
		sceneTarget.colorFormats[ 0 ] = snap.swapchainFormat;
		sceneTarget.depthFormat = snap.depthFormat;
		sceneTarget.stencilFormat = snap.depthFormat;
		sceneTarget.samples = VK_SAMPLE_COUNT_1_BIT;

		// Interaction pipelines (classic, projected shadow, point shadow)
		{
			VkVertexInputBindingDescription binding;
			VkVertexInputAttributeDescription attrs[ 6 ];
			VkPipelineVertexInputStateCreateInfo vi;
			VK_Exec_InteractionVertexInput( binding, attrs, vi );
			const int addBlend = GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE;
			warmOne( snap.interactionVertModule, snap.interactionFragModule, &vi, addBlend, snap.interactionPipelineLayout, false, false, sceneTarget );
			warmOne( snap.interactionShadowVertModule, snap.interactionShadowFragModule, &vi, addBlend, snap.shadowInteractionPipelineLayout, false, false, sceneTarget );
			warmOne( snap.interactionShadowPointVertModule, snap.interactionShadowPointFragModule, &vi, addBlend, snap.shadowInteractionPipelineLayout, false, false, sceneTarget );
		}

		// Shadow-map casters (projected, point, layered point)
		if ( snap.shadowDepthFormat != VK_FORMAT_UNDEFINED ) {
			VkVertexInputBindingDescription binding;
			VkVertexInputAttributeDescription attrs[ 2 ];
			VkPipelineVertexInputStateCreateInfo vi;
			VK_Exec_CasterVertexInput( binding, attrs, vi );
			vkPipelineTarget_t casterTarget = {};
			casterTarget.depthFormat = snap.shadowDepthFormat;
			casterTarget.stencilFormat = snap.shadowDepthHasStencil ? snap.shadowDepthFormat : VK_FORMAT_UNDEFINED;
			casterTarget.samples = VK_SAMPLE_COUNT_1_BIT;
			warmOne( snap.casterVertModule, snap.casterFragModule, &vi, 0, snap.pipelineLayout, true, false, casterTarget );
			warmOne( snap.pointCasterVertModule, snap.pointCasterFragModule, &vi, 0, snap.pipelineLayout, true, false, casterTarget );
			warmOne( snap.pointCasterLayeredVertModule, snap.pointCasterFragModule, &vi, 0, snap.pipelineLayout, true, false, casterTarget );
		}

		// Stencil shadow volume pipeline
		{
			VkVertexInputBindingDescription binding = {};
			binding.stride = sizeof( shadowCache_t );
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			VkVertexInputAttributeDescription attr = {};
			attr.location = 0;
			attr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
			VkPipelineVertexInputStateCreateInfo vi = {};
			vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			vi.vertexBindingDescriptionCount = 1;
			vi.pVertexBindingDescriptions = &binding;
			vi.vertexAttributeDescriptionCount = 1;
			vi.pVertexAttributeDescriptions = &attr;
			warmOne( snap.stencilShadowVertModule, snap.stencilShadowFragModule, &vi, 0, snap.pipelineLayout, false, true, sceneTarget );
		}

		// Fog and blend-light pipelines
		{
			VkVertexInputBindingDescription binding;
			VkVertexInputAttributeDescription attr;
			VkPipelineVertexInputStateCreateInfo vi;
			VK_Exec_PositionVertexInput( binding, attr, vi );
			warmOne( snap.fogVertModule, snap.fogFragModule, &vi,
					GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
					snap.fogBlendPipelineLayout, false, false, sceneTarget );
			warmOne( snap.blendLightVertModule, snap.blendLightFragModule, &vi,
					GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
					snap.fogBlendPipelineLayout, false, false, sceneTarget );
		}

		// Common GUI/stage blends (opaque, alpha, additive, multiply)
		{
			VkVertexInputBindingDescription binding = {};
			binding.stride = sizeof( idDrawVert );
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			VkVertexInputAttributeDescription attrs[ 3 ] = {};
			attrs[ 0 ].location = 0; attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT; attrs[ 0 ].offset = 0;
			attrs[ 1 ].location = 1; attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM; attrs[ 1 ].offset = 12;
			attrs[ 2 ].location = 2; attrs[ 2 ].format = VK_FORMAT_R32G32_SFLOAT; attrs[ 2 ].offset = 56;
			VkPipelineVertexInputStateCreateInfo vi = {};
			vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			vi.vertexBindingDescriptionCount = 1;
			vi.pVertexBindingDescriptions = &binding;
			vi.vertexAttributeDescriptionCount = 3;
			vi.pVertexAttributeDescriptions = attrs;
			const int commonBlends[] = {
				0,
				GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
				GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
				GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO,
				GLS_COLORMASK | GLS_ALPHAMASK,
			};
			for ( int b : commonBlends ) {
				warmOne( snap.vertModule, snap.fragModule, &vi, b, snap.pipelineLayout, false, ( b == ( GLS_COLORMASK | GLS_ALPHAMASK ) ), sceneTarget );
			}

			// Retained UI offscreen layer target (RGBA8, lowerOrigin, no depth)
			vkPipelineTarget_t retainedTarget = {};
			retainedTarget.colorCount = 1;
			retainedTarget.colorFormats[ 0 ] = VK_FORMAT_R8G8B8A8_UNORM;
			retainedTarget.samples = VK_SAMPLE_COUNT_1_BIT;
			retainedTarget.lowerOrigin = true;
			const int retainedBlends[] = {
				0,
				GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
				GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA,
				GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE,
				GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO,
				GLS_SRCBLEND_ZERO | GLS_DSTBLEND_SRC_ALPHA,
			};
			for ( int b : retainedBlends ) {
				warmOne( snap.vertModule, snap.fragModule, &vi, b, snap.pipelineLayout, false, false, retainedTarget );
			}

			// HDR scene target (RGBA16F, lowerOrigin) for interaction + common stage blends
			vkPipelineTarget_t hdrTarget = {};
			hdrTarget.colorCount = 1;
			hdrTarget.colorFormats[ 0 ] = VK_FORMAT_R16G16B16A16_SFLOAT;
			hdrTarget.depthFormat = snap.depthFormat;
			hdrTarget.stencilFormat = snap.depthFormat;
			hdrTarget.samples = VK_SAMPLE_COUNT_1_BIT;
			hdrTarget.lowerOrigin = true;
			for ( int b : commonBlends ) {
				warmOne( snap.vertModule, snap.fragModule, &vi, b, snap.pipelineLayout, false, ( b == ( GLS_COLORMASK | GLS_ALPHAMASK ) ), hdrTarget );
			}
			{
				VkVertexInputBindingDescription interBinding;
				VkVertexInputAttributeDescription interAttrs[ 6 ];
				VkPipelineVertexInputStateCreateInfo interVi;
				VK_Exec_InteractionVertexInput( interBinding, interAttrs, interVi );
				const int addBlend = GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE;
				warmOne( snap.interactionVertModule, snap.interactionFragModule, &interVi, addBlend, snap.interactionPipelineLayout, false, false, hdrTarget );
				warmOne( snap.interactionShadowVertModule, snap.interactionShadowFragModule, &interVi, addBlend, snap.shadowInteractionPipelineLayout, false, false, hdrTarget );
				warmOne( snap.interactionShadowPointVertModule, snap.interactionShadowPointFragModule, &interVi, addBlend, snap.shadowInteractionPipelineLayout, false, false, hdrTarget );
			}

			// Warm retained scope blur and masked-resolve authored GLSL pipelines
			// into localCache so first zoom incurs zero GPU pipeline compilation.
			if ( !vkAsyncPipelineWarmup.cancel.load( std::memory_order_relaxed ) ) {
				VkDescriptorSetLayoutBinding uboBinding = {};
				uboBinding.descriptorCount = 1;
				uboBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
				uboBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
				VkDescriptorSetLayoutCreateInfo uboInfo = {};
				uboInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
				uboInfo.bindingCount = 1; uboInfo.pBindings = &uboBinding;
				VkDescriptorSetLayout tempUboLayout = VK_NULL_HANDLE;
				VkDescriptorSetLayout tempTexLayout = VK_NULL_HANDLE;
				VkPipelineLayout tempAuthoredLayout = VK_NULL_HANDLE;
				VkDescriptorSetLayoutBinding texBindings[ oq4material::MaxTextures ] = {};
				for ( int i = 0; i < oq4material::MaxTextures; ++i ) {
					texBindings[ i ].binding = i;
					texBindings[ i ].descriptorCount = 1;
					texBindings[ i ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					texBindings[ i ].stageFlags = uboBinding.stageFlags;
				}
				VkDescriptorSetLayoutCreateInfo texInfo = {};
				texInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
				texInfo.bindingCount = oq4material::MaxTextures; texInfo.pBindings = texBindings;
				if ( vkCreateDescriptorSetLayout( snap.device, &uboInfo, NULL, &tempUboLayout ) == VK_SUCCESS
						&& vkCreateDescriptorSetLayout( snap.device, &texInfo, NULL, &tempTexLayout ) == VK_SUCCESS ) {
					const VkDescriptorSetLayout setLayouts[ 2 ] = { tempUboLayout, tempTexLayout };
					VkPipelineLayoutCreateInfo plci = {};
					plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
					plci.setLayoutCount = 2; plci.pSetLayouts = setLayouts;
					if ( vkCreatePipelineLayout( snap.device, &plci, NULL, &tempAuthoredLayout ) == VK_SUCCESS ) {
						auto warmAuthored = [&]( const oq4material::CompileRequest &req, int blendBits,
								const vkPipelineTarget_t &targetA, const vkPipelineTarget_t *targetB ) {
							if ( vkAsyncPipelineWarmup.cancel.load( std::memory_order_relaxed ) ) { return; }
							oq4material::CompileResult compiled;
							if ( !oq4material::CompileGLSL( req, compiled ) ) { return; }
							VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
							VkShaderModuleCreateInfo smci = {};
							smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
							smci.codeSize = compiled.vertex.size() * sizeof( uint32_t );
							smci.pCode = compiled.vertex.data();
							if ( vkCreateShaderModule( snap.device, &smci, NULL, &vm ) == VK_SUCCESS ) {
								smci.codeSize = compiled.fragment.size() * sizeof( uint32_t );
								smci.pCode = compiled.fragment.data();
								if ( vkCreateShaderModule( snap.device, &smci, NULL, &fm ) == VK_SUCCESS ) {
									VkVertexInputBindingDescription ab = {};
									VkVertexInputAttributeDescription srcAttrs[ 6 ] = {}, dstAttrs[ 6 ] = {};
									VkPipelineVertexInputStateCreateInfo avi = {};
									VK_Exec_InteractionVertexInput( ab, srcAttrs, avi );
									int attrCount = 0;
									for ( int k = 0; k < 6; ++k ) {
										if ( ( compiled.vertexInputMask & ( 1u << srcAttrs[ k ].location ) ) != 0 ) {
											dstAttrs[ attrCount++ ] = srcAttrs[ k ];
										}
									}
									avi.vertexAttributeDescriptionCount = attrCount;
									avi.pVertexAttributeDescriptions = dstAttrs;
									warmOne( vm, fm, &avi, blendBits, tempAuthoredLayout, false, false, targetA );
									if ( targetB != NULL ) {
										warmOne( vm, fm, &avi, blendBits, tempAuthoredLayout, false, false, *targetB );
									}
									vkDestroyShaderModule( snap.device, fm, NULL );
								}
								vkDestroyShaderModule( snap.device, vm, NULL );
							}
						};
						if ( !snap.retainedBlurVertSrc.empty() && !snap.retainedBlurFragSrc.empty() ) {
							oq4material::CompileRequest blurReq;
							blurReq.vertexName = "glsl/retained_blur.glslvp";
							blurReq.fragmentName = "glsl/retained_blur.glslfp";
							blurReq.vertexSource = snap.retainedBlurVertSrc;
							blurReq.fragmentSource = snap.retainedBlurFragSrc;
							blurReq.parameters = { { "blur", 0, 4 } };
							blurReq.textures = { { "Source", 0, 0 } };
							warmAuthored( blurReq, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO, retainedTarget, &sceneTarget );
						}
						{
							oq4material::CompileRequest maskedReq;
							maskedReq.vertexName = "_retained/blurMaskedResolve.glslvp";
							maskedReq.fragmentName = "_retained/blurMaskedResolve.glslfp";
							maskedReq.vertexSource = RetainedBlurMaskedVertexSource;
							maskedReq.fragmentSource = RetainedBlurMaskedFragmentSource;
							maskedReq.parameters = { { "resolveParams", 0, 4 } };
							maskedReq.textures = { { "Source", 0, 0 }, { "Mask", 1, 0 } };
							warmAuthored( maskedReq, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA, sceneTarget, &retainedTarget );
						}
						vkDestroyPipelineLayout( snap.device, tempAuthoredLayout, NULL );
					}
				}
				if ( tempTexLayout != VK_NULL_HANDLE ) { vkDestroyDescriptorSetLayout( snap.device, tempTexLayout, NULL ); }
				if ( tempUboLayout != VK_NULL_HANDLE ) { vkDestroyDescriptorSetLayout( snap.device, tempUboLayout, NULL ); }
			}
		}
		// Sky/cube pipeline (sky.vert consumes location 0 xyz and location 1 vec3 direction, not location 2 UV)
		{
			VkVertexInputBindingDescription skyBinding = {};
			skyBinding.stride = sizeof( idDrawVert );
			skyBinding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			VkVertexInputAttributeDescription skyAttrs[ 2 ] = {};
			skyAttrs[ 0 ].location = 0; skyAttrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT; skyAttrs[ 0 ].offset = 0;
			skyAttrs[ 1 ].location = 1; skyAttrs[ 1 ].format = VK_FORMAT_R32G32B32_SFLOAT; skyAttrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, normal );
			VkPipelineVertexInputStateCreateInfo skyVi = {};
			skyVi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			skyVi.vertexBindingDescriptionCount = 1;
			skyVi.pVertexBindingDescriptions = &skyBinding;
			skyVi.vertexAttributeDescriptionCount = 2;
			skyVi.pVertexAttributeDescriptions = skyAttrs;
			warmOne( snap.skyVertModule, snap.skyFragModule, &skyVi, 0, snap.pipelineLayout, false, false, sceneTarget );
		}

		const int elapsedMs = static_cast<int>( std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now() - t0 ).count() );
		{
			std::lock_guard<std::mutex> lock( vkAsyncPipelineWarmup.mutex );
			vkAsyncPipelineWarmup.secondaryCache = localCache;
			vkAsyncPipelineWarmup.warmedCount = built;
			vkAsyncPipelineWarmup.elapsedMs = elapsedMs;
		}
		vkAsyncPipelineWarmup.ready.store( true, std::memory_order_release );
		vkAsyncPipelineWarmup.running.store( false, std::memory_order_release );
	} );
}

void VK_GuiExecutor_PollAsyncPipelineWarmup( void ) {
	if ( !vkAsyncPipelineWarmup.ready.load( std::memory_order_acquire ) ) {
		return;
	}
	VkPipelineCache cacheToMerge = VK_NULL_HANDLE;
	int warmedCount = 0;
	int elapsedMs = 0;
	{
		std::lock_guard<std::mutex> lock( vkAsyncPipelineWarmup.mutex );
		cacheToMerge = vkAsyncPipelineWarmup.secondaryCache;
		vkAsyncPipelineWarmup.secondaryCache = VK_NULL_HANDLE;
		warmedCount = vkAsyncPipelineWarmup.warmedCount;
		elapsedMs = vkAsyncPipelineWarmup.elapsedMs;
	}
	vkAsyncPipelineWarmup.ready.store( false, std::memory_order_release );
	if ( vkAsyncPipelineWarmup.worker.joinable() ) {
		vkAsyncPipelineWarmup.worker.join();
	}
	if ( cacheToMerge == VK_NULL_HANDLE ) {
		return;
	}
	if ( vkCtx.device != VK_NULL_HANDLE && vkCtx.pipelineCache != VK_NULL_HANDLE && warmedCount > 0 ) {
		const VkResult mergeRes = vkMergePipelineCaches( vkCtx.device, vkCtx.pipelineCache, 1, &cacheToMerge );
		if ( mergeRes == VK_SUCCESS ) {
			vkCtx.pipelineCreationsSincePersist += warmedCount;
			vkCtx.lastPipelineCreationMs = Sys_Milliseconds();
			common->Printf( "Vulkan: merged %d async pre-warmed pipelines into pipeline cache (%d msec background)\n",
					warmedCount, elapsedMs );
		}
	}
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		vkDestroyPipelineCache( vkCtx.device, cacheToMerge, NULL );
	}
}

void VK_GuiExecutor_StopAsyncPipelineWarmup( bool mergeBeforeStop ) {
	// The worker skips its remaining pipelines and still publishes what it
	// built, so a merging stop keeps the partial cache without waiting for
	// every compile.
	vkAsyncPipelineWarmup.cancel.store( true, std::memory_order_release );
	if ( vkAsyncPipelineWarmup.worker.joinable() ) {
		vkAsyncPipelineWarmup.worker.join();
	}
	vkAsyncPipelineWarmup.running.store( false, std::memory_order_release );
	if ( mergeBeforeStop ) {
		VK_GuiExecutor_PollAsyncPipelineWarmup();
	} else {
		VkPipelineCache cacheToDestroy = VK_NULL_HANDLE;
		{
			std::lock_guard<std::mutex> lock( vkAsyncPipelineWarmup.mutex );
			cacheToDestroy = vkAsyncPipelineWarmup.secondaryCache;
			vkAsyncPipelineWarmup.secondaryCache = VK_NULL_HANDLE;
		}
		vkAsyncPipelineWarmup.ready.store( false, std::memory_order_release );
		if ( cacheToDestroy != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
			vkDestroyPipelineCache( vkCtx.device, cacheToDestroy, NULL );
		}
	}
}

bool VK_GuiExecutor_PrepareStartup( void ) {
	if ( !vkCtx.initialized || !VK_GuiExecutor_Init() ) {
		return false;
	}
	VK_GuiExecutor_StartAsyncPipelineWarmup();
	return true;
}

void VK_GuiExecutor_Shutdown( void ) {
	VK_GuiExecutor_StopAsyncPipelineWarmup( false );
	vkPBRDescriptorCheckpoint.active = false;
	// the post/scene/debug passes free their render textures and shader
	// modules first; their pipelines are destroyed with the others below
	// (a pipeline outlives the modules it was built from)
	VK_HDRScene_Shutdown();
	VK_PostProcess_Shutdown();
	VK_Exec_ReleaseStencilReadbacks();
	VK_Exec_ReleaseHDRReadbacks();
	RB_ReleaseSavePreview();
	RB_ShutdownVideoCapture();
	for ( int i = 0; i < 2; ++i ) {
		if ( vkExec.temporalDirectHistoryRenderTextures[i] != NULL ) {
			delete vkExec.temporalDirectHistoryRenderTextures[i];
			vkExec.temporalDirectHistoryRenderTextures[i] = NULL;
		}
		vkExec.temporalDirectHistoryImages[i] = NULL;
		// the waiting VR eye's history
		delete vkDirectHistoryStoredSlot.renderTextures[i];
		vkDirectHistoryStoredSlot.renderTextures[i] = NULL;
		vkDirectHistoryStoredSlot.images[i] = NULL;
		vkDirectHistoryStoredSlot.storageGenerations[i] = 0;
	}
	vkDirectHistoryStoredSlot.width = vkDirectHistoryStoredSlot.height = 0;
	vkDirectHistoryStoredSlot.readIndex = 0;
	vkDirectHistoryStoredSlot.frame = -1;
	vkDirectHistoryStoredSlot.valid = false;
	if ( vkExec.temporalSceneRenderTexture != NULL ) {
		if ( backEnd.renderTexture == vkExec.temporalSceneRenderTexture ) {
			backEnd.renderTexture = NULL;
		}
		if ( backEnd.feedbackRenderTexture == vkExec.temporalSceneRenderTexture ) {
			backEnd.feedbackRenderTexture = NULL;
		}
		delete vkExec.temporalSceneRenderTexture;
		vkExec.temporalSceneRenderTexture = NULL;
	}
	vkExec.temporalSceneColorImage = NULL;
	vkExec.temporalSceneDepthImage = NULL;
	delete vkExec.temporalSceneResolveRenderTexture;
	vkExec.temporalSceneResolveRenderTexture = NULL;
	vkExec.temporalSceneResolveColorImage = NULL;
	vkExec.temporalSceneResolveDepthImage = NULL;
	delete vkExec.windowViewRenderTexture;
	vkExec.windowViewRenderTexture = NULL;
	delete vkExec.windowViewResolveRenderTexture;
	vkExec.windowViewResolveRenderTexture = NULL;
	vkExec.windowViewColorImage = NULL;
	vkExec.windowViewDepthImage = NULL;
	vkExec.windowViewResolveColorImage = NULL;
	vkExec.windowViewResolveDepthImage = NULL;
	vkExec.windowViewWidth = 0;
	vkExec.windowViewHeight = 0;
	vkExec.windowViewSamples = 0;
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		memset( &vkResourceProfile, 0, sizeof( vkResourceProfile ) );
		memset( &vkExec, 0, sizeof( vkExec ) );
		return;
	}
	VK_RayTracing_Shutdown();
	VK_ShadowMap_Shutdown();
	VK_GpuSkinning_DestroyResources();
	if ( vkExec.colorResolvePipeline != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkExec.colorResolvePipeline, NULL );
	}
	if ( vkExec.colorResolveVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.colorResolveVertModule, NULL );
	}
	if ( vkExec.colorResolveFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.colorResolveFragModule, NULL );
	}
	for ( int i = 0; i < vkExec.numPipelines; i++ ) {
		if ( vkExec.pipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.pipelines[ i ].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numScreenPipelines; i++ ) {
		if ( vkExec.screenPipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.screenPipelines[ i ].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numCubePipelines; i++ ) {
		if ( vkExec.cubePipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.cubePipelines[ i ].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numEnvPipelines; i++ ) {
		if ( vkExec.envPipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.envPipelines[ i ].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numProgramPipelines; i++ ) {
		if ( vkExec.programPipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.programPipelines[ i ].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numSpecialPipelines; i++ ) {
		if ( vkExec.specialPipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.specialPipelines[ i ].pipeline, NULL );
		}
	}
	for ( VkPipeline &pipeline : vkExec.casterPipeline ) {
		if ( pipeline != VK_NULL_HANDLE ) vkDestroyPipeline( vkCtx.device, pipeline, NULL );
		pipeline = VK_NULL_HANDLE;
	}
	for ( VkPipeline &pipeline : vkExec.pointCasterPipeline ) {
		if ( pipeline != VK_NULL_HANDLE ) vkDestroyPipeline( vkCtx.device, pipeline, NULL );
		pipeline = VK_NULL_HANDLE;
	}
	for ( VkPipeline &pipeline : vkExec.pointCasterLayeredPipeline ) {
		if ( pipeline != VK_NULL_HANDLE ) vkDestroyPipeline( vkCtx.device, pipeline, NULL );
		pipeline = VK_NULL_HANDLE;
	}
	if ( vkExec.momentCasterPipeline != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkExec.momentCasterPipeline, NULL );
	}
	if ( vkExec.pointMomentCasterPipeline != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkExec.pointMomentCasterPipeline, NULL );
	}
	for ( int i = 0; i < vkExec.numBlendLightPipelines; i++ ) {
		if ( vkExec.blendLightPipelines[ i ].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.blendLightPipelines[ i ].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numTemporalResolvePipelines; ++i ) {
		if ( vkExec.temporalResolvePipelines[i].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device,
				vkExec.temporalResolvePipelines[i].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numSceneScalePipelines; ++i ) {
		if ( vkExec.sceneScalePipelines[i].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device,
				vkExec.sceneScalePipelines[i].pipeline, NULL );
		}
	}
	for ( int i = 0; i < vkExec.numPostPipelines; ++i ) {
		if ( vkExec.postPipelines[i].pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.postPipelines[i].pipeline, NULL );
		}
	}
	vkExec.numPostPipelines = 0;
	if ( vkExec.displayColorPipeline != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkExec.displayColorPipeline, NULL );
	}
	for ( VkPipeline &pipeline : vkExec.displayColorVRPipelines ) {
		if ( pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, pipeline, NULL );
			pipeline = VK_NULL_HANDLE;
		}
	}
	vkExec.displayColorVRFormat = VK_FORMAT_UNDEFINED;
	if ( vkExec.displayColorFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.displayColorFragModule, NULL );
	}
	VK_HDROutput_Shutdown();
	if ( vkExec.pipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.pipelineLayout, NULL );
	}
	if ( vkExec.interactionPipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.interactionPipelineLayout, NULL );
	}
	if ( vkExec.probeEnvironmentPipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.probeEnvironmentPipelineLayout, NULL );
	}
	VK_Exec_PBRBlendShutdown();
	VK_Exec_BakedShutdown();
	VK_MaterialPrograms_Shutdown();
	VK_PBRProbes_Shutdown();
	if ( vkExec.shadowInteractionPipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.shadowInteractionPipelineLayout, NULL );
	}
	if ( vkExec.shadowOverlayPipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.shadowOverlayPipelineLayout, NULL );
	}
	if ( vkExec.fogBlendPipelineLayout != VK_NULL_HANDLE ) {
		vkDestroyPipelineLayout( vkCtx.device, vkExec.fogBlendPipelineLayout, NULL );
	}
	if ( vkExec.descriptorPool != VK_NULL_HANDLE ) {
		vkDestroyDescriptorPool( vkCtx.device, vkExec.descriptorPool, NULL );
	}
	if ( vkExec.setLayout != VK_NULL_HANDLE ) {
		vkDestroyDescriptorSetLayout( vkCtx.device, vkExec.setLayout, NULL );
	}
	if ( vkExec.uboSetLayout != VK_NULL_HANDLE ) {
		vkDestroyDescriptorSetLayout( vkCtx.device, vkExec.uboSetLayout, NULL );
	}
	if ( vkExec.shadowSetLayout != VK_NULL_HANDLE ) {
		vkDestroyDescriptorSetLayout( vkCtx.device, vkExec.shadowSetLayout, NULL );
	}
	if ( vkExec.vertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.vertModule, NULL );
	}
	if ( vkExec.fragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.fragModule, NULL );
	}
	if ( vkExec.screenVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.screenVertModule, NULL );
	}
	if ( vkExec.screenFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.screenFragModule, NULL );
	}
	if ( vkExec.temporalResolveVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device,
			vkExec.temporalResolveVertModule, NULL );
	}
	if ( vkExec.temporalResolveFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device,
			vkExec.temporalResolveFragModule, NULL );
	}
	if ( vkExec.sceneScaleFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device,
			vkExec.sceneScaleFragModule, NULL );
	}
	if ( vkExec.skyVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.skyVertModule, NULL );
	}
	if ( vkExec.skyFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.skyFragModule, NULL );
	}
	if ( vkExec.envVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.envVertModule, NULL );
	}
	if ( vkExec.envFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.envFragModule, NULL );
	}
	if ( vkExec.bumpyEnvVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.bumpyEnvVertModule, NULL );
	}
	if ( vkExec.bumpyEnvFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.bumpyEnvFragModule, NULL );
	}
	if ( vkExec.heatHazeVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.heatHazeVertModule, NULL );
	}
	if ( vkExec.heatHazeFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.heatHazeFragModule, NULL );
	}
	if ( vkExec.heatHazeMaskFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.heatHazeMaskFragModule, NULL );
	}
	if ( vkExec.heatHazeVertexVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.heatHazeVertexVertModule, NULL );
	}
	if ( vkExec.heatHazeMaskVertexFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.heatHazeMaskVertexFragModule, NULL );
	}
	if ( vkExec.monochromeVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.monochromeVertModule, NULL );
	}
	if ( vkExec.monochromeFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.monochromeFragModule, NULL );
	}
	if ( vkExec.glassWarpVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.glassWarpVertModule, NULL );
	}
	if ( vkExec.glassWarpFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.glassWarpFragModule, NULL );
	}
	if ( vkExec.refractiveGlassVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.refractiveGlassVertModule, NULL );
	}
	if ( vkExec.refractiveGlassFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.refractiveGlassFragModule, NULL );
	}
	for ( int i = 0; i < VK_GLSL_PROGRAM_FAMILY_COUNT; i++ ) {
		if ( vkExec.glslMaterialVertModules[ i ] != VK_NULL_HANDLE ) {
			vkDestroyShaderModule( vkCtx.device,
					vkExec.glslMaterialVertModules[ i ], NULL );
		}
		if ( vkExec.glslMaterialFragModules[ i ] != VK_NULL_HANDLE ) {
			vkDestroyShaderModule( vkCtx.device,
					vkExec.glslMaterialFragModules[ i ], NULL );
		}
	}
	if ( vkExec.interactionVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.interactionVertModule, NULL );
	}
	if ( vkExec.probeEnvironmentFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.probeEnvironmentFragModule, NULL );
	}
	if ( vkExec.bakedEnvironmentFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.bakedEnvironmentFragModule, NULL );
	}
	if ( vkExec.bakedProbeEnvironmentFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.bakedProbeEnvironmentFragModule, NULL );
	}
	if ( vkExec.interactionFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.interactionFragModule, NULL );
	}
	if ( vkExec.interactionShadowVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.interactionShadowVertModule, NULL );
	}
	if ( vkExec.interactionShadowFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.interactionShadowFragModule, NULL );
	}
	if ( vkExec.interactionShadowPointVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.interactionShadowPointVertModule, NULL );
	}
	if ( vkExec.interactionShadowPointFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.interactionShadowPointFragModule, NULL );
	}
	if ( vkExec.casterVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.casterVertModule, NULL );
	}
	if ( vkExec.casterFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.casterFragModule, NULL );
	}
	if ( vkExec.pointCasterVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.pointCasterVertModule, NULL );
	}
	if ( vkExec.pointCasterLayeredVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.pointCasterLayeredVertModule, NULL );
	}
	if ( vkExec.pointCasterFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.pointCasterFragModule, NULL );
	}
	VkShaderModule momentModules[ 4 ] = {
		vkExec.momentCasterVertModule, vkExec.momentCasterFragModule,
		vkExec.pointMomentCasterVertModule, vkExec.pointMomentCasterFragModule
	};
	for ( int i = 0; i < 4; i++ ) {
		if ( momentModules[ i ] != VK_NULL_HANDLE ) {
			vkDestroyShaderModule( vkCtx.device, momentModules[ i ], NULL );
		}
	}
	if ( vkExec.stencilShadowVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.stencilShadowVertModule, NULL );
	}
	if ( vkExec.stencilShadowFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.stencilShadowFragModule, NULL );
	}
	if ( vkExec.shadowOverlayVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.shadowOverlayVertModule, NULL );
	}
	if ( vkExec.shadowOverlayFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.shadowOverlayFragModule, NULL );
	}
	if ( vkExec.shadowOverlayPointFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.shadowOverlayPointFragModule, NULL );
	}
	if ( vkExec.shadowOverlayTextFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.shadowOverlayTextFragModule, NULL );
	}
	if ( vkExec.fogVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.fogVertModule, NULL );
	}
	if ( vkExec.fogFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.fogFragModule, NULL );
	}
	if ( vkExec.blendLightVertModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.blendLightVertModule, NULL );
	}
	if ( vkExec.blendLightFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.blendLightFragModule, NULL );
	}
	if ( vkExec.softParticleFragModule != VK_NULL_HANDLE ) {
		vkDestroyShaderModule( vkCtx.device, vkExec.softParticleFragModule, NULL );
	}
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( vkExec.vertexRings[ i ].buffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkExec.vertexRings[ i ].buffer, vkExec.vertexRings[ i ].allocation );
		}
		if ( vkExec.indexRings[ i ].buffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkExec.indexRings[ i ].buffer, vkExec.indexRings[ i ].allocation );
		}
		if ( vkExec.uniformRings[ i ].buffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkExec.uniformRings[ i ].buffer, vkExec.uniformRings[ i ].allocation );
		}
	}
	VK_StaticGeo_Shutdown();
	memset( &vkResourceProfile, 0, sizeof( vkResourceProfile ) );
	memset( &vkExec, 0, sizeof( vkExec ) );
}

/*
====================
Frame lifecycle
====================
*/
/*
====================
VK_GuiExecutor_FrontEndFrame

The upload memos are keyed by vertex cache headers and index pointers, and a
front-end frame's temporary caches recycle both. A recording that stays open
across front-end frames (screen updates that do not present, a tiled capture)
must not answer a new frame's surface with the previous frame's ring offset:
2D views bypass the memos and a tiled readback clears them, and this covers
every other way of getting there. Resident offsets are found again from their
own table. Called for every set-buffer command.
====================
*/
void VK_GuiExecutor_FrontEndFrame( int frameCount ) {
	if ( vkExec.uploadMemoFrontEndFrame == frameCount ) {
		return;
	}
	vkExec.uploadMemoFrontEndFrame = frameCount;
	if ( !vkExec.frameOpen ) {
		return;		// opening the frame clears them
	}
	vkExec.uploadMemoFrameChanges++;
	memset( vkExec.vertMemo, 0, sizeof( vkExec.vertMemo ) );
	memset( vkExec.idxMemo, 0, sizeof( vkExec.idxMemo ) );
	memset( vkExec.gpuSkinningMemo, 0, sizeof( vkExec.gpuSkinningMemo ) );
}

void VK_GuiExecutor_SetClearColor( const float color[ 4 ] ) {
	vkExec.clearColor[ 0 ] = color[ 0 ];
	vkExec.clearColor[ 1 ] = color[ 1 ];
	vkExec.clearColor[ 2 ] = color[ 2 ];
	vkExec.clearColor[ 3 ] = color[ 3 ];
}

bool VK_GuiExecutor_BeginFrame( void ) {
	// main-thread recording (captures, self-tests, render-target changes) waits for the render thread
	R_RenderThread_Sync( "executor" );
	static bool loggedNotInitialized = false;
	static bool loggedInitFailed = false;
	// Failed submissions can leave an unsignaled fence or an unconsumed binary
	// semaphore. Only a full device restart makes these handles reusable.
	if ( vkCtx.presentationBlocked ) return false;
	if ( vkExec.frameOpen ) {
		return true;
	}
	// A presentation engine that timed out handing over an image this frame
	// (a display that is off, an occluded FIFO window) will not hand one to the
	// frame's next command either. Each command used to wait out the whole
	// acquire timeout again: about 27 s per frame in r_vkPresentationFailureTest
	// 3. Skip the rest of the frame and retry on the next one.
	if ( vkExec.acquireTimedOut && vkExec.acquireTimeoutFrame == backEnd.frameCount ) {
		return false;
	}
	vkExec.acquireTimedOut = false;
	if ( !vkCtx.initialized ) {
		if ( !loggedNotInitialized ) {
			loggedNotInitialized = true;
			common->Printf( "Vulkan: GUI executor BeginFrame before device init\n" );
		}
		return false;
	}
	if ( !VK_GuiExecutor_Init() ) {
		R_DisplayPresentationFailed( RDP_INIT_FAILED );
		if ( !loggedInitFailed ) {
			loggedInitFailed = true;
			common->Printf( "Vulkan: GUI executor init failed; frames skipped\n" );
		}
		return false;
	}
	// A VR frame renders into its own targets, so it goes on without the
	// window when the window cannot present (minimized, occluded, out of
	// date) and loses only its mirror; the headset must not freeze.
	bool windowlessForced = false;
	const bool mayGoWithoutWindow = VK_VR_FrameMayOpenWithoutWindow( &windowlessForced );
	bool windowUsable = !windowlessForced;
	// a failed mid-run recreate tears the swapchain down entirely; keep
	// retrying until a usable swapchain (with depth images) exists
	if ( windowUsable && ( vkCtx.swapchain == VK_NULL_HANDLE || vkCtx.depthImages[ vkCtx.frameSlot ] == VK_NULL_HANDLE
			|| vkCtx.surfaceLost ) ) {
		if ( !VK_Device_RecreateSwapchain()
				|| vkCtx.swapchain == VK_NULL_HANDLE || vkCtx.depthImages[ vkCtx.frameSlot ] == VK_NULL_HANDLE ) {
			if ( !mayGoWithoutWindow || vkCtx.presentationBlocked ) {
				return false;
			}
			windowUsable = false;
		}
	}
	const bool temporalOutputKnown = vkExec.temporalNativeWidth > 0
		&& vkExec.temporalNativeHeight > 0
		&& vkExec.temporalSwapchainFormat != VK_FORMAT_UNDEFINED;
	if ( windowUsable && temporalOutputKnown
			&& ( vkExec.temporalNativeWidth != (int)vkCtx.swapchainExtent.width
				|| vkExec.temporalNativeHeight != (int)vkCtx.swapchainExtent.height
				|| vkExec.temporalSwapchainFormat != vkCtx.swapchainFormat ) ) {
		R_TemporalPresentation_InvalidateHistory(
			"Vulkan swapchain extent/format changed" );
		vkExec.temporalHistoryGenerationSeen =
			R_TemporalPresentation_HistoryGeneration();
	}
	if ( windowUsable ) {
		vkExec.temporalNativeWidth = (int)vkCtx.swapchainExtent.width;
		vkExec.temporalNativeHeight = (int)vkCtx.swapchainExtent.height;
		vkExec.temporalSwapchainFormat = vkCtx.swapchainFormat;
	}
	// swapchain format changes (rare) invalidate the pipeline set
	if ( windowUsable && vkExec.pipelineTargetFormat != vkCtx.swapchainFormat ) {
		const VkResult idle = vkDeviceWaitIdle( vkCtx.device );
		if ( idle != VK_SUCCESS ) { VK_Device_BlockPresentation( RDP_WAIT_FAILED, idle, "pipeline retirement" ); return false; }
		for ( int i = 0; i < vkExec.numPipelines; i++ ) {
			vkDestroyPipeline( vkCtx.device, vkExec.pipelines[ i ].pipeline, NULL );
		}
		vkExec.numPipelines = 0;
		for ( int i = 0; i < vkExec.numScreenPipelines; i++ ) {
			vkDestroyPipeline( vkCtx.device, vkExec.screenPipelines[ i ].pipeline, NULL );
		}
		vkExec.numScreenPipelines = 0;
		for ( int i = 0; i < vkExec.numCubePipelines; i++ ) {
			vkDestroyPipeline( vkCtx.device, vkExec.cubePipelines[ i ].pipeline, NULL );
		}
		vkExec.numCubePipelines = 0;
		for ( int i = 0; i < vkExec.numEnvPipelines; i++ ) {
			vkDestroyPipeline( vkCtx.device, vkExec.envPipelines[ i ].pipeline, NULL );
		}
		vkExec.numEnvPipelines = 0;
		for ( int i = 0; i < vkExec.numProgramPipelines; i++ ) {
			vkDestroyPipeline( vkCtx.device, vkExec.programPipelines[ i ].pipeline, NULL );
		}
		vkExec.numProgramPipelines = 0;
		for ( int i = 0; i < vkExec.numSpecialPipelines; i++ ) {
			if ( vkExec.specialPipelines[ i ].pipeline != VK_NULL_HANDLE ) {
				vkDestroyPipeline( vkCtx.device, vkExec.specialPipelines[ i ].pipeline, NULL );
			}
		}
		vkExec.numSpecialPipelines = 0;
		for ( VkPipeline &pipeline : vkExec.casterPipeline ) {
			if ( pipeline != VK_NULL_HANDLE ) vkDestroyPipeline( vkCtx.device, pipeline, NULL );
			pipeline = VK_NULL_HANDLE;
		}
		for ( VkPipeline &pipeline : vkExec.pointCasterPipeline ) {
			if ( pipeline != VK_NULL_HANDLE ) vkDestroyPipeline( vkCtx.device, pipeline, NULL );
			pipeline = VK_NULL_HANDLE;
		}
		for ( VkPipeline &pipeline : vkExec.pointCasterLayeredPipeline ) {
			if ( pipeline != VK_NULL_HANDLE ) vkDestroyPipeline( vkCtx.device, pipeline, NULL );
			pipeline = VK_NULL_HANDLE;
		}
		for ( int i = 0; i < vkExec.numBlendLightPipelines; i++ ) {
			vkDestroyPipeline( vkCtx.device, vkExec.blendLightPipelines[ i ].pipeline, NULL );
		}
		vkExec.numBlendLightPipelines = 0;
		for ( int i = 0; i < vkExec.numTemporalResolvePipelines; ++i ) {
			vkDestroyPipeline( vkCtx.device,
				vkExec.temporalResolvePipelines[i].pipeline, NULL );
		}
		vkExec.numTemporalResolvePipelines = 0;
		for ( int i = 0; i < vkExec.numSceneScalePipelines; ++i ) {
			vkDestroyPipeline( vkCtx.device,
				vkExec.sceneScalePipelines[i].pipeline, NULL );
		}
		vkExec.numSceneScalePipelines = 0;
		for ( int i = 0; i < vkExec.numPostPipelines; ++i ) {
			vkDestroyPipeline( vkCtx.device, vkExec.postPipelines[i].pipeline, NULL );
		}
		vkExec.numPostPipelines = 0;
		if ( vkExec.displayColorPipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkExec.displayColorPipeline, NULL );
			vkExec.displayColorPipeline = VK_NULL_HANDLE;
		}
		for ( VkPipeline &pipeline : vkExec.displayColorVRPipelines ) {
			if ( pipeline != VK_NULL_HANDLE ) {
				vkDestroyPipeline( vkCtx.device, pipeline, NULL );
				pipeline = VK_NULL_HANDLE;
			}
		}
		vkExec.displayColorVRFormat = VK_FORMAT_UNDEFINED;
		vkExec.pipelineTargetFormat = vkCtx.swapchainFormat;
	}
	const int slot = vkCtx.frameSlot;
	vkCtx.frameSlot = ( vkCtx.frameSlot + 1 ) % VK_FRAMES_IN_FLIGHT;
	vkCtx.recordingSlot = slot;

	const bool timingEnabled = r_rendererMetrics.GetInteger() > 0;
	const unsigned long long fenceWaitBegin = timingEnabled ? R_RendererMetrics_CpuClock() : 0;
	const VkResult frameFenceResult = vkWaitForFences( vkCtx.device, 1,
		&vkCtx.frameFences[ slot ], VK_TRUE, UINT64_MAX );
	R_RendererMetrics_EndWaitPhase( RENDERER_WAIT_FRAME_FENCE, fenceWaitBegin );
	if ( frameFenceResult != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, frameFenceResult, "frame fence wait" );
		common->Warning( "Vulkan: frame-slot %d fence wait failed (%d)", slot,
			static_cast<int>( frameFenceResult ) );
		return false;
	}
	const unsigned long long retirementBegin = timingEnabled ? R_RendererMetrics_CpuClock() : 0;
	VK_PBRProbes_BeginFrame( slot );
	// the debug tools' stencil copies from this slot's last frame are done
	VK_Exec_PrintStencilReadbacks( slot );
	VK_Exec_ConsumeHDRReadback( slot );
	VK_ConsumeSavePreview( slot );
	VK_ConsumeVideoFrames( slot );
	// Retire any completed upload batch without stalling CPU-GPU overlap when
	// the previous frame's upload is still executing; if this slot actually has
	// deferred destroys, VK_Device_FlushDeferredDestroys waits for it first.
	VK_Device_PollUploadBatch();
	if ( vkCtx.presentationBlocked ) return false;
	VK_Device_FlushDeferredDestroys( slot );
	// A shadow resize seen under the previous recording is applied here,
	// before this frame records anything that could bind the old resources.
	VK_ShadowMap_BeginFrame();
	VK_RayTracing_BeginFrame( slot );
	VK_Ring_MaybeGrowVertexRing( slot );
	VK_Ring_MaybeGrowIndexRing( slot );
	if ( vkExec.numRetiredSets[ slot ] > 0 ) {
		vkFreeDescriptorSets( vkCtx.device, vkExec.descriptorPool,
				(uint32_t)vkExec.numRetiredSets[ slot ], vkExec.retiredSets[ slot ] );
		vkExec.numRetiredSets[ slot ] = 0;
	}
	R_RendererMetrics_EndUploadRetirement( retirementBegin );

	// A present-mode change needs a new swapchain. GL re-applies its swap
	// interval on every present, so toggling vsync did nothing here until
	// something else forced a rebuild. Do it before the acquire, where the old
	// swapchain is not yet in use this frame. A hidden window's unused
	// swapchain follows too, so it reports the interval it was asked for.
	// HDR output follows its request and the display the same way: the
	// operating system's HDR switch or a move to another monitor arrives as a
	// new display state, and the next swapchain is created for it.
	const bool swapIntervalChanged = VK_Device_RequestedSwapInterval() != vkCtx.swapInterval;
	const bool hdrOutputChanged = VK_Device_HDROutputChanged();
	if ( windowUsable && ( swapIntervalChanged || hdrOutputChanged ) ) {
		const vkRecreateReason_t reason = swapIntervalChanged ? VK_RECREATE_SWAP_INTERVAL : VK_RECREATE_HDR_OUTPUT;
		if ( !VK_Device_RecreateSwapchainForReason( reason ) ) {
			if ( !mayGoWithoutWindow || vkCtx.presentationBlocked ) {
				return false;
			}
			windowUsable = false;
		}
	}

	// The HDR output pipeline is built for the presented format alone; the
	// recreation above may have moved the output between HDR10 and scRGB.
	if ( windowUsable && !VK_HDROutput_RetirePipeline() ) {
		return false;
	}

	// A hidden window is never displayed, so its frame does not wait on the
	// presentation engine: it renders into this slot's offscreen image, which
	// screenshots read as they would a swapchain image (vkCtx.offscreenFrames).
	const bool presentable = !vkCtx.offscreenFrames;
	uint32_t imageIndex = 0;
	VkResult res = VK_SUCCESS;
	if ( presentable && windowUsable ) {
		if ( !VK_Device_ServiceWithheldImages() ) {
			if ( !mayGoWithoutWindow || vkCtx.presentationBlocked ) {
				return false;
			}
			windowUsable = false;
		}
	}
	if ( presentable && windowUsable ) {
		// A presentation engine that withholds images (an occluded Wayland
		// window with FIFO, a compositor stall) must not block the game loop
		// forever. A timeout acquires nothing and signals nothing, so the frame is
		// simply skipped and retried; normal acquisition returns well within it.
		// A VR frame does not wait for the window at all: the headset paces it.
		const uint64_t acquireTimeout = mayGoWithoutWindow ? 0ull : 1000000000ull;
		const unsigned long long acquireBegin = timingEnabled ? R_RendererMetrics_CpuClock() : 0;
		res = vkAcquireNextImageKHR( vkCtx.device, vkCtx.swapchain, acquireTimeout,
				vkCtx.acquireSemaphores[ slot ], VK_NULL_HANDLE, &imageIndex );
		R_RendererMetrics_EndWaitPhase( RENDERER_WAIT_SWAPCHAIN_IMAGE, acquireBegin );
		if ( res == VK_ERROR_OUT_OF_DATE_KHR ) {
			if ( !VK_Device_RecreateSwapchainForReason( VK_RECREATE_ACQUIRE ) ) {
				if ( !mayGoWithoutWindow || vkCtx.presentationBlocked ) {
					return false;
				}
				windowUsable = false;
			} else {
				const unsigned long long retryBegin = timingEnabled ? R_RendererMetrics_CpuClock() : 0;
				res = vkAcquireNextImageKHR( vkCtx.device, vkCtx.swapchain, acquireTimeout,
						vkCtx.acquireSemaphores[ slot ], VK_NULL_HANDLE, &imageIndex );
				R_RendererMetrics_EndWaitPhase( RENDERER_WAIT_SWAPCHAIN_IMAGE, retryBegin );
			}
		}
	}
	if ( presentable && windowUsable ) {
		if ( res == VK_TIMEOUT || res == VK_NOT_READY ) {
			if ( !mayGoWithoutWindow ) {
				R_DisplayPresentationFailed( RDP_ACQUIRE_FAILED, (int32_t)res );
				vkExec.acquireTimedOut = true;
				vkExec.acquireTimeoutFrame = backEnd.frameCount;
				return false;
			}
			// the window has no image ready; the headset does not wait for it
			windowUsable = false;
		} else if ( res == VK_ERROR_SURFACE_LOST_KHR ) {
			// Nothing was acquired; rebuild the surface and retry next frame.
			R_DisplayPresentationFailed( RDP_ACQUIRE_FAILED, (int32_t)res );
			(void)VK_Device_RecoverSurface();
			if ( !mayGoWithoutWindow || vkCtx.presentationBlocked ) {
				return false;
			}
			windowUsable = false;
		} else if ( res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR ) {
			if ( res == VK_ERROR_DEVICE_LOST ) {
				VK_Device_BlockPresentation( RDP_ACQUIRE_FAILED, res, "frame acquire" );
				return false;
			}
			R_DisplayPresentationFailed( RDP_ACQUIRE_FAILED, (int32_t)res );
			if ( !mayGoWithoutWindow ) {
				return false;
			}
			windowUsable = false;
		}
	}
	// With HDR output the frame composes into this slot's SDR composition
	// image; the acquired image is written once, by the output pass, as the
	// frame is submitted (VK_HDROutput_Encode).
	const VkImage frameImage = !windowUsable ? VK_NULL_HANDLE
		: vkCtx.hdrOutput ? vkCtx.compositionImages[ slot ]
		: presentable ? vkCtx.swapchainImages[ imageIndex ] : vkCtx.offscreenImages[ slot ];
	const VkImageView frameImageView = !windowUsable ? VK_NULL_HANDLE
		: vkCtx.hdrOutput ? vkCtx.compositionViews[ slot ]
		: presentable ? vkCtx.swapchainViews[ imageIndex ] : vkCtx.offscreenViews[ slot ];

	VkCommandBuffer cmd = vkCtx.commandBuffers[ slot ];
	VkCommandBufferBeginInfo cbbi;
	memset( &cbbi, 0, sizeof( cbbi ) );
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	// Reset/begin the command buffer BEFORE resetting the slot fence, and bail
	// on failure (device-lost between the fence wait and here): recording the
	// barriers below into a command buffer that was never begun is undefined
	// behavior. Acquisition already signaled a semaphore, so even a recording
	// failure requires a full restart before another frame can reuse this slot.
	res = vkResetCommandBuffer( cmd, 0 );
	if ( res == VK_SUCCESS ) res = vkBeginCommandBuffer( cmd, &cbbi );
	if ( res != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, res, "frame command begin" );
		return false;
	}
	res = vkResetFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ] );
	if ( res != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, res, "frame fence reset" );
		return false;
	}
	// The slot fence above is the sole retirement wait. Timestamp results are
	// polled here without VK_QUERY_RESULT_WAIT_BIT before this slot is reset.
	VK_GpuFrameTiming_BeginFrame( cmd, slot, backEnd.frameCount );

	VkImageMemoryBarrier2 toAttachment[ 2 ];
	memset( toAttachment, 0, sizeof( toAttachment ) );
	toAttachment[ 0 ].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	// openQ4: the submission waits on the acquire semaphore at colour-attachment
	// output, so the swapchain image's layout change must start there too (as
	// VK_HDROutput_Barrier's does). From the top of the pipe it was ordered
	// before that wait and could rewrite an image the display still showed.
	toAttachment[ 0 ].srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	toAttachment[ 0 ].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	toAttachment[ 0 ].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
	toAttachment[ 0 ].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	toAttachment[ 0 ].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	toAttachment[ 0 ].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toAttachment[ 0 ].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toAttachment[ 0 ].image = frameImage;
	toAttachment[ 0 ].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	toAttachment[ 0 ].subresourceRange.levelCount = 1;
	toAttachment[ 0 ].subresourceRange.layerCount = 1;
	toAttachment[ 1 ].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	toAttachment[ 1 ].srcStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	toAttachment[ 1 ].dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	toAttachment[ 1 ].dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
	toAttachment[ 1 ].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	toAttachment[ 1 ].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	toAttachment[ 1 ].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toAttachment[ 1 ].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toAttachment[ 1 ].image = vkCtx.depthImages[ slot ];
	toAttachment[ 1 ].subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
	toAttachment[ 1 ].subresourceRange.levelCount = 1;
	toAttachment[ 1 ].subresourceRange.layerCount = 1;
	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 2;
	dep.pImageMemoryBarriers = toAttachment;
	if ( windowUsable ) {
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	vkExec.frameSlot = slot;
	vkExec.swapImageIndex = imageIndex;
	vkExec.frameImage = frameImage;
	vkExec.frameImageView = frameImageView;
	vkExec.framePresentable = presentable && windowUsable;
	vkExec.frameHDROutput = windowUsable && vkCtx.hdrOutput;
	vkExec.windowless = !windowUsable;
	vkExec.cmd = cmd;
	// every frame opens on the window; a VR frame then moves to its targets
	vkExecVROutputActive = false;
	vkExec.activeRenderTexture = NULL;
	vkExec.activeCubeFace = 0;
	memset( vkExec.activeColorEntries, 0, sizeof( vkExec.activeColorEntries ) );
	vkExec.activeDepthEntry = NULL;
	memset( vkExec.activeColorAttachmentViews, 0, sizeof( vkExec.activeColorAttachmentViews ) );
	vkExec.activeColorAttachmentViews[ 0 ] = frameImageView;
	vkExec.activeDepthAttachmentView = windowUsable ? vkCtx.depthViews[ slot ] : VK_NULL_HANDLE;
	vkExec.activeExtent = vkCtx.swapchainExtent;
	vkExec.activePipelineTarget = VK_Exec_SwapchainPipelineTarget();
	vkExec.frameOpen = true;
	// An offscreen or windowless frame acquired nothing, so its submission
	// waits on nothing.
	vkExec.acquireWaitPending = presentable && windowUsable;
	vkExec.displayColorMapped = false;
	vkExec.displayColorVRMapped = 0;
	VK_Exec_PassTraceBeginFrame();
	if ( windowUsable ) {
		VK_Exec_BeginMainRendering( true );
	} else {
		static bool reported = false;
		if ( !reported ) {
			common->Printf( "Vulkan: a VR frame went on without the window's image (the mirror waits for it)\n" );
			reported = true;
		}
	}

	vkExec.vertexRings[ slot ].cursor = 0;
	vkExec.indexRings[ slot ].cursor = 0;
	vkExec.uniformRings[ slot ].cursor = 0;
	VK_StaticGeo_BeginFrame( slot );
	VK_Exec_BakedBeginFrame( slot );
	VK_Exec_PBRBlendBeginFrame( slot );
	VK_MaterialPrograms_BeginFrame( slot );
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.frames; }
	vkExec.vertexRings[ slot ].overflowWarned = false;
	vkExec.indexRings[ slot ].overflowWarned = false;
	vkExec.uniformRings[ slot ].overflowWarned = false;
	memset( vkExec.vertMemo, 0, sizeof( vkExec.vertMemo ) );
	memset( vkExec.idxMemo, 0, sizeof( vkExec.idxMemo ) );
	memset( vkExec.gpuSkinningMemo, 0, sizeof( vkExec.gpuSkinningMemo ) );
	vkSharedGeometryCheckpoint.active = false;
	// What a windowless VR frame draws before its first target switch lands
	// on the virtual screen, as an ordinary frame's lands on the window.
	if ( !windowUsable && !VK_VR_BindWindowStandIn() ) {
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "Vulkan: a windowless VR frame has no virtual screen to draw into" );
			warned = true;
		}
	}
	return true;
}

/*
====================
VK_Exec_BeginMainRendering / VK_Exec_EndMainRendering

The swapchain dynamic-rendering scope, factored so the Phase F2a shadow
pass can interrupt it mid-3D-view: end main rendering -> atlas caster scope
-> resume with loadOp LOAD for color AND depth. The clear path is the frame
open (byte-identical to the pre-split BeginFrame recording when no shadow
maps render); the resume path re-establishes the same baseline dynamic
state. Depth storeOp stays DONT_CARE on the r_useShadowMap 0 default and
switches to STORE only when a shadow interruption may need the depth-fill
contents to survive the scope break.
====================
*/
static VkImageAspectFlags VK_Exec_BarrierAspectMask( const vkImageEntry_t *entry );

static void VK_Exec_BarrierActiveTargetForLoad( void ) {
	VkImageMemoryBarrier2 barriers[ VK_MAX_COLOR_ATTACHMENTS + 1 ];
	VkSampleLocationsInfoEXT depthLocations;
	memset( barriers, 0, sizeof( barriers ) );
	uint32_t count = vkExec.activePipelineTarget.colorCount;
	for ( uint32_t i = 0; i < count; i++ ) {
		const vkImageEntry_t *entry = vkExec.activeColorEntries[ i ];
		VkImageMemoryBarrier2 &barrier = barriers[ i ];
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = entry != NULL ? entry->image : VK_Exec_DefaultColorImage();
		barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barrier.subresourceRange.baseArrayLayer = entry != NULL && entry->isCube ? (uint32_t)vkExec.activeCubeFace : 0;
		barrier.subresourceRange.levelCount = barrier.subresourceRange.layerCount = 1;
	}
	if ( vkExec.activeDepthAttachmentView != VK_NULL_HANDLE ) {
		const vkImageEntry_t *entry = vkExec.activeDepthEntry;
		VkImageMemoryBarrier2 &barrier = barriers[ count++ ];
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
				| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
		barrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		barrier.oldLayout = barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = entry != NULL ? entry->image : VK_Exec_DefaultDepthImage();
		barrier.subresourceRange.aspectMask = entry != NULL ? VK_Exec_BarrierAspectMask( entry )
				: VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		barrier.subresourceRange.baseArrayLayer = entry != NULL && entry->isCube ? (uint32_t)vkExec.activeCubeFace : 0;
		barrier.subresourceRange.levelCount = barrier.subresourceRange.layerCount = 1;
		if ( entry != NULL && VK_Device_SampleLocations( entry->samples, depthLocations ) ) {
			barrier.pNext = &depthLocations;
		}
	}

	VkDependencyInfo dependency;
	memset( &dependency, 0, sizeof( dependency ) );
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.imageMemoryBarrierCount = count;
	dependency.pImageMemoryBarriers = barriers;
	if ( dependency.imageMemoryBarrierCount != 0 ) {
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
		vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	}
}

static void VK_Exec_TransitionActiveTargetToAttachments( void );

bool VK_Exec_BeginMainRendering( bool clearColorDepth ) {
	if ( vkExec.mainScopeOpen || vkExec.cmd == VK_NULL_HANDLE ) {
		return vkExec.mainScopeOpen;
	}
	VkCommandBuffer cmd = vkExec.cmd;
	VK_Exec_TransitionActiveTargetToAttachments();
	VkAttachmentLoadOp colorLoadOp = clearColorDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
	VkAttachmentLoadOp depthLoadOp = clearColorDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
	float clearRgba[ 4 ];
	memcpy( clearRgba, vkExec.clearColor, sizeof( clearRgba ) );
	float clearDepthVal = 1.0f;
	if ( vkExec.hasPendingLoadOverride ) {
		vkExec.hasPendingLoadOverride = false;
		if ( !clearColorDepth ) {
			colorLoadOp = vkExec.pendingColorLoadOp;
			depthLoadOp = vkExec.pendingDepthLoadOp;
			memcpy( clearRgba, vkExec.pendingClearColor, sizeof( clearRgba ) );
			clearDepthVal = vkExec.pendingClearDepth;
		}
	}
	if ( !clearColorDepth ) {
		// Dynamic-rendering scopes do not provide implicit external
		// dependencies. Make the previous stores visible to LOAD before a
		// scope resumes, including when the layout itself did not change.
		VK_Exec_BarrierActiveTargetForLoad();
	}

	VkRenderingAttachmentInfo colors[ VK_MAX_COLOR_ATTACHMENTS ] = {};
	for ( uint32_t i = 0; i < vkExec.activePipelineTarget.colorCount; i++ ) {
		VkRenderingAttachmentInfo &color = colors[ i ];
		color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		color.imageView = vkExec.activeColorAttachmentViews[ i ];
		color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		color.loadOp = colorLoadOp;
		color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		memcpy( color.clearValue.color.float32, clearRgba, sizeof( clearRgba ) );
	}

	// depth/stencil attach for the whole frame; contents are transient (the
	// world passes re-clear per 3D view via vkCmdClearAttachments)
	VkRenderingAttachmentInfo depth;
	memset( &depth, 0, sizeof( depth ) );
	depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	depth.imageView = vkExec.activeDepthAttachmentView;
	depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depth.loadOp = depthLoadOp;
	// Render-target switches, feedback captures, and depth readback can all
	// interrupt the scope. Keep depth/stencil contents live across those
	// breaks; default direct rendering still uses transient device-local
	// storage, so this changes bandwidth rather than allocation policy.
	depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depth.clearValue.depthStencil.depth = clearDepthVal;
	depth.clearValue.depthStencil.stencil = 128;

	VkRenderingInfo ri;
	memset( &ri, 0, sizeof( ri ) );
	ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	ri.renderArea.extent = vkExec.activeExtent;
	ri.layerCount = 1;
	ri.colorAttachmentCount = vkExec.activePipelineTarget.colorCount;
	ri.pColorAttachments = ri.colorAttachmentCount != 0 ? colors : NULL;
	if ( depth.imageView != VK_NULL_HANDLE ) {
		ri.pDepthAttachment = &depth;
		if ( vkExec.activePipelineTarget.stencilFormat != VK_FORMAT_UNDEFINED ) {
			ri.pStencilAttachment = &depth;
		}
	}
	VK_Exec_BeginRenderingTracked( cmd, &ri, "main" );

	// baseline dynamic state: 2D semantics (depth/cull off); the world
	// passes override per surface and the next 2D view resets here
	vkCmdSetDepthTestEnable( cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( cmd, VK_CULL_MODE_NONE );
	vkCmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
		vkCmdSetDepthBounds( cmd, 0.0f, 1.0f );
	}

	// stencil baseline: off with benign values. Every pipeline declares the
	// five stencil dynamics (Phase G1), so all five must be latched before
	// any draw of the frame; the stencil shadow pass owns the live values
	// per light and restores test-off behind itself
	vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
			VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS );
	vkCmdSetStencilCompareMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
	vkCmdSetStencilWriteMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
	vkCmdSetStencilReference( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 128 );

	vkExec.mainScopeOpen = true;
	++vkExec.mainScopeGeneration;
	vkExec.boundVertBuffers[ 0 ] = VK_NULL_HANDLE;
	vkExec.boundVertBuffers[ 1 ] = VK_NULL_HANDLE;
	vkExec.boundVertOffsets[ 0 ] = 0;
	vkExec.boundVertOffsets[ 1 ] = 0;
	vkExec.boundIndexBuffer = VK_NULL_HANDLE;
	vkExec.boundIndexOffset = 0;
	vkExec.boundScissorValid = false;
	vkExec.stateCache.Reset( vkExec.mainScopeGeneration,
		r_vkResourceProfile.GetBool() ? &vkResourceProfile.stateCache : NULL );
	vkExec.stateCache.SeedMainScopeBaseline( VK_Exec_CanonicalFrontFace(), vkCtx.depthBoundsSupported );
	return true;
}

void VK_Exec_EndMainRendering( void ) {
	if ( !vkExec.mainScopeOpen ) {
		return;
	}
	vkCmdEndRendering( vkExec.cmd );
	vkExec.mainScopeOpen = false;
	vkExec.boundVertBuffers[ 0 ] = VK_NULL_HANDLE;
	vkExec.boundVertBuffers[ 1 ] = VK_NULL_HANDLE;
	vkExec.boundVertOffsets[ 0 ] = 0;
	vkExec.boundVertOffsets[ 1 ] = 0;
	vkExec.boundIndexBuffer = VK_NULL_HANDLE;
	vkExec.boundIndexOffset = 0;
	vkExec.boundScissorValid = false;
	vkExec.stateCache.Reset( vkExec.mainScopeGeneration );
}

static void VK_Exec_LayoutAccess( VkImageLayout layout, VkPipelineStageFlags2 &stage,
		VkAccessFlags2 &access ) {
	switch ( layout ) {
		case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
			stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
			stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
			access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			// Include COMPUTE_SHADER_BIT so transitions into/out of SHADER_READ_ONLY_OPTIMAL
			// synchronize Vulkan RT compute passes reading _currentRender / bindless / remoteRender images.
			stage = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
				| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
			stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			access = VK_ACCESS_2_TRANSFER_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
			stage = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
			access = 0;
			break;
		case VK_IMAGE_LAYOUT_UNDEFINED:
			stage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
			access = 0;
			break;
		default:
			stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
			access = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
			break;
	}
}

static VkImageAspectFlags VK_Exec_BarrierAspectMask( const vkImageEntry_t *entry ) {
	VkImageAspectFlags aspectMask = entry->aspectMask;
	// A depth-only sampled/attachment view can still be backed by a combined
	// depth-stencil image. Without separate depth/stencil layouts, image
	// barriers must cover both aspects even when an operation consumes depth.
	switch ( entry->format ) {
		case VK_FORMAT_D16_UNORM_S8_UINT:
		case VK_FORMAT_D24_UNORM_S8_UINT:
		case VK_FORMAT_D32_SFLOAT_S8_UINT:
			aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
			break;
		default:
			break;
	}
	return aspectMask;
}

static void VK_Exec_TransitionImage( vkImageEntry_t *entry, VkImageLayout newLayout ) {
	if ( entry == NULL || entry->image == VK_NULL_HANDLE || entry->layout == newLayout ) {
		return;
	}
	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	VK_Exec_LayoutAccess( entry->layout, barrier.srcStageMask, barrier.srcAccessMask );
	VK_Exec_LayoutAccess( newLayout, barrier.dstStageMask, barrier.dstAccessMask );
	barrier.oldLayout = entry->layout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = entry->image;
	barrier.subresourceRange.aspectMask = VK_Exec_BarrierAspectMask( entry );
	barrier.subresourceRange.levelCount = (uint32_t)entry->numMips;
	barrier.subresourceRange.layerCount = (uint32_t)entry->numLayers;
	VkSampleLocationsInfoEXT depthLocations;
	if ( ( entry->aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT ) != 0
			&& VK_Device_SampleLocations( entry->samples, depthLocations ) ) {
		// Omitting this metadata discards the depth contents on a layout change.
		barrier.pNext = &depthLocations;
	}

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dep );
	entry->layout = newLayout;
}

static void VK_Exec_TransitionSwapchain( VkImageLayout oldLayout, VkImageLayout newLayout ) {
	if ( oldLayout == newLayout ) {
		return;
	}
	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	VK_Exec_LayoutAccess( oldLayout, barrier.srcStageMask, barrier.srcAccessMask );
	VK_Exec_LayoutAccess( newLayout, barrier.dstStageMask, barrier.dstAccessMask );
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = VK_Exec_DefaultColorImage();
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dep );
}

static void VK_Exec_TransitionSwapchainDepth( VkImageLayout oldLayout, VkImageLayout newLayout ) {
	if ( oldLayout == newLayout ) {
		return;
	}
	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	VK_Exec_LayoutAccess( oldLayout, barrier.srcStageMask, barrier.srcAccessMask );
	VK_Exec_LayoutAccess( newLayout, barrier.dstStageMask, barrier.dstAccessMask );
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = VK_Exec_DefaultDepthImage();
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dep );
}

static bool VK_Exec_RenderTextureEntries( idRenderTexture *renderTexture,
		vkImageEntry_t *&colorEntry, vkImageEntry_t *&depthEntry ) {
	colorEntry = NULL;
	depthEntry = NULL;
	vkRenderTargetAttachments_t attachments;
	// Spatial/temporal consumers of this helper intentionally accept a single
	// scene color image. General target binding and resolves use the full set.
	if ( renderTexture == NULL || !renderTexture->EnsureDeviceHandle()
			|| renderTexture->GetNumColorImages() > 1
			|| !VK_Image_GetRenderTargetAttachments( renderTexture, 0, attachments ) ) {
		return false;
	}
	colorEntry = attachments.colors[ 0 ];
	depthEntry = attachments.depth;
	return true;
}

static void VK_Exec_TransitionActiveTargetToSampled( bool sampleDepth = true ) {
	if ( vkExec.activeRenderTexture == NULL ) {
		return;
	}
	for ( uint32_t i = 0; i < vkExec.activePipelineTarget.colorCount; i++ ) {
		VK_Exec_TransitionImage( vkExec.activeColorEntries[ i ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
	// A multisampled depth image is never sampled: whatever reads scene depth
	// takes a resolved copy. Unbinding its target used to move it to the
	// sampled layout all the same, and the next frame's bind moved it back:
	// the round trip VK_Exec_DepthResolveBarrier avoids around a capture. It
	// now stays an attachment while unbound; every later user starts from
	// the tracked layout.
	if ( sampleDepth && vkExec.activeDepthEntry != NULL
			&& ( vkExec.activeDepthEntry->samples == VK_SAMPLE_COUNT_1_BIT
				|| r_vkDepthTargetLayoutReference.GetBool() ) ) {
		VK_Exec_TransitionImage( vkExec.activeDepthEntry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
}

static void VK_Exec_TransitionActiveTargetToAttachments( void ) {
	if ( vkExec.activeRenderTexture == NULL ) {
		return;
	}
	for ( uint32_t i = 0; i < vkExec.activePipelineTarget.colorCount; i++ ) {
		VK_Exec_TransitionImage( vkExec.activeColorEntries[ i ], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	}
	VK_Exec_TransitionImage( vkExec.activeDepthEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
}

bool VK_Exec_SetRenderTarget( idRenderTexture *renderTexture, int cubeFace, bool samplePreviousDepth,
		bool deferBeginScope, bool clearColor, bool clearDepth, float depthValue,
		const float *colorValue, bool *outConsumedClear ) {
	if ( outConsumedClear != NULL ) {
		*outConsumedClear = false;
	}
	R_RenderThread_Sync( "executor" );
	if ( cubeFace < 0 || cubeFace >= 6 || ( renderTexture == NULL && cubeFace != 0 ) ) {
		return false;
	}
	if ( !VK_GuiExecutor_BeginFrame() ) {
		return false;
	}
	// a windowless VR frame has no window to bind, only its VR targets
	if ( renderTexture == NULL && vkExec.windowless && !vkExecVROutputActive ) {
		return false;
	}
	vkRenderTargetAttachments_t attachments = {};
	if ( renderTexture != NULL ) {
		if ( !renderTexture->EnsureDeviceHandle()
				|| !VK_Image_GetRenderTargetAttachments( renderTexture, cubeFace, attachments ) ) {
			return false;
		}
	} else {
		attachments.colorCount = 1;
		attachments.colorViews[ 0 ] = VK_Exec_DefaultColorView();
		attachments.depthView = VK_Exec_DefaultDepthView();
		attachments.extent = VK_Exec_DefaultExtent();
		attachments.samples = VK_SAMPLE_COUNT_1_BIT;
	}
	const auto applyClearOverride = [&]() {
		if ( !clearColor && !clearDepth ) {
			return;
		}
		vkExec.hasPendingLoadOverride = true;
		vkExec.pendingColorLoadOp = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		vkExec.pendingDepthLoadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
		if ( clearColor && colorValue != NULL ) {
			memcpy( vkExec.pendingClearColor, colorValue, sizeof( vkExec.pendingClearColor ) );
		} else {
			memcpy( vkExec.pendingClearColor, vkExec.clearColor, sizeof( vkExec.pendingClearColor ) );
		}
		vkExec.pendingClearDepth = clearDepth ? depthValue : 1.0f;
		if ( clearDepth && vkExec.activeDepthAttachmentView != VK_NULL_HANDLE ) {
			vkExec.currentDepthClean = false;
		}
		if ( outConsumedClear != NULL ) {
			*outConsumedClear = true;
		}
	};
	// A target object can gain attachments or have its images reallocated
	// without changing its address. Validate the actual views before reusing it.
	if ( renderTexture == vkExec.activeRenderTexture && cubeFace == vkExec.activeCubeFace
			&& attachments.colorCount == vkExec.activePipelineTarget.colorCount
			&& memcmp( attachments.colorViews, vkExec.activeColorAttachmentViews,
					sizeof( attachments.colorViews ) ) == 0
			&& attachments.depthView == vkExec.activeDepthAttachmentView ) {
		if ( deferBeginScope ) {
			VK_Exec_EndMainRendering();
			return true;
		}
		if ( !vkExec.mainScopeOpen ) {
			VK_Exec_TransitionActiveTargetToAttachments();
			applyClearOverride();
			return VK_Exec_BeginMainRendering( false );
		}
		return true;
	}

	VK_Exec_EndMainRendering();
	if ( attachments.depthView != vkExec.activeDepthAttachmentView && attachments.depthView != VK_NULL_HANDLE ) {
		vkExec.currentDepthClean = false;
	}
	VK_Exec_TransitionActiveTargetToSampled( samplePreviousDepth );

	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.targetChanges; }
	vkExec.activeRenderTexture = renderTexture;
	vkExec.activeCubeFace = cubeFace;
	memcpy( vkExec.activeColorEntries, attachments.colors, sizeof( attachments.colors ) );
	memcpy( vkExec.activeColorAttachmentViews, attachments.colorViews, sizeof( attachments.colorViews ) );
	vkImageEntry_t *depthEntry = attachments.depth;
	vkExec.activeDepthEntry = depthEntry;
	vkExec.activeDepthAttachmentView = attachments.depthView;
	vkExec.activeExtent = attachments.extent;
	if ( renderTexture != NULL ) {
		memset( &vkExec.activePipelineTarget, 0, sizeof( vkExec.activePipelineTarget ) );
		vkExec.activePipelineTarget.lowerOrigin = true;
		vkExec.activePipelineTarget.colorCount = attachments.colorCount;
		for ( uint32_t i = 0; i < attachments.colorCount; i++ ) {
			vkExec.activePipelineTarget.colorFormats[ i ] = attachments.colors[ i ]->format;
		}
		vkExec.activePipelineTarget.depthFormat = depthEntry != NULL ? depthEntry->format : VK_FORMAT_UNDEFINED;
		vkExec.activePipelineTarget.stencilFormat = depthEntry != NULL
				&& ( depthEntry->aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT ) != 0
				? depthEntry->format : VK_FORMAT_UNDEFINED;
		vkExec.activePipelineTarget.samples = attachments.samples;
		if ( !deferBeginScope ) {
			VK_Exec_TransitionActiveTargetToAttachments();
		}
	} else {
		vkExec.activeExtent = VK_Exec_DefaultExtent();
		vkExec.activePipelineTarget = VK_Exec_SwapchainPipelineTarget();
	}
	if ( deferBeginScope ) {
		return true;
	}
	applyClearOverride();
	return VK_Exec_BeginMainRendering( false );
}

/*
====================
VK_Exec_SetDefaultOutput

OpenXR: an eye or the virtual screen becomes the window for what follows
(vk_VRPresentation.cpp), or NULL the swapchain image again. The scope that
records into the old output ends; the default target is then bound on the new
one, its contents loaded.
====================
*/
bool VK_Exec_SetDefaultOutput( const vkExecDefaultOutput_t *output ) {
	if ( !vkExec.frameOpen ) {
		return false;
	}
	if ( vkExec.activeRenderTexture == NULL ) {
		VK_Exec_EndMainRendering();
	}
	if ( output != NULL ) {
		vkExecVROutput = *output;
		vkExecVROutputActive = true;
	} else {
		vkExecVROutputActive = false;
		if ( vkExec.windowless ) {
			VK_Exec_EndMainRendering();
			VK_Exec_TransitionActiveTargetToSampled();
			vkExec.activeRenderTexture = NULL;
			vkExec.activeCubeFace = 0;
			return false;
		}
	}
	return VK_Exec_SetRenderTarget( NULL );
}

int VK_Exec_ActiveVREye( void ) {
	if ( vkExecVROutputActive && vkExecVROutput.vrTarget == 2 ) {
		return 1;
	}
	return 0;
}

VkImage VK_Exec_SwapchainImage( void ) {
	return vkExec.frameOpen && !vkExec.windowless ? vkExec.frameImage : VK_NULL_HANDLE;
}

VkCommandBuffer VK_Exec_SuspendRendering( void ) {
	if ( !vkExec.frameOpen || vkExec.cmd == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VK_Exec_EndMainRendering();
	vkExec.boundVertBuffers[ 0 ] = VK_NULL_HANDLE;
	vkExec.boundVertBuffers[ 1 ] = VK_NULL_HANDLE;
	vkExec.boundVertOffsets[ 0 ] = 0;
	vkExec.boundVertOffsets[ 1 ] = 0;
	vkExec.boundIndexBuffer = VK_NULL_HANDLE;
	vkExec.boundIndexOffset = 0;
	vkExec.boundScissorValid = false;
	return vkExec.cmd;
}

int VK_Exec_ActiveFramebufferWidth( void ) {
	return vkExec.frameOpen ? (int)vkExec.activeExtent.width : (int)vkCtx.swapchainExtent.width;
}

int VK_Exec_ActiveFramebufferHeight( void ) {
	return vkExec.frameOpen ? (int)vkExec.activeExtent.height : (int)vkCtx.swapchainExtent.height;
}

// A target bind does not write pixels. Record row provenance at the writer,
// preserving it across preflight and LOAD-only scope changes.
void VK_Exec_MarkColorOrigin( bool flipY ) {
	for ( uint32_t i = 0; i < vkExec.activePipelineTarget.colorCount; ++i ) {
		if ( vkExec.activeColorEntries[i] != NULL ) {
			vkExec.activeColorEntries[i]->materialSampleFlipY = flipY;
		}
	}
}

void VK_Exec_MarkCanonicalWrites() {
	const bool flipY = !VK_Exec_ActiveLowerOrigin();
	VK_Exec_MarkColorOrigin( flipY );
	if ( vkExec.activeDepthEntry != NULL ) {
		vkExec.activeDepthEntry->materialSampleFlipY = flipY;
	}
}

// Is the dynamic-rendering scope actually recording? VK_Exec_ActiveCmd only
// reports an open frame, and a pass that interrupts the scope can fail to
// resume it, so a consumer that appends draws of its own has to ask. Unlike
// VK_Exec_SharedInteractionTargetReady this accepts any active target: the
// scene can legitimately be rendering into an offscreen image.
bool VK_Exec_MainRenderingScopeOpen( void ) {
	return vkExec.frameOpen && vkExec.mainScopeOpen
		&& vkExec.cmd != VK_NULL_HANDLE;
}

bool VK_Exec_ActiveTargetHasDepth( void ) {
	return vkExec.frameOpen
		&& vkExec.activeDepthAttachmentView != VK_NULL_HANDLE
		&& vkExec.activePipelineTarget.depthFormat != VK_FORMAT_UNDEFINED;
}

bool VK_Exec_ActiveTargetHasStencil( void ) {
	return vkExec.frameOpen
		&& vkExec.activeDepthAttachmentView != VK_NULL_HANDLE
		&& vkExec.activePipelineTarget.stencilFormat != VK_FORMAT_UNDEFINED;
}

// Shared classic domains draw where the classic 3D walker draws: the primary
// swapchain scope, the backend-owned scene target (HDR, temporal AA,
// screen-space effects), or the game's forward scene target that it binds as
// its own _currentRender feedback source. Pipelines are keyed by the active
// target, so both owners bind the same variants. Every other render texture
// (post-pass targets, VR eyes, the multisampled window stand-in, subview
// captures) keeps the classic path, as does a pending special-effects resolve.
// Keep the executor's private attachment state behind this one fail-closed
// query (REN-01).
bool VK_Exec_SharedInteractionTargetReady( void ) {
	if ( !vkExec.frameOpen || !vkExec.mainScopeOpen
			|| vkExec.cmd == VK_NULL_HANDLE
			|| vkExec.pendingSpecialEffectsView != NULL
			|| vkExec.pendingSpecialEffectsMask != 0
			|| vkExec.pendingSpecialEffectsSource != NULL
			|| vkExec.pendingSpecialEffectsNeedsResolve ) {
		return false;
	}
	if ( vkExec.activeRenderTexture == NULL ) {
		return backEnd.renderTexture == NULL
			&& backEnd.feedbackRenderTexture == NULL
			&& vkExec.activeColorEntries[ 0 ] == NULL
			&& vkExec.activeDepthEntry == NULL
			&& VK_Exec_PipelineTargetsMatch( vkExec.activePipelineTarget,
				VK_Exec_SwapchainPipelineTarget() );
	}
	if ( vkExec.temporalSceneRenderTexture != NULL
			&& vkExec.activeRenderTexture == vkExec.temporalSceneRenderTexture ) {
		return backEnd.renderTexture == NULL
			&& backEnd.feedbackRenderTexture == NULL
			&& vkExec.temporalScenePendingComposite;
	}
	// The game's forward scene target, which it binds as its own _currentRender
	// feedback source and composites itself.
	return backEnd.renderTexture != NULL
		&& backEnd.renderTexture == backEnd.feedbackRenderTexture
		&& vkExec.activeRenderTexture == backEnd.renderTexture;
}

void VK_Exec_ClearRenderTarget( bool clearColor, bool clearDepth, float depthValue,
		const float colorValue[ 4 ] ) {
	if ( !VK_GuiExecutor_BeginFrame() ) {
		return;
	}
	if ( !vkExec.mainScopeOpen && !VK_Exec_BeginMainRendering( false ) ) {
		return;
	}

	VkClearAttachment attachments[ VK_MAX_COLOR_ATTACHMENTS + 1 ];
	memset( attachments, 0, sizeof( attachments ) );
	int attachmentCount = 0;
	for ( uint32_t i = 0; clearColor && i < vkExec.activePipelineTarget.colorCount; i++ ) {
		VkClearAttachment &attachment = attachments[ attachmentCount++ ];
		attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		attachment.colorAttachment = i;
		memcpy( attachment.clearValue.color.float32, colorValue, 4 * sizeof( float ) );
	}
	if ( clearDepth && vkExec.activeDepthAttachmentView != VK_NULL_HANDLE ) {
		vkExec.currentDepthClean = false;
		VkClearAttachment &attachment = attachments[ attachmentCount++ ];
		attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		if ( vkExec.activePipelineTarget.stencilFormat != VK_FORMAT_UNDEFINED ) {
			attachment.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
		}
		attachment.clearValue.depthStencil.depth = depthValue;
		attachment.clearValue.depthStencil.stencil = 128;
	}
	if ( attachmentCount == 0 ) {
		return;
	}

	VkClearRect rect;
	memset( &rect, 0, sizeof( rect ) );
	rect.rect.extent = vkExec.activeExtent;
	rect.layerCount = 1;
	vkCmdClearAttachments( vkExec.cmd, (uint32_t)attachmentCount, attachments, 1, &rect );
}

static void VK_TemporalPresentation_ClearScaleState( vkSceneScaleState_t &state ) {
	state.active = false;
	state.backendOwned = false;
	state.projectionRecentered = false;
	state.windowMultisample = false;
	memset( state.windowRect, 0, sizeof( state.windowRect ) );
	state.rootView = NULL;
	state.nativeWidth = 0;
	state.nativeHeight = 0;
	state.targetWidth = 0;
	state.targetHeight = 0;
	state.nativeProjectionOffsetX = 0.0f;
	state.nativeProjectionOffsetY = 0.0f;
	state.nativeViewport.Clear();
	state.rectRestores.Clear();
	state.rectRestores.SetGranularity( 256 );
	state.rectRestoreHash.Clear( 4096, 4096 );
}

static bool VK_TemporalPresentation_IsMainSceneView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->viewEntitys == NULL
			|| ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0
			|| viewDef->isSubview || viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL || viewDef->isXraySubview
			|| viewDef->renderView.viewID < 0 ) {
		return false;
	}
	return viewDef->renderWorld == NULL
		|| viewDef->renderWorld->mapName.Length() > 0;
}

static bool VK_TemporalPresentation_ViewMatchesRoot( const viewDef_t *viewDef,
		const viewDef_t *rootView ) {
	return viewDef != NULL && rootView != NULL
		&& viewDef->viewport.Equals( rootView->viewport )
		&& viewDef->renderView.width == rootView->renderView.width
		&& viewDef->renderView.height == rootView->renderView.height;
}

static const viewDef_t *VK_TemporalPresentation_RootForView(
		const viewDef_t *viewDef ) {
	if ( VK_TemporalPresentation_IsMainSceneView( viewDef ) ) {
		return viewDef;
	}
	if ( viewDef == NULL || viewDef->viewEntitys == NULL ) {
		return NULL;
	}

	if ( ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0 ) {
		// the main view that follows the backdrop on its target: in VR each
		// eye's, which the frame's one primary view is not
		const viewDef_t *rootView = VK_PostProcess_PortalSkyMainView( viewDef );
		if ( rootView == NULL ) {
			rootView = R_SubmittedPrimaryView();
		}
		return rootView != viewDef
			&& VK_TemporalPresentation_IsMainSceneView( rootView )
			&& VK_TemporalPresentation_ViewMatchesRoot( viewDef, rootView )
			? rootView : NULL;
	}

	// SS_SUBVIEW contributors render directly into their ancestor's viewport.
	// Capture-backed mirror/remote/refraction views use different footprints and
	// remain isolated on the target selected by their authored crop/copy stream.
	const viewDef_t *candidate = viewDef;
	while ( candidate != NULL && candidate->isSubview ) {
		const viewDef_t *superView = candidate->superView;
		if ( candidate->isXraySubview || superView == NULL
				|| candidate->subviewSurface == NULL
				|| candidate->subviewSurface->material == NULL
				|| candidate->subviewSurface->material->GetSort() != SS_SUBVIEW
				|| !VK_TemporalPresentation_ViewMatchesRoot( candidate, superView ) ) {
			return NULL;
		}
		candidate = superView;
	}
	return VK_TemporalPresentation_IsMainSceneView( candidate )
		&& VK_TemporalPresentation_ViewMatchesRoot( viewDef, candidate )
		? candidate : NULL;
}

static bool VK_TemporalPresentation_RootCoversNativeOutput(
		const viewDef_t *rootView ) {
	if ( rootView == NULL ) {
		return false;
	}
	const int width = rootView->viewport.x2 - rootView->viewport.x1 + 1;
	const int height = rootView->viewport.y2 - rootView->viewport.y1 + 1;
	return rootView->viewport.x1 == 0 && rootView->viewport.y1 == 0
		&& width == (int)VK_Exec_DefaultExtent().width
		&& height == (int)VK_Exec_DefaultExtent().height;
}

/*
====================
VK_TiledCapture_Rect

A capture larger than the window (R_ReadTiledPixels) draws the frame once per
window-sized tile, with tr.viewportOffset moved to the tile and the views on
the window moved with it (VK_Backend_ApplyTileOffset). Copying and
re-sampling a view that hangs off the window cannot work: the scene and
post-process copies clamp to the window and stretch it back over the whole
view, magnifying each tile. As OpenGL does (RB_TileOffsetX), the main scene
therefore renders into a scene target sized to the whole capture, at the
target's origin, and only its composite to the window takes the tile offset.

Returns the capture's rectangle in window pixels (bottom-left origin) while
such a capture is drawing. False for ordinary frames, captures that fit the
window, and rectangles the device cannot express as one viewport.
====================
*/
static bool VK_TiledCapture_Rect( int &x, int &y, int &width, int &height ) {
	x = tr.viewportOffset[0];
	y = tr.viewportOffset[1];
	width = tr.tiledViewport[0];
	height = tr.tiledViewport[1];
	if ( width <= 0 || height <= 0 || vkExecVROutputActive || vkExec.windowless
			|| ( width <= (int)VK_Exec_DefaultExtent().width
				&& height <= (int)VK_Exec_DefaultExtent().height ) ) {
		return false;
	}
	const VkPhysicalDeviceLimits &limits = vkCtx.deviceProperties.limits;
	return width <= (int)limits.maxViewportDimensions[0]
		&& height <= (int)limits.maxViewportDimensions[1]
		&& (float)x >= limits.viewportBoundsRange[0]
		&& (float)( x + width ) <= limits.viewportBoundsRange[1]
		&& (float)( (int)VK_Exec_DefaultExtent().height - height - y ) >= limits.viewportBoundsRange[0]
		&& (float)( (int)VK_Exec_DefaultExtent().height - y ) <= limits.viewportBoundsRange[1];
}

// The view is the whole capture of VK_TiledCapture_Rect, moved to the tile.
static bool VK_TiledCapture_ViewCovers( const viewDef_t *view, int x, int y,
		int width, int height ) {
	return view != NULL && view->viewport.x1 == x && view->viewport.y1 == y
		&& view->viewport.x2 == x + width - 1 && view->viewport.y2 == y + height - 1;
}

// Direct engine captures (envshot/probe faces) do not pass through the game's
// scene target. Keep an in-frame capture in the same float attachment as an
// ordinary HDR view, without scaling its smaller viewport to the whole window.
// Tiled/off-frame rectangles retain the existing path; this does not admit
// arbitrary nested targets or bypass complete-view material/post validation.
static bool VK_TemporalPresentation_HDRCaptureInFrame( const viewDef_t *view ) {
	return R_SubmittedTakingScreenshot()
		&& ( VK_PostProcess_HDRSceneRequested() || VK_HDRScene_PreviewRequested( view ) )
		&& view != NULL
		&& view->viewport.x1 >= 0 && view->viewport.y1 >= 0
		&& view->viewport.x2 >= view->viewport.x1 && view->viewport.y2 >= view->viewport.y1
		&& view->viewport.x2 < (int)VK_Exec_DefaultExtent().width
		&& view->viewport.y2 < (int)VK_Exec_DefaultExtent().height;
}


static bool VK_TemporalPresentation_BackendSceneRequested(
		const viewDef_t *rootView, int &targetWidth, int &targetHeight ) {
	targetWidth = 0;
	targetHeight = 0;
	if ( !VK_TemporalPresentation_RootCoversNativeOutput( rootView ) ) {
		return false;
	}
	const temporalPresentationFrameState_t &presentation =
		R_TemporalPresentation_GetFrameState();
	if ( presentation.frameNumber != backEnd.frameCount
			|| presentation.nativeWidth != (int)VK_Exec_DefaultExtent().width
			|| presentation.nativeHeight != (int)VK_Exec_DefaultExtent().height
			|| presentation.sceneWidth <= 0 || presentation.sceneHeight <= 0 ) {
		return false;
	}
	const bool sceneScaled = presentation.sceneWidth != presentation.nativeWidth
		|| presentation.sceneHeight != presentation.nativeHeight;
	if ( sceneScaled && !presentation.dynamicResolutionRequested
			&& presentation.effectiveScalePercent < 100
			&& r_resolutionScaleMode.GetInteger() == 0
			&& !R_TemporalPresentation_TemporalAARequested()
			&& !R_TemporalPresentation_ScreenSpaceEffectsRequested() ) {
		return false;
	}
	// The shared classic adapters draw into this backend-owned target at
	// native size (VK_SharedDomainSceneAllowed), so a shared domain no longer
	// moves its view back onto the swapchain: that changed the orientation of
	// the classic work beside it and broke same-settings parity (REN-01).
	// Keep native-size scenes in the same lower-origin attachment
	// convention as scaled/HDR scenes and OpenGL. Reversing the viewport on
	// the swapchain changes interpolation rounding even when the projected
	// coverage agrees; radial shadow references can cross a depth threshold
	// as a result. The existing spatial presenter normalizes the completed
	// scene's orientation.
	// The spatial presentation shader is also the projection-jitter safety
	// gate for a backend-owned scene target. If its swapchain pipeline cannot
	// be created, leave the view native so a later fixed-function scale cannot
	// expose subpixel jitter.
	if ( vkExec.temporalResolveVertModule == VK_NULL_HANDLE
			|| vkExec.temporalResolveFragModule == VK_NULL_HANDLE
			|| VK_TemporalPresentation_GetResolvePipeline() == VK_NULL_HANDLE ) {
		return false;
	}
	targetWidth = presentation.sceneWidth;
	targetHeight = presentation.sceneHeight;
	return true;
}

static int VK_TemporalPresentation_ScaleRectStart( int value,
		int sourceExtent, int targetExtent ) {
	return static_cast<int>( ( static_cast<int64>( value ) * targetExtent )
		/ sourceExtent );
}

static int VK_TemporalPresentation_ScaleRectEnd( int value,
		int sourceExtent, int targetExtent ) {
	return static_cast<int>( ( ( static_cast<int64>( value + 1 ) * targetExtent )
		+ sourceExtent - 1 ) / sourceExtent ) - 1;
}

static void VK_TemporalPresentation_ScaleLocalRect( idScreenRect &rect,
		int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	if ( rect.IsEmpty() || sourceWidth <= 0 || sourceHeight <= 0
			|| targetWidth <= 0 || targetHeight <= 0 ) {
		return;
	}
	const int x1 = idMath::ClampInt( 0, targetWidth - 1,
		VK_TemporalPresentation_ScaleRectStart( rect.x1, sourceWidth, targetWidth ) );
	const int y1 = idMath::ClampInt( 0, targetHeight - 1,
		VK_TemporalPresentation_ScaleRectStart( rect.y1, sourceHeight, targetHeight ) );
	const int x2 = idMath::ClampInt( 0, targetWidth - 1,
		VK_TemporalPresentation_ScaleRectEnd( rect.x2, sourceWidth, targetWidth ) );
	const int y2 = idMath::ClampInt( 0, targetHeight - 1,
		VK_TemporalPresentation_ScaleRectEnd( rect.y2, sourceHeight, targetHeight ) );
	if ( x2 < x1 || y2 < y1 ) {
		rect.Clear();
		return;
	}
	rect.x1 = static_cast<short>( x1 );
	rect.y1 = static_cast<short>( y1 );
	rect.x2 = static_cast<short>( x2 );
	rect.y2 = static_cast<short>( y2 );
}

static bool VK_TemporalPresentation_RecordScaledRect(
		vkSceneScaleState_t &state, idScreenRect *rect ) {
	if ( rect == NULL ) {
		return false;
	}
	const int key = static_cast<int>( reinterpret_cast<uintptr_t>( rect ) >> 4 );
	for ( int i = state.rectRestoreHash.First( key ); i != -1;
			i = state.rectRestoreHash.Next( i ) ) {
		if ( state.rectRestores[i].rect == rect ) {
			return false;
		}
	}
	vkSceneScaleState_t::rectRestore_t &restore = state.rectRestores.Alloc();
	restore.rect = rect;
	restore.original = *rect;
	state.rectRestoreHash.Add( key, state.rectRestores.Num() - 1 );
	return true;
}

static void VK_TemporalPresentation_ScaleTrackedRect(
		vkSceneScaleState_t &state, idScreenRect *rect,
		int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	if ( !VK_TemporalPresentation_RecordScaledRect( state, rect ) ) {
		return;
	}
	VK_TemporalPresentation_ScaleLocalRect( *rect, sourceWidth, sourceHeight,
		targetWidth, targetHeight );
}

static void VK_TemporalPresentation_ScaleDrawSurf(
		vkSceneScaleState_t &state, const drawSurf_t *surf,
		int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	if ( surf != NULL ) {
		VK_TemporalPresentation_ScaleTrackedRect( state,
			&const_cast<drawSurf_t *>( surf )->scissorRect,
			sourceWidth, sourceHeight, targetWidth, targetHeight );
	}
}

static void VK_TemporalPresentation_ScaleDrawSurfChain(
		vkSceneScaleState_t &state, const drawSurf_t *surf,
		int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	for ( const drawSurf_t *chainSurf = surf; chainSurf != NULL;
			chainSurf = chainSurf->nextOnLight ) {
		VK_TemporalPresentation_ScaleDrawSurf( state, chainSurf, sourceWidth,
			sourceHeight, targetWidth, targetHeight );
	}
}

static void VK_TemporalPresentation_ScaleLight(
		vkSceneScaleState_t &state, const viewLight_t *vLight,
		int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	if ( vLight == NULL ) {
		return;
	}
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->globalShadows,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->localInteractions,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->localShadows,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->globalInteractions,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->localShadowMapCasters,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->globalShadowMapCasters,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state,
		vLight->localTranslucentShadowMapCasters,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state,
		vLight->globalTranslucentShadowMapCasters,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	VK_TemporalPresentation_ScaleDrawSurfChain( state, vLight->translucentInteractions,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
}

static bool VK_TemporalPresentation_BeginScale( vkSceneScaleState_t &state,
		const viewDef_t *viewDef, const viewDef_t *rootView,
		int targetWidth, int targetHeight, bool backendOwned ) {
	VK_TemporalPresentation_ClearScaleState( state );
	if ( viewDef == NULL || rootView == NULL || targetWidth <= 0 || targetHeight <= 0
			|| targetWidth > 32767 || targetHeight > 32767 ) {
		return false;
	}
	viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
	const int sourceWidth = mutableView->viewport.x2 - mutableView->viewport.x1 + 1;
	const int sourceHeight = mutableView->viewport.y2 - mutableView->viewport.y1 + 1;
	if ( sourceWidth <= 0 || sourceHeight <= 0 ) {
		return false;
	}

	state.active = true;
	state.backendOwned = backendOwned;
	state.rootView = rootView;
	state.nativeWidth = sourceWidth;
	state.nativeHeight = sourceHeight;
	state.targetWidth = targetWidth;
	state.targetHeight = targetHeight;
	state.nativeViewport = mutableView->viewport;
	// Native-scale TAA still needs backend ownership so the jittered 3D scene
	// reaches a history consumer before native UI begins. It needs no coordinate
	// mutation, but EndView must retain the same transaction/composite seam.
	if ( sourceWidth == targetWidth && sourceHeight == targetHeight ) {
		return true;
	}
	VK_TemporalPresentation_ScaleTrackedRect( state, &mutableView->scissor,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
	mutableView->viewport.x1 = 0;
	mutableView->viewport.y1 = 0;
	mutableView->viewport.x2 = static_cast<short>( targetWidth - 1 );
	mutableView->viewport.y2 = static_cast<short>( targetHeight - 1 );

	for ( int i = 0; i < mutableView->numDrawSurfs; i++ ) {
		VK_TemporalPresentation_ScaleDrawSurf( state, mutableView->drawSurfs[i],
			sourceWidth, sourceHeight, targetWidth, targetHeight );
	}
	for ( viewLight_t *vLight = mutableView->viewLights; vLight != NULL;
			vLight = vLight->next ) {
		VK_TemporalPresentation_ScaleTrackedRect( state, &vLight->scissorRect,
			sourceWidth, sourceHeight, targetWidth, targetHeight );
		VK_TemporalPresentation_ScaleLight( state, vLight, sourceWidth,
			sourceHeight, targetWidth, targetHeight );
	}
	for ( viewEntity_t *vEntity = mutableView->viewEntitys; vEntity != NULL;
			vEntity = vEntity->next ) {
		VK_TemporalPresentation_ScaleTrackedRect( state, &vEntity->scissorRect,
			sourceWidth, sourceHeight, targetWidth, targetHeight );
	}
	return true;
}

static void VK_TemporalPresentation_RestoreScale( vkSceneScaleState_t &state,
		const viewDef_t *viewDef ) {
	if ( !state.active || viewDef == NULL ) {
		return;
	}
	viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
	mutableView->viewport = state.nativeViewport;
	for ( int i = state.rectRestores.Num() - 1; i >= 0; i-- ) {
		if ( state.rectRestores[i].rect != NULL ) {
			*state.rectRestores[i].rect = state.rectRestores[i].original;
		}
	}
	state.rectRestores.Clear();
	state.rectRestoreHash.Clear();
	state.active = false;
}

static void VK_TemporalPresentation_RecenterDirectProjection(
		vkSceneScaleState_t &state, const viewDef_t *viewDef ) {
	if ( viewDef == NULL || !viewDef->temporalJitterEnabled
			|| state.projectionRecentered ) {
		return;
	}
	const int width = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int height = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( width <= 0 || height <= 0 ) {
		return;
	}
	viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
	state.nativeProjectionOffsetX = mutableView->projectionMatrix[8];
	state.nativeProjectionOffsetY = mutableView->projectionMatrix[9];
	mutableView->projectionMatrix[8] -= 2.0f
		* mutableView->temporalJitterPixels.x / static_cast<float>( width );
	mutableView->projectionMatrix[9] -= 2.0f
		* mutableView->temporalJitterPixels.y / static_cast<float>( height );
	state.projectionRecentered = true;

	// No temporal consumer owns this direct view. Retire image/camera history so
	// a later successful offscreen frame is seeded instead of blending across
	// the spatial-only gap. A late capture already advanced this generation.
	if ( viewDef->temporalHistoryGeneration
			== R_TemporalPresentation_HistoryGeneration() ) {
		R_TemporalPresentation_InvalidateHistory(
			"Vulkan temporal scene ownership unavailable" );
	}
}

static void VK_TemporalPresentation_RestoreDirectProjection(
		vkSceneScaleState_t &state, const viewDef_t *viewDef ) {
	if ( !state.projectionRecentered || viewDef == NULL ) {
		return;
	}
	viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
	mutableView->projectionMatrix[8] = state.nativeProjectionOffsetX;
	mutableView->projectionMatrix[9] = state.nativeProjectionOffsetY;
	state.projectionRecentered = false;
}

static void VK_TemporalPresentation_RetireDepthStamps( void ) {
	for ( int i = 0; i < VK_TEMPORAL_DEPTH_STAMP_COUNT; i++ ) {
		vkExec.temporalDepthStamps[ i ].valid = false;
	}
}

static void VK_TemporalPresentation_ObserveHistoryAndCapture( void ) {
	const unsigned int historyGeneration =
		R_TemporalPresentation_HistoryGeneration();
	if ( vkExec.temporalHistoryGenerationSeen != historyGeneration ) {
		// Both backend-owned and game-owned Vulkan histories retire at the shared
		// generation seam. Game ownership validates its immutable command later;
		// direct roots also drop their local ping-pong immediately.
		vkExec.temporalHistoryGenerationSeen = historyGeneration;
		vkExec.temporalDirectHistoryGeneration = historyGeneration;
		vkExec.temporalDirectHistoryValid = false;
		vkExec.temporalDirectHistoryFrame = -1;
		VK_TemporalPresentation_RetireDepthStamps();
	}
	if ( R_SubmittedTakingScreenshot()
			&& vkExec.temporalCaptureInvalidatedFrame != backEnd.frameCount ) {
		R_TemporalPresentation_MarkCurrentFrameCapture(
			"Vulkan execution-time capture" );
		vkExec.temporalHistoryGenerationSeen =
			R_TemporalPresentation_HistoryGeneration();
		vkExec.temporalDirectHistoryGeneration =
			vkExec.temporalHistoryGenerationSeen;
		vkExec.temporalDirectHistoryValid = false;
		vkExec.temporalDirectHistoryFrame = -1;
		// The capture retires history through the generation above. This
		// frame's depth stays complete: a capture presents it spatially, with
		// the screen-space effects that read it (VK_TemporalPresentation_DepthCurrentForCapture).
		vkExec.temporalCaptureInvalidatedFrame = backEnd.frameCount;
	}
}

static vkTemporalDepthStamp_t *VK_TemporalPresentation_FindDepthStamp(
		const idRenderTexture *target, bool allocate ) {
	if ( target == NULL ) {
		return NULL;
	}
	int free = -1;
	for ( int i = 0; i < VK_TEMPORAL_DEPTH_STAMP_COUNT; i++ ) {
		if ( vkExec.temporalDepthStamps[ i ].target == target ) {
			return &vkExec.temporalDepthStamps[ i ];
		}
		if ( free < 0 && vkExec.temporalDepthStamps[ i ].target == NULL ) {
			free = i;
		}
	}
	if ( !allocate ) {
		return NULL;
	}
	if ( free < 0 ) {
		free = vkExec.temporalDepthStampReplacement;
		vkExec.temporalDepthStampReplacement =
			( vkExec.temporalDepthStampReplacement + 1 ) % VK_TEMPORAL_DEPTH_STAMP_COUNT;
	}
	vkTemporalDepthStamp_t &stamp = vkExec.temporalDepthStamps[ free ];
	memset( &stamp, 0, sizeof( stamp ) );
	stamp.target = const_cast<idRenderTexture *>( target );
	stamp.frame = -1;
	return &stamp;
}

// Records whether this frame's depth in target is complete. A failure retires
// only that target's proof; other targets keep theirs.
static void VK_TemporalPresentation_StampDepth(
		idRenderTexture *target, bool success ) {
	vkTemporalDepthStamp_t *stamp = VK_TemporalPresentation_FindDepthStamp( target, true );
	if ( stamp == NULL ) {
		return;
	}
	stamp->frame = backEnd.frameCount;
	stamp->historyGeneration = R_TemporalPresentation_HistoryGeneration();
	stamp->storageGeneration = 0;
	stamp->valid = false;
	if ( !success || target->GetDepthImage() == NULL ) {
		return;
	}
	stamp->storageGeneration = static_cast<unsigned long long>(
		target->GetDepthImage()->GetStorageGeneration() );
	stamp->valid = true;
}

// A capture frame advances the history generation before its resolve, so it
// cannot pass the generation check, yet its depth is this frame's and the
// spatial present's screen-space effects need it (as OpenGL's capture path).
static bool VK_TemporalPresentation_DepthCurrentForCapture(
		idRenderTexture *target, idImage *depthImage ) {
	const vkTemporalDepthStamp_t *found = VK_TemporalPresentation_FindDepthStamp( target, false );
	return found != NULL && depthImage != NULL && found->valid
		&& found->frame == backEnd.frameCount
		&& found->storageGeneration
			== static_cast<unsigned long long>( depthImage->GetStorageGeneration() );
}

static bool VK_TemporalPresentation_DepthStampMatches(
		idRenderTexture *target, idImage *depthImage,
		unsigned int historyGeneration ) {
	const vkTemporalDepthStamp_t *found = VK_TemporalPresentation_FindDepthStamp( target, false );
	if ( found == NULL || depthImage == NULL ) {
		return false;
	}
	const int temporalDepthStampFrame = found->frame;
	return found->valid
		&& temporalDepthStampFrame == backEnd.frameCount
		&& found->historyGeneration == historyGeneration
		&& found->storageGeneration
			== static_cast<unsigned long long>(
				depthImage->GetStorageGeneration() );
}

static bool VK_TemporalPresentation_BlitSupported( VkFormat sourceFormat,
		VkFilter &filter ) {
	const VkFormat destinationFormat = VK_Exec_DefaultColorFormat();
	static VkPhysicalDevice cachedPhysDev = VK_NULL_HANDLE;
	static VkFormat cachedSrcFormat = VK_FORMAT_UNDEFINED;
	static VkFormat cachedDstFormat = VK_FORMAT_UNDEFINED;
	static bool cachedSupported = false;
	static VkFilter cachedFilter = VK_FILTER_NEAREST;
	if ( cachedPhysDev == vkCtx.physicalDevice
			&& cachedSrcFormat == sourceFormat
			&& cachedDstFormat == destinationFormat ) {
		if ( cachedSupported ) {
			filter = cachedFilter;
		}
		return cachedSupported;
	}
	VkFormatProperties sourceProperties;
	VkFormatProperties destinationProperties;
	memset( &sourceProperties, 0, sizeof( sourceProperties ) );
	memset( &destinationProperties, 0, sizeof( destinationProperties ) );
	vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice,
		sourceFormat, &sourceProperties );
	vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice,
		destinationFormat, &destinationProperties );
	cachedPhysDev = vkCtx.physicalDevice;
	cachedSrcFormat = sourceFormat;
	cachedDstFormat = destinationFormat;
	if ( ( sourceProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT ) == 0
			|| ( destinationProperties.optimalTilingFeatures
				& VK_FORMAT_FEATURE_BLIT_DST_BIT ) == 0 ) {
		cachedSupported = false;
		return false;
	}
	cachedFilter = ( sourceProperties.optimalTilingFeatures
		& VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ) != 0
		? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	cachedSupported = true;
	filter = cachedFilter;
	return true;
}

// Depth formats have no mandatory blit support, so probe before using a single
// flipped vkCmdBlitImage in place of the per-row depth copy. Source and
// destination share the depth format (the copyDepth path requires it).
static bool VK_Exec_DepthBlitSupported( VkFormat depthFormat ) {
	VkFormatProperties properties;
	memset( &properties, 0, sizeof( properties ) );
	vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, depthFormat, &properties );
	return ( properties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT ) != 0
		&& ( properties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT ) != 0;
}

static bool VK_TemporalPresentation_AllocateSceneTarget( idImage *&color, idImage *&depth,
		idRenderTexture *&target, const char *colorName, const char *depthName,
		textureFormat_t format, int width, int height, int samples ) {
	idImageOpts colorOpts;
	colorOpts.format = format;
	colorOpts.colorFormat = CFM_DEFAULT;
	colorOpts.numLevels = 1;
	colorOpts.textureType = TT_2D;
	colorOpts.isPersistant = true;
	colorOpts.width = width;
	colorOpts.height = height;
	colorOpts.numMSAASamples = samples;
	idImageOpts depthOpts = colorOpts;
	depthOpts.format = FMT_DEPTH_STENCIL;
	if ( color == NULL ) {
		color = globalImages->ScratchImage( colorName, &colorOpts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
	} else {
		color->AllocImage( colorOpts, TF_LINEAR, TR_CLAMP );
	}
	if ( depth == NULL ) {
		depth = globalImages->ScratchImage( depthName, &depthOpts, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	} else {
		depth->AllocImage( depthOpts, TF_NEAREST, TR_CLAMP );
	}
	if ( color == NULL || depth == NULL || !color->IsLoaded() || !depth->IsLoaded() ) {
		return false;
	}
	// Format-specific limits can differ from the device-wide intersection.
	// Select the lower actual tier for both attachments before binding them.
	const int commonSamples = Min( color->GetOpts().numMSAASamples, depth->GetOpts().numMSAASamples );
	if ( color->GetOpts().numMSAASamples != commonSamples ) {
		colorOpts.numMSAASamples = commonSamples;
		color->AllocImage( colorOpts, TF_LINEAR, TR_CLAMP );
	}
	if ( depth->GetOpts().numMSAASamples != commonSamples ) {
		depthOpts.numMSAASamples = commonSamples;
		depth->AllocImage( depthOpts, TF_NEAREST, TR_CLAMP );
	}
	if ( target == NULL ) {
		target = tr.CreateRenderTexture( color, depth );
	}
	return target != NULL && target->EnsureDeviceHandle();
}

static idRenderTexture *VK_TemporalPresentation_SampledSceneTarget( void ) {
	return vkExec.temporalSceneColorImage != NULL
			&& vkExec.temporalSceneColorImage->GetOpts().numMSAASamples > 1
			? vkExec.temporalSceneResolveRenderTexture : vkExec.temporalSceneRenderTexture;
}

static bool VK_TemporalPresentation_EnsureSceneTarget( int width, int height ) {
	const int maxDimension = Min( 32767,
		static_cast<int>( vkCtx.deviceProperties.limits.maxImageDimension2D ) );
	if ( width <= 0 || height <= 0 || width > maxDimension
			|| height > maxDimension ) {
		if ( !vkExec.temporalSceneAllocationWarned ) {
			vkExec.temporalSceneAllocationWarned = true;
			common->Warning(
				"Vulkan: temporal scene target %dx%d exceeds device/composite support; using native rendering",
				width, height );
		}
		return false;
	}

	const textureFormat_t sceneFormat = VK_PostProcess_HDRSceneRequested() ? FMT_RGBA16F : FMT_RGBA8;
	const int requestedSamples = r_multiSamples.GetInteger() > 1 ? r_multiSamples.GetInteger() : 0;
	const bool formatChanged = vkExec.temporalSceneColorImage != NULL
		&& vkExec.temporalSceneColorImage->GetOpts().format != sceneFormat;
	const bool sizeChanged = vkExec.temporalSceneWidth != width
		|| vkExec.temporalSceneHeight != height || formatChanged
		|| vkExec.temporalSceneRequestedSamples != requestedSamples;
	if ( sizeChanged || vkExec.temporalSceneRenderTexture == NULL ) {
		if ( !VK_TemporalPresentation_AllocateSceneTarget(
				vkExec.temporalSceneColorImage, vkExec.temporalSceneDepthImage,
				vkExec.temporalSceneRenderTexture, "_vkTemporalSceneColor", "_vkTemporalSceneDepth",
				sceneFormat, width, height, requestedSamples ) ) {
			return false;
		}
		if ( vkExec.temporalSceneColorImage->GetOpts().numMSAASamples > 1
				&& !VK_TemporalPresentation_AllocateSceneTarget(
					vkExec.temporalSceneResolveColorImage, vkExec.temporalSceneResolveDepthImage,
					vkExec.temporalSceneResolveRenderTexture,
					"_vkTemporalSceneResolveColor", "_vkTemporalSceneResolveDepth",
					sceneFormat, width, height, 0 ) ) {
			return false;
		}
		vkExec.temporalSceneRenderTexture->SetDebugLabel( "Vulkan temporal presentation scene" );
		vkExec.temporalSceneRequestedSamples = requestedSamples;
	}

	if ( vkExec.temporalSceneRenderTexture == NULL
			|| vkExec.temporalSceneRenderTexture->GetWidth() != width
			|| vkExec.temporalSceneRenderTexture->GetHeight() != height ) {
		if ( !vkExec.temporalSceneAllocationWarned ) {
			vkExec.temporalSceneAllocationWarned = true;
			common->Warning(
				"Vulkan: temporal scene target allocation failed; using native rendering" );
		}
		return false;
	}

	if ( sizeChanged ) {
		vkExec.temporalSceneWidth = width;
		vkExec.temporalSceneHeight = height;
		vkExec.temporalSceneFrame = -1;
		vkExec.temporalSceneRoot = NULL;
		vkExec.temporalScenePendingComposite = false;
		vkExec.temporalHistoryGenerationSeen =
			R_TemporalPresentation_HistoryGeneration();
	}
	vkExec.temporalSceneAllocationWarned = false;
	return true;
}

/*
====================
Direct temporal history slots (VR-05)

A VR frame resolves the backend's own temporal scene once per eye (the
multiplayer path), each eye from its own history: vkExec's direct-history
fields belong to the active slot (viewDef_t::temporalHistorySlot), and the
other slot's wait here, trading places when the other eye resolves. Flat
rendering only ever uses slot 0.
====================
*/

template<typename T> static void VK_SwapDirectHistoryValue( T &a, T &b ) {
	const T saved = a;
	a = b;
	b = saved;
}

static void VK_TemporalPresentation_SelectDirectHistorySlot( int slot ) {
	slot = slot == 1 ? 1 : 0;
	if ( slot == vkDirectHistoryActiveSlot ) {
		return;
	}
	vkDirectHistorySlot_t &other = vkDirectHistoryStoredSlot;
	for ( int i = 0; i < 2; ++i ) {
		VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryImages[i], other.images[i] );
		VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryRenderTextures[i], other.renderTextures[i] );
		VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryStorageGenerations[i], other.storageGenerations[i] );
	}
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryWidth, other.width );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryHeight, other.height );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryReadIndex, other.readIndex );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryFrame, other.frame );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryGeneration, other.generation );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryViewIdentity, other.viewIdentity );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryValid, other.valid );
	VK_SwapDirectHistoryValue( vkExec.temporalDirectHistoryAllocationWarned, other.allocationWarned );
	vkDirectHistoryActiveSlot = slot;
}

static void VK_TemporalPresentation_ResetDirectHistory(
		const char *reason, bool invalidateSharedGeneration ) {
	const unsigned int generation =
		R_TemporalPresentation_HistoryGeneration();
	if ( invalidateSharedGeneration && vkExec.temporalDirectHistoryValid
			&& vkExec.temporalDirectHistoryGeneration == generation ) {
		R_TemporalPresentation_InvalidateHistory( reason );
	}
	vkExec.temporalHistoryGenerationSeen =
		R_TemporalPresentation_HistoryGeneration();
	vkExec.temporalDirectHistoryGeneration =
		vkExec.temporalHistoryGenerationSeen;
	vkExec.temporalDirectHistoryReadIndex = 0;
	vkExec.temporalDirectHistoryFrame = -1;
	vkExec.temporalDirectHistoryViewIdentity = 0;
	vkExec.temporalDirectHistoryValid = false;
}

static bool VK_TemporalPresentation_EnsureDirectHistoryTargets(
		int width, int height ) {
	const int maxDimension = Min( 32767,
		static_cast<int>( vkCtx.deviceProperties.limits.maxImageDimension2D ) );
	if ( width <= 0 || height <= 0 || width > maxDimension
			|| height > maxDimension ) {
		return false;
	}

	const bool hadExtent = vkExec.temporalDirectHistoryWidth > 0
		&& vkExec.temporalDirectHistoryHeight > 0;
	const bool extentChanged = vkExec.temporalDirectHistoryWidth != width
		|| vkExec.temporalDirectHistoryHeight != height;
	bool resourceChanged = hadExtent && extentChanged;
	bool ready = true;

	idImageOpts opts;
	opts.format = FMT_RGBA16F;
	opts.colorFormat = CFM_DEFAULT;
	opts.numLevels = 1;
	opts.textureType = TT_2D;
	opts.isPersistant = true;
	opts.width = width;
	opts.height = height;
	opts.numMSAASamples = 0;

	for ( int i = 0; i < 2; ++i ) {
		idRenderTexture *&target =
			vkExec.temporalDirectHistoryRenderTextures[i];
		idImage *&image = vkExec.temporalDirectHistoryImages[i];
		if ( target != NULL && extentChanged ) {
			resourceChanged = true;
			(void)tr.ResizeRenderTexture( target, width, height );
		}
		if ( target == NULL ) {
			if ( image == NULL ) {
				// a VR frame's right eye keeps images of its own
				image = globalImages->ScratchImage(
					va( "_vkTemporalDirectHistory%d", vkDirectHistoryActiveSlot * 2 + i ),
					&opts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
			} else if ( image->GetUploadWidth() != width
					|| image->GetUploadHeight() != height ) {
				image->Resize( width, height );
			}
			if ( image != NULL ) {
				target = tr.CreateRenderTexture( image, NULL );
			}
			if ( target != NULL ) {
				target->SetDebugLabel( va( "Vulkan direct temporal history %d (native)",
					vkDirectHistoryActiveSlot * 2 + i ) );
			}
		}

		if ( target == NULL || image == NULL
				|| target->GetWidth() != width
				|| target->GetHeight() != height ) {
			ready = false;
			continue;
		}
		const unsigned long long storageGeneration =
			static_cast<unsigned long long>( image->GetStorageGeneration() );
		if ( vkExec.temporalDirectHistoryStorageGenerations[i] != 0
				&& vkExec.temporalDirectHistoryStorageGenerations[i]
					!= storageGeneration ) {
			resourceChanged = true;
		}
		vkExec.temporalDirectHistoryStorageGenerations[i] = storageGeneration;
	}

	if ( !ready ) {
		VK_TemporalPresentation_ResetDirectHistory(
			"Vulkan direct temporal history resource loss", true );
		if ( !vkExec.temporalDirectHistoryAllocationWarned ) {
			vkExec.temporalDirectHistoryAllocationWarned = true;
			common->Warning(
				"Vulkan: native temporal history allocation failed; using spatial presentation" );
		}
		return false;
	}
	if ( resourceChanged ) {
		VK_TemporalPresentation_ResetDirectHistory(
			"Vulkan direct temporal history resources changed", true );
	}
	vkExec.temporalDirectHistoryWidth = width;
	vkExec.temporalDirectHistoryHeight = height;
	vkExec.temporalDirectHistoryAllocationWarned = false;
	return true;
}

static bool VK_TemporalPresentation_ResolvePendingSceneTemporal(
		const viewDef_t *viewDef ) {
	const temporalPresentationFrameState_t &presentation =
		R_TemporalPresentation_GetFrameState();
	const bool captureFrame = R_SubmittedTakingScreenshot()
		|| presentation.captureFrozen || presentation.captureForcedNative
		|| ( viewDef != NULL && viewDef->temporalCaptureFrame );
	if ( viewDef == NULL || !presentation.temporalAARequested || captureFrame ) {
		return false;
	}
	VK_TemporalPresentation_SelectDirectHistorySlot( viewDef->temporalHistorySlot );
	const int outputWidth = static_cast<int>( VK_Exec_DefaultExtent().width );
	const int outputHeight = static_cast<int>( VK_Exec_DefaultExtent().height );
	if ( outputWidth <= 0 || outputHeight <= 0
			|| !VK_TemporalPresentation_EnsureDirectHistoryTargets(
				outputWidth, outputHeight ) ) {
		return false;
	}

	const unsigned int generation =
		R_TemporalPresentation_HistoryGeneration();
	const bool continuity = vkExec.temporalDirectHistoryValid
		&& vkExec.temporalDirectHistoryGeneration == generation
		&& vkExec.temporalDirectHistoryViewIdentity
			== viewDef->temporalViewIdentity
		&& vkExec.temporalDirectHistoryFrame == backEnd.frameCount - 1
		&& viewDef->temporalPrepared && viewDef->temporalHistoryValid
		&& viewDef->temporalPreviousProjectionValid
		&& viewDef->temporalHistoryGeneration == generation;
	const int readIndex = vkExec.temporalDirectHistoryReadIndex;
	const int writeIndex = readIndex ^ 1;

	resolveTemporalPresentationCommand_t command;
	memset( &command, 0, sizeof( command ) );
	command.sceneColorTarget = VK_TemporalPresentation_SampledSceneTarget();
	command.sceneDepthTarget = command.sceneColorTarget;
	command.historyReadTarget = continuity
		? vkExec.temporalDirectHistoryRenderTextures[readIndex] : NULL;
	command.historyWriteTarget =
		vkExec.temporalDirectHistoryRenderTextures[writeIndex];
	command.viewDef = viewDef;
	command.presentation.frameNumber = backEnd.frameCount;
	command.presentation.outputWidth = outputWidth;
	command.presentation.outputHeight = outputHeight;
	command.presentation.sceneWidth = vkExec.temporalSceneWidth;
	command.presentation.sceneHeight = vkExec.temporalSceneHeight;
	command.presentation.effectiveScalePercent =
		presentation.effectiveScalePercent;
	command.presentation.historyGeneration = generation;
	command.presentation.dynamicResolutionRequested =
		presentation.dynamicResolutionRequested;
	command.presentation.dynamicResolutionActive =
		presentation.dynamicResolutionActive;
	command.presentation.temporalAARequested = true;
	command.historyGeneration = generation;
	command.historyValid = continuity;
	command.feedback = presentation.temporalFeedback;
	command.reactiveScale = presentation.temporalReactiveScale;
	command.debugMode = presentation.temporalDebugMode;
	command.advancedScreenSpace = presentation.advancedScreenSpace;

	bool historyAdvanced = false;
	const bool presented = VK_TemporalPresentation_ResolveTargets(
		command, false, &historyAdvanced );
	if ( !presented ) {
		vkExec.temporalDirectHistoryValid = false;
		vkExec.temporalDirectHistoryFrame = -1;
		return false;
	}
	if ( historyAdvanced ) {
		vkExec.temporalDirectHistoryReadIndex = writeIndex;
		vkExec.temporalDirectHistoryGeneration =
			R_TemporalPresentation_HistoryGeneration();
		vkExec.temporalDirectHistoryViewIdentity =
			viewDef->temporalViewIdentity;
		vkExec.temporalDirectHistoryFrame = backEnd.frameCount;
		vkExec.temporalDirectHistoryValid =
			vkExec.temporalDirectHistoryGeneration == generation;
	} else if ( vkExec.temporalDirectHistoryGeneration
			!= R_TemporalPresentation_HistoryGeneration() ) {
		vkExec.temporalDirectHistoryGeneration =
			R_TemporalPresentation_HistoryGeneration();
		vkExec.temporalDirectHistoryValid = false;
		vkExec.temporalDirectHistoryFrame = -1;
	}
	return true;
}

static bool VK_TemporalPresentation_CompositePendingScene( void ) {
	if ( !vkExec.temporalScenePendingComposite ) {
		return true;
	}
	if ( !vkExec.frameOpen || vkExec.temporalSceneRenderTexture == NULL ) {
		vkExec.temporalScenePendingComposite = false;
		vkExec.temporalSceneRoot = NULL;
		R_TemporalPresentation_InvalidateHistory(
			"Vulkan temporal scene composite unavailable" );
		return false;
	}

	idRenderTexture *sampledTarget = VK_TemporalPresentation_SampledSceneTarget();
	if ( sampledTarget != vkExec.temporalSceneRenderTexture ) {
		const bool depthComplete = VK_TemporalPresentation_DepthStampMatches(
			vkExec.temporalSceneRenderTexture, vkExec.temporalSceneDepthImage,
			R_TemporalPresentation_HistoryGeneration() );
		if ( !VK_Exec_ResolveRenderTargets( vkExec.temporalSceneRenderTexture,
				sampledTarget, depthComplete ) ) {
			VK_TemporalPresentation_StampDepth( sampledTarget, false );
			return false;
		}
		if ( !depthComplete ) {
			VK_TemporalPresentation_StampDepth( sampledTarget, false );
		}
	}
	vkImageEntry_t *sceneColor = NULL;
	vkImageEntry_t *sceneDepth = NULL;
	if ( !VK_Exec_RenderTextureEntries( sampledTarget,
			sceneColor, sceneDepth ) || sceneColor == NULL
			|| sceneColor->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( sceneColor->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) == 0 ) {
		return false;
	}
	if ( vkExec.activeRenderTexture != vkExec.temporalSceneRenderTexture
			&& !VK_Exec_SetRenderTarget( vkExec.temporalSceneRenderTexture ) ) {
		return false;
	}
	if ( !VK_Exec_SetRenderTarget( NULL ) ) {
		return false;
	}
	const viewDef_t *sceneRoot = vkExec.temporalSceneRoot;
	const bool depthReady = sceneDepth != NULL
		&& ( sceneDepth->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) != 0
		&& ( R_SubmittedTakingScreenshot()
			? VK_TemporalPresentation_DepthCurrentForCapture( sampledTarget, sampledTarget->GetDepthImage() )
			: VK_TemporalPresentation_DepthStampMatches( sampledTarget,
				sampledTarget->GetDepthImage(), R_TemporalPresentation_HistoryGeneration() ) );
	// A tile of a larger-than-window capture shows its part of the whole
	// capture's scene: the scene is drawn over the capture's rectangle, which
	// the root view still holds in window pixels (bottom-left origin), so the
	// window receives it one-to-one. The pass uses a positive, top-down
	// viewport (DrawResolve). Captures keep no temporal history.
	const bool tiled = vkExec.temporalSceneTiled && sceneRoot != NULL;
	VkViewport tileViewport;
	memset( &tileViewport, 0, sizeof( tileViewport ) );
	if ( tiled ) {
		const int width = sceneRoot->viewport.x2 - sceneRoot->viewport.x1 + 1;
		const int height = sceneRoot->viewport.y2 - sceneRoot->viewport.y1 + 1;
		tileViewport.x = (float)sceneRoot->viewport.x1;
		tileViewport.y = (float)( (int)VK_Exec_DefaultExtent().height
			- sceneRoot->viewport.y1 - height );
		tileViewport.width = (float)width;
		tileViewport.height = (float)height;
		tileViewport.maxDepth = 1.0f;
	}
	// Let the resolver validate the exact depth-success stamp. A missing or
	// stale depth image is a spatial/no-write result that must advance the
	// shared invalidation generation rather than silently bypassing ownership.
	const bool temporalPresented = !tiled
		&& VK_TemporalPresentation_ResolvePendingSceneTemporal( sceneRoot );
	const bool presented = temporalPresented
		|| VK_TemporalPresentation_DrawPendingSceneSpatial( sceneRoot,
			sampledTarget->GetColorImage( 0 ), sceneColor,
			depthReady ? sampledTarget->GetDepthImage() : NULL,
			depthReady ? sceneDepth : NULL, tiled ? &tileViewport : NULL );
	if ( presented ) {
		vkExec.temporalScenePendingComposite = false;
		vkExec.temporalSceneTiled = false;
		vkExec.temporalSceneRoot = NULL;
		if ( backEnd.renderTexture == vkExec.temporalSceneRenderTexture ) {
			backEnd.renderTexture = NULL;
		}
		if ( backEnd.feedbackRenderTexture == vkExec.temporalSceneRenderTexture ) {
			backEnd.feedbackRenderTexture = NULL;
		}
		return true;
	}

	// Shader creation is capability-gated before the low-resolution target is
	// selected. A failure here is therefore an execution-time resource fault;
	// preserve a visible frame with the transfer fallback and retire history.
	if ( vkExec.temporalSceneCompositeInvalidatedFrame
			!= backEnd.frameCount ) {
		R_TemporalPresentation_InvalidateHistory(
			"Vulkan temporal spatial composite execution failed" );
		vkExec.temporalHistoryGenerationSeen =
			R_TemporalPresentation_HistoryGeneration();
		vkExec.temporalSceneCompositeInvalidatedFrame = backEnd.frameCount;
	}
	if ( tiled || ( sceneRoot != NULL && sceneRoot->temporalJitterEnabled ) ) {
		// VkImageBlit cannot express the fractional projection recenter required
		// by a jittered scene, nor place a capture tile that hangs off the
		// window. Fail closed instead of exposing an unstable frame;
		// abandon this scene so a later frame cannot retry stale command-arena
		// view state after the source frame has already been submitted.
		vkExec.temporalScenePendingComposite = false;
		vkExec.temporalSceneRoot = NULL;
		if ( backEnd.renderTexture == vkExec.temporalSceneRenderTexture ) {
			backEnd.renderTexture = NULL;
		}
		if ( backEnd.feedbackRenderTexture
				== vkExec.temporalSceneRenderTexture ) {
			backEnd.feedbackRenderTexture = NULL;
		}
		return false;
	}
	if ( ( sceneColor->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0 ) {
		return false;
	}

	VkFilter filter = VK_FILTER_NEAREST;
	if ( ( !vkCtx.offscreenFrames && !vkCtx.hdrOutput && !vkCtx.swapchainTransferDst )
			|| !VK_TemporalPresentation_BlitSupported( sceneColor->format, filter ) ) {
		return false;
	}
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( sceneColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

	VkImageBlit region;
	memset( &region, 0, sizeof( region ) );
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.srcSubresource.layerCount = 1;
	region.srcOffsets[1].x = vkExec.temporalSceneWidth;
	region.srcOffsets[0].y = !sceneColor->materialSampleFlipY ? vkExec.temporalSceneHeight : 0;
	region.srcOffsets[1].y = !sceneColor->materialSampleFlipY ? 0 : vkExec.temporalSceneHeight;
	region.srcOffsets[1].z = 1;
	region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.dstSubresource.layerCount = 1;
	region.dstOffsets[1].x = static_cast<int32_t>( VK_Exec_DefaultExtent().width );
	region.dstOffsets[1].y = static_cast<int32_t>( VK_Exec_DefaultExtent().height );
	region.dstOffsets[1].z = 1;
	vkCmdBlitImage( vkExec.cmd, sceneColor->image,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_Exec_DefaultColorImage(),
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, filter );

	VK_Exec_TransitionImage( sceneColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	const bool resumed = VK_Exec_BeginMainRendering( false );
	vkExec.temporalScenePendingComposite = false;
	vkExec.temporalSceneRoot = NULL;
	if ( backEnd.renderTexture == vkExec.temporalSceneRenderTexture ) {
		backEnd.renderTexture = NULL;
	}
	if ( backEnd.feedbackRenderTexture == vkExec.temporalSceneRenderTexture ) {
		backEnd.feedbackRenderTexture = NULL;
	}
	return resumed;
}

static bool VK_TemporalPresentation_BeginView( const viewDef_t *viewDef,
		vkSceneScaleState_t &scaleState ) {
	VK_TemporalPresentation_ClearScaleState( scaleState );
	VK_TemporalPresentation_ObserveHistoryAndCapture();
	const viewDef_t *rootView =
		VK_TemporalPresentation_RootForView( viewDef );
	if ( rootView == NULL ) {
		return false;
	}

	// feedbackRenderTexture is the explicit game-side opt-in: map its native
	// root view to the actual attachment extent, but do not take allocation or
	// final-post ownership away from the game render graph.
	if ( backEnd.renderTexture != NULL
			&& backEnd.renderTexture == backEnd.feedbackRenderTexture
			&& vkExec.activeRenderTexture == backEnd.renderTexture ) {
		const temporalPresentationFrameState_t &presentation =
			R_TemporalPresentation_GetFrameState();
		if ( presentation.frameNumber != backEnd.frameCount
				|| !VK_TemporalPresentation_RootCoversNativeOutput( rootView )
				|| presentation.nativeWidth != (int)VK_Exec_DefaultExtent().width
				|| presentation.nativeHeight != (int)VK_Exec_DefaultExtent().height
				|| presentation.sceneWidth != (int)vkExec.activeExtent.width
				|| presentation.sceneHeight != (int)vkExec.activeExtent.height ) {
			return false;
		}
		return VK_TemporalPresentation_BeginScale( scaleState, viewDef, rootView,
			(int)vkExec.activeExtent.width, (int)vkExec.activeExtent.height, false );
	}
	if ( backEnd.renderTexture != NULL || vkExec.activeRenderTexture != NULL ) {
		return false;
	}

	int targetWidth = 0;
	int targetHeight = 0;
	bool captureScene = false;
	int tileX = 0;
	int tileY = 0;
	int tileWidth = 0;
	int tileHeight = 0;
	// A larger-than-window capture always takes the scene target, sized to
	// the whole capture, whatever the presentation settings: see
	// VK_TiledCapture_Rect. Its views come back to the target's origin below.
	const bool tiledScene = VK_TiledCapture_Rect( tileX, tileY, tileWidth, tileHeight )
		&& VK_TiledCapture_ViewCovers( rootView, tileX, tileY, tileWidth, tileHeight )
		&& VK_TiledCapture_ViewCovers( viewDef, tileX, tileY, tileWidth, tileHeight );
	if ( tiledScene ) {
		if ( vkExec.temporalResolveVertModule == VK_NULL_HANDLE
				|| vkExec.temporalResolveFragModule == VK_NULL_HANDLE
				|| VK_TemporalPresentation_GetResolvePipeline() == VK_NULL_HANDLE ) {
			return false;
		}
		targetWidth = tileWidth;
		targetHeight = tileHeight;
	} else if ( !VK_TemporalPresentation_BackendSceneRequested( rootView, targetWidth, targetHeight ) ) {
		if ( !VK_TemporalPresentation_HDRCaptureInFrame( rootView )
				|| vkExec.temporalResolveVertModule == VK_NULL_HANDLE
				|| vkExec.temporalResolveFragModule == VK_NULL_HANDLE
				|| VK_TemporalPresentation_GetResolvePipeline() == VK_NULL_HANDLE ) { return false; }
		captureScene = true;
		targetWidth = (int)VK_Exec_DefaultExtent().width;
		targetHeight = (int)VK_Exec_DefaultExtent().height;
	}
	if ( !VK_TemporalPresentation_EnsureSceneTarget(
				targetWidth, targetHeight ) ) {
		return false;
	}
	if ( vkExec.temporalScenePendingComposite
			&& ( vkExec.temporalSceneFrame != backEnd.frameCount
				|| vkExec.temporalSceneRoot != rootView )
			&& !VK_TemporalPresentation_CompositePendingScene() ) {
		return false;
	}
	if ( !VK_Exec_SetRenderTarget( vkExec.temporalSceneRenderTexture ) ) {
		return false;
	}
	if ( vkExec.temporalSceneFrame != backEnd.frameCount
			|| vkExec.temporalSceneRoot != rootView ) {
		VK_Exec_ClearRenderTarget( true, true, 1.0f, vkExec.clearColor );
		vkExec.temporalSceneFrame = backEnd.frameCount;
		vkExec.temporalSceneRoot = rootView;
	}
	vkExec.temporalScenePendingComposite = true;
	vkExec.temporalSceneTiled = tiledScene;
	// The attachment stays window-sized so the spatial presenter copies it
	// one-to-one. Only the capture's original rectangle is rendered/read back.
	const int viewWidth = captureScene ? viewDef->viewport.x2 - viewDef->viewport.x1 + 1 : targetWidth;
	const int viewHeight = captureScene ? viewDef->viewport.y2 - viewDef->viewport.y1 + 1 : targetHeight;
	if ( !VK_TemporalPresentation_BeginScale( scaleState, viewDef, rootView,
			viewWidth, viewHeight, true ) ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		vkExec.temporalScenePendingComposite = false;
		vkExec.temporalSceneTiled = false;
		vkExec.temporalSceneRoot = NULL;
		return false;
	}
	if ( tiledScene ) {
		// Same size, so BeginScale kept the viewport; it restores it at EndView.
		viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
		mutableView->viewport.x1 -= tileX;
		mutableView->viewport.x2 -= tileX;
		mutableView->viewport.y1 -= tileY;
		mutableView->viewport.y2 -= tileY;
	}
	return true;
}

static void VK_TemporalPresentation_EndView( const viewDef_t *viewDef,
		vkSceneScaleState_t &scaleState, bool depthComplete ) {
	VK_TemporalPresentation_RestoreDirectProjection( scaleState, viewDef );
	VK_WindowView_End( scaleState );
	if ( !scaleState.active ) {
		return;
	}
	const bool backendOwned = scaleState.backendOwned;
	const bool rootView = viewDef == scaleState.rootView;
	VK_TemporalPresentation_RestoreScale( scaleState, viewDef );
	if ( !backendOwned ) {
		if ( rootView && backEnd.renderTexture != NULL ) {
			VK_TemporalPresentation_StampDepth(
				backEnd.renderTexture, depthComplete );
		}
		return;
	}
	if ( rootView ) {
		// Stamp the completed draw target. Composite propagates this proof only
		// after a successful multisample depth resolve to the sampled target.
		VK_TemporalPresentation_StampDepth(
			vkExec.temporalSceneRenderTexture, depthComplete );
		(void)VK_TemporalPresentation_CompositePendingScene();
	} else {
		(void)VK_Exec_SetRenderTarget( NULL );
	}
}

static bool VK_Exec_PrepareCopyDestination( idImage *image, int width, int height,
		vkImageEntry_t *&entry ) {
	entry = NULL;
	if ( image == NULL || width <= 0 || height <= 0 ) {
		return false;
	}
	if ( image->NeedsColorCopyRespecification( width, height ) ) {
		image->RespecifyColorCopyTarget( width, height );
	} else if ( image->GetUploadWidth() != width || image->GetUploadHeight() != height ) {
		image->Resize( width, height );
	}
	entry = VK_Image_GetEntry( image->GetDeviceHandle() );
	return entry != NULL && ( entry->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0;
}

static VkResolveModeFlagBits VK_Exec_DepthResolveMode( void );
static bool VK_Exec_ResolveDepthImage( vkImageEntry_t *sourceDepth,
		vkImageEntry_t *destinationDepth, uint32_t width, uint32_t height,
		bool sourceStaysAttachment = false );

/*
====================
Feedback-capture refusals

Every way VK_Exec_CopyRender and the _currentRender/_currentDepth captures can
decline used to return a bare false, so the one warning that follows said a
capture failed and nothing about why, or whether it keeps failing: one refusal
costs a frame's heat haze, a permanent one hides every post-process surface for
the session. The copy records its reason (the explicit CopyRender command and
the probe captures call it too, so this alone is not a failure), and a capture
that fails promotes it and counts. From openQ4-ios.
====================
*/
typedef enum {
	VKFB_NONE,
	VKFB_NO_FRAME,
	VKFB_NULL_IMAGE,
	VKFB_TARGET_TYPE,
	VKFB_TARGET_FORMAT,
	VKFB_NO_VIEW,
	VKFB_RECT_EMPTY,
	VKFB_COLOR_ALIAS,
	VKFB_DEPTH_ALIAS,
	VKFB_SOURCE_UNUSABLE,
	VKFB_SWAPCHAIN_NO_TRANSFER_SRC,
	VKFB_DEST_ALIAS,
	VKFB_DEST_PREPARE,
	VKFB_DEPTH_TARGET,
	VKFB_DEST_UNUSABLE,
	VKFB_RESOLVE_SCRATCH,
	VKFB_DEPTH_RESOLVE,
	VKFB_ROW_ALLOC,
	VKFB_REASON_COUNT
} vkFeedbackReason_t;

static const char *const vkFeedbackReasonNames[ VKFB_REASON_COUNT ] = {
	"none", "no frame", "no destination image", "unsupported target type",
	"target format mismatch", "no view", "empty rectangle", "color attachment alias",
	"depth attachment alias", "source not copyable", "swapchain not a transfer source",
	"destination is the source", "destination not prepared", "depth copy target",
	"destination not usable", "no resolve scratch", "depth resolve failed",
	"row copy allocation"
};

static struct {
	int		attempts;
	int		failures;
	int		copyReason;
	int		lastReason;
} vkFeedback;

static bool VK_Feedback_CopyFailed( vkFeedbackReason_t reason ) {
	vkFeedback.copyReason = (int)reason;
	return false;
}

static bool VK_Feedback_CaptureFailed( vkFeedbackReason_t reason ) {
	vkFeedback.failures++;
	vkFeedback.lastReason = (int)reason;
	return false;
}

static const char *VK_Feedback_LastReason( void ) {
	const int reason = vkFeedback.lastReason;
	return reason > (int)VKFB_NONE && reason < (int)VKFB_REASON_COUNT ? vkFeedbackReasonNames[ reason ] : "none";
}

bool VK_Exec_CopyRender( idImage *image, int x, int y, int width, int height,
		int cubeFace, bool copyDepth, bool resumeScope ) {
	vkFeedback.copyReason = (int)VKFB_NONE;
	if ( !VK_GuiExecutor_BeginFrame() ) {
		return VK_Feedback_CopyFailed( VKFB_NO_FRAME );
	}
	if ( image == NULL || width <= 0 || height <= 0 ) {
		return VK_Feedback_CopyFailed( VKFB_NULL_IMAGE );
	}
	const idImageOpts &imageOpts = image->GetOpts();
	const bool targetIsCube = imageOpts.textureType == TT_CUBIC;
	if ( ( imageOpts.textureType != TT_2D && !targetIsCube )
			|| ( targetIsCube && ( cubeFace < 0 || cubeFace >= 6 ) )
			|| ( !targetIsCube && cubeFace != 0 ) ) {
		return VK_Feedback_CopyFailed( VKFB_TARGET_TYPE );
	}
	const bool targetIsDepth = imageOpts.format == FMT_DEPTH
		|| imageOpts.format == FMT_DEPTH_STENCIL;
	if ( copyDepth != targetIsDepth ) {
		return VK_Feedback_CopyFailed( VKFB_TARGET_FORMAT );
	}

	VkImage sourceImage = VK_NULL_HANDLE;
	VkFormat sourceFormat = VK_FORMAT_UNDEFINED;
	VkImageAspectFlags copyAspect = copyDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	vkImageEntry_t *sourceEntry = NULL;
	if ( copyDepth ) {
		sourceEntry = vkExec.activeRenderTexture != NULL ? vkExec.activeDepthEntry : NULL;
		if ( vkExec.activeRenderTexture != NULL && sourceEntry == NULL ) {
			return VK_Feedback_CopyFailed( VKFB_SOURCE_UNUSABLE );
		}
		sourceImage = sourceEntry != NULL ? sourceEntry->image : VK_Exec_DefaultDepthImage();
		sourceFormat = sourceEntry != NULL ? sourceEntry->format : vkCtx.depthFormat;
	} else {
		sourceEntry = vkExec.activeRenderTexture != NULL ? vkExec.activeColorEntries[ 0 ] : NULL;
		if ( vkExec.activeRenderTexture != NULL && sourceEntry == NULL ) {
			return VK_Feedback_CopyFailed( VKFB_SOURCE_UNUSABLE );
		}
		sourceImage = sourceEntry != NULL ? sourceEntry->image : VK_Exec_DefaultColorImage();
		sourceFormat = sourceEntry != NULL ? sourceEntry->format : VK_Exec_DefaultColorFormat();
	}
	const uint32_t sourceLayer = sourceEntry != NULL && sourceEntry->isCube
			? (uint32_t)vkExec.activeCubeFace : 0;
	// Both multisampled sources are resolved below: colour with
	// vkCmdResolveImage, depth with a render-pass resolve
	// (VK_Exec_ResolveDepthImage), which only fails on a device offering no
	// depth resolve mode. The game's forward target is multisampled whenever
	// r_multiSamples is on, and SSAO, motion blur and the cel ink all read
	// depth from it, as OpenGL's resolving glBlitFramebuffer lets them.
	const bool resolveDepthSource = copyDepth && sourceEntry != NULL
		&& sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT;
	// The default depth image (the window's, or a VR target's of the same
	// format) is a copy source only where its format offers TRANSFER_SRC.
	if ( sourceImage == VK_NULL_HANDLE
			|| ( sourceEntry == NULL && !copyDepth && !VK_Exec_DefaultTransferSrc() )
			|| ( sourceEntry == NULL && copyDepth && !vkCtx.depthTransferSrc )
			|| ( sourceEntry != NULL && ( sourceEntry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0 )
			|| ( resolveDepthSource && VK_Exec_DepthResolveMode() == VK_RESOLVE_MODE_NONE ) ) {
		return VK_Feedback_CopyFailed( VKFB_SOURCE_UNUSABLE );
	}

	const int sourceWidth = VK_Exec_ActiveFramebufferWidth();
	const int sourceHeight = VK_Exec_ActiveFramebufferHeight();
	const bool lowerSource = sourceEntry != NULL
		&& !sourceEntry->materialSampleFlipY;
	if ( x < 0 ) {
		width += x;
		x = 0;
	}
	if ( y < 0 ) {
		height += y;
		y = 0;
	}
	if ( x + width > sourceWidth ) {
		width = sourceWidth - x;
	}
	if ( y + height > sourceHeight ) {
		height = sourceHeight - y;
	}
	if ( width <= 0 || height <= 0 ) {
		return VK_Feedback_CopyFailed( VKFB_RECT_EMPTY );
	}

	// Validate aliasing before a resize/re-back can retire the destination.
	vkImageEntry_t *destination = VK_Image_GetEntry( image->GetDeviceHandle() );
	if ( destination != NULL && destination->image == sourceImage ) {
		return VK_Feedback_CopyFailed( VKFB_DEST_ALIAS );
	}
	if ( copyDepth ) {
		if ( !VK_Image_MakeDepthCopyTarget( image, width, height, sourceFormat ) ) {
			return VK_Feedback_CopyFailed( VKFB_DEPTH_TARGET );
		}
		destination = VK_Image_GetEntry( image->GetDeviceHandle() );
	} else if ( !VK_Exec_PrepareCopyDestination( image, width, height, destination ) ) {
		return VK_Feedback_CopyFailed( VKFB_DEST_PREPARE );
	}
	if ( destination == NULL || destination->image == sourceImage
			|| destination->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( destination->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) == 0
			|| ( copyDepth && destination->format != sourceFormat )
			|| destination->isCube != targetIsCube
			|| destination->numLayers != ( targetIsCube ? 6 : 1 ) ) {
		return VK_Feedback_CopyFailed( VKFB_DEST_UNUSABLE );
	}

	const bool directDepthResolve = copyDepth && resolveDepthSource && lowerSource
		&& !targetIsCube && x == 0 && y == 0 && width == sourceWidth && height == sourceHeight
		&& destination->width == width && destination->height == height
		&& ( destination->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT ) != 0
		&& destination->attachmentView != VK_NULL_HANDLE
		&& !r_vkCopyResolveScratchReference.GetBool();

	// Intel hardware vkCmdResolveImage rounds exact RGBA8 halfway ties upward
	// (e.g. 2/4 of 255 = 128 vs OpenGL/NVIDIA 127), which shifts bilinear
	// samples and flips SMAA thresholds on nested views. Resolve RGBA8 MSAA
	// captures through color_resolve.frag on Intel so both partial-rect MCS
	// corruption and halfway-tie divergence are eliminated together.
	VkDescriptorSet explicitCopyResolveDescriptor = VK_NULL_HANDLE;
	if ( !copyDepth && sourceEntry != NULL
			&& sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT
			&& sourceFormat == VK_FORMAT_R8G8B8A8_UNORM
			&& sourceEntry->numLayers == 1
			&& ( sourceEntry->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) != 0
			&& vkExec.activeRenderTexture != NULL
			&& vkExec.activeRenderTexture->GetColorImage( 0 ) != NULL
			&& vkCtx.deviceProperties.vendorID == 0x8086u
			&& VK_Exec_PrepareColorResolve() ) {
		explicitCopyResolveDescriptor = VK_Exec_ImageDescriptor(
				vkExec.activeRenderTexture->GetColorImage( 0 )->GetDeviceHandle(), true );
	}

	VK_Exec_EndMainRendering();
	vkGpuPhaseScope colorTiming( vkExec.cmd, VK_GPU_PHASE_FEEDBACK_COLOR, !copyDepth );
	if ( resolveDepthSource || explicitCopyResolveDescriptor != VK_NULL_HANDLE ) {
		// Depth resolve reads the attachment as depth; shader color resolve
		// transitions sourceEntry straight to SHADER_READ_ONLY_OPTIMAL.
	} else if ( sourceEntry != NULL ) {
		VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	} else if ( !copyDepth ) {
		if ( !VK_Exec_DefaultTransferSrc() ) {
			VK_Exec_BeginMainRendering( false );
			return VK_Feedback_CopyFailed( VKFB_SWAPCHAIN_NO_TRANSFER_SRC );
		}
		VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	} else {
		VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	}
	if ( !directDepthResolve ) {
		VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	}

	// With r_multiSamples on, the scene target is multisampled and
	// vkCmdBlitImage refuses it outright, so the capture failed here and
	// VK_GuiExecutor_Draw3DView then skipped every _currentRender-consuming
	// surface. Matching-format captures in GL row order can resolve directly.
	// Otherwise resolve into single-sample scratch of the source's own format
	// before the converting/flipping blit (a resolve can do neither).
	if ( sourceEntry != NULL && sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT ) {
		// FPS-05: every copy out of a multisampled target is a resolve.
		extern void R_CountMSAAResolve( bool depth );
		R_CountMSAAResolve( copyDepth );
	}
	VkImage blitSource = sourceImage;
	uint32_t blitSourceLayer = sourceLayer;
	const bool partialResolveRect = x != 0 || y != 0 || width != sourceWidth || height != sourceHeight;
	// Intel Gen12/Iris Xe Vulkan drivers (observed on 101.5590) can corrupt the
	// multisampled source attachment's MCS state after a partial-rect
	// vkCmdResolveImage when rendering resumes into the source (e.g. a 256x256
	// remoteRenderMap copied out of a 640x400 4x MSAA scene target under
	// r_screenFraction 50). Route partial-rect resolves on Intel through the
	// full-extent scratch resolve + blit path so the MSAA source stays intact.
	const bool avoidPartialDirectResolve = partialResolveRect && vkCtx.deviceProperties.vendorID == 0x8086u;
	const bool directColorResolve = !copyDepth && sourceEntry != NULL
		&& sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT && lowerSource
		&& sourceFormat == destination->format && !avoidPartialDirectResolve
		&& explicitCopyResolveDescriptor == VK_NULL_HANDLE
		&& !r_vkCopyResolveScratchReference.GetBool();
	if ( directColorResolve ) {
		// Matching-format captures already in GL row order need only the MSAA
		// resolve. Resolve the requested rectangle straight into its destination
		// instead of resolving the whole source and copying those texels again.
		VkImageResolve region = {};
		region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.srcSubresource.baseArrayLayer = sourceLayer;
		region.srcSubresource.layerCount = 1;
		region.srcOffset.x = x;
		region.srcOffset.y = y;
		region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.dstSubresource.baseArrayLayer = targetIsCube ? (uint32_t)cubeFace : 0;
		region.dstSubresource.layerCount = 1;
		region.extent.width = (uint32_t)width;
		region.extent.height = (uint32_t)height;
		region.extent.depth = 1;
		vkCmdResolveImage( vkExec.cmd, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );
	} else if ( !copyDepth && sourceEntry != NULL
			&& sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT ) {
		vkImageEntry_t *scratch = VK_Image_AcquireResolveScratch( sourceWidth,
				sourceHeight, sourceFormat );
		if ( scratch == NULL ) {
			VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
			VK_Exec_BeginMainRendering( false );
			return VK_Feedback_CopyFailed( VKFB_RESOLVE_SCRATCH );
		}
		if ( explicitCopyResolveDescriptor != VK_NULL_HANDLE
				&& scratch->attachmentView != VK_NULL_HANDLE ) {
			VK_Exec_ResolveColorImage( sourceEntry, scratch, scratch->attachmentView,
					explicitCopyResolveDescriptor, (uint32_t)sourceWidth, (uint32_t)sourceHeight );
			VK_Exec_InvalidateStateCache();
		} else {
			if ( explicitCopyResolveDescriptor != VK_NULL_HANDLE ) {
				VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
			}
			VK_Exec_TransitionImage( scratch, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

			VkImageResolve resolveRegion;
			memset( &resolveRegion, 0, sizeof( resolveRegion ) );
			resolveRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			resolveRegion.srcSubresource.baseArrayLayer = sourceLayer;
			resolveRegion.srcSubresource.layerCount = 1;
			resolveRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			resolveRegion.dstSubresource.layerCount = 1;
			resolveRegion.extent.width = (uint32_t)sourceWidth;
			resolveRegion.extent.height = (uint32_t)sourceHeight;
			resolveRegion.extent.depth = 1;
			vkCmdResolveImage( vkExec.cmd, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					scratch->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &resolveRegion );
		}

		scratch->everUploaded = true;
		VK_Exec_TransitionImage( scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		blitSource = scratch->image;
		blitSourceLayer = 0;
	}

	if ( copyDepth ) {
		if ( directDepthResolve ) {
			// Full-extent multisampled depth captures already in GL row order can
			// resolve straight into the destination depth image, skipping both the
			// depth-resolve scratch target and the follow-up NEAREST blit.
			vkGpuPhaseScope resolveTiming( vkExec.cmd, VK_GPU_PHASE_FEEDBACK_DEPTH_RESOLVE );
			if ( !VK_Exec_ResolveDepthImage( sourceEntry, destination,
					(uint32_t)sourceWidth, (uint32_t)sourceHeight,
					!r_vkDepthCaptureLayoutReference.GetBool() ) ) {
				VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
				VK_Exec_BeginMainRendering( false );
				return VK_Feedback_CopyFailed( VKFB_DEPTH_RESOLVE );
			}
			resolveTiming.End();
			destination->everUploaded = true;
			destination->materialSampleFlipY = false;
			VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
			VK_Exec_BeginMainRendering( false );
			return true;
		}
		VkImage depthSource = sourceImage;
		uint32_t depthSourceLayer = sourceLayer;
		vkGpuPhaseScope resolveTiming( vkExec.cmd, VK_GPU_PHASE_FEEDBACK_DEPTH_RESOLVE, resolveDepthSource );
		if ( resolveDepthSource ) {
			vkImageEntry_t *scratch = VK_Image_AcquireDepthResolveScratch( sourceWidth,
					sourceHeight, sourceFormat );
			// The capture resumes rendering into the source at once, so the
			// source never takes the sampled layout.
			if ( scratch == NULL || !VK_Exec_ResolveDepthImage( sourceEntry, scratch,
					(uint32_t)sourceWidth, (uint32_t)sourceHeight,
					!r_vkDepthCaptureLayoutReference.GetBool() ) ) {
				VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
				VK_Exec_BeginMainRendering( false );
				return VK_Feedback_CopyFailed( VKFB_DEPTH_RESOLVE );
			}
			VK_Exec_TransitionImage( scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
			depthSource = scratch->image;
			depthSourceLayer = 0;
		}
		resolveTiming.End();
		vkGpuPhaseScope copyTiming( vkExec.cmd, VK_GPU_PHASE_FEEDBACK_DEPTH_COPY );
		if ( VK_Exec_DepthBlitSupported( sourceFormat ) ) {
			// One flipped NEAREST blit reproduces the per-row copy's GL
			// bottom-left orientation texel-exactly (identical format + NEAREST),
			// without allocating a per-row region array. Same offset convention
			// as the colour blit path below.
			VkImageBlit depthBlit;
			memset( &depthBlit, 0, sizeof( depthBlit ) );
			depthBlit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
			depthBlit.srcSubresource.baseArrayLayer = depthSourceLayer;
			depthBlit.srcSubresource.layerCount = 1;
			depthBlit.srcOffsets[ 0 ].x = x;
			depthBlit.srcOffsets[ 0 ].y = lowerSource ? y : sourceHeight - y;
			depthBlit.srcOffsets[ 1 ].x = x + width;
			depthBlit.srcOffsets[ 1 ].y = lowerSource ? y + height : sourceHeight - y - height;
			depthBlit.srcOffsets[ 1 ].z = 1;
			depthBlit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
			depthBlit.dstSubresource.baseArrayLayer = targetIsCube ? (uint32_t)cubeFace : 0;
			depthBlit.dstSubresource.layerCount = 1;
			depthBlit.dstOffsets[ 1 ].x = width;
			depthBlit.dstOffsets[ 1 ].y = height;
			depthBlit.dstOffsets[ 1 ].z = 1;
			vkCmdBlitImage( vkExec.cmd, depthSource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &depthBlit, VK_FILTER_NEAREST );
		} else if ( lowerSource ) {
			// Orientation already matches bottom-left GL capture: one copy covers the whole rect.
			VkImageCopy region;
			memset( &region, 0, sizeof( region ) );
			region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
			region.srcSubresource.baseArrayLayer = depthSourceLayer;
			region.srcSubresource.layerCount = 1;
			region.srcOffset.x = x;
			region.srcOffset.y = y;
			region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
			region.dstSubresource.baseArrayLayer = targetIsCube ? (uint32_t)cubeFace : 0;
			region.dstSubresource.layerCount = 1;
			region.extent.width = (uint32_t)width;
			region.extent.height = (uint32_t)height;
			region.extent.depth = 1;
			vkCmdCopyImage( vkExec.cmd, depthSource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &region );
		} else {
			// Depth blit unsupported on this device: emit one exact-format copy
			// per row to preserve the GL bottom-left capture orientation.
			VkImageCopy *rows = (VkImageCopy *)Mem_Alloc( height * sizeof( VkImageCopy ) );
			if ( rows == NULL ) {
				VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				if ( sourceEntry != NULL ) {
					VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
				} else {
					VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
							VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
				}
				VK_Exec_BeginMainRendering( false );
				return VK_Feedback_CopyFailed( VKFB_ROW_ALLOC );
			}
			memset( rows, 0, height * sizeof( VkImageCopy ) );
			for ( int row = 0; row < height; row++ ) {
				rows[ row ].srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
				rows[ row ].srcSubresource.baseArrayLayer = depthSourceLayer;
				rows[ row ].srcSubresource.layerCount = 1;
				rows[ row ].srcOffset.x = x;
				rows[ row ].srcOffset.y = lowerSource ? y + row : sourceHeight - 1 - ( y + row );
				rows[ row ].dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
				rows[ row ].dstSubresource.baseArrayLayer = targetIsCube
					? (uint32_t)cubeFace : 0;
				rows[ row ].dstSubresource.layerCount = 1;
				rows[ row ].dstOffset.y = row;
				rows[ row ].extent.width = (uint32_t)width;
				rows[ row ].extent.height = 1;
				rows[ row ].extent.depth = 1;
			}
			vkCmdCopyImage( vkExec.cmd, depthSource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					(uint32_t)height, rows );
			Mem_Free( rows );
		}

		destination->everUploaded = true;
		destination->materialSampleFlipY = false;
		VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		copyTiming.End();
		if ( sourceEntry != NULL ) {
			VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
		} else {
			VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
		}
		if ( resumeScope ) {
			VK_Exec_BeginMainRendering( false );
		}
		return true;
	}

	if ( !directColorResolve ) {
		VkImageBlit region;
		memset( &region, 0, sizeof( region ) );
		region.srcSubresource.aspectMask = copyAspect;
		region.srcSubresource.baseArrayLayer = blitSourceLayer;
		region.srcSubresource.layerCount = 1;
		region.srcOffsets[ 0 ].x = x;
		region.srcOffsets[ 0 ].y = lowerSource ? y : sourceHeight - y;
		region.srcOffsets[ 1 ].x = x + width;
		region.srcOffsets[ 1 ].y = lowerSource ? y + height : sourceHeight - y - height;
		region.srcOffsets[ 1 ].z = 1;
		region.dstSubresource.aspectMask = copyAspect;
		region.dstSubresource.baseArrayLayer = targetIsCube ? (uint32_t)cubeFace : 0;
		region.dstSubresource.layerCount = 1;
		region.dstOffsets[ 1 ].x = width;
		region.dstOffsets[ 1 ].y = height;
		region.dstOffsets[ 1 ].z = 1;
		vkCmdBlitImage( vkExec.cmd, blitSource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST );
	}

	destination->everUploaded = true;
	destination->materialSampleFlipY = false; // CopyRender exports GL row order.
	VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	if ( sourceEntry != NULL ) {
		VK_Exec_TransitionImage( sourceEntry, copyDepth
				? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
				: VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	} else if ( !copyDepth ) {
		VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	} else {
		VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
	}
	if ( resumeScope ) {
		VK_Exec_BeginMainRendering( false );
	}
	return true;
}

static bool VK_Exec_AutomaticCaptureAllowed( void ) {
	return backEnd.renderTexture == NULL
			|| ( backEnd.feedbackRenderTexture != NULL
				&& backEnd.renderTexture == backEnd.feedbackRenderTexture );
}

static bool VK_Exec_ImageIsCurrentRender( const idImage *image ) {
	if ( image == NULL || globalImages == NULL ) {
		return false;
	}
	if ( image == globalImages->currentRenderImage
			|| image == globalImages->originalCurrentRenderImage ) {
		return true;
	}
	// asked for every image of every stage drawn: every name it can match
	// starts with the underscore of an engine-made image
	const char *name = image->GetName();
	return name != NULL && name[0] == '_' && idStr::Icmpn( name, "_currentRender", 14 ) == 0;
}

static bool VK_Exec_ImageIsCurrentDepth( const idImage *image ) {
	if ( image == NULL || globalImages == NULL ) {
		return false;
	}
	if ( image == globalImages->currentDepthImage ) {
		return true;
	}
	const char *name = image->GetName();
	return name != NULL && name[0] == '_' && idStr::Icmpn( name, "_currentDepth", 13 ) == 0;
}

static bool VK_Exec_StageUsesCurrentRender( const shaderStage_t *stage ) {
	if ( stage == NULL ) {
		return false;
	}
	if ( VK_Exec_ImageIsCurrentRender( stage->texture.image ) ) {
		return true;
	}
	const newShaderStage_t *newStage = stage->newStage;
	if ( newStage == NULL ) {
		return false;
	}
	for ( int i = 0; i < newStage->numFragmentProgramImages; i++ ) {
		if ( VK_Exec_ImageIsCurrentRender( newStage->fragmentProgramImages[ i ] ) ) {
			return true;
		}
	}
	for ( int i = 0; i < newStage->numShaderTextures; i++ ) {
		if ( VK_Exec_ImageIsCurrentRender( newStage->shaderTextureImages[ i ] ) ) {
			return true;
		}
	}
	return false;
}

static bool VK_Exec_StageUsesCurrentDepth( const shaderStage_t *stage ) {
	if ( stage == NULL ) {
		return false;
	}
	if ( VK_Exec_ImageIsCurrentDepth( stage->texture.image ) ) {
		return true;
	}
	const newShaderStage_t *newStage = stage->newStage;
	if ( newStage == NULL ) {
		return false;
	}
	for ( int i = 0; i < newStage->numFragmentProgramImages; i++ ) {
		if ( VK_Exec_ImageIsCurrentDepth( newStage->fragmentProgramImages[ i ] ) ) {
			return true;
		}
	}
	for ( int i = 0; i < newStage->numShaderTextures; i++ ) {
		if ( VK_Exec_ImageIsCurrentDepth( newStage->shaderTextureImages[ i ] ) ) {
			return true;
		}
	}
	return false;
}

static bool VK_Exec_MaterialUsesCurrentDepth( const idMaterial *material ) {
	if ( material == NULL ) {
		return false;
	}
	for ( int i = 0; i < material->GetNumStages(); i++ ) {
		if ( VK_Exec_StageUsesCurrentDepth( material->GetStage( i ) ) ) {
			return true;
		}
	}
	return false;
}

static bool VK_Exec_IsHeatHazeFamily( vkMaterialProgramFamily_t family ) {
	return family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE
			|| family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK
			|| family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_GRAY_WITH_MASK
			|| family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK_AND_VERTEX;
}

// The native heat-haze shaders test their refracted _currentRender read
// against the scene depth, so the haze does not refract the first-person
// weapon or anything else in front of it (ARBHeatHazeDepthReject.h has the
// OpenGL side). The depth is optional: without it the haze draws as retail.
static bool VK_Exec_StageWantsHeatHazeSceneDepth( const shaderStage_t *stage ) {
	if ( !R_HeatHazeDepthRejectEnabled() || stage == NULL || stage->newStage == NULL
			|| stage->newStage->glslProgram || stage->newStage->customLighting ) {
		return false;
	}
	vkMaterialProgramFamily_t family = R_GetARBProgramFamily( GL_FRAGMENT_PROGRAM_ARB,
			stage->newStage->fragmentProgram );
	if ( family == VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN ) {
		family = R_GetARBProgramFamily( GL_VERTEX_PROGRAM_ARB, stage->newStage->vertexProgram );
	}
	return VK_Exec_IsHeatHazeFamily( family );
}

static bool VK_Exec_CaptureCurrentRender( const viewDef_t *viewDef ) {
	vkFeedback.attempts++;
	if ( globalImages == NULL || globalImages->currentRenderImage == NULL
			|| viewDef == NULL ) {
		return VK_Feedback_CaptureFailed( VKFB_NO_VIEW );
	}
	const int width = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int height = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( width <= 0 || height <= 0 ) {
		return VK_Feedback_CaptureFailed( VKFB_RECT_EMPTY );
	}
	idImage *sceneImage = globalImages->currentRenderImage;
	if ( backEnd.renderTexture != NULL && backEnd.renderTexture->GetNumColorImages() > 0
			&& backEnd.renderTexture->GetColorImage( 0 ) == sceneImage ) {
		static bool warnedColorAlias = false;
		if ( !warnedColorAlias ) {
			warnedColorAlias = true;
			common->Warning( "Vulkan: refusing _currentRender feedback from the active color attachment" );
		}
		return VK_Feedback_CaptureFailed( VKFB_COLOR_ALIAS );
	}
	if ( !VK_Exec_CopyRender( sceneImage, viewDef->viewport.x1, viewDef->viewport.y1,
			width, height, 0, false ) ) {
		return VK_Feedback_CaptureFailed( (vkFeedbackReason_t)vkFeedback.copyReason );
	}
	backEnd.currentRenderCopied = true;
	return true;
}

static bool VK_Exec_CaptureCurrentDepth( const viewDef_t *viewDef ) {
	vkFeedback.attempts++;
	if ( globalImages == NULL || globalImages->currentDepthImage == NULL
			|| viewDef == NULL ) {
		return VK_Feedback_CaptureFailed( VKFB_NO_VIEW );
	}
	const int width = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int height = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( width <= 0 || height <= 0 ) {
		return VK_Feedback_CaptureFailed( VKFB_RECT_EMPTY );
	}
	idImage *depthImage = globalImages->currentDepthImage;
	if ( backEnd.renderTexture != NULL
			&& backEnd.renderTexture->GetDepthImage() == depthImage ) {
		static bool warnedDepthAlias = false;
		if ( !warnedDepthAlias ) {
			warnedDepthAlias = true;
			common->Warning( "Vulkan: refusing _currentDepth feedback from the active depth attachment" );
		}
		return VK_Feedback_CaptureFailed( VKFB_DEPTH_ALIAS );
	}
	if ( !VK_Exec_CopyRender( depthImage, viewDef->viewport.x1, viewDef->viewport.y1,
			width, height, 0, true ) ) {
		return VK_Feedback_CaptureFailed( (vkFeedbackReason_t)vkFeedback.copyReason );
	}
	backEnd.currentDepthCopied = true;
	vkExec.currentDepthClean = true;
	vkExec.currentDepthFrame = backEnd.frameCount;
	vkExec.currentDepthView = viewDef;
	vkExec.currentDepthTarget = vkExec.activeRenderTexture;
	vkExec.currentDepthCubeFace = vkExec.activeCubeFace;
	vkExec.currentDepthWidth = width;
	vkExec.currentDepthHeight = height;
	vkExec.currentDepthStorageGen = depthImage->GetStorageGeneration();
	return true;
}

static VkResolveModeFlagBits VK_Exec_DepthResolveMode( void ) {
	static VkPhysicalDevice cachedPhysDev = VK_NULL_HANDLE;
	static VkResolveModeFlagBits cachedMode = VK_RESOLVE_MODE_NONE;
	if ( cachedPhysDev == vkCtx.physicalDevice ) {
		return cachedMode;
	}
	VkPhysicalDeviceDepthStencilResolveProperties resolveProperties;
	memset( &resolveProperties, 0, sizeof( resolveProperties ) );
	resolveProperties.sType =
			VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES;

	VkPhysicalDeviceProperties2 properties;
	memset( &properties, 0, sizeof( properties ) );
	properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
	properties.pNext = &resolveProperties;
	vkGetPhysicalDeviceProperties2( vkCtx.physicalDevice, &properties );

	// SAMPLE_ZERO most closely matches the implementation-selected sample
	// produced by the legacy framebuffer depth blit. Prefer MIN next so
	// silhouettes retain the nearest covered surface for depth-aware effects.
	const VkResolveModeFlags modes = resolveProperties.supportedDepthResolveModes;
	cachedPhysDev = vkCtx.physicalDevice;
	if ( ( modes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT ) != 0 ) {
		cachedMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
	} else if ( ( modes & VK_RESOLVE_MODE_MIN_BIT ) != 0 ) {
		cachedMode = VK_RESOLVE_MODE_MIN_BIT;
	} else if ( ( modes & VK_RESOLVE_MODE_MAX_BIT ) != 0 ) {
		cachedMode = VK_RESOLVE_MODE_MAX_BIT;
	} else if ( ( modes & VK_RESOLVE_MODE_AVERAGE_BIT ) != 0 ) {
		cachedMode = VK_RESOLVE_MODE_AVERAGE_BIT;
	} else {
		cachedMode = VK_RESOLVE_MODE_NONE;
	}
	return cachedMode;
}

static void VK_Exec_DepthResolveBarrier( vkImageEntry_t *sourceDepth,
		vkImageEntry_t *destinationDepth, bool beforeResolve,
		bool sourceStaysAttachment = false ) {
	VkImageMemoryBarrier2 barriers[ 2 ];
	VkSampleLocationsInfoEXT depthLocations[ 2 ];
	memset( barriers, 0, sizeof( barriers ) );

	for ( int i = 0; i < 2; i++ ) {
		vkImageEntry_t *entry = i == 0 ? sourceDepth : destinationDepth;
		VkImageMemoryBarrier2 &barrier = barriers[ i ];
		if ( VK_Device_SampleLocations( entry->samples, depthLocations[ i ] ) ) {
			barrier.pNext = &depthLocations[ i ];
		}
		barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barrier.image = entry->image;
		barrier.subresourceRange.aspectMask =
				VK_Exec_BarrierAspectMask( entry );
		barrier.subresourceRange.levelCount = (uint32_t)entry->numMips;
		barrier.subresourceRange.layerCount = (uint32_t)entry->numLayers;

		if ( beforeResolve ) {
			VK_Exec_LayoutAccess( entry->layout,
					barrier.srcStageMask, barrier.srcAccessMask );
			barrier.dstStageMask = i == 0
					? VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
					: VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			barrier.dstAccessMask = i == 0
					? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
							| VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
					: VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
							| VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			barrier.oldLayout = entry->layout;
			barrier.newLayout =
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		} else {
			barrier.srcStageMask = i == 0
					? VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
					: VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			barrier.srcAccessMask = i == 0
					? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
							| VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
					: VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
							| VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
					| VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			barrier.oldLayout =
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			if ( i == 0 && sourceStaysAttachment ) {
				// The source goes straight back to rendering. Leaving the
				// attachment layout and returning to it costs a pass over
				// every sample where the driver keeps multisampled depth
				// compressed: 0.48 ms per capture at 8x on the reference GPU.
				barrier.dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
						| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
				barrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
						| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			}
		}
	}

	VkDependencyInfo dependency;
	memset( &dependency, 0, sizeof( dependency ) );
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.imageMemoryBarrierCount = 2;
	dependency.pImageMemoryBarriers = barriers;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );

	destinationDepth->layout = beforeResolve
			? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
			: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	sourceDepth->layout = sourceStaysAttachment
			? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : destinationDepth->layout;
}

static bool VK_Exec_CanResolveDepthImage( const vkImageEntry_t *sourceDepth,
		const vkImageEntry_t *destinationDepth, uint32_t width, uint32_t height ) {
	if ( sourceDepth == NULL || destinationDepth == NULL
			|| sourceDepth->format != destinationDepth->format
			|| sourceDepth->image == destinationDepth->image
			|| sourceDepth->numLayers != destinationDepth->numLayers
			|| destinationDepth->samples != VK_SAMPLE_COUNT_1_BIT
			|| width == 0 || height == 0 ) {
		return false;
	}
	if ( sourceDepth->samples == VK_SAMPLE_COUNT_1_BIT ) {
		return ( sourceDepth->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) != 0
				&& ( destinationDepth->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0;
	}
	return sourceDepth->numLayers == 1 && VK_Exec_DepthResolveMode() != VK_RESOLVE_MODE_NONE
			&& sourceDepth->attachmentView != VK_NULL_HANDLE && destinationDepth->attachmentView != VK_NULL_HANDLE;
}

static bool VK_Exec_ResolveDepthImage( vkImageEntry_t *sourceDepth,
		vkImageEntry_t *destinationDepth, uint32_t width, uint32_t height,
		bool sourceStaysAttachment ) {
	if ( !VK_Exec_CanResolveDepthImage( sourceDepth, destinationDepth, width, height ) ) {
		return false;
	}

	if ( sourceDepth->samples == VK_SAMPLE_COUNT_1_BIT
			&& destinationDepth->samples == VK_SAMPLE_COUNT_1_BIT ) {
		if ( ( sourceDepth->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0
				|| ( destinationDepth->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) == 0 ) {
			return false;
		}
		VK_Exec_TransitionImage( sourceDepth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		VK_Exec_TransitionImage( destinationDepth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

		VkImageCopy region;
		memset( &region, 0, sizeof( region ) );
		region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		region.srcSubresource.layerCount = (uint32_t)sourceDepth->numLayers;
		region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		region.dstSubresource.layerCount = (uint32_t)destinationDepth->numLayers;
		region.extent.width = width;
		region.extent.height = height;
		region.extent.depth = 1;
		vkCmdCopyImage( vkExec.cmd,
				sourceDepth->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				destinationDepth->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				1, &region );
	} else if ( sourceDepth->samples != VK_SAMPLE_COUNT_1_BIT
			&& destinationDepth->samples == VK_SAMPLE_COUNT_1_BIT ) {
		const VkResolveModeFlagBits resolveMode = VK_Exec_DepthResolveMode();
		if ( resolveMode == VK_RESOLVE_MODE_NONE ) {
			return false;
		}

		// The fixed-function depth resolve is synchronized in the color-output
		// domain, even though both images use depth/stencil attachment layouts.
		// Resolve-specific barriers avoid treating its destination write as a
		// late-fragment depth-test write.
		VK_Exec_DepthResolveBarrier(
				sourceDepth, destinationDepth, true );

		VkRenderingAttachmentInfo depthAttachment;
		memset( &depthAttachment, 0, sizeof( depthAttachment ) );
		depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		depthAttachment.imageView = sourceDepth->attachmentView;
		depthAttachment.imageLayout =
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthAttachment.resolveMode = resolveMode;
		depthAttachment.resolveImageView = destinationDepth->attachmentView;
		depthAttachment.resolveImageLayout =
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

		VkRenderingInfo renderingInfo;
		memset( &renderingInfo, 0, sizeof( renderingInfo ) );
		renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
		renderingInfo.renderArea.extent.width = width;
		renderingInfo.renderArea.extent.height = height;
		renderingInfo.layerCount = 1;
		renderingInfo.pDepthAttachment = &depthAttachment;
		VK_Exec_BeginRenderingTracked( vkExec.cmd, &renderingInfo, "depth-resolve" );
		vkCmdEndRendering( vkExec.cmd );

		VK_Exec_DepthResolveBarrier(
				sourceDepth, destinationDepth, false, sourceStaysAttachment );
		sourceDepth->everUploaded = true;
		destinationDepth->everUploaded = true;
		destinationDepth->materialSampleFlipY = sourceDepth->materialSampleFlipY;
		return true;
	} else {
		return false;
	}

	sourceDepth->everUploaded = true;
	destinationDepth->everUploaded = true;
	destinationDepth->materialSampleFlipY = sourceDepth->materialSampleFlipY;
	VK_Exec_TransitionImage( sourceDepth,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionImage( destinationDepth,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	return true;
}

/*
====================
VK_Exec_QueueStencilReadback

The debug tools' stencil prints (RB_CountStencilBuffer for r_showLightCount 3
and r_showShadowCount 2-4, RB_ScanStencilBuffer). OpenGL reads the stencil
back on the spot with glReadPixels; a Vulkan frame cannot stall for that, so
the active target's stencil is copied into a host-visible buffer here (a
multisampled target resolves sample zero first, through the depth resolve
scratch) and VK_Exec_PrintStencilReadbacks prints it after the slot's fence
wait in VK_GuiExecutor_BeginFrame, a frame or two later.
====================
*/
static const int VK_STENCIL_READBACKS_PER_SLOT = 4;

typedef struct vkStencilReadback_s {
	VkBuffer		buffer;
	VmaAllocation	allocation;
	void *			mapped;
	VkDeviceSize	capacity;
	int				width;
	int				height;
	int				mode;		// vkStencilReadbackMode_t; 0 when nothing is pending
	// What was read, printed with the result a frame or two later so it is
	// never mistaken for the frame on screen when it prints.
	int				frameCount;	// backEnd.frameCount of the recorded frame
	int				viewID;
	bool			subview;
	bool			renderTarget;	// a render texture or cube face, not the frame's main target
} vkStencilReadback_t;

static vkStencilReadback_t vkStencilReadbacks[ VK_FRAMES_IN_FLIGHT ][ VK_STENCIL_READBACKS_PER_SLOT ];

// A failed submission never ran its copies: drop them instead of printing the
// stale contents of a buffer as this frame's result.
static void VK_Exec_DiscardStencilReadbacks( int slot ) {
	if ( slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return;
	}
	for ( int i = 0; i < VK_STENCIL_READBACKS_PER_SLOT; i++ ) {
		vkStencilReadbacks[ slot ][ i ].mode = 0;
	}
}

static void VK_Exec_ReleaseStencilReadbacks( void ) {
	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; slot++ ) {
		for ( int i = 0; i < VK_STENCIL_READBACKS_PER_SLOT; i++ ) {
			vkStencilReadback_t &readback = vkStencilReadbacks[ slot ][ i ];
			if ( readback.buffer != VK_NULL_HANDLE && vkCtx.allocator != NULL ) {
				vmaDestroyBuffer( vkCtx.allocator, readback.buffer, readback.allocation );
			}
			memset( &readback, 0, sizeof( readback ) );
		}
	}
}

static void VK_Exec_PrintStencilReadbacks( int slot ) {
	if ( slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return;
	}
	for ( int i = 0; i < VK_STENCIL_READBACKS_PER_SLOT; i++ ) {
		vkStencilReadback_t &readback = vkStencilReadbacks[ slot ][ i ];
		if ( readback.mode == 0 ) {
			continue;
		}
		vmaInvalidateAllocation( vkCtx.allocator, readback.allocation, 0, VK_WHOLE_SIZE );
		const int age = backEnd.frameCount - readback.frameCount;
		common->Printf( "Vulkan stencil readback: frame %d (%d frame%s ago), view %d%s, %dx%d %s\n",
				readback.frameCount, age, age == 1 ? "" : "s", readback.viewID,
				readback.subview ? " (subview)" : "", readback.width, readback.height,
				readback.renderTarget ? "render target" : "frame target" );
		VK_DebugTools_PrintStencilReadback( (const byte *)readback.mapped,
				readback.width, readback.height, readback.mode );
		readback.mode = 0;
	}
}

// SAMPLE_ZERO on both aspects: every device supports it for depth and for
// stencil, and one mode for both needs neither independentResolve property
static bool VK_Exec_ResolveStencilImage( vkImageEntry_t *sourceDepth,
		vkImageEntry_t *destinationDepth, uint32_t width, uint32_t height ) {
	if ( sourceDepth == NULL || destinationDepth == NULL
			|| sourceDepth->format != destinationDepth->format
			|| sourceDepth->attachmentView == VK_NULL_HANDLE
			|| destinationDepth->attachmentView == VK_NULL_HANDLE
			|| destinationDepth->samples != VK_SAMPLE_COUNT_1_BIT ) {
		return false;
	}
	VK_Exec_DepthResolveBarrier( sourceDepth, destinationDepth, true );

	VkRenderingAttachmentInfo attachment;
	memset( &attachment, 0, sizeof( attachment ) );
	attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	attachment.imageView = sourceDepth->attachmentView;
	attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	attachment.resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
	attachment.resolveImageView = destinationDepth->attachmentView;
	attachment.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

	VkRenderingInfo renderingInfo;
	memset( &renderingInfo, 0, sizeof( renderingInfo ) );
	renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	renderingInfo.renderArea.extent.width = width;
	renderingInfo.renderArea.extent.height = height;
	renderingInfo.layerCount = 1;
	renderingInfo.pDepthAttachment = &attachment;
	renderingInfo.pStencilAttachment = &attachment;
	VK_Exec_BeginRenderingTracked( vkExec.cmd, &renderingInfo, "depth-stencil-resolve" );
	vkCmdEndRendering( vkExec.cmd );

	VK_Exec_DepthResolveBarrier( sourceDepth, destinationDepth, false );
	sourceDepth->everUploaded = true;
	destinationDepth->everUploaded = true;
	return true;
}

static void VK_Exec_CopyStencilToBuffer( VkImage image, VkBuffer buffer,
		uint32_t width, uint32_t height, uint32_t layer = 0 ) {
	VkBufferImageCopy copy;
	memset( &copy, 0, sizeof( copy ) );
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
	copy.imageSubresource.baseArrayLayer = layer;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = width;
	copy.imageExtent.height = height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			buffer, 1, &copy );
}

bool VK_Exec_QueueStencilReadback( int mode, const char **failure ) {
	const char *unused = NULL;
	const char *&reason = failure != NULL ? *failure : unused;
	reason = NULL;
	if ( !VK_Exec_MainRenderingScopeOpen() ) {
		reason = "no open rendering scope";
		return false;
	}
	if ( !VK_Exec_ActiveTargetHasStencil() ) {
		reason = "the active target has no stencil";
		return false;
	}
	const int slot = vkExec.frameSlot;
	if ( slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		reason = "no frame slot";
		return false;
	}
	vkStencilReadback_t *readback = NULL;
	for ( int i = 0; i < VK_STENCIL_READBACKS_PER_SLOT && readback == NULL; i++ ) {
		if ( vkStencilReadbacks[ slot ][ i ].mode == 0 ) {
			readback = &vkStencilReadbacks[ slot ][ i ];
		}
	}
	vkImageEntry_t *depthEntry = vkExec.activeDepthEntry;
	const uint32_t width = vkExec.activeExtent.width;
	const uint32_t height = vkExec.activeExtent.height;
	if ( readback == NULL ) {
		reason = va( "%d readbacks already pending this frame", VK_STENCIL_READBACKS_PER_SLOT );
		return false;
	}
	if ( width == 0 || height == 0
			|| ( depthEntry == NULL && !vkCtx.depthTransferSrc )
			|| ( depthEntry != NULL && depthEntry->samples == VK_SAMPLE_COUNT_1_BIT
				&& ( depthEntry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0 ) ) {
		reason = "the stencil attachment cannot be copied";
		return false;
	}

	// the slot's fence was waited on before this frame began recording, so a
	// buffer this slot used last time is idle
	const VkDeviceSize bytes = (VkDeviceSize)width * (VkDeviceSize)height;
	if ( readback->capacity < bytes ) {
		if ( readback->buffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, readback->buffer, readback->allocation );
			readback->buffer = VK_NULL_HANDLE;
			readback->allocation = NULL;
			readback->mapped = NULL;
			readback->capacity = 0;
		}
		VkBufferCreateInfo bci;
		memset( &bci, 0, sizeof( bci ) );
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = bytes;
		bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO;
		vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo allocationInfo;
		memset( &allocationInfo, 0, sizeof( allocationInfo ) );
		if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &readback->buffer,
				&readback->allocation, &allocationInfo ) != VK_SUCCESS ) {
			readback->buffer = VK_NULL_HANDLE;
			readback->allocation = NULL;
			reason = "readback buffer allocation failed";
			return false;
		}
		readback->mapped = allocationInfo.pMappedData;
		readback->capacity = bytes;
	}

	VK_Exec_EndMainRendering();
	bool copied = true;
	if ( depthEntry == NULL ) {
		VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		VK_Exec_CopyStencilToBuffer( VK_Exec_DefaultDepthImage(), readback->buffer, width, height );
		VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
	} else if ( depthEntry->samples == VK_SAMPLE_COUNT_1_BIT ) {
		VK_Exec_TransitionImage( depthEntry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		VK_Exec_CopyStencilToBuffer( depthEntry->image, readback->buffer, width, height,
				depthEntry->isCube ? (uint32_t)vkExec.activeCubeFace : 0 );
	} else {
		vkImageEntry_t *scratch = VK_Image_AcquireDepthResolveScratch( (int)width, (int)height,
				depthEntry->format );
		copied = scratch != NULL && VK_Exec_ResolveStencilImage( depthEntry, scratch, width, height );
		if ( copied ) {
			VK_Exec_TransitionImage( scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
			VK_Exec_CopyStencilToBuffer( scratch->image, readback->buffer, width, height );
		}
	}
	if ( copied ) {
		VkBufferMemoryBarrier2 toHost;
		memset( &toHost, 0, sizeof( toHost ) );
		toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
		toHost.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		toHost.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		toHost.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
		toHost.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
		toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toHost.buffer = readback->buffer;
		toHost.size = VK_WHOLE_SIZE;
		VkDependencyInfo dep;
		memset( &dep, 0, sizeof( dep ) );
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.bufferMemoryBarrierCount = 1;
		dep.pBufferMemoryBarriers = &toHost;
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
		vkCmdPipelineBarrier2( vkExec.cmd, &dep );
		readback->width = (int)width;
		readback->height = (int)height;
		readback->mode = mode;
		readback->frameCount = backEnd.frameCount;
		readback->viewID = backEnd.viewDef != NULL ? backEnd.viewDef->renderView.viewID : 0;
		readback->subview = backEnd.viewDef != NULL && backEnd.viewDef->isSubview;
		readback->renderTarget = depthEntry != NULL;
	} else {
		reason = "the multisampled stencil could not be resolved";
	}
	VK_Exec_TransitionActiveTargetToAttachments();
	VK_Exec_BeginMainRendering( false );
	return copied;
}

static bool VK_Exec_PrepareColorResolve() {
	if ( vkExec.colorResolvePipeline != VK_NULL_HANDLE ) { return true; }
	VkShaderModuleCreateInfo module = {};
	module.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	if ( vkExec.colorResolveVertModule == VK_NULL_HANDLE ) {
		module.codeSize = vk_color_resolve_vert_spv_size;
		module.pCode = reinterpret_cast<const uint32_t *>( vk_color_resolve_vert_spv );
		if ( vkCreateShaderModule( vkCtx.device, &module, NULL, &vkExec.colorResolveVertModule ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: color resolve vertex shader creation failed" );
			return false;
		}
	}
	if ( vkExec.colorResolveFragModule == VK_NULL_HANDLE ) {
		module.codeSize = vk_color_resolve_frag_spv_size;
		module.pCode = reinterpret_cast<const uint32_t *>( vk_color_resolve_frag_spv );
		if ( vkCreateShaderModule( vkCtx.device, &module, NULL, &vkExec.colorResolveFragModule ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: color resolve fragment shader creation failed" );
			return false;
		}
	}
	// Native normalized-color resolve can round a non-halfway average to the
	// wrong byte on some drivers (five 255 samples out of eight became 160,
	// rather than 159). A later contrast threshold can magnify that discrepancy.
	// Average the stored samples in float before the final UNORM conversion.
	// Independent of the active target and swapchain: each attachment resolves
	// into its own single-sample color-only scope, including mixed-format MRTs.
	vkPipelineTarget_t target = {};
	target.colorCount = 1;
	target.colorFormats[0] = VK_FORMAT_R8G8B8A8_UNORM;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineVertexInputStateCreateInfo input = {};
	input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vkExec.colorResolvePipeline = VK_Exec_CreatePipeline( vkExec.colorResolveVertModule,
		vkExec.colorResolveFragModule, &input, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO,
		vkExec.pipelineLayout, false, false, target );
	return vkExec.colorResolvePipeline != VK_NULL_HANDLE;
}

static void VK_Exec_ResolveColorImage( vkImageEntry_t *source, vkImageEntry_t *destination,
		VkImageView attachmentView, VkDescriptorSet descriptor, uint32_t width, uint32_t height ) {
	VK_Exec_TransitionImage( source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionImage( destination, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	VkRenderingAttachmentInfo color = {};
	color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	color.imageView = attachmentView;
	color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	VkRenderingInfo rendering = {};
	rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	rendering.renderArea.extent.width = width;
	rendering.renderArea.extent.height = height;
	rendering.layerCount = 1;
	rendering.colorAttachmentCount = 1;
	rendering.pColorAttachments = &color;
	VkCommandBuffer cmd = vkExec.cmd;
	VK_Exec_BeginRenderingTracked( cmd, &rendering, "color-resolve" );
	VkViewport viewport = {};
	viewport.width = float( width );
	viewport.height = float( height );
	viewport.maxDepth = 1.0f;
	VkRect2D scissor = {};
	scissor.extent = rendering.renderArea.extent;
	vkCmdSetViewport( cmd, 0, 1, &viewport );
	vkCmdSetScissor( cmd, 0, 1, &scissor );
	vkCmdSetDepthTestEnable( cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( cmd, VK_CULL_MODE_NONE );
	vkCmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) { vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE ); }
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vkExec.colorResolvePipeline );
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vkExec.pipelineLayout, 0, 1, &descriptor, 0, NULL );
	vkCmdDraw( cmd, 3, 1, 0, 0 );
	vkCmdEndRendering( cmd );
}

bool VK_Exec_ResolveRenderTargets( idRenderTexture *sourceRenderTexture,
		idRenderTexture *destinationRenderTexture, bool resolveDepth ) {
	if ( resolveDepth ) {
		// Retire a resident success stamp before any validation or copy work. A
		// failed MSAA depth resolve must never make stale depth look current.
		VK_TemporalPresentation_StampDepth(
			destinationRenderTexture, false );
	}
	if ( !VK_GuiExecutor_BeginFrame() || sourceRenderTexture == NULL
			|| destinationRenderTexture == NULL ) {
		return false;
	}
	vkGpuPhaseScope resolveTiming( vkExec.cmd, VK_GPU_PHASE_TARGET_RESOLVE );
	vkRenderTargetAttachments_t source, destination;
	if ( !sourceRenderTexture->EnsureDeviceHandle() || !destinationRenderTexture->EnsureDeviceHandle()
			|| !VK_Image_GetRenderTargetAttachments( sourceRenderTexture, 0, source )
			|| !VK_Image_GetRenderTargetAttachments( destinationRenderTexture, 0, destination )
			|| source.colorCount != destination.colorCount
			|| destination.samples != VK_SAMPLE_COUNT_1_BIT
			|| ( source.colorCount == 0 && !resolveDepth ) ) {
		return false;
	}
	const uint32_t width = Min( source.extent.width, destination.extent.width );
	const uint32_t height = Min( source.extent.height, destination.extent.height );
	vkImageEntry_t *sourceDepth = source.depth;
	vkImageEntry_t *destinationDepth = destination.depth;
	if ( resolveDepth && !VK_Exec_CanResolveDepthImage( sourceDepth, destinationDepth, width, height ) ) {
		return false;
	}
	// Validate the entire transaction before writing its first attachment.
	// Cross-index aliases could overwrite a source still needed by a later copy.
	for ( uint32_t i = 0; i < source.colorCount; i++ ) {
		if ( source.colors[ i ]->format != destination.colors[ i ]->format
				|| source.colors[ i ]->numLayers != destination.colors[ i ]->numLayers
				|| ( source.colors[ i ]->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0
				|| ( destination.colors[ i ]->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) == 0 ) {
			return false;
		}
		for ( uint32_t j = 0; j < destination.colorCount; j++ ) {
			if ( source.colors[ i ]->image == destination.colors[ j ]->image ) {
				return false;
			}
		}
	}

	// Prepare every shader/descriptor before writing the first attachment, so
	// preparation failure preserves the same all-or-nothing copy contract.
	VkDescriptorSet explicitResolve[ VK_MAX_COLOR_ATTACHMENTS ] = {};
	for ( uint32_t i = 0; i < source.colorCount; ++i ) {
		const vkImageEntry_t *src = source.colors[i], *dst = destination.colors[i];
		if ( src->samples != VK_SAMPLE_COUNT_1_BIT && src->format == VK_FORMAT_R8G8B8A8_UNORM
				&& src->numLayers == 1 && ( src->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) != 0
				&& ( dst->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) != 0 ) {
			if ( !VK_Exec_PrepareColorResolve() ) { return false; }
			explicitResolve[i] = VK_Exec_ImageDescriptor( sourceRenderTexture->GetColorImage( i )->GetDeviceHandle(), true );
			if ( explicitResolve[i] == VK_NULL_HANDLE ) { return false; }
		}
	}

	VK_Exec_EndMainRendering();
	for ( uint32_t i = 0; i < source.colorCount; i++ ) {
		vkImageEntry_t *sourceColor = source.colors[ i ];
		vkImageEntry_t *destinationColor = destination.colors[ i ];
		if ( explicitResolve[i] != VK_NULL_HANDLE ) {
			VK_Exec_ResolveColorImage( sourceColor, destinationColor, destination.colorViews[i], explicitResolve[i], width, height );
		} else {
			VK_Exec_TransitionImage( sourceColor, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
			VK_Exec_TransitionImage( destinationColor, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );

			if ( sourceColor->samples != VK_SAMPLE_COUNT_1_BIT
					&& destinationColor->samples == VK_SAMPLE_COUNT_1_BIT ) {
				VkImageResolve region;
				memset( &region, 0, sizeof( region ) );
				region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				region.srcSubresource.layerCount = (uint32_t)sourceColor->numLayers;
				region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				region.dstSubresource.layerCount = (uint32_t)destinationColor->numLayers;
				region.extent.width = width;
				region.extent.height = height;
				region.extent.depth = 1;
				vkCmdResolveImage( vkExec.cmd, sourceColor->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
						destinationColor->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );
			} else if ( sourceColor->samples == VK_SAMPLE_COUNT_1_BIT
					&& destinationColor->samples == VK_SAMPLE_COUNT_1_BIT ) {
				VkImageCopy region;
				memset( &region, 0, sizeof( region ) );
				region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				region.srcSubresource.layerCount = (uint32_t)sourceColor->numLayers;
				region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				region.dstSubresource.layerCount = (uint32_t)destinationColor->numLayers;
				region.extent.width = width;
				region.extent.height = height;
				region.extent.depth = 1;
				vkCmdCopyImage( vkExec.cmd,
						sourceColor->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
						destinationColor->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						1, &region );
			} else {
				VK_Exec_TransitionImage( sourceColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				VK_Exec_TransitionImage( destinationColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				VK_Exec_TransitionActiveTargetToAttachments();
				VK_Exec_BeginMainRendering( false );
				return false;
			}
		}

		sourceColor->everUploaded = true;
		destinationColor->everUploaded = true;
		destinationColor->materialSampleFlipY = sourceColor->materialSampleFlipY;
		VK_Exec_TransitionImage( sourceColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		VK_Exec_TransitionImage( destinationColor, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}

	bool depthResolved = true;
	if ( resolveDepth ) {
		const uint32_t depthWidth = sourceDepth != NULL && destinationDepth != NULL
				? (uint32_t)Min( sourceDepth->width, destinationDepth->width ) : 0;
		const uint32_t depthHeight = sourceDepth != NULL && destinationDepth != NULL
				? (uint32_t)Min( sourceDepth->height, destinationDepth->height ) : 0;
		// the multisampled source goes back to being rendered into, not sampled
		depthResolved = VK_Exec_ResolveDepthImage( sourceDepth, destinationDepth,
				depthWidth, depthHeight, !r_vkDepthTargetLayoutReference.GetBool() );
		if ( !depthResolved ) {
			static bool warnedDepthResolve = false;
			if ( !warnedDepthResolve ) {
				warnedDepthResolve = true;
				common->Warning( "Vulkan: requested depth resolve failed; color resolve completed" );
			}
		}
		VK_TemporalPresentation_StampDepth(
			destinationRenderTexture, depthResolved );
	}

	VK_Exec_TransitionActiveTargetToAttachments();
	VK_Exec_BeginMainRendering( false );
	return depthResolved;
}

static bool VK_DisplayColorMapping_Failed( const char *reason ) {
	if ( !vkExec.displayColorMappingWarned ) {
		common->Warning( "Vulkan: r_brightness/r_gamma could not be applied (%s); keeping the uncorrected frame", reason );
		vkExec.displayColorMappingWarned = true;
	}
	return false;
}

static VkPipeline VK_DisplayColorMapping_GetPipeline( void ) {
	// a VR target's pipeline follows its format and alpha compositing
	VkPipeline *cached = &vkExec.displayColorPipeline;
	if ( vkExecVROutputActive ) {
		if ( vkExec.displayColorVRFormat != vkExecVROutput.colorFormat ) {
			for ( VkPipeline &pipeline : vkExec.displayColorVRPipelines ) {
				if ( pipeline != VK_NULL_HANDLE ) {
					// a new session's swapchains have another format; the frame
					// draws all its targets in one, so only earlier frames used it
					(void)vkQueueWaitIdle( vkCtx.graphicsQueue );
					vkDestroyPipeline( vkCtx.device, pipeline, NULL );
					pipeline = VK_NULL_HANDLE;
				}
			}
			vkExec.displayColorVRFormat = vkExecVROutput.colorFormat;
		}
		cached = &vkExec.displayColorVRPipelines[ vkExecVROutput.premultipliedAlpha ? 1 : 0 ];
	}
	if ( *cached != VK_NULL_HANDLE ) {
		return *cached;
	}
	if ( vkExec.displayColorFragModule == VK_NULL_HANDLE ) {
		VkShaderModuleCreateInfo info;
		memset( &info, 0, sizeof( info ) );
		info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		info.codeSize = vk_display_color_mapping_frag_spv_size;
		info.pCode = (const uint32_t *)vk_display_color_mapping_frag_spv;
		if ( vkCreateShaderModule( vkCtx.device, &info, NULL,
				&vkExec.displayColorFragModule ) != VK_SUCCESS ) {
			return VK_NULL_HANDLE;
		}
	}
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	*cached = VK_Exec_CreatePipeline(
		vkExec.temporalResolveVertModule, vkExec.displayColorFragModule,
		&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO,
		vkExec.pipelineLayout, false, false, VK_Exec_SwapchainPipelineTarget() );
	return *cached;
}

// Final display correction is deliberately independent of scene post effects.
// Both native and shared GUI/overlay draws are already in the swapchain. The
// neutral path must not allocate, copy, change draw state or quantize any pixel.
static bool VK_DisplayColorMapping_Apply( void ) {
	const float brightness = idMath::ClampFloat( 0.0f, 16.0f, r_brightness.GetFloat() );
	const float gamma = Max( r_gamma.GetFloat(), 0.001f );
	vkExec.displayColorBrightness = brightness;
	vkExec.displayColorGamma = gamma;
	// A VR eye or virtual screen stands in for the window and is mapped once,
	// as the frame leaves it (vk_VRPresentation.cpp) or a capture reads it, as
	// OpenGL's VR targets are; the window then holds only the mirror of
	// mapped targets
	const int vrTarget = vkExecVROutputActive ? vkExecVROutput.vrTarget : -1;
	// a windowless VR frame presents no window
	if ( vrTarget < 0 && vkExec.windowless ) {
		return true;
	}
	const bool mapped = vrTarget >= 0 ? ( vkExec.displayColorVRMapped & ( 1u << vrTarget ) ) != 0
		: vkExec.displayColorMapped;
	if ( mapped || ( idMath::Fabs( brightness - 1.0f ) <= 0.0001f
			&& idMath::Fabs( gamma - 1.0f ) <= 0.0001f ) ) {
		return true;
	}
	if ( vkExecVROutputActive && ( vrTarget < 0 || vrTarget >= VK_EXEC_VR_TARGETS ) ) {
		return VK_DisplayColorMapping_Failed( "unknown VR target" );
	}
	if ( !vkExec.frameOpen || !VK_Exec_DefaultTransferSrc() ) {
		return VK_DisplayColorMapping_Failed( "swapchain copy unavailable" );
	}
	if ( vkExec.temporalScenePendingComposite
			&& !VK_TemporalPresentation_CompositePendingScene() ) {
		return VK_DisplayColorMapping_Failed( "scene composition unavailable" );
	}
	if ( !VK_Exec_SetRenderTarget( NULL ) ) {
		return VK_DisplayColorMapping_Failed( "swapchain target unavailable" );
	}
	const VkPipeline pipeline = VK_DisplayColorMapping_GetPipeline();
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_DisplayColorMapping_Failed( "display shader/pipeline unavailable" );
	}
	const int width = (int)VK_Exec_DefaultExtent().width;
	const int height = (int)VK_Exec_DefaultExtent().height;
	idImage *&source = vrTarget >= 0 ? vkExec.displayColorVRSourceImages[ vkExec.frameSlot ][ vrTarget ]
		: vkExec.displayColorSourceImages[ vkExec.frameSlot ];
	if ( source == NULL || !source->IsLoaded() ) {
		idImageOpts opts;
		opts.width = width; opts.height = height; opts.format = FMT_RGBA8;
		opts.numLevels = 1; opts.numMSAASamples = 0; opts.isPersistant = true;
		source = globalImages->ScratchImage( vrTarget >= 0
				? va( "_vkDisplayColorVRSource%d_%d", vkExec.frameSlot, vrTarget )
				: va( "_vkDisplayColorSource%d", vkExec.frameSlot ),
			&opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	}
	if ( source == NULL ) {
		return VK_DisplayColorMapping_Failed( "display copy image unavailable" );
	}
	// Images and their deferred GPU retirement remain owned by the image
	// manager. Per-slot copies are reused only after the executor's slot fence,
	// including resize/restart and the explicitly retired screenshot resume.
	if ( !source->IsLoaded()
			|| !VK_Exec_CopyRender( source, 0, 0, width, height, 0, false ) ) {
		return VK_DisplayColorMapping_Failed( "display framebuffer copy failed" );
	}
	const VkDescriptorSet sourceSet = VK_GuiExecutor_GetImageDescriptor( source->GetDeviceHandle() );
	if ( sourceSet == VK_NULL_HANDLE || !vkExec.mainScopeOpen ) {
		return VK_DisplayColorMapping_Failed( "display copy descriptor/scope unavailable" );
	}
	// A positive viewport follows Vulkan image-memory coordinates. The fragment
	// shader reverses CopyRender's GL-oriented rows using exact texel fetches.
	VkViewport viewport;
	memset( &viewport, 0, sizeof( viewport ) );
	viewport.width = (float)width; viewport.height = (float)height; viewport.maxDepth = 1.0f;
	VkRect2D scissor;
	memset( &scissor, 0, sizeof( scissor ) );
	scissor.extent = VK_Exec_DefaultExtent();
	vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
	vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetFrontFace( vkExec.cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) vkCmdSetDepthBoundsTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
		vkExec.pipelineLayout, 0, 1, &sourceSet, 0, NULL );
	const float mapping[ 4 ] = { brightness, gamma, 0, 0 };
	vkCmdPushConstants( vkExec.cmd, vkExec.pipelineLayout,
		VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( mapping ), mapping );
	vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
	if ( vrTarget >= 0 ) {
		vkExec.displayColorVRMapped |= 1u << vrTarget;
	} else {
		vkExec.displayColorMapped = true;
	}
	vkExec.displayColorMappingWarned = false;
	return true;
}

/*
====================
VK_Exec_MapDefaultOutputColor / VK_Exec_MarkWindowColorMapped

OpenXR: a VR target is finished with the display mapping that the window
otherwise gets at present. The window then holds only the mirror of finished
targets, so it is not mapped a second time.
====================
*/
bool VK_Exec_MapDefaultOutputColor( void ) {
	return VK_DisplayColorMapping_Apply();
}

void VK_Exec_MarkWindowColorMapped( void ) {
	if ( vkExec.frameOpen ) {
		vkExec.displayColorMapped = true;
	}
}

/*
====================
VK_GuiExecutor_ReadPixels

components is 3 (GL_RGB) or 4 (GL_RGBA). Both are needed: R_ReadTiledPixels
reads GL_RGBA everywhere since the ES screenshot fix, because OpenGL ES
guarantees only that pair for the default framebuffer. This entry point
accepted GL_RGB alone until 2026-08-10, so every Vulkan screenshot after that
change came back black with a warning -- the same silent-black failure the ES
fix was written to cure, moved to a different backend.
====================
*/
static struct {
	VkBuffer buffer;
	VmaAllocation allocation;
	void *mapped;
	int width, height, slot, state;
	bool bgra;
} vkSavePreview = {};

bool RB_RequestSavePreview() {
	if ( vkSavePreview.state != 0 || !vkCtx.initialized || vkCtx.presentationBlocked ||
		( !vkCtx.offscreenFrames && !vkCtx.swapchainTransferSrc && !tr.vrFrame.active ) ) return false;
	vkSavePreview.state = 1;
	return true;
}

// The host buffer a requested preview is read into, for an image of this
// format and size. The request counts as failed from here until the copy is
// recorded.
static bool VK_PrepareSavePreview( VkFormat previewFormat, int width, int height ) {
	vkSavePreview.state = -1;
	vkSavePreview.width = width;
	vkSavePreview.height = height;
	const int64 pixels = (int64)vkSavePreview.width * vkSavePreview.height;
	if ( pixels <= 0 || pixels > 33554432 ) return false;
	vkSavePreview.bgra = previewFormat == VK_FORMAT_B8G8R8A8_UNORM ||
		previewFormat == VK_FORMAT_B8G8R8A8_SRGB;
	if ( !vkSavePreview.bgra && previewFormat != VK_FORMAT_R8G8B8A8_UNORM &&
		previewFormat != VK_FORMAT_R8G8B8A8_SRGB ) return false;
	VkBufferCreateInfo buffer = {};
	buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	buffer.size = (VkDeviceSize)pixels * 4;
	buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo allocation = {};
	allocation.usage = VMA_MEMORY_USAGE_AUTO;
	allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo mapped = {};
	if ( vmaCreateBuffer( vkCtx.allocator, &buffer, &allocation, &vkSavePreview.buffer,
		&vkSavePreview.allocation, &mapped ) != VK_SUCCESS ) return false;
	vkSavePreview.mapped = mapped.pMappedData;
	return true;
}

// Records the copy of an image waiting in TRANSFER_SRC_OPTIMAL into the
// prepared buffer, made visible to the host when this frame's slot retires.
static void VK_RecordSavePreviewCopy( VkCommandBuffer cmd, VkImage image ) {
	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = vkSavePreview.width;
	copy.imageExtent.height = vkSavePreview.height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		vkSavePreview.buffer, 1, &copy );
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = vkSavePreview.buffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( cmd, &dependency );
	vkSavePreview.slot = vkExec.frameSlot;
	vkSavePreview.state = 2;
}

void RB_QueueSavePreview() {
	if ( vkSavePreview.state != 1 || !vkExec.frameOpen || VK_Exec_DefaultColorImage() == VK_NULL_HANDLE ) return;
	if ( !VK_PrepareSavePreview( VK_Exec_DefaultColorFormat(),
		(int)VK_Exec_DefaultExtent().width, (int)VK_Exec_DefaultExtent().height ) ) return;
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VK_RecordSavePreviewCopy( vkExec.cmd, VK_Exec_DefaultColorImage() );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
}

/*
====================
VK_QueueSavePreviewFromImage

A VR frame's preview is its left eye, whatever the desktop mirror shows
(vr_mirror 0 leaves the window black, 2 shows only the HUD).
vk_VRPresentation.cpp calls this at the swap while the eye waits in
TRANSFER_SRC_OPTIMAL for its copy into the runtime's image; the window's
own readback at submission then finds the request taken.
====================
*/
bool VK_QueueSavePreviewFromImage( VkCommandBuffer cmd, VkImage image, VkFormat format, int width, int height ) {
	if ( vkSavePreview.state != 1 || !vkExec.frameOpen || cmd == VK_NULL_HANDLE || image == VK_NULL_HANDLE ) return false;
	if ( !VK_PrepareSavePreview( format, width, height ) ) return false;
	VK_RecordSavePreviewCopy( cmd, image );
	return true;
}

static void VK_ConsumeSavePreview( int slot ) {
	if ( vkSavePreview.state == 2 && vkSavePreview.slot == slot ) {
		vkSavePreview.state = vmaInvalidateAllocation( vkCtx.allocator, vkSavePreview.allocation,
			0, VK_WHOLE_SIZE ) == VK_SUCCESS ? 3 : -1;
	}
}

int RB_PollSavePreview( const byte *&pixels, int &width, int &height, bool &topDown, bool &bgra ) {
	if ( vkCtx.presentationBlocked || vkSavePreview.state <= 0 ) return -1;
	if ( vkSavePreview.state != 3 ) return 0;
	pixels = static_cast<const byte *>( vkSavePreview.mapped );
	width = vkSavePreview.width;
	height = vkSavePreview.height;
	topDown = true;
	bgra = vkSavePreview.bgra;
	return pixels != NULL ? 1 : -1;
}

void RB_ReleaseSavePreview() {
	if ( vkSavePreview.buffer != VK_NULL_HANDLE ) {
		if ( vkSavePreview.state == 2 ) {
			VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, vkSavePreview.buffer, vkSavePreview.allocation );
		} else {
			vmaDestroyBuffer( vkCtx.allocator, vkSavePreview.buffer, vkSavePreview.allocation );
		}
	}
	memset( &vkSavePreview, 0, sizeof( vkSavePreview ) );
}

/*
====================
Video capture ring

The save preview's copy, made for every requested frame into one of four
host buffers. A copy becomes readable when its frame slot's fence is waited
at the start of a later frame (VK_ConsumeVideoFrames), or when a poll that
must wait waits that fence itself.
====================
*/
static const int VK_VIDEO_RING = 4;
static struct {
	VkBuffer buffer;
	VmaAllocation allocation;
	void *mapped;
	VkDeviceSize allocated;
	int width, height, frameSlot, state;	// 0 free, 1 copy recorded, 2 readable
	long long tag;
	bool bgra;
} vkVideoSlots[ VK_VIDEO_RING ];
static int vkVideoHead = 0;
static int vkVideoCount = 0;
static bool vkVideoRequested = false;
static long long vkVideoRequestTag = 0;

static void VK_DestroyVideoSlotBuffer( int index, bool inFlight ) {
	if ( vkVideoSlots[index].buffer == VK_NULL_HANDLE ) return;
	if ( inFlight ) {
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, vkVideoSlots[index].buffer, vkVideoSlots[index].allocation );
	} else {
		vmaDestroyBuffer( vkCtx.allocator, vkVideoSlots[index].buffer, vkVideoSlots[index].allocation );
	}
	vkVideoSlots[index].buffer = VK_NULL_HANDLE;
	vkVideoSlots[index].allocation = VK_NULL_HANDLE;
	vkVideoSlots[index].mapped = NULL;
	vkVideoSlots[index].allocated = 0;
}

bool RB_RequestVideoFrame( int64 tag ) {
	if ( !vkCtx.initialized || vkCtx.presentationBlocked ||
		( !vkCtx.offscreenFrames && !vkCtx.swapchainTransferSrc ) ) return false;
	if ( vkVideoRequested ) {
		vkVideoRequestTag = tag;
		return true;
	}
	if ( vkVideoCount >= VK_VIDEO_RING ) return false;
	vkVideoRequested = true;
	vkVideoRequestTag = tag;
	return true;
}

void RB_QueueVideoFrame() {
	if ( !vkVideoRequested || !vkExec.frameOpen || vkVideoCount >= VK_VIDEO_RING ||
		VK_Exec_DefaultColorImage() == VK_NULL_HANDLE ) return;
	vkVideoRequested = false;
	const VkFormat format = VK_Exec_DefaultColorFormat();
	const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
	if ( !bgra && format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R8G8B8A8_SRGB ) return;
	const int width = (int)VK_Exec_DefaultExtent().width;
	const int height = (int)VK_Exec_DefaultExtent().height;
	const VkDeviceSize bytes = (VkDeviceSize)width * height * 4;
	if ( width <= 0 || height <= 0 || bytes > (VkDeviceSize)33554432 * 4 ) return;
	const int index = ( vkVideoHead + vkVideoCount ) % VK_VIDEO_RING;
	if ( vkVideoSlots[index].allocated != bytes ) {
		VK_DestroyVideoSlotBuffer( index, false );
		VkBufferCreateInfo buffer = {};
		buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		buffer.size = bytes;
		buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VmaAllocationCreateInfo allocation = {};
		allocation.usage = VMA_MEMORY_USAGE_AUTO;
		allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mapped = {};
		if ( vmaCreateBuffer( vkCtx.allocator, &buffer, &allocation, &vkVideoSlots[index].buffer,
			&vkVideoSlots[index].allocation, &mapped ) != VK_SUCCESS ) {
			vkVideoSlots[index].buffer = VK_NULL_HANDLE;
			return;
		}
		vkVideoSlots[index].mapped = mapped.pMappedData;
		vkVideoSlots[index].allocated = bytes;
	}
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = width;
	copy.imageExtent.height = height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, VK_Exec_DefaultColorImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		vkVideoSlots[index].buffer, 1, &copy );
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = vkVideoSlots[index].buffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	vkVideoSlots[index].width = width;
	vkVideoSlots[index].height = height;
	vkVideoSlots[index].bgra = bgra;
	vkVideoSlots[index].tag = vkVideoRequestTag;
	vkVideoSlots[index].frameSlot = vkExec.frameSlot;
	vkVideoSlots[index].state = 1;
	vkVideoCount++;
}

static void VK_ConsumeVideoFrames( int slot ) {
	for ( int i = 0; i < vkVideoCount; ++i ) {
		const int index = ( vkVideoHead + i ) % VK_VIDEO_RING;
		if ( vkVideoSlots[index].state == 1 && vkVideoSlots[index].frameSlot == slot ) {
			vkVideoSlots[index].state = vmaInvalidateAllocation( vkCtx.allocator, vkVideoSlots[index].allocation,
				0, VK_WHOLE_SIZE ) == VK_SUCCESS ? 2 : -1;
		}
	}
}

int RB_PollVideoFrame( renderVideoFrame_t &frame, bool wait ) {
	if ( vkCtx.presentationBlocked || vkVideoCount == 0 ) return -1;
	const int index = vkVideoHead;
	if ( vkVideoSlots[index].state == 1 ) {
		if ( !wait ) return 0;
		const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ vkVideoSlots[index].frameSlot ],
			VK_TRUE, 2000000000ULL );
		if ( waited == VK_TIMEOUT ) return -1;
		vkVideoSlots[index].state = waited == VK_SUCCESS && vmaInvalidateAllocation( vkCtx.allocator,
			vkVideoSlots[index].allocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS ? 2 : -1;
	}
	if ( vkVideoSlots[index].state != 2 || vkVideoSlots[index].mapped == NULL ) {
		RB_ReleaseVideoFrame();
		return -1;
	}
	frame.pixels = static_cast<const byte *>( vkVideoSlots[index].mapped );
	frame.width = vkVideoSlots[index].width;
	frame.height = vkVideoSlots[index].height;
	frame.topDown = true;
	frame.bgra = vkVideoSlots[index].bgra;
	frame.tag = vkVideoSlots[index].tag;
	return 1;
}

void RB_ReleaseVideoFrame() {
	if ( vkVideoCount == 0 ) return;
	vkVideoSlots[vkVideoHead].state = 0;
	vkVideoHead = ( vkVideoHead + 1 ) % VK_VIDEO_RING;
	vkVideoCount--;
}

void RB_ShutdownVideoCapture() {
	for ( int i = 0; i < VK_VIDEO_RING; ++i ) {
		VK_DestroyVideoSlotBuffer( i, vkVideoSlots[i].state == 1 );
		vkVideoSlots[i].state = 0;
	}
	vkVideoHead = vkVideoCount = 0;
	vkVideoRequested = false;
}

bool VK_GuiExecutor_ReadPixels( int x, int y, int width, int height, void *pixels, int components ) {
	R_RenderThread_Sync( "readback" );
	if ( components != 3 && components != 4 ) {
		return false;
	}
	if ( pixels == NULL || width <= 0 || height <= 0 ) {
		return false;
	}
	// A capture reads the frame the caller just rendered. Opening one here would
	// return its clear colour as a successful capture.
	if ( !vkExec.frameOpen ) {
		common->Warning( "Vulkan: glReadPixels has no rendered frame to read" );
		return false;
	}
	// Hidden-window frames render into per-slot offscreen images, and VR frames
	// into their own targets, which always allow transfer reads, whatever the
	// unused swapchain's surface supports.
	if ( !VK_GuiExecutor_BeginFrame() || !VK_Exec_DefaultTransferSrc() ) {
		return false;
	}
	VK_TemporalPresentation_ObserveHistoryAndCapture();
	if ( vkExec.temporalScenePendingComposite
			&& !VK_TemporalPresentation_CompositePendingScene() ) {
		return false;
	}
	if ( vkExec.activeRenderTexture != NULL && !VK_Exec_SetRenderTarget( NULL ) ) {
		return false;
	}

	// The caller sizes and strides its buffer from the rectangle it asked for.
	// A rectangle the frame no longer covers (the window resized under the
	// capture) cannot be clipped without skewing every row, so it fails.
	const int framebufferWidth = (int)VK_Exec_DefaultExtent().width;
	const int framebufferHeight = (int)VK_Exec_DefaultExtent().height;
	if ( x < 0 || y < 0 || width > framebufferWidth || height > framebufferHeight
			|| x > framebufferWidth - width || y > framebufferHeight - height ) {
		common->Warning( "Vulkan: glReadPixels rectangle %d,%d %dx%d is outside the %dx%d frame",
				x, y, width, height, framebufferWidth, framebufferHeight );
		return false;
	}
	const VkFormat framebufferFormat = VK_Exec_DefaultColorFormat();
	const bool bgra = framebufferFormat == VK_FORMAT_B8G8R8A8_UNORM
			|| framebufferFormat == VK_FORMAT_B8G8R8A8_SRGB;
	const bool rgba = framebufferFormat == VK_FORMAT_R8G8B8A8_UNORM
			|| framebufferFormat == VK_FORMAT_R8G8B8A8_SRGB;
	if ( !bgra && !rgba ) {
		common->Warning( "Vulkan: screenshot readback does not support swapchain format %d",
				(int)framebufferFormat );
		return false;
	}
	// Capture the same final pixels that ordinary presentation displays. A
	// failed pass warns and leaves the complete original composition intact.
	(void)VK_DisplayColorMapping_Apply();

	const VkDeviceSize readbackBytes = (VkDeviceSize)width * (VkDeviceSize)height * 4;
	VkBufferCreateInfo bci;
	memset( &bci, 0, sizeof( bci ) );
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = readbackBytes;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

	VkBuffer readbackBuffer = VK_NULL_HANDLE;
	VmaAllocation readbackAllocation = NULL;
	VmaAllocationInfo allocationInfo;
	memset( &allocationInfo, 0, sizeof( allocationInfo ) );
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &readbackBuffer,
			&readbackAllocation, &allocationInfo ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: screenshot readback buffer allocation failed" );
		return false;
	}

	VK_Exec_EndMainRendering();
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );

	VkBufferImageCopy copy;
	memset( &copy, 0, sizeof( copy ) );
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageOffset.x = x;
	copy.imageOffset.y = framebufferHeight - y - height;
	copy.imageExtent.width = (uint32_t)width;
	copy.imageExtent.height = (uint32_t)height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, VK_Exec_DefaultColorImage(),
			VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readbackBuffer, 1, &copy );

	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	const int submittedSlot = vkExec.frameSlot;
	// CaptureRenderToFile deliberately calls R_IssueRenderCommands with
	// R_SubmittedTakingScreenshot() set so the GL backend leaves this crop in the back
	// buffer for the real frame to replace. Presenting here exposes the
	// save-preview crop (normally 320x240) for one frame. Submit it only for
	// the synchronous readback, then resume recording against this acquired
	// swapchain image for the actual frame.
	const bool resumeAfterReadback = R_SubmittedTakingScreenshot();
	R_RendererMetrics_ResetGpuFrameTiming( "Vulkan synchronous screenshot readback" );
	if ( !VK_GuiExecutor_SubmitFrame( !resumeAfterReadback ) ) {
		// Submit may have succeeded before present failed; device loss also
		// does not prove no commands ran. Retire this buffer with the device.
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, readbackBuffer, readbackAllocation );
		return false;
	}
	const VkResult readbackFenceResult = vkWaitForFences( vkCtx.device, 1,
		&vkCtx.frameFences[ submittedSlot ], VK_TRUE, UINT64_MAX );
	if ( readbackFenceResult != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, readbackFenceResult, "readback fence wait" );
		VK_GpuFrameTiming_SubmitFailed( submittedSlot );
		common->Warning( "Vulkan: screenshot readback fence wait failed (%d)",
			static_cast<int>( readbackFenceResult ) );
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, readbackBuffer, readbackAllocation );
		return false;
	}
	vmaInvalidateAllocation( vkCtx.allocator, readbackAllocation, 0, VK_WHOLE_SIZE );

	const byte *source = (const byte *)allocationInfo.pMappedData;
	byte *destination = (byte *)pixels;
	// GL pads rows to dword boundaries, and R_ReadTiledPixels indexes the
	// result with exactly this stride
	const int destinationStride = ( width * components + 3 ) & ~3;
	for ( int row = 0; row < height; row++ ) {
		const byte *sourceRow = source + (size_t)( height - 1 - row ) * (size_t)width * 4;
		byte *destinationRow = destination + (size_t)row * (size_t)destinationStride;
		for ( int column = 0; column < width; column++ ) {
			const byte *sourcePixel = sourceRow + column * 4;
			byte *destinationPixel = destinationRow + column * components;
			destinationPixel[ 0 ] = sourcePixel[ bgra ? 2 : 0 ];
			destinationPixel[ 1 ] = sourcePixel[ 1 ];
			destinationPixel[ 2 ] = sourcePixel[ bgra ? 0 : 2 ];
			if ( components == 4 ) {
				// the swapchain is opaque; a captured alpha of 0 would make the
				// whole shot transparent in any format that keeps the channel
				destinationPixel[ 3 ] = 255;
			}
		}
		if ( destinationStride > width * components ) {
			memset( destinationRow + width * components, 0,
					(size_t)( destinationStride - width * components ) );
		}
	}

	vmaDestroyBuffer( vkCtx.allocator, readbackBuffer, readbackAllocation );
	if ( resumeAfterReadback ) {
		// The slot fence above just retired this command buffer, so every
		// per-slot ring, transient descriptor pool and deferred destroy from
		// the tile or preview crop just read back is free. Reset them before
		// resuming into the same slot (exact BeginFrame parity) so multi-tile
		// captures (e.g., 10240x5760 = 64 tiles) cannot overflow the 4 MiB
		// uniform ring or accumulate per-slot descriptor pools across tiles.
		VK_PBRProbes_BeginFrame( submittedSlot );
		VK_Exec_PrintStencilReadbacks( submittedSlot );
		VK_Exec_ConsumeHDRReadback( submittedSlot );
		VK_ConsumeSavePreview( submittedSlot );
		VK_ConsumeVideoFrames( submittedSlot );
		VK_Device_PollUploadBatch();
		if ( vkCtx.presentationBlocked ) {
			return false;
		}
		VK_Device_FlushDeferredDestroys( submittedSlot );
		VK_ShadowMap_BeginFrame();
		// Compacted/evicted static BLASes in deferredAS[submittedSlot] or deferred pass
		// images/buffers may still be referenced by the peer in-flight slot even after
		// r_rayTracing was toggled back to 0; drain the queue before flushing them.
		if ( ( VK_RayTracing_ActiveMode() > 0 || VK_RayTracing_HasPendingRetirements() )
				&& vkCtx.graphicsQueue != VK_NULL_HANDLE ) {
			const VkResult drained = vkQueueWaitIdle( vkCtx.graphicsQueue );
			if ( drained != VK_SUCCESS ) {
				VK_Device_BlockPresentation( RDP_WAIT_FAILED, drained, "readback ray tracing retirement wait" );
				return false;
			}
		}
		VK_RayTracing_BeginFrame( submittedSlot );
		VK_Ring_MaybeGrowVertexRing( submittedSlot );
		VK_Ring_MaybeGrowIndexRing( submittedSlot );
		if ( vkExec.numRetiredSets[ submittedSlot ] > 0 ) {
			vkFreeDescriptorSets( vkCtx.device, vkExec.descriptorPool,
					(uint32_t)vkExec.numRetiredSets[ submittedSlot ],
					vkExec.retiredSets[ submittedSlot ] );
			vkExec.numRetiredSets[ submittedSlot ] = 0;
		}

		VkCommandBufferBeginInfo cbbi;
		memset( &cbbi, 0, sizeof( cbbi ) );
		cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		// Reset the command buffer and begin recording BEFORE resetting the slot
		// fence: if the command-buffer reset/begin fails, the fence stays
		// signaled so the next BeginFrame's fence wait on this slot cannot
		// deadlock on a fence that will never be submitted.
		VkResult resumed = vkResetCommandBuffer( vkExec.cmd, 0 );
		if ( resumed == VK_SUCCESS ) resumed = vkBeginCommandBuffer( vkExec.cmd, &cbbi );
		if ( resumed != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_RECORD_FAILED, resumed, "readback command resume" );
			return false;
		}
		resumed = vkResetFences( vkCtx.device, 1, &vkCtx.frameFences[ submittedSlot ] );
		if ( resumed != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, resumed, "readback fence reset" );
			return false;
		}
		vkExec.frameOpen = true;
		vkExec.mainScopeOpen = false;
		// The captured composition was submitted and retired above. The clear
		// starts a new composition on this acquired image, with fresh draw state.
		vkExec.displayColorMapped = false;
		vkExec.displayColorVRMapped = 0;
		vkExec.vertexRings[ submittedSlot ].cursor = 0;
		vkExec.indexRings[ submittedSlot ].cursor = 0;
		vkExec.uniformRings[ submittedSlot ].cursor = 0;
		VK_StaticGeo_BeginFrame( submittedSlot );
		VK_Exec_BakedBeginFrame( submittedSlot );
		VK_Exec_PBRBlendBeginFrame( submittedSlot );
		VK_MaterialPrograms_BeginFrame( submittedSlot );
		vkExec.vertexRings[ submittedSlot ].overflowWarned = false;
		vkExec.indexRings[ submittedSlot ].overflowWarned = false;
		vkExec.uniformRings[ submittedSlot ].overflowWarned = false;
		// What is recorded next comes from a new front-end frame: the next tile
		// of a larger-than-window capture (R_ReadTiledPixels), or the real
		// frame after a save-preview crop. Its frame-temp vertex cache
		// recycles the headers these memos are keyed by, so a hit would draw
		// a surface of the frame just read back: animated and deformed entity
		// surfaces of every tile after the first came out as stray bright
		// wedges. Forget the uploads, as opening a frame does.
		memset( vkExec.vertMemo, 0, sizeof( vkExec.vertMemo ) );
		memset( vkExec.idxMemo, 0, sizeof( vkExec.idxMemo ) );
		memset( vkExec.gpuSkinningMemo, 0, sizeof( vkExec.gpuSkinningMemo ) );
		vkSharedGeometryCheckpoint.active = false;
		// The screenshot path explicitly retired this same slot; start a fresh
		// timing epoch for the real frame recorded after the crop.
		VK_GpuFrameTiming_BeginFrame( vkExec.cmd, submittedSlot, backEnd.frameCount );
		const float savedClearAlpha = vkExec.clearColor[ 3 ];
		if ( vkExecVROutputActive && vkExecVROutput.vrTarget == 0 ) {
			vkExec.clearColor[ 3 ] = 0.0f;
		}
		VK_Exec_BeginMainRendering( true );
		vkExec.clearColor[ 3 ] = savedClearAlpha;
	}
	return true;
}

/*
===============================================================================

	HDR display output pass (VK-08)

	VulkanDevice.cpp decides whether the swapchain is HDR10 or scRGB. A frame
	for such a swapchain is composed into this slot's SDR composition image,
	and this pass writes the presented image from it as the frame is
	submitted (shaders/hdr_output.frag): SDR white at the paper-white level,
	the tone-mapped scene's highlights above it.

===============================================================================
*/

// std140 layout of HDROutputBlock in hdr_output.frag
typedef struct vkHDROutputBlock_s {
	float	levels[ 4 ];
	float	mapping[ 4 ];
	float	options[ 4 ];
} vkHDROutputBlock_t;

static struct vkHDROutput_t {
	VkShaderModule		fragModule;
	VkPipeline			pipeline;
	VkFormat			pipelineFormat;
	VkSampler			sampler;
	VkDescriptorSet		sets[ VK_FRAMES_IN_FLIGHT ];
	unsigned int		setGenerations[ VK_FRAMES_IN_FLIGHT ];	// vkCtx.compositionGeneration written
	// the main view as the tone map left it, this frame only
	idImage *			sceneReference;
	int					sceneFrame;
	int					sceneViews;
	bool				warned;
	// rendererVulkanHDROutputCapture: the next presented image, read back
	char				captureFile[ 256 ];
	bool				captureQueued;
	VkBuffer			captureBuffer;
	VmaAllocation		captureAllocation;
	void *				captureMapped;
	// the same frame's SDR composition, written beside the PFM
	VkBuffer			captureSDRBuffer;
	VmaAllocation		captureSDRAllocation;
	void *				captureSDRMapped;
	int					captureWidth, captureHeight;
	VkFormat			captureFormat;
	bool				captureHDR10;
	float				capturePaperWhite, capturePeak;
	bool				captureSceneReference;
	// since the device started
	unsigned int		frames;
	unsigned int		sceneFrames;
} vkHDROut;

bool VK_HDROutput_Active( void ) {
	return vkExec.frameOpen && vkExec.frameHDROutput && !vkExecVROutputActive;
}

void VK_HDROutput_SetSceneReference( idImage *image ) {
	if ( vkHDROut.sceneFrame != backEnd.frameCount ) {
		vkHDROut.sceneFrame = backEnd.frameCount;
		vkHDROut.sceneViews = 0;
	}
	// Two main views (a split or stereo frame) have no single picture the
	// whole window shows, so neither is expanded.
	vkHDROut.sceneViews++;
	vkHDROut.sceneReference = vkHDROut.sceneViews == 1 ? image : NULL;
}

static void VK_HDROutput_Shutdown( void ) {
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		if ( vkHDROut.pipeline != VK_NULL_HANDLE ) {
			vkDestroyPipeline( vkCtx.device, vkHDROut.pipeline, NULL );
		}
		if ( vkHDROut.fragModule != VK_NULL_HANDLE ) {
			vkDestroyShaderModule( vkCtx.device, vkHDROut.fragModule, NULL );
		}
		if ( vkHDROut.sampler != VK_NULL_HANDLE ) {
			vkDestroySampler( vkCtx.device, vkHDROut.sampler, NULL );
		}
		if ( vkHDROut.captureBuffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkHDROut.captureBuffer, vkHDROut.captureAllocation );
		}
		if ( vkHDROut.captureSDRBuffer != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkHDROut.captureSDRBuffer, vkHDROut.captureSDRAllocation );
		}
	}
	// the composition sets go with the executor's descriptor pool
	memset( &vkHDROut, 0, sizeof( vkHDROut ) );
}

// Before a frame records: a pipeline built for another presented format (the
// output moved between HDR10 and scRGB) is destroyed once nothing uses it.
static bool VK_HDROutput_RetirePipeline( void ) {
	if ( vkHDROut.pipeline == VK_NULL_HANDLE || !vkCtx.hdrOutput
			|| vkHDROut.pipelineFormat == vkCtx.presentFormat ) {
		return true;
	}
	const VkResult idle = vkDeviceWaitIdle( vkCtx.device );
	if ( idle != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, idle, "HDR output pipeline retirement" );
		return false;
	}
	vkDestroyPipeline( vkCtx.device, vkHDROut.pipeline, NULL );
	vkHDROut.pipeline = VK_NULL_HANDLE;
	return true;
}

static VkPipeline VK_HDROutput_GetPipeline( void ) {
	if ( vkHDROut.pipeline != VK_NULL_HANDLE ) {
		return vkHDROut.pipeline;
	}
	if ( vkHDROut.fragModule == VK_NULL_HANDLE ) {
		VkShaderModuleCreateInfo info;
		memset( &info, 0, sizeof( info ) );
		info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		info.codeSize = vk_hdr_output_frag_spv_size;
		info.pCode = (const uint32_t *)vk_hdr_output_frag_spv;
		if ( vkCreateShaderModule( vkCtx.device, &info, NULL, &vkHDROut.fragModule ) != VK_SUCCESS ) {
			vkHDROut.fragModule = VK_NULL_HANDLE;
			return VK_NULL_HANDLE;
		}
	}
	if ( vkExec.temporalResolveVertModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	// one colour attachment in the presented format, no depth
	vkPipelineTarget_t target = {};
	target.colorCount = 1;
	target.colorFormats[ 0 ] = vkCtx.presentFormat;
	target.depthFormat = VK_FORMAT_UNDEFINED;
	target.stencilFormat = VK_FORMAT_UNDEFINED;
	target.samples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vkHDROut.pipeline = VK_Exec_CreatePipeline( vkExec.temporalResolveVertModule, vkHDROut.fragModule,
		&vertexInput, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO, VK_Exec_InteractionPipelineLayout(),
		false, false, target );
	vkHDROut.pipelineFormat = vkCtx.presentFormat;
	return vkHDROut.pipeline;
}

// This slot's composition image as a sampled texture. The set is rewritten
// only when a new swapchain brought new composition images, and this slot's
// previous frame has retired by the time its frame opens.
static VkDescriptorSet VK_HDROutput_CompositionSet( int slot ) {
	if ( vkHDROut.sampler == VK_NULL_HANDLE ) {
		VkSamplerCreateInfo sci;
		memset( &sci, 0, sizeof( sci ) );
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.maxLod = 0.0f;
		if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkHDROut.sampler ) != VK_SUCCESS ) {
			vkHDROut.sampler = VK_NULL_HANDLE;
			return VK_NULL_HANDLE;
		}
	}
	if ( vkHDROut.sets[ slot ] == VK_NULL_HANDLE ) {
		VkDescriptorSetAllocateInfo dsai;
		memset( &dsai, 0, sizeof( dsai ) );
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkExec.descriptorPool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &vkExec.setLayout;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, &vkHDROut.sets[ slot ] ) != VK_SUCCESS ) {
			vkHDROut.sets[ slot ] = VK_NULL_HANDLE;
			return VK_NULL_HANDLE;
		}
		vkHDROut.setGenerations[ slot ] = 0;
	}
	if ( vkHDROut.setGenerations[ slot ] != vkCtx.compositionGeneration ) {
		VkDescriptorImageInfo imageInfo;
		memset( &imageInfo, 0, sizeof( imageInfo ) );
		imageInfo.sampler = vkHDROut.sampler;
		imageInfo.imageView = vkCtx.compositionViews[ slot ];
		imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		VkWriteDescriptorSet write;
		memset( &write, 0, sizeof( write ) );
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = vkHDROut.sets[ slot ];
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.pImageInfo = &imageInfo;
		vkUpdateDescriptorSets( vkCtx.device, 1, &write, 0, NULL );
		vkHDROut.setGenerations[ slot ] = vkCtx.compositionGeneration;
	}
	return vkHDROut.sets[ slot ];
}

static void VK_HDROutput_Barrier( VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
		bool acquired = false ) {
	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	VK_Exec_LayoutAccess( oldLayout, barrier.srcStageMask, barrier.srcAccessMask );
	VK_Exec_LayoutAccess( newLayout, barrier.dstStageMask, barrier.dstAccessMask );
	if ( acquired ) {
		// The first use of the acquired image waits where the frame's
		// submission waits on the acquire semaphore.
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		barrier.srcAccessMask = 0;
	}
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;
	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dep );
}

// Records the copy of the just-encoded image for rendererVulkanHDROutputCapture.
// The image is in the colour-attachment layout and stays in it.
static void VK_HDROutput_RecordCapture( VkImage image, bool transferSource, bool sceneReference ) {
	if ( !vkHDROut.captureQueued || vkHDROut.captureBuffer != VK_NULL_HANDLE ) {
		return;
	}
	const int width = (int)vkCtx.swapchainExtent.width, height = (int)vkCtx.swapchainExtent.height;
	const bool half = vkCtx.presentFormat == VK_FORMAT_R16G16B16A16_SFLOAT;
	if ( !transferSource || width < 1 || height < 1 ) {
		common->Warning( "Vulkan: the HDR output capture needs a presented image that can be copied; use a hidden window (r_hiddenWindow 1)" );
		vkHDROut.captureQueued = false;
		return;
	}
	VkBufferCreateInfo bci;
	memset( &bci, 0, sizeof( bci ) );
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = (VkDeviceSize)width * (VkDeviceSize)height * ( half ? 8 : 4 );
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VmaAllocationInfo allocationInfo;
	memset( &allocationInfo, 0, sizeof( allocationInfo ) );
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &vkHDROut.captureBuffer,
			&vkHDROut.captureAllocation, &allocationInfo ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: HDR output capture buffer allocation failed" );
		vkHDROut.captureBuffer = VK_NULL_HANDLE;
		vkHDROut.captureQueued = false;
		return;
	}
	vkHDROut.captureMapped = allocationInfo.pMappedData;
	// The composition this image was written from, so a check compares one
	// frame with itself. Its failure costs only that file.
	bci.size = (VkDeviceSize)width * (VkDeviceSize)height * 4;
	memset( &allocationInfo, 0, sizeof( allocationInfo ) );
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &vkHDROut.captureSDRBuffer,
			&vkHDROut.captureSDRAllocation, &allocationInfo ) != VK_SUCCESS ) {
		vkHDROut.captureSDRBuffer = VK_NULL_HANDLE;
	}
	vkHDROut.captureSDRMapped = allocationInfo.pMappedData;
	vkHDROut.captureWidth = width;
	vkHDROut.captureHeight = height;
	vkHDROut.captureFormat = vkCtx.presentFormat;
	vkHDROut.captureHDR10 = vkCtx.presentColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
	VK_Device_HDROutputLevels( vkHDROut.capturePaperWhite, vkHDROut.capturePeak );
	vkHDROut.captureSceneReference = sceneReference;

	VK_HDROutput_Barrier( image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy copy;
	memset( &copy, 0, sizeof( copy ) );
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = (uint32_t)width;
	copy.imageExtent.height = (uint32_t)height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		vkHDROut.captureBuffer, 1, &copy );
	VK_HDROutput_Barrier( image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	if ( vkHDROut.captureSDRBuffer != VK_NULL_HANDLE ) {
		VK_HDROutput_Barrier( vkExec.frameImage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		vkCmdCopyImageToBuffer( vkExec.cmd, vkExec.frameImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			vkHDROut.captureSDRBuffer, 1, &copy );
		VK_HDROutput_Barrier( vkExec.frameImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	}
}

static float VK_HDROutput_HalfToFloat( unsigned short half ) {
	const unsigned int sign = ( half >> 15 ) & 1u, exponent = ( half >> 10 ) & 0x1fu, mantissa = half & 0x3ffu;
	float value;
	if ( exponent == 0 ) {
		value = ldexpf( (float)mantissa, -24 );
	} else if ( exponent == 31 ) {
		value = mantissa == 0 ? idMath::INFINITY : 0.0f;
	} else {
		value = ldexpf( (float)( mantissa | 0x400u ), (int)exponent - 25 );
	}
	return sign ? -value : value;
}

// ST 2084 code value to nits
static float VK_HDROutput_DecodePQ( float code ) {
	const double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
	const double p = pow( (double)idMath::ClampFloat( 0.0f, 1.0f, code ), 1.0 / m2 );
	const double numerator = p - c1 > 0.0 ? p - c1 : 0.0;
	return (float)( 10000.0 * pow( numerator / ( c2 - c3 * p ), 1.0 / m1 ) );
}

// After the frame carrying the copy was submitted: wait for it, decode the
// presented image to linear Rec. 709 nits and write a bottom-up PFM.
static void VK_HDROutput_FinishCapture( int slot ) {
	if ( vkHDROut.captureBuffer == VK_NULL_HANDLE ) {
		return;
	}
	const int width = vkHDROut.captureWidth, height = vkHDROut.captureHeight;
	bool written = false;
	const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ], VK_TRUE, UINT64_MAX );
	if ( waited != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "HDR output capture fence wait" );
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, vkHDROut.captureBuffer, vkHDROut.captureAllocation );
		vkHDROut.captureBuffer = VK_NULL_HANDLE;
		vkHDROut.captureAllocation = NULL;
		vkHDROut.captureMapped = NULL;
		if ( vkHDROut.captureSDRBuffer != VK_NULL_HANDLE ) {
			VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, vkHDROut.captureSDRBuffer, vkHDROut.captureSDRAllocation );
			vkHDROut.captureSDRBuffer = VK_NULL_HANDLE;
			vkHDROut.captureSDRAllocation = NULL;
		}
		vkHDROut.captureSDRMapped = NULL;
		vkHDROut.captureQueued = false;
		common->Warning( "Vulkan: HDR output capture %s failed (fence wait %d)", vkHDROut.captureFile, (int)waited );
		return;
	}
	if ( vkHDROut.captureMapped != NULL
			&& vmaInvalidateAllocation( vkCtx.allocator, vkHDROut.captureAllocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS ) {
		idTempArray<float> rgb( width * height * 3 );
		float highest = 0.0f;
		for ( int y = 0; y < height; y++ ) {
			// image rows run top-down, PFM rows bottom-up
			float *row = rgb.Ptr() + (size_t)( height - 1 - y ) * width * 3;
			for ( int x = 0; x < width; x++ ) {
				float nits[ 3 ];
				if ( vkHDROut.captureFormat == VK_FORMAT_R16G16B16A16_SFLOAT ) {
					const unsigned short *pixel = (const unsigned short *)vkHDROut.captureMapped + ( (size_t)y * width + x ) * 4;
					for ( int c = 0; c < 3; c++ ) {
						nits[ c ] = VK_HDROutput_HalfToFloat( pixel[ c ] ) * 80.0f;
					}
				} else {
					const unsigned int packed = ( (const unsigned int *)vkHDROut.captureMapped )[ (size_t)y * width + x ];
					const bool blueFirst = vkHDROut.captureFormat == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
					const float low = (float)( packed & 0x3ffu ) / 1023.0f;
					const float mid = (float)( ( packed >> 10 ) & 0x3ffu ) / 1023.0f;
					const float high = (float)( ( packed >> 20 ) & 0x3ffu ) / 1023.0f;
					const float red = VK_HDROutput_DecodePQ( blueFirst ? high : low );
					const float green = VK_HDROutput_DecodePQ( mid );
					const float blue = VK_HDROutput_DecodePQ( blueFirst ? low : high );
					if ( vkHDROut.captureHDR10 ) {
						// Rec. 2020 back to Rec. 709
						nits[ 0 ] = 1.6604910f * red - 0.5876411f * green - 0.0728499f * blue;
						nits[ 1 ] = -0.1245505f * red + 1.1328999f * green - 0.0083494f * blue;
						nits[ 2 ] = -0.0181508f * red - 0.1005789f * green + 1.1187297f * blue;
					} else {
						nits[ 0 ] = red; nits[ 1 ] = green; nits[ 2 ] = blue;
					}
				}
				for ( int c = 0; c < 3; c++ ) {
					row[ x * 3 + c ] = LittleFloat( nits[ c ] );
					highest = Max( highest, nits[ c ] );
				}
			}
		}
		idFile *file = fileSystem->OpenFileWrite( vkHDROut.captureFile );
		if ( file != NULL ) {
			const idStr header = va( "PF\n%d %d\n-1.0\n", width, height );
			const int values = width * height * 3;
			written = file->Write( header.c_str(), header.Length() ) == header.Length()
				&& file->Write( rgb.Ptr(), values * sizeof( float ) ) == (int)( values * sizeof( float ) );
			fileSystem->CloseFile( file );
		}
		if ( written ) {
			common->Printf( "Wrote %s (HDR output, %dx%d linear Rec. 709 nits, %s, paperWhite=%.0f peak=%.0f highest=%.1f sceneReference=%d)\n",
				vkHDROut.captureFile, width, height, vkHDROut.captureHDR10 ? "HDR10" : "scRGB",
				vkHDROut.capturePaperWhite, vkHDROut.capturePeak, highest, vkHDROut.captureSceneReference ? 1 : 0 );
		}
		// <name>_sdr.tga: the composition of the same frame, top row first
		if ( written && vkHDROut.captureSDRMapped != NULL
				&& vmaInvalidateAllocation( vkCtx.allocator, vkHDROut.captureSDRAllocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS ) {
			const bool bgra = vkCtx.swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM || vkCtx.swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB;
			idTempArray<byte> rgba( width * height * 4 );
			const byte *source = (const byte *)vkHDROut.captureSDRMapped;
			for ( int i = 0; i < width * height; i++ ) {
				rgba[ i * 4 + 0 ] = source[ i * 4 + ( bgra ? 2 : 0 ) ];
				rgba[ i * 4 + 1 ] = source[ i * 4 + 1 ];
				rgba[ i * 4 + 2 ] = source[ i * 4 + ( bgra ? 0 : 2 ) ];
				rgba[ i * 4 + 3 ] = 255;
			}
			idStr sdrName( vkHDROut.captureFile );
			sdrName.StripFileExtension();
			sdrName += "_sdr.tga";
			if ( R_WriteTGA( sdrName.c_str(), rgba.Ptr(), width, height ) ) {
				common->Printf( "Wrote %s (the same frame's SDR composition)\n", sdrName.c_str() );
			}
		}
	}
	if ( !written ) {
		common->Warning( "Vulkan: HDR output capture %s failed", vkHDROut.captureFile );
	}
	vmaDestroyBuffer( vkCtx.allocator, vkHDROut.captureBuffer, vkHDROut.captureAllocation );
	vkHDROut.captureBuffer = VK_NULL_HANDLE;
	vkHDROut.captureAllocation = NULL;
	vkHDROut.captureMapped = NULL;
	if ( vkHDROut.captureSDRBuffer != VK_NULL_HANDLE ) {
		vmaDestroyBuffer( vkCtx.allocator, vkHDROut.captureSDRBuffer, vkHDROut.captureSDRAllocation );
		vkHDROut.captureSDRBuffer = VK_NULL_HANDLE;
		vkHDROut.captureSDRAllocation = NULL;
	}
	vkHDROut.captureSDRMapped = NULL;
	vkHDROut.captureQueued = false;
}

bool VK_HDROutput_QueueCapture( const char *fileName ) {
	idStr path( fileName );
	if ( path.Icmpn( "screenshots/", 12 ) != 0 || path.Find( ".." ) >= 0
			|| path.Find( ':' ) >= 0 || path.Find( '\\' ) >= 0 || !path.CheckExtension( ".pfm" )
			|| path.Length() >= (int)sizeof( vkHDROut.captureFile ) ) {
		common->Printf( "rendererVulkanHDROutputCapture: use screenshots/<name>.pfm\n" );
		return false;
	}
	if ( !vkCtx.hdrOutput ) {
		common->Printf( "rendererVulkanHDROutputCapture: HDR output is not active (%s)\n",
			vkCtx.hdrReason != NULL ? vkCtx.hdrReason : "no swapchain" );
		return false;
	}
	if ( vkHDROut.captureQueued ) {
		common->Printf( "rendererVulkanHDROutputCapture: %s is still pending\n", vkHDROut.captureFile );
		return false;
	}
	idStr::Copynz( vkHDROut.captureFile, path.c_str(), sizeof( vkHDROut.captureFile ) );
	vkHDROut.captureQueued = true;
	return true;
}

void VK_HDROutput_PrintInfo( void ) {
	common->Printf( "Vulkan HDR output pass: frames=%u sceneReferenceFrames=%u pipeline=%d\n",
		vkHDROut.frames, vkHDROut.sceneFrames, vkHDROut.pipeline != VK_NULL_HANDLE ? 1 : 0 );
}

/*
====================
VK_HDROutput_Encode

The frame's composition is complete and no rendering scope is open. Writes
the image this frame presents (the acquired swapchain image, or the hidden
window's stand-in) from the composition, and returns it in the
colour-attachment layout. A pass that cannot run presents black and says so
once: the composition's SDR code values are not a picture in an HDR encoding.
====================
*/
static VkImage VK_HDROutput_Encode( void ) {
	const int slot = vkExec.frameSlot;
	const bool presentable = vkExec.framePresentable;
	const VkImage outputImage = presentable ? vkCtx.swapchainImages[ vkExec.swapImageIndex ] : vkCtx.hdrProbeImages[ slot ];
	const VkImageView outputView = presentable ? vkCtx.swapchainViews[ vkExec.swapImageIndex ] : vkCtx.hdrProbeViews[ slot ];
	if ( outputImage == VK_NULL_HANDLE || outputView == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkCommandBuffer cmd = vkExec.cmd;
	vkGpuPhaseScope hdrPhase( cmd, VK_GPU_PHASE_HDR_OUTPUT );
	float paperWhite, peak;
	VK_Device_HDROutputLevels( paperWhite, peak );
	VK_Device_UpdateHDRMetadata();

	// The reference is this frame's or nothing: an old scene must never light
	// a menu or a loading screen.
	idImage *reference = vkHDROut.sceneFrame == backEnd.frameCount && vkHDROut.sceneViews == 1
		&& vkHDROut.sceneReference != NULL && vkHDROut.sceneReference->IsLoaded()
		? vkHDROut.sceneReference : NULL;
	VkDescriptorSet sets[ 2 ];
	sets[ 0 ] = VK_HDROutput_CompositionSet( slot );
	sets[ 1 ] = reference != NULL ? VK_Exec_ImageDescriptor( reference->GetDeviceHandle(), true ) : VK_NULL_HANDLE;
	if ( sets[ 1 ] == VK_NULL_HANDLE ) {
		reference = NULL;
		sets[ 1 ] = globalImages->blackImage != NULL
			? VK_Exec_ImageDescriptor( globalImages->blackImage->GetDeviceHandle(), true ) : VK_NULL_HANDLE;
	}
	if ( reference != NULL ) {
		VK_Exec_TransitionImageForSampling( reference );
	}

	vkHDROutputBlock_t block;
	memset( &block, 0, sizeof( block ) );
	block.levels[ 0 ] = paperWhite;
	block.levels[ 1 ] = peak;
	block.levels[ 2 ] = vkCtx.presentColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? 1.0f : 0.0f;
	block.levels[ 3 ] = r_hdrOutputSDRCurve.GetInteger() == 1 ? 1.0f : 0.0f;
	// The display mapping read the two settings for this frame and normally
	// applied them to the composition already (VK_DisplayColorMapping_Apply);
	// the scene reference takes the same mapping, and a frame that pass could
	// not map is mapped here.
	const bool mappingKnown = vkExec.displayColorGamma > 0.0f;
	block.mapping[ 0 ] = mappingKnown ? vkExec.displayColorBrightness : 1.0f;
	block.mapping[ 1 ] = mappingKnown ? vkExec.displayColorGamma : 1.0f;
	block.mapping[ 2 ] = vkExec.displayColorMapped ? 0.0f : 1.0f;
	block.mapping[ 3 ] = reference != NULL ? 1.0f : 0.0f;
	block.options[ 0 ] = static_cast<float>( idMath::ClampInt( 0, 2, r_hdrOutputCalibration.GetInteger() ) );
	const int uniformOffset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
	const VkPipeline pipeline = VK_HDROutput_GetPipeline();
	const bool ready = pipeline != VK_NULL_HANDLE && uniformOffset >= 0
		&& sets[ 0 ] != VK_NULL_HANDLE && sets[ 1 ] != VK_NULL_HANDLE;
	if ( !ready && !vkHDROut.warned ) {
		vkHDROut.warned = true;
		common->Warning( "Vulkan: the HDR output pass could not run (%s); presenting black. Set r_hdrOutput 0 for SDR output",
			pipeline == VK_NULL_HANDLE ? "pipeline" : uniformOffset < 0 ? "uniforms" : "descriptors" );
	}

	VK_HDROutput_Barrier( vkExec.frameImage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_HDROutput_Barrier( outputImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		presentable );

	VkRenderingAttachmentInfo color;
	memset( &color, 0, sizeof( color ) );
	color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	color.imageView = outputView;
	color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	// every pixel is written; a pass that cannot run leaves the clear
	color.loadOp = ready ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	VkRenderingInfo ri;
	memset( &ri, 0, sizeof( ri ) );
	ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	ri.renderArea.extent = vkCtx.swapchainExtent;
	ri.layerCount = 1;
	ri.colorAttachmentCount = 1;
	ri.pColorAttachments = &color;
	VK_Exec_BeginRenderingTracked( cmd, &ri, "hdr-output" );
	if ( ready ) {
		VkViewport viewport;
		memset( &viewport, 0, sizeof( viewport ) );
		viewport.width = (float)vkCtx.swapchainExtent.width;
		viewport.height = (float)vkCtx.swapchainExtent.height;
		viewport.maxDepth = 1.0f;
		VkRect2D scissor;
		memset( &scissor, 0, sizeof( scissor ) );
		scissor.extent = vkCtx.swapchainExtent;
		vkCmdSetViewport( cmd, 0, 1, &viewport );
		vkCmdSetScissor( cmd, 0, 1, &scissor );
		vkCmdSetDepthTestEnable( cmd, VK_FALSE );
		vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
		vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_ALWAYS );
		vkCmdSetCullMode( cmd, VK_CULL_MODE_NONE );
		vkCmdSetFrontFace( cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );
		vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
		vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
		vkCmdSetStencilTestEnable( cmd, VK_FALSE );
		vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
			VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS );
		vkCmdSetStencilCompareMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
		vkCmdSetStencilWriteMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
		vkCmdSetStencilReference( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 128 );
		if ( vkCtx.depthBoundsSupported ) {
			vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
			vkCmdSetDepthBounds( cmd, 0.0f, 1.0f );
		}
		const VkPipelineLayout layout = VK_Exec_InteractionPipelineLayout();
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, NULL );
		const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
		const uint32_t dynamicOffset = (uint32_t)uniformOffset;
		vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 6, 1, &uniformSet, 1, &dynamicOffset );
		vkCmdDraw( cmd, 3, 1, 0, 0 );
		vkHDROut.frames++;
		if ( reference != NULL ) { vkHDROut.sceneFrames++; }
	}
	vkCmdEndRendering( cmd );

	// The composition returns to the layout the rest of the frame's code
	// expects of the default output.
	VK_HDROutput_Barrier( vkExec.frameImage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	VK_HDROutput_RecordCapture( outputImage, !presentable || vkCtx.swapchainTransferSrc, reference != NULL );
	return outputImage;
}

static bool VK_GuiExecutor_SubmitFrame( bool present ) {
	if ( vkCtx.presentationBlocked || !vkExec.frameOpen ) {
		return false;
	}
	const int slot = vkExec.frameSlot;
	const uint32_t imageIndex = vkExec.swapImageIndex;
	VkCommandBuffer cmd = vkExec.cmd;
	// A hidden window's offscreen frame completes without a presentation.
	const bool presentImage = present && vkExec.framePresentable;
	if ( present ) {
		RB_QueueSavePreview();
		RB_QueueVideoFrame();
	}

	// submit any batched image uploads first: same-queue submission order makes
	// them execute before this frame samples the images, and this frame's fence
	// then covers them for deferred-destroy retirement
	VK_Device_FlushUploadBatch();
	if ( vkCtx.presentationBlocked ) {
		VK_GpuFrameTiming_SubmitFailed( slot );
		vkExec.acquireWaitPending = false; vkExec.frameOpen = false;
		return false;
	}

	VK_Exec_EndMainRendering();
	VK_Exec_TransitionActiveTargetToSampled();

	// HDR display output: the composition is complete, so the image this frame
	// presents is written from it now. A submission that does not present (a
	// capture reading the composition back) leaves the acquired image alone.
	VkImage presentedImage = vkExec.frameImage;
	if ( present && vkExec.frameHDROutput && !vkExec.windowless ) {
		vkDebugLabelScope hdrLabel( cmd, "HDROutput", 0.90f, 0.50f, 0.25f, 1.0f );
		presentedImage = VK_HDROutput_Encode();
	}

	if ( presentImage ) {
		if ( presentedImage == VK_NULL_HANDLE ) {
			VK_GpuFrameTiming_SubmitFailed( slot );
			vkExec.acquireWaitPending = false; vkExec.frameOpen = false;
			VK_Device_BlockPresentation( RDP_RECORD_FAILED, VK_ERROR_UNKNOWN, "HDR output encode produced null image" );
			return false;
		}
		VkImageMemoryBarrier2 toPresent;
		memset( &toPresent, 0, sizeof( toPresent ) );
		toPresent.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		toPresent.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		toPresent.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		toPresent.dstStageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
		toPresent.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		toPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		toPresent.image = presentedImage;
		toPresent.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		toPresent.subresourceRange.levelCount = 1;
		toPresent.subresourceRange.layerCount = 1;
		VkDependencyInfo dep;
		memset( &dep, 0, sizeof( dep ) );
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.imageMemoryBarrierCount = 1;
		dep.pImageMemoryBarriers = &toPresent;
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	VK_GpuFrameTiming_EndFrame( cmd, slot );
	VK_Debug_CloseOpenLabels( cmd );
	const VkResult ended = vkEndCommandBuffer( cmd );
	if ( ended != VK_SUCCESS ) {
		VK_GpuFrameTiming_SubmitFailed( slot );
		vkExec.acquireWaitPending = false; vkExec.frameOpen = false;
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, ended, "frame command end" );
		return false;
	}

	// Flush each ring's host-written prefix once, before the queue submit that
	// consumes it, instead of once per allocation. vmaFlushAllocation rounds to
	// nonCoherentAtomSize and clamps to the allocation, and is a no-op on the
	// HOST_COHERENT memory VMA hands us on desktop.
	if ( !VK_StaticGeo_Flush() ) {
		VK_GpuFrameTiming_SubmitFailed( slot );
		vkExec.acquireWaitPending = false; vkExec.frameOpen = false;
		VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, VK_ERROR_UNKNOWN, "static geometry flush" );
		return false;
	}
	{
		if ( vkExec.vertexRings[ slot ].capacity < VK_VERTEX_RING_BYTES
				&& vkExec.vertexRings[ slot ].cursor > ( vkExec.vertexRings[ slot ].capacity / 4 ) * 3 ) {
			vkExec.vertexRings[ slot ].growRequested = true;
		}
		if ( vkExec.indexRings[ slot ].capacity < VK_INDEX_RING_BYTES
				&& vkExec.indexRings[ slot ].cursor > ( vkExec.indexRings[ slot ].capacity / 4 ) * 3 ) {
			vkExec.indexRings[ slot ].growRequested = true;
		}
		vkRing_t *frameRings[ 3 ] = {
			&vkExec.vertexRings[ slot ], &vkExec.indexRings[ slot ], &vkExec.uniformRings[ slot ] };
		for ( int r = 0; r < 3; r++ ) {
			if ( frameRings[ r ]->mapped != NULL && frameRings[ r ]->cursor > 0 ) {
				const VkResult flushResult = vmaFlushAllocation( vkCtx.allocator,
						frameRings[ r ]->allocation, 0, (VkDeviceSize)frameRings[ r ]->cursor );
				if ( flushResult != VK_SUCCESS ) {
					VK_GpuFrameTiming_SubmitFailed( slot );
					vkExec.acquireWaitPending = false; vkExec.frameOpen = false;
					VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, flushResult, "frame ring flush" );
					return false;
				}
			}
		}
	}

	VkSemaphoreSubmitInfo waitInfo;
	memset( &waitInfo, 0, sizeof( waitInfo ) );
	waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
	waitInfo.semaphore = vkCtx.acquireSemaphores[ slot ];
	waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkSemaphoreSubmitInfo signalInfo;
	memset( &signalInfo, 0, sizeof( signalInfo ) );
	signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
	signalInfo.semaphore = vkCtx.renderFinishedSemaphores[ imageIndex ];
	signalInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	VkCommandBufferSubmitInfo cmdInfo;
	memset( &cmdInfo, 0, sizeof( cmdInfo ) );
	cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
	cmdInfo.commandBuffer = cmd;
	VkSubmitInfo2 si;
	memset( &si, 0, sizeof( si ) );
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
	si.waitSemaphoreInfoCount = vkExec.acquireWaitPending ? 1 : 0;
	si.pWaitSemaphoreInfos = vkExec.acquireWaitPending ? &waitInfo : NULL;
	si.commandBufferInfoCount = 1;
	si.pCommandBufferInfos = &cmdInfo;
	si.signalSemaphoreInfoCount = presentImage ? 1 : 0;
	si.pSignalSemaphoreInfos = presentImage ? &signalInfo : NULL;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.submissions; }
	const unsigned long long queueSubmitBegin = r_rendererMetrics.GetInteger() > 0 ? R_RendererMetrics_CpuClock() : 0;
	const VkResult submitted = vkQueueSubmit2( vkCtx.graphicsQueue, 1, &si, vkCtx.frameFences[ slot ] );
	R_RendererMetrics_EndPresentPhase( RENDERER_PRESENT_SUBMIT, queueSubmitBegin );
	if ( submitted != VK_SUCCESS ) {
		VK_GpuFrameTiming_SubmitFailed( slot );
		VK_Exec_DiscardHDRReadback( slot );
		VK_Exec_DiscardStencilReadbacks( slot );
		// OOM leaves acquisition unconsumed; device loss offers no guarantee
		// about queued work. Do not synthesize a signaled fence or reuse either
		// semaphore. The device latch guards all later waits and acquisitions.
		vkExec.acquireWaitPending = false;
		vkExec.frameOpen = false;
		VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, submitted, "frame submit" );
		return false;
	}
	R_DisplayPresentationSubmitted();
	vkExec.acquireWaitPending = false;
	vkExec.frameOpen = false;
	if ( present ) {
		VK_Exec_PassTraceEndFrame();
	}
	if ( !present ) {
		return true;
	}
	// rendererVulkanHDROutputCapture: this frame carried the copy
	VK_HDROutput_FinishCapture( slot );
	if ( !presentImage ) {
		// Nothing displays a hidden window, so its completed frame is all its
		// presentation is, as a GL swap of a hidden window is.
		R_DisplayPresentationPresented();
		return true;
	}

	VkPresentInfoKHR pi;
	memset( &pi, 0, sizeof( pi ) );
	pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &vkCtx.renderFinishedSemaphores[ imageIndex ];
	pi.swapchainCount = 1;
	pi.pSwapchains = &vkCtx.swapchain;
	pi.pImageIndices = &imageIndex;
	// r_vkPresentTiming: an id the presented-frame waiter can wait on
	const uint64_t presentId = VK_PresentTiming_NextId();
	VkPresentIdKHR presentIds;
	memset( &presentIds, 0, sizeof( presentIds ) );
	if ( presentId != 0 ) {
		presentIds.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
		presentIds.swapchainCount = 1;
		presentIds.pPresentIds = &presentId;
		pi.pNext = &presentIds;
	}
	const VkResult res = vkQueuePresentKHR( vkCtx.graphicsQueue, &pi );
	if ( res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR ) {
		VK_PresentTiming_Presented( presentId );
	}
	if ( res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR ) R_DisplayPresentationPresented();
	else if ( res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_ERROR_SURFACE_LOST_KHR ) R_DisplayPresentationFailed( RDP_PRESENT_FAILED, (int32_t)res );
	else { VK_Device_BlockPresentation( RDP_PRESENT_FAILED, res, "frame present" ); return false; }
	// The frame was submitted whatever the presentation engine said; only the
	// image's display was lost. Report success so callers such as a partial
	// vid_restart do not escalate a resize into a full device restart.
	if ( res == VK_ERROR_SURFACE_LOST_KHR ) {
		(void)VK_Device_RecoverSurface();
	} else if ( res == VK_ERROR_OUT_OF_DATE_KHR ) {
		(void)VK_Device_RecreateSwapchainForReason( VK_RECREATE_PRESENT_OUT_OF_DATE );
	} else if ( res == VK_SUBOPTIMAL_KHR && VK_Device_SurfaceExtentChanged() ) {
		// Some surfaces stay suboptimal at the current size (scaling, rotation);
		// recreating every frame for that would idle the device per frame.
		(void)VK_Device_RecreateSwapchainForReason( VK_RECREATE_PRESENT_SUBOPTIMAL );
	}
	return true;
}

bool VK_GuiExecutor_EndFrameAndPresent( void ) {
	R_RenderThread_Sync( "executor" );
	if ( vkCtx.presentationBlocked ) return false;
	(void)VK_DisplayColorMapping_Apply();
	return VK_GuiExecutor_SubmitFrame( true );
}

/*
====================
Shared surface helpers (2D + world views)
====================
*/

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
/*
====================
VK_Exec_PackedLightIndexesHeadered

Packed MD5R light tris store one emitted-index count per primitive batch
before the actual light-triangle index stream. tri->numIndexes deliberately
excludes those header words. Validate the complete header before treating the
array as headered so the classic flat fallback from R_CreateLightTris remains
usable when the packed builder declined a surface.
====================
*/
static bool VK_Exec_PackedLightIndexesHeadered( const srfTriangles_t *tri,
		const rvMD5RMesh *mesh ) {
	if ( tri == NULL || mesh == NULL || tri->ambientSurface == NULL
			|| tri->indexes == NULL || tri->numIndexes <= 0 ) {
		return false;
	}

	const int numBatches = mesh->primBatches.Num();
	if ( numBatches <= 0 || tri->numIndexes > INT_MAX - numBatches
			|| tri->numAllocedIndices < tri->numIndexes + numBatches ) {
		return false;
	}

	int headerIndexCount = 0;
	for ( int batchIndex = 0 ; batchIndex < numBatches ; batchIndex++ ) {
		const unsigned int encodedCount = tri->indexes[ batchIndex ];
		if ( encodedCount > static_cast<unsigned int>( INT_MAX ) ) {
			return false;
		}
		const int batchIndexCount = static_cast<int>( encodedCount );
		if ( ( batchIndexCount % 3 ) != 0
				|| batchIndexCount > tri->numIndexes - headerIndexCount ) {
			return false;
		}
		headerIndexCount += batchIndexCount;
	}

	return headerIndexCount == tri->numIndexes;
}

/*
====================
VK_Exec_FlattenPackedLightIndexes

The packed light-triangle stream addresses vertices in the source MD5R draw
buffer. Vulkan's compatibility cache concatenates each batch into one
idDrawVert array, so remap the source ranges to that flattened cache.
====================
*/
static bool VK_Exec_FlattenPackedLightIndexes( const srfTriangles_t *tri,
		const rvMD5RMesh *mesh, glIndex_t *flattened ) {
	if ( tri == NULL || mesh == NULL || flattened == NULL
			|| !VK_Exec_PackedLightIndexesHeadered( tri, mesh ) ) {
		return false;
	}

	const int numBatches = mesh->primBatches.Num();
	const glIndex_t *batchHeader = tri->indexes;
	const glIndex_t *batchIndexes = tri->indexes + numBatches;
	int destVertexBase = 0;
	int destIndexBase = 0;

	for ( int batchIndex = 0 ; batchIndex < numBatches ; batchIndex++ ) {
		const rvMD5RPrimBatch &batch = mesh->primBatches[ batchIndex ];
		const int batchIndexCount = static_cast<int>( batchHeader[ batchIndex ] );
		if ( !batch.hasDrawGeoSpec
				|| batch.drawGeoSpec.vertexStart < 0
				|| batch.drawGeoSpec.vertexCount < 0
				|| batch.drawGeoSpec.vertexCount > tri->numVerts - destVertexBase ) {
			return false;
		}

		const int sourceVertexStart = batch.drawGeoSpec.vertexStart;
		if ( batch.drawGeoSpec.vertexCount > INT_MAX - sourceVertexStart ) {
			return false;
		}
		const int sourceVertexEnd = sourceVertexStart + batch.drawGeoSpec.vertexCount;
		for ( int index = 0 ; index < batchIndexCount ; index++ ) {
			const unsigned int encodedIndex = batchIndexes[ index ];
			if ( encodedIndex > static_cast<unsigned int>( INT_MAX ) ) {
				return false;
			}
			const int sourceIndex = static_cast<int>( encodedIndex );
			if ( sourceIndex < sourceVertexStart || sourceIndex >= sourceVertexEnd ) {
				return false;
			}
			flattened[ destIndexBase + index ] = static_cast<glIndex_t>(
					destVertexBase + sourceIndex - sourceVertexStart );
		}

		batchIndexes += batchIndexCount;
		destIndexBase += batchIndexCount;
		destVertexBase += batch.drawGeoSpec.vertexCount;
	}

	return destIndexBase == tri->numIndexes && destVertexBase == tri->numVerts;
}

/*
====================
VK_Exec_FlattenPackedAmbientIndexes

Frame-temp packed caster caches can be vertex-only when the legacy
r_useIndexBuffers cvar is disabled. Reconstruct the full ambient index stream
directly from the decoded MD5R draw buffer in that case.
====================
*/
static bool VK_Exec_FlattenPackedAmbientIndexes( const srfTriangles_t *tri,
		const rvMD5RMesh *mesh, glIndex_t *flattened ) {
	if ( tri == NULL || mesh == NULL || flattened == NULL
			|| tri->ambientSurface != NULL ) {
		return false;
	}

	const rvMD5RIndexBufferDesc *drawIndexBuffer =
			R_MD5R_GetDrawIndexBufferForTri( tri );
	if ( drawIndexBuffer == NULL || drawIndexBuffer->numIndices <= 0
			|| drawIndexBuffer->indices.Num() != drawIndexBuffer->numIndices ) {
		return false;
	}

	int destVertexBase = 0;
	int destIndexBase = 0;
	for ( int batchIndex = 0 ; batchIndex < mesh->primBatches.Num() ; batchIndex++ ) {
		const rvMD5RPrimBatch &batch = mesh->primBatches[ batchIndex ];
		if ( !batch.hasDrawGeoSpec
				|| batch.drawGeoSpec.vertexStart < 0
				|| batch.drawGeoSpec.vertexCount < 0
				|| batch.drawGeoSpec.primitiveCount < 0
				|| batch.drawGeoSpec.primitiveCount > INT_MAX / 3 ) {
			return false;
		}

		const int batchIndexCount = batch.drawGeoSpec.primitiveCount * 3;
		if ( batch.drawGeoSpec.indexStart < 0
				|| batchIndexCount > drawIndexBuffer->numIndices - batch.drawGeoSpec.indexStart
				|| batchIndexCount > tri->numIndexes - destIndexBase
				|| batch.drawGeoSpec.vertexCount > tri->numVerts - destVertexBase ) {
			return false;
		}

		const int sourceVertexStart = batch.drawGeoSpec.vertexStart;
		if ( batch.drawGeoSpec.vertexCount > INT_MAX - sourceVertexStart ) {
			return false;
		}
		const int sourceVertexEnd = sourceVertexStart + batch.drawGeoSpec.vertexCount;
		const glIndex_t *source =
				drawIndexBuffer->indices.Ptr() + batch.drawGeoSpec.indexStart;
		for ( int index = 0 ; index < batchIndexCount ; index++ ) {
			const unsigned int encodedIndex = source[ index ];
			if ( encodedIndex > static_cast<unsigned int>( INT_MAX ) ) {
				return false;
			}
			const int sourceIndex = static_cast<int>( encodedIndex );
			if ( sourceIndex < sourceVertexStart || sourceIndex >= sourceVertexEnd ) {
				return false;
			}
			flattened[ destIndexBase + index ] = static_cast<glIndex_t>(
					destVertexBase + sourceIndex - sourceVertexStart );
		}

		destVertexBase += batch.drawGeoSpec.vertexCount;
		destIndexBase += batchIndexCount;
	}

	return destVertexBase == tri->numVerts && destIndexBase == tri->numIndexes;
}
#endif

static int VK_GpuSkinning_FindMemo( const void *ambientKey, bool reserve,
		bool &existing ) {
	existing = false;
	if ( ambientKey == NULL ) {
		return -1;
	}
	const unsigned int first = static_cast<unsigned int>(
			( reinterpret_cast<uintptr_t>( ambientKey ) >> 4 )
			& ( VK_GPU_SKINNING_MEMO_SIZE - 1 ) );
	for ( int probe = 0; probe < VK_GPU_SKINNING_MEMO_SIZE; ++probe ) {
		const int index = static_cast<int>( ( first + static_cast<unsigned int>( probe ) )
				& ( VK_GPU_SKINNING_MEMO_SIZE - 1 ) );
		vkGpuSkinningMemo_t &memo = vkExec.gpuSkinningMemo[ index ];
		if ( memo.ambientKey == ambientKey ) {
			existing = true;
			return index;
		}
		if ( memo.ambientKey == NULL ) {
			if ( reserve ) {
				memo.ambientKey = ambientKey;
				memo.vertexOffset = -1;
			}
			return index;
		}
	}
	return -1;
}

/*
====================
VK_GpuSkinning_DispatchView

The front end cannot dispatch while building dynamic models, so Vulkan keeps
its CPU ambient cache as a correctness fallback. Immediately before a 3D view
starts issuing caller state, gather each unique eligible surface, interrupt
the active dynamic-rendering scope once, and materialize ordinary idDrawVert
output in the frame vertex ring. The ambient-cache handle remains the draw
memo key, so depth, interactions, ambient passes, shadow maps, subviews, and
view models all consume the same result without learning a skinning ABI.
====================
*/
static bool VK_GpuSkinning_DispatchView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->drawSurfs == NULL || viewDef->numDrawSurfs <= 0
			|| !r_gpuSkinning.GetBool() || !vkGpuSkinningBackendRequested
			|| !vkExec.gpuSkinningAvailable || !vkExec.frameOpen
			|| !vkExec.mainScopeOpen || vkExec.cmd == VK_NULL_HANDLE
			|| vkExec.frameSlot < 0 || vkExec.frameSlot >= VK_FRAMES_IN_FLIGHT ) {
		return true;
	}

	const int slot = vkExec.frameSlot;
	vkRing_t &ring = vkExec.vertexRings[ slot ];
	const VkDeviceSize nonCoherentAtomSize =
			vkCtx.deviceProperties.limits.nonCoherentAtomSize;
	if ( nonCoherentAtomSize == 0 || nonCoherentAtomSize > static_cast<VkDeviceSize>( INT_MAX )
			|| ( nonCoherentAtomSize & ( nonCoherentAtomSize - 1 ) ) != 0 ) {
		R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_BACKEND_UNAVAILABLE );
		return true;
	}
	const int deviceWriteAlignment = Max( 64, static_cast<int>( nonCoherentAtomSize ) );
	idTempArray<vkGpuSkinningDispatch_t> dispatches(
			static_cast<unsigned int>( viewDef->numDrawSurfs ) );
	int dispatchCount = 0;
	int firstHostWrite = INT_MAX;
	int lastHostWrite = 0;
	int firstOutput = INT_MAX;
	int lastOutput = 0;

	drawSurf_t **drawSurfs = reinterpret_cast<drawSurf_t **>( viewDef->drawSurfs );
	for ( int surfNum = 0; surfNum < viewDef->numDrawSurfs; ++surfNum ) {
		const drawSurf_t *drawSurf = drawSurfs[ surfNum ];
		const srfTriangles_t *tri = drawSurf != NULL ? drawSurf->geo : NULL;
		if ( tri == NULL || tri->ambientCache == NULL || tri->numVerts <= 0
				|| !R_GpuSkinning_IsCandidate( tri ) ) {
			continue;
		}
		bool existing = false;
		if ( VK_GpuSkinning_FindMemo( tri->ambientCache, false, existing ) < 0 ) {
			R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_BACKEND_UNAVAILABLE );
			vkExec.gpuSkinningMemoFallbacks++;
			continue;
		}
		if ( existing ) {
			continue;
		}

		gpuSkinningSurface_t surface;
		if ( !R_GpuSkinning_GetSurface( tri, surface ) ) {
			R_GpuSkinning_RecordFallback( surface.fallbackReason );
			vkExec.gpuSkinningValidationFallbacks++;
			continue;
		}
		const gpuSkinningFallbackReason_t validation =
				R_GpuSkinning_ValidateSurface( surface );
		if ( validation != GPU_SKINNING_FALLBACK_NONE
				|| surface.fallbackReason != GPU_SKINNING_FALLBACK_NONE
				|| surface.numVerts != tri->numVerts
				|| surface.palette.matrixStrideFloats != GPU_SKINNING_JOINT_FLOATS ) {
			const gpuSkinningFallbackReason_t reason =
					validation != GPU_SKINNING_FALLBACK_NONE ? validation
					: ( surface.fallbackReason != GPU_SKINNING_FALLBACK_NONE
						? surface.fallbackReason
						: ( surface.numVerts != tri->numVerts
							? GPU_SKINNING_FALLBACK_VERTEX_COUNT
							: GPU_SKINNING_FALLBACK_STALE_PALETTE ) );
			R_GpuSkinning_RecordFallback( reason );
			vkExec.gpuSkinningValidationFallbacks++;
			continue;
		}

		const size_t sourceBytes = static_cast<size_t>( surface.numVerts )
				* sizeof( idDrawVert );
		const size_t skinBytes = static_cast<size_t>( surface.numVerts )
				* sizeof( gpuSkinningVertex_t );
		const size_t jointBytes = static_cast<size_t>( surface.palette.numJoints )
				* GPU_SKINNING_JOINT_FLOATS * sizeof( float );
		if ( sourceBytes == 0 || sourceBytes > static_cast<size_t>( INT_MAX )
				|| skinBytes == 0 || skinBytes > static_cast<size_t>( INT_MAX )
				|| jointBytes == 0 || jointBytes > static_cast<size_t>( INT_MAX ) ) {
			R_GpuSkinning_RecordFallback( sourceBytes == 0
					|| sourceBytes > static_cast<size_t>( INT_MAX )
					|| skinBytes == 0 || skinBytes > static_cast<size_t>( INT_MAX )
						? GPU_SKINNING_FALLBACK_VERTEX_COUNT
						: GPU_SKINNING_FALLBACK_JOINT_COUNT );
			vkExec.gpuSkinningValidationFallbacks++;
			continue;
		}
		const size_t deviceWriteMask = static_cast<size_t>( deviceWriteAlignment - 1 );
		if ( sourceBytes > static_cast<size_t>( INT_MAX ) - deviceWriteMask ) {
			R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_VERTEX_COUNT );
			vkExec.gpuSkinningValidationFallbacks++;
			continue;
		}
		const size_t outputReserveBytes = ( sourceBytes + deviceWriteMask )
				& ~deviceWriteMask;
		const uint32_t groupCount = static_cast<uint32_t>(
				( surface.numVerts + VK_GPU_SKINNING_WORKGROUP_SIZE - 1 )
				/ VK_GPU_SKINNING_WORKGROUP_SIZE );
		if ( groupCount == 0
				|| groupCount > vkCtx.deviceProperties.limits.maxComputeWorkGroupCount[ 0 ] ) {
			R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_VERTEX_COUNT );
			vkExec.gpuSkinningValidationFallbacks++;
			continue;
		}

		const int savedCursor = ring.cursor;
		const int sourceOffset = VK_Ring_Alloc( ring, surface.bindPoseVerts,
				sourceBytes, 64 );
		const int skinOffset = sourceOffset >= 0
				? VK_Ring_Alloc( ring, surface.skinVerts, skinBytes, 16 ) : -1;
		const int jointOffset = skinOffset >= 0
				? VK_Ring_Alloc( ring, surface.palette.matrices, jointBytes, 16 ) : -1;
		const int outputOffset = jointOffset >= 0
				? VK_Ring_Reserve( ring, outputReserveBytes,
						deviceWriteAlignment ) : -1;
		if ( sourceOffset < 0 || skinOffset < 0 || jointOffset < 0 || outputOffset < 0 ) {
			ring.cursor = savedCursor;
			R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_PALETTE_ALLOCATION );
			vkExec.gpuSkinningRingFallbacks++;
			continue;
		}
		bool insertedExisting = false;
		const int memoIndex = VK_GpuSkinning_FindMemo(
				tri->ambientCache, true, insertedExisting );
		if ( memoIndex < 0 || insertedExisting ) {
			ring.cursor = savedCursor;
			R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_BACKEND_UNAVAILABLE );
			vkExec.gpuSkinningMemoFallbacks++;
			continue;
		}

		vkGpuSkinningDispatch_t &dispatch = dispatches[ dispatchCount++ ];
		dispatch.memoIndex = memoIndex;
		dispatch.sourceOffset = sourceOffset;
		dispatch.skinOffset = skinOffset;
		dispatch.jointOffset = jointOffset;
		dispatch.outputOffset = outputOffset;
		dispatch.sourceBytes = static_cast<int>( sourceBytes );
		dispatch.skinBytes = static_cast<int>( skinBytes );
		dispatch.jointBytes = static_cast<int>( jointBytes );
		dispatch.outputBytes = static_cast<int>( sourceBytes );
		dispatch.vertexCount = static_cast<uint32_t>( surface.numVerts );
		dispatch.jointCount = static_cast<uint32_t>( surface.palette.numJoints );
		firstHostWrite = Min( firstHostWrite, sourceOffset );
		lastHostWrite = Max( lastHostWrite, jointOffset + dispatch.jointBytes );
		firstOutput = Min( firstOutput, outputOffset );
		lastOutput = Max( lastOutput, outputOffset + dispatch.outputBytes );
	}

	if ( dispatchCount == 0 ) {
		return true;
	}

	VK_Exec_EndMainRendering();

	VkBufferMemoryBarrier2 hostToCompute;
	memset( &hostToCompute, 0, sizeof( hostToCompute ) );
	hostToCompute.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	hostToCompute.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	hostToCompute.srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT;
	hostToCompute.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	hostToCompute.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
	hostToCompute.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	hostToCompute.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	hostToCompute.buffer = ring.buffer;
	hostToCompute.offset = static_cast<VkDeviceSize>( firstHostWrite );
	hostToCompute.size = static_cast<VkDeviceSize>( lastHostWrite - firstHostWrite );
	VkDependencyInfo dependency;
	memset( &dependency, 0, sizeof( dependency ) );
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &hostToCompute;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );

	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
			vkExec.gpuSkinningPipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
			vkExec.gpuSkinningPipelineLayout, 0, 1,
			&vkExec.gpuSkinningSets[ slot ], 0, NULL );
	for ( int dispatchIndex = 0; dispatchIndex < dispatchCount; ++dispatchIndex ) {
		const vkGpuSkinningDispatch_t &dispatch = dispatches[ dispatchIndex ];
		vkGpuSkinningPushConstants_t push;
		push.sourceWordOffset = static_cast<uint32_t>( dispatch.sourceOffset / 4 );
		push.skinWordOffset = static_cast<uint32_t>( dispatch.skinOffset / 4 );
		push.jointWordOffset = static_cast<uint32_t>( dispatch.jointOffset / 4 );
		push.outputWordOffset = static_cast<uint32_t>( dispatch.outputOffset / 4 );
		push.vertexCount = dispatch.vertexCount;
		push.jointCount = dispatch.jointCount;
		vkCmdPushConstants( vkExec.cmd, vkExec.gpuSkinningPipelineLayout,
				VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( push ), &push );
		vkCmdDispatch( vkExec.cmd,
				( dispatch.vertexCount + VK_GPU_SKINNING_WORKGROUP_SIZE - 1 )
				/ VK_GPU_SKINNING_WORKGROUP_SIZE, 1, 1 );
	}

	VkBufferMemoryBarrier2 computeToVertex;
	memset( &computeToVertex, 0, sizeof( computeToVertex ) );
	computeToVertex.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	computeToVertex.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
	computeToVertex.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
	computeToVertex.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
	computeToVertex.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
	computeToVertex.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	computeToVertex.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	computeToVertex.buffer = ring.buffer;
	computeToVertex.offset = static_cast<VkDeviceSize>( firstOutput );
	computeToVertex.size = static_cast<VkDeviceSize>( lastOutput - firstOutput );
	dependency.pBufferMemoryBarriers = &computeToVertex;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );

	if ( !VK_Exec_BeginMainRendering( false ) ) {
		for ( int dispatchIndex = 0; dispatchIndex < dispatchCount; ++dispatchIndex ) {
			R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_BACKEND_UNAVAILABLE );
		}
		common->Warning( "Vulkan: GPU skinning could not resume main rendering; view skipped" );
		return false;
	}

	for ( int dispatchIndex = 0; dispatchIndex < dispatchCount; ++dispatchIndex ) {
		const vkGpuSkinningDispatch_t &dispatch = dispatches[ dispatchIndex ];
		vkExec.gpuSkinningMemo[ dispatch.memoIndex ].vertexOffset = dispatch.outputOffset;
		vkExec.gpuSkinningDispatches++;
		vkExec.gpuSkinningVertices += dispatch.vertexCount;
		R_GpuSkinning_RecordBackendPrepared(
				static_cast<int>( dispatch.vertexCount ),
				static_cast<int>( dispatch.jointCount ),
				static_cast<uint64>( dispatch.jointBytes ) );
	}

	static bool loggedFirstDispatch = false;
	if ( !loggedFirstDispatch ) {
		loggedFirstDispatch = true;
		common->Printf( "Vulkan: GPU skinning dispatched %d surfaces (%llu vertices)\n",
			dispatchCount, static_cast<unsigned long long>( vkExec.gpuSkinningVertices ) );
	}
	return true;
}

static bool VK_Exec_CPUCacheValid( const vertCache_t *cache,
		const bool indexBuffer, const size_t requiredBytes );

/*
====================
VK_GpuSkinning_RepairDeferredSurface

The front end skipped the normal/tangent derivation of a surface it handed to
the compute pass. When that pass did not produce its stream, finish the
complete CPU stream the front end would otherwise have built, before any draw
of this view reads it, and retire any ring copy of the incomplete one.
====================
*/
static void VK_GpuSkinning_RepairDeferredSurface( srfTriangles_t *tri ) {
	tri->gpuSkinningDeferred = false;
	vkExec.gpuSkinningDeferredRepairs++;
	if ( tri->verts == NULL || tri->numVerts <= 0 ) {
		return;
	}
	if ( !tri->tangentsCalculated ) {
		R_DeriveTangents( tri );
	}
	const size_t vertexBytes = static_cast<size_t>( tri->numVerts ) * sizeof( idDrawVert );
	if ( !VK_Exec_CPUCacheValid( tri->ambientCache, false, vertexBytes ) ) {
		return;
	}
	VK_StaticGeo_Forget( tri->ambientCache );
	memcpy( vertexCache.Position( tri->ambientCache ), tri->verts, vertexBytes );
	const unsigned int memoIndex = VK_TriMemo_Index( tri->ambientCache );
	if ( vkExec.vertMemo[ memoIndex ].vertKey == tri->ambientCache ) {
		vkExec.vertMemo[ memoIndex ].vertKey = NULL;
	}
}

static void VK_GpuSkinning_RepairDeferredGeometry( const srfTriangles_t *geo ) {
	if ( geo == NULL ) {
		return;
	}
	// light-tris chains share their ambient surface's vertex stream
	srfTriangles_t *tri = const_cast<srfTriangles_t *>(
			geo->ambientSurface != NULL ? geo->ambientSurface : geo );
	if ( !tri->gpuSkinningDeferred ) {
		return;
	}
	bool existing = false;
	const int memoIndex = VK_GpuSkinning_FindMemo( tri->ambientCache, false, existing );
	if ( existing && memoIndex >= 0
			&& vkExec.gpuSkinningMemo[ memoIndex ].vertexOffset >= 0 ) {
		return;
	}
	VK_GpuSkinning_RepairDeferredSurface( tri );
}

/*
====================
VK_GpuSkinning_RepairDeferredView

Every lit or ambient draw of the view reaches its vertex stream through the
view's surface list or a light's interaction chains (a deformed copy replaces
its source in the former, so the source is only reachable through the
latter). Shadow-map casters read positions alone, which a deferred stream
already holds.
====================
*/
static void VK_GpuSkinning_RepairDeferredView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || !vkGpuSkinningEverDeferred ) {
		return;
	}
	if ( viewDef->drawSurfs != NULL ) {
		for ( int surfNum = 0; surfNum < viewDef->numDrawSurfs; ++surfNum ) {
			const drawSurf_t *drawSurf = viewDef->drawSurfs[ surfNum ];
			VK_GpuSkinning_RepairDeferredGeometry( drawSurf != NULL ? drawSurf->geo : NULL );
		}
	}
	for ( const viewLight_t *vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
		const drawSurf_t *chains[ 3 ] = {
			vLight->localInteractions, vLight->globalInteractions,
			vLight->translucentInteractions
		};
		for ( int chain = 0; chain < 3; ++chain ) {
			for ( const drawSurf_t *surf = chains[ chain ]; surf != NULL; surf = surf->nextOnLight ) {
				VK_GpuSkinning_RepairDeferredGeometry( surf->geo );
			}
		}
	}
}

/*
====================
VK_GpuSkinning_PrepareView

Dispatch the view's eligible surfaces, then complete on the CPU every deferred
surface the dispatch did not cover (disabled, unavailable, out of ring or memo
space, or refused validation). False means the view must be skipped.
====================
*/
static bool VK_GpuSkinning_PrepareView( const viewDef_t *viewDef ) {
	if ( !VK_GpuSkinning_DispatchView( viewDef ) ) {
		return false;
	}
	VK_GpuSkinning_RepairDeferredView( viewDef );
	return true;
}

bool VK_Exec_GetGpuSkinnedVertices( const srfTriangles_t *tri, int slot,
		VkBuffer &outBuffer, uint32_t &outByteOffset, uint32_t &outRingGen ) {
	outBuffer = VK_NULL_HANDLE;
	outByteOffset = 0u;
	outRingGen = 0u;
	if ( tri == NULL || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT || slot != vkExec.frameSlot ) {
		return false;
	}
	const srfTriangles_t *src = ( tri->ambientSurface != NULL ) ? tri->ambientSurface : tri;
	if ( src->ambientCache == NULL ) {
		return false;
	}
	bool existing = false;
	const int memoIndex = VK_GpuSkinning_FindMemo( src->ambientCache, false, existing );
	if ( !existing || memoIndex < 0 || vkExec.gpuSkinningMemo[ memoIndex ].vertexOffset < 0 ) {
		return false;
	}
	const VkBuffer ringBuf = vkExec.vertexRings[ slot ].buffer;
	if ( ringBuf == VK_NULL_HANDLE ) {
		return false;
	}
	outBuffer = ringBuf;
	outByteOffset = static_cast<uint32_t>( vkExec.gpuSkinningMemo[ memoIndex ].vertexOffset );
	outRingGen = vkExec.vertexRings[ slot ].generation;
	return true;
}

// Memoized ring upload: the depth fill and both ambient walks visit the same
// tris, so a hit retains the existing offsets without re-copying. Binding is
// deliberately separate so speculative shared-domain preflight records no
// graphics state. The same upload path also serves the
// interaction pass, where the light-tris chains carry their own index
// subset over the shared ambient vertex cache (distinct idxKey, so memo
// entries never alias across the subsets).
static bool VK_Exec_CPUCacheValid( const vertCache_t *cache,
		const bool indexBuffer, const size_t requiredBytes ) {
	return cache != NULL && requiredBytes > 0
		&& requiredBytes <= static_cast<size_t>( INT_MAX )
		&& cache->tag != TAG_FREE
		&& cache->indexBuffer == indexBuffer && cache->offset >= 0
		&& cache->size >= static_cast<int>( requiredBytes )
		&& cache->vbo == 0 && cache->virtMem != NULL;
}

static bool VK_Exec_UploadTriGeometry( int slot, const srfTriangles_t *tri,
		int &vertexOffset, int &indexOffset ) {
	vertexOffset = -1;
	indexOffset = -1;
	if ( tri == NULL || tri->ambientCache == NULL
			|| tri->numVerts <= 0 || tri->numIndexes <= 0
			|| slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return false;
	}
	const size_t vertexBytes = static_cast<size_t>( tri->numVerts )
		* sizeof( idDrawVert );
	const size_t exactIndexBytes = static_cast<size_t>( tri->numIndexes ) * sizeof( glIndex_t );
	if ( !VK_Exec_CPUCacheValid( tri->ambientCache, false, vertexBytes )
			|| ( tri->indexes == NULL && tri->indexCache != NULL
				&& !VK_Exec_CPUCacheValid( tri->indexCache, true,
					exactIndexBytes ) ) ) {
		return false;
	}

	const void *vertKey = tri->ambientCache;
	const void *idxKey = tri->indexes != NULL
			? static_cast<const void *>( tri->indexes )
			: ( tri->indexCache != NULL
				? static_cast<const void *>( tri->indexCache )
				: static_cast<const void *>( tri ) );
	// GUI cache headers can be recycled during screen updates while this
	// presentation is still open. A pointer-only memo can then supply an old
	// quad (and freeze it into a retained target). Each 2D surface uploads once
	// before its stages, so it needs no world depth/light-pass reuse.
	const bool freshGui = backEnd.viewDef != NULL && backEnd.viewDef->viewEntitys == NULL;

	// independent vert/index memos: light-tris chains carry their own index
	// subset over the SHARED ambient vertex array, so a combined memo would
	// re-upload the full vertex payload once per light per surface.
	// 2D GUI draws always stream fresh data and skip memo probes/writes.
	if ( freshGui ) {
		const idDrawVert *verts = (const idDrawVert *)vertexCache.Position( tri->ambientCache );
		vertexOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], verts,
				static_cast<size_t>( tri->numVerts ) * sizeof( idDrawVert ), 64 );
		if ( vertexOffset < 0 ) {
			return false;
		}
		if ( r_vkResourceProfile.GetBool() ) {
			vkResourceProfile.vertexStreamBytes += vertexBytes;
		}
		if ( tri->indexes != NULL ) {
			indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ], tri->indexes, exactIndexBytes, 4 );
		} else if ( VK_Exec_CPUCacheValid( tri->indexCache, true, exactIndexBytes ) ) {
			const glIndex_t *cachedIndexes =
					static_cast<const glIndex_t *>( vertexCache.Position( tri->indexCache ) );
			indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ], cachedIndexes, exactIndexBytes, 4 );
		} else {
			return false;
		}
		if ( indexOffset < 0 ) {
			return false;
		}
		if ( r_vkResourceProfile.GetBool() ) {
			vkResourceProfile.indexBytes += exactIndexBytes;
		}
		return true;
	}
	{
		bool gpuMemoExisting = false;
		const int gpuMemoIndex = VK_GpuSkinning_FindMemo(
				vertKey, false, gpuMemoExisting );
		if ( gpuMemoExisting && gpuMemoIndex >= 0
				&& vkExec.gpuSkinningMemo[ gpuMemoIndex ].vertexOffset >= 0 ) {
			vertexOffset = vkExec.gpuSkinningMemo[ gpuMemoIndex ].vertexOffset;
		} else {
			const unsigned int memoIndex = VK_TriMemo_Index( vertKey );
			vkVertUpload_t &memo = vkExec.vertMemo[ memoIndex ];
			if ( memo.vertKey == vertKey && vertKey != NULL ) {
				vertexOffset = memo.vertexOffset;
			} else {
				// A stream that outlives its frame is drawn from its resident
				// copy; everything else is copied into this frame's ring.
				vertexOffset = VK_StaticGeo_VertexOffset( tri, vertexBytes );
				if ( vertexOffset < 0 ) {
					const idDrawVert *verts = (const idDrawVert *)vertexCache.Position( tri->ambientCache );
					vertexOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], verts,
						static_cast<size_t>( tri->numVerts ) * sizeof( idDrawVert ), 64 );
					if ( vertexOffset >= 0 && r_vkResourceProfile.GetBool() ) {
						vkResourceProfile.vertexStreamBytes += vertexBytes;
						// a light interaction draws its subset over the surface it lights
						const srfTriangles_t *owner = tri->ambientSurface != NULL ? tri->ambientSurface : tri;
						if ( owner->deformedSurface ) {
							vkResourceProfile.deformedVertexBytes += vertexBytes;
						}
					}
				}
				if ( vertexOffset < 0 ) {
					return false;
				}
				if ( vertKey != NULL ) {
					memo.vertKey = vertKey;
					memo.vertexOffset = vertexOffset;
				}
			}
		}
	}
	{
		const unsigned int memoIndex = VK_TriMemo_Index( idxKey );
		vkIdxUpload_t &memo = vkExec.idxMemo[ memoIndex ];
		if ( memo.idxKey == idxKey && idxKey != NULL ) {
			indexOffset = memo.indexOffset;
		} else {
			// No size test here: a list larger than the frame ring can still be
			// drawn from its resident copy, and VK_Ring_Alloc refuses and reports
			// one it cannot hold.
			const size_t indexBytes = exactIndexBytes;

			const glIndex_t *indexSource = tri->indexes;
			bool residentIndexes = false;
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
			const rvMD5RMesh *packedMesh = R_MD5R_GetMeshForTri( tri );
			const bool headeredLightIndexes =
					VK_Exec_PackedLightIndexesHeadered( tri, packedMesh );
			const bool rebuildPackedAmbientIndexes =
					indexSource == NULL && tri->indexCache == NULL
					&& packedMesh != NULL && tri->ambientSurface == NULL;
			if ( headeredLightIndexes || rebuildPackedAmbientIndexes ) {
				idTempArray<glIndex_t> flattened(
						static_cast<unsigned int>( tri->numIndexes ) );
				const bool flattenedOK = headeredLightIndexes
						? VK_Exec_FlattenPackedLightIndexes( tri, packedMesh,
								flattened.Ptr() )
						: VK_Exec_FlattenPackedAmbientIndexes( tri, packedMesh,
								flattened.Ptr() );
				if ( !flattenedOK ) {
					return false;
				}
				indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ],
						flattened.Ptr(), indexBytes, 4 );
			} else
#endif
			if ( indexSource != NULL ) {
				// The list a surface draws itself with is resident beside its
				// resident vertex stream, and a lasting interaction's list under
				// the block the front end gave it; every other list is copied
				// into the ring.
				if ( !freshGui && ( vertexOffset & VK_STATIC_GEO_FLAG ) != 0 ) {
					indexOffset = VK_StaticGeo_SurfaceIndexOffset( tri, indexBytes );
				}
				if ( indexOffset < 0 && !freshGui ) {
					indexOffset = VK_StaticGeo_InteractionIndexOffset( tri, indexBytes );
				}
				if ( indexOffset >= 0 ) {
					residentIndexes = true;
				} else {
					indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ],
							indexSource, indexBytes, 4 );
				}
			} else if ( VK_Exec_CPUCacheValid( tri->indexCache, true,
					indexBytes ) ) {
				const glIndex_t *cachedIndexes =
						static_cast<const glIndex_t *>( vertexCache.Position( tri->indexCache ) );
				indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ],
						cachedIndexes, indexBytes, 4 );
			} else {
				return false;
			}
			if ( indexOffset < 0 ) {
				return false;
			}
			if ( !residentIndexes && r_vkResourceProfile.GetBool() ) {
				vkResourceProfile.indexBytes += indexBytes;
				if ( ( vertexOffset & VK_STATIC_GEO_FLAG ) != 0 ) {
					vkResourceProfile.residentSurfaceIndexBytes += indexBytes;
					if ( tri->indexes != NULL && tri->ambientCache->user == &tri->ambientCache ) {
						vkResourceProfile.ownedSurfaceIndexBytes += indexBytes;
					}
				}
			}
			if ( idxKey != NULL ) {
				memo.idxKey = idxKey;
				memo.indexOffset = indexOffset;
			}
		}
	}

	return true;
}

static ID_INLINE void VK_Exec_CmdBindVertexBuffer( VkCommandBuffer cmd, uint32_t binding,
		VkBuffer buffer, VkDeviceSize offset ) {
	const bool stateCacheOn = r_vkStateCache.GetBool();
	if ( cmd == vkExec.cmd && binding < 2u ) {
		if ( stateCacheOn && vkExec.boundVertBuffers[ binding ] == buffer && vkExec.boundVertOffsets[ binding ] == offset ) {
			if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.skippedVertexBinds; }
			return;
		}
		vkExec.boundVertBuffers[ binding ] = buffer;
		vkExec.boundVertOffsets[ binding ] = offset;
	}
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.vertexBinds; }
	vkCmdBindVertexBuffers( cmd, binding, 1, &buffer, &offset );
}

static ID_INLINE void VK_Exec_CmdBindIndexBuffer( VkCommandBuffer cmd,
		VkBuffer buffer, VkDeviceSize offset, VkIndexType indexType ) {
	const bool stateCacheOn = r_vkStateCache.GetBool();
	if ( cmd == vkExec.cmd ) {
		if ( stateCacheOn && vkExec.boundIndexBuffer == buffer && vkExec.boundIndexOffset == offset
				&& vkExec.boundIndexType == indexType ) {
			if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.skippedIndexBinds; }
			return;
		}
		vkExec.boundIndexBuffer = buffer;
		vkExec.boundIndexOffset = offset;
		vkExec.boundIndexType = indexType;
	}
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.indexBinds; }
	vkCmdBindIndexBuffer( cmd, buffer, offset, indexType );
}

bool VK_Exec_BindTriGeometry( VkCommandBuffer cmd, int slot,
		const srfTriangles_t *tri ) {
	int vertexOffset;
	int indexOffset;
	if ( cmd == VK_NULL_HANDLE
			|| !VK_Exec_UploadTriGeometry( slot, tri,
				vertexOffset, indexOffset ) ) {
		return false;
	}

	VkDeviceSize vertexBindOffset;
	const VkBuffer vertexBuffer = VK_Exec_VertexStream( slot, vertexOffset, vertexBindOffset );
	VK_Exec_CmdBindVertexBuffer( cmd, 0, vertexBuffer, vertexBindOffset );
	VkDeviceSize indexBindOffset;
	const VkBuffer indexBuffer = VK_Exec_IndexStream( slot, indexOffset, indexBindOffset );
	VK_Exec_CmdBindIndexBuffer( cmd, indexBuffer, indexBindOffset, VK_INDEX_TYPE_UINT32 );
	vkExec.boundVertexOffset = vertexOffset;	// the cube-texgen path re-binds binding 0 alongside its dir stream
	return true;
}

// Temporal AA: drawSurf->previousPositionCache holds one idVec3 per vertex of
// its tri, as drawn on the previous frame. Bound at vertex binding 1 beside
// VK_Exec_BindTriGeometry's binding 0 (VK_EXTRA_VERTEX_POSITION_PREVIOUS).
bool VK_Exec_BindPreviousPositions( VkCommandBuffer cmd, int slot,
		const drawSurf_t *surf ) {
	if ( cmd == VK_NULL_HANDLE || surf == NULL || surf->geo == NULL
			|| surf->previousPositionCache == NULL || surf->geo->numVerts <= 0
			|| slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return false;
	}
	const size_t bytes = static_cast<size_t>( surf->geo->numVerts ) * sizeof( idVec3 );
	if ( !VK_Exec_CPUCacheValid( surf->previousPositionCache, false, bytes ) ) {
		return false;
	}
	const void *positions = vertexCache.Position( surf->previousPositionCache );
	const int offset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], positions, bytes, 16 );
	if ( offset < 0 ) {
		return false;
	}
	const VkDeviceSize bindOffset = static_cast<VkDeviceSize>( offset );
	VK_Exec_CmdBindVertexBuffer( cmd, 1, vkExec.vertexRings[ slot ].buffer, bindOffset );
	return true;
}

// stencil-shadow-volume variant of the memoized upload (Phase G1): streams
// the shadowCache_t vec4 stream (tri->shadowCache holds CPU pointers via
// the CPU-backed vertex cache; the shadow tri's numVerts IS the cache
// vertex count) plus the volume indexes. Either stream is drawn from its
// resident copy once it has one (VK_StaticGeo_VolumeVertexOffset). The memo
// keys share the ambient tables — cache handles and index arrays never alias
// across the two families, and a direct-mapped collision just looks the
// stream up or uploads it again.
bool VK_Exec_BindShadowGeometry( VkCommandBuffer cmd, int slot, const srfTriangles_t *tri ) {
	if ( tri == NULL || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return false;
	}
	// Explicit GPU_SKINNING_FALLBACK_STENCIL_VOLUME: silhouette extrusion,
	// caps, and the trace-visible shadow topology remain CPU authoritative.
	// Never consult the compute-output memo here; only tri->shadowCache is admissible.

	const void *vertKey = tri->shadowCache;
	const void *idxKey = tri->indexes;
	const size_t vertexBytes = static_cast<size_t>( tri->numVerts ) * sizeof( shadowCache_t );
	const size_t indexBytes = static_cast<size_t>( tri->numIndexes ) * sizeof( glIndex_t );
	if ( vertKey == NULL || idxKey == NULL || tri->numVerts <= 0
			|| tri->numIndexes <= 0
			|| !VK_Exec_CPUCacheValid( tri->shadowCache, false,
				vertexBytes )
			|| indexBytes == 0 || indexBytes > static_cast<size_t>( INT_MAX ) ) {
		return false;
	}

	int vertexOffset;
	{
		const unsigned int memoIndex = VK_TriMemo_Index( vertKey );
		vkVertUpload_t &memo = vkExec.vertMemo[ memoIndex ];
		if ( memo.vertKey == vertKey ) {
			vertexOffset = memo.vertexOffset;
		} else {
			// A volume that outlives its frame is drawn from its resident
			// copy, like the surface it is cast from.
			vertexOffset = VK_StaticGeo_VolumeVertexOffset( tri, vertexBytes );
			if ( vertexOffset < 0 ) {
				const shadowCache_t *verts = (const shadowCache_t *)vertexCache.Position( tri->shadowCache );
				vertexOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], verts,
					vertexBytes, 16 );
				if ( vertexOffset < 0 ) {
					return false;
				}
				if ( r_vkResourceProfile.GetBool() ) {
					vkResourceProfile.shadowVertexBytes += vertexBytes;
				}
			}
			memo.vertKey = vertKey;
			memo.vertexOffset = vertexOffset;
		}
	}
	int indexOffset;
	{
		const unsigned int memoIndex = VK_TriMemo_Index( idxKey );
		vkIdxUpload_t &memo = vkExec.idxMemo[ memoIndex ];
		if ( memo.idxKey == idxKey ) {
			indexOffset = memo.indexOffset;
		} else {
			indexOffset = VK_StaticGeo_VolumeIndexOffset( tri, indexBytes );
			if ( indexOffset < 0 ) {
				// a volume cast from an entity's surface: the interaction's list
				indexOffset = VK_StaticGeo_InteractionIndexOffset( tri, indexBytes );
			}
			if ( indexOffset < 0 ) {
				indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ], tri->indexes,
					indexBytes, 4 );
				if ( indexOffset < 0 ) {
					return false;
				}
				if ( r_vkResourceProfile.GetBool() ) {
					vkResourceProfile.shadowIndexBytes += indexBytes;
				}
			}
			memo.idxKey = idxKey;
			memo.indexOffset = indexOffset;
		}
	}

	VkDeviceSize vertexBindOffset;
	const VkBuffer vertexBuffer = VK_Exec_VertexStream( slot, vertexOffset, vertexBindOffset );
	VK_Exec_CmdBindVertexBuffer( cmd, 0, vertexBuffer, vertexBindOffset );
	VkDeviceSize indexBindOffset;
	const VkBuffer indexBuffer = VK_Exec_IndexStream( slot, indexOffset, indexBindOffset );
	VK_Exec_CmdBindIndexBuffer( cmd, indexBuffer, indexBindOffset, VK_INDEX_TYPE_UINT32 );
	vkExec.boundVertexOffset = vertexOffset;
	return true;
}

// Shared stencil-interaction preflight retains the exact offsets (ring or
// resident, VK_STATIC_GEO_FLAG telling which) produced
// by the ordinary CPU-authored shadow-cache bridge.  The bind performed here is
// limited to ring upload/bind command recording; no framebuffer write occurs
// until the complete view has reconciled and selected shared ownership.
bool VK_Exec_PrepareShadowGeometry( VkCommandBuffer cmd, int slot,
		const srfTriangles_t *tri, int &vertexOffset, int &indexOffset ) {
	vertexOffset = -1;
	indexOffset = -1;
	if ( !VK_Exec_BindShadowGeometry( cmd, slot, tri ) || tri == NULL
			|| tri->indexes == NULL ) {
		return false;
	}

	vertexOffset = vkExec.boundVertexOffset;
	const void *indexKey = static_cast<const void *>( tri->indexes );
	const unsigned int memoIndex = VK_TriMemo_Index( indexKey );
	const vkIdxUpload_t &memo = vkExec.idxMemo[ memoIndex ];
	if ( memo.idxKey != indexKey || vertexOffset < 0 || memo.indexOffset < 0 ) {
		vertexOffset = -1;
		return false;
	}
	indexOffset = memo.indexOffset;
	return true;
}

// Backend-generated geometry which has no idVertexCache handle cannot use the
// pointer-keyed upload memo above. Packed MD5R shadow volumes are decoded and
// skinned one primitive batch at a time, so stream those transient arrays
// directly into the active frame rings.
bool VK_Exec_BindRawShadowGeometry( VkCommandBuffer cmd, int slot,
		const shadowCache_t *verts, int numVerts,
		const glIndex_t *indexes, int numIndexes ) {
	if ( verts == NULL || indexes == NULL || numVerts <= 0 || numIndexes <= 0 ) {
		return false;
	}

	const int vertexOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], verts,
			static_cast<size_t>( numVerts ) * sizeof( shadowCache_t ), 16 );
	if ( vertexOffset < 0 ) {
		return false;
	}
	const int indexOffset = VK_Ring_Alloc( vkExec.indexRings[ slot ], indexes,
			static_cast<size_t>( numIndexes ) * sizeof( glIndex_t ), 4 );
	if ( indexOffset < 0 ) {
		return false;
	}

	VkDeviceSize vertexBindOffset = (VkDeviceSize)vertexOffset;
	const VkBuffer vertexBuffer = vkExec.vertexRings[ slot ].buffer;
	const VkBuffer indexBuffer = vkExec.indexRings[ slot ].buffer;
	const VkDeviceSize indexBindOffset = (VkDeviceSize)indexOffset;
	if ( cmd == vkExec.cmd ) {
		vkExec.boundVertBuffers[ 0 ] = vertexBuffer;
		vkExec.boundVertOffsets[ 0 ] = vertexBindOffset;
		vkExec.boundIndexBuffer = indexBuffer;
		vkExec.boundIndexOffset = indexBindOffset;
		vkExec.boundIndexType = VK_INDEX_TYPE_UINT32;
	}
	if ( r_vkResourceProfile.GetBool() ) {
		++vkResourceProfile.vertexBinds;
		++vkResourceProfile.indexBinds;
	}
	vkCmdBindVertexBuffers( cmd, 0, 1, &vertexBuffer, &vertexBindOffset );
	vkCmdBindIndexBuffer( cmd, vkExec.indexRings[ slot ].buffer, (VkDeviceSize)indexOffset, VK_INDEX_TYPE_UINT32 );
	vkExec.boundVertexOffset = vertexOffset;
	return true;
}

void VK_Exec_SetScissorClampedCached( VkCommandBuffer cmd, const VkRect2D &scissor ) {
	const bool stateCacheOn = r_vkStateCache.GetBool();
	if ( stateCacheOn && cmd == vkExec.cmd && vkExec.boundScissorValid
			&& vkExec.boundScissor.offset.x == scissor.offset.x
			&& vkExec.boundScissor.offset.y == scissor.offset.y
			&& vkExec.boundScissor.extent.width == scissor.extent.width
			&& vkExec.boundScissor.extent.height == scissor.extent.height ) {
		if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.stateCache.skippedDynStateCalls; }
		return;
	}
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.stateCache.dynStateCalls; }
	vkCmdSetScissorClamped( cmd, 0, 1, &scissor );
	if ( cmd == vkExec.cmd ) {
		vkExec.boundScissor = scissor;
		vkExec.boundScissorValid = true;
	}
}

void VK_Exec_InvalidateScissorCache( void ) {
	vkExec.boundScissorValid = false;
}

static ID_INLINE vkStateCacheStats_t *VK_Exec_StateCacheStats( void ) {
	return r_vkResourceProfile.GetBool() ? &vkResourceProfile.stateCache : NULL;
}

void VK_Exec_InvalidateStateCache( void ) {
	vkExec.stateCache.Reset( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
	vkExec.boundScissorValid = false;
}

void VK_Exec_InvalidateStateCacheDescriptors( void ) {
	vkExec.stateCache.InvalidateDescriptors();
}

void VK_Exec_StateCacheBeginLight( void ) {
	vkExec.stateCache.BeginLight();
}

void VK_Exec_StateCacheBeginSpace( void ) {
	vkExec.stateCache.BeginSpace();
}

void VK_Exec_StateCacheBeginMaterial( void ) {
	vkExec.stateCache.BeginMaterial();
}

bool VK_Exec_StateCacheEnabled( void ) {
	return r_vkStateCache.GetBool();
}

void VK_Exec_CmdBindPipeline( VkCommandBuffer cmd, VkPipeline pipeline ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedBindPipeline( pipeline, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
}

void VK_Exec_CmdBindDescSet0( VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet set0 ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedBindDescSet0( layout, set0, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set0, 0, NULL );
}

void VK_Exec_CmdBindDescriptorSetsStaticPrefix( VkCommandBuffer cmd, VkPipelineLayout layout,
		bool layoutsCompatible, const VkDescriptorSet *sets, int staticSetCount,
		int totalSetCount, uint32_t dynamicOffsetCount, const uint32_t *dynamicOffsets ) {
	int firstSet = 0;
	vkStateCacheStats_t *stats = VK_Exec_StateCacheStats();
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, stats );
		firstSet = vkExec.stateCache.ResolveStaticDescriptorPrefix(
			layout, layoutsCompatible, sets, staticSetCount, r_vkStateCache.GetBool(), stats );
	}
	const int bindCount = totalSetCount - firstSet;
	if ( bindCount <= 0 ) {
		if ( stats != NULL ) { ++stats->skippedDescBinds; }
		return;
	}
	if ( stats != NULL ) { ++stats->descBinds; }
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout,
		static_cast<uint32_t>( firstSet ), static_cast<uint32_t>( bindCount ),
		sets + firstSet, dynamicOffsetCount, dynamicOffsets );
}

VkDescriptorSet VK_Exec_ImageDescriptorMemoized( int slot, unsigned int texnum, bool require2D ) {
	vkStateCacheStats_t *stats = VK_Exec_StateCacheStats();
	const bool enabled = r_vkStateCache.GetBool();
	vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, stats );
	VkDescriptorSet cached = VK_NULL_HANDLE;
	if ( vkExec.stateCache.LookupImageMemo( slot, texnum, cached, enabled, stats ) ) {
		return cached;
	}
	VkDescriptorSet resolved = VK_Exec_ImageDescriptor( texnum, require2D );
	if ( resolved != VK_NULL_HANDLE ) {
		vkExec.stateCache.StoreImageMemo( slot, texnum, resolved );
	}
	return resolved;
}

void VK_Exec_CmdSetViewport( VkCommandBuffer cmd, const VkViewport &viewport ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetViewport( viewport, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetViewport( cmd, 0, 1, &viewport );
}

void VK_Exec_CmdSetCullMode( VkCommandBuffer cmd, VkCullModeFlags cullMode ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetCullMode( cullMode, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetCullMode( cmd, cullMode );
}

void VK_Exec_CmdSetFrontFace( VkCommandBuffer cmd, VkFrontFace frontFace ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetFrontFace( frontFace, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetFrontFace( cmd, frontFace );
}

void VK_Exec_CmdSetDepthTestEnable( VkCommandBuffer cmd, VkBool32 enable ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthTestEnable( enable, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthTestEnable( cmd, enable );
}

void VK_Exec_CmdSetDepthWriteEnable( VkCommandBuffer cmd, VkBool32 enable ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthWriteEnable( enable, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthWriteEnable( cmd, enable );
}

void VK_Exec_CmdSetDepthCompareOp( VkCommandBuffer cmd, VkCompareOp op ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthCompareOp( op, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthCompareOp( cmd, op );
}

void VK_Exec_CmdSetDepthBiasEnable( VkCommandBuffer cmd, VkBool32 enable ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthBiasEnable( enable, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthBiasEnable( cmd, enable );
}

void VK_Exec_CmdSetDepthBias( VkCommandBuffer cmd, float constantFactor, float slopeFactor ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthBiasValues( constantFactor, slopeFactor, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthBias( cmd, constantFactor, 0.0f, slopeFactor );
}

void VK_Exec_CmdSetDepthBoundsTestEnable( VkCommandBuffer cmd, VkBool32 enable ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthBoundsTestEnable( enable, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthBoundsTestEnable( cmd, enable );
}

void VK_Exec_CmdSetDepthBounds( VkCommandBuffer cmd, float minBounds, float maxBounds ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetDepthBoundsValues( minBounds, maxBounds, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetDepthBounds( cmd, minBounds, maxBounds );
}

void VK_Exec_CmdSetStencilTestEnable( VkCommandBuffer cmd, VkBool32 enable ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetStencilTestEnable( enable, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetStencilTestEnable( cmd, enable );
}

void VK_Exec_CmdSetStencilOp( VkCommandBuffer cmd, VkStencilFaceFlags faceMask,
		VkStencilOp failOp, VkStencilOp passOp, VkStencilOp depthFailOp, VkCompareOp compareOp ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetStencilOp( faceMask, failOp, passOp, depthFailOp, compareOp,
				r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetStencilOp( cmd, faceMask, failOp, passOp, depthFailOp, compareOp );
}

void VK_Exec_CmdSetStencilCompareMask( VkCommandBuffer cmd, VkStencilFaceFlags faceMask, uint32_t mask ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetStencilCompareMask( faceMask, mask, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetStencilCompareMask( cmd, faceMask, mask );
}

void VK_Exec_CmdSetStencilWriteMask( VkCommandBuffer cmd, VkStencilFaceFlags faceMask, uint32_t mask ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetStencilWriteMask( faceMask, mask, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetStencilWriteMask( cmd, faceMask, mask );
}

void VK_Exec_CmdSetStencilReference( VkCommandBuffer cmd, VkStencilFaceFlags faceMask, uint32_t ref ) {
	if ( cmd == vkExec.cmd ) {
		vkExec.stateCache.SyncScope( vkExec.mainScopeGeneration, VK_Exec_StateCacheStats() );
		if ( !vkExec.stateCache.NeedSetStencilReference( faceMask, ref, r_vkStateCache.GetBool(), VK_Exec_StateCacheStats() ) ) {
			return;
		}
	}
	vkCmdSetStencilReference( cmd, faceMask, ref );
}

// Viewport base + a GL bottom-left request rect, clipped to the viewport and
// flipped into Vulkan framebuffer coordinates.
static void VK_Exec_SetScissorRect( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const idScreenRect &requested, int fbHeight ) {
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;

	VkRect2D scissor;
	if ( !requested.IsEmpty() ) {
		const int requestedX0 = vpX + requested.x1;
		const int requestedY0GL = vpYGL + requested.y1;
		const int requestedX1 = vpX + requested.x2 + 1;
		const int requestedY1GL = vpYGL + requested.y2 + 1;
		const int x0 = Max( 0, Max( vpX, requestedX0 ) );
		const int x1 = Max( x0, Min( vpX + vpW, requestedX1 ) );
		const int y0GL = Max( vpYGL, requestedY0GL );
		const int y1GL = Max( y0GL, Min( vpYGL + vpH, requestedY1GL ) );
		const int y0 = Max( 0, VK_Exec_ActiveLowerOrigin() ? y0GL : fbHeight - y1GL );
		const int y1 = Max( y0, Min( fbHeight, VK_Exec_ActiveLowerOrigin() ? y1GL : fbHeight - y0GL ) );
		scissor.offset.x = x0;
		scissor.offset.y = y0;
		scissor.extent.width = (uint32_t)( x1 - x0 );
		scissor.extent.height = (uint32_t)( y1 - y0 );
	} else {
		const int x0 = Max( 0, vpX );
		const int x1 = Max( x0, vpX + vpW );
		const int y0 = Max( 0, VK_Exec_ActiveLowerOrigin() ? vpYGL : fbHeight - vpYGL - vpH );
		const int y1 = Max( y0, Min( fbHeight, VK_Exec_ActiveLowerOrigin() ? vpYGL + vpH : fbHeight - vpYGL ) );
		scissor.offset.x = x0;
		scissor.offset.y = y0;
		scissor.extent.width = (uint32_t)( x1 - x0 );
		scissor.extent.height = (uint32_t)( y1 - y0 );
	}
	VK_Exec_SetScissorClampedCached( cmd, scissor );
}

// Per-surface scissor: viewport base + drawSurf scissor (GL bottom-left).
// When r_useScissor is disabled, retain RB_BeginDrawingView's view-level
// scissor instead of expanding subviews to the whole viewport.
void VK_Exec_SetSurfScissor( VkCommandBuffer cmd, const viewDef_t *viewDef, const drawSurf_t *drawSurf, int fbHeight ) {
	VK_Exec_SetScissorRect( cmd, viewDef,
			( r_useScissor.GetBool() && !drawSurf->scissorRect.IsEmpty() )
				? drawSurf->scissorRect : viewDef->scissor,
			fbHeight );
}

// The view's own scissor, with no surface refinement. Vulkan has no scissor
// query, so a pass that needs a full-framebuffer rect of its own restores
// this rather than whatever per-surface rect happened to be latched.
void VK_Exec_SetViewScissor( VkCommandBuffer cmd, const viewDef_t *viewDef, int fbHeight ) {
	VK_Exec_SetScissorRect( cmd, viewDef, viewDef->scissor, fbHeight );
}

// mvp for a surface's space: GL projection (with the id depth hacks, and the
// view weapon's own field of view under cl_gunfov) times the space's
// modelview, then the Vulkan clip-z fixup. Every pass that draws a surface
// builds its transform here or from the same helper, so the depth fill, the
// lights and the EQUAL-tested stages of the weapon agree.
void VK_BuildSurfMVP( const viewDef_t *viewDef, const drawSurf_t *drawSurf, float outMvp[ 16 ] ) {
	const struct viewEntity_s *space = drawSurf->space;
	float proj[ 16 ];
	R_GetDepthHackProjectionMatrix( viewDef, space->weaponDepthHack, space->modelDepthHack, proj );
	float mvpGL[ 16 ];
	myGlMultMatrix( space->modelViewMatrix, proj, mvpGL );
	VK_FixupClipSpaceZ( outMvp, mvpGL );
}

/*
====================
Interaction-pass accessors (vk_Interactions.cpp)

vkExec stays file-static; the interaction TU reaches the frame state and
the Phase F1 resources through these narrow hooks.
====================
*/
VkCommandBuffer VK_Exec_ActiveCmd( void ) {
	return vkExec.frameOpen ? vkExec.cmd : VK_NULL_HANDLE;
}

int VK_Exec_ActiveFrameSlot( void ) {
	return vkExec.frameSlot;
}

// cached per-image descriptor; NULL when the image has no device backing or
// (require2D) when its view is a cube — the interaction pipeline samples
// every slot through sampler2D and a cube view would trip validation
VkDescriptorSet VK_Exec_ImageDescriptor( unsigned int texnum, bool require2D ) {
	return VK_GuiExecutor_GetImageDescriptor( texnum, require2D );
}

idImage *VK_Exec_CleanCurrentDepth( const viewDef_t *viewDef ) {
	if ( !vkExec.currentDepthClean || !backEnd.currentDepthCopied || viewDef == NULL
			|| globalImages == NULL || globalImages->currentDepthImage == NULL ) {
		return NULL;
	}
	const int width = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int height = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	idImage *depthImage = globalImages->currentDepthImage;
	if ( vkExec.currentDepthFrame != backEnd.frameCount
			|| vkExec.currentDepthView != viewDef
			|| vkExec.currentDepthTarget != vkExec.activeRenderTexture
			|| vkExec.currentDepthCubeFace != vkExec.activeCubeFace
			|| vkExec.currentDepthWidth != width
			|| vkExec.currentDepthHeight != height
			|| depthImage->GetStorageGeneration() != vkExec.currentDepthStorageGen ) {
		return NULL;
	}
	return depthImage;
}

VkDescriptorSet VK_Exec_InteractionUniformSet( void ) {
	return vkExec.uniformRingSets[ vkExec.frameSlot ];
}

/*
====================
VK_Exec_ExtraPipeline

Pipelines for the passes that live outside this file: the full-screen post
passes (vk_PostProcess.cpp), the scene overlay passes (vk_SceneEffects.cpp)
and the debug tools (vk_DebugTools.cpp). All of them share the interaction
layout: single-sampler sets 0-5, the dynamic uniform slice on set 6 and the
128-byte push range. Cached per pass kind, blend state, vertex layout
(vkExtraVertexLayout_t), VK_EXTRA_PIPELINE_* flags and current target.
====================
*/
VkPipeline VK_Exec_ExtraPipeline( int kind, VkShaderModule vertModule,
		VkShaderModule fragModule, int stateBits, int vertexLayout, int flags ) {
	if ( vertModule == VK_NULL_HANDLE || fragModule == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	const vkPipelineTarget_t target = VK_Exec_CurrentPipelineTarget();
	for ( int i = 0; i < vkExec.numPostPipelines; ++i ) {
		const vkPostPipeline_t &entry = vkExec.postPipelines[i];
		if ( entry.kind == kind && entry.stateBits == stateBits
				&& entry.vertexLayout == vertexLayout && entry.flags == flags
				&& VK_Exec_PipelineTargetsMatch( entry.target, target ) ) {
			return entry.pipeline;
		}
	}
	if ( vkExec.numPostPipelines >= VK_Exec_PipelineSetCapacity( VK_MAX_POST_PIPELINES ) ) {
		// every post-process and scene-effect pass draws through this set: a
		// full one retires the pipelines, as the stage set does
		VK_Exec_PipelineSetFull( "post" );
		static int warnedFrame = -1;
		if ( warnedFrame != backEnd.frameCount ) {
			warnedFrame = backEnd.frameCount;
			common->Warning( "Vulkan: extra pipeline cache exhausted" );
		}
		return VK_NULL_HANDLE;
	}

	VkVertexInputBindingDescription bindings[ 2 ];
	VkVertexInputBindingDescription &binding = bindings[ 0 ];
	VkVertexInputAttributeDescription attrs[ 6 ];
	VkPipelineVertexInputStateCreateInfo vertexInput;
	memset( bindings, 0, sizeof( bindings ) );
	memset( attrs, 0, sizeof( attrs ) );
	memset( &vertexInput, 0, sizeof( vertexInput ) );
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	switch ( vertexLayout ) {
		case VK_EXTRA_VERTEX_POSITION_PREVIOUS:
			bindings[ 0 ].binding = 0;
			bindings[ 0 ].stride = sizeof( idDrawVert );
			bindings[ 0 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			bindings[ 1 ].binding = 1;
			bindings[ 1 ].stride = sizeof( idVec3 );
			bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			attrs[ 0 ].location = 0;
			attrs[ 0 ].binding = 0;
			attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
			attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
			attrs[ 1 ].location = 1;
			attrs[ 1 ].binding = 1;
			attrs[ 1 ].format = VK_FORMAT_R32G32B32_SFLOAT;
			attrs[ 1 ].offset = 0;
			vertexInput.vertexBindingDescriptionCount = 2;
			vertexInput.pVertexBindingDescriptions = bindings;
			vertexInput.vertexAttributeDescriptionCount = 2;
			vertexInput.pVertexAttributeDescriptions = attrs;
			break;
		case VK_EXTRA_VERTEX_POSITION:
			binding.stride = sizeof( idDrawVert );
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			attrs[ 0 ].location = 0;
			attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
			attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
			vertexInput.vertexBindingDescriptionCount = 1;
			vertexInput.pVertexBindingDescriptions = &binding;
			vertexInput.vertexAttributeDescriptionCount = 1;
			vertexInput.pVertexAttributeDescriptions = attrs;
			break;
		case VK_EXTRA_VERTEX_DRAWVERT:
			VK_Exec_InteractionVertexInput( binding, attrs, vertexInput );
			break;
		case VK_EXTRA_VERTEX_GUI:
			binding.stride = sizeof( idDrawVert );
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			attrs[ 0 ].location = 0;
			attrs[ 0 ].format = VK_FORMAT_R32G32B32_SFLOAT;
			attrs[ 0 ].offset = (uint32_t)offsetof( idDrawVert, xyz );
			attrs[ 1 ].location = 1;
			attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM;
			attrs[ 1 ].offset = (uint32_t)offsetof( idDrawVert, color );
			attrs[ 2 ].location = 2;
			attrs[ 2 ].format = VK_FORMAT_R32G32_SFLOAT;
			attrs[ 2 ].offset = (uint32_t)offsetof( idDrawVert, st );
			vertexInput.vertexBindingDescriptionCount = 1;
			vertexInput.pVertexBindingDescriptions = &binding;
			vertexInput.vertexAttributeDescriptionCount = 3;
			vertexInput.pVertexAttributeDescriptions = attrs;
			break;
		case VK_EXTRA_VERTEX_DEBUG:
			// vkDebugVert_t: float xyzw[4] + byte rgba[4] + float st[2]
			binding.stride = 28;
			binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
			attrs[ 0 ].location = 0;
			attrs[ 0 ].format = VK_FORMAT_R32G32B32A32_SFLOAT;
			attrs[ 0 ].offset = 0;
			attrs[ 1 ].location = 1;
			attrs[ 1 ].format = VK_FORMAT_R8G8B8A8_UNORM;
			attrs[ 1 ].offset = 16;
			attrs[ 2 ].location = 2;
			attrs[ 2 ].format = VK_FORMAT_R32G32_SFLOAT;
			attrs[ 2 ].offset = 20;
			vertexInput.vertexBindingDescriptionCount = 1;
			vertexInput.pVertexBindingDescriptions = &binding;
			vertexInput.vertexAttributeDescriptionCount = 3;
			vertexInput.pVertexAttributeDescriptions = attrs;
			break;
		default:
			break;
	}
	VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	if ( flags & VK_EXTRA_PIPELINE_LINES ) {
		topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	} else if ( flags & VK_EXTRA_PIPELINE_POINTS ) {
		topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
	}
	const VkPipeline pipeline = VK_Exec_CreatePipeline( vertModule, fragModule,
		&vertexInput, stateBits, vkExec.interactionPipelineLayout,
		false, ( flags & VK_EXTRA_PIPELINE_COLOR_OFF ) != 0, target, false,
		topology, ( flags & VK_EXTRA_PIPELINE_ALPHA_TO_COVERAGE ) != 0 );
	if ( pipeline == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	vkPostPipeline_t &entry = vkExec.postPipelines[ vkExec.numPostPipelines++ ];
	entry.kind = kind;
	entry.stateBits = stateBits;
	entry.vertexLayout = vertexLayout;
	entry.flags = flags;
	entry.target = target;
	entry.pipeline = pipeline;
	return pipeline;
}

// full-screen passes: no vertex input, the vertex shader emits one covering
// triangle
VkPipeline VK_Exec_PostPipeline( int kind, VkShaderModule vertModule,
		VkShaderModule fragModule, int stateBits ) {
	return VK_Exec_ExtraPipeline( kind, vertModule, fragModule, stateBits,
		VK_EXTRA_VERTEX_NONE, 0 );
}

// the target the executor is drawing into (NULL: the swapchain image)
idRenderTexture *VK_Exec_ActiveRenderTexture( void ) {
	return vkExec.activeRenderTexture;
}

int VK_Exec_ActiveCubeFace( void ) {
	return vkExec.activeCubeFace;
}

bool VK_Exec_SetViewViewport( VkCommandBuffer cmd, const viewDef_t *viewDef, float maxDepth ) {
	if ( cmd == VK_NULL_HANDLE || viewDef == NULL ) {
		return false;
	}
	VkViewport viewport;
	if ( !VK_BuildCanonicalViewport( viewport, (float)viewDef->viewport.x1,
			(float)viewDef->viewport.y1,
			(float)( viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ),
			(float)( viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ),
			(float)VK_Exec_ActiveFramebufferHeight(), 0.0f, maxDepth ) ) {
		return false;
	}
	vkCmdSetViewport( cmd, 0, 1, &viewport );
	return true;
}

bool VK_Exec_CaptureViewDepth( const viewDef_t *viewDef ) {
	return backEnd.currentDepthCopied || VK_Exec_CaptureCurrentDepth( viewDef );
}

bool VK_Exec_BindTransientVertices( VkCommandBuffer cmd, const void *data, int bytes ) {
	if ( cmd == VK_NULL_HANDLE || data == NULL || bytes <= 0 ) {
		return false;
	}
	const int slot = vkExec.frameSlot;
	const int offset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], data, (size_t)bytes, 16 );
	if ( offset < 0 ) {
		return false;
	}
	const VkDeviceSize bindOffset = (VkDeviceSize)offset;
	VK_Exec_CmdBindVertexBuffer( cmd, 0, vkExec.vertexRings[ slot ].buffer, bindOffset );
	return true;
}

// VK_Exec_CurrentPipelineTarget().samples for passes outside this file
bool VK_Exec_ActiveTargetMultisampled( void ) {
	return VK_Exec_CurrentPipelineTarget().samples != VK_SAMPLE_COUNT_1_BIT;
}

// A layout transition cannot run inside a rendering scope. An open scope is
// ended and resumed around it, which bumps mainScopeGeneration and reseeds the
// 2D baseline state (depth test, cull, bias, stencil off). A caller in the
// middle of a surface compares the generation and restores its own state.
void VK_Exec_TransitionImageForSampling( idImage *image ) {
	if ( image == NULL ) {
		return;
	}
	vkImageEntry_t *entry = VK_Image_GetEntry( image->GetDeviceHandle() );
	if ( entry == NULL || entry->image == VK_NULL_HANDLE
			|| entry->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
		return;
	}
	const bool resumeScope = vkExec.mainScopeOpen;
	if ( resumeScope ) {
		VK_Exec_EndMainRendering();
	}
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	if ( resumeScope ) {
		VK_Exec_BeginMainRendering( false );
	}
}

/*
====================
VK_Exec_ResumeSplitFrame

A synchronous readback submits the frame so far without presenting, waits for
it, and records the rest of the frame into the same command buffer. When
recording cannot restart, the image the frame acquired can no longer be
presented: latch presentation, as the frame-split readback does, so the
automatic renderer restart reclaims it. The buffer restarts before the fence
is reset, so a failed restart leaves the fence signalled for the next wait.
====================
*/
static bool VK_Exec_ResumeSplitFrame( int slot, const char *operation ) {
	VkCommandBufferBeginInfo begin = {};
	begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	char failed[ 128 ];
	VkResult resumed = vkResetCommandBuffer( vkExec.cmd, 0 );
	if ( resumed == VK_SUCCESS ) {
		resumed = vkBeginCommandBuffer( vkExec.cmd, &begin );
	}
	if ( resumed != VK_SUCCESS ) {
		idStr::snPrintf( failed, sizeof( failed ), "%s command resume", operation );
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, resumed, failed );
		return false;
	}
	resumed = vkResetFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ] );
	if ( resumed != VK_SUCCESS ) {
		idStr::snPrintf( failed, sizeof( failed ), "%s fence reset", operation );
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, resumed, failed );
		return false;
	}
	return true;
}

struct vkHDRReadback_t {
	VkBuffer buffer;
	VmaAllocation allocation;
	void *mapped;
	unsigned int generation;
	int frame;
	bool pending;
};
static vkHDRReadback_t vkHDRReadbacks[ VK_FRAMES_IN_FLIGHT ];

static void VK_Exec_DiscardHDRReadback( int slot ) {
	vkHDRReadbacks[ slot ].pending = false;
}

static void VK_Exec_ReleaseHDRReadbacks( void ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; ++i ) {
		if ( vkHDRReadbacks[ i ].buffer != VK_NULL_HANDLE && vkCtx.allocator != NULL ) {
			vmaDestroyBuffer( vkCtx.allocator, vkHDRReadbacks[ i ].buffer, vkHDRReadbacks[ i ].allocation );
		}
		memset( &vkHDRReadbacks[ i ], 0, sizeof( vkHDRReadbacks[ i ] ) );
	}
}

static void VK_Exec_ConsumeHDRReadback( int slot ) {
	vkHDRReadback_t &readback = vkHDRReadbacks[ slot ];
	if ( !readback.pending ) {
		return;
	}
	float value = 0.0f;
	if ( readback.mapped != NULL && vmaInvalidateAllocation( vkCtx.allocator,
			readback.allocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS
			&& HDRExposure_DecodeHalf( *(const unsigned short *)readback.mapped, value ) ) {
		VK_PostProcess_ConsumeHDRSample( readback.generation, readback.frame, value );
	}
	readback.pending = false;
}

bool VK_Exec_PrepareHDRExposureReadback() {
	if ( !vkExec.frameOpen || vkExec.cmd == VK_NULL_HANDLE ) { return false; }
	vkHDRReadback_t &readback = vkHDRReadbacks[ vkExec.frameSlot ];
	if ( readback.buffer == VK_NULL_HANDLE ) {
		VkBufferCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		info.size = 8;
		info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VmaAllocationCreateInfo allocation = {};
		allocation.usage = VMA_MEMORY_USAGE_AUTO;
		allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
		VmaAllocationInfo mapped = {};
		if ( vmaCreateBuffer( vkCtx.allocator, &info, &allocation,
				&readback.buffer, &readback.allocation, &mapped ) != VK_SUCCESS ) {
			return false;
		}
		readback.mapped = mapped.pMappedData;
	}
	return readback.mapped != NULL;
}

bool VK_Exec_QueueHDRExposureReadback( idImage *image, unsigned int generation, int frame, bool synchronous ) {
	if ( !vkExec.frameOpen || image == NULL || vkExec.cmd == VK_NULL_HANDLE ) { return false; }
	vkImageEntry_t *entry = VK_Image_GetEntry( image->GetDeviceHandle() );
	if ( entry == NULL || entry->format != VK_FORMAT_R16G16B16A16_SFLOAT
			|| entry->width != 1 || entry->height != 1 || entry->numLayers != 1
			|| entry->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( entry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0 ) { return false; }
	vkHDRReadback_t &readback = vkHDRReadbacks[ vkExec.frameSlot ];
	if ( readback.pending || !VK_Exec_PrepareHDRExposureReadback() ) { return false; }
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = copy.imageExtent.height = copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, entry->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy );
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = readback.buffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	readback.generation = generation;
	readback.frame = frame;
	readback.pending = true;
	if ( synchronous ) {
		// The explicit diagnostic mode stalls on this submission, without
		// presenting a partially tone-mapped frame or consuming acquire twice.
		// Keep ring cursors and resource retirement attached to the same slot.
		const int slot = vkExec.frameSlot;
		R_RendererMetrics_ResetGpuFrameTiming( "Vulkan synchronous HDR exposure" );
		if ( !VK_GuiExecutor_SubmitFrame( false ) ) {
			return false;
		}
		const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ], VK_TRUE, UINT64_MAX );
		if ( waited != VK_SUCCESS ) {
			VK_Exec_DiscardHDRReadback( slot );
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "HDR exposure fence wait" );
			common->Warning( "Vulkan: HDR exposure fence wait failed (%d)", (int)waited );
			return false;
		}
		VK_Exec_ConsumeHDRReadback( slot );
		if ( !VK_Exec_ResumeSplitFrame( slot, "HDR exposure readback" ) ) {
			return false;
		}
		vkExec.frameOpen = true;
		vkExec.mainScopeOpen = false;
		// This split frame is deliberately excluded from whole-frame timing.
	}
	// The copy leaves the image in SHADER_READ_ONLY, and the image is usually the
	// last reduction level, still the active target. Resuming the scope loads it
	// as an attachment, so restore the attachment layouts on both paths.
	VK_Exec_TransitionActiveTargetToAttachments();
	return VK_Exec_BeginMainRendering( false );
}

// Authored material blocks have their own descriptor range and use the device
// alignment without changing the ordinary interaction block's slice size.
bool VK_Exec_AuthoredUniformAlloc( const void *data, int bytes, VkDescriptorBufferInfo &buffer ) {
    if ( !vkExec.frameOpen || data == NULL || bytes <= 0
        || static_cast<VkDeviceSize>( bytes ) > vkCtx.deviceProperties.limits.maxUniformBufferRange ) { return false; }
    const VkDeviceSize alignment = vkCtx.deviceProperties.limits.minUniformBufferOffsetAlignment;
    if ( alignment == 0 || alignment > INT_MAX ) { return false; }
    const int offset = VK_Ring_Alloc( vkExec.uniformRings[vkExec.frameSlot], data, bytes, static_cast<int>( alignment ) );
    if ( offset < 0 ) { return false; }
    buffer.buffer = vkExec.uniformRings[vkExec.frameSlot].buffer;
    buffer.offset = offset; buffer.range = bytes;
    return true;
}

// Streams one ordinary interaction block into the frame's uniform ring.
// The descriptor range stays 256 bytes, while the dynamic offset honors the
// device's possibly stricter alignment.
int VK_Exec_InteractionUniformAlloc( const void *data, int bytes ) {
	if ( bytes > VK_UNIFORM_SLICE_BYTES ) {
		return -1;
	}
	const int alignment =
			VK_Exec_UniformSliceAlignment( VK_UNIFORM_SLICE_BYTES );
	return alignment > 0
			? VK_Ring_Alloc( vkExec.uniformRings[ vkExec.frameSlot ],
					data, bytes, alignment )
			: -1;
}

bool VK_Exec_UpdateInteractionUniform( int offset, const void *data, int bytes ) {
	if ( !vkExec.frameOpen || data == NULL || bytes <= 0 || bytes > VK_UNIFORM_SLICE_BYTES || offset < 0 ) { return false; }
	vkRing_t &ring = vkExec.uniformRings[vkExec.frameSlot];
	const int alignment = VK_Exec_UniformSliceAlignment( VK_UNIFORM_SLICE_BYTES );
	if ( ring.mapped == NULL || ring.cursor > ring.capacity || alignment <= 0
			|| offset % alignment != 0 || offset > ring.cursor || bytes > ring.cursor - offset ) { return false; }
	memcpy( ring.mapped + offset, data, bytes );
	return true;
}

static bool VK_TemporalPresentation_GetColorTarget(
		idRenderTexture *renderTexture, idImage *&image,
		vkImageEntry_t *&entry ) {
	image = NULL;
	entry = NULL;
	vkImageEntry_t *depthEntry = NULL;
	if ( !VK_Exec_RenderTextureEntries( renderTexture, entry, depthEntry )
			|| entry == NULL || entry->samples != VK_SAMPLE_COUNT_1_BIT ) {
		return false;
	}
	image = renderTexture->GetColorImage( 0 );
	return image != NULL
		&& ( entry->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) != 0;
}

static bool VK_TemporalPresentation_GetDepthTarget(
		idRenderTexture *renderTexture, idImage *&image,
		vkImageEntry_t *&entry ) {
	image = NULL;
	entry = NULL;
	vkImageEntry_t *colorEntry = NULL;
	if ( !VK_Exec_RenderTextureEntries( renderTexture, colorEntry, entry )
			|| entry == NULL || entry->samples != VK_SAMPLE_COUNT_1_BIT ) {
		return false;
	}
	image = renderTexture->GetDepthImage();
	return image != NULL
		&& ( entry->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) != 0;
}

static bool VK_TemporalPresentation_TrackHistoryTarget(
		idRenderTexture *target ) {
	if ( target == NULL || target->GetNumColorImages() != 1
			|| target->GetColorImage( 0 ) == NULL ) {
		return false;
	}
	idImage *image = target->GetColorImage( 0 );
	const unsigned long long generation =
		static_cast<unsigned long long>( image->GetStorageGeneration() );
	const int tracked = (int)( sizeof( vkExec.temporalHistoryTargets ) / sizeof( vkExec.temporalHistoryTargets[0] ) );
	for ( int i = 0; i < tracked; ++i ) {
		if ( vkExec.temporalHistoryTargets[i] == target ) {
			if ( vkExec.temporalHistoryStorageGenerations[i] == generation ) {
				return false;
			}
			vkExec.temporalHistoryStorageGenerations[i] = generation;
			return true;
		}
	}
	for ( int i = 0; i < tracked; ++i ) {
		if ( vkExec.temporalHistoryTargets[i] == NULL ) {
			vkExec.temporalHistoryTargets[i] = target;
			vkExec.temporalHistoryStorageGenerations[i] = generation;
			return false;
		}
	}
	// The public contract is a two-image ping-pong (one per eye in VR). Seeing
	// another owner means the native history allocation was replaced without a
	// module restart.
	for ( int i = 0; i < tracked; ++i ) {
		vkExec.temporalHistoryTargets[i] = NULL;
		vkExec.temporalHistoryStorageGenerations[i] = 0;
	}
	vkExec.temporalHistoryTargets[0] = target;
	vkExec.temporalHistoryStorageGenerations[0] = generation;
	return true;
}

static void VK_TemporalPresentation_FillResolveBlock(
		const resolveTemporalPresentationCommand_t &command,
		int sceneWidth, int sceneHeight, bool useHistory, bool depthValid,
		bool captureRecenter, int debugMode,
		vkTemporalResolveBlock_t &block, unsigned int exactMotionDomains = 0u,
		bool velocityValid = false, bool perPixelOwnership = false ) {
	memset( &block, 0, sizeof( block ) );
	const viewDef_t *viewDef = command.viewDef;
	const int outputWidth = Max( 1, (int)VK_Exec_DefaultExtent().width );
	const int outputHeight = Max( 1, (int)VK_Exec_DefaultExtent().height );
	block.sceneOutputExtent[0] = 1.0f / Max( 1, sceneWidth );
	block.sceneOutputExtent[1] = 1.0f / Max( 1, sceneHeight );
	block.sceneOutputExtent[2] = (float)outputWidth;
	block.sceneOutputExtent[3] = (float)outputHeight;
	block.depthFeedback[2] = idMath::ClampFloat( 0.0f, 0.98f,
		command.feedback );
	block.depthFeedback[3] = idMath::ClampFloat( 0.0f, 2.0f,
		command.reactiveScale );
	block.temporalParams[2] = useHistory ? 1.0f : 0.0f;
	block.temporalParams[3] = (float)idMath::ClampInt( 0, 3, debugMode );
	block.motionParams[0] = velocityValid ? 1.0f : 0.0f;
	block.motionParams[2] = depthValid ? 1.0f : 0.0f;
	block.motionParams[3] = captureRecenter ? 1.0f : 0.0f;
	for ( int component = 0; component < 4; ++component ) {
		block.reactiveRect0[component] = -1.0f;
		block.reactiveRect1[component] = -1.0f;
	}
	if ( useHistory ) {
		// Packet ownership is a correctness input, not an optional quality hint.
		// Until a matching policy is proven available, reject history over the
		// complete output so a packet-frame miss cannot leave moving content
		// consuming unowned stale samples.
		block.reactiveRect0[0] = 0.0f;
		block.reactiveRect0[1] = 0.0f;
		block.reactiveRect0[2] = 1.0f;
		block.reactiveRect0[3] = 1.0f;
		temporalViewMotionPolicy_t motionPolicy;
		const bool motionPolicyAvailable = viewDef != NULL
			&& R_ScenePackets_BuildTemporalViewMotionPolicy(
				viewDef, exactMotionDomains, motionPolicy, perPixelOwnership );
		if ( motionPolicyAvailable ) {
			for ( int component = 0; component < 4; ++component ) {
				block.reactiveRect0[component] = -1.0f;
			}
			float *rects[TEMPORAL_MAX_REACTIVE_REGIONS] = {
				block.reactiveRect0, block.reactiveRect1
			};
			const int regionCount = Min( motionPolicy.reactiveRegionCount,
				TEMPORAL_MAX_REACTIVE_REGIONS );
			for ( int regionIndex = 0; regionIndex < regionCount;
					++regionIndex ) {
				const temporalReactiveRegion_t &region =
					motionPolicy.reactiveRegions[regionIndex];
				rects[regionIndex][0] = region.x1;
				rects[regionIndex][1] = region.y1;
				rects[regionIndex][2] = region.x2;
				rects[regionIndex][3] = region.y2;
			}
		}
	}
	if ( viewDef == NULL ) {
		return;
	}

	const float projectionX = viewDef->projectionMatrix[0];
	const float projectionY = viewDef->projectionMatrix[5];
	if ( idMath::Fabs( projectionX ) > 0.00001f
			&& idMath::Fabs( projectionY ) > 0.00001f ) {
		block.currentReconstruct[0] = 1.0f / projectionX;
		block.currentReconstruct[1] = 1.0f / projectionY;
	}
	block.currentReconstruct[2] = viewDef->projectionMatrix[8];
	block.currentReconstruct[3] = viewDef->projectionMatrix[9];
	memcpy( block.previousProject,
		viewDef->temporalPreviousProjectInfo.ToFloatPtr(),
		sizeof( block.previousProject ) );
	block.depthFeedback[0] = viewDef->projectionMatrix[10];
	block.depthFeedback[1] = viewDef->projectionMatrix[14];

	memcpy( block.currentViewOrigin,
		viewDef->renderView.vieworg.ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.currentViewAxis0,
		viewDef->renderView.viewaxis[0].ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.currentViewAxis1,
		viewDef->renderView.viewaxis[1].ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.currentViewAxis2,
		viewDef->renderView.viewaxis[2].ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.previousViewOrigin,
		viewDef->temporalPreviousViewOrigin.ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.previousViewAxis0,
		viewDef->temporalPreviousViewAxis[0].ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.previousViewAxis1,
		viewDef->temporalPreviousViewAxis[1].ToFloatPtr(), 3 * sizeof( float ) );
	memcpy( block.previousViewAxis2,
		viewDef->temporalPreviousViewAxis[2].ToFloatPtr(), 3 * sizeof( float ) );
	float screenEffects[8];
	AdvancedScreenSpaceCore_Pack( command.advancedScreenSpace, screenEffects );
	block.currentViewOrigin[3] = screenEffects[0];
	block.currentViewAxis0[3] = screenEffects[1];
	block.currentViewAxis1[3] = screenEffects[2];
	block.currentViewAxis2[3] = screenEffects[3];
	block.previousViewOrigin[3] = screenEffects[4];
	block.previousViewAxis0[3] = screenEffects[5];
	block.previousViewAxis1[3] = screenEffects[6];
	block.previousViewAxis2[3] = screenEffects[7];
	R_TemporalPresentation_AppliedJitterUV( viewDef, block.temporalParams );
	block.motionParams[1] = useHistory && depthValid
		&& viewDef->temporalPreviousProjectionValid
		&& idMath::Fabs( projectionX ) > 0.00001f
		&& idMath::Fabs( projectionY ) > 0.00001f ? 1.0f : 0.0f;
}

// A present pass ends the caller's rendering scope before it transitions its
// inputs. One that fails before binding its own target resumes that scope, on
// the caller's target, so later draws are not recorded outside a scope. An
// input it moved to the sampled layout can be one of that target's attachments.
static void VK_TemporalPresentation_ResumeCallerScope( bool scopeWasOpen ) {
	if ( !scopeWasOpen || !vkExec.frameOpen || vkExec.mainScopeOpen
			|| vkExec.cmd == VK_NULL_HANDLE ) {
		return;
	}
	VK_Exec_TransitionActiveTargetToAttachments();
	(void)VK_Exec_BeginMainRendering( false );
}

static bool VK_TemporalPresentation_DrawResolve(
		idRenderTexture *destination,
		idImage *sceneImage, vkImageEntry_t *sceneEntry,
		idImage *depthImage, vkImageEntry_t *depthEntry,
		idImage *historyImage, vkImageEntry_t *historyEntry,
		const vkTemporalResolveBlock_t &block, idImage *velocityImage = NULL,
		const VkViewport *outputViewport = NULL ) {
	if ( sceneImage == NULL || sceneEntry == NULL
			|| ( !vkExec.frameOpen && !VK_GuiExecutor_BeginFrame() ) ) {
		return false;
	}
	// Close any active dynamic rendering scope before transitioning sampled inputs
	// so no vkCmdPipelineBarrier2 layout transition executes inside a render pass.
	const bool scopeWasOpen = vkExec.mainScopeOpen;
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( sceneEntry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	if ( depthEntry != NULL ) {
		VK_Exec_TransitionImage( depthEntry,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
	if ( historyEntry != NULL ) {
		VK_Exec_TransitionImage( historyEntry,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
	if ( velocityImage != NULL ) {
		VK_Exec_TransitionImageForSampling( velocityImage );
	}

	VkDescriptorSet sceneSet = VK_GuiExecutor_GetImageDescriptor(
		sceneImage->GetDeviceHandle() );
	idImage *depthFallbackImage = globalImages->whiteImage;
	idImage *historyFallbackImage = globalImages->blackImage;
	VkDescriptorSet depthSet = depthImage != NULL && depthEntry != NULL
		? VK_GuiExecutor_GetImageDescriptor( depthImage->GetDeviceHandle() )
		: VK_GuiExecutor_GetResidentImageDescriptor( depthFallbackImage );
	VkDescriptorSet historySet = historyImage != NULL && historyEntry != NULL
		? VK_GuiExecutor_GetImageDescriptor( historyImage->GetDeviceHandle() )
		: VK_GuiExecutor_GetResidentImageDescriptor( historyFallbackImage );
	VkDescriptorSet velocitySet = velocityImage != NULL
		? VK_GuiExecutor_GetImageDescriptor( velocityImage->GetDeviceHandle() )
		: VK_GuiExecutor_GetResidentImageDescriptor( historyFallbackImage );
	// Keep the temporal algorithm in top-down texture coordinates.
	// Individual scene/history images can have a different stored origin.
	vkTemporalResolveBlock_t imageBlock = block;
	// the caller requests recentering (1) and present sharpening (16); the
	// image-origin bits are derived here
	const int requestedFlags = (int)( block.motionParams[3] + 0.5f );
	int flags = requestedFlags & ( 1 | 16 );
	if ( !sceneEntry->materialSampleFlipY ) { flags |= 2; }
	if ( depthEntry != NULL && !depthEntry->materialSampleFlipY ) { flags |= 4; }
	if ( historyEntry != NULL && !historyEntry->materialSampleFlipY ) { flags |= 8; }
	imageBlock.motionParams[3] = (float)flags;
	const int uniformOffset = VK_Exec_InteractionUniformAlloc(
		&imageBlock, sizeof( imageBlock ) );
	if ( sceneSet == VK_NULL_HANDLE || depthSet == VK_NULL_HANDLE
			|| historySet == VK_NULL_HANDLE || velocitySet == VK_NULL_HANDLE || uniformOffset < 0
			|| !VK_Exec_SetRenderTarget( destination ) ) {
		VK_TemporalPresentation_ResumeCallerScope( scopeWasOpen );
		return false;
	}

	const VkPipeline pipeline =
		VK_TemporalPresentation_GetResolvePipeline();
	if ( pipeline == VK_NULL_HANDLE ) {
		return false;
	}
	VkViewport viewport;
	memset( &viewport, 0, sizeof( viewport ) );
	viewport.width = (float)vkExec.activeExtent.width;
	viewport.height = (float)vkExec.activeExtent.height;
	viewport.maxDepth = 1.0f;
	if ( outputViewport != NULL ) {
		// a tile of a larger-than-window capture: the whole capture, offset
		viewport = *outputViewport;
	}
	VkRect2D scissor;
	memset( &scissor, 0, sizeof( scissor ) );
	scissor.extent = vkExec.activeExtent;
	vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
	vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
	vkExec.boundScissorValid = false;
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetFrontFace( vkExec.cmd, VK_Exec_CanonicalFrontFace() );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( vkExec.cmd, VK_FALSE );
	}
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	VkDescriptorSet imageSets[4] = { sceneSet, depthSet, historySet, velocitySet };
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
		vkExec.interactionPipelineLayout, 0, 4, imageSets, 0, NULL );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
		vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
		1, &dynamicOffset );
	vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
	// This procedural pass writes top-down rows, regardless of the
	// convention used by geometric draws into offscreen targets.
	VK_Exec_MarkColorOrigin( true );
	return true;
}

// Upscales a single-sample, sampled image over the whole swapchain target
// with r_resolutionScaleMode 2 (sharpened by sharpness) or 3 (nearest),
// scene_scale.frag. Writes top-down rows. Callers own the admission decision.
static bool VK_TemporalPresentation_PresentScaledImage( idImage *sceneImage,
		vkImageEntry_t *sceneEntry, int mode, float sharpness ) {
	if ( sceneImage == NULL || sceneEntry == NULL || ( mode != 2 && mode != 3 )
			|| sceneEntry->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( sceneEntry->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) == 0
			|| ( !vkExec.frameOpen && !VK_GuiExecutor_BeginFrame() ) ) {
		return false;
	}
	const bool scopeWasOpen = vkExec.mainScopeOpen;
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( sceneEntry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	const VkDescriptorSet sceneSet = VK_GuiExecutor_GetImageDescriptor( sceneImage->GetDeviceHandle() );
	struct sceneScaleBlock_t {
		float scale[ 4 ];
		float flags[ 4 ];
	} block;
	memset( &block, 0, sizeof( block ) );
	block.scale[ 0 ] = 1.0f / (float)Max( 1, sceneEntry->width );
	block.scale[ 1 ] = 1.0f / (float)Max( 1, sceneEntry->height );
	block.scale[ 2 ] = idMath::ClampFloat( 0.0f, 1.5f, sharpness );
	block.scale[ 3 ] = (float)mode;
	block.flags[ 0 ] = sceneEntry->materialSampleFlipY ? 0.0f : 1.0f;
	const int uniformOffset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
	if ( sceneSet == VK_NULL_HANDLE || uniformOffset < 0 || !VK_Exec_SetRenderTarget( NULL ) ) {
		VK_TemporalPresentation_ResumeCallerScope( scopeWasOpen );
		return false;
	}
	const VkPipeline pipeline = VK_TemporalPresentation_GetScalePipeline();
	if ( pipeline == VK_NULL_HANDLE ) {
		return false;
	}
	VkViewport viewport;
	memset( &viewport, 0, sizeof( viewport ) );
	viewport.width = (float)vkExec.activeExtent.width;
	viewport.height = (float)vkExec.activeExtent.height;
	viewport.maxDepth = 1.0f;
	VkRect2D scissor;
	memset( &scissor, 0, sizeof( scissor ) );
	scissor.extent = vkExec.activeExtent;
	vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
	vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
	vkExec.boundScissorValid = false;
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetFrontFace( vkExec.cmd, VK_Exec_CanonicalFrontFace() );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( vkExec.cmd, VK_FALSE );
	}
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
		vkExec.interactionPipelineLayout, 0, 1, &sceneSet, 0, NULL );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
		vkExec.interactionPipelineLayout, 6, 1, &uniformSet, 1, &dynamicOffset );
	vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
	VK_Exec_MarkColorOrigin( true );
	static int loggedMode = 0;
	if ( loggedMode != mode ) {
		loggedMode = mode;
		common->Printf( "Vulkan: scaled scene %dx%d presented with r_resolutionScaleMode %d\n",
			sceneEntry->width, sceneEntry->height, mode );
	}
	return true;
}

// r_resolutionScaleMode 2 (sharpened) and 3 (nearest) for the renderer-owned
// scaled scene. Only a plain spatial upscale qualifies: the screen-space
// effects and the jitter recentering live in the resolve shader, which keeps
// those frames.
static bool VK_TemporalPresentation_DrawScaledScene( const viewDef_t *viewDef,
		idImage *sceneImage, vkImageEntry_t *sceneEntry ) {
	const int mode = idMath::ClampInt( 0, 3, r_resolutionScaleMode.GetInteger() );
	if ( ( mode != 2 && mode != 3 ) || viewDef->temporalJitterEnabled
			|| R_TemporalPresentation_ScreenSpaceEffectsRequested()
			|| ( sceneEntry->width == (int)VK_Exec_DefaultExtent().width
				&& sceneEntry->height == (int)VK_Exec_DefaultExtent().height ) ) {
		return false;
	}
	return VK_TemporalPresentation_PresentScaledImage( sceneImage, sceneEntry,
		mode, r_resolutionScaleSharpness.GetFloat() );
}

/*
====================
VK_GuiExecutor_PresentScaledScene

RC_PRESENT_SCALED_SCENE: the game's finished below-native scene over the whole
swapchain image with the queued r_resolutionScaleMode upscale. The front end
queued it in place of the game's own full-screen copy, so an accepted command
always fills the output: a scene the scale pipeline cannot draw takes the
plain bilinear spatial present instead.
====================
*/
bool VK_GuiExecutor_PresentScaledScene( const presentScaledSceneCommand_t &command ) {
	idImage *sceneImage = NULL;
	vkImageEntry_t *sceneEntry = NULL;
	if ( !VK_TemporalPresentation_GetColorTarget( command.sceneColorTarget,
			sceneImage, sceneEntry ) ) {
		return false;
	}
	if ( sceneEntry->width == command.sceneWidth
			&& sceneEntry->height == command.sceneHeight
			&& VK_TemporalPresentation_PresentScaledImage( sceneImage, sceneEntry,
				command.mode, command.sharpness ) ) {
		return true;
	}
	resolveTemporalPresentationCommand_t spatial;
	memset( &spatial, 0, sizeof( spatial ) );
	spatial.reactiveScale = 1.0f;
	vkTemporalResolveBlock_t block;
	VK_TemporalPresentation_FillResolveBlock( spatial,
		sceneEntry->width, sceneEntry->height, false, false, false, 0, block );
	return VK_TemporalPresentation_DrawResolve( NULL, sceneImage, sceneEntry,
		NULL, NULL, NULL, NULL, block );
}

static bool VK_TemporalPresentation_DrawPendingSceneSpatial(
		const viewDef_t *viewDef, idImage *sceneImage,
		vkImageEntry_t *sceneEntry, idImage *depthImage,
		vkImageEntry_t *depthEntry, const VkViewport *outputViewport ) {
	if ( viewDef == NULL || sceneImage == NULL || sceneEntry == NULL ) {
		return false;
	}
	// A capture tile is never upscaled: its scene is the capture's own size.
	if ( outputViewport == NULL
			&& VK_TemporalPresentation_DrawScaledScene( viewDef, sceneImage, sceneEntry ) ) {
		return true;
	}
	resolveTemporalPresentationCommand_t command;
	memset( &command, 0, sizeof( command ) );
	command.viewDef = viewDef;
	command.reactiveScale = 1.0f;
	command.advancedScreenSpace =
		R_TemporalPresentation_GetFrameState().advancedScreenSpace;
	vkTemporalResolveBlock_t block;
	VK_TemporalPresentation_FillResolveBlock( command,
		sceneEntry->width, sceneEntry->height, false, depthEntry != NULL,
		true, 0, block );
	if ( outputViewport != NULL ) {
		// the output is the whole capture, not the window it is drawn through
		block.sceneOutputExtent[2] = idMath::Fabs( outputViewport->width );
		block.sceneOutputExtent[3] = idMath::Fabs( outputViewport->height );
	}
	return VK_TemporalPresentation_DrawResolve( NULL, sceneImage, sceneEntry,
		depthImage, depthEntry, NULL, NULL, block, NULL, outputViewport );
}

static bool VK_TemporalPresentation_DrawResolvedColorToSwap(
		const resolveTemporalPresentationCommand_t &command,
		idImage *resolvedImage, vkImageEntry_t *resolvedEntry,
		int outputWidth, int outputHeight ) {
	if ( resolvedImage == NULL || resolvedEntry == NULL
			|| resolvedEntry->width != outputWidth
			|| resolvedEntry->height != outputHeight ) {
		return false;
	}
	resolveTemporalPresentationCommand_t presentCommand = command;
	memset( &presentCommand.advancedScreenSpace, 0,
		sizeof( presentCommand.advancedScreenSpace ) );
	vkTemporalResolveBlock_t block;
	VK_TemporalPresentation_FillResolveBlock( presentCommand,
		outputWidth, outputHeight, false, false, false, 0, block );
	// The resolved history already sits on the unjittered output grid: this
	// pass must not recenter it by the view's jitter again.
	block.temporalParams[0] = block.temporalParams[1] = 0.0f;
	// Sharpen only the presented image; the history keeps its unsharpened
	// samples. A history-less block reads no reactive regions, so slot 1
	// carries the amount (temporal_resolve.frag flag 16).
	const float sharpness = R_TemporalPresentation_PresentSharpness();
	if ( sharpness > 0.0f ) {
		block.motionParams[3] = (float)( (int)( block.motionParams[3] + 0.5f ) | 16 );
		block.reactiveRect1[0] = sharpness;
	}
	return VK_TemporalPresentation_DrawResolve( NULL,
		resolvedImage, resolvedEntry, NULL, NULL, NULL, NULL, block );
}

/*
====================
Window-view multisampling

OpenGL creates its window with r_multiSamples samples, so every 3D view it
draws straight to the window is antialiased: GUI renderDef windows, and
engine captures smaller than the window (envshot faces and the remote
cameras inside them). The swapchain is single-sample, and only the game's
scene target carries MSAA. A view that would draw straight to the window
therefore renders into a window-sized multisampled target instead. Its
rectangle is first seeded with the window's pixels, because a 3D view clears
only depth and draws over what the GUI put there. Afterwards the target is
resolved and only that rectangle is copied back. Any refusal leaves the view
native, exactly as before.

The target keeps the swapchain's top-down rows and viewport, not the
lower-origin convention of other offscreen targets. OpenGL's window stores
rows top-down too, so its samples sit mirrored relative to a lower-origin
target, and edge coverage only matches in the window's own convention.
Scene views (a capture's own view and the portal-sky/subview contributors
that share it) are left out: OpenGL renders a capture smaller than the
window single-sample, and full-window scenes already use the scene target.
====================
*/
static bool VK_WindowView_Refuse( const char *reason ) {
	if ( !vkExec.windowViewWarned ) {
		vkExec.windowViewWarned = true;
		common->Warning( "Vulkan: window view multisampling unavailable (%s); drawing the view single-sample", reason );
	}
	return false;
}

static bool VK_WindowView_EnsureTargets( int width, int height, int samples ) {
	if ( vkExec.windowViewRenderTexture != NULL && vkExec.windowViewResolveRenderTexture != NULL
			&& vkExec.windowViewWidth == width && vkExec.windowViewHeight == height
			&& vkExec.windowViewSamples == samples ) {
		return true;
	}
	vkExec.windowViewWidth = 0;
	vkExec.windowViewHeight = 0;
	vkExec.windowViewSamples = 0;
	if ( !VK_TemporalPresentation_AllocateSceneTarget( vkExec.windowViewColorImage,
				vkExec.windowViewDepthImage, vkExec.windowViewRenderTexture,
				"_vkWindowViewColor", "_vkWindowViewDepth", FMT_RGBA8, width, height, samples )
			|| !VK_TemporalPresentation_AllocateSceneTarget( vkExec.windowViewResolveColorImage,
				vkExec.windowViewResolveDepthImage, vkExec.windowViewResolveRenderTexture,
				"_vkWindowViewResolveColor", "_vkWindowViewResolveDepth", FMT_RGBA8, width, height, 0 ) ) {
		return VK_WindowView_Refuse( "allocation failed" );
	}
	if ( vkExec.windowViewColorImage->GetOpts().numMSAASamples <= 1 ) {
		return VK_WindowView_Refuse( "no multisampled colour target" );
	}
	if ( vkExec.windowViewRenderTexture->GetWidth() != width
			|| vkExec.windowViewRenderTexture->GetHeight() != height
			|| vkExec.windowViewResolveRenderTexture->GetWidth() != width
			|| vkExec.windowViewResolveRenderTexture->GetHeight() != height ) {
		return VK_WindowView_Refuse( "target size mismatch" );
	}
	vkExec.windowViewRenderTexture->SetDebugLabel( "Vulkan window view (multisampled)" );
	vkExec.windowViewResolveRenderTexture->SetDebugLabel( "Vulkan window view resolve" );
	vkExec.windowViewWidth = width;
	vkExec.windowViewHeight = height;
	vkExec.windowViewSamples = samples;
	return true;
}

static bool VK_WindowView_Begin( const viewDef_t *viewDef, vkSceneScaleState_t &state ) {
	state.windowMultisample = false;
	const int samples = r_multiSamples.GetInteger();
	// A VR eye or virtual screen standing in for the window keeps one sample.
	if ( !r_vkWindowViewMultisample.GetBool() || samples <= 1 || viewDef == NULL
			|| !vkExec.frameOpen || state.active || vkExecVROutputActive || vkExec.windowless
			|| backEnd.renderTexture != NULL || vkExec.activeRenderTexture != NULL
			|| vkExec.temporalScenePendingComposite ) {
		return false;
	}
	// The HDR scene path owns its own targets and composites to the window.
	if ( VK_HDRScene_Requested() || VK_HDRScene_PreviewRequested( viewDef )
			|| VK_TemporalPresentation_RootForView( viewDef ) != NULL ) {
		return false;
	}
	const int width = (int)vkCtx.swapchainExtent.width;
	const int height = (int)vkCtx.swapchainExtent.height;
	const int x = viewDef->viewport.x1;
	const int y = viewDef->viewport.y1;
	const int w = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int h = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	// Tiles of a capture larger than the window are offset outside it.
	if ( width <= 0 || height <= 0 || w <= 0 || h <= 0 || x < 0 || y < 0
			|| x + w > width || y + h > height ) {
		return false;
	}
	if ( !vkCtx.offscreenFrames && !vkCtx.swapchainTransferSrc ) {
		return VK_WindowView_Refuse( "the window cannot be read" );
	}
	if ( vkExec.temporalResolveVertModule == VK_NULL_HANDLE
			|| vkExec.temporalResolveFragModule == VK_NULL_HANDLE ) {
		return VK_WindowView_Refuse( "no copy shader" );
	}
	VkFilter filter = VK_FILTER_NEAREST;
	if ( !VK_TemporalPresentation_BlitSupported( vkCtx.swapchainFormat, filter )
			|| !VK_WindowView_EnsureTargets( width, height, samples ) ) {
		return false;
	}
	vkImageEntry_t *staging = NULL;
	vkImageEntry_t *stagingDepth = NULL;
	if ( !VK_Exec_RenderTextureEntries( vkExec.windowViewResolveRenderTexture, staging, stagingDepth )
			|| staging == NULL || staging->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( staging->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) == 0
			|| ( staging->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0
			|| ( staging->usage & VK_IMAGE_USAGE_SAMPLED_BIT ) == 0
			|| !VK_TemporalPresentation_BlitSupported( staging->format, filter ) ) {
		return VK_WindowView_Refuse( "unsupported staging image" );
	}

	// Stage the window's pixels under the view, in the window's top-down rows.
	const int top = height - ( y + h );
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VK_Exec_TransitionImage( staging, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	VkImageBlit region;
	memset( &region, 0, sizeof( region ) );
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.srcSubresource.layerCount = 1;
	region.srcOffsets[0].x = x;
	region.srcOffsets[0].y = top;
	region.srcOffsets[1].x = x + w;
	region.srcOffsets[1].y = top + h;
	region.srcOffsets[1].z = 1;
	region.dstSubresource = region.srcSubresource;
	region.dstOffsets[0] = region.srcOffsets[0];
	region.dstOffsets[1] = region.srcOffsets[1];
	vkCmdBlitImage( vkExec.cmd, vkExec.frameImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		staging->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, filter );
	staging->everUploaded = true;
	// top-down rows, which the copy pass writes unchanged
	staging->materialSampleFlipY = true;
	VK_Exec_TransitionImage( staging, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	if ( !VK_Exec_BeginMainRendering( false ) ) {
		return VK_WindowView_Refuse( "rendering did not resume" );
	}

	// Seed every sample of the multisampled target with those pixels.
	resolveTemporalPresentationCommand_t command;
	memset( &command, 0, sizeof( command ) );
	command.reactiveScale = 1.0f;
	vkTemporalResolveBlock_t block;
	VK_TemporalPresentation_FillResolveBlock( command, width, height,
		false, false, false, 0, block );
	if ( !VK_TemporalPresentation_DrawResolve( vkExec.windowViewRenderTexture,
			vkExec.windowViewResolveRenderTexture->GetColorImage( 0 ), staging,
			NULL, NULL, NULL, NULL, block ) ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		return VK_WindowView_Refuse( "seeding failed" );
	}
	state.windowMultisample = true;
	state.windowRect[0] = x;
	state.windowRect[1] = y;
	state.windowRect[2] = w;
	state.windowRect[3] = h;
	return true;
}

static void VK_WindowView_End( vkSceneScaleState_t &state ) {
	if ( !state.windowMultisample ) {
		return;
	}
	state.windowMultisample = false;
	if ( !vkExec.frameOpen || vkExec.windowViewRenderTexture == NULL
			|| vkExec.windowViewResolveRenderTexture == NULL ) {
		return;
	}
	vkImageEntry_t *resolved = NULL;
	vkImageEntry_t *resolvedDepth = NULL;
	const bool resolvedOk = VK_Exec_ResolveRenderTargets( vkExec.windowViewRenderTexture,
			vkExec.windowViewResolveRenderTexture, false )
		&& VK_Exec_RenderTextureEntries( vkExec.windowViewResolveRenderTexture, resolved, resolvedDepth )
		&& resolved != NULL && ( resolved->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) != 0;
	if ( !VK_Exec_SetRenderTarget( NULL ) ) {
		return;
	}
	if ( !resolvedOk ) {
		(void)VK_WindowView_Refuse( "resolve failed" );
		return;
	}
	const int x = state.windowRect[0];
	const int y = state.windowRect[1];
	const int w = state.windowRect[2];
	const int h = state.windowRect[3];
	const int height = (int)vkCtx.swapchainExtent.height;
	const int top = height - ( y + h );
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( resolved, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	VkImageBlit region;
	memset( &region, 0, sizeof( region ) );
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.srcSubresource.layerCount = 1;
	region.srcOffsets[0].x = x;
	region.srcOffsets[1].x = x + w;
	if ( resolved->materialSampleFlipY ) {
		region.srcOffsets[0].y = top;
		region.srcOffsets[1].y = top + h;
	} else {
		// lower-origin rows: the blit turns them back into the window's
		region.srcOffsets[0].y = y + h;
		region.srcOffsets[1].y = y;
	}
	region.srcOffsets[1].z = 1;
	region.dstSubresource = region.srcSubresource;
	region.dstOffsets[0].x = x;
	region.dstOffsets[0].y = top;
	region.dstOffsets[1].x = x + w;
	region.dstOffsets[1].y = top + h;
	region.dstOffsets[1].z = 1;
	vkCmdBlitImage( vkExec.cmd, resolved->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		vkExec.frameImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST );
	VK_Exec_TransitionImage( resolved, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	(void)VK_Exec_BeginMainRendering( false );
}

static bool VK_TemporalPresentation_BlitColorToSwap(
		vkImageEntry_t *sourceEntry, int width, int height ) {
	if ( sourceEntry == NULL || sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT
			|| ( sourceEntry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0
			|| width != (int)VK_Exec_DefaultExtent().width
			|| height != (int)VK_Exec_DefaultExtent().height
			|| !VK_Exec_SetRenderTarget( NULL ) ) {
		return false;
	}
	VkFilter filter = VK_FILTER_NEAREST;
	if ( ( !vkCtx.offscreenFrames && !vkCtx.hdrOutput && !vkCtx.swapchainTransferDst )
			|| !VK_TemporalPresentation_BlitSupported( sourceEntry->format, filter ) ) {
		return false;
	}
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	VkImageBlit region;
	memset( &region, 0, sizeof( region ) );
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.srcSubresource.layerCount = 1;
	region.srcOffsets[1].x = width;
	region.srcOffsets[0].y = !sourceEntry->materialSampleFlipY ? height : 0;
	region.srcOffsets[1].y = !sourceEntry->materialSampleFlipY ? 0 : height;
	region.srcOffsets[1].z = 1;
	region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.dstSubresource.layerCount = 1;
	region.dstOffsets[1].x = width;
	region.dstOffsets[1].y = height;
	region.dstOffsets[1].z = 1;
	vkCmdBlitImage( vkExec.cmd, sourceEntry->image,
		VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		VK_Exec_DefaultColorImage(),
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, filter );
	VK_Exec_TransitionImage( sourceEntry,
		VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionSwapchain( VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
	return VK_Exec_BeginMainRendering( false );
}

static void VK_TemporalPresentation_InvalidateAcceptedNoWrite(
		const resolveTemporalPresentationCommand_t &command,
		const char *reason ) {
	VK_PostProcess_ResetTemporalMotion();
	// Effect-only presentation deliberately has no history write target. That
	// is a successful current-frame resolve, not a temporal discontinuity; do
	// not churn the shared history generation once per frame while a leaf is on.
	if ( !command.presentation.temporalAARequested
			|| command.captureFrame || R_SubmittedTakingScreenshot()
			|| command.historyGeneration
				!= R_TemporalPresentation_HistoryGeneration() ) {
		return;
	}
	R_TemporalPresentation_InvalidateHistory( reason );
	vkExec.temporalHistoryGenerationSeen =
		R_TemporalPresentation_HistoryGeneration();
}

// How one resolve ended, for rendererTemporalPresentationStatus.
struct vkTemporalResolveRecord_t {
	temporalResolveOutcome_t	outcome;
	const char *				reason;
	int							velocity;
};

static bool VK_TemporalPresentation_ResolveTargetsRecorded(
		const resolveTemporalPresentationCommand_t &sourceCommand,
		bool trackExternalHistory, bool *historyAdvanced,
		vkTemporalResolveRecord_t &record ) {
	if ( historyAdvanced != NULL ) {
		*historyAdvanced = false;
	}
	resolveTemporalPresentationCommand_t command = sourceCommand;
	if ( R_SubmittedTakingScreenshot() ) {
		command.captureFrame = true;
		command.historyValid = false;
	}

	idImage *sceneImage = NULL;
	idImage *depthImage = NULL;
	idImage *historyReadImage = NULL;
	idImage *historyWriteImage = NULL;
	vkImageEntry_t *sceneEntry = NULL;
	vkImageEntry_t *depthEntry = NULL;
	vkImageEntry_t *historyReadEntry = NULL;
	vkImageEntry_t *historyWriteEntry = NULL;
	if ( !VK_TemporalPresentation_GetColorTarget( command.sceneColorTarget,
			sceneImage, sceneEntry ) ) {
		VK_TemporalPresentation_InvalidateAcceptedNoWrite( command,
			"Vulkan temporal scene color is unavailable" );
		record.outcome = TEMPORAL_RESOLVE_FALLBACK;
		record.reason = "scene color unavailable";
		return false;
	}
	const bool depthResident = VK_TemporalPresentation_GetDepthTarget(
		command.sceneDepthTarget, depthImage, depthEntry );
	const bool depthReady = depthResident
		&& ( command.captureFrame
			? VK_TemporalPresentation_DepthCurrentForCapture( command.sceneDepthTarget, depthImage )
			: VK_TemporalPresentation_DepthStampMatches(
				command.sceneDepthTarget, depthImage,
				command.historyGeneration ) );
	const bool writeReady = !command.captureFrame
		&& VK_TemporalPresentation_GetColorTarget( command.historyWriteTarget,
			historyWriteImage, historyWriteEntry );
	const bool readReady = !command.captureFrame
		&& command.historyReadTarget != NULL
		&& VK_TemporalPresentation_GetColorTarget( command.historyReadTarget,
			historyReadImage, historyReadEntry );

	bool historyResourceChanged = false;
	if ( trackExternalHistory && !command.captureFrame && writeReady ) {
		historyResourceChanged |=
			VK_TemporalPresentation_TrackHistoryTarget(
				command.historyWriteTarget );
	}
	if ( trackExternalHistory && !command.captureFrame && readReady ) {
		historyResourceChanged |=
			VK_TemporalPresentation_TrackHistoryTarget(
				command.historyReadTarget );
	}
	if ( historyResourceChanged ) {
		// A swapchain/output reset can retire these images before this queued
		// command executes. Do not advance the shared generation twice for the
		// same reset; a replacement under the still-current generation does own
		// a new invalidation.
		if ( command.historyGeneration
				== R_TemporalPresentation_HistoryGeneration() ) {
			R_TemporalPresentation_InvalidateHistory(
				"Vulkan temporal history resource changed" );
		}
		vkExec.temporalHistoryGenerationSeen =
			R_TemporalPresentation_HistoryGeneration();
		command.historyValid = false;
	}

	const int sceneWidth = sceneEntry->width;
	const int sceneHeight = sceneEntry->height;
	const int outputWidth = (int)VK_Exec_DefaultExtent().width;
	const int outputHeight = (int)VK_Exec_DefaultExtent().height;
	const bool presentationMatches = command.presentation.frameNumber
			== backEnd.frameCount
		&& command.presentation.outputWidth == outputWidth
		&& command.presentation.outputHeight == outputHeight
		&& command.presentation.sceneWidth == sceneWidth
		&& command.presentation.sceneHeight == sceneHeight;
	const bool writeMatches = writeReady
		&& historyWriteEntry->width == outputWidth
		&& historyWriteEntry->height == outputHeight;
	const bool readMatches = readReady
		&& historyReadEntry->width == outputWidth
		&& historyReadEntry->height == outputHeight;
	const bool generationMatches = command.historyGeneration
		== R_TemporalPresentation_HistoryGeneration();
	const bool viewHistoryReady = command.viewDef != NULL
		&& command.viewDef->temporalPrepared
		&& command.viewDef->temporalHistoryValid
		&& command.viewDef->temporalPreviousProjectionValid
		&& command.viewDef->temporalHistoryGeneration
			== command.historyGeneration;
	const bool historyValid = !command.captureFrame && command.historyValid
		&& presentationMatches && generationMatches
		&& command.presentation.historyGeneration == command.historyGeneration
		&& viewHistoryReady
		&& depthReady && readMatches
		&& command.historyReadTarget != command.historyWriteTarget
		&& historyReadEntry->image != sceneEntry->image
		&& ( !writeReady || historyReadEntry->image != historyWriteEntry->image );
	const bool writeHistory = !command.captureFrame && presentationMatches
		&& generationMatches
		&& command.presentation.historyGeneration == command.historyGeneration
		&& depthReady && writeMatches
		&& historyWriteEntry->image != sceneEntry->image;

	if ( !writeHistory ) {
		// Capture and every validated failure path go directly to the native
		// output. No game history target is bound, sampled, or mutated. Recenter
		// the current projection so a shader/resource fallback cannot expose its
		// per-frame jitter at native output.
		VK_TemporalPresentation_InvalidateAcceptedNoWrite( command, depthReady
			? "Vulkan temporal history write unavailable"
			: "Vulkan temporal depth is not current" );
		if ( command.captureFrame ) {
			record.outcome = TEMPORAL_RESOLVE_CAPTURE;
			record.reason = NULL;
		} else if ( !command.presentation.temporalAARequested ) {
			record.outcome = TEMPORAL_RESOLVE_SPATIAL;
			record.reason = NULL;
		} else {
			record.outcome = TEMPORAL_RESOLVE_FALLBACK;
			record.reason = !depthReady ? "scene depth not current"
				: ( !presentationMatches ? "presentation extent changed"
					: ( !generationMatches ? "history generation changed" : "history target unavailable" ) );
		}
		vkTemporalResolveBlock_t spatialBlock;
		VK_TemporalPresentation_FillResolveBlock( command, sceneWidth,
			sceneHeight, false, depthReady, true, 0, spatialBlock );
		return VK_TemporalPresentation_DrawResolve( NULL, sceneImage,
			sceneEntry, depthReady ? depthImage : NULL,
			depthReady ? depthEntry : NULL, NULL, NULL, spatialBlock );
	}

	bool velocityComplete = false;
	idImage *velocityImage = VK_PostProcess_TemporalMotionVectors( command.viewDef,
		depthImage, sceneWidth, sceneHeight, command.historyGeneration,
		historyValid, velocityComplete );
	// A complete pass owned every moving surface per pixel (exact vectors for
	// rigid, posed and weapon surfaces, reactive coverage for the rest); only
	// an incomplete one falls back to conservative screen regions.
	const bool perPixelOwnership = velocityComplete && velocityImage != NULL;
	const unsigned int exactMotionDomains = perPixelOwnership
		? ( TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_RIGID )
			| TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_SKINNED )
			| TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_DEFORM )
			| TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_VIEW_MODEL ) )
		: 0u;
	// An upscaled scene is sampled where each output pixel lies in the
	// jittered frame, so successive frames register on the output grid and
	// accumulate detail. At native resolution the raw jittered samples are the
	// sub-pixel samples the history integrates.
	const bool registerScene = sceneWidth != outputWidth || sceneHeight != outputHeight;
	vkTemporalResolveBlock_t normalBlock;
	VK_TemporalPresentation_FillResolveBlock( command, sceneWidth,
		sceneHeight, historyValid, depthReady, registerScene, 0, normalBlock,
		exactMotionDomains, velocityImage != NULL, perPixelOwnership );
	if ( !VK_TemporalPresentation_DrawResolve(
			command.historyWriteTarget, sceneImage, sceneEntry,
			depthReady ? depthImage : NULL, depthReady ? depthEntry : NULL,
			historyValid ? historyReadImage : NULL,
			historyValid ? historyReadEntry : NULL, normalBlock, velocityImage )
			|| !VK_Exec_SetRenderTarget( NULL ) ) {
		// Fail closed to a spatial present without sampling or further mutating
		// history. The game will reject this generation on the next frame.
		VK_TemporalPresentation_InvalidateAcceptedNoWrite( command,
			"Vulkan temporal resolve execution failed" );
		record.outcome = TEMPORAL_RESOLVE_FALLBACK;
		record.reason = "resolve pass failed";
		vkTemporalResolveBlock_t spatialBlock;
		VK_TemporalPresentation_FillResolveBlock( command, sceneWidth,
			sceneHeight, false, depthReady, true, 0, spatialBlock );
		return VK_TemporalPresentation_DrawResolve( NULL, sceneImage,
			sceneEntry, depthReady ? depthImage : NULL,
			depthReady ? depthEntry : NULL, NULL, NULL, spatialBlock );
	}

	// Model transforms and color history now describe the same completed draw.
	VK_PostProcess_CommitTemporalMotion( command.viewDef, sceneWidth, sceneHeight,
		command.historyGeneration );
	record.outcome = !command.presentation.temporalAARequested ? TEMPORAL_RESOLVE_SPATIAL
		: ( historyValid ? TEMPORAL_RESOLVE_HISTORY : TEMPORAL_RESOLVE_SEEDED );
	record.reason = NULL;
	record.velocity = !historyValid ? -1
		: ( velocityImage == NULL ? 0 : ( velocityComplete ? 2 : 1 ) );
	const int debugMode = idMath::ClampInt( 0, 3, command.debugMode );
	if ( debugMode != 0 ) {
		vkTemporalResolveBlock_t debugBlock;
		VK_TemporalPresentation_FillResolveBlock( command, sceneWidth,
			sceneHeight, historyValid, depthReady, registerScene,
			debugMode, debugBlock, exactMotionDomains, velocityImage != NULL,
			perPixelOwnership );
		const bool presented = VK_TemporalPresentation_DrawResolve(
			NULL, sceneImage,
			sceneEntry, depthReady ? depthImage : NULL,
			depthReady ? depthEntry : NULL,
			historyValid ? historyReadImage : NULL,
			historyValid ? historyReadEntry : NULL, debugBlock, velocityImage );
		if ( presented && historyAdvanced != NULL ) {
			*historyAdvanced = true;
		}
		return presented;
	}
	const bool presented = VK_TemporalPresentation_DrawResolvedColorToSwap(
		command, historyWriteImage, historyWriteEntry,
		outputWidth, outputHeight )
		|| VK_TemporalPresentation_BlitColorToSwap(
			historyWriteEntry, outputWidth, outputHeight );
	if ( presented && historyAdvanced != NULL ) {
		*historyAdvanced = true;
	}
	return presented;
}

static bool VK_TemporalPresentation_ResolveTargets(
		const resolveTemporalPresentationCommand_t &sourceCommand,
		bool trackExternalHistory, bool *historyAdvanced ) {
	vkTemporalResolveRecord_t record = { TEMPORAL_RESOLVE_FALLBACK, "unrecorded", -1 };
	const bool presented = VK_TemporalPresentation_ResolveTargetsRecorded(
		sourceCommand, trackExternalHistory, historyAdvanced, record );
	if ( presented ) {
		R_TemporalPresentation_RecordResolve( record.outcome, record.reason, record.velocity );
	} else {
		R_TemporalPresentation_RecordResolve( TEMPORAL_RESOLVE_FALLBACK,
			record.outcome == TEMPORAL_RESOLVE_FALLBACK && record.reason != NULL
				? record.reason : "present failed", record.velocity );
	}
	return presented;
}

bool VK_GuiExecutor_ResolveTemporalPresentation(
		const resolveTemporalPresentationCommand_t &sourceCommand ) {
	if ( !VK_GuiExecutor_BeginFrame() ) {
		VK_TemporalPresentation_InvalidateAcceptedNoWrite( sourceCommand,
			"Vulkan temporal frame is unavailable" );
		R_TemporalPresentation_RecordResolve( TEMPORAL_RESOLVE_FALLBACK, "frame unavailable", -1 );
		return false;
	}
	if ( vkExec.temporalScenePendingComposite
			&& !VK_TemporalPresentation_CompositePendingScene() ) {
		VK_TemporalPresentation_InvalidateAcceptedNoWrite( sourceCommand,
			"Vulkan temporal scene composite blocked command execution" );
		R_TemporalPresentation_RecordResolve( TEMPORAL_RESOLVE_FALLBACK, "scene composite blocked", -1 );
		return false;
	}
	VK_TemporalPresentation_ObserveHistoryAndCapture();
	return VK_TemporalPresentation_ResolveTargets(
		sourceCommand, true, NULL );
}

int VK_Exec_InteractionUniformCheckpoint( void ) {
	return vkExec.frameSlot >= 0 && vkExec.frameSlot < VK_FRAMES_IN_FLIGHT
		? vkExec.uniformRings[ vkExec.frameSlot ].cursor : -1;
}

void VK_Exec_InteractionUniformRestore( int checkpoint ) {
	if ( vkExec.frameSlot < 0 || vkExec.frameSlot >= VK_FRAMES_IN_FLIGHT
			|| checkpoint < 0
			|| checkpoint > vkExec.uniformRings[ vkExec.frameSlot ].capacity ) {
		return;
	}
	vkExec.uniformRings[ vkExec.frameSlot ].cursor = checkpoint;
}

// Shadow receiver blocks use a larger descriptor range for four localized
// projected cascades. Point receivers share set 7 and use this allocator too,
// keeping every set-7 dynamic descriptor valid through the full 512 bytes.
int VK_Exec_ShadowUniformAlloc( const void *data, int bytes ) {
	if ( bytes > VK_SHADOW_UNIFORM_SLICE_BYTES ) {
		return -1;
	}
	const int alignment =
			VK_Exec_UniformSliceAlignment( VK_SHADOW_UNIFORM_SLICE_BYTES );
	return alignment > 0
			? VK_Ring_Alloc( vkExec.uniformRings[ vkExec.frameSlot ],
					data, bytes, alignment )
			: -1;
}

// Points bindings 3-5 of one shadow set at the published moment views and
// binding 6 at the shared 64x64 blue-noise tile. A set is written only before
// it is first bound, or with the device idle.
static void VK_Exec_WriteShadowMomentBindings( VkDescriptorSet set ) {
	if ( set == VK_NULL_HANDLE || vkExec.shadowMomentSampler == VK_NULL_HANDLE
			|| vkExec.shadowBlueNoiseView == VK_NULL_HANDLE
			|| vkExec.shadowBlueNoiseSampler == VK_NULL_HANDLE ) {
		return;
	}
	VkDescriptorImageInfo imageInfos[ 4 ];
	VkWriteDescriptorSet writes[ 4 ];
	memset( imageInfos, 0, sizeof( imageInfos ) );
	memset( writes, 0, sizeof( writes ) );
	for ( int i = 0; i < 3; i++ ) {
		if ( vkExec.shadowMomentViews[ i ] == VK_NULL_HANDLE ) {
			return;
		}
		imageInfos[ i ].sampler = vkExec.shadowMomentSampler;
		imageInfos[ i ].imageView = vkExec.shadowMomentViews[ i ];
		imageInfos[ i ].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		writes[ i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ i ].dstSet = set;
		writes[ i ].dstBinding = (uint32_t)( 3 + i );
		writes[ i ].descriptorCount = 1;
		writes[ i ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[ i ].pImageInfo = &imageInfos[ i ];
	}
	imageInfos[ 3 ].sampler = vkExec.shadowBlueNoiseSampler;
	imageInfos[ 3 ].imageView = vkExec.shadowBlueNoiseView;
	imageInfos[ 3 ].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	writes[ 3 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[ 3 ].dstSet = set;
	writes[ 3 ].dstBinding = 6;
	writes[ 3 ].descriptorCount = 1;
	writes[ 3 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[ 3 ].pImageInfo = &imageInfos[ 3 ];
	vkUpdateDescriptorSets( vkCtx.device, 4, writes, 0, NULL );
}

bool VK_Exec_SetShadowBlueNoiseView( VkImageView view, VkSampler sampler ) {
	if ( view == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE ) {
		return false;
	}
	vkExec.shadowBlueNoiseView = view;
	vkExec.shadowBlueNoiseSampler = sampler;
	return true;
}

// vk_ShadowMap publishes the translucent moment views (the moment atlas, or
// its cleared placeholder) before it creates any shadow resource, and again
// with the device idle whenever the atlas comes or goes. Every frame slot's
// atlas set is rewritten here; the shadow module rewrites its cube sets.
bool VK_Exec_SetShadowMomentViews( const VkImageView views[ 3 ], VkSampler sampler ) {
	if ( views == NULL || sampler == VK_NULL_HANDLE ) {
		return false;
	}
	for ( int i = 0; i < 3; i++ ) {
		if ( views[ i ] == VK_NULL_HANDLE ) {
			return false;
		}
		vkExec.shadowMomentViews[ i ] = views[ i ];
	}
	vkExec.shadowMomentSampler = sampler;
	if ( vkExec.initialized ) {
		for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
			VK_Exec_WriteShadowMomentBindings( vkExec.shadowSets[ i ] );
		}
	}
	return true;
}

bool VK_Exec_ShadowMomentViewsPublished( void ) {
	return vkExec.shadowMomentSampler != VK_NULL_HANDLE
		&& vkExec.shadowBlueNoiseView != VK_NULL_HANDLE
		&& vkExec.shadowBlueNoiseSampler != VK_NULL_HANDLE;
}

void VK_Exec_RefreshShadowMomentSets( VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ] ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VK_Exec_WriteShadowMomentBindings( sets[ i ] );
	}
}

// the frame slot's shadow set (atlas compare/raw samplers + shadow-block
// ring), or NULL until both atlas descriptors have been written
VkDescriptorSet VK_Exec_ShadowDescriptorSet( void ) {
	return vkExec.shadowSetsHaveAtlas ? vkExec.shadowSets[ vkExec.frameSlot ] : VK_NULL_HANDLE;
}

// (re)points every frame slot's shadow set at the atlas view + compare/raw
// samplers (vk_ShadowMap.cpp calls this at atlas creation, before the set is
// ever bound; recreation waits the device idle first). Any NULL clears.
bool VK_Exec_UpdateShadowAtlasDescriptors( VkImageView view,
		VkSampler compareSampler, VkSampler rawSampler ) {
	vkExec.shadowSetsHaveAtlas = false;
	if ( view == VK_NULL_HANDLE ||
			compareSampler == VK_NULL_HANDLE ||
			rawSampler == VK_NULL_HANDLE ) {
		return true;
	}
	// A bindable set needs valid moment bindings too.
	if ( !vkExec.initialized || !VK_Exec_ShadowMomentViewsPublished() ) {
		return false;
	}
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( vkExec.shadowSets[ i ] == VK_NULL_HANDLE ) {
			return false;
		}
		VkDescriptorImageInfo imageInfos[ 2 ];
		memset( imageInfos, 0, sizeof( imageInfos ) );
		imageInfos[ 0 ].sampler = compareSampler;
		imageInfos[ 1 ].sampler = rawSampler;
		for ( int imageIndex = 0; imageIndex < 2; imageIndex++ ) {
			imageInfos[ imageIndex ].imageView = view;
			imageInfos[ imageIndex ].imageLayout =
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		}
		VkWriteDescriptorSet writes[ 2 ];
		memset( writes, 0, sizeof( writes ) );
		for ( int writeIndex = 0; writeIndex < 2; writeIndex++ ) {
			writes[ writeIndex ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ writeIndex ].dstSet = vkExec.shadowSets[ i ];
			writes[ writeIndex ].dstBinding = writeIndex == 0 ? 0 : 2;
			writes[ writeIndex ].descriptorCount = 1;
			writes[ writeIndex ].descriptorType =
					VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[ writeIndex ].pImageInfo = &imageInfos[ writeIndex ];
		}
		vkUpdateDescriptorSets( vkCtx.device, 2, writes, 0, NULL );
		VK_Exec_WriteShadowMomentBindings( vkExec.shadowSets[ i ] );
	}
	vkExec.shadowSetsHaveAtlas = true;
	return true;
}

// allocates (first use) and points one frame slot's shadow set at a depth
// image view + compare/raw samplers; binding 1 is that slot's uniform ring
// (the same shadow set layout as the atlas set, so every shadowed pipeline
// stays set-7 compatible). imageLayout is the layout the image is in whenever
// the set is drawn with. The caller answers for the set being bound neither by
// a frame still in flight nor by the commands already recorded.
bool VK_Exec_WriteShadowImageSet( VkImageView view,
		VkSampler compareSampler, VkSampler rawSampler,
		VkImageLayout imageLayout,
		VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ], int slot ) {
	if ( !vkExec.initialized || view == VK_NULL_HANDLE ||
			compareSampler == VK_NULL_HANDLE ||
			rawSampler == VK_NULL_HANDLE ||
			slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ||
			!VK_Exec_ShadowMomentViewsPublished() ) {
		return false;
	}
	if ( sets[ slot ] == VK_NULL_HANDLE ) {
		VkDescriptorSetAllocateInfo dsai;
		memset( &dsai, 0, sizeof( dsai ) );
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkExec.descriptorPool;
		dsai.descriptorSetCount = 1;
		dsai.pSetLayouts = &vkExec.shadowSetLayout;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, &sets[ slot ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: shadow map descriptor set allocation failed" );
			sets[ slot ] = VK_NULL_HANDLE;
			return false;
		}
		VkDescriptorBufferInfo bufferInfo;
		bufferInfo.buffer = vkExec.uniformRings[ slot ].buffer;
		bufferInfo.offset = 0;
		bufferInfo.range = VK_SHADOW_UNIFORM_SLICE_BYTES;
		VkWriteDescriptorSet ringWrite;
		memset( &ringWrite, 0, sizeof( ringWrite ) );
		ringWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ringWrite.dstSet = sets[ slot ];
		ringWrite.dstBinding = 1;
		ringWrite.descriptorCount = 1;
		ringWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		ringWrite.pBufferInfo = &bufferInfo;
		vkUpdateDescriptorSets( vkCtx.device, 1, &ringWrite, 0, NULL );
	}

	VkDescriptorImageInfo imageInfos[ 2 ];
	memset( imageInfos, 0, sizeof( imageInfos ) );
	imageInfos[ 0 ].sampler = compareSampler;
	imageInfos[ 1 ].sampler = rawSampler;
	for ( int imageIndex = 0; imageIndex < 2; imageIndex++ ) {
		imageInfos[ imageIndex ].imageView = view;
		imageInfos[ imageIndex ].imageLayout = imageLayout;
	}
	VkWriteDescriptorSet writes[ 2 ];
	memset( writes, 0, sizeof( writes ) );
	for ( int writeIndex = 0; writeIndex < 2; writeIndex++ ) {
		writes[ writeIndex ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ writeIndex ].dstSet = sets[ slot ];
		writes[ writeIndex ].dstBinding = writeIndex == 0 ? 0 : 2;
		writes[ writeIndex ].descriptorCount = 1;
		writes[ writeIndex ].descriptorType =
				VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[ writeIndex ].pImageInfo = &imageInfos[ writeIndex ];
	}
	vkUpdateDescriptorSets( vkCtx.device, 2, writes, 0, NULL );
	VK_Exec_WriteShadowMomentBindings( sets[ slot ] );
	return true;
}

// points one point-light cube's per-frame-slot shadow sets at the cube view.
// Called at cube creation, before the sets are ever bound; recreation waits
// the device idle first.
bool VK_Exec_CreateShadowCubeSets( VkImageView cubeView,
		VkSampler compareSampler, VkSampler rawSampler,
		VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ] ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( !VK_Exec_WriteShadowImageSet( cubeView, compareSampler, rawSampler,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, sets, i ) ) {
			return false;
		}
	}
	return true;
}

void VK_Exec_FreeShadowCubeSets( VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ] ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( sets[ i ] != VK_NULL_HANDLE && vkExec.initialized && vkExec.descriptorPool != VK_NULL_HANDLE ) {
			vkFreeDescriptorSets( vkCtx.device, vkExec.descriptorPool, 1, &sets[ i ] );
		}
		sets[ i ] = VK_NULL_HANDLE;
	}
}

// the RB_STD_T_RenderShaderPasses ambient-stage walk shared by 2D views and
// the world ambient passes. Geometry and scissor are already bound; mvp is
// clip-z fixed. worldDepthState additionally applies each stage's GLS depth
// bits. Cube texgens (skybox/wobblesky/diffuse) draw through the cube
// pipeline and non-bumpy reflection stages use the environment pipeline.
static float VK_Exec_AlphaTestModeValue( const shaderStage_t *stage ) {
	if ( stage == NULL || !stage->hasAlphaTest ) {
		return 0.0f;
	}
	if ( stage->alphaTestMode == GL_LESS ) {
		return -1.0f;
	}
	if ( stage->alphaTestMode == GL_EQUAL ) {
		return 2.0f;
	}
	return 1.0f;
}

static void VK_Exec_ClampClassicStageColor( float color[4], bool usesVertexColor ) {
	// Match the legacy fixed-function path, not programmable material uniforms.
	// glColor primary values are clamped before texture modulation even in HDR.
	// With a vertex-color array, the stage tint is instead a texture-environment
	// constant: GL's default FIXED_ONLY fragment clamp leaves it unbounded if
	// any active color attachment is floating-point. Check the actual target,
	// since GUI, subviews and mixed HDR attachments need not follow r_hdrToneMap.
	if ( usesVertexColor ) {
		// The extra preview attachment stores only PBR radiance. It must not
		// change fixed-function clamping in the original classic color domain.
		const uint32_t count = VK_HDRScene_PreviewAccumulating() ? 1 : vkExec.activePipelineTarget.colorCount;
		for ( uint32_t i = 0; i < count; ++i ) {
			// FMT_RGBA16F is the engine's floating-point color image format.
			if ( vkExec.activePipelineTarget.colorFormats[i] == VK_FORMAT_R16G16B16A16_SFLOAT ) {
				return;
			}
		}
	}
	for ( int i = 0; i < 4; ++i ) {
		color[i] = idMath::ClampFloat( 0.0f, 1.0f, color[i] );
	}
}

static void VK_Exec_SetPushTextureMatrix( const shaderStage_t *stage,
		const float *registers, vkGuiPushConstants_t &push ) {
	push.texMatrixS[ 0 ] = 1.0f;
	push.texMatrixS[ 1 ] = 0.0f;
	push.texMatrixS[ 2 ] = 0.0f;
	push.texMatrixS[ 3 ] = 0.0f;
	push.texMatrixT[ 0 ] = 0.0f;
	push.texMatrixT[ 1 ] = 1.0f;
	push.texMatrixT[ 2 ] = 0.0f;
	push.texMatrixT[ 3 ] = 0.0f;
	push.params[ 3 ] = 0.0f;
	if ( stage == NULL || !stage->texture.hasMatrix || registers == NULL ) {
		return;
	}
	float matrix[ 16 ];
	RB_GetShaderTextureMatrix( registers, &stage->texture, matrix );
	push.texMatrixS[ 0 ] = matrix[ 0 ];
	push.texMatrixS[ 1 ] = matrix[ 4 ];
	push.texMatrixS[ 3 ] = matrix[ 12 ];
	push.texMatrixT[ 0 ] = matrix[ 1 ];
	push.texMatrixT[ 1 ] = matrix[ 5 ];
	push.texMatrixT[ 3 ] = matrix[ 13 ];
	push.params[ 3 ] = 1.0f;
}

static void VK_Exec_FlipPushTextureY( vkGuiPushConstants_t &push ) {
	// Apply after the authored transform: sample V becomes 1 - transformed V.
	for ( int component = 0; component < 3; ++component ) {
		push.texMatrixT[component] = -push.texMatrixT[component];
	}
	push.texMatrixT[3] = 1.0f - push.texMatrixT[3];
	push.params[3] = 1.0f;
}

struct vkAmbientStageBindCache_t {
	VkPipeline			pipeline;
	VkPipelineLayout	layout;
	VkDescriptorSet		set0;
	VkCompareOp			depthCompareOp;
	int					depthWrite;
	uint64				scopeGeneration;

	vkAmbientStageBindCache_t() { Reset(); }
	void Reset( uint64 generation = 0 ) {
		pipeline = VK_NULL_HANDLE;
		layout = VK_NULL_HANDLE;
		set0 = VK_NULL_HANDLE;
		depthCompareOp = VK_COMPARE_OP_MAX_ENUM;
		depthWrite = -1;
		scopeGeneration = generation;
	}
	void SyncScope( uint64 generation ) {
		if ( scopeGeneration != generation ) {
			Reset( generation );
		}
	}
};

static void VK_Exec_RestoreSurfaceState( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const idMaterial *shader, bool worldDepthState,
		vkAmbientStageBindCache_t *bindCache = NULL ) {
	if ( bindCache != NULL ) {
		bindCache->Reset( vkExec.mainScopeGeneration );
	}
	VK_Exec_InvalidateStateCache();
	VK_Exec_CmdSetDepthTestEnable( cmd, worldDepthState ? VK_TRUE : VK_FALSE );
	if ( !worldDepthState || viewDef == NULL || shader == NULL ) {
		return;
	}
	if ( VK_Exec_SurfaceMirrored( drawSurf ) ) {
		VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() == VK_FRONT_FACE_CLOCKWISE
			? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE );
	}
	switch ( shader->GetCullType() ) {
		case CT_TWO_SIDED:
			VK_Exec_CmdSetCullMode( cmd, VK_CULL_MODE_NONE );
			break;
		case CT_BACK_SIDED:
			VK_Exec_CmdSetCullMode( cmd,
					viewDef->isMirror ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT );
			break;
		default:
			VK_Exec_CmdSetCullMode( cmd,
					viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );
			break;
	}
	if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
		VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * shader->GetPolygonOffset(),
				r_offsetFactor.GetFloat() );
	} else {
		VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	}
}

static void VK_Exec_SetProgramStageDepthState( VkCommandBuffer cmd,
		const shaderStage_t *stage, bool worldDepthState ) {
	if ( !worldDepthState ) {
		return;
	}
	const int bits = stage->drawStateBits;
	VkCompareOp compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	if ( bits & GLS_DEPTHFUNC_EQUAL ) {
		compareOp = VK_COMPARE_OP_EQUAL;
	} else if ( bits & GLS_DEPTHFUNC_ALWAYS ) {
		compareOp = VK_COMPARE_OP_ALWAYS;
	}
	vkCmdSetDepthCompareOp( cmd, compareOp );
	const bool depthWrite = ( bits & GLS_DEPTHMASK ) == 0;
	if ( depthWrite ) {
		vkExec.currentDepthClean = false;
	}
	vkCmdSetDepthWriteEnable( cmd, depthWrite ? VK_TRUE : VK_FALSE );
}

static bool VK_Exec_DrawBumpyProgramStage( const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const srfTriangles_t *tri, const float mvp[ 16 ],
		bool worldDepthState, const shaderStage_t *stage ) {
	const newShaderStage_t *newStage = stage->newStage;
	if ( drawSurf->space == NULL || newStage->numFragmentProgramImages < 2
			|| newStage->fragmentProgramImages[ 0 ] == NULL
			|| newStage->fragmentProgramImages[ 1 ] == NULL ) {
		return false;
	}

	idImage *cubeImage = newStage->fragmentProgramImages[ 0 ];
	idImage *bumpImage = newStage->fragmentProgramImages[ 1 ];
	const vkImageEntry_t *cubeEntry =
			VK_Image_GetEntry( cubeImage->GetDeviceHandle() );
	const vkImageEntry_t *bumpEntry =
			VK_Image_GetEntry( bumpImage->GetDeviceHandle() );
	if ( cubeEntry == NULL || !cubeEntry->isCube
			|| bumpEntry == NULL || bumpEntry->isCube ) {
		return false;
	}
	VkDescriptorSet cubeSet =
			VK_GuiExecutor_GetImageDescriptor( cubeImage->GetDeviceHandle() );
	VkDescriptorSet bumpSet =
			VK_Exec_ImageDescriptor( bumpImage->GetDeviceHandle(), true );
	if ( cubeSet == VK_NULL_HANDLE || bumpSet == VK_NULL_HANDLE ) {
		return false;
	}

	idVec3 localViewOrigin;
	R_GlobalPointToLocal( drawSurf->space->modelMatrix,
			viewDef->renderView.vieworg, localViewOrigin );
	const float *modelMatrix = drawSurf->space->modelMatrix;
	vkBumpyEnvironmentBlock_t block;
	memset( &block, 0, sizeof( block ) );
	block.localViewOrigin[ 0 ] = localViewOrigin[ 0 ];
	block.localViewOrigin[ 1 ] = localViewOrigin[ 1 ];
	block.localViewOrigin[ 2 ] = localViewOrigin[ 2 ];
	block.localViewOrigin[ 3 ] = 1.0f;
	block.modelRow0[ 0 ] = modelMatrix[ 0 ];
	block.modelRow0[ 1 ] = modelMatrix[ 4 ];
	block.modelRow0[ 2 ] = modelMatrix[ 8 ];
	block.modelRow0[ 3 ] = modelMatrix[ 12 ];
	block.modelRow1[ 0 ] = modelMatrix[ 1 ];
	block.modelRow1[ 1 ] = modelMatrix[ 5 ];
	block.modelRow1[ 2 ] = modelMatrix[ 9 ];
	block.modelRow1[ 3 ] = modelMatrix[ 13 ];
	block.modelRow2[ 0 ] = modelMatrix[ 2 ];
	block.modelRow2[ 1 ] = modelMatrix[ 6 ];
	block.modelRow2[ 2 ] = modelMatrix[ 10 ];
	block.modelRow2[ 3 ] = modelMatrix[ 14 ];
	const int uniformOffset =
			VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
	if ( uniformOffset < 0 ) {
		return false;
	}

	VkPipeline pipeline =
			VK_GuiExecutor_GetEnvironmentPipeline( stage->drawStateBits, true );
	if ( pipeline == VK_NULL_HANDLE ) {
		return false;
	}

	vkGuiPushConstants_t push;
	memset( &push, 0, sizeof( push ) );
	memcpy( push.mvp, mvp, sizeof( push.mvp ) );
	VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 0, 1, &cubeSet, 0, NULL );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 1, 1, &bumpSet, 0, NULL );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
			1, &dynamicOffset );
	vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
	VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
	vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
	return true;
}

static bool VK_Exec_DrawRefractiveGlassStage( const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const srfTriangles_t *tri,
		const float mvp[ 16 ], bool worldDepthState,
		const shaderStage_t *stage ) {
	const newShaderStage_t *newStage = stage->newStage;
	const float *regs = drawSurf->shaderRegisters;
	if ( drawSurf->space == NULL || newStage == NULL
			|| newStage->numFragmentProgramImages < 3 ) {
		return false;
	}

	VkDescriptorSet textureSets[ 3 ];
	for ( int i = 0; i < 3; i++ ) {
		idImage *image = newStage->fragmentProgramImages[ i ];
		if ( image == NULL ) {
			return false;
		}
		const vkImageEntry_t *entry =
				VK_Image_GetEntry( image->GetDeviceHandle() );
		const bool expectCube = i == 2;
		if ( entry == NULL || entry->isCube != expectCube ) {
			return false;
		}
		textureSets[ i ] =
				VK_GuiExecutor_GetImageDescriptor( image->GetDeviceHandle() );
		if ( textureSets[ i ] == VK_NULL_HANDLE ) {
			return false;
		}
	}

	float parms[ 16 ][ 4 ];
	memset( parms, 0, sizeof( parms ) );
	for ( int i = 0; i < newStage->numVertexParms && i < 2; i++ ) {
		for ( int j = 0; j < 4; j++ ) {
			parms[ i ][ j ] = regs != NULL
					? regs[ newStage->vertexParms[ i ][ j ] ] : 0.0f;
		}
	}

	idVec3 localViewOrigin;
	R_GlobalPointToLocal( drawSurf->space->modelMatrix,
			viewDef->renderView.vieworg, localViewOrigin );
	parms[ 2 ][ 0 ] = localViewOrigin[ 0 ];
	parms[ 2 ][ 1 ] = localViewOrigin[ 1 ];
	parms[ 2 ][ 2 ] = localViewOrigin[ 2 ];
	parms[ 2 ][ 3 ] = 1.0f;

	const float *modelMatrix = drawSurf->space->modelMatrix;
	parms[ 3 ][ 0 ] = modelMatrix[ 0 ];
	parms[ 3 ][ 1 ] = modelMatrix[ 4 ];
	parms[ 3 ][ 2 ] = modelMatrix[ 8 ];
	parms[ 4 ][ 0 ] = modelMatrix[ 1 ];
	parms[ 4 ][ 1 ] = modelMatrix[ 5 ];
	parms[ 4 ][ 2 ] = modelMatrix[ 9 ];
	parms[ 5 ][ 0 ] = modelMatrix[ 2 ];
	parms[ 5 ][ 1 ] = modelMatrix[ 6 ];
	parms[ 5 ][ 2 ] = modelMatrix[ 10 ];

	const int viewportWidth =
			Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	const int viewportHeight =
			Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	int currentRenderWidth = viewportWidth;
	int currentRenderHeight = viewportHeight;
	if ( globalImages->currentRenderImage != NULL ) {
		currentRenderWidth =
				Max( 1, globalImages->currentRenderImage->GetUploadWidth() );
		currentRenderHeight =
				Max( 1, globalImages->currentRenderImage->GetUploadHeight() );
	}
	parms[ 12 ][ 0 ] = (float)VK_Exec_ActiveFramebufferHeight();
	parms[ 13 ][ 0 ] = (float)viewDef->viewport.x1;
	parms[ 13 ][ 1 ] = (float)viewDef->viewport.y1;
	parms[ 14 ][ 0 ] = (float)viewportWidth;
	parms[ 14 ][ 1 ] = (float)viewportHeight;
	parms[ 15 ][ 0 ] = (float)viewportWidth / (float)currentRenderWidth;
	parms[ 15 ][ 1 ] = (float)viewportHeight / (float)currentRenderHeight;

	const int uniformOffset =
			VK_Exec_InteractionUniformAlloc( parms, sizeof( parms ) );
	if ( uniformOffset < 0 ) {
		return false;
	}
	const VkPipeline pipeline = VK_Exec_GetProgramPipeline(
			VK_MATERIAL_PROGRAM_FAMILY_REFRACTIVE_GLASS,
			stage->drawStateBits, false );
	if ( pipeline == VK_NULL_HANDLE ) {
		return false;
	}

	vkGuiPushConstants_t push;
	memset( &push, 0, sizeof( push ) );
	memcpy( push.mvp, mvp, sizeof( push.mvp ) );
	if ( regs != NULL ) {
		for ( int i = 0; i < 4; i++ ) {
			push.stageColor[ i ] = regs[ stage->color.registers[ i ] ];
		}
	} else {
		push.stageColor[ 0 ] = push.stageColor[ 1 ] =
				push.stageColor[ 2 ] = push.stageColor[ 3 ] = 1.0f;
	}
	push.params[ 1 ] = VK_Exec_AlphaTestModeValue( stage );
	push.params[ 2 ] = stage->hasAlphaTest && regs != NULL
			? regs[ stage->alphaTestRegister ] : 0.0f;

	VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 0, 3, textureSets, 0, NULL );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
			1, &dynamicOffset );
	vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
	VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
	vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
	return true;
}

static int VK_Exec_GLSLCanonicalParmSlot( vkGLSLProgramFamily_t family,
		const char *name ) {
	if ( name == NULL ) {
		return -1;
	}
	static const char * const displacementParms[] = {
		"scrollX", "scrollY", "sizeX", "sizeY", "texCoordSize"
	};
	static const char * const twoStageParms[] = {
		"scrollX", "scrollY", "sizeX", "sizeY", "texCoordSize",
		"scrollX2", "scrollY2", "sizeX2", "sizeY2", "texCoordSize2"
	};
	static const char * const ghostParms[] = {
		"scrollX", "scrollY", "sizeX", "sizeY", "distortionLength"
	};
	static const char * const displacement2Parms[] = {
		"OffsetScrollSpeed", "EffectAScrollSpeed", "EffectBScrollSpeed",
		"OffsetScale", "EffectAScale", "EffectBScale", "BaseFlicker",
		"EffectAFlicker", "EffectBFlicker"
	};
	static const char * const sniperParms[] = {
		"textureScale", "textureHalfScale", "backgroundColor"
	};
	static const char * const blurParms[] = {
		"textureScale", "sampleDist"
	};
	static const char * const medLabsParms[] = {
		"range", "focus", "Scroll", "ApproachColor", "ApproachPercent"
	};
	static const char * const alParms[] = {
		"distanceScale", "textureScale", "LightLoc", "LightColor",
		"LightSize", "LightBehind", "LightMinDistance"
	};
	static const char * const waterParms[] = {
		"fRefractionIndexAndPower", "vColorLight", "vColorDark",
		"POTCorrection", "TextureTranslateScale",
		"TextureTranslateScale2", "vFogColor", "vDistortionScale",
		"localEyePos"
	};
	static const char * const depthAwareBlurParms[] = {
		"invTexSize", "range", "focus", "approachColor",
		"approachPercent", "distanceScale"
	};
	static const char * const smaaEdgeParms[] = {
		"invTexSize", "sourceColorSpace", "quality"
	};
	static const char * const smaaWeightsParms[] = {
		"invTexSize", "texSize", "quality"
	};

	const char * const *names = NULL;
	int count = 0;
	switch ( family ) {
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT:
			names = displacementParms;
			count = sizeof( displacementParms ) / sizeof( displacementParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_TWO_STAGE:
			names = twoStageParms;
			count = sizeof( twoStageParms ) / sizeof( twoStageParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_GHOST_PULLING:
			names = ghostParms;
			count = sizeof( ghostParms ) / sizeof( ghostParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT2:
			names = displacement2Parms;
			count = sizeof( displacement2Parms ) / sizeof( displacement2Parms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_CUBE:
			names = displacementParms;
			count = sizeof( displacementParms ) / sizeof( displacementParms[ 0 ] );
			if ( !idStr::Icmp( name, "EyeVector" ) ) {
				return 5;
			}
			break;
		case VK_GLSL_PROGRAM_FAMILY_SNIPER_STRETCH2:
			if ( !idStr::Icmp( name, "currentRenderViewportOrigin" ) ) {
				return 13;
			}
			if ( !idStr::Icmp( name, "currentRenderViewportSize" ) ) {
				return 14;
			}
			if ( !idStr::Icmp( name, "currentRenderTextureScale" ) ) {
				return 15;
			}
			names = sniperParms;
			count = sizeof( sniperParms ) / sizeof( sniperParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE:
		case VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE2:
			if ( !idStr::Icmp( name, "distanceScale" ) ) {
				return 0;
			}
			break;
		case VK_GLSL_PROGRAM_FAMILY_BLUR:
			names = blurParms;
			count = sizeof( blurParms ) / sizeof( blurParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_MEDLABS:
			names = medLabsParms;
			count = sizeof( medLabsParms ) / sizeof( medLabsParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_AL:
			names = alParms;
			count = sizeof( alParms ) / sizeof( alParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_WATER:
			names = waterParms;
			count = sizeof( waterParms ) / sizeof( waterParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_DEPTH_AWARE_BLUR:
			names = depthAwareBlurParms;
			count = sizeof( depthAwareBlurParms )
					/ sizeof( depthAwareBlurParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_SMAA_EDGE:
			names = smaaEdgeParms;
			count = sizeof( smaaEdgeParms ) / sizeof( smaaEdgeParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_SMAA_WEIGHTS:
			names = smaaWeightsParms;
			count = sizeof( smaaWeightsParms )
					/ sizeof( smaaWeightsParms[ 0 ] );
			break;
		case VK_GLSL_PROGRAM_FAMILY_SMAA_BLEND:
			if ( !idStr::Icmp( name, "invTexSize" ) ) {
				return 0;
			}
			break;
		default:
			break;
	}
	for ( int i = 0; i < count; i++ ) {
		if ( !idStr::Icmp( name, names[ i ] ) ) {
			return i;
		}
	}
	return -1;
}

// The per-light vectors VK_Exec_EvaluateGLSLParm only has inside an interaction.
static bool VK_Exec_GLSLParmIsInteractionOnly( glslShaderParmBinding_t binding ) {
	switch ( binding ) {
		case GLSL_SHADERPARM_LOCAL_LIGHT_ORIGIN:
		case GLSL_SHADERPARM_LOCAL_VIEW_ORIGIN:
		case GLSL_SHADERPARM_LIGHT_PROJECT_S:
		case GLSL_SHADERPARM_LIGHT_PROJECT_T:
		case GLSL_SHADERPARM_LIGHT_PROJECT_Q:
		case GLSL_SHADERPARM_LIGHT_FALLOFF_S:
		case GLSL_SHADERPARM_BUMP_MATRIX_S:
		case GLSL_SHADERPARM_BUMP_MATRIX_T:
		case GLSL_SHADERPARM_DIFFUSE_MATRIX_S:
		case GLSL_SHADERPARM_DIFFUSE_MATRIX_T:
		case GLSL_SHADERPARM_SPECULAR_MATRIX_S:
		case GLSL_SHADERPARM_SPECULAR_MATRIX_T:
		case GLSL_SHADERPARM_DIFFUSE_COLOR:
		case GLSL_SHADERPARM_SPECULAR_COLOR:
			return true;
		default:
			return false;
	}
}

static bool VK_Exec_EvaluateGLSLParm( const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const shaderStage_t *stage,
		int authoredSlot, float value[ 4 ], const drawInteraction_t *din = NULL ) {
	const newShaderStage_t *newStage = stage->newStage;
	memset( value, 0, 4 * sizeof( value[ 0 ] ) );
	const glslShaderParmBinding_t binding =
			newStage->shaderParmBindings[ authoredSlot ];
	const float *regs = drawSurf->shaderRegisters;
	// These are the same per-light vectors uploaded by RB_BindGLSLShaderParm.
	// Preserve the authored names/order in the generic compiler's 32 slots.
	const idVec4 *interactionValue = NULL;
	if ( din != NULL ) {
		switch ( binding ) {
			case GLSL_SHADERPARM_LOCAL_LIGHT_ORIGIN: interactionValue = &din->localLightOrigin; break;
			case GLSL_SHADERPARM_LOCAL_VIEW_ORIGIN: interactionValue = &din->localViewOrigin; break;
			case GLSL_SHADERPARM_LIGHT_PROJECT_S: interactionValue = &din->lightProjection[0]; break;
			case GLSL_SHADERPARM_LIGHT_PROJECT_T: interactionValue = &din->lightProjection[1]; break;
			case GLSL_SHADERPARM_LIGHT_PROJECT_Q: interactionValue = &din->lightProjection[2]; break;
			case GLSL_SHADERPARM_LIGHT_FALLOFF_S: interactionValue = &din->lightProjection[3]; break;
			case GLSL_SHADERPARM_BUMP_MATRIX_S: interactionValue = &din->bumpMatrix[0]; break;
			case GLSL_SHADERPARM_BUMP_MATRIX_T: interactionValue = &din->bumpMatrix[1]; break;
			case GLSL_SHADERPARM_DIFFUSE_MATRIX_S: interactionValue = &din->diffuseMatrix[0]; break;
			case GLSL_SHADERPARM_DIFFUSE_MATRIX_T: interactionValue = &din->diffuseMatrix[1]; break;
			case GLSL_SHADERPARM_SPECULAR_MATRIX_S: interactionValue = &din->specularMatrix[0]; break;
			case GLSL_SHADERPARM_SPECULAR_MATRIX_T: interactionValue = &din->specularMatrix[1]; break;
			case GLSL_SHADERPARM_DIFFUSE_COLOR: interactionValue = &din->diffuseColor; break;
			case GLSL_SHADERPARM_SPECULAR_COLOR: interactionValue = &din->specularColor; break;
			default: break;
		}
	}
	if ( interactionValue != NULL ) {
		memcpy( value, interactionValue->ToFloatPtr(), 4 * sizeof( value[0] ) );
		return true;
	}
	switch ( binding ) {
		case GLSL_SHADERPARM_COLOR_MATRIX0:
		case GLSL_SHADERPARM_COLOR_MATRIX1:
		case GLSL_SHADERPARM_COLOR_MATRIX2:
			value[binding - GLSL_SHADERPARM_COLOR_MATRIX0] = 1.0f;
			return true;
		case GLSL_SHADERPARM_COLOR_MODULATE:
		case GLSL_SHADERPARM_COLOR_ADD: {
			const stageVertexColor_t mode = din != NULL ? din->vertexColor : stage->vertexColor;
			const float component = binding == GLSL_SHADERPARM_COLOR_MODULATE
				? ( mode == SVC_IGNORE ? 0.0f : mode == SVC_MODULATE ? 1.0f : -1.0f )
				: ( mode == SVC_MODULATE ? 0.0f : 1.0f );
			for ( int i = 0; i < 4; ++i ) { value[i] = component; }
			return true;
		}
		case GLSL_SHADERPARM_PROJECTION_ROW_0:
		case GLSL_SHADERPARM_PROJECTION_ROW_1:
		case GLSL_SHADERPARM_PROJECTION_ROW_2:
		case GLSL_SHADERPARM_PROJECTION_ROW_3:
			for ( int i = 0; i < 4; ++i ) { value[i] = viewDef->projectionMatrix[binding - GLSL_SHADERPARM_PROJECTION_ROW_0 + i * 4]; }
			return true;
		case GLSL_SHADERPARM_MODEL_ROW_0:
		case GLSL_SHADERPARM_MODEL_ROW_1:
		case GLSL_SHADERPARM_MODEL_ROW_2:
			if ( drawSurf->space == NULL ) { return false; }
			for ( int i = 0; i < 4; ++i ) { value[i] = drawSurf->space->modelMatrix[binding - GLSL_SHADERPARM_MODEL_ROW_0 + i * 4]; }
			return true;
		case GLSL_SHADERPARM_REGISTERS: {
			const int count = newStage->shaderParmNumRegisters[ authoredSlot ];
			if ( regs == NULL || count <= 0 ) {
				return false;
			}
			for ( int i = 0; i < count && i < 4; i++ ) {
				value[ i ] =
						regs[ newStage->shaderParmRegisters[ authoredSlot ][ i ] ];
			}
			return true;
		}
		case GLSL_SHADERPARM_VIEW_ORIGIN:
			value[ 0 ] = viewDef->renderView.vieworg[ 0 ];
			value[ 1 ] = viewDef->renderView.vieworg[ 1 ];
			value[ 2 ] = viewDef->renderView.vieworg[ 2 ];
			value[ 3 ] = 1.0f;
			return true;
		case GLSL_SHADERPARM_CURRENT_RENDER_VIEWPORT_ORIGIN:
			value[ 0 ] = (float)viewDef->viewport.x1;
			value[ 1 ] = (float)viewDef->viewport.y1;
			return true;
		case GLSL_SHADERPARM_CURRENT_RENDER_VIEWPORT_SIZE:
			value[ 0 ] =
					(float)( viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
			value[ 1 ] =
					(float)( viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
			return true;
		case GLSL_SHADERPARM_CURRENT_RENDER_TEXTURE_SCALE: {
			const int viewportWidth =
					Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
			const int viewportHeight =
					Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
			int textureWidth = viewportWidth;
			int textureHeight = viewportHeight;
			if ( globalImages->currentRenderImage != NULL ) {
				textureWidth =
						Max( 1, globalImages->currentRenderImage->GetUploadWidth() );
				textureHeight =
						Max( 1, globalImages->currentRenderImage->GetUploadHeight() );
			}
			value[ 0 ] = (float)viewportWidth / (float)textureWidth;
			value[ 1 ] = (float)viewportHeight / (float)textureHeight;
			return true;
		}
		case GLSL_SHADERPARM_POSTPROCESS_INV_TEX_SIZE:
			value[ 0 ] = backEnd.postProcessTexelSize[ 0 ];
			value[ 1 ] = backEnd.postProcessTexelSize[ 1 ];
			return true;
		case GLSL_SHADERPARM_POSTPROCESS_TEX_SIZE:
			value[ 0 ] = backEnd.postProcessTexelSize[ 2 ];
			value[ 1 ] = backEnd.postProcessTexelSize[ 3 ];
			return true;
		case GLSL_SHADERPARM_POSTPROCESS_SOURCE_COLOR_SPACE:
			memcpy( value, backEnd.postProcessSourceColorSpace.ToFloatPtr(),
					4 * sizeof( value[ 0 ] ) );
			return true;
		case GLSL_SHADERPARM_POSTPROCESS_SMAA_QUALITY:
			memcpy( value, backEnd.postProcessSMAAQuality.ToFloatPtr(),
					4 * sizeof( value[ 0 ] ) );
			return true;
		default:
			return false;
	}
}

static int VK_Exec_GLSLTextureSet( vkGLSLProgramFamily_t family,
		const char *name, bool &cube ) {
	cube = false;
	if ( name == NULL ) {
		return -1;
	}
	if ( !idStr::Icmp( name, "Image" )
			|| !idStr::Icmp( name, "BackgroundImage" )
			|| !idStr::Icmp( name, "Depth" )
			|| !idStr::Icmp( name, "Scene" )
			|| !idStr::Icmp( name, "ColorTex" )
			|| !idStr::Icmp( name, "EdgesTex" )
			|| !idStr::Icmp( name, "RT" ) ) {
		return 0;
	}
	if ( !idStr::Icmp( name, "DisplacementMap" )
			|| !idStr::Icmp( name, "Scope" )
			|| !idStr::Icmp( name, "DepthTex" )
			|| !idStr::Icmp( name, "Blur1" )
			|| !idStr::Icmp( name, "AreaTex" )
			|| !idStr::Icmp( name, "BlendTex" )
			|| !idStr::Icmp( name, "LightImage" ) ) {
		return 1;
	}
	if ( !idStr::Icmp( name, "DisplacementMap2" )
			|| !idStr::Icmp( name, "EffectA" )
			|| !idStr::Icmp( name, "SearchTex" )
			|| !idStr::Icmp( name, "Variance" )
			|| !idStr::Icmp( name, "ReflectTexture" ) ) {
		return 2;
	}
	if ( !idStr::Icmp( name, "CubeImage" ) ) {
		cube = true;
		return family == VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_CUBE ? 2 : -1;
	}
	if ( !idStr::Icmp( name, "EffectB" )
			|| !idStr::Icmp( name, "RefractTexture" ) ) {
		return 3;
	}
	if ( !idStr::Icmp( name, "NoiseNormalTexture" ) ) {
		return family == VK_GLSL_PROGRAM_FAMILY_WATER ? 0 : -1;
	}
	if ( !idStr::Icmp( name, "NoiseNormalTexture2" ) ) {
		return family == VK_GLSL_PROGRAM_FAMILY_WATER ? 1 : -1;
	}
	if ( !idStr::Icmp( name, "Mask" ) ) {
		return 4;
	}
	return -1;
}

static unsigned int VK_Exec_GLSLRequiredTextureMask(
		vkGLSLProgramFamily_t family ) {
	switch ( family ) {
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT:
		case VK_GLSL_PROGRAM_FAMILY_GHOST_PULLING:
		case VK_GLSL_PROGRAM_FAMILY_SNIPER_STRETCH2:
		case VK_GLSL_PROGRAM_FAMILY_AL:
		case VK_GLSL_PROGRAM_FAMILY_DEPTH_AWARE_BLUR:
			return 0x03;
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_TWO_STAGE:
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT_CUBE:
		case VK_GLSL_PROGRAM_FAMILY_MEDLABS:
			return 0x07;
		case VK_GLSL_PROGRAM_FAMILY_DISPLACEMENT2:
			return 0x1f;
		case VK_GLSL_PROGRAM_FAMILY_WATER:
			return 0x0f;
		case VK_GLSL_PROGRAM_FAMILY_MULTIPLY_BLEND:
		case VK_GLSL_PROGRAM_FAMILY_BLUR:
		case VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE:
		case VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE2:
		case VK_GLSL_PROGRAM_FAMILY_SMAA_EDGE:
			return 0x01;
		case VK_GLSL_PROGRAM_FAMILY_SMAA_BLEND:
			return 0x03;
		case VK_GLSL_PROGRAM_FAMILY_SMAA_WEIGHTS:
			return 0x07;
		default:
			return UINT_MAX;
	}
}

static bool VK_Exec_BindGLSLStageColor( const drawSurf_t *drawSurf,
		const srfTriangles_t *tri, const shaderStage_t *stage, int stageNum,
		bool anyVertexColorMode = false ) {
	if ( ( !anyVertexColorMode && stage->vertexColor == SVC_IGNORE ) || drawSurf->decalColorCache == NULL
			|| stageNum < 0 || stageNum >= drawSurf->decalColorStageCount
			|| drawSurf->decalColorStride < tri->numVerts * 4 ) {
		return false;
	}
	// Position() returns a byte offset, not an address, when the cache is
	// VBO-backed, so offset zero is legal and must never be null-tested or
	// used as a pointer base. Form the attribute address in integer space
	// exactly like the GL back end does (VertexCache.h).
	const void *colorData = vertexCache.Position( drawSurf->decalColorCache );
	const int colorOffset = VK_Ring_Alloc(
			vkExec.vertexRings[ vkExec.frameSlot ],
			RB_DrawVertAttributePointer( colorData,
				drawSurf->decalColorOffset + stageNum * drawSurf->decalColorStride ),
			(size_t)tri->numVerts * 4, 4 );
	if ( colorOffset < 0 ) {
		return false;
	}
	const VkBuffer colorBuffer =
			vkExec.vertexRings[ vkExec.frameSlot ].buffer;
	const VkDeviceSize bindOffset = (VkDeviceSize)colorOffset;
	VK_Exec_CmdBindVertexBuffer( vkExec.cmd, 1, colorBuffer, bindOffset );
	return true;
}

static bool VK_Exec_BindAuthoredTexGen( const drawSurf_t *drawSurf,
		const srfTriangles_t *tri, const shaderStage_t *stage, int &texCoordSource ) {
	texCoordSource = 0;
	const texgen_t texgen = stage->texture.texgen;
	if ( texgen == TG_DIFFUSE_CUBE ) {
		texCoordSource = 1;
		return true;
	}
	if ( texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE ) {
		if ( drawSurf->dynamicTexCoords == NULL ) {
			return false;
		}
		const void *dirCoords = vertexCache.Position( drawSurf->dynamicTexCoords );
		const int slot = vkExec.frameSlot;
		const int dirOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], dirCoords,
				static_cast<size_t>( tri->numVerts ) * sizeof( idVec3 ), 16 );
		if ( dirOffset < 0 ) {
			return false;
		}
		VK_Exec_CmdBindVertexBuffer( vkExec.cmd, 2, vkExec.vertexRings[ slot ].buffer, (VkDeviceSize)dirOffset );
		texCoordSource = 2;
		return true;
	}
	if ( texgen == TG_POT_CORRECTION && drawSurf->dynamicTexCoords != NULL ) {
		const void *potCoords = vertexCache.Position( drawSurf->dynamicTexCoords );
		const int slot = vkExec.frameSlot;
		const int potOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], potCoords,
				static_cast<size_t>( tri->numVerts ) * sizeof( idVec2 ), 8 );
		if ( potOffset < 0 ) {
			return false;
		}
		VK_Exec_CmdBindVertexBuffer( vkExec.cmd, 2, vkExec.vertexRings[ slot ].buffer, (VkDeviceSize)potOffset );
		texCoordSource = 3;
		return true;
	}
	return true;
}

static rbStockGaussianTables_t vkStockGaussianTables = { -1, -1 };

static bool VK_Exec_FillGaussianArrayParm( const viewDef_t *viewDef,
		glslShaderParmBinding_t binding, std::array<float, 4> *dstElements ) {
	const idVec4 *src = NULL;
	switch ( binding ) {
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS:
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_HORIZONTAL:
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_VERTICAL:
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS:
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS2:
			break;
		default:
			return false;
	}
	if ( viewDef == NULL ) {
		return false;
	}
	const int viewportWidth = Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	const int viewportHeight = Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	RB_UpdateStockGaussianTables( viewportWidth, viewportHeight, vkStockGaussianTables );
	switch ( binding ) {
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS:
			src = vkStockGaussianTables.sampleOffsets;
			break;
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_HORIZONTAL:
			src = vkStockGaussianTables.sampleOffsetsHorizontal;
			break;
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_VERTICAL:
			src = vkStockGaussianTables.sampleOffsetsVertical;
			break;
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS:
			src = vkStockGaussianTables.sampleWeights;
			break;
		case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS2:
			src = vkStockGaussianTables.sampleWeights2;
			break;
		default:
			return false;
	}
	if ( dstElements != NULL ) {
		for ( int i = 0; i < oq4material::MaxArrayElements; ++i ) {
			if ( i < RB_STOCK_GAUSSIAN_SAMPLE_COUNT ) {
				memcpy( dstElements[ i ].data(), src[ i ].ToFloatPtr(), sizeof( float ) * 4 );
			} else {
				dstElements[ i ] = { 0.0f, 0.0f, 0.0f, 0.0f };
			}
		}
	}
	return true;
}

bool VK_Exec_BuildAuthoredMaterialUniforms( const viewDef_t *viewDef, const drawSurf_t *drawSurf,
        const shaderStage_t *stage, const drawInteraction_t *din, oq4material::UniformBlock &block,
        std::array<float, 4> *arrayParameters ) {
    if ( viewDef == NULL || drawSurf == NULL || stage == NULL || stage->newStage == NULL ) { return false; }
    const newShaderStage_t *newStage = stage->newStage;
    if ( drawSurf->space == NULL || drawSurf->shaderRegisters == NULL ) { return false; }
    block = {};
    int arraySlot = 0;
    for ( int i = 0; i < newStage->numShaderParms; ++i ) {
        const glslShaderParmBinding_t binding = newStage->shaderParmBindings[i];
        if ( binding == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS
                || binding == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_HORIZONTAL
                || binding == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_VERTICAL
                || binding == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS
                || binding == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS2 ) {
            std::array<float, 4> *dst = ( arrayParameters != NULL && arraySlot < oq4material::MaxArrayParameters )
                ? ( arrayParameters + arraySlot * oq4material::MaxArrayElements ) : NULL;
            ++arraySlot;
            if ( VK_Exec_FillGaussianArrayParm( viewDef, binding, dst ) ) { continue; }
        }
        float *value = block.parameters[i].data();
        if ( VK_Exec_EvaluateGLSLParm( viewDef, drawSurf, stage, i, value, din ) ) { continue; }
        // OpenGL's RB_BindGLSLShaderParm declines a binding it has no value for
        // here (a per-light vector on an ambient stage, a sample array) and the
        // stage still draws: the parameter takes its registers, or keeps its
        // default. Do the same instead of skipping the whole stage. Per-light
        // bindings outside an interaction are expected and stay quiet, as on GL.
        const int count = newStage->shaderParmNumRegisters[i];
        for ( int j = 0; j < count && j < 4; ++j ) {
            value[j] = drawSurf->shaderRegisters[newStage->shaderParmRegisters[i][j]];
        }
        if ( din == NULL && VK_Exec_GLSLParmIsInteractionOnly( newStage->shaderParmBindings[i] ) ) { continue; }
        const idStr subject = va( "GLSL|%s", newStage->glslProgramName );
        const idStr reason = va( "shaderParm %s", newStage->shaderParmNames[i] );
        if ( VK_MaterialPrograms_ReportOnce( subject.c_str(), reason.c_str() ) ) {
            common->Warning( "Vulkan authored GLSL '%s': shaderParm binding '%s' has no Vulkan value; it uses %s, as OpenGL does",
                newStage->glslProgramName, newStage->shaderParmNames[i], count > 0 ? "its registers" : "zero" );
        }
    }
    memcpy( block.modelView.data(), drawSurf->space->modelViewMatrix, sizeof( float ) * 16 );
    R_GetDepthHackProjectionMatrix( viewDef, drawSurf->space->weaponDepthHack,
        drawSurf->space->modelDepthHack, block.projection.data() );
    myGlMultMatrix( block.modelView.data(), block.projection.data(), block.modelViewProjection.data() );
    VK_FixupClipSpaceZ( block.modelViewProjectionVulkan.data(), block.modelViewProjection.data() );
    for ( int i = 0; i < oq4material::MaxTextureMatrices; ++i ) {
        for ( int j = 0; j < 4; ++j ) { block.textureMatrix[i][j * 5] = 1.0f; }
    }
    if ( din == NULL && stage->texture.hasMatrix ) { RB_GetShaderTextureMatrix( drawSurf->shaderRegisters, &stage->texture, block.textureMatrix[0].data() ); }
    for ( int i = 0; i < 4; ++i ) { block.stageColor[i] = drawSurf->shaderRegisters[stage->color.registers[i]]; }
    block.controls[0] = din != NULL || stage->vertexColor != SVC_IGNORE ? 1.0f : 0.0f;
    if ( din == NULL && stage->hasAlphaTest ) {
        block.controls[1] = static_cast<float>( stage->alphaTestMode == GL_LESS ? oq4material::AlphaCompare::Less
            : stage->alphaTestMode == GL_EQUAL ? oq4material::AlphaCompare::Equal
            : stage->alphaTestMode == GL_GEQUAL ? oq4material::AlphaCompare::GreaterEqual
            : oq4material::AlphaCompare::Greater );
        block.controls[2] = drawSurf->shaderRegisters[stage->alphaTestRegister];
    }
    block.controls[3] = static_cast<float>( VK_Exec_ActiveFramebufferHeight() );
    return true;
}

static bool VK_Exec_DrawGLSLProgramStage( const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const srfTriangles_t *tri, const float mvp[ 16 ],
		bool worldDepthState, const shaderStage_t *stage, int stageNum ) {
	newShaderStage_t *newStage = stage->newStage;
	if ( newStage == NULL || !newStage->glslProgram
			|| !R_ValidateGLSLProgram( newStage ) ) {
		return false;
	}
	const int sourceGen = VK_MaterialPrograms_SourceGeneration();
	const vkGLSLProgramFamily_t family = ( newStage->glslProgramLoaded && newStage->glslSourceGeneration == sourceGen )
			? static_cast<vkGLSLProgramFamily_t>( newStage->glslNativeFamily )
			: R_GetGLSLProgramFamily( newStage->glslProgramName );
    if ( family <= VK_GLSL_PROGRAM_FAMILY_UNKNOWN || family >= VK_GLSL_PROGRAM_FAMILY_COUNT ) {
        oq4material::UniformBlock block = {};
        bool hasArrayParm = false;
        for ( int i = 0; i < newStage->numShaderParms; ++i ) {
            const glslShaderParmBinding_t b = newStage->shaderParmBindings[ i ];
            if ( b == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS
                    || b == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_HORIZONTAL
                    || b == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_VERTICAL
                    || b == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS
                    || b == GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS2 ) {
                hasArrayParm = true;
                break;
            }
        }
        std::array<float, 4> arrayParameters[oq4material::MaxArrayParameters * oq4material::MaxArrayElements];
        std::array<float, 4> *arrayPtr = NULL;
        if ( hasArrayParm ) {
            memset( arrayParameters, 0, sizeof( arrayParameters ) );
            arrayPtr = arrayParameters;
        }
        if ( !VK_Exec_BuildAuthoredMaterialUniforms( viewDef, drawSurf, stage, NULL, block, arrayPtr ) ) { return false; }
        const bool separateColor = VK_Exec_BindGLSLStageColor( drawSurf, tri, stage, stageNum );
        int texCoordSource = 0;
        if ( !VK_Exec_BindAuthoredTexGen( drawSurf, tri, stage, texCoordSource ) ) { return false; }
        if ( !VK_MaterialPrograms_Bind( newStage, block, stage->drawStateBits, separateColor, NULL, arrayPtr, texCoordSource ) ) { return false; }
        VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
        VK_Device_CountDrawIndexed( tri->numIndexes, tri->numVerts );
        vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
        return true;
    }

	float parms[ 16 ][ 4 ];
	memset( parms, 0, sizeof( parms ) );
	for ( int i = 0; i < newStage->numShaderParms; i++ ) {
		const int targetSlot = VK_Exec_GLSLCanonicalParmSlot(
				family, newStage->shaderParmNames[ i ] );
		if ( targetSlot < 0 || targetSlot >= 16 ) {
			continue;
		}
		float value[ 4 ];
		if ( VK_Exec_EvaluateGLSLParm( viewDef, drawSurf, stage, i, value ) ) {
			if ( family == VK_GLSL_PROGRAM_FAMILY_WATER
					&& targetSlot == 8 && drawSurf->space != NULL ) {
				idVec3 localEye;
				R_GlobalPointToLocal( drawSurf->space->modelMatrix,
						viewDef->renderView.vieworg, localEye );
				value[ 0 ] = localEye[ 0 ];
				value[ 1 ] = localEye[ 1 ];
				value[ 2 ] = localEye[ 2 ];
				value[ 3 ] = 1.0f;
			}
			memcpy( parms[ targetSlot ], value, sizeof( value ) );
		}
	}

	const int viewportWidth =
			Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	const int viewportHeight =
			Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	int currentRenderWidth = viewportWidth;
	int currentRenderHeight = viewportHeight;
	if ( globalImages->currentRenderImage != NULL ) {
		currentRenderWidth =
				Max( 1, globalImages->currentRenderImage->GetUploadWidth() );
		currentRenderHeight =
				Max( 1, globalImages->currentRenderImage->GetUploadHeight() );
	}
	// Slots 12..15 are reserved across all embedded material modules for
	// framebuffer/current-render facts. SniperStretch2 consumes them to
	// support both the retail and openQ4 override parameter contracts.
	parms[ 12 ][ 0 ] = (float)VK_Exec_ActiveFramebufferHeight();
	parms[ 13 ][ 0 ] = (float)viewDef->viewport.x1;
	parms[ 13 ][ 1 ] = (float)viewDef->viewport.y1;
	parms[ 14 ][ 0 ] = (float)viewportWidth;
	parms[ 14 ][ 1 ] = (float)viewportHeight;
	parms[ 15 ][ 0 ] = (float)viewportWidth / (float)currentRenderWidth;
	parms[ 15 ][ 1 ] = (float)viewportHeight / (float)currentRenderHeight;

	unsigned int boundTextureMask = 0;
	unsigned int textureFlipMask = 0;
	for ( int i = 0; i < newStage->numShaderTextures; i++ ) {
		bool cube = false;
		const int setIndex = VK_Exec_GLSLTextureSet(
				family, newStage->shaderTextureNames[ i ], cube );
		if ( setIndex < 0 || setIndex >= 6 ) {
			continue;
		}
		idImage *image = RB_ResolveGLSLShaderTextureImage( newStage, i, NULL );
		if ( image == NULL ) {
			return false;
		}
		image->SetSamplerState( newStage->shaderTextureFilters[ i ],
				newStage->shaderTextureRepeats[ i ] );
		const vkImageEntry_t *entry =
				VK_Image_GetEntry( image->GetDeviceHandle() );
		if ( entry == NULL || entry->isCube != cube ) {
			return false;
		}
		const VkDescriptorSet descriptor =
				VK_GuiExecutor_GetImageDescriptor( image->GetDeviceHandle() );
		if ( descriptor == VK_NULL_HANDLE ) {
			return false;
		}
		vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				vkExec.interactionPipelineLayout, (uint32_t)setIndex, 1,
				&descriptor, 0, NULL );
		boundTextureMask |= 1u << setIndex;
		if ( !cube && entry->materialSampleFlipY ) {
			textureFlipMask |= 1u << setIndex;
		}
	}
	// The shipped DepthTexture hardwareShader has no shaderTexture entry.
	// The original program consequently saw opaque coverage; bind the
	// engine-owned white image explicitly so the Vulkan descriptor contract
	// remains valid without requiring an asset override.
	if ( family == VK_GLSL_PROGRAM_FAMILY_DEPTH_TEXTURE
			&& ( boundTextureMask & 0x01 ) == 0 ) {
		idImage *image = globalImages->whiteImage;
		const vkImageEntry_t *entry = image != NULL
				? VK_Image_GetEntry( image->GetDeviceHandle() ) : NULL;
		if ( entry == NULL || entry->isCube ) {
			return false;
		}
		const VkDescriptorSet descriptor =
				VK_GuiExecutor_GetImageDescriptor( image->GetDeviceHandle() );
		if ( descriptor == VK_NULL_HANDLE ) {
			return false;
		}
		vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				vkExec.interactionPipelineLayout, 0, 1, &descriptor, 0, NULL );
		boundTextureMask |= 0x01;
	}
	const unsigned int requiredMask =
			VK_Exec_GLSLRequiredTextureMask( family );
	if ( requiredMask == UINT_MAX
			|| ( boundTextureMask & requiredMask ) != requiredMask ) {
		return false;
	}
	// Material programs use authored GL texture coordinates. Canonical Vulkan
	// render targets have top-down rows, unlike uploads and CopyRender images.
	// Keep a bit per descriptor so SMAA can orient each source after calculating
	// its search/neighbor offsets, without flipping the static lookup textures.
	parms[ 12 ][ 1 ] = (float)textureFlipMask;
	const int uniformOffset =
			VK_Exec_InteractionUniformAlloc( parms, sizeof( parms ) );
	if ( uniformOffset < 0 ) {
		return false;
	}

	const bool separateColor =
			VK_Exec_GLSLFamilyUsesVertexColor( family )
			&& VK_Exec_BindGLSLStageColor( drawSurf, tri, stage, stageNum );
	const VkPipeline pipeline = VK_Exec_GetGLSLMaterialPipeline(
			family, stage->drawStateBits, separateColor );
	if ( pipeline == VK_NULL_HANDLE ) {
		return false;
	}
	// Native SMAA draws in separate full-screen material views. Keep each
	// draw interval distinct from the main world's ambient/post walks.
	const vkGpuPhase_t smaaPhase = family == VK_GLSL_PROGRAM_FAMILY_SMAA_EDGE ? VK_GPU_PHASE_SMAA_EDGE
		: family == VK_GLSL_PROGRAM_FAMILY_SMAA_WEIGHTS ? VK_GPU_PHASE_SMAA_WEIGHTS
		: family == VK_GLSL_PROGRAM_FAMILY_SMAA_BLEND ? VK_GPU_PHASE_SMAA_BLEND : VK_GPU_PHASE_COUNT;
	vkGpuPhaseScope smaaTiming( vkExec.cmd, smaaPhase, smaaPhase != VK_GPU_PHASE_COUNT );

	vkGuiPushConstants_t push;
	memset( &push, 0, sizeof( push ) );
	memcpy( push.mvp, mvp, sizeof( push.mvp ) );
	if ( separateColor ) {
		push.stageColor[ 0 ] = 1.0f;
		push.stageColor[ 1 ] = 1.0f;
		push.stageColor[ 2 ] = 1.0f;
		push.stageColor[ 3 ] = 1.0f;
	} else if ( drawSurf->shaderRegisters != NULL ) {
		for ( int i = 0; i < 4; i++ ) {
			push.stageColor[ i ] =
					drawSurf->shaderRegisters[ stage->color.registers[ i ] ];
		}
	} else {
		push.stageColor[ 0 ] = 1.0f;
		push.stageColor[ 1 ] = 1.0f;
		push.stageColor[ 2 ] = 1.0f;
		push.stageColor[ 3 ] = 1.0f;
	}
	switch ( stage->vertexColor ) {
		case SVC_MODULATE:			push.params[ 0 ] = 1.0f; break;
		case SVC_INVERSE_MODULATE:	push.params[ 0 ] = 2.0f; break;
		default:					push.params[ 0 ] = 0.0f; break;
	}
	push.params[ 1 ] = VK_Exec_AlphaTestModeValue( stage );
	push.params[ 2 ] = stage->hasAlphaTest
			&& drawSurf->shaderRegisters != NULL
			? drawSurf->shaderRegisters[ stage->alphaTestRegister ] : 0.0f;

	VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
			1, &dynamicOffset );
	vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
	VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
	vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
	smaaTiming.End();

	// HDR display output (VK-08): when SMAA blends the tone-mapped scene into
	// the full-screen target before HUD/menus, refresh the HDR scene reference
	// from the blended output so anti-aliased highlight edges match the
	// composition without pre-AA shoulder halos.
	if ( family == VK_GLSL_PROGRAM_FAMILY_SMAA_BLEND
			&& VK_HDROutput_Active()
			&& vkHDROut.sceneFrame == backEnd.frameCount
			&& vkHDROut.sceneViews == 1
			&& vkHDROut.sceneReference != NULL
			&& viewDef->viewport.x1 == 0 && viewDef->viewport.y1 == 0
			&& viewportWidth == (int)vkCtx.swapchainExtent.width
			&& viewportHeight == (int)vkCtx.swapchainExtent.height
			&& viewportWidth == VK_Exec_ActiveFramebufferWidth()
			&& viewportHeight == VK_Exec_ActiveFramebufferHeight() ) {
		VK_Exec_CopyRender( vkHDROut.sceneReference, 0, 0, viewportWidth, viewportHeight, 0, false );
	}

	static bool loggedFamily[ VK_GLSL_PROGRAM_FAMILY_COUNT ];
	if ( !loggedFamily[ family ] ) {
		loggedFamily[ family ] = true;
		common->Printf( "Vulkan: first native GLSL family %d stage drew (%s)\n",
				(int)family, drawSurf->material->GetName() );
	}
	return true;
}

/*
====================
VK_GuiExecutor_PrepareSpecialEffects

RC_DRAW_SPECIAL_EFFECTS is deliberately adjacent to its RC_DRAW_VIEW.  The
legacy GL backend performs the Raven controller's source capture immediately;
Vulkan keeps the view pointer and consumes it from the matching world walk,
after the scene color and depth are complete and before any later HUD view.
====================
*/
void VK_GuiExecutor_PrepareSpecialEffects( const drawSpecialEffectsCommand_t *cmd ) {
	vkExec.pendingSpecialEffects = cmd->effects;
	const int activeMask = cmd->effects.enabled;

	vkExec.pendingSpecialEffectsView =
			activeMask != 0 ? cmd->viewDef : NULL;
	vkExec.pendingSpecialEffectsMask = activeMask;
	vkExec.pendingSpecialEffectsSource = NULL;
	vkExec.pendingSpecialEffectsNeedsResolve = false;
}

static void VK_Exec_SetSpecialEffectsViewport( const viewDef_t *viewDef ) {
	const int framebufferHeight = VK_Exec_ActiveFramebufferHeight();
	const int viewportWidth =
			viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int viewportHeight =
			viewDef->viewport.y2 - viewDef->viewport.y1 + 1;

	VkViewport viewport;
	if ( !VK_BuildCanonicalViewport( viewport,
			(float)viewDef->viewport.x1, (float)viewDef->viewport.y1,
			(float)viewportWidth, (float)viewportHeight, (float)framebufferHeight ) ) {
		return;
	}
	vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );

	VkRect2D scissor;
	scissor.offset.x =
			Max( 0, viewDef->viewport.x1 + viewDef->scissor.x1 );
	scissor.offset.y = VK_Exec_ActiveLowerOrigin()
		? viewDef->viewport.y1 + viewDef->scissor.y1
		: framebufferHeight - viewDef->viewport.y1 - viewDef->scissor.y2 - 1;
	scissor.offset.y = Max( 0, scissor.offset.y );
	scissor.extent.width = (uint32_t)Max( 0,
			viewDef->scissor.x2 - viewDef->scissor.x1 + 1 );
	scissor.extent.height = (uint32_t)Max( 0,
			viewDef->scissor.y2 - viewDef->scissor.y1 + 1 );
	VK_Exec_SetScissorClampedCached( vkExec.cmd, scissor );
}

static void VK_Exec_InitSpecialEffectsPushConstants(
		vkGuiPushConstants_t &push ) {
	memset( &push, 0, sizeof( push ) );
	push.mvp[ 0 ] = 1.0f;
	push.mvp[ 5 ] = 1.0f;
	push.mvp[ 10 ] = 1.0f;
	push.mvp[ 15 ] = 1.0f;
	push.stageColor[ 0 ] = 1.0f;
	push.stageColor[ 1 ] = 1.0f;
	push.stageColor[ 2 ] = 1.0f;
	push.stageColor[ 3 ] = 1.0f;
}

static bool VK_Exec_BindSpecialEffectsQuad( float x1, float y1,
		float x2, float y2 ) {
	idDrawVert vertices[ 4 ];
	memset( vertices, 0, sizeof( vertices ) );
	vertices[ 0 ].xyz.Set( x1, y1, 0.0f );
	vertices[ 0 ].st.Set( 0.0f, 0.0f );
	vertices[ 1 ].xyz.Set( x2, y1, 0.0f );
	vertices[ 1 ].st.Set( 1.0f, 0.0f );
	vertices[ 2 ].xyz.Set( x2, y2, 0.0f );
	vertices[ 2 ].st.Set( 1.0f, 1.0f );
	vertices[ 3 ].xyz.Set( x1, y2, 0.0f );
	vertices[ 3 ].st.Set( 0.0f, 1.0f );
	for ( int i = 0; i < 4; i++ ) {
		vertices[ i ].color[ 0 ] = 255;
		vertices[ i ].color[ 1 ] = 255;
		vertices[ i ].color[ 2 ] = 255;
		vertices[ i ].color[ 3 ] = 255;
	}

	const glIndex_t indices[ 6 ] = { 0, 1, 2, 0, 2, 3 };
	const int vertexOffset = VK_Ring_Alloc(
			vkExec.vertexRings[ vkExec.frameSlot ],
			vertices, sizeof( vertices ), 64 );
	const int indexOffset = VK_Ring_Alloc(
			vkExec.indexRings[ vkExec.frameSlot ],
			indices, sizeof( indices ), 4 );
	if ( vertexOffset < 0 || indexOffset < 0 ) {
		return false;
	}

	const VkBuffer vertexBuffer =
			vkExec.vertexRings[ vkExec.frameSlot ].buffer;
	const VkDeviceSize vertexBindOffset = (VkDeviceSize)vertexOffset;
	VK_Exec_CmdBindVertexBuffer( vkExec.cmd, 0, vertexBuffer, vertexBindOffset );
	VK_Exec_CmdBindIndexBuffer( vkExec.cmd,
			vkExec.indexRings[ vkExec.frameSlot ].buffer,
			(VkDeviceSize)indexOffset, VK_INDEX_TYPE_UINT32 );
	return true;
}

static bool VK_Exec_DrawRVSpecialBlur( const viewDef_t *viewDef ) {
	if ( globalImages == NULL || globalImages->currentRenderImage == NULL
			|| globalImages->currentDepthImage == NULL ) {
		return false;
	}
	if ( !VK_Exec_CaptureCurrentRender( viewDef )
			|| !VK_Exec_CaptureCurrentDepth( viewDef ) ) {
		return false;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	idImage *depthImage = globalImages->currentDepthImage;
	sceneImage->SetSamplerState( TF_LINEAR, TR_CLAMP );
	depthImage->SetSamplerState( TF_NEAREST, TR_CLAMP );
	const VkDescriptorSet sceneSet =
			VK_GuiExecutor_GetImageDescriptor( sceneImage->GetDeviceHandle() );
	const VkDescriptorSet depthSet =
			VK_GuiExecutor_GetImageDescriptor( depthImage->GetDeviceHandle() );
	if ( sceneSet == VK_NULL_HANDLE || depthSet == VK_NULL_HANDLE ) {
		return false;
	}

	const int sourceWidth = Max( 1, sceneImage->GetUploadWidth() );
	const int sourceHeight = Max( 1, sceneImage->GetUploadHeight() );
	const float distanceScale =
			Max( vkExec.pendingSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][ 7 ], 1.0f );
	float parms[ 16 ][ 4 ];
	memset( parms, 0, sizeof( parms ) );
	parms[ 0 ][ 0 ] = 1.0f / (float)sourceWidth;
	parms[ 0 ][ 1 ] = 1.0f / (float)sourceHeight;
	// The retail controller stores focus/range against its normalized
	// 256x256 depth texture. The native pass consumes view-space distance,
	// so translate the authored controller values at this boundary.
	parms[ 1 ][ 0 ] = Max(
			vkExec.pendingSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][ 4 ]
					* distanceScale * 0.125f,
			1.0f );
	parms[ 2 ][ 0 ] = idMath::ClampFloat( 0.0f, 1.0f,
			vkExec.pendingSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][ 5 ] )
					* distanceScale;
	for ( int i = 0; i < 4; i++ ) {
		parms[ 3 ][ i ] =
				vkExec.pendingSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][ i ];
	}
	parms[ 4 ][ 0 ] = idMath::ClampFloat( 0.0f, 1.0f,
			vkExec.pendingSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][ 6 ] );
	parms[ 5 ][ 0 ] = VK_RVSPECIAL_DEPTH_ZNEAR;

	const int uniformOffset =
			VK_Exec_InteractionUniformAlloc( parms, sizeof( parms ) );
	const VkPipeline pipeline = VK_Exec_GetGLSLMaterialPipeline(
			VK_GLSL_PROGRAM_FAMILY_DEPTH_AWARE_BLUR, 0, false );
	if ( uniformOffset < 0 || pipeline == VK_NULL_HANDLE
			|| !VK_Exec_BindSpecialEffectsQuad(
					-1.0f, -1.0f, 1.0f, 1.0f ) ) {
		return false;
	}

	VK_Exec_SetSpecialEffectsViewport( viewDef );
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 0, 1, &sceneSet, 0, NULL );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 1, 1, &depthSet, 0, NULL );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
			1, &dynamicOffset );
	vkGuiPushConstants_t push;
	VK_Exec_InitSpecialEffectsPushConstants( push );
	vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
	VK_Device_CountDrawIndexed( (int)( 6 ), (int)( 4 ) );
	vkCmdDrawIndexed( vkExec.cmd, 6, 1, 0, 0, 0 );
	return true;
}

static bool VK_Exec_ProjectRVSpecialLight( const viewDef_t *viewDef,
		const idVec3 &origin, float size, float &x1, float &y1,
		float &x2, float &y2, idVec3 &eyePoint, float &lightDepth ) {
	idPlane eye;
	idPlane clip;
	const idVec3 right = viewDef->renderView.viewaxis[ 1 ] * size;
	const idVec3 up = viewDef->renderView.viewaxis[ 2 ] * size;
	const idVec3 points[ 4 ] = {
		origin + right + up,
		origin - right + up,
		origin - right - up,
		origin + right - up
	};
	const int viewportWidth =
			viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int viewportHeight =
			viewDef->viewport.y2 - viewDef->viewport.y1 + 1;

	R_TransformModelToClip( origin,
			viewDef->worldSpace.modelViewMatrix,
			viewDef->projectionMatrix, eye, clip );
	if ( clip[ 3 ] <= 0.0f ) {
		return false;
	}
	lightDepth = -eye[ 2 ];
	if ( lightDepth <= 0.0f ) {
		return false;
	}

	x1 = idMath::INFINITY;
	y1 = idMath::INFINITY;
	x2 = -idMath::INFINITY;
	y2 = -idMath::INFINITY;
	for ( int i = 0; i < 4; i++ ) {
		idVec3 ndc;
		R_TransformModelToClip( points[ i ],
				viewDef->worldSpace.modelViewMatrix,
				viewDef->projectionMatrix, eye, clip );
		if ( clip[ 3 ] <= 0.0f ) {
			return false;
		}
		R_TransformClipToDevice( clip, viewDef, ndc );
		const float screenX =
				( ndc.x * 0.5f + 0.5f ) * viewportWidth;
		const float screenY =
				( 1.0f - ( ndc.y * 0.5f + 0.5f ) )
						* viewportHeight;
		x1 = Min( x1, screenX );
		y1 = Min( y1, screenY );
		x2 = Max( x2, screenX );
		y2 = Max( y2, screenY );
	}
	if ( x2 < 0.0f || y2 < 0.0f
			|| x1 > viewportWidth || y1 > viewportHeight ) {
		return false;
	}
	x1 = idMath::ClampFloat( 0.0f, (float)viewportWidth, x1 );
	y1 = idMath::ClampFloat( 0.0f, (float)viewportHeight, y1 );
	x2 = idMath::ClampFloat( 0.0f, (float)viewportWidth, x2 );
	y2 = idMath::ClampFloat( 0.0f, (float)viewportHeight, y2 );
	R_LocalPointToGlobal(
			viewDef->worldSpace.modelViewMatrix, origin, eyePoint );
	return x2 > x1 && y2 > y1;
}

static bool VK_Exec_DrawRVSpecialAL( const viewDef_t *viewDef ) {
	if ( globalImages == NULL || globalImages->currentDepthImage == NULL
			|| tr.primaryWorld == NULL ) {
		return false;
	}
	if ( !backEnd.currentDepthCopied
			&& !VK_Exec_CaptureCurrentDepth( viewDef ) ) {
		return false;
	}
	if ( tr.specialALLightImage == NULL ) {
		tr.specialALLightImage =
				globalImages->GetImage( "gfx/lights/round.tga" );
	}
	if ( tr.specialALLightImage == NULL ) {
		static bool warnedMissingLightImage = false;
		if ( !warnedMissingLightImage ) {
			warnedMissingLightImage = true;
			common->Warning(
					"Vulkan: Alpha Labs special effect is missing gfx/lights/round.tga" );
		}
		return false;
	}

	idImage *depthImage = globalImages->currentDepthImage;
	depthImage->SetSamplerState( TF_NEAREST, TR_CLAMP );
	tr.specialALLightImage->SetSamplerState( TF_LINEAR, TR_CLAMP );
	const VkDescriptorSet depthSet =
			VK_GuiExecutor_GetImageDescriptor( depthImage->GetDeviceHandle() );
	const VkDescriptorSet lightSet = VK_GuiExecutor_GetImageDescriptor(
			tr.specialALLightImage->GetDeviceHandle() );
	const VkPipeline pipeline = VK_Exec_GetGLSLMaterialPipeline(
			VK_GLSL_PROGRAM_FAMILY_AL,
			GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE, false );
	if ( depthSet == VK_NULL_HANDLE || lightSet == VK_NULL_HANDLE
			|| pipeline == VK_NULL_HANDLE ) {
		return false;
	}

	VK_Exec_SetSpecialEffectsViewport( viewDef );
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
	vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( vkExec.cmd, VK_FALSE );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 0, 1, &depthSet, 0, NULL );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 1, 1, &lightSet, 0, NULL );

	const int viewportWidth =
			viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int viewportHeight =
			viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	const float distanceScale = 2000.0f;
	int drawnLights = 0;
	for ( int i = 0; i < tr.primaryWorld->lightDefs.Num(); i++ ) {
		idRenderLightLocal *light = tr.primaryWorld->lightDefs[ i ];
		if ( light == NULL ) {
			continue;
		}
		idVec3 lightColor( light->parms.shaderParms[ 0 ],
				light->parms.shaderParms[ 1 ],
				light->parms.shaderParms[ 2 ] );
		if ( lightColor.LengthSqr() <= idMath::FLOAT_EPSILON ) {
			continue;
		}
		lightColor.Normalize();

		float x1;
		float y1;
		float x2;
		float y2;
		float lightDepth;
		idVec3 eyePoint;
		const float lightSize = 300.0f;
		if ( !VK_Exec_ProjectRVSpecialLight( viewDef,
				light->globalLightOrigin, lightSize,
				x1, y1, x2, y2, eyePoint, lightDepth ) ) {
			continue;
		}

		float parms[ 16 ][ 4 ];
		memset( parms, 0, sizeof( parms ) );
		parms[ 0 ][ 0 ] = distanceScale;
		parms[ 1 ][ 0 ] = 1.0f;
		parms[ 1 ][ 1 ] = 1.0f;
		parms[ 2 ][ 0 ] = eyePoint[ 0 ];
		parms[ 2 ][ 1 ] = eyePoint[ 1 ];
		parms[ 2 ][ 2 ] = eyePoint[ 2 ];
		parms[ 3 ][ 0 ] = lightColor[ 0 ];
		parms[ 3 ][ 1 ] = lightColor[ 1 ];
		parms[ 3 ][ 2 ] = lightColor[ 2 ];
		parms[ 3 ][ 3 ] = 1.0f;
		parms[ 4 ][ 0 ] = lightSize;
		parms[ 6 ][ 0 ] = lightDepth;
		// Direct Vulkan controller capture samples the resolved hardware
		// depth image. Stock material draws leave this marker at zero and
		// continue sampling the authored encoded DepthTexture.
		parms[ 7 ][ 0 ] = 1.0f;
		parms[ 12 ][ 0 ] = (float)VK_Exec_ActiveFramebufferHeight();
		parms[ 13 ][ 0 ] = (float)viewDef->viewport.x1;
		parms[ 13 ][ 1 ] = (float)viewDef->viewport.y1;
		parms[ 14 ][ 0 ] = (float)viewportWidth;
		parms[ 14 ][ 1 ] = (float)viewportHeight;
		const int uniformOffset =
				VK_Exec_InteractionUniformAlloc( parms, sizeof( parms ) );
		if ( uniformOffset < 0 ) {
			break;
		}

		const float ndcX1 = x1 * 2.0f / viewportWidth - 1.0f;
		const float ndcX2 = x2 * 2.0f / viewportWidth - 1.0f;
		const float ndcY1 = 1.0f - y1 * 2.0f / viewportHeight;
		const float ndcY2 = 1.0f - y2 * 2.0f / viewportHeight;
		if ( !VK_Exec_BindSpecialEffectsQuad(
				ndcX1, ndcY2, ndcX2, ndcY1 ) ) {
			break;
		}
		const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
		const uint32_t dynamicOffset = (uint32_t)uniformOffset;
		vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
				1, &dynamicOffset );
		vkGuiPushConstants_t push;
		VK_Exec_InitSpecialEffectsPushConstants( push );
		vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, sizeof( push ), &push );
		VK_Device_CountDrawIndexed( (int)( 6 ), (int)( 4 ) );
		vkCmdDrawIndexed( vkExec.cmd, 6, 1, 0, 0, 0 );
		drawnLights++;
	}
	return drawnLights > 0;
}

static void VK_Exec_DrawRVSpecialEffects( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || vkExec.pendingSpecialEffectsView != viewDef ) {
		if ( viewDef != NULL && vkExec.pendingSpecialEffectsMask != 0 ) {
			static bool warnedSpecialEffectsViewMismatch = false;
			if ( !warnedSpecialEffectsViewMismatch ) {
				warnedSpecialEffectsViewMismatch = true;
				common->Warning(
						"Vulkan: Raven special-effects view mismatch (pending=%p draw=%p)",
						vkExec.pendingSpecialEffectsView, viewDef );
			}
		}
		return;
	}
	if ( vkExec.activePipelineTarget.samples != VK_SAMPLE_COUNT_1_BIT ) {
		// The forward scene is resolved by the immediately following
		// RC_RESOLVE_MSAA command. Keep the matching viewDef alive and apply
		// the controller to that single-sample destination instead of trying
		// to feed vkCmdCopyImage from a multisampled attachment.
		vkExec.pendingSpecialEffectsSource = vkExec.activeRenderTexture;
		vkExec.pendingSpecialEffectsNeedsResolve = true;
		return;
	}
	const int activeMask = vkExec.pendingSpecialEffectsMask;
	bool sharedSpecialFrame = r_rendererSharedSpecialFrame.GetBool()
		&& R_ClassicSpecialFrameDomain_FindRavenEffectsView( viewDef ) != NULL;
	if ( sharedSpecialFrame && !R_ClassicSpecialFrameDomain_ReadyForBackend( viewDef,
			CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
			CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN ) ) {
		// As on OpenGL: the established effect executor runs, and the
		// command is accounted a named classic fallback, never owned (REN-01).
		R_ClassicSpecialFrameDomain_RecordBackendFallback( viewDef,
			CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
			CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN,
			CLASSIC_SPECIAL_FRAME_FAILURE_BACKEND_NOT_READY, 0 );
		sharedSpecialFrame = false;
	}
	vkExec.pendingSpecialEffectsView = NULL;
	vkExec.pendingSpecialEffectsMask = 0;
	vkExec.pendingSpecialEffectsSource = NULL;
	vkExec.pendingSpecialEffectsNeedsResolve = false;

	bool drewBlur = false;
	bool drewAL = false;
	if ( ( activeMask & SPECIAL_EFFECT_BLUR ) != 0 ) {
		drewBlur = VK_Exec_DrawRVSpecialBlur( viewDef );
	}
	if ( ( activeMask & SPECIAL_EFFECT_AL ) != 0 ) {
		drewAL = VK_Exec_DrawRVSpecialAL( viewDef );
	}
	if ( sharedSpecialFrame && drewBlur ) {
		(void)R_ClassicSpecialFrameDomain_RecordOwned( viewDef,
			CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
			CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN, SPECIAL_EFFECT_BLUR );
	}
	if ( sharedSpecialFrame && drewAL ) {
		(void)R_ClassicSpecialFrameDomain_RecordOwned( viewDef,
			CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
			CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN, SPECIAL_EFFECT_AL );
	}

	static bool loggedBlur = false;
	static bool loggedAL = false;
	if ( drewBlur && !loggedBlur ) {
		loggedBlur = true;
		common->Printf(
				"Vulkan: Raven MedLabs controller drew its native depth-aware blur pass\n" );
	}
	if ( drewAL && !loggedAL ) {
		loggedAL = true;
		common->Printf(
				"Vulkan: Raven Alpha Labs controller drew projected light overlays\n" );
	}
}

bool VK_GuiExecutor_SpecialEffectsAwaitResolve(
		idRenderTexture *sourceRenderTexture ) {
	return vkExec.pendingSpecialEffectsNeedsResolve
			&& vkExec.pendingSpecialEffectsView != NULL
			&& vkExec.pendingSpecialEffectsMask != 0
			&& vkExec.pendingSpecialEffectsSource == sourceRenderTexture;
}

void VK_GuiExecutor_DrawResolvedSpecialEffects(
		idRenderTexture *sourceRenderTexture,
		idRenderTexture *destinationRenderTexture ) {
	if ( !VK_GuiExecutor_SpecialEffectsAwaitResolve( sourceRenderTexture )
			|| destinationRenderTexture == NULL ) {
		return;
	}

	idRenderTexture *savedRenderTexture = vkExec.activeRenderTexture;
	const int savedCubeFace = vkExec.activeCubeFace;
	idRenderTexture *savedBackEndRenderTexture = backEnd.renderTexture;
	idRenderTexture *savedFeedbackRenderTexture =
			backEnd.feedbackRenderTexture;
	if ( !VK_Exec_SetRenderTarget( destinationRenderTexture ) ) {
		return;
	}
	backEnd.renderTexture = destinationRenderTexture;
	backEnd.feedbackRenderTexture = NULL;
	vkExec.pendingSpecialEffectsNeedsResolve = false;
	const viewDef_t *effectsView = vkExec.pendingSpecialEffectsView;
	vkSceneScaleState_t sceneScaleState;
	VK_TemporalPresentation_ClearScaleState( sceneScaleState );
	const viewDef_t *rootView =
		VK_TemporalPresentation_RootForView( effectsView );
	if ( rootView != NULL ) {
		(void)VK_TemporalPresentation_BeginScale( sceneScaleState,
			effectsView, rootView,
			(int)vkExec.activeExtent.width, (int)vkExec.activeExtent.height, false );
	}
	VK_Exec_DrawRVSpecialEffects( effectsView );
	VK_TemporalPresentation_RestoreScale( sceneScaleState, effectsView );

	(void)VK_Exec_SetRenderTarget( savedRenderTexture, savedCubeFace );
	backEnd.renderTexture = savedBackEndRenderTexture;
	backEnd.feedbackRenderTexture = savedFeedbackRenderTexture;
}

static idCVar r_vkARBTranslation( "r_vkARBTranslation", "1", CVAR_RENDERER | CVAR_INTEGER,
	"authored ARB material programs: 0 = skip programs without a native implementation, "
	"1 = translate them to GLSL, 2 = translate the stock families too (diagnostic comparison)", 0, 2 );

/*
====================
VK_Exec_BuildARBMaterialUniforms

The program environment draw_common.cpp gives ARB material stages:
RB_SetProgramEnvironment (env 0 current-render scale in both programs, vertex
env 1 global eye, fragment env 1 window-to-[0,1] scale) and
RB_SetProgramEnvironmentSpace (vertex env 5 local eye, 6-8 model rows).
vertexParm feeds both programs' locals unless fragmentParm is present.
Locals the material does not set read zero, the value of an unset GL local.
====================
*/
static bool VK_Exec_BuildARBMaterialUniforms( const viewDef_t *viewDef, const drawSurf_t *drawSurf,
		const shaderStage_t *stage, const std::vector<oq4material::ARBParameter> &parameters,
		oq4material::UniformBlock &block ) {
	const newShaderStage_t *newStage = stage->newStage;
	const float *regs = drawSurf->shaderRegisters;
	if ( newStage == NULL || regs == NULL || drawSurf->space == NULL ) {
		return false;
	}
	block = {};
	const int viewportWidth = Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 );
	const int viewportHeight = Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 );
	int textureWidth = viewportWidth;
	int textureHeight = viewportHeight;
	if ( globalImages->currentRenderImage != NULL ) {
		if ( globalImages->currentRenderImage->GetUploadWidth() > 0 ) {
			textureWidth = globalImages->currentRenderImage->GetUploadWidth();
		}
		if ( globalImages->currentRenderImage->GetUploadHeight() > 0 ) {
			textureHeight = globalImages->currentRenderImage->GetUploadHeight();
		}
	}
	const float *model = drawSurf->space->modelMatrix;
	for ( size_t i = 0; i < parameters.size() && i < (size_t)oq4material::MaxParameters; i++ ) {
		const oq4material::ARBParameter &parameter = parameters[ i ];
		float *value = block.parameters[ i ].data();
		const int index = parameter.index;
		const int ( *source )[ 4 ] = NULL;
		switch ( parameter.space ) {
			case oq4material::ARBParameterSpace::VertexLocal:
				if ( index < newStage->numVertexParms ) {
					source = &newStage->vertexParms[ index ];
				}
				break;
			case oq4material::ARBParameterSpace::FragmentLocal:
				if ( newStage->numFragmentParms > 0 ) {
					if ( index < newStage->numFragmentParms ) {
						source = &newStage->fragmentParms[ index ];
					}
				} else if ( index < newStage->numVertexParms ) {
					source = &newStage->vertexParms[ index ];
				}
				break;
			case oq4material::ARBParameterSpace::VertexEnv:
			case oq4material::ARBParameterSpace::FragmentEnv: {
				const bool fragment = parameter.space == oq4material::ARBParameterSpace::FragmentEnv;
				if ( index == 0 ) {
					value[ 0 ] = (float)viewportWidth / (float)textureWidth;
					value[ 1 ] = (float)viewportHeight / (float)textureHeight;
					value[ 3 ] = 1.0f;
				} else if ( index == 1 && fragment ) {
					value[ 0 ] = 1.0f / (float)viewportWidth;
					value[ 1 ] = 1.0f / (float)viewportHeight;
					value[ 3 ] = 1.0f;
				} else if ( index == 1 ) {
					value[ 0 ] = viewDef->renderView.vieworg[ 0 ];
					value[ 1 ] = viewDef->renderView.vieworg[ 1 ];
					value[ 2 ] = viewDef->renderView.vieworg[ 2 ];
					value[ 3 ] = 1.0f;
				} else if ( index == 5 && !fragment ) {
					idVec3 localEye;
					R_GlobalPointToLocal( drawSurf->space->modelMatrix, viewDef->renderView.vieworg, localEye );
					value[ 0 ] = localEye[ 0 ];
					value[ 1 ] = localEye[ 1 ];
					value[ 2 ] = localEye[ 2 ];
					value[ 3 ] = 1.0f;
				} else if ( index >= 6 && index <= 8 && !fragment ) {
					const int row = index - 6;
					value[ 0 ] = model[ row ];
					value[ 1 ] = model[ row + 4 ];
					value[ 2 ] = model[ row + 8 ];
					value[ 3 ] = model[ row + 12 ];
				} else {
					// The translator rejects every other environment index.
					return false;
				}
				break;
			}
		}
		if ( source != NULL ) {
			for ( int j = 0; j < 4; j++ ) {
				value[ j ] = regs[ ( *source )[ j ] ];
			}
		}
	}
	memcpy( block.modelView.data(), drawSurf->space->modelViewMatrix, sizeof( float ) * 16 );
	R_GetDepthHackProjectionMatrix( viewDef, drawSurf->space->weaponDepthHack,
		drawSurf->space->modelDepthHack, block.projection.data() );
	myGlMultMatrix( block.modelView.data(), block.projection.data(), block.modelViewProjection.data() );
	VK_FixupClipSpaceZ( block.modelViewProjectionVulkan.data(), block.modelViewProjection.data() );
	// The ARB material path loads no texture matrix.
	for ( int i = 0; i < oq4material::MaxTextureMatrices; i++ ) {
		for ( int j = 0; j < 4; j++ ) {
			block.textureMatrix[ i ][ j * 5 ] = 1.0f;
		}
	}
	for ( int i = 0; i < 4; i++ ) {
		block.stageColor[ i ] = regs[ stage->color.registers[ i ] ];
	}
	// RB_SetStageVertexColorPointer always enables the color array.
	block.controls[ 0 ] = 1.0f;
	if ( stage->hasAlphaTest ) {
		block.controls[ 1 ] = static_cast<float>( stage->alphaTestMode == GL_LESS ? oq4material::AlphaCompare::Less
			: stage->alphaTestMode == GL_EQUAL ? oq4material::AlphaCompare::Equal
			: stage->alphaTestMode == GL_GEQUAL ? oq4material::AlphaCompare::GreaterEqual
			: oq4material::AlphaCompare::Greater );
		block.controls[ 2 ] = regs[ stage->alphaTestRegister ];
	}
	block.controls[ 3 ] = static_cast<float>( VK_Exec_ActiveFramebufferHeight() );
	return true;
}

// Draws an authored ARB vertex/fragment program pair through the GLSL
// translation (ARBTranslator.cpp). Either side may be the fixed-function
// stage it replaces.
static bool VK_Exec_DrawARBProgramStage( const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const srfTriangles_t *tri,
		bool worldDepthState, const shaderStage_t *stage, int stageNum ) {
	const newShaderStage_t *newStage = stage->newStage;
	const char *vertexFile = newStage->vertexProgram != 0
			? VK_MaterialProgramFileName( GL_VERTEX_PROGRAM_ARB, newStage->vertexProgram ) : NULL;
	const char *fragmentFile = newStage->fragmentProgram != 0
			? VK_MaterialProgramFileName( GL_FRAGMENT_PROGRAM_ARB, newStage->fragmentProgram ) : NULL;
	if ( vertexFile == NULL && fragmentFile == NULL ) {
		return false;
	}
	const std::vector<oq4material::ARBParameter> *parameters =
			VK_MaterialPrograms_ARBParameters( vertexFile, fragmentFile );
	if ( parameters == NULL ) {
		return false;
	}
	oq4material::UniformBlock block = {};
	if ( !VK_Exec_BuildARBMaterialUniforms( viewDef, drawSurf, stage, *parameters, block ) ) {
		return false;
	}
	const bool separateColor = VK_Exec_BindGLSLStageColor( drawSurf, tri, stage, stageNum, true );
	int texCoordSource = 0;
	if ( stage->texture.texgen == TG_POT_CORRECTION && !VK_Exec_BindAuthoredTexGen( drawSurf, tri, stage, texCoordSource ) ) {
		return false;
	}
	if ( !VK_MaterialPrograms_BindARB( vertexFile, fragmentFile, newStage, block,
			stage->drawStateBits, separateColor, texCoordSource ) ) {
		return false;
	}
	VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
	VK_Device_CountDrawIndexed( tri->numIndexes, tri->numVerts );
	vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
	return true;
}

// Draws the stock ARB newStage families for which Vulkan has native SPIR-V,
// and translates every other authored program. The stable family query
// deliberately avoids depending on parser handle allocation order.
static void VK_Exec_DrawProgramStage( const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const srfTriangles_t *tri, const float mvp[ 16 ],
		bool worldDepthState, const shaderStage_t *stage, int stageNum ) {
	const newShaderStage_t *newStage = stage->newStage;
	const idMaterial *shader = drawSurf->material;
	const float *regs = drawSurf->shaderRegisters;
	if ( newStage == NULL || newStage->customLighting ) {
		return;
	}
	if ( r_skipNewAmbient.GetBool() && shader->GetSort() < SS_POST_PROCESS ) {
		return;
	}
	if ( newStage->glslProgram ) {
		(void)VK_Exec_DrawGLSLProgramStage( viewDef, drawSurf, tri, mvp,
				worldDepthState, stage, stageNum );
		return;
	}

	const vkMaterialProgramFamily_t fragmentFamily =
			R_GetARBProgramFamily( GL_FRAGMENT_PROGRAM_ARB,
				newStage->fragmentProgram );
	const vkMaterialProgramFamily_t vertexFamily =
			R_GetARBProgramFamily( GL_VERTEX_PROGRAM_ARB,
				newStage->vertexProgram );
	vkMaterialProgramFamily_t family = fragmentFamily;
	if ( family == VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN ) {
		family = vertexFamily;
	}
	// A native family implements a complete stock pair. Any program without
	// one, on either side, means the pair is authored and is translated.
	const bool authoredVertex = newStage->vertexProgram != 0
			&& vertexFamily == VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN;
	const bool authoredFragment = newStage->fragmentProgram != 0
			&& fragmentFamily == VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN;
	const bool mixedFamilies = fragmentFamily != VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN
			&& vertexFamily != VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN
			&& fragmentFamily != vertexFamily;
	const int translation = r_vkARBTranslation.GetInteger();
	const bool authored = family == VK_MATERIAL_PROGRAM_FAMILY_UNKNOWN || authoredVertex
			|| authoredFragment || mixedFamilies;
	if ( authored || translation >= 2 ) {
		if ( translation >= 1 && VK_Exec_DrawARBProgramStage( viewDef, drawSurf, tri,
				worldDepthState, stage, stageNum ) ) {
			return;
		}
		if ( authored ) {
			// Once per material until the next program reload; the program's own
			// compile or bind diagnostic, when it has one, names the cause.
			if ( VK_MaterialPrograms_ReportOnce( "ARB material", shader->GetName() ) ) {
				common->Printf( "Vulkan: authored ARB material program stage skipped (%s%s)\n", shader->GetName(),
						translation >= 1 ? "" : "; r_vkARBTranslation 0" );
			}
			return;
		}
		// A stock pair whose diagnostic translation failed keeps its native path.
		if ( VK_MaterialPrograms_ReportOnce( "ARB stock pair", shader->GetName() ) ) {
			common->Printf( "Vulkan: r_vkARBTranslation 2 could not translate the stock pair in '%s'; its native implementation draws instead\n",
					shader->GetName() );
		}
	}

	if ( family == VK_MATERIAL_PROGRAM_FAMILY_MONOCHROME ) {
		// The retail PK4 names monochrome.vfp but does not contain its source.
		// Preserve the authored test material with the documented grayscale
		// reconstruction embedded above: fragmentMap 0, sampled alpha, and
		// the ordinary material blend/depth/alpha-test contract.
		if ( newStage->numFragmentProgramImages < 1
				|| newStage->fragmentProgramImages[ 0 ] == NULL ) {
			return;
		}
		const VkDescriptorSet imageSet = VK_Exec_ImageDescriptor(
				newStage->fragmentProgramImages[ 0 ]->GetDeviceHandle(), true );
		const VkPipeline pipeline = VK_Exec_GetProgramPipeline(
				family, stage->drawStateBits, false );
		if ( imageSet == VK_NULL_HANDLE || pipeline == VK_NULL_HANDLE ) {
			return;
		}

		vkGuiPushConstants_t push;
		memset( &push, 0, sizeof( push ) );
		memcpy( push.mvp, mvp, sizeof( push.mvp ) );
		if ( regs != NULL ) {
			for ( int i = 0; i < 4; i++ ) {
				push.stageColor[ i ] =
						regs[ stage->color.registers[ i ] ];
			}
		} else {
			push.stageColor[ 0 ] = push.stageColor[ 1 ] =
					push.stageColor[ 2 ] = push.stageColor[ 3 ] = 1.0f;
		}
		push.params[ 1 ] = VK_Exec_AlphaTestModeValue( stage );
		push.params[ 2 ] = stage->hasAlphaTest && regs != NULL
				? regs[ stage->alphaTestRegister ] : 0.0f;

		VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
		vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				vkExec.interactionPipelineLayout, 0, 1, &imageSet, 0, NULL );
		vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, sizeof( push ), &push );
		VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
		vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );

		static bool loggedMonochromeProgram = false;
		if ( !loggedMonochromeProgram ) {
			loggedMonochromeProgram = true;
			common->Printf( "Vulkan: first monochrome compatibility program stage drew (%s)\n",
					shader->GetName() );
		}
		return;
	}

	if ( family == VK_MATERIAL_PROGRAM_FAMILY_REFRACTIVE_GLASS ) {
		if ( VK_Exec_DrawRefractiveGlassStage( viewDef, drawSurf, tri, mvp,
				worldDepthState, stage ) ) {
			static bool loggedRefractiveGlass = false;
			if ( !loggedRefractiveGlass ) {
				loggedRefractiveGlass = true;
				common->Printf(
						"Vulkan: first refractive-glass compatibility stage drew (%s)\n",
						shader->GetName() );
			}
		}
		return;
	}

	if ( family == VK_MATERIAL_PROGRAM_FAMILY_BUMPY_ENVIRONMENT ) {
		if ( VK_Exec_DrawBumpyProgramStage( viewDef, drawSurf, tri, mvp,
				worldDepthState, stage ) ) {
			static bool loggedBumpyProgram = false;
			if ( !loggedBumpyProgram ) {
				loggedBumpyProgram = true;
				common->Printf( "Vulkan: first explicit bumpy-environment program stage drew (%s)\n",
						shader->GetName() );
			}
		}
		return;
	}

	const bool masked = family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK
			|| family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_GRAY_WITH_MASK
			|| family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK_AND_VERTEX;
	const bool vertexColorVariant =
			family == VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE_WITH_MASK_AND_VERTEX;
	if ( family != VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE && !masked ) {
		return;
	}
	const int numTextures = masked ? 3 : 2;
	if ( newStage->numFragmentProgramImages < numTextures
			|| drawSurf->space == NULL ) {
		return;
	}
	VkDescriptorSet textureSets[ 3 ];
	for ( int i = 0; i < numTextures; i++ ) {
		idImage *image = newStage->fragmentProgramImages[ i ];
		if ( image == NULL ) {
			return;
		}
		textureSets[ i ] =
				VK_Exec_ImageDescriptor( image->GetDeviceHandle(), true );
		if ( textureSets[ i ] == VK_NULL_HANDLE ) {
			return;
		}
	}
	// set 5: the scene depth for the refracted-read test, or white (a depth
	// of 1.0 is never nearer than the haze) when the test is off
	idImage *hazeDepthImage = globalImages->currentDepthImage;
	const bool hazeDepthReject = VK_Exec_StageWantsHeatHazeSceneDepth( stage )
			&& backEnd.currentDepthCopied && hazeDepthImage != NULL
			&& hazeDepthImage->GetOpts().width > 0 && hazeDepthImage->GetOpts().height > 0;
	VkDescriptorSet hazeDepthSet = hazeDepthReject
			? VK_Exec_ImageDescriptor( hazeDepthImage->GetDeviceHandle(), true )
			: VK_NULL_HANDLE;
	if ( hazeDepthSet == VK_NULL_HANDLE && globalImages->whiteImage != NULL ) {
		hazeDepthSet = VK_GuiExecutor_GetResidentImageDescriptor( globalImages->whiteImage );
	}
	if ( hazeDepthSet == VK_NULL_HANDLE ) {
		return;
	}

	float parms[ 8 ][ 4 ];
	memset( parms, 0, sizeof( parms ) );
	for ( int i = 0; i < newStage->numVertexParms && i < 2; i++ ) {
		for ( int j = 0; j < 4; j++ ) {
			parms[ i ][ j ] = regs != NULL
					? regs[ newStage->vertexParms[ i ][ j ] ] : 0.0f;
		}
	}
	const float *modelView = drawSurf->space->modelViewMatrix;
	const float *projection = viewDef->projectionMatrix;
	parms[ 2 ][ 0 ] = modelView[ 2 ];
	parms[ 2 ][ 1 ] = modelView[ 6 ];
	parms[ 2 ][ 2 ] = modelView[ 10 ];
	parms[ 2 ][ 3 ] = modelView[ 14 ];
	// Row 0 without its off-axis term: the deform scale is the projection's x
	// scale over the distance. projection[8] times the eye depth would add an
	// off-axis view's shift (a levelshot tile, a VR or stereo eye, the temporal
	// AA jitter) and smear the haze, as R_LoadARBProgram rewrites it on OpenGL.
	parms[ 3 ][ 0 ] = projection[ 0 ];
	parms[ 3 ][ 1 ] = projection[ 4 ];
	parms[ 3 ][ 2 ] = 0.0f;
	parms[ 3 ][ 3 ] = projection[ 12 ];
	parms[ 4 ][ 0 ] = projection[ 3 ];
	parms[ 4 ][ 1 ] = projection[ 7 ];
	parms[ 4 ][ 2 ] = projection[ 11 ];
	parms[ 4 ][ 3 ] = projection[ 15 ];

	const int viewportWidth =
			viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int viewportHeight =
			viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}
	int textureWidth = viewportWidth;
	int textureHeight = viewportHeight;
	if ( globalImages->currentRenderImage != NULL ) {
		if ( globalImages->currentRenderImage->GetUploadWidth() > 0 ) {
			textureWidth =
					globalImages->currentRenderImage->GetUploadWidth();
		}
		if ( globalImages->currentRenderImage->GetUploadHeight() > 0 ) {
			textureHeight =
					globalImages->currentRenderImage->GetUploadHeight();
		}
	}
	parms[ 5 ][ 0 ] = (float)viewportWidth / (float)textureWidth;
	parms[ 5 ][ 1 ] = (float)viewportHeight / (float)textureHeight;
	parms[ 5 ][ 3 ] = 1.0f;
	parms[ 6 ][ 0 ] = 1.0f / (float)viewportWidth;
	parms[ 6 ][ 1 ] = 1.0f / (float)viewportHeight;
	parms[ 6 ][ 2 ] = (float)VK_Exec_ActiveFramebufferHeight();
	parms[ 7 ][ 0 ] = (float)viewDef->viewport.x1;
	parms[ 7 ][ 1 ] = (float)viewDef->viewport.y1;
	// 0..1 screen space to the depth capture's texture space
	parms[ 7 ][ 2 ] = 1.0f;
	parms[ 7 ][ 3 ] = 1.0f;
	if ( hazeDepthSet != VK_NULL_HANDLE && hazeDepthReject ) {
		parms[ 7 ][ 2 ] = (float)viewportWidth / (float)hazeDepthImage->GetOpts().width;
		parms[ 7 ][ 3 ] = (float)viewportHeight / (float)hazeDepthImage->GetOpts().height;
	}

	const int uniformOffset =
			VK_Exec_InteractionUniformAlloc( parms, sizeof( parms ) );
	if ( uniformOffset < 0 ) {
		return;
	}

	bool separateColor = false;
	if ( vertexColorVariant && drawSurf->decalColorCache != NULL
			&& stageNum >= 0 && stageNum < drawSurf->decalColorStageCount
			&& drawSurf->decalColorStride >= tri->numVerts * 4 ) {
		// Offset zero is a legal VBO-backed Position() result; see
		// VK_Exec_BindGLSLStageColor.
		const void *colorData = vertexCache.Position( drawSurf->decalColorCache );
		const size_t colorBytes = (size_t)tri->numVerts * 4;
		const int colorOffset = VK_Ring_Alloc(
				vkExec.vertexRings[ vkExec.frameSlot ],
				RB_DrawVertAttributePointer( colorData,
					drawSurf->decalColorOffset + stageNum * drawSurf->decalColorStride ),
				colorBytes, 4 );
		if ( colorOffset >= 0 ) {
			const VkBuffer colorBuffer =
					vkExec.vertexRings[ vkExec.frameSlot ].buffer;
			const VkDeviceSize bindOffset = (VkDeviceSize)colorOffset;
			VK_Exec_CmdBindVertexBuffer( vkExec.cmd, 1, colorBuffer, bindOffset );
			separateColor = true;
		}
	}

	VkPipeline pipeline = VK_Exec_GetProgramPipeline( family,
			stage->drawStateBits, separateColor );
	if ( pipeline == VK_NULL_HANDLE ) {
		return;
	}
	vkGuiPushConstants_t push;
	memset( &push, 0, sizeof( push ) );
	memcpy( push.mvp, mvp, sizeof( push.mvp ) );
	if ( regs != NULL ) {
		for ( int i = 0; i < 4; i++ ) {
			push.stageColor[ i ] =
					regs[ stage->color.registers[ i ] ];
		}
	} else {
		push.stageColor[ 0 ] = push.stageColor[ 1 ] =
				push.stageColor[ 2 ] = push.stageColor[ 3 ] = 1.0f;
	}
	push.params[ 1 ] = VK_Exec_AlphaTestModeValue( stage );
	push.params[ 2 ] = stage->hasAlphaTest && regs != NULL
			? regs[ stage->alphaTestRegister ] : 0.0f;

	VK_Exec_SetProgramStageDepthState( vkExec.cmd, stage, worldDepthState );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 0, (uint32_t)numTextures,
			textureSets, 0, NULL );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 5, 1, &hazeDepthSet, 0, NULL );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	const uint32_t dynamicOffset = (uint32_t)uniformOffset;
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.interactionPipelineLayout, 6, 1, &uniformSet,
			1, &dynamicOffset );
	vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
	VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
	vkCmdDrawIndexed( vkExec.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );

	static bool loggedHeatHazeFamily[ 4 ] = { false, false, false, false };
	const int logIndex = family - VK_MATERIAL_PROGRAM_FAMILY_HEAT_HAZE;
	if ( logIndex >= 0 && logIndex < 4 && !loggedHeatHazeFamily[ logIndex ] ) {
		loggedHeatHazeFamily[ logIndex ] = true;
		common->Printf( "Vulkan: first heat-haze program family %d stage drew (%s)\n",
				(int)family, shader->GetName() );
	}
}

// mirrors the GL backend's cross-frame cinematic upload dedupe (tr_render.cpp)
static const idCinematic *	vkGuiLastCinematic = NULL;
static int					vkGuiLastCinematicSerial = 0;
static unsigned long long	vkGuiLastCinematicStorageGeneration = 0;

// Every writer of globalImages->cinematicImage (the stage path below and the
// ray-tracing pre-pass) records what the image now holds, so the residency
// check never trusts a frame that another cinematic overwrote.
void VK_Exec_NoteCinematicUpload( const idCinematic *cinematic, int frameSerial ) {
	vkGuiLastCinematic = cinematic;
	vkGuiLastCinematicSerial = frameSerial;
	vkGuiLastCinematicStorageGeneration = globalImages->cinematicImage != NULL
		? globalImages->cinematicImage->GetStorageGeneration() : 0;
}

// True when the cinematic image already holds this cinematic's frame.
bool VK_Exec_CinematicResident( const idCinematic *cinematic, int frameSerial ) {
	const idImage *image = globalImages->cinematicImage;
	return image != NULL && frameSerial != 0 && cinematic == vkGuiLastCinematic
		&& frameSerial == vkGuiLastCinematicSerial && image->IsLoaded()
		&& image->GetStorageGeneration() == vkGuiLastCinematicStorageGeneration
		&& image->GetOpts().textureType == TT_2D;
}

static bool VK_Exec_StageIsDstAlphaMaskWriter( const shaderStage_t *stage ) {
	if ( stage == NULL || stage->lighting != SL_AMBIENT ) {
		return false;
	}
	return ( stage->drawStateBits & GLS_COLORMASK ) != 0
		&& ( stage->drawStateBits & GLS_ALPHAMASK ) == 0;
}

static bool VK_Exec_StageReadsDstAlpha( const shaderStage_t *stage ) {
	if ( stage == NULL || stage->lighting != SL_AMBIENT ) {
		return false;
	}
	if ( ( stage->drawStateBits & GLS_COLORMASK ) != 0 ) {
		return false;
	}
	const int srcB = stage->drawStateBits & GLS_SRCBLEND_BITS;
	const int dstB = stage->drawStateBits & GLS_DSTBLEND_BITS;
	return srcB == GLS_SRCBLEND_DST_ALPHA || srcB == GLS_SRCBLEND_ONE_MINUS_DST_ALPHA
		|| dstB == GLS_DSTBLEND_DST_ALPHA || dstB == GLS_DSTBLEND_ONE_MINUS_DST_ALPHA;
}

// True when an opaque/perforated material carries an active `maskcolor`
// destination-alpha writer followed by a `GL_DST_ALPHA` / `GL_ONE_MINUS_DST_ALPHA`
// color-writing overlay (e.g. `*_to_smolder` ember glows, marine helmet visors,
// grunt head glows, pickup rings). The RT G-buffer and material table exclude
// both stages so they never blow out as white emitters or double-count; Path
// Traced Mode 2 replays only these destination-alpha stage pairs in pre-fog
// pass 0 over the composited color & intact depth buffer (RT-07).
static bool VK_Exec_MaterialHasDstAlphaOverlay( const idMaterial *shader, const float *regs ) {
	if ( shader == NULL ) {
		return false;
	}
	bool sawMaskWriter = false;
	const int numStages = shader->GetNumStages();
	for ( int s = 0; s < numStages; ++s ) {
		const shaderStage_t *st = shader->GetStage( s );
		if ( st == NULL || st->lighting != SL_AMBIENT ) {
			continue;
		}
		if ( regs != NULL && regs[ st->conditionRegister ] == 0.0f ) {
			continue;
		}
		if ( VK_Exec_StageIsDstAlphaMaskWriter( st ) ) {
			sawMaskWriter = true;
		} else if ( sawMaskWriter && VK_Exec_StageReadsDstAlpha( st ) ) {
			return true;
		}
	}
	return false;
}

static void VK_Exec_DrawAmbientStages( const viewDef_t *viewDef, const drawSurf_t *drawSurf,
		const srfTriangles_t *tri, const float mvp[ 16 ], bool worldDepthState,
		bool dstAlphaOverlayOnly = false, vkAmbientStageBindCache_t *bindCache = NULL ) {
	VkCommandBuffer cmd = vkExec.cmd;
	const idMaterial *shader = drawSurf->material;
	const float *regs = drawSurf->shaderRegisters;
	bool nativePBRDiagnosticDrawn = false;
	if ( !dstAlphaOverlayOnly && worldDepthState && shader->Coverage() != MC_TRANSLUCENT ) {
		// Preparing the draw can transition its baked inputs for sampling, which
		// reopens the scope on the 2D baseline; the classic stages that follow
		// need the surface's depth, cull and bias back.
		const uint64 scopeBeforePBR = vkExec.mainScopeGeneration;
		const bool pbrSurfaceDrawn = VK_PBR_DrawEnvironment( cmd, viewDef, drawSurf, tri, mvp );
		if ( vkExec.mainScopeGeneration != scopeBeforePBR ) {
			VK_Exec_RestoreSurfaceState( cmd, viewDef, drawSurf, shader, worldDepthState, bindCache );
		} else if ( pbrSurfaceDrawn ) {
			VK_Exec_InvalidateStateCache();
			if ( bindCache != NULL ) {
				bindCache->Reset( vkExec.mainScopeGeneration );
			}
		}
		nativePBRDiagnosticDrawn = pbrSurfaceDrawn
			&& r_pbrDebug.GetInteger() != 0 && r_pbrDebug.GetInteger() != 6;
	}

	bool dstAlphaWriterSeen = false;
	for ( int stageNum = 0; stageNum < shader->GetNumStages(); stageNum++ ) {
		const shaderStage_t *pStage = shader->GetStage( stageNum );

		if ( regs != NULL && regs[ pStage->conditionRegister ] == 0 ) {
			continue;
		}
		if ( pStage->lighting != SL_AMBIENT ) {
			continue;
		}
		if ( dstAlphaOverlayOnly ) {
			if ( VK_Exec_StageIsDstAlphaMaskWriter( pStage ) ) {
				dstAlphaWriterSeen = true;
			} else if ( !( dstAlphaWriterSeen && VK_Exec_StageReadsDstAlpha( pStage ) ) ) {
				continue;
			}
		}
		if ( ( pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS ) ) == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE ) ) {
			continue;	// alpha-mask stage
		}
		if ( pStage->texture.dynamic == DI_REFLECTION_RENDER
				|| pStage->texture.dynamic == DI_REFRACTION_RENDER ) {
			continue;	// capture producer; a later image stage consumes it
		}
		// Feedback is captured lazily at the first stage that samples it.
		// This must run before the program-stage dispatcher/skip so program
		// materials see the same scheduling contract as fixed stages.
		bool feedbackCaptureFailed = false;
		const uint64 scopeBeforeCapture = vkExec.mainScopeGeneration;
		if ( !backEnd.currentRenderCopied && VK_Exec_StageUsesCurrentRender( pStage ) ) {
			if ( VK_Exec_AutomaticCaptureAllowed() ) {
				if ( !VK_Exec_CaptureCurrentRender( viewDef ) ) {
					feedbackCaptureFailed = true;
				}
			} else {
				backEnd.currentRenderCopied = true;
			}
		}
		if ( !backEnd.currentDepthCopied && VK_Exec_StageUsesCurrentDepth( pStage ) ) {
			if ( VK_Exec_AutomaticCaptureAllowed() ) {
				if ( !VK_Exec_CaptureCurrentDepth( viewDef ) ) {
					feedbackCaptureFailed = true;
				}
			} else {
				backEnd.currentDepthCopied = true;
			}
		}
		// Like soft particles, a failed capture only leaves the haze without
		// its depth test. On the bottom presets the haze makes no capture of
		// its own and tests only against one the view already has.
		if ( !backEnd.currentDepthCopied && R_HeatHazeDepthRejectCaptures()
				&& VK_Exec_StageWantsHeatHazeSceneDepth( pStage )
				&& VK_Exec_CaptureCurrentDepth( viewDef ) ) {
			// Scope interruption is tracked via mainScopeGeneration below.
		}
		if ( vkExec.mainScopeGeneration != scopeBeforeCapture ) {
			VK_Exec_RestoreSurfaceState( cmd, viewDef, drawSurf, shader, worldDepthState, bindCache );
		}
		if ( feedbackCaptureFailed ) {
			continue;
		}
		if ( pStage->newStage != NULL ) {
			// Program stages use the same per-stage depth-bias contract as
			// classic stages.  Decal materials can select either path, so
			// applying privatePolygonOffset only below would leave program
			// decals fighting the receiving surface.
			const bool stagePolygonOffset =
					worldDepthState && pStage->privatePolygonOffset != 0.0f;
			if ( stagePolygonOffset ) {
				VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
				VK_Exec_CmdSetDepthBias( cmd,
						r_offsetUnits.GetFloat() * pStage->privatePolygonOffset,
						r_offsetFactor.GetFloat() );
			}
			VK_Exec_DrawProgramStage( viewDef, drawSurf, tri, mvp,
					worldDepthState, pStage, stageNum );
			VK_Exec_InvalidateStateCache();
			if ( bindCache != NULL ) {
				bindCache->Reset( vkExec.mainScopeGeneration );
			}
			if ( stagePolygonOffset ) {
				if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
					VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
					VK_Exec_CmdSetDepthBias( cmd,
							r_offsetUnits.GetFloat() * shader->GetPolygonOffset(),
							r_offsetFactor.GetFloat() );
				} else {
					VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
				}
			}
			continue;
		}
		// Cube texgens draw through the cube pipeline.  Reflection stages
		// use environment.vfp or bumpyEnvironment.vfp when a normal map exists.
		const int texgen = pStage->texture.texgen;
		const bool cubeStage = texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE || texgen == TG_DIFFUSE_CUBE;
		const bool screenStage = texgen == TG_SCREEN || texgen == TG_SCREEN2;
		const bool glassStage = texgen == TG_GLASSWARP;
		bool reflectStage = false;
		bool bumpyReflectStage = false;
		const shaderStage_t *bumpStage = NULL;
		if ( texgen == TG_REFLECT_CUBE ) {
			if ( drawSurf->space == NULL ) {
				continue;
			}
			reflectStage = true;
			bumpStage = shader->GetBumpStage();
			bumpyReflectStage = bumpStage != NULL;
			if ( bumpyReflectStage && bumpStage->texture.image == NULL ) {
				continue;
			}
		}
		if ( worldDepthState && texgen != TG_EXPLICIT && texgen != TG_POT_CORRECTION
				&& !cubeStage && !reflectStage && !screenStage && !glassStage ) {
			continue;
		}
		if ( ( texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE ) && drawSurf->dynamicTexCoords == NULL ) {
			continue;	// the front-end texgen produced no direction stream
		}

		float color[ 4 ];
		if ( regs != NULL ) {
			color[ 0 ] = regs[ pStage->color.registers[ 0 ] ];
			color[ 1 ] = regs[ pStage->color.registers[ 1 ] ];
			color[ 2 ] = regs[ pStage->color.registers[ 2 ] ];
			color[ 3 ] = regs[ pStage->color.registers[ 3 ] ];
		} else {
			color[ 0 ] = color[ 1 ] = color[ 2 ] = color[ 3 ] = 1.0f;
		}

		// skip stages that can't change the framebuffer
		idImage *nativePBREmission = NULL;
		if ( worldDepthState ) {
			(void)VK_PBR_EmissionForStage( drawSurf, stageNum, nativePBREmission, color );
		}
		if ( nativePBRDiagnosticDrawn && nativePBREmission != NULL ) {
			continue;	// the diagnostic replaces emission as well as direct light
		}
		const int blendBits = pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
		if ( color[ 0 ] <= 0 && color[ 1 ] <= 0 && color[ 2 ] <= 0
				&& blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) ) {
			continue;
		}
		if ( color[ 3 ] <= 0 && blendBits == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA ) ) {
			continue;
		}

		// Native ordered PBR transparency: the light pass recorded this
		// surface's admitted draws instead of adding them, so they composite
		// here, in the authored stage's own sort position.
		if ( worldDepthState && VK_PBR_DrawTransparentStage( cmd, viewDef, drawSurf,
				tri, mvp, stageNum, color[ 3 ] ) ) {
			VK_Exec_InvalidateStateCache();
			if ( bindCache != NULL ) {
				bindCache->Reset( vkExec.mainScopeGeneration );
			}
			continue;
		}

		// soft particles (RB_TryDrawSoftParticleStage) fade against the
		// prepass depth. Like OpenGL, the capture is taken even under an
		// explicit offscreen chain, and a failed capture leaves the stage on
		// the plain path with no fade. A mirror's oblique near plane makes
		// depth depend on more than eye z, so the fade's linearised depth
		// would be wrong there: such a view draws its particles plain.
		bool softParticle = worldDepthState && drawSurf->decalColorCache == NULL
				&& !viewDef->obliqueNearPlane
				&& globalImages->currentDepthImage != NULL
				&& VK_SoftParticleStageSupported( drawSurf, pStage );
		if ( softParticle && !backEnd.currentDepthCopied ) {
			const uint64 scopeBeforeSoftDepth = vkExec.mainScopeGeneration;
			if ( !VK_Exec_CaptureCurrentDepth( viewDef ) ) {
				softParticle = false;
			}
			if ( vkExec.mainScopeGeneration != scopeBeforeSoftDepth ) {
				VK_Exec_RestoreSurfaceState( cmd, viewDef, drawSurf, shader, worldDepthState, bindCache );
			}
		}
		VkDescriptorSet softDepthDescriptor = VK_NULL_HANDLE;
		int softUniformOffset = -1;
		if ( softParticle ) {
			idImage *depthImage = globalImages->currentDepthImage;
			const int depthWidth = depthImage->GetOpts().width;
			const int depthHeight = depthImage->GetOpts().height;
			softDepthDescriptor = VK_Exec_ImageDescriptor( depthImage->GetDeviceHandle(), true );
			if ( depthWidth > 0 && depthHeight > 0 && softDepthDescriptor != VK_NULL_HANDLE ) {
				const int fbHeight = VK_Exec_ActiveFramebufferHeight();
				const unsigned long long depthGen = depthImage->GetStorageGeneration();
				const int additiveIndex = ( blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) ) ? 1 : 0;
				if ( vkExec.softParticleUniformFrame != backEnd.frameCount
						|| vkExec.softParticleUniformView != viewDef
						|| vkExec.softParticleUniformFbHeight != fbHeight
						|| vkExec.softParticleUniformDepthGen != depthGen ) {
					vkExec.softParticleUniformFrame = backEnd.frameCount;
					vkExec.softParticleUniformView = viewDef;
					vkExec.softParticleUniformFbHeight = fbHeight;
					vkExec.softParticleUniformDepthGen = depthGen;
					vkExec.softParticleUniformOffsets[ 0 ] = -1;
					vkExec.softParticleUniformOffsets[ 1 ] = -1;
				}
				softUniformOffset = vkExec.softParticleUniformOffsets[ additiveIndex ];
				if ( softUniformOffset < 0 ) {
					vkSoftParticleBlock_t block;
					memset( &block, 0, sizeof( block ) );
					block.depthInfo[ 0 ] = viewDef->projectionMatrix[ 10 ];
					block.depthInfo[ 1 ] = viewDef->projectionMatrix[ 14 ];
					block.depthInfo[ 2 ] = idMath::ClampFloat( 1.0f, 512.0f, r_softParticleFadeDistance.GetFloat() );
					block.depthInfo[ 3 ] = additiveIndex ? 1.0f : 0.0f;
					block.viewInfo[ 0 ] = (float)viewDef->viewport.x1;
					block.viewInfo[ 1 ] = (float)viewDef->viewport.y1;
					block.viewInfo[ 2 ] = 1.0f / (float)depthWidth;
					block.viewInfo[ 3 ] = 1.0f / (float)depthHeight;
					block.framebuffer[ 0 ] = (float)fbHeight;
					softUniformOffset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
					vkExec.softParticleUniformOffsets[ additiveIndex ] = softUniformOffset;
				}
			}
			if ( softUniformOffset < 0 ) {
				softParticle = false;
			}
		}

		// 3D world-space RT-lit translucent BSE smoke/dust particles:
		// Route ONLY alpha-blended BSE effects (SRC_ALPHA | ONE_MINUS_SRC_ALPHA) through
		// soft_particle_rt so additive emissive fire/sparks/plasma stay untouched while smoke
		// receives shadowed direct light, ambient, and world-space GI cache illumination.
		bool rtLitParticle = worldDepthState && drawSurf->decalColorCache == NULL
				&& !viewDef->obliqueNearPlane
				&& ( drawSurf->dsFlags & DSF_BSE_EFFECT ) != 0
				&& !drawSurf->space->weaponDepthHack && drawSurf->space->modelDepthHack == 0.0f
				&& !R_TriHasPrimBatchMesh( drawSurf->geo )
				&& pStage->newStage == NULL && !pStage->hasAlphaTest
				&& ( texgen == TG_EXPLICIT || texgen == TG_POT_CORRECTION )
				&& !cubeStage && !reflectStage && !glassStage && !screenStage
				&& nativePBREmission == NULL
				&& shader->GetSort() >= SS_FAR && shader->GetSort() < SS_POST_PROCESS
				&& ( pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK ) )
					== ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
				&& VK_RayTracing_LitParticlesActive( viewDef );
		int rtLitParticleUniformOffset = -1;
		VkDescriptorSet rtLitParticleDepthDesc = VK_NULL_HANDLE;
		VkDescriptorSet rtLitParticleSceneSet = VK_NULL_HANDLE;
		if ( rtLitParticle ) {
			rtLitParticleSceneSet = VK_RayTracing_SceneDescriptorSet( vkExec.frameSlot );
			rtLitParticleDepthDesc = softParticle
				? softDepthDescriptor
				: ( globalImages->whiteImage != NULL
					? VK_Exec_ImageDescriptor( globalImages->whiteImage->GetDeviceHandle(), true )
					: VK_NULL_HANDLE );
			if ( rtLitParticleSceneSet != VK_NULL_HANDLE && rtLitParticleDepthDesc != VK_NULL_HANDLE ) {
				vkRTLitParticleBlock_t rtBlock;
				memset( &rtBlock, 0, sizeof( rtBlock ) );
				rtBlock.depthInfo[ 0 ] = viewDef->projectionMatrix[ 10 ];
				rtBlock.depthInfo[ 1 ] = viewDef->projectionMatrix[ 14 ];
				rtBlock.depthInfo[ 2 ] = softParticle
					? idMath::ClampFloat( 1.0f, 512.0f, r_softParticleFadeDistance.GetFloat() )
					: 0.0f;
				rtBlock.depthInfo[ 3 ] = VK_HDRScene_LinearActive() ? 1.0f : 0.0f;
				if ( softParticle && globalImages->currentDepthImage != NULL ) {
					const int depthWidth = Max( 1, globalImages->currentDepthImage->GetOpts().width );
					const int depthHeight = Max( 1, globalImages->currentDepthImage->GetOpts().height );
					rtBlock.viewInfo[ 0 ] = (float)viewDef->viewport.x1;
					rtBlock.viewInfo[ 1 ] = (float)viewDef->viewport.y1;
					rtBlock.viewInfo[ 2 ] = 1.0f / (float)depthWidth;
					rtBlock.viewInfo[ 3 ] = 1.0f / (float)depthHeight;
				}
				rtBlock.framebuffer[ 0 ] = (float)VK_Exec_ActiveFramebufferHeight();
				rtBlock.framebuffer[ 1 ] = 1.0f;
				rtBlock.framebuffer[ 2 ] = ( VK_RayTracing_ActiveMode() == 2 || VK_RT_FrameSnapshot().shadows ) ? 1.0f : 0.0f;
				const float *mm = drawSurf->space->modelMatrix;
				rtBlock.modelRow0[ 0 ] = mm[ 0 ]; rtBlock.modelRow0[ 1 ] = mm[ 4 ]; rtBlock.modelRow0[ 2 ] = mm[ 8 ];  rtBlock.modelRow0[ 3 ] = mm[ 12 ];
				rtBlock.modelRow1[ 0 ] = mm[ 1 ]; rtBlock.modelRow1[ 1 ] = mm[ 5 ]; rtBlock.modelRow1[ 2 ] = mm[ 9 ];  rtBlock.modelRow1[ 3 ] = mm[ 13 ];
				rtBlock.modelRow2[ 0 ] = mm[ 2 ]; rtBlock.modelRow2[ 1 ] = mm[ 6 ]; rtBlock.modelRow2[ 2 ] = mm[ 10 ]; rtBlock.modelRow2[ 3 ] = mm[ 14 ];
				rtLitParticleUniformOffset = VK_Exec_InteractionUniformAlloc( &rtBlock, sizeof( rtBlock ) );
			}
			if ( rtLitParticleUniformOffset < 0 || rtLitParticleSceneSet == VK_NULL_HANDLE
					|| rtLitParticleDepthDesc == VK_NULL_HANDLE ) {
				rtLitParticle = false;
			}
		}

		// texture: cinematic or static image (RB_BindVariableStageImage contract)
		idImage *stageImage = NULL;
		if ( pStage->texture.cinematic != NULL ) {
			if ( r_skipDynamicTextures.GetBool() ) {
				stageImage = globalImages->defaultImage;
			} else {
				cinData_t cin = pStage->texture.cinematic->ImageForTime(
						(int)( 1000 * ( viewDef->floatTime + viewDef->renderView.shaderParms[ 11 ] ) ) );
				if ( cin.image != NULL ) {
					const bool sameFrameResident =
						VK_Exec_CinematicResident( pStage->texture.cinematic, cin.frameSerial )
						&& cin.imageHeight != cin.imageWidth * 6;
					if ( !sameFrameResident ) {
						globalImages->cinematicImage->UploadScratch( cin.image, cin.imageWidth, cin.imageHeight );
						VK_Exec_NoteCinematicUpload( pStage->texture.cinematic, cin.frameSerial );
					}
					stageImage = globalImages->cinematicImage;
				} else {
					stageImage = globalImages->blackImage;
				}
			}
		} else {
			// PBR color storage performs sRGB decode before filtering. The
			// conventional glow stage is replaced, never replayed per light.
			stageImage = nativePBREmission != NULL ? nativePBREmission : pStage->texture.image;
		}
		if ( stageImage == NULL ) {
			continue;
		}
		// cube/reflect stages sample through samplerCube; the descriptor's view must
		// really be a cube view or validation trips
		if ( cubeStage || reflectStage ) {
			const vkImageEntry_t *cubeEntry = VK_Image_GetEntry( stageImage->GetDeviceHandle() );
			if ( cubeEntry == NULL || !cubeEntry->isCube ) {
				continue;
			}
		}
		VkDescriptorSet descriptor = VK_GuiExecutor_GetResidentImageDescriptor( stageImage );
		if ( descriptor == VK_NULL_HANDLE ) {
			continue;
		}
		VkDescriptorSet glassDescriptors[ 2 ] = {
			VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		if ( glassStage ) {
			const vkImageEntry_t *warpEntry =
					VK_Image_GetEntry( stageImage->GetDeviceHandle() );
			if ( warpEntry == NULL || warpEntry->isCube
					|| globalImages->scratchImage2 == NULL
					|| globalImages->scratchImage == NULL ) {
				continue;
			}
			glassDescriptors[ 0 ] = VK_Exec_ImageDescriptor(
					globalImages->scratchImage2->GetDeviceHandle(), true );
			glassDescriptors[ 1 ] = VK_Exec_ImageDescriptor(
					globalImages->scratchImage->GetDeviceHandle(), true );
			if ( glassDescriptors[ 0 ] == VK_NULL_HANDLE
					|| glassDescriptors[ 1 ] == VK_NULL_HANDLE ) {
				continue;
			}
		}
		VkDescriptorSet bumpDescriptor = VK_NULL_HANDLE;
		if ( bumpyReflectStage ) {
			const vkImageEntry_t *bumpEntry =
					VK_Image_GetEntry( bumpStage->texture.image->GetDeviceHandle() );
			if ( bumpEntry == NULL || bumpEntry->isCube ) {
				continue;
			}
			bumpDescriptor =
					VK_GuiExecutor_GetImageDescriptor( bumpStage->texture.image->GetDeviceHandle() );
			if ( bumpDescriptor == VK_NULL_HANDLE ) {
				continue;
			}
		}

		// skybox/wobblesky direction stream: the front-end texgen writes
		// tightly packed vec3s into the CPU-backed vertex cache; stream them
		// into the frame ring and bind them as binding 1 next to the re-bound
		// idDrawVert stream (diffuse cube reads the idDrawVert normal off
		// binding 0 instead, so no extra buffer is needed)
		if ( texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE ) {
			if ( drawSurf->dynamicTexCoords == NULL ) {
				continue;
			}
			const void *dirCoords = vertexCache.Position( drawSurf->dynamicTexCoords );
			const int slot = vkExec.frameSlot;
			const int dirOffset = VK_Ring_Alloc( vkExec.vertexRings[ slot ], dirCoords,
					static_cast<size_t>( tri->numVerts ) * sizeof( idVec3 ), 16 );
			if ( dirOffset < 0 ) {
				continue;
			}
			// binding 0 is the surface's stream, resident or in the ring
			VkDeviceSize dirOffsets[ 2 ] = { 0, (VkDeviceSize)dirOffset };
			VkBuffer dirBuffers[ 2 ] = { VK_Exec_VertexStream( slot, vkExec.boundVertexOffset, dirOffsets[ 0 ] ),
				vkExec.vertexRings[ slot ].buffer };
			VK_Exec_CmdBindVertexBuffer( cmd, 0, dirBuffers[ 0 ], dirOffsets[ 0 ] );
			VK_Exec_CmdBindVertexBuffer( cmd, 1, dirBuffers[ 1 ], dirOffsets[ 1 ] );
		}

		vkGuiPushConstants_t push;
		memcpy( push.mvp, mvp, sizeof( push.mvp ) );
		// decal surfaces bake regs-color (x depth fade) into the uploaded
		// vertex colors; modulating by the regs color again double-applies
		// it (the skip culls above still use the regs color)
		bool bakedDecalStageColor = !cubeStage && !reflectStage && !glassStage
				&& drawSurf->decalColorCache != NULL
				&& stageNum < drawSurf->decalColorStageCount
				&& drawSurf->decalColorStride >= tri->numVerts * 4
				&& pStage->vertexColor != SVC_IGNORE;
		if ( bakedDecalStageColor ) {
			// Offset zero is a legal VBO-backed Position() result; see
			// VK_Exec_BindGLSLStageColor.
			const void *colorData = vertexCache.Position( drawSurf->decalColorCache );
			const size_t colorBytes = static_cast<size_t>( tri->numVerts ) * 4;
			const int colorOffset = VK_Ring_Alloc( vkExec.vertexRings[ vkExec.frameSlot ],
					RB_DrawVertAttributePointer( colorData,
						drawSurf->decalColorOffset + stageNum * drawSurf->decalColorStride ),
					colorBytes, 4 );
			if ( colorOffset >= 0 ) {
				const VkBuffer colorBuffer = vkExec.vertexRings[ vkExec.frameSlot ].buffer;
				const VkDeviceSize colorBindOffset = (VkDeviceSize)colorOffset;
				VK_Exec_CmdBindVertexBuffer( cmd, 1, colorBuffer, colorBindOffset );
			} else {
				bakedDecalStageColor = false;
			}
		}
		if ( bakedDecalStageColor ) {
			push.stageColor[ 0 ] = 1.0f;
			push.stageColor[ 1 ] = 1.0f;
			push.stageColor[ 2 ] = 1.0f;
			push.stageColor[ 3 ] = 1.0f;
		} else {
			push.stageColor[ 0 ] = color[ 0 ];
			push.stageColor[ 1 ] = color[ 1 ];
			push.stageColor[ 2 ] = color[ 2 ];
			push.stageColor[ 3 ] = color[ 3 ];
		}

		VK_Exec_SetPushTextureMatrix( pStage, regs, push );
		const vkImageEntry_t *stageEntry = VK_Image_GetEntry( stageImage->GetDeviceHandle() );
		if ( !cubeStage && !reflectStage && !glassStage && !screenStage
				&& stageEntry != NULL && stageEntry->materialSampleFlipY ) {
			VK_Exec_FlipPushTextureY( push );
		}
		int bumpyUniformOffset = -1;
		if ( reflectStage ) {
			idVec3 localViewOrigin;
			R_GlobalPointToLocal( drawSurf->space->modelMatrix, viewDef->renderView.vieworg, localViewOrigin );
			push.texMatrixS[ 0 ] = localViewOrigin[ 0 ];
			push.texMatrixS[ 1 ] = localViewOrigin[ 1 ];
			push.texMatrixS[ 2 ] = localViewOrigin[ 2 ];
			push.texMatrixS[ 3 ] = 0.0f;
			push.params[ 3 ] = 0.0f;
			if ( bumpyReflectStage ) {
				const float *modelMatrix = drawSurf->space->modelMatrix;
				vkBumpyEnvironmentBlock_t block;
				memset( &block, 0, sizeof( block ) );
				block.localViewOrigin[ 0 ] = localViewOrigin[ 0 ];
				block.localViewOrigin[ 1 ] = localViewOrigin[ 1 ];
				block.localViewOrigin[ 2 ] = localViewOrigin[ 2 ];
				block.localViewOrigin[ 3 ] = 1.0f;
				block.modelRow0[ 0 ] = modelMatrix[ 0 ];
				block.modelRow0[ 1 ] = modelMatrix[ 4 ];
				block.modelRow0[ 2 ] = modelMatrix[ 8 ];
				block.modelRow0[ 3 ] = modelMatrix[ 12 ];
				block.modelRow1[ 0 ] = modelMatrix[ 1 ];
				block.modelRow1[ 1 ] = modelMatrix[ 5 ];
				block.modelRow1[ 2 ] = modelMatrix[ 9 ];
				block.modelRow1[ 3 ] = modelMatrix[ 13 ];
				block.modelRow2[ 0 ] = modelMatrix[ 2 ];
				block.modelRow2[ 1 ] = modelMatrix[ 6 ];
				block.modelRow2[ 2 ] = modelMatrix[ 10 ];
				block.modelRow2[ 3 ] = modelMatrix[ 14 ];
				bumpyUniformOffset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
				if ( bumpyUniformOffset < 0 ) {
					continue;
				}
			}
		}

		switch ( pStage->vertexColor ) {
			case SVC_MODULATE:			push.params[ 0 ] = 1.0f; break;
			case SVC_INVERSE_MODULATE:	push.params[ 0 ] = 2.0f; break;
			default:					push.params[ 0 ] = 0.0f; break;
		}
		if ( nativePBREmission != NULL ) {
			// Native emission ignores vertex tint and bounds its radiance. 4 also
			// encodes it for the display-referred framebuffer. The emission view
			// (r_pbrDebug 6) shows the term exactly as it reaches the frame.
			const int debugMode = r_pbrDebug.GetInteger();
			push.params[ 0 ] = VK_HDRScene_DisplayReferredTarget() && ( debugMode == 0 || debugMode == 6 ) ? 4.0f : 3.0f;
		} else if ( !softParticle && !rtLitParticle ) {
			VK_Exec_ClampClassicStageColor( push.stageColor, pStage->vertexColor != SVC_IGNORE );
		}

		// Material parsing keeps alpha-test state explicitly; GLS_ATEST_BITS
		// are retained only for legacy fixed-function call sites.
		push.params[ 1 ] = VK_Exec_AlphaTestModeValue( pStage );
		push.params[ 2 ] = pStage->hasAlphaTest && regs != NULL
				? regs[ pStage->alphaTestRegister ] : 0.0f;
		if ( nativePBREmission != NULL && push.params[ 1 ] == 1.0f ) {
			push.params[ 1 ] = vkExec.alphaToCoverageSurface ? 3.0f : 4.0f;
		}

		if ( bindCache != NULL ) {
			bindCache->SyncScope( vkExec.mainScopeGeneration );
		}
		if ( worldDepthState ) {
			// stage depth semantics from the material parse: opaque and
			// perforated stages test EQUAL against the depth fill,
			// translucents test LEQUAL; GLS_DEPTHMASK set = writes OFF
			const int bits = pStage->drawStateBits;
			VkCompareOp compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
			if ( bits & GLS_DEPTHFUNC_EQUAL ) {
				compareOp = VK_COMPARE_OP_EQUAL;
			} else if ( bits & GLS_DEPTHFUNC_ALWAYS ) {
				compareOp = VK_COMPARE_OP_ALWAYS;
			}
			VK_Exec_CmdSetDepthCompareOp( cmd, compareOp );
			if ( bindCache != NULL ) { bindCache->depthCompareOp = compareOp; }
			const bool depthWrite = ( bits & GLS_DEPTHMASK ) == 0;
			if ( depthWrite ) {
				vkExec.currentDepthClean = false;
			}
			VK_Exec_CmdSetDepthWriteEnable( cmd, depthWrite ? VK_TRUE : VK_FALSE );
			if ( bindCache != NULL ) { bindCache->depthWrite = depthWrite ? 1 : 0; }
		}

		VkPipeline pipeline;
		if ( cubeStage ) {
			pipeline = VK_GuiExecutor_GetCubePipeline( pStage->drawStateBits, texgen == TG_DIFFUSE_CUBE );
		} else if ( reflectStage ) {
			pipeline = VK_GuiExecutor_GetEnvironmentPipeline( pStage->drawStateBits, bumpyReflectStage );
		} else if ( glassStage ) {
			pipeline = VK_Exec_GetGlassWarpPipeline( pStage->drawStateBits );
		} else if ( screenStage ) {
			pipeline = VK_GuiExecutor_GetScreenPipeline( pStage->drawStateBits, bakedDecalStageColor );
		} else if ( rtLitParticle ) {
			pipeline = VK_RayTracing_LitParticlePipeline( pStage->drawStateBits & ( GLS_SRCBLEND_BITS
					| GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK ) );
		} else if ( softParticle ) {
			pipeline = VK_Exec_ExtraPipeline( VK_EXTRA_KIND_SOFT_PARTICLE, vkExec.vertModule,
					vkExec.softParticleFragModule, pStage->drawStateBits & ( GLS_SRCBLEND_BITS
						| GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK ),
					VK_EXTRA_VERTEX_GUI, 0 );
		} else {
			pipeline = VK_GuiExecutor_GetPipeline( pStage->drawStateBits, bakedDecalStageColor );
		}
		if ( pipeline == VK_NULL_HANDLE ) {
			continue;
		}
		// per-stage polygon offset (RB_PrepareStageTexturing contract)
		const bool stagePolygonOffset = worldDepthState && pStage->privatePolygonOffset != 0.0f;
		if ( stagePolygonOffset ) {
			VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
			VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * pStage->privatePolygonOffset, r_offsetFactor.GetFloat() );
		}
		if ( rtLitParticle ) {
			static bool loggedFirstRTLitParticleStage = false;
			if ( !loggedFirstRTLitParticleStage ) {
				loggedFirstRTLitParticleStage = true;
				common->Printf( "Vulkan RT: first 3D RT-lit translucent particle stage drew (%s)\n", shader->GetName() );
			}
		} else if ( softParticle ) {
			static bool loggedFirstSoftParticleStage = false;
			if ( !loggedFirstSoftParticleStage ) {
				loggedFirstSoftParticleStage = true;
				common->Printf( "Vulkan: first soft particle stage drew (%s)\n", shader->GetName() );
			}
		}

		// one-shot bring-up evidence that a cube texgen actually drew
		if ( cubeStage ) {
			static bool loggedFirstCubeStage = false;
			if ( !loggedFirstCubeStage ) {
				loggedFirstCubeStage = true;
				common->Printf( "Vulkan: first cube-texgen stage drew (texgen %d, %s)\n", texgen, shader->GetName() );
			}
		}
		if ( reflectStage ) {
			static bool loggedFirstReflectStage[ 2 ] = { false, false };
			const int variant = bumpyReflectStage ? 1 : 0;
			if ( !loggedFirstReflectStage[ variant ] ) {
				loggedFirstReflectStage[ variant ] = true;
				common->Printf( "Vulkan: first %sreflect-cube environment stage drew (%s)\n",
						bumpyReflectStage ? "bumpy " : "", shader->GetName() );
			}
		}
		if ( screenStage ) {
			static bool loggedFirstScreenStage = false;
			if ( !loggedFirstScreenStage ) {
				loggedFirstScreenStage = true;
				common->Printf( "Vulkan: first projective screen-texgen stage drew (%s)\n",
						shader->GetName() );
			}
		}
		if ( glassStage ) {
			static bool loggedFirstGlassWarpStage = false;
			if ( !loggedFirstGlassWarpStage ) {
				loggedFirstGlassWarpStage = true;
				common->Printf( "Vulkan: first glass-warp stage drew (%s)\n",
						shader->GetName() );
			}
		}
		const VkPipelineLayout stageLayout = rtLitParticle
				? VK_RayTracing_ShadowInteractionPipelineLayout( false )
				: ( bumpyReflectStage || glassStage || softParticle
					? vkExec.interactionPipelineLayout : vkExec.pipelineLayout );
		const bool stateCacheOn = r_vkStateCache.GetBool();
		if ( stateCacheOn && bindCache != NULL && bindCache->pipeline == pipeline ) {
			if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.skippedAmbientPipelineBinds; }
			VK_Exec_CmdBindPipeline( cmd, pipeline );
		} else {
			if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.ambientPipelineBinds; }
			VK_Exec_CmdBindPipeline( cmd, pipeline );
			if ( bindCache != NULL ) { bindCache->pipeline = pipeline; }
		}
		if ( stateCacheOn && bindCache != NULL && bindCache->layout == stageLayout && bindCache->set0 == descriptor ) {
			if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.skippedAmbientDesc0Binds; }
			VK_Exec_CmdBindDescSet0( cmd, stageLayout, descriptor );
		} else {
			if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.ambientDesc0Binds; }
			VK_Exec_CmdBindDescSet0( cmd, stageLayout, descriptor );
			if ( bindCache != NULL ) {
				bindCache->layout = stageLayout;
				bindCache->set0 = descriptor;
			}
		}
		if ( rtLitParticle ) {
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 1, 1, &rtLitParticleDepthDesc, 0, NULL );
			const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
			const uint32_t dynamicOffset = (uint32_t)rtLitParticleUniformOffset;
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 6, 1, &uniformSet, 1, &dynamicOffset );
			const uint32_t zeroDynOff = 0u;
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 7, 1, &rtLitParticleSceneSet, 1, &zeroDynOff );
			vkExec.stateCache.descSetValidMask &= 1u;
		} else if ( softParticle ) {
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 1, 1, &softDepthDescriptor, 0, NULL );
			const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
			const uint32_t dynamicOffset = (uint32_t)softUniformOffset;
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 6, 1, &uniformSet, 1, &dynamicOffset );
			vkExec.stateCache.descSetValidMask &= 1u;
		} else if ( bumpyReflectStage ) {
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 1, 1, &bumpDescriptor, 0, NULL );
			const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
			const uint32_t dynamicOffset = (uint32_t)bumpyUniformOffset;
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 6, 1, &uniformSet, 1, &dynamicOffset );
			vkExec.stateCache.descSetValidMask &= 1u;
		} else if ( glassStage ) {
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					stageLayout, 1, 2, glassDescriptors, 0, NULL );
			vkExec.stateCache.descSetValidMask &= 1u;
		}
		vkCmdPushConstants( cmd, stageLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
		VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
		vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );

		if ( stagePolygonOffset ) {
			if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
				VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * shader->GetPolygonOffset(), r_offsetFactor.GetFloat() );
			} else {
				VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
			}
		}
	}
}

/*
===============================================================================

	Backend-neutral classic GUI whole-view consumer

	The preparation contract in ClassicGuiDomain owns material interpretation.
	This adapter is deliberately limited to geometry upload from legacyDrawSurf;
	all material state, register results, texture identity, transforms, and
	scissors come from immutable domain records.  Every fallible resource lookup
	and upload completes before the first indexed draw, so a rejection can still
	return to the untouched classic walker for the complete view.

===============================================================================
*/

enum vkClassicGuiRejectDetail_t {
	VK_CLASSIC_GUI_REJECT_NONE = 0,
	VK_CLASSIC_GUI_REJECT_VIEW_MUTATION,
	VK_CLASSIC_GUI_REJECT_OFFSCREEN_TARGET,
	VK_CLASSIC_GUI_REJECT_RENDER_SCOPE,
	VK_CLASSIC_GUI_REJECT_VIEWPORT,
	VK_CLASSIC_GUI_REJECT_DOMAIN_COUNTS,
	VK_CLASSIC_GUI_REJECT_DRAW_RECORD,
	VK_CLASSIC_GUI_REJECT_GEOMETRY,
	VK_CLASSIC_GUI_REJECT_PASS_RECORD,
	VK_CLASSIC_GUI_REJECT_PASS_STATE,
	VK_CLASSIC_GUI_REJECT_TEXTURE_BINDING,
	VK_CLASSIC_GUI_REJECT_TEXTURE_RESIDENCY,
	VK_CLASSIC_GUI_REJECT_DESCRIPTOR,
	VK_CLASSIC_GUI_REJECT_PIPELINE,
	VK_CLASSIC_GUI_REJECT_COVERAGE
};

typedef struct vkClassicGuiDrawPlan_s {
	const classicGuiDomainDraw_t *draw;
	const srfTriangles_t *tri;
	int vertexOffset;
	int indexOffset;
	int firstPass;
	int passCount;
	VkRect2D scissor;
	float mvp[ 16 ];
} vkClassicGuiDrawPlan_t;

typedef struct vkClassicGuiPassPlan_s {
	const rendererEvaluatedMaterialPass_t *pass;
	bool textureFlipY;
	VkPipeline pipeline;
	VkDescriptorSet descriptor;
	int stateBits;
	float alphaTestMode;
	VkCompareOp depthCompare;
	VkCullModeFlags cullMode;
} vkClassicGuiPassPlan_t;

static vkClassicGuiDrawPlan_t vkClassicGuiDrawPlans[ CLASSIC_GUI_DOMAIN_MAX_DRAWS ];
static vkClassicGuiPassPlan_t vkClassicGuiPassPlans[ CLASSIC_GUI_DOMAIN_MAX_EVALUATED_PASSES ];

static bool VK_ClassicGui_Fail( const viewDef_t *viewDef,
		classicGuiDomainFailure_t failure, int detail ) {
	R_ClassicGuiDomain_RecordBackendFallback( viewDef,
		CLASSIC_GUI_DOMAIN_BACKEND_VULKAN, failure, detail );
	return false;
}

static bool VK_ClassicGui_SourceNoopValid(
		const classicGuiDomainDraw_t &draw ) {
	switch ( draw.sourceSurface ) {
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_NULL_SURFACE:
		if ( draw.legacyDrawSurf != NULL ) {
			return false;
		}
		break;
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_MISSING_MATERIAL:
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_NO_AMBIENT:
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_PORTAL_SKY:
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_EMPTY_GEOMETRY:
		if ( draw.legacyDrawSurf == NULL ) {
			return false;
		}
		break;
	default:
		return false;
	}
	return !draw.packetBacked && draw.drawPacketIndex == -1
		&& draw.firstEvaluatedPass == -1 && draw.evaluatedPassCount == 0
		&& draw.activePassCount == 0 && draw.drawablePassCount == 0
		&& draw.inactivePassCount == 0 && draw.activeNoopPassCount == 0
		&& draw.noopPassCount == 0;
}

static bool VK_ClassicGui_MapSourceBlend( rendererBlendFactor_t factor, int &bits ) {
	switch ( factor ) {
	case RENDERER_BLEND_ZERO: bits = GLS_SRCBLEND_ZERO; return true;
	case RENDERER_BLEND_ONE: bits = GLS_SRCBLEND_ONE; return true;
	case RENDERER_BLEND_SRC_COLOR: bits = GLS_SRCBLEND_SRC_COLOR; return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_COLOR: bits = GLS_SRCBLEND_ONE_MINUS_SRC_COLOR; return true;
	case RENDERER_BLEND_DST_COLOR: bits = GLS_SRCBLEND_DST_COLOR; return true;
	case RENDERER_BLEND_ONE_MINUS_DST_COLOR: bits = GLS_SRCBLEND_ONE_MINUS_DST_COLOR; return true;
	case RENDERER_BLEND_SRC_ALPHA: bits = GLS_SRCBLEND_SRC_ALPHA; return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_ALPHA: bits = GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA; return true;
	case RENDERER_BLEND_DST_ALPHA: bits = GLS_SRCBLEND_DST_ALPHA; return true;
	case RENDERER_BLEND_ONE_MINUS_DST_ALPHA: bits = GLS_SRCBLEND_ONE_MINUS_DST_ALPHA; return true;
	case RENDERER_BLEND_SRC_ALPHA_SATURATE: bits = GLS_SRCBLEND_ALPHA_SATURATE; return true;
	default: return false;
	}
}

static bool VK_ClassicGui_MapDestinationBlend( rendererBlendFactor_t factor, int &bits ) {
	switch ( factor ) {
	case RENDERER_BLEND_ZERO: bits = GLS_DSTBLEND_ZERO; return true;
	case RENDERER_BLEND_ONE: bits = GLS_DSTBLEND_ONE; return true;
	case RENDERER_BLEND_SRC_COLOR: bits = GLS_DSTBLEND_SRC_COLOR; return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_COLOR: bits = GLS_DSTBLEND_ONE_MINUS_SRC_COLOR; return true;
	case RENDERER_BLEND_SRC_ALPHA: bits = GLS_DSTBLEND_SRC_ALPHA; return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_ALPHA: bits = GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA; return true;
	case RENDERER_BLEND_DST_ALPHA: bits = GLS_DSTBLEND_DST_ALPHA; return true;
	case RENDERER_BLEND_ONE_MINUS_DST_ALPHA: bits = GLS_DSTBLEND_ONE_MINUS_DST_ALPHA; return true;
	default: return false;
	}
}

static bool VK_ClassicGui_MapDepthCompare( rendererCompareOp_t operation,
		VkCompareOp &compare ) {
	switch ( operation ) {
	case RENDERER_COMPARE_NEVER: compare = VK_COMPARE_OP_NEVER; return true;
	case RENDERER_COMPARE_LESS: compare = VK_COMPARE_OP_LESS; return true;
	case RENDERER_COMPARE_EQUAL: compare = VK_COMPARE_OP_EQUAL; return true;
	case RENDERER_COMPARE_LESS_OR_EQUAL: compare = VK_COMPARE_OP_LESS_OR_EQUAL; return true;
	case RENDERER_COMPARE_GREATER: compare = VK_COMPARE_OP_GREATER; return true;
	case RENDERER_COMPARE_NOT_EQUAL: compare = VK_COMPARE_OP_NOT_EQUAL; return true;
	case RENDERER_COMPARE_GREATER_OR_EQUAL: compare = VK_COMPARE_OP_GREATER_OR_EQUAL; return true;
	case RENDERER_COMPARE_ALWAYS: compare = VK_COMPARE_OP_ALWAYS; return true;
	default: return false;
	}
}

static bool VK_ClassicGui_MapAlphaTest( const rendererEvaluatedMaterialPass_t &pass,
		float &mode ) {
	if ( !pass.alphaTestEnabled
			|| pass.alphaTestCompareOperation == RENDERER_COMPARE_ALWAYS ) {
		mode = 0.0f;
		return true;
	}
	switch ( pass.alphaTestCompareOperation ) {
	case RENDERER_COMPARE_LESS: mode = -1.0f; return true;
	case RENDERER_COMPARE_EQUAL: mode = 2.0f; return true;
	case RENDERER_COMPARE_GREATER: mode = 1.0f; return true;
	default:
		// gui.frag intentionally exposes only these three exact classic tests.
		// Other neutral compare operations keep whole-view ownership classic.
		return false;
	}
}

static bool VK_ClassicGui_MapCull( rendererCullMode_t cull,
		VkCullModeFlags &mode ) {
	switch ( cull ) {
	case RENDERER_CULL_NONE: mode = VK_CULL_MODE_NONE; return true;
	case RENDERER_CULL_FRONT: mode = VK_CULL_MODE_FRONT_BIT; return true;
	case RENDERER_CULL_BACK: mode = VK_CULL_MODE_BACK_BIT; return true;
	default: return false;
	}
}

static bool VK_ClassicGui_MapState( const rendererEvaluatedMaterialPass_t &pass,
		bool inWorld, vkClassicGuiPassPlan_t &plan ) {
	const bool alphaCoverage = pass.blend.sourceAlpha == RENDERER_BLEND_ONE &&
		pass.blend.destinationAlpha == RENDERER_BLEND_ONE_MINUS_SRC_ALPHA &&
		pass.blend.sourceColor == RENDERER_BLEND_SRC_ALPHA && pass.blend.destinationColor == RENDERER_BLEND_ONE_MINUS_SRC_ALPHA;
	if ( pass.kind != ( inWorld ? RENDERER_MATERIAL_PASS_SURFACE
			: RENDERER_MATERIAL_PASS_GUI )
			|| ( inWorld
				? pass.programFamily != RENDERER_PROGRAM_FIXED
				: ( pass.programFamily != RENDERER_PROGRAM_GUI
					&& pass.programFamily != RENDERER_PROGRAM_FIXED ) )
			|| pass.programKey != 0
			|| pass.texgen != RENDERER_TEXGEN_EXPLICIT
			|| pass.textureSemantic != RENDERER_TEXTURE_DIFFUSE
			|| pass.textureResourceId == 0
			|| ( pass.colorWriteMask
				& ~static_cast<std::uint32_t>( RENDERER_COLOR_WRITE_RGBA ) ) != 0
			|| pass.vertexColor < RENDERER_VERTEX_COLOR_IGNORE
			|| pass.vertexColor > RENDERER_VERTEX_COLOR_INVERSE_MODULATE
			|| pass.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| pass.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| (!alphaCoverage && (pass.blend.sourceAlpha != pass.blend.sourceColor
				|| pass.blend.destinationAlpha != pass.blend.destinationColor))
			|| pass.depth.testEnabled != inWorld
			|| ( pass.depth.compareOperation != RENDERER_COMPARE_LESS_OR_EQUAL
				&& pass.depth.compareOperation != RENDERER_COMPARE_EQUAL
				&& pass.depth.compareOperation != RENDERER_COMPARE_ALWAYS ) ) {
		return false;
	}
	const bool replacementBlend = pass.blend.sourceColor == RENDERER_BLEND_ONE
		&& pass.blend.destinationColor == RENDERER_BLEND_ZERO;
	if ( pass.blend.enabled == replacementBlend ) {
		return false;
	}

	int sourceBits = 0;
	int destinationBits = 0;
	if ( !VK_ClassicGui_MapSourceBlend( pass.blend.sourceColor, sourceBits )
			|| !VK_ClassicGui_MapDestinationBlend(
				pass.blend.destinationColor, destinationBits )
			|| !VK_ClassicGui_MapDepthCompare(
				pass.depth.compareOperation, plan.depthCompare )
			|| !VK_ClassicGui_MapAlphaTest( pass, plan.alphaTestMode )
			|| !VK_ClassicGui_MapCull( pass.cull, plan.cullMode ) ) {
		return false;
	}

	plan.stateBits = sourceBits | destinationBits | (alphaCoverage ? GLS_ALPHA_COVERAGE : 0);
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_RED ) == 0 ) {
		plan.stateBits |= GLS_REDMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_GREEN ) == 0 ) {
		plan.stateBits |= GLS_GREENMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_BLUE ) == 0 ) {
		plan.stateBits |= GLS_BLUEMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_ALPHA ) == 0 ) {
		plan.stateBits |= GLS_ALPHAMASK;
	}

	if ( !std::isfinite( pass.condition ) || !std::isfinite( pass.alphaTest )
			|| !std::isfinite( pass.polygonOffsetFactor )
			|| !std::isfinite( pass.polygonOffsetUnits ) ) {
		return false;
	}
	for ( int i = 0; i < 4; ++i ) {
		if ( !std::isfinite( pass.color[ i ] ) ) {
			return false;
		}
	}
	for ( int i = 0; i < 6; ++i ) {
		if ( !std::isfinite( pass.textureMatrix[ i ] ) ) {
			return false;
		}
	}
	if ( static_cast<double>( pass.textureMatrix[ 2 ] )
			< static_cast<double>( INT_MIN )
			|| static_cast<double>( pass.textureMatrix[ 2 ] )
				> static_cast<double>( INT_MAX )
			|| static_cast<double>( pass.textureMatrix[ 5 ] )
				< static_cast<double>( INT_MIN )
			|| static_cast<double>( pass.textureMatrix[ 5 ] )
				> static_cast<double>( INT_MAX ) ) {
		return false;
	}
	return true;
}

static bool VK_ClassicGui_BuildScissor( const classicGuiDomainView_t &view,
		const classicGuiDomainDraw_t &draw, int framebufferHeight,
		VkRect2D &scissor ) {
	const int viewportWidth = view.viewportX2 - view.viewportX1 + 1;
	const int viewportHeight = view.viewportY2 - view.viewportY1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 || framebufferHeight <= 0 ) {
		return false;
	}

	const bool drawScissorEmpty = draw.scissorX2 < draw.scissorX1
			|| draw.scissorY2 < draw.scissorY1;
	const bool useDrawScissor = r_useScissor.GetBool() && !drawScissorEmpty;
	int requestedX1 = useDrawScissor ? draw.scissorX1 : view.scissorX1;
	int requestedY1 = useDrawScissor ? draw.scissorY1 : view.scissorY1;
	int requestedX2 = useDrawScissor ? draw.scissorX2 : view.scissorX2;
	int requestedY2 = useDrawScissor ? draw.scissorY2 : view.scissorY2;
	const bool requestedEmpty = requestedX2 < requestedX1
			|| requestedY2 < requestedY1;

	int x0 = view.viewportX1;
	int x1 = view.viewportX1 + viewportWidth;
	int y0GL = view.viewportY1;
	int y1GL = view.viewportY1 + viewportHeight;
	if ( !requestedEmpty ) {
		x0 = Max( x0, view.viewportX1 + requestedX1 );
		x1 = Min( x1, view.viewportX1 + requestedX2 + 1 );
		y0GL = Max( y0GL, view.viewportY1 + requestedY1 );
		y1GL = Min( y1GL, view.viewportY1 + requestedY2 + 1 );
	}
	x0 = Min( view.viewportX1 + viewportWidth, Max( 0, x0 ) );
	x1 = Max( x0, x1 );
	y0GL = Min( view.viewportY1 + viewportHeight,
		Max( view.viewportY1, y0GL ) );
	y1GL = Max( y0GL, y1GL );
	const int y0 = Max( 0, VK_Exec_ActiveLowerOrigin() ? y0GL : framebufferHeight - y1GL );
	const int y1 = Max( y0, Min( framebufferHeight,
		VK_Exec_ActiveLowerOrigin() ? y1GL : framebufferHeight - y0GL ) );

	scissor.offset.x = x0;
	scissor.offset.y = y0;
	scissor.extent.width = static_cast<std::uint32_t>( x1 - x0 );
	scissor.extent.height = static_cast<std::uint32_t>( y1 - y0 );
	return true;
}

static bool VK_Exec_PrepareTriGeometryOffsets( int slot,
		const srfTriangles_t *tri, int &vertexOffset, int &indexOffset ) {
	return VK_Exec_UploadTriGeometry( slot, tri,
		vertexOffset, indexOffset );
}

static bool VK_Exec_SharedGeometryCheckpoint( void ) {
	vkSharedGeometryCheckpoint_t &checkpoint = vkSharedGeometryCheckpoint;
	if ( checkpoint.active || !vkExec.frameOpen
			|| vkExec.frameSlot < 0
			|| vkExec.frameSlot >= VK_FRAMES_IN_FLIGHT ) {
		return false;
	}
	const vkRing_t &vertexRing = vkExec.vertexRings[ vkExec.frameSlot ];
	const vkRing_t &indexRing = vkExec.indexRings[ vkExec.frameSlot ];
	if ( vertexRing.cursor < 0 || vertexRing.cursor > vertexRing.capacity
			|| indexRing.cursor < 0 || indexRing.cursor > indexRing.capacity ) {
		return false;
	}

	checkpoint.frameSlot = vkExec.frameSlot;
	checkpoint.vertexCursor = vertexRing.cursor;
	checkpoint.indexCursor = indexRing.cursor;
	checkpoint.boundVertexOffset = vkExec.boundVertexOffset;
	memcpy( checkpoint.vertMemo, vkExec.vertMemo,
		sizeof( checkpoint.vertMemo ) );
	memcpy( checkpoint.idxMemo, vkExec.idxMemo,
		sizeof( checkpoint.idxMemo ) );
	memcpy( checkpoint.gpuSkinningMemo, vkExec.gpuSkinningMemo,
		sizeof( checkpoint.gpuSkinningMemo ) );
	checkpoint.active = true;
	return true;
}

static void VK_Exec_SharedGeometryRestore( void ) {
	vkSharedGeometryCheckpoint_t &checkpoint = vkSharedGeometryCheckpoint;
	if ( !checkpoint.active ) {
		return;
	}
	if ( checkpoint.frameSlot >= 0
			&& checkpoint.frameSlot < VK_FRAMES_IN_FLIGHT ) {
		vkExec.vertexRings[ checkpoint.frameSlot ].cursor =
			checkpoint.vertexCursor;
		vkExec.indexRings[ checkpoint.frameSlot ].cursor =
			checkpoint.indexCursor;
		vkExec.boundVertexOffset = checkpoint.boundVertexOffset;
		memcpy( vkExec.vertMemo, checkpoint.vertMemo,
			sizeof( checkpoint.vertMemo ) );
		memcpy( vkExec.idxMemo, checkpoint.idxMemo,
			sizeof( checkpoint.idxMemo ) );
		memcpy( vkExec.gpuSkinningMemo, checkpoint.gpuSkinningMemo,
			sizeof( checkpoint.gpuSkinningMemo ) );
	}
	checkpoint.active = false;
}

static void VK_Exec_SharedGeometryCommit( void ) {
	// The complete shared view is now ready.  Its retained offsets and memo
	// entries become ordinary frame allocations consumed by the committed draw.
	vkSharedGeometryCheckpoint.active = false;
}

// Preserve the interaction/fog ABI while all shared classic domains use the
// same single-owner geometry transaction internally.
bool VK_Exec_SharedInteractionGeometryCheckpoint( void ) {
	return VK_Exec_SharedGeometryCheckpoint();
}

void VK_Exec_SharedInteractionGeometryRestore( void ) {
	VK_Exec_SharedGeometryRestore();
}

void VK_Exec_SharedInteractionGeometryCommit( void ) {
	VK_Exec_SharedGeometryCommit();
}

// Shared classic domains preflight every geometry upload before they take
// framebuffer ownership.  Keep the ring/memo implementation private while
// exposing the exact retained offsets to the Vulkan interaction consumer.
bool VK_Exec_PrepareTriGeometry( VkCommandBuffer cmd, int slot,
		const srfTriangles_t *tri, int &vertexOffset, int &indexOffset ) {
	(void)cmd;
	return VK_Exec_PrepareTriGeometryOffsets( slot, tri,
		vertexOffset, indexOffset );
}

void VK_Exec_BindPreparedTriGeometry( VkCommandBuffer cmd, int slot,
		int vertexOffset, int indexOffset ) {
	if ( cmd == VK_NULL_HANDLE || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT
			|| vertexOffset < 0 || indexOffset < 0 ) {
		return;
	}
	VkDeviceSize bindOffset;
	const VkBuffer vertexBuffer = VK_Exec_VertexStream( slot, vertexOffset, bindOffset );
	VK_Exec_CmdBindVertexBuffer( cmd, 0, vertexBuffer, bindOffset );
	// a prepared shadow volume's index list may be resident too
	VkDeviceSize indexBindOffset;
	const VkBuffer indexBuffer = VK_Exec_IndexStream( slot, indexOffset, indexBindOffset );
	VK_Exec_CmdBindIndexBuffer( cmd, indexBuffer, indexBindOffset, VK_INDEX_TYPE_UINT32 );
	vkExec.boundVertexOffset = vertexOffset;
}

static void VK_ClassicGui_BindPreparedGeometry( VkCommandBuffer cmd, int slot,
		const vkClassicGuiDrawPlan_t &plan ) {
	VkDeviceSize vertexOffset;
	const VkBuffer vertexBuffer = VK_Exec_VertexStream( slot, plan.vertexOffset, vertexOffset );
	VK_Exec_CmdBindVertexBuffer( cmd, 0, vertexBuffer, vertexOffset );
	VkDeviceSize indexOffset;
	const VkBuffer indexBuffer = VK_Exec_IndexStream( slot, plan.indexOffset, indexOffset );
	VK_Exec_CmdBindIndexBuffer( cmd, indexBuffer, indexOffset, VK_INDEX_TYPE_UINT32 );
}

static void VK_ClassicGui_SetPushTextureMatrix(
		const rendererEvaluatedMaterialPass_t &pass,
		vkGuiPushConstants_t &push ) {
	float offsetS = pass.textureMatrix[ 2 ];
	float offsetT = pass.textureMatrix[ 5 ];
	// Match RB_GetShaderTextureMatrix exactly: only large translations wrap,
	// retaining center-rotation/scale offsets in the ordinary range.
	if ( offsetS < -40.0f || offsetS > 40.0f ) {
		offsetS -= static_cast<int>( offsetS );
	}
	if ( offsetT < -40.0f || offsetT > 40.0f ) {
		offsetT -= static_cast<int>( offsetT );
	}
	push.texMatrixS[ 0 ] = pass.textureMatrix[ 0 ];
	push.texMatrixS[ 1 ] = pass.textureMatrix[ 1 ];
	push.texMatrixS[ 2 ] = 0.0f;
	push.texMatrixS[ 3 ] = offsetS;
	push.texMatrixT[ 0 ] = pass.textureMatrix[ 3 ];
	push.texMatrixT[ 1 ] = pass.textureMatrix[ 4 ];
	push.texMatrixT[ 2 ] = 0.0f;
	push.texMatrixT[ 3 ] = offsetT;
	push.params[ 3 ] =
		pass.textureMatrix[ 0 ] != 1.0f || pass.textureMatrix[ 1 ] != 0.0f
		|| offsetS != 0.0f || pass.textureMatrix[ 3 ] != 0.0f
		|| pass.textureMatrix[ 4 ] != 1.0f || offsetT != 0.0f
			? 1.0f : 0.0f;
}

static bool VK_ClassicGui_DrawOwnedViewForScope( const viewDef_t *viewDef,
		classicGuiDomainScope_t scope ) {
	const bool inWorld = scope == CLASSIC_GUI_DOMAIN_SCOPE_IN_WORLD;
	const classicGuiDomainView_t *view = inWorld
		? R_ClassicGuiDomain_FindInWorldView( viewDef )
		: R_ClassicGuiDomain_FindRootView( viewDef );
	if ( view == NULL ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY, -1 );
	}
	if ( view->scope != scope || !view->ready ) {
		return VK_ClassicGui_Fail( viewDef,
			view->failure != CLASSIC_GUI_DOMAIN_FAILURE_NONE
				? view->failure : CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
	}
	// The same immutable view pointer may legitimately appear in more than one
	// RC_DRAW_VIEW command.  An earlier owned outcome must not suppress that
	// later command's draw.  A recorded fallback remains classic for every
	// occurrence; duplicate ownership reporting after commit is diagnostic.
	if ( view->backendOutcome[ CLASSIC_GUI_DOMAIN_BACKEND_VULKAN ]
			== CLASSIC_GUI_DOMAIN_BACKEND_FALLBACK ) {
		return false;
	}

	if ( view->viewDef != viewDef
			|| ( !inWorld && view->sourceSurfaceCount != viewDef->numDrawSurfs )
			|| ( inWorld && view->sourceSurfaceCount > viewDef->numDrawSurfs )
			|| view->sourceSurfaceCount < 0
			|| view->sourceSurfaceCount > SCENE_PACKET_MAX_DRAWS
			|| view->drawableSurfaceCount < 0
			|| view->drawableSurfaceCount > view->sourceSurfaceCount
			|| view->noopSurfaceCount
				!= view->sourceSurfaceCount - view->drawableSurfaceCount
			|| ( viewDef->numDrawSurfs > 0 && viewDef->drawSurfs == NULL ) ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_GUI_REJECT_DOMAIN_COUNTS );
	}
	if ( ( !inWorld && ( viewDef->viewEntitys != NULL
				|| viewDef->viewLights != NULL || viewDef->renderWorld != NULL ) )
			|| ( inWorld && ( viewDef->viewEntitys == NULL
				|| viewDef->renderWorld == NULL ) )
			|| viewDef->isSubview
			|| viewDef->isMirror || viewDef->isXraySubview || viewDef->isEditor
			|| viewDef->superView != NULL || viewDef->subviewSurface != NULL
			|| viewDef->numClipPlanes != 0
			|| ( !inWorld && viewDef->renderFlags != 0 )
			|| viewDef->numOutlineDrawSurfs != 0
			|| viewDef->renderView.globalMaterial != NULL
			|| r_showOverDraw.GetInteger() != 0
			|| r_singleTriangle.GetBool() ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_GUI_REJECT_VIEW_MUTATION );
	}
	// Root 2D views draw to the swapchain only; in-world GUI also follows its
	// 3D view into the scene target the classic walker uses (REN-01).
	if ( !inWorld && ( backEnd.renderTexture != NULL
			|| backEnd.feedbackRenderTexture != NULL
			|| vkExec.activeRenderTexture != NULL
			|| vkExec.activeColorEntries[ 0 ] != NULL
			|| vkExec.activeDepthEntry != NULL ) ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_GUI_REJECT_OFFSCREEN_TARGET );
	}
	if ( !VK_Exec_SharedInteractionTargetReady() ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_GUI_REJECT_RENDER_SCOPE );
	}

	const int framebufferWidth = VK_Exec_ActiveFramebufferWidth();
	const int framebufferHeight = VK_Exec_ActiveFramebufferHeight();
	const int viewportWidth = view->viewportX2 - view->viewportX1 + 1;
	const int viewportHeight = view->viewportY2 - view->viewportY1 + 1;
	if ( view->viewportX1 != viewDef->viewport.x1
			|| view->viewportY1 != viewDef->viewport.y1
			|| view->viewportX2 != viewDef->viewport.x2
			|| view->viewportY2 != viewDef->viewport.y2
			|| view->scissorX1 != viewDef->scissor.x1
			|| view->scissorY1 != viewDef->scissor.y1
			|| view->scissorX2 != viewDef->scissor.x2
			|| view->scissorY2 != viewDef->scissor.y2
			|| memcmp( view->projectionMatrix, viewDef->projectionMatrix,
				sizeof( view->projectionMatrix ) ) != 0
			|| viewportWidth <= 0 || viewportHeight <= 0
			|| view->viewportX1 < 0 || view->viewportY1 < 0
			|| view->viewportX2 >= framebufferWidth
			|| view->viewportY2 >= framebufferHeight
			|| view->drawCount < 0
			|| view->drawCount > CLASSIC_GUI_DOMAIN_MAX_DRAWS
			|| view->evaluatedPassCount < 0
			|| view->evaluatedPassCount
				> CLASSIC_GUI_DOMAIN_MAX_EVALUATED_PASSES ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_GUI_REJECT_VIEWPORT );
	}
	VkViewport viewport;
	if ( !VK_BuildCanonicalViewport( viewport,
			static_cast<float>( view->viewportX1 ),
			static_cast<float>( view->viewportY1 ),
			static_cast<float>( viewportWidth ),
			static_cast<float>( viewportHeight ),
			static_cast<float>( framebufferHeight ) ) ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_GUI_REJECT_VIEWPORT );
	}
	for ( int matrixIndex = 0; matrixIndex < 16; ++matrixIndex ) {
		if ( !std::isfinite( view->projectionMatrix[ matrixIndex ] ) ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_VIEW_MUTATION );
		}
	}

	int planDrawCount = 0;
	int planPassCount = 0;
	int drawablePasses = 0;
	int activePasses = 0;
	int noopPasses = 0;
	int inactivePasses = 0;
	int activeNoopPasses = 0;
	int sourceNoopSurfaces = 0;
	int previousSourceSurface = -1;
	for ( int drawIndex = 0; drawIndex < view->drawCount; ++drawIndex ) {
		const classicGuiDomainDraw_t *draw =
			R_ClassicGuiDomain_ViewDraw( *view, drawIndex );
		if ( draw == NULL || draw->sourceSurfaceIndex <= previousSourceSurface
				|| draw->sourceSurfaceIndex < 0
				|| draw->sourceSurfaceIndex >= viewDef->numDrawSurfs
				|| viewDef->drawSurfs[ draw->sourceSurfaceIndex ]
					!= draw->legacyDrawSurf
				) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_DRAW_RECORD );
		}
		if ( inWorld && ( draw->legacyDrawSurf == NULL
				|| ( draw->legacyDrawSurf->dsFlags & DSF_IN_WORLD_GUI ) == 0 ) ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_DRAW_RECORD );
		}
		previousSourceSurface = draw->sourceSurfaceIndex;
		if ( draw->sourceSurface != CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_DRAWABLE ) {
			if ( !VK_ClassicGui_SourceNoopValid( *draw ) ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_DRAW_RECORD );
			}
			sourceNoopSurfaces++;
			continue;
		}
		if ( draw->legacyDrawSurf == NULL || !draw->packetBacked
				|| draw->firstIndex != 0 || draw->vertexOffset != 0
				|| draw->evaluatedPassCount < 0
				|| planPassCount > CLASSIC_GUI_DOMAIN_MAX_EVALUATED_PASSES
					- draw->evaluatedPassCount ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_DRAW_RECORD );
		}

		vkClassicGuiDrawPlan_t &drawPlan = vkClassicGuiDrawPlans[ planDrawCount++ ];
		memset( &drawPlan, 0, sizeof( drawPlan ) );
		drawPlan.draw = draw;
		drawPlan.tri = draw->legacyDrawSurf->geo;
		drawPlan.vertexOffset = -1;
		drawPlan.indexOffset = -1;
		drawPlan.firstPass = planPassCount;
		drawPlan.passCount = draw->evaluatedPassCount;
		const srfTriangles_t *tri = drawPlan.tri;
		if ( tri == NULL || tri->ambientCache == NULL
				|| tri->numVerts <= 0 || tri->numIndexes <= 0
				|| tri->numIndexes % 3 != 0
				|| tri->numVerts != draw->vertexCount
				|| tri->numIndexes != draw->indexCount
				|| draw->vertexCount > INT_MAX
					/ static_cast<int>( sizeof( idDrawVert ) )
				|| draw->indexCount > INT_MAX
					/ static_cast<int>( sizeof( glIndex_t ) )
				|| !draw->hasAmbientCache
				|| draw->hasIndexCache != ( tri->indexCache != NULL )
				|| ( tri->indexes == NULL && tri->indexCache == NULL )
				|| draw->legacyDrawSurf->decalColorCache != NULL ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_GEOMETRY );
		}
		const long long scissorWidth = static_cast<long long>( draw->scissorX2 )
			- draw->scissorX1 + 1;
		const long long scissorHeight = static_cast<long long>( draw->scissorY2 )
			- draw->scissorY1 + 1;
		if ( scissorWidth <= 0 || scissorHeight <= 0
				|| scissorWidth > INT_MAX || scissorHeight > INT_MAX ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_GEOMETRY );
		}
		if ( !VK_ClassicGui_BuildScissor( *view, *draw,
				framebufferHeight, drawPlan.scissor ) ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_VIEWPORT );
		}
		float mvpGL[ 16 ];
		myGlMultMatrix( draw->modelViewMatrix, view->projectionMatrix, mvpGL );
		VK_FixupClipSpaceZ( drawPlan.mvp, mvpGL );
		for ( int matrixIndex = 0; matrixIndex < 16; ++matrixIndex ) {
			if ( !std::isfinite( drawPlan.mvp[ matrixIndex ] ) ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_DRAW_RECORD );
			}
		}

		int drawDrawablePasses = 0;
		int drawActivePasses = 0;
		int drawInactivePasses = 0;
		int drawActiveNoopPasses = 0;
		for ( int passIndex = 0; passIndex < draw->evaluatedPassCount;
				++passIndex ) {
			const rendererEvaluatedMaterialPass_t *pass =
				R_ClassicGuiDomain_DrawPass( *draw, passIndex );
			const materialResourceTextureBinding_t *binding =
				R_ClassicGuiDomain_DrawPassTexture( *draw, passIndex );
			if ( pass == NULL || binding == NULL
					|| pass->order != static_cast<std::uint32_t>( passIndex )
					|| pass->sourceStageIndex < 0
					|| pass->sourceStageIndex != binding->stageIndex
					|| pass->textureResourceId != binding->textureResourceId
					|| binding->image == NULL || binding->textureResourceId == 0
					|| pass->active != ( pass->condition != 0.0f ) ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_PASS_RECORD );
			}

			vkClassicGuiPassPlan_t &passPlan =
				vkClassicGuiPassPlans[ planPassCount++ ];
			memset( &passPlan, 0, sizeof( passPlan ) );
			passPlan.pass = pass;
			if ( !VK_ClassicGui_MapState( *pass, inWorld, passPlan ) ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_PASS_STATE );
			}

			switch ( pass->disposition ) {
			case RENDERER_MATERIAL_PASS_DRAW:
				if ( !pass->active ) {
					return VK_ClassicGui_Fail( viewDef,
						CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_GUI_REJECT_PASS_RECORD );
				}
				drawDrawablePasses++;
				drawActivePasses++;
				drawablePasses++;
				activePasses++;
				break;
			case RENDERER_MATERIAL_PASS_INACTIVE_CONDITION:
				if ( pass->active ) {
					return VK_ClassicGui_Fail( viewDef,
						CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_GUI_REJECT_PASS_RECORD );
				}
				drawInactivePasses++;
				inactivePasses++;
				noopPasses++;
				break;
			case RENDERER_MATERIAL_PASS_NOOP_ZERO_ONE_BLEND:
			case RENDERER_MATERIAL_PASS_NOOP_BLACK_ADDITIVE:
			case RENDERER_MATERIAL_PASS_NOOP_TRANSPARENT_ALPHA:
				if ( !pass->active ) {
					return VK_ClassicGui_Fail( viewDef,
						CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_GUI_REJECT_PASS_RECORD );
				}
				drawActiveNoopPasses++;
				drawActivePasses++;
				activeNoopPasses++;
				activePasses++;
				noopPasses++;
				break;
			default:
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_PASS_RECORD );
			}

			// The opaque resource must resolve for every ordered pass, including
			// inactive/no-op entries.  Only framebuffer-affecting passes spend
			// descriptor and pipeline capacity.
			const materialResourceTextureBinding_t *resolved =
				R_MaterialResourceTable_ResolveTextureResource(
					pass->textureResourceId );
			if ( resolved != binding || resolved->image != binding->image
					|| resolved->textureHandle != binding->textureHandle ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_TEXTURE_BINDING );
			}
			idImage *image = const_cast<idImage *>( binding->image );
			const idImageOpts &imageOptions = image->GetOpts();
			if ( !binding->loaded || binding->defaulted || binding->missing
					|| binding->filter < TF_LINEAR
					|| binding->filter > TF_DEFAULT
					|| binding->repeat < TR_REPEAT
					|| binding->repeat > TR_CLAMP_TO_ZERO_ALPHA
					|| !image->IsLoaded() || image->IsDefaulted()
					|| image->GetDeviceHandle() != binding->textureHandle
					|| binding->textureHandle == 0
					|| binding->textureHandle
						>= static_cast<unsigned int>(
							sizeof( vkExec.descriptorCache )
							/ sizeof( vkExec.descriptorCache[ 0 ] ) )
					|| imageOptions.textureType != TT_2D
					|| imageOptions.width <= 0 || imageOptions.height <= 0 ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_TEXTURE_RESIDENCY );
			}
			if ( pass->disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				continue;
			}

			if ( image->GetFilter() != binding->filter
					|| image->GetRepeat() != binding->repeat ) {
				image->SetSamplerState( binding->filter, binding->repeat );
			}
			const vkImageEntry_t *imageEntry =
				VK_Image_GetEntry( binding->textureHandle );
			if ( imageEntry == NULL || imageEntry->isCube
					|| imageEntry->view == VK_NULL_HANDLE
					|| imageEntry->sampler == VK_NULL_HANDLE
					|| imageEntry->layout
						!= VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_TEXTURE_RESIDENCY );
			}
			passPlan.textureFlipY = imageEntry->materialSampleFlipY;
			passPlan.descriptor = VK_GuiExecutor_GetImageDescriptor(
				binding->textureHandle );
			if ( passPlan.descriptor == VK_NULL_HANDLE ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_DESCRIPTOR );
			}
			passPlan.pipeline =
				VK_GuiExecutor_GetPipelineStrict( passPlan.stateBits );
			if ( passPlan.pipeline == VK_NULL_HANDLE ) {
				return VK_ClassicGui_Fail( viewDef,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_GUI_REJECT_PIPELINE );
			}
		}
		if ( drawActivePasses != draw->activePassCount
				|| drawDrawablePasses != draw->drawablePassCount
				|| drawInactivePasses != draw->inactivePassCount
				|| drawActiveNoopPasses != draw->activeNoopPassCount
				|| drawInactivePasses + drawActiveNoopPasses
					!= draw->noopPassCount ) {
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_GUI_REJECT_COVERAGE );
		}
	}

	if ( planDrawCount != view->drawableSurfaceCount
			|| sourceNoopSurfaces != view->noopSurfaceCount
			|| planPassCount != view->evaluatedPassCount
			|| activePasses != view->activePassCount
			|| drawablePasses != view->drawablePassCount
			|| inactivePasses != view->inactivePassCount
			|| activeNoopPasses != view->activeNoopPassCount
			|| noopPasses != view->noopPassCount ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_GUI_REJECT_DOMAIN_COUNTS );
	}

	// Geometry upload is the final preflight phase. Retain every offset without
	// recording bind state, then commit the ring/memo transaction only after the
	// complete view fits. A mid-list failure leaves the classic walker untouched.
	VkCommandBuffer cmd = vkExec.cmd;
	vkDebugLabelScope guiLabel( cmd, "SharedGui", 0.85f, 0.85f, 0.35f, 1.0f );
	const int slot = vkExec.frameSlot;
	if ( !VK_Exec_SharedGeometryCheckpoint() ) {
		return VK_ClassicGui_Fail( viewDef,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_GUI_REJECT_GEOMETRY );
	}
	for ( int drawIndex = 0; drawIndex < planDrawCount; ++drawIndex ) {
		vkClassicGuiDrawPlan_t &drawPlan = vkClassicGuiDrawPlans[ drawIndex ];
		if ( !VK_Exec_PrepareTriGeometryOffsets( slot, drawPlan.tri,
				drawPlan.vertexOffset, drawPlan.indexOffset ) ) {
			VK_Exec_SharedGeometryRestore();
			return VK_ClassicGui_Fail( viewDef,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_GUI_REJECT_GEOMETRY );
		}
	}
	VK_Exec_SharedGeometryCommit();

	// Commit: every command below is infallible command-buffer recording over
	// prevalidated handles and offsets.  Preserve source-surface/pass order.
	VK_Exec_CmdSetViewport( cmd, viewport );
	VK_Exec_CmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		VK_Exec_CmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
	}
	VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	int submittedPasses = 0;
	int submittedNoops = 0;
	for ( int drawIndex = 0; drawIndex < planDrawCount; ++drawIndex ) {
		const vkClassicGuiDrawPlan_t &drawPlan =
			vkClassicGuiDrawPlans[ drawIndex ];
		VK_ClassicGui_BindPreparedGeometry( cmd, slot, drawPlan );
		VK_Exec_SetScissorClampedCached( cmd, drawPlan.scissor );
		for ( int localPass = 0; localPass < drawPlan.passCount; ++localPass ) {
			const vkClassicGuiPassPlan_t &passPlan =
				vkClassicGuiPassPlans[ drawPlan.firstPass + localPass ];
			const rendererEvaluatedMaterialPass_t &pass = *passPlan.pass;
			if ( pass.disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				submittedNoops++;
				continue;
			}

			VK_Exec_CmdSetDepthTestEnable( cmd,
				pass.depth.testEnabled ? VK_TRUE : VK_FALSE );
			VK_Exec_CmdSetDepthWriteEnable( cmd,
				pass.depth.writeEnabled ? VK_TRUE : VK_FALSE );
			VK_Exec_CmdSetDepthCompareOp( cmd, passPlan.depthCompare );
			VK_Exec_CmdSetCullMode( cmd, passPlan.cullMode );
			VK_Exec_CmdSetDepthBiasEnable( cmd,
				pass.polygonOffsetEnabled ? VK_TRUE : VK_FALSE );
			if ( pass.polygonOffsetEnabled ) {
				VK_Exec_CmdSetDepthBias( cmd, pass.polygonOffsetUnits,
					pass.polygonOffsetFactor );
			}

			vkGuiPushConstants_t push;
			memset( &push, 0, sizeof( push ) );
			memcpy( push.mvp, drawPlan.mvp, sizeof( push.mvp ) );
			memcpy( push.stageColor, pass.color, sizeof( push.stageColor ) );
			VK_ClassicGui_SetPushTextureMatrix( pass, push );
			if ( passPlan.textureFlipY ) { VK_Exec_FlipPushTextureY( push ); }
			switch ( pass.vertexColor ) {
			case RENDERER_VERTEX_COLOR_MODULATE: push.params[ 0 ] = 1.0f; break;
			case RENDERER_VERTEX_COLOR_INVERSE_MODULATE: push.params[ 0 ] = 2.0f; break;
			default: push.params[ 0 ] = 0.0f; break;
			}
			VK_Exec_ClampClassicStageColor( push.stageColor, pass.vertexColor != RENDERER_VERTEX_COLOR_IGNORE );
			push.params[ 1 ] = passPlan.alphaTestMode;
			push.params[ 2 ] = pass.alphaTest;

			VK_Exec_CmdBindPipeline( cmd, passPlan.pipeline );
			VK_Exec_CmdBindDescSet0( cmd, vkExec.pipelineLayout, passPlan.descriptor );
			vkCmdPushConstants( cmd, vkExec.pipelineLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, sizeof( push ), &push );
			VK_Device_CountDrawIndexed( (int)( drawPlan.draw->indexCount ), (int)( drawPlan.draw->vertexCount ) );
			vkCmdDrawIndexed( cmd,
				static_cast<std::uint32_t>( drawPlan.draw->indexCount ),
				1, static_cast<std::uint32_t>( drawPlan.draw->firstIndex ),
				drawPlan.draw->vertexOffset, 0 );
			submittedPasses++;
		}
	}
	VK_Exec_CmdSetDepthTestEnable( cmd, inWorld ? VK_TRUE : VK_FALSE );
	VK_Exec_CmdSetDepthWriteEnable( cmd, inWorld ? VK_TRUE : VK_FALSE );
	VK_Exec_CmdSetDepthCompareOp( cmd,
		inWorld ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_ALWAYS );
	VK_Exec_CmdSetCullMode( cmd, inWorld ? VK_CULL_MODE_FRONT_BIT
		: VK_CULL_MODE_NONE );
	VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetStencilTestEnable( cmd, VK_FALSE );

	const bool coverageRecorded = R_ClassicGuiDomain_RecordOwned( viewDef,
		CLASSIC_GUI_DOMAIN_BACKEND_VULKAN,
		submittedPasses, submittedNoops );
	if ( !coverageRecorded ) {
		// The framebuffer work is already committed.  Never compound a
		// bookkeeping fault by replaying the complete classic view over it.
		common->Warning( "Vulkan: shared classic GUI coverage record rejected after committed view" );
	}
	return true;
}

static bool VK_ClassicGui_DrawOwnedView( const viewDef_t *viewDef ) {
	return VK_ClassicGui_DrawOwnedViewForScope( viewDef,
		CLASSIC_GUI_DOMAIN_SCOPE_ROOT_2D );
}

static bool VK_ClassicGui_DrawOwnedInWorldView( const viewDef_t *viewDef ) {
	return VK_ClassicGui_DrawOwnedViewForScope( viewDef,
		CLASSIC_GUI_DOMAIN_SCOPE_IN_WORLD );
}

/*
===============================================================================

	Backend-neutral classic world ambient/material whole-view consumer

	Every descriptor, strict pipeline key, geometry upload, state mapping, and
	coverage count is validated before commit.  The two ordered authored ranges
	then execute at the established pre-fog and post-fog points without reading
	legacy material stages or shader registers.

===============================================================================
*/

enum vkClassicWorldAmbientRejectDetail_t {
	VK_CLASSIC_WORLD_AMBIENT_REJECT_NONE = 0,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEW_MUTATION,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_OFFSCREEN_TARGET,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_RENDER_SCOPE,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEWPORT,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_DOMAIN_COUNTS,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_DRAW_RECORD,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_GEOMETRY,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_RECORD,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_STATE,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_TEXTURE_BINDING,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_TEXTURE_RESIDENCY,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_DESCRIPTOR,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_PIPELINE,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_COVERAGE,
	VK_CLASSIC_WORLD_AMBIENT_REJECT_PHASE
};

typedef struct vkClassicWorldAmbientDrawPlan_s {
	const classicWorldAmbientDomainDraw_t *draw;
	const srfTriangles_t *tri;
	int vertexOffset;
	int indexOffset;
	int firstPass;
	int passCount;
	VkRect2D scissor;
	float mvp[ 16 ];
} vkClassicWorldAmbientDrawPlan_t;

typedef struct vkClassicWorldAmbientPassPlan_s {
	const rendererEvaluatedMaterialPass_t *pass;
	bool textureFlipY;
	VkPipeline pipeline;
	VkDescriptorSet descriptor;
	int stateBits;
	float alphaTestMode;
	VkCompareOp depthCompare;
	VkCullModeFlags cullMode;
} vkClassicWorldAmbientPassPlan_t;

typedef struct vkClassicWorldAmbientSamplerUndo_s {
	idImage *image;
	textureFilter_t filter;
	textureRepeat_t repeat;
} vkClassicWorldAmbientSamplerUndo_t;

typedef struct vkClassicWorldAmbientPreparedView_s {
	const classicWorldAmbientDomainView_t *view;
	const viewDef_t *viewDef;
	VkViewport viewport;
	int drawCount;
	int passCount;
	int drawablePasses;
	int noopPasses;
	int submittedPasses[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ];
	int submittedNoops;
	bool ready;
	bool committed;
	bool completedPhase[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ];
	int samplerUndoCount;
	vkClassicWorldAmbientSamplerUndo_t samplerUndo[
		CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES ];
	vkClassicWorldAmbientDrawPlan_t draws[ CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_DRAWS ];
	vkClassicWorldAmbientPassPlan_t passes[ CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES ];
} vkClassicWorldAmbientPreparedView_t;

static vkClassicWorldAmbientPreparedView_t vkClassicWorldAmbientPreparedView;

static void VK_ClassicWorldAmbient_RestoreSamplerState( void ) {
	vkClassicWorldAmbientPreparedView_t &prepared =
		vkClassicWorldAmbientPreparedView;
	for ( int undoIndex = prepared.samplerUndoCount - 1;
			undoIndex >= 0; --undoIndex ) {
		const vkClassicWorldAmbientSamplerUndo_t &undo =
			prepared.samplerUndo[ undoIndex ];
		if ( undo.image != NULL
				&& ( undo.image->GetFilter() != undo.filter
					|| undo.image->GetRepeat() != undo.repeat ) ) {
			undo.image->SetSamplerState( undo.filter, undo.repeat );
		}
	}
	prepared.samplerUndoCount = 0;
}

static bool VK_ClassicWorldAmbient_SetPreflightSamplerState( idImage *image,
		textureFilter_t filter, textureRepeat_t repeat ) {
	if ( image == NULL ) {
		return false;
	}
	vkClassicWorldAmbientPreparedView_t &prepared =
		vkClassicWorldAmbientPreparedView;
	if ( image->GetFilter() == filter && image->GetRepeat() == repeat ) {
		return true;
	}

	bool alreadyTracked = false;
	for ( int undoIndex = 0; undoIndex < prepared.samplerUndoCount;
			++undoIndex ) {
		if ( prepared.samplerUndo[ undoIndex ].image == image ) {
			alreadyTracked = true;
			break;
		}
	}
	if ( !alreadyTracked ) {
		if ( prepared.samplerUndoCount
				>= CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES ) {
			return false;
		}
		vkClassicWorldAmbientSamplerUndo_t &undo =
			prepared.samplerUndo[ prepared.samplerUndoCount++ ];
		undo.image = image;
		undo.filter = image->GetFilter();
		undo.repeat = image->GetRepeat();
	}

	image->SetSamplerState( filter, repeat );
	return image->GetFilter() == filter && image->GetRepeat() == repeat;
}

static bool VK_ClassicWorldAmbient_Fail( const viewDef_t *viewDef,
		classicWorldAmbientDomainFailure_t failure, int detail ) {
	VK_ClassicWorldAmbient_RestoreSamplerState();
	R_ClassicWorldAmbientDomain_RecordBackendFallback( viewDef,
		CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN, failure, detail );
	return false;
}

static bool VK_ClassicWorldAmbient_SourceNoopValid(
		const classicWorldAmbientDomainDraw_t &draw ) {
	switch ( draw.sourceSurface ) {
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_NULL_SURFACE:
		if ( draw.legacyDrawSurf != NULL ) {
			return false;
		}
		break;
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_MISSING_MATERIAL:
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_NO_AMBIENT:
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_EMPTY_GEOMETRY:
		if ( draw.legacyDrawSurf == NULL ) {
			return false;
		}
		break;
	default:
		return false;
	}
	return !draw.packetBacked && draw.drawPacketIndex == -1
		&& draw.depthDrawPacketIndex == -1 && !draw.depthPrerequisite
		&& draw.firstEvaluatedPass == -1 && draw.evaluatedPassCount == 0
		&& draw.activePassCount == 0 && draw.drawablePassCount == 0
		&& draw.inactivePassCount == 0 && draw.activeNoopPassCount == 0
		&& draw.noopPassCount == 0;
}

static bool VK_ClassicWorldAmbient_MapState(
		const rendererEvaluatedMaterialPass_t &pass,
		vkClassicWorldAmbientPassPlan_t &plan ) {
	if ( pass.kind != RENDERER_MATERIAL_PASS_SURFACE
			|| pass.programFamily != RENDERER_PROGRAM_FIXED
			|| pass.programKey != 0
			|| pass.texgen != RENDERER_TEXGEN_EXPLICIT
			|| pass.textureSemantic != RENDERER_TEXTURE_DIFFUSE
			|| pass.textureResourceId == 0
			|| ( pass.colorWriteMask
				& ~static_cast<std::uint32_t>( RENDERER_COLOR_WRITE_RGBA ) ) != 0
			|| pass.vertexColor < RENDERER_VERTEX_COLOR_IGNORE
			|| pass.vertexColor > RENDERER_VERTEX_COLOR_INVERSE_MODULATE
			|| pass.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| pass.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| pass.blend.sourceAlpha != pass.blend.sourceColor
			|| pass.blend.destinationAlpha != pass.blend.destinationColor
			|| !pass.depth.testEnabled
			|| ( pass.depth.compareOperation != RENDERER_COMPARE_LESS_OR_EQUAL
				&& pass.depth.compareOperation != RENDERER_COMPARE_EQUAL
				&& pass.depth.compareOperation != RENDERER_COMPARE_ALWAYS ) ) {
		return false;
	}
	const bool replacementBlend = pass.blend.sourceColor == RENDERER_BLEND_ONE
		&& pass.blend.destinationColor == RENDERER_BLEND_ZERO;
	if ( pass.blend.enabled == replacementBlend ) {
		return false;
	}
	int sourceBits = 0;
	int destinationBits = 0;
	if ( !VK_ClassicGui_MapSourceBlend( pass.blend.sourceColor, sourceBits )
			|| !VK_ClassicGui_MapDestinationBlend(
				pass.blend.destinationColor, destinationBits )
			|| !VK_ClassicGui_MapDepthCompare(
				pass.depth.compareOperation, plan.depthCompare )
			|| !VK_ClassicGui_MapAlphaTest( pass, plan.alphaTestMode )
			|| !VK_ClassicGui_MapCull( pass.cull, plan.cullMode ) ) {
		return false;
	}
	plan.stateBits = sourceBits | destinationBits;
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_RED ) == 0 ) {
		plan.stateBits |= GLS_REDMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_GREEN ) == 0 ) {
		plan.stateBits |= GLS_GREENMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_BLUE ) == 0 ) {
		plan.stateBits |= GLS_BLUEMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_ALPHA ) == 0 ) {
		plan.stateBits |= GLS_ALPHAMASK;
	}
	if ( !std::isfinite( pass.condition ) || !std::isfinite( pass.alphaTest )
			|| !std::isfinite( pass.polygonOffsetFactor )
			|| !std::isfinite( pass.polygonOffsetUnits ) ) {
		return false;
	}
	for ( int i = 0; i < 4; ++i ) {
		if ( !std::isfinite( pass.color[i] ) ) {
			return false;
		}
	}
	for ( int i = 0; i < 6; ++i ) {
		if ( !std::isfinite( pass.textureMatrix[i] ) ) {
			return false;
		}
	}
	return static_cast<double>( pass.textureMatrix[2] ) >= INT_MIN
		&& static_cast<double>( pass.textureMatrix[2] ) <= INT_MAX
		&& static_cast<double>( pass.textureMatrix[5] ) >= INT_MIN
		&& static_cast<double>( pass.textureMatrix[5] ) <= INT_MAX;
}

static bool VK_ClassicWorldAmbient_BuildScissor(
		const classicWorldAmbientDomainView_t &view,
		const classicWorldAmbientDomainDraw_t &draw, int framebufferHeight,
		VkRect2D &scissor ) {
	const int viewportWidth = view.viewportX2 - view.viewportX1 + 1;
	const int viewportHeight = view.viewportY2 - view.viewportY1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 || framebufferHeight <= 0 ) {
		return false;
	}
	const bool useDrawScissor = r_useScissor.GetBool();
	const int requestedX1 = useDrawScissor ? draw.scissorX1 : view.scissorX1;
	const int requestedY1 = useDrawScissor ? draw.scissorY1 : view.scissorY1;
	const int requestedX2 = useDrawScissor ? draw.scissorX2 : view.scissorX2;
	const int requestedY2 = useDrawScissor ? draw.scissorY2 : view.scissorY2;
	if ( requestedX2 < requestedX1 || requestedY2 < requestedY1 ) {
		return false;
	}
	int x0 = Max( view.viewportX1,
		view.viewportX1 + requestedX1 );
	int x1 = Min( view.viewportX1 + viewportWidth,
		view.viewportX1 + requestedX2 + 1 );
	int y0GL = Max( view.viewportY1,
		view.viewportY1 + requestedY1 );
	int y1GL = Min( view.viewportY1 + viewportHeight,
		view.viewportY1 + requestedY2 + 1 );
	x0 = Max( 0, x0 );
	x1 = Min( VK_Exec_ActiveFramebufferWidth(), x1 );
	y0GL = Max( 0, y0GL );
	y1GL = Min( framebufferHeight, y1GL );
	if ( x1 <= x0 || y1GL <= y0GL ) {
		return false;
	}
	const int y0 = VK_Exec_ActiveLowerOrigin() ? y0GL : framebufferHeight - y1GL;
	const int y1 = VK_Exec_ActiveLowerOrigin() ? y1GL : framebufferHeight - y0GL;
	scissor.offset.x = x0;
	scissor.offset.y = y0;
	scissor.extent.width = static_cast<std::uint32_t>( x1 - x0 );
	scissor.extent.height = static_cast<std::uint32_t>( y1 - y0 );
	return true;
}

static bool VK_ClassicWorldAmbient_Preflight( const viewDef_t *viewDef ) {
	// Reset only the scalar header; draws/passes/samplerUndo arrays are bounded by counts.
	std::memset( &vkClassicWorldAmbientPreparedView, 0,
		offsetof( vkClassicWorldAmbientPreparedView_t, samplerUndo ) );
	vkClassicWorldAmbientPreparedView_t &prepared =
		vkClassicWorldAmbientPreparedView;
	const classicWorldAmbientDomainView_t *view =
		R_ClassicWorldAmbientDomain_FindView( viewDef );
	prepared.view = view;
	prepared.viewDef = viewDef;
	if ( view == NULL ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEW_MUTATION );
	}
	if ( view->backendOutcome[ CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN ]
			== CLASSIC_WORLD_AMBIENT_BACKEND_FALLBACK ) {
		return false;
	}
	if ( !view->ready ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			view->failure != CLASSIC_WORLD_AMBIENT_FAILURE_NONE
				? view->failure : CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
	}
	if ( viewDef == NULL || view->viewDef != viewDef
			|| viewDef->viewEntitys == NULL
			|| view->sourceSurfaceCount != viewDef->numDrawSurfs
			|| view->sourceSurfaceCount < 0
			|| view->sourceSurfaceCount > SCENE_PACKET_MAX_DRAWS
			|| view->drawableSurfaceCount < 0
			|| view->drawableSurfaceCount > view->sourceSurfaceCount
			|| view->noopSurfaceCount
				!= view->sourceSurfaceCount - view->drawableSurfaceCount
			|| view->drawCount < 0
			|| view->drawCount > CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_DRAWS
			|| view->evaluatedPassCount < 0
			|| view->evaluatedPassCount
				> CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES
			|| ( viewDef->numDrawSurfs > 0 && viewDef->drawSurfs == NULL ) ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_DOMAIN_COUNTS );
	}
	const int allowedRenderFlags =
		RF_NO_GUI | RF_PENUMBRA_MAP | RF_PRIMARY_VIEW;
	if ( viewDef->isSubview || viewDef->isMirror || viewDef->isXraySubview
			|| viewDef->isEditor || viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL || viewDef->numClipPlanes != 0
			|| viewDef->renderWorld == NULL
			|| viewDef->renderView.viewID < 0
			|| ( viewDef->renderFlags & ~allowedRenderFlags ) != 0
			|| viewDef->numOutlineDrawSurfs != 0
			|| viewDef->renderView.globalMaterial != NULL
			|| r_showOverDraw.GetInteger() != 0 || r_singleTriangle.GetBool()
			|| r_skipAmbient.GetBool() || r_skipRender.GetBool()
			|| r_skipRenderContext.GetBool()
			|| r_portalsDistanceCull.GetBool()
			|| r_celShading.GetBool() || r_celShadingWorld.GetBool() ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEW_MUTATION );
	}
	// The sealed classic stream retains encoded glow images. A native PBR
	// emitter needs the stage replacement in the ordinary ambient walker,
	// including a view with no direct lights at all.
	if ( r_rendererModernQuality.GetBool() && r_pbrMaterials.GetBool() ) {
		for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
			const idMaterial *material = viewDef->drawSurfs[i]->material;
			if ( material != NULL && material->HasPBR()
					&& ( material->GetPBRInfo().emissive.present || r_pbrIBL.GetBool()
						|| r_pbrDebug.GetInteger() != 0
						|| material->Coverage() == MC_TRANSLUCENT ) ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEW_MUTATION );
			}
		}
	}
	if ( !VK_Exec_SharedInteractionTargetReady() ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_RENDER_SCOPE );
	}

	const int framebufferWidth = VK_Exec_ActiveFramebufferWidth();
	const int framebufferHeight = VK_Exec_ActiveFramebufferHeight();
	const int viewportWidth = view->viewportX2 - view->viewportX1 + 1;
	const int viewportHeight = view->viewportY2 - view->viewportY1 + 1;
	if ( view->viewportX1 != viewDef->viewport.x1
			|| view->viewportY1 != viewDef->viewport.y1
			|| view->viewportX2 != viewDef->viewport.x2
			|| view->viewportY2 != viewDef->viewport.y2
			|| view->scissorX1 != viewDef->scissor.x1
			|| view->scissorY1 != viewDef->scissor.y1
			|| view->scissorX2 != viewDef->scissor.x2
			|| view->scissorY2 != viewDef->scissor.y2
			|| std::memcmp( view->projectionMatrix, viewDef->projectionMatrix,
				sizeof( view->projectionMatrix ) ) != 0
			|| viewportWidth <= 0 || viewportHeight <= 0
			|| view->viewportX1 < 0 || view->viewportY1 < 0
			|| view->viewportX2 >= framebufferWidth
			|| view->viewportY2 >= framebufferHeight
			|| !VK_BuildCanonicalViewport( prepared.viewport,
				static_cast<float>( view->viewportX1 ),
				static_cast<float>( view->viewportY1 ),
				static_cast<float>( viewportWidth ),
				static_cast<float>( viewportHeight ),
				static_cast<float>( framebufferHeight ) ) ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEWPORT );
	}
	for ( int matrixIndex = 0; matrixIndex < 16; ++matrixIndex ) {
		if ( !std::isfinite( view->projectionMatrix[matrixIndex] ) ) {
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEW_MUTATION );
		}
	}

	int previousSourceSurface = -1;
	int sourceNoopSurfaces = 0;
	int drawablePasses = 0;
	int activePasses = 0;
	int inactivePasses = 0;
	int activeNoopPasses = 0;
	int noopPasses = 0;
	int phaseDrawablePasses[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ] = { 0, 0 };
	int phaseNoopPasses[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ] = { 0, 0 };
	for ( int drawIndex = 0; drawIndex < view->drawCount; ++drawIndex ) {
		const classicWorldAmbientDomainDraw_t *draw =
			R_ClassicWorldAmbientDomain_ViewDraw( *view, drawIndex );
		if ( draw == NULL || draw->sourceSurfaceIndex <= previousSourceSurface
				|| draw->sourceSurfaceIndex < 0
				|| draw->sourceSurfaceIndex >= view->sourceSurfaceCount
				|| viewDef->drawSurfs[ draw->sourceSurfaceIndex ]
					!= draw->legacyDrawSurf ) {
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_DRAW_RECORD );
		}
		previousSourceSurface = draw->sourceSurfaceIndex;
		if ( draw->sourceSurface
				!= CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_DRAWABLE ) {
			if ( !VK_ClassicWorldAmbient_SourceNoopValid( *draw ) ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_DRAW_RECORD );
			}
			sourceNoopSurfaces++;
			continue;
		}
		if ( draw->legacyDrawSurf == NULL || !draw->packetBacked
				|| draw->firstIndex != 0 || draw->vertexOffset != 0
				|| draw->phase < CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG
				|| draw->phase >= CLASSIC_WORLD_AMBIENT_PHASE_COUNT
				|| draw->evaluatedPassCount < 0
				|| prepared.passCount
					> CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES
						- draw->evaluatedPassCount ) {
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_DRAW_RECORD );
		}

		vkClassicWorldAmbientDrawPlan_t &drawPlan =
			prepared.draws[ prepared.drawCount++ ];
		std::memset( &drawPlan, 0, sizeof( drawPlan ) );
		drawPlan.draw = draw;
		drawPlan.tri = draw->legacyDrawSurf->geo;
		drawPlan.vertexOffset = -1;
		drawPlan.indexOffset = -1;
		drawPlan.firstPass = prepared.passCount;
		drawPlan.passCount = draw->evaluatedPassCount;
		const srfTriangles_t *tri = drawPlan.tri;
		if ( tri == NULL || tri->ambientCache == NULL
				|| draw->tableGeneration != view->tableGeneration
				|| tri->numVerts <= 0 || tri->numIndexes <= 0
				|| tri->numIndexes % 3 != 0
				|| tri->numVerts != draw->vertexCount
				|| tri->numIndexes != draw->indexCount
				|| !draw->hasAmbientCache
				|| draw->hasIndexCache != ( tri->indexCache != NULL )
				|| ( tri->indexes == NULL && tri->indexCache == NULL )
				|| draw->legacyDrawSurf->decalColorCache != NULL ) {
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_GEOMETRY );
		}
		if ( !VK_ClassicWorldAmbient_BuildScissor(
				*view, *draw, framebufferHeight, drawPlan.scissor ) ) {
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_VIEWPORT );
		}
		float mvpGL[ 16 ];
		myGlMultMatrix( draw->modelViewMatrix, view->projectionMatrix, mvpGL );
		VK_FixupClipSpaceZ( drawPlan.mvp, mvpGL );
		for ( int matrixIndex = 0; matrixIndex < 16; ++matrixIndex ) {
			if ( !std::isfinite( drawPlan.mvp[matrixIndex] ) ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_DRAW_RECORD );
			}
		}

		int drawDrawablePasses = 0;
		int drawActivePasses = 0;
		int drawInactivePasses = 0;
		int drawActiveNoopPasses = 0;
		for ( int passIndex = 0; passIndex < draw->evaluatedPassCount;
				++passIndex ) {
			const rendererEvaluatedMaterialPass_t *pass =
				R_ClassicWorldAmbientDomain_DrawPass( *draw, passIndex );
			const materialResourceTextureBinding_t *binding =
				R_ClassicWorldAmbientDomain_DrawPassTexture( *draw, passIndex );
			if ( pass == NULL || binding == NULL
					|| pass->order != static_cast<std::uint32_t>( passIndex )
					|| pass->sourceStageIndex < 0
					|| pass->sourceStageIndex != binding->stageIndex
					|| pass->textureResourceId != binding->textureResourceId
					|| binding->image == NULL || binding->textureResourceId == 0
					|| pass->active != ( pass->condition != 0.0f ) ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_RECORD );
			}
			vkClassicWorldAmbientPassPlan_t &passPlan =
				prepared.passes[ prepared.passCount++ ];
			std::memset( &passPlan, 0, sizeof( passPlan ) );
			passPlan.pass = pass;
			if ( !VK_ClassicWorldAmbient_MapState( *pass, passPlan ) ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_STATE );
			}
			switch ( pass->disposition ) {
			case RENDERER_MATERIAL_PASS_DRAW:
				if ( !pass->active ) {
					return VK_ClassicWorldAmbient_Fail( viewDef,
						CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_RECORD );
				}
				drawDrawablePasses++;
				drawActivePasses++;
				drawablePasses++;
				activePasses++;
				phaseDrawablePasses[ draw->phase ]++;
				break;
			case RENDERER_MATERIAL_PASS_INACTIVE_CONDITION:
				if ( pass->active ) {
					return VK_ClassicWorldAmbient_Fail( viewDef,
						CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_RECORD );
				}
				drawInactivePasses++;
				inactivePasses++;
				noopPasses++;
				phaseNoopPasses[ draw->phase ]++;
				break;
			case RENDERER_MATERIAL_PASS_NOOP_ZERO_ONE_BLEND:
			case RENDERER_MATERIAL_PASS_NOOP_BLACK_ADDITIVE:
			case RENDERER_MATERIAL_PASS_NOOP_TRANSPARENT_ALPHA:
				if ( !pass->active ) {
					return VK_ClassicWorldAmbient_Fail( viewDef,
						CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_RECORD );
				}
				drawActiveNoopPasses++;
				drawActivePasses++;
				activeNoopPasses++;
				activePasses++;
				noopPasses++;
				phaseNoopPasses[ draw->phase ]++;
				break;
			default:
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_PASS_RECORD );
			}

			const materialResourceTextureBinding_t *resolved =
				R_MaterialResourceTable_ResolveTextureResource(
					pass->textureResourceId );
			if ( resolved != binding || resolved->image != binding->image
					|| resolved->textureHandle != binding->textureHandle ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_TEXTURE_BINDING );
			}
			idImage *image = const_cast<idImage *>( binding->image );
			const idImageOpts &imageOptions = image->GetOpts();
			if ( !binding->loaded || binding->defaulted || binding->missing
					|| binding->filter < TF_LINEAR
					|| binding->filter > TF_DEFAULT
					|| binding->repeat < TR_REPEAT
					|| binding->repeat > TR_CLAMP_TO_ZERO_ALPHA
					|| !image->IsLoaded() || image->IsDefaulted()
					|| image->GetDeviceHandle() != binding->textureHandle
					|| binding->textureHandle == 0
					|| imageOptions.textureType != TT_2D
					|| imageOptions.width <= 0 || imageOptions.height <= 0 ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_TEXTURE_RESIDENCY );
			}
			if ( pass->disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				continue;
			}
			if ( !VK_ClassicWorldAmbient_SetPreflightSamplerState(
					image, binding->filter, binding->repeat ) ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_TEXTURE_RESIDENCY );
			}
			const vkImageEntry_t *imageEntry =
				VK_Image_GetEntry( binding->textureHandle );
			if ( imageEntry == NULL || imageEntry->isCube
					|| imageEntry->view == VK_NULL_HANDLE
					|| imageEntry->sampler == VK_NULL_HANDLE
					|| imageEntry->layout
						!= VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_TEXTURE_RESIDENCY );
			}
			passPlan.textureFlipY = imageEntry->materialSampleFlipY;
			passPlan.descriptor = VK_GuiExecutor_GetImageDescriptor(
				binding->textureHandle );
			if ( passPlan.descriptor == VK_NULL_HANDLE ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_DESCRIPTOR );
			}
			passPlan.pipeline =
				VK_GuiExecutor_GetPipelineStrict( passPlan.stateBits );
			if ( passPlan.pipeline == VK_NULL_HANDLE ) {
				return VK_ClassicWorldAmbient_Fail( viewDef,
					CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_WORLD_AMBIENT_REJECT_PIPELINE );
			}
		}
		if ( drawActivePasses != draw->activePassCount
				|| drawDrawablePasses != draw->drawablePassCount
				|| drawInactivePasses != draw->inactivePassCount
				|| drawActiveNoopPasses != draw->activeNoopPassCount
				|| drawInactivePasses + drawActiveNoopPasses
					!= draw->noopPassCount ) {
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_COVERAGE );
		}
	}

	if ( prepared.drawCount != view->drawableSurfaceCount
			|| sourceNoopSurfaces != view->noopSurfaceCount
			|| prepared.passCount != view->evaluatedPassCount
			|| activePasses != view->activePassCount
			|| drawablePasses != view->drawablePassCount
			|| inactivePasses != view->inactivePassCount
			|| activeNoopPasses != view->activeNoopPassCount
			|| noopPasses != view->noopPassCount
			|| phaseDrawablePasses[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
				!= view->phaseDrawablePassCount[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
			|| phaseDrawablePasses[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ]
				!= view->phaseDrawablePassCount[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ]
			|| phaseNoopPasses[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
				!= view->phaseNoopPassCount[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
			|| phaseNoopPasses[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ]
				!= view->phaseNoopPassCount[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ] ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_DOMAIN_COUNTS );
	}

	// Final preflight stage: retain every exact geometry offset without recording
	// bind state. Commit only once the complete upload set fits; otherwise the
	// ring cursors, memos, bound offset, and sampler state all roll back.
	if ( !VK_Exec_SharedGeometryCheckpoint() ) {
		return VK_ClassicWorldAmbient_Fail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_WORLD_AMBIENT_REJECT_GEOMETRY );
	}
	for ( int drawIndex = 0; drawIndex < prepared.drawCount; ++drawIndex ) {
		vkClassicWorldAmbientDrawPlan_t &drawPlan = prepared.draws[drawIndex];
		if ( !VK_Exec_PrepareTriGeometryOffsets( vkExec.frameSlot, drawPlan.tri,
				drawPlan.vertexOffset, drawPlan.indexOffset ) ) {
			VK_Exec_SharedGeometryRestore();
			return VK_ClassicWorldAmbient_Fail( viewDef,
				CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_WORLD_AMBIENT_REJECT_GEOMETRY );
		}
	}
	VK_Exec_SharedGeometryCommit();
	// The desired per-stage descriptors are now sealed and geometry ownership
	// cannot fall back, so retain the final sampler state exactly as before.
	prepared.samplerUndoCount = 0;
	prepared.drawablePasses = drawablePasses;
	prepared.noopPasses = noopPasses;
	prepared.ready = true;
	return true;
}

static void VK_ClassicWorldAmbient_DrawPhase(
		classicWorldAmbientPhase_t phase ) {
	vkClassicWorldAmbientPreparedView_t &prepared =
		vkClassicWorldAmbientPreparedView;
	if ( !prepared.ready || prepared.view == NULL || prepared.viewDef == NULL
			|| phase < CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG
			|| phase >= CLASSIC_WORLD_AMBIENT_PHASE_COUNT
			|| prepared.completedPhase[phase] ) {
		return;
	}
	prepared.committed = true;
	prepared.completedPhase[phase] = true;
	VkCommandBuffer cmd = vkExec.cmd;
	const int slot = vkExec.frameSlot;
	VK_Exec_CmdSetViewport( cmd, prepared.viewport );
	VK_Exec_CmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		VK_Exec_CmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
	}
	VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	for ( int drawIndex = 0; drawIndex < prepared.drawCount; ++drawIndex ) {
		const vkClassicWorldAmbientDrawPlan_t &drawPlan =
			prepared.draws[drawIndex];
		if ( drawPlan.draw->phase != phase ) {
			continue;
		}
		VkDeviceSize vertexOffset;
		const VkBuffer vertexBuffer = VK_Exec_VertexStream( slot, drawPlan.vertexOffset, vertexOffset );
		VK_Exec_CmdBindVertexBuffer( cmd, 0, vertexBuffer, vertexOffset );
		VkDeviceSize indexOffset;
		const VkBuffer indexBuffer = VK_Exec_IndexStream( slot, drawPlan.indexOffset, indexOffset );
		VK_Exec_CmdBindIndexBuffer( cmd, indexBuffer, indexOffset, VK_INDEX_TYPE_UINT32 );
		VK_Exec_SetScissorClampedCached( cmd, drawPlan.scissor );
		for ( int localPass = 0; localPass < drawPlan.passCount; ++localPass ) {
			const vkClassicWorldAmbientPassPlan_t &passPlan =
				prepared.passes[ drawPlan.firstPass + localPass ];
			const rendererEvaluatedMaterialPass_t &pass = *passPlan.pass;
			if ( pass.disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				prepared.submittedNoops++;
				continue;
			}
			VK_Exec_CmdSetDepthTestEnable( cmd, VK_TRUE );
			VK_Exec_CmdSetDepthWriteEnable( cmd,
				pass.depth.writeEnabled ? VK_TRUE : VK_FALSE );
			VK_Exec_CmdSetDepthCompareOp( cmd, passPlan.depthCompare );
			VK_Exec_CmdSetCullMode( cmd, passPlan.cullMode );
			VK_Exec_CmdSetDepthBiasEnable( cmd,
				pass.polygonOffsetEnabled ? VK_TRUE : VK_FALSE );
			if ( pass.polygonOffsetEnabled ) {
				VK_Exec_CmdSetDepthBias( cmd, pass.polygonOffsetUnits,
					pass.polygonOffsetFactor );
			}
			vkGuiPushConstants_t push;
			std::memset( &push, 0, sizeof( push ) );
			std::memcpy( push.mvp, drawPlan.mvp, sizeof( push.mvp ) );
			std::memcpy( push.stageColor, pass.color,
				sizeof( push.stageColor ) );
			VK_ClassicGui_SetPushTextureMatrix( pass, push );
			if ( passPlan.textureFlipY ) { VK_Exec_FlipPushTextureY( push ); }
			switch ( pass.vertexColor ) {
			case RENDERER_VERTEX_COLOR_MODULATE: push.params[0] = 1.0f; break;
			case RENDERER_VERTEX_COLOR_INVERSE_MODULATE: push.params[0] = 2.0f; break;
			default: push.params[0] = 0.0f; break;
			}
			VK_Exec_ClampClassicStageColor( push.stageColor, pass.vertexColor != RENDERER_VERTEX_COLOR_IGNORE );
			push.params[1] = passPlan.alphaTestMode;
			push.params[2] = pass.alphaTest;
			VK_Exec_CmdBindPipeline( cmd, passPlan.pipeline );
			VK_Exec_CmdBindDescSet0( cmd, vkExec.pipelineLayout, passPlan.descriptor );
			vkCmdPushConstants( cmd, vkExec.pipelineLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
				0, sizeof( push ), &push );
			VK_Device_CountDrawIndexed( (int)( drawPlan.draw->indexCount ), (int)( drawPlan.draw->vertexCount ) );
			vkCmdDrawIndexed( cmd,
				static_cast<std::uint32_t>( drawPlan.draw->indexCount ), 1,
				static_cast<std::uint32_t>( drawPlan.draw->firstIndex ),
				drawPlan.draw->vertexOffset, 0 );
			prepared.submittedPasses[phase]++;
		}
	}
	VK_Exec_CmdSetDepthTestEnable( cmd, VK_TRUE );
	VK_Exec_CmdSetDepthWriteEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
	VK_Exec_CmdSetCullMode( cmd, VK_CULL_MODE_FRONT_BIT );
	VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( phase == CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ) {
		const bool coverageRecorded = R_ClassicWorldAmbientDomain_RecordOwned(
			prepared.viewDef, CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN,
			prepared.submittedPasses[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ],
			prepared.submittedPasses[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ],
			prepared.submittedNoops );
		if ( !coverageRecorded ) {
			common->Warning( "Vulkan: shared world ambient coverage rejected after committed view" );
		}
	}
}

enum vkClassicCinematicPostRejectDetail_t {
	VK_CLASSIC_CINEMATIC_POST_REJECT_NOT_READY = 0,
	VK_CLASSIC_CINEMATIC_POST_REJECT_SKIP_OR_EMPTY,
	VK_CLASSIC_CINEMATIC_POST_REJECT_FEEDBACK,
	VK_CLASSIC_CINEMATIC_POST_REJECT_BEGIN_FRAME,
	VK_CLASSIC_CINEMATIC_POST_REJECT_GPU_SKINNING,
	VK_CLASSIC_CINEMATIC_POST_REJECT_VIEWPORT,
	VK_CLASSIC_CINEMATIC_POST_REJECT_NO_POST_WALK
};

static void VK_RecordCinematicPostFallbackIfPending(
		const viewDef_t *viewDef, classicCinematicPostDomainScope_t scope,
		classicCinematicPostDomainFailure_t failure, int detail ) {
	if ( !r_rendererSharedCinematicPost.GetBool() ) {
		return;
	}
	const classicCinematicPostDomainView_t *view = NULL;
	if ( scope == CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC ) {
		view = R_ClassicCinematicPostDomain_FindRootCinematicView( viewDef );
	} else if ( scope == CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST ) {
		view = R_ClassicCinematicPostDomain_FindAuthoredPostView( viewDef );
	} else {
		return;
	}
	if ( view == NULL
			|| view->backendOutcome[CLASSIC_CINEMATIC_POST_BACKEND_VULKAN]
				!= CLASSIC_CINEMATIC_POST_BACKEND_UNRECORDED
			|| view->backendCompleted[CLASSIC_CINEMATIC_POST_BACKEND_VULKAN] ) {
		return;
	}
	R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef, scope,
		CLASSIC_CINEMATIC_POST_BACKEND_VULKAN, failure, detail );
}

/*
====================
VK_GuiExecutor_Draw2DView

The RB_STD_DrawShaderPasses contract for 2D views, on the swapchain.
====================
*/
void VK_GuiExecutor_Draw2DView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return;
	}
	if ( vkExec.temporalScenePendingComposite ) {
		if ( !VK_GuiExecutor_BeginFrame()
				|| !VK_TemporalPresentation_CompositePendingScene() ) {
			return;
		}
	}
	const bool sharedCinematicRoot = r_rendererSharedCinematicPost.GetBool()
		&& R_ClassicCinematicPostDomain_FindRootCinematicView( viewDef ) != NULL;
	backEnd.currentRenderCopied = false;
	backEnd.currentDepthCopied = false;
	vkExec.currentDepthClean = false;
	if ( viewDef->numDrawSurfs <= 0 ) {
		if ( r_rendererSharedGui.GetBool() ) {
			if ( !VK_GuiExecutor_BeginFrame() || ( !vkExec.mainScopeOpen && !VK_Exec_BeginMainRendering( false ) ) ) {
				R_ClassicGuiDomain_RecordBackendFallback( viewDef,
					CLASSIC_GUI_DOMAIN_BACKEND_VULKAN,
					CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
					VK_CLASSIC_GUI_REJECT_RENDER_SCOPE );
				return;
			}
			backEnd.viewDef = const_cast<viewDef_t *>( viewDef );
			(void)VK_ClassicGui_DrawOwnedView( viewDef );
		}
		return;
	}
	if ( !VK_GuiExecutor_BeginFrame() || ( !vkExec.mainScopeOpen && !VK_Exec_BeginMainRendering( false ) ) ) {
		if ( r_rendererSharedGui.GetBool() ) {
			R_ClassicGuiDomain_RecordBackendFallback( viewDef,
				CLASSIC_GUI_DOMAIN_BACKEND_VULKAN,
				CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
				VK_CLASSIC_GUI_REJECT_RENDER_SCOPE );
		}
		if ( sharedCinematicRoot ) {
			R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
				CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
				CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_NOT_READY,
				VK_CLASSIC_CINEMATIC_POST_REJECT_NOT_READY );
		}
		return;
	}
	VK_TemporalPresentation_ObserveHistoryAndCapture();

	backEnd.viewDef = (viewDef_t *)viewDef;
	VK_Exec_MarkCanonicalWrites();
	if ( r_rendererSharedGui.GetBool() && !sharedCinematicRoot
			&& VK_ClassicGui_DrawOwnedView( viewDef ) ) {
		return;
	}

	// r_showOverDraw swaps the view's surface list and materials before the
	// walk, as RB_DrawView does ahead of RB_STD_DrawView for both 2D and 3D views.
	if ( sharedCinematicRoot
			&& ( r_showOverDraw.GetInteger() != 0 || r_singleTriangle.GetBool() ) ) {
		R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
			CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_CINEMATIC_POST_REJECT_NOT_READY );
	}
	RB_ShowOverdraw();

	VkCommandBuffer cmd = vkExec.cmd;
	vkDebugLabelScope guiLabel( cmd, "HUD / 2D GUI", 0.85f, 0.85f, 0.35f, 1.0f );
	const int slot = vkExec.frameSlot;
	const int fbHeight = VK_Exec_ActiveFramebufferHeight();

	// 2D semantics regardless of what an earlier 3D view left behind
	VK_Exec_CmdSetDepthTestEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetDepthWriteEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetDepthCompareOp( cmd, VK_COMPARE_OP_ALWAYS );
	VK_Exec_CmdSetCullMode( cmd, VK_CULL_MODE_NONE );
	VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetStencilTestEnable( cmd, VK_FALSE );

	// GL bottom-left viewport -> Vulkan negative-height viewport
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;

	VkViewport viewport;
	if ( !VK_BuildCanonicalViewport( viewport, (float)vpX, (float)vpYGL,
			(float)vpW, (float)vpH, (float)fbHeight ) ) {
		VK_RecordCinematicPostFallbackIfPending( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_CINEMATIC_POST_REJECT_VIEWPORT );
		return;
	}
	VK_Exec_CmdSetViewport( cmd, viewport );

	// the front-end ortho projection is the whole-view MVP
	float mvp[ 16 ];
	VK_FixupClipSpaceZ( mvp, viewDef->projectionMatrix );

	vkAmbientStageBindCache_t guiBindCache;
	for ( int surfNum = 0; surfNum < viewDef->numDrawSurfs; surfNum++ ) {
		const drawSurf_t *drawSurf = viewDef->drawSurfs[ surfNum ];
		const idMaterial *shader = drawSurf->material;
		if ( shader == NULL || !shader->HasAmbient() || shader->IsPortalSky() ) {
			continue;
		}
		const srfTriangles_t *tri = drawSurf->geo;
		if ( tri == NULL || tri->numIndexes <= 0 || tri->indexes == NULL ) {
			continue;
		}
		if ( !VK_Exec_BindTriGeometry( cmd, slot, tri ) ) {
			continue;
		}
		VK_Exec_SetSurfScissor( cmd, viewDef, drawSurf, fbHeight );
		VK_Exec_DrawAmbientStages( viewDef, drawSurf, tri, mvp, false, false, &guiBindCache );
	}
	if ( sharedCinematicRoot
			&& r_showOverDraw.GetInteger() == 0 && !r_singleTriangle.GetBool() ) {
		if ( !R_ClassicCinematicPostDomain_ReadyForBackend( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
				CLASSIC_CINEMATIC_POST_BACKEND_VULKAN ) ) {
			R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
				CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
				CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_CINEMATIC_POST_REJECT_NOT_READY );
		} else if ( !R_ClassicCinematicPostDomain_RecordOwned( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
				CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
				viewDef->numDrawSurfs ) ) {
			common->Warning( "Vulkan: shared cinematic root coverage rejected after committed view" );
		}
	}
}

/*
====================
VK_GuiExecutor_Draw3DView

Phase E world consumer: RB_STD_DrawView's depth prepass + the two ambient
shader-pass walks (pre-fog: decals and sort < SS_MEDIUM; post-fog:
SS_MEDIUM..<SS_POST_PROCESS), with the interaction pass (Phase F1) between
the fill and the walks and the fog/blend light pass (Phase G2) between the
walks. Post-process surfaces belong to Phase H.
====================
*/
// Admission covers the complete pre-tone-map view. A later unsupported draw
// cannot be hidden by the presence of an otherwise valid PBR material.
static const char *VK_Exec_HDRSceneRejection( const viewDef_t *view ) {
	if ( view->isSubview || view->superView != NULL || view->subviewSurface != NULL
			|| view->isXraySubview || view->renderView.viewID < 0 || ( view->renderFlags & RF_PORTAL_SKY ) != 0 ) {
		return "subview";
	}
	if ( r_shadowMapDebugOverlay.GetBool() ) { return "shadow-overlay"; }
	const char *effect = VK_SceneEffects_HDRRejection( view );
	if ( effect != NULL ) { return effect; }
	for ( int i = 0; i < view->numDrawSurfs; ++i ) {
		const drawSurf_t *surf = view->drawSurfs[i];
		if ( surf == NULL || surf->material == NULL || surf->shaderRegisters == NULL ) { return "surface"; }
		const idMaterial *material = surf->material;
		if ( material->IsPortalSky() || material->GetSort() == SS_PORTAL_SKY ) { return "portal-sky"; }
		if ( material->GetSort() >= SS_POST_PROCESS ) { continue; }
		if ( material->Coverage() == MC_TRANSLUCENT ) {
			if ( r_skipAmbient.GetBool() || material->GetSort() < SS_MEDIUM
					|| !VK_PBR_TransparentSurfaceReady( view, surf ) ) { return "transparency"; }
			continue;
		}
		if ( material->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) || VK_Exec_MaterialUsesCurrentDepth( material )
				|| surf->decalColorCache != NULL ) { return "feedback-or-decal"; }
		if ( material->HasPBR() && material->GetSort() >= SS_MEDIUM ) { return "post-fog-material"; }
		for ( int stageIndex = 0; stageIndex < material->GetNumStages(); ++stageIndex ) {
			const shaderStage_t *stage = material->GetStage( stageIndex );
			if ( surf->shaderRegisters[stage->conditionRegister] == 0 ) { continue; }
			if ( stage->newStage != NULL ) { return "program-stage"; }
			if ( stage->lighting != SL_AMBIENT || r_skipAmbient.GetBool() ) { continue; }
			const int blend = stage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
			if ( blend == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE ) ) { continue; }
			if ( material->GetSort() >= SS_MEDIUM || stage->texture.texgen != TG_EXPLICIT
					|| stage->texture.dynamic != DI_STATIC || stage->texture.cinematic != NULL
					|| VK_Exec_StageUsesCurrentRender( stage ) || VK_Exec_StageUsesCurrentDepth( stage ) ) {
				return "ambient-stage";
			}
			if ( blend != ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO )
					&& blend != ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) ) { return "ambient-blend"; }
		}
	}
	// A light can carry receiver subsets not present in the ambient list. Every
	// translucent contribution must have a sealed ordered single-target replay.
	if ( !r_skipInteractions.GetBool() && !r_skipTranslucent.GetBool() ) {
		for ( const viewLight_t *light = view->viewLights; light != NULL; light = light->next ) {
			if ( light->lightShader == NULL || light->lightShader->IsFogLight() || light->lightShader->IsBlendLight() ) { continue; }
			for ( const drawSurf_t *surf = light->translucentInteractions; surf != NULL; surf = surf->nextOnLight ) {
				if ( !VK_PBR_TransparentSurfaceReady( view, surf ) ) { return "translucent-receiver"; }
			}
		}
	}
	return NULL;
}

bool VK_Exec_HDRScenePipelinesReady( const viewDef_t *view ) {
	if ( !VK_HDRScene_Accumulating() || VK_Exec_InteractionPipeline() == VK_NULL_HANDLE
			|| VK_Exec_ShadowInteractionPipeline() == VK_NULL_HANDLE
			|| VK_Exec_PointShadowInteractionPipeline() == VK_NULL_HANDLE
			|| VK_Exec_ProbeEnvironmentPipeline( false ) == VK_NULL_HANDLE ) { return false; }
	for ( int i = 0; i < view->numDrawSurfs; ++i ) {
		const drawSurf_t *surf = view->drawSurfs[i];
		const idMaterial *material = surf->material;
		if ( material->Coverage() == MC_TRANSLUCENT || material->GetSort() >= SS_POST_PROCESS ) { continue; }
		const bool previous = vkExec.alphaToCoverageSurface;
		vkExec.alphaToCoverageSurface = VK_Exec_UseAlphaToCoverage( material );
		bool ready = true;
		for ( int stageIndex = 0; stageIndex < material->GetNumStages() && ready; ++stageIndex ) {
			const shaderStage_t *stage = material->GetStage( stageIndex );
			if ( stage->lighting == SL_AMBIENT && surf->shaderRegisters[stage->conditionRegister] != 0 ) {
				ready = VK_GuiExecutor_GetPipeline( stage->drawStateBits ) != VK_NULL_HANDLE;
			}
		}
		vkExec.alphaToCoverageSurface = previous;
		if ( !ready ) { return false; }
	}
	return VK_PBR_RetargetBakedView( view );
}

// One surface of the depth fill (RB_T_FillDepthBuffer): binds its geometry,
// space and alpha-tested stages and draws its depth into the active target.
// Returns whether the surface's geometry was bound (it counts as drawn). The
// main prepass and the early world depth (VK_Exec_DrawWorldDepth) share it.
typedef struct vkDepthFillState_s {
	const struct viewEntity_s *	currentSpace;
	bool						weaponDepthRange;
	float						mvp[ 16 ];
	VkPipeline					boundPipeline;	// same-value re-binds are skipped
	VkDescriptorSet				boundSet;
	VkViewport					viewport;		// maxDepth follows the weapon range
} vkDepthFillState_t;

static bool VK_Exec_FillDepthSurface( VkCommandBuffer cmd, int slot, const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, int fbHeight, vkDepthFillState_t &fill, bool colorWriteOff = false ) {
	vkSurfaceWinding_t winding( cmd, drawSurf );
	const idMaterial *shader = drawSurf->material;
	const srfTriangles_t *tri = drawSurf->geo;
	if ( shader == NULL || tri == NULL || !shader->IsDrawn() ) {
		return false;
	}
	if ( tri->numIndexes <= 0 || tri->indexes == NULL ) {
		return false;
	}
	if ( shader->Coverage() == MC_TRANSLUCENT ) {
		return false;	// translucents neither write nor test here
	}
	if ( tri->ambientCache == NULL ) {
		return false;
	}
	const float *regs = drawSurf->shaderRegisters;
	// RB_T_FillDepthBuffer: alpha-tested stages of a perforated
	// surface also mask per-sample coverage on an MSAA target, so
	// the later EQUAL passes inherit the dithered edge
	vkExec.alphaToCoverageSurface = VK_Exec_UseAlphaToCoverage( shader );
	const bool nativePBRCoverage = VK_PBR_DepthCoverage( drawSurf );

	// if all stages are conditioned off, skip
	int stage;
	const int stageCount = shader->GetNumStages();
	for ( stage = 0; stage < stageCount; stage++ ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( regs == NULL || regs[ pStage->conditionRegister ] != 0 ) {
			break;
		}
	}
	if ( stage == stageCount ) {
		return false;
	}

	if ( !VK_Exec_BindTriGeometry( cmd, slot, tri ) ) {
		return false;
	}
	VK_Exec_SetSurfScissor( cmd, viewDef, drawSurf, fbHeight );

	// space change: rebuild the MVP (depth hacks included) and the
	// weapon depth-range window
	if ( drawSurf->space != fill.currentSpace ) {
		fill.currentSpace = drawSurf->space;
		VK_Exec_StateCacheBeginSpace();
		VK_BuildSurfMVP( viewDef, drawSurf, fill.mvp );
		const bool wantWeaponRange = VK_UsesWeaponDepthRange( drawSurf->space );
		if ( wantWeaponRange != fill.weaponDepthRange ) {
			fill.weaponDepthRange = wantWeaponRange;
			fill.viewport.maxDepth = wantWeaponRange ? 0.5f : 1.0f;
			VK_Exec_CmdSetViewport( cmd, fill.viewport );
		}
	}

	// polygon offset per material (deduplicated across consecutive decals)
	const bool surfacePolygonOffset = shader->TestMaterialFlag( MF_POLYGONOFFSET );
	if ( surfacePolygonOffset ) {
		VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
		VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * shader->GetPolygonOffset(), r_offsetFactor.GetFloat() );
	} else {
		VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	}

	// subviews down-modulate instead of drawing black
	const bool isSubview = shader->GetSort() == SS_SUBVIEW;
	vkGuiPushConstants_t push;
	memcpy( push.mvp, fill.mvp, sizeof( push.mvp ) );
	push.stageColor[ 0 ] = push.stageColor[ 1 ] = push.stageColor[ 2 ] = isSubview ? 1.0f : 0.0f;
	push.stageColor[ 3 ] = 1.0f;
	push.texMatrixS[ 0 ] = 1.0f; push.texMatrixS[ 1 ] = 0.0f; push.texMatrixS[ 2 ] = 0.0f; push.texMatrixS[ 3 ] = 0.0f;
	push.texMatrixT[ 0 ] = 0.0f; push.texMatrixT[ 1 ] = 1.0f; push.texMatrixT[ 2 ] = 0.0f; push.texMatrixT[ 3 ] = 0.0f;
	push.params[ 0 ] = 0.0f;	// SVC_IGNORE
	push.params[ 1 ] = 0.0f;	// alpha test off (per-stage below)
	push.params[ 2 ] = 0.0f;
	push.params[ 3 ] = 0.0f;	// no texmatrix

	const int fillBlendBits = colorWriteOff
			? ( GLS_COLORMASK | GLS_ALPHAMASK )
			: ( isSubview ? ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO ) : 0 );

	bool drawSolid = shader->Coverage() == MC_OPAQUE;

	if ( shader->Coverage() == MC_PERFORATED ) {
		// alpha-tested stages punch holes; if none draws, fall back solid
		bool didDraw = false;
		for ( stage = 0; stage < stageCount; stage++ ) {
			const shaderStage_t *pStage = shader->GetStage( stage );
			if ( !pStage->hasAlphaTest ) {
				continue;
			}
			if ( regs != NULL && regs[ pStage->conditionRegister ] == 0 ) {
				continue;
			}
			if ( !nativePBRCoverage && ( pStage->texture.image == NULL || pStage->texture.texgen != TG_EXPLICIT ) ) {
				continue;
			}
			didDraw = true;
			const float stageAlpha = regs != NULL ? regs[ pStage->color.registers[ 3 ] ] : 1.0f;
			if ( stageAlpha <= 0.0f ) {
				continue;
			}
			// Native PBR owns coverage from its typed albedo. A classic
			// copy with the same name can have different alpha mip rounding
			// or upload/storage rules, so it cannot supply the PBR depth mask.
			idImage *depthImage = nativePBRCoverage
				? shader->GetPBRInfo().albedo.image : pStage->texture.image;
			VkDescriptorSet stageDescriptor = VK_GuiExecutor_GetImageDescriptor( depthImage->GetDeviceHandle() );
			if ( stageDescriptor == VK_NULL_HANDLE ) {
				continue;
			}
			VkPipeline pipeline = VK_GuiExecutor_GetPipeline( fillBlendBits );
			if ( pipeline == VK_NULL_HANDLE ) {
				continue;
			}
			// per-stage polygon offset (RB_PrepareStageTexturing contract)
			const bool stagePolygonOffset = pStage->privatePolygonOffset != 0.0f;
			if ( stagePolygonOffset ) {
				VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
				VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * pStage->privatePolygonOffset, r_offsetFactor.GetFloat() );
			}
			// The classic depth fill always supplies primary alpha through
			// glColor, even when the later ambient stage uses vertex colors.
			push.stageColor[ 3 ] = nativePBRCoverage ? stageAlpha
				: idMath::ClampFloat( 0.0f, 1.0f, stageAlpha );
			push.params[ 1 ] = VK_Exec_AlphaTestModeValue( pStage );
			push.params[ 2 ] = regs != NULL ? regs[ pStage->alphaTestRegister ] : 0.5f;
			if ( nativePBRCoverage && push.params[ 1 ] == 1.0f ) {
				push.params[ 1 ] = vkExec.alphaToCoverageSurface ? 3.0f : 4.0f;
			}
			VK_Exec_SetPushTextureMatrix( pStage, regs, push );
			VK_Exec_CmdBindPipeline( cmd, pipeline );
			fill.boundPipeline = pipeline;
			VK_Exec_CmdBindDescSet0( cmd, vkExec.pipelineLayout, stageDescriptor );
			fill.boundSet = stageDescriptor;
			vkCmdPushConstants( cmd, vkExec.pipelineLayout,
					VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
			VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
			vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
			if ( stagePolygonOffset ) {
				if ( surfacePolygonOffset ) {
					VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
					VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * shader->GetPolygonOffset(), r_offsetFactor.GetFloat() );
				} else {
					VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
				}
			}
			// restore solid-fill push defaults for the next stage
			push.stageColor[ 3 ] = 1.0f;
			push.params[ 1 ] = 0.0f;
			push.params[ 2 ] = 0.0f;
			push.params[ 3 ] = 0.0f;
		}
		if ( !didDraw ) {
			drawSolid = true;
		}
	}

	if ( drawSolid ) {
		VkDescriptorSet whiteDescriptor = VK_GuiExecutor_GetImageDescriptor( globalImages->whiteImage->GetDeviceHandle() );
		VkPipeline pipeline = VK_GuiExecutor_GetPipeline( fillBlendBits );
		if ( whiteDescriptor != VK_NULL_HANDLE && pipeline != VK_NULL_HANDLE ) {
			VK_Exec_CmdBindPipeline( cmd, pipeline );
			fill.boundPipeline = pipeline;
			VK_Exec_CmdBindDescSet0( cmd, vkExec.pipelineLayout, whiteDescriptor );
			fill.boundSet = whiteDescriptor;
			vkCmdPushConstants( cmd, vkExec.pipelineLayout,
					VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
			VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
			vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
		}
	}

	return true;
}

/*
====================
VK_Exec_DrawWorldDepth

Clears the active target's depth over the view's rectangle and draws the
depth of the view's surfaces that `accept` keeps, exactly as its prepass
would (alpha tests, polygon offsets, depth hacks). The caller has made a
target current whose framebuffer matches the view's; the portal-sky mask uses
this to learn the main view's world depth before the backdrop is drawn
(vk_PostProcess.cpp). Returns false when nothing could be recorded.
====================
*/
bool VK_Exec_DrawWorldDepth( const viewDef_t *viewDef, bool ( *accept )( const drawSurf_t *surf ) ) {
	if ( viewDef == NULL || accept == NULL || !VK_Exec_MainRenderingScopeOpen()
			|| vkExec.activeDepthAttachmentView == VK_NULL_HANDLE ) {
		return false;
	}
	VkCommandBuffer cmd = vkExec.cmd;
	const int slot = vkExec.frameSlot;
	const int fbHeight = VK_Exec_ActiveFramebufferHeight();
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	vkDepthFillState_t fill;
	if ( !VK_BuildCanonicalViewport( fill.viewport, (float)vpX, (float)vpYGL, (float)vpW, (float)vpH,
			(float)fbHeight ) ) {
		return false;
	}
	VK_Exec_InvalidateStateCache();
	VK_Exec_CmdSetViewport( cmd, fill.viewport );
	VK_Exec_SetViewScissor( cmd, viewDef, fbHeight );
	VkClearAttachment clearAtt;
	memset( &clearAtt, 0, sizeof( clearAtt ) );
	clearAtt.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	clearAtt.clearValue.depthStencil.depth = 1.0f;
	// The rectangle must lie inside the render area, as the view clear's does
	// (VK_GuiExecutor_Draw3DView): a view can carry a size its target has not.
	const int fbWidth = VK_Exec_ActiveFramebufferWidth();
	const int clearX0 = Max( 0, vpX );
	const int clearY0 = Max( 0, VK_Exec_ActiveLowerOrigin() ? vpYGL : fbHeight - vpYGL - vpH );
	const int clearX1 = Min( fbWidth, vpX + vpW );
	const int clearY1 = Min( fbHeight, VK_Exec_ActiveLowerOrigin() ? vpYGL + vpH : fbHeight - vpYGL );
	if ( clearX1 > clearX0 && clearY1 > clearY0 ) {
		VkClearRect clearRect;
		memset( &clearRect, 0, sizeof( clearRect ) );
		clearRect.rect.offset.x = clearX0;
		clearRect.rect.offset.y = clearY0;
		clearRect.rect.extent.width = (uint32_t)( clearX1 - clearX0 );
		clearRect.rect.extent.height = (uint32_t)( clearY1 - clearY0 );
		clearRect.layerCount = 1;
		vkCmdClearAttachments( cmd, 1, &clearAtt, 1, &clearRect );
	}

	fill.currentSpace = NULL;
	fill.weaponDepthRange = false;
	VK_FixupClipSpaceZ( fill.mvp, viewDef->projectionMatrix );
	fill.boundPipeline = VK_NULL_HANDLE;
	fill.boundSet = VK_NULL_HANDLE;
	VK_Exec_CmdSetDepthTestEnable( cmd, VK_TRUE );
	VK_Exec_CmdSetDepthWriteEnable( cmd, VK_TRUE );
	VK_Exec_CmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
	VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetStencilTestEnable( cmd, VK_FALSE );
	VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
	VK_Exec_CmdSetCullMode( cmd, viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );
	VK_Exec_MarkCanonicalWrites();
	if ( vkExec.activeDepthEntry != NULL ) {
		vkExec.activeDepthEntry->everUploaded = true;
	}
	for ( int i = 0; i < viewDef->numDrawSurfs; i++ ) {
		const drawSurf_t *drawSurf = viewDef->drawSurfs[ i ];
		if ( drawSurf != NULL && accept( drawSurf ) ) {
			(void)VK_Exec_FillDepthSurface( cmd, slot, viewDef, drawSurf, fbHeight, fill, true );
		}
	}
	vkExec.alphaToCoverageSurface = false;
	VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
	return true;
}

void VK_GuiExecutor_Draw3DView( const viewDef_t *viewDef ) {
	VK_HDRScene_ResetView();
	VK_PBR_PrepareBakedView( NULL );
	VK_PBR_PrepareTransparentView( NULL );
	if ( viewDef == NULL ) {
		return;
	}
	const bool sharedRenderDemo = r_rendererSharedSpecialFrame.GetBool()
		&& R_ClassicSpecialFrameDomain_FindRenderDemoView( viewDef ) != NULL;
	const bool sharedRenderDemoReady = sharedRenderDemo
		&& R_ClassicSpecialFrameDomain_ReadyForBackend( viewDef,
			CLASSIC_SPECIAL_FRAME_SCOPE_RENDER_DEMO,
			CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN );
	if ( sharedRenderDemo && !sharedRenderDemoReady ) {
		R_ClassicSpecialFrameDomain_RecordBackendFallback( viewDef,
			CLASSIC_SPECIAL_FRAME_SCOPE_RENDER_DEMO,
			CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN,
			CLASSIC_SPECIAL_FRAME_FAILURE_BACKEND_NOT_READY, 0 );
	}
	backEnd.currentRenderCopied = false;
	backEnd.currentDepthCopied = false;
	vkExec.currentDepthClean = false;
	if ( viewDef->numDrawSurfs <= 0 ) {
		VK_RecordCinematicPostFallbackIfPending( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_CINEMATIC_POST_REJECT_SKIP_OR_EMPTY );
		return;
	}
	if ( !VK_GuiExecutor_BeginFrame() || ( !vkExec.mainScopeOpen && !VK_Exec_BeginMainRendering( false ) ) ) {
		VK_RecordCinematicPostFallbackIfPending( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_CINEMATIC_POST_REJECT_BEGIN_FRAME );
		return;
	}

	backEnd.viewDef = (viewDef_t *)viewDef;

	// r_showOverDraw swaps the view's surface list and materials before the
	// walk, as RB_DrawView does ahead of RB_STD_DrawView
	RB_ShowOverdraw();

	VkCommandBuffer cmd = vkExec.cmd;
	const int slot = vkExec.frameSlot;

	drawSurf_t **drawSurfs = (drawSurf_t **)viewDef->drawSurfs;
	const bool profileMainView = !viewDef->isSubview && viewDef->superView == NULL
		&& ( viewDef->renderFlags & RF_PORTAL_SKY ) == 0;
	vkGpuPhaseScope worldTiming( cmd, VK_GPU_PHASE_WORLD_VIEW, profileMainView );
	vkGpuPhaseScope portalTiming( cmd, VK_GPU_PHASE_PORTAL_VIEW,
		( viewDef->renderFlags & RF_PORTAL_SKY ) != 0 );
	const int numDrawSurfs = viewDef->numDrawSurfs;
	// This is deliberately before any viewport/depth/cull state owned by the
	// caller. Compute ends and resumes dynamic rendering exactly once, then the
	// ordinary 3D walk establishes all graphics state from scratch.
	if ( !VK_GpuSkinning_PrepareView( viewDef ) ) {
		VK_RecordCinematicPostFallbackIfPending( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_CINEMATIC_POST_REJECT_GPU_SKINNING );
		return;
	}
	vkSceneScaleState_t sceneScaleState;
	VK_TemporalPresentation_ClearScaleState( sceneScaleState );
	VK_PostProcess_BeginView( viewDef );
	if ( !VK_TemporalPresentation_BeginView( viewDef, sceneScaleState ) ) {
		VK_TemporalPresentation_RecenterDirectProjection(
			sceneScaleState, viewDef );
		// A view left on the single-sample window still gets the window's
		// multisampling, as on OpenGL; a refusal keeps it native.
		(void)VK_WindowView_Begin( viewDef, sceneScaleState );
	}
	const int fbHeight = VK_Exec_ActiveFramebufferHeight();
	const int fbWidth = VK_Exec_ActiveFramebufferWidth();
	VK_Exec_MarkCanonicalWrites();
	// Seal the complete shared ambient plan before the depth clear or any
	// other framebuffer-affecting command.  A failed preflight leaves the
	// established Vulkan world walker completely untouched.
	const bool sharedWorldAmbientOwned =
		VK_SharedDomainSceneAllowed( sceneScaleState ) && r_rendererSharedWorldAmbient.GetBool()
		&& VK_ClassicWorldAmbient_Preflight( viewDef );
	// GL bottom-left viewport -> Vulkan negative-height viewport
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;

	VkViewport viewport;
	if ( !VK_BuildCanonicalViewport( viewport, (float)vpX, (float)vpYGL,
			(float)vpW, (float)vpH, (float)fbHeight ) ) {
		VK_RecordCinematicPostFallbackIfPending( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_CINEMATIC_POST_REJECT_VIEWPORT );
		VK_TemporalPresentation_EndView( viewDef, sceneScaleState, false );
		return;
	}
	vkCmdSetViewport( cmd, 0, 1, &viewport );

	// every 3D view starts from clean depth/stencil, exactly like
	// RB_BeginDrawingView's glClear (subviews are separate earlier commands).
	// The rect must stay inside the render area (the viewDef can carry a
	// stale, larger size for one frame across an OUT_OF_DATE recreate)
	const int viewClearX0 = vpX > 0 ? vpX : 0;
	int viewClearY0 = VK_Exec_ActiveLowerOrigin() ? vpYGL : fbHeight - vpYGL - vpH;
	if ( viewClearY0 < 0 ) {
		viewClearY0 = 0;
	}
	int viewClearX1 = vpX + vpW;
	if ( viewClearX1 > fbWidth ) {
		viewClearX1 = fbWidth;
	}
	int viewClearY1 = VK_Exec_ActiveLowerOrigin() ? vpYGL + vpH : fbHeight - vpYGL;
	if ( viewClearY1 > fbHeight ) {
		viewClearY1 = fbHeight;
	}
	{
		VkImageAspectFlags clearAspects = 0;
		if ( vkExec.activeDepthAttachmentView != VK_NULL_HANDLE
				&& vkExec.activePipelineTarget.depthFormat != VK_FORMAT_UNDEFINED ) {
			clearAspects |= VK_IMAGE_ASPECT_DEPTH_BIT;
		}
		if ( vkExec.activePipelineTarget.stencilFormat != VK_FORMAT_UNDEFINED ) {
			clearAspects |= VK_IMAGE_ASPECT_STENCIL_BIT;
		}
		if ( viewClearX1 > viewClearX0 && viewClearY1 > viewClearY0 && clearAspects != 0 ) {
			VkClearAttachment clearAtt;
			memset( &clearAtt, 0, sizeof( clearAtt ) );
			clearAtt.aspectMask = clearAspects;
			clearAtt.clearValue.depthStencil.depth = 1.0f;
			clearAtt.clearValue.depthStencil.stencil = 128;
			VkClearRect clearRect;
			memset( &clearRect, 0, sizeof( clearRect ) );
			clearRect.rect.offset.x = viewClearX0;
			clearRect.rect.offset.y = viewClearY0;
			clearRect.rect.extent.width = (uint32_t)( viewClearX1 - viewClearX0 );
			clearRect.rect.extent.height = (uint32_t)( viewClearY1 - viewClearY0 );
			clearRect.layerCount = 1;
			vkCmdClearAttachments( cmd, 1, &clearAtt, 1, &clearRect );
		}
	}
	// A portal-sky backdrop shows only where its main view's world leaves far
	// depth; elsewhere this depth becomes 0 and every depth-tested pass of the
	// backdrop skips the pixel (vk_PostProcess.cpp portal-sky mask). Presentation
	// scaling rescales views in place, so the mask applies only while the
	// backdrop's viewport still equals its main view's (an identity scale).
	if ( ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0 ) {
		VK_RayTracing_MarkPortalSkyDrawn();
		(void)VK_PostProcess_PortalSkyMask( viewDef );
		VK_Exec_InvalidateStateCache();
		VK_Exec_CmdSetViewport( cmd, viewport );
	}

	// per-space state tracking (matrix + weapon depth-range hack)
	const struct viewEntity_s *currentSpace = NULL;
	bool weaponDepthRange = false;
	float mvp[ 16 ];
	VK_FixupClipSpaceZ( mvp, viewDef->projectionMatrix );

	// same-value pipeline/descriptor re-binds are semantic no-ops; the fill
	// uses at most two pipelines and mostly the white-image descriptor, so
	// skip re-recording identical binds (no other bind sites exist in this loop)
	vkDepthFillState_t fill;
	fill.currentSpace = currentSpace;
	fill.weaponDepthRange = weaponDepthRange;
	memcpy( fill.mvp, mvp, sizeof( fill.mvp ) );
	fill.boundPipeline = VK_NULL_HANDLE;
	fill.boundSet = VK_NULL_HANDLE;
	fill.viewport = viewport;

	// ---- pass 1: depth fill (RB_STD_FillDepthBuffer contract) ----
	// SSAO and the cel world ink want depth snapshots of part of the scene
	// (RB_CaptureSSAOWorldDepthImage, RB_CaptureCelWorldDepthImage). Rather
	// than a separate fill and clear, the fill draws those surfaces first
	// and vk_PostProcess.cpp copies depth between the phases.
	// Direct SS_SUBVIEW mirrors already rendered their reflection into the
	// color buffer before this view and rely on sort order (SS_SUBVIEW before
	// SS_OPAQUE) so walls behind the mirror fail depth test instead of
	// overwriting the reflection with black. When a view contains an
	// SS_SUBVIEW surface alongside world-depth captures, record the snapshot
	// phases depth-only (colorWriteOff = true), clear depth back to 1.0, and
	// then run the full sort-ordered depth fill matching OpenGL.
	const int worldDepthCaptures = VK_PostProcess_WorldDepthCaptures( viewDef );
	bool hasDirectSubview = false;
	if ( worldDepthCaptures != 0 ) {
		for ( int surfNum = 0; surfNum < numDrawSurfs; surfNum++ ) {
			const idMaterial *shader = drawSurfs[ surfNum ] != NULL ? drawSurfs[ surfNum ]->material : NULL;
			if ( shader != NULL && shader->GetSort() == SS_SUBVIEW && shader->IsDrawn() ) {
				hasDirectSubview = true;
				break;
			}
		}
	}
	int fillPhaseDrawn[ 4 ] = { 0, 0, 0, 0 };
	vkGpuPhaseScope depthTiming( cmd, VK_GPU_PHASE_WORLD_DEPTH, profileMainView );
	for ( int fillPhase = worldDepthCaptures != 0 ? 0 : 3; fillPhase < 4; fillPhase++ ) {
		const bool snapshotOnlyPhase = hasDirectSubview && fillPhase < 3;
		const bool filterPhase = worldDepthCaptures != 0 && !( hasDirectSubview && fillPhase == 3 );
		fill.weaponDepthRange = false;
		fill.viewport.maxDepth = 1.0f;
		VK_Exec_CmdSetViewport( cmd, fill.viewport );
		VK_Exec_CmdSetDepthTestEnable( cmd, VK_TRUE );
		VK_Exec_CmdSetDepthWriteEnable( cmd, VK_TRUE );
		VK_Exec_CmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
		VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
		// the GL fill runs under RB_BeginDrawingView's front-sided cull
		VK_Exec_CmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );
		VK_Exec_CmdSetCullMode( cmd, viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );

		for ( int surfNum = 0; surfNum < numDrawSurfs; surfNum++ ) {
			const drawSurf_t *drawSurf = drawSurfs[ surfNum ];
			if ( filterPhase
					&& VK_PostProcess_DepthFillPhase( drawSurf, worldDepthCaptures ) != fillPhase ) {
				continue;
			}
			if ( VK_Exec_FillDepthSurface( cmd, slot, viewDef, drawSurf, fbHeight, fill, snapshotOnlyPhase ) ) {
				fillPhaseDrawn[ fillPhase ]++;
			}
		}
		VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
		vkExec.alphaToCoverageSurface = false;
		if ( fillPhase < 3 ) {
			// the copy restarts rendering at the 2D baseline; the next phase
			// re-latches the fill state, the space and the bound objects
			VK_PostProcess_CaptureWorldDepth( viewDef, fillPhase, worldDepthCaptures, fillPhaseDrawn );
			fill.currentSpace = NULL;
			fill.boundPipeline = VK_NULL_HANDLE;
			fill.boundSet = VK_NULL_HANDLE;
			if ( hasDirectSubview && fillPhase == 2
					&& viewClearX1 > viewClearX0 && viewClearY1 > viewClearY0
					&& vkExec.activeDepthAttachmentView != VK_NULL_HANDLE
					&& vkExec.activePipelineTarget.depthFormat != VK_FORMAT_UNDEFINED ) {
				VkClearAttachment depthClear;
				memset( &depthClear, 0, sizeof( depthClear ) );
				depthClear.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
				depthClear.clearValue.depthStencil.depth = 1.0f;
				VkClearRect depthRect;
				memset( &depthRect, 0, sizeof( depthRect ) );
				depthRect.rect.offset.x = viewClearX0;
				depthRect.rect.offset.y = viewClearY0;
				depthRect.rect.extent.width = (uint32_t)( viewClearX1 - viewClearX0 );
				depthRect.rect.extent.height = (uint32_t)( viewClearY1 - viewClearY0 );
				depthRect.layerCount = 1;
				vkCmdClearAttachments( cmd, 1, &depthClear, 1, &depthRect );
			}
		}
	}
	currentSpace = fill.currentSpace;
	weaponDepthRange = fill.weaponDepthRange;
	memcpy( mvp, fill.mvp, sizeof( mvp ) );
	viewport = fill.viewport;

	// Native PBR keeps SSAO off its direct light: the occlusion field its
	// indirect light reads is drawn now, from the complete prepass depth.
	if ( worldDepthCaptures != 0 && VK_PostProcess_PrepareSSAOField( viewDef ) ) {
		currentSpace = NULL;
		vkCmdSetViewport( cmd, 0, 1, &viewport );
	}

	depthTiming.End();

	// ---- hardware ray tracing view preparation (RT-02 .. RT-05) ----
	// Zero-cost when r_rayTracing == 0 (ActiveMode returns 0 immediately).
	const int rtMode = VK_RayTracing_ActiveMode();
	bool rtViewReady = false;
	bool rtPathTracedOwned = false;
	if ( rtMode > 0 && !viewDef->isSubview && !viewDef->isXraySubview
			&& ( viewDef->renderFlags & ( RF_PORTAL_SKY | RF_INDEPENDENT_VIEW ) ) == 0 ) {
		rtViewReady = VK_RayTracing_PrepareView( viewDef );
		// In Mode 2 (Path Traced), RunPathTracedView runs compute passes directly before
		// presenting into the main target, so avoid opening an empty render pass here unless
		// Mode 1 / HDR / fallback needs it.
		const bool skipImmediateResume = rtMode == 2 && rtViewReady
			&& !VK_HDRScene_Requested() && !VK_HDRScene_PreviewRequested( viewDef );
		if ( !skipImmediateResume ) {
			if ( !vkExec.mainScopeOpen ) {
				(void)VK_Exec_BeginMainRendering( false );
			}
			currentSpace = NULL;
			weaponDepthRange = false;
			viewport.maxDepth = 1.0f;
			vkCmdSetViewport( cmd, 0, 1, &viewport );
		}
	}

	// ---- interactions: per-light bump/diffuse/specular (Phase F1) ----
	// RB_STD_DrawView order: depth fill, then RB_ARB2_DrawInteractions,
	// then the ambient walks. The pass tracks its own space/depth-range
	// state and exits at maxDepth 1.0 with depth bias off; restart the
	// walk baseline to match.
	// Seal all Vulkan resources now, after the established depth prerequisite
	// has consumed its transient allocations but before the first interaction
	// framebuffer write. A rejection leaves the complete classic light/shadow
	// walker untouched.
	vkGpuPhaseScope lightTiming( cmd, VK_GPU_PHASE_WORLD_LIGHTS, profileMainView );
	const bool sharedWorldInteractionOwned =
		!rtViewReady
		&& VK_SharedDomainSceneAllowed( sceneScaleState ) && r_rendererSharedWorldInteraction.GetBool()
		&& VK_ClassicInteraction_Preflight( viewDef );
	if ( rtMode == 2 && rtViewReady ) {
		VK_PBR_PrepareTransparentView( viewDef );
		if ( VK_HDRScene_Requested() || VK_HDRScene_PreviewRequested( viewDef ) ) {
			VK_PBR_PrepareBakedView( viewDef );
			(void)VK_HDRScene_BeginView( viewDef, VK_Exec_HDRSceneRejection( viewDef ) );
		}
		{
			vkDebugLabelScope rtLabel( cmd, "RayTracing.PathTraced", 0.90f, 0.35f, 0.55f, 1.0f );
			rtPathTracedOwned = VK_RayTracing_RunPathTracedView( viewDef );
		}
		if ( !rtPathTracedOwned ) {
			// Seamless runtime fallback to classic Vulkan lights if PT pass declined
			if ( !vkExec.mainScopeOpen ) {
				(void)VK_Exec_BeginMainRendering( false );
			}
			VK_Interactions_DrawLights( viewDef );
		} else {
			backEnd.currentRenderCopied = false;
		}
	} else if ( sharedWorldInteractionOwned ) {
		VK_ClassicInteraction_DrawOwnedView( viewDef );
	} else {
		VK_PBR_PrepareTransparentView( viewDef );
		if ( VK_HDRScene_Requested() || VK_HDRScene_PreviewRequested( viewDef ) ) {
			VK_PBR_PrepareBakedView( viewDef );
			(void)VK_HDRScene_BeginView( viewDef, VK_Exec_HDRSceneRejection( viewDef ) );
		}
		VK_Interactions_DrawLights( viewDef );
	}
	lightTiming.End();
	// REN-09 / RT-13: every light's shadow map (or RT TLAS in Mode 1 / Mode 2)
	// is resident; march them into the scattering target before anything else draws over the scene.
	const char *volumetricExternalDecline = NULL;
	if ( sharedWorldInteractionOwned ) {
		volumetricExternalDecline = "shared-interaction-stream";
	}
	{
		vkDebugLabelScope volLabel( cmd, "VolumetricLights", 0.55f, 0.70f, 0.90f, 1.0f );
		VK_PostProcess_DrawVolumetricLights( viewDef, volumetricExternalDecline );
		VK_Exec_InvalidateStateCache();
	}
	// r_shadowMapDebugOverlay draws where RB_ARB2_DrawInteractions draws it:
	// after the last receiver, while the shadow atlas and point cubes still
	// hold this view's contents. One call site covers both walkers and the
	// views where neither drew a light, exactly like the GL overlay's "NO
	// MAP" state. r_skipInteractions suppresses it on both backends.
	if ( !r_skipInteractions.GetBool() ) {
		VK_ShadowMap_DebugOverlayDraw( viewDef );
		VK_Exec_InvalidateStateCache();
	}
	currentSpace = NULL;
	weaponDepthRange = false;
	viewport.maxDepth = 1.0f;
	VK_Exec_CmdSetViewport( cmd, viewport );
	// Opt-in retail distance-cull portal fade quads (draw_common.cpp:18425):
	// drawn right after interactions/light scale and before in-world GUI /
	// pre-fog ambient passes.
	if ( r_portalsDistanceCull.GetBool() && VK_DebugTools_DrawPortalFades( viewDef ) ) {
		backEnd.currentRenderCopied = false;
		currentSpace = NULL;
		VK_Exec_InvalidateStateCache();
	}
	// R_RenderGuiSurf output sorts before the regular world ambient ranges.
	// Commit its sealed subset at that exact boundary; on rejection the normal
	// walker below retains every source drawSurf unchanged.
	if ( VK_SharedDomainSceneAllowed( sceneScaleState ) && r_rendererSharedInWorldGui.GetBool() ) {
		(void)VK_ClassicGui_DrawOwnedInWorldView( viewDef );
	}

	// ---- passes 2-4: ambient walks split at fog, then post-process ----
	int processed = numDrawSurfs;
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		if ( drawSurfs[ i ]->material != NULL && drawSurfs[ i ]->material->GetSort() >= SS_POST_PROCESS ) {
			processed = i;
			break;
		}
	}
	const classicCinematicPostDomainView_t *sharedAuthoredPostView =
		VK_SharedDomainSceneAllowed( sceneScaleState ) && r_rendererSharedCinematicPost.GetBool()
			? R_ClassicCinematicPostDomain_FindAuthoredPostView( viewDef )
			: NULL;
	// A prior member may already have rolled back this complete special-view
	// transaction. Preserve the classic walk for later members without
	// recording the same propagated fallback again.
	const bool sharedAuthoredPostCandidate = sharedAuthoredPostView != NULL
		&& sharedAuthoredPostView->backendOutcome[
			CLASSIC_CINEMATIC_POST_BACKEND_VULKAN]
			== CLASSIC_CINEMATIC_POST_BACKEND_UNRECORDED
		&& !sharedAuthoredPostView->backendCompleted[
			CLASSIC_CINEMATIC_POST_BACKEND_VULKAN];
	const bool sharedAuthoredPostReady = sharedAuthoredPostCandidate
		&& R_ClassicCinematicPostDomain_ReadyForBackend( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
			CLASSIC_CINEMATIC_POST_BACKEND_VULKAN );
	bool sharedAuthoredPostWalkExecuted = false;
	if ( sharedAuthoredPostCandidate && !sharedAuthoredPostReady ) {
		R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
			CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_CINEMATIC_POST_REJECT_NOT_READY );
	}

	for ( int pass = 0; pass < 3; pass++ ) {
		// ---- fog and blend lights between the two walks (Phase G2) ----
		// RB_STD_DrawView order: pre-fog material passes (draw_common.cpp:
		// 9774), RB_STD_FogAllLights (:9806), post-fog passes (:9818) —
		// fog runs regardless of r_skipAmbient. The pass tracks its own
		// space/depth-range state and exits at maxDepth 1.0 with depth
		// bias off; restart the walk baseline like the interaction pass.
		if ( pass == 1 ) {
			vkGpuPhaseScope compositionTiming( cmd, VK_GPU_PHASE_WORLD_COMPOSITION, profileMainView );
			// ---- light grid, player visibility effects, cel shells ----
			// RB_STD_DrawView draws them between the pre-fog material
			// passes and the fog (vk_SceneEffects.cpp). A Path Traced view
			// keeps only the light grid, as baked bounce light its own
			// calibrated bounce cannot replace (RT-07).
			if ( rtPathTracedOwned ? VK_SceneEffects_DrawPathTracedPreFog( viewDef )
					: VK_SceneEffects_DrawPreFog( viewDef, processed ) ) {
				backEnd.currentRenderCopied = false;
				VK_Exec_InvalidateStateCache();
			}
			if ( !VK_HDRScene_EndOpaque( viewDef ) ) {
				// Counted per view in rendererVulkanHDRInfo; warn once here.
				static bool compositionWarned = false;
				if ( !compositionWarned ) {
					compositionWarned = true;
					common->Warning( "Vulkan: HDR scene composition failed; the view is abandoned" );
				}
				VK_TemporalPresentation_EndView( viewDef, sceneScaleState, false );
				return;
			}
			// RT-03 Hybrid RTAO + RTR: composite onto the finished opaque scene
			// right before volumetrics, fog, and translucent particle passes.
			if ( rtMode == 1 && rtViewReady ) {
				vkDebugLabelScope rtHybridLabel( cmd, "RayTracing.Hybrid", 0.90f, 0.35f, 0.55f, 1.0f );
				const bool hybridRan = VK_RayTracing_RunHybridEffects( viewDef );
				// P0-6: RunHybridEffects may suspend main rendering before declining;
				// always guarantee the main scope & viewport state are restored.
				if ( !vkExec.mainScopeOpen ) {
					(void)VK_Exec_BeginMainRendering( false );
				}
				if ( hybridRan ) {
					backEnd.currentRenderCopied = false;
				}
				currentSpace = NULL;
				weaponDepthRange = false;
				viewport.maxDepth = 1.0f;
				vkCmdSetViewport( cmd, 0, 1, &viewport );
			}
			// REN-09: the scattered light and the medium over the opaque
			// scene, before fog, blend lights and translucent surfaces.
			{
				vkDebugLabelScope volCompLabel( cmd, "VolumetricComposite", 0.55f, 0.70f, 0.90f, 1.0f );
				if ( VK_PostProcess_CompositeVolumetrics( viewDef ) ) {
					// Volumetric composite writes colour only (no depth), so any
					// pre-fog depth capture (such as the light grid's) stays valid.
					backEnd.currentRenderCopied = false;
					currentSpace = NULL;
					weaponDepthRange = false;
					viewport.maxDepth = 1.0f;
					VK_Exec_InvalidateStateCache();
					VK_Exec_CmdSetViewport( cmd, viewport );
				}
			}
			compositionTiming.End();
			vkGpuPhaseScope fogTiming( cmd, VK_GPU_PHASE_WORLD_FOG, profileMainView );
			const bool sharedFogBlendOwned =
				VK_SharedDomainSceneAllowed( sceneScaleState ) && r_rendererSharedWorldFogBlend.GetBool()
				&& VK_ClassicFogBlend_Preflight( viewDef );
			if ( sharedFogBlendOwned ) {
				VK_ClassicFogBlend_DrawOwnedView( viewDef );
			} else {
				VK_Fog_DrawAllLights( viewDef );
				VK_Exec_InvalidateStateCache();
			}
			// REN-09: the light scattered inside the fog volumes, over the fog.
			VK_PostProcess_CompositeVolumetricFog( viewDef );
			VK_Exec_InvalidateStateCache();
			// Fog changes the colour after any earlier lazy capture. It
			// writes no depth, so a depth capture made before it (the light
			// grid's) still serves the surfaces drawn after it.
			backEnd.currentRenderCopied = false;
			currentSpace = NULL;
			weaponDepthRange = false;
			viewport.maxDepth = 1.0f;
			VK_Exec_CmdSetViewport( cmd, viewport );
		}
		// ---- SSAO, motion blur, bloom/tone map, cel world ink ----
		if ( pass == 2 ) {
			bool previewComposited = false;
			if ( !VK_HDRScene_FinishPreview( viewDef, &previewComposited ) ) {
				common->Warning( "Vulkan: PBR preview composition failed" );
				VK_TemporalPresentation_EndView( viewDef, sceneScaleState, false );
				return;
			}
			if ( previewComposited ) {
				backEnd.currentRenderCopied = false;
				currentSpace = NULL;
				weaponDepthRange = false;
				viewport.maxDepth = 1.0f;
				vkCmdSetViewport( cmd, 0, 1, &viewport );
			}
		}
		// RB_STD_DrawView runs them after the post-fog passes and before
		// the SS_POST_PROCESS surfaces, whatever r_skipAmbient says. They
		// draw through their own viewports, and the post surfaces must
		// capture the result rather than an earlier _currentRender.
		if ( pass == 2 && VK_PostProcess_DrawSceneEffects( viewDef ) ) {
			backEnd.currentRenderCopied = false;
			currentSpace = NULL;
			weaponDepthRange = false;
			viewport.maxDepth = 1.0f;
			VK_Exec_InvalidateStateCache();
			VK_Exec_CmdSetViewport( cmd, viewport );
		}
		const vkGpuPhase_t ambientPhase = pass == 0 ? VK_GPU_PHASE_WORLD_AMBIENT_PRE
			: pass == 1 ? VK_GPU_PHASE_WORLD_AMBIENT_POST : VK_GPU_PHASE_WORLD_MATERIAL_POST;
		vkGpuPhaseScope ambientTiming( cmd, ambientPhase, profileMainView );
		if ( !r_skipAmbient.GetBool() ) {
			if ( sharedWorldAmbientOwned && !rtPathTracedOwned && pass < 2 ) {
				VK_ClassicWorldAmbient_DrawPhase(
					pass == 0
						? CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG
						: CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG );
				continue;
			}
			if ( pass == 2 ) {
				if ( processed >= numDrawSurfs || r_skipPostProcess.GetBool() ) {
					if ( sharedAuthoredPostCandidate ) {
						R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef,
							CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
							CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
							CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
							VK_CLASSIC_CINEMATIC_POST_REJECT_SKIP_OR_EMPTY );
					}
					break;
				}
				bool feedbackReady = true;
				if ( VK_Exec_AutomaticCaptureAllowed() ) {
					feedbackReady = backEnd.currentRenderCopied
							|| VK_Exec_CaptureCurrentRender( viewDef );
					bool needsCurrentDepth = false;
					for ( int surfNum = processed; surfNum < numDrawSurfs; surfNum++ ) {
						if ( VK_Exec_MaterialUsesCurrentDepth( drawSurfs[ surfNum ]->material ) ) {
							needsCurrentDepth = true;
							break;
						}
					}
					if ( needsCurrentDepth && !backEnd.currentDepthCopied ) {
						feedbackReady = VK_Exec_CaptureCurrentDepth( viewDef ) && feedbackReady;
					}
				} else {
					// Explicit offscreen post chains own their source capture.
					backEnd.currentRenderCopied = true;
				}
				if ( !feedbackReady ) {
					if ( sharedAuthoredPostCandidate ) {
						R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef,
							CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
							CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
							CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
							VK_CLASSIC_CINEMATIC_POST_REJECT_FEEDBACK );
					}
					static bool warnedPostCapture = false;
					if ( !warnedPostCapture ) {
						warnedPostCapture = true;
						common->Warning( "Vulkan: post-process surfaces skipped because feedback capture failed (%s; %d of %d captures refused so far)",
							VK_Feedback_LastReason(), vkFeedback.failures, vkFeedback.attempts );
					}
					break;
				}
				static bool loggedFirstPostProcessPass = false;
				if ( !loggedFirstPostProcessPass ) {
					loggedFirstPostProcessPass = true;
					common->Printf( "Vulkan: first post-process surface pass: %d surfaces (_currentRender %dx%d)\n",
							numDrawSurfs - processed,
							globalImages->currentRenderImage != NULL
								? globalImages->currentRenderImage->GetUploadWidth() : 0,
							globalImages->currentRenderImage != NULL
								? globalImages->currentRenderImage->GetUploadHeight() : 0 );
				}
			}
			const int surfBegin = pass == 2 ? processed : 0;
			const int surfEnd = pass == 2 ? numDrawSurfs : processed;
			vkAmbientStageBindCache_t ambBindCache;
			for ( int surfNum = surfBegin; surfNum < surfEnd; surfNum++ ) {
				const drawSurf_t *drawSurf = drawSurfs[ surfNum ];
				if ( R_ClassicGuiDomain_IsLegacyInWorldDrawOwned( viewDef,
						CLASSIC_GUI_DOMAIN_BACKEND_VULKAN, drawSurf ) ) {
					continue;
				}
				const idMaterial *shader = drawSurf->material;
				if ( shader == NULL || ( !shader->HasAmbient() && !VK_PBR_BakedSurfaceOwned( viewDef, drawSurf ) && !( shader->HasPBR()
						&& r_rendererModernQuality.GetBool() && r_pbrMaterials.GetBool()
						&& VK_PBR_EnvironmentVisit( viewDef, drawSurf ) ) ) || shader->IsPortalSky() ) {
					continue;
				}
				if ( shader->SuppressInSubview() ) {
					continue;
				}

				bool pathTracedBakedOnly = false;
				bool pathTracedDstAlphaOverlay = false;
				if ( pass < 2 ) {
					// pre-fog: decals + sort < SS_MEDIUM; post-fog:
					// SS_MEDIUM..<SS_POST_PROCESS.
					const bool isDecal = drawSurf->decalColorCache != NULL
							|| ( shader->GetSort() >= SS_DECAL && shader->GetSort() < SS_FAR );
					const bool inPass = pass == 0
							? ( isDecal ? !r_skipDecals.GetBool() : shader->GetSort() < SS_MEDIUM )
							: ( !isDecal && shader->GetSort() >= SS_MEDIUM
								&& shader->GetSort() < SS_POST_PROCESS );
					if ( !inPass ) {
						continue;
					}
					// RT-12: In Path Traced mode, glass/water, eligible mirror subviews, and
					// (in raster-primary mode) opaque/alpha-tested lit decals are owned and
					// shaded/reflected/refracted directly by the path tracer — skip their flat
					// raster overlays in pass 0 & pass 1 to prevent double-blending.
					if ( rtPathTracedOwned && VK_RayTracing_SurfaceOwnedByPathTracer( drawSurf ) ) {
						continue;
					}
					// In Path Traced mode, opaque emissive/ambient surfaces were already
					// composited by the path tracer. Retain decals, translucent pre-fog
					// surfaces (e.g. `sort far` light flares / beams, which stay out of
					// the opaque G-buffer), sprite/particle deforms, in-world GUIs,
					// skybox brushes, baked light-grid diffuse (for linear HDR classic
					// receivers), and destination-alpha masked overlays (`maskcolor` +
					// `GL_DST_ALPHA` ember glows / helmet reflections) during pre-fog
					// pass 0 to prevent double-counting (RT-07).
					if ( rtPathTracedOwned && pass == 0
							&& !isDecal
							&& shader->Coverage() != MC_TRANSLUCENT
							&& shader->Deform() != DFRM_SPRITE
							&& shader->Deform() != DFRM_RECTSPRITE
							&& shader->Deform() != DFRM_TUBE
							&& shader->Deform() != DFRM_PARTICLE
							&& shader->Deform() != DFRM_PARTICLE2
							&& shader->Deform() != DFRM_FLARE
							&& ( drawSurf->space == NULL || !drawSurf->space->surfaceGuiSpace )
							&& !VK_RayTracing_MaterialIsSky( shader ) ) {
						const bool wantBaked = !shader->HasPBR()
								&& VK_PBR_BakedSurfaceOwned( viewDef, drawSurf );
						const vkRTFrameSnapshot_t &rtSnap = VK_RT_FrameSnapshot();
						const bool wantDstAlpha = rtSnap.debug == 0 && !rtSnap.primaryRays
								&& VK_Exec_MaterialHasDstAlphaOverlay( shader, drawSurf->shaderRegisters );
						if ( !wantBaked && !wantDstAlpha ) {
							continue;
						}
						pathTracedBakedOnly = wantBaked;
						pathTracedDstAlphaOverlay = wantDstAlpha;
					}
					if ( !pathTracedBakedOnly && shader->TestMaterialFlag( MF_NEED_CURRENT_RENDER )
							&& shader->GetSort() < SS_POST_PROCESS
							&& !backEnd.currentRenderCopied ) {
						if ( VK_Exec_AutomaticCaptureAllowed() ) {
							const bool captured = VK_Exec_CaptureCurrentRender( viewDef );
							ambBindCache.Reset( vkExec.mainScopeGeneration );
							if ( !captured ) {
								continue;
							}
						} else {
							backEnd.currentRenderCopied = true;
						}
					}
				}

				const srfTriangles_t *tri = drawSurf->geo;
				if ( tri == NULL || tri->numIndexes <= 0 || tri->indexes == NULL || tri->ambientCache == NULL ) {
					continue;
				}
				if ( !VK_PBR_BindTransparentGeometry( cmd, viewDef, drawSurf )
						&& !VK_Exec_BindTriGeometry( cmd, slot, tri ) ) {
					continue;
				}
				VK_Exec_SetSurfScissor( cmd, viewDef, drawSurf, fbHeight );
				vkSurfaceWinding_t winding( cmd, drawSurf );

				if ( drawSurf->space != currentSpace ) {
					currentSpace = drawSurf->space;
					VK_Exec_StateCacheBeginSpace();
					const bool wantWeaponRange = VK_UsesWeaponDepthRange( drawSurf->space );
					if ( wantWeaponRange != weaponDepthRange ) {
						weaponDepthRange = wantWeaponRange;
						viewport.maxDepth = wantWeaponRange ? 0.5f : 1.0f;
						VK_Exec_CmdSetViewport( cmd, viewport );
					}
					VK_BuildSurfMVP( viewDef, drawSurf, mvp );
				}

				// material cull with the mirror swap (GL_Cull contract)
				switch ( shader->GetCullType() ) {
					case CT_TWO_SIDED:
						VK_Exec_CmdSetCullMode( cmd, VK_CULL_MODE_NONE );
						break;
					case CT_BACK_SIDED:
						VK_Exec_CmdSetCullMode( cmd, viewDef->isMirror ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT );
						break;
					default:
						VK_Exec_CmdSetCullMode( cmd, viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );
						break;
				}

				if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
					VK_Exec_CmdSetDepthBiasEnable( cmd, VK_TRUE );
					VK_Exec_CmdSetDepthBias( cmd, r_offsetUnits.GetFloat() * shader->GetPolygonOffset(), r_offsetFactor.GetFloat() );
				} else {
					VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
				}

				VK_Exec_CmdSetDepthTestEnable( cmd, VK_TRUE );
				// RB_STD_T_RenderShaderPasses brackets every ambient stage
				// of a perforated surface with alpha-to-coverage
				vkExec.alphaToCoverageSurface = VK_Exec_UseAlphaToCoverage( shader );
				if ( pathTracedBakedOnly ) {
					if ( VK_PBR_DrawEnvironment( cmd, viewDef, drawSurf, tri, mvp ) ) {
						VK_Exec_InvalidateStateCache();
						ambBindCache.Reset( vkExec.mainScopeGeneration );
					}
				}
				if ( pathTracedDstAlphaOverlay ) {
					VK_Exec_DrawAmbientStages( viewDef, drawSurf, tri, mvp, true, true, &ambBindCache );
				} else if ( !pathTracedBakedOnly ) {
					VK_Exec_DrawAmbientStages( viewDef, drawSurf, tri, mvp, true, false, &ambBindCache );
				}
				vkExec.alphaToCoverageSurface = false;
			}
			VK_Exec_CmdSetDepthBiasEnable( cmd, VK_FALSE );
			if ( pass == 2 ) {
				sharedAuthoredPostWalkExecuted = true;
			}
		}
	}
	if ( sharedAuthoredPostCandidate && sharedAuthoredPostReady
			&& sharedAuthoredPostWalkExecuted
			&& !R_ClassicCinematicPostDomain_RecordOwned( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
				CLASSIC_CINEMATIC_POST_BACKEND_VULKAN,
				numDrawSurfs - processed ) ) {
		common->Warning( "Vulkan: shared authored post coverage rejected after committed range" );
	}
	VK_RecordCinematicPostFallbackIfPending( viewDef,
		CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
		CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED,
		VK_CLASSIC_CINEMATIC_POST_REJECT_NO_POST_WALK );

	if ( sharedRenderDemoReady
			&& !R_ClassicSpecialFrameDomain_RecordOwned( viewDef,
				CLASSIC_SPECIAL_FRAME_SCOPE_RENDER_DEMO,
				CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN, numDrawSurfs ) ) {
		common->Warning( "Vulkan: shared render-demo coverage rejected after committed view" );
	}

	// RC_DRAW_SPECIAL_EFFECTS immediately precedes this view in the command
	// stream. Consume its Raven controller state only after the complete scene
	// is available, while the world depth attachment is still intact.
	VK_Exec_DrawRVSpecialEffects( viewDef );
	VK_Exec_InvalidateStateCache();

	// RB_STD_DrawView closes the world with the underwater view and then the
	// debug tools, both over the finished scene (vk_PostProcess.cpp,
	// vk_DebugTools.cpp). Capture levelshotProbe depth right before debug
	// tools run, matching OpenGL's RB_CaptureLevelshotDepth timing.
	{
		vkDebugLabelScope underwaterLabel( cmd, "Underwater", 0.20f, 0.65f, 0.85f, 1.0f );
		VK_PostProcess_DrawUnderwater( viewDef );
	}
	if ( tr_levelshotDepthCapture.linearDepth != NULL && !tr_levelshotDepthCapture.captured ) {
		VK_Exec_CaptureLevelshotDepth( viewDef );
	}
	VK_DebugTools_DrawView( viewDef );
	VK_Exec_InvalidateStateCache();

	// leave 2D-friendly state for a following HUD view. A failed levelshot
	// readback can leave the frame closed, with presentation blocked.
	if ( vkExec.frameOpen ) {
		if ( weaponDepthRange ) {
			viewport.maxDepth = 1.0f;
			vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
		}
		vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
		vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
		vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
		vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
	}

	// one-shot bring-up evidence that the world walk emitted real work
	static bool loggedFirstWorldView = false;
	if ( !loggedFirstWorldView ) {
		loggedFirstWorldView = true;
		common->Printf( "Vulkan: first world view drew %d surfaces (rings: %d KB verts, %d KB indexes)\n",
				numDrawSurfs, vkExec.vertexRings[ slot ].cursor / 1024, vkExec.indexRings[ slot ].cursor / 1024 );
	}
	{
		vkDebugLabelScope temporalLabel( vkExec.frameOpen ? vkExec.cmd : VK_NULL_HANDLE,
			"TemporalPresentation", 0.50f, 0.40f, 0.85f, 1.0f );
		VK_TemporalPresentation_EndView( viewDef, sceneScaleState, true );
	}
}

/*
====================
VK_GuiExecutor_EnsureFrameOpen

Clear-only frames (no 2D view was drawn) still need a presentable image.
====================
*/
bool VK_GuiExecutor_EnsureFrameOpen( void ) {
	if ( !VK_GuiExecutor_BeginFrame() ) {
		return false;
	}
	return VK_TemporalPresentation_CompositePendingScene();
}

bool VK_GuiExecutor_FrameIsOpen( void ) {
	return vkExec.frameOpen;
}

/*
====================
Backend-neutral GPU skinning seam

Vulkan cannot record compute while dynamic models are being built on the
front end. Returning false from PrepareAmbientCache intentionally requests
the established CPU cache as the fail-closed fallback; Draw3D can later
replace its ring upload with compute output while a command buffer is active.
An accepted surface is marked deferred, so that cache holds the current
positions without the normal/tangent derivation the compute pass replaces;
VK_GpuSkinning_PrepareView completes it on the CPU if the dispatch is refused.
====================
*/
void R_BackendGpuSkinning_Init( const renderBackendCaps_t &caps ) {
	(void)caps;
	// Compute and storage buffers are Vulkan core capabilities. Exact device
	// limits and shader/pipeline creation are validated by the lazy executor.
	vkGpuSkinningBackendRequested = true;
}

void R_BackendGpuSkinning_Shutdown( void ) {
	vkGpuSkinningBackendRequested = false;
}

bool R_BackendGpuSkinning_PrepareAmbientCache( srfTriangles_t *tri,
		bool needsLighting ) {
	(void)needsLighting;
	if ( R_RenderThread_OverlapRequested() ) return false;
	if ( !vkExec.initialized ) {
		return false;
	}
	if ( !vkGpuSkinningBackendRequested || !vkExec.gpuSkinningAvailable ) {
		R_GpuSkinning_RecordFallback( GPU_SKINNING_FALLBACK_BACKEND_UNAVAILABLE );
		return false;
	}
	if ( tri != NULL ) {
		tri->gpuSkinningDeferred = true;
		vkGpuSkinningEverDeferred = true;
		vkExec.gpuSkinningDeferredSurfaces++;
	}
	return false;
}

void R_BackendGpuSkinning_PrintGfxInfo( void ) {
	const char *status = vkExec.gpuSkinningAvailable
			? "available"
			: ( vkExec.initialized ? "unavailable" : "pending executor initialization" );
	common->Printf(
			"GPU skinning compute (Vulkan): %s, dispatches=%llu vertices=%llu "
			"fallbacks(validation=%llu ring=%llu memo=%llu) "
			"deferred=%llu cpuRepairs=%llu\n",
			status,
			static_cast<unsigned long long>( vkExec.gpuSkinningDispatches ),
			static_cast<unsigned long long>( vkExec.gpuSkinningVertices ),
			static_cast<unsigned long long>( vkExec.gpuSkinningValidationFallbacks ),
			static_cast<unsigned long long>( vkExec.gpuSkinningRingFallbacks ),
			static_cast<unsigned long long>( vkExec.gpuSkinningMemoFallbacks ),
			static_cast<unsigned long long>( vkExec.gpuSkinningDeferredSurfaces ),
			static_cast<unsigned long long>( vkExec.gpuSkinningDeferredRepairs ) );
}

// Exercise the real attachment/capture path on the active device. The readback
// belongs to this explicit diagnostic only; ordinary frames never wait here.
static bool VK_Exec_CheckCubeCaptures( idImage *colorImage, idImage *depthImage,
		int size, bool sharedDepth ) {
	vkImageEntry_t *color = colorImage != NULL ? VK_Image_GetEntry( colorImage->GetDeviceHandle() ) : NULL;
	vkImageEntry_t *depth = VK_Image_GetEntry( depthImage->GetDeviceHandle() );
	if ( ( colorImage != NULL && ( color == NULL || color->format != VK_FORMAT_R8G8B8A8_UNORM ) )
			|| depth == NULL
			|| depth->format != VK_FORMAT_D32_SFLOAT ) {
		return false;
	}
	const VkDeviceSize planeBytes = (VkDeviceSize)size * size * 4;
	const VkDeviceSize colorBytes = color != NULL ? planeBytes * 6 : 0;
	VkBufferCreateInfo bufferInfo = {};
	bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bufferInfo.size = colorBytes + planeBytes * 6;
	bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo allocationCreate = {};
	allocationCreate.usage = VMA_MEMORY_USAGE_AUTO;
	allocationCreate.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
			| VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = NULL;
	VmaAllocationInfo allocationInfo = {};
	if ( vmaCreateBuffer( vkCtx.allocator, &bufferInfo, &allocationCreate,
			&buffer, &allocation, &allocationInfo ) != VK_SUCCESS ) {
		return false;
	}
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VK_Exec_TransitionImage( depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 6;
	copy.imageExtent.width = (uint32_t)size;
	copy.imageExtent.height = (uint32_t)size;
	copy.imageExtent.depth = 1;
	if ( color != NULL ) {
		vkCmdCopyImageToBuffer( vkExec.cmd, color->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				buffer, 1, &copy );
	}
	copy.bufferOffset = colorBytes;
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	vkCmdCopyImageToBuffer( vkExec.cmd, depth->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			buffer, 1, &copy );
	VK_Exec_TransitionImage( color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VK_Exec_TransitionImage( depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VkBufferMemoryBarrier2 toHost = {};
	toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	toHost.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	toHost.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	toHost.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	toHost.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	toHost.buffer = buffer;
	toHost.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &toHost;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	const int slot = vkExec.frameSlot;
	if ( !VK_Exec_SetRenderTarget( NULL ) || !VK_GuiExecutor_EndFrameAndPresent()
			|| vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ], VK_TRUE, UINT64_MAX ) != VK_SUCCESS ) {
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, buffer, allocation );
		return false;
	}
	bool passed = vmaInvalidateAllocation( vkCtx.allocator, allocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS
			&& allocationInfo.pMappedData != NULL;
	if ( passed ) {
		const byte *pixels = (const byte *)allocationInfo.pMappedData;
		const float *depths = (const float *)( pixels + colorBytes );
		for ( int face = 0; face < 6 && passed; face++ ) {
			const float expectedDepth = (float)( sharedDepth ? 6 : face + 1 ) / 8.0f;
			for ( int pixel = 0; pixel < size * size; pixel++ ) {
				const int index = face * size * size + pixel;
				for ( int component = 0; color != NULL && component < 4; component++ ) {
					const int expected = component == 3 || ( face & ( 1 << component ) ) != 0 ? 255 : 0;
					passed = passed && pixels[ index * 4 + component ] == expected;
				}
				passed = passed && depths[ index ] == expectedDepth;
			}
			if ( !passed ) {
				common->Warning( "Vulkan render-target capture mismatch: size=%d face=%d sharedDepth=%d",
						size, face, (int)sharedDepth );
			}
		}
	}
	vmaDestroyBuffer( vkCtx.allocator, buffer, allocation );
	return passed;
}

static bool VK_Exec_TestDrawDepth( int size, float depth, VkPipeline &pipeline ) {
	if ( pipeline == VK_NULL_HANDLE ) {
		VkVertexInputBindingDescription binding;
		VkVertexInputAttributeDescription attributes[ 2 ];
		VkPipelineVertexInputStateCreateInfo vertexInput;
		VK_Exec_CasterVertexInput( binding, attributes, vertexInput );
		pipeline = VK_Exec_CreatePipeline( vkExec.casterVertModule, vkExec.casterFragModule,
				&vertexInput, 0, vkExec.pipelineLayout, false, false, VK_Exec_CurrentPipelineTarget() );
	}
	const VkDescriptorSet white = VK_GuiExecutor_GetImageDescriptor( globalImages->whiteImage->GetDeviceHandle() );
	if ( pipeline == VK_NULL_HANDLE || white == VK_NULL_HANDLE ) {
		return false;
	}
	idDrawVert vertices[ 3 ];
	memset( vertices, 0, sizeof( vertices ) );
	vertices[ 0 ].xyz.Set( -1.0f, -1.0f, 0.5f );
	vertices[ 1 ].xyz.Set( 3.0f, -1.0f, 0.5f );
	vertices[ 2 ].xyz.Set( -1.0f, 3.0f, 0.5f );
	const int offset = VK_Ring_Alloc( vkExec.vertexRings[ vkExec.frameSlot ], vertices, sizeof( vertices ), 16 );
	if ( offset < 0 ) {
		return false;
	}
	const VkDeviceSize vertexOffset = (VkDeviceSize)offset;
	VkViewport viewport = { 0.0f, 0.0f, (float)size, (float)size, 0.0f, 1.0f };
	VkRect2D scissor = { { 0, 0 }, { (uint32_t)size, (uint32_t)size } };
	vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
	vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
	vkCmdSetDepthTestEnable( vkExec.cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( vkExec.cmd, VK_TRUE );
	vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	VK_Exec_CmdBindVertexBuffer( vkExec.cmd, 0, vkExec.vertexRings[ vkExec.frameSlot ].buffer, vertexOffset );
	vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.pipelineLayout, 0, 1, &white, 0, NULL );
	float push[ 32 ] = {};
	push[ 0 ] = push[ 5 ] = push[ 10 ] = push[ 15 ] = 1.0f;
	push[ 19 ] = depth;
	vkCmdPushConstants( vkExec.cmd, vkExec.pipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), push );
	vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
	return true;
}

static bool VK_Exec_TestCubeTargets( bool sharedDepth, bool depthOnly, int samples = 0 ) {
	idImageOpts colorOptions;
	colorOptions.textureType = TT_CUBIC;
	colorOptions.format = FMT_RGBA8;
	colorOptions.width = colorOptions.height = 8;
	colorOptions.numLevels = 1;
	idImageOpts depthOptions = colorOptions;
	depthOptions.format = FMT_DEPTH;
	idImage *color = globalImages->ScratchImage( "_vkTestCubeColor", &colorOptions, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	idImage *colorCapture = globalImages->ScratchImage( "_vkTestCubeColorCapture", &colorOptions, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	idImage *depthCapture = globalImages->ScratchImage( "_vkTestCubeDepthCapture", &depthOptions, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	depthOptions.textureType = sharedDepth ? TT_2D : TT_CUBIC;
	idImage *resolvedDepth = globalImages->ScratchImage( sharedDepth ? "_vkTestResolvedDepth2D" : "_vkTestResolvedDepthCube",
			&depthOptions, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	depthOptions.numMSAASamples = samples;
	idImage *depth = globalImages->ScratchImage( sharedDepth ? "_vkTestSharedDepth" : "_vkTestCubeDepth",
			&depthOptions, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	if ( color == NULL || depth == NULL || colorCapture == NULL || depthCapture == NULL || resolvedDepth == NULL ) {
		return false;
	}
	if ( samples > 1 ) {
		common->Printf( "Vulkan render-target self-test: depth MSAA requested=%d effective=%d\n",
				samples, depth->GetOpts().numMSAASamples );
	}
	idRenderTexture target( depthOnly ? NULL : color, depth );
	idRenderTexture resolvedTarget( NULL, resolvedDepth );
	VkPipeline depthPipeline = VK_NULL_HANDLE;
	bool passed = true;
	for ( int size = 8; size <= 16 && passed; size *= 2 ) {
		passed = target.Resize( size, size );
		// Clear every face first, then capture in reverse order. Clearing and
		// immediately copying each face would conceal a face-zero alias bug.
		for ( int face = 0; face < 6 && passed; face++ ) {
			passed = target.MakeCurrent( face );
			if ( passed ) {
				const float value[ 4 ] = { (float)( face & 1 ), (float)( ( face >> 1 ) & 1 ),
						(float)( ( face >> 2 ) & 1 ), 1.0f };
				const float expectedDepth = (float)( face + 1 ) / 8.0f;
				VK_Exec_ClearRenderTarget( true, true, depthOnly ? 1.0f : expectedDepth, value );
				if ( depthOnly ) {
					passed = VK_Exec_TestDrawDepth( size, expectedDepth, depthPipeline );
				}
			}
		}
		const int previousFace = vkExec.activeCubeFace;
		passed = passed && !target.MakeCurrent( -1 ) && !target.MakeCurrent( 6 )
				&& vkExec.activeRenderTexture == &target && vkExec.activeCubeFace == previousFace;
		if ( passed && depthOnly ) {
			passed = resolvedTarget.Resize( size, size )
					&& !VK_Exec_ResolveRenderTargets( &target, &resolvedTarget, false )
					&& VK_Exec_ResolveRenderTargets( &target, &resolvedTarget, true );
		}
		for ( int face = 5; face >= 0 && passed; face-- ) {
			passed = ( depthOnly ? resolvedTarget : target ).MakeCurrent( face );
			if ( passed ) {
				const bool colorCopied = VK_Exec_CopyRender( colorCapture, 0, 0, size, size, face, false );
				passed = colorCopied == !depthOnly
						&& VK_Exec_CopyRender( depthCapture, 0, 0, size, size, face, true );
			}
		}
		passed = passed && VK_Exec_CheckCubeCaptures( depthOnly ? NULL : colorCapture, depthCapture, size, sharedDepth );
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	if ( depthPipeline != VK_NULL_HANDLE ) {
		// Successful readback already waited for this diagnostic's frame; an
		// early failure can still leave a submitted draw using the pipeline.
		if ( !passed ) {
			vkDeviceWaitIdle( vkCtx.device );
		}
		vkDestroyPipeline( vkCtx.device, depthPipeline, NULL );
	}
	color->PurgeImage();
	depth->PurgeImage();
	colorCapture->PurgeImage();
	depthCapture->PurgeImage();
	resolvedDepth->PurgeImage();
	return passed;
}

static bool VK_Exec_TestTargetRetirement( void ) {
	idImageOpts options;
	options.textureType = TT_CUBIC;
	options.format = FMT_RGBA8;
	options.width = options.height = 8;
	options.numLevels = 1;
	idImage *color = globalImages->ScratchImage( "_vkTestRetireColor", &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	idImage *colorCapture = globalImages->ScratchImage( "_vkTestRetireColorCapture", &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	options.format = FMT_DEPTH;
	idImage *depth = globalImages->ScratchImage( "_vkTestRetireDepth", &options, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	idImage *depthCapture = globalImages->ScratchImage( "_vkTestRetireDepthCapture", &options, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	if ( color == NULL || colorCapture == NULL || depth == NULL || depthCapture == NULL ) {
		return false;
	}
	idRenderTexture target( color, depth );
	bool passed = true;
	int size = 8;
	// Every resize retires fourteen image/view records while earlier clears
	// are still unsubmitted. Exceed the fixed queue without ending the frame.
	for ( int iteration = 0; iteration < VK_MAX_DEFERRED_DESTROYS / 14 + 4 && passed; iteration++ ) {
		size = ( iteration & 1 ) != 0 ? 16 : 8;
		passed = target.Resize( size, size );
		for ( int face = 0; face < 6 && passed; face++ ) {
			passed = target.MakeCurrent( face );
			if ( passed ) {
				const float value[ 4 ] = { (float)( face & 1 ), (float)( ( face >> 1 ) & 1 ),
						(float)( ( face >> 2 ) & 1 ), 1.0f };
				VK_Exec_ClearRenderTarget( true, true, (float)( face + 1 ) / 8.0f, value );
			}
		}
	}
	passed = passed && vkCtx.numDeferredDestroys[ vkExec.frameSlot ] == VK_MAX_DEFERRED_DESTROYS;
	for ( int face = 5; face >= 0 && passed; face-- ) {
		passed = target.MakeCurrent( face )
				&& VK_Exec_CopyRender( colorCapture, 0, 0, size, size, face, false )
				&& VK_Exec_CopyRender( depthCapture, 0, 0, size, size, face, true );
	}
	passed = passed && VK_Exec_CheckCubeCaptures( colorCapture, depthCapture, size, false );
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	color->PurgeImage();
	colorCapture->PurgeImage();
	depth->PurgeImage();
	depthCapture->PurgeImage();
	return passed;
}

// Read the attachment storage directly so an RGBA8 capture cannot hide float
// clamping, an unwritten draw buffer, or a resolve which only copied buffer 0.
static bool VK_Exec_CheckMRT( idRenderTexture &target, int size, int layers,
		const unsigned short *expectedEmission = NULL ) {
	vkRenderTargetAttachments_t attachments;
	if ( !VK_Image_GetRenderTargetAttachments( &target, 0, attachments ) ) {
		return false;
	}
	VkDeviceSize offsets[ VK_MAX_COLOR_ATTACHMENTS + 1 ] = {};
	vkImageEntry_t *entries[ VK_MAX_COLOR_ATTACHMENTS + 1 ] = {};
	const uint32_t count = attachments.colorCount + ( attachments.depth != NULL ? 1 : 0 );
	VkDeviceSize bytes = 0;
	for ( uint32_t i = 0; i < count; i++ ) {
		entries[ i ] = i < attachments.colorCount ? attachments.colors[ i ] : attachments.depth;
		const VkFormat format = entries[ i ]->format;
		if ( format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R16G16B16A16_SFLOAT
				&& format != VK_FORMAT_D32_SFLOAT ) {
			return false;
		}
		offsets[ i ] = bytes;
		bytes += (VkDeviceSize)size * size * layers * ( format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4 );
	}
	VkBufferCreateInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = bytes;
	info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo create = {};
	create.usage = VMA_MEMORY_USAGE_AUTO;
	create.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = NULL;
	VmaAllocationInfo allocationInfo = {};
	if ( vmaCreateBuffer( vkCtx.allocator, &info, &create, &buffer, &allocation, &allocationInfo ) != VK_SUCCESS ) {
		return false;
	}
	VK_Exec_EndMainRendering();
	for ( uint32_t i = 0; i < count; i++ ) {
		VK_Exec_TransitionImage( entries[ i ], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		VkBufferImageCopy copy = {};
		copy.bufferOffset = offsets[ i ];
		copy.imageSubresource.aspectMask = i < attachments.colorCount ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
		copy.imageSubresource.layerCount = (uint32_t)layers;
		copy.imageExtent.width = copy.imageExtent.height = (uint32_t)size;
		copy.imageExtent.depth = 1;
		vkCmdCopyImageToBuffer( vkExec.cmd, entries[ i ]->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy );
		VK_Exec_TransitionImage( entries[ i ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	}
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = buffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	const int slot = vkExec.frameSlot;
	if ( !VK_Exec_SetRenderTarget( NULL ) || !VK_GuiExecutor_EndFrameAndPresent()
			|| vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ], VK_TRUE, UINT64_MAX ) != VK_SUCCESS ) {
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, buffer, allocation );
		return false;
	}
	bool passed = allocationInfo.pMappedData != NULL
			&& vmaInvalidateAllocation( vkCtx.allocator, allocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS;
	// target_test.vert draws at clip z 0.25 with w 1. Window depth is that z
	// where pipelines clip 0 <= z <= w and (z + w) / 2 where they clip like
	// OpenGL (VK_EXT_depth_clip_control); both are exact in D32.
	const float drawnDepth = vkCtx.depthClipNegativeOneToOne ? 0.625f : 0.25f;
	for ( uint32_t i = 0; i < count && passed; i++ ) {
		const byte *pixels = (const byte *)allocationInfo.pMappedData + offsets[ i ];
		for ( int face = 0; face < layers && passed; face++ ) {
			for ( int pixel = 0; pixel < size * size && passed; pixel++ ) {
				const int index = face * size * size + pixel;
				const bool drawn = pixel % size < size / 2;
				if ( i == attachments.colorCount ) {
					passed = ( (const float *)pixels )[ index ] == ( drawn ? drawnDepth : 1.0f );
				} else {
					for ( int component = 0; component < 4; component++ ) {
						const bool enabled = drawn && ( component == 3 || ( ( face + 1 + i ) & ( 1 << component ) ) != 0 );
						if ( entries[ i ]->format == VK_FORMAT_R16G16B16A16_SFLOAT ) {
							// First draw writes 2. Additive draw doubles G/B, masking R/A.
							const unsigned short expected = expectedEmission != NULL
								? ( drawn ? expectedEmission[component] : 0 )
								: !enabled ? 0 : component == 3 ? 0x3c00 : component == 0 ? 0x4000 : 0x4400;
							passed = passed && ( (const unsigned short *)pixels )[ index * 4 + component ] == expected;
						} else {
							passed = passed && pixels[ index * 4 + component ] == ( enabled ? 255 : 0 );
						}
					}
				}
				if ( !passed ) {
					common->Warning( "Vulkan MRT capture mismatch: attachment=%u format=%d size=%d face=%d pixel=%d",
							i, (int)entries[ i ]->format, size, face, pixel );
				}
			}
		}
	}
	vmaDestroyBuffer( vkCtx.allocator, buffer, allocation );
	return passed;
}

static bool VK_Exec_TestMRTCase( VkShaderModule vertex, VkShaderModule fragment,
		int colorCount, bool cube, bool withDepth, int samples, bool reverseFormats ) {
	idImageOpts options;
	options.textureType = cube ? TT_CUBIC : TT_2D;
	options.width = options.height = 8;
	options.numLevels = 1;
	idImage *colors[ VK_MAX_COLOR_ATTACHMENTS ] = {};
	idImage *resolved[ VK_MAX_COLOR_ATTACHMENTS ] = {};
	for ( int i = 0; i < colorCount; i++ ) {
		options.format = ( ( i + (int)reverseFormats ) & 1 ) != 0 ? FMT_RGBA16F : FMT_RGBA8;
		options.numMSAASamples = samples;
		colors[ i ] = globalImages->ScratchImage( va( "_vkTestMRT_%d_%d_%d_%d_%d", colorCount, (int)cube, samples,
				(int)reverseFormats, i ), &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
		options.numMSAASamples = 0;
		resolved[ i ] = globalImages->ScratchImage( va( "_vkTestMRTResolve_%d_%d_%d_%d_%d", colorCount, (int)cube, samples,
				(int)reverseFormats, i ), &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
		if ( colors[ i ] == NULL || resolved[ i ] == NULL ) {
			return false;
		}
	}
	options.format = FMT_DEPTH;
	options.numMSAASamples = samples;
	idImage *depth = withDepth ? globalImages->ScratchImage( va( "_vkTestMRTDepth_%d_%d_%d", colorCount, (int)cube, samples ),
			&options, TF_NEAREST, TR_CLAMP, TD_DEPTH ) : NULL;
	options.numMSAASamples = 0;
	idImage *resolvedDepth = withDepth ? globalImages->ScratchImage( va( "_vkTestMRTDepthResolve_%d_%d_%d", colorCount, (int)cube, samples ),
			&options, TF_NEAREST, TR_CLAMP, TD_DEPTH ) : NULL;
	options.format = resolved[ colorCount - 1 ]->GetOpts().format == FMT_RGBA8 ? FMT_RGBA16F : FMT_RGBA8;
	idImage *wrong = globalImages->ScratchImage( va( "_vkTestMRTWrong_%d_%d_%d_%d", colorCount, (int)cube, samples,
			(int)reverseFormats ), &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( wrong == NULL || ( withDepth && ( depth == NULL || resolvedDepth == NULL ) ) ) {
		return false;
	}
	idRenderTexture target( colors[ 0 ], depth );
	idRenderTexture destination( resolved[ 0 ], resolvedDepth );
	// Adding images to an already current object must refresh the scope.
	bool passed = target.MakeCurrent();
	for ( int i = 1; i < colorCount; i++ ) {
		target.AddRenderImage( colors[ i ] );
		destination.AddRenderImage( resolved[ i ] );
	}
	passed = passed && target.MakeCurrent() && vkExec.activePipelineTarget.colorCount == (uint32_t)colorCount;
	const int layers = cube ? 6 : 1;
	for ( int size = 8; size <= 16 && passed; size *= 2 ) {
		passed = target.Resize( size, size ) && destination.Resize( size, size );
		for ( int face = 0; face < layers && passed; face++ ) {
			passed = target.MakeCurrent( face );
			if ( !passed ) {
				break;
			}
			const float clear[ 4 ] = {};
			VK_Exec_ClearRenderTarget( true, true, 1.0f, clear );
			for ( int pass = 0; pass < 2 && passed; pass++ ) {
				const int state = pass == 0 ? 0 : GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_REDMASK | GLS_ALPHAMASK;
				const VkPipeline pipeline = VK_Exec_ExtraPipeline( VK_EXTRA_KIND_EXECUTOR_BASE + colorCount,
						vertex, fragment, state, VK_EXTRA_VERTEX_NONE, 0 );
				if ( pipeline == VK_NULL_HANDLE ) {
					passed = false;
					break;
				}
				VkViewport viewport = { 0.0f, 0.0f, (float)size, (float)size, 0.0f, 1.0f };
				VkRect2D scissor = { { 0, 0 }, { (uint32_t)size / 2, (uint32_t)size } };
				vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
				vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
				vkCmdSetDepthTestEnable( vkExec.cmd, withDepth ? VK_TRUE : VK_FALSE );
				vkCmdSetDepthWriteEnable( vkExec.cmd, withDepth ? VK_TRUE : VK_FALSE );
				vkCmdSetDepthCompareOp( vkExec.cmd, VK_COMPARE_OP_ALWAYS );
				vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
				const float push[ 4 ] = { (float)( face + 1 ), 0.0f, 0.0f, 0.0f };
				vkCmdPushConstants( vkExec.cmd, vkExec.interactionPipelineLayout,
						VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), push );
				vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
				VK_Exec_EndMainRendering();
				passed = target.MakeCurrent( face );
			}
		}
		const int previousFace = vkExec.activeCubeFace;
		idRenderTexture duplicate( colors[ 0 ], depth );
		duplicate.AddRenderImage( colors[ 0 ] );
		idRenderTexture excessive( colors[ 0 ], depth );
		for ( int i = 0; i < VK_MAX_COLOR_ATTACHMENTS; i++ ) {
			excessive.AddRenderImage( colors[ 0 ] );
		}
		wrong->Resize( size / 2, size / 2 );
		idRenderTexture wrongSize( colors[ 0 ], depth );
		wrongSize.AddRenderImage( wrong );
		passed = passed && !duplicate.MakeCurrent() && !excessive.MakeCurrent() && !wrongSize.MakeCurrent();
		if ( cube ) {
			passed = passed && !target.Resize( size / 2, size )
					&& colors[ 0 ]->GetOpts().width == size && colors[ 1 ]->GetOpts().height == size;
		}
		wrong->Resize( size, size );
		idRenderTexture wrongFormat( NULL, resolvedDepth );
		for ( int i = 0; i < colorCount; i++ ) {
			wrongFormat.AddRenderImage( i == colorCount - 1 ? wrong : resolved[ i ] );
		}
		passed = passed && !VK_Exec_ResolveRenderTargets( &target, &wrongFormat, withDepth )
				&& !VK_Exec_ResolveRenderTargets( &target, &target, withDepth );
		if ( samples == 0 ) {
			idRenderTexture aliasSource( colors[ 0 ], NULL );
			aliasSource.AddRenderImage( resolved[ 0 ] );
			idRenderTexture aliasDestination( resolved[ 0 ], NULL );
			aliasDestination.AddRenderImage( colors[ 0 ] );
			passed = passed && !VK_Exec_ResolveRenderTargets( &aliasSource, &aliasDestination, false );
		} else if ( colors[ 0 ]->GetOpts().numMSAASamples > 1 ) {
			idRenderTexture wrongSamples( colors[ 0 ], NULL );
			wrongSamples.AddRenderImage( resolved[ 1 ] );
			passed = passed && !wrongSamples.MakeCurrent();
		}
		passed = passed && vkExec.activeRenderTexture == &target && vkExec.activeCubeFace == previousFace
				&& vkExec.activePipelineTarget.colorCount == (uint32_t)colorCount && vkExec.mainScopeOpen
				&& VK_Exec_ResolveRenderTargets( &target, &destination, withDepth )
				&& VK_Exec_CheckMRT( destination, size, layers );
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	common->Printf( "Vulkan MRT case: colors=%d cube=%d depth=%d reverseFormats=%d MSAA requested=%d effective=%d %s\n",
			colorCount, (int)cube, (int)withDepth, (int)reverseFormats, samples,
			colors[ 0 ]->GetOpts().numMSAASamples, passed ? "passed" : "FAILED" );
	for ( int i = 0; i < colorCount; i++ ) {
		colors[ i ]->PurgeImage();
		resolved[ i ]->PurgeImage();
	}
	if ( depth != NULL ) {
		depth->PurgeImage();
		resolvedDepth->PurgeImage();
	}
	wrong->PurgeImage();
	return passed;
}

static bool VK_Exec_TestMRT( void ) {
	VkShaderModule modules[ 3 ] = {};
	const unsigned char *code[ 3 ] = { vk_target_test_vert_spv, vk_target_test_frag_spv, vk_target_test_five_frag_spv };
	const unsigned int sizes[ 3 ] = { vk_target_test_vert_spv_size, vk_target_test_frag_spv_size, vk_target_test_five_frag_spv_size };
	bool passed = true;
	const bool fiveColors = vkCtx.deviceProperties.limits.maxColorAttachments >= VK_MAX_COLOR_ATTACHMENTS;
	for ( int i = 0; i < ( fiveColors ? 3 : 2 ) && passed; i++ ) {
		VkShaderModuleCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		info.codeSize = sizes[ i ];
		info.pCode = (const uint32_t *)code[ i ];
		passed = vkCreateShaderModule( vkCtx.device, &info, NULL, &modules[ i ] ) == VK_SUCCESS;
	}
	passed = passed && VK_Exec_TestMRTCase( modules[ 0 ], modules[ 1 ], 2, false, false, 0, false )
			&& VK_Exec_TestMRTCase( modules[ 0 ], modules[ 1 ], 2, false, false, 0, true )
			&& VK_Exec_TestMRTCase( modules[ 0 ], modules[ 1 ], 2, true, true, 0, false )
			&& VK_Exec_TestMRTCase( modules[ 0 ], modules[ 1 ], 2, false, true, 4, false )
			&& ( !fiveColors || VK_Exec_TestMRTCase( modules[ 0 ], modules[ 2 ], 5, false, true, 4, false ) );
	for ( int i = 0; i < 3; i++ ) {
		if ( modules[ i ] != VK_NULL_HANDLE ) {
			vkDestroyShaderModule( vkCtx.device, modules[ i ], NULL );
		}
	}
	if ( passed ) {
		common->Printf( "Vulkan MRT self-test passed (draws, mixed formats, blend masks, load, cube faces, MSAA resolves, resize and rejection)\n" );
	}
	return passed;
}

static bool VK_Exec_TestPBREmissionStorage( int samples ) {
	const int size = 8;
	idImageOpts options;
	options.textureType = TT_2D;
	options.format = FMT_RGBA16F;
	options.width = options.height = 1;
	options.numLevels = 1;
	idImage *source = globalImages->ScratchImage( "_vkTestEmissionSource", &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	options.width = options.height = size;
	options.numMSAASamples = samples;
	idImage *color = globalImages->ScratchImage( va( "_vkTestEmission%d", samples ), &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	options.numMSAASamples = 0;
	idImage *resolved = globalImages->ScratchImage( va( "_vkTestEmissionResolved%d", samples ), &options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( source == NULL || color == NULL || resolved == NULL ) {
		return false;
	}
	// Exact half inputs times 2^20: R remains 4096; G/B saturate at 65504.
	// Reading the actual FP16 attachment rejects infinity and pre-modulation
	// intensity clipping, neither of which an LDR screenshot can distinguish.
	const unsigned short texel[4] = { 0x1c00, 0x3000, 0x3c00, 0x3c00 };
	source->SubImageUpload( 0, 0, 0, 0, 1, 1, texel );
	idRenderTexture target( color, NULL );
	idRenderTexture destination( resolved, NULL );
	bool passed = target.MakeCurrent() && color->GetOpts().numMSAASamples == samples;
	const VkDescriptorSet image = VK_GuiExecutor_GetImageDescriptor( source->GetDeviceHandle() );
	const VkPipeline pipeline = VK_GuiExecutor_GetPipeline( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
	passed = passed && image != VK_NULL_HANDLE && pipeline != VK_NULL_HANDLE;
	if ( passed ) {
		const float clear[4] = {};
		VK_Exec_ClearRenderTarget( true, false, 1.0f, clear );
		idDrawVert vertices[3];
		memset( vertices, 0, sizeof( vertices ) );
		vertices[0].xyz.Set( -1.0f, -1.0f, 0.5f );
		vertices[1].xyz.Set( 3.0f, -1.0f, 0.5f );
		vertices[2].xyz.Set( -1.0f, 3.0f, 0.5f );
		passed = VK_Exec_BindTransientVertices( vkExec.cmd, vertices, sizeof( vertices ) );
		VkViewport viewport = { 0.0f, 0.0f, (float)size, (float)size, 0.0f, 1.0f };
		VkRect2D scissor = { { 0, 0 }, { size / 2, size } };
		vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
		vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
		vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
		vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
		vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
		vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
		vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			vkExec.pipelineLayout, 0, 1, &image, 0, NULL );
		vkGuiPushConstants_t push = {};
		push.mvp[0] = push.mvp[5] = push.mvp[10] = push.mvp[15] = 1.0f;
		push.stageColor[0] = push.stageColor[1] = push.stageColor[2] = 1048576.0f;
		push.stageColor[3] = 1.0f;
		push.params[0] = 3.0f;
		vkCmdPushConstants( vkExec.cmd, vkExec.pipelineLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
		if ( passed ) {
			vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
		}
		const unsigned short expected[4] = { 0x6c00, 0x7bff, 0x7bff, 0x3c00 };
		passed = passed && VK_Exec_ResolveRenderTargets( &target, &destination, false )
			&& VK_Exec_CheckMRT( destination, size, 1, expected );
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	source->PurgeImage();
	color->PurgeImage();
	resolved->PurgeImage();
	common->Printf( "Vulkan PBR emission storage: samples=%d finite=65504 unclippedRed=4096 %s\n",
		samples, passed ? "passed" : "FAILED" );
	return passed;
}

/*
====================
VK_Exec_CaptureLevelshotDepth

levelshotProbe depth readback on Vulkan (VK-07): synchronously reads back the
main view's depth attachment (resolving MSAA first when active), converts
window depth to linear view-axis distance top-row-first matching OpenGL's
RB_CaptureLevelshotDepth contract, and resumes the active frame cleanly.
====================
*/
static void VK_Exec_CaptureLevelshotDepth( const viewDef_t *viewDef ) {
	levelshotDepthCapture_t &capture = tr_levelshotDepthCapture;
	if ( capture.linearDepth == NULL || capture.captured || viewDef == NULL || !vkExec.frameOpen ) {
		return;
	}
	if ( viewDef->isSubview || ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0 ) {
		return;
	}

	const idScreenRect &viewport = viewDef->viewport;
	const int x = viewport.x1;
	const int y = viewport.y1;
	const int width = viewport.x2 - viewport.x1 + 1;
	const int height = viewport.y2 - viewport.y1 + 1;
	if ( width != capture.width || height != capture.height ) {
		common->Warning( "levelshotProbe: depth viewport is %dx%d, expected %dx%d",
				width, height, capture.width, capture.height );
		return;
	}

	vkImageEntry_t *sourceEntry = vkExec.activeRenderTexture != NULL ? vkExec.activeDepthEntry : NULL;
	if ( vkExec.activeRenderTexture != NULL && sourceEntry == NULL ) {
		common->Warning( "levelshotProbe: active Vulkan render target has no depth attachment" );
		return;
	}
	VkImage sourceImage = sourceEntry != NULL ? sourceEntry->image : VK_Exec_DefaultDepthImage();
	const VkFormat sourceFormat = sourceEntry != NULL ? sourceEntry->format : vkCtx.depthFormat;
	const uint32_t sourceLayer = sourceEntry != NULL && sourceEntry->isCube
			? (uint32_t)vkExec.activeCubeFace : 0;
	const int sourceWidth = VK_Exec_ActiveFramebufferWidth();
	const int sourceHeight = VK_Exec_ActiveFramebufferHeight();
	const bool lowerSource = sourceEntry != NULL && !sourceEntry->materialSampleFlipY;
	const bool resolveDepthSource = sourceEntry != NULL && sourceEntry->samples != VK_SAMPLE_COUNT_1_BIT;
	// vkCtx.depthTransferSrc: the default depth format offers TRANSFER_SRC
	if ( sourceImage == VK_NULL_HANDLE || x < 0 || y < 0
			|| x + width > sourceWidth || y + height > sourceHeight
			|| ( sourceEntry == NULL && !vkCtx.depthTransferSrc )
			|| ( sourceEntry != NULL && !resolveDepthSource
				&& ( sourceEntry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0 )
			|| ( resolveDepthSource && VK_Exec_DepthResolveMode() == VK_RESOLVE_MODE_NONE ) ) {
		common->Warning( "levelshotProbe: Vulkan depth source is not readable (%dx%d in %dx%d, fmt %d)",
				width, height, sourceWidth, sourceHeight, (int)sourceFormat );
		return;
	}

	int bytesPerPixel = 0;
	switch ( sourceFormat ) {
		case VK_FORMAT_D32_SFLOAT:
		case VK_FORMAT_D32_SFLOAT_S8_UINT:
		case VK_FORMAT_D24_UNORM_S8_UINT:
		case VK_FORMAT_X8_D24_UNORM_PACK32:
			bytesPerPixel = 4;
			break;
		case VK_FORMAT_D16_UNORM:
		case VK_FORMAT_D16_UNORM_S8_UINT:
			bytesPerPixel = 2;
			break;
		default:
			common->Warning( "levelshotProbe: unsupported Vulkan depth format %d", (int)sourceFormat );
			return;
	}

	VkBufferCreateInfo bci = {};
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = (VkDeviceSize)width * (VkDeviceSize)height * (VkDeviceSize)bytesPerPixel;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo vaci = {};
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer stagingBuffer = VK_NULL_HANDLE;
	VmaAllocation stagingAllocation = NULL;
	VmaAllocationInfo mapped = {};
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &stagingBuffer, &stagingAllocation, &mapped ) != VK_SUCCESS ) {
		common->Warning( "levelshotProbe: Vulkan depth staging buffer allocation failed" );
		return;
	}

	vkDebugLabelScope labelScope( vkExec.cmd, "LevelshotDepthReadback", 0.20f, 0.75f, 0.75f, 1.0f );
	VK_Exec_EndMainRendering();

	VkImage copySource = sourceImage;
	uint32_t copyLayer = sourceLayer;
	if ( resolveDepthSource ) {
		vkImageEntry_t *scratch = VK_Image_AcquireDepthResolveScratch( sourceWidth, sourceHeight, sourceFormat );
		if ( scratch == NULL || !VK_Exec_ResolveDepthImage( sourceEntry, scratch,
				(uint32_t)sourceWidth, (uint32_t)sourceHeight,
				!r_vkDepthCaptureLayoutReference.GetBool() ) ) {
			VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
			VK_Exec_BeginMainRendering( false );
			vmaDestroyBuffer( vkCtx.allocator, stagingBuffer, stagingAllocation );
			common->Warning( "levelshotProbe: Vulkan MSAA depth resolve failed" );
			return;
		}
		VK_Exec_TransitionImage( scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
		copySource = scratch->image;
		copyLayer = 0;
	} else if ( sourceEntry != NULL ) {
		VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	} else {
		VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	}

	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	copy.imageSubresource.baseArrayLayer = copyLayer;
	copy.imageSubresource.layerCount = 1;
	copy.imageOffset.x = x;
	copy.imageOffset.y = lowerSource ? y : ( sourceHeight - y - height );
	copy.imageExtent.width = (uint32_t)width;
	copy.imageExtent.height = (uint32_t)height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, copySource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			stagingBuffer, 1, &copy );

	if ( sourceEntry != NULL ) {
		VK_Exec_TransitionImage( sourceEntry, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
	} else {
		VK_Exec_TransitionSwapchainDepth( VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
	}

	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = stagingBuffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dep = {};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.bufferMemoryBarrierCount = 1;
	dep.pBufferMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dep );

	labelScope.End();
	const int slot = vkExec.frameSlot;
	R_RendererMetrics_ResetGpuFrameTiming( "Vulkan levelshot depth readback" );
	if ( !VK_GuiExecutor_SubmitFrame( false ) ) {
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, stagingBuffer, stagingAllocation );
		return;
	}
	const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ slot ], VK_TRUE, UINT64_MAX );
	if ( waited != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "levelshot depth readback fence wait" );
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, stagingBuffer, stagingAllocation );
		return;
	}

	const bool mappedOk = mapped.pMappedData != NULL
		&& vmaInvalidateAllocation( vkCtx.allocator, stagingAllocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS;
	if ( mappedOk ) {
		const float *projection = viewDef->projectionMatrix;
		const byte *raw = (const byte *)mapped.pMappedData;
		for ( int dstY = 0; dstY < height; ++dstY ) {
			const int srcY = lowerSource ? ( height - 1 - dstY ) : dstY;
			const byte *srcRow = raw + (size_t)srcY * (size_t)width * (size_t)bytesPerPixel;
			float *dstRow = capture.linearDepth + dstY * width;
			for ( int px = 0; px < width; ++px ) {
				float windowDepth = 1.0f;
				if ( sourceFormat == VK_FORMAT_D32_SFLOAT || sourceFormat == VK_FORMAT_D32_SFLOAT_S8_UINT ) {
					windowDepth = ( (const float *)srcRow )[ px ];
				} else if ( sourceFormat == VK_FORMAT_D24_UNORM_S8_UINT || sourceFormat == VK_FORMAT_X8_D24_UNORM_PACK32 ) {
					const uint32_t packed = ( (const uint32_t *)srcRow )[ px ];
					windowDepth = (float)( packed & 0x00ffffffu ) * ( 1.0f / 16777215.0f );
				} else {
					const uint16_t packed = ( (const uint16_t *)srcRow )[ px ];
					windowDepth = (float)packed * ( 1.0f / 65535.0f );
				}
				const float ndc = 2.0f * windowDepth - 1.0f;
				const float denominator = ndc + projection[ 10 ];
				const float distance = ( idMath::Fabs( denominator ) > 1e-9f ) ? projection[ 14 ] / denominator : -1.0f;
				dstRow[ px ] = ( distance > 0.0f && distance < MAX_WORLD_SIZE * 4.0f ) ? distance : -1.0f;
			}
		}
		capture.captured = true;
	}
	vmaDestroyBuffer( vkCtx.allocator, stagingBuffer, stagingAllocation );

	VK_Exec_ConsumeHDRReadback( slot );
	if ( !VK_Exec_ResumeSplitFrame( slot, "levelshot depth readback" ) ) {
		return;
	}
	vkExec.frameOpen = true;
	vkExec.mainScopeOpen = false;
	VK_Exec_TransitionActiveTargetToAttachments();
	if ( VK_Exec_BeginMainRendering( false ) ) {
		VK_Exec_SetViewViewport( vkExec.cmd, viewDef, 1.0f );
	}
}

// Explicit image captures alone pay a synchronous readback. Diagnostics can
// end their test frame; console captures preserve the current acquired image,
// target and ring cursors and never present a partially composed scene.
static bool VK_Exec_ReadImage( idImage *image, idList<float> *values, idList<byte> *pixels, bool preserveFrame ) {
	vkImageEntry_t *entry = image != NULL ? VK_Image_GetEntry( image->GetDeviceHandle() ) : NULL;
	const VkFormat format = pixels != NULL ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT;
	if ( entry == NULL || entry->format != format
			|| entry->samples != VK_SAMPLE_COUNT_1_BIT || entry->numLayers != 1
			|| entry->width < 1 || entry->height < 1 || entry->width > 8192 || entry->height > 8192
			|| ( entry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0
			|| ( !vkExec.frameOpen && ( !preserveFrame || !VK_GuiExecutor_BeginFrame() ) ) ) {
		return false;
	}
	const int components = entry->width * entry->height * 4;
	VkBufferCreateInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = (VkDeviceSize)components * ( pixels != NULL ? 1 : 2 );
	info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo create = {};
	create.usage = VMA_MEMORY_USAGE_AUTO;
	create.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = NULL;
	VmaAllocationInfo mapped = {};
	if ( vmaCreateBuffer( vkCtx.allocator, &info, &create, &buffer, &allocation, &mapped ) != VK_SUCCESS ) {
		return false;
	}
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.layerCount = 1;
	copy.imageExtent.width = entry->width;
	copy.imageExtent.height = entry->height;
	copy.imageExtent.depth = 1;
	vkCmdCopyImageToBuffer( vkExec.cmd, entry->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy );
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = buffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	if ( r_vkResourceProfile.GetBool() ) { ++vkResourceProfile.barriers; }
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	const int slot = vkExec.frameSlot;
	if ( preserveFrame ) { R_RendererMetrics_ResetGpuFrameTiming( "Vulkan image readback" ); }
	const bool submitted = preserveFrame ? VK_GuiExecutor_SubmitFrame( false )
		: VK_Exec_SetRenderTarget( NULL ) && VK_GuiExecutor_EndFrameAndPresent();
	if ( !submitted ) {
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, buffer, allocation );
		return false;
	}
	const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[slot], VK_TRUE, UINT64_MAX );
	if ( waited != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "image readback fence wait" );
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, buffer, allocation );
		return false;
	}
	bool passed = mapped.pMappedData != NULL
		&& vmaInvalidateAllocation( vkCtx.allocator, allocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS;
	if ( pixels != NULL && passed ) {
		pixels->SetNum( components );
		const int rowBytes = entry->width * 4;
		for ( int y = 0; y < entry->height; ++y ) {
			const int sourceY = entry->materialSampleFlipY ? entry->height - 1 - y : y;
			memcpy( pixels->Ptr() + y * rowBytes, (const byte *)mapped.pMappedData + sourceY * rowBytes, rowBytes );
		}
	} else if ( values != NULL ) {
		values->SetNum( components );
		for ( int i = 0; i < components && passed; ++i ) {
			passed = HDRExposure_DecodeHalf( ((const unsigned short *)mapped.pMappedData)[i], (*values)[i] );
		}
	}
	vmaDestroyBuffer( vkCtx.allocator, buffer, allocation );
	if ( preserveFrame ) {
		VK_Exec_ConsumeHDRReadback( slot );
		if ( !VK_Exec_ResumeSplitFrame( slot, "image readback" ) ) {
			return false;
		}
		vkExec.frameOpen = true;
		vkExec.mainScopeOpen = false;
		VK_Exec_TransitionActiveTargetToAttachments();
		const bool resumed = VK_Exec_BeginMainRendering( false );
		return passed && resumed;
	}
	return passed;
}

bool VK_Exec_TestReadFloatImage( idImage *image, idList<float> &values ) {
	return VK_Exec_ReadImage( image, &values, NULL, false );
}

bool VK_Exec_ReadLinearScreenshot( idImage *image, idList<float> &values ) {
	return VK_Exec_ReadImage( image, &values, NULL, true );
}

bool VK_Exec_ReadImageScreenshot( idImage *image, idList<byte> &pixels ) {
	R_RenderThread_Sync( "readback" );
	return VK_Exec_ReadImage( image, NULL, &pixels, true );
}

/*
====================
VK_Exec_ReadImageLevel

Copies one level of a volume (every slice) or array
(every layer) to a host buffer, unconverted, and resumes the frame as
VK_Exec_ReadImage does. Uploads are never flipped, so rows stay in upload
order; whole 4x4 blocks for a block format, tightly packed.
====================
*/
bool VK_Exec_ReadImageLevel( idImage *image, int level, int levelBytes, idList<byte> &bytes ) {
	R_RenderThread_Sync( "readback" );
	bytes.Clear();
	vkImageEntry_t *entry = image != NULL ? VK_Image_GetEntry( image->GetDeviceHandle() ) : NULL;
	if ( entry == NULL || levelBytes <= 0
			|| ( entry->viewType != VK_IMAGE_VIEW_TYPE_3D && entry->viewType != VK_IMAGE_VIEW_TYPE_2D_ARRAY )
			|| entry->droppedLevels != 0 || level < 0 || level >= entry->numMips
			|| ( entry->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) == 0
			|| ( !vkExec.frameOpen && !VK_GuiExecutor_BeginFrame() ) ) {
		return false;
	}
	const bool volume = entry->viewType == VK_IMAGE_VIEW_TYPE_3D;
	VkBufferCreateInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = (VkDeviceSize)levelBytes;
	info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo create = {};
	create.usage = VMA_MEMORY_USAGE_AUTO;
	create.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = NULL;
	VmaAllocationInfo mapped = {};
	if ( vmaCreateBuffer( vkCtx.allocator, &info, &create, &buffer, &allocation, &mapped ) != VK_SUCCESS ) {
		return false;
	}
	VK_Exec_EndMainRendering();
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL );
	VkBufferImageCopy copy = {};
	copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	copy.imageSubresource.mipLevel = (uint32_t)level;
	copy.imageSubresource.layerCount = (uint32_t)entry->numLayers;
	copy.imageExtent.width = (uint32_t)Max( 1, entry->width >> level );
	copy.imageExtent.height = (uint32_t)Max( 1, entry->height >> level );
	copy.imageExtent.depth = (uint32_t)( volume ? Max( 1, entry->depth >> level ) : 1 );
	vkCmdCopyImageToBuffer( vkExec.cmd, entry->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy );
	VK_Exec_TransitionImage( entry, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	VkBufferMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.buffer = buffer;
	barrier.size = VK_WHOLE_SIZE;
	VkDependencyInfo dependency = {};
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.bufferMemoryBarrierCount = 1;
	dependency.pBufferMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2( vkExec.cmd, &dependency );
	const int slot = vkExec.frameSlot;
	R_RendererMetrics_ResetGpuFrameTiming( "Vulkan image readback" );
	if ( !VK_GuiExecutor_SubmitFrame( false ) ) {
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, buffer, allocation );
		return false;
	}
	const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[slot], VK_TRUE, UINT64_MAX );
	if ( waited != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "image level readback fence wait" );
		VK_Device_DeferDestroy( VK_NULL_HANDLE, VK_NULL_HANDLE, buffer, allocation );
		return false;
	}
	const bool passed = mapped.pMappedData != NULL
		&& vmaInvalidateAllocation( vkCtx.allocator, allocation, 0, VK_WHOLE_SIZE ) == VK_SUCCESS;
	if ( passed ) {
		bytes.SetNum( levelBytes );
		memcpy( bytes.Ptr(), mapped.pMappedData, (size_t)levelBytes );
	}
	vmaDestroyBuffer( vkCtx.allocator, buffer, allocation );
	VK_Exec_ConsumeHDRReadback( slot );
	if ( !VK_Exec_ResumeSplitFrame( slot, "image level readback" ) ) {
		bytes.Clear();
		return false;
	}
	vkExec.frameOpen = true;
	vkExec.mainScopeOpen = false;
	VK_Exec_TransitionActiveTargetToAttachments();
	const bool resumed = VK_Exec_BeginMainRendering( false );
	if ( !resumed ) {
		bytes.Clear();
	}
	return passed && resumed;
}

static bool VK_Exec_TestColorResolveCase( VkShaderModule vertex, VkShaderModule fragment, int samples ) {
	idImageOpts options;
	options.textureType = TT_2D;
	options.format = FMT_RGBA8;
	options.width = samples + 1;
	options.height = 3;
	options.numLevels = 1;
	options.numMSAASamples = samples;
	idImage *color = globalImages->ScratchImage( va( "_vkTestColorResolve%d", samples ),
		&options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	options.numMSAASamples = 0;
	idImage *resolved = globalImages->ScratchImage( va( "_vkTestColorResolved%d", samples ),
		&options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( color == NULL || resolved == NULL ) { return false; }
	if ( color->GetOpts().numMSAASamples != samples ) {
		common->Printf( "Vulkan RGBA8 resolve: samples=%d unavailable (effective=%d)\n",
			samples, color->GetOpts().numMSAASamples );
		color->PurgeImage();
		resolved->PurgeImage();
		return true;
	}
	idRenderTexture source( color, NULL );
	idRenderTexture destination( resolved, NULL );
	const int values[4] = { 30, 200, 255, 73 };
	const int background[4] = { 3, 7, 11, 19 };
	bool passed = true;
	// Larger, smaller and restored equal extents exercise the intersection
	// and LOAD contract; every output pixel and all four channels are checked.
	const int widths[3] = { samples + 3, samples, samples + 1 };
	const int heights[3] = { 5, 2, 3 };
	for ( int extent = 0; extent < 3 && passed; ++extent ) {
		const int width = widths[extent], height = heights[extent];
		passed = VK_GuiExecutor_BeginFrame() && destination.Resize( width, height ) && destination.MakeCurrent();
		if ( !passed ) { break; }
		float clear[4];
		for ( int c = 0; c < 4; ++c ) { clear[c] = background[c] / 255.0f; }
		VK_Exec_ClearRenderTarget( true, false, 1.0f, clear );
		passed = source.MakeCurrent();
		if ( !passed ) { break; }
		const float zero[4] = {};
		VK_Exec_ClearRenderTarget( true, false, 1.0f, zero );
		const VkPipeline pipeline = VK_Exec_ExtraPipeline( VK_EXTRA_KIND_EXECUTOR_BASE + 6,
			vertex, fragment, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO, VK_EXTRA_VERTEX_NONE, 0 );
		passed = pipeline != VK_NULL_HANDLE;
		if ( !passed ) { break; }
		VkViewport viewport = { 0, 0, float( samples + 1 ), 3, 0, 1 };
		VkRect2D scissor = { { 0, 0 }, { uint32_t( samples + 1 ), 3 } };
		vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
		vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
		vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
		vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
		vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
		// A second resolve also proves that the first did not consume or alter
		// the multisampled source. The active target must still be usable.
		passed = VK_Exec_ResolveRenderTargets( &source, &destination, false )
			&& vkExec.activeRenderTexture == &source && vkExec.mainScopeOpen
			&& vkExec.activePipelineTarget.samples == VkSampleCountFlagBits( samples )
			&& VK_Exec_ResolveRenderTargets( &source, &destination, false );
		const bool flip = VK_Image_GetEntry( resolved->GetDeviceHandle() )->materialSampleFlipY;
		idList<byte> pixels;
		passed = passed && VK_Exec_ReadImage( resolved, NULL, &pixels, false ) && pixels.Num() == width * height * 4;
		for ( int y = 0; y < height && passed; ++y ) {
			const int imageY = flip ? height - 1 - y : y;
			for ( int x = 0; x < width && passed; ++x ) {
				for ( int c = 0; c < 4 && passed; ++c ) {
					int low = background[c], high = low;
					if ( x <= samples && imageY < 3 ) {
						const int numerator = values[c] * x;
						// color_resolve.frag snaps UNORM8 halfway ties downward
						// so every vendor matches OpenGL glBlitFramebuffer.
						low = ( numerator + samples / 2 - 1 ) / samples;
						high = low;
					}
					const int actual = pixels[( y * width + x ) * 4 + c];
					passed = actual >= low && actual <= high;
					if ( !passed ) {
						common->Warning( "Vulkan RGBA8 resolve mismatch: samples=%d extent=%d x=%d y=%d channel=%d expected=%d..%d actual=%d",
							samples, extent, x, imageY, c, low, high, actual );
					}
				}
			}
		}
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	color->PurgeImage();
	resolved->PurgeImage();
	common->Printf( "Vulkan RGBA8 resolve: samples=%d fractional coverage, partial extents and repeated resolve %s\n",
		samples, passed ? "passed" : "FAILED" );
	return passed;
}

static bool VK_Exec_TestCopyResolveCase( VkShaderModule vertex, VkShaderModule fragment,
		int samples, textureFormat_t format ) {
	idImageOpts options;
	options.textureType = TT_2D;
	options.format = format;
	options.width = samples + 1;
	options.height = 3;
	options.numLevels = 1;
	options.numMSAASamples = samples;
	idImage *color = globalImages->ScratchImage( va( "_vkTestCopySource%d_%d", samples, format ),
		&options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	options.numMSAASamples = 0;
	idImage *capture = globalImages->ScratchImage( va( "_vkTestCopyCapture%d_%d", samples, format ),
		&options, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( color == NULL || capture == NULL ) { return false; }
	if ( color->GetOpts().numMSAASamples != samples ) {
		color->PurgeImage();
		capture->PurgeImage();
		return true;
	}
	const bool savedReference = r_vkCopyResolveScratchReference.GetBool();
	idRenderTexture source( color, NULL );
	bool passed = VK_GuiExecutor_BeginFrame() && source.MakeCurrent();
	if ( passed ) {
		const float zero[4] = {};
		VK_Exec_ClearRenderTarget( true, false, 1.0f, zero );
		const VkPipeline pipeline = VK_Exec_ExtraPipeline( VK_EXTRA_KIND_EXECUTOR_BASE + 6,
			vertex, fragment, GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO, VK_EXTRA_VERTEX_NONE, 0 );
		passed = pipeline != VK_NULL_HANDLE;
		if ( passed ) {
			VkViewport viewport = { 0, 0, float( samples + 1 ), 3, 0, 1 };
			// Fractional coverage varies horizontally; the untouched final row
			// makes vertical flips and cropped origins observable too.
			VkRect2D scissor = { { 0, 0 }, { uint32_t( samples + 1 ), 2 } };
			vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
			vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
			vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
			vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
			vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
			vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
		}
	}
	// Full capture, interior crop, and a rectangle clamped at the source edge.
	const int rectangles[3][4] = { { 0, 0, samples + 1, 3 },
		{ 1, 0, samples - 1, 2 }, { 2, 1, samples + 1, 3 } };
	for ( int origin = 0; origin < 2 && passed; ++origin ) {
		for ( int rect = 0; rect < 3 && passed; ++rect ) {
			idList<byte> bytes[2];
			idList<float> floats[2];
			for ( int reference = 0; reference < 2 && passed; ++reference ) {
				passed = VK_GuiExecutor_BeginFrame() && source.MakeCurrent();
				if ( !passed ) { break; }
				VK_Exec_MarkColorOrigin( origin != 0 );
				r_vkCopyResolveScratchReference.SetBool( reference != 0 );
				const int *r = rectangles[rect];
				passed = VK_Exec_CopyRender( capture, r[0], r[1], r[2], r[3], 0, false )
					&& vkExec.activeRenderTexture == &source && vkExec.mainScopeOpen
					&& !VK_Image_GetEntry( capture->GetDeviceHandle() )->materialSampleFlipY;
				passed = passed && ( format == FMT_RGBA8
					? VK_Exec_ReadImage( capture, NULL, &bytes[reference], false )
					: VK_Exec_TestReadFloatImage( capture, floats[reference] ) );
			}
			if ( format == FMT_RGBA8 ) {
				passed = passed && bytes[0].Num() > 0 && bytes[0].Num() == bytes[1].Num()
					&& memcmp( bytes[0].Ptr(), bytes[1].Ptr(), bytes[0].Num() ) == 0;
			} else {
				passed = passed && floats[0].Num() > 0 && floats[0].Num() == floats[1].Num()
					&& memcmp( floats[0].Ptr(), floats[1].Ptr(), floats[0].Num() * sizeof( float ) ) == 0;
			}
		}
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	r_vkCopyResolveScratchReference.SetBool( savedReference );
	color->PurgeImage();
	capture->PurgeImage();
	common->Printf( "Vulkan MSAA copy capture: samples=%d format=%d both origins, fractional coverage and cropped extents %s\n",
		samples, format, passed ? "passed" : "FAILED" );
	return passed;
}

static bool VK_Exec_TestColorResolve() {
	VkShaderModule modules[2] = {};
	const unsigned char *code[2] = { vk_target_test_vert_spv, vk_target_test_resolve_frag_spv };
	const unsigned int sizes[2] = { vk_target_test_vert_spv_size, vk_target_test_resolve_frag_spv_size };
	bool passed = true;
	for ( int i = 0; i < 2 && passed; ++i ) {
		VkShaderModuleCreateInfo info = {};
		info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		info.codeSize = sizes[i];
		info.pCode = reinterpret_cast<const uint32_t *>( code[i] );
		passed = vkCreateShaderModule( vkCtx.device, &info, NULL, &modules[i] ) == VK_SUCCESS;
	}
	for ( int samples = 2; samples <= 8 && passed; samples *= 2 ) {
		passed = VK_Exec_TestColorResolveCase( modules[0], modules[1], samples )
			&& VK_Exec_TestCopyResolveCase( modules[0], modules[1], samples, FMT_RGBA8 )
			&& VK_Exec_TestCopyResolveCase( modules[0], modules[1], samples, FMT_RGBA16F );
	}
	for ( int i = 0; i < 2; ++i ) {
		if ( modules[i] != VK_NULL_HANDLE ) { vkDestroyShaderModule( vkCtx.device, modules[i], NULL ); }
	}
	return passed;
}

// Assetless runs such as CI resolve _default to the implicit blend material,
// which is translucent and never receives motion vectors. Give the test plane
// the opaque definition that the stock materials/gfx.mtr gives _default.
static const idMaterial *VK_Exec_TestOpaqueMaterial( void ) {
	idMaterial *material = const_cast<idMaterial *>( declManager->FindMaterial( "_vkTestOpaque" ) );
	if ( material != NULL && material->Coverage() != MC_OPAQUE ) {
		const char *text = "material _vkTestOpaque { { map _default } }";
		material->SetText( text );
		material->FreeData();
		material->Parse( text, idStr::Length( text ) );
	}
	return material;
}

static bool VK_Exec_TestTemporalMotionCase( int width, int height, int fixture, bool topOrigin ) {
	// The surface is a full-screen rigid plane at depth 0.5. Its previous
	// model/camera/jitter transforms and the depth occluder are independent
	// analytic inputs, not an expected image generated by the tested shader.
	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA16F;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	idImage *color = globalImages->ScratchImage( "_vkTemporalTestColor", &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	opts.format = FMT_DEPTH;
	idImage *depth = globalImages->ScratchImage( "_vkTemporalTestDepth", &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	opts.format = FMT_RGBA16F;
	idImage *resolved = globalImages->ScratchImage( "_vkTemporalTestResolve", &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( color == NULL || depth == NULL || resolved == NULL ) {
		return false;
	}
	color->Resize( width, height );
	depth->Resize( width, height );
	resolved->Resize( width, height );
	idRenderTexture scene( color, depth );
	idRenderTexture output( resolved, NULL );
	idDrawVert vertices[4] = {};
	vertices[0].xyz.Set( -3, -3, 0 );
	vertices[1].xyz.Set( -3, 3, 0 );
	vertices[2].xyz.Set( 3, 3, 0 );
	vertices[3].xyz.Set( 3, -3, 0 );
	glIndex_t indices[6] = { 0, 1, 2, 0, 2, 3 };
	srfTriangles_t tri = {};
	tri.numVerts = 4;
	tri.numIndexes = 6;
	tri.indexes = indices;
	vertexCache.Alloc( vertices, sizeof( vertices ), &tri.ambientCache );
	idRenderEntityLocal entity;
	entity.index = 4321;
	entity.parms.hModel = renderModelManager->DefaultModel();
	viewEntity_t space = {};
	space.entityDef = &entity;
	drawSurf_t surface = {};
	surface.geo = &tri;
	surface.material = VK_Exec_TestOpaqueMaterial();
	surface.space = &space;
	drawSurf_t *surfaces[1] = { &surface };
	viewDef_t view = {};
	view.drawSurfs = surfaces;
	view.numDrawSurfs = 1;
	view.temporalViewIdentity = 1234;
	view.temporalPreviousProjectionValid = true;
	// Deliberately use native rectangles twice as large as the scene target.
	view.viewport.x2 = width * 2 - 1;
	view.viewport.y2 = height * 2 - 1;
	surface.scissorRect = view.viewport;
	for ( int i = 0; i < 16; ++i ) {
		view.projectionMatrix[i] = view.worldSpace.modelViewMatrix[i]
			= space.modelMatrix[i] = space.modelViewMatrix[i] = ( i % 5 == 0 ) ? 1.0f : 0.0f;
	}
	const unsigned int generation = R_TemporalPresentation_HistoryGeneration();
	const float previousX = fixture == 1 ? 0.25f : -0.25f;
	const float previousY = fixture == 1 ? 0.125f : -0.125f;
	if ( fixture == 2 ) {
		// Previous model is rotated 90 degrees in the image plane.
		space.modelMatrix[0] = space.modelMatrix[5] = 0;
		space.modelMatrix[1] = 1;
		space.modelMatrix[4] = -1;
	} else if ( fixture == 3 ) {
		// A camera move and a projection change contribute exactly once. (The
		// temporal AA jitter itself is cancelled before this pass: see
		// VK_PostProcess_TemporalMotionVectors.)
		view.worldSpace.modelViewMatrix[12] = previousX;
		view.worldSpace.modelViewMatrix[13] = previousY;
		view.projectionMatrix[12] = 1.0f / width;
		view.projectionMatrix[13] = -0.5f / height;
	} else if ( fixture == 4 ) {
		view.projectionMatrix[15] = -1;
	} else if ( fixture == 7 ) {
		// Previous clip W varies over the rigid surface.
		view.projectionMatrix[3] = 0.4f;
		view.projectionMatrix[7] = -0.2f;
	} else {
		space.modelMatrix[12] = previousX;
		space.modelMatrix[13] = previousY;
	}
	VK_PostProcess_ResetTemporalMotion();
	VK_PostProcess_CommitTemporalMotion( &view, width, height, generation );
	++backEnd.frameCount;
	for ( int i = 0; i < 16; ++i ) {
		view.projectionMatrix[i] = view.worldSpace.modelViewMatrix[i]
			= space.modelMatrix[i] = space.modelViewMatrix[i] = ( i % 5 == 0 ) ? 1.0f : 0.0f;
	}
	if ( fixture == 8 ) {
		// Current clip W varies too: smooth interpolation must reconstruct
		// the corresponding old position, not linearly interpolate UVs.
		view.projectionMatrix[3] = 0.2f;
		view.projectionMatrix[7] = -0.1f;
	}
	bool passed = VK_GuiExecutor_BeginFrame() && VK_Exec_SetRenderTarget( &scene );
	const float sceneColor[4] = { 0.25f, 0.25f, 0.25f, 1.0f };
	if ( passed ) {
		VK_Exec_ClearRenderTarget( true, true, 0.5f, sceneColor );
		// The analytic fixture paints image rows directly rather than
		// submitting a canonical geometric view. Declare its chosen origin.
		VK_Exec_MarkColorOrigin( topOrigin );
		vkExec.activeDepthEntry->materialSampleFlipY = topOrigin;
		if ( fixture == 5 ) {
			// Only the visual TOP half occludes, in either stored row order.
			VkClearAttachment clear = {};
			clear.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
			clear.clearValue.depthStencil.depth = 0.25f;
			VkClearRect rect = {};
			rect.rect.extent.width = width;
			rect.rect.extent.height = height / 2;
			rect.rect.offset.y = topOrigin ? 0 : height / 2;
			rect.layerCount = 1;
			vkCmdClearAttachments( vkExec.cmd, 1, &clear, 1, &rect );
		}
		if ( fixture == 6 ) {
			surface.scissorRect.x2 = width - 1;
		}
	}
	bool complete = false;
	idImage *vectors = passed ? VK_PostProcess_TemporalMotionVectors( &view,
		depth, width, height, generation, true, complete ) : NULL;
	idList<float> pixels;
	passed = passed && vectors != NULL && complete && VK_Exec_TestReadFloatImage( vectors, pixels );
	for ( int y = 0; y < height && passed; ++y ) {
		for ( int x = 0; x < width && passed; ++x ) {
			float expected[4] = { -previousX * width * 0.5f, -previousY * height * 0.5f, 0, 1 };
			if ( fixture == 2 ) {
				const float px = 2.0f * ( x + 0.5f ) / width - 1;
				const float py = 2.0f * ( y + 0.5f ) / height - 1;
				expected[0] = ( px + py ) * width * 0.5f;
				expected[1] = ( py - px ) * height * 0.5f;
			} else if ( fixture == 3 ) {
				expected[0] -= 0.5f;
				expected[1] += 0.25f;
			} else if ( fixture == 4 ) {
				expected[0] = expected[1] = expected[3] = 0;
				expected[2] = 1;
			} else if ( fixture == 7 || fixture == 8 ) {
				const float nx = 2.0f * ( x + 0.5f ) / width - 1;
				const float ny = 2.0f * ( y + 0.5f ) / height - 1;
				const float denominator = fixture == 7
					? 1.0f + 0.4f * nx - 0.2f * ny : 1.0f - 0.2f * nx + 0.1f * ny;
				const float previousNdcX = nx / denominator + ( fixture == 8 ? previousX : 0 );
				const float previousNdcY = ny / denominator + ( fixture == 8 ? previousY : 0 );
				expected[0] = ( nx - previousNdcX ) * width * 0.5f;
				expected[1] = ( ny - previousNdcY ) * height * 0.5f;
			} else if ( ( fixture == 5 && y >= height / 2 ) || ( fixture == 6 && x >= width / 2 ) ) {
				memset( expected, 0, sizeof( expected ) );
			}
			for ( int c = 0; c < 4 && passed; ++c ) {
				const float actual = pixels[( y * width + x ) * 4 + c];
				if ( idMath::Fabs( expected[c] - actual ) > 0.025f ) {
					common->Warning( "Vulkan temporal motion mismatch fixture=%d size=%dx%d pixel=%d,%d channel=%d expected=%g actual=%g",
						fixture, width, height, x, y, c, expected[c], actual );
					passed = false;
				}
			}
		}
	}
	// Exercise the production temporal resolve's velocity sampling, Y origin,
	// scene-to-output scaling and descriptor binding. Its diagnostic writes
	// the decoded native-pixel velocity as color into a float attachment.
	if ( passed && fixture != 2 && fixture != 4 && fixture < 7 ) {
		vkTemporalResolveBlock_t block = {};
		block.sceneOutputExtent[0] = 1.0f / width;
		block.sceneOutputExtent[1] = 1.0f / height;
		block.sceneOutputExtent[2] = width * 2.0f;
		block.sceneOutputExtent[3] = height * 2.0f;
		block.temporalParams[3] = 1;
		block.motionParams[0] = 1;
		passed = VK_GuiExecutor_BeginFrame() && VK_TemporalPresentation_DrawResolve( &output,
			color, VK_Image_GetEntry( color->GetDeviceHandle() ), depth, VK_Image_GetEntry( depth->GetDeviceHandle() ),
			NULL, NULL, block, vectors ) && VK_Exec_TestReadFloatImage( resolved, pixels );
		for ( int y = 0; y < height && passed; ++y ) {
			for ( int x = 0; x < width && passed; ++x ) {
				float vx = -previousX * width, vy = -previousY * height;
				if ( fixture == 3 ) { vx -= 1; vy += 0.5f; }
				if ( ( fixture == 5 && y < height / 2 ) || ( fixture == 6 && x >= width / 2 ) ) { vx = vy = 0; }
				const float magnitude = Min( 1.0f, idMath::Sqrt( vx * vx + vy * vy ) / 32.0f );
				const float expected[3] = { ( vx / 64.0f + 0.5f ) * magnitude,
					( vy / 64.0f + 0.5f ) * magnitude, magnitude };
				for ( int c = 0; c < 3 && passed; ++c ) {
					passed = idMath::Fabs( pixels[( y * width + x ) * 4 + c] - expected[c] ) < 0.002f;
				}
			}
		}
		if ( !passed ) { common->Warning( "Vulkan temporal resolve motion mismatch fixture=%d size=%dx%d", fixture, width, height ); }
	}
	// Every stale/missing owner must fail closed even when the GPU target
	// still contains a successfully rendered velocity image.
	// Also verify the resolve actually suppresses history for invalid previous
	// clip positions, instead of falling back to camera-only history there.
	if ( passed && fixture == 4 ) {
		vkTemporalResolveBlock_t block = {};
		block.sceneOutputExtent[0] = 1.0f / width;
		block.sceneOutputExtent[1] = 1.0f / height;
		block.sceneOutputExtent[2] = width;
		block.sceneOutputExtent[3] = height;
		block.temporalParams[2] = 1;
		block.temporalParams[3] = 3;
		block.motionParams[0] = block.motionParams[1] = block.motionParams[2] = 1;
		block.depthFeedback[2] = 0.9f;
		passed = VK_GuiExecutor_BeginFrame() && VK_TemporalPresentation_DrawResolve( &output,
			color, VK_Image_GetEntry( color->GetDeviceHandle() ), depth, VK_Image_GetEntry( depth->GetDeviceHandle() ),
			color, VK_Image_GetEntry( color->GetDeviceHandle() ), block, vectors )
			&& VK_Exec_TestReadFloatImage( resolved, pixels );
		for ( int i = 0; i < pixels.Num() && passed; ++i ) {
			passed = pixels[i] == ( i % 4 == 3 ? 1.0f : 0.0f );
		}
	}
	for ( int rejection = 0; rejection < 6 && passed; ++rejection ) {
		VK_PostProcess_CommitTemporalMotion( &view, width, height, generation );
		++backEnd.frameCount;
		if ( rejection == 0 ) { ++view.temporalViewIdentity; }
		if ( rejection == 1 ) { ++backEnd.frameCount; }
		if ( rejection == 2 ) { view.temporalCaptureFrame = true; }
		if ( rejection == 3 ) { view.temporalPreviousProjectionValid = false; }
		passed = VK_PostProcess_TemporalMotionVectors( &view, depth,
			width + ( rejection == 4 ? 1 : 0 ), height,
			generation + ( rejection == 5 ? 1 : 0 ), true, complete ) == NULL && !complete;
		view.temporalViewIdentity = 1234;
		view.temporalCaptureFrame = false;
		view.temporalPreviousProjectionValid = true;
	}
	// Failed geometry admission cannot claim the view was completely owned;
	// existing texture contents never make that claim valid. A newly visible
	// entity has no previous transform: the pass still owns it completely, but
	// only as full reactive coverage, never as an exact vector.
	for ( int failure = 0; failure < 2 && passed; ++failure ) {
		VK_PostProcess_CommitTemporalMotion( &view, width, height, generation );
		++backEnd.frameCount;
		vertCache_t *savedCache = tri.ambientCache;
		if ( failure == 0 ) { tri.ambientCache = NULL; }
		if ( failure == 1 ) { ++entity.index; }
		passed = VK_GuiExecutor_BeginFrame() && VK_Exec_SetRenderTarget( &scene );
		idImage *ownership = passed ? VK_PostProcess_TemporalMotionVectors( &view, depth, width, height,
			generation, true, complete ) : NULL;
		if ( failure == 0 ) {
			passed = passed && ownership == NULL && !complete;
		} else {
			passed = passed && ownership != NULL && complete
				&& VK_Exec_TestReadFloatImage( ownership, pixels );
			bool covered = false;
			for ( int i = 0; i + 3 < pixels.Num() && passed; i += 4 ) {
				passed = pixels[i + 3] == 0.0f;
				covered |= pixels[i + 2] >= 0.999f;
			}
			passed = passed && covered;
		}
		tri.ambientCache = savedCache;
		entity.index = 4321;
	}
	if ( vkExec.frameOpen ) { (void)VK_Exec_SetRenderTarget( NULL ); (void)VK_GuiExecutor_EndFrameAndPresent(); }
	vertexCache.Free( tri.ambientCache );
	VK_PostProcess_ResetTemporalMotion();
	color->PurgeImage();
	depth->PurgeImage();
	resolved->PurgeImage();
	common->Printf( "Vulkan temporal motion fixture=%d size=%dx%d %s\n", fixture, width, height, passed ? "passed" : "FAILED" );
	return passed;
}

void R_RendererVulkanTemporalMotionSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	const int savedFrame = backEnd.frameCount;
	const bool savedScissor = r_useScissor.GetBool();
	r_useScissor.SetBool( true );
	bool passed = vkCtx.initialized;
	for ( int size = 0; size < 2 && passed; ++size ) {
		for ( int fixture = 0; fixture < 9 && passed; ++fixture ) {
			for ( int origin = 0; origin < 2 && passed; ++origin ) {
				passed = VK_Exec_TestTemporalMotionCase( size == 0 ? 16 : 32, size == 0 ? 16 : 24, fixture, origin != 0 );
			}
		}
	}
	backEnd.frameCount = savedFrame;
	r_useScissor.SetBool( savedScissor );
	if ( passed ) {
		common->Printf( "Vulkan temporal motion self-test passed (36 rigid GPU fixtures, both image origins, resolve scaling, depth rejection and history invalidation)\n" );
	} else {
		common->Warning( "Vulkan temporal motion self-test failed" );
	}
}

static int vkTestReloadGeneratorCalls = 0;

static void VK_Exec_TestReloadPlaceholder( idImage *image ) {
	++vkTestReloadGeneratorCalls;
	idImageOpts options;
	options.textureType = TT_2D;
	options.format = FMT_RGBA8;
	options.width = options.height = 4;
	options.numLevels = 1;
	options.isPersistant = true;
	image->AllocImage( options, TF_LINEAR, TR_REPEAT );
}

static bool VK_Exec_TestScratchReload( int samples ) {
	// A generated persistent atlas must still call its generator. Only an
	// explicit ScratchImage adoption transfers ownership of its configuration.
	idImage *generated = globalImages->ImageFromFunction( "_vkTestReloadGenerated", VK_Exec_TestReloadPlaceholder );
	const int callsBeforeReload = vkTestReloadGeneratorCalls;
	generated->Reload( true );
	bool passed = vkTestReloadGeneratorCalls == callsBeforeReload + 1;
	idImageOpts options[3];
	idImage *images[3] = {};
	for ( int i = 0; i < 3; ++i ) {
		const idStr name = va( "_vkTestReload_%d_%d", samples, i );
		idImage *placeholder = globalImages->ImageFromFunction( name, VK_Exec_TestReloadPlaceholder );
		options[i].textureType = TT_2D;
		options[i].format = i == 1 ? FMT_DEPTH_STENCIL : FMT_RGBA16F;
		options[i].width = 16;
		options[i].height = 8;
		options[i].numLevels = 1;
		options[i].isPersistant = true;
		options[i].numMSAASamples = i == 2 ? 0 : samples;
		// Exercise the public game-facing path, including placeholder adoption.
		images[i] = tr.CreateImage( name, &options[i], TF_NEAREST );
		passed = passed && images[i] != NULL && images[i] == placeholder;
	}
	idRenderTexture target( images[0], images[1] );
	idRenderTexture destination( images[2], NULL );
	const int adoptedCalls = vkTestReloadGeneratorCalls;
	for ( int phase = 0; phase < 3 && passed; ++phase ) {
		for ( int i = 0; i < 3 && passed; ++i ) {
			const uint64_t generation = images[i]->GetStorageGeneration();
			if ( phase == 1 ) {
				images[i]->Reload( true );
			} else if ( phase == 2 ) {
				images[i]->PurgeImage();
				images[i]->ActuallyLoadImage( false );
			}
			passed = images[i]->IsLoaded() && images[i]->GetOpts() == options[i]
				&& images[i]->GetFilter() == TF_NEAREST && images[i]->GetRepeat() == TR_CLAMP
				&& ( phase == 0 || images[i]->GetStorageGeneration() > generation )
				&& vkTestReloadGeneratorCalls == adoptedCalls;
		}
		passed = passed && target.MakeCurrent() && VK_Exec_ActiveTargetHasStencil();
		if ( passed ) {
			const float clear[4] = { 0.25f * ( phase + 1 ), 2.0f, 4.0f, 1.0f };
			VK_Exec_ClearRenderTarget( true, true, 0.5f, clear );
			idList<float> pixels;
			passed = VK_Exec_ResolveRenderTargets( &target, &destination, false )
				&& VK_Exec_TestReadFloatImage( images[2], pixels ) && pixels.Num() == 16 * 8 * 4;
			for ( int i = 0; i < pixels.Num() && passed; ++i ) {
				passed = pixels[i] == clear[i % 4];
			}
		}
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	for ( int i = 0; i < 3; ++i ) { if ( images[i] != NULL ) { images[i]->PurgeImage(); } }
	generated->PurgeImage();
	common->Printf( "Vulkan scratch reload: samples=%d adopted storage, regeneration and readback %s\n",
		samples, passed ? "passed" : "FAILED" );
	return passed;
}

static bool VK_Exec_TestDescriptorRetirement( void ) {
	// Keep more than the old 128-set budget in one unsubmitted frame. Every
	// stripe samples a different actual image generation, so recycling or
	// rewriting an in-flight descriptor corrupts the independent readback.
	const int count = 256;
	const int frames = VK_FRAMES_IN_FLIGHT * 2;
	idImageOpts sourceOptions;
	sourceOptions.textureType = TT_2D;
	sourceOptions.format = FMT_RGBA8;
	sourceOptions.width = sourceOptions.height = 1;
	sourceOptions.numLevels = 1;
	idImage *source = globalImages->ScratchImage( "_vkTestDescriptorSource",
		&sourceOptions, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	idImageOpts targetOptions = sourceOptions;
	targetOptions.width = count;
	targetOptions.format = FMT_RGBA16F;
	idImage *color = globalImages->ScratchImage( "_vkTestDescriptorTarget",
		&targetOptions, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( source == NULL || color == NULL ) {
		return false;
	}
	idRenderTexture target( color, NULL );
	bool passed = true;
	for ( int frame = 0; frame < frames && passed; ++frame ) {
		passed = VK_GuiExecutor_BeginFrame() && target.MakeCurrent()
			&& vkExec.numRetiredSets[vkExec.frameSlot] == 0;
		const VkPipeline pipeline = passed
			? VK_GuiExecutor_GetPipeline( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO ) : VK_NULL_HANDLE;
		passed = passed && pipeline != VK_NULL_HANDLE;
		idDrawVert vertices[3] = {};
		vertices[0].xyz.Set( -1, -1, 0.5f );
		vertices[1].xyz.Set( 3, -1, 0.5f );
		vertices[2].xyz.Set( -1, 3, 0.5f );
		passed = passed && VK_Exec_BindTransientVertices( vkExec.cmd, vertices, sizeof( vertices ) );
		if ( passed ) {
			const float clear[4] = {};
			VK_Exec_ClearRenderTarget( true, false, 1.0f, clear );
			VkViewport viewport = { 0, 0, (float)count, 1, 0, 1 };
			vkCmdSetViewport( vkExec.cmd, 0, 1, &viewport );
			vkCmdSetDepthTestEnable( vkExec.cmd, VK_FALSE );
			vkCmdSetDepthWriteEnable( vkExec.cmd, VK_FALSE );
			vkCmdSetCullMode( vkExec.cmd, VK_CULL_MODE_NONE );
			vkCmdSetStencilTestEnable( vkExec.cmd, VK_FALSE );
			vkCmdBindPipeline( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
			vkGuiPushConstants_t push = {};
			push.mvp[0] = push.mvp[5] = push.mvp[10] = push.mvp[15] = 1;
			push.stageColor[0] = push.stageColor[1] = push.stageColor[2] = push.stageColor[3] = 1;
			vkCmdPushConstants( vkExec.cmd, vkExec.pipelineLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
		}
		for ( int i = 0; i < count && passed; ++i ) {
			const byte texel[4] = { (byte)( ( ( i + frame ) & 1 ) ? 255 : 0 ),
				(byte)( ( ( i + frame ) & 2 ) ? 255 : 0 ),
				(byte)( ( ( i + frame ) & 4 ) ? 255 : 0 ), 255 };
			source->AllocImage( sourceOptions, TF_NEAREST, TR_CLAMP );
			source->SubImageUpload( 0, 0, 0, 0, 1, 1, texel );
			const VkDescriptorSet set = VK_GuiExecutor_GetImageDescriptor( source->GetDeviceHandle() );
			passed = set != VK_NULL_HANDLE;
			if ( passed ) {
				VkRect2D scissor = { { i, 0 }, { 1, 1 } };
				vkCmdSetScissor( vkExec.cmd, 0, 1, &scissor );
				vkCmdBindDescriptorSets( vkExec.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
					vkExec.pipelineLayout, 0, 1, &set, 0, NULL );
				vkCmdDraw( vkExec.cmd, 3, 1, 0, 0 );
			}
		}
		idList<float> pixels;
		passed = passed && vkExec.numRetiredSets[vkExec.frameSlot] >= count - 1
			&& VK_Exec_TestReadFloatImage( color, pixels ) && pixels.Num() == count * 4;
		for ( int i = 0; i < count && passed; ++i ) {
			for ( int c = 0; c < 4 && passed; ++c ) {
				const float expected = c == 3 || ( ( i + frame ) & ( 1 << c ) ) ? 1.0f : 0.0f;
				passed = pixels[i * 4 + c] == expected;
			}
		}
	}
	if ( vkExec.frameOpen ) {
		(void)VK_Exec_SetRenderTarget( NULL );
		(void)VK_GuiExecutor_EndFrameAndPresent();
	}
	source->PurgeImage();
	color->PurgeImage();
	common->Printf( "Vulkan descriptor retirement self-test %s (%d generations/frame, %d frames, exact readback)\n",
		passed ? "passed" : "FAILED", count, frames );
	return passed;
}

void R_RendererVulkanRenderTargetsSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	const bool passed = vkCtx.initialized && VK_GuiExecutor_BeginFrame()
			&& VK_Exec_TestCubeTargets( false, false ) && VK_Exec_TestCubeTargets( true, false )
			&& VK_Exec_TestCubeTargets( false, true ) && VK_Exec_TestCubeTargets( true, true )
			&& VK_Exec_TestCubeTargets( true, true, 4 ) && VK_Exec_TestTargetRetirement() && VK_Exec_TestMRT()
			&& VK_Exec_TestColorResolve()
			&& VK_Exec_TestPBREmissionStorage( 0 ) && VK_Exec_TestPBREmissionStorage( 4 )
			&& VK_Exec_TestScratchReload( 0 ) && VK_Exec_TestScratchReload( 4 )
			&& VK_Exec_TestDescriptorRetirement()
			&& VK_ProbeSource_RunSelfTest();
	if ( passed ) {
		common->Printf( "Vulkan render-target self-test passed (66 face captures, color/depth and depth-only draws, resolve, resize, retirement and invalid-face checks)\n" );
	} else {
		common->Warning( "Vulkan render-target self-test failed" );
	}
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
