// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan interaction pass (Phase F1,
	docs/dev/archive/2026-10-18/plans/2026-07-19-vulkan-phase-f.md) + stencil shadow volumes
	(Phase G1, docs/dev/archive/2026-10-18/plans/2026-07-20-vulkan-phase-g.md) + fog and
	blend lights (Phase G2, same plan doc).

	Per-light bump/diffuse/specular interactions for every view light,
	drawn between the depth fill and the ambient walks. Lights the
	shadow-map path (Phase F2) admits keep the receiver pipelines; every
	OTHER light that carries shadow surfs stamps stencil volumes and draws
	its interactions under the GEQUAL/128 exit contract — with the retail
	default r_useShadowMap 0 that is EVERY shadow-casting light.

	GL-free ports from TUs excluded from the vk module build:
	- RB_ARB2_DrawInteractions light loop (draw_arb2.cpp:11458-11666):
	  skip fog/blend/empty lights; opaque interactions (local then global)
	  additive at depth EQUAL with writes off; translucent at depth LESS.
	- The stencil-path per-light block (draw_arb2.cpp:11599-11649):
	  scissored stencil clear to 128, then globalShadows →
	  localInteractions → localShadows → globalInteractions (stencil
	  ownership: noSelfShadow receivers are lit before the local volumes
	  join), translucent GEQUAL under r_stencilTranslucentShadows.
	- RB_StencilShadowPass + RB_T_Shadow (draw_common.cpp:7194-7444):
	  two-sided single-pass wrap-op sequences, the per-surface
	  index-count/external selection ladder, the GEQUAL/128/KEEP exit.
	- RB_CreateSingleDrawInteractionsFiltered decomposition walk +
	  R_SetDrawInteraction + RB_SubmittInteraction (tr_render.cpp:782-1033):
	  light-stage × surface-stage pairing into drawInteraction_t, with the
	  r_skipBump/Diffuse/Specular substitutions and the both-black skip.
	- RB_DetermineLightScale (tr_render.cpp:675-726).
	- RB_BakeTextureMatrixIntoTexgen (draw_common.cpp:4365-4400).
	- RB_STD_FogAllLights + RB_FogPass + RB_T_BasicFog (draw_common.cpp:
	  7593-7816): fog and blend lights draw AFTER the pre-fog ambient walk
	  (RB_STD_DrawView:9806), stencil disabled for the whole pass; fog =
	  eye-depth/fog-plane texgen over the light's interaction chains at
	  depth EQUAL plus the frustumTris cap at LEQUAL back-sided.
	- RB_BlendLight + RB_T_BlendLight (draw_common.cpp:7462-7582): the
	  light-shader stage walk projecting lightProject S/T/Q + falloff,
	  per-stage blend bits and RGBA color.

	Per-draw data rides the shared 128B push block (MVP + vertex-color
	packing + ambient direction; the volume pipeline reuses it for MVP +
	local light origin); everything else streams through the executor's
	dynamic uniform ring as a std140 block on set 6. The six texture slots
	bind cached per-image single-sampler sets (0=specular table, 1=bump,
	2=falloff, 3=light projection, 4=diffuse, 5=specular).

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"
#include "../BlueNoiseCore.h"
#include "../Model_local.h"
#include "../CelShading.h"
#include "../ClassicInteractionDomain.h"
#include "../ClassicFogBlendDomain.h"
#include "../MaterialResourceTable.h"
#include "../ModernSpecularProbeAtlas.h"
#include "../PBREnvironment.h"
#include "../PBRNativeContract.h"

extern idCVar r_vkShadowFallbackTest;
extern idCVar r_vkPBRSpecularAA;

// How a projected receiver compares each filter tap (ShadowBlock.filterParams.w):
// 0 the nearest raw depth, 1 the hardware comparison sampler, 2 raw depths
// weighted bilinearly in the shader. PCSS-lite reads raw depths for its
// blocker search, so it cannot use the comparison sampler, and until November
// 2026 it compared every tap against one texel: nine taps, ten grey levels,
// the grain turning with the texel. OpenGL 2.1 can do no better, since a
// texture there has one compare mode. Vulkan weights the four texels itself.
// r_vkShadowBilinearPCSS 0 restores the nearest compare, which is the picture
// OpenGL draws.
static idCVar r_vkShadowBilinearPCSS( "r_vkShadowBilinearPCSS", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE,
	"filter each PCSS-lite tap of a projected shadow bilinearly (0 = compare against the nearest texel, as OpenGL does)" );

static float VK_Inter_ProjectedTapCompare( const bool hardwareCompare, const int filterMode ) {
	if ( filterMode == 2 ) {
		return r_vkShadowBilinearPCSS.GetBool() ? 2.0f : 0.0f;
	}
	return hardwareCompare ? 1.0f : 0.0f;
}

static float VK_Inter_ShadowBlueNoiseTemporalPhase( const viewDef_t *viewDef ) {
	return BlueNoiseCore_ShadowTemporalPhase(
		viewDef != NULL && viewDef->temporalJitterEnabled, backEnd.frameCount );
}

static idCVar r_vkPBRPrepareFailure( "r_vkPBRPrepareFailure", "0", CVAR_RENDERER | CVAR_INTEGER,
	"diagnostic PBR preparation failure: 0=off, 1-4=coverage pipeline/descriptor/uniform/geometry, 5-8=direct, 9-12=environment, 13=environment image", 0, 13 );
static idCVar r_vkPBRPrepareFailureAfter( "r_vkPBRPrepareFailureAfter", "0", CVAR_RENDERER | CVAR_INTEGER,
	"successful matching PBR preparation steps before the diagnostic failure in each view", 0, 256 );
static idCVar r_vkPBRBakedFailure( "r_vkPBRBakedFailure", "0", CVAR_RENDERER | CVAR_INTEGER,
	"baked view admission test: 1 grid, 2 descriptor, 3 uniform, 4 geometry, 5 pipeline", 0, 5 );
static idCVar r_vkPBRBakedFailureAfter( "r_vkPBRBakedFailureAfter", "0", CVAR_RENDERER | CVAR_INTEGER,
	"successfully prepared baked receivers before a diagnostic failure", 0, 4096 );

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
#include <cstdio>
#include <cmath>
#include "volk.h"

#include "VulkanDevice.h"
#include "vk_ExecutorHooks.h"
#include "vk_Image.h"
#include "vk_PBRProbes.h"
#include "vk_HDRScene.h"
#include "vk_MaterialPrograms.h"
#include "../RenderWorld_local.h"
#include <unordered_map>
bool VK_PostProcess_SSAOField( const viewDef_t *viewDef, idImage **image, bool *flip );
bool VK_LightGrid_PrepareModern( const viewDef_t *view, const drawSurf_t *surf,
    idImage *images[3], float params[7][4] );
void VK_PBR_PrepareBakedView( const viewDef_t *view );
bool VK_PBR_BakedViewReady( const viewDef_t *view );
bool VK_PBR_RetargetBakedView( const viewDef_t *view );
bool VK_PBR_BakedSurfaceOwned( const viewDef_t *view, const drawSurf_t *surf );
VkPipeline VK_Exec_BakedEnvironmentPipeline( bool probes );
VkPipelineLayout VK_Exec_BakedEnvironmentPipelineLayout();
VkDescriptorSet VK_Exec_BakedDescriptor( idImage * const images[3], VkDescriptorSet probes );
void VK_LightGrid_PrepareModernView( const viewDef_t *view );


#include "vk_ShadowMap.h"
#include "vk_RayTracing.h"
#include "../BlueNoiseCore.h"

// vk_GuiExecutor.cpp narrow accessors (vkExec stays file-static there)
bool VK_Exec_ActiveLowerOrigin();
VkFrontFace VK_Exec_CanonicalFrontFace();
VkCommandBuffer VK_Exec_ActiveCmd( void );
int VK_Exec_ActiveFrameSlot( void );
bool VK_Exec_BindTriGeometry( VkCommandBuffer cmd, int slot, const srfTriangles_t *tri );
bool VK_Exec_SharedInteractionGeometryCheckpoint( void );
void VK_Exec_SharedInteractionGeometryRestore( void );
void VK_Exec_SharedInteractionGeometryCommit( void );
bool VK_Exec_PrepareTriGeometry( VkCommandBuffer cmd, int slot,
	const srfTriangles_t *tri, int &vertexOffset, int &indexOffset );
bool VK_Exec_PrepareShadowGeometry( VkCommandBuffer cmd, int slot,
	const srfTriangles_t *tri, int &vertexOffset, int &indexOffset );
void VK_Exec_BindPreparedTriGeometry( VkCommandBuffer cmd, int slot,
	int vertexOffset, int indexOffset );
bool VK_Exec_BindShadowGeometry( VkCommandBuffer cmd, int slot, const srfTriangles_t *tri );
bool VK_Exec_BindRawShadowGeometry( VkCommandBuffer cmd, int slot,
		const shadowCache_t *verts, int numVerts,
		const glIndex_t *indexes, int numIndexes );
void VK_Exec_SetSurfScissor( VkCommandBuffer cmd, const viewDef_t *viewDef, const drawSurf_t *drawSurf, int fbHeight );
void VK_Exec_InvalidateScissorCache( void );
void VK_BuildSurfMVP( const viewDef_t *viewDef, const drawSurf_t *drawSurf, float outMvp[ 16 ] );
VkPipeline VK_Exec_InteractionPipeline( void );
VkPipelineLayout VK_Exec_InteractionPipelineLayout( void );
VkPipeline VK_Exec_ProbeEnvironmentPipeline( bool transparent );
VkPipelineLayout VK_Exec_ProbeEnvironmentPipelineLayout();
VkPipeline VK_Exec_ShadowInteractionPipeline( void );
VkPipeline VK_Exec_PointShadowInteractionPipeline( void );
VkPipelineLayout VK_Exec_ShadowInteractionPipelineLayout( void );
VkPipeline VK_Exec_PBRBlendInteractionPipeline( int shadowMode );
VkPipelineLayout VK_Exec_PBRBlendInteractionPipelineLayout( bool shadowed );
VkPipeline VK_Exec_PBRBlendProbeEnvironmentPipeline();
VkPipelineLayout VK_Exec_PBRBlendProbeEnvironmentPipelineLayout();
VkPipeline VK_Exec_PBRBlendBakedEnvironmentPipeline( bool probes );
VkPipelineLayout VK_Exec_PBRBlendBakedEnvironmentPipelineLayout();
VkDescriptorSet VK_Exec_PBRBlendDescriptor( idImage * const images[4] );
// source-alpha variants of the three above, for native ordered transparency
VkPipeline VK_Exec_TransparentInteractionPipeline( int shadowMode, bool composite );
VkPipeline VK_Exec_StencilShadowPipeline( void );
VkPipeline VK_Exec_StencilShadowDebugPipeline( bool lines );
VkPipelineLayout VK_Exec_BasePipelineLayout( void );
VkPipeline VK_Exec_FogPipeline( void );
VkPipeline VK_Exec_BlendLightPipeline( int stateBits );
VkPipelineLayout VK_Exec_FogBlendPipelineLayout( void );
VkDescriptorSet VK_Exec_ShadowDescriptorSet( void );
VkDescriptorSet VK_Exec_ImageDescriptor( unsigned int texnum, bool require2D );
VkDescriptorSet VK_Exec_InteractionUniformSet( void );
int VK_Exec_InteractionUniformAlloc( const void *data, int bytes );
int VK_Exec_InteractionUniformCheckpoint( void );
void VK_Exec_InteractionUniformRestore( int checkpoint );
bool VK_Exec_PBRDescriptorCheckpoint();
int VK_Exec_PBRDescriptorRestore();
void VK_Exec_PBRDescriptorCommit();
int VK_Exec_ShadowUniformAlloc( const void *data, int bytes );
int VK_Exec_ActiveFramebufferWidth( void );
int VK_Exec_ActiveFramebufferHeight( void );
bool VK_Exec_ActiveTargetHasStencil( void );
bool VK_Exec_SharedInteractionTargetReady( void );
void VK_FixupClipSpaceZ( float dst[ 16 ], const float src[ 16 ] );
bool VK_LightGrid_SurfaceRequestsBakedDiffuse( const viewDef_t *viewDef, const drawSurf_t *surf );

/*
====================
Per-draw GPU blocks
====================
*/

// mirror of the shared 128B push block ({mat4; vec4 a,b,c,d}):
// a = (vertexColorModulate, vertexColorAdd, ambientLight, unused),
// b = tangent-space ambient light direction (cube-quantized),
// c = parallax for classic draws; data-layout bits and normal encoding for PBR,
// d = native PBR mode, metallic scalar, roughness scalar, normal scale
typedef struct vkInteractionPush_s {
	float			mvp[ 16 ];
	float			a[ 4 ];
	float			b[ 4 ];
	float			c[ 4 ];
	float			d[ 4 ];
} vkInteractionPush_t;

// std140 mirror of the set-6 InteractionBlock (16 vec4 = 256 bytes, the
// whole ring slice)
typedef struct vkInteractionBlock_s {
	float			localLightOrigin[ 4 ];
	float			localViewOrigin[ 4 ];
	float			lightProjectionS[ 4 ];
	float			lightProjectionT[ 4 ];
	float			lightProjectionQ[ 4 ];
	float			lightFalloffS[ 4 ];
	float			bumpMatrixS[ 4 ];
	float			bumpMatrixT[ 4 ];
	float			diffuseMatrixS[ 4 ];
	float			diffuseMatrixT[ 4 ];
	float			specularMatrixS[ 4 ];
	float			specularMatrixT[ 4 ];
	float			diffuseColor[ 4 ];
	float			specularColor[ 4 ];
	float			flatDiffuseParams[ 4 ];
	float			celParams[ 4 ];		// RB_SetCelInteractionUniform; zero = no banding
} vkInteractionBlock_t;

// std140 mirror of the projected set-7 ShadowBlock (32 vec4, filling its
// 512B ring slice). Every cascade row is localized per receiver space; the
// atlas rects already include the ownership block origin and the Vulkan
// inverted-v tile convention.
typedef struct vkShadowBlock_s {
	float			shadowRow0[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];
	float			shadowRow1[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];
	float			shadowRow2[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];
	float			shadowRow3[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];
	float			atlasRects[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];
	float			splitDepths[ 4 ];
	float			cascadeBiasScale[ 4 ];
	float			texelDepthStep[ 4 ];	// R_ShadowMapProjectedTexelDepthSteps
	float			normalOffsetWorld[ 4 ];
	float			viewDepthRow[ 4 ];	// -modelView row 2
	float			biasParams[ 4 ];	// x: constant, y: normal, z: cascade blend, w: cascade count
	float			texelSize[ 4 ];		// x,y: 1 / atlas dimensions, z: r_shadowMapTexelBiasScale
	float			filterParams[ 4 ];	// x: radius, y: taps, z: mode, w: hardware compare
	float			pcssParams[ 4 ];	// x: light radius, y: max radius, z: effective radius, w: receiver-plane bias (0 or 1) + sun penumbra tangent (VK_Inter_PcssFlagAndSun)
	float			debugParams[ 4 ];	// x: debug mode, y: fallback reason, zw: PCSS ownership UV offset
	float			momentAtlas[ 4 ];	// translucent moments: depth->moment UV scale (0 = none), bias u, v, 1 / moment atlas size
	float			momentParams[ 4 ];	// x: density, y: min variance, z: bleed reduction, w: filter radius
} vkShadowBlock_t;

// The block is full, so the last PCSS slot carries two things: the
// receiver-plane bias flag as its whole part and, below it, the tangent of
// half a sun-like light's apparent diameter (0 for every other light), which
// the settings keep under SHADOWMAP_SUN_PENUMBRA_MAX_TAN. The receiver reads
// the flag as "> 0.5" and the tangent as what is left.
static float VK_Inter_PcssFlagAndSun( const bool receiverPlaneBias, const float sunPenumbraTan ) {
	return ( receiverPlaneBias ? 1.0f : 0.0f )
		+ idMath::ClampFloat( 0.0f, SHADOWMAP_SUN_PENUMBRA_MAX_TAN, sunPenumbraTan );
}

// r_shadowMapDebugMode reaches both receiver shaders through the shadow ABI
// (glprogs uShadowDebugMode parity). Vulkan admits shadow maps per light
// rather than per receiver surface, so every receiver that reaches a shadowed
// pipeline is eligible and its fallback reason is 0; the shader keeps the
// whole reason ladder so the two backends read alike if that ever changes.
static float VK_ShadowMap_DebugModeValue( void ) {
	return (float)idMath::ClampInt( 0, SHADOWMAP_DEBUGMODE_COUNT - 1,
			r_shadowMapDebugMode.GetInteger() );
}

// std140 mirror of the point variant's set-7 ShadowBlock (Phase F2b,
// 10 vec4 = 160 bytes; rewritten per space — the rows are the model matrix)
typedef struct vkPointShadowBlock_s {
	float			modelRow0[ 4 ];		// model -> world matrix rows
	float			modelRow1[ 4 ];
	float			modelRow2[ 4 ];
	float			lightOriginFar[ 4 ];	// xyz: world light origin, w: far envelope
	float			biasParams[ 4 ];	// x: constant bias, y: normal bias, z: texel depth bias, w: per-distance normal-offset factor
	float			filterParams[ 4 ];	// x: radius, y: taps, z: mode, w: cube texel scale
	float			samplingParams[ 4 ];	// x: hardware compare enabled
	float			debugParams[ 4 ];	// x: r_shadowMapDebugMode, y: receiver fallback reason
	float			momentRect[ 4 ];	// translucent moments: face block origin u, v, face tile UV size (0 = none), 1 / moment atlas size
	float			momentParams[ 4 ];	// x: density, y: min variance, z: bleed reduction, w: filter radius
} vkPointShadowBlock_t;

// VK_Exec_ShadowUniformAlloc rejects anything past its 512-byte ring
// slice, which the projected block now fills exactly. Growing it further
// needs a larger slice, not just a bigger struct.
static_assert( sizeof( vkShadowBlock_t ) == 512,
		"projected shadow std140 block must remain 32 vec4s" );
static_assert( sizeof( vkPointShadowBlock_t ) == 160,
		"point shadow std140 block must remain 10 vec4s" );
static_assert( sizeof( vkInteractionBlock_t ) == 256,
		"interaction std140 block must remain 16 vec4s" );
static_assert( sizeof( vkShadowBlock_t ) <= 512 &&
		sizeof( vkPointShadowBlock_t ) <= 512,
		"set-7 shadow blocks must fit the fixed 512-byte descriptor range" );

// std140 mirror of the fog/blend set-2 BlendLightBlock (5 vec4 = 80 bytes,
// inside the 256B ring slice; rewritten per space — the planes are
// model-local — and per light stage for the color)
typedef struct vkBlendLightBlock_s {
	float			lightProjectS[ 4 ];
	float			lightProjectT[ 4 ];
	float			lightProjectQ[ 4 ];
	float			lightFalloffS[ 4 ];
	float			color[ 4 ];
} vkBlendLightBlock_t;

// per-view pass state (space/depth-range tracking mirrors the Draw3DView
// walks; reset per VK_Interactions_DrawLights / VK_Fog_DrawAllLights call)
typedef struct vkInterPass_s {
	const viewDef_t *	viewDef;
	VkCommandBuffer		cmd;
	int					slot;
	int					fbWidth;
	int					fbHeight;
	VkViewport			viewport;
	VkPipelineLayout	layout;
	VkDescriptorSet		specTableSet;
	const viewEntity_t *currentSpace;
	bool				currentSpaceIsWorldArea;
	bool				weaponDepthRange;
	float				mvp[ 16 ];
	float				ambientDir[ 3 ];
	int					lightCount;
	int					drawCount;
	int					nativePBRDrawCount;
	VkDescriptorSet		lastImageSets[ 6 ];	// sets 0-5 as last bound by VK_DrawSingleInteractionMode
	bool				imageSetsValid;		// lastImageSets mirror live bindings on cmd
	VkCullModeFlags		lastCullMode;
	bool				cullModeValid;
	unsigned int		lastLightFalloffHandle;
	VkDescriptorSet		lastLightFalloffSet;
	unsigned int		lastLightImageHandle;
	VkDescriptorSet		lastLightImageSet;
	bool				interactionDepthBoundsAllowed;
	bool				interactionDepthBoundsActive;
	bool				interactionDepthBoundsSet;
	float				lightDepthMin;
	float				lightDepthMax;

	// Phase F2a/F2b shadow-map receivers
	bool				shadowPassPrepared;	// shadow maps rendered for this view
	VkPipeline			pipelineUnshadowed;
	VkPipeline			pipelineShadowed;		// projected receiver (atlas)
	VkPipeline			pipelinePointShadowed;	// point receiver (cube)
	VkPipelineLayout	layoutShadowed;
	VkDescriptorSet		shadowSetAtlas;		// the executor's atlas set (projected lights)
	VkDescriptorSet		shadowSet;			// active light's set-7 set (atlas or cube)
	int					shadowMode;			// 0 = unshadowed, 1 = projected, 2 = point
	bool				shadowActive;		// a shadow pipeline is bound
	const vkShadowLightState_t *shadowState;	// current light's shadow state (shadowActive only)
	const vkShadowPassState_t *shadowPassState;	// active LOCAL/GLOBAL resource state
	vkPointShadowBlock_t cachedPointShadowBlock;	// light-constant point shadow params cached per light pass
	vkShadowBlock_t		cachedProjectedShadowBlock;	// light-constant projected shadow params cached per light pass
	int					cachedProjectedCascadeCount;
	bool				cachedShadowBlockValid;
	int					shadowSliceOffset;	// ring offset of the current space's shadow block, -1 = unset
	int					shadowLightCount;
	int					shadowDrawCount;
	int					elidedLightCount;	// diagnostic count; conservative VK policy expects zero

	// Phase G1 stencil shadow volumes
	VkPipeline			pipelineStencilShadow;	// vec4 volume stream, color writes off
	VkPipelineLayout	layoutStencilShadow;	// the base 128B-push layout
	int					stencilLightCount;		// lights that took the stencil path
	int					authoredStencilChains;	// mapped receiver chains with deferred authored draws
	int					volumeDrawCount;		// volume draws (preload + z-pass)
	int					volumePreloadCount;		// z-fail preload draws (internal volumes)
	int					volumeSkipCount;		// prim-batch / cache-less shadow surfs skipped

	// Phase G2 fog/blend lights (a separate pass invocation between the
	// two ambient walks; reuses the space/viewport tracking above)
	VkPipeline			pipelineFog;
	VkPipelineLayout	layoutFogBlend;
	const float *		blendTextureMatrix;	// current blend stage's texture matrix, NULL = none
	int					blendSliceOffset;	// ring offset of the current space's blend block, -1 = unset
	float				fogColor[ 4 ];		// current fog light's stage-0 color (alpha pinned 1)
	float				blendColor[ 4 ];	// current blend stage's RGBA color
	int					fogLightCount;
	int					blendLightCount;
	int					fogDrawCount;
	int					blendDrawCount;
	int					fogSkipCount;		// prim-batch / cache-less fog+blend surfs skipped
	bool				enhancedChain;		// r_enhancedMaterials owns the current light chain

	// RT-03 hybrid ray-traced shadows (set 7 = RT scene set, shadowMode = 3)
	bool				rtShadowsActive;
	bool				rtLocalReceiver;
	VkPipeline			pipelineRTShadowed;
	VkPipelineLayout	layoutRTShadowed;
	VkDescriptorSet		rtSceneSet;
	const viewLight_t *	rtCachedLight;
	const viewEntity_t *rtCachedSpace;
	uint32_t			rtCachedExcludeId;
	bool				rtCachedLocalReceiver;
	int					rtCachedSliceOffset;
} vkInterPass_t;

static vkInterPass_t interPass;

// This decision belongs to the whole view, including the post-fog material
// walk. interPass is reset when the fog/blend pass borrows its draw state.
static struct {
	const viewDef_t *viewDef;
	bool admitted;
	bool preparing;
	bool ready;
	bool failed;
	int requiredAtLeast;
	int faultVisits;
	int preparedRecords;
	int restoredUniformBytes;
	int restoredDescriptors;
	const char *reason;
} vkPBRTransparentView;

static void VK_PBRTransparentResetView( const viewDef_t *viewDef );
static bool VK_PBRTransparentMaterialAdmitted( const drawSurf_t *surf );

static bool VK_PBRPrepareFailed( const char *reason ) {
	if ( vkPBRTransparentView.preparing && !vkPBRTransparentView.failed ) {
		vkPBRTransparentView.failed = true;
		vkPBRTransparentView.reason = reason;
	}
	return false;
}

static bool VK_PBRPrepareFault( int step ) {
	return vkPBRTransparentView.preparing && r_vkPBRPrepareFailure.GetInteger() == step
		&& vkPBRTransparentView.faultVisits++ >= r_vkPBRPrepareFailureAfter.GetInteger();
}

/*
===============================================================================

	Shared fixed-classic interaction consumer

	The backend-neutral domain has already evaluated light and material stages.
	Vulkan only validates device resources, retains geometry/ring offsets, and
	submits those sealed values.  The established VK_Interactions_DrawLights
	walker below remains the complete shadow/custom/failure rollback.

===============================================================================
*/

enum vkClassicInteractionRejectDetail_t {
	VK_CLASSIC_INTERACTION_REJECT_VIEW = 1,
	VK_CLASSIC_INTERACTION_REJECT_COUNTS,
	VK_CLASSIC_INTERACTION_REJECT_OFFSCREEN_TARGET,
	VK_CLASSIC_INTERACTION_REJECT_RENDER_SCOPE,
	VK_CLASSIC_INTERACTION_REJECT_PIPELINE,
	VK_CLASSIC_INTERACTION_REJECT_SHADOW_MODE,
	VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE,
	VK_CLASSIC_INTERACTION_REJECT_SHADOW_GEOMETRY,
	VK_CLASSIC_INTERACTION_REJECT_STATE,
	VK_CLASSIC_INTERACTION_REJECT_SCISSOR,
	VK_CLASSIC_INTERACTION_REJECT_GEOMETRY,
	VK_CLASSIC_INTERACTION_REJECT_TEXTURE,
	VK_CLASSIC_INTERACTION_REJECT_UNIFORM
};

typedef struct vkClassicInteractionDrawPlan_s {
	const classicInteractionDomainPrimitive_t *primitive;
	int			vertexOffset;
	int			indexOffset;
	VkRect2D		scissor;
	VkCullModeFlags	cullMode;
	VkCompareOp		depthCompare;
	VkDescriptorSet	sets[ 8 ];
	vkInteractionBlock_t	block;
	vkShadowBlock_t	projectedShadowBlock;
	vkPointShadowBlock_t	pointShadowBlock;
	vkInteractionPush_t	push;
	int			uniformOffset;
	int			shadowUniformOffset;
	int			mappedShadowMode;	// 0 none, 1 projected, 2 point
} vkClassicInteractionDrawPlan_t;

typedef struct vkClassicInteractionShadowPlan_s {
	const classicInteractionDomainShadowCaster_t *caster;
	int			vertexOffset;
	int			indexOffset;
	VkRect2D		scissor;
	vkInteractionPush_t	push;
} vkClassicInteractionShadowPlan_t;

typedef struct vkClassicInteractionLightPlan_s {
	const classicInteractionDomainLight_t *light;
	int			firstDraw[ CLASSIC_INTERACTION_RECEIVER_COUNT ];
	int			drawCount[ CLASSIC_INTERACTION_RECEIVER_COUNT ];
	int			firstShadow[ CLASSIC_INTERACTION_SHADOW_CHAIN_COUNT ];
	int			shadowCount[ CLASSIC_INTERACTION_SHADOW_CHAIN_COUNT ];
	VkRect2D		clearRect;
} vkClassicInteractionLightPlan_t;

typedef struct vkClassicInteractionPreparedView_s {
	const classicInteractionDomainView_t *view;
	const viewDef_t		*viewDef;
	VkCommandBuffer		cmd;
	VkPipeline		pipeline;
	VkPipelineLayout	layout;
	VkPipeline		shadowPipeline;
	VkPipelineLayout	shadowLayout;
	VkPipeline		projectedInteractionPipeline;
	VkPipeline		pointInteractionPipeline;
	VkPipelineLayout	mappedInteractionLayout;
	VkDescriptorSet		atlasSet;
	VkViewport		viewport;
	int			frameSlot;
	int			framebufferWidth;
	int			framebufferHeight;
	int			drawPlanCount;
	int			noopPrimitiveCount;
	int			lightPlanCount;
	int			shadowPlanCount;
	int			noopShadowCasterCount;
	int			logicalVolumeDrawCount;
	int			preloadVolumeDrawCount;
	int			submittedDraws;
	int			submittedShadowCasters;
	int			submittedLogicalVolumeDraws;
	int			submittedPreloadVolumeDraws;
	int			uniformCheckpoint;
	VkPipeline		boundPipeline;	// last pipeline bound in the owned-view walk; skips redundant same-pipeline binds
	bool			ready;
	bool			committed;
	vkClassicInteractionDrawPlan_t draws[ CLASSIC_INTERACTION_DOMAIN_MAX_PRIMITIVES ];
	vkClassicInteractionShadowPlan_t shadows[
		CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_CASTERS ];
	vkClassicInteractionLightPlan_t lights[
		CLASSIC_INTERACTION_DOMAIN_MAX_LIGHTS ];
} vkClassicInteractionPreparedView_t;

static vkClassicInteractionPreparedView_t vkClassicInteractionPrepared;

static bool VK_ClassicInteraction_Fail( const viewDef_t *viewDef,
		classicInteractionDomainFailure_t failure, int detail ) {
	VK_ShadowMap_AbortClassicInteractionView(
		vkClassicInteractionPrepared.view );
	if ( vkClassicInteractionPrepared.uniformCheckpoint >= 0 ) {
		VK_Exec_InteractionUniformRestore(
			vkClassicInteractionPrepared.uniformCheckpoint );
	}
	// Safe before a checkpoint exists and mandatory after any speculative
	// geometry upload: classic fallback must see its original ring and memos.
	VK_Exec_SharedInteractionGeometryRestore();
	R_ClassicInteractionDomain_RecordBackendFallback( viewDef,
		CLASSIC_INTERACTION_BACKEND_VULKAN,
		failure == CLASSIC_INTERACTION_FAILURE_NONE
			? CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED : failure,
		detail );
	memset( &vkClassicInteractionPrepared, 0,
		offsetof( vkClassicInteractionPreparedView_t, draws ) );
	vkClassicInteractionPrepared.uniformCheckpoint = -1;
	return false;
}

static bool VK_ClassicInteraction_FloatsFinite( const float *values, int count ) {
	if ( values == NULL || count < 0 ) {
		return false;
	}
	for ( int i = 0; i < count; ++i ) {
		if ( !std::isfinite( values[i] ) ) {
			return false;
		}
	}
	return true;
}

static bool VK_ClassicInteraction_VolumeMode(
		classicInteractionDomainShadowMode_t mode ) {
	return mode == CLASSIC_INTERACTION_SHADOW_STENCIL
		|| mode == CLASSIC_INTERACTION_SHADOW_HYBRID;
}

static bool VK_ClassicInteraction_MapCull( rendererCullMode_t cull,
		VkCullModeFlags &mode ) {
	switch ( cull ) {
	case RENDERER_CULL_NONE:
		mode = VK_CULL_MODE_NONE;
		return true;
	case RENDERER_CULL_FRONT:
		mode = VK_CULL_MODE_FRONT_BIT;
		return true;
	case RENDERER_CULL_BACK:
		mode = VK_CULL_MODE_BACK_BIT;
		return true;
	default:
		return false;
	}
}

static bool VK_ClassicInteraction_BuildScissorBounds(
		const classicInteractionDomainView_t &view,
		int requestedX1, int requestedY1, int requestedX2, int requestedY2,
		int framebufferWidth, int framebufferHeight, VkRect2D &scissor ) {
	const int viewportWidth = view.viewportX2 - view.viewportX1 + 1;
	const int viewportHeight = view.viewportY2 - view.viewportY1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0
			|| framebufferWidth <= 0 || framebufferHeight <= 0 ) {
		return false;
	}

	if ( requestedX2 < requestedX1 || requestedY2 < requestedY1 ) {
		return false;
	}

	int x0 = Max( view.viewportX1, view.viewportX1 + requestedX1 );
	int x1 = Min( view.viewportX1 + viewportWidth,
		view.viewportX1 + requestedX2 + 1 );
	int y0GL = Max( view.viewportY1, view.viewportY1 + requestedY1 );
	int y1GL = Min( view.viewportY1 + viewportHeight,
		view.viewportY1 + requestedY2 + 1 );
	x0 = Max( 0, x0 );
	x1 = Min( framebufferWidth, x1 );
	y0GL = Max( 0, y0GL );
	y1GL = Min( framebufferHeight, y1GL );
	if ( x1 <= x0 || y1GL <= y0GL ) {
		return false;
	}

	scissor.offset.x = x0;
	scissor.offset.y = VK_Exec_ActiveLowerOrigin() ? y0GL : framebufferHeight - y1GL;
	scissor.extent.width = static_cast<uint32_t>( x1 - x0 );
	scissor.extent.height = static_cast<uint32_t>( y1GL - y0GL );
	return true;
}

static bool VK_ClassicInteraction_BuildScissor(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainPrimitive_t &primitive,
		int framebufferWidth, int framebufferHeight, VkRect2D &scissor ) {
	return VK_ClassicInteraction_BuildScissorBounds( view,
		view.useScissor ? primitive.scissorX1 : view.scissorX1,
		view.useScissor ? primitive.scissorY1 : view.scissorY1,
		view.useScissor ? primitive.scissorX2 : view.scissorX2,
		view.useScissor ? primitive.scissorY2 : view.scissorY2,
		framebufferWidth, framebufferHeight, scissor );
}

static bool VK_ClassicInteraction_BuildShadowScissor(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainShadowCaster_t &caster,
		int framebufferWidth, int framebufferHeight, VkRect2D &scissor ) {
	return VK_ClassicInteraction_BuildScissorBounds( view,
		view.useScissor ? caster.scissorX1 : view.scissorX1,
		view.useScissor ? caster.scissorY1 : view.scissorY1,
		view.useScissor ? caster.scissorX2 : view.scissorX2,
		view.useScissor ? caster.scissorY2 : view.scissorY2,
		framebufferWidth, framebufferHeight, scissor );
}

static bool VK_ClassicInteraction_BuildLightClearRect(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainLight_t &light,
		int framebufferWidth, int framebufferHeight, VkRect2D &scissor ) {
	return VK_ClassicInteraction_BuildScissorBounds( view,
		view.useScissor ? light.scissorX1 : view.scissorX1,
		view.useScissor ? light.scissorY1 : view.scissorY1,
		view.useScissor ? light.scissorX2 : view.scissorX2,
		view.useScissor ? light.scissorY2 : view.scissorY2,
		framebufferWidth, framebufferHeight, scissor );
}

static bool VK_ClassicInteraction_ResolveDescriptor( std::uint64_t resourceId,
		VkDescriptorSet &descriptor ) {
	descriptor = VK_NULL_HANDLE;
	const classicInteractionDomainTexture_t *texture =
		R_ClassicInteractionDomain_ResolveTexture( resourceId );
	if ( texture == NULL || texture->textureResourceId != resourceId
			|| texture->image == NULL || !texture->loaded
			|| texture->defaulted || texture->mutableImage
			|| texture->textureHandle == 0xFFFFFFFFu /* TEXTURE_NOT_LOADED */
			|| !texture->image->IsLoaded()
			|| texture->image->IsDefaulted()
			|| texture->textureHandle
				!= const_cast<idImage *>( texture->image )->GetDeviceHandle()
			|| texture->filter != texture->image->GetFilter()
			|| texture->repeat != texture->image->GetRepeat()
			|| texture->storageGeneration
				!= texture->image->GetStorageGeneration() ) {
		return false;
	}
	descriptor = VK_Exec_ImageDescriptor( texture->textureHandle, true );
	return descriptor != VK_NULL_HANDLE;
}

static bool VK_ClassicInteraction_ValidatePrimitive(
		const classicInteractionDomainPrimitive_t &primitive,
		VkCullModeFlags &cullMode, VkCompareOp &depthCompare ) {
	if ( primitive.disposition != CLASSIC_INTERACTION_PRIMITIVE_DRAW
			|| primitive.legacyDrawSurf == NULL
			|| primitive.legacyDrawSurf->geo == NULL
			|| primitive.legacyDrawSurf->geo->ambientCache == NULL
			|| primitive.vertexCount <= 0 || primitive.indexCount <= 0
			|| primitive.firstIndex != 0 || primitive.vertexOffset != 0
			|| primitive.legacyDrawSurf->geo->numVerts != primitive.vertexCount
			|| primitive.legacyDrawSurf->geo->numIndexes != primitive.indexCount
			|| ( primitive.legacyDrawSurf->geo->indexes == NULL
				&& primitive.legacyDrawSurf->geo->indexCache == NULL )
			|| primitive.lightImageResourceId == 0
			|| primitive.lightFalloffImageResourceId == 0
			|| primitive.bumpImageResourceId == 0
			|| primitive.diffuseImageResourceId == 0
			|| primitive.specularImageResourceId == 0
			|| primitive.vertexColor < RENDERER_VERTEX_COLOR_IGNORE
			|| primitive.vertexColor > RENDERER_VERTEX_COLOR_INVERSE_MODULATE
			|| !primitive.blend.enabled
			|| primitive.blend.sourceColor != RENDERER_BLEND_ONE
			|| primitive.blend.destinationColor != RENDERER_BLEND_ONE
			|| primitive.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| primitive.blend.sourceAlpha != RENDERER_BLEND_ONE
			|| primitive.blend.destinationAlpha != RENDERER_BLEND_ONE
			|| primitive.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| !std::isfinite( primitive.polygonOffsetFactor )
			|| !std::isfinite( primitive.polygonOffsetUnits )
			|| !VK_ClassicInteraction_FloatsFinite( primitive.diffuseColor, 4 )
			|| !VK_ClassicInteraction_FloatsFinite( primitive.specularColor, 4 )
			|| !VK_ClassicInteraction_FloatsFinite( primitive.flatDiffuseParams, 4 )
			|| !VK_ClassicInteraction_FloatsFinite( primitive.localLightOrigin, 4 )
			|| !VK_ClassicInteraction_FloatsFinite( primitive.localViewOrigin, 4 )
			|| !VK_ClassicInteraction_FloatsFinite( &primitive.lightProjection[0][0], 16 )
			|| !VK_ClassicInteraction_FloatsFinite( &primitive.bumpMatrix[0][0], 8 )
			|| !VK_ClassicInteraction_FloatsFinite( &primitive.diffuseMatrix[0][0], 8 )
			|| !VK_ClassicInteraction_FloatsFinite( &primitive.specularMatrix[0][0], 8 )
			|| !VK_ClassicInteraction_FloatsFinite( primitive.modelViewMatrix, 16 )
			|| !VK_ClassicInteraction_MapCull( primitive.cull, cullMode ) ) {
		return false;
	}

	switch ( primitive.depth ) {
	case CLASSIC_INTERACTION_DEPTH_EQUAL:
		depthCompare = VK_COMPARE_OP_EQUAL;
		return true;
	case CLASSIC_INTERACTION_DEPTH_LESS_OR_EQUAL:
		depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
		return true;
	default:
		return false;
	}
}

static void VK_ClassicInteraction_BuildBlocks(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainPrimitive_t &primitive,
		vkClassicInteractionDrawPlan_t &plan ) {
	memset( &plan.block, 0, sizeof( plan.block ) );
	memcpy( plan.block.localLightOrigin, primitive.localLightOrigin,
		sizeof( plan.block.localLightOrigin ) );
	memcpy( plan.block.localViewOrigin, primitive.localViewOrigin,
		sizeof( plan.block.localViewOrigin ) );
	memcpy( plan.block.lightProjectionS, primitive.lightProjection[0],
		sizeof( plan.block.lightProjectionS ) );
	memcpy( plan.block.lightProjectionT, primitive.lightProjection[1],
		sizeof( plan.block.lightProjectionT ) );
	memcpy( plan.block.lightProjectionQ, primitive.lightProjection[2],
		sizeof( plan.block.lightProjectionQ ) );
	memcpy( plan.block.lightFalloffS, primitive.lightProjection[3],
		sizeof( plan.block.lightFalloffS ) );
	memcpy( plan.block.bumpMatrixS, primitive.bumpMatrix[0],
		sizeof( plan.block.bumpMatrixS ) );
	memcpy( plan.block.bumpMatrixT, primitive.bumpMatrix[1],
		sizeof( plan.block.bumpMatrixT ) );
	memcpy( plan.block.diffuseMatrixS, primitive.diffuseMatrix[0],
		sizeof( plan.block.diffuseMatrixS ) );
	memcpy( plan.block.diffuseMatrixT, primitive.diffuseMatrix[1],
		sizeof( plan.block.diffuseMatrixT ) );
	memcpy( plan.block.specularMatrixS, primitive.specularMatrix[0],
		sizeof( plan.block.specularMatrixS ) );
	memcpy( plan.block.specularMatrixT, primitive.specularMatrix[1],
		sizeof( plan.block.specularMatrixT ) );
	memcpy( plan.block.diffuseColor, primitive.diffuseColor,
		sizeof( plan.block.diffuseColor ) );
	memcpy( plan.block.specularColor, primitive.specularColor,
		sizeof( plan.block.specularColor ) );
	memcpy( plan.block.flatDiffuseParams, primitive.flatDiffuseParams,
		sizeof( plan.block.flatDiffuseParams ) );

	memset( &plan.push, 0, sizeof( plan.push ) );
	float mvpGL[16];
	myGlMultMatrix( primitive.modelViewMatrix, view.projectionMatrix, mvpGL );
	VK_FixupClipSpaceZ( plan.push.mvp, mvpGL );
	switch ( primitive.vertexColor ) {
	case RENDERER_VERTEX_COLOR_MODULATE:
		plan.push.a[0] = 1.0f;
		plan.push.a[1] = 0.0f;
		break;
	case RENDERER_VERTEX_COLOR_INVERSE_MODULATE:
		plan.push.a[0] = -1.0f;
		plan.push.a[1] = 1.0f;
		break;
	default:
		plan.push.a[0] = 0.0f;
		plan.push.a[1] = 1.0f;
		break;
	}
	plan.push.a[2] = primitive.ambientLight ? 1.0f : 0.0f;
	plan.push.b[0] = 1.0f;
	plan.push.b[1] =
		( (float)(byte)( 255 * tr.ambientLightVector[1] ) / 255.0f )
			* 2.0f - 1.0f;
	plan.push.b[2] =
		( (float)(byte)( 255 * tr.ambientLightVector[2] ) / 255.0f )
			* 2.0f - 1.0f;
}

static bool VK_ClassicInteraction_BuildMappedShadowBlock(
		const classicInteractionDomainPrimitive_t &primitive,
		const classicInteractionDomainShadowMapPass_t &mapPass,
		const vkShadowLightState_t &physicalLight,
		const vkShadowPassState_t &physicalPass,
		vkClassicInteractionDrawPlan_t &plan,
		VkDescriptorSet atlasSet ) {
	if ( !VK_ClassicInteraction_FloatsFinite( primitive.modelMatrix, 16 )
			|| !VK_ClassicInteraction_FloatsFinite(
				primitive.modelViewMatrix, 16 ) ) {
		return false;
	}

	if ( mapPass.lightClass == SHADOWMAP_LIGHT_POINT ) {
		if ( !physicalLight.pointLight || !mapPass.point.valid
				|| physicalPass.pointSet == VK_NULL_HANDLE ) {
			return false;
		}
		plan.mappedShadowMode = 2;
		plan.sets[ 7 ] = physicalPass.pointSet;
		vkPointShadowBlock_t &block = plan.pointShadowBlock;
		memset( &block, 0, sizeof( block ) );
		for ( int i = 0; i < 4; ++i ) {
			block.modelRow0[ i ] = primitive.modelMatrix[ i * 4 + 0 ];
			block.modelRow1[ i ] = primitive.modelMatrix[ i * 4 + 1 ];
			block.modelRow2[ i ] = primitive.modelMatrix[ i * 4 + 2 ];
		}
		memcpy( block.lightOriginFar, mapPass.point.lightOrigin,
			3 * sizeof( float ) );
		block.lightOriginFar[ 3 ] = mapPass.point.farDistance;
		block.biasParams[ 0 ] = mapPass.point.constantBias;
		block.biasParams[ 1 ] = mapPass.point.normalBias;
		block.biasParams[ 2 ] = mapPass.point.texelBiasScale
			/ static_cast<float>( Max( 1, mapPass.point.faceSize ) );
		block.biasParams[ 3 ] = 2.0f * mapPass.point.normalOffsetScale
			/ static_cast<float>( Max( 1, mapPass.point.faceSize ) );
		block.filterParams[ 0 ] = mapPass.point.filterRadius;
		block.filterParams[ 1 ] = static_cast<float>(
			mapPass.point.filterTaps );
		block.filterParams[ 2 ] = static_cast<float>(
			mapPass.point.filterMode );
		block.filterParams[ 3 ] = 2.0f
			/ static_cast<float>( Max( 1, mapPass.point.faceSize ) );
		block.samplingParams[ 0 ] = mapPass.point.depthCompare
			? 1.0f : 0.0f;
		block.samplingParams[ 1 ] = VK_Inter_ShadowBlueNoiseTemporalPhase( backEnd.viewDef );
		block.samplingParams[ 2 ] = mapPass.legacyViewLight != NULL
			? idMath::ClampFloat( 0.0f, 1.0f, mapPass.legacyViewLight->shadowMapFade ) : 0.0f;
		block.debugParams[ 0 ] = VK_ShadowMap_DebugModeValue();
		return true;
	}

	// The view's atlas, or the resident tile itself when the shadow pass left
	// an exact hit to be read where it lives, exactly as the classic receiver
	// binds it (VK_Inter_SelectShadowMode): sampling the same depth through
	// an atlas copy rounds the filtered lookups differently.
	const bool residentMap = physicalPass.residentSet != VK_NULL_HANDLE
		&& physicalPass.invMapSize > 0.0f;
	if ( physicalLight.pointLight
			|| ( !residentMap && atlasSet == VK_NULL_HANDLE )
			|| !mapPass.projected.state.valid ) {
		return false;
	}
	plan.mappedShadowMode = 1;
	plan.sets[ 7 ] = residentMap ? physicalPass.residentSet : atlasSet;
	vkShadowBlock_t &block = plan.projectedShadowBlock;
	memset( &block, 0, sizeof( block ) );
	const shadowMapProjectedLightState_t &projected =
		mapPass.projected.state;
	const int cascadeCount = idMath::ClampInt( 1,
		SHADOWMAP_PROJECTED_MAX_CASCADES, projected.cascadeCount );
	for ( int cascadeIndex = 0; cascadeIndex < cascadeCount;
			++cascadeIndex ) {
		idPlane localPlane;
		R_GlobalPlaneToLocal( primitive.modelMatrix,
			projected.clipPlanes[ cascadeIndex ][ 0 ], localPlane );
		memcpy( block.shadowRow0[ cascadeIndex ], localPlane.ToFloatPtr(),
			sizeof( block.shadowRow0[ 0 ] ) );
		R_GlobalPlaneToLocal( primitive.modelMatrix,
			projected.clipPlanes[ cascadeIndex ][ 1 ], localPlane );
		memcpy( block.shadowRow1[ cascadeIndex ], localPlane.ToFloatPtr(),
			sizeof( block.shadowRow1[ 0 ] ) );
		R_GlobalPlaneToLocal( primitive.modelMatrix,
			projected.clipPlanes[ cascadeIndex ][ 2 ], localPlane );
		memcpy( block.shadowRow2[ cascadeIndex ], localPlane.ToFloatPtr(),
			sizeof( block.shadowRow2[ 0 ] ) );
		R_GlobalPlaneToLocal( primitive.modelMatrix,
			projected.clipPlanes[ cascadeIndex ][ 3 ], localPlane );
		memcpy( block.shadowRow3[ cascadeIndex ], localPlane.ToFloatPtr(),
			sizeof( block.shadowRow3[ 0 ] ) );
	}
	memcpy( block.atlasRects, physicalPass.atlasRects,
		sizeof( block.atlasRects ) );
	memcpy( block.splitDepths, projected.splitDepths,
		sizeof( block.splitDepths ) );
	memcpy( block.cascadeBiasScale, projected.biasScale,
		sizeof( block.cascadeBiasScale ) );
	// The receiver rebuilds texelDepthBias as texelSize.z * step and also
	// scales the step by each filter tap's distance from the centre.
	R_ShadowMapProjectedTexelDepthSteps( projected, block.texelDepthStep );
	for ( int cascadeIndex = 0;
			cascadeIndex < SHADOWMAP_PROJECTED_MAX_CASCADES;
			++cascadeIndex ) {
		// < 0: per unit of the receiver's light depth (interaction_shadow.vert)
		block.normalOffsetWorld[ cascadeIndex ] =
			R_ShadowMapProjectedNormalOffsetWorld( projected, cascadeIndex,
				mapPass.projected.normalOffsetScale,
				mapPass.projected.distantNormalOffsetDepth );
	}
	block.viewDepthRow[ 0 ] = -primitive.modelViewMatrix[ 2 ];
	block.viewDepthRow[ 1 ] = -primitive.modelViewMatrix[ 6 ];
	block.viewDepthRow[ 2 ] = -primitive.modelViewMatrix[ 10 ];
	block.viewDepthRow[ 3 ] = -primitive.modelViewMatrix[ 14 ];
	block.biasParams[ 0 ] = mapPass.projected.constantBias;
	block.biasParams[ 1 ] = mapPass.projected.normalBias;
	block.biasParams[ 2 ] = mapPass.projected.cascadeBlend;
	block.biasParams[ 3 ] = static_cast<float>( cascadeCount );
	block.texelSize[ 0 ] = residentMap
		? physicalPass.invMapSize : physicalLight.invAtlasSize[ 0 ];
	block.texelSize[ 1 ] = residentMap
		? physicalPass.invMapSize : physicalLight.invAtlasSize[ 1 ];
	block.texelSize[ 2 ] = Max( 0.0f, r_shadowMapTexelBiasScale.GetFloat() );
	block.texelSize[ 3 ] = static_cast<float>( projected.wholeLightCascade + 1 );
	block.filterParams[ 0 ] = mapPass.projected.filter.filterRadius;
	block.filterParams[ 1 ] = static_cast<float>(
		mapPass.projected.filter.filterTaps );
	block.filterParams[ 2 ] = static_cast<float>(
		mapPass.projected.filter.filterMode );
	block.filterParams[ 3 ] = VK_Inter_ProjectedTapCompare(
		mapPass.projected.depthCompare, mapPass.projected.filter.filterMode );
	block.pcssParams[ 0 ] = mapPass.projected.filter.pcssLightRadius;
	if ( mapPass.projected.filter.filterMode == 3 ) {
		block.pcssParams[ 0 ] = VK_Inter_ShadowBlueNoiseTemporalPhase( backEnd.viewDef );
	}
	block.pcssParams[ 1 ] = mapPass.projected.filter.pcssMaxRadius;
	block.pcssParams[ 2 ] = mapPass.projected.filter.effectiveFilterRadius;
	block.pcssParams[ 3 ] = VK_Inter_PcssFlagAndSun(
		mapPass.projected.receiverPlaneBias,
		mapPass.projected.filter.sunPenumbraTan );
	block.debugParams[ 0 ] = VK_ShadowMap_DebugModeValue();
	if ( block.debugParams[ 0 ] < 0.5f && mapPass.legacyViewLight != NULL ) {
		block.debugParams[ 1 ] = idMath::ClampFloat( 0.0f, 1.0f, mapPass.legacyViewLight->shadowMapFade );
	}
	return true;
}

static bool VK_ClassicInteraction_ValidateShadowCaster(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainLight_t &light,
		const classicInteractionDomainShadowCaster_t &caster ) {
	const srfTriangles_t *tri = caster.legacyCasterGeometry;
	if ( caster.disposition != CLASSIC_INTERACTION_SHADOW_CASTER_DRAW
			|| ( caster.chain
				!= CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL
				&& caster.chain
					!= CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL
				&& caster.chain
					!= CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
				&& caster.chain
					!= CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL )
			|| caster.legacyDrawSurf == NULL
			|| caster.legacyViewLight != light.legacyViewLight
			|| caster.legacyDrawSurf->geo != tri || tri == NULL
			|| caster.legacyDrawSurf->space == NULL
			|| R_TriHasPrimBatchMesh( tri )
			|| tri->shadowCache == NULL || tri->indexes == NULL
			|| caster.vertexCount <= 0 || caster.totalIndexCount <= 0
			|| caster.selectedIndexCount <= 0
			|| caster.selectedIndexCount > caster.totalIndexCount
			|| tri->numVerts != caster.vertexCount
			|| tri->numIndexes != caster.totalIndexCount
			|| caster.depthMin < 0.0f || caster.depthMin > 1.0f
			|| caster.depthMax < caster.depthMin || caster.depthMax > 1.0f
			|| caster.preload == caster.external
			|| !VK_ClassicInteraction_FloatsFinite(
				caster.localLightOrigin, 4 )
			|| !VK_ClassicInteraction_FloatsFinite(
				caster.modelViewMatrix, 16 ) ) {
		return false;
	}

	switch ( caster.indexSelection ) {
	case CLASSIC_INTERACTION_SHADOW_INDEX_FULL:
		return caster.selectedIndexCount == tri->numIndexes;
	case CLASSIC_INTERACTION_SHADOW_INDEX_NO_FRONT_CAPS:
		return caster.selectedIndexCount == tri->numShadowIndexesNoFrontCaps;
	case CLASSIC_INTERACTION_SHADOW_INDEX_NO_CAPS:
		return caster.selectedIndexCount == tri->numShadowIndexesNoCaps;
	default:
		return false;
	}
}

static bool VK_ClassicInteraction_ValidateNoopShadowCaster(
		const classicInteractionDomainLight_t &light,
		const classicInteractionDomainShadowCaster_t &caster ) {
	const srfTriangles_t *tri = caster.legacyCasterGeometry;
	if ( caster.disposition != CLASSIC_INTERACTION_SHADOW_CASTER_NOOP_EMPTY
			|| caster.legacyDrawSurf == NULL
			|| caster.legacyViewLight != light.legacyViewLight
			|| caster.legacyDrawSurf->geo != tri || tri == NULL
			|| caster.selectedIndexCount != 0 || caster.preload
			|| caster.totalIndexCount != tri->numIndexes ) {
		return false;
	}
	switch ( caster.indexSelection ) {
	case CLASSIC_INTERACTION_SHADOW_INDEX_FULL:
		return tri->numIndexes == 0;
	case CLASSIC_INTERACTION_SHADOW_INDEX_NO_FRONT_CAPS:
		return tri->numShadowIndexesNoFrontCaps == 0;
	case CLASSIC_INTERACTION_SHADOW_INDEX_NO_CAPS:
		return tri->numShadowIndexesNoCaps == 0;
	default:
		return false;
	}
}

static void VK_ClassicInteraction_BuildShadowPush(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainShadowCaster_t &caster,
		vkClassicInteractionShadowPlan_t &plan ) {
	memset( &plan.push, 0, sizeof( plan.push ) );
	float mvpGL[ 16 ];
	myGlMultMatrix( caster.modelViewMatrix, view.projectionMatrix, mvpGL );
	VK_FixupClipSpaceZ( plan.push.mvp, mvpGL );
	memcpy( plan.push.a, caster.localLightOrigin, sizeof( plan.push.a ) );
}

static void VK_ClassicInteraction_CountShadowRange(
		const vkClassicInteractionPreparedView_t &prepared,
		const vkClassicInteractionLightPlan_t &lightPlan,
		classicInteractionDomainShadowChain_t chain,
		int &logicalDraws, int &preloadDraws ) {
	const int first = lightPlan.firstShadow[ chain ];
	const int count = lightPlan.shadowCount[ chain ];
	for ( int i = 0; i < count; ++i ) {
		const classicInteractionDomainShadowCaster_t *caster =
			prepared.shadows[ first + i ].caster;
		if ( caster == NULL ) {
			continue;
		}
		logicalDraws++;
		if ( caster->preload ) {
			preloadDraws++;
		}
	}
}

static void VK_ClassicInteraction_CountPlannedShadowWork(
		const vkClassicInteractionPreparedView_t &prepared,
		const vkClassicInteractionLightPlan_t &lightPlan,
		int &logicalDraws, int &preloadDraws ) {
	logicalDraws = 0;
	preloadDraws = 0;
	const classicInteractionDomainLight_t &light = *lightPlan.light;
	classicInteractionDomainShadowMode_t preparedMode =
		CLASSIC_INTERACTION_SHADOW_NONE;
	bool preparedIncludesLocal = false;

	const classicInteractionDomainShadowMode_t localMode =
		light.receiverShadowMode[ CLASSIC_INTERACTION_RECEIVER_LOCAL ];
	if ( VK_ClassicInteraction_VolumeMode( localMode ) ) {
		VK_ClassicInteraction_CountShadowRange( prepared, lightPlan,
			localMode == CLASSIC_INTERACTION_SHADOW_HYBRID
				? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
				: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL,
			logicalDraws, preloadDraws );
		preparedMode = localMode;
		preparedIncludesLocal = false;
	}

	const classicInteractionDomainShadowMode_t globalMode =
		light.receiverShadowMode[ CLASSIC_INTERACTION_RECEIVER_GLOBAL ];
	if ( VK_ClassicInteraction_VolumeMode( globalMode ) ) {
		const classicInteractionDomainShadowChain_t globalChain =
			globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID
				? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
				: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL;
		const classicInteractionDomainShadowChain_t localChain =
			globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID
				? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL
				: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL;
		if ( preparedMode != globalMode ) {
			VK_ClassicInteraction_CountShadowRange( prepared, lightPlan,
				globalChain, logicalDraws, preloadDraws );
		}
		if ( preparedMode != globalMode || !preparedIncludesLocal ) {
			VK_ClassicInteraction_CountShadowRange( prepared, lightPlan,
				localChain, logicalDraws, preloadDraws );
		}
		preparedMode = globalMode;
		preparedIncludesLocal = true;
	}

	const classicInteractionDomainShadowMode_t translucentMode =
		light.receiverShadowMode[
			CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT ];
	if ( VK_ClassicInteraction_VolumeMode( translucentMode ) ) {
		const classicInteractionDomainShadowChain_t globalChain =
			translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID
				? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
				: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL;
		const classicInteractionDomainShadowChain_t localChain =
			translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID
				? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL
				: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL;
		if ( preparedMode != translucentMode ) {
			VK_ClassicInteraction_CountShadowRange( prepared, lightPlan,
				globalChain, logicalDraws, preloadDraws );
			VK_ClassicInteraction_CountShadowRange( prepared, lightPlan,
				localChain, logicalDraws, preloadDraws );
		} else if ( !preparedIncludesLocal ) {
			VK_ClassicInteraction_CountShadowRange( prepared, lightPlan,
				localChain, logicalDraws, preloadDraws );
		}
	}
}

bool VK_ClassicInteraction_Preflight( const viewDef_t *viewDef ) {
	memset( &vkClassicInteractionPrepared, 0,
		offsetof( vkClassicInteractionPreparedView_t, draws ) );
	vkClassicInteractionPreparedView_t &prepared =
		vkClassicInteractionPrepared;
	prepared.uniformCheckpoint = -1;
	const classicInteractionDomainView_t *view =
		R_ClassicInteractionDomain_FindView( viewDef );
	prepared.view = view;
	prepared.viewDef = viewDef;
	if ( view == NULL ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_VIEW );
	}
	if ( view->backendOutcome[ CLASSIC_INTERACTION_BACKEND_VULKAN ]
			== CLASSIC_INTERACTION_BACKEND_FALLBACK ) {
		return false;
	}
	if ( !view->ready ) {
		return VK_ClassicInteraction_Fail( viewDef,
			view->failure != CLASSIC_INTERACTION_FAILURE_NONE
				? view->failure
				: CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
	}
	// The legacy debug path deliberately clamps every interaction and shadow
	// submission to one triangle. The sealed shared stream represents the full
	// authored work, so preserve exact debug semantics through atomic fallback.
	if ( r_singleTriangle.GetBool() ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_INTERACTION_REJECT_STATE );
	}
	if ( viewDef == NULL || view->viewDef != viewDef
			|| view->lightCount < 0
			|| view->lightCount > CLASSIC_INTERACTION_DOMAIN_MAX_LIGHTS
			|| view->surfaceCount < 0
			|| view->surfaceCount > CLASSIC_INTERACTION_DOMAIN_MAX_SURFACES
			|| view->primitiveCount < 0
			|| view->primitiveCount > CLASSIC_INTERACTION_DOMAIN_MAX_PRIMITIVES
			|| view->drawablePrimitiveCount < 0
			|| view->noopPrimitiveCount < 0
			|| view->drawablePrimitiveCount + view->noopPrimitiveCount
				!= view->primitiveCount
			|| view->shadowCasterCount < 0
			|| view->shadowCasterCount
				> CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_CASTERS
			|| view->drawableShadowCasterCount < 0
			|| view->noopShadowCasterCount < 0
			|| view->drawableShadowCasterCount + view->noopShadowCasterCount
				!= view->shadowCasterCount
			|| view->logicalVolumeDrawCount < 0
			|| view->preloadVolumeDrawCount < 0
			|| view->preloadVolumeDrawCount > view->logicalVolumeDrawCount
			|| view->shadowLightCount < 0
			|| view->shadowLightCount > view->lightCount ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_INTERACTION_REJECT_COUNTS );
	}
	if ( view->shadowMode < CLASSIC_INTERACTION_SHADOW_NONE
			|| view->shadowMode >= CLASSIC_INTERACTION_SHADOW_MODE_COUNT ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_SHADOW_MAP,
			VK_CLASSIC_INTERACTION_REJECT_SHADOW_MODE );
	}
	if ( view->shadowMode == CLASSIC_INTERACTION_SHADOW_NONE
			&& ( view->shadowCasterCount != 0 || view->shadowLightCount != 0
				|| view->logicalVolumeDrawCount != 0
				|| view->preloadVolumeDrawCount != 0 ) ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE );
	}
	bool viewNeedsStencil = false;
	for ( int lightIndex = 0; lightIndex < view->lightCount; ++lightIndex ) {
		const classicInteractionDomainLight_t *light =
			R_ClassicInteractionDomain_ViewLight( *view, lightIndex );
		if ( light == NULL ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
				lightIndex );
		}
		for ( int receiverIndex = 0;
				receiverIndex < CLASSIC_INTERACTION_RECEIVER_COUNT;
				++receiverIndex ) {
			viewNeedsStencil = viewNeedsStencil
				|| VK_ClassicInteraction_VolumeMode(
					light->receiverShadowMode[ receiverIndex ] );
		}
	}
	// The window, the backend scene target or the game's forward scene target
	// (VK_Exec_SharedInteractionTargetReady); any other target stays classic.
	if ( !VK_Exec_SharedInteractionTargetReady() ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_INTERACTION_REJECT_OFFSCREEN_TARGET );
	}

	prepared.cmd = VK_Exec_ActiveCmd();
	prepared.frameSlot = VK_Exec_ActiveFrameSlot();
	prepared.framebufferWidth = VK_Exec_ActiveFramebufferWidth();
	prepared.framebufferHeight = VK_Exec_ActiveFramebufferHeight();
	prepared.pipeline = VK_Exec_InteractionPipeline();
	prepared.layout = VK_Exec_InteractionPipelineLayout();
	prepared.shadowPipeline = view->logicalVolumeDrawCount > 0
		? VK_Exec_StencilShadowPipeline() : VK_NULL_HANDLE;
	prepared.shadowLayout = view->logicalVolumeDrawCount > 0
		? VK_Exec_BasePipelineLayout() : VK_NULL_HANDLE;
	prepared.projectedInteractionPipeline = view->projectedShadowMapPassCount > 0
		? VK_Exec_ShadowInteractionPipeline() : VK_NULL_HANDLE;
	prepared.pointInteractionPipeline = view->pointShadowMapPassCount > 0
		? VK_Exec_PointShadowInteractionPipeline() : VK_NULL_HANDLE;
	prepared.mappedInteractionLayout = view->shadowMapPassCount > 0
		? VK_Exec_ShadowInteractionPipelineLayout() : VK_NULL_HANDLE;
	prepared.atlasSet = VK_NULL_HANDLE;
	if ( prepared.cmd == VK_NULL_HANDLE || prepared.frameSlot < 0
			|| prepared.framebufferWidth <= 0
			|| prepared.framebufferHeight <= 0 ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_RENDER_SCOPE );
	}
	if ( prepared.pipeline == VK_NULL_HANDLE
			|| prepared.layout == VK_NULL_HANDLE
			|| ( view->projectedShadowMapPassCount > 0
				&& ( prepared.projectedInteractionPipeline == VK_NULL_HANDLE
					|| prepared.mappedInteractionLayout == VK_NULL_HANDLE ) )
			|| ( view->pointShadowMapPassCount > 0
				&& ( prepared.pointInteractionPipeline == VK_NULL_HANDLE
					|| prepared.mappedInteractionLayout == VK_NULL_HANDLE ) )
			|| ( viewNeedsStencil
				&& ( !VK_Exec_ActiveTargetHasStencil()
					|| view->stencilReference != 128 ) )
			|| ( view->logicalVolumeDrawCount > 0
				&& ( prepared.shadowPipeline == VK_NULL_HANDLE
					|| prepared.shadowLayout == VK_NULL_HANDLE
					) ) ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			viewNeedsStencil
				? VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE
				: VK_CLASSIC_INTERACTION_REJECT_PIPELINE );
	}

	const int viewportWidth = view->viewportX2 - view->viewportX1 + 1;
	const int viewportHeight = view->viewportY2 - view->viewportY1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0
			|| view->viewportX1 < 0 || view->viewportY1 < 0
			|| view->viewportX1 + viewportWidth > prepared.framebufferWidth
			|| view->viewportY1 + viewportHeight > prepared.framebufferHeight ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_INTERACTION_REJECT_VIEW );
	}
	prepared.viewport.x = static_cast<float>( view->viewportX1 );
	prepared.viewport.y = static_cast<float>(
		VK_Exec_ActiveLowerOrigin() ? view->viewportY1 : prepared.framebufferHeight - view->viewportY1 );
	prepared.viewport.width = static_cast<float>( viewportWidth );
	prepared.viewport.height = ( VK_Exec_ActiveLowerOrigin() ? 1.0f : -1.0f ) * viewportHeight;
	prepared.viewport.minDepth = 0.0f;
	prepared.viewport.maxDepth = 1.0f;

	VkDescriptorSet specularTableSet = VK_NULL_HANDLE;
	if ( globalImages == NULL || globalImages->specularTableImage == NULL
			|| !globalImages->specularTableImage->IsLoaded()
			|| globalImages->specularTableImage->IsDefaulted() ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_TEXTURE );
	}
	specularTableSet = VK_Exec_ImageDescriptor(
		globalImages->specularTableImage->GetDeviceHandle(), true );
	const VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
	if ( specularTableSet == VK_NULL_HANDLE || uniformSet == VK_NULL_HANDLE ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_TEXTURE );
	}
	if ( !VK_Exec_SharedInteractionGeometryCheckpoint() ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_GEOMETRY );
	}
	if ( !VK_ShadowMap_PreflightClassicInteractionView( view ) ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_SHADOW_MAP,
			VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE );
	}
	prepared.atlasSet = view->projectedShadowMapPassCount > 0
		? VK_Exec_ShadowDescriptorSet() : VK_NULL_HANDLE;
	if ( view->projectedShadowMapPassCount > 0
			&& prepared.atlasSet == VK_NULL_HANDLE ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_TEXTURE );
	}

	for ( int primitiveIndex = 0; primitiveIndex < view->primitiveCount;
			++primitiveIndex ) {
		const classicInteractionDomainPrimitive_t *primitive =
			R_ClassicInteractionDomain_ViewPrimitive( *view, primitiveIndex );
		if ( primitive == NULL ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
				primitiveIndex );
		}
		if ( primitive->disposition != CLASSIC_INTERACTION_PRIMITIVE_DRAW ) {
			if ( primitive->disposition <= CLASSIC_INTERACTION_PRIMITIVE_DRAW
					|| primitive->disposition >= CLASSIC_INTERACTION_PRIMITIVE_COUNT ) {
				return VK_ClassicInteraction_Fail( viewDef,
					CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_INTERACTION_REJECT_STATE );
			}
			prepared.noopPrimitiveCount++;
			continue;
		}
		if ( prepared.drawPlanCount >= CLASSIC_INTERACTION_DOMAIN_MAX_PRIMITIVES ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_COUNTS );
		}

		vkClassicInteractionDrawPlan_t &plan =
			prepared.draws[ prepared.drawPlanCount ];
		memset( &plan, 0, sizeof( plan ) );
		plan.primitive = primitive;
		plan.uniformOffset = -1;
		plan.shadowUniformOffset = -1;
		if ( !VK_ClassicInteraction_ValidatePrimitive( *primitive,
				plan.cullMode, plan.depthCompare ) ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_STATE );
		}
		if ( !VK_ClassicInteraction_BuildScissor( *view, *primitive,
				prepared.framebufferWidth, prepared.framebufferHeight,
				plan.scissor ) ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_SCISSOR );
		}
		if ( !VK_Exec_PrepareTriGeometry( prepared.cmd, prepared.frameSlot,
				primitive->legacyDrawSurf->geo, plan.vertexOffset,
				plan.indexOffset ) ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_GEOMETRY );
		}

		plan.sets[0] = specularTableSet;
		if ( !VK_ClassicInteraction_ResolveDescriptor(
				primitive->bumpImageResourceId, plan.sets[1] )
				|| !VK_ClassicInteraction_ResolveDescriptor(
					primitive->lightFalloffImageResourceId, plan.sets[2] )
				|| !VK_ClassicInteraction_ResolveDescriptor(
					primitive->lightImageResourceId, plan.sets[3] )
				|| !VK_ClassicInteraction_ResolveDescriptor(
					primitive->diffuseImageResourceId, plan.sets[4] )
				|| !VK_ClassicInteraction_ResolveDescriptor(
					primitive->specularImageResourceId, plan.sets[5] ) ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_TEXTURE );
		}
		plan.sets[6] = uniformSet;
		VK_ClassicInteraction_BuildBlocks( *view, *primitive, plan );
		prepared.drawPlanCount++;
	}

	if ( prepared.drawPlanCount != view->drawablePrimitiveCount
			|| prepared.noopPrimitiveCount != view->noopPrimitiveCount ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_INTERACTION_REJECT_COUNTS );
	}

	// Reconcile the already prepared primitive stream back into its sealed
	// light/receiver ranges, then prepare every stencil or hybrid supplement
	// volume before the first attachment clear or draw.  Mapped resources and
	// caster commands were reserved by the whole-view shadow transaction above.
	int drawCursor = 0;
	int shadowLightCount = 0;
	for ( int lightIndex = 0; lightIndex < view->lightCount; ++lightIndex ) {
		if ( prepared.lightPlanCount >= CLASSIC_INTERACTION_DOMAIN_MAX_LIGHTS ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_COUNTS );
		}
		const classicInteractionDomainLight_t *light =
			R_ClassicInteractionDomain_ViewLight( *view, lightIndex );
		if ( light == NULL || light->legacyViewLight == NULL ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
				lightIndex );
		}
		vkClassicInteractionLightPlan_t &lightPlan =
			prepared.lights[ prepared.lightPlanCount++ ];
		memset( &lightPlan, 0, sizeof( lightPlan ) );
		lightPlan.light = light;

		for ( int receiverIndex = 0;
				receiverIndex < CLASSIC_INTERACTION_RECEIVER_COUNT;
				++receiverIndex ) {
			const classicInteractionDomainShadowMode_t receiverMode =
				light->receiverShadowMode[ receiverIndex ];
			if ( receiverMode < CLASSIC_INTERACTION_SHADOW_NONE
					|| receiverMode >= CLASSIC_INTERACTION_SHADOW_MODE_COUNT ) {
				return VK_ClassicInteraction_Fail( viewDef,
					CLASSIC_INTERACTION_FAILURE_SHADOW_MAP,
					VK_CLASSIC_INTERACTION_REJECT_SHADOW_MODE );
			}
			lightPlan.firstDraw[ receiverIndex ] = drawCursor;
			while ( drawCursor < prepared.drawPlanCount ) {
				const classicInteractionDomainPrimitive_t *primitive =
					prepared.draws[ drawCursor ].primitive;
				if ( primitive == NULL
						|| primitive->legacyViewLight != light->legacyViewLight
						|| primitive->receiver != receiverIndex ) {
					break;
				}
				drawCursor++;
			}
			lightPlan.drawCount[ receiverIndex ] = drawCursor
				- lightPlan.firstDraw[ receiverIndex ];

			const bool mappedReceiver =
				receiverMode == CLASSIC_INTERACTION_SHADOW_PROJECTED
				|| receiverMode == CLASSIC_INTERACTION_SHADOW_POINT
				|| receiverMode == CLASSIC_INTERACTION_SHADOW_HYBRID;
			if ( mappedReceiver ) {
				const classicInteractionDomainReceiver_t mapReceiver =
					receiverIndex == CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT
						? CLASSIC_INTERACTION_RECEIVER_GLOBAL
						: static_cast<classicInteractionDomainReceiver_t>(
							receiverIndex );
				const classicInteractionDomainShadowMapPass_t *mapPass =
					R_ClassicInteractionDomain_LightShadowMapPass(
						*light, mapReceiver );
				const vkShadowLightState_t *physicalLight =
					VK_ShadowMap_LightState( light->legacyViewLight );
				const vkShadowPassState_t *physicalPass =
					VK_ShadowMap_PassState( physicalLight,
						static_cast<vkShadowReceiverPass_t>( mapReceiver ) );
				if ( mapPass == NULL || physicalLight == NULL
						|| physicalPass == NULL
						|| ( receiverMode == CLASSIC_INTERACTION_SHADOW_HYBRID
							&& mapPass->disposition
								!= CLASSIC_INTERACTION_SHADOW_MAP_PASS_HYBRID )
						|| ( receiverMode == CLASSIC_INTERACTION_SHADOW_POINT
							&& mapPass->lightClass != SHADOWMAP_LIGHT_POINT )
						|| ( receiverMode
							== CLASSIC_INTERACTION_SHADOW_PROJECTED
							&& mapPass->lightClass == SHADOWMAP_LIGHT_POINT ) ) {
					return VK_ClassicInteraction_Fail( viewDef,
						CLASSIC_INTERACTION_FAILURE_SHADOW_MAP,
						VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE );
				}
				for ( int drawIndex = lightPlan.firstDraw[ receiverIndex ];
						drawIndex < lightPlan.firstDraw[ receiverIndex ]
							+ lightPlan.drawCount[ receiverIndex ];
						++drawIndex ) {
					vkClassicInteractionDrawPlan_t &drawPlan =
						prepared.draws[ drawIndex ];
					if ( !VK_ClassicInteraction_BuildMappedShadowBlock(
							*drawPlan.primitive, *mapPass, *physicalLight,
							*physicalPass, drawPlan, prepared.atlasSet ) ) {
						return VK_ClassicInteraction_Fail( viewDef,
							CLASSIC_INTERACTION_FAILURE_SHADOW_MAP,
							VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE );
					}
				}
			}
		}
		if ( drawCursor < prepared.drawPlanCount
				&& prepared.draws[ drawCursor ].primitive != NULL
				&& prepared.draws[ drawCursor ].primitive->legacyViewLight
					== light->legacyViewLight ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_INTERACTION_REJECT_COUNTS );
		}

		int lightShadowCasterCount = 0;
		int lightDrawableShadowCasters = 0;
		int lightNoopShadowCasters = 0;
		int lightLogicalVolumeDraws = 0;
		int lightPreloadVolumeDraws = 0;
		bool useChain[ CLASSIC_INTERACTION_SHADOW_CHAIN_COUNT ];
		memset( useChain, 0, sizeof( useChain ) );
		const classicInteractionDomainShadowMode_t localMode =
			light->receiverShadowMode[ CLASSIC_INTERACTION_RECEIVER_LOCAL ];
		const classicInteractionDomainShadowMode_t globalMode =
			light->receiverShadowMode[ CLASSIC_INTERACTION_RECEIVER_GLOBAL ];
		const classicInteractionDomainShadowMode_t translucentMode =
			light->receiverShadowMode[
				CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT ];
		useChain[ CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL ] =
			localMode == CLASSIC_INTERACTION_SHADOW_STENCIL
			|| globalMode == CLASSIC_INTERACTION_SHADOW_STENCIL
			|| translucentMode == CLASSIC_INTERACTION_SHADOW_STENCIL;
		useChain[ CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL ] =
			globalMode == CLASSIC_INTERACTION_SHADOW_STENCIL
			|| translucentMode == CLASSIC_INTERACTION_SHADOW_STENCIL;
		useChain[ CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL ] =
			localMode == CLASSIC_INTERACTION_SHADOW_HYBRID
			|| globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID
			|| translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID;
		useChain[ CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL ] =
			globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID
			|| translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID;
		for ( int chainIndex = 0;
				chainIndex < CLASSIC_INTERACTION_SHADOW_CHAIN_COUNT;
				++chainIndex ) {
			const classicInteractionDomainShadowChain_t chain =
				static_cast<classicInteractionDomainShadowChain_t>( chainIndex );
			lightPlan.firstShadow[ chainIndex ] = prepared.shadowPlanCount;
			const int chainCount = light->shadowCasterCount[ chainIndex ];
			if ( chainCount < 0 ) {
				return VK_ClassicInteraction_Fail( viewDef,
					CLASSIC_INTERACTION_FAILURE_SHADOW_MAP,
					VK_CLASSIC_INTERACTION_REJECT_SHADOW_MODE );
			}
			for ( int casterIndex = 0; casterIndex < chainCount;
					++casterIndex ) {
				const classicInteractionDomainShadowCaster_t *caster =
					R_ClassicInteractionDomain_LightShadowCaster(
						*light, chain, casterIndex );
				if ( caster == NULL || caster->chain != chain
						|| caster->legacyViewLight != light->legacyViewLight ) {
					return VK_ClassicInteraction_Fail( viewDef,
						CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
						casterIndex );
				}
				lightShadowCasterCount++;
				if ( caster->disposition
						== CLASSIC_INTERACTION_SHADOW_CASTER_NOOP_EMPTY ) {
					if ( useChain[ chainIndex ]
							&& !VK_ClassicInteraction_ValidateNoopShadowCaster(
							*light, *caster ) ) {
						return VK_ClassicInteraction_Fail( viewDef,
							CLASSIC_INTERACTION_FAILURE_SHADOW_GEOMETRY,
							VK_CLASSIC_INTERACTION_REJECT_SHADOW_GEOMETRY );
					}
					prepared.noopShadowCasterCount++;
					lightNoopShadowCasters++;
					continue;
				}
				lightDrawableShadowCasters++;
				if ( !useChain[ chainIndex ] ) {
					continue;
				}
				if ( prepared.shadowPlanCount
						>= CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_CASTERS
						|| !VK_ClassicInteraction_ValidateShadowCaster(
							*view, *light, *caster ) ) {
					return VK_ClassicInteraction_Fail( viewDef,
						CLASSIC_INTERACTION_FAILURE_SHADOW_GEOMETRY,
						VK_CLASSIC_INTERACTION_REJECT_SHADOW_GEOMETRY );
				}
				vkClassicInteractionShadowPlan_t &shadowPlan =
					prepared.shadows[ prepared.shadowPlanCount ];
				memset( &shadowPlan, 0, sizeof( shadowPlan ) );
				shadowPlan.caster = caster;
				shadowPlan.vertexOffset = -1;
				shadowPlan.indexOffset = -1;
				if ( !VK_ClassicInteraction_BuildShadowScissor( *view,
						*caster, prepared.framebufferWidth,
						prepared.framebufferHeight, shadowPlan.scissor )
						|| !VK_Exec_PrepareShadowGeometry( prepared.cmd,
							prepared.frameSlot, caster->legacyCasterGeometry,
							shadowPlan.vertexOffset, shadowPlan.indexOffset ) ) {
					return VK_ClassicInteraction_Fail( viewDef,
						CLASSIC_INTERACTION_FAILURE_SHADOW_GEOMETRY,
						VK_CLASSIC_INTERACTION_REJECT_SHADOW_GEOMETRY );
				}
				VK_ClassicInteraction_BuildShadowPush(
					*view, *caster, shadowPlan );
				prepared.shadowPlanCount++;
			}
			lightPlan.shadowCount[ chainIndex ] = prepared.shadowPlanCount
				- lightPlan.firstShadow[ chainIndex ];
		}
		VK_ClassicInteraction_CountPlannedShadowWork( prepared, lightPlan,
			lightLogicalVolumeDraws, lightPreloadVolumeDraws );
		prepared.logicalVolumeDrawCount += lightLogicalVolumeDraws;
		prepared.preloadVolumeDrawCount += lightPreloadVolumeDraws;
		const bool lightNeedsStencil =
			VK_ClassicInteraction_VolumeMode( localMode )
			|| VK_ClassicInteraction_VolumeMode( globalMode )
			|| VK_ClassicInteraction_VolumeMode( translucentMode );
		if ( lightShadowCasterCount != light->shadowCasterTotal
				|| lightDrawableShadowCasters != light->drawableShadowCasters
				|| lightNoopShadowCasters != light->noopShadowCasters
				|| lightLogicalVolumeDraws != light->logicalVolumeDraws
				|| lightPreloadVolumeDraws != light->preloadVolumeDraws
				|| lightNeedsStencil != light->clearStencil ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_INTERACTION_REJECT_SHADOW_STATE );
		}
		if ( light->clearStencil ) {
			if ( !VK_ClassicInteraction_BuildLightClearRect( *view, *light,
					prepared.framebufferWidth, prepared.framebufferHeight,
					lightPlan.clearRect ) ) {
				return VK_ClassicInteraction_Fail( viewDef,
					CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_INTERACTION_REJECT_SCISSOR );
			}
		}
		if ( light->shadowCasterTotal > 0 ) {
			shadowLightCount++;
		}
	}
	if ( drawCursor != prepared.drawPlanCount
			|| prepared.lightPlanCount != view->lightCount
			|| prepared.noopShadowCasterCount != view->noopShadowCasterCount
			|| prepared.logicalVolumeDrawCount != view->logicalVolumeDrawCount
			|| prepared.preloadVolumeDrawCount != view->preloadVolumeDrawCount
			|| shadowLightCount != view->shadowLightCount ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_INTERACTION_REJECT_COUNTS );
	}

	// Allocate the complete uniform stream last.  If the ring cannot hold the
	// whole view, restore its cursor before selecting the classic rollback so
	// the failed shared attempt cannot starve the established light path.
	prepared.uniformCheckpoint = VK_Exec_InteractionUniformCheckpoint();
	if ( prepared.uniformCheckpoint < 0 ) {
		return VK_ClassicInteraction_Fail( viewDef,
			CLASSIC_INTERACTION_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_INTERACTION_REJECT_UNIFORM );
	}
	for ( int drawIndex = 0; drawIndex < prepared.drawPlanCount; ++drawIndex ) {
		vkClassicInteractionDrawPlan_t &plan = prepared.draws[drawIndex];
		plan.uniformOffset = VK_Exec_InteractionUniformAlloc(
			&plan.block, sizeof( plan.block ) );
		if ( plan.uniformOffset < 0 ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_UNIFORM );
		}
		if ( plan.mappedShadowMode == 1 ) {
			plan.shadowUniformOffset = VK_Exec_ShadowUniformAlloc(
				&plan.projectedShadowBlock,
				sizeof( plan.projectedShadowBlock ) );
		} else if ( plan.mappedShadowMode == 2 ) {
			plan.shadowUniformOffset = VK_Exec_ShadowUniformAlloc(
				&plan.pointShadowBlock, sizeof( plan.pointShadowBlock ) );
		}
		if ( plan.mappedShadowMode != 0
				&& plan.shadowUniformOffset < 0 ) {
			return VK_ClassicInteraction_Fail( viewDef,
				CLASSIC_INTERACTION_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_INTERACTION_REJECT_UNIFORM );
		}
	}

	VK_Exec_SharedInteractionGeometryCommit();
	prepared.uniformCheckpoint = -1;
	prepared.ready = true;
	return true;
}

static void VK_ClassicInteraction_ClearStencil(
		vkClassicInteractionPreparedView_t &prepared,
		const vkClassicInteractionLightPlan_t &lightPlan ) {
	VkClearAttachment clearAttachment;
	memset( &clearAttachment, 0, sizeof( clearAttachment ) );
	clearAttachment.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
	clearAttachment.clearValue.depthStencil.stencil =
		static_cast<uint32_t>( prepared.view->stencilReference );
	VkClearRect clearRect;
	memset( &clearRect, 0, sizeof( clearRect ) );
	clearRect.rect = lightPlan.clearRect;
	clearRect.layerCount = 1;
	vkCmdClearAttachments( prepared.cmd, 1, &clearAttachment, 1, &clearRect );
}

static void VK_ClassicInteraction_SelectReceiverShadowMode(
		vkClassicInteractionPreparedView_t &prepared,
		classicInteractionDomainShadowMode_t mode ) {
	const bool stencil = mode == CLASSIC_INTERACTION_SHADOW_STENCIL
		|| mode == CLASSIC_INTERACTION_SHADOW_HYBRID;
	vkCmdSetStencilTestEnable( prepared.cmd, stencil ? VK_TRUE : VK_FALSE );
	if ( stencil ) {
		vkCmdSetStencilOp( prepared.cmd, VK_STENCIL_FACE_FRONT_AND_BACK,
			VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
			VK_COMPARE_OP_GREATER_OR_EQUAL );
		vkCmdSetStencilCompareMask( prepared.cmd,
			VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
		vkCmdSetStencilWriteMask( prepared.cmd,
			VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
		vkCmdSetStencilReference( prepared.cmd,
			VK_STENCIL_FACE_FRONT_AND_BACK,
			static_cast<uint32_t>( prepared.view->stencilReference ) );
	}
}

static void VK_ClassicInteraction_DrawReceiverRange(
		vkClassicInteractionPreparedView_t &prepared, int firstDraw,
		int drawCount, classicInteractionDomainShadowMode_t shadowMode ) {
	if ( drawCount <= 0 ) {
		return;
	}
	VK_ClassicInteraction_SelectReceiverShadowMode( prepared, shadowMode );
	bool scissorValid = false;
	VkRect2D lastScissor = {};
	bool cullValid = false;
	VkCullModeFlags lastCull = VK_CULL_MODE_NONE;
	bool depthCompareValid = false;
	VkCompareOp lastDepthCompare = VK_COMPARE_OP_NEVER;
	bool biasValid = false;
	bool lastBiasEnabled = false;
	float lastBiasUnits = 0.0f;
	float lastBiasFactor = 0.0f;
	VkPipelineLayout lastLayout = VK_NULL_HANDLE;
	VkDescriptorSet lastStaticSets[ 6 ] = {};
	bool staticSetsValid = false;

	for ( int localDraw = 0; localDraw < drawCount; ++localDraw ) {
		const vkClassicInteractionDrawPlan_t &plan =
			prepared.draws[ firstDraw + localDraw ];
		const classicInteractionDomainPrimitive_t &primitive = *plan.primitive;
		VkPipeline pipeline = prepared.pipeline;
		VkPipelineLayout layout = prepared.layout;
		if ( plan.mappedShadowMode == 1 ) {
			pipeline = prepared.projectedInteractionPipeline;
			layout = prepared.mappedInteractionLayout;
		} else if ( plan.mappedShadowMode == 2 ) {
			pipeline = prepared.pointInteractionPipeline;
			layout = prepared.mappedInteractionLayout;
		}
		if ( pipeline != prepared.boundPipeline ) {
			vkCmdBindPipeline( prepared.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				pipeline );
			prepared.boundPipeline = pipeline;
		}
		if ( layout != lastLayout ) {
			lastLayout = layout;
			staticSetsValid = false;
		}
		VK_Exec_BindPreparedTriGeometry( prepared.cmd, prepared.frameSlot,
			plan.vertexOffset, plan.indexOffset );
		if ( !scissorValid
			|| plan.scissor.offset.x != lastScissor.offset.x
			|| plan.scissor.offset.y != lastScissor.offset.y
			|| plan.scissor.extent.width != lastScissor.extent.width
			|| plan.scissor.extent.height != lastScissor.extent.height ) {
			vkCmdSetScissorClamped( prepared.cmd, 0, 1, &plan.scissor );
			VK_Exec_InvalidateScissorCache();
			lastScissor = plan.scissor;
			scissorValid = true;
		}
		if ( !cullValid || plan.cullMode != lastCull ) {
			vkCmdSetCullMode( prepared.cmd, plan.cullMode );
			lastCull = plan.cullMode;
			cullValid = true;
		}
		if ( !depthCompareValid || plan.depthCompare != lastDepthCompare ) {
			vkCmdSetDepthCompareOp( prepared.cmd, plan.depthCompare );
			lastDepthCompare = plan.depthCompare;
			depthCompareValid = true;
		}
		if ( !biasValid || primitive.polygonOffsetEnabled != lastBiasEnabled ) {
			vkCmdSetDepthBiasEnable( prepared.cmd,
				primitive.polygonOffsetEnabled ? VK_TRUE : VK_FALSE );
			lastBiasEnabled = primitive.polygonOffsetEnabled;
			biasValid = true;
			if ( primitive.polygonOffsetEnabled ) {
				vkCmdSetDepthBias( prepared.cmd, primitive.polygonOffsetUnits,
					0.0f, primitive.polygonOffsetFactor );
				lastBiasUnits = primitive.polygonOffsetUnits;
				lastBiasFactor = primitive.polygonOffsetFactor;
			}
		} else if ( primitive.polygonOffsetEnabled
			&& ( primitive.polygonOffsetUnits != lastBiasUnits
				|| primitive.polygonOffsetFactor != lastBiasFactor ) ) {
			vkCmdSetDepthBias( prepared.cmd, primitive.polygonOffsetUnits,
				0.0f, primitive.polygonOffsetFactor );
			lastBiasUnits = primitive.polygonOffsetUnits;
			lastBiasFactor = primitive.polygonOffsetFactor;
		}
		uint32_t dynamicOffsets[ 2 ];
		dynamicOffsets[ 0 ] = static_cast<uint32_t>( plan.uniformOffset );
		dynamicOffsets[ 1 ] = static_cast<uint32_t>(
			Max( 0, plan.shadowUniformOffset ) );
		const uint32_t dynamicOffsetCount =
			plan.mappedShadowMode != 0 ? 2u : 1u;
		uint32_t firstSet = 6u;
		if ( !staticSetsValid ) {
			firstSet = 0u;
		} else {
			for ( uint32_t s = 0u; s < 6u; ++s ) {
				if ( plan.sets[ s ] != lastStaticSets[ s ] ) {
					firstSet = s;
					break;
				}
			}
		}
		const uint32_t totalSets = plan.mappedShadowMode != 0 ? 8u : 7u;
		vkCmdBindDescriptorSets( prepared.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			layout, firstSet, totalSets - firstSet, plan.sets + firstSet,
			dynamicOffsetCount, dynamicOffsets );
		if ( firstSet < 6u ) {
			for ( uint32_t s = firstSet; s < 6u; ++s ) {
				lastStaticSets[ s ] = plan.sets[ s ];
			}
			staticSetsValid = true;
		}
		vkCmdPushConstants( prepared.cmd, layout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( plan.push ), &plan.push );
		VK_Device_CountDrawIndexed( (int)( primitive.indexCount ), (int)( primitive.vertexCount ) );
		vkCmdDrawIndexed( prepared.cmd,
			static_cast<uint32_t>( primitive.indexCount ), 1, 0, 0, 0 );
		prepared.submittedDraws++;
	}
}

static void VK_ClassicInteraction_DrawShadowRange(
		vkClassicInteractionPreparedView_t &prepared, int firstShadow,
		int shadowCount ) {
	if ( shadowCount <= 0 ) {
		return;
	}

	VkCommandBuffer cmd = prepared.cmd;
	if ( prepared.shadowPipeline != prepared.boundPipeline ) {
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			prepared.shadowPipeline );
		prepared.boundPipeline = prepared.shadowPipeline;
	}
	vkCmdSetDepthTestEnable( cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
	vkCmdSetCullMode( cmd, VK_CULL_MODE_NONE );
	const bool shadowBias = prepared.view->shadowPolygonFactor != 0.0f
		|| prepared.view->shadowPolygonUnits != 0.0f;
	vkCmdSetDepthBiasEnable( cmd, shadowBias ? VK_TRUE : VK_FALSE );
	if ( shadowBias ) {
		vkCmdSetDepthBias( cmd, prepared.view->shadowPolygonUnits, 0.0f,
			prepared.view->shadowPolygonFactor );
	}
	vkCmdSetStencilTestEnable( cmd, VK_TRUE );
	vkCmdSetStencilCompareMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
	vkCmdSetStencilWriteMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
	vkCmdSetStencilReference( cmd, VK_STENCIL_FACE_FRONT_AND_BACK,
		static_cast<uint32_t>( prepared.view->stencilReference ) );

	const VkStencilFaceFlags frontSidedFace = prepared.viewDef->isMirror
		? VK_STENCIL_FACE_FRONT_BIT : VK_STENCIL_FACE_BACK_BIT;
	const VkStencilFaceFlags backSidedFace = prepared.viewDef->isMirror
		? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
	const bool useDepthBounds = prepared.view->useDepthBounds
		&& vkCtx.depthBoundsSupported;
	if ( useDepthBounds ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_TRUE );
	}

	for ( int localShadow = 0; localShadow < shadowCount; ++localShadow ) {
		const vkClassicInteractionShadowPlan_t &plan =
			prepared.shadows[ firstShadow + localShadow ];
		const classicInteractionDomainShadowCaster_t &caster = *plan.caster;
		VK_Exec_BindPreparedTriGeometry( cmd, prepared.frameSlot,
			plan.vertexOffset, plan.indexOffset );
		vkCmdSetScissorClamped( cmd, 0, 1, &plan.scissor );
		VK_Exec_InvalidateScissorCache();
		if ( useDepthBounds ) {
			vkCmdSetDepthBounds( cmd, caster.depthMin, caster.depthMax );
		}
		vkCmdPushConstants( cmd, prepared.shadowLayout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( plan.push ), &plan.push );

		if ( caster.preload ) {
			vkCmdSetStencilOp( cmd, frontSidedFace, VK_STENCIL_OP_KEEP,
				VK_STENCIL_OP_DECREMENT_AND_WRAP,
				VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_COMPARE_OP_ALWAYS );
			vkCmdSetStencilOp( cmd, backSidedFace, VK_STENCIL_OP_KEEP,
				VK_STENCIL_OP_INCREMENT_AND_WRAP,
				VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_COMPARE_OP_ALWAYS );
			vkCmdDrawIndexed( cmd,
				static_cast<uint32_t>( caster.selectedIndexCount ), 1, 0, 0, 0 );
			prepared.submittedPreloadVolumeDraws++;
			backEnd.pc.c_shadowElements++;
			backEnd.pc.c_shadowIndexes += caster.selectedIndexCount;
			backEnd.pc.c_shadowVertexes += caster.vertexCount;
		}

		vkCmdSetStencilOp( cmd, frontSidedFace, VK_STENCIL_OP_KEEP,
			VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_KEEP,
			VK_COMPARE_OP_ALWAYS );
		vkCmdSetStencilOp( cmd, backSidedFace, VK_STENCIL_OP_KEEP,
			VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_STENCIL_OP_KEEP,
			VK_COMPARE_OP_ALWAYS );
		vkCmdDrawIndexed( cmd,
			static_cast<uint32_t>( caster.selectedIndexCount ), 1, 0, 0, 0 );
		prepared.submittedShadowCasters++;
		prepared.submittedLogicalVolumeDraws++;
		backEnd.pc.c_shadowElements++;
		backEnd.pc.c_shadowIndexes += caster.selectedIndexCount;
		backEnd.pc.c_shadowVertexes += caster.vertexCount;
	}

	if ( shadowBias ) {
		vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	}
	if ( useDepthBounds ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
		vkCmdSetDepthBounds( cmd, 0.0f, 1.0f );
	}
	interPass.cullModeValid = false;
	interPass.interactionDepthBoundsActive = false;
	interPass.interactionDepthBoundsSet = false;
	vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK,
		VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
		VK_COMPARE_OP_GREATER_OR_EQUAL );
}

void VK_ClassicInteraction_DrawOwnedView( const viewDef_t *viewDef ) {
	VK_PBRTransparentResetView( NULL );
	vkClassicInteractionPreparedView_t &prepared =
		vkClassicInteractionPrepared;
	if ( !prepared.ready || prepared.committed || prepared.view == NULL
			|| prepared.viewDef == NULL || prepared.viewDef != viewDef
			|| prepared.cmd == VK_NULL_HANDLE
			|| prepared.pipeline == VK_NULL_HANDLE
			|| prepared.layout == VK_NULL_HANDLE ) {
		return;
	}

	VK_ShadowMap_CommitClassicInteractionView( prepared.view );
	prepared.committed = true;
	prepared.boundPipeline = VK_NULL_HANDLE;
	vkCmdSetViewport( prepared.cmd, 0, 1, &prepared.viewport );
	vkCmdSetDepthTestEnable( prepared.cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( prepared.cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( prepared.cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( prepared.cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( prepared.cmd, VK_FALSE );
	}
	vkCmdSetFrontFace( prepared.cmd, VK_Exec_CanonicalFrontFace() );

	for ( int lightIndex = 0; lightIndex < prepared.lightPlanCount;
			++lightIndex ) {
		const vkClassicInteractionLightPlan_t &lightPlan =
			prepared.lights[ lightIndex ];
		const classicInteractionDomainLight_t &light = *lightPlan.light;
		classicInteractionDomainShadowMode_t preparedVolumeMode =
			CLASSIC_INTERACTION_SHADOW_NONE;
		bool preparedVolumeIncludesLocal = false;
		const classicInteractionDomainShadowMode_t localMode =
			light.receiverShadowMode[ CLASSIC_INTERACTION_RECEIVER_LOCAL ];
		if ( localMode == CLASSIC_INTERACTION_SHADOW_STENCIL
				|| localMode == CLASSIC_INTERACTION_SHADOW_HYBRID ) {
			VK_ClassicInteraction_ClearStencil( prepared, lightPlan );
			const classicInteractionDomainShadowChain_t chain =
				localMode == CLASSIC_INTERACTION_SHADOW_HYBRID
					? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
					: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL;
			VK_ClassicInteraction_DrawShadowRange( prepared,
				lightPlan.firstShadow[ chain ],
				lightPlan.shadowCount[ chain ] );
			preparedVolumeMode = localMode;
			preparedVolumeIncludesLocal = false;
		}
		VK_ClassicInteraction_DrawReceiverRange( prepared,
			lightPlan.firstDraw[ CLASSIC_INTERACTION_RECEIVER_LOCAL ],
			lightPlan.drawCount[ CLASSIC_INTERACTION_RECEIVER_LOCAL ],
			localMode );

		const classicInteractionDomainShadowMode_t globalMode =
			light.receiverShadowMode[ CLASSIC_INTERACTION_RECEIVER_GLOBAL ];
		if ( globalMode == CLASSIC_INTERACTION_SHADOW_STENCIL
				|| globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID ) {
			const classicInteractionDomainShadowChain_t globalChain =
				globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID
					? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
					: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL;
			const classicInteractionDomainShadowChain_t localChain =
				globalMode == CLASSIC_INTERACTION_SHADOW_HYBRID
					? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL
					: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL;
			const bool modeChanged = preparedVolumeMode != globalMode;
			if ( modeChanged ) {
				VK_ClassicInteraction_ClearStencil( prepared, lightPlan );
				VK_ClassicInteraction_DrawShadowRange( prepared,
					lightPlan.firstShadow[ globalChain ],
					lightPlan.shadowCount[ globalChain ] );
			}
			if ( modeChanged || !preparedVolumeIncludesLocal ) {
				VK_ClassicInteraction_DrawShadowRange( prepared,
					lightPlan.firstShadow[ localChain ],
					lightPlan.shadowCount[ localChain ] );
			}
			preparedVolumeMode = globalMode;
			preparedVolumeIncludesLocal = true;
		}
		VK_ClassicInteraction_DrawReceiverRange( prepared,
			lightPlan.firstDraw[ CLASSIC_INTERACTION_RECEIVER_GLOBAL ],
			lightPlan.drawCount[ CLASSIC_INTERACTION_RECEIVER_GLOBAL ],
			globalMode );

		const classicInteractionDomainShadowMode_t translucentMode =
			light.receiverShadowMode[
				CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT ];
		if ( ( translucentMode == CLASSIC_INTERACTION_SHADOW_STENCIL
				|| translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID )
				&& preparedVolumeMode != translucentMode ) {
			const classicInteractionDomainShadowChain_t globalChain =
				translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID
					? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_GLOBAL
					: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_GLOBAL;
			const classicInteractionDomainShadowChain_t localChain =
				translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID
					? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL
					: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL;
			VK_ClassicInteraction_ClearStencil( prepared, lightPlan );
			VK_ClassicInteraction_DrawShadowRange( prepared,
				lightPlan.firstShadow[ globalChain ],
				lightPlan.shadowCount[ globalChain ] );
			VK_ClassicInteraction_DrawShadowRange( prepared,
				lightPlan.firstShadow[ localChain ],
				lightPlan.shadowCount[ localChain ] );
			preparedVolumeMode = translucentMode;
			preparedVolumeIncludesLocal = true;
		} else if ( ( translucentMode
				== CLASSIC_INTERACTION_SHADOW_STENCIL
				|| translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID )
				&& !preparedVolumeIncludesLocal ) {
			const classicInteractionDomainShadowChain_t localChain =
				translucentMode == CLASSIC_INTERACTION_SHADOW_HYBRID
					? CLASSIC_INTERACTION_SHADOW_CHAIN_SUPPLEMENT_LOCAL
					: CLASSIC_INTERACTION_SHADOW_CHAIN_STENCIL_LOCAL;
			VK_ClassicInteraction_DrawShadowRange( prepared,
				lightPlan.firstShadow[ localChain ],
				lightPlan.shadowCount[ localChain ] );
			preparedVolumeIncludesLocal = true;
		}
		VK_ClassicInteraction_DrawReceiverRange( prepared,
			lightPlan.firstDraw[ CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT ],
			lightPlan.drawCount[ CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT ],
			translucentMode );
	}

	vkCmdSetDepthBiasEnable( prepared.cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( prepared.cmd, VK_FALSE );
	const bool coverageAccepted = R_ClassicInteractionDomain_RecordOwned(
		viewDef, CLASSIC_INTERACTION_BACKEND_VULKAN,
		prepared.submittedDraws, prepared.noopPrimitiveCount,
		prepared.view->drawableShadowCasterCount,
		prepared.noopShadowCasterCount,
		prepared.submittedLogicalVolumeDraws,
		prepared.submittedPreloadVolumeDraws,
		prepared.view->shadowMapPassCount,
		prepared.view->hybridShadowPassCount );
	if ( !coverageAccepted ) {
		common->Warning( "Vulkan: shared interaction backend coverage mismatch after commit" );
	}

	static bool loggedFirstOwnedView = false;
	if ( !loggedFirstOwnedView && coverageAccepted
			&& prepared.submittedDraws > 0 ) {
		loggedFirstOwnedView = true;
		common->Printf(
			"Vulkan: shared interaction owned %d draws, %d noops, %d shadow records, %d volume draws, %d preloads, %d map passes, and %d hybrid passes (hash=%016llx)\n",
			prepared.submittedDraws, prepared.noopPrimitiveCount,
			prepared.view->drawableShadowCasterCount,
			prepared.submittedLogicalVolumeDraws,
			prepared.submittedPreloadVolumeDraws,
			prepared.view->shadowMapPassCount,
			prepared.view->hybridShadowPassCount,
			static_cast<unsigned long long>( prepared.view->hash ) );
	}
}

/*
====================
VK_ResolveCustomLightingTexture

Resolve the named texture ABI used by the two shipped custom-lighting
guides without involving an OpenGL shader object.  The authored material
stage owns the surface images; the light falloff/projection and stock
lookup images remain drawInteraction_t/global semantics exactly like the
GL custom-stage path.
====================
*/
static idImage *VK_ResolveCustomLightingTexture( const newShaderStage_t *newStage,
												 const char *name,
												 const drawInteraction_t *din ) {
	if ( newStage == NULL || name == NULL ) {
		return NULL;
	}

	for ( int slot = 0 ; slot < newStage->numShaderTextures ; slot++ ) {
		if ( idStr::Icmp( newStage->shaderTextureNames[ slot ], name ) != 0 ) {
			continue;
		}

		switch ( newStage->shaderTextureBindings[ slot ] ) {
			case GLSL_SHADERTEXTURE_LIGHT_FALLOFF:
				return din != NULL && din->lightFalloffImage != NULL
					? din->lightFalloffImage : globalImages->whiteImage;
			case GLSL_SHADERTEXTURE_LIGHT_IMAGE:
				return din != NULL && din->lightImage != NULL
					? din->lightImage : globalImages->whiteImage;
			case GLSL_SHADERTEXTURE_AMBIENT_NORMAL_MAP:
				return globalImages->ambientNormalMap != NULL
					? globalImages->ambientNormalMap : globalImages->defaultImage;
			case GLSL_SHADERTEXTURE_NORMAL_CUBE_MAP:
				return globalImages->normalCubeMapImage != NULL
					? globalImages->normalCubeMapImage : globalImages->defaultImage;
			case GLSL_SHADERTEXTURE_SPECULAR_TABLE:
				return globalImages->specularTableImage != NULL
					? globalImages->specularTableImage : globalImages->defaultImage;
			case GLSL_SHADERTEXTURE_IMAGE:
			default:
				return newStage->shaderTextureImages[ slot ];
		}
	}

	return NULL;
}

/*
====================
VK_CustomLightingScaleBias

Read the authored vScaleBias register pair used by Parallaxbump.glsl.
Unknown/missing components remain zero, which is the neutral offset.
====================
*/
static void VK_CustomLightingScaleBias( const newShaderStage_t *newStage,
										const float *surfaceRegs,
										float scaleBias[ 2 ] ) {
	scaleBias[ 0 ] = 0.0f;
	scaleBias[ 1 ] = 0.0f;
	if ( newStage == NULL || surfaceRegs == NULL ) {
		return;
	}

	for ( int parm = 0 ; parm < newStage->numShaderParms ; parm++ ) {
		if ( idStr::Icmp( newStage->shaderParmNames[ parm ], "vScaleBias" ) != 0
				|| newStage->shaderParmBindings[ parm ] != GLSL_SHADERPARM_REGISTERS ) {
			continue;
		}

		const int count = Min( 2, newStage->shaderParmNumRegisters[ parm ] );
		for ( int component = 0 ; component < count ; component++ ) {
			scaleBias[ component ] =
				surfaceRegs[ newStage->shaderParmRegisters[ parm ][ component ] ];
		}
		return;
	}
}

/*
====================
VK_ReportCustomLightingFamily

One-shot diagnostics establish that an active shipped guide reached its
native Vulkan interaction implementation without producing per-draw spam.
====================
*/
static void VK_ReportCustomLightingFamily( vkGLSLProgramFamily_t family ) {
	static bool reportedCustomLit = false;
	static bool reportedParallax = false;

	if ( family == VK_GLSL_PROGRAM_FAMILY_CUSTOM_LIT && !reportedCustomLit ) {
		reportedCustomLit = true;
		common->Printf( "Vulkan: native Customlit per-light interactions active\n" );
	} else if ( family == VK_GLSL_PROGRAM_FAMILY_PARALLAX_BUMP && !reportedParallax ) {
		reportedParallax = true;
		common->Printf( "Vulkan: native Parallaxbump per-light interactions active\n" );
	}
}

/*
====================
RB_BakeTextureMatrixIntoTexgen

Port of the excluded draw_common.cpp implementation: folds a light-stage
texture matrix into the S/T texgen planes (Q passes through the multiply
untouched). The GL version reads backEnd.lightTextureMatrix directly; this
one honors the parameter (every caller passes that global).
====================
*/
void RB_BakeTextureMatrixIntoTexgen( idPlane lightProject[3], const float textureMatrix[16] ) {
	float	genMatrix[16];
	float	final[16];

	genMatrix[0] = lightProject[0][0];
	genMatrix[4] = lightProject[0][1];
	genMatrix[8] = lightProject[0][2];
	genMatrix[12] = lightProject[0][3];

	genMatrix[1] = lightProject[1][0];
	genMatrix[5] = lightProject[1][1];
	genMatrix[9] = lightProject[1][2];
	genMatrix[13] = lightProject[1][3];

	genMatrix[2] = 0;
	genMatrix[6] = 0;
	genMatrix[10] = 0;
	genMatrix[14] = 0;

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
}

/*
====================
VK_DetermineLightScale

Port of RB_DetermineLightScale (tr_render.cpp:675). The vk module always
runs the ARB2-shaped front-end path (backEndRendererMaxLight = 999), so
lightScale normally stays r_lightScale and overBright 1.0; the GL-only
disableARB2Interactions driver-quirk branch has no vk analog.
====================
*/
static void VK_DetermineLightScale( void ) {
	viewLight_t			*vLight;
	const idMaterial	*shader;
	float				max;
	int					i, j, numStages;
	const shaderStage_t	*stage;

	// the light scale will be based on the largest color component of any
	// surface that will be drawn; if there are no lights, this stays 1.0
	max = 1.0;

	for ( vLight = backEnd.viewDef->viewLights ; vLight ; vLight = vLight->next ) {
		// lights with no surfaces or shaderparms may still be present
		// for debug display
		if ( !vLight->localInteractions && !vLight->globalInteractions
			&& !vLight->translucentInteractions ) {
			continue;
		}

		shader = vLight->lightShader;
		numStages = shader->GetNumStages();
		for ( i = 0 ; i < numStages ; i++ ) {
			stage = shader->GetStage( i );
			for ( j = 0 ; j < 3 ; j++ ) {
				float	v = r_lightScale.GetFloat() * vLight->shaderRegisters[ stage->color.registers[j] ];
				if ( v > max ) {
					max = v;
				}
			}
		}
	}

	backEnd.pc.maxLightValue = max;
	if ( max <= tr.backEndRendererMaxLight ) {
		backEnd.lightScale = r_lightScale.GetFloat();
		backEnd.overBright = 1.0;
	} else {
		backEnd.lightScale = r_lightScale.GetFloat() * tr.backEndRendererMaxLight / max;
		backEnd.overBright = max / tr.backEndRendererMaxLight;
	}
}

/*
====================
VK_SetDrawInteraction

Port of R_SetDrawInteraction (tr_render.cpp:782): stage texture matrix as
two S/T rows (scroll offsets wrapped at ±40), stage color clamped [0,1].
====================
*/
static void VK_SetDrawInteraction( const shaderStage_t *surfaceStage, const float *surfaceRegs,
								   idImage **image, idVec4 matrix[2], float color[4] ) {
	*image = surfaceStage->texture.image;
	if ( surfaceStage->texture.hasMatrix ) {
		matrix[0][0] = surfaceRegs[surfaceStage->texture.matrix[0][0]];
		matrix[0][1] = surfaceRegs[surfaceStage->texture.matrix[0][1]];
		matrix[0][2] = 0;
		matrix[0][3] = surfaceRegs[surfaceStage->texture.matrix[0][2]];

		matrix[1][0] = surfaceRegs[surfaceStage->texture.matrix[1][0]];
		matrix[1][1] = surfaceRegs[surfaceStage->texture.matrix[1][1]];
		matrix[1][2] = 0;
		matrix[1][3] = surfaceRegs[surfaceStage->texture.matrix[1][2]];

		// we attempt to keep scrolls from generating incredibly large
		// texture values, but center rotations and center scales can still
		// generate offsets that need to be > 1
		if ( matrix[0][3] < -40 || matrix[0][3] > 40 ) {
			matrix[0][3] -= (int)matrix[0][3];
		}
		if ( matrix[1][3] < -40 || matrix[1][3] > 40 ) {
			matrix[1][3] -= (int)matrix[1][3];
		}
	} else {
		matrix[0][0] = 1;
		matrix[0][1] = 0;
		matrix[0][2] = 0;
		matrix[0][3] = 0;

		matrix[1][0] = 0;
		matrix[1][1] = 1;
		matrix[1][2] = 0;
		matrix[1][3] = 0;
	}

	if ( color ) {
		for ( int i = 0 ; i < 4 ; i++ ) {
			color[i] = surfaceRegs[surfaceStage->color.registers[i]];
			// clamp here, so cards with greater range don't look different
			if ( color[i] < 0 ) {
				color[i] = 0;
			} else if ( color[i] > 1.0 ) {
				color[i] = 1.0;
			}
		}
	}
}

// for the light-grid pass (vk_SceneEffects.cpp), which picks its albedo the
// same way
void VK_Interactions_SetDrawInteraction( const shaderStage_t *surfaceStage, const float *surfaceRegs,
		idImage **image, idVec4 matrix[2], float color[4] ) {
	VK_SetDrawInteraction( surfaceStage, surfaceRegs, image, matrix, color );
}

/*
====================
VK_PBRDirectInteraction

The native Vulkan interaction pipelines have six fixed 2D descriptor slots.
Direct PBR uses slot 1 for an optional normal and slot 4 for albedo. Slot 5
is packed ORM or separate roughness; the unused classic specular-table slot 0
carries separate metallic. AO belongs to indirect light, not this BRDF; an
authored ambient light stands in for indirect light, so its stage reads AO
from the ORM red channel or from a separate AO map bound in slot 5 in place
of the roughness it never uses (flag 16). Emission is owned once in the
ambient walk. Source alpha and unsupported ownership stay entirely classic.
====================
*/
typedef struct vkPBRDirectInteraction_s {
	idImage *	normalImage;
	idImage *	albedoImage;
	idImage *	dataImage;
	idImage *	metallicImage;
	idImage *	aoImage;		// separate AO map, NULL with ORM or scalar AO
	int			dataFlags;		// 1 packed ORM, 2 separate metallic, 4 separate roughness, 16 AO in slot 5
	int			normalFormat;	// 0 flat; otherwise pbrNormalFormat_t + 1
	float		metallic;
	float		roughness;
	float		normalScale;
	float		ao;
	// Parallax occlusion (REN-11), resolved by the shared contract: the height
	// rides in dataImage's alpha; z = h * parallaxScale + parallaxBias.
	bool		parallax;
	float		parallaxScale;
	float		parallaxBias;
	pbrNativeBlendLayer_t blend;
} vkPBRDirectInteraction_t;

static float VK_PBRRegisterValue( const drawSurf_t *surf, int registerIndex, float fallback ) {
	if ( surf == NULL || surf->material == NULL || surf->shaderRegisters == NULL
			|| registerIndex < 0 || registerIndex >= surf->material->GetNumRegisters() ) {
		return fallback;
	}
	const float value = surf->shaderRegisters[ registerIndex ];
	return std::isfinite( value ) ? value : fallback;
}

/*
====================
VK_PBRTransparentStage

Source alpha is the one coverage mode the depth fill never resolves, so a
native owner may replace the authored stage only when that stage is provably
the PBR albedo itself: exactly one source-alpha blend stage, the same image,
filter and repeat as the albedo, untransformed explicit coordinates, no
vertex tint or alpha test, and an untinted white color whose alpha register
supplies the coverage scale. Any other ambient stage would compose beside the
owner, so its presence returns the whole material to the classic path.
====================
*/
static bool VK_PBRTransparentStage( const drawSurf_t *surf, int *stageIndexOut,
		float *alphaScaleOut ) {
	if ( surf == NULL || surf->material == NULL || surf->shaderRegisters == NULL ) {
		return false;
	}
	const idMaterial *material = surf->material;
	if ( material->Coverage() != MC_TRANSLUCENT ) {
		return false;
	}
	const idImage *albedo = material->GetPBRInfo().albedo.image;
	if ( albedo == NULL ) {
		return false;
	}

	int found = -1;
	float alphaScale = 0.0f;
	for ( int i = 0 ; i < material->GetNumStages() ; i++ ) {
		const shaderStage_t *stage = material->GetStage( i );
		if ( stage->lighting != SL_AMBIENT ) {
			continue;	// the bump/diffuse/specular sequence the BRDF replaces
		}
		const int blendBits = stage->drawStateBits
				& ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
		const idImage *image = stage->texture.image;
		if ( found >= 0
				|| blendBits != ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
				|| stage->newStage != NULL || image == NULL
				|| idStr::Icmp( image->GetName(), albedo->GetName() ) != 0
				|| image->GetFilter() != albedo->GetFilter()
				|| image->GetRepeat() != albedo->GetRepeat()
				|| stage->texture.texgen != TG_EXPLICIT || stage->texture.hasMatrix
				|| stage->vertexColor != SVC_IGNORE || stage->hasAlphaTest
				|| stage->privatePolygonOffset != 0.0f
				|| VK_PBRRegisterValue( surf, stage->conditionRegister, 0.0f ) == 0.0f ) {
			return false;
		}
		for ( int c = 0 ; c < 3 ; c++ ) {
			if ( VK_PBRRegisterValue( surf, stage->color.registers[ c ], 0.0f ) != 1.0f ) {
				return false;
			}
		}
		alphaScale = VK_PBRRegisterValue( surf, stage->color.registers[ 3 ], -1.0f );
		if ( !( alphaScale > 0.0f ) || alphaScale > 1.0f ) {
			return false;
		}
		found = i;
	}
	if ( found < 0 ) {
		return false;
	}
	if ( stageIndexOut != NULL ) {
		*stageIndexOut = found;
	}
	if ( alphaScaleOut != NULL ) {
		*alphaScaleOut = alphaScale;
	}
	return true;
}

static bool VK_PBRImageReady( idImage *image, textureUsage_t expectedUsage ) {
	return image != NULL && image->GetUsage() == expectedUsage
		&& image->IsLoaded() && !image->IsDefaulted();
}

/*
====================
VK_PBRHasSingleClassicInteractionTopology

The classic decomposition flushes an interaction whenever it encounters a
second bump, diffuse, or specular stage. A PBR draw evaluates the whole
BRDF, so it may only replace the canonical final submit when the material has
exactly one active classic bump -> diffuse -> specular sequence. Declared
duplicates are rejected even when their current condition is false: changing
registers must never change which decomposition draw owns the complete BRDF.
====================
*/
static bool VK_PBRHasSingleClassicInteractionTopology( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->material == NULL || surf->shaderRegisters == NULL ) {
		return false;
	}

	const idMaterial *material = surf->material;
	const float *registers = surf->shaderRegisters;
	const int registerCount = material->GetNumRegisters();
	int bumpStage = -1;
	int diffuseStage = -1;
	int specularStage = -1;

	for ( int stageIndex = 0; stageIndex < material->GetNumStages(); stageIndex++ ) {
		const shaderStage_t *surfaceStage = material->GetStage( stageIndex );
		if ( surfaceStage == NULL ) {
			return false;
		}

		// A custom-lighting stage is another complete per-light owner. Keep
		// mixed custom/classic materials entirely on their authored path.
		if ( surfaceStage->newStage != NULL && surfaceStage->newStage->customLighting ) {
			return false;
		}

		int *ownerStage = NULL;
		switch ( surfaceStage->lighting ) {
			case SL_BUMP:
				ownerStage = &bumpStage;
				break;
			case SL_DIFFUSE:
				ownerStage = &diffuseStage;
				break;
			case SL_SPECULAR:
				ownerStage = &specularStage;
				break;
			default:
				continue;
		}

		if ( *ownerStage >= 0 || surfaceStage->newStage != NULL
				|| surfaceStage->texture.image == NULL
				|| surfaceStage->conditionRegister < 0
				|| surfaceStage->conditionRegister >= registerCount ) {
			return false;
		}
		const float condition = registers[ surfaceStage->conditionRegister ];
		if ( !std::isfinite( condition ) || condition == 0.0f ) {
			return false;
		}
		*ownerStage = stageIndex;
	}

	return bumpStage >= 0 && diffuseStage > bumpStage && specularStage > diffuseStage;
}

static bool VK_PBRHasMatchingDepthCoverage( const drawSurf_t *surf ) {
	const idMaterial *material = surf->material;
	if ( material->Coverage() == MC_OPAQUE ) {
		return true;
	}
	if ( material->Coverage() == MC_TRANSLUCENT ) {
		// A translucent surface is absent from the depth fill entirely, so its
		// admission is the authored source-alpha stage contract instead, and its
		// draws composite in the material walk rather than adding here. A view
		// that cannot own that composite must not take the BRDF either, or the
		// surface would be lit natively and composited classically.
		return VK_PBRTransparentMaterialAdmitted( surf )
			&& VK_PBRTransparentStage( surf, NULL, NULL );
	}
	if ( material->Coverage() != MC_PERFORATED ) {
		return false;
	}
	// The existing depth fill owns alpha testing and per-sample coverage.
	// Native direct draws use EQUAL against that same depth attachment. Only
	// admit a single alpha stage with the PBR albedo's image, sampler and UVs;
	// otherwise a different classic mask would silently change PBR coverage.
	const idImage *albedo = material->GetPBRInfo().albedo.image;
	if ( albedo == NULL ) {
		return false;
	}
	int alphaStages = 0;
	for ( int i = 0; i < material->GetNumStages(); ++i ) {
		const shaderStage_t *stage = material->GetStage( i );
		if ( !stage->hasAlphaTest ) {
			continue;
		}
		const idImage *image = stage->texture.image;
		if ( ++alphaStages != 1 || stage->lighting != SL_DIFFUSE
				|| stage->newStage != NULL || image == NULL
				|| idStr::Icmp( image->GetName(), albedo->GetName() ) != 0
				|| image->GetFilter() != albedo->GetFilter()
				|| image->GetRepeat() != albedo->GetRepeat()
				|| stage->texture.texgen != TG_EXPLICIT || stage->texture.hasMatrix
				|| stage->vertexColor != SVC_IGNORE || stage->privatePolygonOffset != 0.0f
				|| VK_PBRRegisterValue( surf, stage->conditionRegister, 0.0f ) == 0.0f
				|| VK_PBRRegisterValue( surf, stage->color.registers[3], 0.0f ) != 1.0f ) {
			return false;
		}
		const float reference = VK_PBRRegisterValue( surf, stage->alphaTestRegister, -1.0f );
		if ( reference < 0.0f || reference > 1.0f ) {
			return false;
		}
	}
	return alphaStages == 1;
}

static bool VK_PBRDirectMaterial( const drawSurf_t *surf,
		vkPBRDirectInteraction_t &out ) {
	memset( &out, 0, sizeof( out ) );
	// Every ambient stage and interaction draw asks this, and stock content
	// has no PBR material: answer that before walking the material's stages.
	if ( surf == NULL || surf->material == NULL || !surf->material->HasPBR() ) {
		return false;
	}
	if ( !r_rendererModernQuality.GetBool() || !r_pbrMaterials.GetBool() || r_skipBump.GetBool()
			|| r_skipDiffuse.GetBool() || r_skipSpecular.GetBool() ) {
		return false;
	}

	const idMaterial *material = surf->material;
	const pbrMaterialInfo_t &info = material->GetPBRInfo();
	const bool isBlended = info.blendLayer.enabled;
	bool blendInverted = false;
	if ( isBlended ) {
		if ( !R_PBRNative_HasBlendedClassicInteractionTopology( surf, &blendInverted ) ) {
			return false;
		}
	} else {
		if ( !VK_PBRHasSingleClassicInteractionTopology( surf ) ) {
			return false;
		}
	}
	if ( !VK_PBRHasMatchingDepthCoverage( surf ) ) {
		return false;
	}
	const materialResourceTableRecord_t *resourceRecord =
		R_MaterialResourceTable_FindRecordForMaterial( material );
	if ( resourceRecord == NULL
			|| !R_MaterialResourceTable_PBRModernPathEligible( *resourceRecord ) ) {
		return false;
	}
	// Quake 4 AGB normals deliberately retain the bump/RXGB upload path.
	// RGB/RG normals bypass that swizzle through material-data storage.
	const textureUsage_t normalUsage =
		info.normalFormat == PBR_NORMAL_QUAKE4_AGB ? TD_BUMP : TD_MATERIAL_DATA;
	if ( !info.enabled || info.workflow != PBR_WORKFLOW_METALLIC_ROUGHNESS
			|| !info.albedo.present
			|| ( info.emissive.present
				&& ( !R_MaterialResourceTable_PBREmissivePathEligible( *resourceRecord )
					|| !VK_PBRImageReady( info.emissive.image, TD_PBR_COLOR ) ) )
			|| !VK_PBRImageReady( info.albedo.image, TD_PBR_COLOR )
			|| ( info.normal.present && ( info.normalFormat < PBR_NORMAL_QUAKE4_AGB
				|| info.normalFormat > PBR_NORMAL_TANGENT_XYZ
				|| !VK_PBRImageReady( info.normal.image, normalUsage ) ) )
			|| ( info.orm.present && !VK_PBRImageReady( info.orm.image, TD_MATERIAL_DATA ) )
			|| ( info.metallic.present && !VK_PBRImageReady( info.metallic.image, TD_MATERIAL_DATA ) )
			|| ( info.roughness.present && !VK_PBRImageReady( info.roughness.image, TD_MATERIAL_DATA ) )
			|| ( info.ao.present && !VK_PBRImageReady( info.ao.image, TD_MATERIAL_DATA ) ) ) {
		return false;
	}

	if ( isBlended ) {
		const pbrBlendLayerInfo_t &blend = info.blendLayer;
		const textureUsage_t blendNormalUsage =
			blend.normalFormat == PBR_NORMAL_QUAKE4_AGB ? TD_BUMP : TD_MATERIAL_DATA;
		if ( info.metallic.present || info.roughness.present || info.ao.present
				|| blend.metallic.present || blend.roughness.present || blend.ao.present
				|| !blend.albedo.present
				|| !VK_PBRImageReady( blend.albedo.image, TD_PBR_COLOR )
				|| ( blend.normal.present && ( blend.normalFormat < PBR_NORMAL_QUAKE4_AGB
					|| blend.normalFormat > PBR_NORMAL_TANGENT_XYZ
					|| !VK_PBRImageReady( blend.normal.image, blendNormalUsage ) ) )
				|| ( blend.orm.present && !VK_PBRImageReady( blend.orm.image, TD_MATERIAL_DATA ) ) ) {
			return false;
		}
		out.blend.enabled = true;
		out.blend.inverted = blendInverted;
		out.blend.normalImage = blend.normal.present ? blend.normal.image : globalImages->flatNormalMap;
		out.blend.albedoImage = blend.albedo.image;
		out.blend.dataImage = blend.orm.present ? blend.orm.image : globalImages->whiteImage;
		out.blend.dataFlags = blend.orm.present ? 1 : 0;
		out.blend.normalFormat = blend.normal.present ? (int)blend.normalFormat + 1 : 0;
		out.blend.metallic = idMath::ClampFloat( 0.0f, 1.0f,
			VK_PBRRegisterValue( surf, blend.metallicRegister, 0.0f ) );
		out.blend.roughness = idMath::ClampFloat( 0.0f, 1.0f,
			VK_PBRRegisterValue( surf, blend.roughnessRegister, 0.5f ) );
		out.blend.normalScale = idMath::ClampFloat( 0.0f, 4.0f,
			VK_PBRRegisterValue( surf, blend.normalScaleRegister, 1.0f ) );
		out.blend.ao = idMath::ClampFloat( 0.0f, 1.0f,
			VK_PBRRegisterValue( surf, blend.aoRegister, 1.0f ) );
		out.blend.heightBlend = idMath::ClampFloat( 0.0f, 1.0f,
			VK_PBRRegisterValue( surf, blend.heightBlendRegister, 0.0f ) );
		if ( blend.parallax && r_parallaxOcclusion.GetBool()
				&& ( out.blend.dataFlags & 1 ) != 0 && out.blend.dataImage == blend.orm.image ) {
			const float hs = idMath::ClampFloat( 0.0f, 0.25f,
				VK_PBRRegisterValue( surf, blend.heightScaleRegister, 0.04f ) );
			const float hr = idMath::ClampFloat( 0.0f, 1.0f,
				VK_PBRRegisterValue( surf, blend.heightReferenceRegister, 1.0f ) );
			if ( hs > 0.0f ) {
				out.blend.parallax = true;
				out.blend.parallaxScale = hs;
				out.blend.parallaxBias = -hr * hs;
			}
		}
	}

	// Unused slots still need valid descriptors. The corresponding flags keep
	// their placeholder images out of the material evaluation.
	out.normalImage = info.normal.present ? info.normal.image : globalImages->flatNormalMap;
	out.albedoImage = info.albedo.image;
	out.dataImage = info.orm.present ? info.orm.image : ( info.roughness.present ? info.roughness.image : globalImages->whiteImage );
	out.metallicImage = info.metallic.present ? info.metallic.image : NULL;
	out.aoImage = info.ao.present ? info.ao.image : NULL;
	out.dataFlags = ( info.orm.present ? 1 : 0 ) | ( info.metallic.present ? 2 : 0 ) | ( info.roughness.present ? 4 : 0 );
	out.normalFormat = info.normal.present ? (int)info.normalFormat + 1 : 0;
	out.metallic = idMath::ClampFloat( 0.0f, 1.0f,
		VK_PBRRegisterValue( surf, info.metallicRegister, 0.0f ) );
	out.roughness = idMath::ClampFloat( 0.0f, 1.0f,
		VK_PBRRegisterValue( surf, info.roughnessRegister, 0.5f ) );
	out.normalScale = idMath::ClampFloat( 0.0f, 4.0f,
		VK_PBRRegisterValue( surf, info.normalScaleRegister, 1.0f ) );
	out.ao = idMath::ClampFloat( 0.0f, 1.0f,
		VK_PBRRegisterValue( surf, info.aoRegister, 1.0f ) );
	R_PBRNative_ResolveParallax( surf, out.dataFlags, out.dataImage,
		out.parallax, out.parallaxScale, out.parallaxBias );
	return true;
}

/*
====================
VK_PBRWriteParallax

A PBR draw never reads the classic cel-banding or specular-colour fields, so
they carry the parallax inputs pbr_direct.glsl reads (zero when flat). Every
pass of the surface writes the same values and so traces the same ray.
====================
*/
static void VK_PBRWriteParallax( vkInteractionBlock_t &block, const vkPBRDirectInteraction_t &material ) {
	pbrNativeMaterial_t contract;
	memset( &contract, 0, sizeof( contract ) );
	contract.parallax = material.parallax;
	contract.parallaxScale = material.parallaxScale;
	contract.parallaxBias = material.parallaxBias;
	contract.blend = material.blend;
	R_PBRNative_ParallaxParameters( contract, block.celParams, block.specularColor );
	if ( material.parallax || ( material.blend.enabled && material.blend.parallax ) ) {
		R_Parallax_CountDraw();
	}
}

static int VK_PBRBlendDataFlags( const vkPBRDirectInteraction_t &material ) {
	if ( !material.blend.enabled ) {
		return 0;
	}
	return ( ( material.blend.dataFlags & 1 ) != 0 ? 128 : 0 )
		| ( ( material.blend.normalFormat & 3 ) << 8 )
		| ( material.blend.parallax ? 1024 : 0 )
		| ( material.parallax ? 2048 : 0 );
}

static void VK_PBRWriteBlendParams( vkInteractionBlock_t &block, const vkPBRDirectInteraction_t &material ) {
	if ( !material.blend.enabled ) {
		return;
	}
	block.flatDiffuseParams[ 0 ] = material.blend.metallic;
	block.flatDiffuseParams[ 1 ] = material.blend.roughness;
	block.flatDiffuseParams[ 2 ] = material.blend.normalScale;
	block.flatDiffuseParams[ 3 ] = material.blend.ao;
	block.specularColor[ 2 ] = material.blend.parallax ? material.blend.parallaxScale : 0.0f;
	block.specularColor[ 3 ] = material.blend.parallax ? material.blend.parallaxBias : 0.0f;
	block.diffuseColor[ 3 ] = material.blend.heightBlend;
}

static bool VK_PBRDirectInteraction( const drawInteraction_t *din,
		vkPBRDirectInteraction_t &out ) {
	return din != NULL && VK_PBRDirectMaterial( din->surf, out );
}

bool VK_PBR_DepthCoverage( const drawSurf_t *surf ) {
	vkPBRDirectInteraction_t material;
	return surf != NULL && surf->material != NULL
		&& surf->material->Coverage() == MC_PERFORATED
		&& VK_PBRDirectMaterial( surf, material );
}

struct vkPBRBakedInput_t {
	idImage *images[3];
	float params[7][4];
	int failure;
};

// Initial classic admission is deliberately narrow: a single static diffuse
// receiver with a flat normal and no ambient replacement or material trick.
// Its encoded contribution joins the classic HDR attachment before decoding.
static bool VK_PBR_BakedClassicMaterial( const drawSurf_t *surf, vkPBRDirectInteraction_t &out ) {
	memset( &out, 0, sizeof( out ) );
	const idMaterial *m = surf->material;
	if ( m->HasPBR() || m->GetNumStages() != 3 || m->Coverage() != MC_OPAQUE ) { return false; }
	const stageLighting_t lights[3] = { SL_BUMP, SL_DIFFUSE, SL_SPECULAR };
	for ( int i = 0; i < 3; ++i ) {
		const shaderStage_t *stage = m->GetStage( i );
		if ( stage->lighting != lights[i] || surf->shaderRegisters[stage->conditionRegister] == 0
				|| stage->newStage != NULL || stage->texture.texgen != TG_EXPLICIT
				|| stage->texture.dynamic != DI_STATIC || stage->texture.cinematic != NULL
				|| stage->vertexColor != SVC_IGNORE || stage->hasAlphaTest ) { return false; }
	}
	if ( m->GetStage( 0 )->texture.image != globalImages->flatNormalMap ) { return false; }
	idVec4 flat;
	RB_GetFlatDiffuseParams( surf, flat );
	if ( flat.x != 0.0f || flat.y != 0.0f || flat.z != 0.0f || flat.w != 0.0f ) { return false; }
	out.normalImage = globalImages->flatNormalMap;
	out.albedoImage = m->GetStage( 1 )->texture.image;
	out.dataImage = globalImages->whiteImage;
	out.roughness = 0.5f;
	return out.albedoImage != NULL && out.albedoImage->IsLoaded() && !out.albedoImage->IsDefaulted();
}

struct vkPBRPreparedDraw_t {
	bool bakedProbes;
	bool blendLayer;
	const srfTriangles_t *geo;
	VkPipeline pipeline;
	VkPipelineLayout layout;
	VkDescriptorSet sets[8];
	int setCount;
	uint32_t dynamicOffsets[2];
	int dynamicCount;
	int vertexOffset;
	int indexOffset;
	vkInteractionPush_t push;
};

// Production environment lighting is the map's own (authored probes; baked
// grids have their own receiver path). The analytic studio environment lights
// only the laboratory (r_pbrAnalyticEnvironment). A probe resource failure
// still reaches preparation, which reports it.
static bool VK_PBR_EnvironmentSourcesView( const viewDef_t *viewDef ) {
	if ( r_pbrAnalyticEnvironment.GetBool() ) {
		return true;
	}
	VkDescriptorSet probeSet = VK_NULL_HANDLE;
	return !VK_PBRProbes_ForView( viewDef, probeSet ) || probeSet != VK_NULL_HANDLE;
}

// The laboratory linear scene prepares every baked receiver of its view in
// advance (VK_PBR_PrepareBakedView); a display-referred frame tries the
// receiver's grid first in VK_PBR_DrawEnvironment and, like the OpenGL owner,
// keeps the environment alone when the grid contract declines it.
static bool VK_PBR_EnvironmentEnabled( const viewDef_t *viewDef, const drawSurf_t *surf,
		float alphaScale, bool composite ) {
	return !( alphaScale > 0.0f && composite )
		&& r_pbrIBL.GetBool() && r_pbrIBLIntensity.GetFloat() > 0.0f
		&& r_pbrDebug.GetInteger() == 0
		&& !( VK_HDRScene_Accumulating() && VK_LightGrid_SurfaceRequestsBakedDiffuse( viewDef, surf ) )
		&& VK_PBR_EnvironmentSourcesView( viewDef );
}

static bool VK_PBR_PrepareEnvironment( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const drawSurf_t *surf, const srfTriangles_t *tri, const float mvp[16],
		float alphaScale, bool composite, vkPBRPreparedDraw_t &prepared, const vkPBRBakedInput_t *baked = NULL ) {
	memset( &prepared, 0, sizeof( prepared ) );
	// A sealed baked receiver replaces environment diffuse while retaining
	// environment specular. Only complete HDR/preview views consume that draw.
	// Transparent coverage writes only black/ownership. Its lighting resources
	// are prepared separately, in the same all-or-nothing view transaction.
	const bool classicBaked = baked != NULL && !surf->material->HasPBR();
	const bool illuminated = baked != NULL
		? !classicBaked && r_pbrIBL.GetBool() && r_pbrIBLIntensity.GetFloat() > 0.0f
			&& VK_PBR_EnvironmentSourcesView( viewDef )
		: VK_PBR_EnvironmentEnabled( viewDef, surf, alphaScale, composite );
	const int debugMode = r_pbrDebug.GetInteger();
	// Emission (mode 6) retains its authored ambient stage. The other material
	// views must draw the full receiver once, even with no direct lights or IBL.
	const bool diagnostic = ( debugMode >= 1 && debugMode <= 5 ) || debugMode == 7;
	if ( cmd == VK_NULL_HANDLE || viewDef == NULL || surf == NULL || surf->space == NULL
			|| tri == NULL || tri->numIndexes <= 0 || globalImages == NULL
			|| ( baked == NULL && !illuminated && !diagnostic && !( alphaScale > 0.0f && composite ) ) ) {
		return false;
	}
	vkPBRDirectInteraction_t material;
	if ( !( classicBaked ? VK_PBR_BakedClassicMaterial( surf, material ) : VK_PBRDirectMaterial( surf, material ) ) ) {
		return VK_PBRPrepareFailed( "material" );
	}
	const pbrMaterialInfo_t &info = surf->material->GetPBRInfo();
	if ( ( illuminated || diagnostic || baked != NULL ) && info.ao.present && !VK_PBRImageReady( info.ao.image, TD_MATERIAL_DATA ) ) {
		return VK_PBRPrepareFailed( "environment-image" );
	}
	const bool transparent = surf->material->Coverage() == MC_TRANSLUCENT;
	if ( transparent && alphaScale <= 0.0f ) {
		return false;
	}
	VkDescriptorSet probeSet = VK_NULL_HANDLE;
	if ( illuminated && !VK_PBRProbes_ForView( viewDef, probeSet ) ) {
		return VK_PBRPrepareFailed( "environment-probe-resource" );
	}
	const bool authored = illuminated && probeSet != VK_NULL_HANDLE;
	const bool blendLayer = !classicBaked && material.blend.enabled;
	const VkPipeline pipeline = baked != NULL ? VK_NULL_HANDLE
		: blendLayer ? ( authored ? VK_Exec_PBRBlendProbeEnvironmentPipeline() : VK_Exec_PBRBlendInteractionPipeline( 0 ) )
		: authored ? VK_Exec_ProbeEnvironmentPipeline( transparent )
		: transparent ? VK_Exec_TransparentInteractionPipeline( 0, composite ) : VK_Exec_InteractionPipeline();
	const VkPipelineLayout layout = baked != NULL
		? ( blendLayer ? VK_Exec_PBRBlendBakedEnvironmentPipelineLayout() : VK_Exec_BakedEnvironmentPipelineLayout() )
		: authored ? ( blendLayer ? VK_Exec_PBRBlendProbeEnvironmentPipelineLayout() : VK_Exec_ProbeEnvironmentPipelineLayout() )
		: ( blendLayer ? VK_Exec_PBRBlendInteractionPipelineLayout( false ) : VK_Exec_InteractionPipelineLayout() );
	if ( VK_PBRPrepareFault( composite ? 1 : 9 ) || ( baked == NULL && pipeline == VK_NULL_HANDLE ) || layout == VK_NULL_HANDLE ) {
		return VK_PBRPrepareFailed( composite ? "coverage-pipeline" : "environment-pipeline" );
	}
	// An admitted unlit translucent surface still owes the destination its
	// coverage. Composite black (or the ownership diagnostic) without creating
	// an environment atlas; its authored emission remains a later stage.
	idImage *atlas = illuminated ? VK_PBRProbes_Atlas()
		: globalImages->whiteImage;
	if ( ( illuminated && VK_PBRPrepareFault( 13 ) ) || atlas == NULL || !atlas->IsLoaded() ) {
		return VK_PBRPrepareFailed( "environment-image" );
	}
	// SSAO occludes indirect light: its field takes slot 0 when no separate
	// metallic map needs it (flag 32, 64 with flipped rows).
	idImage *screenAO = NULL;
	bool screenAOFlip = false;
	const bool screenAOUsed = !transparent && !diagnostic && material.metallicImage == NULL
		&& VK_PostProcess_SSAOField( viewDef, &screenAO, &screenAOFlip );
	idImage *images[6] = { material.metallicImage != NULL ? material.metallicImage
			: screenAOUsed ? screenAO : globalImages->whiteImage,
		material.normalImage, atlas, ( !blendLayer && ( illuminated || diagnostic || baked != NULL ) && info.ao.present ) ? info.ao.image : globalImages->whiteImage,
		material.albedoImage, material.dataImage };
	VkDescriptorSet *sets = prepared.sets;
	if ( blendLayer ) {
		idImage *blendImages[4] = {
			screenAOUsed ? screenAO : globalImages->whiteImage,
			material.blend.albedoImage,
			material.blend.normalImage,
			material.blend.dataImage,
		};
		sets[0] = VK_Exec_PBRBlendDescriptor( blendImages );
		if ( VK_PBRPrepareFault( composite ? 2 : 10 ) || sets[0] == VK_NULL_HANDLE ) {
			return VK_PBRPrepareFailed( composite ? "coverage-descriptor" : "environment-descriptor" );
		}
	}
	for ( int i = blendLayer ? 1 : 0; i < 6; ++i ) {
		sets[i] = images[i] != NULL ? VK_Exec_ImageDescriptor( images[i]->GetDeviceHandle(), true ) : VK_NULL_HANDLE;
		if ( VK_PBRPrepareFault( composite ? 2 : 10 ) || sets[i] == VK_NULL_HANDLE ) {
			return VK_PBRPrepareFailed( composite ? "coverage-descriptor" : "environment-descriptor" );
		}
	}
	if ( baked != NULL && baked->failure == 2 ) { return VK_PBRPrepareFailed( "baked-descriptor" ); }
	sets[6] = VK_Exec_InteractionUniformSet();
	if ( sets[6] == VK_NULL_HANDLE ) {
		return VK_PBRPrepareFailed( composite ? "coverage-uniform" : "environment-uniform" );
	}

	vkInteractionBlock_t block = {};
	idVec3 localView;
	R_GlobalPointToLocal( surf->space->modelMatrix, viewDef->renderView.vieworg, localView );
	memcpy( block.localViewOrigin, localView.ToFloatPtr(), sizeof( float ) * 3 );
	block.localViewOrigin[3] = 1.0f;
	float *worldRows[3] = { block.lightProjectionS, block.lightProjectionT, block.lightProjectionQ };
	for ( int row = 0; row < 3; ++row ) {
		for ( int column = 0; column < 3; ++column ) {
			worldRows[row][column] = diagnostic
				? surf->space->modelViewMatrix[column * 4 + row] * ( row == 1 ? 1.0f : -1.0f )
				: surf->space->modelMatrix[column * 4 + row];
		}
		worldRows[row][3] = ( authored || baked != NULL ) ? surf->space->modelMatrix[12 + row] : 0.0f;
	}
	stageVertexColor_t vertexColor = SVC_IGNORE;
	if ( blendLayer ) {
		block.bumpMatrixS[0] = 1.0f; block.bumpMatrixT[1] = 1.0f;
		block.diffuseMatrixS[0] = 1.0f; block.diffuseMatrixT[1] = 1.0f;
		block.specularMatrixS[0] = 1.0f; block.specularMatrixT[1] = 1.0f;
		block.diffuseColor[0] = 1.0f;
		block.diffuseColor[1] = 1.0f;
		block.diffuseColor[2] = 1.0f;
		block.diffuseColor[3] = 1.0f;
		vertexColor = material.blend.inverted ? SVC_INVERSE_MODULATE : SVC_MODULATE;
	} else {
		for ( int i = 0; i < surf->material->GetNumStages(); ++i ) {
			const shaderStage_t *stage = surf->material->GetStage( i );
			float *s = NULL, *t = NULL;
			float *color = NULL;
			if ( stage->lighting == SL_BUMP ) { s = block.bumpMatrixS; t = block.bumpMatrixT; }
			if ( stage->lighting == SL_DIFFUSE ) {
				s = block.diffuseMatrixS; t = block.diffuseMatrixT;
				color = block.diffuseColor;
				vertexColor = stage->vertexColor;
			}
			if ( stage->lighting == SL_SPECULAR ) { s = block.specularMatrixS; t = block.specularMatrixT; }
			if ( s == NULL ) { continue; }
			idImage *unused;
			idVec4 matrix[2];
			VK_SetDrawInteraction( stage, surf->shaderRegisters, &unused, matrix, color );
			memcpy( s, matrix[0].ToFloatPtr(), sizeof( float ) * 4 );
			memcpy( t, matrix[1].ToFloatPtr(), sizeof( float ) * 4 );
		}
	}
	VK_PBRWriteParallax( block, material );
	VK_PBRWriteBlendParams( block, material );
	const int offset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
	if ( VK_PBRPrepareFault( composite ? 3 : 11 ) || offset < 0 || ( baked != NULL && baked->failure == 3 ) ) {
		return VK_PBRPrepareFailed( composite ? "coverage-uniform" : "environment-uniform" );
	}
	if ( VK_PBRPrepareFault( composite ? 4 : 12 )
			|| !VK_Exec_PrepareTriGeometry( cmd, VK_Exec_ActiveFrameSlot(), tri,
				prepared.vertexOffset, prepared.indexOffset ) ) {
		return VK_PBRPrepareFailed( composite ? "coverage-geometry" : "environment-geometry" );
	}
	if ( baked != NULL && baked->failure == 4 ) { return VK_PBRPrepareFailed( "baked-geometry" ); }
	vkInteractionPush_t &push = prepared.push;
	memcpy( push.mvp, mvp, sizeof( push.mvp ) );
	push.a[0] = vertexColor == SVC_MODULATE ? 1.0f : vertexColor == SVC_INVERSE_MODULATE ? -1.0f : 0.0f;
	push.a[1] = vertexColor == SVC_MODULATE ? 0.0f : 1.0f;
	push.a[3] = alphaScale;
	push.b[0] = idMath::ClampFloat( 0.0f, 1.0f, VK_PBRRegisterValue( surf, info.aoRegister, 1.0f ) );
	// Weight of the analytic studio environment under authored probes: the
	// laboratory mode only. Classic draws use b.y for their ambient direction.
	push.b[1] = r_pbrAnalyticEnvironment.GetBool() ? 1.0f : 0.0f;
	push.c[0] = float( material.dataFlags | ( !blendLayer && info.ao.present ? 8 : 0 )
		| ( screenAOUsed ? 32 | ( screenAOFlip ? 64 : 0 ) : 0 )
		| VK_PBRBlendDataFlags( material ) );
	push.c[1] = float( material.normalFormat );
	push.c[2] = diagnostic ? float( debugMode )
		: baked != NULL && !illuminated ? 0.0f : idMath::ClampFloat( 0.0f, 4.0f, r_pbrIBLIntensity.GetFloat() );
	push.c[3] = r_vkPBRSpecularAA.GetBool() ? 1.0f : 0.0f;
	push.b[2] = r_hdrToneMap.GetBool() ? 1.0f : 0.0f;
	push.d[0] = classicBaked ? 6.0f : diagnostic ? 5.0f : illuminated ? 4.0f : 3.0f;
	push.d[1] = material.metallic;
	push.d[2] = material.roughness;
	push.d[3] = material.normalScale;
	prepared.blendLayer = blendLayer;
	prepared.geo = tri;
	prepared.pipeline = pipeline;
	prepared.layout = layout;
	prepared.setCount = authored ? 8 : 7;
	prepared.sets[7] = probeSet;
	prepared.dynamicCount = 1;
	prepared.dynamicOffsets[0] = uint32_t( offset );
	if ( baked != NULL ) {
		prepared.bakedProbes = authored;
		prepared.sets[7] = VK_Exec_BakedDescriptor( baked->images, probeSet );
		const int gridOffset = VK_Exec_InteractionUniformAlloc( baked->params, sizeof( baked->params ) );
		if ( prepared.sets[7] == VK_NULL_HANDLE || gridOffset < 0 ) { return VK_PBRPrepareFailed( "baked-resources" ); }
		prepared.setCount = 8;
		prepared.dynamicCount = 2;
		prepared.dynamicOffsets[1] = uint32_t( gridOffset );
	}
	return true;
}

struct vkPBRBakedView_t {
	const viewDef_t *view;
	bool ready, retargeted;
	int requested, submitted;
	int production;		// receivers composed in a display-referred frame
	int rejectedPrepared, restoredUniformBytes, restoredDescriptors;
	const char *reason;
	std::unordered_map<const drawSurf_t *, vkPBRPreparedDraw_t> draws;
};
static vkPBRBakedView_t vkPBRBakedView;

bool VK_PBR_BakedViewReady( const viewDef_t *view ) {
	return view != NULL && vkPBRBakedView.view == view && vkPBRBakedView.ready;
}

bool VK_PBR_BakedSurfaceOwned( const viewDef_t *view, const drawSurf_t *surf ) {
	return VK_HDRScene_Accumulating() && VK_PBR_BakedViewReady( view ) && vkPBRBakedView.retargeted
		&& vkPBRBakedView.draws.find( surf ) != vkPBRBakedView.draws.end();
}

void VK_PBR_PrepareBakedView( const viewDef_t *view ) {
	vkPBRBakedView.view = view;
	vkPBRBakedView.ready = false;
	vkPBRBakedView.retargeted = false;
	vkPBRBakedView.requested = vkPBRBakedView.submitted = vkPBRBakedView.production = 0;
	vkPBRBakedView.rejectedPrepared = vkPBRBakedView.restoredUniformBytes = vkPBRBakedView.restoredDescriptors = 0;
	vkPBRBakedView.reason = "disabled";
	vkPBRBakedView.draws.clear();
	if ( view == NULL ) { return; }
	if ( view->isSubview || view->superView != NULL || view->subviewSurface != NULL
			|| view->isXraySubview || view->renderView.viewID < 0 || ( view->renderFlags & RF_PORTAL_SKY ) != 0 ) {
		vkPBRBakedView.reason = "scope";
		return;
	}
	if ( !r_useLightGrid.GetBool() || r_skipDiffuse.GetBool() || view->renderWorld == NULL
			|| !view->renderWorld->AnyLightGridAvailable() ) {
		vkPBRBakedView.ready = true;
		return;
	}
	// The established modern baked contract requires linear HDR. HDR-off
	// views retain their existing complete fallback until separately qualified.
	if ( !r_hdrToneMap.GetBool() ) {
		vkPBRBakedView.reason = "hdr-required";
		return;
	}
	if ( r_skipAmbient.GetBool() || r_pbrDebug.GetInteger() != 0 ) {
		vkPBRBakedView.reason = "ambient-or-diagnostic";
		return;
	}
	VK_LightGrid_PrepareModernView( view );
	const int uniformCheckpoint = VK_Exec_InteractionUniformCheckpoint();
	const bool geometryCheckpoint = uniformCheckpoint >= 0 && VK_Exec_SharedInteractionGeometryCheckpoint();
	const bool descriptors = geometryCheckpoint && VK_Exec_PBRDescriptorCheckpoint();
	bool ready = descriptors;
	vkPBRBakedView.reason = "resources";
	for ( int i = 0; ready && i < view->numDrawSurfs; ++i ) {
		const drawSurf_t *surf = view->drawSurfs[i];
		if ( !VK_LightGrid_SurfaceRequestsBakedDiffuse( view, surf ) ) { continue; }
		if ( surf->material->SuppressInSubview() || surf->geo->numIndexes <= 0 ) { continue; }
		++vkPBRBakedView.requested;
		vkPBRBakedInput_t baked = {};
		baked.failure = vkPBRBakedView.requested > r_vkPBRBakedFailureAfter.GetInteger() ? r_vkPBRBakedFailure.GetInteger() : 0;
		ready = baked.failure != 1 && VK_LightGrid_PrepareModern( view, surf, baked.images, baked.params );
		if ( !ready ) { vkPBRBakedView.reason = "grid-contract"; break; }
		float mvp[16];
		VK_BuildSurfMVP( view, surf, mvp );
		vkPBRPreparedDraw_t draw;
		ready = VK_PBR_PrepareEnvironment( VK_Exec_ActiveCmd(), view, surf, surf->geo,
			mvp, 0.0f, false, draw, &baked );
		if ( ready ) { vkPBRBakedView.draws[surf] = draw; }
	}
	if ( ready ) {
		VK_Exec_PBRDescriptorCommit();
		VK_Exec_SharedInteractionGeometryCommit();
		vkPBRBakedView.ready = true;
		vkPBRBakedView.reason = "prepared";
	} else {
		vkPBRBakedView.rejectedPrepared = int( vkPBRBakedView.draws.size() );
		vkPBRBakedView.restoredUniformBytes = uniformCheckpoint >= 0 ? VK_Exec_InteractionUniformCheckpoint() - uniformCheckpoint : 0;
		if ( descriptors ) { vkPBRBakedView.restoredDescriptors = VK_Exec_PBRDescriptorRestore(); }
		if ( geometryCheckpoint ) { VK_Exec_SharedInteractionGeometryRestore(); }
		if ( uniformCheckpoint >= 0 ) { VK_Exec_InteractionUniformRestore( uniformCheckpoint ); }
		vkPBRBakedView.draws.clear();
	}
}

bool VK_PBR_RetargetBakedView( const viewDef_t *view ) {
	if ( !VK_PBR_BakedViewReady( view ) ) { return false; }
	if ( r_vkPBRBakedFailure.GetInteger() == 5 && vkPBRBakedView.requested > r_vkPBRBakedFailureAfter.GetInteger() ) {
		vkPBRBakedView.reason = "pipeline";
		return false;
	}
	VkPipeline pipelines[4] = {};
	for ( const auto &item : vkPBRBakedView.draws ) {
		const int variant = ( item.second.blendLayer ? 2 : 0 ) + ( item.second.bakedProbes ? 1 : 0 );
		if ( pipelines[variant] == VK_NULL_HANDLE ) {
			pipelines[variant] = item.second.blendLayer
				? VK_Exec_PBRBlendBakedEnvironmentPipeline( item.second.bakedProbes )
				: VK_Exec_BakedEnvironmentPipeline( item.second.bakedProbes );
		}
		if ( pipelines[variant] == VK_NULL_HANDLE ) { vkPBRBakedView.reason = "pipeline"; return false; }
	}
	for ( auto &item : vkPBRBakedView.draws ) {
		const int variant = ( item.second.blendLayer ? 2 : 0 ) + ( item.second.bakedProbes ? 1 : 0 );
		item.second.pipeline = pipelines[variant];
	}
	vkPBRBakedView.retargeted = true;
	return true;
}


// Every handle and buffer range is retained before framebuffer ownership.
static void VK_PBR_SubmitPrepared( VkCommandBuffer cmd, const vkPBRPreparedDraw_t &prepared,
		const float mvp[16], float alphaScale, bool transparent ) {
	VK_Exec_BindPreparedTriGeometry( cmd, VK_Exec_ActiveFrameSlot(),
		prepared.vertexOffset, prepared.indexOffset );
	vkInteractionPush_t push = prepared.push;
	memcpy( push.mvp, mvp, sizeof( push.mvp ) );
	push.a[3] = alphaScale;
	// Recorded draws replay after their light pass: the target they now write
	// decides their transfer, not the one current when they were recorded.
	push.b[3] = VK_HDRScene_DisplayReferredTarget() ? 1.0f : 0.0f;
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, prepared.pipeline );
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, prepared.layout,
		0, uint32_t( prepared.setCount ), prepared.sets,
		uint32_t( prepared.dynamicCount ), prepared.dynamicOffsets );
	vkCmdPushConstants( cmd, prepared.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
		0, sizeof( push ), &push );
	vkCmdSetDepthTestEnable( cmd, VK_TRUE );
	vkCmdSetDepthCompareOp( cmd, transparent ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_EQUAL );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	VK_Device_CountDrawIndexed( prepared.geo->numIndexes, prepared.geo->numVerts );
	vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( prepared.geo->numIndexes ), 1, 0, 0, 0 );
}

bool VK_PBR_NativeOpaqueSurface( const drawSurf_t *surf ) {
	vkPBRDirectInteraction_t material;
	return surf != NULL && surf->material != NULL && surf->material->HasPBR()
		&& surf->material->Coverage() != MC_TRANSLUCENT && VK_PBRDirectMaterial( surf, material );
}

bool VK_PBR_GridOwned( const viewDef_t *view, const drawSurf_t *surf ) {
	vkPBRDirectInteraction_t material;
	return !VK_HDRScene_Accumulating() && surf != NULL && surf->material != NULL
		&& surf->material->HasPBR() && VK_PBRDirectMaterial( surf, material );
}

bool VK_PBR_EnvironmentVisit( const viewDef_t *view, const drawSurf_t *surf ) {
	return r_pbrIBL.GetBool() || r_pbrDebug.GetInteger() != 0
		|| ( !VK_HDRScene_Accumulating() && VK_LightGrid_SurfaceRequestsBakedDiffuse( view, surf ) );
}

/*
A display-referred frame composes a native PBR receiver's baked light grid in
its environment pass, like the OpenGL owner (RB_GLPBR_EnvironmentPass): baked
diffuse weighted by the material (Fresnel, metalness, multi-bounce AO) beside
the environment specular, decoded to linear light and encoded once with the
draw. The classic grid pass skips the receiver (VK_PBR_GridOwned), so the grid
adds its light once. The laboratory linear scene prepares the same draws for
its whole view in advance instead (VK_PBR_PrepareBakedView).
*/
static const viewDef_t *vkPBRProductionGridView;
static int vkPBRProductionGridFrame = -1;

static bool VK_PBR_DrawProductionBaked( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const drawSurf_t *surf, const srfTriangles_t *tri, const float mvp[16] ) {
	if ( VK_HDRScene_Accumulating() || r_pbrDebug.GetInteger() != 0 || !surf->material->HasPBR()
			|| surf->material->Coverage() == MC_TRANSLUCENT
			|| !VK_LightGrid_SurfaceRequestsBakedDiffuse( viewDef, surf ) ) {
		return false;
	}
	if ( vkPBRProductionGridView != viewDef || vkPBRProductionGridFrame != backEnd.frameCount ) {
		VK_LightGrid_PrepareModernView( viewDef );
		vkPBRProductionGridView = viewDef;
		vkPBRProductionGridFrame = backEnd.frameCount;
	}
	vkPBRBakedInput_t baked = {};
	if ( !VK_LightGrid_PrepareModern( viewDef, surf, baked.images, baked.params ) ) {
		return false;
	}
	vkPBRPreparedDraw_t prepared;
	if ( !VK_PBR_PrepareEnvironment( cmd, viewDef, surf, tri, mvp, 0.0f, false, prepared, &baked ) ) {
		return false;
	}
	prepared.pipeline = prepared.blendLayer
		? VK_Exec_PBRBlendBakedEnvironmentPipeline( prepared.bakedProbes )
		: VK_Exec_BakedEnvironmentPipeline( prepared.bakedProbes );
	if ( prepared.pipeline == VK_NULL_HANDLE ) {
		return false;
	}
	VK_PBR_SubmitPrepared( cmd, prepared, mvp, 0.0f, false );
	++vkPBRBakedView.production;
	return true;
}

bool VK_PBR_DrawEnvironment( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const drawSurf_t *surf, const srfTriangles_t *tri, const float mvp[16],
		float alphaScale, bool composite ) {
	if ( VK_PBR_BakedSurfaceOwned( viewDef, surf ) ) {
		VK_PBR_SubmitPrepared( cmd, vkPBRBakedView.draws.find( surf )->second, mvp, 0.0f, false );
		++vkPBRBakedView.submitted;
		return true;
	}
	if ( alphaScale <= 0.0f && !composite && VK_PBR_DrawProductionBaked( cmd, viewDef, surf, tri, mvp ) ) {
		return true;
	}
	vkPBRPreparedDraw_t prepared;
	if ( !VK_PBR_PrepareEnvironment( cmd, viewDef, surf, tri, mvp, alphaScale, composite, prepared ) ) {
		return false;
	}
	VK_PBR_SubmitPrepared( cmd, prepared, mvp, alphaScale, surf->material->Coverage() == MC_TRANSLUCENT );
	return true;
}

bool VK_PBR_EmissionForStage( const drawSurf_t *surf, int stageIndex,
		idImage *&image, float color[ 4 ] ) {
	vkPBRDirectInteraction_t material;
	if ( !VK_PBRDirectMaterial( surf, material ) ) {
		return false;
	}
	const pbrMaterialInfo_t &info = surf->material->GetPBRInfo();
	if ( !info.emissive.present ) {
		return false;
	}
	const materialResourceTableRecord_t *record =
		R_MaterialResourceTable_FindRecordForMaterial( surf->material );
	const materialResourceTextureBinding_t *fallback =
		R_MaterialResourceTable_TextureBindingForSemantic( *record, MATERIAL_RESOURCE_TEXTURE_EMISSIVE );
	if ( fallback == NULL || fallback->stageIndex != stageIndex ) {
		return false;
	}
	image = info.emissive.image;
	for ( int component = 0; component < 3; ++component ) {
		color[component] = Max( 0.0f,
			VK_PBRRegisterValue( surf, info.emissiveColorRegisters[component], 0.0f ) );
	}
	color[3] = 1.0f;
	if ( r_pbrDebug.GetInteger() == 7 ) {
		// Emissive materials must still prove ownership with zero direct lights.
		image = globalImages->whiteImage;
		color[0] = color[2] = 0.0f;
		color[1] = 1.0f;
	}
	return true;
}

/*
====================
VK_DrawSingleInteraction

The Vulkan analog of RB_ARB2_DrawInteraction: streams the interaction
block into the uniform ring, binds the six cached image sets + the ring
set, pushes the 128B block, and draws the bound light-tris geometry.
====================
*/
// ---------------------------------------------------------------------------
// Native ordered PBR transparency
//
// A translucent surface never reaches the depth fill, so classic ownership is
// split in two: the light pass adds its lighting at depth LESS, and the
// authored source-alpha stage composites later, in the material walk's sort
// position. A native owner has to do both at once -- evaluate the whole BRDF
// per light AND composite the sum through the authored alpha -- which neither
// half can express on its own.
//
// So the light pass records the admitted draws instead of adding them, and the
// material walk replays them where the classic stage would have drawn: the
// full ambient mesh composites black with
// ( SRC_ALPHA, ONE_MINUS_SRC_ALPHA ), then every light adds with
// ( SRC_ALPHA, ONE ). A light may own only a triangle subset or a smaller
// scissor: neither can define the coverage of the transparent material.
//
// Every recorded draw has to be reproducible once its light is gone. Stencil
// shadow coverage is not: it is written and reset per light. The view-level
// admission below therefore declines the whole view as soon as a shadowing
// light reaches a translucent receiver, so a surface is never half owned.
// ---------------------------------------------------------------------------
static const int VK_PBR_TRANSPARENT_MAX_DRAWS = 256;

typedef struct vkPBRTransparentDraw_s {
	const viewDef_t *		viewDef;	// the view that recorded it
	const srfTriangles_t *	ambientGeo;	// identity shared with the material walk
	const drawSurf_t *		surf;		// retains the light scissor and entity identity
	vkPBRPreparedDraw_t		prepared;
} vkPBRTransparentDraw_t;

struct vkPBRTransparentSurface_t {
	const drawSurf_t *surf;
	int stageIndex;
	float alphaScale;
	bool environmentEnabled;
	bool replayDirect;
	vkPBRPreparedDraw_t coverage;
	vkPBRPreparedDraw_t environment;
};

static idList<vkPBRTransparentSurface_t> vkPBRTransparentSurfaces;

static vkPBRTransparentDraw_t	vkPBRTransparentDraws[ VK_PBR_TRANSPARENT_MAX_DRAWS ];
static int						vkPBRTransparentDrawCount;
static int						vkPBRTransparentCompositeCount;
static int						vkPBRTransparentSurfaceCount;

// R_CreateLightTris can hand a light a clipped copy of the surface; both it
// and the ambient surface the material walk draws name the same original.
static const srfTriangles_t *VK_PBRTransparentIdentity( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->geo == NULL ) {
		return NULL;
	}
	return surf->geo->ambientSurface != NULL ? surf->geo->ambientSurface : surf->geo;
}

static bool VK_PBRTransparentMatches( const vkPBRTransparentDraw_t &draw,
		const viewDef_t *viewDef, const drawSurf_t *surf ) {
	// Several entities can instance the same model's ambient triangles. Their
	// lighting and local-space uniforms must never be replayed for one another.
	return draw.viewDef == viewDef && draw.ambientGeo == VK_PBRTransparentIdentity( surf )
		&& draw.surf->space == surf->space;
}

static const vkPBRTransparentSurface_t *VK_PBRTransparentFindSurface( const drawSurf_t *surf ) {
	if ( surf == NULL ) {
		return NULL;
	}
	for ( int i = 0; i < vkPBRTransparentSurfaces.Num(); ++i ) {
		const vkPBRTransparentSurface_t &prepared = vkPBRTransparentSurfaces[i];
		if ( prepared.surf->space == surf->space
				&& prepared.surf->material == surf->material
				&& VK_PBRTransparentIdentity( prepared.surf ) == VK_PBRTransparentIdentity( surf ) ) {
			return &prepared;
		}
	}
	return NULL;
}

static bool VK_PBRTransparentMaterialAdmitted( const drawSurf_t *surf ) {
	return vkPBRTransparentView.admitted && vkPBRTransparentView.viewDef == backEnd.viewDef
		&& ( vkPBRTransparentView.preparing
			|| ( vkPBRTransparentView.ready && VK_PBRTransparentFindSurface( surf ) != NULL ) );
}

// The ambient walk normally uploads/binds before visiting its stages. Reuse
// the sealed range here too, so a memo collision cannot introduce a late
// allocation failure after native lighting has taken ownership.
bool VK_PBR_BindTransparentGeometry( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const drawSurf_t *surf ) {
	if ( vkPBRTransparentView.viewDef != viewDef || !vkPBRTransparentView.ready ) {
		return false;
	}
	const vkPBRTransparentSurface_t *surface = VK_PBRTransparentFindSurface( surf );
	if ( surface == NULL ) {
		return false;
	}
	VK_Exec_BindPreparedTriGeometry( cmd, VK_Exec_ActiveFrameSlot(),
		surface->coverage.vertexOffset, surface->coverage.indexOffset );
	return true;
}

/*
====================
VK_PBRTransparentViewAdmits

Mirrors the light loop's own shadowingEnabled test, one view ahead of it. A
shadowing light over a translucent receiver takes the stencil path whenever
shadow maps are off or incomplete, and stencil coverage cannot be replayed
after its light is finished -- so the view declines rather than owning a
surface for one light and returning it for the next.

The canonical bump/diffuse/specular topology emits at most one native record
per active light stage. Count that upper bound before any light draws, so a
full table returns the entire translucent view to classic ownership. Counting
only material topology (before device/resource admission) is conservative.
====================
*/
static bool VK_PBRTransparentViewAdmits( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		vkPBRTransparentView.reason = "no-view";
		return false;
	}
	if ( !r_rendererModernQuality.GetBool() || !r_pbrMaterials.GetBool()
			|| r_skipBump.GetBool() || r_skipDiffuse.GetBool() || r_skipSpecular.GetBool() ) {
		vkPBRTransparentView.reason = "disabled";
		return false;
	}
	for ( const viewLight_t *vLight = viewDef->viewLights ; vLight != NULL ; vLight = vLight->next ) {
		if ( vLight->translucentInteractions == NULL || vLight->lightShader == NULL ) {
			continue;
		}
		const bool hasCasters = vLight->globalShadows != NULL
				|| vLight->globalShadowMapCasters != NULL
				|| vLight->globalShadowMapDynamicCasters != NULL
				|| vLight->localShadows != NULL
				|| vLight->localShadowMapCasters != NULL
				|| vLight->localShadowMapDynamicCasters != NULL
				|| vLight->shadowMapIncompleteMapMask != 0
				|| vLight->shadowMapPrelightMapMissingMask != 0;
		if ( r_shadows.GetBool() && vLight->lightShader->LightCastsShadows()
				&& ( vLight->lightDef == NULL || !vLight->lightDef->parms.noShadows )
				&& hasCasters ) {
			vkPBRTransparentView.reason = "shadows";
			return false;
		}
		const idMaterial *lightShader = vLight->lightShader;
		if ( r_skipInteractions.GetBool() || lightShader->IsFogLight()
				|| lightShader->IsBlendLight() ) {
			continue;
		}
		int activeStages = 0;
		for ( int stageIndex = 0; stageIndex < lightShader->GetNumStages(); ++stageIndex ) {
			const shaderStage_t *stage = lightShader->GetStage( stageIndex );
			if ( vLight->shaderRegisters[ stage->conditionRegister ] != 0.0f ) {
				++activeStages;
			}
		}
		for ( const drawSurf_t *surf = vLight->translucentInteractions;
				surf != NULL; surf = surf->nextOnLight ) {
			if ( activeStages == 0 || surf->material == NULL || !surf->material->HasPBR()
					|| !VK_PBRTransparentStage( surf, NULL, NULL )
					|| !VK_PBRHasSingleClassicInteractionTopology( surf ) ) {
				continue;
			}
			if ( activeStages > VK_PBR_TRANSPARENT_MAX_DRAWS - vkPBRTransparentView.requiredAtLeast ) {
				// Saturation avoids overflow and does not pretend we scanned the
				// rest of the view after proving that it cannot fit.
				vkPBRTransparentView.requiredAtLeast = VK_PBR_TRANSPARENT_MAX_DRAWS + 1;
				vkPBRTransparentView.reason = "capacity";
				return false;
			}
			vkPBRTransparentView.requiredAtLeast += activeStages;
		}
	}
	vkPBRTransparentView.reason = "ready";
	return true;
}

// viewDef NULL simply disarms the table.
static void VK_PBRTransparentResetView( const viewDef_t *viewDef ) {
	vkPBRTransparentDrawCount = 0;
	vkPBRTransparentCompositeCount = 0;
	vkPBRTransparentSurfaceCount = 0;
	vkPBRTransparentSurfaces.SetNum( 0, false );
	memset( &vkPBRTransparentView, 0, sizeof( vkPBRTransparentView ) );
	vkPBRTransparentView.viewDef = viewDef;
	vkPBRTransparentView.requiredAtLeast = 0;
	vkPBRTransparentView.admitted = VK_PBRTransparentViewAdmits( viewDef );
}

void VK_PBR_PrintGfxInfo() {
	common->Printf( "Vulkan baked lighting: requested=%d ready=%d prepared=%d submitted=%d production=%d rejectedPrepared=%d restoredUniform=%d restoredDescriptors=%d reason='%s'\n",
		vkPBRBakedView.requested, vkPBRBakedView.ready ? 1 : 0, int( vkPBRBakedView.draws.size() ),
		vkPBRBakedView.submitted, vkPBRBakedView.production, vkPBRBakedView.rejectedPrepared, vkPBRBakedView.restoredUniformBytes,
		vkPBRBakedView.restoredDescriptors, vkPBRBakedView.reason != NULL ? vkPBRBakedView.reason : "none" );
	common->Printf( "Vulkan: native PBR transparency: admitted=%d reason=%s requiredAtLeast=%d capacity=%d recorded=%d composites=%d surfaces=%d ready=%d preparedRecords=%d restoredUniformBytes=%d restoredDescriptors=%d faultVisits=%d\n",
		vkPBRTransparentView.admitted ? 1 : 0,
		vkPBRTransparentView.reason != NULL ? vkPBRTransparentView.reason : "no-view",
		vkPBRTransparentView.requiredAtLeast, VK_PBR_TRANSPARENT_MAX_DRAWS,
		vkPBRTransparentDrawCount, vkPBRTransparentCompositeCount, vkPBRTransparentSurfaceCount,
		vkPBRTransparentView.ready ? 1 : 0, vkPBRTransparentView.preparedRecords,
		vkPBRTransparentView.restoredUniformBytes, vkPBRTransparentView.restoredDescriptors,
		vkPBRTransparentView.faultVisits );
}

// Capacity is decided before drawing. A broken bound is a programming error,
// not a reason to mix native BRDF data with the classic source-alpha stage.
static bool VK_PBRTransparentRecord( const drawSurf_t *surf, const srfTriangles_t *geo, const VkDescriptorSet *sets,
		int setCount, const uint32_t *dynamicOffsets, int dynamicCount,
		const vkInteractionPush_t &push ) {
	const srfTriangles_t *identity = VK_PBRTransparentIdentity( surf );
	if ( !vkPBRTransparentView.preparing || identity == NULL || setCount != 7
			|| dynamicCount != 1 || interPass.shadowActive
			|| vkPBRTransparentDrawCount >= vkPBRTransparentView.requiredAtLeast
			|| vkPBRTransparentDrawCount >= VK_PBR_TRANSPARENT_MAX_DRAWS ) {
		R_RenderThread_Error( "Vulkan PBR transparency record violates its view preflight" );
		return false;
	}

	vkPBRTransparentDraw_t &draw = vkPBRTransparentDraws[ vkPBRTransparentDrawCount ];
	memset( &draw, 0, sizeof( draw ) );
	vkPBRPreparedDraw_t &prepared = draw.prepared;
	prepared.pipeline = VK_Exec_TransparentInteractionPipeline( 0, false );
	prepared.layout = VK_Exec_InteractionPipelineLayout();
	if ( VK_PBRPrepareFault( 5 ) || prepared.pipeline == VK_NULL_HANDLE || prepared.layout == VK_NULL_HANDLE ) {
		return VK_PBRPrepareFailed( "direct-pipeline" );
	}
	if ( VK_PBRPrepareFault( 8 ) || !VK_Exec_PrepareTriGeometry( interPass.cmd, interPass.slot,
			geo, prepared.vertexOffset, prepared.indexOffset ) ) {
		return VK_PBRPrepareFailed( "direct-geometry" );
	}
	draw.viewDef = interPass.viewDef;
	draw.ambientGeo = identity;
	draw.surf = surf;
	prepared.geo = geo;
	memcpy( prepared.sets, sets, sizeof( VkDescriptorSet ) * (size_t)setCount );
	prepared.setCount = setCount;
	prepared.dynamicCount = dynamicCount;
	memcpy( prepared.dynamicOffsets, dynamicOffsets, sizeof( uint32_t ) * (size_t)dynamicCount );
	prepared.push = push;
	++vkPBRTransparentDrawCount;
	return true;
}

/*
====================
VK_PBR_DrawTransparentStage

The material walk's side of the contract: composite the complete surface once,
then add its recorded lights in the authored stage's sort position. An admitted
surface still owns its coverage and environment when no direct light reaches it.
====================
*/
bool VK_PBR_DrawTransparentStage( VkCommandBuffer cmd, const viewDef_t *viewDef,
		const drawSurf_t *drawSurf, const srfTriangles_t *tri, const float mvp[ 16 ],
		int stageIndex, float alphaScale ) {
	// Every world stage asks; keep the material scan behind the one test that
	// rejects all but the surfaces this can possibly own.
	if ( cmd == VK_NULL_HANDLE || drawSurf == NULL
			|| drawSurf->material == NULL
			|| drawSurf->material->Coverage() != MC_TRANSLUCENT
			|| !( alphaScale > 0.0f ) ) {
		return false;
	}
	if ( vkPBRTransparentView.viewDef != viewDef || !vkPBRTransparentView.ready ) {
		return false;
	}
	const vkPBRTransparentSurface_t *surface = VK_PBRTransparentFindSurface( drawSurf );
	if ( surface == NULL || surface->stageIndex != stageIndex ) {
		return false;
	}
	if ( surface->coverage.geo != tri || surface->alphaScale != alphaScale ) {
		R_RenderThread_Error( "Vulkan PBR transparency stage changed after preparation" );
		return true;
	}

	// Opacity belongs to the full ambient mesh, independent of which light is
	// first or how much of the mesh its receiver triangles/scissor cover.
	VK_PBR_SubmitPrepared( cmd, surface->coverage, mvp, alphaScale, true );
	for ( int i = 0 ; surface->replayDirect && i < vkPBRTransparentDrawCount ; i++ ) {
		const vkPBRTransparentDraw_t &draw = vkPBRTransparentDraws[ i ];
		if ( !VK_PBRTransparentMatches( draw, viewDef, drawSurf ) ) {
			continue;
		}
		VK_Exec_SetSurfScissor( cmd, viewDef, draw.surf, VK_Exec_ActiveFramebufferHeight() );
		VK_PBR_SubmitPrepared( cmd, draw.prepared, mvp, alphaScale, true );
		++vkPBRTransparentCompositeCount;
	}
	vkPBRTransparentSurfaceCount++;
	// The walk keeps drawing this surface's remaining stages with its own
	// geometry binding and ambient scissor, not the last light's subset.
	VK_Exec_SetSurfScissor( cmd, viewDef, drawSurf, VK_Exec_ActiveFramebufferHeight() );
	if ( surface->environmentEnabled ) {
		VK_PBR_SubmitPrepared( cmd, surface->environment, mvp, alphaScale, true );
	}
	VK_Exec_BindPreparedTriGeometry( cmd, VK_Exec_ActiveFrameSlot(),
		surface->coverage.vertexOffset, surface->coverage.indexOffset );
	return true;
}

static void VK_DrawSingleInteractionMode( const drawInteraction_t *din,
									  bool parallax,
									  float parallaxScale,
									  float parallaxBias,
									  bool allowNativePBR ) {
	if ( vkPBRTransparentView.preparing && vkPBRTransparentView.failed ) {
		return;
	}
	if ( din->bumpImage == NULL || din->lightFalloffImage == NULL || din->lightImage == NULL
			|| din->diffuseImage == NULL || din->specularImage == NULL ) {
		VK_PBRPrepareFailed( "direct-image" );
		return;
	}

	// shadowed lights bind set 7 (atlas + shadow block) and pass a second
	// dynamic offset; in RT shadow mode (shadowMode == 3), ring overflow falls
	// back cleanly to unshadowed lighting instead of dropping the surface lit draw.
	const bool rtShadowOverflowFallback = interPass.shadowActive && interPass.shadowMode == 3
		&& interPass.shadowSliceOffset < 0 && !vkPBRTransparentView.preparing
		&& interPass.pipelineUnshadowed != VK_NULL_HANDLE;
	const bool shadowDraw = interPass.shadowActive && !rtShadowOverflowFallback;
	if ( shadowDraw && interPass.shadowSliceOffset < 0 ) {
		return;
	}
	const int setCount = shadowDraw ? 8 : 7;
	const VkPipelineLayout layout = shadowDraw ? interPass.layoutShadowed : interPass.layout;
	vkPBRDirectInteraction_t pbr;
	const bool nativePBR = allowNativePBR && VK_PBRDirectInteraction( din, pbr );
	const bool blendPBR = nativePBR && pbr.blend.enabled;
	VkPipeline blendPipeline = VK_NULL_HANDLE;
	VkPipelineLayout activeLayout = layout;
	if ( blendPBR ) {
		if ( shadowDraw && interPass.shadowMode == 3 ) {
			blendPipeline = VK_RayTracing_ShadowInteractionPipeline( false, true );
			activeLayout = VK_RayTracing_ShadowInteractionPipelineLayout( true );
		} else {
			const bool blendShadow = shadowDraw && interPass.shadowMode != 3;
			blendPipeline = VK_Exec_PBRBlendInteractionPipeline( blendShadow ? interPass.shadowMode : 0 );
			activeLayout = VK_Exec_PBRBlendInteractionPipelineLayout( blendShadow );
		}
		if ( blendPipeline == VK_NULL_HANDLE || activeLayout == VK_NULL_HANDLE ) {
			return;
		}
	}
	if ( vkPBRTransparentView.preparing && !nativePBR ) {
		VK_PBRPrepareFailed( "direct-material" );
		return;
	}
	const srfTriangles_t *geo = nativePBR && din->surf->pbrLightGeo != NULL
		? din->surf->pbrLightGeo : din->surf->geo;
	if ( geo == NULL || geo->numIndexes <= 0 ) {
		// A geometric back face can have a lit interpolated PBR normal while
		// the classic interaction legitimately contains no triangles at all.
		return;
	}

	// An ambient light stage evaluates diffuse only, so it never reads
	// roughness. With separate maps its slot 5 carries the AO map instead.
	int pbrDataFlags = nativePBR ? ( pbr.dataFlags | VK_PBRBlendDataFlags( pbr ) ) : 0;
	idImage *pbrDataImage = nativePBR ? pbr.dataImage : NULL;
	if ( nativePBR && din->ambientLight && pbr.aoImage != NULL && ( pbr.dataFlags & 1 ) == 0 ) {
		pbrDataFlags = ( pbr.dataFlags & ~4 ) | 16;
		pbrDataImage = pbr.aoImage;
	}
	// An ambient light stands in for indirect light, so SSAO occludes it:
	// the field takes slot 0 when no separate metallic map needs it.
	idImage *screenAO = NULL;
	bool screenAOFlip = false;
	if ( nativePBR && din->ambientLight && pbr.metallicImage == NULL
			&& din->surf->material->Coverage() != MC_TRANSLUCENT
			&& VK_PostProcess_SSAOField( backEnd.viewDef, &screenAO, &screenAOFlip ) ) {
		pbrDataFlags |= 32 | ( screenAOFlip ? 64 : 0 );
	}
	VkDescriptorSet sets[ 8 ];
	if ( blendPBR ) {
		idImage *blendImages[ 4 ] = {
			screenAO != NULL ? screenAO : globalImages->whiteImage,
			pbr.blend.albedoImage,
			pbr.blend.normalImage,
			pbr.blend.dataImage,
		};
		sets[ 0 ] = VK_Exec_PBRBlendDescriptor( blendImages );
	} else {
		sets[ 0 ] = interPass.specTableSet;
		if ( nativePBR && pbr.metallicImage != NULL ) {
			sets[ 0 ] = VK_Exec_ImageDescriptor( pbr.metallicImage->GetDeviceHandle(), true );
		} else if ( screenAO != NULL ) {
			sets[ 0 ] = VK_Exec_ImageDescriptor( screenAO->GetDeviceHandle(), true );
		}
	}
	sets[ 1 ] = VK_Exec_ImageDescriptor( ( nativePBR ? pbr.normalImage : din->bumpImage )->GetDeviceHandle(), true );
	const unsigned int falloffHandle = din->lightFalloffImage->GetDeviceHandle();
	if ( falloffHandle != 0 && falloffHandle == interPass.lastLightFalloffHandle
			&& interPass.lastLightFalloffSet != VK_NULL_HANDLE ) {
		sets[ 2 ] = interPass.lastLightFalloffSet;
	} else {
		sets[ 2 ] = VK_Exec_ImageDescriptor( falloffHandle, true );
		interPass.lastLightFalloffHandle = falloffHandle;
		interPass.lastLightFalloffSet = sets[ 2 ];
	}
	const unsigned int lightHandle = din->lightImage->GetDeviceHandle();
	if ( lightHandle != 0 && lightHandle == interPass.lastLightImageHandle
			&& interPass.lastLightImageSet != VK_NULL_HANDLE ) {
		sets[ 3 ] = interPass.lastLightImageSet;
	} else {
		sets[ 3 ] = VK_Exec_ImageDescriptor( lightHandle, true );
		interPass.lastLightImageHandle = lightHandle;
		interPass.lastLightImageSet = sets[ 3 ];
	}
	sets[ 4 ] = VK_Exec_ImageDescriptor( ( nativePBR ? pbr.albedoImage : din->diffuseImage )->GetDeviceHandle(), true );
	sets[ 5 ] = VK_Exec_ImageDescriptor( ( nativePBR ? pbrDataImage : din->specularImage )->GetDeviceHandle(), true );
	sets[ 6 ] = VK_Exec_InteractionUniformSet();
	sets[ 7 ] = interPass.shadowSet;
	for ( int i = 0 ; i < setCount ; i++ ) {
		if ( VK_PBRPrepareFault( 6 ) || sets[ i ] == VK_NULL_HANDLE ) {
			VK_PBRPrepareFailed( "direct-descriptor" );
			return;
		}
	}

	vkInteractionBlock_t block;
	memcpy( block.localLightOrigin, din->localLightOrigin.ToFloatPtr(), sizeof( block.localLightOrigin ) );
	memcpy( block.localViewOrigin, din->localViewOrigin.ToFloatPtr(), sizeof( block.localViewOrigin ) );
	memcpy( block.lightProjectionS, din->lightProjection[0].ToFloatPtr(), sizeof( block.lightProjectionS ) );
	memcpy( block.lightProjectionT, din->lightProjection[1].ToFloatPtr(), sizeof( block.lightProjectionT ) );
	memcpy( block.lightProjectionQ, din->lightProjection[2].ToFloatPtr(), sizeof( block.lightProjectionQ ) );
	memcpy( block.lightFalloffS, din->lightProjection[3].ToFloatPtr(), sizeof( block.lightFalloffS ) );
	memcpy( block.bumpMatrixS, din->bumpMatrix[0].ToFloatPtr(), sizeof( block.bumpMatrixS ) );
	memcpy( block.bumpMatrixT, din->bumpMatrix[1].ToFloatPtr(), sizeof( block.bumpMatrixT ) );
	memcpy( block.diffuseMatrixS, din->diffuseMatrix[0].ToFloatPtr(), sizeof( block.diffuseMatrixS ) );
	memcpy( block.diffuseMatrixT, din->diffuseMatrix[1].ToFloatPtr(), sizeof( block.diffuseMatrixT ) );
	memcpy( block.specularMatrixS, din->specularMatrix[0].ToFloatPtr(), sizeof( block.specularMatrixS ) );
	memcpy( block.specularMatrixT, din->specularMatrix[1].ToFloatPtr(), sizeof( block.specularMatrixT ) );
	// the shader doubles the specular term (ARB2 doubles the env constant)
	memcpy( block.diffuseColor, din->diffuseColor.ToFloatPtr(), sizeof( block.diffuseColor ) );
	memcpy( block.specularColor, din->specularColor.ToFloatPtr(), sizeof( block.specularColor ) );
	memcpy( block.flatDiffuseParams, din->flatDiffuseParams.ToFloatPtr(), sizeof( block.flatDiffuseParams ) );
	// cel banding is decided per surface (RB_SetCelInteractionUniform)
	const bool celBanded = din->surf != NULL && R_CelShadingSurfaceActive( din->surf );
	block.celParams[ 0 ] = celBanded ? 1.0f : 0.0f;
	block.celParams[ 1 ] = (float)R_CelBandCount();
	block.celParams[ 2 ] = celBanded && r_celShadingSpecular.GetBool() ? 1.0f : 0.0f;
	block.celParams[ 3 ] = celBanded ? R_CelBandSoftness() : 0.0f;
	if ( nativePBR ) {
		VK_PBRWriteParallax( block, pbr );
		VK_PBRWriteBlendParams( block, pbr );
	}

	const int uboOffset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );
	if ( VK_PBRPrepareFault( 7 ) || uboOffset < 0 ) {
		VK_PBRPrepareFailed( "direct-uniform" );
		return;
	}

	// SVC packing exactly like the stock interaction.vfp (ICM_PACKED)
	vkInteractionPush_t push;
	memset( &push, 0, sizeof( push ) );
	memcpy( push.mvp, interPass.mvp, sizeof( push.mvp ) );
	switch ( din->vertexColor ) {
		case SVC_MODULATE:
			push.a[ 0 ] = 1.0f;
			push.a[ 1 ] = 0.0f;
			break;
		case SVC_INVERSE_MODULATE:
			push.a[ 0 ] = -1.0f;
			push.a[ 1 ] = 1.0f;
			break;
		default:	// SVC_IGNORE
			push.a[ 0 ] = 0.0f;
			push.a[ 1 ] = 1.0f;
			break;
	}
	push.a[ 2 ] = din->ambientLight ? 1.0f : 0.0f;
	if ( nativePBR ) {
		// PBR never reads the classic tangent-space ambient direction. Its
		// ambient light stage takes the material AO scalar from b.x instead,
		// and b.w selects display-referred output (PBRDisplayOutput).
		push.b[ 0 ] = pbr.ao;
		push.b[ 3 ] = VK_HDRScene_DisplayReferredTarget() ? 1.0f : 0.0f;
	} else {
		push.b[ 0 ] = interPass.ambientDir[ 0 ];
		push.b[ 1 ] = interPass.ambientDir[ 1 ];
		push.b[ 2 ] = interPass.ambientDir[ 2 ];
	}
	push.c[ 0 ] = parallaxScale;
	push.c[ 1 ] = parallaxBias;
	push.c[ 2 ] = parallax && !nativePBR ? 1.0f : 0.0f;
	if ( parallax && !nativePBR ) {
		// The retail guide's ray (pbr_direct.glsl RetailParallaxOffset): a.w the
		// most samples, |b.w| the fade end, negative with the self-shadow.
		float retail[ 4 ], fade[ 4 ];
		R_Parallax_RetailParameters( parallaxScale, parallaxBias, retail, fade );
		if ( retail[ 2 ] > 0.0f ) {
			push.a[ 3 ] = retail[ 2 ];
			push.b[ 3 ] = retail[ 3 ] > 0.5f ? -fade[ 1 ] : fade[ 1 ];
			R_Parallax_CountDraw();
		}
	}
	const bool enhanced = !nativePBR && interPass.enhancedChain;
	if ( nativePBR ) {
		push.c[ 0 ] = (float)pbrDataFlags;
		push.c[ 1 ] = (float)pbr.normalFormat;
		push.c[ 3 ] = r_vkPBRSpecularAA.GetBool() ? 1.0f : 0.0f;
	} else if ( enhanced ) {
		push.c[ 3 ] = 1.0f;	// enhanced_material.glsl
	}
	// Diagnostics and emission have one ambient/coverage owner. A light must
	// never add its own copy, including when multiple lights touch the surface.
	// A classic draw carries the r_enhancedMaterials tunables in d.yzw, the
	// values RB_MaterialInteractionSetEnhancementUniforms uploads on OpenGL.
	push.d[ 0 ] = nativePBR ? ( r_pbrDebug.GetInteger() != 0 ? 3.0f : 1.0f ) : 0.0f;
	push.d[ 1 ] = nativePBR ? pbr.metallic
		: enhanced ? Max( 0.0f, r_enhancedMaterialSpecularBoost.GetFloat() ) : 0.0f;
	push.d[ 2 ] = nativePBR ? pbr.roughness
		: enhanced ? idMath::ClampFloat( 0.0f, 1.0f, r_enhancedMaterialFresnel.GetFloat() ) : 0.0f;
	push.d[ 3 ] = nativePBR ? pbr.normalScale
		: enhanced ? idMath::ClampFloat( 0.5f, 2.0f, r_enhancedMaterialNormalScale.GetFloat() ) : 1.0f;

	// dynamic offsets consume in set order: set 6 interaction slice, then
	// (shadowed only) set 7 binding 1 shadow slice
	uint32_t dynamicOffsets[ 2 ];
	dynamicOffsets[ 0 ] = (uint32_t)uboOffset;
	dynamicOffsets[ 1 ] = (uint32_t)interPass.shadowSliceOffset;

	// Native ordered transparency: record the admitted draw instead of adding
	// it. The material walk composites the recorded lights through the authored
	// source alpha, in that stage's own sort position.
	if ( vkPBRTransparentView.preparing ) {
		if ( VK_PBRTransparentRecord( din->surf, geo, sets, setCount, dynamicOffsets,
				shadowDraw ? 2 : 1, push ) ) {
			interPass.nativePBRDrawCount++;
		}
		return;
	}
	if ( geo != din->surf->geo && !VK_Exec_BindTriGeometry( interPass.cmd, interPass.slot, geo ) ) {
		return;
	}

	if ( blendPBR ) {
		// Two-layer PBR blends widen set 0 to four samplers, so bind the blend
		// pipeline + full set range, draw, and restore the chain's stock pipeline.
		const bool blendShadow = shadowDraw;
		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, blendPipeline );
		vkCmdBindDescriptorSets( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, activeLayout,
				0, (uint32_t)( blendShadow ? 8 : 7 ), sets, blendShadow ? 2 : 1, dynamicOffsets );
		vkCmdPushConstants( interPass.cmd, activeLayout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
		VK_Device_CountDrawIndexed( geo->numIndexes, geo->numVerts );
		vkCmdDrawIndexed( interPass.cmd, VK_Device_DrawIndexCount( geo->numIndexes ), 1, 0, 0, 0 );
		interPass.imageSetsValid = false;
		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				interPass.shadowMode == 3 ? interPass.pipelineRTShadowed
				: interPass.shadowMode == 2 ? interPass.pipelinePointShadowed
				: interPass.shadowMode == 1 ? interPass.pipelineShadowed : interPass.pipelineUnshadowed );
	} else if ( rtShadowOverflowFallback ) {
		// Fall back cleanly to the unshadowed interaction pipeline for this draw,
		// then restore the RT-shadowed pipeline for subsequent draws in the chain.
		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.pipelineUnshadowed );
		vkCmdBindDescriptorSets( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.layout,
				0, 7, sets, 1, dynamicOffsets );
		vkCmdPushConstants( interPass.cmd, interPass.layout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
		VK_Device_CountDrawIndexed( geo->numIndexes, geo->numVerts );
		vkCmdDrawIndexed( interPass.cmd, VK_Device_DrawIndexCount( geo->numIndexes ), 1, 0, 0, 0 );
		interPass.imageSetsValid = false;
		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.pipelineRTShadowed );
	} else {
		// Sets 0-5 are pass/material-constant image sets. The interaction and
		// shadow-interaction pipeline layouts are built from the same set layouts
		// for sets 0..6 and the same push range (vk_GuiExecutor.cpp), so they are
		// compatible for sets 0..5 and a suffix rebind with either layout leaves
		// the untouched prefix defined. Sets 6..7 carry the per-draw dynamic
		// offsets and are always rebound; nothing else in this pass binds
		// descriptor sets on this command buffer, so the mirror below stays live.
		int firstChangedSet = interPass.imageSetsValid ? 6 : 0;
		if ( interPass.imageSetsValid ) {
			for ( int i = 0 ; i < 6 ; i++ ) {
				if ( sets[ i ] != interPass.lastImageSets[ i ] ) {
					firstChangedSet = i;
					break;
				}
			}
		}
		vkCmdBindDescriptorSets( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout,
				(uint32_t)firstChangedSet, (uint32_t)( setCount - firstChangedSet ),
				sets + firstChangedSet, shadowDraw ? 2 : 1, dynamicOffsets );
		memcpy( interPass.lastImageSets, sets, sizeof( interPass.lastImageSets ) );
		interPass.imageSetsValid = true;
		vkCmdPushConstants( interPass.cmd, layout,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
		VK_Device_CountDrawIndexed( geo->numIndexes, geo->numVerts );
		vkCmdDrawIndexed( interPass.cmd, VK_Device_DrawIndexCount( geo->numIndexes ), 1, 0, 0, 0 );
	}
	if ( geo != din->surf->geo && din->surf->geo->numIndexes > 0 ) {
		// Subsequent classic/material-program stages retain their own subset.
		VK_Exec_BindTriGeometry( interPass.cmd, interPass.slot, din->surf->geo );
	}
	interPass.drawCount++;
	if ( nativePBR ) {
		interPass.nativePBRDrawCount++;
	}
	if ( shadowDraw ) {
		interPass.shadowDrawCount++;
	}
}

static void VK_DrawSingleInteraction( const drawInteraction_t *din, bool allowNativePBR ) {
	VK_DrawSingleInteractionMode( din, false, 0.0f, 0.0f, allowNativePBR );
}

/*
====================
VK_SubmitInteraction

Port of RB_SubmittInteraction (tr_render.cpp:836): blackImage defaults for
missing diffuse/specular (and the r_skip* debug substitutions), flat
normal map for skipped bump, and the skip-if-nothing-would-draw rule.
====================
*/
static void VK_SubmitInteraction( drawInteraction_t *din, bool allowNativePBR ) {
	if ( !din->bumpImage ) {
		return;
	}

	if ( !din->diffuseImage || r_skipDiffuse.GetBool() ) {
		din->diffuseImage = globalImages->blackImage;
	}
	if ( !din->specularImage || r_skipSpecular.GetBool() || din->ambientLight ) {
		din->specularImage = globalImages->blackImage;
	}
	if ( !din->bumpImage || r_skipBump.GetBool() ) {
		din->bumpImage = globalImages->flatNormalMap;
	}

	// if we wouldn't draw anything, don't call the Draw function
	if (
		( ( din->diffuseColor[0] > 0 ||
		din->diffuseColor[1] > 0 ||
		din->diffuseColor[2] > 0 ) && din->diffuseImage != globalImages->blackImage )
		|| ( ( din->specularColor[0] > 0 ||
		din->specularColor[1] > 0 ||
		din->specularColor[2] > 0 ) && din->specularImage != globalImages->blackImage ) ) {
		VK_DrawSingleInteraction( din, allowNativePBR );
	}
}

/*
====================
VK_SubmitCustomLightingInteraction

Submit an authored Raven customLighting stage through the shared interaction
pipelines.  RB_ARB2_DrawCustomGLSLInteractionStage does not apply the stock
r_skipBump/r_skipDiffuse/r_skipSpecular substitutions to these stages, so the
Vulkan translation must leave all three authored maps intact as well.
====================
*/
static void VK_SubmitCustomLightingInteraction( drawInteraction_t *din,
												bool parallax,
												const float scaleBias[ 2 ] ) {
	if ( din->bumpImage == NULL || din->diffuseImage == NULL
			|| din->specularImage == NULL ) {
		return;
	}

	VK_DrawSingleInteractionMode( din, parallax, scaleBias[ 0 ], scaleBias[ 1 ], false );
}

/*
====================
VK_DrawCustomLightingStage

Translate one active glsl/Customlit or glsl/Parallaxbump stage into the
existing per-light drawInteraction_t ABI.  All six guide textures are
resolved by their authored semantic names; the stock interaction pipelines
therefore preserve unshadowed, projected-shadow, point-shadow, and stencil
receiver behavior without a parallel lighting implementation.
====================
*/
static void VK_DrawCustomLightingStage( const shaderStage_t *surfaceStage,
										const float *surfaceRegs,
										const float lightColor[ 4 ],
										const drawInteraction_t *lightInter ) {
	if ( surfaceStage == NULL || surfaceStage->newStage == NULL
			|| surfaceRegs == NULL || lightInter == NULL ) {
		return;
	}

	const newShaderStage_t *newStage = surfaceStage->newStage;
	if ( !newStage->customLighting || !newStage->glslProgram ) {
		return;
	}
	if ( surfaceRegs[ surfaceStage->conditionRegister ] == 0.0f ) {
		return;
	}

	const vkGLSLProgramFamily_t family =
		R_GetGLSLProgramFamily( newStage->glslProgramName );
	const bool native = family == VK_GLSL_PROGRAM_FAMILY_CUSTOM_LIT
		|| family == VK_GLSL_PROGRAM_FAMILY_PARALLAX_BUMP;
	if ( !native && !R_ValidateGLSLProgram( const_cast<newShaderStage_t *>( newStage ) ) ) { return; }

	drawInteraction_t customInter = *lightInter;
	if ( native ) {
		customInter.bumpImage =
			VK_ResolveCustomLightingTexture( newStage, "NormalMap", &customInter );
		customInter.diffuseImage =
			VK_ResolveCustomLightingTexture( newStage, "DiffuseMap", &customInter );
		customInter.specularImage =
			VK_ResolveCustomLightingTexture( newStage, "SpecularMap", &customInter );

		idImage *semanticFalloff =
			VK_ResolveCustomLightingTexture( newStage, "LightFalloffImage", &customInter );
		if ( semanticFalloff != NULL ) {
			customInter.lightFalloffImage = semanticFalloff;
		}
		idImage *semanticLight =
			VK_ResolveCustomLightingTexture( newStage, "LightImage", &customInter );
		if ( semanticLight != NULL ) {
			customInter.lightImage = semanticLight;
		}
	}

	idImage *unusedImage = NULL;
	idVec4 textureMatrix[ 2 ];
	float surfaceColor[ 4 ];
	VK_SetDrawInteraction( surfaceStage, surfaceRegs, &unusedImage,
		textureMatrix, surfaceColor );
	customInter.bumpMatrix[ 0 ] = textureMatrix[ 0 ];
	customInter.bumpMatrix[ 1 ] = textureMatrix[ 1 ];
	customInter.diffuseMatrix[ 0 ] = textureMatrix[ 0 ];
	customInter.diffuseMatrix[ 1 ] = textureMatrix[ 1 ];
	customInter.specularMatrix[ 0 ] = textureMatrix[ 0 ];
	customInter.specularMatrix[ 1 ] = textureMatrix[ 1 ];
	for ( int component = 0 ; component < 4 ; component++ ) {
		customInter.diffuseColor[ component ] =
			surfaceColor[ component ] * lightColor[ component ];
		customInter.specularColor[ component ] =
			surfaceColor[ component ] * lightColor[ component ];
	}
	customInter.vertexColor = surfaceStage->vertexColor;
	idImage *flatImage = native ? customInter.diffuseImage : globalImages->whiteImage;
	RB_ApplyFlatDiffuseStage( customInter.surf, &flatImage,
		customInter.diffuseColor.ToFloatPtr(), customInter.flatDiffuseParams );
	if ( native ) { customInter.diffuseImage = flatImage; }

	if ( !native ) {
		// The chain admission below selects stencil for authored receivers.
		// Keep its depth, culling, bias and stencil state while changing only
		// the program/descriptors; customLighting always accumulates ONE/ONE.
		oq4material::UniformBlock uniforms = {};
		std::array<float, 4> arrayParameters[oq4material::MaxArrayParameters * oq4material::MaxArrayElements] = {};
		if ( !VK_Exec_BuildAuthoredMaterialUniforms( interPass.viewDef, customInter.surf,
				surfaceStage, &customInter, uniforms, arrayParameters )
				|| !VK_MaterialPrograms_Bind( newStage, uniforms,
					GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHMASK, false, &customInter, arrayParameters ) ) { return; }
		const srfTriangles_t *geo = customInter.surf->geo;
		VK_Device_CountDrawIndexed( geo->numIndexes, geo->numVerts );
		vkCmdDrawIndexed( interPass.cmd, VK_Device_DrawIndexCount( geo->numIndexes ), 1, 0, 0, 0 );
		++interPass.drawCount;
		// The stock descriptor prefix is incompatible with authored programs.
		// The following stage may reuse this same light and space, so restore
		// its pipeline now and force all image sets to be rebound on its draw.
		interPass.imageSetsValid = false;
		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			interPass.shadowMode == 3 ? interPass.pipelineRTShadowed
			: interPass.shadowMode == 2 ? interPass.pipelinePointShadowed
			: interPass.shadowMode == 1 ? interPass.pipelineShadowed : interPass.pipelineUnshadowed );
		return;
	}

	const bool parallax = family == VK_GLSL_PROGRAM_FAMILY_PARALLAX_BUMP;
	float scaleBias[ 2 ];
	VK_CustomLightingScaleBias( newStage, surfaceRegs, scaleBias );
	VK_ReportCustomLightingFamily( family );
	VK_SubmitCustomLightingInteraction( &customInter, parallax, scaleBias );
}

/*
====================
VK_Inter_WriteShadowSlice

Per-space shadow block. Projected lights use a shadow-only 512B slice and the
GL contract (draw_arb2.cpp:8552-8581): every cascade's world clip planes are
localized to the surface's model space CPU-side, with composed atlas rects,
split depths, and per-cascade bias/normal-offset state. Point lights
(RB_GLSLPointShadowMap_
DrawInteraction contract): the model matrix rows (RB_ShadowMapModelMatrixRows),
the global light origin + far envelope, and the point bias scalars. Returns
the dynamic offset or -1 on ring overflow.
====================
*/
// r_shadowMapTranslucent*: the GL uTranslucentShadow* resolve uniforms. A
// negative translucent radius inherits the light's opaque filter radius.
static void VK_Inter_MomentParams( float params[ 4 ], const float opaqueFilterRadius ) {
	params[ 0 ] = r_shadowMapTranslucentDensity.GetFloat();
	params[ 1 ] = r_shadowMapTranslucentMinVariance.GetFloat();
	params[ 2 ] = r_shadowMapTranslucentBleedReduction.GetFloat();
	const float radius = r_shadowMapTranslucentFilterRadius.GetFloat();
	params[ 3 ] = radius >= 0.0f ? radius : opaqueFilterRadius;
}

static void VK_Inter_PrepareShadowBlockTemplate( void ) {
	interPass.cachedShadowBlockValid = false;
	const vkShadowLightState_t *state = interPass.shadowState;
	const vkShadowPassState_t *passState = interPass.shadowPassState;
	if ( state == NULL || passState == NULL ) {
		return;
	}

	if ( state->pointLight ) {
		vkPointShadowBlock_t &pointBlock = interPass.cachedPointShadowBlock;
		memset( &pointBlock, 0, sizeof( pointBlock ) );
		pointBlock.lightOriginFar[ 0 ] = state->pointLightOrigin[ 0 ];
		pointBlock.lightOriginFar[ 1 ] = state->pointLightOrigin[ 1 ];
		pointBlock.lightOriginFar[ 2 ] = state->pointLightOrigin[ 2 ];
		pointBlock.lightOriginFar[ 3 ] = state->pointFar;
		pointBlock.biasParams[ 0 ] = state->constantBias;
		pointBlock.biasParams[ 1 ] = state->normalBias;
		pointBlock.biasParams[ 2 ] = state->texelDepthBias;
		pointBlock.biasParams[ 3 ] = state->normalOffsetWorld;
		pointBlock.filterParams[ 0 ] =
				Max( 0.0f, r_shadowMapPointFilterRadius.GetFloat() );
		pointBlock.filterParams[ 1 ] = (float)idMath::ClampInt( 1, 13,
				r_shadowMapPointFilterTaps.GetInteger() );
		pointBlock.filterParams[ 2 ] = (float)idMath::ClampInt( 0, 2,
				r_shadowMapPointFilterMode.GetInteger() );
		pointBlock.filterParams[ 3 ] =
				2.0f / (float)Max( 1, state->tileSize );
		pointBlock.samplingParams[ 0 ] =
				r_shadowMapPointDepthCompare.GetBool() ? 1.0f : 0.0f;
		pointBlock.samplingParams[ 1 ] =
				VK_Inter_ShadowBlueNoiseTemporalPhase( interPass.viewDef );
		pointBlock.samplingParams[ 2 ] = state->vLight != NULL
				? idMath::ClampFloat( 0.0f, 1.0f, state->vLight->shadowMapFade ) : 0.0f;
		pointBlock.debugParams[ 0 ] = VK_ShadowMap_DebugModeValue();
		if ( passState->momentValid ) {
			memcpy( pointBlock.momentRect, passState->momentAtlas, sizeof( pointBlock.momentRect ) );
			VK_Inter_MomentParams( pointBlock.momentParams, pointBlock.filterParams[ 0 ] );
		}
		interPass.cachedShadowBlockValid = true;
		return;
	}

	vkShadowBlock_t &block = interPass.cachedProjectedShadowBlock;
	memset( &block, 0, sizeof( block ) );
	const shadowMapProjectedLightState_t &projected = state->projectedState;
	const int cascadeCount = idMath::ClampInt( 1,
			SHADOWMAP_PROJECTED_MAX_CASCADES, projected.cascadeCount );
	interPass.cachedProjectedCascadeCount = cascadeCount;

	memcpy( block.atlasRects, passState->atlasRects,
			sizeof( block.atlasRects ) );
	memcpy( block.splitDepths, projected.splitDepths,
			sizeof( block.splitDepths ) );
	memcpy( block.cascadeBiasScale, projected.biasScale,
			sizeof( block.cascadeBiasScale ) );
	R_ShadowMapProjectedTexelDepthSteps( projected, block.texelDepthStep );
	const float normalOffsetScale =
			Max( 0.0f, r_shadowMapNormalOffsetScale.GetFloat() );
	const bool distantNormalOffsetDepth = r_shadowMapDistantNormalOffsetDepth.GetBool();
	for ( int cascadeIndex = 0 ;
			cascadeIndex < SHADOWMAP_PROJECTED_MAX_CASCADES ;
			cascadeIndex++ ) {
		// < 0: per unit of the receiver's light depth (interaction_shadow.vert)
		block.normalOffsetWorld[ cascadeIndex ] =
				R_ShadowMapProjectedNormalOffsetWorld( projected, cascadeIndex,
				normalOffsetScale, distantNormalOffsetDepth );
	}

	block.biasParams[ 0 ] = r_shadowMapBias.GetFloat();
	block.biasParams[ 1 ] = r_shadowMapNormalBias.GetFloat();
	block.biasParams[ 2 ] = idMath::ClampFloat( 0.0f, 0.5f,
			r_shadowMapCascadeBlend.GetFloat() );
	block.biasParams[ 3 ] = (float)cascadeCount;
	// the texel of the image this pass samples: the view's atlas, or the
	// resident tile itself when the pass reads it where it lives
	const bool residentMap = passState->residentSet != VK_NULL_HANDLE
		&& passState->invMapSize > 0.0f;
	block.texelSize[ 0 ] = residentMap ? passState->invMapSize : state->invAtlasSize[ 0 ];
	block.texelSize[ 1 ] = residentMap ? passState->invMapSize : state->invAtlasSize[ 1 ];
	block.texelSize[ 2 ] = Max( 0.0f, r_shadowMapTexelBiasScale.GetFloat() );
	block.texelSize[ 3 ] = static_cast<float>( projected.wholeLightCascade + 1 );
	const shadowMapProjectedFilterSettings_t filterSettings =
			R_ShadowMapProjectedFilterSettings( state->vLight );
	block.filterParams[ 0 ] = filterSettings.filterRadius;
	block.filterParams[ 1 ] = (float)filterSettings.filterTaps;
	block.filterParams[ 2 ] = (float)filterSettings.filterMode;
	// PCSS-lite requires native blocker depths, irrespective of the general
	// projected compare preference.
	block.filterParams[ 3 ] = VK_Inter_ProjectedTapCompare(
			r_shadowMapDepthCompare.GetBool(), filterSettings.filterMode );
	block.pcssParams[ 0 ] = filterSettings.pcssLightRadius;
	if ( filterSettings.filterMode == 3 ) {
		block.pcssParams[ 0 ] = VK_Inter_ShadowBlueNoiseTemporalPhase( interPass.viewDef );
	}
	block.pcssParams[ 1 ] = filterSettings.pcssMaxRadius;
	block.pcssParams[ 2 ] = filterSettings.effectiveFilterRadius;
	block.pcssParams[ 3 ] = VK_Inter_PcssFlagAndSun(
			r_shadowMapReceiverPlaneBias.GetBool(),
			filterSettings.sunPenumbraTan );
	block.debugParams[ 0 ] = VK_ShadowMap_DebugModeValue();
	if ( block.debugParams[ 0 ] < 0.5f && state->vLight != NULL ) {
		block.debugParams[ 1 ] = idMath::ClampFloat( 0.0f, 1.0f, state->vLight->shadowMapFade );
	}
	if ( passState->unionLocalDepth ) {
		// Both blocks share the cascade layout; a tile-aligned UV translation
		// selects the global casters for every GLOBAL receiver depth sample.
		const vkShadowPassState_t &local = state->passes[VK_SHADOW_RECEIVER_LOCAL];
		block.debugParams[ 2 ] = local.atlasRects[ 0 ][ 0 ] - passState->atlasRects[ 0 ][ 0 ];
		block.debugParams[ 3 ] = local.atlasRects[ 0 ][ 1 ] - passState->atlasRects[ 0 ][ 1 ];
	}
	if ( passState->momentValid ) {
		memcpy( block.momentAtlas, passState->momentAtlas, sizeof( block.momentAtlas ) );
		VK_Inter_MomentParams( block.momentParams, filterSettings.filterRadius );
	}
	interPass.cachedShadowBlockValid = true;
}

static int VK_Inter_WriteShadowSlice( const viewEntity_t *space ) {
	const vkShadowLightState_t *state = interPass.shadowState;
	const vkShadowPassState_t *passState = interPass.shadowPassState;
	if ( state == NULL || passState == NULL || space == NULL ) {
		return -1;
	}
	if ( !interPass.cachedShadowBlockValid ) {
		VK_Inter_PrepareShadowBlockTemplate();
	}

	if ( state->pointLight ) {
		vkPointShadowBlock_t pointBlock = interPass.cachedPointShadowBlock;
		const float *m = space->modelMatrix;
		for ( int i = 0 ; i < 4 ; i++ ) {
			pointBlock.modelRow0[ i ] = m[ i * 4 + 0 ];
			pointBlock.modelRow1[ i ] = m[ i * 4 + 1 ];
			pointBlock.modelRow2[ i ] = m[ i * 4 + 2 ];
		}
		return VK_Exec_ShadowUniformAlloc( &pointBlock,
				sizeof( pointBlock ) );
	}

	vkShadowBlock_t block = interPass.cachedProjectedShadowBlock;
	const shadowMapProjectedLightState_t &projected = state->projectedState;
	const int cascadeCount = interPass.cachedProjectedCascadeCount;
	for ( int cascadeIndex = 0 ; cascadeIndex < cascadeCount ;
			cascadeIndex++ ) {
		idPlane localPlane;
		R_GlobalPlaneToLocal( space->modelMatrix,
				projected.clipPlanes[ cascadeIndex ][ 0 ], localPlane );
		memcpy( block.shadowRow0[ cascadeIndex ],
				localPlane.ToFloatPtr(), sizeof( block.shadowRow0[ 0 ] ) );
		R_GlobalPlaneToLocal( space->modelMatrix,
				projected.clipPlanes[ cascadeIndex ][ 1 ], localPlane );
		memcpy( block.shadowRow1[ cascadeIndex ],
				localPlane.ToFloatPtr(), sizeof( block.shadowRow1[ 0 ] ) );
		R_GlobalPlaneToLocal( space->modelMatrix,
				projected.clipPlanes[ cascadeIndex ][ 2 ], localPlane );
		memcpy( block.shadowRow2[ cascadeIndex ],
				localPlane.ToFloatPtr(), sizeof( block.shadowRow2[ 0 ] ) );
		R_GlobalPlaneToLocal( space->modelMatrix,
				projected.clipPlanes[ cascadeIndex ][ 3 ], localPlane );
		memcpy( block.shadowRow3[ cascadeIndex ],
				localPlane.ToFloatPtr(), sizeof( block.shadowRow3[ 0 ] ) );
	}

	// Column-major matrix row 2 negated, so dot(localPosition,row) is the
	// positive eye-space depth used by the shared cascade selection policy.
	const float *modelView = space->modelViewMatrix;
	block.viewDepthRow[ 0 ] = -modelView[ 2 ];
	block.viewDepthRow[ 1 ] = -modelView[ 6 ];
	block.viewDepthRow[ 2 ] = -modelView[ 10 ];
	block.viewDepthRow[ 3 ] = -modelView[ 14 ];

	return VK_Exec_ShadowUniformAlloc( &block, sizeof( block ) );
}

/*
====================
VK_Inter_SelectShadowMode

Binds the projected-shadowed, point-shadowed, or unshadowed interaction
pipeline for the next chain and selects the ownership pass's set-7
descriptor set (the shared atlas set, or that pass's cube set). Entering a
shadowed receiver pass invalidates the space tracking so its per-space
shadow slice is rewritten even when the light and space are unchanged.
====================
*/
static void VK_Inter_SelectShadowMode( const vkShadowLightState_t *state,
		const vkShadowPassState_t *passState ) {
	int wantMode = 0;
	if ( state != NULL && passState != NULL ) {
		wantMode = state->pointLight ? 2 : 1;
	} else {
		state = NULL;
		passState = NULL;
	}
	// Defensive downgrade only: the per-light admission block validates these
	// resources before a required receiver chain can reach this selector.
	if ( wantMode == 1 && ( interPass.pipelineShadowed == VK_NULL_HANDLE || interPass.shadowSetAtlas == VK_NULL_HANDLE ) ) {
		wantMode = 0;
		state = NULL;
		passState = NULL;
	}
	if ( wantMode == 2 && ( interPass.pipelinePointShadowed == VK_NULL_HANDLE
			|| passState->pointSet == VK_NULL_HANDLE ) ) {
		wantMode = 0;
		state = NULL;
		passState = NULL;
	}

	const VkDescriptorSet wantSet = ( wantMode == 2 ) ? passState->pointSet
		: ( wantMode == 1 && passState->residentSet != VK_NULL_HANDLE )
			? passState->residentSet : interPass.shadowSetAtlas;
	if ( wantMode == interPass.shadowMode
			&& state == interPass.shadowState
			&& passState == interPass.shadowPassState
			&& wantSet == interPass.shadowSet
			&& ( wantMode == 0 || interPass.cachedShadowBlockValid ) ) {
		return;
	}

	if ( wantMode != interPass.shadowMode ) {
		interPass.shadowMode = wantMode;
		VkPipeline pipeline = interPass.pipelineUnshadowed;
		if ( wantMode == 1 ) {
			pipeline = interPass.pipelineShadowed;
		} else if ( wantMode == 2 ) {
			pipeline = interPass.pipelinePointShadowed;
		}
		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	}
	interPass.shadowActive = wantMode != 0;
	interPass.shadowState = state;
	interPass.shadowPassState = passState;
	interPass.cachedShadowBlockValid = false;
	// A projected pass binds the view's atlas, or its own resident tile when
	// the shadow pass left it to be read where it lives.
	interPass.shadowSet = ( wantMode == 2 ) ? passState->pointSet
		: ( wantMode == 1 && passState->residentSet != VK_NULL_HANDLE )
			? passState->residentSet : interPass.shadowSetAtlas;
	if ( interPass.shadowActive ) {
		interPass.currentSpace = NULL;
		interPass.shadowSliceOffset = -1;
		VK_Inter_PrepareShadowBlockTemplate();
	}
}

/*
====================
VK_Inter_StencilClear

Per-light stencil clear (draw_arb2.cpp:11600-11608 contract):
vkCmdClearAttachments uses vLight->scissorRect when r_useScissor is on,
or RB_BeginDrawingView's view scissor when it is off. The selected rect is
converted from GL bottom-left to Vulkan top-left and clamped to the render
area. GL clears to the view-level latch (128, R_SafeStencilClearValue).
====================
*/
static void VK_Inter_StencilClear( const viewLight_t *vLight ) {
	const viewDef_t *viewDef = interPass.viewDef;
	const idScreenRect &rect = r_useScissor.GetBool()
			? vLight->scissorRect : viewDef->scissor;
	if ( rect.IsEmpty() ) {
		// A degenerate selected scissor clears (and later draws) nothing.
		return;
	}

	const int scX = viewDef->viewport.x1 + rect.x1;
	const int scYGL = viewDef->viewport.y1 + rect.y1;
	const int scW = rect.x2 - rect.x1 + 1;
	const int scH = rect.y2 - rect.y1 + 1;

	int x0 = scX > 0 ? scX : 0;
	int y0 = VK_Exec_ActiveLowerOrigin() ? scYGL : interPass.fbHeight - scYGL - scH;
	if ( y0 < 0 ) {
		y0 = 0;
	}
	int x1 = scX + scW;
	if ( x1 > interPass.fbWidth ) {
		x1 = interPass.fbWidth;
	}
	int y1 = VK_Exec_ActiveLowerOrigin() ? scYGL + scH : interPass.fbHeight - scYGL;
	if ( y1 > interPass.fbHeight ) {
		y1 = interPass.fbHeight;
	}
	if ( x1 <= x0 || y1 <= y0 ) {
		return;
	}

	VkClearAttachment clearAtt;
	memset( &clearAtt, 0, sizeof( clearAtt ) );
	clearAtt.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
	clearAtt.clearValue.depthStencil.stencil = 128;
	VkClearRect clearRect;
	memset( &clearRect, 0, sizeof( clearRect ) );
	clearRect.rect.offset.x = x0;
	clearRect.rect.offset.y = y0;
	clearRect.rect.extent.width = (uint32_t)( x1 - x0 );
	clearRect.rect.extent.height = (uint32_t)( y1 - y0 );
	clearRect.layerCount = 1;
	vkCmdClearAttachments( interPass.cmd, 1, &clearAtt, 1, &clearRect );
}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
static ID_INLINE int VK_Inter_MD5RBlendIndex( dword packedBlendIndices, int component ) {
	return static_cast<int>( ( packedBlendIndices >> ( component * 8 ) ) & 0xFFu );
}

static ID_INLINE idVec3 VK_Inter_MD5RTransformPosition( const float *transform, const idVec4 &position ) {
	return idVec3(
		transform[ 0 ] * position.x + transform[ 1 ] * position.y + transform[ 2 ] * position.z + transform[ 3 ] * position.w,
		transform[ 4 ] * position.x + transform[ 5 ] * position.y + transform[ 6 ] * position.z + transform[ 7 ] * position.w,
		transform[ 8 ] * position.x + transform[ 9 ] * position.y + transform[ 10 ] * position.z + transform[ 11 ] * position.w );
}

// CPU equivalent of md5rshadow1.vp/md5rshadow4.vp. The packed volume's
// homogeneous shadow selector is preserved separately; skinning always uses a
// positional w of one, matching the four-bone program's explicit R4.w = 1 and
// the one-bone buffer contract.
static bool VK_Inter_MD5RSkinShadowPosition( const rvMD5RVertexBufferDesc &vertexBuffer,
		int sourceVertexIndex, const rvMD5RPrimBatch &primBatch,
		const srfTriangles_t *tri, int transformBase, idVec3 &skinnedPosition ) {
	if ( tri == NULL || tri->skinToModelTransforms == NULL || tri->numSkinToModelTransforms <= 0
			|| sourceVertexIndex < 0 || sourceVertexIndex >= vertexBuffer.numVertices
			|| vertexBuffer.positions.Num() != vertexBuffer.numVertices ) {
		return false;
	}

	const bool hasBlendIndices = vertexBuffer.loadVertexFormat.hasBlendIndex
			&& vertexBuffer.blendIndices.Num() == vertexBuffer.numVertices;
	const bool hasBlendWeights = vertexBuffer.loadVertexFormat.hasBlendWeight
			&& vertexBuffer.blendWeights.Num() == vertexBuffer.numVertices;
	const int transformCount = Max( primBatch.numTransforms, 1 );
	const dword packedBlendIndices = hasBlendIndices ? vertexBuffer.blendIndices[ sourceVertexIndex ] : 0u;

	idVec4 position = vertexBuffer.positions[ sourceVertexIndex ];
	position.w = 1.0f;

	idVec4 weights;
	weights.Zero();
	weights.x = 1.0f;
	if ( hasBlendWeights ) {
		weights = vertexBuffer.blendWeights[ sourceVertexIndex ];
		// md5rshadow4.vp stores xyz and reconstructs the final influence.
		weights.w = 1.0f - weights.x - weights.y - weights.z;
	}

	skinnedPosition.Zero();
	const int influenceCount = hasBlendWeights ? 4 : 1;
	for ( int influence = 0 ; influence < influenceCount ; influence++ ) {
		const int localTransform = hasBlendIndices ? VK_Inter_MD5RBlendIndex( packedBlendIndices, influence ) : 0;
		if ( localTransform < 0 || localTransform >= transformCount ) {
			return false;
		}
		const int transformIndex = transformBase + localTransform;
		if ( transformIndex < 0 || transformIndex >= tri->numSkinToModelTransforms ) {
			return false;
		}
		const float weight = weights[ influence ];
		if ( weight != 0.0f ) {
			skinnedPosition += weight * VK_Inter_MD5RTransformPosition(
					tri->skinToModelTransforms + transformIndex * 16, position );
		}
	}
	return true;
}

static float VK_Inter_MD5RShadowVertexW( const rvMD5RVertexBufferDesc &vertexBuffer, int vertexIndex ) {
	const bool oneBoneSelector = vertexBuffer.loadVertexFormat.hasBlendIndex
			&& !vertexBuffer.loadVertexFormat.hasBlendWeight
			&& vertexBuffer.blendIndices.Num() == vertexBuffer.numVertices;
	if ( oneBoneSelector ) {
		// md5rshadow1.vp reads the selector from normalized attrib[1].w.
		return (float)( ( vertexBuffer.blendIndices[ vertexIndex ] >> 24 ) & 0xFFu ) * ( 1.0f / 255.0f );
	}
	return vertexBuffer.positions[ vertexIndex ].w;
}

static bool VK_Inter_PackedShadowHeaderValid( const srfTriangles_t *tri, int numPrimBatches ) {
	if ( tri == NULL || tri->indexes == NULL || numPrimBatches <= 0
			|| tri->numIndexes <= 0 || tri->numAllocedIndices < 0 ) {
		return false;
	}
	const int64_t headerWords = static_cast<int64_t>( numPrimBatches ) * 2;
	const int64_t requiredWords = static_cast<int64_t>( tri->numIndexes ) + headerWords;
	if ( requiredWords > tri->numAllocedIndices ) {
		return false;
	}
	int64_t total = 0;
	for ( int batch = 0 ; batch < numPrimBatches ; batch++ ) {
		const int64_t noCaps = tri->indexes[ batch * 2 + 0 ];
		const int64_t withCaps = tri->indexes[ batch * 2 + 1 ];
		if ( noCaps < 0 || withCaps < 0 || ( noCaps % 3 ) != 0 || ( withCaps % 3 ) != 0
				|| noCaps > withCaps || withCaps > tri->numIndexes - total ) {
			return false;
		}
		total += withCaps;
	}
	return total == tri->numIndexes;
}

// Decode, CPU-skin, upload, and draw the packed shadow batches. This is a
// correctness fallback for Vulkan until packed MD5R vertex buffers become
// first-class Vulkan resources; unlike the former skip it preserves moving
// character shadows and the retail cap/no-cap selection.
static bool VK_Inter_DrawPackedShadowSurface( const drawSurf_t *surf, bool drawCaps,
		bool external, VkStencilFaceFlags frontSidedFace, VkStencilFaceFlags backSidedFace,
		bool debugView ) {
	typedef struct vkPackedShadowBatchRange_s {
		int vertexStart;
		int vertexCount;
		int sourceIndexStart;
		int sourceIndexCount;
		int selectedIndexCount;
		int transformBase;
		int transformCount;
		int destVertexStart;
		int destIndexStart;
	} vkPackedShadowBatchRange_t;

	const srfTriangles_t *tri = surf != NULL ? surf->geo : NULL;
	const rvMD5RMesh *mesh = R_MD5R_GetMeshForTri( tri );
	const rvMD5RVertexBufferDesc *vertexBuffer = R_MD5R_GetShadowVertexBufferForTri( tri );
	if ( tri == NULL || mesh == NULL || vertexBuffer == NULL || mesh->primBatches.Num() <= 0
			|| vertexBuffer->numVertices <= 0 || vertexBuffer->positions.Num() != vertexBuffer->numVertices ) {
		return false;
	}
	const bool hasBlendIndices = vertexBuffer->loadVertexFormat.hasBlendIndex;
	const bool hasBlendWeights = vertexBuffer->loadVertexFormat.hasBlendWeight;
	if ( hasBlendWeights && !hasBlendIndices ) {
		return false;
	}
	if ( hasBlendIndices && vertexBuffer->blendIndices.Num() != vertexBuffer->numVertices ) {
		return false;
	}
	if ( hasBlendWeights && vertexBuffer->blendWeights.Num() != vertexBuffer->numVertices ) {
		return false;
	}
	const bool skinPackedVertices = hasBlendIndices
		&& tri->skinToModelTransforms != NULL
		&& tri->numSkinToModelTransforms > 0;

	const int numBatches = mesh->primBatches.Num();
	const bool headered = VK_Inter_PackedShadowHeaderValid( tri, numBatches );
	const rvMD5RIndexBufferDesc *indexBuffer = headered ? NULL : R_MD5R_GetShadowIndexBufferForTri( tri );
	if ( !headered && ( indexBuffer == NULL || indexBuffer->numIndices <= 0
			|| indexBuffer->indices.Num() != indexBuffer->numIndices ) ) {
		return false;
	}

	// Retail packed MD5R volumes expose only sidewalls and cap-inclusive
	// partitions. The caller folds the classic "no front caps" selection
	// into the cap-inclusive stream explicitly, avoiding ambiguous equal
	// counts after the front end disables external-shadow optimization.
	const glIndex_t *header = headered ? tri->indexes : NULL;
	const glIndex_t *headeredIndexes = headered ? tri->indexes + 2 * numBatches : NULL;
	idTempArray<vkPackedShadowBatchRange_t> ranges( static_cast<unsigned int>( numBatches ) );
	int64_t totalVertexCount = 0;
	int64_t totalSelectedIndexCount = 0;
	int64_t headeredSourceIndex = 0;
	int64_t transformBase = 0;

	// Validate every batch and build all draw ranges before recording the
	// first stencil write. This keeps malformed packed data and ring failures
	// from leaving a partially stamped volume.
	for ( int batchIndex = 0 ; batchIndex < numBatches ; batchIndex++ ) {
		const rvMD5RPrimBatch &batch = mesh->primBatches[ batchIndex ];
		vkPackedShadowBatchRange_t &range = ranges[ batchIndex ];
		memset( &range, 0, sizeof( range ) );
		if ( batch.numTransforms < 0 ) {
			return false;
		}
		const int transformCount = Max( batch.numTransforms, 1 );
		const int vertexStart = batch.shadowVolGeoSpec.vertexStart;
		const int vertexCount = batch.shadowVolGeoSpec.vertexCount;
		if ( !batch.hasShadowGeoSpec || vertexStart < 0 || vertexCount <= 0
				|| vertexStart > vertexBuffer->numVertices
				|| vertexCount > vertexBuffer->numVertices - vertexStart ) {
			return false;
		}

		int64_t indexCount = 0;
		int64_t totalIndexCount = 0;
		int64_t sourceIndexStart = 0;
		if ( headered ) {
			const int64_t noCaps = header[ batchIndex * 2 + 0 ];
			totalIndexCount = header[ batchIndex * 2 + 1 ];
			indexCount = drawCaps ? totalIndexCount : noCaps;
			sourceIndexStart = headeredSourceIndex;
			if ( totalIndexCount > tri->numIndexes - headeredSourceIndex ) {
				return false;
			}
			headeredSourceIndex += totalIndexCount;
		} else {
			if ( batch.shadowVolGeoSpec.primitiveCount < 0
					|| batch.numShadowPrimitivesNoCaps < 0 ) {
				return false;
			}
			totalIndexCount = static_cast<int64_t>( batch.shadowVolGeoSpec.primitiveCount ) * 3;
			const int64_t noCaps = static_cast<int64_t>( batch.numShadowPrimitivesNoCaps ) * 3;
			sourceIndexStart = batch.shadowVolGeoSpec.indexStart;
			if ( sourceIndexStart < 0 || totalIndexCount < 0 || noCaps < 0
					|| noCaps > totalIndexCount
					|| sourceIndexStart > indexBuffer->numIndices
					|| totalIndexCount > indexBuffer->numIndices - sourceIndexStart ) {
				return false;
			}
			indexCount = drawCaps ? totalIndexCount : noCaps;
		}

		if ( skinPackedVertices
				&& ( transformBase > tri->numSkinToModelTransforms
					|| transformCount > tri->numSkinToModelTransforms - transformBase ) ) {
			return false;
		}
		if ( totalVertexCount > INT_MAX - vertexCount
				|| totalSelectedIndexCount > INT_MAX - indexCount
				|| transformBase > INT_MAX - transformCount ) {
			return false;
		}

		const glIndex_t *sourceIndexes = headered
				? headeredIndexes + sourceIndexStart
				: indexBuffer->indices.Ptr() + sourceIndexStart;
		for ( int64_t index = 0 ; index < indexCount ; index++ ) {
			const int64_t sourceIndex = sourceIndexes[ index ];
			if ( sourceIndex < vertexStart
					|| sourceIndex >= static_cast<int64_t>( vertexStart ) + vertexCount ) {
				return false;
			}
		}

		range.vertexStart = vertexStart;
		range.vertexCount = vertexCount;
		range.sourceIndexStart = static_cast<int>( sourceIndexStart );
		range.sourceIndexCount = static_cast<int>( totalIndexCount );
		range.selectedIndexCount = static_cast<int>( indexCount );
		range.transformBase = static_cast<int>( transformBase );
		range.transformCount = transformCount;
		range.destVertexStart = static_cast<int>( totalVertexCount );
		range.destIndexStart = static_cast<int>( totalSelectedIndexCount );

		totalVertexCount += vertexCount;
		totalSelectedIndexCount += indexCount;
		transformBase += transformCount;
	}
	if ( totalSelectedIndexCount <= 0 || totalVertexCount <= 0
			|| ( headered && headeredSourceIndex != tri->numIndexes ) ) {
		return false;
	}

	idTempArray<shadowCache_t> verts( static_cast<unsigned int>( totalVertexCount ) );
	idTempArray<glIndex_t> indexes( static_cast<unsigned int>( totalSelectedIndexCount ) );

	for ( int batchIndex = 0 ; batchIndex < numBatches ; batchIndex++ ) {
		const rvMD5RPrimBatch &batch = mesh->primBatches[ batchIndex ];
		const vkPackedShadowBatchRange_t &range = ranges[ batchIndex ];
		for ( int vertex = 0 ; vertex < range.vertexCount ; vertex++ ) {
			const int sourceVertex = range.vertexStart + vertex;
			idVec3 position = vertexBuffer->positions[ sourceVertex ].ToVec3();
			if ( skinPackedVertices
					&& !VK_Inter_MD5RSkinShadowPosition( *vertexBuffer, sourceVertex, batch,
							tri, range.transformBase, position ) ) {
				return false;
			}
			verts[ range.destVertexStart + vertex ].xyz.Set(
					position.x, position.y, position.z,
					VK_Inter_MD5RShadowVertexW( *vertexBuffer, sourceVertex ) );
		}

		const glIndex_t *sourceIndexes = headered
				? headeredIndexes + range.sourceIndexStart
				: indexBuffer->indices.Ptr() + range.sourceIndexStart;
		for ( int index = 0 ; index < range.selectedIndexCount ; index++ ) {
			const int rebased = sourceIndexes[ index ] - range.vertexStart;
			indexes[ range.destIndexStart + index ] =
					range.destVertexStart + rebased;
		}
	}

	if ( !VK_Exec_BindRawShadowGeometry( interPass.cmd, interPass.slot,
			verts.Ptr(), static_cast<int>( totalVertexCount ),
			indexes.Ptr(), static_cast<int>( totalSelectedIndexCount ) ) ) {
		return false;
	}

	bool drewAnything = false;
	for ( int batchIndex = 0 ; batchIndex < numBatches ; batchIndex++ ) {
		const vkPackedShadowBatchRange_t &range = ranges[ batchIndex ];
		if ( range.selectedIndexCount <= 0 ) {
			continue;
		}
		const uint32_t drawCount = r_singleTriangle.GetBool()
				? static_cast<uint32_t>( Min( 3, range.selectedIndexCount ) )
				: static_cast<uint32_t>( range.selectedIndexCount );
		if ( debugView ) {
			// r_showShadows: the bound debug pipeline colors the volume once,
			// as GL draws packed volumes through md5rshadow*.vp
			vkCmdDrawIndexed( interPass.cmd, drawCount, 1,
					static_cast<uint32_t>( range.destIndexStart ), 0, 0 );
			interPass.volumeDrawCount++;
			backEnd.pc.c_shadowElements++;
			backEnd.pc.c_shadowIndexes += range.selectedIndexCount;
			backEnd.pc.c_shadowVertexes += range.vertexCount;
			drewAnything = true;
			continue;
		}
		if ( !external ) {
			vkCmdSetStencilOp( interPass.cmd, frontSidedFace, VK_STENCIL_OP_KEEP,
					VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_COMPARE_OP_ALWAYS );
			vkCmdSetStencilOp( interPass.cmd, backSidedFace, VK_STENCIL_OP_KEEP,
					VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_COMPARE_OP_ALWAYS );
			vkCmdDrawIndexed( interPass.cmd, drawCount, 1,
					static_cast<uint32_t>( range.destIndexStart ), 0, 0 );
			interPass.volumeDrawCount++;
			interPass.volumePreloadCount++;
			backEnd.pc.c_shadowElements++;
			backEnd.pc.c_shadowIndexes += range.selectedIndexCount;
			backEnd.pc.c_shadowVertexes += range.vertexCount;
		}

		vkCmdSetStencilOp( interPass.cmd, frontSidedFace, VK_STENCIL_OP_KEEP,
				VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS );
		vkCmdSetStencilOp( interPass.cmd, backSidedFace, VK_STENCIL_OP_KEEP,
				VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS );
		vkCmdDrawIndexed( interPass.cmd, drawCount, 1,
				static_cast<uint32_t>( range.destIndexStart ), 0, 0 );
		interPass.volumeDrawCount++;
		backEnd.pc.c_shadowElements++;
		backEnd.pc.c_shadowIndexes += range.selectedIndexCount;
		backEnd.pc.c_shadowVertexes += range.vertexCount;
		drewAnything = true;
	}
	return drewAnything;
}
#endif

/*
====================
VK_StencilShadowPass

Port of RB_StencilShadowPass + RB_T_Shadow (draw_common.cpp:7381-7444,
:7207-7362) in the two-sided single-pass formulation ONLY: wrap ops and
separate per-face stencil state are core Vulkan, so the GL capability gate
(glStencilOpSeparate && GL_INCR_WRAP, :7420-7423) is unconditionally
satisfied and the cull-flipped two-pass fallback never runs.

Enter/exit stencil contract: the caller latched GEQUAL/128/KEEP after the
per-light clear; this pass flips the per-face ops to ALWAYS + wrap writes
for the volume draws and restores GEQUAL/128/KEEP (the GL exit at
:7442-7443) so the light's interactions draw under the exit state.

Face mapping (derivation, following the E/F cull-mapping precedent): the
executor's negative-height viewport preserves GL winding parity under
VK_FRONT_FACE_COUNTER_CLOCKWISE, so CT_FRONT_SIDED maps to
VK_CULL_MODE_FRONT_BIT in non-mirror views (the Draw3DView depth fill /
GL_Cull's glCullFace(GL_FRONT) convention) — i.e. a triangle GL classifies
GL_BACK is a Vulkan back face. RB_T_Shadow assigns the legacy
CT_FRONT_SIDED ops to frontSidedFace = isMirror ? GL_FRONT : GL_BACK
(:7321), so those ops land on VK_STENCIL_FACE_BACK_BIT in non-mirror views
and flip for mirrors.

r_showShadows replaces the stencil writes with the volumes drawn in color,
exactly as RB_T_Shadow does: no stencil is written, so the light's receivers
draw unshadowed while the volumes are visible.
====================
*/
static bool VK_StencilShadowPass( const drawSurf_t *drawSurfs ) {
	if ( drawSurfs == NULL ) {
		return true;
	}
	if ( !r_shadows.GetBool() ) {
		return false;
	}

	VkCommandBuffer cmd = interPass.cmd;
	bool complete = true;

	// RB_StencilShadowPass: 2 draws filled and additive under depth LESS
	// without depth writes; 1 and 3 draw lines that write depth, test ALWAYS.
	const int showShadows = r_showShadows.GetInteger();
	VkPipeline debugPipeline = VK_NULL_HANDLE;
	if ( showShadows != 0 ) {
		debugPipeline = VK_Exec_StencilShadowDebugPipeline( showShadows != 2 );
	}
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			debugPipeline != VK_NULL_HANDLE ? debugPipeline : interPass.pipelineStencilShadow );

	// GL_State(GLS_DEPTHMASK | GLS_COLORMASK | GLS_ALPHAMASK |
	// GLS_DEPTHFUNC_LESS): color writes are off in the pipeline; depth
	// tests LEQUAL with writes off
	vkCmdSetDepthTestEnable( cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( cmd, debugPipeline != VK_NULL_HANDLE && showShadows != 2 ? VK_TRUE : VK_FALSE );
	vkCmdSetDepthCompareOp( cmd, debugPipeline != VK_NULL_HANDLE && showShadows != 2
			? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_LESS_OR_EQUAL );
	if ( debugPipeline != VK_NULL_HANDLE ) {
		// The visualization replaces the stencil writes (glDisable(GL_STENCIL_TEST)).
		vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	}

	// glPolygonOffset(r_shadowPolygonFactor, -r_shadowPolygonOffset): the
	// defaults (0, -1) give constant +1, slope 0 — bias IS on by default.
	// GL units map to the Vulkan constant factor and GL factor to the
	// slope factor (the Phase E polygon-offset mapping)
	const bool shadowBias = r_shadowPolygonFactor.GetFloat() != 0.0f || r_shadowPolygonOffset.GetFloat() != 0.0f;
	if ( shadowBias ) {
		vkCmdSetDepthBiasEnable( cmd, VK_TRUE );
		vkCmdSetDepthBias( cmd, -r_shadowPolygonOffset.GetFloat(), 0.0f, r_shadowPolygonFactor.GetFloat() );
	}

	// GL_Cull(CT_TWO_SIDED): both faces rasterize in one draw
	vkCmdSetCullMode( cmd, VK_CULL_MODE_NONE );

	const bool useDepthBounds =
			vkCtx.depthBoundsSupported && r_useDepthBoundsTest.GetBool();
	if ( useDepthBounds ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_TRUE );
	}

	// see the face-mapping derivation above
	const VkStencilFaceFlags frontSidedFace = interPass.viewDef->isMirror ? VK_STENCIL_FACE_FRONT_BIT : VK_STENCIL_FACE_BACK_BIT;
	const VkStencilFaceFlags backSidedFace = interPass.viewDef->isMirror ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;

	for ( const drawSurf_t *surf = drawSurfs ; surf ; surf = surf->nextOnLight ) {
		const srfTriangles_t *tri = surf->geo;
		if ( tri == NULL ) {
			interPass.volumeSkipCount++;
			complete = false;
			continue;
		}
		const bool packedPrimBatches = R_TriHasPrimBatchMesh( tri );
		if ( tri->numIndexes <= 0 ) {
			continue;
		}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
		// Packed MD5R volumes are decoded and streamed after the retail
		// cap/no-cap count is selected below. Classic volumes retain the
		// shadowCache/index binding path.
		if ( !packedPrimBatches
				&& ( tri->shadowCache == NULL || tri->indexes == NULL
					|| !VK_Exec_BindShadowGeometry( cmd, interPass.slot, tri ) ) ) {
			interPass.volumeSkipCount++;
			complete = false;
			continue;
		}
#else
		if ( packedPrimBatches || tri->shadowCache == NULL || tri->indexes == NULL
				|| !VK_Exec_BindShadowGeometry( cmd, interPass.slot, tri ) ) {
			interPass.volumeSkipCount++;
			complete = false;
			continue;
		}
#endif
		VK_Exec_SetSurfScissor( cmd, interPass.viewDef, surf, interPass.fbHeight );

		// space change: MVP (depth hacks included) + weapon depth-range,
		// sharing the pass tracking so the interleaved volume/interaction
		// chains never rebuild redundantly (VK_BuildSurfMVP is the same
		// function both walks use)
		if ( surf->space != interPass.currentSpace ) {
			interPass.currentSpace = surf->space;
			VK_BuildSurfMVP( interPass.viewDef, surf, interPass.mvp );
			const bool wantWeaponRange = surf->space->weaponDepthHack;
			if ( wantWeaponRange != interPass.weaponDepthRange ) {
				interPass.weaponDepthRange = wantWeaponRange;
				interPass.viewport.maxDepth = wantWeaponRange ? 0.5f : 1.0f;
				vkCmdSetViewport( cmd, 0, 1, &interPass.viewport );
			}
		}

		// the local light origin rides the shared push block (the env[4]
		// PP_LIGHT_ORIGIN contract, w = 0; draw_common.cpp:7211-7222).
		// With r_useShadowVertexProgram 0 the front-end bakes CPU-projected
		// caches whose w==0 verts are ALREADY light-relative directions —
		// push a zero origin so the shader's subtract becomes the
		// fixed-function pass-through
		vkInteractionPush_t push;
		memset( &push, 0, sizeof( push ) );
		memcpy( push.mvp, interPass.mvp, sizeof( push.mvp ) );
		if ( packedPrimBatches || r_useShadowVertexProgram.GetBool() ) {
			idVec4 localLight;
			R_GlobalPointToLocal( surf->space->modelMatrix, backEnd.vLight->globalLightOrigin, localLight.ToVec3() );
			localLight.w = 0.0f;
			memcpy( push.a, localLight.ToFloatPtr(), sizeof( push.a ) );
		}
		vkCmdPushConstants( cmd, interPass.layoutStencilShadow,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );

		// we always draw the sil planes, but we may not need to draw the
		// front or rear caps (RB_T_Shadow :7238-7268, verbatim)
		int numIndexes;
		bool external = false;
		bool packedCapInclusive = true;

		if ( !r_useExternalShadows.GetInteger() ) {
			numIndexes = tri->numIndexes;
		} else if ( r_useExternalShadows.GetInteger() == 2 ) { // force to no caps for testing
			numIndexes = tri->numShadowIndexesNoCaps;
			packedCapInclusive = false;
		} else if ( !( surf->dsFlags & DSF_VIEW_INSIDE_SHADOW ) ) {
			// if we aren't inside the shadow projection, no caps are ever needed
			numIndexes = tri->numShadowIndexesNoCaps;
			external = true;
			packedCapInclusive = false;
		} else if ( !backEnd.vLight->viewInsideLight && !( tri->shadowCapPlaneBits & SHADOW_CAP_INFINITE ) ) {
			// if we are inside the shadow projection, but outside the light,
			// and drawing a non-infinite shadow, we can skip some caps
			if ( backEnd.vLight->viewSeesShadowPlaneBits & tri->shadowCapPlaneBits ) {
				// we can see through a rear cap, so we need to draw it, but
				// we can skip the caps on the actual surface
				numIndexes = tri->numShadowIndexesNoFrontCaps;
			} else {
				// we don't need to draw any caps
				numIndexes = tri->numShadowIndexesNoCaps;
				packedCapInclusive = false;
			}
			external = true;
		} else {
			// must draw everything
			numIndexes = tri->numIndexes;
		}

		// If this surface could not use external shadow optimizations, the
		// front end already forced the "no caps" index counts back to the
		// full count; treat it as internal to keep the robust stencil path
		if ( numIndexes == tri->numIndexes ) {
			external = false;
			packedCapInclusive = true;
		}
		if ( numIndexes <= 0 ) {
			continue;
		}

		if ( useDepthBounds ) {
			const float minDepth = idMath::ClampFloat( 0.0f, 1.0f,
					surf->scissorRect.zmin );
			const float maxDepth = idMath::ClampFloat( minDepth, 1.0f,
					surf->scissorRect.zmax );
			vkCmdSetDepthBounds( cmd, minDepth, maxDepth );
		}

		const bool surfaceMirrored = VK_Exec_SurfaceMirrored( surf );
		const VkStencilFaceFlags surfFrontFace = surfaceMirrored ? backSidedFace : frontSidedFace;
		const VkStencilFaceFlags surfBackFace = surfaceMirrored ? frontSidedFace : backSidedFace;

		if ( debugPipeline != VK_NULL_HANDLE ) {
			// RB_T_Shadow's colors: mode 3 separates external (green) from
			// internal (red) volumes; otherwise infinite turbo volumes are red
			// and finite ones green, shaded by which caps were drawn.
			float color[ 3 ];
			if ( showShadows == 3 ) {
				color[ 0 ] = external ? 0.1f : 1.0f; color[ 1 ] = external ? 1.0f : 0.1f; color[ 2 ] = 0.1f;
			} else if ( tri->shadowCapPlaneBits & SHADOW_CAP_INFINITE ) {
				color[ 0 ] = 1.0f; color[ 1 ] = numIndexes == tri->numIndexes ? 0.1f : 0.4f; color[ 2 ] = 0.1f;
			} else if ( numIndexes == tri->numIndexes ) {
				color[ 0 ] = 0.1f; color[ 1 ] = 1.0f; color[ 2 ] = 0.1f;
			} else if ( numIndexes == tri->numShadowIndexesNoFrontCaps ) {
				color[ 0 ] = 0.1f; color[ 1 ] = 1.0f; color[ 2 ] = 0.6f;
			} else {
				color[ 0 ] = 0.6f; color[ 1 ] = 1.0f; color[ 2 ] = 0.1f;
			}
			const float overBright = backEnd.overBright > 0.0f ? backEnd.overBright : 1.0f;
			for ( int c = 0; c < 3; c++ ) {
				push.b[ c ] = color[ c ] / overBright;
			}
			push.b[ 3 ] = 1.0f;
			vkCmdPushConstants( cmd, interPass.layoutStencilShadow,
					VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
			if ( packedPrimBatches ) {
				if ( !VK_Inter_DrawPackedShadowSurface( surf, packedCapInclusive, external,
						surfFrontFace, surfBackFace, true ) ) {
					interPass.volumeSkipCount++;
				}
				continue;
			}
#endif
			vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( numIndexes ), 1, 0, 0, 0 );
			interPass.volumeDrawCount++;
			backEnd.pc.c_shadowElements++;
			backEnd.pc.c_shadowIndexes += numIndexes;
			backEnd.pc.c_shadowVertexes += tri->numVerts;
			continue;
		}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
		if ( packedPrimBatches ) {
			if ( !VK_Inter_DrawPackedShadowSurface( surf, packedCapInclusive, external,
					surfFrontFace, surfBackFace, false ) ) {
				interPass.volumeSkipCount++;
				complete = false;
			}
			continue;
		}
#endif

		// patent-free work around: "preload" the stencil buffer with the
		// number of volumes clipped by the near or far plane (z-fail ops),
		// then the traditional depth-pass draw. With wrap inc/dec the
		// interleaved single-pass deltas are order-equivalent to the legacy
		// two-pass sequence (draw_common.cpp:7313-7340). GL op order is
		// (fail, zfail, zpass); Vulkan takes (fail, pass, depthFail)
		if ( !external ) {
			vkCmdSetStencilOp( cmd, surfFrontFace, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_DECREMENT_AND_WRAP,
					VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_COMPARE_OP_ALWAYS );
			vkCmdSetStencilOp( cmd, surfBackFace, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_INCREMENT_AND_WRAP,
					VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_COMPARE_OP_ALWAYS );
			vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( numIndexes ), 1, 0, 0, 0 );
			interPass.volumeDrawCount++;
			interPass.volumePreloadCount++;
			backEnd.pc.c_shadowElements++;
			backEnd.pc.c_shadowIndexes += numIndexes;
			backEnd.pc.c_shadowVertexes += tri->numVerts;
		}

		// traditional depth-pass stencil shadows
		vkCmdSetStencilOp( cmd, surfFrontFace, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_INCREMENT_AND_WRAP,
				VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS );
		vkCmdSetStencilOp( cmd, surfBackFace, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_DECREMENT_AND_WRAP,
				VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS );
		vkCmdDrawIndexed( cmd, VK_Device_DrawIndexCount( numIndexes ), 1, 0, 0, 0 );
		interPass.volumeDrawCount++;
		backEnd.pc.c_shadowElements++;
		backEnd.pc.c_shadowIndexes += numIndexes;
		backEnd.pc.c_shadowVertexes += tri->numVerts;
	}

	// exit contract (GL :7430-7443): bias off, GEQUAL/128 with ops KEEP for
	// the light's interactions (reference/masks stay latched from the light
	// entry); cull is re-set per surface by every consumer, so the
	// CT_FRONT_SIDED restore needs no explicit call
	if ( shadowBias ) {
		vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	}
	if ( useDepthBounds ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
		vkCmdSetDepthBounds( cmd, 0.0f, 1.0f );
	}
	interPass.cullModeValid = false;
	interPass.interactionDepthBoundsActive = false;
	interPass.interactionDepthBoundsSet = false;
	vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
			VK_STENCIL_OP_KEEP, VK_COMPARE_OP_GREATER_OR_EQUAL );
	if ( debugPipeline != VK_NULL_HANDLE ) {
		vkCmdSetStencilTestEnable( cmd, VK_TRUE );
		vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	}
	return complete;
}

/*
====================
VK_CreateSingleDrawInteractions

Port of RB_CreateSingleDrawInteractionsFiltered (tr_render.cpp:875, no
stage filter, no packed prim-batch path): per-surface geometry/scissor/
space handling in the executor's conventions, then the light-stage ×
surface-stage decomposition into primitive drawInteraction_t draws.

The chain surfaces' geo is the light-tris subset — its own culled index
list over the ambient surface's shared idDrawVert cache.
====================
*/
static void VK_CreateSingleDrawInteractions( const drawSurf_t *surf ) {
	const idMaterial	*surfaceShader = surf->material;
	const float			*surfaceRegs = surf->shaderRegisters;
	const viewLight_t	*vLight = backEnd.vLight;
	const idMaterial	*lightShader = vLight->lightShader;
	const float			*lightRegs = vLight->shaderRegisters;
	drawInteraction_t	inter;

	const bool preparing = vkPBRTransparentView.preparing;
	vkSurfaceWinding_t winding( interPass.cmd, surf, !preparing );
	if ( !preparing && vkPBRTransparentView.ready
			&& VK_PBRTransparentFindSurface( surf ) != NULL ) {
		// The whole native contribution was sealed before the light loop.
		return;
	}
	if ( r_skipInteractions.GetBool() || surf->geo == NULL || surf->geo->ambientCache == NULL ) {
		VK_PBRPrepareFailed( "direct-geometry" );
		return;
	}
	if ( surf->pbrLightGeo == NULL && ( surf->geo->numIndexes <= 0
			|| ( surf->geo->indexes == NULL && surf->geo->indexCache == NULL ) ) ) {
		VK_PBRPrepareFailed( "direct-geometry" );
		return;
	}

	if ( !preparing ) {
		if ( surf->geo->numIndexes > 0 && !VK_Exec_BindTriGeometry( interPass.cmd, interPass.slot, surf->geo ) ) {
			return;
		}
		VK_Exec_SetSurfScissor( interPass.cmd, interPass.viewDef, surf, interPass.fbHeight );
	}

	// space change: rebuild the MVP (depth hacks included), the weapon
	// depth-range window, and the shadowed lights' per-space shadow slice,
	// mirroring the Draw3DView walks
	if ( surf->space != interPass.currentSpace ) {
		interPass.currentSpace = surf->space;
		if ( interPass.rtShadowsActive ) {
			const idRenderEntityLocal *spaceEnt = surf->space->entityDef;
			interPass.currentSpaceIsWorldArea = spaceEnt != NULL && spaceEnt->parms.hModel != NULL
				&& idStr::Icmpn( spaceEnt->parms.hModel->Name(), "_area", 5 ) == 0;
		} else {
			interPass.currentSpaceIsWorldArea = false;
		}
		VK_BuildSurfMVP( interPass.viewDef, surf, interPass.mvp );
		const bool wantWeaponRange = surf->space->weaponDepthHack;
		if ( !preparing && wantWeaponRange != interPass.weaponDepthRange ) {
			interPass.weaponDepthRange = wantWeaponRange;
			interPass.viewport.maxDepth = wantWeaponRange ? 0.5f : 1.0f;
			vkCmdSetViewport( interPass.cmd, 0, 1, &interPass.viewport );
		}
		if ( !preparing && interPass.shadowActive && interPass.shadowMode != 3 ) {
			interPass.shadowSliceOffset = VK_Inter_WriteShadowSlice( surf->space );
		}
	}
	if ( !preparing && interPass.shadowActive && interPass.shadowMode == 3 ) {
		const idRenderEntityLocal *rtEnt = surf->space->entityDef;
		const bool rtIsWorldArea = interPass.currentSpaceIsWorldArea;
		const bool rtNoSelf = interPass.rtLocalReceiver
			|| ( rtEnt != NULL && rtEnt->parms.noSelfShadow )
			|| ( surfaceShader != NULL && surfaceShader->TestMaterialFlag( MF_NOSELFSHADOW ) );
		const uint32_t rtEntityEx = ( rtNoSelf && !rtIsWorldArea && rtEnt != NULL && rtEnt->index > 0 )
			? ( static_cast<uint32_t>( rtEnt->index ) & 0xFFFFu ) : 0xFFFFu;
		// Pack rtNoSelf into the cache key (bit 16) so surfaces sharing _areaN with
		// different ray masks (RT_SHADOW_MASK vs RT_SHADOW_MASK_SKIP_NOSELF) never alias.
		const uint32_t rtExcludeId = rtEntityEx | ( rtNoSelf ? 0x10000u : 0u );
		if ( interPass.rtCachedLight == vLight
			&& interPass.rtCachedSpace == surf->space
			&& interPass.rtCachedExcludeId == rtExcludeId
			&& interPass.rtCachedLocalReceiver == interPass.rtLocalReceiver
			&& interPass.rtCachedSliceOffset >= 0 ) {
			interPass.shadowSliceOffset = interPass.rtCachedSliceOffset;
		} else {
			interPass.shadowSliceOffset = VK_RayTracing_AllocShadowDrawBlock(
					interPass.viewDef, vLight, surf, interPass.rtLocalReceiver );
			interPass.rtCachedLight = vLight;
			interPass.rtCachedSpace = surf->space;
			interPass.rtCachedExcludeId = rtExcludeId;
			interPass.rtCachedLocalReceiver = interPass.rtLocalReceiver;
			interPass.rtCachedSliceOffset = interPass.shadowSliceOffset;
		}
	}

	// Hardware depth bounds test on opaque interactions: reject pixels outside
	// the light's conservative NDC depth range in Hi-Z before shading.
	if ( !preparing && vkCtx.depthBoundsSupported ) {
		const bool wantDepthBounds = interPass.interactionDepthBoundsAllowed
			&& !surf->space->weaponDepthHack && surf->space->modelDepthHack == 0.0f;
		if ( wantDepthBounds != interPass.interactionDepthBoundsActive ) {
			vkCmdSetDepthBoundsTestEnable( interPass.cmd, wantDepthBounds ? VK_TRUE : VK_FALSE );
			interPass.interactionDepthBoundsActive = wantDepthBounds;
		}
		if ( wantDepthBounds && !interPass.interactionDepthBoundsSet ) {
			vkCmdSetDepthBounds( interPass.cmd, interPass.lightDepthMin, interPass.lightDepthMax );
			interPass.interactionDepthBoundsSet = true;
		}
	}

	// material cull with the mirror swap (GL_Cull contract)
	if ( !preparing ) {
		VkCullModeFlags wantCull;
		switch ( surfaceShader->GetCullType() ) {
			case CT_TWO_SIDED:
				wantCull = VK_CULL_MODE_NONE;
				break;
			case CT_BACK_SIDED:
				wantCull = interPass.viewDef->isMirror ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT;
				break;
			default:
				wantCull = interPass.viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT;
				break;
		}
		if ( !interPass.cullModeValid || wantCull != interPass.lastCullMode ) {
			vkCmdSetCullMode( interPass.cmd, wantCull );
			interPass.lastCullMode = wantCull;
			interPass.cullModeValid = true;
		}
	}

	// Quake 4 applies decal polygon offset in interaction passes as well
	// (RB_ARB2_DrawInteraction does this per draw; the material is shared
	// by every primitive interaction of the surface)
	const bool polygonOffset = !preparing && surfaceShader->TestMaterialFlag( MF_POLYGONOFFSET );
	if ( polygonOffset ) {
		vkCmdSetDepthBiasEnable( interPass.cmd, VK_TRUE );
		vkCmdSetDepthBias( interPass.cmd, r_offsetUnits.GetFloat() * surfaceShader->GetPolygonOffset(), 0.0f, r_offsetFactor.GetFloat() );
	}

	inter.surf = surf;
	inter.lightFalloffImage = vLight->falloffImage;
	inter.vertexColor = SVC_IGNORE;

	// Cache localized light/view origins and light projection planes across
	// consecutive surfaces sharing the same (frame, view, light, entity space).
	static int cachedLightLocalFrame = -1;
	static const viewDef_t *cachedLightLocalViewDef = NULL;
	static const viewLight_t *cachedLightLocalLight = NULL;
	static const viewEntity_t *cachedLightLocalSpace = NULL;
	static idVec3 cachedLocalLightOrigin;
	static idVec3 cachedLocalViewOrigin;
	static idPlane cachedLightProject[4];
	if ( cachedLightLocalFrame != backEnd.frameCount
			|| cachedLightLocalViewDef != backEnd.viewDef
			|| cachedLightLocalLight != vLight
			|| cachedLightLocalSpace != surf->space ) {
		R_GlobalPointToLocal( surf->space->modelMatrix, vLight->globalLightOrigin, cachedLocalLightOrigin );
		R_GlobalPointToLocal( surf->space->modelMatrix, backEnd.viewDef->renderView.vieworg, cachedLocalViewOrigin );
		for ( int i = 0 ; i < 4 ; i++ ) {
			R_GlobalPlaneToLocal( surf->space->modelMatrix, vLight->lightProject[i], cachedLightProject[i] );
		}
		cachedLightLocalFrame = backEnd.frameCount;
		cachedLightLocalViewDef = backEnd.viewDef;
		cachedLightLocalLight = vLight;
		cachedLightLocalSpace = surf->space;
	}
	inter.localLightOrigin.ToVec3() = cachedLocalLightOrigin;
	inter.localViewOrigin.ToVec3() = cachedLocalViewOrigin;
	inter.localLightOrigin[3] = 0;
	inter.localViewOrigin[3] = 1;
	inter.ambientLight = lightShader->IsAmbientLight();

	// the base projections may be modified by texture matrix on light stages
	idPlane lightProject[4];
	for ( int i = 0 ; i < 4 ; i++ ) {
		lightProject[i] = cachedLightProject[i];
	}

	const int lightStageCount = lightShader->GetNumStages();
	const int surfaceStageCount = surfaceShader->GetNumStages();
	// Only the final decomposition submit may own a complete PBR BRDF.
	// The topology check also makes every intermediate flush impossible for an
	// admitted material; false admission leaves every classic draw untouched.
	// Stock content has no PBR material, and VK_PBRDirectMaterial admits none
	// without one, so such a surface skips the walk over its stages.
	const bool pbrOwnerEligible = surfaceShader->HasPBR() && VK_PBRHasSingleClassicInteractionTopology( surf );
	bool pbrBlendInverted = false;
	vkPBRDirectInteraction_t pbrBlendCheck;
	const bool pbrBlendAdmitted = !preparing && surfaceShader->HasPBR()
		&& surfaceShader->GetPBRInfo().blendLayer.enabled
		&& R_PBRNative_HasBlendedClassicInteractionTopology( surf, &pbrBlendInverted )
		&& VK_PBRDirectMaterial( surf, pbrBlendCheck );
	for ( int lightStageNum = 0 ; lightStageNum < lightStageCount ; lightStageNum++ ) {
		if ( preparing && vkPBRTransparentView.failed ) {
			break;
		}
		const shaderStage_t	*lightStage = lightShader->GetStage( lightStageNum );

		// ignore stages that fail the condition
		if ( !lightRegs[ lightStage->conditionRegister ] ) {
			continue;
		}

		inter.lightImage = lightStage->texture.image;

		memcpy( inter.lightProjection, lightProject, sizeof( inter.lightProjection ) );
		// now multiply the texgen by the light texture matrix
		if ( lightStage->texture.hasMatrix ) {
			RB_GetShaderTextureMatrix( lightRegs, &lightStage->texture, backEnd.lightTextureMatrix );
			RB_BakeTextureMatrixIntoTexgen( reinterpret_cast<class idPlane *>(inter.lightProjection), backEnd.lightTextureMatrix );
		}

		inter.bumpImage = NULL;
		inter.specularImage = NULL;
		inter.diffuseImage = NULL;
		inter.diffuseColor[0] = inter.diffuseColor[1] = inter.diffuseColor[2] = inter.diffuseColor[3] = 0;
		inter.specularColor[0] = inter.specularColor[1] = inter.specularColor[2] = inter.specularColor[3] = 0;
		inter.flatDiffuseParams.Zero();

		float lightColor[4];

		// backEnd.lightScale is calculated so that lightColor[] will never
		// exceed tr.backEndRendererMaxLight
		lightColor[0] = backEnd.lightScale * lightRegs[ lightStage->color.registers[0] ];
		lightColor[1] = backEnd.lightScale * lightRegs[ lightStage->color.registers[1] ];
		lightColor[2] = backEnd.lightScale * lightRegs[ lightStage->color.registers[2] ];
		lightColor[3] = lightRegs[ lightStage->color.registers[3] ];

		if ( pbrBlendAdmitted ) {
			inter.bumpImage = globalImages->flatNormalMap;
			inter.diffuseImage = globalImages->whiteImage;
			inter.specularImage = globalImages->whiteImage;
			inter.bumpMatrix[0].Set( 1, 0, 0, 0 );
			inter.bumpMatrix[1].Set( 0, 1, 0, 0 );
			inter.diffuseMatrix[0].Set( 1, 0, 0, 0 );
			inter.diffuseMatrix[1].Set( 0, 1, 0, 0 );
			inter.specularMatrix[0].Set( 1, 0, 0, 0 );
			inter.specularMatrix[1].Set( 0, 1, 0, 0 );
			inter.diffuseColor.Set( lightColor[0], lightColor[1], lightColor[2], lightColor[3] );
			inter.specularColor.Set( lightColor[0], lightColor[1], lightColor[2], lightColor[3] );
			inter.vertexColor = pbrBlendInverted ? SVC_INVERSE_MODULATE : SVC_MODULATE;
			VK_SubmitInteraction( &inter, true );
			continue;
		}

		// go through the individual stages
		for ( int surfaceStageNum = 0 ; surfaceStageNum < surfaceStageCount ; surfaceStageNum++ ) {
			const shaderStage_t	*surfaceStage = surfaceShader->GetStage( surfaceStageNum );

			switch( surfaceStage->lighting ) {
				case SL_AMBIENT: {
					// ignore ambient stages while drawing interactions
					break;
				}
				case SL_BUMP: {
					// ignore stage that fails the condition
					if ( !surfaceRegs[ surfaceStage->conditionRegister ] ) {
						break;
					}
					// draw any previous interaction
					VK_SubmitInteraction( &inter, false );
					inter.diffuseImage = NULL;
					inter.specularImage = NULL;
					VK_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.bumpImage, inter.bumpMatrix, NULL );
					break;
				}
				case SL_DIFFUSE: {
					// ignore stage that fails the condition
					if ( !surfaceRegs[ surfaceStage->conditionRegister ] ) {
						break;
					}
					if ( inter.diffuseImage ) {
						VK_SubmitInteraction( &inter, false );
					}
					VK_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.diffuseImage,
											inter.diffuseMatrix, inter.diffuseColor.ToFloatPtr() );
					RB_ApplyFlatDiffuseStage( surf, &inter.diffuseImage,
						inter.diffuseColor.ToFloatPtr(), inter.flatDiffuseParams );
					inter.diffuseColor[0] *= lightColor[0];
					inter.diffuseColor[1] *= lightColor[1];
					inter.diffuseColor[2] *= lightColor[2];
					inter.diffuseColor[3] *= lightColor[3];
					inter.vertexColor = surfaceStage->vertexColor;
					break;
				}
				case SL_SPECULAR: {
					// ignore stage that fails the condition
					if ( !surfaceRegs[ surfaceStage->conditionRegister ] ) {
						break;
					}
					if ( inter.specularImage ) {
						VK_SubmitInteraction( &inter, false );
					}
					VK_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.specularImage,
											inter.specularMatrix, inter.specularColor.ToFloatPtr() );
					inter.specularColor[0] *= lightColor[0];
					inter.specularColor[1] *= lightColor[1];
					inter.specularColor[2] *= lightColor[2];
					inter.specularColor[3] *= lightColor[3];
					inter.vertexColor = surfaceStage->vertexColor;
					break;
				}
			}
		}

		// draw the final interaction
		VK_SubmitInteraction( &inter, pbrOwnerEligible );

		// Quake 4's two shipped customLighting guide families are ambient
		// material stages that execute once for every active light stage.
		// They use their own named surface images but the same origins,
		// projection planes, light color, shadows, and additive state as the
		// standard interaction decomposition above.
		if ( !preparing ) {
			for ( int surfaceStageNum = 0 ; surfaceStageNum < surfaceStageCount ; surfaceStageNum++ ) {
				VK_DrawCustomLightingStage( surfaceShader->GetStage( surfaceStageNum ),
					surfaceRegs, lightColor, &inter );
			}
		}
	}

	if ( polygonOffset ) {
		vkCmdSetDepthBiasEnable( interPass.cmd, VK_FALSE );
	}
}

/*
====================
VK_DrawInteractionChain
====================
*/
// r_enhancedMaterials eligibility, mirroring draw_arb2.cpp: the whole light
// chain must have ambient caches, no GPU-posed packed MD5R and no custom GLSL
// lighting, or every surface of the chain keeps the stock interaction.
static bool VK_EnhancedMaterialSurfaceEligible( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->geo == NULL || surf->space == NULL || surf->material == NULL
			|| surf->shaderRegisters == NULL ) {
		return false;
	}
	const srfTriangles_t *tri = surf->geo;
	if ( tri->numIndexes <= 0 || tri->ambientCache == NULL
			|| surf->material->HasActiveCustomGLSLLighting( surf->shaderRegisters ) ) {
		return false;
	}
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	const srfTriangles_t *ambientTri = tri->ambientSurface != NULL ? tri->ambientSurface : tri;
	if ( tri->primBatchMesh != NULL || ambientTri->primBatchMesh != NULL
			|| tri->skinToModelTransforms != NULL || tri->numSkinToModelTransforms > 0
			|| ambientTri->skinToModelTransforms != NULL || ambientTri->numSkinToModelTransforms > 0 ) {
		return false;
	}
#endif
	return true;
}

static bool VK_EnhancedMaterialChainEligible( const drawSurf_t *chain ) {
	if ( !r_enhancedMaterials.GetBool() || chain == NULL ) {
		return false;
	}
	for ( const drawSurf_t *surf = chain; surf != NULL; surf = surf->nextOnLight ) {
		if ( !VK_EnhancedMaterialSurfaceEligible( surf ) ) {
			return false;
		}
	}
	return true;
}

static void VK_DrawInteractionChain( const drawSurf_t *surf, bool authoredOnly = false, bool opaqueChain = true ) {
	const drawSurf_t *chain = surf;
	interPass.enhancedChain = VK_EnhancedMaterialChainEligible( chain );
	interPass.interactionDepthBoundsAllowed = false;
	interPass.interactionDepthBoundsSet = false;
	if ( opaqueChain && vkCtx.depthBoundsSupported
			&& r_useDepthBoundsTest.GetBool() && r_interactionDepthBounds.GetBool()
			&& interPass.viewDef != NULL && !interPass.viewDef->obliqueNearPlane
			&& backEnd.vLight != NULL
			&& backEnd.vLight->scissorRect.zmin < backEnd.vLight->scissorRect.zmax ) {
		const float minDepth = idMath::ClampFloat( 0.0f, 1.0f, backEnd.vLight->scissorRect.zmin - 1.0e-4f );
		const float maxDepth = idMath::ClampFloat( minDepth, 1.0f, backEnd.vLight->scissorRect.zmax + 1.0e-4f );
		if ( minDepth < maxDepth && ( minDepth > 0.0f || maxDepth < 1.0f ) ) {
			interPass.lightDepthMin = minDepth;
			interPass.lightDepthMax = maxDepth;
			interPass.interactionDepthBoundsAllowed = true;
		}
	}
	for ( ; surf ; surf = surf->nextOnLight ) {
		const bool authored = VK_MaterialPrograms_NeedsStencil( surf->material, surf->shaderRegisters );
		if ( authoredOnly && !authored ) { continue; }
		if ( !authoredOnly && interPass.shadowActive && authored ) {
			// Only these receivers need a second, stencil-filtered walk. Keep
			// every stock receiver on its original filtered map and never add
			// both mapped and fallback contributions to an authored surface.
			interPass.authoredStencilChains |= chain == backEnd.vLight->localInteractions ? 1
				: chain == backEnd.vLight->globalInteractions ? 2 : 4;
			continue;
		}
		VK_CreateSingleDrawInteractions( surf );
	}
	if ( interPass.interactionDepthBoundsActive && vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( interPass.cmd, VK_FALSE );
		interPass.interactionDepthBoundsActive = false;
	}
	interPass.interactionDepthBoundsAllowed = false;
}

static void VK_DrawAuthoredStencilReceivers( const viewLight_t *light, const drawSurf_t *chain,
		bool global, bool translucent, bool stencilReady ) {
	const VkCommandBuffer cmd = interPass.cmd;
	// A chain with custom lighting is never enhanced (draw_arb2.cpp).
	interPass.enhancedChain = false;
	VK_Inter_SelectShadowMode( NULL, NULL );
	// Match GL's custom-receiver fallback: its caster contract is the retail
	// stencil chain, not the expanded shadow-map-only caster set. The front
	// end retains that complete chain before submitting any interaction.
	const bool wantStencil = !translucent
		|| r_stencilTranslucentShadows.GetBool()
		|| ( r_useShadowMap.GetBool() && r_shadowMapTranslucentReceivers.GetBool() );
	bool complete = wantStencil && stencilReady;
	if ( complete ) {
		VK_Inter_StencilClear( light );
		vkCmdSetStencilTestEnable( cmd, VK_TRUE );
		vkCmdSetStencilCompareMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
		vkCmdSetStencilWriteMask( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
		vkCmdSetStencilReference( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 128 );
		complete = VK_StencilShadowPass( light->globalShadows );
		if ( global ) { complete = VK_StencilShadowPass( light->localShadows ) && complete; }
	}
	if ( wantStencil && !complete ) {
		static bool warnedIncompleteAuthoredStencil = false;
		if ( !warnedIncompleteAuthoredStencil ) {
			common->Warning( "Vulkan: authored lighting stencil ownership unavailable; affected receivers fall back unshadowed" );
			warnedIncompleteAuthoredStencil = true;
		}
	}
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.pipelineUnshadowed );
	vkCmdSetStencilTestEnable( cmd, complete ? VK_TRUE : VK_FALSE );
	vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
		VK_STENCIL_OP_KEEP, VK_COMPARE_OP_GREATER_OR_EQUAL );
	vkCmdSetDepthCompareOp( cmd, translucent ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_EQUAL );
	// A shadow volume may have changed the current space and vertex streams.
	interPass.currentSpace = NULL;
	VK_DrawInteractionChain( chain, true, !translucent );
	vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( r_shadowMapReport.GetInteger() >= 2 ) {
		common->Printf( "Vulkan: authored lighting stencil receivers light=%d type=%s ownership=%s complete=%d\n",
			light->lightDef != NULL ? light->lightDef->index : -1,
			light->pointLight && !light->parallel ? "point" : "projected", global ? "global" : "local", complete );
	}
}

// Seal every transparent resource before the first light writes color. Only
// uploads and durable cache creation are allowed here; no draw or binding can
// refer to the speculative descriptor sets or ring ranges before commit.
static void VK_PBRTransparentPrepareView( const viewDef_t *viewDef ) {
	if ( !vkPBRTransparentView.admitted ) {
		return;
	}
	vkPBRTransparentView.preparing = true;
	for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
		const drawSurf_t *surf = viewDef->drawSurfs[i];
		vkPBRTransparentSurface_t surface = {};
		vkPBRDirectInteraction_t material;
		if ( !VK_PBRTransparentStage( surf, &surface.stageIndex, &surface.alphaScale )
				|| !VK_PBRDirectMaterial( surf, material ) ) {
			continue;
		}
		surface.surf = surf;
		surface.environmentEnabled = VK_PBR_EnvironmentEnabled( viewDef, surf, surface.alphaScale, false );
		surface.replayDirect = r_pbrDebug.GetInteger() == 0;
		vkPBRTransparentSurfaces.Append( surface );
	}
	if ( vkPBRTransparentSurfaces.Num() == 0 ) {
		vkPBRTransparentView.preparing = false;
		vkPBRTransparentView.ready = true;
		return;
	}

	const vkInterPass_t savedPass = interPass;
	viewLight_t *savedLight = backEnd.vLight;
	float savedLightTextureMatrix[16];
	memcpy( savedLightTextureMatrix, backEnd.lightTextureMatrix, sizeof( savedLightTextureMatrix ) );
	memset( &interPass, 0, sizeof( interPass ) );
	interPass.viewDef = viewDef;
	interPass.cmd = VK_Exec_ActiveCmd();
	interPass.slot = VK_Exec_ActiveFrameSlot();
	interPass.fbWidth = VK_Exec_ActiveFramebufferWidth();
	interPass.fbHeight = VK_Exec_ActiveFramebufferHeight();
	interPass.layout = VK_Exec_InteractionPipelineLayout();
	interPass.shadowSliceOffset = -1;
	interPass.ambientDir[0] = 1.0f;
	interPass.ambientDir[1] = ( (float)(byte)( 255 * tr.ambientLightVector[1] ) / 255.0f ) * 2.0f - 1.0f;
	interPass.ambientDir[2] = ( (float)(byte)( 255 * tr.ambientLightVector[2] ) / 255.0f ) * 2.0f - 1.0f;
	const int uniformCheckpoint = VK_Exec_InteractionUniformCheckpoint();
	const bool geometryCheckpoint = VK_Exec_SharedInteractionGeometryCheckpoint();
	const bool descriptorCheckpoint = geometryCheckpoint && VK_Exec_PBRDescriptorCheckpoint();
	if ( interPass.cmd == VK_NULL_HANDLE || !descriptorCheckpoint ) {
		VK_PBRPrepareFailed( "checkpoint" );
	}

	for ( int i = 0; !vkPBRTransparentView.failed && i < vkPBRTransparentSurfaces.Num(); ++i ) {
		vkPBRTransparentSurface_t &surface = vkPBRTransparentSurfaces[i];
		float mvp[16];
		VK_BuildSurfMVP( viewDef, surface.surf, mvp );
		if ( !VK_PBR_PrepareEnvironment( interPass.cmd, viewDef, surface.surf, surface.surf->geo,
				mvp, surface.alphaScale, true, surface.coverage ) ) {
			VK_PBRPrepareFailed( "coverage" );
			break;
		}
		if ( surface.environmentEnabled && !VK_PBR_PrepareEnvironment( interPass.cmd, viewDef,
				surface.surf, surface.surf->geo, mvp, surface.alphaScale, false, surface.environment ) ) {
			VK_PBRPrepareFailed( "environment" );
			break;
		}
	}
	if ( !vkPBRTransparentView.failed && !r_skipInteractions.GetBool() && !r_skipTranslucent.GetBool() ) {
		VK_DetermineLightScale();
		interPass.specTableSet = VK_Exec_ImageDescriptor( globalImages->specularTableImage->GetDeviceHandle(), true );
		for ( viewLight_t *light = viewDef->viewLights; light != NULL && !vkPBRTransparentView.failed; light = light->next ) {
			if ( light->lightShader == NULL || light->lightShader->IsFogLight()
					|| light->lightShader->IsBlendLight() ) {
				continue;
			}
			backEnd.vLight = light;
			interPass.enhancedChain = false;	// native PBR records only
			for ( const drawSurf_t *surf = light->translucentInteractions;
					surf != NULL && !vkPBRTransparentView.failed; surf = surf->nextOnLight ) {
				if ( VK_PBRTransparentFindSurface( surf ) != NULL ) {
					VK_CreateSingleDrawInteractions( surf );
				}
			}
		}
	}
	vkPBRTransparentView.preparedRecords = vkPBRTransparentDrawCount;
	if ( vkPBRTransparentView.failed ) {
		vkPBRTransparentView.restoredUniformBytes = VK_Exec_InteractionUniformCheckpoint() - uniformCheckpoint;
		VK_Exec_InteractionUniformRestore( uniformCheckpoint );
		if ( geometryCheckpoint ) {
			VK_Exec_SharedInteractionGeometryRestore();
		}
		if ( descriptorCheckpoint ) {
			vkPBRTransparentView.restoredDescriptors = VK_Exec_PBRDescriptorRestore();
		}
		vkPBRTransparentDrawCount = 0;
		vkPBRTransparentSurfaces.SetNum( 0, false );
		vkPBRTransparentView.admitted = false;
	} else {
		VK_Exec_SharedInteractionGeometryCommit();
		VK_Exec_PBRDescriptorCommit();
		vkPBRTransparentView.ready = true;
	}
	vkPBRTransparentView.preparing = false;
	interPass = savedPass;
	backEnd.vLight = savedLight;
	memcpy( backEnd.lightTextureMatrix, savedLightTextureMatrix, sizeof( savedLightTextureMatrix ) );
}

/*
====================
VK_Interactions_DrawLights

The Phase F1 light loop (RB_ARB2_DrawInteractions skeleton): skip fog and
blend lights (fogging is a later phase) and lights with no interactions;
draw local then global interactions additively at depth EQUAL with depth
writes off, then translucent interactions at depth LESS. All lights draw
unshadowed — with the Phase E pipelines stencil-free this is exactly the
GL branch for lights without shadow surfaces.

Called from VK_GuiExecutor_Draw3DView between the depth fill and the
ambient walks; exits with depth bias off and the depth-range baseline
(maxDepth 1.0) restored.
====================
*/
void VK_PBR_PrepareTransparentView( const viewDef_t *viewDef ) {
	// Before any early return: a view that draws no lights must not leave the
	// previous view's recorded transparency for its own material walk to find.
	// Environment-only views still owe admitted translucent surfaces their
	// ordered composite, even when the last direct light has been switched off.
	VK_PBRTransparentResetView( viewDef );
	VK_PBRTransparentPrepareView( viewDef );
}

bool VK_PBR_TransparentSurfaceReady( const viewDef_t *viewDef, const drawSurf_t *surf ) {
	return vkPBRTransparentView.viewDef == viewDef && vkPBRTransparentView.ready
		&& VK_PBRTransparentFindSurface( surf ) != NULL;
}

bool VK_PBR_RetargetTransparentView( const viewDef_t *view ) {
	if ( vkPBRTransparentView.viewDef != view ) { return false; }
	if ( vkPBRTransparentSurfaces.Num() == 0 && vkPBRTransparentDrawCount == 0 ) { return true; }
	if ( !vkPBRTransparentView.ready ) { return false; }
	bool needDirect = vkPBRTransparentDrawCount != 0;
	bool needProbes = false;
	for ( int i = 0; i < vkPBRTransparentSurfaces.Num(); ++i ) {
		const vkPBRTransparentSurface_t &surface = vkPBRTransparentSurfaces[i];
		if ( surface.environmentEnabled ) {
			needProbes |= surface.environment.setCount == 8;
			needDirect |= surface.environment.setCount != 8;
		}
	}
	const VkPipeline coverage = VK_Exec_TransparentInteractionPipeline( 0, true );
	const VkPipeline direct = needDirect ? VK_Exec_TransparentInteractionPipeline( 0, false ) : VK_NULL_HANDLE;
	const VkPipeline probes = needProbes ? VK_Exec_ProbeEnvironmentPipeline( true ) : VK_NULL_HANDLE;
	if ( coverage == VK_NULL_HANDLE || ( needDirect && direct == VK_NULL_HANDLE )
			|| ( needProbes && probes == VK_NULL_HANDLE ) ) { return false; }
	// The geometry, descriptors, uniforms and their rollback accounting stay
	// sealed. Only the attachment-compatible pipeline handles change together.
	for ( int i = 0; i < vkPBRTransparentSurfaces.Num(); ++i ) {
		vkPBRTransparentSurface_t &surface = vkPBRTransparentSurfaces[i];
		surface.coverage.pipeline = coverage;
		if ( surface.environmentEnabled ) {
			surface.environment.pipeline = surface.environment.setCount == 8 ? probes : direct;
		}
	}
	for ( int i = 0; i < vkPBRTransparentDrawCount; ++i ) {
		vkPBRTransparentDraws[i].prepared.pipeline = direct;
	}
	return true;
}

void VK_Interactions_DrawLights( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->viewLights == NULL ) {
		return;
	}
	if ( r_skipInteractions.GetBool() ) {
		return;
	}

	VkCommandBuffer cmd = VK_Exec_ActiveCmd();
	if ( cmd == VK_NULL_HANDLE ) {
		return;
	}
	VkPipeline pipeline = VK_Exec_InteractionPipeline();
	if ( pipeline == VK_NULL_HANDLE ) {
		return;
	}

	memset( &interPass, 0, sizeof( interPass ) );
	interPass.viewDef = viewDef;
	interPass.cmd = cmd;
	interPass.slot = VK_Exec_ActiveFrameSlot();
	interPass.fbWidth = VK_Exec_ActiveFramebufferWidth();
	interPass.fbHeight = VK_Exec_ActiveFramebufferHeight();
	interPass.layout = VK_Exec_InteractionPipelineLayout();
	interPass.pipelineUnshadowed = pipeline;
	interPass.shadowSliceOffset = -1;
	interPass.nativePBRDrawCount = vkPBRTransparentDrawCount;

	// Phase G1: the stencil volume pipeline serves every shadow-casting
	// light the shadow-map path does not admit. Never create or use it for
	// a render target that has no stencil attachment.
	const bool activeTargetHasStencil = VK_Exec_ActiveTargetHasStencil();
	interPass.pipelineStencilShadow = activeTargetHasStencil
		? VK_Exec_StencilShadowPipeline() : VK_NULL_HANDLE;
	interPass.layoutStencilShadow = VK_Exec_BasePipelineLayout();

	// RT-03 Hybrid Ray-Traced Shadows: when active in Mode 1, replace both
	// shadow maps and stencil volumes with inline ray queries on set 7.
	if ( VK_RayTracing_HybridShadowsActive( viewDef ) ) {
		interPass.layoutRTShadowed = VK_RayTracing_ShadowInteractionPipelineLayout();
		interPass.pipelineRTShadowed = VK_RayTracing_ShadowInteractionPipeline( false );
		interPass.rtSceneSet = VK_RayTracing_SceneDescriptorSet( interPass.slot );
		interPass.rtShadowsActive = interPass.layoutRTShadowed != VK_NULL_HANDLE
				&& interPass.pipelineRTShadowed != VK_NULL_HANDLE
				&& interPass.rtSceneSet != VK_NULL_HANDLE;
	}

	// Phase F2a/F2b: classify + tile the view's shadow-map lights (CPU),
	// then render the atlas + point cubes in a frame-scope interruption
	// BEFORE any batch state is set (the resume path re-establishes the
	// executor baseline). Any mapped admission failure leaves the retained
	// volume available for the same-frame stencil path below.
	const bool stencilFallbackAvailable =
			activeTargetHasStencil &&
			interPass.pipelineStencilShadow != VK_NULL_HANDLE;
	if ( !interPass.rtShadowsActive && VK_ShadowMap_PrepareViewLights(
			viewDef, stencilFallbackAvailable ) > 0 ) {
		interPass.pipelineShadowed = VK_Exec_ShadowInteractionPipeline();
		interPass.pipelinePointShadowed = VK_Exec_PointShadowInteractionPipeline();
		interPass.layoutShadowed = VK_Exec_ShadowInteractionPipelineLayout();
		if ( interPass.layoutShadowed != VK_NULL_HANDLE
				&& ( interPass.pipelineShadowed != VK_NULL_HANDLE || interPass.pipelinePointShadowed != VK_NULL_HANDLE ) ) {
			if ( VK_ShadowMap_RenderAtlas( viewDef ) ) {
				interPass.shadowSetAtlas = VK_Exec_ShadowDescriptorSet();
				interPass.shadowPassPrepared = interPass.shadowSetAtlas != VK_NULL_HANDLE;
			}
		}
		if ( !interPass.shadowPassPrepared ) {
			// Phase F3: the prepared lights cannot be consumed this view
			// (missing pipelines/layout/descriptors). Drop their mapped state;
			// their retained volume remains available below.
			VK_ShadowMap_AbandonPreparedLights();
		}
	}

	// the specular table rides slot 0 for every draw (ARB2 binds it once
	// on unit 6); without a device-resident table the pass cannot draw
	interPass.specTableSet = VK_Exec_ImageDescriptor( globalImages->specularTableImage->GetDeviceHandle(), true );
	if ( interPass.specTableSet == VK_NULL_HANDLE ) {
		if ( interPass.shadowPassPrepared ) {
			VK_ShadowMap_AbandonPreparedLights();
			interPass.shadowPassPrepared = false;
		}
		return;
	}

	// ambient lights: both GL paths sample the ambient normal-map cube and
	// decode rgb*2-1. R_AmbientNormalImage stores x in the alpha channel
	// (the red slot holds 255), so the decoded tangent-space constant is
	// (1, q(y), q(z)) with 8-bit quantization — reproduce it exactly
	interPass.ambientDir[ 0 ] = 1.0f;
	interPass.ambientDir[ 1 ] = ( (float)(byte)( 255 * tr.ambientLightVector[1] ) / 255.0f ) * 2.0f - 1.0f;
	interPass.ambientDir[ 2 ] = ( (float)(byte)( 255 * tr.ambientLightVector[2] ) / 255.0f ) * 2.0f - 1.0f;

	VK_DetermineLightScale();

	// GL bottom-left viewport -> Vulkan negative-height viewport (the same
	// baseline Draw3DView established; re-issued only for depth-range hacks)
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	interPass.viewport.x = (float)vpX;
	interPass.viewport.y = (float)( VK_Exec_ActiveLowerOrigin() ? vpYGL : interPass.fbHeight - vpYGL );
	interPass.viewport.width = (float)vpW;
	interPass.viewport.height = VK_Exec_ActiveLowerOrigin() ? (float)vpH : -(float)vpH;
	interPass.viewport.minDepth = 0.0f;
	interPass.viewport.maxDepth = 1.0f;

	// batch state: one pipeline (ONE/ONE additive), depth test on with
	// writes off (GLS_DEPTHMASK), bias off until a decal material needs it.
	// The viewport is issued unconditionally: the depth-fill walk may have
	// left a weapon depth-range (maxDepth 0.5) latched, and the pass's
	// tracking assumes the baseline at entry
	vkCmdSetViewport( cmd, 0, 1, &interPass.viewport );
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
	vkCmdSetDepthTestEnable( cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	vkCmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );

	for ( viewLight_t *vLight = viewDef->viewLights ; vLight ; vLight = vLight->next ) {
		backEnd.vLight = vLight;
		interPass.authoredStencilChains = 0;

		// do fogging later
		if ( vLight->lightShader->IsFogLight() ) {
			continue;
		}
		if ( vLight->lightShader->IsBlendLight() ) {
			continue;
		}

		if ( !vLight->localInteractions && !vLight->globalInteractions
			&& !vLight->translucentInteractions ) {
			continue;
		}

		interPass.lightCount++;

		// RT-03 Hybrid Ray-Traced Shadows fast path: per-pixel inline ray query
		// against the view TLAS handles opaque, alpha-tested cutouts, noSelfShadow,
		// view-weapon exclusion, and soft penumbra without shadow maps or stencil volumes.
		if ( interPass.rtShadowsActive ) {
			const bool rtLightShadowed = r_shadows.GetBool()
					&& vLight->lightShader->LightCastsShadows()
					&& !vLight->lightShader->IsAmbientLight()
					&& ( vLight->lightDef == NULL || !vLight->lightDef->parms.noShadows );
			if ( rtLightShadowed ) {
				if ( interPass.shadowMode != 3 ) {
					interPass.shadowMode = 3;
					vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.pipelineRTShadowed );
				}
				interPass.shadowActive = true;
				interPass.shadowState = NULL;
				interPass.shadowPassState = NULL;
				interPass.shadowSet = interPass.rtSceneSet;
				interPass.layoutShadowed = interPass.layoutRTShadowed;
				interPass.currentSpace = NULL;
				interPass.shadowSliceOffset = -1;
				interPass.shadowLightCount++;
			} else {
				VK_Inter_SelectShadowMode( NULL, NULL );
			}
			vkCmdSetStencilTestEnable( cmd, VK_FALSE );
			vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
			interPass.rtLocalReceiver = true;
			VK_DrawInteractionChain( vLight->localInteractions );
			interPass.rtLocalReceiver = false;
			VK_DrawInteractionChain( vLight->globalInteractions );
			if ( !r_skipTranslucent.GetBool() && vLight->translucentInteractions != NULL ) {
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
				VK_DrawInteractionChain( vLight->translucentInteractions, false, false );
			}
			if ( interPass.authoredStencilChains != 0 ) {
				const bool rtStencilReady = activeTargetHasStencil && interPass.pipelineStencilShadow != VK_NULL_HANDLE;
				if ( ( interPass.authoredStencilChains & 1 ) != 0 ) {
					VK_DrawAuthoredStencilReceivers( vLight, vLight->localInteractions, false, false, rtStencilReady );
				}
				if ( ( interPass.authoredStencilChains & 2 ) != 0 ) {
					VK_DrawAuthoredStencilReceivers( vLight, vLight->globalInteractions, true, false, rtStencilReady );
				}
				if ( ( interPass.authoredStencilChains & 4 ) != 0 ) {
					VK_DrawAuthoredStencilReceivers( vLight, vLight->translucentInteractions, true, true, rtStencilReady );
				}
			}
			continue;
		}

		// Phase F2a/F2b ownership parity: localInteractions select the LOCAL
		// map (global casters only), while globalInteractions select the
		// GLOBAL map (global + local casters). A pass-specific allocation or
		// render failure selects the retained stencil fallback for the whole
		// light whenever volume geometry exists.
		const vkShadowLightState_t *shadowState = NULL;
		const vkShadowPassState_t *localShadowState = NULL;
		const vkShadowPassState_t *globalShadowState = NULL;
		if ( interPass.shadowPassPrepared ) {
			shadowState = VK_ShadowMap_LightState( vLight );
			if ( shadowState != NULL ) {
				localShadowState = VK_ShadowMap_PassState(
						shadowState, VK_SHADOW_RECEIVER_LOCAL );
				globalShadowState = VK_ShadowMap_PassState(
						shadowState, VK_SHADOW_RECEIVER_GLOBAL );

				const bool classReceiverReady = shadowState->pointLight
					? interPass.pipelinePointShadowed != VK_NULL_HANDLE
					: ( interPass.pipelineShadowed != VK_NULL_HANDLE
						&& interPass.shadowSetAtlas != VK_NULL_HANDLE );
				if ( !classReceiverReady ) {
					VK_ShadowMap_MarkStencilFallbackSticky( vLight );
					shadowState = NULL;
					localShadowState = NULL;
					globalShadowState = NULL;
				} else if ( shadowState->pointLight ) {
					// Point resources carry one descriptor per ownership
					// cube, so validate them independently.
					if ( localShadowState != NULL
							&& localShadowState->pointSet == VK_NULL_HANDLE ) {
						VK_ShadowMap_MarkStencilFallbackSticky( vLight );
						localShadowState = NULL;
					}
					if ( globalShadowState != NULL
							&& globalShadowState->pointSet == VK_NULL_HANDLE ) {
						VK_ShadowMap_MarkStencilFallbackSticky( vLight );
						globalShadowState = NULL;
					}
				}
			}
			if ( localShadowState != NULL || globalShadowState != NULL ) {
				interPass.shadowLightCount++;
				// F3 elision evidence: the front end skipped this light's
				// stencil volume generation entirely
				if ( vLight->globalShadows == NULL && vLight->localShadows == NULL ) {
					interPass.elidedLightCount++;
				}
			}
		}
		if ( r_vkShadowFallbackTest.GetBool() &&
				( localShadowState != NULL || globalShadowState != NULL ) ) {
			VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			shadowState = NULL;
			localShadowState = NULL;
			globalShadowState = NULL;
		}

		// Determine shadow need per retail ownership chain. A LOCAL receiver
		// only sees global casters; a GLOBAL receiver sees both. This matters
		// when a map resource failed or a target lacks stencil: receivers that
		// genuinely need unavailable shadow data prefer the retained stencil
		// path. If neither ownership path can be submitted, preserve the direct
		// light unshadowed for this frame instead of visibly dropping the light.
		const int incompleteMapMask =
				vLight->shadowMapIncompleteMapMask
				| vLight->shadowMapPrelightMapMissingMask;
		const int incompleteStencilMask =
				vLight->shadowMapIncompleteStencilMask
				| ( vLight->shadowMapPrelightStencilRequiredMask
					& ~vLight->shadowMapPrelightStencilReadyMask );
		const int hybridIncompleteMask =
				vLight->shadowMapHybridIncompleteMask
				| vLight->shadowMapPrelightMapMissingMask;
		const bool hasGlobalStencilSupplement =
				vLight->globalShadowMapStencilSupplements != NULL;
		const bool hasLocalStencilSupplement =
				vLight->localShadowMapStencilSupplements != NULL;
		const bool hasGlobalCasters = vLight->globalShadows != NULL
				|| vLight->globalShadowMapCasters != NULL
				|| vLight->globalShadowMapDynamicCasters != NULL;
		const bool hasLocalCasters = vLight->localShadows != NULL
				|| vLight->localShadowMapCasters != NULL
				|| vLight->localShadowMapDynamicCasters != NULL;
		const bool shadowingEnabled = r_shadows.GetBool()
				&& vLight->lightShader->LightCastsShadows()
				&& ( vLight->lightDef == NULL
					|| !vLight->lightDef->parms.noShadows )
				&& !( vLight->shadowMapFade >= 0.999f && VK_ShadowMap_DebugModeValue() < 0.5f )
				&& ( hasGlobalCasters || hasLocalCasters
					|| incompleteMapMask != 0 );
		const bool localReceiverNeedsShadow = shadowingEnabled
				&& vLight->localInteractions != NULL
				&& ( hasGlobalCasters
					|| ( incompleteMapMask
						& SHADOWMAP_RECEIVER_MASK_LOCAL ) != 0 );
		const bool globalReceiverNeedsShadow = shadowingEnabled
				&& vLight->globalInteractions != NULL
				&& ( hasGlobalCasters || hasLocalCasters
					|| ( incompleteMapMask
						& SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0 );
		const bool translucentReceiverNeedsShadow = shadowingEnabled
				&& vLight->translucentInteractions != NULL
				&& ( hasGlobalCasters || hasLocalCasters
					|| ( incompleteMapMask
						& SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0 )
				&& ( globalShadowState != NULL
					? r_shadowMapTranslucentReceivers.GetBool()
					: r_stencilTranslucentShadows.GetBool() );
		const bool localMapNeedsSupplement =
				localReceiverNeedsShadow &&
				localShadowState != NULL &&
				( incompleteMapMask &
					SHADOWMAP_RECEIVER_MASK_LOCAL ) != 0;
		const bool globalOpaqueMapNeedsSupplement =
				globalReceiverNeedsShadow &&
				globalShadowState != NULL &&
				( incompleteMapMask &
					SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0;
		const bool translucentMapNeedsSupplement =
				translucentReceiverNeedsShadow &&
				globalShadowState != NULL &&
				( incompleteMapMask &
					SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0;
		const bool localReceiverNeedsFallback =
				localReceiverNeedsShadow &&
				localShadowState == NULL;
		const bool globalOpaqueReceiverNeedsFallback =
				globalReceiverNeedsShadow &&
				globalShadowState == NULL;
		const bool translucentReceiverNeedsFallback =
				translucentReceiverNeedsShadow &&
				globalShadowState == NULL;
		const bool globalReceiverNeedsFallback =
				globalOpaqueReceiverNeedsFallback ||
				translucentReceiverNeedsFallback;
		const bool localReceiverNeedsStencil =
				localReceiverNeedsFallback ||
				localMapNeedsSupplement;
		const bool globalOpaqueReceiverNeedsStencil =
				globalOpaqueReceiverNeedsFallback ||
				globalOpaqueMapNeedsSupplement;
		const bool translucentReceiverNeedsStencil =
				translucentReceiverNeedsFallback ||
				translucentMapNeedsSupplement;
		const bool globalReceiverNeedsStencil =
				globalOpaqueReceiverNeedsStencil ||
				translucentReceiverNeedsStencil;
		const bool missingRequiredShadow =
				localReceiverNeedsStencil ||
				globalReceiverNeedsStencil;
		const bool localStencilOwnershipComplete =
				localMapNeedsSupplement
					? ( ( hybridIncompleteMask &
							SHADOWMAP_RECEIVER_MASK_LOCAL ) == 0
						&& hasGlobalStencilSupplement )
					: ( ( incompleteStencilMask &
							SHADOWMAP_RECEIVER_MASK_LOCAL ) == 0 );
		const bool globalStencilOwnershipComplete =
				( globalOpaqueMapNeedsSupplement ||
					translucentMapNeedsSupplement )
					? ( ( hybridIncompleteMask &
							SHADOWMAP_RECEIVER_MASK_GLOBAL ) == 0
						&& ( hasGlobalStencilSupplement ||
							hasLocalStencilSupplement ) )
					: ( ( incompleteStencilMask &
							SHADOWMAP_RECEIVER_MASK_GLOBAL ) == 0 );
		const bool localEmptyFallback =
				localReceiverNeedsFallback &&
				localStencilOwnershipComplete &&
				vLight->globalShadows == NULL;
		const bool globalEmptyFallback =
				globalReceiverNeedsFallback &&
				globalStencilOwnershipComplete &&
				vLight->globalShadows == NULL &&
				vLight->localShadows == NULL;
		const bool stencilResourcesReady =
				activeTargetHasStencil &&
				interPass.pipelineStencilShadow != VK_NULL_HANDLE &&
				!r_vkShadowFallbackTest.GetBool();
		// A receiver whose map never came (the view's cube pool or atlas ran
		// out) and whose stencil ownership is incomplete still has the
		// volumes it does have: casters only the map carries, such as
		// alpha-tested grates, which the original stencil shadows never cast.
		// Those volumes give the original game's shadows; without them the
		// whole light drew unshadowed (#258). A receiver with no volume at all
		// stays unshadowed for the frame.
		const bool localPartialStencil =
				localReceiverNeedsFallback &&
				!localStencilOwnershipComplete &&
				vLight->globalShadows != NULL;
		const bool globalPartialStencil =
				globalReceiverNeedsFallback &&
				!globalOpaqueMapNeedsSupplement &&
				!translucentMapNeedsSupplement &&
				!globalStencilOwnershipComplete &&
				( vLight->globalShadows != NULL || vLight->localShadows != NULL );
		const bool localStencilFallback =
				localReceiverNeedsStencil &&
				!localEmptyFallback &&
				( localStencilOwnershipComplete || localPartialStencil ) &&
				stencilResourcesReady;
		const bool globalStencilFallback =
				globalReceiverNeedsStencil &&
				!globalEmptyFallback &&
				( globalStencilOwnershipComplete || globalPartialStencil ) &&
				stencilResourcesReady;
		const bool anyStencilFallback =
				localStencilFallback ||
				globalStencilFallback;
		const bool unresolvedBeforeSubmit =
				( localReceiverNeedsStencil &&
					!localEmptyFallback &&
					!localStencilFallback )
				|| ( globalReceiverNeedsStencil &&
					!globalEmptyFallback &&
					!globalStencilFallback );
		if ( missingRequiredShadow && unresolvedBeforeSubmit ) {
			static bool warnedUnshadowedFallback = false;
			if ( !warnedUnshadowedFallback ) {
				warnedUnshadowedFallback = true;
				common->Warning( "Vulkan: required shadow resource unavailable; affected light receivers fall back unshadowed "
					"(light=%d shader=%s stencilTarget=%d mapMask=0x%x stencilMask=0x%x hybridMask=0x%x localMap=%d globalMap=%d)",
					vLight->lightDef != NULL ? vLight->lightDef->index : -1,
					vLight->lightShader->GetName(), activeTargetHasStencil ? 1 : 0,
					incompleteMapMask, incompleteStencilMask, hybridIncompleteMask,
					localShadowState != NULL ? 1 : 0, globalShadowState != NULL ? 1 : 0 );
			}
		}

		bool globalOpaqueReceiverDrawn = false;
		bool localReceiverDrawn = false;
		bool localReceiverDrewWithStencil = false;
		bool globalStencilPassComplete = false;
		if ( anyStencilFallback ) {
			interPass.stencilLightCount++;

			// LOCAL and GLOBAL can independently require a full fallback or a
			// map supplement, so a supplement-only chain must never be
			// contaminated by full-volume casters already represented in the
			// filtered map. Stencil is therefore rebuilt per receiver whenever the
			// two chains differ -- but when they are the same chain, GLOBAL builds
			// on what LOCAL already stamped, as the OpenGL path does.
			const drawSurf_t *localBranchVolumes = NULL;
			bool localBranchStampComplete = false;
			if ( localStencilFallback ) {
				VK_Inter_SelectShadowMode( NULL, NULL );
				VK_Inter_StencilClear( vLight );
				vkCmdSetStencilTestEnable( cmd, VK_TRUE );
				vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK,
						VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
						VK_STENCIL_OP_KEEP, VK_COMPARE_OP_GREATER_OR_EQUAL );
				vkCmdSetStencilCompareMask( cmd,
						VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
				vkCmdSetStencilWriteMask( cmd,
						VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
				vkCmdSetStencilReference( cmd,
						VK_STENCIL_FACE_FRONT_AND_BACK, 128 );
				const drawSurf_t *localGlobalVolumes =
						localMapNeedsSupplement
							? vLight->globalShadowMapStencilSupplements
							: vLight->globalShadows;
				const bool localVolumePassComplete =
						VK_StencilShadowPass( localGlobalVolumes );
				localBranchVolumes = localGlobalVolumes;
				localBranchStampComplete = localVolumePassComplete;
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
						interPass.pipelineUnshadowed );
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
				if ( localVolumePassComplete ) {
					VK_Inter_SelectShadowMode(
						localMapNeedsSupplement ? shadowState : NULL,
						localMapNeedsSupplement ? localShadowState : NULL );
					vkCmdSetStencilTestEnable( cmd, VK_TRUE );
					VK_DrawInteractionChain( vLight->localInteractions );
					localReceiverDrewWithStencil = true;
					localReceiverDrawn = true;
				}
			}

			if ( !localReceiverDrewWithStencil &&
					vLight->localInteractions != NULL &&
					( localEmptyFallback ||
						!localReceiverNeedsStencil ) ) {
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
				vkCmdSetStencilTestEnable( cmd, VK_FALSE );
				VK_Inter_SelectShadowMode(
					localEmptyFallback ? NULL : shadowState,
					localEmptyFallback ? NULL : localShadowState );
				VK_DrawInteractionChain( vLight->localInteractions );
				localReceiverDrawn = true;
			}

			if ( globalStencilFallback ) {
				VK_Inter_SelectShadowMode( NULL, NULL );
				vkCmdSetStencilTestEnable( cmd, VK_TRUE );
				vkCmdSetStencilOp( cmd, VK_STENCIL_FACE_FRONT_AND_BACK,
						VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
						VK_STENCIL_OP_KEEP, VK_COMPARE_OP_GREATER_OR_EQUAL );
				vkCmdSetStencilCompareMask( cmd,
						VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
				vkCmdSetStencilWriteMask( cmd,
						VK_STENCIL_FACE_FRONT_AND_BACK, 255 );
				vkCmdSetStencilReference( cmd,
						VK_STENCIL_FACE_FRONT_AND_BACK, 128 );
				const drawSurf_t *globalGlobalVolumes =
						( globalOpaqueMapNeedsSupplement ||
							translucentMapNeedsSupplement )
							? vLight->globalShadowMapStencilSupplements
							: vLight->globalShadows;
				const drawSurf_t *globalLocalVolumes =
						( globalOpaqueMapNeedsSupplement ||
							translucentMapNeedsSupplement )
							? vLight->localShadowMapStencilSupplements
							: vLight->localShadows;
				// The LOCAL branch already stamped this exact chain and the receiver
				// draws between the two keep stencil (KEEP/KEEP/KEEP), so its result
				// is still resident. Build on it the way the OpenGL path does -- one
				// clear, globalShadows stamped once, then localShadows on top --
				// instead of clearing and rasterizing the same volumes again.
				const bool reuseLocalBranchStencil =
						localBranchStampComplete &&
						localBranchVolumes == globalGlobalVolumes;
				if ( !reuseLocalBranchStencil ) {
					VK_Inter_StencilClear( vLight );
				}
				const bool globalVolumePassComplete = reuseLocalBranchStencil
						? true
						: VK_StencilShadowPass( globalGlobalVolumes );
				const bool localVolumePassComplete =
						VK_StencilShadowPass( globalLocalVolumes );
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
						interPass.pipelineUnshadowed );
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
				globalStencilPassComplete =
						globalVolumePassComplete &&
						localVolumePassComplete;
				if ( globalOpaqueReceiverNeedsStencil &&
						globalStencilPassComplete ) {
					VK_Inter_SelectShadowMode(
						globalOpaqueMapNeedsSupplement
							? shadowState : NULL,
						globalOpaqueMapNeedsSupplement
							? globalShadowState : NULL );
					vkCmdSetStencilTestEnable( cmd, VK_TRUE );
					VK_DrawInteractionChain( vLight->globalInteractions );
					globalOpaqueReceiverDrawn = true;
				}
			}

			// A late geometry bind/stream failure can invalidate only the
			// ownership accumulated so far. Never consume a partial stencil
			// buffer: keep any already-complete receiver draw, then use a
			// valid ownership map, an independently proven empty fallback, or
			// preserve direct illumination without a shadow for this frame.
			vkCmdSetStencilTestEnable( cmd, VK_FALSE );
			if ( !globalOpaqueReceiverDrawn &&
					vLight->globalInteractions != NULL &&
					( globalEmptyFallback ||
						!globalOpaqueReceiverNeedsStencil ) ) {
				VK_Inter_SelectShadowMode(
					globalEmptyFallback ? NULL : shadowState,
					globalEmptyFallback ? NULL : globalShadowState );
				VK_DrawInteractionChain( vLight->globalInteractions );
				globalOpaqueReceiverDrawn = true;
			}

			const bool runtimeMissingRequiredShadow =
					( localStencilFallback &&
						!localReceiverDrewWithStencil )
					|| ( globalStencilFallback &&
						!globalStencilPassComplete );
			if ( runtimeMissingRequiredShadow ) {
				static bool warnedIncompleteStencilSubmission = false;
				if ( !warnedIncompleteStencilSubmission ) {
					warnedIncompleteStencilSubmission = true;
					common->Warning( "Vulkan: stencil shadow volume submission incomplete; affected light receivers fall back unshadowed" );
				}
			}
		} else {
			// Opaque interactions test EQUAL against the depth fill. Select
			// each ownership map immediately before its receiver chain so a
			// shared model space still receives the pass-specific atlas rect
			// or point-cube descriptor.
			if ( vLight->localInteractions != NULL || vLight->globalInteractions != NULL ) {
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
			}
			if ( vLight->localInteractions != NULL &&
					( localEmptyFallback ||
						!localReceiverNeedsStencil ) ) {
				VK_Inter_SelectShadowMode(
					localEmptyFallback ? NULL : shadowState,
					localEmptyFallback ? NULL : localShadowState );
				VK_DrawInteractionChain( vLight->localInteractions );
				localReceiverDrawn = true;
			}
			if ( vLight->globalInteractions != NULL &&
					( globalEmptyFallback ||
						!globalOpaqueReceiverNeedsStencil ) ) {
				VK_Inter_SelectShadowMode(
					globalEmptyFallback ? NULL : shadowState,
					globalEmptyFallback ? NULL : globalShadowState );
				VK_DrawInteractionChain( vLight->globalInteractions );
				globalOpaqueReceiverDrawn = true;
			}
		}

		// Shadow allocation/admission and late stencil streaming failures are
		// recoverable presentation failures. A transient loss of shadowing is
		// preferable to dropping the light contribution for a complete frame.
		if ( !localReceiverDrawn && vLight->localInteractions != NULL ) {
			vkCmdSetStencilTestEnable( cmd, VK_FALSE );
			vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
			VK_Inter_SelectShadowMode( NULL, NULL );
			VK_DrawInteractionChain( vLight->localInteractions );
		}
		if ( !globalOpaqueReceiverDrawn && vLight->globalInteractions != NULL ) {
			vkCmdSetStencilTestEnable( cmd, VK_FALSE );
			vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
			VK_Inter_SelectShadowMode( NULL, NULL );
			VK_DrawInteractionChain( vLight->globalInteractions );
			globalOpaqueReceiverDrawn = true;
		}

		if ( !r_skipTranslucent.GetBool() ) {
			if ( vLight->translucentInteractions != NULL ) {
				const bool translucentUsesStencilFallback =
						translucentReceiverNeedsStencil &&
						globalStencilFallback &&
						globalStencilPassComplete;
				const bool translucentUsesEmptyFallback =
						translucentReceiverNeedsFallback &&
						globalEmptyFallback;
				const bool translucentUsesUnshadowedFallback =
						translucentReceiverNeedsStencil &&
						!translucentUsesStencilFallback &&
						!translucentUsesEmptyFallback;
				const bool drawTranslucentReceiver =
						!translucentReceiverNeedsStencil ||
						translucentUsesStencilFallback ||
						translucentUsesEmptyFallback ||
						translucentUsesUnshadowedFallback;
				// Translucent receivers keep the GLOBAL pass state, matching the
				// GL pair where the global opaque pass is the last mapped state.
				if ( translucentUsesStencilFallback ) {
					VK_Inter_SelectShadowMode(
						translucentMapNeedsSupplement
							? shadowState : NULL,
						translucentMapNeedsSupplement
							? globalShadowState : NULL );
					vkCmdSetStencilTestEnable( cmd, VK_TRUE );
				} else if ( translucentUsesUnshadowedFallback ) {
					VK_Inter_SelectShadowMode( NULL, NULL );
					vkCmdSetStencilTestEnable( cmd, VK_FALSE );
				} else if ( drawTranslucentReceiver &&
						translucentReceiverNeedsShadow &&
						globalShadowState != NULL ) {
					VK_Inter_SelectShadowMode( shadowState, globalShadowState );
				} else {
					VK_Inter_SelectShadowMode( NULL, NULL );
					vkCmdSetStencilTestEnable( cmd, VK_FALSE );
				}
				// GLS_DEPTHFUNC_LESS maps to glDepthFunc(GL_LEQUAL)
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
				if ( drawTranslucentReceiver ) {
					VK_DrawInteractionChain( vLight->translucentInteractions, false, false );
				}
			}
		}

		// Draw only the authored receivers skipped by a mapped chain. Doing
		// this after translucent submission preserves any full/hybrid stencil
		// ownership that those earlier passes still needed.
		if ( interPass.authoredStencilChains != 0 ) {
			VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			if ( !anyStencilFallback ) { ++interPass.stencilLightCount; }
			if ( ( interPass.authoredStencilChains & 1 ) != 0 ) {
				VK_DrawAuthoredStencilReceivers( vLight, vLight->localInteractions, false, false,
					stencilResourcesReady );
			}
			if ( ( interPass.authoredStencilChains & 2 ) != 0 ) {
				VK_DrawAuthoredStencilReceivers( vLight, vLight->globalInteractions, true, false,
					stencilResourcesReady );
			}
			if ( ( interPass.authoredStencilChains & 4 ) != 0 ) {
				VK_DrawAuthoredStencilReceivers( vLight, vLight->translucentInteractions, true, true,
					stencilResourcesReady );
			}
		}

		// stencil reset: the next light (and the ambient walks) start
		// stencil-free
		if ( anyStencilFallback ) {
			vkCmdSetStencilTestEnable( cmd, VK_FALSE );
		}
	}

	if ( interPass.rtShadowsActive ) {
		VK_RayTracing_FlushShadowDrawRing();
	}

	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
		vkCmdSetDepthBounds( cmd, 0.0f, 1.0f );
	}

	// restore the depth-range baseline for the ambient walks
	if ( interPass.weaponDepthRange ) {
		interPass.viewport.maxDepth = 1.0f;
		vkCmdSetViewport( cmd, 0, 1, &interPass.viewport );
	}

	// one-shot bring-up evidence that the interaction pass emitted real work
	static bool loggedFirstInteractionPass = false;
	if ( !loggedFirstInteractionPass && interPass.drawCount > 0 ) {
		loggedFirstInteractionPass = true;
		common->Printf( "Vulkan: first interaction pass drew %d interactions across %d lights\n",
				interPass.drawCount, interPass.lightCount );
	}

	// Native Vulkan PBR here owns opaque/perforated direct lighting. Emission
	// is submitted once by the ambient walker through the same material gate.
	// Keep its admission observable
	// without conflating those draws with the retail-compatible fallback path.
	static bool loggedFirstNativePBRPass = false;
	if ( !loggedFirstNativePBRPass && interPass.nativePBRDrawCount > 0 ) {
		loggedFirstNativePBRPass = true;
		common->Printf( "Vulkan: native PBR direct interactions active (%d draws)\n",
				interPass.nativePBRDrawCount );
	}
	static bool loggedFirstTransparentPass = false;
	if ( !loggedFirstTransparentPass && vkPBRTransparentDrawCount > 0 ) {
		loggedFirstTransparentPass = true;
		common->Printf( "Vulkan: native PBR ordered transparency recorded %d draws\n",
				vkPBRTransparentDrawCount );
	}

	// one-shot bring-up evidence that shadow-receiving interactions drew
	static bool loggedFirstShadowReceivers = false;
	if ( !loggedFirstShadowReceivers && interPass.shadowDrawCount > 0 ) {
		loggedFirstShadowReceivers = true;
		common->Printf( "Vulkan: first shadow-receiving interaction pass drew %d shadowed interactions across %d shadow lights\n",
				interPass.shadowDrawCount, interPass.shadowLightCount );
	}

	// one-shot bring-up evidence that stencil shadow volumes drew (Phase G1)
	static bool loggedFirstStencilShadowPass = false;
	if ( !loggedFirstStencilShadowPass && interPass.volumeDrawCount > 0 ) {
		loggedFirstStencilShadowPass = true;
		common->Printf( "Vulkan: first stencil shadow pass: %d volumes (%d preload), %d lights\n",
				interPass.volumeDrawCount, interPass.volumePreloadCount, interPass.stencilLightCount );
		if ( interPass.volumeSkipCount > 0 ) {
			common->Printf( "Vulkan: stencil shadow pass skipped %d prim-batch/cache-less volumes\n",
					interPass.volumeSkipCount );
		}
	}

	// one-shot bring-up evidence the front end elided stencil volume
	// generation for shadow-mapped lights (Phase F3
	// RB_ShadowMapResourcesKnownGood honesty)
	static bool loggedFirstElision = false;
	if ( !loggedFirstElision && interPass.elidedLightCount > 0 ) {
		loggedFirstElision = true;
		common->Printf( "Vulkan: stencil elision active: %d of %d shadow-mapped lights carry no stencil volumes\n",
				interPass.elidedLightCount, interPass.shadowLightCount );
	}
}

/*
===============================================================================

	Shared fixed-classic fog/blend consumer

	The backend-neutral domain owns light/stage interpretation and publishes one
	atomic, source-ordered phase.  Vulkan retains every exact pipeline,
	descriptor, uniform slice and geometry offset before the first attachment
	write.  A failed preflight rewinds both speculative rings and leaves the
	established VK_Fog_DrawAllLights walker below completely untouched.

===============================================================================
*/

enum vkClassicFogBlendRejectDetail_t {
	VK_CLASSIC_FOG_BLEND_REJECT_VIEW = 1,
	VK_CLASSIC_FOG_BLEND_REJECT_COUNTS,
	VK_CLASSIC_FOG_BLEND_REJECT_ORDER,
	VK_CLASSIC_FOG_BLEND_REJECT_OFFSCREEN_TARGET,
	VK_CLASSIC_FOG_BLEND_REJECT_RENDER_SCOPE,
	VK_CLASSIC_FOG_BLEND_REJECT_PIPELINE,
	VK_CLASSIC_FOG_BLEND_REJECT_STATE,
	VK_CLASSIC_FOG_BLEND_REJECT_SCISSOR,
	VK_CLASSIC_FOG_BLEND_REJECT_GEOMETRY,
	VK_CLASSIC_FOG_BLEND_REJECT_TEXTURE,
	VK_CLASSIC_FOG_BLEND_REJECT_UNIFORM
};

typedef struct vkClassicFogBlendDrawPlan_s {
	const classicFogBlendDomainPrimitive_t *primitive;
	const classicFogBlendDomainLight_t *light;
	const classicFogBlendDomainLightStage_t *stage;
	VkPipeline		pipeline;
	VkDescriptorSet	textureSets[ 2 ];
	VkRect2D		scissor;
	VkCullModeFlags	cullMode;
	VkCompareOp		depthCompare;
	int			vertexOffset;
	int			indexOffset;
	int			uniformOffset;
	vkInteractionPush_t	push;
	vkBlendLightBlock_t	blendBlock;
} vkClassicFogBlendDrawPlan_t;

typedef struct vkClassicFogBlendPreparedView_s {
	const classicFogBlendDomainView_t *view;
	const viewDef_t		*viewDef;
	VkCommandBuffer		cmd;
	VkPipelineLayout	layout;
	VkPipeline		fogPipeline;
	VkDescriptorSet		uniformSet;
	VkViewport		viewport;
	int			frameSlot;
	int			framebufferWidth;
	int			framebufferHeight;
	int			drawPlanCount;
	int			noopPrimitiveCount;
	int			noopLightStageCount;
	int			noopLightCount;
	int			submittedFogReceivers;
	int			submittedFogFrustums;
	int			submittedBlendReceivers;
	int			uniformCheckpoint;
	bool			ready;
	bool			committed;
	vkClassicFogBlendDrawPlan_t draws[
		CLASSIC_FOG_BLEND_DOMAIN_MAX_PRIMITIVES ];
} vkClassicFogBlendPreparedView_t;

static vkClassicFogBlendPreparedView_t vkClassicFogBlendPrepared;

static bool VK_ClassicFogBlend_Fail( const viewDef_t *viewDef,
		classicFogBlendDomainFailure_t failure, int detail ) {
	if ( vkClassicFogBlendPrepared.uniformCheckpoint >= 0 ) {
		VK_Exec_InteractionUniformRestore(
			vkClassicFogBlendPrepared.uniformCheckpoint );
	}
	// Safe before the checkpoint exists and mandatory after any speculative
	// upload.  The classic walker may need the exact same ring capacity/memos.
	VK_Exec_SharedInteractionGeometryRestore();
	R_ClassicFogBlendDomain_RecordBackendFallback( viewDef,
		CLASSIC_FOG_BLEND_BACKEND_VULKAN,
		failure == CLASSIC_FOG_BLEND_FAILURE_NONE
			? CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED : failure,
		detail );
	memset( &vkClassicFogBlendPrepared, 0,
		offsetof( vkClassicFogBlendPreparedView_t, draws ) );
	vkClassicFogBlendPrepared.uniformCheckpoint = -1;
	return false;
}

static bool VK_ClassicFogBlend_FloatsFinite( const float *values,
		int count ) {
	if ( values == NULL || count < 0 ) {
		return false;
	}
	for ( int i = 0; i < count; ++i ) {
		if ( !std::isfinite( values[ i ] ) ) {
			return false;
		}
	}
	return true;
}

static bool VK_ClassicFogBlend_MapSourceBlend(
		rendererBlendFactor_t factor, int &bits ) {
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

static bool VK_ClassicFogBlend_MapDestinationBlend(
		rendererBlendFactor_t factor, int &bits ) {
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

static bool VK_ClassicFogBlend_MapCull( rendererCullMode_t cull,
		VkCullModeFlags &mode ) {
	switch ( cull ) {
	case RENDERER_CULL_NONE: mode = VK_CULL_MODE_NONE; return true;
	case RENDERER_CULL_FRONT: mode = VK_CULL_MODE_FRONT_BIT; return true;
	case RENDERER_CULL_BACK: mode = VK_CULL_MODE_BACK_BIT; return true;
	default: return false;
	}
}

static bool VK_ClassicFogBlend_MapStageState(
		const classicFogBlendDomainLightStage_t &stage,
		const classicFogBlendDomainPrimitive_t &primitive,
		int &pipelineBits, VkCompareOp &depthCompare,
		VkCullModeFlags &cullMode ) {
	pipelineBits = 0;
	if ( stage.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| stage.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| stage.blend.sourceAlpha != stage.blend.sourceColor
			|| stage.blend.destinationAlpha
				!= stage.blend.destinationColor
			|| !stage.depth.testEnabled || stage.depth.writeEnabled
			|| stage.depth.compareOperation != RENDERER_COMPARE_EQUAL
			|| !primitive.depth.testEnabled || primitive.depth.writeEnabled
			|| stage.alphaTestEnabled
			|| ( stage.colorWriteMask
				& ~static_cast<std::uint32_t>(
					RENDERER_COLOR_WRITE_RGBA ) ) != 0 ) {
		return false;
	}
	const bool replacementBlend =
		stage.blend.sourceColor == RENDERER_BLEND_ONE
		&& stage.blend.destinationColor == RENDERER_BLEND_ZERO;
	if ( stage.blend.enabled == replacementBlend ) {
		return false;
	}

	int sourceBits = 0;
	int destinationBits = 0;
	if ( !VK_ClassicFogBlend_MapSourceBlend(
			stage.blend.sourceColor, sourceBits )
			|| !VK_ClassicFogBlend_MapDestinationBlend(
				stage.blend.destinationColor, destinationBits ) ) {
		return false;
	}
	pipelineBits = sourceBits | destinationBits;
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_RED ) == 0 ) {
		pipelineBits |= GLS_REDMASK;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_GREEN ) == 0 ) {
		pipelineBits |= GLS_GREENMASK;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_BLUE ) == 0 ) {
		pipelineBits |= GLS_BLUEMASK;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_ALPHA ) == 0 ) {
		pipelineBits |= GLS_ALPHAMASK;
	}

	if ( primitive.kind == CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER
			|| primitive.kind
				== CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP ) {
		if ( stage.blend.sourceColor != RENDERER_BLEND_SRC_ALPHA
				|| stage.blend.destinationColor
					!= RENDERER_BLEND_ONE_MINUS_SRC_ALPHA
				|| !stage.blend.enabled
				|| stage.colorWriteMask != RENDERER_COLOR_WRITE_RGBA
				|| stage.cull != RENDERER_CULL_FRONT ) {
			return false;
		}
		const bool cap = primitive.kind
			== CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP;
		if ( primitive.depth.compareOperation
				!= ( cap ? RENDERER_COMPARE_LESS_OR_EQUAL
					: RENDERER_COMPARE_EQUAL )
				|| primitive.cull
					!= ( cap ? RENDERER_CULL_BACK
						: RENDERER_CULL_FRONT ) ) {
			return false;
		}
		depthCompare = cap
			? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_EQUAL;
		return VK_ClassicFogBlend_MapCull( primitive.cull, cullMode );
	}

	if ( primitive.kind != CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ) {
		return false;
	}
	if ( primitive.depth.compareOperation != RENDERER_COMPARE_EQUAL
			|| primitive.cull != stage.cull ) {
		return false;
	}
	depthCompare = VK_COMPARE_OP_EQUAL;
	return VK_ClassicFogBlend_MapCull( primitive.cull, cullMode );
}

static bool VK_ClassicFogBlend_BuildScissor(
		const classicFogBlendDomainView_t &view,
		const classicFogBlendDomainPrimitive_t &primitive,
		int framebufferWidth, int framebufferHeight, VkRect2D &scissor ) {
	const int viewportWidth = view.viewportX2 - view.viewportX1 + 1;
	const int viewportHeight = view.viewportY2 - view.viewportY1 + 1;
	const int requestedX1 = view.useScissor
		? primitive.scissorX1 : view.scissorX1;
	const int requestedY1 = view.useScissor
		? primitive.scissorY1 : view.scissorY1;
	const int requestedX2 = view.useScissor
		? primitive.scissorX2 : view.scissorX2;
	const int requestedY2 = view.useScissor
		? primitive.scissorY2 : view.scissorY2;
	if ( viewportWidth <= 0 || viewportHeight <= 0
			|| framebufferWidth <= 0 || framebufferHeight <= 0
			|| requestedX2 < requestedX1
			|| requestedY2 < requestedY1 ) {
		return false;
	}

	int x0 = Max( view.viewportX1, view.viewportX1 + requestedX1 );
	int x1 = Min( view.viewportX1 + viewportWidth,
		view.viewportX1 + requestedX2 + 1 );
	int y0GL = Max( view.viewportY1, view.viewportY1 + requestedY1 );
	int y1GL = Min( view.viewportY1 + viewportHeight,
		view.viewportY1 + requestedY2 + 1 );
	x0 = Max( 0, x0 );
	x1 = Min( framebufferWidth, x1 );
	y0GL = Max( 0, y0GL );
	y1GL = Min( framebufferHeight, y1GL );
	if ( x1 <= x0 || y1GL <= y0GL ) {
		return false;
	}
	scissor.offset.x = x0;
	scissor.offset.y = VK_Exec_ActiveLowerOrigin() ? y0GL : framebufferHeight - y1GL;
	scissor.extent.width = static_cast<std::uint32_t>( x1 - x0 );
	scissor.extent.height = static_cast<std::uint32_t>( y1GL - y0GL );
	return true;
}

static bool VK_ClassicFogBlend_ResolveDescriptor(
		std::uint64_t resourceId, VkDescriptorSet &descriptor ) {
	descriptor = VK_NULL_HANDLE;
	const classicFogBlendDomainTexture_t *texture =
		R_ClassicFogBlendDomain_ResolveTexture( resourceId );
	if ( texture == NULL || texture->textureResourceId != resourceId
			|| texture->image == NULL || !texture->loaded
			|| texture->defaulted || texture->mutableImage
			|| texture->textureHandle == 0xFFFFFFFFu /* TEXTURE_NOT_LOADED */
			|| !texture->image->IsLoaded()
			|| texture->image->IsDefaulted()
			|| texture->textureHandle
				!= const_cast<idImage *>( texture->image )->GetDeviceHandle()
			|| texture->filter != texture->image->GetFilter()
			|| texture->repeat != texture->image->GetRepeat()
			|| texture->storageGeneration
				!= texture->image->GetStorageGeneration() ) {
		return false;
	}
	descriptor = VK_Exec_ImageDescriptor( texture->textureHandle, true );
	return descriptor != VK_NULL_HANDLE;
}

static bool VK_ClassicFogBlend_ValidateGeometry(
		const classicFogBlendDomainPrimitive_t &primitive ) {
	const srfTriangles_t *tri = primitive.legacyGeometry;
	if ( primitive.disposition != CLASSIC_FOG_BLEND_PRIMITIVE_DRAW
			|| tri == NULL || R_TriHasPrimBatchMesh( tri )
			|| primitive.vertexCount <= 0 || primitive.indexCount <= 0
			|| primitive.indexCount % 3 != 0
			|| primitive.firstIndex != 0 || primitive.vertexOffset != 0
			|| primitive.vertexCount
				> INT_MAX / static_cast<int>( sizeof( idDrawVert ) )
			|| primitive.indexCount
				> INT_MAX / static_cast<int>( sizeof( glIndex_t ) )
			|| tri->numVerts != primitive.vertexCount
			|| tri->numIndexes != primitive.indexCount
			|| tri->ambientCache == NULL
			|| ( tri->indexes == NULL && tri->indexCache == NULL )
			|| !VK_ClassicFogBlend_FloatsFinite(
				primitive.modelMatrix, 16 )
			|| !VK_ClassicFogBlend_FloatsFinite(
				primitive.modelViewMatrix, 16 )
			|| !VK_ClassicFogBlend_FloatsFinite(
				&primitive.localLightProject[ 0 ][ 0 ], 16 )
			|| !VK_ClassicFogBlend_FloatsFinite(
				&primitive.fogTexgen[ 0 ][ 0 ][ 0 ], 16 ) ) {
		return false;
	}
	if ( primitive.kind == CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP ) {
		return primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_FRUSTUM
			&& ( primitive.legacyDrawSurf == NULL
				|| primitive.legacyDrawSurf->geo == tri );
	}
	return primitive.legacyDrawSurf != NULL
		&& primitive.legacyDrawSurf->geo == tri
		&& ( primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_GLOBAL
			|| primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_LOCAL );
}

static void VK_ClassicFogBlend_BuildPayloads(
		const classicFogBlendDomainView_t &view,
		const classicFogBlendDomainPrimitive_t &primitive,
		const classicFogBlendDomainLight_t &light,
		const classicFogBlendDomainLightStage_t &stage,
		vkClassicFogBlendDrawPlan_t &plan ) {
	memset( &plan.push, 0, sizeof( plan.push ) );
	float mvpGL[ 16 ];
	myGlMultMatrix( primitive.modelViewMatrix, view.projectionMatrix, mvpGL );
	VK_FixupClipSpaceZ( plan.push.mvp, mvpGL );

	memset( &plan.blendBlock, 0, sizeof( plan.blendBlock ) );
	if ( primitive.kind == CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ) {
		for ( int component = 0; component < 4; ++component ) {
			// The front end sealed RB_GetShaderTextureMatrix's wrapped 2x4
			// rows. Fold them into S/T exactly as
			// RB_BakeTextureMatrixIntoTexgen does, with Q carrying translation.
			plan.blendBlock.lightProjectS[ component ] =
				stage.textureMatrix[ 0 ][ 0 ]
					* primitive.localLightProject[ 0 ][ component ]
				+ stage.textureMatrix[ 0 ][ 1 ]
					* primitive.localLightProject[ 1 ][ component ]
				+ stage.textureMatrix[ 0 ][ 3 ]
					* primitive.localLightProject[ 2 ][ component ];
			plan.blendBlock.lightProjectT[ component ] =
				stage.textureMatrix[ 1 ][ 0 ]
					* primitive.localLightProject[ 0 ][ component ]
				+ stage.textureMatrix[ 1 ][ 1 ]
					* primitive.localLightProject[ 1 ][ component ]
				+ stage.textureMatrix[ 1 ][ 3 ]
					* primitive.localLightProject[ 2 ][ component ];
		}
		memcpy( plan.blendBlock.lightProjectQ,
			primitive.localLightProject[ 2 ],
			sizeof( plan.blendBlock.lightProjectQ ) );
		memcpy( plan.blendBlock.lightFalloffS,
			primitive.localLightProject[ 3 ],
			sizeof( plan.blendBlock.lightFalloffS ) );
		memcpy( plan.blendBlock.color, stage.color,
			sizeof( plan.blendBlock.color ) );
	} else {
		// fog.vert consumes these exact localized planes from the shared push:
		// texture 0 S, texture 1 T, texture 1 S, then fog RGBA.
		memcpy( plan.push.a, primitive.fogTexgen[ 0 ][ 0 ],
			sizeof( plan.push.a ) );
		memcpy( plan.push.b, primitive.fogTexgen[ 1 ][ 1 ],
			sizeof( plan.push.b ) );
		memcpy( plan.push.c, primitive.fogTexgen[ 1 ][ 0 ],
			sizeof( plan.push.c ) );
		memcpy( plan.push.d, light.fogColor,
			sizeof( plan.push.d ) );
	}
}

static bool VK_ClassicFogBlend_ValidateRanges(
		const viewDef_t *viewDef,
		const classicFogBlendDomainView_t &view ) {
	int expectedSurface = view.firstSurface;
	int expectedStage = view.firstLightStage;
	int expectedPrimitive = view.firstPrimitive;
	int fogLights = 0;
	int blendLights = 0;
	int noopLights = 0;
	int activeStages = 0;
	int inactiveStages = 0;
	int noopStages = 0;
	int drawablePrimitives = 0;
	int noopPrimitives = 0;
	int fogReceivers = 0;
	int fogFrustums = 0;
	int blendReceivers = 0;
	int previousSourceOrdinal = -1;

	for ( int lightIndex = 0; lightIndex < view.lightCount; ++lightIndex ) {
		const classicFogBlendDomainLight_t *light =
			R_ClassicFogBlendDomain_ViewLight( view, lightIndex );
		if ( light == NULL || light->sourceOrdinal <= previousSourceOrdinal
				|| light->firstSurface != expectedSurface
				|| light->firstLightStage != expectedStage
				|| light->firstPrimitive != expectedPrimitive
				|| light->surfaceCount < 0 || light->lightStageCount < 0
				|| light->primitiveCount < 0
				|| light->activeLightStageCount < 0
				|| light->inactiveLightStageCount < 0
				|| light->activeLightStageCount
					+ light->inactiveLightStageCount
					!= light->lightStageCount
				|| light->drawablePrimitiveCount < 0
				|| light->noopPrimitiveCount < 0
				|| light->drawablePrimitiveCount
					+ light->noopPrimitiveCount != light->primitiveCount ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
		}
		previousSourceOrdinal = light->sourceOrdinal;
		expectedSurface += light->surfaceCount;
		expectedStage += light->lightStageCount;
		expectedPrimitive += light->primitiveCount;
		if ( light->kind == CLASSIC_FOG_BLEND_LIGHT_FOG ) {
			fogLights++;
		} else if ( light->kind == CLASSIC_FOG_BLEND_LIGHT_BLEND ) {
			blendLights++;
		} else {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_STATE );
		}
		if ( light->disposition != CLASSIC_FOG_BLEND_LIGHT_DRAW ) {
			if ( light->disposition <= CLASSIC_FOG_BLEND_LIGHT_DRAW
					|| light->disposition
						>= CLASSIC_FOG_BLEND_LIGHT_DISPOSITION_COUNT ) {
				return VK_ClassicFogBlend_Fail( viewDef,
					CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_FOG_BLEND_REJECT_STATE );
			}
			noopLights++;
		}

		int expectedStagePrimitive = light->firstPrimitive;
		int previousSourceStage = -1;
		for ( int stageIndex = 0; stageIndex < light->lightStageCount;
				++stageIndex ) {
			const classicFogBlendDomainLightStage_t *stage =
				R_ClassicFogBlendDomain_LightStage( *light, stageIndex );
			if ( stage == NULL
					|| stage->lightIndex != view.firstLight + lightIndex
					|| stage->sourceStageIndex <= previousSourceStage
					|| stage->firstPrimitive != expectedStagePrimitive
					|| stage->primitiveCount < 0
					|| stage->drawablePrimitiveCount < 0
					|| stage->noopPrimitiveCount < 0
					|| stage->drawablePrimitiveCount
						+ stage->noopPrimitiveCount
						!= stage->primitiveCount
					|| !VK_ClassicFogBlend_FloatsFinite(
						stage->color, 4 )
					|| !VK_ClassicFogBlend_FloatsFinite(
						&stage->textureMatrix[ 0 ][ 0 ], 8 )
					|| !std::isfinite( stage->condition )
					|| !std::isfinite( stage->alphaTestValue ) ) {
				return VK_ClassicFogBlend_Fail( viewDef,
					CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
					VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
			}
			previousSourceStage = stage->sourceStageIndex;
			int previousReceiver = -1;
			for ( int stagePrimitiveIndex = 0;
					stagePrimitiveIndex < stage->primitiveCount;
					++stagePrimitiveIndex ) {
				const int absolutePrimitive = stage->firstPrimitive
					+ stagePrimitiveIndex;
				const classicFogBlendDomainPrimitive_t *primitive =
					R_ClassicFogBlendDomain_ViewPrimitive( view,
						absolutePrimitive - view.firstPrimitive );
				if ( primitive == NULL
						|| primitive->lightIndex
							!= view.firstLight + lightIndex
						|| primitive->lightStageIndex
							!= light->firstLightStage + stageIndex
						|| ( primitive->kind
							!= CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP
							&& primitive->surfaceIndex
								!= light->firstSurface
									+ stagePrimitiveIndex )
						|| primitive->receiver < previousReceiver
						|| ( stage->disposition
							== CLASSIC_FOG_BLEND_STAGE_DRAW
							&& primitive->disposition
								!= CLASSIC_FOG_BLEND_PRIMITIVE_DRAW )
						|| ( stage->disposition
							!= CLASSIC_FOG_BLEND_STAGE_DRAW
							&& primitive->disposition
								== CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) ) {
					return VK_ClassicFogBlend_Fail( viewDef,
						CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
						VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
				}
				previousReceiver = primitive->receiver;
				if ( light->kind == CLASSIC_FOG_BLEND_LIGHT_FOG ) {
					const bool cap = primitive->kind
						== CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP;
					if ( ( !cap && primitive->kind
							!= CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER )
							|| cap != ( primitive->receiver
								== CLASSIC_FOG_BLEND_RECEIVER_FRUSTUM )
							|| ( cap && stagePrimitiveIndex
								!= stage->primitiveCount - 1 ) ) {
						return VK_ClassicFogBlend_Fail( viewDef,
							CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
							VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
					}
				} else if ( primitive->kind
						!= CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER
						|| primitive->receiver
							== CLASSIC_FOG_BLEND_RECEIVER_FRUSTUM ) {
					return VK_ClassicFogBlend_Fail( viewDef,
						CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
						VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
				}
			}
			expectedStagePrimitive += stage->primitiveCount;
			if ( stage->disposition == CLASSIC_FOG_BLEND_STAGE_DRAW ) {
				activeStages++;
			} else {
				if ( stage->disposition <= CLASSIC_FOG_BLEND_STAGE_DRAW
						|| stage->disposition
							>= CLASSIC_FOG_BLEND_STAGE_DISPOSITION_COUNT ) {
					return VK_ClassicFogBlend_Fail( viewDef,
						CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
						VK_CLASSIC_FOG_BLEND_REJECT_STATE );
				}
				noopStages++;
				if ( stage->disposition
						== CLASSIC_FOG_BLEND_STAGE_NOOP_INACTIVE_CONDITION ) {
					inactiveStages++;
				} else {
					activeStages++;
				}
			}
		}
		if ( expectedStagePrimitive
				!= light->firstPrimitive + light->primitiveCount ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
		}
	}

	for ( int primitiveIndex = 0; primitiveIndex < view.primitiveCount;
			++primitiveIndex ) {
		const classicFogBlendDomainPrimitive_t *primitive =
			R_ClassicFogBlendDomain_ViewPrimitive( view, primitiveIndex );
		if ( primitive == NULL
				|| primitive->lightIndex < view.firstLight
				|| primitive->lightIndex
					>= view.firstLight + view.lightCount ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
		}
		const int localLightIndex = primitive->lightIndex - view.firstLight;
		const classicFogBlendDomainLight_t *light =
			R_ClassicFogBlendDomain_ViewLight( view, localLightIndex );
		if ( light == NULL
				|| primitive->lightStageIndex < light->firstLightStage
				|| primitive->lightStageIndex
					>= light->firstLightStage + light->lightStageCount ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
		}
		const int localStageIndex = primitive->lightStageIndex
			- light->firstLightStage;
		const classicFogBlendDomainLightStage_t *stage =
			R_ClassicFogBlendDomain_LightStage( *light, localStageIndex );
		if ( stage == NULL
				|| ( primitive->kind
					!= CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP
					&& ( primitive->surfaceIndex < view.firstSurface
						|| primitive->surfaceIndex
							>= view.firstSurface + view.surfaceCount ) ) ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
				VK_CLASSIC_FOG_BLEND_REJECT_ORDER );
		}
		if ( primitive->disposition == CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) {
			drawablePrimitives++;
		} else {
			if ( primitive->disposition <= CLASSIC_FOG_BLEND_PRIMITIVE_DRAW
					|| primitive->disposition
						>= CLASSIC_FOG_BLEND_PRIMITIVE_DISPOSITION_COUNT ) {
				return VK_ClassicFogBlend_Fail( viewDef,
					CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_FOG_BLEND_REJECT_STATE );
			}
			noopPrimitives++;
		}
		switch ( primitive->kind ) {
		case CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER:
			if ( primitive->disposition == CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) {
				fogReceivers++;
			}
			break;
		case CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP:
			if ( primitive->disposition == CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) {
				fogFrustums++;
			}
			break;
		case CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER:
			if ( primitive->disposition == CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) {
				blendReceivers++;
			}
			break;
		default:
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_STATE );
		}
	}

	if ( expectedSurface != view.firstSurface + view.surfaceCount
			|| expectedStage != view.firstLightStage + view.lightStageCount
			|| expectedPrimitive != view.firstPrimitive + view.primitiveCount
			|| fogLights != view.fogLightCount
			|| blendLights != view.blendLightCount
			|| noopLights != view.noopLightCount
			|| activeStages != view.activeLightStageCount
			|| inactiveStages != view.inactiveLightStageCount
			|| noopStages != view.noopLightStageCount
			|| drawablePrimitives != view.drawablePrimitiveCount
			|| noopPrimitives != view.noopPrimitiveCount
			|| fogReceivers != view.fogReceiverPrimitiveCount
			|| fogFrustums != view.fogFrustumPrimitiveCount
			|| blendReceivers != view.blendPrimitiveCount ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_FOG_BLEND_REJECT_COUNTS );
	}
	return true;
}

bool VK_ClassicFogBlend_Preflight( const viewDef_t *viewDef ) {
	memset( &vkClassicFogBlendPrepared, 0,
		offsetof( vkClassicFogBlendPreparedView_t, draws ) );
	vkClassicFogBlendPreparedView_t &prepared = vkClassicFogBlendPrepared;
	prepared.uniformCheckpoint = -1;
	const classicFogBlendDomainView_t *view =
		R_ClassicFogBlendDomain_FindView( viewDef );
	prepared.view = view;
	prepared.viewDef = viewDef;
	if ( view == NULL ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_FOG_BLEND_REJECT_VIEW );
	}
	if ( view->backendOutcome[ CLASSIC_FOG_BLEND_BACKEND_VULKAN ]
			== CLASSIC_FOG_BLEND_BACKEND_FALLBACK ) {
		return false;
	}
	if ( !view->ready ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			view->failure != CLASSIC_FOG_BLEND_FAILURE_NONE
				? view->failure
				: CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
	}
	if ( r_skipFogLights.GetBool() || r_showOverDraw.GetInteger() != 0
			|| r_singleTriangle.GetBool() || r_skipRender.GetBool()
			|| r_skipRenderContext.GetBool()
			|| view->skipBlendLights != r_skipBlendLights.GetBool()
			|| view->useScissor != r_useScissor.GetBool() ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_FOG_BLEND_REJECT_STATE );
	}
	if ( viewDef == NULL || view->viewDef != viewDef
			|| view->lightCount < 0
			|| view->lightCount > CLASSIC_FOG_BLEND_DOMAIN_MAX_LIGHTS
			|| view->surfaceCount < 0
			|| view->surfaceCount > CLASSIC_FOG_BLEND_DOMAIN_MAX_SURFACES
			|| view->lightStageCount < 0
			|| view->lightStageCount
				> CLASSIC_FOG_BLEND_DOMAIN_MAX_LIGHT_STAGES
			|| view->primitiveCount < 0
			|| view->primitiveCount
				> CLASSIC_FOG_BLEND_DOMAIN_MAX_PRIMITIVES
			|| view->drawablePrimitiveCount < 0
			|| view->noopPrimitiveCount < 0
			|| view->drawablePrimitiveCount + view->noopPrimitiveCount
				!= view->primitiveCount ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_FOG_BLEND_REJECT_COUNTS );
	}
	if ( !VK_Exec_SharedInteractionTargetReady() ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_FOG_BLEND_REJECT_OFFSCREEN_TARGET );
	}

	prepared.cmd = VK_Exec_ActiveCmd();
	prepared.frameSlot = VK_Exec_ActiveFrameSlot();
	prepared.framebufferWidth = VK_Exec_ActiveFramebufferWidth();
	prepared.framebufferHeight = VK_Exec_ActiveFramebufferHeight();
	prepared.layout = view->drawablePrimitiveCount > 0
		? VK_Exec_FogBlendPipelineLayout() : VK_NULL_HANDLE;
	prepared.fogPipeline = view->fogReceiverPrimitiveCount > 0
		|| view->fogFrustumPrimitiveCount > 0
		? VK_Exec_FogPipeline() : VK_NULL_HANDLE;
	prepared.uniformSet = view->blendPrimitiveCount > 0
		? VK_Exec_InteractionUniformSet() : VK_NULL_HANDLE;
	if ( prepared.cmd == VK_NULL_HANDLE || prepared.frameSlot < 0
			|| prepared.framebufferWidth <= 0
			|| prepared.framebufferHeight <= 0 ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_FOG_BLEND_REJECT_RENDER_SCOPE );
	}
	if ( ( view->drawablePrimitiveCount > 0
				&& prepared.layout == VK_NULL_HANDLE )
			|| ( ( view->fogReceiverPrimitiveCount > 0
					|| view->fogFrustumPrimitiveCount > 0 )
				&& prepared.fogPipeline == VK_NULL_HANDLE )
			|| ( view->blendPrimitiveCount > 0
				&& prepared.uniformSet == VK_NULL_HANDLE ) ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_FOG_BLEND_REJECT_PIPELINE );
	}

	const int viewportWidth = view->viewportX2 - view->viewportX1 + 1;
	const int viewportHeight = view->viewportY2 - view->viewportY1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0
			|| view->viewportX1 < 0 || view->viewportY1 < 0
			|| view->viewportX1 != viewDef->viewport.x1
			|| view->viewportY1 != viewDef->viewport.y1
			|| view->viewportX2 != viewDef->viewport.x2
			|| view->viewportY2 != viewDef->viewport.y2
			|| view->scissorX1 != viewDef->scissor.x1
			|| view->scissorY1 != viewDef->scissor.y1
			|| view->scissorX2 != viewDef->scissor.x2
			|| view->scissorY2 != viewDef->scissor.y2
			|| view->viewportX1 + viewportWidth
				> prepared.framebufferWidth
			|| view->viewportY1 + viewportHeight
				> prepared.framebufferHeight
			|| !VK_ClassicFogBlend_FloatsFinite(
				view->projectionMatrix, 16 )
			|| memcmp( view->projectionMatrix, viewDef->projectionMatrix,
				sizeof( view->projectionMatrix ) ) != 0 ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
			VK_CLASSIC_FOG_BLEND_REJECT_VIEW );
	}
	prepared.viewport.x = static_cast<float>( view->viewportX1 );
	prepared.viewport.y = static_cast<float>(
		VK_Exec_ActiveLowerOrigin() ? view->viewportY1 : prepared.framebufferHeight - view->viewportY1 );
	prepared.viewport.width = static_cast<float>( viewportWidth );
	prepared.viewport.height = ( VK_Exec_ActiveLowerOrigin() ? 1.0f : -1.0f ) * viewportHeight;
	prepared.viewport.minDepth = 0.0f;
	prepared.viewport.maxDepth = 1.0f;

	if ( !VK_ClassicFogBlend_ValidateRanges( viewDef, *view ) ) {
		return false;
	}
	prepared.noopPrimitiveCount = view->noopPrimitiveCount;
	prepared.noopLightStageCount = view->noopLightStageCount;
	prepared.noopLightCount = view->noopLightCount;

	if ( !VK_Exec_SharedInteractionGeometryCheckpoint() ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_FOG_BLEND_REJECT_GEOMETRY );
	}

	for ( int primitiveIndex = 0; primitiveIndex < view->primitiveCount;
			++primitiveIndex ) {
		const classicFogBlendDomainPrimitive_t *primitive =
			R_ClassicFogBlendDomain_ViewPrimitive( *view, primitiveIndex );
		if ( primitive == NULL ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
				primitiveIndex );
		}
		if ( primitive->disposition != CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) {
			continue;
		}
		if ( prepared.drawPlanCount
				>= CLASSIC_FOG_BLEND_DOMAIN_MAX_PRIMITIVES ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_COUNTS );
		}

		const int localLightIndex = primitive->lightIndex - view->firstLight;
		const classicFogBlendDomainLight_t *light =
			R_ClassicFogBlendDomain_ViewLight( *view, localLightIndex );
		const int localStageIndex = light != NULL
			? primitive->lightStageIndex - light->firstLightStage : -1;
		const classicFogBlendDomainLightStage_t *stage = light != NULL
			? R_ClassicFogBlendDomain_LightStage(
				*light, localStageIndex ) : NULL;
		if ( light == NULL || stage == NULL
				|| stage->disposition != CLASSIC_FOG_BLEND_STAGE_DRAW
				|| light->disposition != CLASSIC_FOG_BLEND_LIGHT_DRAW
				|| !VK_ClassicFogBlend_ValidateGeometry( *primitive ) ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_GEOMETRY );
		}

		vkClassicFogBlendDrawPlan_t &plan =
			prepared.draws[ prepared.drawPlanCount ];
		memset( &plan, 0, sizeof( plan ) );
		plan.primitive = primitive;
		plan.light = light;
		plan.stage = stage;
		plan.vertexOffset = -1;
		plan.indexOffset = -1;
		plan.uniformOffset = -1;
		int pipelineBits = 0;
		if ( !VK_ClassicFogBlend_MapStageState( *stage, *primitive,
				pipelineBits, plan.depthCompare, plan.cullMode ) ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_STATE );
		}
		plan.pipeline = primitive->kind
			== CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER
				? VK_Exec_BlendLightPipeline( pipelineBits )
				: prepared.fogPipeline;
		if ( plan.pipeline == VK_NULL_HANDLE ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
				VK_CLASSIC_FOG_BLEND_REJECT_PIPELINE );
		}
		if ( !VK_ClassicFogBlend_BuildScissor( *view, *primitive,
				prepared.framebufferWidth, prepared.framebufferHeight,
				plan.scissor ) ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_SCISSOR );
		}
		if ( !VK_Exec_PrepareTriGeometry( prepared.cmd,
				prepared.frameSlot, primitive->legacyGeometry,
				plan.vertexOffset, plan.indexOffset ) ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_GEOMETRY );
		}

		if ( primitive->kind
				== CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ) {
			if ( stage->projectionTextureResourceId == 0
					|| stage->falloffTextureResourceId == 0
					|| stage->falloffTextureResourceId
						!= light->falloffTextureResourceId
					|| !VK_ClassicFogBlend_ResolveDescriptor(
						stage->projectionTextureResourceId,
						plan.textureSets[ 0 ] )
					|| !VK_ClassicFogBlend_ResolveDescriptor(
						stage->falloffTextureResourceId,
						plan.textureSets[ 1 ] ) ) {
				return VK_ClassicFogBlend_Fail( viewDef,
					CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_FOG_BLEND_REJECT_TEXTURE );
			}
		} else {
			if ( stage->fogTextureResourceId == 0
					|| stage->fogEnterTextureResourceId == 0
					|| stage->fogTextureResourceId
						!= light->fogTextureResourceId
					|| stage->fogEnterTextureResourceId
						!= light->fogEnterTextureResourceId
					|| !VK_ClassicFogBlend_ResolveDescriptor(
						stage->fogTextureResourceId,
						plan.textureSets[ 0 ] )
					|| !VK_ClassicFogBlend_ResolveDescriptor(
						stage->fogEnterTextureResourceId,
						plan.textureSets[ 1 ] ) ) {
				return VK_ClassicFogBlend_Fail( viewDef,
					CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
					VK_CLASSIC_FOG_BLEND_REJECT_TEXTURE );
			}
		}
		VK_ClassicFogBlend_BuildPayloads(
			*view, *primitive, *light, *stage, plan );
		if ( !VK_ClassicFogBlend_FloatsFinite(
				&plan.push.mvp[ 0 ], 32 )
				|| ( primitive->kind
					== CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER
					&& !VK_ClassicFogBlend_FloatsFinite(
						&plan.blendBlock.lightProjectS[ 0 ], 20 ) ) ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_STATE );
		}
		prepared.drawPlanCount++;
	}

	if ( prepared.drawPlanCount != view->drawablePrimitiveCount ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_COVERAGE_MISMATCH,
			VK_CLASSIC_FOG_BLEND_REJECT_COUNTS );
	}

	// Reserve the complete per-primitive blend stream only after every other
	// plan field is known.  Failure restores this cursor and all geometry.
	prepared.uniformCheckpoint = VK_Exec_InteractionUniformCheckpoint();
	if ( prepared.uniformCheckpoint < 0 ) {
		return VK_ClassicFogBlend_Fail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			VK_CLASSIC_FOG_BLEND_REJECT_UNIFORM );
	}
	for ( int drawIndex = 0; drawIndex < prepared.drawPlanCount; ++drawIndex ) {
		vkClassicFogBlendDrawPlan_t &plan = prepared.draws[ drawIndex ];
		if ( plan.primitive->kind
				!= CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ) {
			continue;
		}
		plan.uniformOffset = VK_Exec_InteractionUniformAlloc(
			&plan.blendBlock, sizeof( plan.blendBlock ) );
		if ( plan.uniformOffset < 0 ) {
			return VK_ClassicFogBlend_Fail( viewDef,
				CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED,
				VK_CLASSIC_FOG_BLEND_REJECT_UNIFORM );
		}
	}

	VK_Exec_SharedInteractionGeometryCommit();
	// The retained cursor is the uniform transaction's commit.
	prepared.uniformCheckpoint = -1;
	prepared.ready = true;
	return true;
}

void VK_ClassicFogBlend_DrawOwnedView( const viewDef_t *viewDef ) {
	vkClassicFogBlendPreparedView_t &prepared = vkClassicFogBlendPrepared;
	if ( !prepared.ready || prepared.committed || prepared.view == NULL
			|| prepared.viewDef == NULL || prepared.viewDef != viewDef
			|| prepared.cmd == VK_NULL_HANDLE ) {
		return;
	}
	prepared.committed = true;
	if ( prepared.drawPlanCount > 0 ) {
		vkCmdSetViewport( prepared.cmd, 0, 1, &prepared.viewport );
		vkCmdSetDepthTestEnable( prepared.cmd, VK_TRUE );
		vkCmdSetDepthWriteEnable( prepared.cmd, VK_FALSE );
		vkCmdSetDepthBiasEnable( prepared.cmd, VK_FALSE );
		vkCmdSetStencilTestEnable( prepared.cmd, VK_FALSE );
		if ( vkCtx.depthBoundsSupported ) {
			vkCmdSetDepthBoundsTestEnable( prepared.cmd, VK_FALSE );
		}
		vkCmdSetFrontFace( prepared.cmd,
			VK_Exec_CanonicalFrontFace() );
	}

	for ( int drawIndex = 0; drawIndex < prepared.drawPlanCount; ++drawIndex ) {
		const vkClassicFogBlendDrawPlan_t &plan = prepared.draws[ drawIndex ];
		VK_Exec_BindPreparedTriGeometry( prepared.cmd, prepared.frameSlot,
			plan.vertexOffset, plan.indexOffset );
		vkCmdSetScissorClamped( prepared.cmd, 0, 1, &plan.scissor );
		VK_Exec_InvalidateScissorCache();
		vkCmdSetDepthCompareOp( prepared.cmd, plan.depthCompare );
		vkCmdSetCullMode( prepared.cmd, plan.cullMode );
		vkCmdBindPipeline( prepared.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
			plan.pipeline );
		if ( plan.primitive->kind
				== CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ) {
			const VkDescriptorSet sets[ 3 ] = {
				plan.textureSets[ 0 ], plan.textureSets[ 1 ], prepared.uniformSet
			};
			const uint32_t dynamicOffset =
				static_cast<uint32_t>( plan.uniformOffset );
			vkCmdBindDescriptorSets( prepared.cmd,
				VK_PIPELINE_BIND_POINT_GRAPHICS, prepared.layout, 0, 3,
				sets, 1, &dynamicOffset );
		} else {
			vkCmdBindDescriptorSets( prepared.cmd,
				VK_PIPELINE_BIND_POINT_GRAPHICS, prepared.layout, 0, 2,
				plan.textureSets, 0, NULL );
		}
		vkCmdPushConstants( prepared.cmd, prepared.layout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( plan.push ), &plan.push );
		VK_Device_CountDrawIndexed( (int)( plan.primitive->indexCount ), (int)( plan.primitive->vertexCount ) );
		vkCmdDrawIndexed( prepared.cmd,
			static_cast<uint32_t>( plan.primitive->indexCount ),
			1, 0, 0, 0 );
		switch ( plan.primitive->kind ) {
		case CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER:
			prepared.submittedFogReceivers++;
			break;
		case CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP:
			prepared.submittedFogFrustums++;
			break;
		case CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER:
			prepared.submittedBlendReceivers++;
			break;
		default:
			break;
		}
	}

	if ( prepared.drawPlanCount > 0 ) {
		vkCmdSetDepthBiasEnable( prepared.cmd, VK_FALSE );
		vkCmdSetStencilTestEnable( prepared.cmd, VK_FALSE );
		vkCmdSetCullMode( prepared.cmd, VK_CULL_MODE_FRONT_BIT );
	}
	const bool coverageAccepted = R_ClassicFogBlendDomain_RecordOwned(
		viewDef, CLASSIC_FOG_BLEND_BACKEND_VULKAN,
		prepared.submittedFogReceivers,
		prepared.submittedFogFrustums,
		prepared.submittedBlendReceivers,
		prepared.noopPrimitiveCount,
		prepared.noopLightStageCount,
		prepared.noopLightCount );
	if ( !coverageAccepted ) {
		common->Warning(
			"Vulkan: shared fog/blend backend coverage mismatch after commit" );
	}

	static bool loggedFirstOwnedView = false;
	if ( !loggedFirstOwnedView && coverageAccepted
			&& prepared.drawPlanCount > 0 ) {
		loggedFirstOwnedView = true;
		common->Printf(
			"Vulkan: shared fog/blend owned %d fog receivers, %d caps, %d blend receivers, %d primitive noops, %d stage noops, and %d light noops (hash=%016llx)\n",
			prepared.submittedFogReceivers,
			prepared.submittedFogFrustums,
			prepared.submittedBlendReceivers,
			prepared.noopPrimitiveCount,
			prepared.noopLightStageCount,
			prepared.noopLightCount,
			static_cast<unsigned long long>( prepared.view->hash ) );
	}
}

/*
===============================================================================

	Phase G2: fog and blend lights.

===============================================================================
*/

// the fog texgen plane scratch (indexed by fogPlaneIndex_t) is extern in
// tr_local.h and owned by draw_common.cpp, which the vk module build
// excludes — the module's definition lives here
idPlane fogTexGenPlanes[4];

/*
====================
VK_FogDistanceScale

Port of RB_FogDistanceScale (draw_common.cpp:240): fog alphas up to 1.0
select the default 500-unit ramp; larger alphas ARE the fog distance.
====================
*/
static float VK_FogDistanceScale( float alpha ) {
	if ( alpha <= 1.0f ) {
		return -0.5f / DEFAULT_FOG_DISTANCE;
	}
	return -0.5f / alpha;
}

/*
====================
VK_T_BasicFog

Port of RB_T_BasicFog (draw_common.cpp:7593): on space change the four
texgen rows localize (tex0 S gains the +0.5 center bias, tex0 T is forced
to the constant 0.5 row in-shader, tex1 T gains +FOG_ENTER, tex1 S — the
zero-normal viewer-distance plane — transforms to itself) and ride the
128B push block alongside the MVP and fog color; the push persists across
the space's surfaces exactly like GL's latched texgen planes.

Documented Phase G2 gaps (mirroring the interaction walk):
- MD5R packed prim-batch surfaces (RB_ARB2_MD5R_DrawBasicFog) skip with a
  counter; the packed vertex-program path is Phase I.
- the shadowCache vertex fallback for cache-less light tris
  (draw_common.cpp:7491-7494 is shared with RB_T_BlendLight) has no vk
  analog; fog/blend chains carry ambient-cached tris in practice.
====================
*/
static void VK_T_BasicFog( const drawSurf_t *surf ) {
	const srfTriangles_t *tri = surf->geo;
	vkSurfaceWinding_t winding( interPass.cmd, surf );

	if ( tri == NULL || R_TriHasPrimBatchMesh( tri ) || tri->ambientCache == NULL ) {
		interPass.fogSkipCount++;
		return;
	}
	if ( tri->numIndexes <= 0 || tri->indexes == NULL ) {
		return;
	}

	if ( !VK_Exec_BindTriGeometry( interPass.cmd, interPass.slot, tri ) ) {
		return;
	}
	VK_Exec_SetSurfScissor( interPass.cmd, interPass.viewDef, surf, interPass.fbHeight );

	// space change: MVP (depth hacks included) + weapon depth-range + the
	// localized fog planes into the push block
	if ( surf->space != interPass.currentSpace ) {
		interPass.currentSpace = surf->space;
		VK_BuildSurfMVP( interPass.viewDef, surf, interPass.mvp );
		const bool wantWeaponRange = surf->space->weaponDepthHack;
		if ( wantWeaponRange != interPass.weaponDepthRange ) {
			interPass.weaponDepthRange = wantWeaponRange;
			interPass.viewport.maxDepth = wantWeaponRange ? 0.5f : 1.0f;
			vkCmdSetViewport( interPass.cmd, 0, 1, &interPass.viewport );
		}

		vkInteractionPush_t push;
		memset( &push, 0, sizeof( push ) );
		memcpy( push.mvp, interPass.mvp, sizeof( push.mvp ) );

		idPlane local;
		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_DISTANCE_PLANE_S], local );
		local[3] += 0.5f;
		memcpy( push.a, local.ToFloatPtr(), sizeof( push.a ) );

		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_ENTER_PLANE_T], local );
		local[3] += FOG_ENTER;
		memcpy( push.b, local.ToFloatPtr(), sizeof( push.b ) );

		// constant per viewer: the zero-normal plane localizes to itself
		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_ENTER_PLANE_S], local );
		memcpy( push.c, local.ToFloatPtr(), sizeof( push.c ) );

		memcpy( push.d, interPass.fogColor, sizeof( push.d ) );

		vkCmdPushConstants( interPass.cmd, interPass.layoutFogBlend,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
	}

	VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
	vkCmdDrawIndexed( interPass.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
	interPass.fogDrawCount++;
}

/*
====================
VK_FogPass

Port of RB_FogPass (draw_common.cpp:7633): stage-0 fog color and density,
the view-space eye-depth S plane + scaled fogPlane texgen rows, then the
light's interaction chains at depth EQUAL followed by the frustumTris cap
at LEQUAL with back-sided cull under the full view scissor. The GL
fixed-function hardening (programs off, color arrays off) is inherent
here — the fog pipeline reads position only.
====================
*/
static void VK_FogPass( const drawSurf_t *drawSurfs, const drawSurf_t *drawSurfs2 ) {
	const viewLight_t *vLight = backEnd.vLight;
	drawSurf_t ds;

	// create a surface for the light frustum triangles, which are oriented
	// drawn side out; if we ran out of vertex cache memory, skip it
	const srfTriangles_t *frustumTris = vLight->frustumTris;
	if ( frustumTris == NULL || frustumTris->ambientCache == NULL ) {
		return;
	}
	memset( &ds, 0, sizeof( ds ) );
	ds.space = &backEnd.viewDef->worldSpace;
	ds.geo = frustumTris;
	ds.scissorRect = backEnd.viewDef->scissor;

	// find the current color and density of the fog; assume fog shaders
	// have only a single stage
	const idMaterial *lightShader = vLight->lightShader;
	const float *regs = vLight->shaderRegisters;
	// a fog material with no stage has no colour or density to draw with
	// (GetStage( 0 ) would be an offset from a NULL array)
	if ( lightShader->GetNumStages() < 1 ) {
		return;
	}
	const shaderStage_t *stage = lightShader->GetStage( 0 );

	// glColor3fv: RGB from the stage registers, alpha pins to 1
	interPass.fogColor[0] = regs[ stage->color.registers[0] ];
	interPass.fogColor[1] = regs[ stage->color.registers[1] ];
	interPass.fogColor[2] = regs[ stage->color.registers[2] ];
	interPass.fogColor[3] = 1.0f;

	// calculate the falloff planes
	const float a = VK_FogDistanceScale( regs[ stage->color.registers[3] ] );

	// tex0 S: eye depth off the view-space Z row (T is the constant 0.5
	// row in-shader; the GL FOG_DISTANCE_PLANE_T is computed but always
	// overridden per surface, so it is not carried)
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][0] = a * backEnd.viewDef->worldSpace.modelViewMatrix[2];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][1] = a * backEnd.viewDef->worldSpace.modelViewMatrix[6];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][2] = a * backEnd.viewDef->worldSpace.modelViewMatrix[10];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][3] = a * backEnd.viewDef->worldSpace.modelViewMatrix[14];

	// tex1 T: the fade plane, scaled so one texel ~ 1000 units
	fogTexGenPlanes[FOG_ENTER_PLANE_T][0] = 0.001f * vLight->fogPlane[0];
	fogTexGenPlanes[FOG_ENTER_PLANE_T][1] = 0.001f * vLight->fogPlane[1];
	fogTexGenPlanes[FOG_ENTER_PLANE_T][2] = 0.001f * vLight->fogPlane[2];
	fogTexGenPlanes[FOG_ENTER_PLANE_T][3] = 0.001f * vLight->fogPlane[3];

	// tex1 S is based on the view origin
	const float s = backEnd.viewDef->renderView.vieworg * fogTexGenPlanes[FOG_ENTER_PLANE_T].Normal()
		+ fogTexGenPlanes[FOG_ENTER_PLANE_T][3];

	fogTexGenPlanes[FOG_ENTER_PLANE_S][0] = 0;
	fogTexGenPlanes[FOG_ENTER_PLANE_S][1] = 0;
	fogTexGenPlanes[FOG_ENTER_PLANE_S][2] = 0;
	fogTexGenPlanes[FOG_ENTER_PLANE_S][3] = FOG_ENTER + s;

	// texture 0 = _fog, texture 1 = _fogEnter
	VkDescriptorSet sets[ 2 ];
	sets[ 0 ] = VK_Exec_ImageDescriptor( globalImages->fogImage->GetDeviceHandle(), true );
	sets[ 1 ] = VK_Exec_ImageDescriptor( globalImages->fogEnterImage->GetDeviceHandle(), true );
	if ( sets[ 0 ] == VK_NULL_HANDLE || sets[ 1 ] == VK_NULL_HANDLE ) {
		return;
	}

	VkCommandBuffer cmd = interPass.cmd;
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.pipelineFog );
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.layoutFogBlend,
			0, 2, sets, 0, NULL );

	// GLS_DEPTHMASK | SRC_ALPHA/ONE_MINUS blend | GLS_DEPTHFUNC_EQUAL;
	// the chains draw under the CT_FRONT_SIDED baseline
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_EQUAL );
	vkCmdSetCullMode( cmd, interPass.viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );

	// draw it: global then local chains (each chain walk resets the space
	// tracking exactly like RB_RenderDrawSurfChainWithFunction)
	interPass.currentSpace = NULL;
	for ( const drawSurf_t *surf = drawSurfs ; surf ; surf = surf->nextOnLight ) {
		VK_T_BasicFog( surf );
	}
	interPass.currentSpace = NULL;
	for ( const drawSurf_t *surf = drawSurfs2 ; surf ; surf = surf->nextOnLight ) {
		VK_T_BasicFog( surf );
	}

	// the light frustum bounding planes aren't in the depth buffer, so use
	// depthfunc_less (GLS_DEPTHFUNC_LESS -> glDepthFunc(GL_LEQUAL)) instead
	// of depthfunc_equal, and CT_BACK_SIDED cull with the mirror swap
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
	vkCmdSetCullMode( cmd, interPass.viewDef->isMirror ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_BACK_BIT );
	interPass.currentSpace = NULL;
	VK_T_BasicFog( &ds );
	vkCmdSetCullMode( cmd, interPass.viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );
}

/*
====================
VK_T_BlendLight

Port of RB_T_BlendLight (draw_common.cpp:7462): on space change the four
lightProject planes localize (with the stage texture matrix folded into
S/T via RB_BakeTextureMatrixIntoTexgen — the vk equivalent of GL's texture
matrix) and stream with the stage color as a set-2 ring slice; the MVP
rides the push block. Shares VK_T_BasicFog's prim-batch/cache-less gaps.
====================
*/
static void VK_T_BlendLight( const drawSurf_t *surf ) {
	const srfTriangles_t *tri = surf->geo;
	vkSurfaceWinding_t winding( interPass.cmd, surf );

	if ( tri == NULL || R_TriHasPrimBatchMesh( tri ) || tri->ambientCache == NULL ) {
		interPass.fogSkipCount++;
		return;
	}
	if ( tri->numIndexes <= 0 || tri->indexes == NULL ) {
		return;
	}

	if ( !VK_Exec_BindTriGeometry( interPass.cmd, interPass.slot, tri ) ) {
		return;
	}
	VK_Exec_SetSurfScissor( interPass.cmd, interPass.viewDef, surf, interPass.fbHeight );

	if ( surf->space != interPass.currentSpace ) {
		interPass.currentSpace = surf->space;
		VK_BuildSurfMVP( interPass.viewDef, surf, interPass.mvp );
		const bool wantWeaponRange = surf->space->weaponDepthHack;
		if ( wantWeaponRange != interPass.weaponDepthRange ) {
			interPass.weaponDepthRange = wantWeaponRange;
			interPass.viewport.maxDepth = wantWeaponRange ? 0.5f : 1.0f;
			vkCmdSetViewport( interPass.cmd, 0, 1, &interPass.viewport );
		}

		idPlane lightProject[4];
		for ( int i = 0 ; i < 4 ; i++ ) {
			R_GlobalPlaneToLocal( surf->space->modelMatrix, backEnd.vLight->lightProject[i], lightProject[i] );
		}
		if ( interPass.blendTextureMatrix != NULL ) {
			RB_BakeTextureMatrixIntoTexgen( lightProject, interPass.blendTextureMatrix );
		}

		vkBlendLightBlock_t block;
		memset( &block, 0, sizeof( block ) );
		memcpy( block.lightProjectS, lightProject[0].ToFloatPtr(), sizeof( block.lightProjectS ) );
		memcpy( block.lightProjectT, lightProject[1].ToFloatPtr(), sizeof( block.lightProjectT ) );
		memcpy( block.lightProjectQ, lightProject[2].ToFloatPtr(), sizeof( block.lightProjectQ ) );
		memcpy( block.lightFalloffS, lightProject[3].ToFloatPtr(), sizeof( block.lightFalloffS ) );
		memcpy( block.color, interPass.blendColor, sizeof( block.color ) );
		interPass.blendSliceOffset = VK_Exec_InteractionUniformAlloc( &block, sizeof( block ) );

		vkInteractionPush_t push;
		memset( &push, 0, sizeof( push ) );
		memcpy( push.mvp, interPass.mvp, sizeof( push.mvp ) );
		vkCmdPushConstants( interPass.cmd, interPass.layoutFogBlend,
				VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );

		// rebind set 2 at the space's slice (a ring overflow skips the
		// space's draws)
		if ( interPass.blendSliceOffset >= 0 ) {
			VkDescriptorSet uniformSet = VK_Exec_InteractionUniformSet();
			uint32_t dynamicOffset = (uint32_t)interPass.blendSliceOffset;
			if ( uniformSet != VK_NULL_HANDLE ) {
				vkCmdBindDescriptorSets( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
						interPass.layoutFogBlend, 2, 1, &uniformSet, 1, &dynamicOffset );
			} else {
				interPass.blendSliceOffset = -1;
			}
		}
	}
	if ( interPass.blendSliceOffset < 0 ) {
		return;
	}

	VK_Device_CountDrawIndexed( (int)( tri->numIndexes ), (int)( tri->numVerts ) );
	vkCmdDrawIndexed( interPass.cmd, VK_Device_DrawIndexCount( tri->numIndexes ), 1, 0, 0, 0 );
	interPass.blendDrawCount++;
}

/*
====================
VK_BlendLight

Port of RB_BlendLight (draw_common.cpp:7508): every light-shader stage
(condition-register gated) projects its texture through lightProject[0..2]
with the falloff through lightProject[3], modulated by the stage's RGBA
color and blended by the stage's blend keyword at depth EQUAL with writes
off. GL's empty-chain early-out checks the FIRST list only — preserved.
Stage alpha-test bits have no analog here (unused by light materials).
====================
*/
static void VK_BlendLight( const drawSurf_t *drawSurfs, const drawSurf_t *drawSurfs2 ) {
	const viewLight_t *vLight = backEnd.vLight;
	float textureMatrix[16];

	if ( !drawSurfs ) {
		return;
	}
	if ( r_skipBlendLights.GetBool() ) {
		return;
	}
	if ( vLight->falloffImage == NULL ) {
		return;
	}

	// texture 1 gets the falloff texture (T pins to 0.5 in-shader)
	VkDescriptorSet falloffSet = VK_Exec_ImageDescriptor( vLight->falloffImage->GetDeviceHandle(), true );
	if ( falloffSet == VK_NULL_HANDLE ) {
		return;
	}

	const idMaterial *lightShader = vLight->lightShader;
	const float *regs = vLight->shaderRegisters;

	const int lightStageCount = lightShader->GetNumStages();
	for ( int i = 0 ; i < lightStageCount ; i++ ) {
		const shaderStage_t *stage = lightShader->GetStage(i);

		if ( !regs[ stage->conditionRegister ] ) {
			continue;
		}
		if ( stage->texture.image == NULL ) {
			continue;
		}

		// GL_State( GLS_DEPTHMASK | stage->drawStateBits | GLS_DEPTHFUNC_EQUAL ):
		// the stage blend keyword selects the pipeline; depth writes off +
		// EQUAL ride the dynamic state (re-asserted per stage — a fog cap
		// may have left LEQUAL latched)
		VkPipeline pipeline = VK_Exec_BlendLightPipeline( stage->drawStateBits );
		VkDescriptorSet sets[ 2 ];
		sets[ 0 ] = VK_Exec_ImageDescriptor( stage->texture.image->GetDeviceHandle(), true );
		sets[ 1 ] = falloffSet;
		if ( pipeline == VK_NULL_HANDLE || sets[ 0 ] == VK_NULL_HANDLE ) {
			continue;
		}

		vkCmdBindPipeline( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		vkCmdBindDescriptorSets( interPass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, interPass.layoutFogBlend,
				0, 2, sets, 0, NULL );
		vkCmdSetDepthCompareOp( interPass.cmd, VK_COMPARE_OP_EQUAL );
		// blend lights draw under the CT_FRONT_SIDED baseline
		vkCmdSetCullMode( interPass.cmd, interPass.viewDef->isMirror ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT );

		if ( stage->texture.hasMatrix ) {
			RB_GetShaderTextureMatrix( regs, &stage->texture, textureMatrix );
			interPass.blendTextureMatrix = textureMatrix;
		} else {
			interPass.blendTextureMatrix = NULL;
		}

		// get the modulate values from the light, including alpha, unlike
		// normal lights
		interPass.blendColor[0] = regs[ stage->color.registers[0] ];
		interPass.blendColor[1] = regs[ stage->color.registers[1] ];
		interPass.blendColor[2] = regs[ stage->color.registers[2] ];
		interPass.blendColor[3] = regs[ stage->color.registers[3] ];

		interPass.currentSpace = NULL;
		interPass.blendSliceOffset = -1;
		for ( const drawSurf_t *surf = drawSurfs ; surf ; surf = surf->nextOnLight ) {
			VK_T_BlendLight( surf );
		}
		interPass.currentSpace = NULL;
		interPass.blendSliceOffset = -1;
		for ( const drawSurf_t *surf = drawSurfs2 ; surf ; surf = surf->nextOnLight ) {
			VK_T_BlendLight( surf );
		}
	}
}

// Named rollback seams used by the shared transaction: preflight decides the
// whole view before either helper can issue established fog/blend work.
static void VK_Fog_DrawFogLight( const drawSurf_t *globalSurfs,
		const drawSurf_t *localSurfs ) {
	VK_FogPass( globalSurfs, localSurfs );
}

static void VK_Fog_DrawBlendLight( const drawSurf_t *globalSurfs,
		const drawSurf_t *localSurfs ) {
	VK_BlendLight( globalSurfs, localSurfs );
}

/*
====================
VK_Fog_DrawAllLights

Port of RB_STD_FogAllLights (draw_common.cpp:7762): fog and blend lights
draw between the two ambient walks (RB_STD_DrawView:9806), over the
lights' interaction chains only — translucentInteractions are never
fogged. Stencil stays disabled for the whole pass (GL :7773; the stencil
buffer still carries the volumes' 128 baseline and must not gate fog);
the D3XP-disabled anti-double-fog stencil guard (GL :7782-7805 in #if 0)
is not ported.

Called from VK_GuiExecutor_Draw3DView between the ambient walks; exits
with depth bias off and the depth-range baseline (maxDepth 1.0) restored.
====================
*/
void VK_Fog_DrawAllLights( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->viewLights == NULL ) {
		return;
	}
	if ( r_skipFogLights.GetBool() || r_showOverDraw.GetInteger() != 0
		 || viewDef->isXraySubview /* dont fog in xray mode*/
		 ) {
		return;
	}

	// keep the common no-fog view zero-cost: no state is touched unless a
	// fog or blend light exists
	viewLight_t *vLight;
	for ( vLight = viewDef->viewLights ; vLight ; vLight = vLight->next ) {
		if ( vLight->lightShader->IsFogLight() || vLight->lightShader->IsBlendLight() ) {
			break;
		}
	}
	if ( vLight == NULL ) {
		return;
	}

	VkCommandBuffer cmd = VK_Exec_ActiveCmd();
	if ( cmd == VK_NULL_HANDLE ) {
		return;
	}

	memset( &interPass, 0, sizeof( interPass ) );
	interPass.viewDef = viewDef;
	interPass.cmd = cmd;
	interPass.slot = VK_Exec_ActiveFrameSlot();
	interPass.fbWidth = VK_Exec_ActiveFramebufferWidth();
	interPass.fbHeight = VK_Exec_ActiveFramebufferHeight();
	interPass.layoutFogBlend = VK_Exec_FogBlendPipelineLayout();
	interPass.pipelineFog = VK_Exec_FogPipeline();
	interPass.blendSliceOffset = -1;
	if ( interPass.layoutFogBlend == VK_NULL_HANDLE ) {
		return;
	}

	// GL bottom-left viewport -> Vulkan negative-height viewport, issued
	// unconditionally: the pre-fog ambient walk may have left a weapon
	// depth-range (maxDepth 0.5) latched (the interaction-pass convention)
	const int vpX = viewDef->viewport.x1;
	const int vpYGL = viewDef->viewport.y1;
	const int vpW = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int vpH = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	interPass.viewport.x = (float)vpX;
	interPass.viewport.y = (float)( VK_Exec_ActiveLowerOrigin() ? vpYGL : interPass.fbHeight - vpYGL );
	interPass.viewport.width = (float)vpW;
	interPass.viewport.height = VK_Exec_ActiveLowerOrigin() ? (float)vpH : -(float)vpH;
	interPass.viewport.minDepth = 0.0f;
	interPass.viewport.maxDepth = 1.0f;
	vkCmdSetViewport( cmd, 0, 1, &interPass.viewport );

	// batch state: depth test on with writes off (GLS_DEPTHMASK); stencil
	// disabled for the whole pass; bias off
	vkCmdSetDepthTestEnable( cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
	}
	vkCmdSetFrontFace( cmd, VK_Exec_CanonicalFrontFace() );

	for ( vLight = viewDef->viewLights ; vLight ; vLight = vLight->next ) {
		backEnd.vLight = vLight;

		if ( !vLight->lightShader->IsFogLight() && !vLight->lightShader->IsBlendLight() ) {
			continue;
		}

		if ( vLight->lightShader->IsFogLight() ) {
			if ( interPass.pipelineFog == VK_NULL_HANDLE ) {
				continue;
			}
			interPass.fogLightCount++;
			VK_Fog_DrawFogLight(
				vLight->globalInteractions, vLight->localInteractions );
		} else if ( vLight->lightShader->IsBlendLight() ) {
			interPass.blendLightCount++;
			VK_Fog_DrawBlendLight(
				vLight->globalInteractions, vLight->localInteractions );
		}
	}

	// restore the depth-range baseline for the post-fog ambient walk
	if ( interPass.weaponDepthRange ) {
		interPass.viewport.maxDepth = 1.0f;
		vkCmdSetViewport( cmd, 0, 1, &interPass.viewport );
	}

	// one-shot bring-up evidence that the fog/blend pass emitted real work
	static bool loggedFirstFogPass = false;
	if ( !loggedFirstFogPass && ( interPass.fogDrawCount > 0 || interPass.blendDrawCount > 0 ) ) {
		loggedFirstFogPass = true;
		common->Printf( "Vulkan: first fog/blend pass: %d fog, %d blend lights\n",
				interPass.fogLightCount, interPass.blendLightCount );
		if ( interPass.fogSkipCount > 0 ) {
			common->Printf( "Vulkan: fog/blend pass skipped %d prim-batch/cache-less surfaces\n",
					interPass.fogSkipCount );
		}
	}
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
