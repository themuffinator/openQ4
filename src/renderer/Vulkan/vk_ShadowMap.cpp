// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan shadow maps (Phase F2a projected + F2b point,
	docs/dev/archive/2026-10-18/plans/2026-07-19-vulkan-phase-f.md).

	Port of the GL shadow-map backend (draw_arb2.cpp is excluded from the
	vk module build):

	- PROJECTED/PARALLEL lights render into one per-view depth atlas.
	  Per-view row-scan allocation gives ordinary lights one tile and CSM
	  lights one contiguous 2x2 block. The atlas's real layout is tracked
	  across views/frames so later attachment writes and transfer copies wait
	  for earlier receiver reads. Exact opaque/static single-cascade cache
	  updates copy the live tile into a persistent transfer image; exact hits
	  copy it back into the current atlas tile. Fresh ownership maps alone
	  consume r_shadowMapMaxUpdatesPerView.
	- POINT lights use a lazy scratch pool sized for both receiver ownerships
	  of every admitted light, plus separately identity-resident exact
	  static-cache cubes. Fresh maps render six depth-only face scopes; exact
	  hits sample the resident cube directly.
	  Stored depth is normalized radial distance. Receivers expose both
	  samplerCubeShadow LINEAR/LEQUAL compare and raw-depth sampling. Native
	  depth replaces the obsolete packed-color fallback.
	- Projected tiles use negative-height viewports for GL winding parity.
	  Point faces use positive-height viewports/CLOCKWISE front and a small
	  positive near plane. Depth clipping keeps light-plane-crossing triangles
	  away from the radial-depth interpolation singularity at the face origin.
	  The shared conservative bounds test skips faces a caster cannot touch.
	- RETAIL OWNERSHIP: each light prepares a LOCAL receiver map containing
	  global static + dynamic casters and a GLOBAL receiver map containing
	  global + local static + dynamic casters. noSelfShadow
	  (localInteractions) surfaces therefore cannot catch shadows from the
	  local caster chain; globalInteractions and translucent receivers use
	  the GLOBAL map. When no local casters exist, both receiver states alias
	  the same rendered tile/cube because their contents are identical.
	- Receiver filtering ports the stock ARB2 semantics: fixed/stable-rotated
	  1/5/9/13-tap Poisson kernels for projected and point lights, projected
	  receiver-plane derivative bias and PCSS-lite raw blocker search, plus
	  the source-aware distant-light radius policy.
	- Phase F3 (docs/dev/archive/2026-10-18/plans/2026-07-20-vulkan-phase-g.md): the module
	  tracks per-light-class resource generations, but keeps front-end
	  stencil volumes until per-view atlas/cube/material admission is
	  capacity-safe. A mapped resource miss therefore uses retained stencil
	  in the same frame when every required ownership caster has volume
	  coverage. A partial map can instead be sampled together with
	  ownership-specific stencil supplements for casters that the map cannot
	  represent; only a caster missing from both representations fails
	  closed. Hard map/render failures set the shared
	  shadowMapStencilFallbackSticky bit so later front-end frames retain
	  volumes too; budget/subview cache misses are transient and non-sticky.

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"
#include <atomic>
#include <chrono>
#include "../RenderWorld_local.h"
#include "../ShadowMapProjected.h"
#include "../ShadowMapCacheWorlds.h"
#include "../ClassicInteractionDomain.h"
#include "../BlueNoiseCore.h"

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
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "vk_Image.h"
#include "VulkanShadowTiming.h"
#include "VulkanGpuFrameTiming.h"
#include "vk_ShadowMap.h"

static idCVar r_vkShadowFullAtlasClear( "r_vkShadowFullAtlasClear", "0", CVAR_RENDERER | CVAR_BOOL,
	"clear unused projected shadow atlas space as a validation reference" );
static idCVar r_vkShadowOwnershipCopy( "r_vkShadowOwnershipCopy", "1", CVAR_RENDERER | CVAR_BOOL,
	"seed fresh GLOBAL projected shadow maps with the matching LOCAL depth" );
static idCVar r_vkShadowSampleResident( "r_vkShadowSampleResident", "1", CVAR_RENDERER | CVAR_BOOL,
	"read a cached projected shadow map where it lives when no moving caster is drawn over it, instead of copying it into the view's atlas" );
static idCVar r_vkShadowComposeDirtyRect( "r_vkShadowComposeDirtyRect", "1", CVAR_RENDERER | CVAR_BOOL,
	"compose moving casters on cached projected shadow maps in a persistent tile by restoring only the prior dynamic bounding rectangles instead of copying the whole map every frame" );

static idCVar r_vkShadowOwnershipUnion( "r_vkShadowOwnershipUnion", "1", CVAR_RENDERER | CVAR_BOOL,
	"combine fresh PCSS ownership depths in the receiver instead of copying them" );

static idCVar r_vkShadowStencilAttachmentReference( "r_vkShadowStencilAttachmentReference", "0", CVAR_RENDERER | CVAR_BOOL,
	"attach and store unused shadow stencil as a validation reference" );

bool VK_ShadowMap_UseStencilAttachment() {
	// Casters disable stencil tests/writes and all shadow consumers sample only
	// depth. Keep the packed depth format and combined-aspect layout barriers,
	// but avoid clearing/loading/storing its unused stencil attachment.
	return vkCtx.shadowDepthHasStencil && r_vkShadowStencilAttachmentReference.GetBool();
}

// vk_GuiExecutor.cpp narrow accessors (vkExec stays file-static there)
bool VK_GuiExecutor_FrameIsOpen( void );
VkCommandBuffer VK_Exec_ActiveCmd( void );
int VK_Exec_ActiveFrameSlot( void );
bool VK_Exec_BindTriGeometry( VkCommandBuffer cmd, int slot, const srfTriangles_t *tri );
bool VK_Exec_PrepareTriGeometry( VkCommandBuffer cmd, int slot,
		const srfTriangles_t *tri, int &vertexOffset, int &indexOffset );
void VK_Exec_BindPreparedTriGeometry( VkCommandBuffer cmd, int slot,
		int vertexOffset, int indexOffset );
VkDescriptorSet VK_Exec_ImageDescriptor( unsigned int texnum, bool require2D );
VkPipeline VK_Exec_CasterPipeline( void );
VkPipeline VK_Exec_PointCasterPipeline( void );
VkPipeline VK_Exec_PointCasterLayeredPipeline( void );
VkPipelineLayout VK_Exec_BasePipelineLayout( void );
bool VK_Exec_BeginMainRendering( bool clearColorDepth );
void VK_Exec_EndMainRendering( void );
bool VK_Exec_UpdateShadowAtlasDescriptors( VkImageView view, VkSampler compareSampler, VkSampler rawSampler );
bool VK_Exec_CreateShadowCubeSets( VkImageView cubeView, VkSampler compareSampler, VkSampler rawSampler, VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ] );
bool VK_Exec_WriteShadowImageSet( VkImageView view, VkSampler compareSampler, VkSampler rawSampler, VkImageLayout imageLayout, VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ], int slot );
VkDescriptorSet VK_Exec_ShadowDescriptorSet( void );
VkPipeline VK_Exec_ShadowOverlayPanelPipeline( bool pointLight );
VkPipeline VK_Exec_ShadowOverlayTextPipeline( void );
VkPipelineLayout VK_Exec_ShadowOverlayPipelineLayout( void );
int VK_Exec_ActiveFramebufferWidth( void );
int VK_Exec_ActiveFramebufferHeight( void );
bool VK_Exec_MainRenderingScopeOpen( void );
void VK_Exec_SetViewScissor( VkCommandBuffer cmd, const viewDef_t *viewDef, int fbHeight );
void VK_Exec_FreeShadowCubeSets( VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ] );
void VK_FixupClipSpaceZ( float dst[ 16 ], const float src[ 16 ] );

// The point casters build clip z from the face projection's depth row
// (z_clip = zA * z_eye + zB * w_eye, w_clip = -z_eye) in the same convention
// VK_FixupClipSpaceZ applies to every other projection.
static float VK_ShadowMap_PointDepthRowZ( float projA ) {
	return vkCtx.depthClipNegativeOneToOne ? projA : 0.5f * ( projA - 1.0f );
}
static float VK_ShadowMap_PointDepthRowW( float projB ) {
	return vkCtx.depthClipNegativeOneToOne ? projB : 0.5f * projB;
}

/*
====================
Module state
====================
*/
static const int VK_SHADOW_LIGHT_HISTORY_SLOTS = 256;
// Halvings from the largest atlas root (16384) down to the smallest tile (128).
static const int VK_SHADOW_ATLAS_LEVELS = 8;

// mirror of the shared 128B caster push block; the alpha matrix rows' unused
// z components carry the two caster depth-offset scalars
typedef struct vkCasterPush_s {
	float			mvp[ 16 ];
	float			depthRow[ 4 ];
	float			alphaS[ 4 ];	// z = slope-scale depth factor
	float			alphaT[ 4 ];	// z = constant depth offset
	float			params[ 4 ];	// x: alpha mode (0 off, 1 greater, -1 less, 2 equal), y: ref, z: scale
} vkCasterPush_t;

// one point-light depth cube: 6 attachment layers + a cube compare view
// (Phase F2b); pool entries are created on demand and reused across views
typedef struct vkPointShadowCube_s {
	VkImage				image;
	VmaAllocation		allocation;
	VkImageView			cubeSampleView;					// cube view, depth aspect (compare + raw sampling)
	VkImageView			faceViews[ 6 ];					// per-face 2D layer views (depth attachment)
	VkImageView			layeredView;					// all six faces as one layered depth attachment
														// (r_shadowMapPointLayered); NULL = face by face
	VkDescriptorSet		sets[ VK_FRAMES_IN_FLIGHT ];	// set-7 sets (cube + shadow-block ring)
	VkImageLayout		layout;							// tracked for identity-resident cache reuse
	int					faceSize;						// actual created face dimension (128..2048)
	unsigned int		lastUsedSerial;					// vkShadow.frameSerial of last frame referencing cube/sets
} vkPointShadowCube_t;

typedef struct vkProjectedShadowCacheEntry_s {
	bool				valid;
	bool				reserved;
	int					generation;
	const idRenderWorldLocal *renderWorld;
	int					lightIndex;
	vkShadowReceiverPass_t passKind;
	int					signature;
	int					tileSize;
	int					blockSize;	// tileSize * atlasDiv: a CSM light's resident
									// content is the whole contiguous cascade block
	int					imageTileSize;	// the tile edge the image was made for:
									// what the record costs the cache, in use or idle
	int					lastUsedFrame;
	int					lastUpdatedFrame;	// content write, not view touch
	shadowMapProjectedLightState_t projectedState;
	VkImage				image;
	VmaAllocation		allocation;
	VkImageLayout		layout;
	// Reading the tile where it lives (r_vkShadowSampleResident). The view
	// follows the image; the sets are the record's own and outlive it, each
	// frame slot's rewritten at its first use after the image changed.
	VkImageView			sampleView;						// 2D view, depth aspect
	VkDescriptorSet		sets[ VK_FRAMES_IN_FLIGHT ];	// set-7 sets (tile + shadow-block ring)
	unsigned int		imageSerial;					// names this image among all the cache made
	unsigned int		setImageSerial[ VK_FRAMES_IN_FLIGHT ];	// the image each slot's set names
	unsigned int		setBoundFrame[ VK_FRAMES_IN_FLIGHT ];	// vkShadow.frameSerial of its last use
} vkProjectedShadowCacheEntry_t;

// Persistent compose target for a cached projected pass with dynamic casters
// (r_vkShadowComposeDirtyRect). Holds the static tile seeded once from its
// projectedCache source, plus the conservative pixel rects modified by the
// previous view's dynamic casters so subsequent views restore only those rects.
typedef struct vkProjectedComposeTile_s {
	bool				inUseThisView;
	bool				seeded;
	int					cacheEntry;
	unsigned int		sourceImageSerial;
	int					sourceSignature;
	vkShadowReceiverPass_t receiverPass;
	int					blockSize;
	VkImage				image;
	VmaAllocation		allocation;
	VkImageView			attachmentView;
	VkImageView			sampleView;
	VkImageLayout		layout;
	VkDescriptorSet		sets[ VK_FRAMES_IN_FLIGHT ];
	unsigned int		imageSerial;
	unsigned int		setImageSerial[ VK_FRAMES_IN_FLIGHT ];
	unsigned int		setBoundFrame[ VK_FRAMES_IN_FLIGHT ];
	unsigned int		lastUsedSerial;
	VkRect2D			dirtyRects[ SHADOWMAP_PROJECTED_MAX_CASCADES ];
	int					dirtyRectCount;
} vkProjectedComposeTile_t;

typedef struct vkPointShadowCacheEntry_s {
	bool				valid;
	bool				reserved;
	bool				superseded;	// replaced by same light at a different adaptive tier
	int					generation;
	const idRenderWorldLocal *renderWorld;
	int					lightIndex;
	vkShadowReceiverPass_t passKind;
	int					signature;
	int					size;
	int					lastUsedFrame;
	int					lastUpdatedFrame;	// content write, not view touch
	int					lastCubeUsedFrame;	// preserved across metadata clear for safe VRAM retirement
	unsigned int		lastCubeUsedSerial;	// vkShadow.frameSerial of last frame referencing cube/sets
	float				pointFar;
	float				lightOrigin[ 3 ];
	vkPointShadowCube_t	cube;
} vkPointShadowCacheEntry_t;

typedef struct vkShadowLightHistory_s {
	bool				valid;
	const idRenderWorldLocal *renderWorld;
	int					lightIndex;
	int					lastDynamicFrame;
	int					lastTouchedFrame;
} vkShadowLightHistory_t;

typedef struct vkShadowMapState_s {
	VkImage				atlasImage;
	VmaAllocation		atlasAllocation;
	VkImageView			atlasAttachmentView;	// attachment-compatible depth aspects
	VkImageView			atlasSampleView;		// depth aspect only (compare + raw sampling)
	VkSampler			compareSampler;
	VkSampler			rawSampler;
	int					atlasSize;
	VkImageLayout		atlasLayout;

	// point cube pool (F2b); faceSize 0 = nothing built yet
	vkPointShadowCube_t	pointCubes[ VK_SHADOW_MAX_POINT_CUBES ];
	bool				pointCubeClaimed[ VK_SHADOW_MAX_POINT_CUBES ];
	int					pointCubeFaceSize;

	// Exact-signature persistent static caches. A projected entry is a tile
	// of its own: read where it lives when nothing live is drawn over it,
	// copied into the current per-view atlas when a view composes its moving
	// casters. Point entries retain identity-owned sampled cubes.
	vkProjectedShadowCacheEntry_t projectedCache[ VK_SHADOW_MAX_CACHE_SLOTS ];
	vkProjectedComposeTile_t composeTiles[ VK_SHADOW_MAX_COMPOSE_TILES ];
	unsigned int		projectedImageSerial;	// the last imageSerial a projected record was given
	unsigned int		composeTileImageSerial;	// the last imageSerial a compose tile was given
	unsigned int		frameSerial;			// frames begun (VK_ShadowMap_BeginFrame)
	uint64				composeDirtyRestoreTexels;
	uint64				composeFullTexels;
	vkPointShadowCacheEntry_t pointCache[ VK_SHADOW_MAX_CACHE_SLOTS ];
	vkShadowLightHistory_t lightHistory[ VK_SHADOW_LIGHT_HISTORY_SLOTS ];
	// the render worlds the caches and the history hold entries for
	// (ShadowMapCacheWorlds.h): a view empties only its own world's
	shadowMapCacheWorlds_t cacheWorlds;

	// per-view resource allocators + light table (reset every
	// PrepareViewLights). pointCubesUsed counts scratch cubes: uncached
	// ownership maps and the composed copies of cached ones; freshUpdates is
	// the r_shadowMapMaxUpdatesPerView admission count.
	//
	// The atlas is cut by buddy allocation (VK_ShadowMap_AllocTileBlock):
	// atlasFree lists the unused blocks of each level, level 0 being the whole
	// root square. A level only receives the three siblings of a split when it
	// has none left, so three slots a level are enough.
	bool				atlasRootFree;
	int					atlasFreeCount[ VK_SHADOW_ATLAS_LEVELS ];
	int					atlasFreeX[ VK_SHADOW_ATLAS_LEVELS ][ 3 ];
	int					atlasFreeY[ VK_SHADOW_ATLAS_LEVELS ][ 3 ];
	int					pointCubesUsed;
	// The scratch pool is created cube by cube as views ask for more and used
	// from index 0, so what recent views used says how much of it is needed.
	int					pointCubesPeakFrame;	// most any view of the frame being recorded used
	int					pointCubesPeakRecent[ 2 ];	// the same over this trim window and the last
	int					pointCubesWindowStart;	// Sys_Milliseconds this trim window began at
	unsigned int		pointCubesWindowSerial;		// frameSerial when current trim window started
	unsigned int		pointCubesPrevWindowSerial;	// frameSerial when previous trim window started
	int					freshUpdates;
	int					projectedCacheHits;
	int					pointCacheHits;
	int					projectedFreshUpdates;
	int					pointFreshUpdates;
	int					composePasses;	// cached static tiles and cubes + this view's dynamics
	int					residentPasses;	// exact projected hits read where they live
	int					pointCubeScopes;	// rendering scopes the point cubes opened
	// Deterministic cost of the view's shadow pass: what the caster walks
	// submitted, and what recording them took on this thread.
	int					casterDraws;
	int					casterIndexes;
	double				cpuPrepareMs;	// VK_ShadowMap_PrepareViewLights
	double				cpuRenderMs;	// VK_ShadowMap_RenderAtlas
	int					budgetFallbacks;
	int					admissionDenied;	// budget spent on higher-scoring lights
	int					subviewFallbacks;
	int					atlasTilesRendered;	// cascade tiles whose depth was written
	int					atlasTilesAllocated;	// atlasDiv^2 blocks claimed
	int					pointFacesRendered;
	int					pointCasterFaceTests;
	int					pointCasterFaceCulled;
	int					numLights;
	// The view whose PrepareViewLights produced the table below. Shared
	// ownership can reach a view that prepared nothing (shadowMapPassCount 0),
	// which would otherwise leave the previous view's lights readable.
	const viewDef_t *	preparedView;
	int					preparedFrame;
	// A size cvar changed while a frame was recording. The atlas and point
	// cubes are reached through descriptor sets the open command buffer may
	// already have bound, so they are rebuilt at the next frame boundary;
	// shadowed lights fall back for the remainder of this frame.
	bool				resizePending;
	// Sys_Milliseconds a view last asked for each class of shadow resource:
	// any mapped light (the atlas and both samplers' images), a projected
	// light (the resident tiles) and a point light (scratch and resident
	// cubes). What no view has asked for in a while is given back
	// (VK_ShadowMap_ReleaseIdleResources).
	int					mappedUsedMsec;
	int					projectedUsedMsec;
	int					pointUsedMsec;

	// r_shadowMapTranslucentMoments: the moment atlas (one RGBA16F image per
	// color channel) and the cleared 1x1 placeholder that stands in for it.
	// Every shadow set names one or the other, so both change only at a
	// frame boundary with the device idle, and both stay in shader-read
	// layout outside the shadow scope.
	VkImage				momentImages[ 3 ];
	VmaAllocation		momentAllocations[ 3 ];
	VkImageView			momentViews[ 3 ];
	int					momentAtlasSize;	// 0 = no atlas
	int					momentAtlasFailedSize;	// creation failed at this size; translucent casters stay binary
	int					atlasFailedSize;		// the depth atlas could not be created at this size...
	int					atlasFailedGeneration;	// ...in this tr.videoRestartCount; smaller sizes are tried, this one is not
	VkImage				momentPlaceholderImage;
	VmaAllocation		momentPlaceholderAllocation;
	VkImageView			momentPlaceholderView;
	VkSampler			momentSampler;
	VkImage				blueNoiseImage;
	VmaAllocation		blueNoiseAllocation;
	VkImageView			blueNoiseView;
	VkSampler			blueNoiseSampler;
	// per-view moment block allocation (VK_ShadowMap_AllocateMomentBlocks)
	int					momentPasses;
	int					momentShift;	// blocks are depth blocks scaled by 1 / 2^shift
	int					momentDropped;	// passes that did not fit even at the smallest scale
	vkShadowLightState_t lights[ VK_SHADOW_MAX_LIGHTS ];
} vkShadowMapState_t;

static vkShadowMapState_t vkShadow;

// Adds the wall time of a scope on the recording thread to a per-view total
// of the shadow report. Two clock reads a view; nothing waits on it.
class vkShadowCpuTimer {
public:
	explicit vkShadowCpuTimer( double &total )
		: total( total ), start( std::chrono::steady_clock::now() ) {}
	~vkShadowCpuTimer() {
		total += std::chrono::duration<double, std::milli>(
				std::chrono::steady_clock::now() - start ).count();
	}
	vkShadowCpuTimer( const vkShadowCpuTimer & ) = delete;
	vkShadowCpuTimer &operator=( const vkShadowCpuTimer & ) = delete;
private:
	double &total;
	std::chrono::steady_clock::time_point start;
};

// View definitions and their lights live in the frame arena. An empty view
// can skip preparation and later reuse the old view's address. Pointer identity
// alone must not admit diagnostics or sampling of those recycled light records.
static bool VK_ShadowMap_ViewPrepared( const viewDef_t *viewDef ) {
	return viewDef != NULL && vkShadow.preparedView == viewDef
		&& vkShadow.preparedFrame == backEnd.frameCount;
}

// One sealed caster record may feed both LOCAL and GLOBAL ownership maps, so
// geometry/descriptors are retained once and referenced from both resource
// plans. The reference table is bounded at twice the domain caster arena.
static const int VK_CLASSIC_SHADOW_MAX_CASTER_REFS =
		CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_CASTERS * 2;

typedef struct vkClassicShadowAlphaPlan_s {
	const classicInteractionDomainShadowAlphaStage_t *stage;
	VkDescriptorSet		imageSet;
} vkClassicShadowAlphaPlan_t;

typedef struct vkClassicShadowCasterPlan_s {
	const classicInteractionDomainShadowCaster_t *caster;
	int			vertexOffset;
	int			indexOffset;
	int			firstAlpha;
	int			alphaCount;
	VkCullModeFlags		cullMode;
} vkClassicShadowCasterPlan_t;

typedef struct vkClassicShadowPassPlan_s {
	const classicInteractionDomainLight_t *light;
	const classicInteractionDomainShadowMapPass_t *pass;
	const vkShadowLightState_t *physicalLight;
	const vkShadowPassState_t *physicalPass;
	vkShadowReceiverPass_t	receiver;
	int			firstCasterRef;
	int			casterRefCount;
	bool			resourceOwner;
} vkClassicShadowPassPlan_t;

typedef struct vkClassicShadowTransaction_s {
	const classicInteractionDomainView_t *view;
	VkCommandBuffer		cmd;
	int			frameSlot;
	VkPipelineLayout		layout;
	VkPipeline		projectedCasterPipeline;
	VkPipeline		pointCasterPipeline;
	VkDescriptorSet		whiteSet;
	int			projectedCount;
	int			projectedFreshCount;
	int			pointFreshCount;
	int			pointHitCount;
	// Passes whose static depth comes from a resident entry and whose sealed
	// live chains are drawn over a copy, counted as the classic walk counts.
	int			projectedComposeCount;
	int			pointComposeCount;
	int			passPlanCount;
	int			casterPlanCount;
	int			casterRefCount;
	int			alphaPlanCount;
	bool			active;
	bool			ready;
	bool			ownsPreparedLights;
	vkClassicShadowPassPlan_t passPlans[
		CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_MAP_PASSES ];
	vkClassicShadowCasterPlan_t casterPlans[
		CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_CASTERS ];
	int casterRefs[ VK_CLASSIC_SHADOW_MAX_CASTER_REFS ];
	vkClassicShadowAlphaPlan_t alphaPlans[
		CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_ALPHA_STAGES ];
} vkClassicShadowTransaction_t;

static vkClassicShadowTransaction_t vkClassicShadowTransaction;

static VkImageAspectFlags VK_ShadowMap_DepthAspectMask( void ) {
	return VK_IMAGE_ASPECT_DEPTH_BIT |
			( vkCtx.shadowDepthHasStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0 );
}

static void VK_ShadowMap_ClearProjectedEntryMetadata(
		vkProjectedShadowCacheEntry_t &entry );
static void VK_ShadowMap_ClearPointEntryMetadata(
		vkPointShadowCacheEntry_t &entry );

// every view cuts the atlas afresh
static void VK_ShadowMap_ResetAtlasBlocks( void ) {
	vkShadow.atlasRootFree = true;
	memset( vkShadow.atlasFreeCount, 0, sizeof( vkShadow.atlasFreeCount ) );
}

/*
====================
Phase F3: per-light-class resource honesty + the sticky stencil fallback
====================
*/

// Published for the front-end stencil-volume elision policy
// (R_ShadowMapLightWillUseShadowMaps -> RB_ShadowMapResourcesKnownGood): the
// front end must keep generating stencil volumes until the backend has proven
// it can create each class's shadow-map resources in this video generation —
// the GL contract (draw_arb2.cpp g_shadowMap*ResourcesOkGeneration). Reset
// whenever the class's resources are destroyed.
static std::atomic<int> vkShadowProjectedResourcesOkGeneration( -1 );
static std::atomic<int> vkShadowPointResourcesOkGeneration( -1 );

// The scratch cube pool is bounded by memory (VK_ShadowMap_ScratchCubeLimit),
// and a point pass that finds it empty has only its light's stencil volumes to
// fall back on. The front end has decided by then whether to build them, and a
// light it expected to be mapped has none: its receivers are drawn for that
// frame with no shadow at all. Projected lights are spared this by a count the
// front end can make before it decides (R_ShadowMapAtlasHoldsView); a point
// pass's need for a scratch cube depends on what the cache holds and cannot be
// counted there. So the back end says when the pool is close to its limit, and
// while it is the front end keeps point lights' volumes: a pass that then
// overflows falls back to stencil shadows and nothing flashes. At the top
// shadow level, whose 1024 cubes leave the pool 21, Nexus Hub 2's processing
// hall sits at the limit all the time and each light that turned into view
// past it flashed once, and again each time it left the sticky fallback.
//
// Held for a while after the last crowded view, so that a view hovering at the
// threshold does not rebuild its lights' interactions every other frame.
static const int VK_SHADOW_POINT_POOL_PRESSURE_HOLD_MSEC = 2000;
static std::atomic<int> vkShadowPointPoolPressureMsec( 0 );
static std::atomic<bool> vkShadowPointPoolPressureSeen( false );

static void VK_ShadowMap_NotePointPoolPressure( void ) {
	vkShadowPointPoolPressureMsec = Sys_Milliseconds();
	vkShadowPointPoolPressureSeen = true;
}

bool VK_ShadowMap_PointPoolHasRoom( void ) {
	if ( !vkShadowPointPoolPressureSeen ) {
		return true;
	}
	return Sys_Milliseconds() - vkShadowPointPoolPressureMsec > VK_SHADOW_POINT_POOL_PRESSURE_HOLD_MSEC;
}

bool VK_ShadowMap_ResourcesKnownGood( bool pointLight ) {
	// VK_ShadowMap_EnsureResources (atlas + compare/raw samplers + atlas
	// descriptor wiring) gates the whole view's shadow pass, point cubes
	// included, so the projected generation is a prerequisite for BOTH
	// classes
	if ( vkShadowProjectedResourcesOkGeneration != tr.videoRestartCount ) {
		return false;
	}
	if ( pointLight && vkShadowPointResourcesOkGeneration != tr.videoRestartCount ) {
		return false;
	}

	// Per-view atlas blocks, point-cube ownership slots, and caster
	// representability are still admitted after the front end has decided
	// whether to build volumes, so an admission miss can leave an elided
	// light with no volume to fall back to in the same frame. That is the
	// OpenGL contract too (draw_arb2.cpp RB_ShadowMapResourcesKnownGood
	// reports the same generation truth): the miss costs one unshadowed
	// frame, and VK_ShadowMap_MarkStencilFallbackSticky restores volume
	// generation from the next frame on.
	//
	// This stayed conservative only while an unresolved receiver was dropped
	// fail-closed. VK_Inter_DrawAllLights now draws every unresolved opaque
	// and translucent receiver unshadowed instead of discarding the light's
	// contribution, so a same-frame miss degrades exactly as it does on GL.
	// The shared front-end mirror (R_ShadowMapLightWillUseShadowMaps) also
	// refuses to elide under a non-zero r_shadowMapMaxUpdatesPerView or a
	// subview policy above 0, so neither discretionary policy can strand an
	// elided light.
	return true;
}

// A hard shadow-map failure marks the light sticky even though Vulkan already
// retains same-frame fallback volumes. The shared bit tells later front-end
// frames to retain volumes too; it does not suppress mapped retries.
void VK_ShadowMap_MarkStencilFallbackSticky( const viewLight_t *vLight ) {
	if ( vLight == NULL || vLight->lightDef == NULL ) {
		return;
	}
	// every failure restarts the wait before the light may leave the fallback
	vLight->lightDef->shadowMapStencilFallbackFrame = backEnd.frameCount;
	vLight->lightDef->shadowMapStencilFallbackCleanViews = 0;
	if ( vLight->lightDef->shadowMapStencilFallbackSticky ) {
		return;
	}
	vLight->lightDef->shadowMapStencilFallbackSticky = true;
	common->DPrintf( "shadow map pass failed for lightDef %d; restoring stencil volume generation\n", vLight->lightDef->index );
}

static void VK_ShadowMap_RefreshLightValidity( vkShadowLightState_t &light ) {
	light.valid = false;
	for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
		if ( light.passes[ passIndex ].valid ) {
			light.valid = true;
			return;
		}
	}
}

// Invalidate the owner and every receiver-pass state aliasing its resource.
// A failed LOCAL map must also invalidate an aliased GLOBAL state, while a
// distinct GLOBAL resource remains usable for the current frame.
static void VK_ShadowMap_InvalidatePassResource( vkShadowLightState_t &light,
		const vkShadowReceiverPass_t resourcePass ) {
	const vkShadowPassState_t &owner = light.passes[ resourcePass ];
	// A pass that shares the LOCAL pass's resident cube does not own it: its
	// own failure leaves that cube, and the LOCAL pass, as they are.
	if ( !owner.sharesStatic && owner.cacheEntry >= 0
			&& owner.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS ) {
		if ( light.pointLight ) {
			VK_ShadowMap_ClearPointEntryMetadata(
					vkShadow.pointCache[ owner.cacheEntry ] );
		} else {
			VK_ShadowMap_ClearProjectedEntryMetadata(
					vkShadow.projectedCache[
							owner.cacheEntry ] );
		}
	}
	for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
		vkShadowPassState_t &pass = light.passes[ passIndex ];
		if ( pass.valid && pass.resourcePass == resourcePass ) {
			pass.valid = false;
		}
		// the static depth a sharing pass copies went with its owner
		if ( pass.valid && pass.sharesStatic
				&& resourcePass == VK_SHADOW_RECEIVER_LOCAL ) {
			pass.valid = false;
		}
	}
	VK_ShadowMap_RefreshLightValidity( light );
	VK_ShadowMap_MarkStencilFallbackSticky( light.vLight );
}

static void VK_ShadowMap_ReleasePreparedLights( const bool markSticky ) {
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		if ( markSticky && vkShadow.lights[ i ].valid ) {
			VK_ShadowMap_MarkStencilFallbackSticky(
					vkShadow.lights[ i ].vLight );
		}
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			vkShadowPassState_t &pass =
					vkShadow.lights[ i ].passes[ passIndex ];
			if ( pass.cacheUpdate && pass.cacheEntry >= 0
					&& pass.cacheEntry
						< VK_SHADOW_MAX_CACHE_SLOTS ) {
				if ( vkShadow.lights[ i ].pointLight ) {
					VK_ShadowMap_ClearPointEntryMetadata(
							vkShadow.pointCache[
									pass.cacheEntry ] );
				} else {
					VK_ShadowMap_ClearProjectedEntryMetadata(
							vkShadow.projectedCache[
									pass.cacheEntry ] );
					}
			} else if ( pass.cacheHit && pass.cacheEntry >= 0
					&& pass.cacheEntry
						< VK_SHADOW_MAX_CACHE_SLOTS ) {
				if ( vkShadow.lights[ i ].pointLight ) {
					vkShadow.pointCache[
							pass.cacheEntry ].reserved = false;
				} else {
					vkShadow.projectedCache[
							pass.cacheEntry ].reserved = false;
				}
			}
			vkShadow.lights[ i ].passes[ passIndex ].valid = false;
		}
		vkShadow.lights[ i ].valid = false;
	}
	vkShadow.numLights = 0;
	vkShadow.preparedView = NULL;
	vkShadow.preparedFrame = -1;
	VK_ShadowMap_ResetAtlasBlocks();
	vkShadow.pointCubesPeakFrame = Max( vkShadow.pointCubesPeakFrame,
			vkShadow.pointCubesUsed );
	vkShadow.pointCubesUsed = 0;
	memset( vkShadow.pointCubeClaimed, 0, sizeof( vkShadow.pointCubeClaimed ) );
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		vkShadow.composeTiles[ i ].inUseThisView = false;
	}
	vkShadow.composeDirtyRestoreTexels = 0;
	vkShadow.composeFullTexels = 0;
	vkShadow.freshUpdates = 0;
	vkShadow.projectedCacheHits = 0;
	vkShadow.pointCacheHits = 0;
	vkShadow.projectedFreshUpdates = 0;
	vkShadow.pointFreshUpdates = 0;
	vkShadow.composePasses = 0;
	vkShadow.residentPasses = 0;
	vkShadow.admissionDenied = 0;
	vkShadow.atlasTilesRendered = 0;
	vkShadow.atlasTilesAllocated = 0;
	vkShadow.pointFacesRendered = 0;
	vkShadow.pointCasterFaceTests = 0;
	vkShadow.pointCasterFaceCulled = 0;
}

void VK_ShadowMap_AbandonPreparedLights( void ) {
	VK_ShadowMap_ReleasePreparedLights( true );
}

/*
====================
Resources
====================
*/
static void VK_ShadowMap_DestroyComposeTiles( void ) {
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
			vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ i ];
			VK_Exec_FreeShadowCubeSets( tile.sets );
			if ( tile.sampleView != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, tile.sampleView, NULL );
			}
			if ( tile.attachmentView != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, tile.attachmentView, NULL );
			}
			if ( tile.image != VK_NULL_HANDLE ) {
				vmaDestroyImage( vkCtx.allocator, tile.image, tile.allocation );
			}
		}
	}
	memset( vkShadow.composeTiles, 0, sizeof( vkShadow.composeTiles ) );
}

// The device is idle whenever the atlas goes (VK_ShadowMap_DestroyAtlas), so
// images, views and the records' descriptor sets are released outright.
static void VK_ShadowMap_DestroyProjectedCaches( void ) {
	VK_ShadowMap_DestroyComposeTiles();
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
			vkProjectedShadowCacheEntry_t &entry =
					vkShadow.projectedCache[ i ];
			// a record keeps its sets while its image is retired, so they are
			// released whether or not it holds one now
			VK_Exec_FreeShadowCubeSets( entry.sets );
			if ( entry.sampleView != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, entry.sampleView, NULL );
			}
			if ( entry.image != VK_NULL_HANDLE ) {
				vmaDestroyImage( vkCtx.allocator, entry.image,
						entry.allocation );
			}
		}
	}
	memset( vkShadow.projectedCache, 0,
			sizeof( vkShadow.projectedCache ) );
}

static void VK_ShadowMap_DestroyAtlas( void ) {
	// Reset class resource truth when the atlas disappears: the front-end
	// elision gate must see false again until the resources prove out.
	vkShadowProjectedResourcesOkGeneration = -1;
	VK_ShadowMap_DestroyProjectedCaches();
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		return;
	}
	if ( vkShadow.atlasSampleView != VK_NULL_HANDLE ) {
		vkDestroyImageView( vkCtx.device, vkShadow.atlasSampleView, NULL );
		vkShadow.atlasSampleView = VK_NULL_HANDLE;
	}
	if ( vkShadow.atlasAttachmentView != VK_NULL_HANDLE ) {
		vkDestroyImageView( vkCtx.device, vkShadow.atlasAttachmentView, NULL );
		vkShadow.atlasAttachmentView = VK_NULL_HANDLE;
	}
	if ( vkShadow.atlasImage != VK_NULL_HANDLE ) {
		vmaDestroyImage( vkCtx.allocator, vkShadow.atlasImage, vkShadow.atlasAllocation );
		vkShadow.atlasImage = VK_NULL_HANDLE;
		vkShadow.atlasAllocation = NULL;
	}
	vkShadow.atlasSize = 0;
	vkShadow.atlasLayout = VK_IMAGE_LAYOUT_UNDEFINED;
}

// deferDestroy covers the image and its views only: the descriptor sets are
// freed here and now. The caller makes sure no pending frame binds them, by
// the cube's serial age (more than VK_FRAMES_IN_FLIGHT frames since its last
// use), a cube no frame ever bound, or an idle device.
static void VK_ShadowMap_DestroyPointCube( vkPointShadowCube_t &cube, bool deferDestroy = true ) {
	VK_Exec_FreeShadowCubeSets( cube.sets );
	if ( deferDestroy ) {
		for ( int f = 0 ; f < 6 ; f += 2 ) {
			VK_Device_DeferDestroy( VK_NULL_HANDLE, cube.faceViews[ f ], VK_NULL_HANDLE, NULL, cube.faceViews[ f + 1 ] );
		}
		VK_Device_DeferDestroy( cube.image, cube.cubeSampleView, VK_NULL_HANDLE, cube.allocation, cube.layeredView );
	} else {
		for ( int f = 0 ; f < 6 ; f++ ) {
			if ( cube.faceViews[ f ] != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, cube.faceViews[ f ], NULL );
			}
		}
		if ( cube.layeredView != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, cube.layeredView, NULL );
		}
		if ( cube.cubeSampleView != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, cube.cubeSampleView, NULL );
		}
		if ( cube.image != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, cube.image, cube.allocation );
		}
	}
	memset( &cube, 0, sizeof( cube ) );
}

static void VK_ShadowMap_DestroyPointCaches( void ) {
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		VK_ShadowMap_DestroyPointCube( vkShadow.pointCache[ i ].cube, false );
		memset( &vkShadow.pointCache[ i ], 0,
				sizeof( vkShadow.pointCache[ i ] ) );
	}
}

static void VK_ShadowMap_DestroyPointCubes( void ) {
	vkShadowPointResourcesOkGeneration = -1;
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		return;
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES ; i++ ) {
		VK_ShadowMap_DestroyPointCube( vkShadow.pointCubes[ i ], false );
	}
	VK_ShadowMap_DestroyPointCaches();
	vkShadow.pointCubeFaceSize = 0;
}

/*
====================
Translucent shadow moments (r_shadowMapTranslucentMoments)

GL RB_RenderTranslucentShadowMap draws one light at a time into a reused
moment target just before that light's receivers. Vulkan renders every
light's maps up front and keeps them for the whole view, deferred translucent
receivers included, so each ownership pass with translucent casters takes a
block of one shared moment atlas: three RGBA16F images, one per color
channel, whose blocks mirror the depth-atlas blocks (a 3x2 block of face
tiles for a point light) at a uniform scale chosen per view.
====================
*/
bool VK_Exec_MomentCasterModulesReady( void );
VkPipeline VK_Exec_MomentCasterPipeline( bool pointLight );
VkPipelineLayout VK_Exec_MomentCasterPipelineLayout( void );
VkDescriptorSet VK_Exec_InteractionUniformSet( void );
int VK_Exec_InteractionUniformAlloc( const void *data, int bytes );
bool VK_Exec_SetShadowMomentViews( const VkImageView views[ 3 ], VkSampler sampler );
bool VK_Exec_SetShadowBlueNoiseView( VkImageView view, VkSampler sampler );
bool VK_Exec_ShadowMomentViewsPublished( void );
void VK_Exec_RefreshShadowMomentSets( VkDescriptorSet sets[ VK_FRAMES_IN_FLIGHT ] );

static std::atomic<bool> vkShadowMomentsReady( false );
static const VkFormat VK_SHADOW_MOMENT_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;

static bool VK_ShadowMap_MomentsRequested( void ) {
	return r_shadowMapTranslucentMoments.GetBool() && r_useShadowMap.GetBool();
}

bool VK_ShadowMap_TranslucentMomentsAvailable( void ) {
	if ( !R_RenderThread_OnRenderThread() && R_RenderThread_InFlight() ) {
		return VK_ShadowMap_MomentsRequested() && vkShadowMomentsReady.load();
	}
	const bool ready = vkCtx.initialized && vkShadow.momentAtlasFailedSize == 0 && VK_Exec_MomentCasterModulesReady();
	vkShadowMomentsReady.store( ready );
	return VK_ShadowMap_MomentsRequested() && ready;
}

// GL sizes its moment target as one projected block: an r_shadowMapSize
// tile, or the 2x2 cascade block of a CSM light.
static int VK_ShadowMap_MomentAtlasSizeValue( void ) {
	int size = idMath::ClampInt( 512, 4096, 2 * r_shadowMapSize.GetInteger() );
	const int maxDim = (int)vkCtx.deviceProperties.limits.maxImageDimension2D;
	if ( maxDim > 0 && size > maxDim ) {
		size = maxDim;
	}
	return size;
}

typedef struct vkMomentClear_s {
	VkImage				images[ 3 ];
	int					count;
} vkMomentClear_t;

// Upload-batch commands: zero moments everywhere, then shader-read layout,
// so a receiver whose light drew no moments resolves to full transmittance.
static void VK_ShadowMap_RecordMomentClear( VkCommandBuffer cmd, void *user ) {
	const vkMomentClear_t *clear = static_cast<const vkMomentClear_t *>( user );
	VkImageSubresourceRange range;
	memset( &range, 0, sizeof( range ) );
	range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	range.levelCount = 1;
	range.layerCount = 1;
	VkImageMemoryBarrier2 barriers[ 3 ];
	memset( barriers, 0, sizeof( barriers ) );
	for ( int i = 0 ; i < clear->count ; i++ ) {
		barriers[ i ].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		barriers[ i ].srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
		barriers[ i ].dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
		barriers[ i ].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		barriers[ i ].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		barriers[ i ].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barriers[ i ].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barriers[ i ].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barriers[ i ].image = clear->images[ i ];
		barriers[ i ].subresourceRange = range;
	}
	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = (uint32_t)clear->count;
	dep.pImageMemoryBarriers = barriers;
	vkCmdPipelineBarrier2( cmd, &dep );

	VkClearColorValue zero;
	memset( &zero, 0, sizeof( zero ) );
	for ( int i = 0 ; i < clear->count ; i++ ) {
		vkCmdClearColorImage( cmd, clear->images[ i ], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				&zero, 1, &range );
		barriers[ i ].srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
		barriers[ i ].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		barriers[ i ].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		barriers[ i ].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
		barriers[ i ].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barriers[ i ].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}
	vkCmdPipelineBarrier2( cmd, &dep );
}

static bool VK_ShadowMap_CreateMomentImage( const int size, const bool attachment,
		VkImage &image, VmaAllocation &allocation, VkImageView &view ) {
	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = VK_SHADOW_MOMENT_FORMAT;
	ici.extent.width = (uint32_t)size;
	ici.extent.height = (uint32_t)size;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
			| ( attachment ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0 );
	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &image, &allocation, NULL ) != VK_SUCCESS ) {
		image = VK_NULL_HANDLE;
		allocation = NULL;
		return false;
	}
	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = VK_SHADOW_MOMENT_FORMAT;
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &view ) != VK_SUCCESS ) {
		vmaDestroyImage( vkCtx.allocator, image, allocation );
		image = VK_NULL_HANDLE;
		allocation = NULL;
		view = VK_NULL_HANDLE;
		return false;
	}
	return true;
}

static void VK_ShadowMap_DestroyMomentAtlas( void ) {
	for ( int i = 0 ; i < 3 ; i++ ) {
		if ( vkShadow.momentViews[ i ] != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkShadow.momentViews[ i ], NULL );
		}
		if ( vkShadow.momentImages[ i ] != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkShadow.momentImages[ i ], vkShadow.momentAllocations[ i ] );
		}
		vkShadow.momentViews[ i ] = VK_NULL_HANDLE;
		vkShadow.momentImages[ i ] = VK_NULL_HANDLE;
		vkShadow.momentAllocations[ i ] = NULL;
	}
	vkShadow.momentAtlasSize = 0;
}

typedef struct {
	VkImage		image;
	VkBuffer	staging;
	uint32_t	size;
} vkBlueNoiseUpload_t;

static void VK_ShadowMap_RecordBlueNoiseUpload( VkCommandBuffer cmd, void *user ) {
	const vkBlueNoiseUpload_t *up = (const vkBlueNoiseUpload_t *)user;
	VkImageSubresourceRange range;
	memset( &range, 0, sizeof( range ) );
	range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	range.levelCount = 1;
	range.layerCount = 1;

	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
	barrier.srcAccessMask = VK_ACCESS_2_NONE;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = up->image;
	barrier.subresourceRange = range;

	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 1;
	dep.pImageMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2( cmd, &dep );

	VkBufferImageCopy region;
	memset( &region, 0, sizeof( region ) );
	region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.imageSubresource.layerCount = 1;
	region.imageExtent.width = up->size;
	region.imageExtent.height = up->size;
	region.imageExtent.depth = 1;
	vkCmdCopyBufferToImage( cmd, up->staging, up->image,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

	barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
	barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier2( cmd, &dep );
}

static void VK_ShadowMap_DestroyBlueNoise( void ) {
	if ( vkShadow.blueNoiseView != VK_NULL_HANDLE ) {
		vkDestroyImageView( vkCtx.device, vkShadow.blueNoiseView, NULL );
	}
	if ( vkShadow.blueNoiseImage != VK_NULL_HANDLE ) {
		vmaDestroyImage( vkCtx.allocator, vkShadow.blueNoiseImage, vkShadow.blueNoiseAllocation );
	}
	if ( vkShadow.blueNoiseSampler != VK_NULL_HANDLE ) {
		vkDestroySampler( vkCtx.device, vkShadow.blueNoiseSampler, NULL );
	}
	vkShadow.blueNoiseView = VK_NULL_HANDLE;
	vkShadow.blueNoiseImage = VK_NULL_HANDLE;
	vkShadow.blueNoiseAllocation = NULL;
	vkShadow.blueNoiseSampler = VK_NULL_HANDLE;
}

static bool VK_ShadowMap_EnsureBlueNoise( void ) {
	if ( vkShadow.blueNoiseView != VK_NULL_HANDLE && vkShadow.blueNoiseSampler != VK_NULL_HANDLE ) {
		return true;
	}
	if ( vkShadow.blueNoiseSampler == VK_NULL_HANDLE ) {
		VkSamplerCreateInfo sci;
		memset( &sci, 0, sizeof( sci ) );
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.magFilter = VK_FILTER_NEAREST;
		sci.minFilter = VK_FILTER_NEAREST;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkShadow.blueNoiseSampler ) != VK_SUCCESS ) {
			vkShadow.blueNoiseSampler = VK_NULL_HANDLE;
			return false;
		}
	}
	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = VK_FORMAT_R8G8B8A8_UNORM;
	ici.extent.width = (uint32_t)OPENQ4_BLUE_NOISE_SIZE;
	ici.extent.height = (uint32_t)OPENQ4_BLUE_NOISE_SIZE;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &vkShadow.blueNoiseImage,
			&vkShadow.blueNoiseAllocation, NULL ) != VK_SUCCESS ) {
		VK_ShadowMap_DestroyBlueNoise();
		return false;
	}
	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = vkShadow.blueNoiseImage;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkShadow.blueNoiseView ) != VK_SUCCESS ) {
		VK_ShadowMap_DestroyBlueNoise();
		return false;
	}
	// the table _blueNoise uploads, generated once for the module: a video
	// restart or a failed attempt retried next frame repeats only the upload
	const std::vector<uint8_t> &pixels = BlueNoiseCore_CachedRGBA8();
	const VkDeviceSize uploadBytes = (VkDeviceSize)pixels.size();
	VkBufferCreateInfo bci;
	memset( &bci, 0, sizeof( bci ) );
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = uploadBytes;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	VmaAllocationCreateInfo sbaci;
	memset( &sbaci, 0, sizeof( sbaci ) );
	sbaci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
	sbaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	VkBuffer staging = VK_NULL_HANDLE;
	VmaAllocation stagingAlloc = NULL;
	VmaAllocationInfo stagingInfo;
	memset( &stagingInfo, 0, sizeof( stagingInfo ) );
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &sbaci, &staging, &stagingAlloc, &stagingInfo ) != VK_SUCCESS
			|| stagingInfo.pMappedData == NULL ) {
		if ( staging != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, staging, stagingAlloc );
		}
		VK_ShadowMap_DestroyBlueNoise();
		return false;
	}
	memcpy( stagingInfo.pMappedData, pixels.data(), pixels.size() );
	vmaFlushAllocation( vkCtx.allocator, stagingAlloc, 0, uploadBytes );

	vkBlueNoiseUpload_t upload;
	upload.image = vkShadow.blueNoiseImage;
	upload.staging = staging;
	upload.size = (uint32_t)OPENQ4_BLUE_NOISE_SIZE;
	if ( !VK_Device_BatchedUpload( VK_ShadowMap_RecordBlueNoiseUpload, &upload,
			staging, stagingAlloc, uploadBytes ) ) {
		vmaDestroyBuffer( vkCtx.allocator, staging, stagingAlloc );
		VK_ShadowMap_DestroyBlueNoise();
		return false;
	}
	return true;
}

static void VK_ShadowMap_DestroyMomentPlaceholder( void ) {
	if ( vkShadow.momentPlaceholderView != VK_NULL_HANDLE ) {
		vkDestroyImageView( vkCtx.device, vkShadow.momentPlaceholderView, NULL );
	}
	if ( vkShadow.momentPlaceholderImage != VK_NULL_HANDLE ) {
		vmaDestroyImage( vkCtx.allocator, vkShadow.momentPlaceholderImage, vkShadow.momentPlaceholderAllocation );
	}
	if ( vkShadow.momentSampler != VK_NULL_HANDLE ) {
		vkDestroySampler( vkCtx.device, vkShadow.momentSampler, NULL );
	}
	vkShadow.momentPlaceholderView = VK_NULL_HANDLE;
	vkShadow.momentPlaceholderImage = VK_NULL_HANDLE;
	vkShadow.momentPlaceholderAllocation = NULL;
	vkShadow.momentSampler = VK_NULL_HANDLE;
}

// Names the moment atlas (or the placeholder) and shared 64x64 blue-noise tile
// in every shadow set. Only called before any of those sets can be bound, or
// with the device idle.
static bool VK_ShadowMap_PublishMomentViews( void ) {
	if ( vkShadow.momentPlaceholderView == VK_NULL_HANDLE || vkShadow.momentSampler == VK_NULL_HANDLE
			|| vkShadow.blueNoiseView == VK_NULL_HANDLE || vkShadow.blueNoiseSampler == VK_NULL_HANDLE ) {
		return false;
	}
	if ( !VK_Exec_SetShadowBlueNoiseView( vkShadow.blueNoiseView, vkShadow.blueNoiseSampler ) ) {
		return false;
	}
	const bool atlas = vkShadow.momentAtlasSize > 0;
	VkImageView views[ 3 ];
	for ( int i = 0 ; i < 3 ; i++ ) {
		views[ i ] = atlas ? vkShadow.momentViews[ i ] : vkShadow.momentPlaceholderView;
	}
	if ( !VK_Exec_SetShadowMomentViews( views, vkShadow.momentSampler ) ) {
		return false;
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES ; i++ ) {
		VK_Exec_RefreshShadowMomentSets( vkShadow.pointCubes[ i ].sets );
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		VK_Exec_RefreshShadowMomentSets( vkShadow.pointCache[ i ].cube.sets );
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		VK_Exec_RefreshShadowMomentSets( vkShadow.projectedCache[ i ].sets );
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		VK_Exec_RefreshShadowMomentSets( vkShadow.composeTiles[ i ].sets );
	}
	return true;
}

// The first frame begin creates the placeholder and blue-noise tile before any
// shadow resource exists, so the atlas and cube sets are complete from their
// first write.
static bool VK_ShadowMap_EnsureMomentPlaceholder( void ) {
	if ( vkShadow.momentPlaceholderView != VK_NULL_HANDLE && vkShadow.blueNoiseView != VK_NULL_HANDLE ) {
		// An executor that re-initialized under a live shadow module has
		// fresh, never-bound sets; name the moment and blue-noise views again.
		return VK_Exec_ShadowMomentViewsPublished() || VK_ShadowMap_PublishMomentViews();
	}
	if ( !VK_ShadowMap_EnsureBlueNoise() ) {
		return false;
	}
	if ( vkShadow.momentPlaceholderView != VK_NULL_HANDLE ) {
		return VK_ShadowMap_PublishMomentViews();
	}
	if ( vkShadow.momentSampler == VK_NULL_HANDLE ) {
		VkSamplerCreateInfo sci;
		memset( &sci, 0, sizeof( sci ) );
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.magFilter = VK_FILTER_LINEAR;
		sci.minFilter = VK_FILTER_LINEAR;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.maxLod = 0.25f;
		if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkShadow.momentSampler ) != VK_SUCCESS ) {
			vkShadow.momentSampler = VK_NULL_HANDLE;
			return false;
		}
	}
	if ( !VK_ShadowMap_CreateMomentImage( 1, false, vkShadow.momentPlaceholderImage,
			vkShadow.momentPlaceholderAllocation, vkShadow.momentPlaceholderView ) ) {
		VK_ShadowMap_DestroyMomentPlaceholder();
		return false;
	}
	vkMomentClear_t clear;
	memset( &clear, 0, sizeof( clear ) );
	clear.images[ 0 ] = vkShadow.momentPlaceholderImage;
	clear.count = 1;
	if ( !VK_Device_BatchedUpload( VK_ShadowMap_RecordMomentClear, &clear, VK_NULL_HANDLE, NULL, 0 ) ) {
		VK_ShadowMap_DestroyMomentPlaceholder();
		return false;
	}
	if ( !VK_ShadowMap_PublishMomentViews() ) {
		// The upload batch may still reference the images; let it retire first.
		VK_Device_DeferDestroy( vkShadow.momentPlaceholderImage, vkShadow.momentPlaceholderView,
				VK_NULL_HANDLE, vkShadow.momentPlaceholderAllocation );
		vkShadow.momentPlaceholderImage = VK_NULL_HANDLE;
		vkShadow.momentPlaceholderView = VK_NULL_HANDLE;
		vkShadow.momentPlaceholderAllocation = NULL;
		return false;
	}
	return true;
}

static bool VK_ShadowMap_CreateMomentAtlas( const int size ) {
	for ( int i = 0 ; i < 3 ; i++ ) {
		if ( !VK_ShadowMap_CreateMomentImage( size, true, vkShadow.momentImages[ i ],
				vkShadow.momentAllocations[ i ], vkShadow.momentViews[ i ] ) ) {
			VK_ShadowMap_DestroyMomentAtlas();
			return false;
		}
	}
	vkMomentClear_t clear;
	memset( &clear, 0, sizeof( clear ) );
	for ( int i = 0 ; i < 3 ; i++ ) {
		clear.images[ i ] = vkShadow.momentImages[ i ];
	}
	clear.count = 3;
	if ( !VK_Device_BatchedUpload( VK_ShadowMap_RecordMomentClear, &clear, VK_NULL_HANDLE, NULL, 0 ) ) {
		VK_ShadowMap_DestroyMomentAtlas();
		return false;
	}
	vkShadow.momentAtlasSize = size;
	return true;
}

// Frame-boundary moment atlas lifecycle. Every shadow set names the atlas,
// so it is created, resized and released only with the device idle.
static void VK_ShadowMap_UpdateMomentAtlas( void ) {
	if ( !VK_ShadowMap_EnsureMomentPlaceholder() ) {
		return;
	}
	const int wantedSize = VK_ShadowMap_MomentsRequested() && VK_Exec_MomentCasterModulesReady()
		? VK_ShadowMap_MomentAtlasSizeValue() : 0;
	if ( wantedSize != vkShadow.momentAtlasFailedSize ) {
		vkShadow.momentAtlasFailedSize = 0;
	}
	if ( wantedSize == vkShadow.momentAtlasSize || vkShadow.momentAtlasFailedSize != 0 ) {
		return;
	}
	VK_Device_FlushUploadBatch();
	VK_Device_WaitUploadBatch();
	{
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "shadow moment atlas idle wait" );
			return;
		}
	}
	if ( vkShadow.momentAtlasSize > 0 ) {
		// Point every set back at the placeholder before the views go away.
		vkShadow.momentAtlasSize = 0;
		VK_ShadowMap_PublishMomentViews();
		VK_ShadowMap_DestroyMomentAtlas();
	}
	if ( wantedSize > 0 ) {
		if ( VK_ShadowMap_CreateMomentAtlas( wantedSize ) ) {
			if ( VK_ShadowMap_PublishMomentViews() ) {
				common->Printf( "Vulkan: translucent shadow moment atlas %dx%d (3 x RGBA16F)\n", wantedSize, wantedSize );
			} else {
				VK_Device_FlushUploadBatch();
				VK_Device_WaitUploadBatch();
				{
					const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
					if ( waited != VK_SUCCESS ) {
						VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "shadow moment atlas rollback idle wait" );
					}
				}
				vkShadow.momentAtlasSize = 0;
				VK_ShadowMap_DestroyMomentAtlas();
				VK_ShadowMap_PublishMomentViews();
				vkShadow.momentAtlasFailedSize = wantedSize;
				common->Warning( "Vulkan: translucent shadow moment atlas descriptor update failed (%dx%d); "
					"translucent casters keep binary shadows", wantedSize, wantedSize );
			}
		} else {
			vkShadow.momentAtlasFailedSize = wantedSize;
			common->Warning( "Vulkan: translucent shadow moment atlas creation failed (%dx%d); "
				"translucent casters keep binary shadows", wantedSize, wantedSize );
			VK_ShadowMap_PublishMomentViews();
		}
	}
}

static int VK_ShadowMap_AtlasSizeValue( void );
static int VK_ShadowMap_PointSizeValue( void );

// Scratch cubes a whole trim window has not needed are released, with a few
// to spare. The pool only ever grew: a single view from outside the level,
// from where every area is visible, mapped 289 point lights and left 2.0 GB
// resident for the rest of the session. Called between frames. A cube given
// up here was last claimed more than VK_FRAMES_IN_FLIGHT frames ago, so no
// command buffer still in flight names it or its descriptor sets, which
// VK_ShadowMap_DestroyPointCube frees at once. The window is wall time:
// counted in frames it would be eight times shorter at 480 Hz than at 60.
static const int VK_SHADOW_SCRATCH_TRIM_MSEC = 5000;
static const int VK_SHADOW_SCRATCH_SPARE_CUBES = 4;

static void VK_ShadowMap_TrimScratchCubes( void ) {
	vkShadow.pointCubesPeakRecent[ 0 ] = Max(
			vkShadow.pointCubesPeakRecent[ 0 ],
			Max( vkShadow.pointCubesPeakFrame, vkShadow.pointCubesUsed ) );
	vkShadow.pointCubesPeakFrame = 0;
	const int now = Sys_Milliseconds();
	if ( vkShadow.pointCubesWindowStart == 0 ) {
		vkShadow.pointCubesWindowStart = now;
		vkShadow.pointCubesWindowSerial = vkShadow.frameSerial;
		vkShadow.pointCubesPrevWindowSerial = vkShadow.frameSerial;
		return;
	}
	if ( now - vkShadow.pointCubesWindowStart < VK_SHADOW_SCRATCH_TRIM_MSEC ) {
		return;
	}
	const int needed = Max( vkShadow.pointCubesPeakRecent[ 0 ],
			vkShadow.pointCubesPeakRecent[ 1 ] );
	const int keep = needed
			+ Max( VK_SHADOW_SCRATCH_SPARE_CUBES, needed / 4 );
	if ( R_ShadowMapAdaptiveActive() ) {
		int kept = 0;
		for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES ; i++ ) {
			vkPointShadowCube_t &cube = vkShadow.pointCubes[ i ];
			if ( cube.image == VK_NULL_HANDLE ) {
				continue;
			}
			const unsigned int serialAge = vkShadow.frameSerial - cube.lastUsedSerial;
			const bool idleWindow = cube.lastUsedSerial < vkShadow.pointCubesPrevWindowSerial
				&& serialAge > static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT );
			if ( idleWindow && kept >= keep ) {
				VK_ShadowMap_DestroyPointCube( cube );
			} else {
				kept++;
			}
		}
	} else {
		// Uniform claims are sequential, so no cube above keep was claimed
		// this window, unless adaptive tiers (which claim any slot) were on
		// until a frame ago: such a cube waits out its frames in flight, as
		// its sets are freed at once.
		for ( int i = VK_SHADOW_MAX_POINT_CUBES - 1 ; i >= keep ; i-- ) {
			if ( vkShadow.pointCubes[ i ].image != VK_NULL_HANDLE
					&& vkShadow.frameSerial - vkShadow.pointCubes[ i ].lastUsedSerial
						> static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT ) ) {
				VK_ShadowMap_DestroyPointCube( vkShadow.pointCubes[ i ] );
			}
		}
	}
	vkShadow.pointCubesPeakRecent[ 1 ] = vkShadow.pointCubesPeakRecent[ 0 ];
	vkShadow.pointCubesPeakRecent[ 0 ] = 0;
	vkShadow.pointCubesPrevWindowSerial = vkShadow.pointCubesWindowSerial;
	vkShadow.pointCubesWindowSerial = vkShadow.frameSerial;
	vkShadow.pointCubesWindowStart = now;
}

// Compose tiles sit outside the projected texel budget and used to be reused
// but never given back: up to VK_SHADOW_MAX_COMPOSE_TILES blocks of up to 4096
// texels a side stayed resident after their lights left view, or after
// r_vkShadowComposeDirtyRect was turned off. A tile no view has claimed for
// the resident window (r_shadowMapResidentFrames), or for longer than the
// frames in flight while composition is off, is released between frames.
// Its descriptor sets are freed at once, which its age makes safe; the image
// and views follow the frame fence.
static void VK_ShadowMap_TrimComposeTiles( void ) {
	const bool composeEnabled = r_vkShadowComposeDirtyRect.GetBool()
			&& r_vkShadowSampleResident.GetBool()
			&& !r_shadowMapDebugOverlay.GetBool();
	const unsigned int idleFrames = static_cast<unsigned int>(
			Max( VK_FRAMES_IN_FLIGHT, R_ShadowMapResidentFrames() ) );
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ i ];
		bool haveSets = false;
		for ( int slot = 0 ; slot < VK_FRAMES_IN_FLIGHT ; slot++ ) {
			haveSets = haveSets || tile.sets[ slot ] != VK_NULL_HANDLE;
		}
		if ( tile.image == VK_NULL_HANDLE && !haveSets ) {
			continue;
		}
		const unsigned int age = vkShadow.frameSerial - tile.lastUsedSerial;
		if ( age <= static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT )
				|| ( composeEnabled && age <= idleFrames ) ) {
			continue;
		}
		VK_Exec_FreeShadowCubeSets( tile.sets );
		if ( tile.image != VK_NULL_HANDLE ) {
			VK_Device_DeferDestroy( tile.image, tile.attachmentView, VK_NULL_HANDLE,
					tile.allocation, tile.sampleView );
		}
		memset( &tile, 0, sizeof( tile ) );
	}
}

static double VK_ShadowMap_ResidentBytes( void );

// Shadow memory no view has used for half a minute goes back to the driver.
// Nothing else ever released it short of a size change or a video restart:
// stepping from Quality to Enhanced, which draws point shadows as stencil
// volumes, left the point cube cache resident (up to 384 MiB at the default 64
// slots of 512 cubes) on the tier meant for weaker cards, and r_useShadowMap 0
// left the atlas and every resident tile behind it. A class that comes back
// into use is created again as on first use. Called between frames with no
// command buffer recording; the device is idled first, as for a resize.
static const int VK_SHADOW_IDLE_RELEASE_MSEC = 30000;

static void VK_ShadowMap_ReleaseIdleResources( void ) {
	const int now = Sys_Milliseconds();
	bool havePointCubes = false;
	for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES && !havePointCubes ; i++ ) {
		havePointCubes = vkShadow.pointCubes[ i ].image != VK_NULL_HANDLE;
	}
	bool haveProjectedTiles = false;
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		havePointCubes = havePointCubes || vkShadow.pointCache[ i ].cube.image != VK_NULL_HANDLE;
		haveProjectedTiles = haveProjectedTiles || vkShadow.projectedCache[ i ].image != VK_NULL_HANDLE;
	}
	// compose tiles go with the projected caches (VK_ShadowMap_DestroyProjectedCaches)
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		haveProjectedTiles = haveProjectedTiles || vkShadow.composeTiles[ i ].image != VK_NULL_HANDLE;
	}
	const bool releasePoint = havePointCubes
			&& now - vkShadow.pointUsedMsec > VK_SHADOW_IDLE_RELEASE_MSEC;
	const bool releaseAtlas = vkShadow.atlasImage != VK_NULL_HANDLE
			&& now - vkShadow.mappedUsedMsec > VK_SHADOW_IDLE_RELEASE_MSEC;
	// the atlas takes the resident tiles with it
	const bool releaseProjected = !releaseAtlas && haveProjectedTiles
			&& now - vkShadow.projectedUsedMsec > VK_SHADOW_IDLE_RELEASE_MSEC;
	if ( !releasePoint && !releaseAtlas && !releaseProjected ) {
		return;
	}
	const double before = VK_ShadowMap_ResidentBytes();
	const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
	if ( waited != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "shadow idle release wait" );
		return;
	}
	if ( releasePoint ) {
		VK_ShadowMap_DestroyPointCubes();
		vkShadow.pointCubeFaceSize = 0;
		vkShadow.pointCubesUsed = 0;
		vkShadow.pointCubesPeakFrame = 0;
		vkShadow.pointCubesPeakRecent[ 0 ] = 0;
		vkShadow.pointCubesPeakRecent[ 1 ] = 0;
	}
	if ( releaseAtlas ) {
		VK_Exec_UpdateShadowAtlasDescriptors( VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE );
		VK_ShadowMap_DestroyAtlas();
	} else if ( releaseProjected ) {
		VK_ShadowMap_DestroyProjectedCaches();
	}
	common->Printf( "Vulkan: released idle shadow memory (%s%s%s): %.1f MiB resident, was %.1f\n",
			releasePoint ? "point cubes" : "",
			releasePoint && ( releaseAtlas || releaseProjected ) ? ", " : "",
			releaseAtlas ? "atlas and projected tiles" : ( releaseProjected ? "projected tiles" : "" ),
			VK_ShadowMap_ResidentBytes() / ( 1024.0 * 1024.0 ),
			before / ( 1024.0 * 1024.0 ) );
}

static void VK_ShadowMap_PublishLiveVramSample( void ) {
	if ( !r_shadowMapAutoBudget.GetBool() ) {
		return;
	}
	// Budget hysteresis only reacts over multiple frames; sampling every 30
	// frames avoids calling vkGetPhysicalDeviceMemoryProperties2 on every frame.
	if ( vkShadow.frameSerial > 1 && ( vkShadow.frameSerial % 30 ) != 0 ) {
		return;
	}
	VkDeviceSize usage = 0, limit = 0, budget = 0;
	bool explicitLimit = false;
	if ( VK_Image_GetDeviceLocalBudget( usage, limit, budget, explicitLimit ) ) {
		R_ShadowMapPublishLiveVramSample(
			static_cast<double>( usage ),
			static_cast<double>( budget ),
			explicitLimit ? static_cast<double>( limit ) : 0.0 );
	}
}

void VK_ShadowMap_BeginFrame( void ) {
	// One per frame recorded, whatever number the renderer gives it: what a
	// resident tile's descriptor sets are aged against
	// (VK_ShadowMap_ProjectedEntryResidentSet).
	vkShadow.frameSerial++;
	if ( vkCtx.device == VK_NULL_HANDLE || VK_GuiExecutor_FrameIsOpen() ) {
		return;
	}
	VK_ShadowMap_PublishLiveVramSample();
	VK_ShadowMap_TrimScratchCubes();
	VK_ShadowMap_TrimComposeTiles();
	VK_ShadowMap_UpdateMomentAtlas();
	// Size cvars change between frames (console, settings menu). Seen here,
	// before anything records, the resize needs no fallback frame.
	if ( vkShadow.atlasImage != VK_NULL_HANDLE && vkShadow.atlasSize != VK_ShadowMap_AtlasSizeValue() ) {
		vkShadow.resizePending = true;
	}
	const int uniformPointSize = VK_ShadowMap_PointSizeValue();
	if ( vkShadow.pointCubeFaceSize != 0 && vkShadow.pointCubeFaceSize != uniformPointSize ) {
		vkShadow.resizePending = true;
	}
	if ( !R_ShadowMapAdaptiveActive() && !vkShadow.resizePending ) {
		// Turning adaptive tiers back off between frames cleans up any
		// heterogeneous cubes so uniform point size is restored cleanly.
		for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
			const vkPointShadowCube_t &cube = vkShadow.pointCache[ i ].cube;
			if ( cube.image != VK_NULL_HANDLE && cube.faceSize != uniformPointSize ) {
				vkShadow.resizePending = true;
				break;
			}
		}
		for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES && !vkShadow.resizePending ; i++ ) {
			const vkPointShadowCube_t &cube = vkShadow.pointCubes[ i ];
			if ( cube.image != VK_NULL_HANDLE && cube.faceSize != uniformPointSize ) {
				vkShadow.resizePending = true;
				break;
			}
		}
	}
	if ( !vkShadow.resizePending ) {
		VK_ShadowMap_ReleaseIdleResources();
		return;
	}
	vkShadow.resizePending = false;
	// No command buffer is recording; idle the frames still in flight, then
	// let the next shadow pass rebuild everything at the new sizes.
	const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
	if ( waited != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "shadow resize idle wait" );
		return;
	}
	VK_Exec_UpdateShadowAtlasDescriptors( VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE );
	VK_ShadowMap_DestroyAtlas();
	VK_ShadowMap_DestroyPointCubes();
	vkShadow.pointCubeFaceSize = 0;
}

void VK_ShadowMap_Shutdown( void ) {
	VK_ShadowGpuTiming_Shutdown();
	R_ShadowMapAdaptiveResetHistory();
	vkShadowProjectedResourcesOkGeneration = -1;
	vkShadowPointResourcesOkGeneration = -1;
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		memset( &vkShadow, 0, sizeof( vkShadow ) );
		return;
	}
	VK_ShadowMap_DestroyAtlas();
	VK_ShadowMap_DestroyPointCubes();
	VK_ShadowMap_DestroyMomentAtlas();
	VK_ShadowMap_DestroyMomentPlaceholder();
	VK_ShadowMap_DestroyBlueNoise();
	if ( vkShadow.compareSampler != VK_NULL_HANDLE ) {
		vkDestroySampler( vkCtx.device, vkShadow.compareSampler, NULL );
	}
	if ( vkShadow.rawSampler != VK_NULL_HANDLE ) {
		vkDestroySampler( vkCtx.device, vkShadow.rawSampler, NULL );
	}
	memset( &vkShadow, 0, sizeof( vkShadow ) );
}

// creates (or resizes on r_shadowMapAtlasSize changes) the depth atlas plus
// the hardware-compare and raw-depth samplers, then points the executor's
// shadow descriptor sets at both. Failure leaves every light on retained
// stencil for the view; publishing both receiver families is atomic.
static const int VK_SHADOW_ATLAS_MIN_SIZE = 2048;

static int VK_ShadowMap_AtlasSizeValue( void ) {
	int wantedSize = idMath::ClampInt( VK_SHADOW_ATLAS_MIN_SIZE, 16384, r_shadowMapAtlasSize.GetInteger() );
	const int maxDim = (int)vkCtx.deviceProperties.limits.maxImageDimension2D;
	if ( maxDim > 0 && wantedSize > maxDim ) {
		wantedSize = maxDim;
	}
	// A size the device could not allocate (16384 squared is a gigabyte of
	// depth) is not asked for again until the video restarts. Half of it
	// may fit, and mapped shadows at a smaller atlas beat none at all.
	if ( vkShadow.atlasFailedSize > 0 && vkShadow.atlasFailedGeneration == tr.videoRestartCount ) {
		while ( wantedSize >= vkShadow.atlasFailedSize && wantedSize > VK_SHADOW_ATLAS_MIN_SIZE ) {
			wantedSize = Max( VK_SHADOW_ATLAS_MIN_SIZE, wantedSize / 2 );
		}
	}
	return wantedSize;
}

// The smallest atlas failed too: nothing is tried again until the video restarts.
static bool VK_ShadowMap_AtlasCreationGaveUp( int wantedSize ) {
	return vkShadow.atlasFailedSize > 0 && vkShadow.atlasFailedGeneration == tr.videoRestartCount
		&& wantedSize >= vkShadow.atlasFailedSize;
}

static bool VK_ShadowMap_EnsureResources( void ) {
	if ( !vkCtx.initialized || vkCtx.shadowDepthFormat == VK_FORMAT_UNDEFINED ) {
		return false;
	}

	const int wantedSize = VK_ShadowMap_AtlasSizeValue();

	if ( vkShadow.atlasImage != VK_NULL_HANDLE &&
			vkShadow.atlasSize == wantedSize &&
			vkShadow.compareSampler != VK_NULL_HANDLE &&
			vkShadow.rawSampler != VK_NULL_HANDLE ) {
		// live resources are proof for the current video generation too
		vkShadowProjectedResourcesOkGeneration = tr.videoRestartCount;
		return true;
	}

	if ( VK_ShadowMap_AtlasCreationGaveUp( wantedSize ) ) {
		return false;
	}

	if ( vkShadow.atlasImage != VK_NULL_HANDLE ) {
		// size change: frames in flight may still reference the old atlas and
		// its descriptor writes; this is a rare cvar path, wait it out. The
		// recording frame may have bound those descriptors too, so a change
		// seen mid-frame is applied at the next frame boundary instead.
		if ( VK_GuiExecutor_FrameIsOpen() ) {
			vkShadow.resizePending = true;
			return false;
		}
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "shadow atlas resize idle wait" );
			return false;
		}
		VK_Exec_UpdateShadowAtlasDescriptors( VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE );
		VK_ShadowMap_DestroyAtlas();
	}

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = vkCtx.shadowDepthFormat;
	ici.extent.width = (uint32_t)wantedSize;
	ici.extent.height = (uint32_t)wantedSize;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
			| VK_IMAGE_USAGE_SAMPLED_BIT
			| VK_IMAGE_USAGE_TRANSFER_SRC_BIT
			| VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;

	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &vkShadow.atlasImage, &vkShadow.atlasAllocation, NULL ) != VK_SUCCESS ) {
		// Every view of every frame used to repeat this allocation and warning.
		vkShadow.atlasFailedSize = wantedSize;
		vkShadow.atlasFailedGeneration = tr.videoRestartCount;
		if ( wantedSize > VK_SHADOW_ATLAS_MIN_SIZE ) {
			common->Warning( "Vulkan: shadow atlas creation failed (%dx%d); trying %dx%d", wantedSize, wantedSize,
				VK_ShadowMap_AtlasSizeValue(), VK_ShadowMap_AtlasSizeValue() );
		} else {
			common->Warning( "Vulkan: shadow atlas creation failed (%dx%d); shadows stay on stencil volumes until the renderer restarts",
				wantedSize, wantedSize );
		}
		vkShadow.atlasImage = VK_NULL_HANDLE;
		return false;
	}

	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = vkShadow.atlasImage;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = vkCtx.shadowDepthFormat;
	ivci.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkShadow.atlasAttachmentView ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow atlas attachment view creation failed" );
		VK_ShadowMap_DestroyAtlas();
		return false;
	}
	// Sampled shadow depth always selects exactly the depth aspect, including
	// when the attachment format also carries stencil.
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkShadow.atlasSampleView ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: shadow atlas sample view creation failed" );
		VK_ShadowMap_DestroyAtlas();
		return false;
	}

	if ( vkShadow.compareSampler == VK_NULL_HANDLE ) {
		// Hardware LEQUAL compare with LINEAR filtering provides 2x2 PCF.
		// Some sampleable depth formats cannot filter linearly, in which case
		// NEAREST comparison remains valid and keeps shadows available.
		VkSamplerCreateInfo sci;
		memset( &sci, 0, sizeof( sci ) );
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		const VkFilter compareFilter =
				vkCtx.shadowDepthFilterLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
		sci.magFilter = compareFilter;
		sci.minFilter = compareFilter;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.compareEnable = VK_TRUE;
		sci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		sci.maxLod = 0.25f;
		if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkShadow.compareSampler ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: shadow compare sampler creation failed" );
			VK_ShadowMap_DestroyAtlas();
			return false;
		}
	}

	if ( vkShadow.rawSampler == VK_NULL_HANDLE ) {
		// Manual comparisons and PCSS blocker search must read native depth
		// without sampler filtering. The image/view is shared with the compare
		// path, but the sampler state is intentionally independent.
		VkSamplerCreateInfo sci;
		memset( &sci, 0, sizeof( sci ) );
		sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		sci.magFilter = VK_FILTER_NEAREST;
		sci.minFilter = VK_FILTER_NEAREST;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.compareEnable = VK_FALSE;
		sci.maxLod = 0.25f;
		if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkShadow.rawSampler ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: shadow raw-depth sampler creation failed" );
			VK_ShadowMap_DestroyAtlas();
			return false;
		}
	}

	if ( !VK_Exec_UpdateShadowAtlasDescriptors( vkShadow.atlasSampleView,
			vkShadow.compareSampler, vkShadow.rawSampler ) ) {
		VK_ShadowMap_DestroyAtlas();
		return false;
	}

	vkShadow.atlasSize = wantedSize;
	vkShadow.atlasLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	// Record projected resource truth for this video generation; the public
	// gate remains conservative until pre-front-end admission exists.
	vkShadowProjectedResourcesOkGeneration = tr.videoRestartCount;
	return true;
}

static int VK_ShadowMap_PointSizeValue( void ) {
	int wantedSize = idMath::ClampInt( 128, 2048, r_shadowMapPointSize.GetInteger() );
	const int maxDim = (int)vkCtx.deviceProperties.limits.maxImageDimensionCube;
	if ( maxDim > 0 && wantedSize > maxDim ) {
		wantedSize = maxDim;
	}
	return wantedSize;
}

static int VK_ShadowMap_PointSizeForLight( const viewLight_t *vLight ) {
	return R_ShadowMapPointFaceSize( vLight, VK_ShadowMap_PointSizeValue() );
}

static bool VK_ShadowMap_EnsurePointConfiguration( void ) {
	const int wantedSize = VK_ShadowMap_PointSizeValue();
	if ( vkShadow.pointCubeFaceSize != 0 && vkShadow.pointCubeFaceSize != wantedSize ) {
		// Scratch and resident cubes share one size contract. A cvar change is
		// rare and may leave descriptors/images in flight, so retire them only
		// after the device becomes idle -- and never under a recording frame,
		// which may already have bound their descriptor sets.
		if ( VK_GuiExecutor_FrameIsOpen() ) {
			vkShadow.resizePending = true;
			return false;
		}
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "point shadow resize idle wait" );
			return false;
		}
		VK_ShadowMap_DestroyPointCubes();
	}
	vkShadow.pointCubeFaceSize = wantedSize;
	return wantedSize > 0;
}

// Creates one scratch or identity-resident point cube at requestedSize (or
// vkShadow.pointCubeFaceSize when omitted). Descriptor sets never change
// identity while the cube keeps its size, and a mismatched size is recreated
// only after strictly more than VK_FRAMES_IN_FLIGHT frames since last use.
static bool VK_ShadowMap_CreatePointCube( vkPointShadowCube_t &cube, const int requestedSize = 0 ) {
	if ( vkShadow.compareSampler == VK_NULL_HANDLE ||
			vkShadow.rawSampler == VK_NULL_HANDLE ||
			!VK_ShadowMap_EnsurePointConfiguration() ) {
		return false;
	}
	const int wantedSize = requestedSize >= 128
		? idMath::ClampInt( 128, vkShadow.pointCubeFaceSize, requestedSize )
		: vkShadow.pointCubeFaceSize;
	if ( cube.image != VK_NULL_HANDLE ) {
		if ( cube.faceSize == wantedSize ) {
			vkShadowPointResourcesOkGeneration = tr.videoRestartCount;
			return true;
		}
		const unsigned int serialAge = vkShadow.frameSerial - cube.lastUsedSerial;
		if ( serialAge <= static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT ) ) {
			return false;
		}
		VK_ShadowMap_DestroyPointCube( cube, true );
	}

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = vkCtx.shadowDepthFormat;
	ici.extent.width = (uint32_t)wantedSize;
	ici.extent.height = (uint32_t)wantedSize;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 6;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	// Transfer in both directions: a resident cube is the source and a scratch
	// cube the destination of the composed copy (VK_ShadowMap_CopyDepthCube),
	// and either pool can supply either role.
	ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
			| VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;

	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &cube.image, &cube.allocation, NULL ) != VK_SUCCESS ) {
		static bool warnedCube = false;
		if ( !warnedCube ) {
			warnedCube = true;
			common->Warning( "Vulkan: point shadow cube creation failed (%dx%d x6)", wantedSize, wantedSize );
		}
		cube.image = VK_NULL_HANDLE;
		return false;
	}

	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = cube.image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
	ivci.format = vkCtx.shadowDepthFormat;
	// Sampled shadow depth always selects exactly the depth aspect, including
	// when the attachment format also carries stencil.
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 6;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &cube.cubeSampleView ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: point shadow cube view creation failed" );
		VK_ShadowMap_DestroyPointCube( cube );
		return false;
	}

	for ( int f = 0 ; f < 6 ; f++ ) {
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();
		ivci.subresourceRange.baseArrayLayer = (uint32_t)f;
		ivci.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &cube.faceViews[ f ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: point shadow cube face view creation failed" );
			VK_ShadowMap_DestroyPointCube( cube );
			return false;
		}
	}
	// The six faces again as one layered attachment, for the caster pipeline
	// that names the face itself. A device without that pipeline, or a view
	// that cannot be made, leaves the cube to the per-face views above.
	cube.layeredView = VK_NULL_HANDLE;
	if ( vkCtx.shaderViewportIndexLayer ) {
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
		ivci.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();
		ivci.subresourceRange.baseArrayLayer = 0;
		ivci.subresourceRange.layerCount = 6;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &cube.layeredView ) != VK_SUCCESS ) {
			cube.layeredView = VK_NULL_HANDLE;
		}
	}

	if ( !VK_Exec_CreateShadowCubeSets( cube.cubeSampleView,
			vkShadow.compareSampler, vkShadow.rawSampler, cube.sets ) ) {
		VK_ShadowMap_DestroyPointCube( cube );
		return false;
	}
	cube.faceSize = wantedSize;
	cube.lastUsedSerial = vkShadow.frameSerial;

	// Record point resource truth; ResourcesKnownGood remains conservative.
	vkShadowPointResourcesOkGeneration = tr.videoRestartCount;
	return true;
}

static bool VK_ShadowMap_EnsurePointCube( int index, const int wantedSize = 0 ) {
	if ( index < 0 || index >= VK_SHADOW_MAX_POINT_CUBES ) {
		return false;
	}
	return VK_ShadowMap_CreatePointCube( vkShadow.pointCubes[ index ], wantedSize );
}

static bool VK_ShadowMap_EnsurePointCacheCube( int index, const int wantedSize = 0 ) {
	if ( index < 0 || index >= VK_SHADOW_MAX_CACHE_SLOTS ) {
		return false;
	}
	return VK_ShadowMap_CreatePointCube(
			vkShadow.pointCache[ index ].cube, wantedSize );
}

/*
====================
Point-light math (ports of the excluded draw_arb2.cpp helpers)
====================
*/

// port of RB_PointShadowMapBuildViewAxis (draw_arb2.cpp:7303): the GL cube
// face view axes. Combined with the GL viewport row mapping (positive-height
// viewport: NDC y=-1 -> texel row 0) these produce the exact GL/Vulkan cube
// face (s,t) layout — the specs share the face selection table.
static void VK_ShadowMap_PointFaceViewAxis( const int cubeFace, idMat3 &axis ) {
	memset( &axis, 0, sizeof( axis ) );

	switch ( cubeFace ) {
	case 0:
		axis[0][0] = 1.0f;
		axis[1][2] = 1.0f;
		axis[2][1] = -1.0f;
		break;
	case 1:
		axis[0][0] = -1.0f;
		axis[1][2] = -1.0f;
		axis[2][1] = -1.0f;
		break;
	case 2:
		axis[0][1] = 1.0f;
		axis[1][0] = -1.0f;
		axis[2][2] = 1.0f;
		break;
	case 3:
		axis[0][1] = -1.0f;
		axis[1][0] = -1.0f;
		axis[2][2] = -1.0f;
		break;
	case 4:
		axis[0][2] = 1.0f;
		axis[1][0] = -1.0f;
		axis[2][1] = -1.0f;
		break;
	default:
		axis[0][2] = -1.0f;
		axis[1][0] = 1.0f;
		axis[2][1] = -1.0f;
		break;
	}
}

// port of RB_PointShadowMapBuildModelViewMatrix (draw_arb2.cpp:7340): the
// world -> face-view matrix through the shared R_SetViewMatrix, a rigid
// transform centered on the light origin (so view-space length == world
// radial distance)
static void VK_ShadowMap_PointFaceViewMatrix( const idVec3 &origin, const int cubeFace, float matrix[ 16 ] ) {
	idMat3 axis;
	VK_ShadowMap_PointFaceViewAxis( cubeFace, axis );
	// Exact algebraic equivalent of R_SetViewMatrix (viewerMatrix * s_flipMatrix)
	// without zeroing a multi-KB viewDef_t or multiplying a 4x4 sparse matrix.
	matrix[ 0 ] = -axis[ 1 ][ 0 ];
	matrix[ 1 ] =  axis[ 2 ][ 0 ];
	matrix[ 2 ] = -axis[ 0 ][ 0 ];
	matrix[ 3 ] = 0.0f;

	matrix[ 4 ] = -axis[ 1 ][ 1 ];
	matrix[ 5 ] =  axis[ 2 ][ 1 ];
	matrix[ 6 ] = -axis[ 0 ][ 1 ];
	matrix[ 7 ] = 0.0f;

	matrix[ 8 ] = -axis[ 1 ][ 2 ];
	matrix[ 9 ] =  axis[ 2 ][ 2 ];
	matrix[ 10 ] = -axis[ 0 ][ 2 ];
	matrix[ 11 ] = 0.0f;

	matrix[ 12 ] =  origin.x * axis[ 1 ][ 0 ] + origin.y * axis[ 1 ][ 1 ] + origin.z * axis[ 1 ][ 2 ];
	matrix[ 13 ] = -( origin.x * axis[ 2 ][ 0 ] + origin.y * axis[ 2 ][ 1 ] + origin.z * axis[ 2 ][ 2 ] );
	matrix[ 14 ] =  origin.x * axis[ 0 ][ 0 ] + origin.y * axis[ 0 ][ 1 ] + origin.z * axis[ 0 ][ 2 ];
	matrix[ 15 ] = 1.0f;
}

/*
====================
Exact static cache + per-view update admission

Only an exact opaque/static signature may satisfy a receiver pass. A stale
entry is never sampled to work around the update budget or subview policy:
those misses use the same-frame stencil volumes when that ownership has a
complete fallback. If any admitted caster is map-only, correctness overrides
the discretionary budget/subview fallback and renders the ownership map.
====================
*/
typedef enum vkShadowScheduleAction_e {
	VK_SHADOW_SCHEDULE_UPDATE = 0,
	VK_SHADOW_SCHEDULE_REUSE,
	VK_SHADOW_SCHEDULE_FALLBACK
} vkShadowScheduleAction_t;

typedef struct vkShadowSchedule_s {
	vkShadowScheduleAction_t	action;
	bool					cacheable;
	int						signature;
	int						cacheEntry;
	vkShadowReceiverPass_t	cachePassKind;
} vkShadowSchedule_t;

static int VK_ShadowMap_LightIndex( const viewLight_t *vLight ) {
	return ( vLight != NULL && vLight->lightDef != NULL )
			? vLight->lightDef->index : -1;
}

static int VK_ShadowMap_HashInt( int hash, const int value ) {
	const unsigned int h = static_cast<unsigned int>( hash );
	const unsigned int v = static_cast<unsigned int>( value );
	return static_cast<int>( ( h ^ v ) * 16777619u );
}

static int VK_ShadowMap_HashFloat( int hash, const float value ) {
	return R_ShadowMapHashFloat( hash, value );
}

static int VK_ShadowMap_HashPointer( int hash, const void *pointer ) {
	const unsigned long long value =
			static_cast<unsigned long long>(
					reinterpret_cast<size_t>( pointer ) );
	hash = VK_ShadowMap_HashInt( hash,
			static_cast<int>( value & 0xffffffffull ) );
	hash = VK_ShadowMap_HashInt( hash,
			static_cast<int>( value >> 32 ) );
	return hash;
}

static int VK_ShadowMap_HashString( int hash, const char *text ) {
	if ( text == NULL ) {
		return VK_ShadowMap_HashInt( hash, 0 );
	}
	for ( const unsigned char *p =
			reinterpret_cast<const unsigned char *>( text ) ; *p ; p++ ) {
		hash = VK_ShadowMap_HashInt( hash,
				static_cast<int>( *p ) );
	}
	return hash;
}

static int VK_ShadowMap_MapNameHash( const viewDef_t *viewDef ) {
	int hash = static_cast<int>( 2166136261u );
	if ( viewDef == NULL || viewDef->renderWorld == NULL ) {
		return VK_ShadowMap_HashInt( hash, 0 );
	}
	return VK_ShadowMap_HashString( hash,
			viewDef->renderWorld->mapName.c_str() );
}

static bool VK_ShadowMap_PointComposeAvailable( void );

// A light whose local casters are all live keeps one resident entry for both
// ownerships: the entry holds static depth, which is the global casters' for
// LOCAL and GLOBAL alike, and the live local casters reach the GLOBAL map
// only through its composed copy. That needs the light to compose. A point
// cube does while r_shadowMapPointCompose is on, a projected tile always.
// The sealed shared stream composes the same passes (allowCacheCompose), so
// the opt-in switch no longer changes which lights share an entry.
static bool VK_ShadowMap_ComposesLocalCasters( const viewLight_t *vLight ) {
	if ( vLight == NULL || vLight->localShadowMapDynamicCasters == NULL ) {
		return false;
	}
	return !R_ClassifyShadowMapLight( vLight ).pointLight
		|| VK_ShadowMap_PointComposeAvailable();
}

static vkShadowReceiverPass_t VK_ShadowMap_CachePassKind(
		const viewLight_t *vLight,
		const vkShadowReceiverPass_t requestedPass ) {
	// LOCAL (global casters) and GLOBAL (global + local casters) own the same
	// resident content while no local caster is drawn into it
	// (R_ShadowMapOwnershipsShareResidentDepth). Canonicalize both identities
	// to GLOBAL then, so that one entry serves both, a LOCAL-filled entry also
	// hits a later GLOBAL-only view, and a character walking into the light
	// does not give the LOCAL map another name.
	if ( vLight != NULL
			&& R_ShadowMapOwnershipsShareResidentDepth(
				vLight->localShadowMapCasters != NULL,
				vLight->localTranslucentShadowMapCasters != NULL,
				vLight->localShadowMapDynamicCasters != NULL,
				VK_ShadowMap_ComposesLocalCasters( vLight ) ) ) {
		return VK_SHADOW_RECEIVER_GLOBAL;
	}
	return requestedPass;
}

static int VK_ShadowMap_BuildPassSignatureForView(
		const viewLight_t *vLight, const viewDef_t *viewDef,
		const vkShadowReceiverPass_t passKind, const bool pointLight,
		const int resourceSize, const int atlasDiv,
		const int cascadeCount ) {
	int hash = static_cast<int>( 2166136261u );
	hash = VK_ShadowMap_HashPointer( hash,
			viewDef != NULL ? viewDef->renderWorld : NULL );
	hash = VK_ShadowMap_HashInt( hash,
			( viewDef != NULL && viewDef->renderWorld != NULL )
				? static_cast<int>(
						viewDef->renderWorld->mapFileCRC ) : 0 );
	hash = VK_ShadowMap_HashInt( hash,
			VK_ShadowMap_MapNameHash( viewDef ) );
	hash = VK_ShadowMap_HashInt( hash,
			VK_ShadowMap_LightIndex( vLight ) );
	hash = VK_ShadowMap_HashInt( hash,
			static_cast<int>( passKind ) );
	const shadowMapLightClassification_t classification =
			R_ClassifyShadowMapLight( vLight );
	hash = VK_ShadowMap_HashInt( hash,
			static_cast<int>( classification.lightClass ) );
	hash = VK_ShadowMap_HashInt( hash, pointLight ? 1 : 0 );
	// Live caster counts do not describe the resident opaque static depth.
	hash = VK_ShadowMap_HashInt( hash,
			vLight != NULL ? vLight->shadowMapTranslucentCasterCount : 0 );
	hash = VK_ShadowMap_HashInt( hash,
			vLight != NULL ? vLight->shadowMapStaticCasterCount : 0 );
	hash = VK_ShadowMap_HashInt( hash,
			vLight != NULL ? vLight->shadowMapCasterSignature : 0 );
	hash = VK_ShadowMap_HashInt( hash, cascadeCount );
	hash = VK_ShadowMap_HashInt( hash,
			r_shadowMapStableAlphaHash.GetBool() ? 1 : 0 );
	// The offsets the casters are drawn with, as OpenGL hashes them:
	// r_shadowMapDebugMode 10 draws with none, and a map cached before the
	// mode was switched kept its offset beside fresh ones drawn without.
	const bool casterOffsetOff = idMath::ClampInt( 0,
			SHADOWMAP_DEBUGMODE_COUNT - 1,
			r_shadowMapDebugMode.GetInteger() )
				== SHADOWMAP_DEBUGMODE_CASTER_OFFSET_OFF;
	hash = VK_ShadowMap_HashFloat( hash,
			casterOffsetOff ? 0.0f : r_shadowMapPolygonFactor.GetFloat() );
	hash = VK_ShadowMap_HashFloat( hash,
			casterOffsetOff ? 0.0f : r_shadowMapPolygonOffset.GetFloat() );
	hash = VK_ShadowMap_HashInt( hash, R_ShadowMapCasterCullingMode() );

	if ( pointLight ) {
		hash = VK_ShadowMap_HashInt( hash, resourceSize );
		// r_shadowMapPointHighPrecision selects between OpenGL's packed
		// RGBA8 and fp16 colour cubes. Vulkan always stores native depth,
		// which quantizes finer than either, so the cvar cannot change this
		// cube's contents and must not partition the cache -- hashing it
		// would discard every resident point map on an inert toggle.
		hash = VK_ShadowMap_HashInt( hash,
				r_shadowMapPointDepthCompare.GetBool() ? 1 : 0 );
		hash = VK_ShadowMap_HashFloat( hash,
				r_shadowMapPointFarScale.GetFloat() );
		hash = VK_ShadowMap_HashFloat( hash,
				R_ShadowMapPointFarDistance( vLight ) );
		if ( vLight != NULL && vLight->lightDef != NULL ) {
			for ( int i = 0 ; i < 3 ; i++ ) {
				hash = VK_ShadowMap_HashFloat( hash,
						vLight->lightDef->parms.lightCenter[ i ] );
			}
		}
	} else {
		hash = VK_ShadowMap_HashInt( hash, resourceSize );
		hash = VK_ShadowMap_HashInt( hash, atlasDiv );
		hash = VK_ShadowMap_HashFloat( hash,
				r_shadowMapProjectionPad.GetFloat() );
		hash = VK_ShadowMap_HashFloat( hash,
				r_shadowMapTexelBiasScale.GetFloat() );
		shadowMapProjectedLightState_t projectedState;
		R_BuildShadowMapProjectedLightState( vLight, viewDef,
				resourceSize, projectedState );
		hash = R_ShadowMapProjectedStateHash( hash, projectedState );
	}

	if ( vLight != NULL ) {
		for ( int i = 0 ; i < 3 ; i++ ) {
			hash = VK_ShadowMap_HashFloat( hash,
					vLight->globalLightOrigin[ i ] );
			hash = VK_ShadowMap_HashFloat( hash,
					vLight->lightRadius[ i ] );
		}
		for ( int planeIndex = 0 ; planeIndex < 4 ; planeIndex++ ) {
			for ( int component = 0 ; component < 4 ; component++ ) {
				hash = VK_ShadowMap_HashFloat( hash,
						vLight->lightProject[ planeIndex ][ component ] );
			}
		}
	}
	return hash;
}

static void VK_ShadowMap_ClearProjectedEntryMetadata(
		vkProjectedShadowCacheEntry_t &entry ) {
	entry.valid = false;
	entry.reserved = false;
	entry.generation = -1;
	entry.renderWorld = NULL;
	entry.lightIndex = -1;
	entry.signature = 0;
	entry.tileSize = 0;
	entry.lastUsedFrame = 0;
	entry.lastUpdatedFrame = 0;
}

static void VK_ShadowMap_ClearPointEntryMetadata(
		vkPointShadowCacheEntry_t &entry ) {
	entry.valid = false;
	entry.reserved = false;
	entry.generation = -1;
	entry.renderWorld = NULL;
	entry.lightIndex = -1;
	entry.signature = 0;
	entry.size = 0;
	entry.lastUsedFrame = 0;
	entry.lastUpdatedFrame = 0;
}

static void VK_ShadowMap_InvalidateLightCaches(
		const idRenderWorldLocal *renderWorld, const int lightIndex ) {
	if ( lightIndex < 0 ) {
		return;
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		vkProjectedShadowCacheEntry_t &projected =
				vkShadow.projectedCache[ i ];
		if ( projected.renderWorld == renderWorld
				&& projected.lightIndex == lightIndex ) {
			VK_ShadowMap_ClearProjectedEntryMetadata( projected );
		}
		vkPointShadowCacheEntry_t &point = vkShadow.pointCache[ i ];
		if ( point.renderWorld == renderWorld
				&& point.lightIndex == lightIndex ) {
			VK_ShadowMap_ClearPointEntryMetadata( point );
		}
	}
}

// Pure lookup for the read-only admission estimate: unlike
// VK_ShadowMap_FindLightHistory it never claims or evicts a slot.
static const vkShadowLightHistory_t *VK_ShadowMap_FindLightHistoryConst(
		const idRenderWorldLocal *renderWorld, const int lightIndex ) {
	if ( renderWorld == NULL || lightIndex < 0 ) {
		return NULL;
	}
	for ( int i = 0 ; i < VK_SHADOW_LIGHT_HISTORY_SLOTS ; i++ ) {
		const vkShadowLightHistory_t &history = vkShadow.lightHistory[ i ];
		if ( history.valid && history.renderWorld == renderWorld
				&& history.lightIndex == lightIndex ) {
			return &history;
		}
	}
	return NULL;
}

static vkShadowLightHistory_t *VK_ShadowMap_FindLightHistory(
		const idRenderWorldLocal *renderWorld, const int lightIndex ) {
	if ( renderWorld == NULL || lightIndex < 0 ) {
		return NULL;
	}
	vkShadowLightHistory_t *oldest = &vkShadow.lightHistory[ 0 ];
	vkShadowLightHistory_t *firstFree = NULL;
	for ( int i = 0 ; i < VK_SHADOW_LIGHT_HISTORY_SLOTS ; i++ ) {
		vkShadowLightHistory_t &history = vkShadow.lightHistory[ i ];
		if ( history.valid && history.renderWorld == renderWorld
				&& history.lightIndex == lightIndex ) {
			return &history;
		}
		if ( !history.valid ) {
			if ( firstFree == NULL ) {
				firstFree = &history;
			}
			continue;
		}
		if ( history.lastTouchedFrame < oldest->lastTouchedFrame ) {
			oldest = &history;
		}
	}
	if ( firstFree != NULL ) {
		oldest = firstFree;
	}
	memset( oldest, 0, sizeof( *oldest ) );
	oldest->valid = true;
	oldest->renderWorld = renderWorld;
	oldest->lightIndex = lightIndex;
	oldest->lastDynamicFrame = -0x3fffffff;
	return oldest;
}

// GL parity (RB_ShadowMapPointComposeAvailable): a point cube composes like a
// projected tile. The resident cube keeps static depth only, and each view
// copies it to a scratch cube and draws the live casters over the copy.
//
// The sealed shared stream shares this schedule and composes the same passes
// from its sealed chains, so the opt-in switch must not change the rule: while
// it did, classic regenerated what it otherwise composed, and the frame moved
// even where the domain declined the view.
static bool VK_ShadowMap_PointComposeAvailable( void ) {
	return r_shadowMapPointCompose.GetBool();
}

static bool VK_ShadowMap_StaticCacheable(
		const viewLight_t *vLight, const viewDef_t *viewDef,
		const vkShadowReceiverPass_t passKind, const bool pointLight,
		const int cascadeCount, const int atlasDiv ) {
	// A moving light has a new map every view, so it is drawn directly.
	if ( R_ShadowMapMovingLightSkipsCache( vLight, backEnd.frameCount ) ) {
		return false;
	}
	const int lightIndex = VK_ShadowMap_LightIndex( vLight );
	const idRenderWorldLocal *renderWorld =
			viewDef != NULL ? viewDef->renderWorld : NULL;
	vkShadowLightHistory_t *history =
			VK_ShadowMap_FindLightHistory( renderWorld, lightIndex );
	const bool haveDynamicCasters = vLight != NULL
			&& ( vLight->shadowMapDynamicCasterCount > 0
				|| vLight->globalShadowMapDynamicCasters != NULL
				|| vLight->localShadowMapDynamicCasters != NULL );
	// GL parity (RB_ShadowMapStaticCacheable): dynamic casters no longer
	// defeat a light's cache. The front end already keeps them out of
	// shadowMapCasterSignature, so the resident entry holds static depth only
	// and this view composes the dynamics over the restored tile or over a
	// copy of the resident cube (vkShadowPassState_t::composeDynamic). A point
	// cube that cannot compose keeps the old rule and regenerates every view.
	//
	// The sealed shared stream consumes these composed passes too: its records
	// permit a composed hit or publication (allowCacheCompose), and its commit
	// draws the sealed static and live chains exactly where this walk would.
	// The rule is therefore the same with the opt-in switch on. It used to
	// regenerate every light with live casters instead, and a regenerated map
	// is not bit-identical to the composed one: an exact LOCAL hit is read in
	// its resident image, through other sampling arithmetic than an atlas
	// tile, so classic pixels moved by a level even where the domain declined.
	const bool dynamicsDefeatCache = haveDynamicCasters
			&& pointLight && !VK_ShadowMap_PointComposeAvailable();
	if ( !r_shadowMapStaticCache.GetBool() || vLight == NULL
			|| renderWorld == NULL || lightIndex < 0
			|| dynamicsDefeatCache
			|| vLight->shadowMapCasterCount <= 0
			|| vLight->shadowMapStaticCasterCount <= 0
			|| vLight->shadowMapTranslucentCasterCount > 0
			|| vLight->globalTranslucentShadowMapCasters != NULL
			|| vLight->localTranslucentShadowMapCasters != NULL ) {
		if ( history != NULL && haveDynamicCasters ) {
			history->lastDynamicFrame = backEnd.frameCount;
			history->lastTouchedFrame = backEnd.frameCount;
			if ( dynamicsDefeatCache ) {
				VK_ShadowMap_InvalidateLightCaches(
						renderWorld, lightIndex );
			}
		}
		return false;
	}

	// Perforated surfaces whose coverage can animate are in the live dynamic
	// chains, never resident depth; the others are static casters like any
	// opaque one (R_ShadowMapCutoutCoverageAnimates).
	// Translucent moment maps still bypass this opaque cache. View-fitted CSM
	// reuse follows the GL gate (RB_ShadowMapStaticCacheable): a resident
	// cascade block must match the current fitted projection. The signature
	// includes that fit, and AllocateProjectedPass restores it with the tiles.
	if ( !pointLight && cascadeCount > 1
			&& !r_shadowMapCacheCSM.GetBool() ) {
		return false;
	}
	(void)atlasDiv;
	if ( passKind == VK_SHADOW_RECEIVER_LOCAL
			&& vLight->globalShadowMapCasters == NULL ) {
		return false;
	}
	if ( passKind == VK_SHADOW_RECEIVER_GLOBAL
			&& vLight->globalShadowMapCasters == NULL
			&& vLight->localShadowMapCasters == NULL ) {
		return false;
	}

	if ( history != NULL ) {
		history->lastTouchedFrame = backEnd.frameCount;
		// Only a cube that cannot compose regenerates while its dynamics are
		// present, so only it must wait out the hysteresis after they leave
		// before spending a resident cube on the light again.
		if ( pointLight && !VK_ShadowMap_PointComposeAvailable()
				&& backEnd.frameCount - history->lastDynamicFrame
					< Max( 0,
							r_shadowMapStaticHysteresisFrames.GetInteger() ) ) {
			return false;
		}
	}
	return true;
}

// Entry records the projected cache may use. r_shadowMapProjectedCacheSize no
// longer counts them: it is the memory bound
// (R_ShadowMapProjectedCacheTexelBudget), and 0 turns the cache off.
static int VK_ShadowMap_ProjectedCacheSlotLimit( void ) {
	return r_shadowMapProjectedCacheSize.GetInteger() > 0
			? Min( SHADOWMAP_PROJECTED_CACHE_MAX_SLOTS, VK_SHADOW_MAX_CACHE_SLOTS )
			: 0;
}

// What a record costs the cache: the texels of one tile of the map its image
// was made for. A cascaded block is four tiles of memory and counts as one, as
// its slot always did (R_ShadowMapProjectedCacheTexelBudget).
static long long VK_ShadowMap_ProjectedEntryTexels(
		const vkProjectedShadowCacheEntry_t &entry ) {
	return entry.image != VK_NULL_HANDLE
			? static_cast<long long>( entry.imageTileSize ) * entry.imageTileSize
			: 0;
}

// The cost of every image the cache holds. A record keeps its image when its
// content is retired, ready for the next map of that size, so the idle ones
// count as well.
static long long VK_ShadowMap_ProjectedCacheTexels( void ) {
	long long texels = 0;
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		texels += VK_ShadowMap_ProjectedEntryTexels(
				vkShadow.projectedCache[ i ] );
	}
	return texels;
}

// The reservation flags are per view, so the record can be one an earlier view
// of this same frame recorded copies with, and frames in flight may still read
// it: retire the image behind the frame fence rather than under that recording.
static void VK_ShadowMap_ReleaseProjectedCacheImage(
		vkProjectedShadowCacheEntry_t &entry ) {
	if ( entry.image != VK_NULL_HANDLE ) {
		// the view goes with the image; the sets stay with the record and
		// name nothing usable until its next image is read in place
		VK_Device_DeferDestroy( entry.image, entry.sampleView, VK_NULL_HANDLE, entry.allocation );
	}
	entry.image = VK_NULL_HANDLE;
	entry.sampleView = VK_NULL_HANDLE;
	entry.allocation = NULL;
	entry.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	entry.blockSize = 0;
	entry.imageTileSize = 0;
	VK_ShadowMap_ClearProjectedEntryMetadata( entry );
}

static double VK_ShadowMap_DepthBytesPerPixel( void );

static double VK_ShadowMap_CubeBytes( const vkPointShadowCube_t &cube ) {
	if ( cube.image == VK_NULL_HANDLE ) {
		return 0.0;
	}
	const int faceSize = cube.faceSize > 0 ? cube.faceSize : vkShadow.pointCubeFaceSize;
	return static_cast<double>( faceSize ) * static_cast<double>( faceSize )
		* VK_ShadowMap_DepthBytesPerPixel() * 6.0;
}

static double VK_ShadowMap_PointCacheResidentBytes( void ) {
	double bytes = 0.0;
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		bytes += VK_ShadowMap_CubeBytes( vkShadow.pointCache[ i ].cube );
	}
	return bytes;
}

static double VK_ShadowMap_ScratchCubeResidentBytes( void ) {
	double bytes = 0.0;
	for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES ; i++ ) {
		bytes += VK_ShadowMap_CubeBytes( vkShadow.pointCubes[ i ] );
	}
	return bytes;
}

// r_shadowMapPointCacheSize within r_shadowMapPointCacheMegs, by the shared
// policy the OpenGL backend sizes its cube cache with.
static int VK_ShadowMap_PointCacheSlotLimit( void ) {
	if ( R_ShadowMapAdaptiveActive() ) {
		// Under adaptive tiers / auto-budgeting, heterogeneous cubes are
		// bounded by actual resident cache bytes inside AllocPointCacheEntry
		// instead of assuming every slot consumes a max-size cube.
		return idMath::ClampInt( 0, VK_SHADOW_MAX_CACHE_SLOTS,
			r_shadowMapPointCacheSize.GetInteger() );
	}
	return R_ShadowMapPointCacheSlotLimit( VK_ShadowMap_PointSizeValue(),
			static_cast<int>( VK_ShadowMap_DepthBytesPerPixel() ),
			VK_SHADOW_MAX_CACHE_SLOTS );
}

// The most scratch cubes a view may hold. A view takes one for each point
// pass that is not read from the resident cache: an uncached map, or the copy a
// cached one composes its live casters over. The cache is bounded by
// r_shadowMapPointCacheMegs and the pool is given the same figure again, with
// the same floor, so that one crowded view cannot take video memory without
// limit: 512 cubes of 512 faces are 3.2 GB, and of 2048 faces 51 GB. A pass
// beyond it fails as an allocation does, and its light keeps its stencil
// shadow.
static int VK_ShadowMap_ScratchCubeLimit( void ) {
	if ( R_ShadowMapAdaptiveActive() ) {
		return VK_SHADOW_MAX_POINT_CUBES;
	}
	const double faceSize = static_cast<double>(
			Max( 1, VK_ShadowMap_PointSizeValue() ) );
	const double cubeBytes = 6.0 * faceSize * faceSize
			* VK_ShadowMap_DepthBytesPerPixel();
	// the figure the cache has, scaled for the cube size as the cache's is
	const double budgetBytes = static_cast<double>(
			R_ShadowMapPointCacheBudgetMegsFor(
				r_shadowMapPointCacheMegs.GetInteger(),
				VK_ShadowMap_PointSizeValue() ) ) * 1048576.0;
	const double affordable = floor( budgetBytes / cubeBytes );
	const int cubes = affordable >= static_cast<double>(
			VK_SHADOW_MAX_POINT_CUBES )
		? VK_SHADOW_MAX_POINT_CUBES : static_cast<int>( affordable );
	return idMath::ClampInt( SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS,
			VK_SHADOW_MAX_POINT_CUBES, cubes );
}

static int VK_ShadowMap_ScratchCubesAllocated( void ) {
	int allocated = 0;
	for ( int i = 0 ; i < VK_SHADOW_MAX_POINT_CUBES ; i++ ) {
		allocated += vkShadow.pointCubes[ i ].image != VK_NULL_HANDLE ? 1 : 0;
	}
	return allocated;
}

// Everything the caches and the history hold for one render world.
static void VK_ShadowMap_ForgetCacheWorld( const idRenderWorldLocal *renderWorld ) {
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		if ( vkShadow.projectedCache[ i ].renderWorld == renderWorld ) {
			VK_ShadowMap_ClearProjectedEntryMetadata(
					vkShadow.projectedCache[ i ] );
		}
		if ( vkShadow.pointCache[ i ].renderWorld == renderWorld ) {
			VK_ShadowMap_ClearPointEntryMetadata(
					vkShadow.pointCache[ i ] );
		}
	}
	for ( int i = 0 ; i < VK_SHADOW_LIGHT_HISTORY_SLOTS ; i++ ) {
		if ( vkShadow.lightHistory[ i ].renderWorld == renderWorld ) {
			memset( &vkShadow.lightHistory[ i ], 0,
					sizeof( vkShadow.lightHistory[ i ] ) );
		}
	}
}

static void VK_ShadowMap_BeginCacheView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || !viewDef->isSubview ) {
		VK_ShadowMap_PublishLiveVramSample();
	}
	const idRenderWorldLocal *renderWorld =
			viewDef != NULL ? viewDef->renderWorld : NULL;
	const unsigned int mapFileCRC =
			renderWorld != NULL ? renderWorld->mapFileCRC : 0;
	const int mapNameHash = VK_ShadowMap_MapNameHash( viewDef );
	const int projectedLimit = VK_ShadowMap_ProjectedCacheSlotLimit();
	const int pointLimit = VK_ShadowMap_PointCacheSlotLimit();
	// two seconds at the default, at any display rate
	const int residentFrames = R_ShadowMapResidentFrames();

	// A view empties what its own world can no longer vouch for: another map
	// in the same world object, or a world not seen before (a freed world's
	// address is reused). It used to empty every world's entries whenever the
	// world differed from the last view's, so a GUI's model window or the
	// editor's preview beside the game left the game no cached map at all:
	// each frame began empty and drew at most its update budget again.
	if ( renderWorld != NULL ) {
		const void *evicted = NULL;
		if ( R_ShadowMapCacheWorldEnter( vkShadow.cacheWorlds, renderWorld,
				mapFileCRC, mapNameHash, backEnd.frameCount, evicted )
				!= SHADOWMAP_CACHE_WORLD_KNOWN ) {
			VK_ShadowMap_ForgetCacheWorld( renderWorld );
			if ( evicted != NULL ) {
				VK_ShadowMap_ForgetCacheWorld(
						static_cast<const idRenderWorldLocal *>( evicted ) );
			}
		}
	}

	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		vkProjectedShadowCacheEntry_t &projected =
				vkShadow.projectedCache[ i ];
		projected.reserved = false;
		if ( i >= projectedLimit
				|| projected.generation != tr.videoRestartCount
				|| ( projected.valid
					&& backEnd.frameCount - projected.lastUsedFrame
						> residentFrames ) ) {
			VK_ShadowMap_ClearProjectedEntryMetadata( projected );
		}

		vkPointShadowCacheEntry_t &point = vkShadow.pointCache[ i ];
		point.reserved = false;
		if ( i >= pointLimit
				|| point.generation != tr.videoRestartCount
				|| ( point.valid
					&& backEnd.frameCount - point.lastUsedFrame
						> residentFrames ) ) {
			VK_ShadowMap_ClearPointEntryMetadata( point );
		}
		// Reclaim VMA point-cache cubemaps once expired, superseded by a
		// tier transition, or above a lowered slot/byte budget, waiting
		// strictly past VK_FRAMES_IN_FLIGHT submitted frames so neither
		// in-flight command buffer still references cube.sets.
		if ( !point.valid && !point.reserved && point.cube.image != VK_NULL_HANDLE ) {
			const unsigned int serialAge = vkShadow.frameSerial - point.lastCubeUsedSerial;
			const int frameAge = backEnd.frameCount - point.lastCubeUsedFrame;
			if ( serialAge > static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT )
					&& ( i >= pointLimit || point.superseded || frameAge > residentFrames ) ) {
				VK_ShadowMap_DestroyPointCube( point.cube, true );
				point.superseded = false;
				point.lastCubeUsedFrame = 0;
				point.lastCubeUsedSerial = 0;
			}
		}
	}
	if ( R_ShadowMapAdaptiveActive() ) {
		const double budgetBytes = static_cast<double>(
			R_ShadowMapEffectivePointCacheBudgetMegs( VK_ShadowMap_PointSizeValue() ) ) * 1048576.0;
		double residentPointBytes = VK_ShadowMap_PointCacheResidentBytes();
		while ( residentPointBytes > budgetBytes ) {
			int bestSlot = -1;
			double bestBytes = 0.0;
			for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
				const vkPointShadowCacheEntry_t &point = vkShadow.pointCache[ i ];
				if ( point.valid || point.reserved || point.cube.image == VK_NULL_HANDLE ) {
					continue;
				}
				const unsigned int serialAge = vkShadow.frameSerial - point.lastCubeUsedSerial;
				if ( serialAge <= static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT ) ) {
					continue;
				}
				const double slotBytes = VK_ShadowMap_CubeBytes( point.cube );
				if ( bestSlot < 0 || slotBytes > bestBytes ) {
					bestSlot = i;
					bestBytes = slotBytes;
				}
			}
			if ( bestSlot < 0 ) {
				break;
			}
			vkPointShadowCacheEntry_t &point = vkShadow.pointCache[ bestSlot ];
			VK_ShadowMap_DestroyPointCube( point.cube, true );
			point.superseded = false;
			point.lastCubeUsedFrame = 0;
			point.lastCubeUsedSerial = 0;
			residentPointBytes -= bestBytes;
		}
	}

	// r_shadowMapProjectedCacheSize and r_shadowMapSize are live and the memory
	// bound follows both. Allocation never exceeds it, so there is only work
	// here after one of them shrank: the images no record is using go first,
	// then the tiles used longest ago.
	const long long budget = R_ShadowMapProjectedCacheTexelBudget();
	long long resident = VK_ShadowMap_ProjectedCacheTexels();
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS && resident > budget ; i++ ) {
		vkProjectedShadowCacheEntry_t &projected =
				vkShadow.projectedCache[ i ];
		if ( !projected.valid ) {
			resident -= VK_ShadowMap_ProjectedEntryTexels( projected );
			VK_ShadowMap_ReleaseProjectedCacheImage( projected );
		}
	}
	while ( resident > budget ) {
		int oldest = -1;
		for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
			const vkProjectedShadowCacheEntry_t &projected =
					vkShadow.projectedCache[ i ];
			if ( projected.image != VK_NULL_HANDLE
					&& ( oldest < 0 || projected.lastUsedFrame
						< vkShadow.projectedCache[ oldest ].lastUsedFrame ) ) {
				oldest = i;
			}
		}
		if ( oldest < 0 ) {
			break;
		}
		resident -= VK_ShadowMap_ProjectedEntryTexels(
				vkShadow.projectedCache[ oldest ] );
		VK_ShadowMap_ReleaseProjectedCacheImage(
				vkShadow.projectedCache[ oldest ] );
	}
}

// blockSize is the resident content's edge: one tile for an ordinary
// projected light, tileSize * atlasDiv for a cached CSM block. The lights of
// a view no longer share one tile size, so every slot is sized for the entry
// it holds: a slot reused at a different block edge retires its image first
// (VK_ShadowMap_ReleaseProjectedCacheImage). One size for the whole cache
// meant a single differently sized light threw every resident tile away.
static bool VK_ShadowMap_EnsureProjectedCacheImage( const int index,
		const int tileSize, const int blockSize ) {
	if ( index < 0 || index >= VK_SHADOW_MAX_CACHE_SLOTS
			|| vkCtx.device == VK_NULL_HANDLE
			|| tileSize <= 0 || blockSize <= 0 ) {
		return false;
	}
	vkProjectedShadowCacheEntry_t &entry =
			vkShadow.projectedCache[ index ];
	if ( entry.image != VK_NULL_HANDLE
			&& entry.blockSize != blockSize ) {
		VK_ShadowMap_ReleaseProjectedCacheImage( entry );
	}
	if ( entry.image != VK_NULL_HANDLE ) {
		// the same block made of other tiles (one tile, or a cascade of
		// half-size ones): the image serves, at the new map's cost
		entry.imageTileSize = tileSize;
		return true;
	}

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = vkCtx.shadowDepthFormat;
	ici.extent.width = (uint32_t)blockSize;
	ici.extent.height = (uint32_t)blockSize;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	// Sampled as well as copied: an exact hit with nothing live to draw over
	// it is read where it lives (VK_ShadowMap_ProjectedEntryResidentSet). It
	// is never an attachment, so it rests in SHADER_READ_ONLY for that.
	ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT
			| VK_IMAGE_USAGE_TRANSFER_DST_BIT
			| VK_IMAGE_USAGE_SAMPLED_BIT;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci,
			&entry.image, &entry.allocation, NULL ) != VK_SUCCESS ) {
		entry.image = VK_NULL_HANDLE;
		entry.allocation = NULL;
		return false;
	}
	// Sampled shadow depth selects exactly the depth aspect. Without the view
	// the tile still serves by copy, as every one did before.
	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = entry.image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = vkCtx.shadowDepthFormat;
	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL,
			&entry.sampleView ) != VK_SUCCESS ) {
		entry.sampleView = VK_NULL_HANDLE;
	}
	entry.imageSerial = ++vkShadow.projectedImageSerial;
	entry.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	entry.blockSize = blockSize;
	entry.imageTileSize = tileSize;
	return true;
}

// A resident projected tile rests in the layout its last use left it in: a
// transfer source after publication or a restore into the atlas, shader
// read-only after being read where it lives. Either holds its content.
static bool VK_ShadowMap_ProjectedEntryHoldsContent(
		const vkProjectedShadowCacheEntry_t &entry ) {
	return entry.image != VK_NULL_HANDLE
		&& ( entry.layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
			|| entry.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
}

static int VK_ShadowMap_FindProjectedCacheEntry(
		const idRenderWorldLocal *renderWorld, const int lightIndex,
		const vkShadowReceiverPass_t passKind, const int signature,
		const int tileSize, const int blockSize ) {
	const int limit = VK_ShadowMap_ProjectedCacheSlotLimit();
	for ( int i = 0 ; i < limit ; i++ ) {
		vkProjectedShadowCacheEntry_t &entry =
				vkShadow.projectedCache[ i ];
		if ( entry.valid && !entry.reserved
				&& entry.generation == tr.videoRestartCount
				&& entry.renderWorld == renderWorld
				&& entry.lightIndex == lightIndex
				&& entry.passKind == passKind
				&& entry.signature == signature
				&& entry.tileSize == tileSize
				&& entry.blockSize == blockSize
				&& VK_ShadowMap_ProjectedEntryHoldsContent( entry ) ) {
			entry.lastUsedFrame = backEnd.frameCount;
			entry.reserved = true;
			return i;
		}
	}
	return -1;
}

static int VK_ShadowMap_FindPointCacheEntry(
		const idRenderWorldLocal *renderWorld, const int lightIndex,
		const vkShadowReceiverPass_t passKind, const int signature,
		const int size ) {
	const int limit = VK_ShadowMap_PointCacheSlotLimit();
	for ( int i = 0 ; i < limit ; i++ ) {
		vkPointShadowCacheEntry_t &entry = vkShadow.pointCache[ i ];
		if ( entry.valid && !entry.reserved
				&& entry.generation == tr.videoRestartCount
				&& entry.renderWorld == renderWorld
				&& entry.lightIndex == lightIndex
				&& entry.passKind == passKind
				&& entry.signature == signature
				&& entry.size == size
				&& entry.cube.image != VK_NULL_HANDLE
				&& entry.cube.layout
					== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {
			entry.lastUsedFrame = backEnd.frameCount;
			entry.lastCubeUsedFrame = backEnd.frameCount;
			entry.lastCubeUsedSerial = vkShadow.frameSerial;
			entry.cube.lastUsedSerial = vkShadow.frameSerial;
			entry.reserved = true;
			return i;
		}
	}
	return -1;
}

// The least recently used resident tile that may be retired, or -1.
static int VK_ShadowMap_OldestEvictableProjectedEntry( const int limit ) {
	int oldest = -1;
	for ( int i = 0 ; i < limit ; i++ ) {
		const vkProjectedShadowCacheEntry_t &entry =
				vkShadow.projectedCache[ i ];
		if ( entry.reserved ) {
			continue;
		}
		if ( !entry.valid ) {
			continue;
		}
		// As for point cubes: a tile sampled this frame or the last belongs
		// to a light still on screen, and evicting it only makes that light
		// miss later in this view and evict the next one in turn. Leave it;
		// the caller renders this pass without publishing it.
		if ( entry.lastUsedFrame >= backEnd.frameCount - 1 ) {
			continue;
		}
		if ( oldest < 0 || entry.lastUsedFrame
				< vkShadow.projectedCache[ oldest ].lastUsedFrame ) {
			oldest = i;
		}
	}
	return oldest;
}

// The cache is bounded by the tile texels it holds, not by a count of entries
// (R_ShadowMapProjectedCacheTexelBudget): the maps of a view differ in size,
// and a crowded view's small ones fit many times over in the memory a few
// full ones take. An idle record that already holds an image for such a map
// is taken as it is. Otherwise room is made for a new image, first from the
// images idle records still hold and then from the maps used longest ago.
static int VK_ShadowMap_AllocProjectedCacheEntry(
		const int tileSize, const int blockSize ) {
	const int limit = VK_ShadowMap_ProjectedCacheSlotLimit();
	const long long budget = R_ShadowMapProjectedCacheTexelBudget();
	if ( limit <= 0 || tileSize <= 0
			|| !R_ShadowMapProjectedCacheAdmits( budget, 0, tileSize ) ) {
		return -1;
	}
	int selected = -1;
	int idle = -1;
	for ( int i = 0 ; i < limit ; i++ ) {
		const vkProjectedShadowCacheEntry_t &entry =
				vkShadow.projectedCache[ i ];
		if ( entry.reserved || entry.valid ) {
			continue;
		}
		if ( entry.image != VK_NULL_HANDLE
				&& entry.blockSize == blockSize
				&& entry.imageTileSize == tileSize ) {
			selected = i;
			break;
		}
		// a bare record first: an idle image stays for a map of its own size
		if ( idle < 0 || ( entry.image == VK_NULL_HANDLE
				&& vkShadow.projectedCache[ idle ].image
					!= VK_NULL_HANDLE ) ) {
			idle = i;
		}
	}
	if ( selected < 0 ) {
		// The record chosen gives up whatever image it holds, so that image
		// does not count against the new one.
		long long resident = VK_ShadowMap_ProjectedCacheTexels();
		if ( idle >= 0 ) {
			resident -= VK_ShadowMap_ProjectedEntryTexels(
					vkShadow.projectedCache[ idle ] );
		}
		// Nothing is given up for a block that would not fit even then: the
		// tiles of lights that left the view stay for their return.
		long long reclaimable = 0;
		for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
			const vkProjectedShadowCacheEntry_t &entry =
					vkShadow.projectedCache[ i ];
			if ( i != idle && !entry.reserved
					&& ( !entry.valid || entry.lastUsedFrame
						< backEnd.frameCount - 1 ) ) {
				reclaimable += VK_ShadowMap_ProjectedEntryTexels( entry );
			}
		}
		if ( !R_ShadowMapProjectedCacheAdmits( budget,
				resident - reclaimable, tileSize ) ) {
			return -1;
		}
		for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS
				&& !R_ShadowMapProjectedCacheAdmits( budget, resident,
						tileSize ) ; i++ ) {
			vkProjectedShadowCacheEntry_t &entry =
					vkShadow.projectedCache[ i ];
			if ( i != idle && !entry.valid && !entry.reserved
					&& entry.image != VK_NULL_HANDLE ) {
				resident -= VK_ShadowMap_ProjectedEntryTexels( entry );
				VK_ShadowMap_ReleaseProjectedCacheImage( entry );
			}
		}
		while ( idle < 0 || !R_ShadowMapProjectedCacheAdmits( budget,
				resident, tileSize ) ) {
			const int oldest =
					VK_ShadowMap_OldestEvictableProjectedEntry( limit );
			if ( oldest < 0 ) {
				// every resident tile belongs to a light on screen
				return -1;
			}
			vkProjectedShadowCacheEntry_t &victim =
					vkShadow.projectedCache[ oldest ];
			if ( victim.blockSize == blockSize
					&& victim.imageTileSize == tileSize ) {
				// its image is the one wanted: the record changes hands
				selected = oldest;
				break;
			}
			resident -= VK_ShadowMap_ProjectedEntryTexels( victim );
			VK_ShadowMap_ReleaseProjectedCacheImage( victim );
			if ( idle < 0 ) {
				idle = oldest;
			}
		}
		if ( selected < 0 ) {
			selected = idle;
		}
	}
	if ( selected < 0
			|| !VK_ShadowMap_EnsureProjectedCacheImage( selected,
					tileSize, blockSize ) ) {
		return -1;
	}
	VK_ShadowMap_ClearProjectedEntryMetadata(
			vkShadow.projectedCache[ selected ] );
	vkShadow.projectedCache[ selected ].blockSize = blockSize;
	vkShadow.projectedCache[ selected ].reserved = true;
	return selected;
}

static int VK_ShadowMap_AllocPointCacheEntry( const int wantedSize = 0 ) {
	const int limit = VK_ShadowMap_PointCacheSlotLimit();
	if ( limit <= 0 ) {
		return -1;
	}
	const int targetSize = wantedSize >= 128
		? idMath::ClampInt( 128, VK_ShadowMap_PointSizeValue(), wantedSize )
		: VK_ShadowMap_PointSizeValue();

	if ( !R_ShadowMapAdaptiveActive() ) {
		int selected = -1;
		for ( int i = 0 ; i < limit ; i++ ) {
			const vkPointShadowCacheEntry_t &entry =
					vkShadow.pointCache[ i ];
			if ( entry.reserved ) {
				continue;
			}
			if ( !entry.valid ) {
				selected = i;
				break;
			}
			// A cube sampled this frame or the last belongs to a light that is
			// still on screen. Lookups and allocations interleave per light, so
			// evicting it makes that light miss later in this same view and evict
			// the next one in turn. Leave it; the caller takes a scratch cube.
			if ( entry.lastUsedFrame >= backEnd.frameCount - 1 ) {
				continue;
			}
			if ( selected < 0 || entry.lastUsedFrame
					< vkShadow.pointCache[ selected ].lastUsedFrame ) {
				selected = i;
			}
		}
		if ( selected < 0
				|| !VK_ShadowMap_EnsurePointCacheCube( selected, targetSize ) ) {
			return -1;
		}
		VK_ShadowMap_ClearPointEntryMetadata(
				vkShadow.pointCache[ selected ] );
		vkShadow.pointCache[ selected ].superseded = false;
		vkShadow.pointCache[ selected ].lastCubeUsedFrame = backEnd.frameCount;
		vkShadow.pointCache[ selected ].lastCubeUsedSerial = vkShadow.frameSerial;
		vkShadow.pointCache[ selected ].cube.lastUsedSerial = vkShadow.frameSerial;
		vkShadow.pointCache[ selected ].reserved = true;
		return selected;
	}

	const double wantedBytes = static_cast<double>( targetSize )
		* static_cast<double>( targetSize )
		* VK_ShadowMap_DepthBytesPerPixel() * 6.0;
	const double budgetBytes = static_cast<double>(
		R_ShadowMapEffectivePointCacheBudgetMegs( VK_ShadowMap_PointSizeValue() ) ) * 1048576.0;
	const double residentBytes = VK_ShadowMap_PointCacheResidentBytes();

	int sameSizeFree = -1;
	int emptyFree = -1;
	int retiredFree = -1;
	int oldestEvictable = -1;
	int activeValidCount = 0;
	for ( int i = 0 ; i < limit ; i++ ) {
		const vkPointShadowCacheEntry_t &entry = vkShadow.pointCache[ i ];
		if ( entry.reserved ) {
			activeValidCount++;
			continue;
		}
		const unsigned int serialAge = vkShadow.frameSerial - entry.lastCubeUsedSerial;
		const bool retiredForResize = serialAge > static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT );
		if ( !entry.valid ) {
			if ( entry.cube.image != VK_NULL_HANDLE && entry.cube.faceSize == targetSize ) {
				if ( sameSizeFree < 0 ) {
					sameSizeFree = i;
				}
			} else if ( entry.cube.image == VK_NULL_HANDLE ) {
				if ( emptyFree < 0 ) {
					emptyFree = i;
				}
			} else if ( retiredForResize && retiredFree < 0 ) {
				retiredFree = i;
			}
			continue;
		}
		activeValidCount++;
		if ( entry.lastUsedFrame >= backEnd.frameCount - 1 ) {
			continue;
		}
		if ( entry.cube.faceSize != targetSize && !retiredForResize ) {
			continue;
		}
		if ( oldestEvictable < 0
				|| entry.lastUsedFrame < vkShadow.pointCache[ oldestEvictable ].lastUsedFrame ) {
			oldestEvictable = i;
		}
	}

	int selected = sameSizeFree;
	if ( selected < 0 && retiredFree >= 0 ) {
		const double existingBytes = VK_ShadowMap_CubeBytes( vkShadow.pointCache[ retiredFree ].cube );
		if ( wantedBytes <= existingBytes
				|| residentBytes - existingBytes + wantedBytes <= budgetBytes
				|| activeValidCount < SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS ) {
			selected = retiredFree;
		}
	}
	if ( selected < 0 && emptyFree >= 0
			&& ( residentBytes + wantedBytes <= budgetBytes
				|| activeValidCount < SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS ) ) {
		selected = emptyFree;
	}
	if ( selected < 0 ) {
		selected = oldestEvictable;
	}
	if ( selected < 0
			|| !VK_ShadowMap_EnsurePointCacheCube( selected, targetSize ) ) {
		return -1;
	}
	VK_ShadowMap_ClearPointEntryMetadata(
			vkShadow.pointCache[ selected ] );
	vkShadow.pointCache[ selected ].superseded = false;
	vkShadow.pointCache[ selected ].lastCubeUsedFrame = backEnd.frameCount;
	vkShadow.pointCache[ selected ].lastCubeUsedSerial = vkShadow.frameSerial;
	vkShadow.pointCache[ selected ].cube.lastUsedSerial = vkShadow.frameSerial;
	vkShadow.pointCache[ selected ].reserved = true;
	return selected;
}

/*
====================
Importance-ordered update admission (RB_ShadowMapBuildUpdateAdmissions)

r_shadowMapMaxUpdatesPerView caps fresh renders per backend view. Spending
that cap in view-light-list order lets an off-screen light behind the camera
consume the budget a large, stale, on-screen one needed, and the loser keeps
a visibly wrong map. Score every candidate first, then admit greedily.

Everything here is read-only: the estimate must not reserve a cache slot, age
a light's history, or invalidate an entry, because the real scheduling walk
runs afterwards and would then see state it did not create.
====================
*/

static const int VK_SHADOW_MAX_ADMITTED_LIGHTS = VK_SHADOW_MAX_LIGHTS;
static int vkShadowAdmittedLightIndexes[ VK_SHADOW_MAX_ADMITTED_LIGHTS ];
static int vkShadowAdmittedLightCount = 0;
static bool vkShadowAdmissionsActive = false;

static bool VK_ShadowMap_UpdateAdmitted( const int lightIndex ) {
	for ( int i = 0 ; i < vkShadowAdmittedLightCount ; i++ ) {
		if ( vkShadowAdmittedLightIndexes[ i ] == lightIndex ) {
			return true;
		}
	}
	return false;
}

// VK_ShadowMap_StaticCacheable without its history and invalidation side
// effects (RB_ShadowMapStaticCacheableReadOnly parity).
static bool VK_ShadowMap_StaticCacheableReadOnly(
		const viewLight_t *vLight, const viewDef_t *viewDef,
		const bool pointLight, const int cascadeCount ) {
	// A moving light has a new map every view, so it is drawn directly.
	if ( R_ShadowMapMovingLightSkipsCache( vLight, backEnd.frameCount ) ) {
		return false;
	}
	const idRenderWorldLocal *renderWorld =
			viewDef != NULL ? viewDef->renderWorld : NULL;
	const int lightIndex = VK_ShadowMap_LightIndex( vLight );
	if ( !r_shadowMapStaticCache.GetBool() || vLight == NULL
			|| renderWorld == NULL || lightIndex < 0
			|| vLight->shadowMapCasterCount <= 0
			|| vLight->shadowMapStaticCasterCount <= 0
			|| vLight->shadowMapTranslucentCasterCount > 0
			|| vLight->globalTranslucentShadowMapCasters != NULL
			|| vLight->localTranslucentShadowMapCasters != NULL ) {
		return false;
	}
	const bool haveDynamicCasters =
			vLight->shadowMapDynamicCasterCount > 0
			|| vLight->globalShadowMapDynamicCasters != NULL
			|| vLight->localShadowMapDynamicCasters != NULL;
	const bool pointRegenerates = pointLight
			&& !VK_ShadowMap_PointComposeAvailable();
	if ( haveDynamicCasters && pointRegenerates ) {
		return false;
	}
	if ( !pointLight && cascadeCount > 1
			&& !r_shadowMapCacheCSM.GetBool() ) {
		return false;
	}
	const vkShadowLightHistory_t *history =
			VK_ShadowMap_FindLightHistoryConst( renderWorld, lightIndex );
	if ( history != NULL && pointRegenerates
			&& backEnd.frameCount - history->lastDynamicFrame
				< Max( 0,
						r_shadowMapStaticHysteresisFrames.GetInteger() ) ) {
		return false;
	}
	return true;
}

static vkShadowSchedule_t VK_ShadowMap_SchedulePass(
		const viewLight_t *vLight, const viewDef_t *viewDef,
		const vkShadowReceiverPass_t requestedPass,
		const bool stencilFallbackAvailable,
		const bool pointLight, const int resourceSize,
		const int atlasDiv, const int cascadeCount ) {
	vkShadowSchedule_t schedule;
	memset( &schedule, 0, sizeof( schedule ) );
	schedule.action = VK_SHADOW_SCHEDULE_UPDATE;
	schedule.cacheEntry = -1;
	schedule.cachePassKind =
			VK_ShadowMap_CachePassKind( vLight, requestedPass );
	schedule.signature = VK_ShadowMap_BuildPassSignatureForView(
			vLight, viewDef, schedule.cachePassKind, pointLight,
			resourceSize, atlasDiv, cascadeCount );
	const int receiverMask =
			requestedPass == VK_SHADOW_RECEIVER_LOCAL
				? SHADOWMAP_RECEIVER_MASK_LOCAL
				: SHADOWMAP_RECEIVER_MASK_GLOBAL;
	const int incompleteStencilMask =
			vLight->shadowMapIncompleteStencilMask |
			( vLight->shadowMapPrelightStencilRequiredMask
				& ~vLight->shadowMapPrelightStencilReadyMask );
	const bool mapRequiredForCorrectness =
			!stencilFallbackAvailable ||
			( incompleteStencilMask & receiverMask ) != 0;
	const int subviewPolicy = idMath::ClampInt( 0, 2,
			r_shadowMapSubviewPolicy.GetInteger() );
	if ( viewDef != NULL && viewDef->isSubview
			&& subviewPolicy >= 2
			&& !mapRequiredForCorrectness ) {
		schedule.action = VK_SHADOW_SCHEDULE_FALLBACK;
		vkShadow.subviewFallbacks++;
		return schedule;
	}
	schedule.cacheable = VK_ShadowMap_StaticCacheable(
			vLight, viewDef, schedule.cachePassKind, pointLight,
			cascadeCount, atlasDiv );
	// A CSM light's resident content is the whole contiguous cascade block,
	// not one tile; ordinary projected lights keep atlasDiv 1 and are
	// unaffected.
	const int projectedBlockSize = resourceSize
			* idMath::ClampInt( 1, 2, atlasDiv );

	const idRenderWorldLocal *renderWorld =
			viewDef != NULL ? viewDef->renderWorld : NULL;
	const int lightIndex = VK_ShadowMap_LightIndex( vLight );
	if ( schedule.cacheable ) {
		schedule.cacheEntry = pointLight
				? VK_ShadowMap_FindPointCacheEntry(
						renderWorld, lightIndex,
						schedule.cachePassKind,
						schedule.signature, resourceSize )
				: VK_ShadowMap_FindProjectedCacheEntry(
						renderWorld, lightIndex,
						schedule.cachePassKind,
						schedule.signature, resourceSize,
						projectedBlockSize );
		if ( schedule.cacheEntry >= 0 ) {
			schedule.action = VK_SHADOW_SCHEDULE_REUSE;
			if ( pointLight ) {
				vkShadow.pointCacheHits++;
			} else {
				vkShadow.projectedCacheHits++;
			}
			return schedule;
		}
	}

	if ( viewDef != NULL && viewDef->isSubview
			&& subviewPolicy >= 1
			&& !mapRequiredForCorrectness ) {
		schedule.action = VK_SHADOW_SCHEDULE_FALLBACK;
		schedule.cacheEntry = -1;
		vkShadow.subviewFallbacks++;
		return schedule;
	}
	// Importance ordering decides WHICH lights spend a limited budget; the
	// running count still decides when it is gone.
	const int updateBudget = r_shadowMapMaxUpdatesPerView.GetInteger();
	const bool admissionDenied = updateBudget > 0
			&& vkShadowAdmissionsActive
			&& !VK_ShadowMap_UpdateAdmitted( lightIndex );
	if ( updateBudget > 0
			&& ( vkShadow.freshUpdates >= updateBudget || admissionDenied )
			&& !mapRequiredForCorrectness ) {
		schedule.action = VK_SHADOW_SCHEDULE_FALLBACK;
		schedule.cacheEntry = -1;
		vkShadow.budgetFallbacks++;
		if ( admissionDenied ) {
			// separable from an exhausted budget: this light lost the
			// ordering, it did not merely arrive late
			vkShadow.admissionDenied++;
		}
		return schedule;
	}

	// The budget counts ownership maps that will actually be rendered, not
	// lights and not exact resident hits.
	vkShadow.freshUpdates++;
	if ( pointLight ) {
		vkShadow.pointFreshUpdates++;
	} else {
		vkShadow.projectedFreshUpdates++;
	}
	if ( schedule.cacheable ) {
		schedule.cacheEntry = pointLight
				? VK_ShadowMap_AllocPointCacheEntry( resourceSize )
				: VK_ShadowMap_AllocProjectedCacheEntry(
						resourceSize, projectedBlockSize );
		// Cache allocation is optional. Failure remains a normal fresh
		// scratch/atlas update and never bypasses shadowing.
	}
	return schedule;
}

static void VK_ShadowMap_CancelScheduledPass(
		const vkShadowSchedule_t &schedule, const bool pointLight ) {
	if ( schedule.cacheEntry >= 0
			&& schedule.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS ) {
		if ( pointLight ) {
			vkShadow.pointCache[ schedule.cacheEntry ].reserved = false;
		} else {
			vkShadow.projectedCache[ schedule.cacheEntry ].reserved = false;
		}
	}

	if ( schedule.action == VK_SHADOW_SCHEDULE_UPDATE ) {
		// Scheduling reserves update admission before allocating the concrete
		// atlas/cube resource. Failed allocation must not consume admission
		// that a later ownership map can still use.
		vkShadow.freshUpdates = Max( 0, vkShadow.freshUpdates - 1 );
		if ( pointLight ) {
			vkShadow.pointFreshUpdates =
					Max( 0, vkShadow.pointFreshUpdates - 1 );
		} else {
			vkShadow.projectedFreshUpdates =
					Max( 0, vkShadow.projectedFreshUpdates - 1 );
		}
	} else if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE ) {
		// A reserved exact hit is only a realized hit after its live
		// descriptor/tile allocation succeeds.
		if ( pointLight ) {
			vkShadow.pointCacheHits =
					Max( 0, vkShadow.pointCacheHits - 1 );
		} else {
			vkShadow.projectedCacheHits =
					Max( 0, vkShadow.projectedCacheHits - 1 );
		}
	}
}

/*
====================
Tile allocator (buddy, reset per view)

The lights of a view no longer share one tile size (the front end sizes each
so the view fits, R_ShadowMapAssignAtlasTiles), and a row scan wastes the
space under a small block that follows a large one. Blocks are instead
power-of-two squares cut from the largest power-of-two square in the atlas:
a free block of the wanted size is taken if there is one, else the next
larger block is split in four. Nothing is freed within a view, so a request
fails only when the blocks already cut leave less area than it needs: any
set of blocks whose areas fit the root is placed, in any order. The front
end counts with the same edges (R_ShadowMapAtlasBlockEdge and RootEdge).
====================
*/
static bool VK_ShadowMap_TakeAtlasBlock( const int level, const int rootEdge,
		int &x, int &y ) {
	if ( level < 0 || level >= VK_SHADOW_ATLAS_LEVELS ) {
		return false;
	}
	if ( vkShadow.atlasFreeCount[ level ] > 0 ) {
		const int last = --vkShadow.atlasFreeCount[ level ];
		x = vkShadow.atlasFreeX[ level ][ last ];
		y = vkShadow.atlasFreeY[ level ][ last ];
		return true;
	}
	if ( level == 0 ) {
		if ( !vkShadow.atlasRootFree ) {
			return false;
		}
		vkShadow.atlasRootFree = false;
		x = 0;
		y = 0;
		return true;
	}
	// split the next larger block: keep its first quarter, free the other three
	if ( !VK_ShadowMap_TakeAtlasBlock( level - 1, rootEdge, x, y ) ) {
		return false;
	}
	const int edge = rootEdge >> level;
	for ( int quarter = 3 ; quarter >= 1 ; quarter-- ) {
		const int slot = vkShadow.atlasFreeCount[ level ]++;
		vkShadow.atlasFreeX[ level ][ slot ] = x + ( quarter & 1 ) * edge;
		vkShadow.atlasFreeY[ level ][ slot ] = y + ( quarter >> 1 ) * edge;
	}
	return true;
}

static bool VK_ShadowMap_AllocTileBlock( const int blockSize,
		int &tileX, int &tileY ) {
	const int rootEdge = R_ShadowMapAtlasRootEdge( vkShadow.atlasSize );
	const int blockEdge = R_ShadowMapAtlasBlockEdge( blockSize, 1 );
	if ( blockSize <= 0 || blockEdge <= 0 || blockEdge > rootEdge ) {
		return false;
	}
	int level = 0;
	while ( ( rootEdge >> level ) > blockEdge ) {
		level++;
	}
	return VK_ShadowMap_TakeAtlasBlock( level, rootEdge, tileX, tileY );
}

// The translucent chains are only populated when the front end admitted the
// moment tier (VK_ShadowMap_TranslucentMomentsAvailable).
static bool VK_ShadowMap_PassHasTranslucentCasters( const viewLight_t *vLight,
		const vkShadowReceiverPass_t receiverPass ) {
	return vLight->globalTranslucentShadowMapCasters != NULL
		|| ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
			&& vLight->localTranslucentShadowMapCasters != NULL );
}

// GL RB_ShadowMapRunPass also maps a pass whose only casters are
// translucent: an empty depth map plus their moments.
static bool VK_ShadowMap_PassHasCasters( const viewLight_t *vLight,
		const vkShadowReceiverPass_t receiverPass ) {
	if ( vLight->globalShadowMapCasters != NULL
			|| vLight->globalShadowMapDynamicCasters != NULL
			|| VK_ShadowMap_PassHasTranslucentCasters( vLight, receiverPass ) ) {
		return true;
	}
	return receiverPass == VK_SHADOW_RECEIVER_GLOBAL
		&& ( vLight->localShadowMapCasters != NULL
			|| vLight->localShadowMapDynamicCasters != NULL );
}

// A receiver ownership's dynamic caster chains, in the same LOCAL/GLOBAL
// split VK_ShadowMap_PassHasCasters uses: LOCAL maps contain global casters,
// GLOBAL maps contain global + local casters.
// The physical edge of a projected light's resident/atlas content: one tile
// for an ordinary projector, the contiguous atlasDiv^2 cascade block for CSM.
static int VK_ShadowMap_ProjectedBlockSize(
		const vkShadowLightState_t &light ) {
	return light.tileSize
			* idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );
}

static bool VK_ShadowMap_PassHasDynamicCasters( const viewLight_t *vLight,
		const vkShadowReceiverPass_t receiverPass ) {
	if ( vLight == NULL ) {
		return false;
	}
	if ( vLight->globalShadowMapDynamicCasters != NULL ) {
		return true;
	}
	return receiverPass == VK_SHADOW_RECEIVER_GLOBAL
		&& vLight->localShadowMapDynamicCasters != NULL;
}

static int VK_ShadowMap_ReceiverMask(
		const vkShadowReceiverPass_t receiverPass ) {
	return receiverPass == VK_SHADOW_RECEIVER_LOCAL
		? SHADOWMAP_RECEIVER_MASK_LOCAL
		: SHADOWMAP_RECEIVER_MASK_GLOBAL;
}

static bool VK_ShadowMap_MapOrHybridOwnershipComplete(
		const viewLight_t *vLight,
		const vkShadowReceiverPass_t receiverPass ) {
	if ( vLight == NULL ) {
		return false;
	}
	const int receiverMask = VK_ShadowMap_ReceiverMask( receiverPass );
	const int incompleteMapMask =
		vLight->shadowMapIncompleteMapMask |
		vLight->shadowMapPrelightMapMissingMask;
	if ( ( incompleteMapMask & receiverMask ) == 0 ) {
		// A complete map needs no stencil supplement, so an independently
		// unavailable prelight volume cannot invalidate it.
		return true;
	}

	// The optimized prelight is one combined volume containing both mapped
	// and map-missing world casters. It cannot be used as a supplement without
	// re-applying mapped casters as hard stencil silhouettes, so force the
	// ownership to the complete-stencil fallback whenever a prelight caster
	// is absent from the map.
	const int hybridIncompleteMask =
		vLight->shadowMapHybridIncompleteMask |
		vLight->shadowMapPrelightMapMissingMask;
	if ( ( hybridIncompleteMask & receiverMask ) != 0 ) {
		if ( vLight->lightDef == NULL ||
				!vLight->lightDef->shadowMapStencilFallbackSticky ) {
			common->DPrintf(
				"shadow map ownership incomplete for lightDef %d pass %s "
				"(map=%d stencil=%d hybrid=%d prelightMissing=%d "
				"globalSupplement=%d localSupplement=%d)\n",
				vLight->lightDef != NULL ? vLight->lightDef->index : -1,
				receiverPass == VK_SHADOW_RECEIVER_LOCAL ? "LOCAL" : "GLOBAL",
				vLight->shadowMapIncompleteMapMask,
				vLight->shadowMapIncompleteStencilMask,
				vLight->shadowMapHybridIncompleteMask,
				vLight->shadowMapPrelightMapMissingMask,
				vLight->globalShadowMapStencilSupplements != NULL ? 1 : 0,
				vLight->localShadowMapStencilSupplements != NULL ? 1 : 0 );
		}
		return false;
	}

	// A partial map is only valid when the frontend actually linked the
	// ownership-specific stencil volumes. LOCAL receivers see global casters;
	// GLOBAL receivers additionally see noSelfShadow/local casters.
	const bool hasSupplement =
		vLight->globalShadowMapStencilSupplements != NULL ||
		( receiverPass == VK_SHADOW_RECEIVER_GLOBAL &&
			vLight->localShadowMapStencilSupplements != NULL );
	if ( !hasSupplement &&
			( vLight->lightDef == NULL ||
				!vLight->lightDef->shadowMapStencilFallbackSticky ) ) {
		common->DPrintf(
			"shadow map ownership has no stencil supplement for lightDef %d "
			"pass %s (map=%d)\n",
			vLight->lightDef != NULL ? vLight->lightDef->index : -1,
			receiverPass == VK_SHADOW_RECEIVER_LOCAL ? "LOCAL" : "GLOBAL",
			incompleteMapMask );
	}
	return hasSupplement;
}

static bool VK_ShadowMap_HasLocalCasters( const viewLight_t *vLight ) {
	return vLight->localShadowMapCasters != NULL
		|| vLight->localShadowMapDynamicCasters != NULL
		|| vLight->localTranslucentShadowMapCasters != NULL;
}

// The set-7 descriptor set that names a resident projected tile for the frame
// being recorded, or NULL when the tile has to be copied into the atlas
// instead. A frame slot's set is rewritten only here, at its first use after
// the record's image changed, and never once this frame has bound it: the
// frame that last recorded with the slot has retired (its fence is waited
// before a frame begins), while a set the commands already recorded name must
// not change under them. The debug overlay addresses the atlas, so it keeps
// the copy. The sealed shared stream binds the resident tile like the classic
// receivers (VK_ClassicInteraction_BuildMappedShadowBlock): an atlas copy of
// the same depth is sampled through other arithmetic and moved pixels of the
// view by a level against classic.
static VkDescriptorSet VK_ShadowMap_ProjectedEntryResidentSet(
		vkProjectedShadowCacheEntry_t &entry ) {
	if ( !r_vkShadowSampleResident.GetBool()
			|| r_shadowMapDebugOverlay.GetBool()
			|| entry.image == VK_NULL_HANDLE
			|| entry.sampleView == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	const int slot = VK_Exec_ActiveFrameSlot();
	if ( slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return VK_NULL_HANDLE;
	}
	if ( entry.sets[ slot ] == VK_NULL_HANDLE
			|| entry.setImageSerial[ slot ] != entry.imageSerial ) {
		if ( entry.sets[ slot ] != VK_NULL_HANDLE
				&& entry.setBoundFrame[ slot ] == vkShadow.frameSerial ) {
			return VK_NULL_HANDLE;
		}
		if ( !VK_Exec_WriteShadowImageSet( entry.sampleView,
				vkShadow.compareSampler, vkShadow.rawSampler,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				entry.sets, slot ) ) {
			return VK_NULL_HANDLE;
		}
		entry.setImageSerial[ slot ] = entry.imageSerial;
	}
	entry.setBoundFrame[ slot ] = vkShadow.frameSerial;
	return entry.sets[ slot ];
}

static bool VK_ShadowMap_EnsureComposeTileImage( vkProjectedComposeTile_t &tile,
		const int blockSize ) {
	if ( vkCtx.device == VK_NULL_HANDLE || vkCtx.shadowDepthFormat == VK_FORMAT_UNDEFINED
			|| blockSize <= 0 ) {
		return false;
	}
	if ( tile.image != VK_NULL_HANDLE && tile.blockSize == blockSize
			&& tile.attachmentView != VK_NULL_HANDLE
			&& tile.sampleView != VK_NULL_HANDLE ) {
		return true;
	}
	if ( tile.image != VK_NULL_HANDLE ) {
		if ( tile.sampleView != VK_NULL_HANDLE ) {
			VK_Device_DeferDestroy( VK_NULL_HANDLE, tile.sampleView, VK_NULL_HANDLE, NULL );
			tile.sampleView = VK_NULL_HANDLE;
		}
		VK_Device_DeferDestroy( tile.image, tile.attachmentView, VK_NULL_HANDLE, tile.allocation );
		tile.image = VK_NULL_HANDLE;
		tile.attachmentView = VK_NULL_HANDLE;
		tile.allocation = NULL;
		tile.layout = VK_IMAGE_LAYOUT_UNDEFINED;
		tile.blockSize = 0;
		tile.seeded = false;
		tile.dirtyRectCount = 0;
	}

	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = vkCtx.shadowDepthFormat;
	ici.extent.width = (uint32_t)blockSize;
	ici.extent.height = (uint32_t)blockSize;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
			| VK_IMAGE_USAGE_TRANSFER_DST_BIT
			| VK_IMAGE_USAGE_SAMPLED_BIT;

	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci,
			&tile.image, &tile.allocation, NULL ) != VK_SUCCESS ) {
		tile.image = VK_NULL_HANDLE;
		tile.allocation = NULL;
		return false;
	}

	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = tile.image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = vkCtx.shadowDepthFormat;
	ivci.subresourceRange.aspectMask = VK_ShadowMap_DepthAspectMask();
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL,
			&tile.attachmentView ) != VK_SUCCESS ) {
		vmaDestroyImage( vkCtx.allocator, tile.image, tile.allocation );
		tile.image = VK_NULL_HANDLE;
		tile.allocation = NULL;
		tile.attachmentView = VK_NULL_HANDLE;
		return false;
	}

	ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL,
			&tile.sampleView ) != VK_SUCCESS ) {
		vkDestroyImageView( vkCtx.device, tile.attachmentView, NULL );
		vmaDestroyImage( vkCtx.allocator, tile.image, tile.allocation );
		tile.image = VK_NULL_HANDLE;
		tile.allocation = NULL;
		tile.attachmentView = VK_NULL_HANDLE;
		tile.sampleView = VK_NULL_HANDLE;
		return false;
	}

	tile.imageSerial = ++vkShadow.composeTileImageSerial;
	tile.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	tile.blockSize = blockSize;
	tile.seeded = false;
	tile.dirtyRectCount = 0;
	return true;
}

static VkDescriptorSet VK_ShadowMap_ComposeTileResidentSet(
		vkProjectedComposeTile_t &tile ) {
	if ( !r_vkShadowComposeDirtyRect.GetBool()
			|| !r_vkShadowSampleResident.GetBool()
			|| r_shadowMapDebugOverlay.GetBool()
			|| tile.image == VK_NULL_HANDLE
			|| tile.sampleView == VK_NULL_HANDLE
			|| tile.attachmentView == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	const int slot = VK_Exec_ActiveFrameSlot();
	if ( slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return VK_NULL_HANDLE;
	}
	if ( tile.sets[ slot ] == VK_NULL_HANDLE
			|| tile.setImageSerial[ slot ] != tile.imageSerial ) {
		if ( tile.sets[ slot ] != VK_NULL_HANDLE
				&& tile.setBoundFrame[ slot ] == vkShadow.frameSerial ) {
			return VK_NULL_HANDLE;
		}
		if ( !VK_Exec_WriteShadowImageSet( tile.sampleView,
				vkShadow.compareSampler, vkShadow.rawSampler,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				tile.sets, slot ) ) {
			return VK_NULL_HANDLE;
		}
		tile.setImageSerial[ slot ] = tile.imageSerial;
	}
	tile.setBoundFrame[ slot ] = vkShadow.frameSerial;
	return tile.sets[ slot ];
}

// Claims a persistent compose tile (1-based slot index) for a cached projected
// pass with live dynamic casters, returning 0 on fallback to the per-view atlas.
static int VK_ShadowMap_ClaimComposeTile( const int cacheEntry,
		const int sourceSignature, const vkShadowReceiverPass_t receiverPass,
		const int blockSize, VkDescriptorSet &outSet ) {
	outSet = VK_NULL_HANDLE;
	if ( !r_vkShadowComposeDirtyRect.GetBool()
			|| !r_vkShadowSampleResident.GetBool()
			|| r_shadowMapDebugOverlay.GetBool()
			|| cacheEntry < 0 || cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS
			|| blockSize <= 0 || blockSize > 4096 ) {
		return 0;
	}
	const vkProjectedShadowCacheEntry_t &cache =
			vkShadow.projectedCache[ cacheEntry ];
	if ( !cache.valid || cache.image == VK_NULL_HANDLE
			|| cache.blockSize != blockSize ) {
		return 0;
	}

	// Pass 1: exact persistent match for this (source image, signature, ownership).
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ i ];
		if ( tile.inUseThisView || tile.image == VK_NULL_HANDLE ) {
			continue;
		}
		if ( tile.cacheEntry == cacheEntry
				&& tile.sourceImageSerial == cache.imageSerial
				&& tile.sourceSignature == sourceSignature
				&& tile.receiverPass == receiverPass
				&& tile.blockSize == blockSize ) {
			VkDescriptorSet set = VK_ShadowMap_ComposeTileResidentSet( tile );
			if ( set == VK_NULL_HANDLE ) {
				return 0;
			}
			tile.inUseThisView = true;
			tile.lastUsedSerial = vkShadow.frameSerial;
			outSet = set;
			return i + 1;
		}
	}

	// Pass 2: reuse an idle tile already sized at blockSize (no reallocation).
	int chosen = -1;
	unsigned int oldestSerial = UINT_MAX;
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		const vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ i ];
		if ( tile.inUseThisView || tile.image == VK_NULL_HANDLE
				|| tile.blockSize != blockSize
				|| tile.lastUsedSerial == vkShadow.frameSerial ) {
			continue;
		}
		if ( chosen < 0 || tile.lastUsedSerial < oldestSerial ) {
			chosen = i;
			oldestSerial = tile.lastUsedSerial;
		}
	}

	// Pass 3: claim an empty slot, or a retired slot whose prior frames finished.
	if ( chosen < 0 ) {
		for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
			const vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ i ];
			if ( tile.inUseThisView ) {
				continue;
			}
			if ( tile.image == VK_NULL_HANDLE ) {
				chosen = i;
				break;
			}
			const unsigned int age = vkShadow.frameSerial - tile.lastUsedSerial;
			if ( age > static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT )
					&& ( chosen < 0 || tile.lastUsedSerial < oldestSerial ) ) {
				chosen = i;
				oldestSerial = tile.lastUsedSerial;
			}
		}
	}
	if ( chosen < 0 ) {
		return 0;
	}

	vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ chosen ];
	if ( !VK_ShadowMap_EnsureComposeTileImage( tile, blockSize ) ) {
		return 0;
	}
	VkDescriptorSet set = VK_ShadowMap_ComposeTileResidentSet( tile );
	if ( set == VK_NULL_HANDLE ) {
		return 0;
	}
	tile.inUseThisView = true;
	tile.seeded = false;
	tile.cacheEntry = cacheEntry;
	tile.sourceImageSerial = cache.imageSerial;
	tile.sourceSignature = sourceSignature;
	tile.receiverPass = receiverPass;
	tile.dirtyRectCount = 0;
	tile.lastUsedSerial = vkShadow.frameSerial;
	outSet = set;
	return chosen + 1;
}

// Every cascade tile uses a negative-height viewport (GL winding parity), so
// tile-local v=0 lands on the tile's bottom image row. The rects address the
// image the receivers sample: the atlas, or a resident block itself, whose
// origin is its own corner.
static void VK_ShadowMap_SetProjectedPassRects( const vkShadowLightState_t &light,
		vkShadowPassState_t &pass, const int tileX, const int tileY,
		const float invMapSize ) {
	pass.tileX = tileX;
	pass.tileY = tileY;
	pass.invMapSize = invMapSize;
	const int atlasDiv = idMath::ClampInt( 1, 2,
			light.projectedState.atlasDiv );
	const int cascadeCount = idMath::ClampInt( 1,
			SHADOWMAP_PROJECTED_MAX_CASCADES,
			light.projectedState.cascadeCount );
	for ( int cascadeIndex = 0 ; cascadeIndex < cascadeCount ; cascadeIndex++ ) {
		const int cascadeX = cascadeIndex % atlasDiv;
		const int cascadeY = cascadeIndex / atlasDiv;
		const int cascadeTileX = tileX + cascadeX * light.tileSize;
		const int cascadeTileY = tileY + cascadeY * light.tileSize;
		pass.atlasRects[ cascadeIndex ][ 0 ] =
				(float)cascadeTileX * invMapSize;
		pass.atlasRects[ cascadeIndex ][ 1 ] =
				(float)( cascadeTileY + light.tileSize ) * invMapSize;
		pass.atlasRects[ cascadeIndex ][ 2 ] =
				(float)( cascadeTileX + light.tileSize ) * invMapSize;
		pass.atlasRects[ cascadeIndex ][ 3 ] =
				(float)cascadeTileY * invMapSize;
	}
}

static bool VK_ShadowMap_AllocateProjectedPass( vkShadowLightState_t &light,
		const vkShadowReceiverPass_t receiverPass,
		const vkShadowSchedule_t &schedule ) {
	if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE ) {
		if ( schedule.cacheEntry < 0
				|| schedule.cacheEntry
					>= VK_SHADOW_MAX_CACHE_SLOTS ) {
			VK_ShadowMap_CancelScheduledPass( schedule, false );
			return false;
		}
		const vkProjectedShadowCacheEntry_t &cache =
				vkShadow.projectedCache[ schedule.cacheEntry ];
		if ( !cache.valid ) {
			VK_ShadowMap_CancelScheduledPass( schedule, false );
			return false;
		}
		light.projectedState = cache.projectedState;
		light.tileSize = cache.tileSize;
	}

	int tileX = 0;
	int tileY = 0;
	const int atlasDiv = idMath::ClampInt( 1, 2,
			light.projectedState.atlasDiv );
	const int blockSize = light.tileSize * atlasDiv;
	// An exact hit with nothing live to draw over it is read where it lives:
	// the receivers bind the entry's own image, the atlas gives up no block
	// and no copy is recorded. A hit that composes still needs its atlas
	// tile, and so does one whose descriptor set cannot be named this frame.
	VkDescriptorSet residentSet = VK_NULL_HANDLE;
	int composeTileSlot = 0;
	if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE
			&& !VK_ShadowMap_PassHasDynamicCasters( light.vLight,
					receiverPass ) ) {
		residentSet = VK_ShadowMap_ProjectedEntryResidentSet(
				vkShadow.projectedCache[ schedule.cacheEntry ] );
	} else if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE ) {
		composeTileSlot = VK_ShadowMap_ClaimComposeTile(
				schedule.cacheEntry, schedule.signature,
				receiverPass, blockSize, residentSet );
	}
	if ( residentSet == VK_NULL_HANDLE
			&& !VK_ShadowMap_AllocTileBlock( blockSize, tileX, tileY ) ) {
		VK_ShadowMap_CancelScheduledPass( schedule, false );
		return false;
	}

	vkShadowPassState_t &pass = light.passes[ receiverPass ];
	memset( &pass, 0, sizeof( pass ) );
	pass.valid = true;
	pass.resourcePass = receiverPass;
	pass.cacheHit =
			schedule.action == VK_SHADOW_SCHEDULE_REUSE;
	pass.cacheUpdate =
			schedule.action == VK_SHADOW_SCHEDULE_UPDATE
			&& schedule.cacheEntry >= 0;
	pass.cacheEntry = schedule.cacheEntry;
	pass.cacheSignature = schedule.signature;
	// Cached projected content is static-only. A pass that publishes or
	// restores such an entry must draw this view's dynamic casters over the
	// tile afterwards; an uncached scratch pass still draws every chain in
	// one go.
	//
	// This can only become true when VK_ShadowMap_StaticCacheable admitted a
	// light that has dynamic casters. The sealed shared stream honours it as
	// well: its commit draws only the sealed static chains into a tile it
	// publishes and the live chains in the compose scope, so no dynamic depth
	// ever reaches an entry later reused as static content.
	pass.composeDynamic = ( pass.cacheHit || pass.cacheUpdate )
			&& VK_ShadowMap_PassHasDynamicCasters( light.vLight,
					receiverPass );
	pass.cubeIndex = -1;
	pass.residentSet = residentSet;
	pass.composeTileSlot = composeTileSlot;
	if ( residentSet != VK_NULL_HANDLE && composeTileSlot == 0 ) {
		vkShadow.residentPasses++;
	}
	VK_ShadowMap_SetProjectedPassRects( light, pass, tileX, tileY,
			residentSet != VK_NULL_HANDLE
				? 1.0f / (float)blockSize : light.invAtlasSize[ 0 ] );
	return true;
}

// The GLOBAL pass of a projected light whose local casters are all live takes
// its static depth from the resident tile the LOCAL pass restores, reads in
// place or publishes in this view, and composes its own live casters over a
// copy of it in an atlas block. Before, it kept a second resident tile with
// the same static depth in it. Returns false when the light is not in that
// state or the atlas has no block left; the caller then schedules the pass on
// its own.
// Claims a persistent compose tile for a GLOBAL pass sharing its LOCAL static
// cache entry so only dirty dynamic-caster rectangles are restored per frame.
static bool VK_ShadowMap_TryShareProjectedComposeTile( vkShadowLightState_t &light,
		const vkShadowPassState_t &owner, const int blockSize ) {
	if ( !owner.cacheHit ) {
		return false;
	}
	VkDescriptorSet composeSet = VK_NULL_HANDLE;
	const int composeTileSlot = VK_ShadowMap_ClaimComposeTile(
			owner.cacheEntry, owner.cacheSignature,
			VK_SHADOW_RECEIVER_GLOBAL, blockSize, composeSet );
	if ( composeTileSlot <= 0 || composeSet == VK_NULL_HANDLE ) {
		return false;
	}
	vkShadowPassState_t &pass = light.passes[ VK_SHADOW_RECEIVER_GLOBAL ];
	memset( &pass, 0, sizeof( pass ) );
	pass.valid = true;
	pass.resourcePass = VK_SHADOW_RECEIVER_GLOBAL;
	pass.sharesStatic = true;
	pass.cacheHit = true;
	pass.cacheEntry = owner.cacheEntry;
	pass.cacheSignature = owner.cacheSignature;
	pass.composeDynamic = true;
	pass.cubeIndex = -1;
	pass.residentSet = composeSet;
	pass.composeTileSlot = composeTileSlot;
	VK_ShadowMap_SetProjectedPassRects( light, pass, 0, 0, 1.0f / (float)blockSize );
	vkShadow.projectedCacheHits++;
	return true;
}

static bool VK_ShadowMap_ShareProjectedStaticTile( vkShadowLightState_t &light ) {
	const vkShadowPassState_t &owner =
			light.passes[ VK_SHADOW_RECEIVER_LOCAL ];
	if ( !VK_ShadowMap_ComposesLocalCasters( light.vLight )
			|| VK_ShadowMap_CachePassKind( light.vLight,
					VK_SHADOW_RECEIVER_LOCAL ) != VK_SHADOW_RECEIVER_GLOBAL
			|| !owner.valid
			|| owner.resourcePass != VK_SHADOW_RECEIVER_LOCAL
			|| !( owner.cacheHit || owner.cacheUpdate )
			|| owner.cacheEntry < 0
			|| owner.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
		return false;
	}
	const int blockSize = VK_ShadowMap_ProjectedBlockSize( light );
	if ( VK_ShadowMap_TryShareProjectedComposeTile( light, owner, blockSize ) ) {
		return true;
	}
	int tileX = 0;
	int tileY = 0;
	if ( !VK_ShadowMap_AllocTileBlock( blockSize, tileX, tileY ) ) {
		return false;
	}
	vkShadowPassState_t &pass = light.passes[ VK_SHADOW_RECEIVER_GLOBAL ];
	memset( &pass, 0, sizeof( pass ) );
	pass.valid = true;
	pass.resourcePass = VK_SHADOW_RECEIVER_GLOBAL;
	pass.sharesStatic = true;
	pass.cacheHit = owner.cacheHit;
	pass.cacheEntry = owner.cacheEntry;
	pass.cacheSignature = owner.cacheSignature;
	pass.composeDynamic = true;
	pass.cubeIndex = -1;
	VK_ShadowMap_SetProjectedPassRects( light, pass, tileX, tileY,
			light.invAtlasSize[ 0 ] );
	if ( pass.cacheHit ) {
		// served from the cache, as it was when it had a tile of its own
		vkShadow.projectedCacheHits++;
	}
	return true;
}

// Claims one scratch point cube for this view at targetSize. Under uniform
// sizing it hands out sequential indices 0..limit-1; under adaptive tiers it
// reuses an unclaimed cube already at targetSize first, then an empty or
// retired slot inside the effective scratch memory budget.
static int VK_ShadowMap_ClaimScratchPointCube( const int targetSize ) {
	const int scratchLimit = VK_ShadowMap_ScratchCubeLimit();
	const int wantedSize = targetSize >= 128
		? idMath::ClampInt( 128, VK_ShadowMap_PointSizeValue(), targetSize )
		: VK_ShadowMap_PointSizeValue();
	if ( !R_ShadowMapAdaptiveActive() ) {
		if ( vkShadow.pointCubesUsed >= scratchLimit
				|| !VK_ShadowMap_EnsurePointCube( vkShadow.pointCubesUsed, wantedSize ) ) {
			return -1;
		}
		const int cubeIndex = vkShadow.pointCubesUsed;
		vkShadow.pointCubeClaimed[ cubeIndex ] = true;
		vkShadow.pointCubes[ cubeIndex ].lastUsedSerial = vkShadow.frameSerial;
		vkShadow.pointCubesUsed++;
		return cubeIndex;
	}

	const double wantedBytes = static_cast<double>( wantedSize )
		* static_cast<double>( wantedSize )
		* VK_ShadowMap_DepthBytesPerPixel() * 6.0;
	const double budgetBytes = static_cast<double>(
		R_ShadowMapEffectivePointCacheBudgetMegs( VK_ShadowMap_PointSizeValue() ) ) * 1048576.0;
	const double residentBytes = VK_ShadowMap_ScratchCubeResidentBytes();

	int sameSizeSlot = -1;
	int emptySlot = -1;
	int retiredSlot = -1;
	for ( int i = 0 ; i < scratchLimit ; i++ ) {
		if ( vkShadow.pointCubeClaimed[ i ] ) {
			continue;
		}
		const vkPointShadowCube_t &cube = vkShadow.pointCubes[ i ];
		if ( cube.image != VK_NULL_HANDLE && cube.faceSize == wantedSize ) {
			sameSizeSlot = i;
			break;
		}
		if ( cube.image == VK_NULL_HANDLE ) {
			if ( emptySlot < 0 ) {
				emptySlot = i;
			}
		} else {
			const unsigned int serialAge = vkShadow.frameSerial - cube.lastUsedSerial;
			if ( serialAge > static_cast<unsigned int>( VK_FRAMES_IN_FLIGHT ) && retiredSlot < 0 ) {
				retiredSlot = i;
			}
		}
	}

	int chosen = sameSizeSlot;
	if ( chosen < 0 && emptySlot >= 0
			&& ( residentBytes + wantedBytes <= budgetBytes
				|| vkShadow.pointCubesUsed < SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS ) ) {
		chosen = emptySlot;
	}
	if ( chosen < 0 && retiredSlot >= 0 ) {
		const double existingBytes = VK_ShadowMap_CubeBytes( vkShadow.pointCubes[ retiredSlot ] );
		if ( wantedBytes <= existingBytes
				|| residentBytes - existingBytes + wantedBytes <= budgetBytes
				|| vkShadow.pointCubesUsed < SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS ) {
			chosen = retiredSlot;
		}
	}
	if ( chosen < 0 || !VK_ShadowMap_EnsurePointCube( chosen, wantedSize ) ) {
		return -1;
	}
	vkShadow.pointCubeClaimed[ chosen ] = true;
	vkShadow.pointCubes[ chosen ].lastUsedSerial = vkShadow.frameSerial;
	vkShadow.pointCubesUsed++;
	return chosen;
}

// The composed target of a cached point pass with live casters: a scratch cube
// that receives this view's copy of the entry's static depth and then the
// dynamic chains. The pass names both cubes from here on, cacheEntry as its
// static source and cubeIndex as what the receivers sample.
static bool VK_ShadowMap_ClaimPointComposeTarget( vkShadowPassState_t &pass,
		const int frameSlot, const int targetSize ) {
	const int cubeIndex = VK_ShadowMap_ClaimScratchPointCube( targetSize );
	if ( cubeIndex < 0 ) {
		return false;
	}
	const VkDescriptorSet pointSet =
			vkShadow.pointCubes[ cubeIndex ].sets[ frameSlot ];
	if ( pointSet == VK_NULL_HANDLE ) {
		return false;
	}
	pass.composeDynamic = true;
	pass.cubeIndex = cubeIndex;
	pass.pointSet = pointSet;
	return true;
}

// The scratch cube a composed point pass draws its live casters into and its
// receivers sample, or NULL for any other pass.
static vkPointShadowCube_t *VK_ShadowMap_PointComposeTarget(
		const vkShadowPassState_t &pass ) {
	if ( !pass.composeDynamic || pass.cubeIndex < 0
			|| pass.cubeIndex >= VK_SHADOW_MAX_POINT_CUBES ) {
		return NULL;
	}
	vkPointShadowCube_t *cube = &vkShadow.pointCubes[ pass.cubeIndex ];
	return cube->image != VK_NULL_HANDLE ? cube : NULL;
}

static bool VK_ShadowMap_AllocatePointPass( vkShadowLightState_t &light,
		const vkShadowReceiverPass_t receiverPass,
		const vkShadowSchedule_t &schedule,
		const int pointSize ) {
	vkShadowPassState_t &pass = light.passes[ receiverPass ];
	memset( &pass, 0, sizeof( pass ) );
	pass.cacheEntry = -1;
	pass.cubeIndex = -1;
	const int frameSlot = VK_Exec_ActiveFrameSlot();
	if ( frameSlot < 0 || frameSlot >= VK_FRAMES_IN_FLIGHT ) {
		VK_ShadowMap_CancelScheduledPass( schedule, true );
		return false;
	}
	// Cached point content is static-only whenever the light composes, so a
	// pass that restores or publishes an entry owes this view's dynamic
	// casters a draw over a copy of it. VK_ShadowMap_StaticCacheable admits a
	// point light with dynamic casters only while this holds; the sealed
	// shared stream composes such a pass from its own chains.
	const bool composeDynamic = VK_ShadowMap_PointComposeAvailable()
			&& VK_ShadowMap_PassHasDynamicCasters( light.vLight,
					receiverPass );

	if ( schedule.action == VK_SHADOW_SCHEDULE_REUSE ) {
		if ( schedule.cacheEntry < 0
				|| schedule.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
			VK_ShadowMap_CancelScheduledPass( schedule, true );
			return false;
		}
		vkPointShadowCacheEntry_t &cache =
				vkShadow.pointCache[ schedule.cacheEntry ];
		const VkDescriptorSet pointSet = cache.cube.sets[ frameSlot ];
		if ( !cache.valid || pointSet == VK_NULL_HANDLE ) {
			VK_ShadowMap_CancelScheduledPass( schedule, true );
			return false;
		}
		cache.cube.lastUsedSerial = vkShadow.frameSerial;
		pass.valid = true;
		pass.resourcePass = receiverPass;
		pass.cacheHit = true;
		pass.cacheEntry = schedule.cacheEntry;
		pass.cacheSignature = schedule.signature;
		pass.pointSet = pointSet;
		// The copy is face for face, so the scratch compose target must match
		// the resident cube's exact face size.
		if ( composeDynamic
				&& ( cache.size != cache.cube.faceSize
					|| !VK_ShadowMap_ClaimPointComposeTarget( pass,
							frameSlot, cache.size ) ) ) {
			memset( &pass, 0, sizeof( pass ) );
			pass.cacheEntry = -1;
			pass.cubeIndex = -1;
			VK_ShadowMap_CancelScheduledPass( schedule, true );
			return false;
		}
		light.tileSize = cache.size;
		light.pointFar = cache.pointFar;
		for ( int i = 0 ; i < 3 ; i++ ) {
			light.pointLightOrigin[ i ] = cache.lightOrigin[ i ];
		}
		return true;
	}

	if ( schedule.cacheEntry >= 0 ) {
		vkPointShadowCacheEntry_t &cache =
				vkShadow.pointCache[ schedule.cacheEntry ];
		const VkDescriptorSet pointSet = cache.cube.sets[ frameSlot ];
		if ( pointSet != VK_NULL_HANDLE ) {
			cache.cube.lastUsedSerial = vkShadow.frameSerial;
			pass.valid = true;
			pass.resourcePass = receiverPass;
			pass.cacheUpdate = true;
			pass.cacheEntry = schedule.cacheEntry;
			pass.cacheSignature = schedule.signature;
			pass.pointSet = pointSet;
			light.tileSize = cache.cube.faceSize > 0 ? cache.cube.faceSize : pointSize;
			if ( !composeDynamic
					|| VK_ShadowMap_ClaimPointComposeTarget( pass,
							frameSlot, light.tileSize ) ) {
				return true;
			}
			// No scratch cube is left for the composed copy, so none is left
			// for an uncached render of this pass either.
			memset( &pass, 0, sizeof( pass ) );
			pass.cacheEntry = -1;
			pass.cubeIndex = -1;
			VK_ShadowMap_CancelScheduledPass( schedule, true );
			return false;
		}
		cache.reserved = false;
	}

	const int cubeIndex = VK_ShadowMap_ClaimScratchPointCube( pointSize );
	if ( cubeIndex < 0 ) {
		VK_ShadowMap_CancelScheduledPass( schedule, true );
		return false;
	}
	const VkDescriptorSet pointSet =
			vkShadow.pointCubes[ cubeIndex ].sets[ frameSlot ];
	if ( pointSet == VK_NULL_HANDLE ) {
		VK_ShadowMap_CancelScheduledPass( schedule, true );
		return false;
	}
	pass.valid = true;
	pass.resourcePass = receiverPass;
	pass.cacheSignature = schedule.signature;
	pass.cubeIndex = cubeIndex;
	pass.pointSet = pointSet;
	light.tileSize = vkShadow.pointCubes[ cubeIndex ].faceSize > 0
		? vkShadow.pointCubes[ cubeIndex ].faceSize : pointSize;
	return true;
}

// The GLOBAL pass of a point light whose local casters are all live takes
// its static depth from the resident cube the LOCAL pass has just restored or
// is about to publish, and composes its own live casters over a copy. Before,
// it kept a second resident cube with the same static depth in it and rendered
// that again whenever the first was rendered. Returns false when the light is
// not in that state or no scratch cube is left; the caller then schedules the
// pass on its own.
static bool VK_ShadowMap_SharePointStaticCube( vkShadowLightState_t &light ) {
	const vkShadowPassState_t &owner =
			light.passes[ VK_SHADOW_RECEIVER_LOCAL ];
	if ( !VK_ShadowMap_ComposesLocalCasters( light.vLight )
			|| VK_ShadowMap_CachePassKind( light.vLight,
					VK_SHADOW_RECEIVER_LOCAL ) != VK_SHADOW_RECEIVER_GLOBAL
			|| !owner.valid
			|| owner.resourcePass != VK_SHADOW_RECEIVER_LOCAL
			|| !( owner.cacheHit || owner.cacheUpdate )
			|| owner.cacheEntry < 0
			|| owner.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS
			// the copy is face for face
			|| light.tileSize < 128
			|| light.tileSize != vkShadow.pointCache[ owner.cacheEntry ].cube.faceSize ) {
		return false;
	}
	const int frameSlot = VK_Exec_ActiveFrameSlot();
	if ( frameSlot < 0 || frameSlot >= VK_FRAMES_IN_FLIGHT ) {
		return false;
	}
	vkShadowPassState_t &pass = light.passes[ VK_SHADOW_RECEIVER_GLOBAL ];
	memset( &pass, 0, sizeof( pass ) );
	pass.valid = true;
	pass.resourcePass = VK_SHADOW_RECEIVER_GLOBAL;
	pass.sharesStatic = true;
	pass.cacheHit = owner.cacheHit;
	pass.cacheEntry = owner.cacheEntry;
	pass.cacheSignature = owner.cacheSignature;
	pass.cubeIndex = -1;
	if ( !VK_ShadowMap_ClaimPointComposeTarget( pass, frameSlot, light.tileSize ) ) {
		memset( &pass, 0, sizeof( pass ) );
		pass.cacheEntry = -1;
		pass.cubeIndex = -1;
		return false;
	}
	if ( pass.cacheHit ) {
		// served from the cache, as it was when it had a cube of its own
		vkShadow.pointCacheHits++;
	}
	return true;
}

static void VK_ShadowMap_AliasPass( vkShadowLightState_t &light,
		const vkShadowReceiverPass_t receiverPass,
		const vkShadowReceiverPass_t resourcePass ) {
	light.passes[ receiverPass ] = light.passes[ resourcePass ];
	light.passes[ receiverPass ].resourcePass = resourcePass;
}

// One shelf-packing attempt of this view's moment blocks with every depth
// block scaled by 1 / 2^shift. A projected block mirrors its depth block; a
// point block is a 3x2 grid of face tiles. Returns the requests that did not
// fit; commit records the placements and receiver mappings.
static int VK_ShadowMap_PackMomentBlocks( const int shift, const bool commit ) {
	const int atlas = vkShadow.momentAtlasSize;
	const float invMoment = 1.0f / (float)atlas;
	int nextX = 0;
	int nextY = 0;
	int rowHeight = 0;
	int dropped = 0;
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid || light.vLight == NULL ) {
			continue;
		}
		const int atlasDiv = light.pointLight ? 1
			: idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
			vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid || pass.resourcePass != receiverPass
					|| !VK_ShadowMap_PassHasTranslucentCasters( light.vLight, receiverPass ) ) {
				continue;
			}
			const int tile = Max( 1, light.tileSize >> shift );
			const int width = light.pointLight ? 3 * tile : tile * atlasDiv;
			const int height = light.pointLight ? 2 * tile : tile * atlasDiv;
			if ( nextX + width > atlas ) {
				nextX = 0;
				nextY += rowHeight;
				rowHeight = 0;
			}
			if ( width > atlas || nextY + height > atlas ) {
				dropped++;
				continue;
			}
			if ( commit ) {
				pass.momentValid = true;
				pass.momentX = nextX;
				pass.momentY = nextY;
				pass.momentTile = tile;
				if ( light.pointLight ) {
					pass.momentAtlas[ 0 ] = (float)nextX * invMoment;
					pass.momentAtlas[ 1 ] = (float)nextY * invMoment;
					pass.momentAtlas[ 2 ] = (float)tile * invMoment;
				} else {
					// momentUV = depthUV * k + b maps the depth block onto this
					// one; both draw with the same viewport convention.
					const float scale = (float)tile / (float)Max( 1, light.tileSize );
					// depthUV addresses the image the receivers sample: the
					// atlas, or the pass's own resident block (origin 0)
					const int depthEdge = pass.residentSet != VK_NULL_HANDLE
						? light.tileSize * atlasDiv : vkShadow.atlasSize;
					pass.momentAtlas[ 0 ] = scale * (float)depthEdge * invMoment;
					pass.momentAtlas[ 1 ] = ( (float)nextX - (float)pass.tileX * scale ) * invMoment;
					pass.momentAtlas[ 2 ] = ( (float)nextY - (float)pass.tileY * scale ) * invMoment;
				}
				pass.momentAtlas[ 3 ] = invMoment;
			}
			nextX += width;
			rowHeight = Max( rowHeight, height );
		}
	}
	return dropped;
}

// Places every translucent ownership's moment block at the largest scale
// (1, 1/2, 1/4 or 1/8 of its depth block) at which all of them fit. A
// request that does not fit even at 1/8 casts no translucent shadow this
// view; a light whose map failed outright never gets here.
static void VK_ShadowMap_AllocateMomentBlocks( void ) {
	vkShadow.momentPasses = 0;
	vkShadow.momentShift = 0;
	vkShadow.momentDropped = 0;
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			vkShadowPassState_t &pass = vkShadow.lights[ i ].passes[ passIndex ];
			pass.momentValid = false;
			memset( pass.momentAtlas, 0, sizeof( pass.momentAtlas ) );
		}
	}
	if ( vkShadow.momentAtlasSize <= 0 || vkShadow.atlasSize <= 0 ) {
		return;
	}

	int shift = 0;
	while ( shift < 3 && VK_ShadowMap_PackMomentBlocks( shift, false ) > 0 ) {
		shift++;
	}
	vkShadow.momentDropped = VK_ShadowMap_PackMomentBlocks( shift, true );
	vkShadow.momentShift = shift;

	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		vkShadowLightState_t &light = vkShadow.lights[ i ];
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid ) {
				continue;
			}
			if ( pass.resourcePass != (vkShadowReceiverPass_t)passIndex ) {
				// An aliased ownership shares its resource pass's moments.
				const vkShadowPassState_t &resource = light.passes[ pass.resourcePass ];
				pass.momentValid = resource.momentValid;
				pass.momentX = resource.momentX;
				pass.momentY = resource.momentY;
				pass.momentTile = resource.momentTile;
				memcpy( pass.momentAtlas, resource.momentAtlas, sizeof( pass.momentAtlas ) );
			} else if ( pass.momentValid ) {
				vkShadow.momentPasses++;
			}
		}
	}
	if ( vkShadow.momentDropped > 0 ) {
		common->DPrintf( "Vulkan: %d translucent shadow moment block(s) did not fit the %d moment atlas\n",
				vkShadow.momentDropped, vkShadow.momentAtlasSize );
	}
}

// Approximate resident shadow GPU memory (RB_ShadowMapResidentBytes
// parity): the atlas, every created resident projected image, and every
// created cube. The cost was otherwise invisible, and only a vid_restart
// ever reclaimed it.
static double VK_ShadowMap_DepthBytesPerPixel( void ) {
	switch ( vkCtx.shadowDepthFormat ) {
	case VK_FORMAT_D16_UNORM:
		return 2.0;
	case VK_FORMAT_D24_UNORM_S8_UINT:
	case VK_FORMAT_X8_D24_UNORM_PACK32:
	case VK_FORMAT_D32_SFLOAT:
		return 4.0;
	case VK_FORMAT_D32_SFLOAT_S8_UINT:
		return 8.0;
	default:
		return 4.0;
	}
}

static double VK_ShadowMap_ResidentBytes( void ) {
	const double bytesPerPixel = VK_ShadowMap_DepthBytesPerPixel();
	double bytes = 0.0;
	if ( vkShadow.atlasImage != VK_NULL_HANDLE ) {
		bytes += (double)vkShadow.atlasSize * (double)vkShadow.atlasSize
				* bytesPerPixel;
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_CACHE_SLOTS ; i++ ) {
		const vkProjectedShadowCacheEntry_t &projected =
				vkShadow.projectedCache[ i ];
		if ( projected.image != VK_NULL_HANDLE ) {
			bytes += (double)projected.blockSize
					* (double)projected.blockSize * bytesPerPixel;
		}
		bytes += VK_ShadowMap_CubeBytes( vkShadow.pointCache[ i ].cube );
	}
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		const vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ i ];
		if ( tile.image != VK_NULL_HANDLE ) {
			bytes += (double)tile.blockSize * (double)tile.blockSize * bytesPerPixel;
		}
	}
	bytes += VK_ShadowMap_ScratchCubeResidentBytes();
	return bytes;
}

// r_shadowMapReport 2: one line per admitted light, naming the decision each
// receiver ownership reached. The view-level counters say how much happened;
// this says which light it happened to.
static void VK_ShadowMap_ReportViewLights( void ) {
	if ( r_shadowMapReport.GetInteger() < 2 ) {
		return;
	}
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		const vkShadowLightState_t &light = vkShadow.lights[ i ];
		const viewLight_t *vLight = light.vLight;
		if ( vLight == NULL ) {
			continue;
		}
		const shadowMapLightClassification_t classification =
				R_ClassifyShadowMapLight( vLight );
		const char *outcome[ VK_SHADOW_RECEIVER_PASS_COUNT ];
		for ( int passIndex = 0 ;
				passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid ) {
				const bool receivers = passIndex == VK_SHADOW_RECEIVER_LOCAL
					? vLight->localInteractions != NULL
					: ( vLight->globalInteractions != NULL
						|| ( r_shadowMapTranslucentReceivers.GetBool()
							&& vLight->translucentInteractions != NULL ) );
				// This is map preparation, before the receiver decides whether
				// stencil is usable. Do not report a stencil draw for an unused
				// ownership or for an unresolved resource failure.
				outcome[ passIndex ] = receivers ? "unmapped" : "unused";
			} else if ( pass.resourcePass
					!= (vkShadowReceiverPass_t)passIndex ) {
				outcome[ passIndex ] = "alias";
			} else if ( pass.sharesStatic ) {
				// the LOCAL pass's cube, resident or just published
				outcome[ passIndex ] = pass.cacheHit
						? "reuse+compose+shared" : "shared+compose";
			} else if ( pass.cacheHit ) {
				outcome[ passIndex ] = pass.composeDynamic
						? "reuse+compose" : "reuse";
			} else if ( pass.cacheUpdate ) {
				outcome[ passIndex ] = pass.composeDynamic
						? "publish+compose" : "publish";
			} else {
				outcome[ passIndex ] = "scratch";
			}
		}
		// how a fresh GLOBAL map got the LOCAL one's depth, if it did
		const vkShadowPassState_t &globalPass =
				light.passes[ VK_SHADOW_RECEIVER_GLOBAL ];
		const char *seed = !globalPass.valid ? "none"
				: ( globalPass.unionLocalDepth ? "union"
					: ( globalPass.copiedLocalDepth ? "copy" : "none" ) );
		common->Printf(
				"SM pass light[%d] '%s' class=%s type=%s csm=%d cascades=%d atlasDiv=%d tile=%d LOCAL=%s GLOBAL=%s casters(static=%d dynamic=%d alpha=%d) receivers(local=%d global=%d translucent=%d) seed=%s\n",
				vLight->lightDef != NULL ? vLight->lightDef->index : -1,
				vLight->lightShader != NULL
						? vLight->lightShader->GetName() : "<null>",
				R_ShadowMapLightClassName( classification.lightClass ),
				light.pointLight ? "point" : "projected",
				classification.csmEnabled ? 1 : 0,
				light.pointLight ? 1 : light.projectedState.cascadeCount,
				light.pointLight ? 1 : light.projectedState.atlasDiv,
				light.tileSize,
				outcome[ VK_SHADOW_RECEIVER_LOCAL ],
				outcome[ VK_SHADOW_RECEIVER_GLOBAL ],
				vLight->shadowMapStaticCasterCount,
				vLight->shadowMapDynamicCasterCount,
				vLight->shadowMapAlphaCasterCount,
				vLight->localInteractions != NULL ? 1 : 0,
				vLight->globalInteractions != NULL ? 1 : 0,
				vLight->translucentInteractions != NULL ? 1 : 0,
				seed );
	}
}

static void VK_ShadowMap_ReportViewCache( const viewDef_t *viewDef ) {
	if ( r_shadowMapReport.GetInteger() < 1 ) {
		return;
	}
	const int interval =
			Max( 1, r_shadowMapReportInterval.GetInteger() );
	if ( backEnd.frameCount % interval != 0 ) {
		return;
	}
	int projectedSlots = 0;
	int pointSlots = 0;
	const int projectedLimit =
			VK_ShadowMap_ProjectedCacheSlotLimit();
	const int pointLimit = VK_ShadowMap_PointCacheSlotLimit();
	for ( int i = 0 ; i < projectedLimit ; i++ ) {
		projectedSlots +=
				( vkShadow.projectedCache[ i ].valid
					|| vkShadow.projectedCache[ i ].reserved )
				? 1 : 0;
	}
	for ( int i = 0 ; i < pointLimit ; i++ ) {
		pointSlots += ( vkShadow.pointCache[ i ].valid
				|| vkShadow.pointCache[ i ].reserved ) ? 1 : 0;
	}
	// the projected cache against its bound, in full-size maps
	const double fullTileTexels = static_cast<double>(
			R_ShadowMapProjectedCacheTexelBudgetFor( 1,
					r_shadowMapSize.GetInteger() ) );
	common->Printf(
			"Vulkan shadow cache: view=%s exact=%d/%d projected/point fresh=%d/%d composed=%d inPlace=%d fallback=%d budget (%d admission)/%d subview tiles=%d/%d pointFaces=%d resident=%.1fMB slots=%d/%d projected %d/%d point projectedTiles=%.2f/%.0f scratchCubes=%d/%d casterFaces=%d/%d culled/tested casterDraws=%d casterIndexes=%d cubeScopes=%d cpuMs=%.3f/%.3f prepare/render\n",
			( viewDef != NULL && viewDef->isSubview )
				? "subview" : "main",
			vkShadow.projectedCacheHits,
			vkShadow.pointCacheHits,
			vkShadow.projectedFreshUpdates,
			vkShadow.pointFreshUpdates,
			vkShadow.composePasses,
			vkShadow.residentPasses,
			vkShadow.budgetFallbacks,
			vkShadow.admissionDenied,
			vkShadow.subviewFallbacks,
			vkShadow.atlasTilesRendered,
			vkShadow.atlasTilesAllocated,
			vkShadow.pointFacesRendered,
			VK_ShadowMap_ResidentBytes() / ( 1024.0 * 1024.0 ),
			projectedSlots, projectedLimit,
			pointSlots, pointLimit,
			static_cast<double>( VK_ShadowMap_ProjectedCacheTexels() )
				/ fullTileTexels,
			static_cast<double>( R_ShadowMapProjectedCacheTexelBudget() )
				/ fullTileTexels,
			VK_ShadowMap_ScratchCubesAllocated(),
			VK_ShadowMap_ScratchCubeLimit(),
			vkShadow.pointCasterFaceCulled, vkShadow.pointCasterFaceTests,
			vkShadow.casterDraws, vkShadow.casterIndexes,
			vkShadow.pointCubeScopes,
			vkShadow.cpuPrepareMs, vkShadow.cpuRenderMs );
	if ( r_shadowMapReport.GetInteger() >= 2 && vkShadow.composeFullTexels > 0 ) {
		const double savedPct = 100.0 * ( 1.0 - (double)vkShadow.composeDirtyRestoreTexels / (double)vkShadow.composeFullTexels );
		common->Printf( "Vulkan shadow compose dirty-rect: restoredTexels=%llu fullTexels=%llu saved=%.1f%%\n",
			(unsigned long long)vkShadow.composeDirtyRestoreTexels,
			(unsigned long long)vkShadow.composeFullTexels,
			savedPct );
	}
	if ( R_ShadowMapAdaptiveActive() || r_shadowMapDistanceFade.GetFloat() > 0.0f ) {
		const shadowMapAdaptiveViewStats_t adaptiveStats = R_ShadowMapAdaptiveGetViewStats();
		common->Printf(
			"Vulkan shadow adaptive: enabled=%d autoBudget=%d pointTiers(128=%d 256=%d 512=%d 1024=%d 2048=%d) transitions=%d faded=%d occupancy=%.1f%% pressure=%.2f budgetMB=%d\n",
			adaptiveStats.adaptiveEnabled ? 1 : 0,
			adaptiveStats.autoBudgetEnabled ? 1 : 0,
			adaptiveStats.tierCounts[ 0 ],
			adaptiveStats.tierCounts[ 1 ],
			adaptiveStats.tierCounts[ 2 ],
			adaptiveStats.tierCounts[ 3 ],
			adaptiveStats.tierCounts[ 4 ],
			adaptiveStats.tierTransitions,
			adaptiveStats.fadedOutLights,
			adaptiveStats.vramOccupancy * 100.0f,
			adaptiveStats.vramPressureBias,
			adaptiveStats.effectiveBudgetMegs );
	}
	// GPU shadow-pass timings. The numbers are what resolved during this
	// view, so they lag the work by a frame or more -- the same lagged
	// attribution the OpenGL shadow stats carry.
	const vkShadowGpuTimingReport_t &timing = VK_ShadowGpuTiming_Report();
	if ( r_shadowMapGpuTimerQueries.GetBool()
			|| r_shadowMapGpuSyncTimings.GetBool() ) {
		if ( !timing.available ) {
			common->Printf(
					"Vulkan shadow timings: unavailable"
					" (device reports no usable graphics timestamps)\n" );
		} else {
			common->Printf(
					"Vulkan shadow timings: gpu%s=%.2f/%d pending=%d dropped=%d"
					" map=%.2f/%d reuse=%.2f/%d\n",
					timing.synchronized ? "Sync" : "Query",
					timing.totalMilliseconds,
					timing.samples,
					timing.pending,
					timing.dropped,
					timing.phaseMilliseconds[ VK_SHADOW_TIMING_MAP_RENDER ],
					timing.phaseSamples[ VK_SHADOW_TIMING_MAP_RENDER ],
					timing.phaseMilliseconds[ VK_SHADOW_TIMING_CACHE_REUSE ],
					timing.phaseSamples[ VK_SHADOW_TIMING_CACHE_REUSE ] );
		}
	}
	if ( r_shadowMapPointHighPrecision.GetBool() ) {
		common->Printf(
				"Vulkan shadow storage: r_shadowMapPointHighPrecision is"
				" OpenGL-only; point cubes always store native depth\n" );
	}
	VK_ShadowMap_ReportViewLights();
}

// A resident entry matching this signature exists, without reserving it.
static const vkProjectedShadowCacheEntry_t *VK_ShadowMap_PeekProjectedCacheEntry(
		const idRenderWorldLocal *renderWorld, const int lightIndex,
		const vkShadowReceiverPass_t passKind, const int signature,
		const int tileSize, const int blockSize ) {
	const int limit = VK_ShadowMap_ProjectedCacheSlotLimit();
	for ( int i = 0 ; i < limit ; i++ ) {
		const vkProjectedShadowCacheEntry_t &entry =
				vkShadow.projectedCache[ i ];
		if ( entry.valid && !entry.reserved
				&& entry.generation == tr.videoRestartCount
				&& entry.renderWorld == renderWorld
				&& entry.lightIndex == lightIndex
				&& entry.passKind == passKind
				&& entry.signature == signature
				&& entry.tileSize == tileSize
				&& entry.blockSize == blockSize
				&& entry.image != VK_NULL_HANDLE ) {
			return &entry;
		}
	}
	return NULL;
}

static const vkPointShadowCacheEntry_t *VK_ShadowMap_PeekPointCacheEntry(
		const idRenderWorldLocal *renderWorld, const int lightIndex,
		const vkShadowReceiverPass_t passKind, const int signature,
		const int size ) {
	const int limit = VK_ShadowMap_PointCacheSlotLimit();
	for ( int i = 0 ; i < limit ; i++ ) {
		const vkPointShadowCacheEntry_t &entry =
				vkShadow.pointCache[ i ];
		if ( entry.valid && !entry.reserved
				&& entry.generation == tr.videoRestartCount
				&& entry.renderWorld == renderWorld
				&& entry.lightIndex == lightIndex
				&& entry.passKind == passKind
				&& entry.signature == signature
				&& entry.size == size
				&& entry.cube.image != VK_NULL_HANDLE ) {
			return &entry;
		}
	}
	return NULL;
}

// Fresh ownership renders this light would need, and how stale its newest
// resident content is. Returns false when the light needs no fresh update.
static bool VK_ShadowMap_EstimateUpdateCost( const viewLight_t *vLight,
		const viewDef_t *viewDef, int &cost, int &staleness ) {
	cost = 0;
	staleness = 64;
	if ( vLight == NULL || vLight->lightShader == NULL
			|| vLight->lightShader->IsFogLight()
			|| vLight->lightShader->IsBlendLight()
			|| vLight->lightShader->IsAmbientLight()
			|| !vLight->lightShader->LightCastsShadows() ) {
		return false;
	}
	if ( vLight->lightDef != NULL
			&& ( vLight->lightDef->parms.noShadows
				|| vLight->lightDef->parms.noDynamicShadows ) ) {
		return false;
	}
	const int lightIndex = VK_ShadowMap_LightIndex( vLight );
	const idRenderWorldLocal *renderWorld =
			viewDef != NULL ? viewDef->renderWorld : NULL;
	if ( lightIndex < 0 || renderWorld == NULL ) {
		return false;
	}

	const shadowMapLightClassification_t classification =
			R_ClassifyShadowMapLight( vLight );
	const bool pointLight = classification.pointLight;
	if ( pointLight && !r_shadowMapPointLights.GetBool() ) {
		return false;
	}
	const bool hasTranslucentReceivers =
			r_shadowMapTranslucentReceivers.GetBool()
			&& vLight->translucentInteractions != NULL;
	const bool passNeeded[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
		vLight->localInteractions != NULL,
		vLight->globalInteractions != NULL || hasTranslucentReceivers
	};

	int resourceSize = 0;
	int atlasDiv = 1;
	int cascadeCount = 1;
	if ( pointLight ) {
		resourceSize = VK_ShadowMap_PointSizeForLight( vLight );
	} else {
		atlasDiv = idMath::ClampInt( 1, 2, classification.atlasDiv );
		// The atlas is created lazily by the first light that needs it, so
		// on the first view of a generation there is nothing to measure
		// against yet. Fall back to the configured edge; the scheduling
		// walk clamps against the real one either way.
		const int atlasEdge = vkShadow.atlasSize > 0 ? vkShadow.atlasSize
				: idMath::ClampInt( 2048, 16384,
						r_shadowMapAtlasSize.GetInteger() );
		resourceSize = R_ShadowMapProjectedTileSize( vLight, atlasDiv,
				atlasEdge );
		if ( resourceSize <= 0 ) {
			return false;
		}
		cascadeCount = idMath::ClampInt( 1,
				SHADOWMAP_PROJECTED_MAX_CASCADES,
				classification.cascadeCount );
	}
	const bool cacheable = VK_ShadowMap_StaticCacheableReadOnly(
			vLight, viewDef, pointLight, cascadeCount );
	const int blockSize = resourceSize * atlasDiv;

	int newestUpdatedFrame = -1;
	for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
			passIndex++ ) {
		const vkShadowReceiverPass_t receiverPass =
				(vkShadowReceiverPass_t)passIndex;
		if ( !passNeeded[ passIndex ]
				|| !VK_ShadowMap_PassHasCasters( vLight, receiverPass ) ) {
			continue;
		}
		// A GLOBAL map with no local casters aliases the LOCAL one and costs
		// nothing extra, exactly as the scheduling walk decides.
		if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
				&& !VK_ShadowMap_HasLocalCasters( vLight )
				&& passNeeded[ VK_SHADOW_RECEIVER_LOCAL ]
				&& VK_ShadowMap_PassHasCasters( vLight,
						VK_SHADOW_RECEIVER_LOCAL ) ) {
			continue;
		}
		// Nor does one that shares the LOCAL pass's resident cube
		// (VK_ShadowMap_SharePointStaticCube): the static render is that
		// pass's, and it was counted above.
		if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL && cacheable
				&& VK_ShadowMap_ComposesLocalCasters( vLight )
				&& VK_ShadowMap_CachePassKind( vLight,
						VK_SHADOW_RECEIVER_LOCAL ) == VK_SHADOW_RECEIVER_GLOBAL
				&& passNeeded[ VK_SHADOW_RECEIVER_LOCAL ]
				&& VK_ShadowMap_PassHasCasters( vLight,
						VK_SHADOW_RECEIVER_LOCAL ) ) {
			continue;
		}
		const vkShadowReceiverPass_t cachePass =
				VK_ShadowMap_CachePassKind( vLight, receiverPass );
		const int signature =
				VK_ShadowMap_BuildPassSignatureForView( vLight, viewDef,
						cachePass, pointLight, resourceSize, atlasDiv,
						cascadeCount );
		if ( cacheable ) {
			if ( pointLight ) {
				const vkPointShadowCacheEntry_t *entry =
						VK_ShadowMap_PeekPointCacheEntry( renderWorld,
								lightIndex, cachePass, signature,
								resourceSize );
				if ( entry != NULL ) {
					newestUpdatedFrame = Max( newestUpdatedFrame,
							entry->lastUpdatedFrame );
					continue;
				}
			} else {
				const vkProjectedShadowCacheEntry_t *entry =
						VK_ShadowMap_PeekProjectedCacheEntry( renderWorld,
								lightIndex, cachePass, signature,
								resourceSize, blockSize );
				if ( entry != NULL ) {
					newestUpdatedFrame = Max( newestUpdatedFrame,
							entry->lastUpdatedFrame );
					continue;
				}
			}
		}
		cost++;
	}

	staleness = newestUpdatedFrame < 0 ? 64
			: idMath::ClampInt( 0, 64, backEnd.frameCount - newestUpdatedFrame );
	return cost > 0;
}

static void VK_ShadowMap_BuildUpdateAdmissions( const viewDef_t *viewDef ) {
	vkShadowAdmissionsActive = false;
	vkShadowAdmittedLightCount = 0;
	const int updateBudget = r_shadowMapMaxUpdatesPerView.GetInteger();
	if ( updateBudget <= 0 || viewDef == NULL
			|| viewDef->viewLights == NULL ) {
		return;
	}
	if ( viewDef->isSubview
			&& idMath::ClampInt( 0, 2,
					r_shadowMapSubviewPolicy.GetInteger() ) > 0 ) {
		// the subview policy already forbids fresh renders
		return;
	}

	struct vkShadowAdmissionCandidate_t {
		int	lightIndex;
		int	cost;
		int	score;
	};
	vkShadowAdmissionCandidate_t candidates[ VK_SHADOW_MAX_ADMITTED_LIGHTS ];
	int candidateCount = 0;
	int totalCost = 0;
	for ( const viewLight_t *vLight = viewDef->viewLights ;
			vLight != NULL
				&& candidateCount < VK_SHADOW_MAX_ADMITTED_LIGHTS ;
			vLight = vLight->next ) {
		int cost = 0;
		int staleness = 0;
		if ( !VK_ShadowMap_EstimateUpdateCost( vLight, viewDef, cost,
				staleness ) ) {
			continue;
		}
		const idScreenRect &rect = vLight->scissorRect;
		const int scissorArea = rect.IsEmpty() ? 0
				: ( rect.x2 + 1 - rect.x1 ) * ( rect.y2 + 1 - rect.y1 );
		// Screen coverage, how wrong the resident content already is, and
		// whether the camera stands inside the light. The GL score adds the
		// modern planner's fairness boost; that planner stays dormant under
		// Vulkan, so the remaining terms carry the ordering.
		candidates[ candidateCount ].lightIndex =
				VK_ShadowMap_LightIndex( vLight );
		candidates[ candidateCount ].cost = cost;
		candidates[ candidateCount ].score = scissorArea / 32
				+ staleness * 512
				+ ( vLight->viewInsideLight ? 8192 : 0 );
		candidateCount++;
		totalCost += cost;
	}
	if ( candidateCount == 0 || totalCost <= updateBudget ) {
		// everything fits; first-come order is already correct
		return;
	}

	// insertion sort by (score desc, lightIndex asc); counts are small
	for ( int i = 1 ; i < candidateCount ; i++ ) {
		const vkShadowAdmissionCandidate_t key = candidates[ i ];
		int j = i - 1;
		while ( j >= 0
				&& ( candidates[ j ].score < key.score
					|| ( candidates[ j ].score == key.score
						&& candidates[ j ].lightIndex
							> key.lightIndex ) ) ) {
			candidates[ j + 1 ] = candidates[ j ];
			j--;
		}
		candidates[ j + 1 ] = key;
	}

	int remaining = updateBudget;
	for ( int i = 0 ; i < candidateCount && remaining > 0 ; i++ ) {
		// A two-pass light must be able to fill its cache with a budget of one.
		// Admit the first candidate for partial progress; SchedulePass enforces
		// the per-pass limit and can finish the other ownership on a later view.
		if ( candidates[ i ].cost > remaining && vkShadowAdmittedLightCount > 0 ) {
			continue;
		}
		vkShadowAdmittedLightIndexes[ vkShadowAdmittedLightCount++ ] =
				candidates[ i ].lightIndex;
		remaining = Max( 0, remaining - candidates[ i ].cost );
	}
	vkShadowAdmissionsActive = true;
}

/*
====================
VK_ShadowMap_PrepareViewLights

CPU phase: the RB_ShadowMapLightSupportReason-equivalent gate (r_useShadowMap
&& r_shadows, not fog/blend/ambient/noShadows, casts shadows, has receivers
and casters), then per class: POINT lights (classification.pointLight, gated
on r_shadowMapPointLights like the GL support reason) claim a cube from the
per-view pool; PROJECTED/PARALLEL lights build the projected state via the
shared front-end helpers and take a contiguous cascade block.
====================
*/
int VK_ShadowMap_PrepareViewLights( const viewDef_t *viewDef,
		const bool stencilFallbackAvailable ) {
	vkShadow.numLights = 0;
	vkShadow.preparedView = viewDef;
	vkShadow.preparedFrame = backEnd.frameCount;
	VK_ShadowMap_ResetAtlasBlocks();
	vkShadow.pointCubesPeakFrame = Max( vkShadow.pointCubesPeakFrame,
			vkShadow.pointCubesUsed );
	vkShadow.pointCubesUsed = 0;
	memset( vkShadow.pointCubeClaimed, 0, sizeof( vkShadow.pointCubeClaimed ) );
	for ( int i = 0 ; i < VK_SHADOW_MAX_COMPOSE_TILES ; i++ ) {
		vkShadow.composeTiles[ i ].inUseThisView = false;
	}
	vkShadow.composeDirtyRestoreTexels = 0;
	vkShadow.composeFullTexels = 0;
	vkShadow.freshUpdates = 0;
	vkShadow.projectedCacheHits = 0;
	vkShadow.pointCacheHits = 0;
	vkShadow.projectedFreshUpdates = 0;
	vkShadow.pointFreshUpdates = 0;
	vkShadow.composePasses = 0;
	vkShadow.residentPasses = 0;
	vkShadow.admissionDenied = 0;
	vkShadow.atlasTilesRendered = 0;
	vkShadow.atlasTilesAllocated = 0;
	vkShadow.pointFacesRendered = 0;
	vkShadow.pointCasterFaceTests = 0;
	vkShadow.pointCasterFaceCulled = 0;
	vkShadow.budgetFallbacks = 0;
	vkShadow.subviewFallbacks = 0;
	vkShadow.momentPasses = 0;
	vkShadow.momentDropped = 0;
	vkShadow.pointCubeScopes = 0;
	vkShadow.casterDraws = 0;
	vkShadow.casterIndexes = 0;
	vkShadow.cpuPrepareMs = 0.0;
	vkShadow.cpuRenderMs = 0.0;
	vkShadowCpuTimer prepareTimer( vkShadow.cpuPrepareMs );

	if ( viewDef == NULL || !r_useShadowMap.GetBool() || !r_shadows.GetBool() ) {
		return 0;
	}
	if ( !vkCtx.initialized ) {
		return 0;
	}
	VK_ShadowMap_BeginCacheView( viewDef );
	// Decide which lights a limited r_shadowMapMaxUpdatesPerView should
	// spend on before any of them can claim it in list order.
	VK_ShadowMap_BuildUpdateAdmissions( viewDef );

	int prepared = 0;
	bool resourcesChecked = false;
	bool resourcesOk = false;

	// Correctness-required ownership maps go first. An optional map always has
	// a complete stencil result and may fall back to it; it must never consume
	// the bounded light table, atlas, or cube pool before a later ownership
	// whose stencil representation is incomplete or unavailable. A light with
	// a mixture of required and optional ownerships maps only the required
	// ownership this view; its optional ownership deliberately uses stencil.
	for ( int correctnessPhase = 0 ; correctnessPhase < 2 ;
			correctnessPhase++ ) {
		const bool requiredPhase = correctnessPhase == 0;
		for ( const viewLight_t *vLight = viewDef->viewLights ; vLight ;
				vLight = vLight->next ) {
		if ( vLight->lightShader == NULL || vLight->lightShader->IsFogLight() || vLight->lightShader->IsBlendLight() ) {
			continue;
		}
		// policy gate (RB_ShadowMapLightPolicySupportReason)
		if ( vLight->lightDef != NULL
				&& ( vLight->lightDef->parms.noShadows || vLight->lightDef->parms.noDynamicShadows ) ) {
			continue;
		}
		if ( vLight->lightShader->IsAmbientLight() || !vLight->lightShader->LightCastsShadows() ) {
			continue;
		}
		if ( vLight->shadowMapFade >= 0.999f && r_shadowMapDebugMode.GetInteger() == 0 ) {
			continue;
		}
		const bool hasTranslucentReceivers =
			r_shadowMapTranslucentReceivers.GetBool()
			&& vLight->translucentInteractions != NULL;
		if ( vLight->globalInteractions == NULL && vLight->localInteractions == NULL
				&& !hasTranslucentReceivers ) {
			continue;
		}

		const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );
		// Point maps disabled by policy (r_shadowMapPointLights 0, the Enhanced
		// preset): the front end built this light's stencil volumes and no map
		// caster lists (tr_light.cpp), so it is not a candidate. Leave before
		// the caster and capacity checks below, which would otherwise report a
		// policy exclusion as a hard shadow-map failure and mark it sticky.
		if ( classification.pointLight && !r_shadowMapPointLights.GetBool() ) {
			continue;
		}
		const bool passNeeded[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
			vLight->localInteractions != NULL,
			vLight->globalInteractions != NULL || hasTranslucentReceivers
		};
		const bool passHasCasters[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
			VK_ShadowMap_PassHasCasters( vLight, VK_SHADOW_RECEIVER_LOCAL ),
			VK_ShadowMap_PassHasCasters( vLight, VK_SHADOW_RECEIVER_GLOBAL )
		};
		// what stencil has for a receiver pass that finds nothing to cast
		const bool passStencilVolumes[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
			R_ShadowMapEmptyPassHasStencilVolumes( vLight, SHADOWMAP_RECEIVER_MASK_LOCAL ),
			R_ShadowMapEmptyPassHasStencilVolumes( vLight, SHADOWMAP_RECEIVER_MASK_GLOBAL )
		};
		const int incompleteStencilMask =
				vLight->shadowMapIncompleteStencilMask |
				( vLight->shadowMapPrelightStencilRequiredMask
					& ~vLight->shadowMapPrelightStencilReadyMask );
		const bool passRequiresMap[ VK_SHADOW_RECEIVER_PASS_COUNT ] = {
			!stencilFallbackAvailable ||
				( incompleteStencilMask &
					SHADOWMAP_RECEIVER_MASK_LOCAL ) != 0,
			!stencilFallbackAvailable ||
				( incompleteStencilMask &
					SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0
		};
		const bool lightHasRequiredMap =
				( passNeeded[ VK_SHADOW_RECEIVER_LOCAL ] &&
					passHasCasters[ VK_SHADOW_RECEIVER_LOCAL ] &&
					passRequiresMap[ VK_SHADOW_RECEIVER_LOCAL ] ) ||
				( passNeeded[ VK_SHADOW_RECEIVER_GLOBAL ] &&
					passHasCasters[ VK_SHADOW_RECEIVER_GLOBAL ] &&
					passRequiresMap[ VK_SHADOW_RECEIVER_GLOBAL ] );
		if ( lightHasRequiredMap != requiredPhase ) {
			continue;
		}
		if ( ( !passNeeded[ VK_SHADOW_RECEIVER_LOCAL ] || !passHasCasters[ VK_SHADOW_RECEIVER_LOCAL ] )
				&& ( !passNeeded[ VK_SHADOW_RECEIVER_GLOBAL ] || !passHasCasters[ VK_SHADOW_RECEIVER_GLOBAL ] ) ) {
			// No required receiver pass has map-compatible casters. Use the
			// retained stencil path now; sticky preserves later-frame volumes
			// while mapped support may be retried. A light with no stencil
			// volume either, linked or left out, has nothing to shadow and
			// is not held: marked every view, it never left the fallback.
			if ( ( passNeeded[ VK_SHADOW_RECEIVER_LOCAL ] && passStencilVolumes[ VK_SHADOW_RECEIVER_LOCAL ] )
					|| ( passNeeded[ VK_SHADOW_RECEIVER_GLOBAL ] && passStencilVolumes[ VK_SHADOW_RECEIVER_GLOBAL ] ) ) {
				VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			}
			continue;
		}
		if ( vkShadow.numLights >= VK_SHADOW_MAX_LIGHTS ) {
			// This otherwise mappable light cannot enter the bounded backend
			// table. Complete stencil coverage can recover this view; map-only
			// geometry must report a resource failure until its volumes rebuild.
			VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			continue;
		}

		if ( !resourcesChecked ) {
			resourcesChecked = true;
			resourcesOk = VK_ShadowMap_EnsureResources();
			vkShadow.mappedUsedMsec = Sys_Milliseconds();
		}
		if ( !resourcesOk ) {
			// The destroy path reset class resource truth; this hard failure
			// also records the shared per-light volume-retention bit.
			VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			return 0;
		}

		if ( classification.pointLight ) {
			// F2b: point lights render into the cube pool; the classification
			// already excludes parallel (sun) lights (pointLight && !parallel).
			// r_shadowMapPointLights is the GL support-reason gate. Capacity is
			// governed by ownership resources; the lazy pool covers both
			// receiver ownerships of every admitted light. An exact resident
			// hit claims no scratch cube unless it composes live casters.
			// The r_shadowMapPointLights policy gate ran at classification,
			// before the caster and capacity checks.
			vkShadowLightState_t &entry = vkShadow.lights[ vkShadow.numLights ];
			memset( &entry, 0, sizeof( entry ) );
			entry.vLight = vLight;
			entry.pointLight = true;
			entry.pointFar = R_ShadowMapPointFarDistance( vLight );
			for ( int i = 0 ; i < 3 ; i++ ) {
				entry.pointLightOrigin[ i ] =
						vLight->globalLightOrigin[ i ];
			}
			const int pointSize = VK_ShadowMap_PointSizeForLight( vLight );

			for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
				const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
				if ( !passNeeded[ passIndex ] ) {
					continue;
				}
				if ( lightHasRequiredMap &&
						!passRequiresMap[ passIndex ] ) {
					continue;
				}
				if ( !VK_ShadowMap_MapOrHybridOwnershipComplete(
						vLight, receiverPass ) ) {
					VK_ShadowMap_MarkStencilFallbackSticky( vLight );
					continue;
				}
				if ( !passHasCasters[ passIndex ] ) {
					if ( passStencilVolumes[ passIndex ] ) {
						VK_ShadowMap_MarkStencilFallbackSticky( vLight );
					}
					continue;
				}

				// Without local casters both ownership maps are identical.
				// Alias GLOBAL to the already-prepared LOCAL cube.
				if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
						&& !VK_ShadowMap_HasLocalCasters( vLight )
						&& entry.passes[ VK_SHADOW_RECEIVER_LOCAL ].valid ) {
					VK_ShadowMap_AliasPass( entry, receiverPass, VK_SHADOW_RECEIVER_LOCAL );
					continue;
				}
				// With local casters that are all live their static depth is
				// identical: GLOBAL composes over the LOCAL pass's resident cube.
				if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
						&& VK_ShadowMap_SharePointStaticCube( entry ) ) {
					continue;
				}

				const vkShadowSchedule_t schedule =
						VK_ShadowMap_SchedulePass(
								vLight, viewDef, receiverPass,
								stencilFallbackAvailable,
								true, pointSize, 1, 1 );
				if ( schedule.action
						== VK_SHADOW_SCHEDULE_FALLBACK ) {
					// No prepared pass means the retained ownership stencil
					// path wins this frame. Admission misses are not sticky.
					continue;
				}
				if ( !VK_ShadowMap_AllocatePointPass(
						entry, receiverPass, schedule, pointSize ) ) {
					if ( vLight->lightDef == NULL ||
							!vLight->lightDef->shadowMapStencilFallbackSticky ) {
						common->DPrintf(
							"point shadow ownership allocation failed for lightDef %d "
							"pass %s (scratch=%d/%d cache=%d action=%d)\n",
							vLight->lightDef != NULL
								? vLight->lightDef->index : -1,
							receiverPass == VK_SHADOW_RECEIVER_LOCAL
								? "LOCAL" : "GLOBAL",
							vkShadow.pointCubesUsed,
							VK_SHADOW_MAX_POINT_CUBES,
							schedule.cacheEntry,
							(int)schedule.action );
					}
					VK_ShadowMap_MarkStencilFallbackSticky( vLight );
				}
			}

			VK_ShadowMap_RefreshLightValidity( entry );
			if ( entry.valid ) {
				// Seal the same world-bounded receiver coefficients as GL after
				// cache reuse has restored the physical cube's final far envelope
				// and face size.
				const int faceSize = entry.tileSize;
				const shadowMapPointReceiverSettings_t receiverSettings =
					R_ShadowMapPointReceiverSettings(
						entry.pointFar, faceSize );
				entry.constantBias = receiverSettings.constantBias;
				entry.normalBias = receiverSettings.normalBias;
				entry.texelDepthBias = receiverSettings.texelBiasScale
					/ static_cast<float>( Max( 1, faceSize ) );
				entry.normalOffsetWorld =
					2.0f * receiverSettings.normalOffsetScale
						/ static_cast<float>( Max( 1, faceSize ) );
				vkShadow.numLights++;
				prepared++;
				vkShadow.pointUsedMsec = vkShadow.mappedUsedMsec;
			}
			continue;
		}

		// Match RB_ShadowMapTileSizeForLight: the light's tile is the edge of
		// one cascade tile (the size the front end gave it for this view, else
		// r_shadowMapSize), while a CSM light needs a contiguous atlasDiv^2
		// block. Clamp against the backend atlas so admitting CSM can never
		// produce an allocation that is structurally impossible.
		const int requestedAtlasDiv = idMath::ClampInt( 1, 2,
				classification.atlasDiv );
		const int tileSize = R_ShadowMapProjectedTileSize( vLight,
				requestedAtlasDiv, vkShadow.atlasSize );
		if ( tileSize <= 0 ) {
			VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			continue;
		}

		shadowMapProjectedLightState_t projectedState;
		R_BuildShadowMapProjectedLightState( vLight, viewDef, tileSize, projectedState );
		if ( !projectedState.valid || projectedState.cascadeCount < 1
				|| projectedState.cascadeCount > SHADOWMAP_PROJECTED_MAX_CASCADES
				|| projectedState.atlasDiv < 1 || projectedState.atlasDiv > 2
				|| projectedState.tileSize != tileSize
				|| projectedState.tileSize * projectedState.atlasDiv
					> vkShadow.atlasSize ) {
			VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			continue;
		}

		vkShadowLightState_t &entry = vkShadow.lights[ vkShadow.numLights ];
		memset( &entry, 0, sizeof( entry ) );
		entry.vLight = vLight;
		entry.tileSize = projectedState.tileSize;
		entry.projectedState = projectedState;

		const float invAtlas = 1.0f / (float)vkShadow.atlasSize;
		entry.invAtlasSize[ 0 ] = invAtlas;
		entry.invAtlasSize[ 1 ] = invAtlas;

		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
			if ( !passNeeded[ passIndex ] ) {
				continue;
			}
			if ( lightHasRequiredMap &&
					!passRequiresMap[ passIndex ] ) {
				continue;
			}
			if ( !VK_ShadowMap_MapOrHybridOwnershipComplete(
					vLight, receiverPass ) ) {
				VK_ShadowMap_MarkStencilFallbackSticky( vLight );
				continue;
			}
			if ( !passHasCasters[ passIndex ] ) {
				if ( passStencilVolumes[ passIndex ] ) {
					VK_ShadowMap_MarkStencilFallbackSticky( vLight );
				}
				continue;
			}

			if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
					&& !VK_ShadowMap_HasLocalCasters( vLight )
					&& entry.passes[ VK_SHADOW_RECEIVER_LOCAL ].valid ) {
				VK_ShadowMap_AliasPass( entry, receiverPass, VK_SHADOW_RECEIVER_LOCAL );
				continue;
			}
			// With local casters that are all live their static depth is
			// identical: GLOBAL composes over the LOCAL pass's resident tile.
			if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
					&& VK_ShadowMap_ShareProjectedStaticTile( entry ) ) {
				continue;
			}

			const vkShadowSchedule_t schedule =
					VK_ShadowMap_SchedulePass(
							vLight, viewDef, receiverPass,
							stencilFallbackAvailable, false,
							entry.tileSize,
							entry.projectedState.atlasDiv,
							entry.projectedState.cascadeCount );
			if ( schedule.action == VK_SHADOW_SCHEDULE_FALLBACK ) {
				// Exact misses denied by budget/subview policy remain stencil
				// this frame and deliberately do not set sticky fallback.
				continue;
			}
			if ( !VK_ShadowMap_AllocateProjectedPass(
					entry, receiverPass, schedule ) ) {
				// Atlas exhausted for this ownership pass. Preserve any other
				// valid pass for the current frame and restore stencil volume
				// generation for this light from the next frame on.
				VK_ShadowMap_MarkStencilFallbackSticky( vLight );
			}
		}

		VK_ShadowMap_RefreshLightValidity( entry );
		if ( entry.valid ) {
			vkShadow.numLights++;
			prepared++;
			vkShadow.projectedUsedMsec = vkShadow.mappedUsedMsec;
		}
	}
	}

	// A quarter of the pool, and never fewer than two lights' worth, has to be
	// free for the next view's new lights (VK_ShadowMap_PointPoolHasRoom).
	const int scratchLimit = VK_ShadowMap_ScratchCubeLimit();
	if ( vkShadow.pointCubesUsed + Max( 4, scratchLimit / 4 ) > scratchLimit ) {
		VK_ShadowMap_NotePointPoolPressure();
	}

	VK_ShadowMap_AllocateMomentBlocks();
	return prepared;
}

const vkShadowLightState_t *VK_ShadowMap_LightState( const viewLight_t *vLight ) {
	if ( vkShadow.preparedFrame != backEnd.frameCount ) {
		return NULL;
	}
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		if ( vkShadow.lights[ i ].vLight == vLight ) {
			return vkShadow.lights[ i ].valid ? &vkShadow.lights[ i ] : NULL;
		}
	}
	return NULL;
}

const vkShadowPassState_t *VK_ShadowMap_PassState(
		const vkShadowLightState_t *lightState,
		const vkShadowReceiverPass_t receiverPass ) {
	if ( lightState == NULL || receiverPass < VK_SHADOW_RECEIVER_LOCAL
			|| receiverPass >= VK_SHADOW_RECEIVER_PASS_COUNT ) {
		return NULL;
	}
	const vkShadowPassState_t &pass = lightState->passes[ receiverPass ];
	return pass.valid ? &pass : NULL;
}

/*
====================
Caster drawing
====================
*/

// The shared caster face policy (R_ShadowMapCasterFaces,
// r_shadowMapCasterCulling) in the executor's GL-parity winding convention
// (negative-height viewport, CCW front): the near shell culls FRONT, the
// triangles that face away from the light cull BACK.
static VkCullModeFlags VK_ShadowMap_CasterFacesCullMode(
		const shadowMapCasterFaces_t faces ) {
	switch ( faces ) {
	case SHADOWMAP_CASTER_FACES_NEAR:
		return VK_CULL_MODE_FRONT_BIT;
	case SHADOWMAP_CASTER_FACES_FAR:
		return VK_CULL_MODE_BACK_BIT;
	default:
		return VK_CULL_MODE_NONE;
	}
}

static VkCullModeFlags VK_ShadowMap_CasterCullMode(
		const viewLight_t *vLight, const bool windingMirrored,
		const drawSurf_t *surf, const srfTriangles_t *casterGeo ) {
	const idMaterial *shader = surf != NULL ? surf->material : NULL;
	const int materialCull = ( shader != NULL ) ? shader->GetCullType() : CT_FRONT_SIDED;
	const bool haveGeometry = casterGeo != NULL && surf != NULL
		&& surf->space != NULL;
	return VK_ShadowMap_CasterFacesCullMode(
		R_ShadowMapCasterFaces( R_ShadowMapCasterCullingMode(), vLight,
			windingMirrored,
			haveGeometry, haveGeometry && casterGeo->perfectHull,
			haveGeometry ? surf->space->modelMatrix : NULL,
			haveGeometry ? casterGeo->bounds[0].ToFloatPtr() : NULL,
			haveGeometry ? casterGeo->bounds[1].ToFloatPtr() : NULL,
			materialCull ) );
}

// Vulkan can currently represent the ordinary explicit-ST static-image
// cutout path. Cinematics and generated/dynamic images require their own
// update/ownership path and non-explicit texgen requires extra vertex data;
// fail those surfaces to sticky stencil fallback instead of turning their
// holes into solid depth.
static bool VK_ShadowMap_PerforatedCasterSupported( const drawSurf_t *surf,
		bool requireDescriptors, bool &haveActiveStage,
		bool &haveDrawableStage, const char *&failureReason ) {
	haveActiveStage = false;
	haveDrawableStage = false;
	failureReason = NULL;
	if ( surf == NULL || surf->material == NULL || surf->shaderRegisters == NULL ) {
		failureReason = "missing-material-registers";
		return false;
	}

	const idMaterial *shader = surf->material;
	const float *regs = surf->shaderRegisters;
	const int stageCount = shader->GetNumStages();
	for ( int stage = 0 ; stage < stageCount ; stage++ ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( !pStage->hasAlphaTest || regs[ pStage->conditionRegister ] == 0 ) {
			continue;
		}
		haveActiveStage = true;

		// A conditioned-on stage whose alpha scale is zero intentionally
		// emits no depth and needs no texture representation.
		const float alphaScale = regs[ pStage->color.registers[ 3 ] ];
		if ( alphaScale <= 0.0f ) {
			continue;
		}
		haveDrawableStage = true;

		if ( pStage->texture.cinematic != NULL ) {
			failureReason = "cinematic-alpha";
			return false;
		}
		if ( pStage->texture.dynamic != DI_STATIC ) {
			failureReason = "dynamic-alpha";
			return false;
		}
		if ( pStage->texture.image == NULL ) {
			failureReason = "missing-alpha-image";
			return false;
		}
		if ( pStage->texture.texgen != TG_EXPLICIT ) {
			failureReason = "unsupported-alpha-texgen";
			return false;
		}
		if ( pStage->alphaTestMode != GL_LESS
				&& pStage->alphaTestMode != GL_EQUAL
				&& pStage->alphaTestMode != GL_GREATER ) {
			failureReason = "unsupported-alpha-mode";
			return false;
		}
		if ( requireDescriptors
				&& VK_Exec_ImageDescriptor(
						pStage->texture.image->GetDeviceHandle(), true )
					== VK_NULL_HANDLE ) {
			failureReason = "alpha-descriptor";
			return false;
		}
	}

	return true;
}

static void VK_ShadowMap_SetPushAlphaIdentity( vkCasterPush_t &push ) {
	push.alphaS[ 0 ] = 1.0f;
	push.alphaS[ 1 ] = 0.0f;
	push.alphaS[ 3 ] = 0.0f;
	push.alphaT[ 0 ] = 0.0f;
	push.alphaT[ 1 ] = 1.0f;
	push.alphaT[ 3 ] = 0.0f;
	push.params[ 0 ] = 0.0f;
	push.params[ 1 ] = 0.0f;
	push.params[ 2 ] = 1.0f;
	push.params[ 3 ] = 0.0f;
}

static bool VK_ShadowMap_AlphaTestModeValue( const int alphaTestMode,
		float &modeValue ) {
	if ( alphaTestMode == GL_LESS ) {
		modeValue = -1.0f;
		return true;
	}
	if ( alphaTestMode == GL_EQUAL ) {
		modeValue = 2.0f;
		return true;
	}
	if ( alphaTestMode == GL_GREATER ) {
		modeValue = 1.0f;
		return true;
	}
	modeValue = 0.0f;
	return false;
}

// The Vulkan caster push block is intentionally capped at the portable
// 128-byte push-constant minimum, so it cannot carry three complete model
// rows alongside the clip/depth and alpha state. Stable hashing therefore
// uses model-local coordinates in the shader, plus the world translation's
// GL hash phase packed into params.w. This matches the GL world-space seed
// for identity/world geometry and unrotated two-unit-aligned translations,
// while remaining camera/atlas stable for every caster. Arbitrarily rotated,
// scaled, or sub-two-unit-translated entities keep a stable approximation
// rather than a bit-exact world-space hash.
static float VK_ShadowMap_AlphaHashMode( const drawSurf_t *surf ) {
	if ( !r_shadowMapHashedAlpha.GetBool() ) {
		return 0.0f;
	}
	if ( !r_shadowMapStableAlphaHash.GetBool() || surf == NULL
			|| surf->space == NULL ) {
		return 1.0f;	// screen-space gl_FragCoord hash
	}

	const float *modelMatrix = surf->space->modelMatrix;
	const float worldSeedBase =
			idMath::Floor( modelMatrix[ 12 ] * 0.5f ) * 0.06711056f
			+ idMath::Floor( modelMatrix[ 13 ] * 0.5f ) * 0.00583715f
			+ idMath::Floor( modelMatrix[ 14 ] * 0.5f ) * 0.01327111f;
	const float worldSeed = worldSeedBase - idMath::Floor( worldSeedBase );
	return 2.0f + worldSeed;	// stable model/world-seeded hash
}

typedef struct vkCasterPassCtx_s {
	VkCommandBuffer		cmd;
	int					slot;
	VkPipelineLayout	layout;
	VkDescriptorSet		whiteSet;
	VkDescriptorSet		boundImageSet;
	VkCullModeFlags		boundCullMode;
	float				slopeFactor;
	float				constOffset;
	bool				unsupportedCaster;
	// the light the mirror answer below was worked out for
	const viewLight_t	*windingLight;
	bool				windingMirrored;
} vkCasterPassCtx_t;

static void VK_ShadowMap_CasterDraw( vkCasterPassCtx_t &ctx, const vkCasterPush_t &push,
		VkDescriptorSet imageSet, const srfTriangles_t *casterGeo ) {
	if ( imageSet != ctx.boundImageSet ) {
		ctx.boundImageSet = imageSet;
		vkCmdBindDescriptorSets( ctx.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.layout, 0, 1, &imageSet, 0, NULL );
	}
	vkCmdPushConstants( ctx.cmd, ctx.layout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
	vkShadow.casterDraws++;
	vkShadow.casterIndexes += (int)casterGeo->numIndexes;
	VK_Device_CountDrawIndexed( (int)( casterGeo->numIndexes ), (int)( casterGeo->numVerts ) );
	vkCmdDrawIndexed( ctx.cmd, VK_Device_DrawIndexCount( casterGeo->numIndexes ), 1, 0, 0, 0 );
}

// casters draw the AMBIENT geometry (full tri->indexes), never the
// light-tris subset (RB_ShadowMapResolveCasterDrawData); returns NULL when
// the surface cannot produce a bound-able caster
static srfTriangles_t *VK_ShadowMap_ResolveCasterGeo( const drawSurf_t *surf ) {
	if ( surf->geo == NULL || surf->space == NULL ) {
		return NULL;
	}
	srfTriangles_t *casterGeo = surf->geo->ambientSurface != NULL
			? surf->geo->ambientSurface : const_cast<srfTriangles_t *>( surf->geo );
	if ( casterGeo == NULL || casterGeo->numVerts <= 0 || casterGeo->numIndexes <= 0 ) {
		return NULL;
	}
	if ( casterGeo->ambientCache == NULL ) {
		// Under overlapped render-thread mode, never store a TAG_TEMP frame-arena
		// vertCache_t into a persistent srfTriangles_t: wrap it in frame memory instead.
		if ( R_RenderThread_OnRenderThread() && R_RenderThread_FrontEndMayOverlap() ) {
			srfTriangles_t *tempGeo = static_cast<srfTriangles_t *>( R_FrameAlloc( sizeof( *tempGeo ) ) );
			*tempGeo = *casterGeo;
			tempGeo->ambientCache = NULL;
			tempGeo->indexCache = NULL;
			casterGeo = tempGeo;
		}
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
		if ( R_TriHasPrimBatchMesh( casterGeo ) ) {
			if ( !R_CreatePackedSurfaceFrameCaches( casterGeo, false, true ) ) {
				return NULL;
			}
		} else
#endif
		if ( casterGeo->verts == NULL || !R_CreateAmbientCache( casterGeo, false ) ) {
			return NULL;
		}
	}
	// Vulkan always streams an indexed draw into its own ring. CPU-null
	// surfaces remain valid when their CPU-backed index cache is resident;
	// packed ambient surfaces can additionally reconstruct the canonical
	// draw-index stream in VK_Exec_BindTriGeometry.
	if ( casterGeo->indexes == NULL && casterGeo->indexCache == NULL
			&& !R_TriHasPrimBatchMesh( casterGeo ) ) {
		return NULL;
	}
	return casterGeo;
}

static void VK_ShadowMap_ReportUnsupportedCaster( vkCasterPassCtx_t &ctx,
		const drawSurf_t *surf, const char *reason ) {
	if ( !ctx.unsupportedCaster ) {
		const char *materialName = surf != NULL && surf->material != NULL
				? surf->material->GetName() : "<null>";
		common->DPrintf(
				"Vulkan: shadow-map caster '%s' needs stencil fallback (%s)\n",
				materialName, reason != NULL ? reason : "unsupported-alpha" );
	}
	ctx.unsupportedCaster = true;
}

// Per-surface tail shared by projected and point chains: material cull mode,
// then the perforated alpha-stage walk or solid draw. Returns true only when
// at least one indexed draw was actually emitted. Unsupported cutout stages
// set ctx.unsupportedCaster and emit NO conservative solid substitute.
static bool VK_ShadowMap_DrawResolvedCaster( vkCasterPassCtx_t &ctx,
		vkCasterPush_t &push,
		const viewLight_t *vLight, const drawSurf_t *surf,
		const srfTriangles_t *casterGeo ) {
	if ( ctx.windingLight != vLight ) {
		// one light's casters arrive together: work its projection out once
		ctx.windingLight = vLight;
		ctx.windingMirrored = R_ShadowMapLightMirrorsCasterWinding( vLight );
	}
	const VkCullModeFlags cullMode =
		VK_ShadowMap_CasterCullMode( vLight, ctx.windingMirrored, surf,
			casterGeo );
	if ( cullMode != ctx.boundCullMode ) {
		ctx.boundCullMode = cullMode;
		vkCmdSetCullMode( ctx.cmd, cullMode );
	}

	const idMaterial *shader = surf->material;
	if ( shader != NULL && shader->Coverage() == MC_PERFORATED ) {
		bool haveActiveStage = false;
		bool haveDrawableStage = false;
		const char *failureReason = NULL;
		if ( !VK_ShadowMap_PerforatedCasterSupported( surf, true,
				haveActiveStage, haveDrawableStage, failureReason ) ) {
			VK_ShadowMap_ReportUnsupportedCaster( ctx, surf, failureReason );
			return false;
		}

		// Matches the depth prepass: a perforated material with every
		// alpha-test stage conditioned off is currently opaque.
		if ( !haveActiveStage ) {
			VK_ShadowMap_CasterDraw( ctx, push, ctx.whiteSet, casterGeo );
			return true;
		}
		if ( !haveDrawableStage ) {
			return false;
		}

		const float *regs = surf->shaderRegisters;
		bool emittedDraw = false;
		const int stageCount = shader->GetNumStages();
		for ( int stage = 0 ; stage < stageCount ; stage++ ) {
			const shaderStage_t *pStage = shader->GetStage( stage );
			if ( !pStage->hasAlphaTest || regs[ pStage->conditionRegister ] == 0 ) {
				continue;
			}
			const float alphaScale = regs[ pStage->color.registers[ 3 ] ];
			if ( alphaScale <= 0.0f ) {
				continue;
			}
			VkDescriptorSet stageSet = VK_Exec_ImageDescriptor( pStage->texture.image->GetDeviceHandle(), true );
			if ( stageSet == VK_NULL_HANDLE ) {
				VK_ShadowMap_ReportUnsupportedCaster( ctx, surf,
						"alpha-descriptor-lost" );
				return false;
			}
			if ( pStage->texture.hasMatrix ) {
				push.alphaS[ 0 ] = regs[ pStage->texture.matrix[ 0 ][ 0 ] ];
				push.alphaS[ 1 ] = regs[ pStage->texture.matrix[ 0 ][ 1 ] ];
				push.alphaS[ 3 ] = regs[ pStage->texture.matrix[ 0 ][ 2 ] ];
				push.alphaT[ 0 ] = regs[ pStage->texture.matrix[ 1 ][ 0 ] ];
				push.alphaT[ 1 ] = regs[ pStage->texture.matrix[ 1 ][ 1 ] ];
				push.alphaT[ 3 ] = regs[ pStage->texture.matrix[ 1 ][ 2 ] ];
			}
			if ( !VK_ShadowMap_AlphaTestModeValue(
					pStage->alphaTestMode, push.params[ 0 ] ) ) {
				VK_ShadowMap_ReportUnsupportedCaster( ctx, surf,
						"unsupported-alpha-mode" );
				return false;
			}
			push.params[ 1 ] = regs[ pStage->alphaTestRegister ];
			push.params[ 2 ] = alphaScale;
			push.params[ 3 ] = VK_ShadowMap_AlphaHashMode( surf );
			VK_ShadowMap_CasterDraw( ctx, push, stageSet, casterGeo );
			emittedDraw = true;
			// restore the solid defaults for the next stage/surface
			VK_ShadowMap_SetPushAlphaIdentity( push );
		}
		return emittedDraw;
	}

	VK_ShadowMap_CasterDraw( ctx, push, ctx.whiteSet, casterGeo );
	return true;
}

// Conservative CSM rejection ported from RB_ShadowMapCasterOutsideCascade:
// reject only when all eight world-space bounds corners lie beyond the same
// x/y side of the cropped cascade. Apex-side corners keep the caster.
static bool VK_ShadowMap_CasterOutsideCascade(
		const vkShadowLightState_t &light, const drawSurf_t *surf,
		const srfTriangles_t *casterGeo, const int cascadeIndex ) {
	if ( light.projectedState.cascadeCount <= 1 || surf == NULL
			|| surf->space == NULL || casterGeo == NULL
			|| casterGeo->bounds.IsCleared() ) {
		return false;
	}

	const int safeCascadeIndex = idMath::ClampInt( 0,
			SHADOWMAP_PROJECTED_MAX_CASCADES - 1, cascadeIndex );
	const idPlane *planes =
			light.projectedState.clipPlanes[ safeCascadeIndex ];
	const idBounds &bounds = casterGeo->bounds;
	int outsideMask = 0x0F;
	for ( int cornerIndex = 0 ; cornerIndex < 8 ; cornerIndex++ ) {
		const idVec3 corner(
				bounds[ ( cornerIndex >> 0 ) & 1 ][ 0 ],
				bounds[ ( cornerIndex >> 1 ) & 1 ][ 1 ],
				bounds[ ( cornerIndex >> 2 ) & 1 ][ 2 ] );
		idVec3 world;
		R_LocalPointToGlobal( surf->space->modelMatrix, corner, world );
		const float w = planes[ 3 ].Distance( world );
		if ( w <= 1.0e-5f ) {
			return false;
		}

		int mask = 0;
		if ( planes[ 0 ].Distance( world ) < -w ) {
			mask |= 1;
		} else if ( planes[ 0 ].Distance( world ) > w ) {
			mask |= 2;
		}
		if ( planes[ 1 ].Distance( world ) < -w ) {
			mask |= 4;
		} else if ( planes[ 1 ].Distance( world ) > w ) {
			mask |= 8;
		}
		outsideMask &= mask;
		if ( outsideMask == 0 ) {
			return false;
		}
	}
	return outsideMask != 0;
}

// One caster chain into the bound cascade tile. Casters conservatively culled
// from a cascade still count as represented so an empty crop cannot
// invalidate an otherwise complete ownership map.
static int VK_ShadowMap_DrawCasterChain( vkCasterPassCtx_t &ctx,
		const vkShadowLightState_t &light, const int cascadeIndex,
		const drawSurf_t *surf ) {
	int drawnCasters = 0;
	const int safeCascadeIndex = idMath::ClampInt( 0,
			SHADOWMAP_PROJECTED_MAX_CASCADES - 1, cascadeIndex );
	const idPlane *clipPlanes =
			light.projectedState.clipPlanes[ safeCascadeIndex ];
	float clipMatrix[ 16 ];
	R_ShadowMapClipPlanesToGLMatrix( clipPlanes, clipMatrix );

	const viewEntity_t *cachedSpace = NULL;
	float cachedMvp[ 16 ];
	float cachedDepthRow[ 4 ];

	for ( ; surf != NULL ; surf = surf->nextOnLight ) {
		srfTriangles_t *casterGeo = VK_ShadowMap_ResolveCasterGeo( surf );
		if ( casterGeo == NULL ) {
			VK_ShadowMap_ReportUnsupportedCaster( ctx, surf,
					"caster-geometry" );
			continue;
		}
		if ( VK_ShadowMap_CasterOutsideCascade(
				light, surf, casterGeo, safeCascadeIndex ) ) {
			drawnCasters++;
			continue;
		}
		if ( !VK_Exec_BindTriGeometry( ctx.cmd, ctx.slot, casterGeo ) ) {
			VK_ShadowMap_ReportUnsupportedCaster( ctx, surf,
					"caster-geometry-bind" );
			continue;
		}

		// light-space MVP: the light's clip matrix over the model matrix, with
		// the shared clip-z fixup; the stored depth comes from the localized
		// depth plane instead (shader-written, GL caster parity)
		if ( surf->space != cachedSpace ) {
			cachedSpace = surf->space;
			float mvpGL[ 16 ];
			myGlMultMatrix( surf->space->modelMatrix, clipMatrix, mvpGL );
			VK_FixupClipSpaceZ( cachedMvp, mvpGL );

			idPlane localDepthPlane;
			R_GlobalPlaneToLocal( surf->space->modelMatrix,
					clipPlanes[ 2 ], localDepthPlane );
			memcpy( cachedDepthRow, localDepthPlane.ToFloatPtr(), sizeof( cachedDepthRow ) );
		}
		vkCasterPush_t push;
		memset( &push, 0, sizeof( push ) );
		memcpy( push.mvp, cachedMvp, sizeof( push.mvp ) );
		memcpy( push.depthRow, cachedDepthRow, sizeof( push.depthRow ) );

		VK_ShadowMap_SetPushAlphaIdentity( push );
		push.alphaS[ 2 ] = ctx.slopeFactor;
		push.alphaT[ 2 ] = ctx.constOffset;

		if ( VK_ShadowMap_DrawResolvedCaster( ctx, push,
				light.vLight, surf, casterGeo ) ) {
			drawnCasters++;
		}
	}

	return drawnCasters;
}

// GL RB_RenderShadowMap chain selection. SHADOWMAP_RENDER_STATIC_ONLY draws
// the two static chains into a tile that will be published as cached content;
// SHADOWMAP_RENDER_COMPOSE_DYNAMIC draws the two dynamic chains over depth
// that is already present; an uncached full render draws all four. LOCAL maps
// take only the global chains, GLOBAL maps add the local ones.
typedef enum vkShadowChainSelect_e {
	VK_SHADOW_CHAINS_ALL = 0,
	VK_SHADOW_CHAINS_STATIC_ONLY,
	VK_SHADOW_CHAINS_DYNAMIC_ONLY
} vkShadowChainSelect_t;

static int VK_ShadowMap_DrawPassCasters( vkCasterPassCtx_t &ctx,
		const vkShadowLightState_t &light,
		const vkShadowReceiverPass_t receiverPass,
		const int cascadeIndex,
		const vkShadowChainSelect_t select, const bool localChainsOnly = false ) {
	const viewLight_t *vLight = light.vLight;
	if ( vLight == NULL ) {
		return 0;
	}
	const bool drawStatic = select != VK_SHADOW_CHAINS_DYNAMIC_ONLY;
	const bool drawDynamic = select != VK_SHADOW_CHAINS_STATIC_ONLY;
	const bool globalOwnership =
			receiverPass == VK_SHADOW_RECEIVER_GLOBAL;
	int drawnCasters = 0;
	if ( drawStatic && !localChainsOnly ) {
		drawnCasters += VK_ShadowMap_DrawCasterChain( ctx, light,
				cascadeIndex, vLight->globalShadowMapCasters );
	}
	if ( drawDynamic && !localChainsOnly ) {
		drawnCasters += VK_ShadowMap_DrawCasterChain( ctx, light,
				cascadeIndex, vLight->globalShadowMapDynamicCasters );
	}
	if ( globalOwnership && drawStatic ) {
		drawnCasters += VK_ShadowMap_DrawCasterChain( ctx, light,
				cascadeIndex, vLight->localShadowMapCasters );
	}
	if ( globalOwnership && drawDynamic ) {
		drawnCasters += VK_ShadowMap_DrawCasterChain( ctx, light,
				cascadeIndex, vLight->localShadowMapDynamicCasters );
	}
	return drawnCasters;
}

// One caster chain into the bound cube face. The push
// mvp is the model -> face-view matrix; the shader projects analytically
// through projRow and stores the radial view-space distance / far.
static int VK_ShadowMap_DrawPointCasterChain( vkCasterPassCtx_t &ctx,
		const viewLight_t *vLight, const float faceViewMatrix[ 16 ],
		const float projRow[ 2 ], const float farClip, const int cubeFace,
		const drawSurf_t *surf ) {
	int drawnCasters = 0;
	const viewEntity_t *cachedSpace = NULL;
	float cachedMvp[ 16 ];

	for ( ; surf != NULL ; surf = surf->nextOnLight ) {
		srfTriangles_t *casterGeo = VK_ShadowMap_ResolveCasterGeo( surf );
		if ( casterGeo == NULL ) {
			VK_ShadowMap_ReportUnsupportedCaster( ctx, surf,
					"caster-geometry" );
			continue;
		}
		vkShadow.pointCasterFaceTests++;
		if ( R_ShadowMapCasterOutsidePointFace( vLight, surf->space->modelMatrix,
				casterGeo->bounds[0].ToFloatPtr(), casterGeo->bounds[1].ToFloatPtr(), cubeFace ) ) {
			vkShadow.pointCasterFaceCulled++;
			continue;
		}
		if ( !VK_Exec_BindTriGeometry( ctx.cmd, ctx.slot, casterGeo ) ) {
			VK_ShadowMap_ReportUnsupportedCaster( ctx, surf,
					"caster-geometry-bind" );
			continue;
		}

		if ( surf->space != cachedSpace ) {
			cachedSpace = surf->space;
			myGlMultMatrix( surf->space->modelMatrix, faceViewMatrix, cachedMvp );
		}
		vkCasterPush_t push;
		memset( &push, 0, sizeof( push ) );
		memcpy( push.mvp, cachedMvp, sizeof( push.mvp ) );
		push.depthRow[ 0 ] = projRow[ 0 ];
		push.depthRow[ 1 ] = projRow[ 1 ];
		push.depthRow[ 2 ] = farClip;
		push.depthRow[ 3 ] = static_cast<float>( cubeFace );

		VK_ShadowMap_SetPushAlphaIdentity( push );
		push.alphaS[ 2 ] = ctx.slopeFactor;
		push.alphaT[ 2 ] = ctx.constOffset;

		if ( VK_ShadowMap_DrawResolvedCaster( ctx, push,
				vLight, surf, casterGeo ) ) {
			drawnCasters++;
		}
	}

	return drawnCasters;
}

static bool VK_ShadowMap_CasterChainRepresentable( const drawSurf_t *surf ) {
	for ( ; surf != NULL ; surf = surf->nextOnLight ) {
		if ( surf->material == NULL
				|| surf->material->Coverage() != MC_PERFORATED ) {
			continue;
		}

		bool haveActiveStage = false;
		bool haveDrawableStage = false;
		const char *failureReason = NULL;
		if ( !VK_ShadowMap_PerforatedCasterSupported( surf, true,
				haveActiveStage, haveDrawableStage, failureReason ) ) {
			common->DPrintf(
					"Vulkan: shadow-map caster '%s' rejected (%s); enabling stencil fallback\n",
					surf->material->GetName(),
					failureReason != NULL ? failureReason : "unsupported-alpha" );
			return false;
		}
	}
	return true;
}

// Validate every chain contributing to an ownership resource BEFORE any
// depth is emitted. This prevents a late unsupported cutout from leaving a
// partially valid map that would shadow some receivers while leaking others.
static bool VK_ShadowMap_PassCastersRepresentable(
		const vkShadowLightState_t &light,
		const vkShadowReceiverPass_t receiverPass ) {
	const viewLight_t *vLight = light.vLight;
	if ( vLight == NULL
			|| !VK_ShadowMap_CasterChainRepresentable(
					vLight->globalShadowMapCasters )
			|| !VK_ShadowMap_CasterChainRepresentable(
					vLight->globalShadowMapDynamicCasters ) ) {
		return false;
	}

	if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL
			&& ( !VK_ShadowMap_CasterChainRepresentable(
						vLight->localShadowMapCasters )
				|| !VK_ShadowMap_CasterChainRepresentable(
						vLight->localShadowMapDynamicCasters ) ) ) {
		return false;
	}
	return true;
}

/*
====================
Shared fixed-classic transaction preflight

The legacy scheduler remains the physical atlas/cube/cache allocator. The
shared corridor accepts its result only after reconciling every allocation to
the sealed semantic pass and retaining every fresh caster upload and alpha
descriptor. No live material stage or register is followed by Commit.
====================
*/

static bool VK_ClassicShadow_FloatsFinite( const float *values,
		const int count ) {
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

static bool VK_ClassicShadow_CullMode( const rendererCullMode_t cull,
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

static bool VK_ClassicShadow_ResolveDescriptor(
		const std::uint64_t resourceId, VkDescriptorSet &descriptor ) {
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

static bool VK_ClassicShadow_ProjectedStateMatches(
		const shadowMapProjectedLightState_t &sealed,
		const shadowMapProjectedLightState_t &physical ) {
	if ( sealed.valid != physical.valid
			|| sealed.cascadeCount != physical.cascadeCount
			|| sealed.atlasDiv != physical.atlasDiv
			|| sealed.tileSize != physical.tileSize
			|| sealed.requestedCascadeCount != physical.requestedCascadeCount
			|| sealed.fallbackCascade != physical.fallbackCascade
			|| sealed.fallbackReason != physical.fallbackReason
			|| sealed.cascadeFallback != physical.cascadeFallback ) {
		return false;
	}
	return memcmp( sealed.clipPlanes, physical.clipPlanes,
			sizeof( sealed.clipPlanes ) ) == 0
		&& memcmp( sealed.splitDepths, physical.splitDepths,
			sizeof( sealed.splitDepths ) ) == 0
		&& memcmp( sealed.biasScale, physical.biasScale,
			sizeof( sealed.biasScale ) ) == 0
		&& memcmp( sealed.texelDepthBias, physical.texelDepthBias,
			sizeof( sealed.texelDepthBias ) ) == 0
		&& memcmp( sealed.worldTexelSize, physical.worldTexelSize,
			sizeof( sealed.worldTexelSize ) ) == 0;
}

static int VK_ClassicShadow_FindCasterPlan(
		const classicInteractionDomainShadowCaster_t *caster ) {
	for ( int i = 0; i < vkClassicShadowTransaction.casterPlanCount; ++i ) {
		if ( vkClassicShadowTransaction.casterPlans[ i ].caster == caster ) {
			return i;
		}
	}
	return -1;
}

static bool VK_ClassicShadow_PrepareCaster(
		const classicInteractionDomainShadowCaster_t &caster,
		int &casterPlanIndex ) {
	vkClassicShadowTransaction_t &transaction =
		vkClassicShadowTransaction;
	casterPlanIndex = VK_ClassicShadow_FindCasterPlan( &caster );
	if ( casterPlanIndex >= 0 ) {
		return true;
	}
	if ( transaction.casterPlanCount
			>= CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_CASTERS
			|| caster.disposition
				!= CLASSIC_INTERACTION_SHADOW_CASTER_DRAW
			|| caster.indexSelection
				!= CLASSIC_INTERACTION_SHADOW_INDEX_AMBIENT
			|| !caster.ambientGeometry || caster.preload || caster.external
			|| caster.legacyDrawSurf == NULL
			|| caster.legacyCasterGeometry == NULL
			|| caster.legacyDrawSurf->space == NULL
			|| R_TriHasPrimBatchMesh( caster.legacyCasterGeometry )
			|| caster.vertexCount <= 0 || caster.selectedIndexCount <= 0
			|| caster.totalIndexCount != caster.selectedIndexCount
			|| caster.legacyCasterGeometry->numVerts != caster.vertexCount
			|| caster.legacyCasterGeometry->numIndexes
				!= caster.selectedIndexCount
			|| caster.legacyCasterGeometry->ambientCache == NULL
			|| ( caster.legacyCasterGeometry->indexes == NULL
				&& caster.legacyCasterGeometry->indexCache == NULL )
			|| !VK_ClassicShadow_FloatsFinite( caster.modelMatrix, 16 )
			|| !VK_ClassicShadow_FloatsFinite( caster.boundsMin, 3 )
			|| !VK_ClassicShadow_FloatsFinite( caster.boundsMax, 3 ) ) {
		return false;
	}

	vkClassicShadowCasterPlan_t &plan =
		transaction.casterPlans[ transaction.casterPlanCount ];
	memset( &plan, 0, sizeof( plan ) );
	plan.caster = &caster;
	plan.vertexOffset = -1;
	plan.indexOffset = -1;
	plan.firstAlpha = transaction.alphaPlanCount;
	if ( !VK_ClassicShadow_CullMode( caster.cull, plan.cullMode )
			|| !VK_Exec_PrepareTriGeometry( transaction.cmd,
				transaction.frameSlot, caster.legacyCasterGeometry,
				plan.vertexOffset, plan.indexOffset ) ) {
		return false;
	}

	for ( int alphaIndex = 0; alphaIndex < caster.alphaStageCount;
			++alphaIndex ) {
		if ( transaction.alphaPlanCount
				>= CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_ALPHA_STAGES ) {
			return false;
		}
		const classicInteractionDomainShadowAlphaStage_t *stage =
			R_ClassicInteractionDomain_ShadowAlphaStage( caster,
				alphaIndex );
		float alphaMode = 0.0f;
		VkDescriptorSet imageSet = VK_NULL_HANDLE;
		if ( stage == NULL || stage->textureResourceId == 0
				|| stage->alphaScale <= 0.0f
				|| !VK_ShadowMap_AlphaTestModeValue(
					stage->alphaTestMode, alphaMode )
				|| !std::isfinite( stage->alphaTestValue )
				|| !std::isfinite( stage->alphaScale )
				|| !std::isfinite( stage->alphaHashMode )
				|| !VK_ClassicShadow_FloatsFinite(
					&stage->textureMatrix[ 0 ][ 0 ], 8 )
				|| !VK_ClassicShadow_ResolveDescriptor(
					stage->textureResourceId, imageSet ) ) {
			return false;
		}
		vkClassicShadowAlphaPlan_t &alphaPlan =
			transaction.alphaPlans[ transaction.alphaPlanCount++ ];
		alphaPlan.stage = stage;
		alphaPlan.imageSet = imageSet;
		plan.alphaCount++;
	}

	casterPlanIndex = transaction.casterPlanCount++;
	return true;
}

static bool VK_ClassicShadow_AddCasterChain(
		const classicInteractionDomainLight_t &light,
		const classicInteractionDomainShadowChain_t chain,
		vkClassicShadowPassPlan_t &passPlan,
		int &mappedCasters, int &drawableCasters, int &noopCasters ) {
	vkClassicShadowTransaction_t &transaction =
		vkClassicShadowTransaction;
	const int chainCount = light.shadowCasterCount[ chain ];
	if ( chainCount < 0 ) {
		return false;
	}
	for ( int i = 0; i < chainCount; ++i ) {
		const classicInteractionDomainShadowCaster_t *caster =
			R_ClassicInteractionDomain_LightShadowCaster( light, chain, i );
		if ( caster == NULL || caster->chain != chain
				|| caster->legacyViewLight != light.legacyViewLight ) {
			return false;
		}
		mappedCasters++;
		if ( caster->disposition
				== CLASSIC_INTERACTION_SHADOW_CASTER_NOOP_EMPTY ) {
			if ( !R_ClassicInteractionDomain_ShadowCasterNoopValid( *caster ) ) {
				return false;
			}
			noopCasters++;
			continue;
		}
		int planIndex = -1;
		if ( transaction.casterRefCount >= VK_CLASSIC_SHADOW_MAX_CASTER_REFS
				|| !VK_ClassicShadow_PrepareCaster( *caster, planIndex ) ) {
			return false;
		}
		transaction.casterRefs[ transaction.casterRefCount++ ] = planIndex;
		passPlan.casterRefCount++;
		drawableCasters++;
	}
	return true;
}

static bool VK_ClassicShadow_ValidatePhysicalPass(
		const classicInteractionDomainView_t &view,
		const classicInteractionDomainShadowMapPass_t &sealed,
		const vkShadowLightState_t &light,
		const vkShadowPassState_t &pass,
		const vkShadowReceiverPass_t receiver ) {
	const bool point = sealed.lightClass == SHADOWMAP_LIGHT_POINT;
	if ( !pass.valid || light.pointLight != point
			|| pass.resourcePass < VK_SHADOW_RECEIVER_LOCAL
			|| pass.resourcePass >= VK_SHADOW_RECEIVER_PASS_COUNT
			|| sealed.resourceAlias
				!= ( pass.resourcePass != receiver )
			|| sealed.resourceOwner
				!= static_cast<classicInteractionDomainReceiver_t>(
					pass.resourcePass ) ) {
		return false;
	}
	// A composed pass takes its static depth from a resident entry (restored,
	// shared with the light's LOCAL pass, or published in this view from the
	// sealed static chains alone) and draws the sealed live chains over a
	// copy, exactly as the classic walk schedules it. Only a record that
	// permits composition may own one; every other pass is an exact hit, a
	// publication of its whole plan, or scratch.
	const bool composed = pass.composeDynamic || pass.sharesStatic;
	if ( composed ) {
		if ( !sealed.allowCacheCompose || !sealed.hasDynamicCasters
				|| ( pass.cacheUpdate && !sealed.allowCacheUpdate ) ) {
			return false;
		}
	} else {
		if ( pass.cacheHit && !sealed.allowCacheReuse ) {
			return false;
		}
		if ( pass.cacheUpdate && !sealed.allowCacheUpdate ) {
			return false;
		}
		if ( !pass.cacheHit && !pass.cacheUpdate && !sealed.allowScratch ) {
			return false;
		}
	}
	// The physical cache signature is built from the live caster state.  Reject
	// any drift after the front end sealed the pass so a cache hit cannot use
	// different culling/bias, and freshly rendered sealed contents cannot be
	// published under a mismatched live signature.
	if ( light.vLight == NULL
			|| sealed.casterSignature
				!= light.vLight->shadowMapCasterSignature
			|| sealed.hashedAlpha != r_shadowMapHashedAlpha.GetBool()
			|| sealed.stableAlphaHash
				!= r_shadowMapStableAlphaHash.GetBool()
			|| sealed.casterCullMode != R_ShadowMapCasterCullingMode()
			|| idMath::Fabs( sealed.polygonFactor
				- r_shadowMapPolygonFactor.GetFloat() ) > 0.00001f
			|| idMath::Fabs( sealed.polygonOffset
				- r_shadowMapPolygonOffset.GetFloat() ) > 0.00001f ) {
		return false;
	}

	if ( point ) {
		if ( !sealed.point.valid || sealed.point.faceCount != 6
				|| sealed.point.faceSize != light.tileSize
				|| sealed.point.farDistance != light.pointFar
				|| sealed.point.lightOrigin[ 0 ] != light.pointLightOrigin[ 0 ]
				|| sealed.point.lightOrigin[ 1 ] != light.pointLightOrigin[ 1 ]
				|| sealed.point.lightOrigin[ 2 ] != light.pointLightOrigin[ 2 ]
				|| pass.pointSet == VK_NULL_HANDLE ) {
			return false;
		}
		// the scratch cube the receivers sample once the live chains are in
		if ( composed && VK_ShadowMap_PointComposeTarget( pass ) == NULL ) {
			return false;
		}
		if ( pass.sharesStatic && !pass.cacheHit ) {
			// the LOCAL pass publishes the static source in this view
			return pass.cacheEntry >= 0
				&& pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS
				&& vkShadow.pointCache[ pass.cacheEntry ].reserved
				&& vkShadow.pointCache[ pass.cacheEntry ].cube.image
					!= VK_NULL_HANDLE;
		}
		if ( pass.cacheHit ) {
			const vkPointShadowCacheEntry_t *cache =
				pass.cacheEntry >= 0
					&& pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS
				? &vkShadow.pointCache[ pass.cacheEntry ] : NULL;
			return cache != NULL && cache->valid && cache->reserved
				&& cache->generation == tr.videoRestartCount
				&& cache->renderWorld == view.viewDef->renderWorld
				&& cache->signature == pass.cacheSignature
				&& cache->size == light.tileSize
				&& cache->cube.image != VK_NULL_HANDLE
				&& cache->cube.layout
					== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		}
		const vkPointShadowCube_t *cube = NULL;
		if ( pass.cacheUpdate && pass.cacheEntry >= 0
				&& pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS
				&& vkShadow.pointCache[ pass.cacheEntry ].reserved ) {
			cube = &vkShadow.pointCache[ pass.cacheEntry ].cube;
		} else if ( pass.cubeIndex >= 0
				&& pass.cubeIndex < VK_SHADOW_MAX_POINT_CUBES ) {
			cube = &vkShadow.pointCubes[ pass.cubeIndex ];
		}
		return cube != NULL && cube->image != VK_NULL_HANDLE;
	}

	if ( !sealed.projected.state.valid
			|| !VK_ClassicShadow_ProjectedStateMatches(
				sealed.projected.state, light.projectedState )
			|| light.tileSize != sealed.projected.state.tileSize
			|| vkShadow.atlasImage == VK_NULL_HANDLE ) {
		return false;
	}
	if ( pass.cacheHit ) {
		const vkProjectedShadowCacheEntry_t *cache =
			pass.cacheEntry >= 0
				&& pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS
			? &vkShadow.projectedCache[ pass.cacheEntry ] : NULL;
		return cache != NULL && cache->valid && cache->reserved
			&& cache->generation == tr.videoRestartCount
			&& cache->renderWorld == view.viewDef->renderWorld
			&& cache->signature == pass.cacheSignature
			&& cache->tileSize == light.tileSize
			&& cache->blockSize
				== VK_ShadowMap_ProjectedBlockSize( light )
			&& VK_ShadowMap_ProjectedEntryHoldsContent( *cache );
	}
	// A publication, and a pass restored from the entry its LOCAL pass
	// publishes in this view, both need that reserved entry.
	return !( pass.cacheUpdate || pass.sharesStatic ) || ( pass.cacheEntry >= 0
		&& pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS
		&& vkShadow.projectedCache[ pass.cacheEntry ].reserved
		&& vkShadow.projectedCache[ pass.cacheEntry ].image
			!= VK_NULL_HANDLE );
}

void VK_ShadowMap_AbortClassicInteractionView(
		const classicInteractionDomainView_t *view ) {
	if ( !vkClassicShadowTransaction.active ) {
		return;
	}
	if ( view != NULL && vkClassicShadowTransaction.view != view ) {
		return;
	}
	if ( vkClassicShadowTransaction.ownsPreparedLights ) {
		VK_ShadowMap_ReleasePreparedLights( false );
	}
	memset( &vkClassicShadowTransaction, 0,
		offsetof( vkClassicShadowTransaction_t, passPlans ) );
}

bool VK_ShadowMap_PreflightClassicInteractionView(
		const classicInteractionDomainView_t *view ) {
	VK_ShadowMap_AbortClassicInteractionView( NULL );
	memset( &vkClassicShadowTransaction, 0,
		offsetof( vkClassicShadowTransaction_t, passPlans ) );
	vkClassicShadowTransaction_t &transaction =
		vkClassicShadowTransaction;
	transaction.active = true;
	transaction.view = view;
	if ( view == NULL || !view->ready || view->viewDef == NULL
			|| view->shadowMapPassCount < 0
			|| view->shadowMapPassCount
				> CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_MAP_PASSES ) {
		VK_ShadowMap_AbortClassicInteractionView( view );
		return false;
	}
	if ( view->shadowMapPassCount == 0 ) {
		transaction.ready = true;
		return true;
	}

	transaction.cmd = VK_Exec_ActiveCmd();
	transaction.frameSlot = VK_Exec_ActiveFrameSlot();
	transaction.layout = VK_Exec_BasePipelineLayout();
	transaction.projectedCasterPipeline = VK_Exec_CasterPipeline();
	transaction.pointCasterPipeline = VK_Exec_PointCasterPipeline();
	if ( transaction.cmd == VK_NULL_HANDLE || transaction.frameSlot < 0
			|| transaction.frameSlot >= VK_FRAMES_IN_FLIGHT
			|| transaction.layout == VK_NULL_HANDLE
			|| globalImages == NULL || globalImages->whiteImage == NULL
			|| !globalImages->whiteImage->IsLoaded()
			|| globalImages->whiteImage->IsDefaulted() ) {
		VK_ShadowMap_AbortClassicInteractionView( view );
		return false;
	}
	transaction.whiteSet = VK_Exec_ImageDescriptor(
		globalImages->whiteImage->GetDeviceHandle(), true );
	if ( transaction.whiteSet == VK_NULL_HANDLE ) {
		VK_ShadowMap_AbortClassicInteractionView( view );
		return false;
	}
	transaction.ownsPreparedLights = true;
	// Shared ownership may atomically hand the whole view back to the legacy
	// executor, whose own preparation will re-evaluate the active target.  Let
	// optional maps obey the ordinary budget here; if even one sealed pass is
	// denied, reconciliation below aborts every private reservation and no
	// shared attachment write has occurred. Correctness-required maps still
	// bypass the budget through their incomplete-stencil mask.
	if ( VK_ShadowMap_PrepareViewLights( view->viewDef, true ) <= 0 ) {
		VK_ShadowMap_AbortClassicInteractionView( view );
		return false;
	}

	int reconciledPasses = 0;
	for ( int lightIndex = 0; lightIndex < view->lightCount; ++lightIndex ) {
		const classicInteractionDomainLight_t *light =
			R_ClassicInteractionDomain_ViewLight( *view, lightIndex );
		if ( light == NULL || light->legacyViewLight == NULL ) {
			VK_ShadowMap_AbortClassicInteractionView( view );
			return false;
		}
		const vkShadowLightState_t *physicalLight =
			VK_ShadowMap_LightState( light->legacyViewLight );

		for ( int receiverIndex = CLASSIC_INTERACTION_RECEIVER_LOCAL;
				receiverIndex <= CLASSIC_INTERACTION_RECEIVER_GLOBAL;
				++receiverIndex ) {
			const classicInteractionDomainReceiver_t domainReceiver =
				static_cast<classicInteractionDomainReceiver_t>( receiverIndex );
			const classicInteractionDomainShadowMapPass_t *sealed =
				R_ClassicInteractionDomain_LightShadowMapPass(
					*light, domainReceiver );
			if ( sealed == NULL ) {
				continue;
			}
			if ( transaction.passPlanCount
					>= CLASSIC_INTERACTION_DOMAIN_MAX_SHADOW_MAP_PASSES
					|| physicalLight == NULL
					|| sealed->legacyViewLight != light->legacyViewLight
					|| sealed->lightIndex != view->firstLight + lightIndex
					|| sealed->receiver != domainReceiver
					|| ( sealed->disposition
						!= CLASSIC_INTERACTION_SHADOW_MAP_PASS_MAPPED
						&& sealed->disposition
							!= CLASSIC_INTERACTION_SHADOW_MAP_PASS_HYBRID )
					|| !sealed->mapRequired
					|| ( sealed->disposition
						== CLASSIC_INTERACTION_SHADOW_MAP_PASS_MAPPED
						&& !sealed->mapComplete )
					|| ( sealed->disposition
						== CLASSIC_INTERACTION_SHADOW_MAP_PASS_HYBRID
						&& !sealed->hybridComplete )
					|| sealed->hasTranslucentCasters ) {
				VK_ShadowMap_AbortClassicInteractionView( view );
				return false;
			}
			const vkShadowReceiverPass_t receiver =
				static_cast<vkShadowReceiverPass_t>( receiverIndex );
			const vkShadowPassState_t *physicalPass =
				VK_ShadowMap_PassState( physicalLight, receiver );
			if ( physicalPass == NULL
					|| !VK_ClassicShadow_ValidatePhysicalPass( *view,
						*sealed, *physicalLight, *physicalPass, receiver ) ) {
				VK_ShadowMap_AbortClassicInteractionView( view );
				return false;
			}

			vkClassicShadowPassPlan_t &passPlan =
				transaction.passPlans[ transaction.passPlanCount++ ];
			memset( &passPlan, 0, sizeof( passPlan ) );
			passPlan.light = light;
			passPlan.pass = sealed;
			passPlan.physicalLight = physicalLight;
			passPlan.physicalPass = physicalPass;
			passPlan.receiver = receiver;
			passPlan.resourceOwner = physicalPass->resourcePass == receiver;
			passPlan.firstCasterRef = transaction.casterRefCount;

			int mappedCasters = 0;
			int drawableCasters = 0;
			int noopCasters = 0;
			const classicInteractionDomainShadowChain_t chains[] = {
				CLASSIC_INTERACTION_SHADOW_CHAIN_MAP_GLOBAL_STATIC,
				CLASSIC_INTERACTION_SHADOW_CHAIN_MAP_GLOBAL_DYNAMIC,
				CLASSIC_INTERACTION_SHADOW_CHAIN_MAP_LOCAL_STATIC,
				CLASSIC_INTERACTION_SHADOW_CHAIN_MAP_LOCAL_DYNAMIC
			};
			const int chainCount = receiver == VK_SHADOW_RECEIVER_GLOBAL
				? 4 : 2;
			for ( int chainIndex = 0; chainIndex < chainCount;
					++chainIndex ) {
				if ( !VK_ClassicShadow_AddCasterChain( *light,
						chains[ chainIndex ], passPlan, mappedCasters,
						drawableCasters, noopCasters ) ) {
					VK_ShadowMap_AbortClassicInteractionView( view );
					return false;
				}
			}
			if ( mappedCasters != sealed->mappedCasterCount
					|| drawableCasters != sealed->drawableMappedCasters
					|| noopCasters != sealed->noopMappedCasters ) {
				VK_ShadowMap_AbortClassicInteractionView( view );
				return false;
			}

			// Counted as the classic walk counts them (VK_ShadowMap_RenderAtlas):
			// a projected pass restored from its LOCAL pass's entry renders
			// nothing fresh, and a composed pass of either kind owes a copy
			// plus its live chains.
			if ( passPlan.resourceOwner ) {
				if ( physicalLight->pointLight ) {
					if ( physicalPass->cacheHit ) {
						transaction.pointHitCount++;
					} else {
						transaction.pointFreshCount++;
					}
					if ( physicalPass->composeDynamic ) {
						transaction.pointComposeCount++;
					}
				} else {
					transaction.projectedCount++;
					if ( !physicalPass->cacheHit
							&& !physicalPass->sharesStatic ) {
						transaction.projectedFreshCount++;
					}
					if ( physicalPass->composeDynamic
							|| physicalPass->sharesStatic ) {
						transaction.projectedComposeCount++;
					}
				}
			}
			reconciledPasses++;
		}
	}
	int physicalPassCount = 0;
	for ( int physicalLightIndex = 0;
			physicalLightIndex < vkShadow.numLights; ++physicalLightIndex ) {
		const vkShadowLightState_t &physical =
			vkShadow.lights[ physicalLightIndex ];
		for ( int receiverIndex = 0;
				receiverIndex < VK_SHADOW_RECEIVER_PASS_COUNT;
				++receiverIndex ) {
			if ( !physical.passes[ receiverIndex ].valid ) {
				continue;
			}
			bool found = false;
			for ( int planIndex = 0;
					planIndex < transaction.passPlanCount; ++planIndex ) {
				const vkClassicShadowPassPlan_t &plan =
					transaction.passPlans[ planIndex ];
				if ( plan.physicalLight == &physical
						&& plan.receiver == receiverIndex ) {
					found = true;
					break;
				}
			}
			if ( !found ) {
				VK_ShadowMap_AbortClassicInteractionView( view );
				return false;
			}
			physicalPassCount++;
		}
	}

	if ( reconciledPasses != view->shadowMapPassCount
			|| transaction.passPlanCount != view->shadowMapPassCount
			|| physicalPassCount != transaction.passPlanCount
			|| transaction.projectedCount + transaction.pointFreshCount
				+ transaction.pointHitCount <= 0
			|| ( ( transaction.projectedFreshCount > 0
					|| transaction.projectedComposeCount > 0 )
				&& transaction.projectedCasterPipeline == VK_NULL_HANDLE )
			|| ( ( transaction.pointFreshCount > 0
					|| transaction.pointComposeCount > 0 )
				&& transaction.pointCasterPipeline == VK_NULL_HANDLE ) ) {
		VK_ShadowMap_AbortClassicInteractionView( view );
		return false;
	}

	transaction.ready = true;
	return true;
}

static const vkClassicShadowPassPlan_t *VK_ClassicShadow_FindPassPlan(
		const vkShadowLightState_t *light,
		const vkShadowReceiverPass_t receiver ) {
	for ( int i = 0; i < vkClassicShadowTransaction.passPlanCount; ++i ) {
		const vkClassicShadowPassPlan_t &plan =
			vkClassicShadowTransaction.passPlans[ i ];
		if ( plan.physicalLight == light && plan.receiver == receiver ) {
			return &plan;
		}
	}
	return NULL;
}

static VkCullModeFlags VK_ClassicShadow_EffectiveCull(
		const vkClassicShadowCasterPlan_t &casterPlan,
		const classicInteractionDomainShadowMapPass_t &pass ) {
	// casterPlan.cullMode is the material's own orientation, already checked
	// when the plan was built
	const int materialCull = casterPlan.cullMode == VK_CULL_MODE_NONE
		? CT_TWO_SIDED
		: ( casterPlan.cullMode == VK_CULL_MODE_BACK_BIT
			? CT_BACK_SIDED : CT_FRONT_SIDED );
	return VK_ShadowMap_CasterFacesCullMode(
		R_ShadowMapCasterFaces( pass.casterCullMode, pass.legacyViewLight,
			pass.casterWindingMirrored, true,
			casterPlan.caster->perfectHull,
			casterPlan.caster->modelMatrix, casterPlan.caster->boundsMin,
			casterPlan.caster->boundsMax, materialCull ) );
}

static void VK_ClassicShadow_DrawCaster(
		vkCasterPassCtx_t &ctx,
		const vkClassicShadowCasterPlan_t &casterPlan,
		const classicInteractionDomainShadowMapPass_t &pass,
		const vkCasterPush_t &basePush ) {
	const classicInteractionDomainShadowCaster_t &caster =
		*casterPlan.caster;
	const VkCullModeFlags cullMode =
		VK_ClassicShadow_EffectiveCull( casterPlan, pass );
	if ( cullMode != ctx.boundCullMode ) {
		ctx.boundCullMode = cullMode;
		vkCmdSetCullMode( ctx.cmd, cullMode );
	}
	VK_Exec_BindPreparedTriGeometry( ctx.cmd, ctx.slot,
		casterPlan.vertexOffset, casterPlan.indexOffset );

	const int drawCount = casterPlan.alphaCount > 0
		? casterPlan.alphaCount : 1;
	for ( int alphaIndex = 0; alphaIndex < drawCount; ++alphaIndex ) {
		vkCasterPush_t push = basePush;
		VkDescriptorSet imageSet = ctx.whiteSet;
		if ( casterPlan.alphaCount > 0 ) {
			const vkClassicShadowAlphaPlan_t &alphaPlan =
				vkClassicShadowTransaction.alphaPlans[
					casterPlan.firstAlpha + alphaIndex ];
			const classicInteractionDomainShadowAlphaStage_t &stage =
				*alphaPlan.stage;
			imageSet = alphaPlan.imageSet;
			push.alphaS[ 0 ] = stage.textureMatrix[ 0 ][ 0 ];
			push.alphaS[ 1 ] = stage.textureMatrix[ 0 ][ 1 ];
			push.alphaS[ 3 ] = stage.textureMatrix[ 0 ][ 3 ];
			push.alphaT[ 0 ] = stage.textureMatrix[ 1 ][ 0 ];
			push.alphaT[ 1 ] = stage.textureMatrix[ 1 ][ 1 ];
			push.alphaT[ 3 ] = stage.textureMatrix[ 1 ][ 3 ];
			VK_ShadowMap_AlphaTestModeValue( stage.alphaTestMode,
				push.params[ 0 ] );
			push.params[ 1 ] = stage.alphaTestValue;
			push.params[ 2 ] = stage.alphaScale;
			push.params[ 3 ] = stage.alphaHashMode;
		}
		if ( imageSet != ctx.boundImageSet ) {
			ctx.boundImageSet = imageSet;
			vkCmdBindDescriptorSets( ctx.cmd,
				VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.layout,
				0, 1, &imageSet, 0, NULL );
		}
		vkCmdPushConstants( ctx.cmd, ctx.layout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
		vkCmdDrawIndexed( ctx.cmd,
			static_cast<uint32_t>( caster.selectedIndexCount ),
			1, 0, 0, 0 );
		vkShadow.casterDraws++;
		vkShadow.casterIndexes += caster.selectedIndexCount;
		backEnd.pc.c_shadowElements++;
		backEnd.pc.c_shadowIndexes += caster.selectedIndexCount;
		backEnd.pc.c_shadowVertexes += caster.vertexCount;
	}
}

static bool VK_ClassicShadow_CasterOutsideCascade(
		const vkClassicShadowCasterPlan_t &casterPlan,
		const classicInteractionDomainShadowMapPass_t &pass,
		const int cascadeIndex ) {
	const classicInteractionDomainShadowCaster_t &caster =
		*casterPlan.caster;
	const shadowMapProjectedLightState_t &projected = pass.projected.state;
	if ( projected.cascadeCount <= 1 ) {
		return false;
	}
	const int safeCascade = idMath::ClampInt( 0,
		SHADOWMAP_PROJECTED_MAX_CASCADES - 1, cascadeIndex );
	const idPlane *planes = projected.clipPlanes[ safeCascade ];
	int outsideMask = 0x0f;
	for ( int cornerIndex = 0; cornerIndex < 8; ++cornerIndex ) {
		const idVec3 local(
			caster.boundsMin[ 0 ] + ( ( cornerIndex & 1 ) != 0
				? caster.boundsMax[ 0 ] - caster.boundsMin[ 0 ] : 0.0f ),
			caster.boundsMin[ 1 ] + ( ( cornerIndex & 2 ) != 0
				? caster.boundsMax[ 1 ] - caster.boundsMin[ 1 ] : 0.0f ),
			caster.boundsMin[ 2 ] + ( ( cornerIndex & 4 ) != 0
				? caster.boundsMax[ 2 ] - caster.boundsMin[ 2 ] : 0.0f ) );
		idVec3 world;
		R_LocalPointToGlobal( caster.modelMatrix, local, world );
		const float w = planes[ 3 ].Distance( world );
		if ( w <= 1.0e-5f ) {
			return false;
		}
		int mask = 0;
		if ( planes[ 0 ].Distance( world ) < -w ) {
			mask |= 1;
		} else if ( planes[ 0 ].Distance( world ) > w ) {
			mask |= 2;
		}
		if ( planes[ 1 ].Distance( world ) < -w ) {
			mask |= 4;
		} else if ( planes[ 1 ].Distance( world ) > w ) {
			mask |= 8;
		}
		outsideMask &= mask;
		if ( outsideMask == 0 ) {
			return false;
		}
	}
	return outsideMask != 0;
}

// The sealed chains a scope draws: a composed pass publishes its static
// chains alone and draws its live chains over the restored copy, as the
// classic walk does with the light's own chains (VK_ShadowMap_DrawPassCasters).
static bool VK_ClassicShadow_ChainSelected(
		const classicInteractionDomainShadowChain_t chain,
		const vkShadowChainSelect_t select ) {
	const bool liveChain =
		chain == CLASSIC_INTERACTION_SHADOW_CHAIN_MAP_GLOBAL_DYNAMIC
		|| chain == CLASSIC_INTERACTION_SHADOW_CHAIN_MAP_LOCAL_DYNAMIC;
	return select == VK_SHADOW_CHAINS_ALL
		|| ( select == VK_SHADOW_CHAINS_DYNAMIC_ONLY ) == liveChain;
}

static int VK_ClassicShadow_DrawProjectedPass(
		vkCasterPassCtx_t &ctx,
		const vkClassicShadowPassPlan_t &passPlan,
		const int cascadeIndex, const vkShadowChainSelect_t select ) {
	const classicInteractionDomainShadowMapPass_t &pass = *passPlan.pass;
	const int safeCascade = idMath::ClampInt( 0,
		SHADOWMAP_PROJECTED_MAX_CASCADES - 1, cascadeIndex );
	const idPlane *clipPlanes = pass.projected.state.clipPlanes[
		safeCascade ];
	float clipMatrix[ 16 ];
	R_ShadowMapClipPlanesToGLMatrix( clipPlanes, clipMatrix );
	int draws = 0;
	for ( int i = 0; i < passPlan.casterRefCount; ++i ) {
		const vkClassicShadowCasterPlan_t &casterPlan =
			vkClassicShadowTransaction.casterPlans[
				vkClassicShadowTransaction.casterRefs[
					passPlan.firstCasterRef + i ] ];
		if ( !VK_ClassicShadow_ChainSelected( casterPlan.caster->chain,
				select )
				|| VK_ClassicShadow_CasterOutsideCascade(
					casterPlan, pass, safeCascade ) ) {
			continue;
		}
		const classicInteractionDomainShadowCaster_t &caster =
			*casterPlan.caster;
		vkCasterPush_t push;
		memset( &push, 0, sizeof( push ) );
		float mvpGL[ 16 ];
		myGlMultMatrix( caster.modelMatrix, clipMatrix, mvpGL );
		VK_FixupClipSpaceZ( push.mvp, mvpGL );
		idPlane localDepthPlane;
		R_GlobalPlaneToLocal( caster.modelMatrix, clipPlanes[ 2 ],
			localDepthPlane );
		memcpy( push.depthRow, localDepthPlane.ToFloatPtr(),
			sizeof( push.depthRow ) );
		VK_ShadowMap_SetPushAlphaIdentity( push );
		push.alphaS[ 2 ] = pass.polygonFactor;
		push.alphaT[ 2 ] = pass.polygonOffset
			* ( 1.0f / 16777216.0f );
		VK_ClassicShadow_DrawCaster( ctx, casterPlan, pass, push );
		draws++;
	}
	return draws;
}

static int VK_ClassicShadow_DrawPointPass(
		vkCasterPassCtx_t &ctx,
		const vkClassicShadowPassPlan_t &passPlan,
		const float faceViewMatrix[ 16 ], const float projRow[ 2 ], const int cubeFace,
		const vkShadowChainSelect_t select ) {
	const classicInteractionDomainShadowMapPass_t &pass = *passPlan.pass;
	int draws = 0;
	for ( int i = 0; i < passPlan.casterRefCount; ++i ) {
		const vkClassicShadowCasterPlan_t &casterPlan =
			vkClassicShadowTransaction.casterPlans[
				vkClassicShadowTransaction.casterRefs[
					passPlan.firstCasterRef + i ] ];
		if ( !VK_ClassicShadow_ChainSelected( casterPlan.caster->chain,
				select ) ) {
			continue;
		}
		const classicInteractionDomainShadowCaster_t &caster =
			*casterPlan.caster;
		if ( pass.legacyViewLight != NULL ) {
			vkShadow.pointCasterFaceTests++;
			if ( R_ShadowMapCasterOutsidePointFace( pass.legacyViewLight,
					caster.modelMatrix, caster.boundsMin, caster.boundsMax,
					cubeFace ) ) {
				vkShadow.pointCasterFaceCulled++;
				continue;
			}
		}
		vkCasterPush_t push;
		memset( &push, 0, sizeof( push ) );
		myGlMultMatrix( caster.modelMatrix, faceViewMatrix, push.mvp );
		push.depthRow[ 0 ] = projRow[ 0 ];
		push.depthRow[ 1 ] = projRow[ 1 ];
		push.depthRow[ 2 ] = pass.point.farDistance;
		push.depthRow[ 3 ] = static_cast<float>( cubeFace );
		VK_ShadowMap_SetPushAlphaIdentity( push );
		push.alphaS[ 2 ] = pass.polygonFactor;
		push.alphaT[ 2 ] = pass.polygonOffset
			* ( 1.0f / 16777216.0f );
		VK_ClassicShadow_DrawCaster( ctx, casterPlan, pass, push );
		draws++;
	}
	return draws;
}

/*
====================
VK_ShadowMap_RenderAtlas

GPU phase: suspend the main rendering scope, render every prepared
projected ownership pass into its atlas cascade block inside one depth-only
dynamic-rendering scope, render every prepared point ownership pass into
its depth cube (six per-face scopes), transition everything for fragment
compare sampling, and resume the main scope with loadOp LOAD.
====================
*/

static VkImageMemoryBarrier2 VK_ShadowMap_MakeImageBarrier(
		VkImage image, const uint32_t layerCount,
		const VkImageLayout oldLayout,
		const VkImageLayout newLayout,
		const VkPipelineStageFlags2 srcStageMask,
		const VkAccessFlags2 srcAccessMask,
		const VkPipelineStageFlags2 dstStageMask,
		const VkAccessFlags2 dstAccessMask ) {
	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	barrier.srcStageMask = srcStageMask;
	barrier.srcAccessMask = srcAccessMask;
	barrier.dstStageMask = dstStageMask;
	barrier.dstAccessMask = dstAccessMask;
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask =
			VK_ShadowMap_DepthAspectMask();
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = layerCount;
	return barrier;
}

static void VK_ShadowMap_FlushImageBarriers( VkCommandBuffer cmd,
		const VkImageMemoryBarrier2 *barriers, const uint32_t count ) {
	if ( count == 0 ) {
		return;
	}
	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = count;
	dep.pImageMemoryBarriers = barriers;
	vkCmdPipelineBarrier2( cmd, &dep );
}

static void VK_ShadowMap_ImageBarrier( VkCommandBuffer cmd,
		VkImage image, const uint32_t layerCount,
		const VkImageLayout oldLayout,
		const VkImageLayout newLayout,
		const VkPipelineStageFlags2 srcStageMask,
		const VkAccessFlags2 srcAccessMask,
		const VkPipelineStageFlags2 dstStageMask,
		const VkAccessFlags2 dstAccessMask ) {
	const VkImageMemoryBarrier2 barrier = VK_ShadowMap_MakeImageBarrier(
			image, layerCount, oldLayout, newLayout,
			srcStageMask, srcAccessMask, dstStageMask, dstAccessMask );
	VK_ShadowMap_FlushImageBarriers( cmd, &barrier, 1 );
}

static void VK_ShadowMap_CopyDepthTile( VkCommandBuffer cmd,
		VkImage srcImage, const int srcX, const int srcY,
		VkImage dstImage, const int dstX, const int dstY,
		const int size ) {
	VkImageCopy2 region;
	memset( &region, 0, sizeof( region ) );
	region.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	region.srcSubresource.layerCount = 1;
	region.srcOffset.x = srcX;
	region.srcOffset.y = srcY;
	region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	region.dstSubresource.layerCount = 1;
	region.dstOffset.x = dstX;
	region.dstOffset.y = dstY;
	region.extent.width = (uint32_t)size;
	region.extent.height = (uint32_t)size;
	region.extent.depth = 1;

	VkCopyImageInfo2 copy;
	memset( &copy, 0, sizeof( copy ) );
	copy.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2;
	copy.srcImage = srcImage;
	copy.srcImageLayout = srcImage == dstImage
			? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	copy.dstImage = dstImage;
	copy.dstImageLayout = srcImage == dstImage
			? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	copy.regionCount = 1;
	copy.pRegions = &region;
	vkCmdCopyImage2( cmd, &copy );
}

// Moves a resident projected tile between the layouts its uses need. The
// record carries the layout its last use left, in command order, so each
// transition names that use as its source.
static bool VK_ShadowMap_AppendProjectedTransition(
		vkProjectedShadowCacheEntry_t &entry,
		const VkImageLayout newLayout,
		VkImageMemoryBarrier2 *barriers,
		uint32_t &barrierCount,
		const uint32_t maxBarriers ) {
	if ( entry.image == VK_NULL_HANDLE || entry.layout == newLayout ) {
		return false;
	}
	const VkImageLayout layouts[ 2 ] = { entry.layout, newLayout };
	VkPipelineStageFlags2 stages[ 2 ];
	VkAccessFlags2 access[ 2 ];
	for ( int i = 0 ; i < 2 ; i++ ) {
		switch ( layouts[ i ] ) {
		case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
			stages[ i ] = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			access[ i ] = VK_ACCESS_2_TRANSFER_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			stages[ i ] = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			access[ i ] = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			stages[ i ] = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			access[ i ] = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			break;
		default:
			// a new image: nothing to wait for and nothing to keep
			stages[ i ] = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
			access[ i ] = 0;
			break;
		}
	}
	if ( barrierCount < maxBarriers ) {
		barriers[ barrierCount++ ] = VK_ShadowMap_MakeImageBarrier(
				entry.image, 1, entry.layout, newLayout,
				stages[ 0 ], access[ 0 ], stages[ 1 ], access[ 1 ] );
		entry.layout = newLayout;
		return true;
	}
	return false;
}

static bool VK_ShadowMap_AppendComposeTransition(
		vkProjectedComposeTile_t &tile,
		const VkImageLayout newLayout,
		VkImageMemoryBarrier2 *barriers,
		uint32_t &barrierCount,
		const uint32_t maxBarriers ) {
	if ( tile.image == VK_NULL_HANDLE || tile.layout == newLayout ) {
		return false;
	}
	const VkImageLayout layouts[ 2 ] = { tile.layout, newLayout };
	VkPipelineStageFlags2 stages[ 2 ];
	VkAccessFlags2 access[ 2 ];
	for ( int i = 0 ; i < 2 ; i++ ) {
		switch ( layouts[ i ] ) {
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			stages[ i ] = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			access[ i ] = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
			stages[ i ] = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
					| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
			access[ i ] = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
					| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			stages[ i ] = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			access[ i ] = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			break;
		default:
			stages[ i ] = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
			access[ i ] = 0;
			break;
		}
	}
	if ( barrierCount < maxBarriers ) {
		barriers[ barrierCount++ ] = VK_ShadowMap_MakeImageBarrier(
				tile.image, 1, tile.layout, newLayout,
				stages[ 0 ], access[ 0 ], stages[ 1 ], access[ 1 ] );
		tile.layout = newLayout;
		return true;
	}
	return false;
}

static void VK_ShadowMap_CopyDepthRects( VkCommandBuffer cmd,
		VkImage srcImage, VkImage dstImage,
		const VkRect2D *rects, const int rectCount ) {
	if ( rectCount <= 0 ) {
		return;
	}
	VkImageCopy2 regions[ SHADOWMAP_PROJECTED_MAX_CASCADES ];
	uint32_t regionCount = 0;
	for ( int i = 0 ; i < rectCount && regionCount < SHADOWMAP_PROJECTED_MAX_CASCADES ; i++ ) {
		if ( rects[ i ].extent.width == 0 || rects[ i ].extent.height == 0 ) {
			continue;
		}
		VkImageCopy2 &r = regions[ regionCount++ ];
		memset( &r, 0, sizeof( r ) );
		r.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
		r.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		r.srcSubresource.layerCount = 1;
		r.srcOffset.x = rects[ i ].offset.x;
		r.srcOffset.y = rects[ i ].offset.y;
		r.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		r.dstSubresource.layerCount = 1;
		r.dstOffset.x = rects[ i ].offset.x;
		r.dstOffset.y = rects[ i ].offset.y;
		r.extent.width = rects[ i ].extent.width;
		r.extent.height = rects[ i ].extent.height;
		r.extent.depth = 1;
	}
	if ( regionCount == 0 ) {
		return;
	}
	VkCopyImageInfo2 copy;
	memset( &copy, 0, sizeof( copy ) );
	copy.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2;
	copy.srcImage = srcImage;
	copy.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	copy.dstImage = dstImage;
	copy.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	copy.regionCount = regionCount;
	copy.pRegions = regions;
	vkCmdCopyImage2( cmd, &copy );
}

// Projects an AABB into a cascade tile's Vulkan image pixel coordinates
// (negative-height viewport: y=0 at top, y=tileSize at bottom). Expands to
// the full cascade tile whenever any corner lies behind or near the clip w=0
// plane so dynamic shadows are never clipped or left behind as ghosts.
static void VK_ShadowMap_AccumulateBoundsRect(
		const idPlane clipPlanes[ 4 ], const float modelMatrix[ 16 ],
		const idVec3 &boundsMin, const idVec3 &boundsMax,
		const int cascadeTileX, const int cascadeTileY, const int tileSize,
		int &minX, int &minY, int &maxX, int &maxY, bool &hasRect ) {
	static const int kPadPixels = 8;
	const int tileRight = cascadeTileX + tileSize;
	const int tileBottom = cascadeTileY + tileSize;
	float fMinX = (float)tileRight;
	float fMinY = (float)tileBottom;
	float fMaxX = (float)cascadeTileX;
	float fMaxY = (float)cascadeTileY;

	for ( int corner = 0 ; corner < 8 ; corner++ ) {
		const idVec3 local(
			( corner & 1 ) ? boundsMax[ 0 ] : boundsMin[ 0 ],
			( corner & 2 ) ? boundsMax[ 1 ] : boundsMin[ 1 ],
			( corner & 4 ) ? boundsMax[ 2 ] : boundsMin[ 2 ] );
		idVec3 world;
		R_LocalPointToGlobal( modelMatrix, local, world );
		const float w = clipPlanes[ 3 ].Distance( world );
		if ( w <= 1.0e-3f ) {
			minX = cascadeTileX;
			minY = cascadeTileY;
			maxX = tileRight;
			maxY = tileBottom;
			hasRect = true;
			return;
		}
		const float invW = 1.0f / w;
		const float ndcX = clipPlanes[ 0 ].Distance( world ) * invW;
		const float ndcY = clipPlanes[ 1 ].Distance( world ) * invW;
		const float px = (float)cascadeTileX + 0.5f * (float)tileSize * ( ndcX + 1.0f );
		const float py = (float)cascadeTileY + 0.5f * (float)tileSize * ( 1.0f - ndcY );
		if ( px < fMinX ) { fMinX = px; }
		if ( py < fMinY ) { fMinY = py; }
		if ( px > fMaxX ) { fMaxX = px; }
		if ( py > fMaxY ) { fMaxY = py; }
	}
	const int cMinX = Max( cascadeTileX, (int)idMath::Floor( fMinX ) - kPadPixels );
	const int cMinY = Max( cascadeTileY, (int)idMath::Floor( fMinY ) - kPadPixels );
	const int cMaxX = Min( tileRight, (int)idMath::Ceil( fMaxX ) + kPadPixels );
	const int cMaxY = Min( tileBottom, (int)idMath::Ceil( fMaxY ) + kPadPixels );
	if ( cMaxX > cMinX && cMaxY > cMinY ) {
		if ( !hasRect ) {
			minX = cMinX;
			minY = cMinY;
			maxX = cMaxX;
			maxY = cMaxY;
			hasRect = true;
		} else {
			if ( cMinX < minX ) { minX = cMinX; }
			if ( cMinY < minY ) { minY = cMinY; }
			if ( cMaxX > maxX ) { maxX = cMaxX; }
			if ( cMaxY > maxY ) { maxY = cMaxY; }
		}
	}
}

// True when a caster's bounds cannot place it in the tile, so it dirties the
// whole cascade: cleared bounds, or a single point such as the zero box of a
// cleared frame allocation. Deformed geometry carries the bounds of the
// vertices it draws (R_FinishDeform).
static bool VK_ShadowMap_CasterBoundsUnreliable(
		const float boundsMin[ 3 ], const float boundsMax[ 3 ] ) {
	if ( boundsMin[ 0 ] > boundsMax[ 0 ] || boundsMin[ 1 ] > boundsMax[ 1 ]
			|| boundsMin[ 2 ] > boundsMax[ 2 ] ) {
		return true;
	}
	return boundsMin[ 0 ] == boundsMax[ 0 ] && boundsMin[ 1 ] == boundsMax[ 1 ]
			&& boundsMin[ 2 ] == boundsMax[ 2 ];
}

static void VK_ShadowMap_ComputeComposeDirtyRects(
		const vkShadowLightState_t &light,
		const vkShadowReceiverPass_t receiverPass,
		const bool classicCommit,
		const vkClassicShadowPassPlan_t *classicPass,
		VkRect2D outCascadeRects[ SHADOWMAP_PROJECTED_MAX_CASCADES ],
		bool outCascadeActive[ SHADOWMAP_PROJECTED_MAX_CASCADES ] ) {
	const int cascadeCount = idMath::ClampInt( 1,
			SHADOWMAP_PROJECTED_MAX_CASCADES,
			light.projectedState.cascadeCount );
	const int atlasDiv = idMath::ClampInt( 1, 2,
			light.projectedState.atlasDiv );
	for ( int c = 0 ; c < SHADOWMAP_PROJECTED_MAX_CASCADES ; c++ ) {
		memset( &outCascadeRects[ c ], 0, sizeof( outCascadeRects[ c ] ) );
		outCascadeActive[ c ] = false;
	}
	for ( int c = 0 ; c < cascadeCount ; c++ ) {
		const int cascadeTileX = ( c % atlasDiv ) * light.tileSize;
		const int cascadeTileY = ( c / atlasDiv ) * light.tileSize;
		const idPlane *clipPlanes = light.projectedState.clipPlanes[ c ];
		int minX = cascadeTileX + light.tileSize;
		int minY = cascadeTileY + light.tileSize;
		int maxX = cascadeTileX;
		int maxY = cascadeTileY;
		bool hasRect = false;

		if ( classicCommit && classicPass != NULL ) {
			const classicInteractionDomainShadowMapPass_t &cPass = *classicPass->pass;
			for ( int idx = 0 ; idx < classicPass->casterRefCount ; ++idx ) {
				const vkClassicShadowCasterPlan_t &casterPlan =
					vkClassicShadowTransaction.casterPlans[
						vkClassicShadowTransaction.casterRefs[
							classicPass->firstCasterRef + idx ] ];
				if ( !VK_ClassicShadow_ChainSelected( casterPlan.caster->chain,
						VK_SHADOW_CHAINS_DYNAMIC_ONLY )
						|| VK_ClassicShadow_CasterOutsideCascade( casterPlan, cPass, c ) ) {
					continue;
				}
				const classicInteractionDomainShadowCaster_t &caster = *casterPlan.caster;
				const idVec3 bMin( caster.boundsMin[ 0 ], caster.boundsMin[ 1 ], caster.boundsMin[ 2 ] );
				const idVec3 bMax( caster.boundsMax[ 0 ], caster.boundsMax[ 1 ], caster.boundsMax[ 2 ] );
				if ( VK_ShadowMap_CasterBoundsUnreliable( caster.boundsMin, caster.boundsMax ) ) {
					minX = cascadeTileX;
					minY = cascadeTileY;
					maxX = cascadeTileX + light.tileSize;
					maxY = cascadeTileY + light.tileSize;
					hasRect = true;
					break;
				}
				VK_ShadowMap_AccumulateBoundsRect( clipPlanes, caster.modelMatrix,
					bMin, bMax, cascadeTileX, cascadeTileY, light.tileSize,
					minX, minY, maxX, maxY, hasRect );
			}
		} else if ( light.vLight != NULL ) {
			const drawSurf_t *chains[ 2 ] = {
				light.vLight->globalShadowMapDynamicCasters,
				receiverPass == VK_SHADOW_RECEIVER_GLOBAL
					? light.vLight->localShadowMapDynamicCasters : NULL
			};
			for ( int ch = 0 ; ch < 2 ; ch++ ) {
				for ( const drawSurf_t *surf = chains[ ch ] ; surf != NULL ; surf = surf->nextOnLight ) {
					// only the bounds are read here: the geometry the draw
					// resolves (VK_ShadowMap_ResolveCasterGeo), without making
					// its vertex caches or a frame copy for this pass
					const srfTriangles_t *casterGeo = surf->geo != NULL
							&& surf->geo->ambientSurface != NULL
						? surf->geo->ambientSurface : surf->geo;
					if ( casterGeo == NULL || surf->space == NULL
							|| casterGeo->numVerts <= 0 || casterGeo->numIndexes <= 0 ) {
						continue;
					}
					if ( VK_ShadowMap_CasterOutsideCascade( light, surf, casterGeo, c ) ) {
						continue;
					}
					if ( VK_ShadowMap_CasterBoundsUnreliable(
							casterGeo->bounds[ 0 ].ToFloatPtr(),
							casterGeo->bounds[ 1 ].ToFloatPtr() ) ) {
						minX = cascadeTileX;
						minY = cascadeTileY;
						maxX = cascadeTileX + light.tileSize;
						maxY = cascadeTileY + light.tileSize;
						hasRect = true;
						break;
					}
					VK_ShadowMap_AccumulateBoundsRect( clipPlanes, surf->space->modelMatrix,
						casterGeo->bounds[ 0 ], casterGeo->bounds[ 1 ],
						cascadeTileX, cascadeTileY, light.tileSize,
						minX, minY, maxX, maxY, hasRect );
				}
			}
		}
		if ( hasRect && maxX > minX && maxY > minY ) {
			outCascadeRects[ c ].offset.x = minX;
			outCascadeRects[ c ].offset.y = minY;
			outCascadeRects[ c ].extent.width = (uint32_t)( maxX - minX );
			outCascadeRects[ c ].extent.height = (uint32_t)( maxY - minY );
			outCascadeActive[ c ] = true;
		}
	}
}

// Restores prior dynamic dirty rectangles (or seeds the full static tile on
// first use) for every persistent compose tile active in this view, then
// returns any static cache tile that is also read in place to SHADER_READ_ONLY.
static void VK_ShadowMap_RestoreComposeTiles( VkCommandBuffer cmd ) {
	const uint32_t kMaxBarriers = VK_SHADOW_MAX_CACHE_SLOTS + VK_SHADOW_MAX_COMPOSE_TILES;
	VkImageMemoryBarrier2 barriers[ kMaxBarriers ];
	uint32_t barrierCount = 0;

	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		const vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid || light.pointLight ) {
			continue;
		}
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid || !( pass.cacheHit || pass.sharesStatic )
					|| pass.resourcePass != (vkShadowReceiverPass_t)passIndex
					|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS
					|| pass.composeTileSlot <= 0
					|| pass.composeTileSlot > VK_SHADOW_MAX_COMPOSE_TILES ) {
				continue;
			}
			vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ pass.composeTileSlot - 1 ];
			if ( !tile.seeded || tile.dirtyRectCount > 0 ) {
				VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
						VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
						barriers, barrierCount, kMaxBarriers );
				VK_ShadowMap_AppendComposeTransition( tile,
						VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						barriers, barrierCount, kMaxBarriers );
			}
		}
	}
	VK_ShadowMap_FlushImageBarriers( cmd, barriers, barrierCount );

	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		const vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid || light.pointLight ) {
			continue;
		}
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid || !( pass.cacheHit || pass.sharesStatic )
					|| pass.resourcePass != (vkShadowReceiverPass_t)passIndex
					|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS
					|| pass.composeTileSlot <= 0
					|| pass.composeTileSlot > VK_SHADOW_MAX_COMPOSE_TILES ) {
				continue;
			}
			vkProjectedShadowCacheEntry_t &cache = vkShadow.projectedCache[ pass.cacheEntry ];
			vkProjectedComposeTile_t &tile = vkShadow.composeTiles[ pass.composeTileSlot - 1 ];
			const uint64 fullTexels = (uint64)tile.blockSize * (uint64)tile.blockSize;
			vkShadow.composeFullTexels += fullTexels;
			if ( !tile.seeded ) {
				VkRect2D fullRect;
				fullRect.offset.x = 0;
				fullRect.offset.y = 0;
				fullRect.extent.width = (uint32_t)tile.blockSize;
				fullRect.extent.height = (uint32_t)tile.blockSize;
				VK_ShadowMap_CopyDepthRects( cmd, cache.image, tile.image, &fullRect, 1 );
				tile.seeded = true;
				vkShadow.composeDirtyRestoreTexels += fullTexels;
			} else if ( tile.dirtyRectCount > 0 ) {
				VK_ShadowMap_CopyDepthRects( cmd, cache.image, tile.image,
						tile.dirtyRects, tile.dirtyRectCount );
				for ( int r = 0 ; r < tile.dirtyRectCount ; r++ ) {
					vkShadow.composeDirtyRestoreTexels +=
							(uint64)tile.dirtyRects[ r ].extent.width
							* (uint64)tile.dirtyRects[ r ].extent.height;
				}
			}
		}
	}

	// Any static cache tile that was transitioned to TRANSFER_SRC_OPTIMAL here
	// and is read in place by another pass (for example LOCAL=reuse while
	// GLOBAL composes from the same static entry) settles back to SHADER_READ_ONLY.
	barrierCount = 0;
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		const vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid || light.pointLight ) {
			continue;
		}
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid || !pass.cacheHit || pass.residentSet == VK_NULL_HANDLE
					|| pass.composeTileSlot != 0
					|| pass.resourcePass != (vkShadowReceiverPass_t)passIndex
					|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
				continue;
			}
			VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
					VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					barriers, barrierCount, kMaxBarriers );
		}
	}
	VK_ShadowMap_FlushImageBarriers( cmd, barriers, barrierCount );
}

// A resident point cube's depth into a scratch cube, all six faces in one
// copy. The source is in TRANSFER_SRC_OPTIMAL and the destination in
// TRANSFER_DST_OPTIMAL. Like the atlas tiles this moves the depth aspect only:
// no caster pass tests stencil.
static void VK_ShadowMap_CopyDepthCube( VkCommandBuffer cmd,
		VkImage srcImage, VkImage dstImage, const int faceSize ) {
	VkImageCopy2 region;
	memset( &region, 0, sizeof( region ) );
	region.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	region.srcSubresource.layerCount = 6;
	region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
	region.dstSubresource.layerCount = 6;
	region.extent.width = (uint32_t)faceSize;
	region.extent.height = (uint32_t)faceSize;
	region.extent.depth = 1;

	VkCopyImageInfo2 copy;
	memset( &copy, 0, sizeof( copy ) );
	copy.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2;
	copy.srcImage = srcImage;
	copy.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	copy.dstImage = dstImage;
	copy.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	copy.regionCount = 1;
	copy.pRegions = &region;
	vkCmdCopyImage2( cmd, &copy );
}

// Both maps use the same projected state. Opaque global casters therefore
// produce the same depth at each tile-relative pixel. Copying that result
// before drawing the local chains, or taking their minimum at raw-depth
// sampling time, preserves GLOBAL's depth union. Keep cached/composed
// passes and alpha coverage on their existing paths.
static bool VK_ShadowMap_CanReuseLocalDepth( const vkShadowLightState_t &light ) {
	if ( ( !r_vkShadowOwnershipCopy.GetBool() && !r_vkShadowOwnershipUnion.GetBool() )
			|| light.pointLight || light.vLight == NULL ) {
		return false;
	}
	const vkShadowPassState_t &src = light.passes[VK_SHADOW_RECEIVER_LOCAL];
	const vkShadowPassState_t &dst = light.passes[VK_SHADOW_RECEIVER_GLOBAL];
	if ( !src.valid || !dst.valid || src.cacheHit || dst.cacheHit
			|| src.cacheUpdate || dst.cacheUpdate || src.composeDynamic || dst.composeDynamic
			|| src.resourcePass != VK_SHADOW_RECEIVER_LOCAL
			|| dst.resourcePass != VK_SHADOW_RECEIVER_GLOBAL ) {
		return false;
	}
	const int size = VK_ShadowMap_ProjectedBlockSize( light );
	if ( src.tileX < 0 || src.tileY < 0 || dst.tileX < 0 || dst.tileY < 0
			|| src.tileX + size > vkShadow.atlasSize || src.tileY + size > vkShadow.atlasSize
			|| dst.tileX + size > vkShadow.atlasSize || dst.tileY + size > vkShadow.atlasSize
			|| ( src.tileX < dst.tileX + size && dst.tileX < src.tileX + size
				&& src.tileY < dst.tileY + size && dst.tileY < src.tileY + size ) ) {
		return false;
	}
	const bool perforatedStable = !r_shadowMapHashedAlpha.GetBool()
		|| r_shadowMapStableAlphaHash.GetBool();
	const drawSurf_t *chains[] = { light.vLight->globalShadowMapCasters,
		light.vLight->globalShadowMapDynamicCasters };
	for ( const drawSurf_t *chain : chains ) {
		for ( const drawSurf_t *surf = chain; surf != NULL; surf = surf->nextOnLight ) {
			if ( surf->material == NULL ) {
				return false;
			}
			const materialCoverage_t cov = surf->material->Coverage();
			if ( cov != MC_OPAQUE && !( cov == MC_PERFORATED && perforatedStable ) ) {
				return false;
			}
		}
	}
	return true;
}

// Called outside dynamic rendering after LOCAL completed. Both disjoint
// rectangles belong to one subresource, so transfer layouts cannot describe
// the copy: GENERAL permits simultaneous source and destination access.
static void VK_ShadowMap_CopyLocalDepth( VkCommandBuffer cmd,
		const vkShadowLightState_t &light ) {
	const VkPipelineStageFlags2 depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
		| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	const VkAccessFlags2 depthAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
		| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	const VkAccessFlags2 transferAccess = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
	VK_ShadowMap_ImageBarrier( cmd, vkShadow.atlasImage, 1,
		VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
		depthStages, depthAccess, VK_PIPELINE_STAGE_2_TRANSFER_BIT, transferAccess );
	const vkShadowPassState_t &local = light.passes[VK_SHADOW_RECEIVER_LOCAL];
	const vkShadowPassState_t &global = light.passes[VK_SHADOW_RECEIVER_GLOBAL];
	VK_ShadowMap_CopyDepthTile( cmd,
		vkShadow.atlasImage, local.tileX, local.tileY,
		vkShadow.atlasImage, global.tileX, global.tileY,
		VK_ShadowMap_ProjectedBlockSize( light ) );
	VK_ShadowMap_ImageBarrier( cmd, vkShadow.atlasImage, 1,
		VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_TRANSFER_BIT, transferAccess, depthStages, depthAccess );
}

static void VK_ShadowMap_FinalizeCachePasses(
		const viewDef_t *viewDef ) {
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		vkShadowLightState_t &light = vkShadow.lights[ i ];
		for ( int passIndex = 0 ;
				passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
				passIndex++ ) {
			const vkShadowReceiverPass_t receiverPass =
					(vkShadowReceiverPass_t)passIndex;
			const vkShadowPassState_t &pass =
					light.passes[ passIndex ];
			if ( !pass.valid || pass.resourcePass != receiverPass
					|| pass.cacheEntry < 0
					|| pass.cacheEntry
						>= VK_SHADOW_MAX_CACHE_SLOTS ) {
				continue;
			}
			if ( pass.cacheHit ) {
				if ( light.pointLight ) {
					vkShadow.pointCache[
							pass.cacheEntry ].reserved = false;
				} else {
					vkShadow.projectedCache[
							pass.cacheEntry ].reserved = false;
				}
				continue;
			}
			if ( !pass.cacheUpdate ) {
				continue;
			}

			if ( light.pointLight ) {
				vkPointShadowCacheEntry_t &cache =
						vkShadow.pointCache[ pass.cacheEntry ];
				if ( cache.cube.image == VK_NULL_HANDLE
						|| cache.cube.layout
							!= VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {
					VK_ShadowMap_ClearPointEntryMetadata(
							cache );
					continue;
				}
				cache.valid = true;
				cache.reserved = false;
				cache.superseded = false;
				cache.generation = tr.videoRestartCount;
				cache.renderWorld = viewDef->renderWorld;
				cache.lightIndex =
						VK_ShadowMap_LightIndex(
								light.vLight );
				cache.passKind =
						VK_ShadowMap_CachePassKind(
								light.vLight, receiverPass );
				cache.signature = pass.cacheSignature;
				cache.size = light.tileSize;
				cache.lastUsedFrame = backEnd.frameCount;
				cache.lastUpdatedFrame = backEnd.frameCount;
				cache.lastCubeUsedFrame = backEnd.frameCount;
				cache.lastCubeUsedSerial = vkShadow.frameSerial;
				cache.cube.lastUsedSerial = vkShadow.frameSerial;
				if ( R_ShadowMapAdaptiveActive() && cache.lightIndex >= 0 ) {
					// Mark any older-tier cache slot for this exact light as
					// superseded so BeginCacheView reclaims its VMA allocation
					// once VK_FRAMES_IN_FLIGHT completes.
					for ( int otherIndex = 0 ; otherIndex < VK_SHADOW_MAX_CACHE_SLOTS ; otherIndex++ ) {
						if ( otherIndex == pass.cacheEntry ) {
							continue;
						}
						vkPointShadowCacheEntry_t &other = vkShadow.pointCache[ otherIndex ];
						if ( other.valid && !other.reserved
								&& other.renderWorld == cache.renderWorld
								&& other.lightIndex == cache.lightIndex
								&& other.passKind == cache.passKind
								&& other.size != cache.size ) {
							other.valid = false;
							other.superseded = true;
						}
					}
				}
				cache.pointFar = light.pointFar;
				for ( int originIndex = 0 ; originIndex < 3 ;
						originIndex++ ) {
					cache.lightOrigin[ originIndex ] =
							light.pointLightOrigin[
									originIndex ];
				}
			} else {
				vkProjectedShadowCacheEntry_t &cache =
						vkShadow.projectedCache[
								pass.cacheEntry ];
				// openQ4: an update leaves its tile as a transfer source only
				// when the light's other pass copied it this view; otherwise
				// it rests shader read-only, ready to be read where it lives.
				// Publishing accepted only the first, so most updates were
				// thrown away here and the light re-rendered every frame.
				if ( !VK_ShadowMap_ProjectedEntryHoldsContent( cache ) ) {
					VK_ShadowMap_ClearProjectedEntryMetadata(
							cache );
					continue;
				}
				cache.valid = true;
				cache.reserved = false;
				cache.generation = tr.videoRestartCount;
				cache.renderWorld = viewDef->renderWorld;
				cache.lightIndex =
						VK_ShadowMap_LightIndex(
								light.vLight );
				cache.passKind =
						VK_ShadowMap_CachePassKind(
								light.vLight, receiverPass );
				cache.signature = pass.cacheSignature;
				cache.tileSize = light.tileSize;
				cache.blockSize =
						VK_ShadowMap_ProjectedBlockSize( light );
				cache.lastUsedFrame = backEnd.frameCount;
				cache.lastUpdatedFrame = backEnd.frameCount;
				cache.projectedState = light.projectedState;
				if ( R_ShadowMapAdaptiveActive() && cache.lightIndex >= 0 ) {
					// Retire any older-tier projected tile for this exact light
					// behind the frame fence so tier changes do not double-count
					// projected cache VRAM.
					for ( int otherIndex = 0 ; otherIndex < VK_SHADOW_MAX_CACHE_SLOTS ; otherIndex++ ) {
						if ( otherIndex == pass.cacheEntry ) {
							continue;
						}
						vkProjectedShadowCacheEntry_t &other = vkShadow.projectedCache[ otherIndex ];
						if ( other.valid && !other.reserved
								&& other.renderWorld == cache.renderWorld
								&& other.lightIndex == cache.lightIndex
								&& other.passKind == cache.passKind
								&& ( other.tileSize != cache.tileSize || other.blockSize != cache.blockSize ) ) {
							VK_ShadowMap_ReleaseProjectedCacheImage( other );
						}
					}
				}
			}
		}
	}
}

/*
====================
Translucent moment casters

The stage analysis ports the GL RB_TranslucentShadowStage* helpers
(draw_arb2.cpp) unchanged, cube maps always being available here. Vulkan
only draws a stage whose images are static: cinematic and dynamic images
would need their per-frame upload and ownership path inside the shadow
scope, so such a stage contributes nothing.
====================
*/
typedef enum vkMomentStageMode_e {
	VK_MOMENT_STAGE_NONE = 0,
	VK_MOMENT_STAGE_TEXTURE_ALPHA,
	VK_MOMENT_STAGE_TEXTURE_ADDITIVE,
	VK_MOMENT_STAGE_CUBEMAP_ADDITIVE
} vkMomentStageMode_t;

// std140 mirror of shadow_moment_stage.glsl (9 vec4, in a 256B ring slice)
typedef struct vkMomentStageBlock_s {
	float			alphaS[ 4 ];
	float			alphaT[ 4 ];
	float			coverageS[ 4 ];
	float			coverageT[ 4 ];
	float			stageColor[ 4 ];
	float			coverageStageColor[ 4 ];
	float			modes[ 4 ];
	float			coverageTest[ 4 ];
	float			vertexAlpha[ 4 ];
} vkMomentStageBlock_t;

typedef struct vkMomentCasterPush_s {
	float			mvp[ 16 ];
	float			depthRow[ 4 ];
} vkMomentCasterPush_t;

static_assert( sizeof( vkMomentStageBlock_t ) == 144, "moment stage block must remain 9 vec4s" );
static_assert( sizeof( vkMomentCasterPush_t ) <= 128, "moment caster push must fit the shared 128B block" );

static bool VK_ShadowMap_MomentTextureBindable( const textureStage_t *texture ) {
	return texture != NULL && ( texture->image != NULL || texture->cinematic != NULL );
}

static vkMomentStageMode_t VK_ShadowMap_MomentStageMode( const shaderStage_t *pStage ) {
	if ( pStage == NULL || pStage->newStage != NULL ) {
		return VK_MOMENT_STAGE_NONE;
	}
	const int blendBits = pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
	if ( blendBits == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
			|| blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA ) ) {
		return VK_ShadowMap_MomentTextureBindable( &pStage->texture ) && pStage->texture.texgen == TG_EXPLICIT
			? VK_MOMENT_STAGE_TEXTURE_ALPHA : VK_MOMENT_STAGE_NONE;
	}
	if ( blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) ) {
		if ( VK_ShadowMap_MomentTextureBindable( &pStage->texture ) && pStage->texture.texgen == TG_EXPLICIT ) {
			return VK_MOMENT_STAGE_TEXTURE_ADDITIVE;
		}
		if ( VK_ShadowMap_MomentTextureBindable( &pStage->texture ) && pStage->texture.texgen == TG_REFLECT_CUBE ) {
			return VK_MOMENT_STAGE_CUBEMAP_ADDITIVE;
		}
	}
	return VK_MOMENT_STAGE_NONE;
}

static bool VK_ShadowMap_MomentStageCanProvideCoverage( const shaderStage_t *pStage, const float *regs ) {
	return pStage != NULL && regs != NULL && pStage->newStage == NULL
		&& regs[ pStage->conditionRegister ] != 0.0f
		&& VK_ShadowMap_MomentTextureBindable( &pStage->texture )
		&& pStage->texture.texgen == TG_EXPLICIT;
}

static const shaderStage_t *VK_ShadowMap_FindMomentCoverageStage( const idMaterial *shader, const float *regs ) {
	if ( shader == NULL || regs == NULL ) {
		return NULL;
	}
	const shaderStage_t *bestStage = NULL;
	int bestPriority = -1;
	for ( int stage = 0 ; stage < shader->GetNumStages() ; ++stage ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( !VK_ShadowMap_MomentStageCanProvideCoverage( pStage, regs ) ) {
			continue;
		}
		int priority = 100;
		if ( pStage->hasAlphaTest ) {
			priority += 400;
		}
		const vkMomentStageMode_t mode = VK_ShadowMap_MomentStageMode( pStage );
		if ( mode == VK_MOMENT_STAGE_TEXTURE_ALPHA ) {
			priority += 300;
		} else if ( mode == VK_MOMENT_STAGE_TEXTURE_ADDITIVE ) {
			priority += 150;
		}
		if ( pStage->lighting == SL_AMBIENT ) {
			priority += 20;
		}
		if ( priority > bestPriority ) {
			bestPriority = priority;
			bestStage = pStage;
		}
	}
	return bestStage;
}

static float VK_ShadowMap_MomentStageOpacityScale( const shaderStage_t *pStage, const float *regs,
		const vkMomentStageMode_t mode ) {
	if ( pStage == NULL || regs == NULL ) {
		return 0.0f;
	}
	const float colorLuma = regs[ pStage->color.registers[ 0 ] ] * 0.2126f
		+ regs[ pStage->color.registers[ 1 ] ] * 0.7152f
		+ regs[ pStage->color.registers[ 2 ] ] * 0.0722f;
	if ( mode == VK_MOMENT_STAGE_TEXTURE_ALPHA ) {
		return regs[ pStage->color.registers[ 3 ] ];
	}
	if ( mode == VK_MOMENT_STAGE_CUBEMAP_ADDITIVE ) {
		return Max( 0.0f, 1.0f - idMath::ClampFloat( 0.0f, 1.0f, colorLuma ) );
	}
	return Max( regs[ pStage->color.registers[ 3 ] ], colorLuma );
}

static float VK_ShadowMap_MomentCoverageScale( const shaderStage_t *pStage, const float *regs ) {
	if ( pStage == NULL || regs == NULL ) {
		return 1.0f;
	}
	const vkMomentStageMode_t mode = VK_ShadowMap_MomentStageMode( pStage );
	if ( mode != VK_MOMENT_STAGE_NONE ) {
		return VK_ShadowMap_MomentStageOpacityScale( pStage, regs, mode );
	}
	return Max( regs[ pStage->color.registers[ 3 ] ], 0.0f );
}

static float VK_ShadowMap_MomentVertexColorMode( const shaderStage_t *pStage ) {
	if ( pStage != NULL && pStage->vertexColor == SVC_MODULATE ) {
		return 1.0f;
	}
	if ( pStage != NULL && pStage->vertexColor == SVC_INVERSE_MODULATE ) {
		return 2.0f;
	}
	return 0.0f;
}

static void VK_ShadowMap_MomentVertexAlphaParams( const shaderStage_t *pStage, float params[ 2 ] ) {
	params[ 0 ] = 0.0f;
	params[ 1 ] = 1.0f;
	if ( pStage != NULL && pStage->vertexColor == SVC_MODULATE ) {
		params[ 0 ] = 1.0f;
		params[ 1 ] = 0.0f;
	} else if ( pStage != NULL && pStage->vertexColor == SVC_INVERSE_MODULATE ) {
		params[ 0 ] = -1.0f;
		params[ 1 ] = 1.0f;
	}
}

static void VK_ShadowMap_MomentStageColor( const shaderStage_t *pStage, const float *regs, float color[ 4 ] ) {
	for ( int i = 0 ; i < 4 ; i++ ) {
		color[ i ] = ( pStage != NULL && regs != NULL ) ? regs[ pStage->color.registers[ i ] ] : 1.0f;
	}
}

// RB_ShadowMapSetTexCoordUniforms: the S and T rows of the stage matrix.
static void VK_ShadowMap_MomentTexCoordRows( const float *regs, const textureStage_t *texture,
		float rowS[ 4 ], float rowT[ 4 ] ) {
	rowS[ 0 ] = 1.0f; rowS[ 1 ] = 0.0f; rowS[ 2 ] = 0.0f; rowS[ 3 ] = 0.0f;
	rowT[ 0 ] = 0.0f; rowT[ 1 ] = 1.0f; rowT[ 2 ] = 0.0f; rowT[ 3 ] = 0.0f;
	if ( regs == NULL || texture == NULL || !texture->hasMatrix ) {
		return;
	}
	float matrix[ 16 ];
	RB_GetShaderTextureMatrix( regs, texture, matrix );
	rowS[ 0 ] = matrix[ 0 ]; rowS[ 1 ] = matrix[ 4 ]; rowS[ 2 ] = matrix[ 8 ]; rowS[ 3 ] = matrix[ 12 ];
	rowT[ 0 ] = matrix[ 1 ]; rowT[ 1 ] = matrix[ 5 ]; rowT[ 2 ] = matrix[ 9 ]; rowT[ 3 ] = matrix[ 13 ];
}

// RB_ShadowMapAlphaTestModeValue, the translucent caster's encoding.
static float VK_ShadowMap_MomentAlphaTestMode( const int alphaTestMode ) {
	if ( alphaTestMode == GL_LESS ) {
		return -1.0f;
	}
	if ( alphaTestMode == GL_EQUAL ) {
		return 0.0f;
	}
	return 1.0f;
}

// A static 2D stage image, loaded on demand as the material walk does.
static VkDescriptorSet VK_ShadowMap_MomentStageImageSet( const textureStage_t *texture ) {
	if ( texture == NULL || texture->cinematic != NULL || texture->dynamic != DI_STATIC
			|| texture->image == NULL ) {
		return VK_NULL_HANDLE;
	}
	idImage *image = texture->image;
	if ( !image->IsLoaded() ) {
		if ( R_RenderThread_OnRenderThread() && R_RenderThread_FrontEndMayOverlap() ) {
			return VK_NULL_HANDLE;
		}
		image->ActuallyLoadImage( true );
	}
	return image->IsLoaded() ? VK_Exec_ImageDescriptor( image->GetDeviceHandle(), true ) : VK_NULL_HANDLE;
}

typedef struct vkMomentPassCtx_s {
	VkCommandBuffer		cmd;
	int					slot;
	VkPipelineLayout	layout;
	VkDescriptorSet		whiteSet;
	VkDescriptorSet		uniformSet;
	int					draws;
	bool				skippedStage;
} vkMomentPassCtx_t;

// GL RB_ShadowMapDrawTranslucentCasterChain over one bound tile: every
// supported stage of every caster adds its moments.
static void VK_ShadowMap_DrawMomentChain( vkMomentPassCtx_t &ctx, const vkMomentCasterPush_t &basePush,
		const vkShadowLightState_t &light, const int cascadeIndex, const float clipMatrix[ 16 ],
		const float faceViewMatrix[ 16 ], const int cubeFace, const drawSurf_t *surf ) {
	const float minAlpha = r_shadowMapTranslucentMinAlpha.GetFloat();
	for ( ; surf != NULL ; surf = surf->nextOnLight ) {
		if ( surf->space == NULL || surf->material == NULL || surf->shaderRegisters == NULL ) {
			continue;
		}
		srfTriangles_t *casterGeo = VK_ShadowMap_ResolveCasterGeo( surf );
		if ( casterGeo == NULL ) {
			continue;
		}
		if ( light.pointLight ) {
			if ( R_ShadowMapCasterOutsidePointFace( light.vLight, surf->space->modelMatrix,
					casterGeo->bounds[ 0 ].ToFloatPtr(), casterGeo->bounds[ 1 ].ToFloatPtr(), cubeFace ) ) {
				continue;
			}
		} else if ( VK_ShadowMap_CasterOutsideCascade( light, surf, casterGeo, cascadeIndex ) ) {
			continue;
		}

		const idMaterial *shader = surf->material;
		const float *regs = surf->shaderRegisters;
		const shaderStage_t *coverageStage = VK_ShadowMap_FindMomentCoverageStage( shader, regs );
		bool boundGeometry = false;
		for ( int stage = 0 ; stage < shader->GetNumStages() ; stage++ ) {
			const shaderStage_t *pStage = shader->GetStage( stage );
			if ( regs[ pStage->conditionRegister ] == 0.0f ) {
				continue;
			}
			const vkMomentStageMode_t mode = VK_ShadowMap_MomentStageMode( pStage );
			if ( mode == VK_MOMENT_STAGE_NONE ) {
				continue;
			}
			const shaderStage_t *stageCoverage =
				VK_ShadowMap_MomentStageCanProvideCoverage( pStage, regs ) ? pStage : coverageStage;
			const float combinedScale = VK_ShadowMap_MomentStageOpacityScale( pStage, regs, mode )
				* VK_ShadowMap_MomentCoverageScale( stageCoverage, regs );
			if ( combinedScale <= minAlpha ) {
				continue;
			}

			// the cube-map additive mode reads only its stage color
			const VkDescriptorSet alphaSet = mode == VK_MOMENT_STAGE_CUBEMAP_ADDITIVE
				? ctx.whiteSet : VK_ShadowMap_MomentStageImageSet( &pStage->texture );
			const VkDescriptorSet coverageSet = stageCoverage != NULL
				? VK_ShadowMap_MomentStageImageSet( &stageCoverage->texture ) : ctx.whiteSet;
			if ( alphaSet == VK_NULL_HANDLE || coverageSet == VK_NULL_HANDLE ) {
				ctx.skippedStage = true;
				continue;
			}

			vkMomentStageBlock_t block;
			memset( &block, 0, sizeof( block ) );
			if ( mode == VK_MOMENT_STAGE_CUBEMAP_ADDITIVE ) {
				VK_ShadowMap_MomentTexCoordRows( NULL, NULL, block.alphaS, block.alphaT );
			} else {
				VK_ShadowMap_MomentTexCoordRows( regs, &pStage->texture, block.alphaS, block.alphaT );
			}
			VK_ShadowMap_MomentTexCoordRows( regs, stageCoverage != NULL ? &stageCoverage->texture : NULL,
					block.coverageS, block.coverageT );
			VK_ShadowMap_MomentStageColor( pStage, regs, block.stageColor );
			VK_ShadowMap_MomentStageColor( stageCoverage, regs, block.coverageStageColor );
			block.modes[ 0 ] = mode == VK_MOMENT_STAGE_TEXTURE_ADDITIVE ? 1.0f
				: mode == VK_MOMENT_STAGE_CUBEMAP_ADDITIVE ? 2.0f : 0.0f;
			block.modes[ 1 ] = VK_ShadowMap_MomentVertexColorMode( pStage );
			block.modes[ 2 ] = stageCoverage == NULL ? 0.0f
				: ( stageCoverage->hasAlphaTest
					|| VK_ShadowMap_MomentStageMode( stageCoverage ) == VK_MOMENT_STAGE_TEXTURE_ALPHA ) ? 1.0f : 2.0f;
			block.modes[ 3 ] = VK_ShadowMap_MomentVertexColorMode( stageCoverage );
			const bool alphaTested = stageCoverage != NULL && stageCoverage->hasAlphaTest;
			block.coverageTest[ 0 ] = alphaTested ? regs[ stageCoverage->alphaTestRegister ] : 0.0f;
			block.coverageTest[ 1 ] = alphaTested ? VK_ShadowMap_MomentAlphaTestMode( stageCoverage->alphaTestMode ) : 1.0f;
			block.coverageTest[ 2 ] = alphaTested ? 1.0f : 0.0f;
			block.coverageTest[ 3 ] = minAlpha;
			VK_ShadowMap_MomentVertexAlphaParams( pStage, &block.vertexAlpha[ 0 ] );
			VK_ShadowMap_MomentVertexAlphaParams( stageCoverage, &block.vertexAlpha[ 2 ] );

			const int uniformOffset = VK_Exec_InteractionUniformAlloc( &block, (int)sizeof( block ) );
			if ( uniformOffset < 0 ) {
				ctx.skippedStage = true;
				continue;
			}
			if ( !boundGeometry ) {
				if ( !VK_Exec_BindTriGeometry( ctx.cmd, ctx.slot, casterGeo ) ) {
					break;
				}
				vkMomentCasterPush_t push = basePush;
				if ( light.pointLight ) {
					myGlMultMatrix( surf->space->modelMatrix, faceViewMatrix, push.mvp );
				} else {
					float mvpGL[ 16 ];
					myGlMultMatrix( surf->space->modelMatrix, clipMatrix, mvpGL );
					VK_FixupClipSpaceZ( push.mvp, mvpGL );
					idPlane localDepthPlane;
					R_GlobalPlaneToLocal( surf->space->modelMatrix,
							light.projectedState.clipPlanes[ cascadeIndex ][ 2 ], localDepthPlane );
					memcpy( push.depthRow, localDepthPlane.ToFloatPtr(), sizeof( push.depthRow ) );
				}
				vkCmdPushConstants( ctx.cmd, ctx.layout,
						VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
				boundGeometry = true;
			}
			const VkDescriptorSet sets[ 3 ] = { alphaSet, coverageSet, ctx.uniformSet };
			const uint32_t dynamicOffset = (uint32_t)uniformOffset;
			vkCmdBindDescriptorSets( ctx.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.layout, 0, 3,
					sets, 1, &dynamicOffset );
			VK_Device_CountDrawIndexed( (int)casterGeo->numIndexes, (int)casterGeo->numVerts );
			vkCmdDrawIndexed( ctx.cmd, VK_Device_DrawIndexCount( casterGeo->numIndexes ), 1, 0, 0, 0 );
			ctx.draws++;
		}
	}
}

static void VK_ShadowMap_MomentBarrier( VkCommandBuffer cmd, const bool toAttachment ) {
	VkImageMemoryBarrier2 barriers[ 3 ];
	memset( barriers, 0, sizeof( barriers ) );
	for ( int i = 0 ; i < 3 ; i++ ) {
		barriers[ i ].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		if ( toAttachment ) {
			barriers[ i ].srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			barriers[ i ].srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			barriers[ i ].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			barriers[ i ].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			barriers[ i ].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			barriers[ i ].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		} else {
			barriers[ i ].srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			barriers[ i ].srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			barriers[ i ].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			barriers[ i ].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			barriers[ i ].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			barriers[ i ].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}
		barriers[ i ].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barriers[ i ].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		barriers[ i ].image = vkShadow.momentImages[ i ];
		barriers[ i ].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		barriers[ i ].subresourceRange.levelCount = 1;
		barriers[ i ].subresourceRange.layerCount = 1;
	}
	VkDependencyInfo dep;
	memset( &dep, 0, sizeof( dep ) );
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.imageMemoryBarrierCount = 3;
	dep.pImageMemoryBarriers = barriers;
	vkCmdPipelineBarrier2( cmd, &dep );
}

// GL RB_RenderTranslucentShadowMap / RB_RenderPointTranslucentShadowMap for
// every moment block of the view, in one scope over the moment atlas: clear
// to zero, ONE/ONE accumulation, no depth test, back faces culled. Runs
// after the depth maps and before main rendering resumes; the atlas ends in
// shader-read layout whatever happens.
static void VK_ShadowMap_RenderMoments( VkCommandBuffer cmd, const int slot, VkDescriptorSet whiteSet ) {
	if ( vkShadow.momentPasses <= 0 || vkShadow.momentAtlasSize <= 0 ) {
		return;
	}
	vkMomentPassCtx_t ctx;
	memset( &ctx, 0, sizeof( ctx ) );
	ctx.cmd = cmd;
	ctx.slot = slot;
	ctx.layout = VK_Exec_MomentCasterPipelineLayout();
	ctx.whiteSet = whiteSet;
	ctx.uniformSet = VK_Exec_InteractionUniformSet();
	const VkPipeline projectedPipeline = VK_Exec_MomentCasterPipeline( false );
	const VkPipeline pointPipeline = VK_Exec_MomentCasterPipeline( true );
	if ( ctx.layout == VK_NULL_HANDLE || ctx.uniformSet == VK_NULL_HANDLE || whiteSet == VK_NULL_HANDLE
			|| projectedPipeline == VK_NULL_HANDLE || pointPipeline == VK_NULL_HANDLE ) {
		// No moments this view: receivers see full transmittance.
		for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
			for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
				vkShadow.lights[ i ].passes[ passIndex ].momentValid = false;
			}
		}
		vkShadow.momentPasses = 0;
		return;
	}

	VK_ShadowMap_MomentBarrier( cmd, true );
	VkRenderingAttachmentInfo colors[ 3 ];
	memset( colors, 0, sizeof( colors ) );
	for ( int i = 0 ; i < 3 ; i++ ) {
		colors[ i ].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		colors[ i ].imageView = vkShadow.momentViews[ i ];
		colors[ i ].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		colors[ i ].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		colors[ i ].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	}
	VkRenderingInfo ri;
	memset( &ri, 0, sizeof( ri ) );
	ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	ri.renderArea.extent.width = (uint32_t)vkShadow.momentAtlasSize;
	ri.renderArea.extent.height = (uint32_t)vkShadow.momentAtlasSize;
	ri.layerCount = 1;
	ri.colorAttachmentCount = 3;
	ri.pColorAttachments = colors;
	vkCmdBeginRendering( cmd, &ri );
	vkCmdSetDepthTestEnable( cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
	vkCmdSetStencilTestEnable( cmd, VK_FALSE );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
	}
	vkCmdSetCullMode( cmd, VK_CULL_MODE_BACK_BIT );

	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		const vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid || light.vLight == NULL ) {
			continue;
		}
		const viewLight_t *vLight = light.vLight;
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
			const vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid || !pass.momentValid || pass.resourcePass != receiverPass ) {
				continue;
			}
			const drawSurf_t *localChain = receiverPass == VK_SHADOW_RECEIVER_GLOBAL
				? vLight->localTranslucentShadowMapCasters : NULL;
			const int tile = pass.momentTile;
			vkMomentCasterPush_t basePush;
			memset( &basePush, 0, sizeof( basePush ) );
			if ( light.pointLight ) {
				// the depth cube's face projection and positive-height
				// viewport (CLOCKWISE front faces in Vulkan terms)
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pointPipeline );
				vkCmdSetFrontFace( cmd, VK_FRONT_FACE_CLOCKWISE );
				const float farClip = light.pointFar;
				const float nearClip = 0.01f;
				const float projA = -( farClip + nearClip ) / ( farClip - nearClip );
				const float projB = -( 2.0f * farClip * nearClip ) / ( farClip - nearClip );
				basePush.depthRow[ 0 ] = VK_ShadowMap_PointDepthRowZ( projA );
				basePush.depthRow[ 1 ] = VK_ShadowMap_PointDepthRowW( projB );
				basePush.depthRow[ 2 ] = farClip;
				const idVec3 origin( light.pointLightOrigin[ 0 ], light.pointLightOrigin[ 1 ],
						light.pointLightOrigin[ 2 ] );
				for ( int cubeFace = 0 ; cubeFace < 6 ; cubeFace++ ) {
					float faceViewMatrix[ 16 ];
					VK_ShadowMap_PointFaceViewMatrix( origin, cubeFace, faceViewMatrix );
					const int x = pass.momentX + ( cubeFace % 3 ) * tile;
					const int y = pass.momentY + ( cubeFace / 3 ) * tile;
					VkViewport viewport = { (float)x, (float)y, (float)tile, (float)tile, 0.0f, 1.0f };
					vkCmdSetViewport( cmd, 0, 1, &viewport );
					VkRect2D scissor = { { x, y }, { (uint32_t)tile, (uint32_t)tile } };
					vkCmdSetScissor( cmd, 0, 1, &scissor );
					basePush.depthRow[ 3 ] = (float)cubeFace;
					VK_ShadowMap_DrawMomentChain( ctx, basePush, light, 0, NULL, faceViewMatrix,
							cubeFace, vLight->globalTranslucentShadowMapCasters );
					VK_ShadowMap_DrawMomentChain( ctx, basePush, light, 0, NULL, faceViewMatrix,
							cubeFace, localChain );
				}
			} else {
				// the depth tiles' negative-height viewport (GL winding)
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, projectedPipeline );
				vkCmdSetFrontFace( cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );
				const int atlasDiv = idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );
				const int cascadeCount = idMath::ClampInt( 1, SHADOWMAP_PROJECTED_MAX_CASCADES,
						light.projectedState.cascadeCount );
				for ( int cascadeIndex = 0 ; cascadeIndex < cascadeCount ; cascadeIndex++ ) {
					float clipMatrix[ 16 ];
					R_ShadowMapClipPlanesToGLMatrix( light.projectedState.clipPlanes[ cascadeIndex ], clipMatrix );
					const int x = pass.momentX + ( cascadeIndex % atlasDiv ) * tile;
					const int y = pass.momentY + ( cascadeIndex / atlasDiv ) * tile;
					VkViewport viewport = { (float)x, (float)( y + tile ), (float)tile, -(float)tile, 0.0f, 1.0f };
					vkCmdSetViewport( cmd, 0, 1, &viewport );
					VkRect2D scissor = { { x, y }, { (uint32_t)tile, (uint32_t)tile } };
					vkCmdSetScissor( cmd, 0, 1, &scissor );
					VK_ShadowMap_DrawMomentChain( ctx, basePush, light, cascadeIndex, clipMatrix, NULL, 0,
							vLight->globalTranslucentShadowMapCasters );
					VK_ShadowMap_DrawMomentChain( ctx, basePush, light, cascadeIndex, clipMatrix, NULL, 0,
							localChain );
				}
			}
		}
	}
	vkCmdEndRendering( cmd );
	VK_ShadowMap_MomentBarrier( cmd, false );

	static bool loggedFirstMomentPass = false;
	if ( !loggedFirstMomentPass ) {
		loggedFirstMomentPass = true;
		common->Printf( "Vulkan: first translucent shadow moment pass: %d block(s) at 1/%d scale, %d draw(s)\n",
				vkShadow.momentPasses, 1 << vkShadow.momentShift, ctx.draws );
	}
	if ( ctx.skippedStage ) {
		static int skipWarnings = 0;
		if ( skipWarnings < 1 ) {
			skipWarnings++;
			common->DPrintf( "Vulkan: a translucent shadow caster stage with a cinematic or dynamic image adds no moments\n" );
		}
	}
}

bool VK_ShadowMap_RenderAtlas( const viewDef_t *viewDef ) {
	vkShadowCpuTimer renderTimer( vkShadow.cpuRenderMs );
	const bool classicCommit = vkClassicShadowTransaction.ready
		&& vkClassicShadowTransaction.view != NULL
		&& vkClassicShadowTransaction.view->viewDef == viewDef;
	if ( viewDef == NULL || vkShadow.numLights <= 0
			|| vkShadow.atlasImage == VK_NULL_HANDLE ) {
		return false;
	}

	// A missing per-class caster pipeline or pass resource invalidates only
	// the affected ownership resource (plus any alias of it). A distinct
	// pass for the same light remains usable this frame. Exact hits require
	// neither caster representability nor a caster pipeline: those properties
	// were proven by the successful update that published the signature.
	int projectedCount = classicCommit
		? vkClassicShadowTransaction.projectedCount : 0;
	int projectedFreshCount = classicCommit
		? vkClassicShadowTransaction.projectedFreshCount : 0;
	int pointFreshCount = classicCommit
		? vkClassicShadowTransaction.pointFreshCount : 0;
	int pointHitCount = classicCommit
		? vkClassicShadowTransaction.pointHitCount : 0;
	// Projected passes whose cached tile holds static depth only and still owe
	// this view's dynamic casters a LOAD-op scope after publication/restore.
	int projectedComposeCount = classicCommit
		? vkClassicShadowTransaction.projectedComposeCount : 0;
	// Exact projected hits read where they live whose image already rests in
	// the layout the receivers read it in: they owe no GPU work at all.
	int projectedRestingCount = 0;
	// Point passes that owe the same over a scratch copy of their resident
	// cube. The sealed stream composes the same passes from its sealed chains.
	int pointComposeCount = classicCommit
		? vkClassicShadowTransaction.pointComposeCount : 0;
	VkPipeline casterPipeline = classicCommit
		? vkClassicShadowTransaction.projectedCasterPipeline
		: VK_Exec_CasterPipeline();
	VkPipeline pointCasterPipeline = classicCommit
		? vkClassicShadowTransaction.pointCasterPipeline
		: VK_Exec_PointCasterPipeline();
	if ( !classicCommit ) {
	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid ) {
			continue;
		}
		for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid || pass.resourcePass != (vkShadowReceiverPass_t)passIndex ) {
				continue;
			}
			const vkShadowReceiverPass_t receiverPass =
					(vkShadowReceiverPass_t)passIndex;

			if ( light.pointLight ) {
				if ( pass.cacheHit ) {
					const vkShadowReceiverPass_t cachePass =
							VK_ShadowMap_CachePassKind(
									light.vLight, receiverPass );
					const vkPointShadowCacheEntry_t *cache =
							( pass.cacheEntry >= 0
								&& pass.cacheEntry
									< VK_SHADOW_MAX_CACHE_SLOTS )
							? &vkShadow.pointCache[
									pass.cacheEntry ] : NULL;
					if ( cache == NULL || !cache->valid
							|| !cache->reserved
							|| cache->generation
								!= tr.videoRestartCount
							|| cache->renderWorld
								!= viewDef->renderWorld
							|| cache->lightIndex
								!= VK_ShadowMap_LightIndex(
										light.vLight )
							|| cache->passKind != cachePass
							|| cache->signature
								!= pass.cacheSignature
							|| cache->size != light.tileSize
							|| cache->cube.image
								== VK_NULL_HANDLE
							|| cache->cube.layout
								!= VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {
						VK_ShadowMap_InvalidatePassResource(
								light, receiverPass );
						continue;
					}
					if ( pass.composeDynamic ) {
						// An exact hit needs neither a caster pipeline nor
						// representability, because the update that published
						// the signature proved both. A composed hit still has
						// live casters to draw, into a scratch cube it must
						// also have.
						if ( pointCasterPipeline == VK_NULL_HANDLE
								|| VK_ShadowMap_PointComposeTarget( pass )
									== NULL
								|| !VK_ShadowMap_PassCastersRepresentable(
										light, receiverPass ) ) {
							VK_ShadowMap_InvalidatePassResource(
									light, receiverPass );
							continue;
						}
						pointComposeCount++;
					}
					pointHitCount++;
					continue;
				}

				const vkPointShadowCube_t *cube = NULL;
				if ( pass.cacheUpdate && pass.cacheEntry >= 0
						&& pass.cacheEntry
							< VK_SHADOW_MAX_CACHE_SLOTS ) {
					if ( vkShadow.pointCache[
							pass.cacheEntry ].reserved ) {
						cube = &vkShadow.pointCache[
								pass.cacheEntry ].cube;
					}
				} else if ( pass.cubeIndex >= 0
						&& pass.cubeIndex
							< VK_SHADOW_MAX_POINT_CUBES ) {
					cube = &vkShadow.pointCubes[
							pass.cubeIndex ];
				}
				if ( pointCasterPipeline == VK_NULL_HANDLE
						|| cube == NULL
						|| cube->image == VK_NULL_HANDLE
						|| ( pass.composeDynamic
							&& VK_ShadowMap_PointComposeTarget( pass )
								== NULL )
						|| !VK_ShadowMap_PassCastersRepresentable(
								light, receiverPass ) ) {
					VK_ShadowMap_InvalidatePassResource( light, receiverPass );
					continue;
				}
				pointFreshCount++;
				if ( pass.composeDynamic ) {
					pointComposeCount++;
				}
			} else {
				if ( pass.cacheHit ) {
					const vkShadowReceiverPass_t cachePass =
							VK_ShadowMap_CachePassKind(
									light.vLight, receiverPass );
					const vkProjectedShadowCacheEntry_t *cache =
							( pass.cacheEntry >= 0
								&& pass.cacheEntry
									< VK_SHADOW_MAX_CACHE_SLOTS )
							? &vkShadow.projectedCache[
									pass.cacheEntry ] : NULL;
					if ( cache == NULL || !cache->valid
							|| !cache->reserved
							|| cache->generation
								!= tr.videoRestartCount
							|| cache->renderWorld
								!= viewDef->renderWorld
							|| cache->lightIndex
								!= VK_ShadowMap_LightIndex(
										light.vLight )
							|| cache->passKind != cachePass
							|| cache->signature
								!= pass.cacheSignature
							|| cache->tileSize != light.tileSize
							|| cache->blockSize
								!= VK_ShadowMap_ProjectedBlockSize( light )
							|| !VK_ShadowMap_ProjectedEntryHoldsContent(
									*cache ) ) {
						VK_ShadowMap_InvalidatePassResource(
								light, receiverPass );
					} else if ( pass.composeDynamic
							&& ( casterPipeline == VK_NULL_HANDLE
								|| !VK_ShadowMap_PassCastersRepresentable(
										light, receiverPass ) ) ) {
						// An exact hit normally needs neither a caster
						// pipeline nor representability, because the update
						// that published the signature already proved both.
						// A composed hit still has live dynamic casters to
						// draw, so it needs both again.
						VK_ShadowMap_InvalidatePassResource(
								light, receiverPass );
					} else {
						projectedCount++;
						if ( pass.composeDynamic ) {
							projectedComposeCount++;
						}
						if ( pass.residentSet != VK_NULL_HANDLE
								&& pass.composeTileSlot == 0
								&& cache->layout
									== VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
							projectedRestingCount++;
						}
					}
					continue;
				}
				if ( casterPipeline == VK_NULL_HANDLE
						|| !VK_ShadowMap_PassCastersRepresentable(
								light, receiverPass ) ) {
					VK_ShadowMap_InvalidatePassResource( light, receiverPass );
					continue;
				}
				if ( pass.sharesStatic ) {
					// The LOCAL pass publishes, in this view, the entry this
					// pass is restored from. It renders nothing of its own.
					const vkShadowPassState_t &owner =
							light.passes[ VK_SHADOW_RECEIVER_LOCAL ];
					if ( !owner.valid || !owner.cacheUpdate
							|| owner.cacheEntry != pass.cacheEntry
							|| pass.cacheEntry < 0
							|| pass.cacheEntry
								>= VK_SHADOW_MAX_CACHE_SLOTS
							|| !vkShadow.projectedCache[
									pass.cacheEntry ].reserved
							|| vkShadow.projectedCache[
									pass.cacheEntry ].image
								== VK_NULL_HANDLE ) {
						VK_ShadowMap_InvalidatePassResource(
								light, receiverPass );
						continue;
					}
					projectedCount++;
					projectedComposeCount++;
					continue;
				}
				if ( pass.cacheUpdate
						&& ( pass.cacheEntry < 0
							|| pass.cacheEntry
								>= VK_SHADOW_MAX_CACHE_SLOTS
							|| !vkShadow.projectedCache[
									pass.cacheEntry ].reserved
							|| vkShadow.projectedCache[
									pass.cacheEntry ].image
								== VK_NULL_HANDLE ) ) {
					VK_ShadowMap_InvalidatePassResource(
							light, receiverPass );
					continue;
				}
				projectedCount++;
				projectedFreshCount++;
				if ( pass.composeDynamic ) {
					projectedComposeCount++;
				}
			}
		}
	}
	}
	if ( projectedCount + pointFreshCount + pointHitCount == 0 ) {
		return false;
	}

	// A view made exclusively of resident hits performs no GPU work: the point
	// ones' identity-owned descriptor cubes are already sampleable, and so is
	// every projected tile that is read where it lives and already rests in
	// that layout. A composed hit is not one of those: it still owes its copy
	// and live casters. (The test above left at least one hit.)
	if ( projectedCount == projectedRestingCount && pointFreshCount == 0
			&& pointComposeCount == 0
			&& ( classicCommit || vkShadow.momentPasses == 0 ) ) {
		// The timing report describes what became readable during this view,
		// and the spans of earlier views are read nowhere else. A view with
		// nothing to record still collects them: a long run of such views
		// would otherwise repeat the last report and let them age out as
		// dropped.
		VK_ShadowGpuTiming_BeginView( classicCommit
				? vkClassicShadowTransaction.frameSlot
				: VK_Exec_ActiveFrameSlot() );
		VK_ShadowMap_FinalizeCachePasses( viewDef );
		return true;
	}

	VkCommandBuffer cmd = classicCommit
		? vkClassicShadowTransaction.cmd : VK_Exec_ActiveCmd();
	// A composed hit draws this view's dynamic casters over its restored
	// tile, so it needs the solid alpha descriptor as much as a fresh map.
	// Without one the caster pipeline samples whatever set 0 the scene last
	// bound: a multisampled scene image under MSAA (VUID-RuntimeSpirv-
	// samples-08725 during vk-direct-shadow-projected at 4x).
	const int casterPassCount = projectedFreshCount + pointFreshCount
			+ projectedComposeCount + pointComposeCount;
	const bool needWhiteSet = casterPassCount > 0
			|| ( !classicCommit && vkShadow.momentPasses > 0 );
	VkDescriptorSet whiteSet = classicCommit
		? vkClassicShadowTransaction.whiteSet : VK_NULL_HANDLE;
	if ( !classicCommit && needWhiteSet
			&& globalImages->whiteImage != NULL ) {
		whiteSet = VK_Exec_ImageDescriptor(
				globalImages->whiteImage->GetDeviceHandle(), true );
	}
	if ( cmd == VK_NULL_HANDLE
			|| ( needWhiteSet && whiteSet == VK_NULL_HANDLE ) ) {
		VK_ShadowMap_AbandonPreparedLights();
		return false;
	}

	// This nested span separates map production from worldLights (which also
	// includes receiver shading). The frame profiler owns/reset/retires its
	// query pair; no extra readback or GPU wait is introduced here.
	const bool profileMainView = !viewDef->isSubview && viewDef->superView == NULL
		&& ( viewDef->renderFlags & RF_PORTAL_SKY ) == 0;
	vkGpuPhaseScope mapTiming( cmd, VK_GPU_PHASE_WORLD_SHADOW_MAPS, profileMainView );
	VK_Exec_EndMainRendering();

	vkCasterPassCtx_t ctx;
	memset( &ctx, 0, sizeof( ctx ) );
	ctx.cmd = cmd;
	ctx.slot = classicCommit ? vkClassicShadowTransaction.frameSlot
		: VK_Exec_ActiveFrameSlot();
	ctx.layout = classicCommit ? vkClassicShadowTransaction.layout
		: VK_Exec_BasePipelineLayout();
	ctx.whiteSet = whiteSet;
	ctx.boundCullMode = (VkCullModeFlags)~0u;
	// r_shadowMapDebugMode 10 isolates the caster-side offset from receiver
	// bias by zeroing it, exactly as RB_ShadowMapPolygonFactor/-Offset do.
	const bool casterOffsetOff = idMath::ClampInt( 0,
			SHADOWMAP_DEBUGMODE_COUNT - 1,
			r_shadowMapDebugMode.GetInteger() )
				== SHADOWMAP_DEBUGMODE_CASTER_OFFSET_OFF;
	ctx.slopeFactor = casterOffsetOff
			? 0.0f : r_shadowMapPolygonFactor.GetFloat();
	// pre-scaled to one resolvable depth-buffer step (glPolygonOffset parity)
	ctx.constOffset = ( casterOffsetOff
			? 0.0f : r_shadowMapPolygonOffset.GetFloat() )
			* ( 1.0f / 16777216.0f );

	// Resolve whatever the GPU finished since the last view and start this
	// view's report. Every span below opens outside a dynamic-rendering
	// scope, because resetting its query pair inside one is illegal.
	VK_ShadowGpuTiming_BeginView( ctx.slot );

	if ( projectedCount > 0 ) {
		VkImageLayout atlasLayout = vkShadow.atlasLayout;
		if ( projectedFreshCount > 0 ) {
			vkGpuPhaseScope projectedTiming( cmd, VK_GPU_PHASE_SHADOW_PROJECTED, profileMainView );
			vkGpuProjectedShadowStatisticsScope projectedStatistics( cmd, profileMainView );
			VK_ShadowGpuTiming_BeginPhase( cmd,
					VK_SHADOW_TIMING_MAP_RENDER );
			VK_ShadowMap_ImageBarrier( cmd, vkShadow.atlasImage, 1,
					atlasLayout,
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
					atlasLayout
						== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
							? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
							: VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
					atlasLayout
						== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
							? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
					VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
						| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
					VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
						| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT );
			atlasLayout =
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

			// One depth-only scope over the fresh ownership blocks; the clear also
			// establishes transparent/zero-alpha ownership maps as valid
			// empty depth instead of spuriously falling back to stencil.
			VkRenderingAttachmentInfo depth;
			memset( &depth, 0, sizeof( depth ) );
			depth.sType =
					VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
			depth.imageView = vkShadow.atlasAttachmentView;
			depth.imageLayout =
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
			depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			depth.clearValue.depthStencil.depth = 1.0f;
			depth.clearValue.depthStencil.stencil = 0;

			VkRenderingInfo ri;
			memset( &ri, 0, sizeof( ri ) );
			ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
			ri.renderArea.extent.width =
					(uint32_t)vkShadow.atlasSize;
			ri.renderArea.extent.height =
					(uint32_t)vkShadow.atlasSize;
			if ( !r_vkShadowFullAtlasClear.GetBool() ) {
				int right = 0, bottom = 0;
				for ( int i = 0; i < vkShadow.numLights; ++i ) {
					const vkShadowLightState_t &light = vkShadow.lights[i];
					if ( !light.valid || light.pointLight ) continue;
					const int blockSize = VK_ShadowMap_ProjectedBlockSize( light );
					for ( int p = 0; p < VK_SHADOW_RECEIVER_PASS_COUNT; ++p ) {
						const vkShadowPassState_t &pass = light.passes[p];
						if ( !pass.valid || pass.cacheHit || pass.sharesStatic || pass.resourcePass != p ) continue;
						right = Max( right, pass.tileX + blockSize );
						bottom = Max( bottom, pass.tileY + blockSize );
					}
				}
				// Cache hits are restored after this scope. No receiver samples
				// unallocated atlas space; every fresh block remains fully cleared.
				if ( right > 0 && bottom > 0 ) {
					ri.renderArea.extent.width = (uint32_t)Min( right, vkShadow.atlasSize );
					ri.renderArea.extent.height = (uint32_t)Min( bottom, vkShadow.atlasSize );
				}
			}
			ri.layerCount = 1;
			ri.pDepthAttachment = &depth;
			ri.pStencilAttachment =
					VK_ShadowMap_UseStencilAttachment() ? &depth : NULL;
			vkCmdBeginRendering( cmd, &ri );

			vkCmdBindPipeline( cmd,
					VK_PIPELINE_BIND_POINT_GRAPHICS,
					casterPipeline );
			vkCmdSetDepthTestEnable( cmd, VK_TRUE );
			vkCmdSetDepthWriteEnable( cmd, VK_TRUE );
			vkCmdSetDepthCompareOp( cmd,
					VK_COMPARE_OP_LESS_OR_EQUAL );
			vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
			vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
			vkCmdSetStencilTestEnable( cmd, VK_FALSE );
			if ( vkCtx.depthBoundsSupported ) {
				vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
			}
			vkCmdSetFrontFace( cmd,
					VK_FRONT_FACE_COUNTER_CLOCKWISE );

			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				vkShadowLightState_t &light =
						vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				for ( int passIndex = 0 ;
						passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
						passIndex++ ) {
					const vkShadowReceiverPass_t receiverPass =
							(vkShadowReceiverPass_t)passIndex;
					vkShadowPassState_t &pass =
							light.passes[ passIndex ];
					// a hit is restored after this scope, and so is a pass
					// that shares the LOCAL pass's entry
					if ( !pass.valid || pass.cacheHit || pass.sharesStatic
							|| pass.resourcePass
								!= receiverPass ) {
						continue;
					}
					const vkClassicShadowPassPlan_t *classicPass =
						classicCommit ? VK_ClassicShadow_FindPassPlan(
							&light, receiverPass ) : NULL;
					const bool reusableLocalDepth = !classicCommit
						&& receiverPass == VK_SHADOW_RECEIVER_GLOBAL
						&& VK_ShadowMap_CanReuseLocalDepth( light );
					// PCSS uses NEAREST raw depths. Taking their minimum in the
					// receiver is exactly the depth-test union, including blocker
					// search. Hardware-filtered compares cannot use this shortcut.
					pass.unionLocalDepth = reusableLocalDepth
						&& r_vkShadowOwnershipUnion.GetBool()
						&& R_ShadowMapProjectedFilterSettings( light.vLight ).filterMode == 2
						&& r_shadowMapDebugMode.GetInteger() == 0
						&& !r_shadowMapDebugOverlay.GetBool()
						&& !r_shadowMapTranslucentMoments.GetBool();
					const bool copiedLocalDepth = reusableLocalDepth
						&& !pass.unionLocalDepth && r_vkShadowOwnershipCopy.GetBool();
					pass.copiedLocalDepth = copiedLocalDepth;
					if ( pass.unionLocalDepth ) {
						static bool reportedOwnershipUnion = false;
						if ( !reportedOwnershipUnion ) {
							reportedOwnershipUnion = true;
							common->Printf( "Vulkan: projected shadow ownership depth union active\n" );
						}
					}
					if ( copiedLocalDepth ) {
						vkCmdEndRendering( cmd );
						VK_ShadowMap_CopyLocalDepth( cmd, light );
						depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
						vkCmdBeginRendering( cmd, &ri );
						static bool reportedOwnershipCopy = false;
						if ( !reportedOwnershipCopy ) {
							reportedOwnershipCopy = true;
							common->Printf( "Vulkan: projected shadow ownership depth copy active\n" );
						}
					}

					ctx.unsupportedCaster = false;
					int drawnCasters = 0;
					const int cascadeCount = idMath::ClampInt( 1, SHADOWMAP_PROJECTED_MAX_CASCADES, light.projectedState.cascadeCount );
					const int atlasDiv = idMath::ClampInt( 1, 2, light.projectedState.atlasDiv );
					vkShadow.atlasTilesRendered += cascadeCount;
					vkShadow.atlasTilesAllocated += atlasDiv * atlasDiv;
					for ( int cascadeIndex = 0 ;
							cascadeIndex < cascadeCount ;
							cascadeIndex++ ) {
						const int cascadeTileX = pass.tileX
								+ ( cascadeIndex % atlasDiv )
									* light.tileSize;
						const int cascadeTileY = pass.tileY
								+ ( cascadeIndex / atlasDiv )
									* light.tileSize;

						VkViewport viewport;
						viewport.x = (float)cascadeTileX;
						viewport.y =
								(float)( cascadeTileY
									+ light.tileSize );
						viewport.width =
								(float)light.tileSize;
						viewport.height =
								-(float)light.tileSize;
						viewport.minDepth = 0.0f;
						viewport.maxDepth = 1.0f;
						vkCmdSetViewport( cmd, 0, 1,
								&viewport );

						VkRect2D scissor;
						scissor.offset.x = cascadeTileX;
						scissor.offset.y = cascadeTileY;
						scissor.extent.width =
								(uint32_t)light.tileSize;
						scissor.extent.height =
								(uint32_t)light.tileSize;
						vkCmdSetScissor( cmd, 0, 1,
								&scissor );

						const idPlane& projectionW = light.projectedState.clipPlanes[cascadeIndex][3];
						vkGpuProjectedShadowStatisticsScope cascadeStatistics( cmd,
							profileMainView && vkCtx.pipelineStatisticsEnabled, 1 + passIndex * 4 + cascadeIndex, i,
							projectionW[0] == 0.0f && projectionW[1] == 0.0f && projectionW[2] == 0.0f && projectionW[3] == 1.0f );

						// A pass that will publish this tile as a cache
						// entry renders static depth only; its dynamics
						// compose over the published copy below.
						if ( classicCommit ) {
							drawnCasters +=
								VK_ClassicShadow_DrawProjectedPass(
									ctx, *classicPass, cascadeIndex,
									pass.composeDynamic
										? VK_SHADOW_CHAINS_STATIC_ONLY
										: VK_SHADOW_CHAINS_ALL );
						} else {
							drawnCasters +=
									VK_ShadowMap_DrawPassCasters(
											ctx, light, receiverPass,
											cascadeIndex,
											pass.composeDynamic
												? VK_SHADOW_CHAINS_STATIC_ONLY
												: VK_SHADOW_CHAINS_ALL, copiedLocalDepth || pass.unionLocalDepth );
						}
					}
					// A fully transparent represented perforated chain emits
					// zero draws by design; the clear map is still complete.
					if ( !classicCommit && ctx.unsupportedCaster ) {
						VK_ShadowMap_InvalidatePassResource(
								light, receiverPass );
					}

					static bool loggedFirstShadowPass = false;
					if ( !loggedFirstShadowPass && pass.valid ) {
						loggedFirstShadowPass = true;
						common->Printf(
								"Vulkan: first shadow-map pass: %d prepared lights, %s %d cascade(s), tile %d block at (%d,%d) of %d\n",
								vkShadow.numLights,
								receiverPass
									== VK_SHADOW_RECEIVER_LOCAL
										? "LOCAL" : "GLOBAL",
								cascadeCount, light.tileSize,
								pass.tileX, pass.tileY,
								vkShadow.atlasSize );
					}
					(void)drawnCasters;
				}
			}
			vkCmdEndRendering( cmd );
			VK_ShadowGpuTiming_EndPhase( cmd,
					VK_SHADOW_TIMING_MAP_RENDER );
		}

		bool haveCacheUpdates = false;
		for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
			const vkShadowLightState_t &light =
					vkShadow.lights[ i ];
			if ( !light.valid || light.pointLight ) {
				continue;
			}
			for ( int passIndex = 0 ;
					passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
					passIndex++ ) {
				const vkShadowPassState_t &pass =
						light.passes[ passIndex ];
				if ( pass.valid && pass.cacheUpdate
						&& pass.resourcePass
							== (vkShadowReceiverPass_t)passIndex ) {
					haveCacheUpdates = true;
				}
			}
		}
		// A hit is either restored into its atlas tile by a copy, or read where
		// it lives, which owes its image a layout change at most.
		bool haveCacheCopies = false;
		bool haveResidentTransitions = false;
		bool haveComposeTileRestores = false;
		for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
			const vkShadowLightState_t &light =
					vkShadow.lights[ i ];
			if ( !light.valid || light.pointLight ) {
				continue;
			}
			for ( int passIndex = 0 ;
					passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
					passIndex++ ) {
				const vkShadowPassState_t &pass =
						light.passes[ passIndex ];
				if ( !pass.valid
						|| !( pass.cacheHit || pass.sharesStatic )
						|| pass.resourcePass
							!= (vkShadowReceiverPass_t)passIndex
						|| pass.cacheEntry < 0
						|| pass.cacheEntry
							>= VK_SHADOW_MAX_CACHE_SLOTS ) {
					continue;
				}
				if ( pass.composeTileSlot > 0
						&& pass.composeTileSlot <= VK_SHADOW_MAX_COMPOSE_TILES ) {
					const vkProjectedComposeTile_t &tile =
							vkShadow.composeTiles[ pass.composeTileSlot - 1 ];
					if ( !tile.seeded || tile.dirtyRectCount > 0 ) {
						haveComposeTileRestores = true;
					}
					continue;
				}
				if ( pass.residentSet == VK_NULL_HANDLE ) {
					haveCacheCopies = true;
				} else if ( vkShadow.projectedCache[
						pass.cacheEntry ].layout
							!= VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
					haveResidentTransitions = true;
				}
			}
		}
		if ( haveComposeTileRestores ) {
			haveResidentTransitions = true;
		}
		const bool haveCacheHits =
				haveCacheCopies || haveResidentTransitions;
		// Publication and restore are one phase: both are resident-cache
		// transfers, and OpenGL reports them together as reuse.
		vkGpuPhaseScope cacheTiming( cmd, VK_GPU_PHASE_SHADOW_CACHE,
			profileMainView && ( haveCacheUpdates || haveCacheHits ) );
		if ( haveCacheUpdates || haveCacheHits ) {
			VK_ShadowGpuTiming_BeginPhase( cmd,
					VK_SHADOW_TIMING_CACHE_REUSE );
		}
		if ( haveCacheUpdates ) {
			const VkPipelineStageFlags2 srcStage =
					atlasLayout
						== VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
					? ( VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
						| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT )
					: VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			const VkAccessFlags2 srcAccess =
					atlasLayout
						== VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
					? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
					: VK_ACCESS_2_TRANSFER_WRITE_BIT;
			VkImageMemoryBarrier2 cacheBarriers[ VK_SHADOW_MAX_CACHE_SLOTS + 1 ];
			uint32_t cacheBarrierCount = 0;
			cacheBarriers[ cacheBarrierCount++ ] = VK_ShadowMap_MakeImageBarrier(
					vkShadow.atlasImage, 1,
					atlasLayout,
					VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					srcStage, srcAccess,
					VK_PIPELINE_STAGE_2_TRANSFER_BIT,
					VK_ACCESS_2_TRANSFER_READ_BIT );
			atlasLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				vkShadowLightState_t &light = vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
					const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
					vkShadowPassState_t &pass = light.passes[ passIndex ];
					if ( !pass.valid || !pass.cacheUpdate || pass.resourcePass != receiverPass
							|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
						continue;
					}
					VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
							VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
							cacheBarriers, cacheBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );
				}
			}
			VK_ShadowMap_FlushImageBarriers( cmd, cacheBarriers, cacheBarrierCount );

			cacheBarrierCount = 0;
			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				vkShadowLightState_t &light = vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
					const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
					vkShadowPassState_t &pass = light.passes[ passIndex ];
					if ( !pass.valid || !pass.cacheUpdate || pass.resourcePass != receiverPass
							|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
						continue;
					}
					vkProjectedShadowCacheEntry_t &cache = vkShadow.projectedCache[ pass.cacheEntry ];
					VK_ShadowMap_CopyDepthTile( cmd,
							vkShadow.atlasImage,
							pass.tileX, pass.tileY,
							cache.image, 0, 0,
							VK_ShadowMap_ProjectedBlockSize( light ) );
					const int otherIndex = 1 - passIndex;
					const vkShadowPassState_t &otherPass = light.passes[ otherIndex ];
					const bool copiedThisView = otherPass.valid
							&& otherPass.sharesStatic
							&& otherPass.residentSet == VK_NULL_HANDLE
							&& otherPass.resourcePass == (vkShadowReceiverPass_t)otherIndex
							&& otherPass.cacheEntry == pass.cacheEntry;
					VK_ShadowMap_AppendProjectedTransition( cache,
							copiedThisView
								? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
								: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							cacheBarriers, cacheBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );
				}
			}
			VK_ShadowMap_FlushImageBarriers( cmd, cacheBarriers, cacheBarrierCount );
		}

		if ( haveComposeTileRestores ) {
			VK_ShadowMap_RestoreComposeTiles( cmd );
		}

		if ( haveCacheHits ) {
			VkImageMemoryBarrier2 hitBarriers[ VK_SHADOW_MAX_CACHE_SLOTS + 1 ];
			uint32_t hitBarrierCount = 0;
			if ( haveCacheCopies && atlasLayout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ) {
				VkPipelineStageFlags2 srcStage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
				VkAccessFlags2 srcAccess = VK_ACCESS_2_TRANSFER_READ_BIT;
				if ( atlasLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL ) {
					srcStage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
					srcAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				} else if ( atlasLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {
					srcStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
					srcAccess = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
				} else if ( atlasLayout == VK_IMAGE_LAYOUT_UNDEFINED ) {
					srcStage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
					srcAccess = 0;
				}
				hitBarriers[ hitBarrierCount++ ] = VK_ShadowMap_MakeImageBarrier(
						vkShadow.atlasImage, 1,
						atlasLayout,
						VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						srcStage, srcAccess,
						VK_PIPELINE_STAGE_2_TRANSFER_BIT,
						VK_ACCESS_2_TRANSFER_WRITE_BIT );
				atlasLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			}
			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				vkShadowLightState_t &light = vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
					const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
					vkShadowPassState_t &pass = light.passes[ passIndex ];
					if ( !pass.valid || !( pass.cacheHit || pass.sharesStatic )
							|| pass.residentSet != VK_NULL_HANDLE
							|| pass.resourcePass != receiverPass
							|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
						continue;
					}
					VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
							VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
							hitBarriers, hitBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );
				}
			}
			VK_ShadowMap_FlushImageBarriers( cmd, hitBarriers, hitBarrierCount );

			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				vkShadowLightState_t &light = vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
					const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
					vkShadowPassState_t &pass = light.passes[ passIndex ];
					if ( !pass.valid || !( pass.cacheHit || pass.sharesStatic )
							|| pass.residentSet != VK_NULL_HANDLE
							|| pass.resourcePass != receiverPass
							|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
						continue;
					}
					vkProjectedShadowCacheEntry_t &cache = vkShadow.projectedCache[ pass.cacheEntry ];
					VK_ShadowMap_CopyDepthTile( cmd,
							cache.image, 0, 0,
							vkShadow.atlasImage,
							pass.tileX, pass.tileY,
							VK_ShadowMap_ProjectedBlockSize( light ) );
				}
			}
			// The entries read where they live come after every copy: one
			// may have just served as the source of its light's other pass,
			// and the receivers sample it in the layout set here.
			hitBarrierCount = 0;
			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				vkShadowLightState_t &light = vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
					const vkShadowPassState_t &pass = light.passes[ passIndex ];
					if ( !pass.valid || !pass.cacheHit || pass.residentSet == VK_NULL_HANDLE
							|| pass.composeTileSlot != 0
							|| pass.resourcePass != (vkShadowReceiverPass_t)passIndex
							|| pass.cacheEntry < 0 || pass.cacheEntry >= VK_SHADOW_MAX_CACHE_SLOTS ) {
						continue;
					}
					VK_ShadowMap_AppendProjectedTransition( vkShadow.projectedCache[ pass.cacheEntry ],
							VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							hitBarriers, hitBarrierCount, VK_SHADOW_MAX_CACHE_SLOTS + 1 );
				}
			}
			VK_ShadowMap_FlushImageBarriers( cmd, hitBarriers, hitBarrierCount );
		}

		if ( haveCacheUpdates || haveCacheHits ) {
			VK_ShadowGpuTiming_EndPhase( cmd,
					VK_SHADOW_TIMING_CACHE_REUSE );
		}

		cacheTiming.End();

		// GL SHADOWMAP_RENDER_COMPOSE_DYNAMIC (draw_arb2.cpp): every cached
		// tile now holds this light's STATIC depth, whether it was just
		// published or restored from a resident entry. Re-enter the atlas (or
		// each persistent compose tile's dirty bounding rect) with loadOp LOAD
		// and draw only the dynamic chains over it.
		if ( projectedComposeCount > 0
				&& casterPipeline != VK_NULL_HANDLE ) {
			vkGpuPhaseScope composeTiming( cmd, VK_GPU_PHASE_SHADOW_COMPOSE, profileMainView );
			// OpenGL times compose under MAP_RENDER too; the composed=
			// counter is what separates it in the report.
			VK_ShadowGpuTiming_BeginPhase( cmd,
					VK_SHADOW_TIMING_MAP_RENDER );

			int atlasComposeCount = 0;
			int tileComposeCount = 0;
			int composeLeft = vkShadow.atlasSize;
			int composeTop = vkShadow.atlasSize;
			int composeRight = 0;
			int composeBottom = 0;
			for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
				const vkShadowLightState_t &light = vkShadow.lights[ i ];
				if ( !light.valid || light.pointLight ) {
					continue;
				}
				const int blockSize = VK_ShadowMap_ProjectedBlockSize( light );
				for ( int p = 0 ; p < VK_SHADOW_RECEIVER_PASS_COUNT ; p++ ) {
					const vkShadowPassState_t &pass = light.passes[ p ];
					if ( !pass.valid || !pass.composeDynamic || pass.resourcePass != p ) {
						continue;
					}
					if ( pass.composeTileSlot > 0 && pass.composeTileSlot <= VK_SHADOW_MAX_COMPOSE_TILES ) {
						tileComposeCount++;
						continue;
					}
					atlasComposeCount++;
					composeLeft = Min( composeLeft, pass.tileX );
					composeTop = Min( composeTop, pass.tileY );
					composeRight = Max( composeRight, pass.tileX + blockSize );
					composeBottom = Max( composeBottom, pass.tileY + blockSize );
				}
			}

			if ( atlasComposeCount > 0 ) {
				// The tiles reaching this scope were produced by depth writes,
				// cache-publication transfer reads, or resident-restore transfer
				// writes. One layout cannot describe every producer, so take the
				// union like the closing transition does.
				VK_ShadowMap_ImageBarrier( cmd, vkShadow.atlasImage, 1,
						atlasLayout,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
						VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_TRANSFER_BIT,
						VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
							| VK_ACCESS_2_TRANSFER_READ_BIT
							| VK_ACCESS_2_TRANSFER_WRITE_BIT,
						VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
							| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT );
				atlasLayout =
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

				VkRenderingAttachmentInfo depth;
				memset( &depth, 0, sizeof( depth ) );
				depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
				depth.imageView = vkShadow.atlasAttachmentView;
				depth.imageLayout =
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
				depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

				VkRenderingInfo ri;
				memset( &ri, 0, sizeof( ri ) );
				ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
				if ( composeRight > composeLeft && composeBottom > composeTop ) {
					composeLeft = Max( 0, composeLeft );
					composeTop = Max( 0, composeTop );
					composeRight = Min( vkShadow.atlasSize, composeRight );
					composeBottom = Min( vkShadow.atlasSize, composeBottom );
					ri.renderArea.offset.x = composeLeft;
					ri.renderArea.offset.y = composeTop;
					ri.renderArea.extent.width = (uint32_t)( composeRight - composeLeft );
					ri.renderArea.extent.height = (uint32_t)( composeBottom - composeTop );
				} else {
					ri.renderArea.extent.width = (uint32_t)vkShadow.atlasSize;
					ri.renderArea.extent.height = (uint32_t)vkShadow.atlasSize;
				}
				ri.layerCount = 1;
				ri.pDepthAttachment = &depth;
				ri.pStencilAttachment =
						VK_ShadowMap_UseStencilAttachment() ? &depth : NULL;
				vkCmdBeginRendering( cmd, &ri );

				// The fresh scope may not have run at all (a view of pure cache
				// hits), so re-establish the whole caster state here, including
				// the set-0 image the first caster draw binds.
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
						casterPipeline );
				ctx.boundImageSet = VK_NULL_HANDLE;
				vkCmdSetDepthTestEnable( cmd, VK_TRUE );
				vkCmdSetDepthWriteEnable( cmd, VK_TRUE );
				vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
				vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
				vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
				vkCmdSetStencilTestEnable( cmd, VK_FALSE );
				if ( vkCtx.depthBoundsSupported ) {
					vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
				}
				vkCmdSetFrontFace( cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );
				ctx.boundCullMode = (VkCullModeFlags)~0u;

				for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
					vkShadowLightState_t &light = vkShadow.lights[ i ];
					if ( !light.valid || light.pointLight ) {
						continue;
					}
					for ( int passIndex = 0 ;
							passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
							passIndex++ ) {
						const vkShadowReceiverPass_t receiverPass =
								(vkShadowReceiverPass_t)passIndex;
						vkShadowPassState_t &pass =
								light.passes[ passIndex ];
						if ( !pass.valid || !pass.composeDynamic
								|| pass.composeTileSlot != 0
								|| pass.resourcePass != receiverPass ) {
							continue;
						}
						const int cascadeCount = idMath::ClampInt( 1,
								SHADOWMAP_PROJECTED_MAX_CASCADES,
								light.projectedState.cascadeCount );
						const int atlasDiv = idMath::ClampInt( 1, 2,
								light.projectedState.atlasDiv );
						const vkClassicShadowPassPlan_t *classicPass =
							classicCommit ? VK_ClassicShadow_FindPassPlan(
								&light, receiverPass ) : NULL;
						if ( classicCommit && classicPass == NULL ) {
							R_RenderThread_Error(
								"Vulkan: sealed projected compose plan was lost after preflight", true );
							continue;
						}
						ctx.unsupportedCaster = false;
						for ( int cascadeIndex = 0 ;
								cascadeIndex < cascadeCount ;
								cascadeIndex++ ) {
							const int cascadeTileX = pass.tileX
									+ ( cascadeIndex % atlasDiv )
										* light.tileSize;
							const int cascadeTileY = pass.tileY
									+ ( cascadeIndex / atlasDiv )
										* light.tileSize;

							VkViewport viewport;
							viewport.x = (float)cascadeTileX;
							viewport.y = (float)( cascadeTileY
									+ light.tileSize );
							viewport.width = (float)light.tileSize;
							viewport.height = -(float)light.tileSize;
							viewport.minDepth = 0.0f;
							viewport.maxDepth = 1.0f;
							vkCmdSetViewport( cmd, 0, 1, &viewport );

							VkRect2D scissor;
							scissor.offset.x = cascadeTileX;
							scissor.offset.y = cascadeTileY;
							scissor.extent.width =
									(uint32_t)light.tileSize;
							scissor.extent.height =
									(uint32_t)light.tileSize;
							vkCmdSetScissor( cmd, 0, 1, &scissor );

							if ( classicCommit ) {
								VK_ClassicShadow_DrawProjectedPass( ctx,
										*classicPass, cascadeIndex,
										VK_SHADOW_CHAINS_DYNAMIC_ONLY );
							} else {
								VK_ShadowMap_DrawPassCasters( ctx, light,
										receiverPass, cascadeIndex,
										VK_SHADOW_CHAINS_DYNAMIC_ONLY );
							}
						}
						if ( !classicCommit && ctx.unsupportedCaster ) {
							VK_ShadowMap_InvalidatePassResource(
									light, receiverPass );
						}
					}
				}
				vkCmdEndRendering( cmd );
			}

			if ( tileComposeCount > 0 ) {
				for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
					vkShadowLightState_t &light = vkShadow.lights[ i ];
					if ( !light.valid || light.pointLight ) {
						continue;
					}
					for ( int passIndex = 0 ;
							passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ;
							passIndex++ ) {
						const vkShadowReceiverPass_t receiverPass =
								(vkShadowReceiverPass_t)passIndex;
						vkShadowPassState_t &pass = light.passes[ passIndex ];
						if ( !pass.valid || !pass.composeDynamic
								|| pass.composeTileSlot <= 0
								|| pass.composeTileSlot > VK_SHADOW_MAX_COMPOSE_TILES
								|| pass.resourcePass != receiverPass ) {
							continue;
						}
						vkProjectedComposeTile_t &tile =
								vkShadow.composeTiles[ pass.composeTileSlot - 1 ];
						const vkClassicShadowPassPlan_t *classicPass =
							classicCommit ? VK_ClassicShadow_FindPassPlan(
								&light, receiverPass ) : NULL;
						if ( classicCommit && classicPass == NULL ) {
							R_RenderThread_Error(
								"Vulkan: sealed projected compose plan was lost after preflight", true );
							continue;
						}
						VkRect2D newCascadeRects[ SHADOWMAP_PROJECTED_MAX_CASCADES ];
						bool newCascadeActive[ SHADOWMAP_PROJECTED_MAX_CASCADES ];
						VK_ShadowMap_ComputeComposeDirtyRects( light, receiverPass,
								classicCommit, classicPass, newCascadeRects, newCascadeActive );

						const int cascadeCount = idMath::ClampInt( 1,
								SHADOWMAP_PROJECTED_MAX_CASCADES,
								light.projectedState.cascadeCount );
						const int atlasDiv = idMath::ClampInt( 1, 2,
								light.projectedState.atlasDiv );
						int uLeft = tile.blockSize;
						int uTop = tile.blockSize;
						int uRight = 0;
						int uBottom = 0;
						int newDirtyCount = 0;
						VkRect2D packedDirty[ SHADOWMAP_PROJECTED_MAX_CASCADES ];
						for ( int c = 0 ; c < cascadeCount ; c++ ) {
							if ( !newCascadeActive[ c ] ) {
								continue;
							}
							packedDirty[ newDirtyCount++ ] = newCascadeRects[ c ];
							uLeft = Min( uLeft, newCascadeRects[ c ].offset.x );
							uTop = Min( uTop, newCascadeRects[ c ].offset.y );
							uRight = Max( uRight, newCascadeRects[ c ].offset.x + (int)newCascadeRects[ c ].extent.width );
							uBottom = Max( uBottom, newCascadeRects[ c ].offset.y + (int)newCascadeRects[ c ].extent.height );
						}

						if ( newDirtyCount > 0 && uRight > uLeft && uBottom > uTop ) {
							VkImageMemoryBarrier2 barrier;
							uint32_t barrierCount = 0;
							if ( VK_ShadowMap_AppendComposeTransition( tile,
									VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
									&barrier, barrierCount, 1 ) ) {
								VK_ShadowMap_FlushImageBarriers( cmd, &barrier, barrierCount );
							}

							VkRenderingAttachmentInfo depth;
							memset( &depth, 0, sizeof( depth ) );
							depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
							depth.imageView = tile.attachmentView;
							depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
							depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
							depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

							VkRenderingInfo ri;
							memset( &ri, 0, sizeof( ri ) );
							ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
							ri.renderArea.offset.x = uLeft;
							ri.renderArea.offset.y = uTop;
							ri.renderArea.extent.width = (uint32_t)( uRight - uLeft );
							ri.renderArea.extent.height = (uint32_t)( uBottom - uTop );
							ri.layerCount = 1;
							ri.pDepthAttachment = &depth;
							ri.pStencilAttachment = VK_ShadowMap_UseStencilAttachment() ? &depth : NULL;
							vkCmdBeginRendering( cmd, &ri );

							vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, casterPipeline );
							ctx.boundImageSet = VK_NULL_HANDLE;
							vkCmdSetDepthTestEnable( cmd, VK_TRUE );
							vkCmdSetDepthWriteEnable( cmd, VK_TRUE );
							vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
							vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
							vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
							vkCmdSetStencilTestEnable( cmd, VK_FALSE );
							if ( vkCtx.depthBoundsSupported ) {
								vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
							}
							vkCmdSetFrontFace( cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );
							ctx.boundCullMode = (VkCullModeFlags)~0u;
							ctx.unsupportedCaster = false;

							for ( int c = 0 ; c < cascadeCount ; c++ ) {
								if ( !newCascadeActive[ c ] ) {
									continue;
								}
								const int cascadeTileX = ( c % atlasDiv ) * light.tileSize;
								const int cascadeTileY = ( c / atlasDiv ) * light.tileSize;
								VkViewport viewport;
								viewport.x = (float)cascadeTileX;
								viewport.y = (float)( cascadeTileY + light.tileSize );
								viewport.width = (float)light.tileSize;
								viewport.height = -(float)light.tileSize;
								viewport.minDepth = 0.0f;
								viewport.maxDepth = 1.0f;
								vkCmdSetViewport( cmd, 0, 1, &viewport );
								// Hardware scissor equals the recorded dirty rect,
								// making out-of-rect writes / ghost shadows impossible.
								vkCmdSetScissor( cmd, 0, 1, &newCascadeRects[ c ] );

								if ( classicCommit ) {
									VK_ClassicShadow_DrawProjectedPass( ctx,
											*classicPass, c, VK_SHADOW_CHAINS_DYNAMIC_ONLY );
								} else {
									VK_ShadowMap_DrawPassCasters( ctx, light,
											receiverPass, c, VK_SHADOW_CHAINS_DYNAMIC_ONLY );
								}
							}
							vkCmdEndRendering( cmd );
							if ( !classicCommit && ctx.unsupportedCaster ) {
								tile.seeded = false;
								tile.dirtyRectCount = 0;
								VK_ShadowMap_InvalidatePassResource( light, receiverPass );
							}
						}

						VkImageMemoryBarrier2 sampleBarrier;
						uint32_t sampleBarrierCount = 0;
						if ( VK_ShadowMap_AppendComposeTransition( tile,
								VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
								&sampleBarrier, sampleBarrierCount, 1 ) ) {
							VK_ShadowMap_FlushImageBarriers( cmd, &sampleBarrier, sampleBarrierCount );
						}
						if ( tile.seeded ) {
							tile.dirtyRectCount = newDirtyCount;
							for ( int r = 0 ; r < newDirtyCount ; r++ ) {
								tile.dirtyRects[ r ] = packedDirty[ r ];
							}
						}
					}
				}
			}
			VK_ShadowGpuTiming_EndPhase( cmd,
					VK_SHADOW_TIMING_MAP_RENDER );
			vkShadow.composePasses += projectedComposeCount;
		}

		// The atlas can contain tiles whose last meaningful access came from
		// different stages in this scope: fresh depth writes, resident-cache
		// transfer writes, and cache-publication transfer reads. The whole
		// image has one current layout, but that layout alone cannot describe
		// every tile's producer, so close the scope with their union.
		if ( atlasLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {
			VK_ShadowMap_ImageBarrier( cmd, vkShadow.atlasImage, 1,
					atlasLayout,
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
					VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
						| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
						| VK_PIPELINE_STAGE_2_TRANSFER_BIT,
					VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
						| VK_ACCESS_2_TRANSFER_READ_BIT
						| VK_ACCESS_2_TRANSFER_WRITE_BIT,
					VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
					VK_ACCESS_2_SHADER_SAMPLED_READ_BIT );
			vkShadow.atlasLayout =
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		}
	}

	if ( pointFreshCount > 0 || pointComposeCount > 0 ) {
		vkGpuPhaseScope pointTiming( cmd, VK_GPU_PHASE_SHADOW_POINT, profileMainView );
		VK_ShadowGpuTiming_BeginPhase( cmd, VK_SHADOW_TIMING_MAP_RENDER );
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pointCasterPipeline );
		// r_shadowMapPointLayered: a cube is one rendering scope over a
		// six-layer attachment, the caster vertex stage naming the face of
		// each draw, where it was one scope a face. The faces are still walked
		// one at a time with their own matrices and caster culling, so each
		// holds the depth it held before. A cube without a layered view, or a
		// device without the pipeline, is drawn face by face.
		const VkPipeline pointCasterLayeredPipeline =
			r_shadowMapPointLayered.GetBool()
				? VK_Exec_PointCasterLayeredPipeline() : VK_NULL_HANDLE;
		VkPipeline boundPointPipeline = pointCasterPipeline;
		vkCmdSetDepthTestEnable( cmd, VK_TRUE );
		vkCmdSetDepthWriteEnable( cmd, VK_TRUE );
		vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
		vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
		vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
		vkCmdSetStencilTestEnable( cmd, VK_FALSE );
		if ( vkCtx.depthBoundsSupported ) {
			vkCmdSetDepthBoundsTestEnable( cmd, VK_FALSE );
		}
		// POSITIVE-height viewport keeps the GL cube-face row mapping (NDC
		// y=-1 lands on texel row 0, exactly the GL FBO viewport transform),
		// which makes the GL winding convention CLOCKWISE in Vulkan
		// framebuffer terms — the material cull mapping
		// (VK_ShadowMap_CasterCullMode) is unchanged under CW front
		vkCmdSetFrontFace( cmd, VK_FRONT_FACE_CLOCKWISE );

		int boundFaceSize = 0;

		for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
			vkShadowLightState_t &light = vkShadow.lights[ i ];
			if ( !light.valid || !light.pointLight ) {
				continue;
			}
			const int faceSize = light.tileSize > 0 ? light.tileSize : vkShadow.pointCubeFaceSize;
			if ( faceSize != boundFaceSize ) {
				VkViewport viewport;
				viewport.x = 0.0f;
				viewport.y = 0.0f;
				viewport.width = (float)faceSize;
				viewport.height = (float)faceSize;
				viewport.minDepth = 0.0f;
				viewport.maxDepth = 1.0f;
				vkCmdSetViewport( cmd, 0, 1, &viewport );

				VkRect2D scissor;
				scissor.offset.x = 0;
				scissor.offset.y = 0;
				scissor.extent.width = (uint32_t)faceSize;
				scissor.extent.height = (uint32_t)faceSize;
				vkCmdSetScissor( cmd, 0, 1, &scissor );
				boundFaceSize = faceSize;
			}
			const vkClassicShadowPassPlan_t *classicPointState = NULL;
			if ( classicCommit ) {
				classicPointState = VK_ClassicShadow_FindPassPlan( &light,
					VK_SHADOW_RECEIVER_LOCAL );
				if ( classicPointState == NULL ) {
					classicPointState = VK_ClassicShadow_FindPassPlan( &light,
						VK_SHADOW_RECEIVER_GLOBAL );
				}
				if ( classicPointState == NULL ) {
					R_RenderThread_Error(
						"Vulkan: sealed point shadow state was lost after preflight", true );
				}
			}
			// near/far + the analytic face projection in the shared
			// VK_FixupClipSpaceZ convention: z_clip = zA*z_eye + zB*w_eye,
			// w_clip = -z_eye (RB_PointShadowMapBuildProjectionMatrix).
			// Shared commits derive far distance from the sealed point state.
			const float farClip = classicCommit
				? classicPointState->pass->point.farDistance
				: light.pointFar;
			// Radial depth is written by the fragment shader, so a tiny near
			// plane does not sacrifice stored-depth precision. Keep clipping
			// enabled: depth-clamped world triangles crossing the light plane
			// produced false near occluders in Air Defense 2 on native Vulkan.
			// A conventional 4/16-unit near plane would instead lose nearby
			// casters; this plane only excludes the immediate face apex.
			const float nearClip = 0.01f;
			const float projA = -( farClip + nearClip ) / ( farClip - nearClip );
			const float projB = -( 2.0f * farClip * nearClip ) / ( farClip - nearClip );
			float projRow[ 2 ];
			projRow[ 0 ] = VK_ShadowMap_PointDepthRowZ( projA );
			projRow[ 1 ] = VK_ShadowMap_PointDepthRowW( projB );

			for ( int passIndex = 0 ; passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
				const vkShadowReceiverPass_t receiverPass = (vkShadowReceiverPass_t)passIndex;
				vkShadowPassState_t &pass = light.passes[ passIndex ];
				if ( !pass.valid || pass.resourcePass != receiverPass ) {
					continue;
				}
				// GL SHADOWMAP_RENDER_COMPOSE_DYNAMIC for cubes
				// (RB_RenderPointShadowMap): the resident cube holds this
				// light's STATIC depth, just rendered or already published.
				// Copy it to the pass's scratch cube and draw only the dynamic
				// chains over the copy, so a moving or cutout caster costs one
				// cube copy plus its own draws instead of six static faces.
				// The sealed stream composes the same passes, drawing its
				// sealed static and live chains where these draw the light's.
				const bool composePass = pass.composeDynamic;
				if ( pass.cacheHit && !composePass ) {
					continue;
				}
				const vkClassicShadowPassPlan_t *classicPass =
					classicCommit ? VK_ClassicShadow_FindPassPlan(
						&light, receiverPass ) : NULL;
				// The cube this pass renders or already holds: the resident
				// cube of an update or of a composed hit, a scratch cube for
				// an uncached map.
				vkPointShadowCube_t *cube = NULL;
				if ( ( pass.cacheUpdate || composePass )
						&& pass.cacheEntry >= 0
						&& pass.cacheEntry
							< VK_SHADOW_MAX_CACHE_SLOTS ) {
					cube = &vkShadow.pointCache[
							pass.cacheEntry ].cube;
				} else if ( !composePass && pass.cubeIndex >= 0
						&& pass.cubeIndex
							< VK_SHADOW_MAX_POINT_CUBES ) {
					cube = &vkShadow.pointCubes[
							pass.cubeIndex ];
				}
				vkPointShadowCube_t *composeTarget = composePass
					? VK_ShadowMap_PointComposeTarget( pass ) : NULL;
				if ( cube == NULL || cube->faceSize != faceSize
						|| ( composePass && ( composeTarget == NULL || composeTarget->faceSize != faceSize ) ) ) {
					if ( !classicCommit ) {
						VK_ShadowMap_InvalidatePassResource(
								light, receiverPass );
					}
					continue;
				}

				ctx.unsupportedCaster = false;
				int drawnCasters = 0;
				const idVec3 pointOrigin(
						classicPass != NULL
							? classicPass->pass->point.lightOrigin[ 0 ]
							: light.pointLightOrigin[ 0 ],
						classicPass != NULL
							? classicPass->pass->point.lightOrigin[ 1 ]
							: light.pointLightOrigin[ 1 ],
						classicPass != NULL
							? classicPass->pass->point.lightOrigin[ 2 ]
							: light.pointLightOrigin[ 2 ] );
				// The six faces of one cube: one layered scope, or one scope a
				// face. CLEAR starts an ownership map; LOAD keeps the depth
				// copied into the cube and draws over it.
				auto drawCubeFaces = [&]( const vkPointShadowCube_t &target,
						const VkAttachmentLoadOp loadOp,
						const vkShadowChainSelect_t select ) {
					const bool drawStatic =
							select != VK_SHADOW_CHAINS_DYNAMIC_ONLY;
					const bool drawDynamic =
							select != VK_SHADOW_CHAINS_STATIC_ONLY;
					const bool layered =
							pointCasterLayeredPipeline != VK_NULL_HANDLE
							&& target.layeredView != VK_NULL_HANDLE;
					const VkPipeline wantedPipeline = layered
							? pointCasterLayeredPipeline : pointCasterPipeline;
					if ( wantedPipeline != boundPointPipeline ) {
						// the dynamic state set above carries over: both
						// pipelines declare the same dynamic states
						vkCmdBindPipeline( cmd,
								VK_PIPELINE_BIND_POINT_GRAPHICS, wantedPipeline );
						boundPointPipeline = wantedPipeline;
					}

					VkRenderingAttachmentInfo depth;
					memset( &depth, 0, sizeof( depth ) );
					depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
					depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
					depth.loadOp = loadOp;
					depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
					depth.clearValue.depthStencil.depth = 1.0f;
					depth.clearValue.depthStencil.stencil = 0;

					VkRenderingInfo ri;
					memset( &ri, 0, sizeof( ri ) );
					ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
					ri.renderArea.extent.width = (uint32_t)faceSize;
					ri.renderArea.extent.height = (uint32_t)faceSize;
					ri.pDepthAttachment = &depth;
					ri.pStencilAttachment = VK_ShadowMap_UseStencilAttachment() ? &depth : NULL;
					if ( layered ) {
						// one scope, one clear or load, for the whole cube
						depth.imageView = target.layeredView;
						ri.layerCount = 6;
						vkCmdBeginRendering( cmd, &ri );
						vkShadow.pointCubeScopes++;
					}
					for ( int cubeFace = 0 ; cubeFace < 6 ; cubeFace++ ) {
						float faceViewMatrix[ 16 ];
						VK_ShadowMap_PointFaceViewMatrix(
								pointOrigin, cubeFace,
								faceViewMatrix );

						if ( !layered ) {
							depth.imageView = target.faceViews[ cubeFace ];
							ri.layerCount = 1;
							vkCmdBeginRendering( cmd, &ri );
							vkShadow.pointCubeScopes++;
						}

						if ( classicCommit ) {
							drawnCasters += VK_ClassicShadow_DrawPointPass(
								ctx, *classicPass, faceViewMatrix, projRow, cubeFace,
								select );
						} else {
							const viewLight_t *vLight = light.vLight;
							if ( drawStatic ) {
								drawnCasters += VK_ShadowMap_DrawPointCasterChain( ctx, vLight, faceViewMatrix,
										projRow, farClip, cubeFace, vLight->globalShadowMapCasters );
							}
							if ( drawDynamic ) {
								drawnCasters += VK_ShadowMap_DrawPointCasterChain( ctx, vLight, faceViewMatrix,
										projRow, farClip, cubeFace, vLight->globalShadowMapDynamicCasters );
							}
							if ( receiverPass == VK_SHADOW_RECEIVER_GLOBAL ) {
								if ( drawStatic ) {
									drawnCasters += VK_ShadowMap_DrawPointCasterChain( ctx, vLight, faceViewMatrix,
											projRow, farClip, cubeFace, vLight->localShadowMapCasters );
								}
								if ( drawDynamic ) {
									drawnCasters += VK_ShadowMap_DrawPointCasterChain( ctx, vLight, faceViewMatrix,
											projRow, farClip, cubeFace, vLight->localShadowMapDynamicCasters );
								}
							}
						}

						if ( !layered ) {
							vkCmdEndRendering( cmd );
						}
					}
					if ( layered ) {
						vkCmdEndRendering( cmd );
					}
				};

				// A composed hit renders nothing into its resident cube, and
				// neither does a pass that shares the LOCAL pass's: that pass
				// ran just before this one and left the cube rendered or
				// resident, in the layout a hit finds it in. Every other pass
				// here starts a cube from a clear. An uncached map takes all
				// four chains, a published one that composes only the static
				// two.
				const bool renderCube = !pass.cacheHit && !pass.sharesStatic;
				if ( renderCube ) {
					const VkImageLayout oldCubeLayout = cube->layout;
					VK_ShadowMap_ImageBarrier( cmd, cube->image, 6,
							oldCubeLayout,
							VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
							oldCubeLayout
								== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
									? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
									: VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
							oldCubeLayout
								== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
									? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
							VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
								| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
							VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
								| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT );
					vkShadow.pointFacesRendered += 6;
					drawCubeFaces( *cube, VK_ATTACHMENT_LOAD_OP_CLEAR,
							composePass ? VK_SHADOW_CHAINS_STATIC_ONLY
								: VK_SHADOW_CHAINS_ALL );

					// Zero emitted draws can be a represented fully transparent
					// perforated chain; its cleared six faces are valid.
					if ( !classicCommit && ctx.unsupportedCaster ) {
						VK_ShadowMap_InvalidatePassResource( light, receiverPass );
					}
				}

				if ( composePass && pass.valid ) {
					// Batch both pre-copy cube transitions into one barrier
					const VkImageLayout oldTargetLayout = composeTarget->layout;
					const VkImageMemoryBarrier2 preCopyBarriers[ 2 ] = {
						VK_ShadowMap_MakeImageBarrier( cube->image, 6,
							renderCube
								? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
								: VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
							VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
							renderCube
								? ( VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
									| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT )
								: VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
							renderCube
								? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
								: VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
							VK_PIPELINE_STAGE_2_TRANSFER_BIT,
							VK_ACCESS_2_TRANSFER_READ_BIT ),
						VK_ShadowMap_MakeImageBarrier( composeTarget->image, 6,
							oldTargetLayout,
							VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
							oldTargetLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
								? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
								: VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
							oldTargetLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
								? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
							VK_PIPELINE_STAGE_2_TRANSFER_BIT,
							VK_ACCESS_2_TRANSFER_WRITE_BIT )
					};
					VK_ShadowMap_FlushImageBarriers( cmd, preCopyBarriers, 2 );

					VK_ShadowMap_CopyDepthCube( cmd, cube->image,
							composeTarget->image, faceSize );

					// Batch both post-copy cube transitions into one barrier
					const VkImageMemoryBarrier2 postCopyBarriers[ 2 ] = {
						VK_ShadowMap_MakeImageBarrier( cube->image, 6,
							VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
							VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
							VK_PIPELINE_STAGE_2_TRANSFER_BIT,
							VK_ACCESS_2_TRANSFER_READ_BIT,
							VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
							VK_ACCESS_2_SHADER_SAMPLED_READ_BIT ),
						VK_ShadowMap_MakeImageBarrier( composeTarget->image, 6,
							VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
							VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
							VK_PIPELINE_STAGE_2_TRANSFER_BIT,
							VK_ACCESS_2_TRANSFER_WRITE_BIT,
							VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
								| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
							VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
								| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT )
					};
					VK_ShadowMap_FlushImageBarriers( cmd, postCopyBarriers, 2 );
					cube->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

					drawCubeFaces( *composeTarget, VK_ATTACHMENT_LOAD_OP_LOAD,
							VK_SHADOW_CHAINS_DYNAMIC_ONLY );
					vkShadow.composePasses++;

					// The static half is published or resident and correct;
					// only the composed dynamics can fail here, and a partial
					// compose would shadow some receivers while leaking others.
					// The sealed plan proved every caster in preflight.
					if ( !classicCommit && ctx.unsupportedCaster ) {
						VK_ShadowMap_InvalidatePassResource( light, receiverPass );
					}
					// the cube the receivers sample
					cube = composeTarget;
				}

				// Unconditional: the image must end in the layout its
				// ownership-specific descriptor sets declare.
				VK_ShadowMap_ImageBarrier( cmd, cube->image, 6,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
						VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT
							| VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
						VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
						VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
						VK_ACCESS_2_SHADER_SAMPLED_READ_BIT );
				cube->layout =
						VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

				// One-shot bring-up evidence the split point pass emitted
				// real work.
				static bool loggedFirstPointShadow = false;
				if ( !loggedFirstPointShadow && pass.valid ) {
					loggedFirstPointShadow = true;
					common->Printf( "Vulkan: first point shadow pass: %d prepared maps, %s, %d cube faces, far %.1f, %d casters\n",
							pointFreshCount,
							receiverPass == VK_SHADOW_RECEIVER_LOCAL ? "LOCAL" : "GLOBAL",
							faceSize, farClip, drawnCasters );
				}
			}
		}
		VK_ShadowGpuTiming_EndPhase( cmd, VK_SHADOW_TIMING_MAP_RENDER );
	}

	// Translucent casters' moments, after every depth map. The shared
	// transaction never commits a view with translucent casters.
	if ( !classicCommit ) {
		VK_ShadowMap_RenderMoments( cmd, ctx.slot, whiteSet );
	}

	// order the suspended main scope's color/depth attachment writes against
	// the resumed scope's loads (dynamic rendering scopes do not sync
	// themselves)
	{
		VkMemoryBarrier2 attachmentOrder;
		memset( &attachmentOrder, 0, sizeof( attachmentOrder ) );
		attachmentOrder.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		attachmentOrder.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
				| VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
		attachmentOrder.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		attachmentOrder.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
				| VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
		attachmentOrder.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
				| VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

		VkDependencyInfo dep;
		memset( &dep, 0, sizeof( dep ) );
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &attachmentOrder;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	const bool resumedMainRendering = VK_Exec_BeginMainRendering( false );
	if ( !resumedMainRendering ) {
		// This command buffer will not be submitted, so its timestamps will
		// never resolve; a synchronized read would wait on them forever.
		VK_ShadowGpuTiming_AbandonView();
		VK_ShadowMap_AbandonPreparedLights();
		common->Warning( "Vulkan: failed to resume the main rendering scope after shadow maps" );
	} else {
		// Publish resident metadata only after all copy/render commands are
		// recorded and the main interaction scope is live again.
		VK_ShadowMap_FinalizeCachePasses( viewDef );
	}
	(void)viewDef;
	return resumedMainRendering;
}

void VK_ShadowMap_CommitClassicInteractionView(
		const classicInteractionDomainView_t *view ) {
	if ( view == NULL || !vkClassicShadowTransaction.active
			|| !vkClassicShadowTransaction.ready
			|| vkClassicShadowTransaction.view != view ) {
		return;
	}
	if ( view->shadowMapPassCount == 0 ) {
		vkClassicShadowTransaction.active = false;
		vkClassicShadowTransaction.ready = false;
		vkClassicShadowTransaction.view = NULL;
		return;
	}

	// Every command/resource/descriptor decision was retained by Preflight.
	// RenderAtlas recognizes this transaction and replaces every legacy caster
	// walk with the sealed caster/alpha plans above.
	const bool committed = VK_ShadowMap_RenderAtlas( view->viewDef );
	if ( !committed ) {
		R_RenderThread_Error(
			"Vulkan: preflighted classic shadow transaction could not commit", true );
	}
	vkClassicShadowTransaction.active = false;
	vkClassicShadowTransaction.ready = false;
	vkClassicShadowTransaction.view = NULL;
}

/*
===============================================================================

	r_shadowMapDebugOverlay (OpenGL RB_ShadowMapDebugOverlayDraw parity)

	A top-left mini-map of one shadow map plus a stats readout, drawn at the
	end of the interaction pass into the live scene exactly where the OpenGL
	overlay draws it.

	Unlike the OpenGL driver, nothing is captured while the shadow pass runs:
	the per-view light table survives until the next PrepareViewLights, so the
	overlay selects from it afterwards and reads the same state the receivers
	sampled. The prepared view and frame identity make that safe — a view that
	prepared no lights (or handed the pass back) must not display the previous
	view's table.

	Geometry is generated in the vertex shader from gl_VertexIndex, so the
	overlay allocates nothing: every rectangle is one push-constant block and
	one six-vertex draw.

===============================================================================
*/

typedef struct vkShadowOverlayPush_s {
	float			rect[ 4 ];
	float			uvRect[ 4 ];
	float			color[ 4 ];
	float			params[ 4 ];
	float			screen[ 4 ];
} vkShadowOverlayPush_t;

// params.x sentinel: fill the rectangle with color instead of a font cell
static const float VK_SHADOW_OVERLAY_SOLID = -1.0f;

typedef struct vkShadowOverlaySelection_s {
	bool			valid;
	bool			pointLight;
	bool			globalPass;		// the shown resource belongs to GLOBAL receivers
	int				lightDefIndex;
	int				tileCount;		// cascades inside the block, or 6 cube faces
	int				atlasDiv;
	int				tileSize;
	int				staticCasters;
	int				dynamicCasters;
	int				alphaCasters;
	const char *	outcome;		// how this pass got its contents
	VkDescriptorSet	panelSet;
	float			uvRect[ 4 ];	// image-oriented block rect (identity for cubes)
} vkShadowOverlaySelection_t;

typedef struct vkShadowOverlayDraw_s {
	VkCommandBuffer		cmd;
	VkPipelineLayout	layout;
	VkPipeline			panelPipeline;
	VkPipeline			textPipeline;
	VkPipeline			boundPipeline;
	float				screen[ 2 ];
} vkShadowOverlayDraw_t;

// Compact font slot for shadow_debug_overlay_text.frag: space, 0-9, A-Z, and
// the punctuation the readout uses. Everything else renders blank rather than
// a wrong glyph.
static int VK_ShadowMap_OverlayGlyphSlot( const char c ) {
	if ( c >= '0' && c <= '9' ) {
		return 1 + ( c - '0' );
	}
	if ( c >= 'A' && c <= 'Z' ) {
		return 11 + ( c - 'A' );
	}
	if ( c >= 'a' && c <= 'z' ) {
		return 11 + ( c - 'a' );
	}
	switch ( c ) {
	case '/':	return 37;
	case '-':	return 38;
	case '.':	return 39;
	case ':':	return 40;
	case '?':	return 41;
	case '%':	return 42;
	case '+':	return 43;
	default:	return 0;
	}
}

static void VK_ShadowMap_OverlayQuad( vkShadowOverlayDraw_t &draw,
		VkPipeline pipeline, const float x, const float y,
		const float w, const float h, const idVec4 &color,
		const float glyphSlot, const float divisions,
		const float activeTiles, const float uvRect[ 4 ] ) {
	if ( pipeline == VK_NULL_HANDLE ) {
		return;
	}
	if ( pipeline != draw.boundPipeline ) {
		vkCmdBindPipeline( draw.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline );
		draw.boundPipeline = pipeline;
	}

	vkShadowOverlayPush_t push;
	memset( &push, 0, sizeof( push ) );
	push.rect[ 0 ] = x;
	push.rect[ 1 ] = y;
	push.rect[ 2 ] = w;
	push.rect[ 3 ] = h;
	if ( uvRect != NULL ) {
		for ( int i = 0 ; i < 4 ; i++ ) {
			push.uvRect[ i ] = uvRect[ i ];
		}
	} else {
		push.uvRect[ 2 ] = 1.0f;
		push.uvRect[ 3 ] = 1.0f;
	}
	for ( int i = 0 ; i < 4 ; i++ ) {
		push.color[ i ] = color[ i ];
	}
	push.params[ 0 ] = glyphSlot;
	push.params[ 1 ] = divisions;
	push.params[ 2 ] = activeTiles;
	push.screen[ 0 ] = draw.screen[ 0 ];
	push.screen[ 1 ] = draw.screen[ 1 ];

	vkCmdPushConstants( draw.cmd, draw.layout,
			VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof( push ), &push );
	// deliberately unaccounted: the GL overlay's immediate-mode quads never
	// reach backEnd.pc either, and a diagnostic must not move the counters
	// the diagnostic is there to read
	vkCmdDraw( draw.cmd, 6, 1, 0, 0 );
}

static void VK_ShadowMap_OverlaySolid( vkShadowOverlayDraw_t &draw,
		const float x, const float y, const float w, const float h,
		const idVec4 &color ) {
	VK_ShadowMap_OverlayQuad( draw, draw.textPipeline, x, y, w, h, color,
			VK_SHADOW_OVERLAY_SOLID, 1.0f, 0.0f, NULL );
}

// Two passes for a dark drop shadow under the readout, as the OpenGL overlay
// does; the scene behind it is arbitrary, so unshadowed text is unreadable.
static void VK_ShadowMap_OverlayString( vkShadowOverlayDraw_t &draw,
		const float x, const float y, const float scale,
		const idVec4 &color, const char *text ) {
	if ( text == NULL || text[ 0 ] == '\0' ) {
		return;
	}

	const float glyphW = 6.0f * scale;
	const float glyphH = 9.0f * scale;
	const float advance = glyphW + scale;
	const idVec4 shadowColor( 0.0f, 0.0f, 0.0f, color[ 3 ] * 0.85f );

	for ( int pass = 0 ; pass < 2 ; pass++ ) {
		const idVec4 &passColor = ( pass == 0 ) ? shadowColor : color;
		const float offset = ( pass == 0 ) ? 1.0f : 0.0f;
		float drawX = x + offset;
		for ( const char *c = text ; *c != '\0' ; c++ ) {
			const int slot = VK_ShadowMap_OverlayGlyphSlot( *c );
			if ( slot != 0 ) {
				VK_ShadowMap_OverlayQuad( draw, draw.textPipeline, drawX,
						y + offset, glyphW, glyphH, passColor,
						(float)slot, 1.0f, 0.0f, NULL );
			}
			drawX += advance;
		}
	}
}

// How this receiver ownership got the contents the panel is showing.
static const char *VK_ShadowMap_OverlayOutcome( const vkShadowPassState_t &pass ) {
	if ( pass.cacheHit ) {
		return pass.composeDynamic ? "REUSE+DYN" : "REUSE";
	}
	if ( pass.cacheUpdate ) {
		return pass.composeDynamic ? "PUB+DYN" : "PUB";
	}
	return "SCRATCH";
}

// The point cube backing one prepared pass, or NULL. Mirrors the resolution
// the point render walk uses, so the overlay cannot sample a different image
// than the receivers did.
static const vkPointShadowCube_t *VK_ShadowMap_OverlayPassCube(
		const vkShadowPassState_t &pass ) {
	// A composed pass names two cubes. The receivers sampled the scratch one,
	// the resident static depth plus this view's live casters.
	const vkPointShadowCube_t *composed =
			VK_ShadowMap_PointComposeTarget( pass );
	if ( composed != NULL ) {
		return composed;
	}
	if ( pass.cacheEntry >= 0 && pass.cacheEntry < VK_SHADOW_MAX_CACHE_SLOTS ) {
		return &vkShadow.pointCache[ pass.cacheEntry ].cube;
	}
	if ( pass.cubeIndex >= 0 && pass.cubeIndex < VK_SHADOW_MAX_POINT_CUBES ) {
		return &vkShadow.pointCubes[ pass.cubeIndex ];
	}
	return NULL;
}

/*
====================
VK_ShadowMap_OverlaySelect

r_singleLight picks its light exactly; otherwise the first prepared light in
table order wins, which is stable across frames as long as the view is. Only
a pass that OWNS its resource is shown: an aliased pass points at the other
ownership's tile, which is already on screen under its own name.

Every candidate must also be samplable RIGHT NOW. Both descriptor set families
declare VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, so a light whose image
did not end the shadow pass in that layout is skipped rather than sampled
through a descriptor that disagrees with the image.
====================
*/
static bool VK_ShadowMap_OverlaySelect( const viewDef_t *viewDef,
		vkShadowOverlaySelection_t &selection ) {
	memset( &selection, 0, sizeof( selection ) );
	selection.lightDefIndex = -1;
	selection.outcome = "";
	selection.uvRect[ 2 ] = 1.0f;
	selection.uvRect[ 3 ] = 1.0f;

	if ( !VK_ShadowMap_ViewPrepared( viewDef ) ) {
		return false;
	}

	const int singleLight = r_singleLight.GetInteger();
	const bool atlasReadable = vkShadow.atlasImage != VK_NULL_HANDLE
			&& vkShadow.atlasLayout
				== VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
	const VkDescriptorSet atlasSet = atlasReadable
			? VK_Exec_ShadowDescriptorSet() : VK_NULL_HANDLE;

	for ( int i = 0 ; i < vkShadow.numLights ; i++ ) {
		const vkShadowLightState_t &light = vkShadow.lights[ i ];
		if ( !light.valid || light.vLight == NULL ) {
			continue;
		}
		const int lightDefIndex = light.vLight->lightDef != NULL
				? light.vLight->lightDef->index : -1;
		if ( singleLight >= 0 && lightDefIndex != singleLight ) {
			continue;
		}

		for ( int passIndex = 0 ;
				passIndex < VK_SHADOW_RECEIVER_PASS_COUNT ; passIndex++ ) {
			const vkShadowPassState_t &pass = light.passes[ passIndex ];
			if ( !pass.valid
					|| pass.resourcePass != (vkShadowReceiverPass_t)passIndex ) {
				continue;
			}

			VkDescriptorSet panelSet = VK_NULL_HANDLE;
			if ( light.pointLight ) {
				const vkPointShadowCube_t *cube =
						VK_ShadowMap_OverlayPassCube( pass );
				if ( cube == NULL || cube->image == VK_NULL_HANDLE
						|| cube->layout
							!= VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ) {
					continue;
				}
				panelSet = pass.pointSet;
			} else {
				panelSet = atlasSet;
			}
			if ( panelSet == VK_NULL_HANDLE ) {
				continue;
			}

			selection.valid = true;
			selection.pointLight = light.pointLight;
			selection.globalPass = ( passIndex == VK_SHADOW_RECEIVER_GLOBAL );
			selection.lightDefIndex = lightDefIndex;
			selection.tileSize = light.tileSize;
			selection.outcome = VK_ShadowMap_OverlayOutcome( pass );
			selection.panelSet = panelSet;
			selection.staticCasters = light.vLight->shadowMapStaticCasterCount;
			selection.dynamicCasters = light.vLight->shadowMapDynamicCasterCount;
			selection.alphaCasters = light.vLight->shadowMapAlphaCasterCount;
			if ( light.pointLight ) {
				selection.tileCount = 6;
				selection.atlasDiv = 3;
			} else {
				selection.atlasDiv = Max( 1, light.projectedState.atlasDiv );
				selection.tileCount = idMath::ClampInt( 1,
						selection.atlasDiv * selection.atlasDiv,
						Max( 1, light.projectedState.cascadeCount ) );
				// The panel shows the light's whole atlasDiv^2 block, so the
				// shader's cascade grid lines up with the panel's own edges no
				// matter where in the atlas the block was allocated.
				const int blockSize = light.tileSize * selection.atlasDiv;
				const float invAtlas = light.invAtlasSize[ 0 ];
				selection.uvRect[ 0 ] = (float)pass.tileX * invAtlas;
				selection.uvRect[ 1 ] = (float)pass.tileY * invAtlas;
				selection.uvRect[ 2 ] =
						(float)( pass.tileX + blockSize ) * invAtlas;
				selection.uvRect[ 3 ] =
						(float)( pass.tileY + blockSize ) * invAtlas;
			}
			return true;
		}
	}
	return false;
}

/*
====================
VK_ShadowMap_DebugOverlayDraw

Called at the end of the interaction pass, inside the open main rendering
scope, by whichever walker owned the view. Issues its own full-framebuffer
positive-height viewport (the interaction pass leaves a negative-height one
that would flip the panel) and restores the view scissor behind itself,
because Vulkan cannot query the rect the shared walker last latched.
====================
*/
void VK_ShadowMap_DebugOverlayDraw( const viewDef_t *viewDef ) {
	// This hook runs after either interaction walker. Reporting at preparation
	// time always printed zero rendered faces/tiles and hid late map failures.
	const bool viewPrepared = VK_ShadowMap_ViewPrepared( viewDef );
	if ( viewPrepared ) {
		VK_ShadowMap_ReportViewCache( viewDef );
	}
	if ( !r_shadowMapDebugOverlay.GetBool() || viewDef == NULL ) {
		return;
	}

	// The shadow pass interrupts the main rendering scope and can fail to
	// resume it. Appending draws to a closed scope is invalid, so the overlay
	// asks rather than assuming the interaction pass left one open.
	if ( !VK_Exec_MainRenderingScopeOpen() ) {
		return;
	}

	vkShadowOverlayDraw_t draw;
	memset( &draw, 0, sizeof( draw ) );
	draw.cmd = VK_Exec_ActiveCmd();
	draw.layout = VK_Exec_ShadowOverlayPipelineLayout();
	draw.textPipeline = VK_Exec_ShadowOverlayTextPipeline();
	if ( draw.cmd == VK_NULL_HANDLE || draw.layout == VK_NULL_HANDLE
			|| draw.textPipeline == VK_NULL_HANDLE ) {
		return;
	}

	const int fbWidth = VK_Exec_ActiveFramebufferWidth();
	const int fbHeight = VK_Exec_ActiveFramebufferHeight();
	if ( fbWidth <= 0 || fbHeight <= 0 ) {
		return;
	}
	draw.screen[ 0 ] = (float)fbWidth;
	draw.screen[ 1 ] = (float)fbHeight;

	vkShadowOverlaySelection_t selection;
	if ( VK_ShadowMap_OverlaySelect( viewDef, selection ) ) {
		draw.panelPipeline =
				VK_Exec_ShadowOverlayPanelPipeline( selection.pointLight );
	}
	const bool drawPanel = selection.valid
			&& draw.panelPipeline != VK_NULL_HANDLE;

	// The view counters describe the view that prepared the table; a view that
	// prepared nothing reports nothing rather than the previous view's work.

	VkViewport viewport;
	viewport.x = 0.0f;
	viewport.y = 0.0f;
	viewport.width = (float)fbWidth;
	viewport.height = (float)fbHeight;
	viewport.minDepth = 0.0f;
	viewport.maxDepth = 1.0f;
	vkCmdSetViewport( draw.cmd, 0, 1, &viewport );

	VkRect2D scissor;
	scissor.offset.x = 0;
	scissor.offset.y = 0;
	scissor.extent.width = (uint32_t)fbWidth;
	scissor.extent.height = (uint32_t)fbHeight;
	vkCmdSetScissor( draw.cmd, 0, 1, &scissor );

	vkCmdSetDepthTestEnable( draw.cmd, VK_FALSE );
	vkCmdSetDepthWriteEnable( draw.cmd, VK_FALSE );
	vkCmdSetDepthCompareOp( draw.cmd, VK_COMPARE_OP_ALWAYS );
	vkCmdSetDepthBiasEnable( draw.cmd, VK_FALSE );
	vkCmdSetStencilTestEnable( draw.cmd, VK_FALSE );
	vkCmdSetCullMode( draw.cmd, VK_CULL_MODE_NONE );
	vkCmdSetFrontFace( draw.cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );
	if ( vkCtx.depthBoundsSupported ) {
		vkCmdSetDepthBoundsTestEnable( draw.cmd, VK_FALSE );
	}

	if ( drawPanel ) {
		// Both panel variants read set 0 binding 2 only, but binding 1 is the
		// receivers' shadow block, so the layout still wants its one dynamic
		// offset.
		const uint32_t dynamicOffset = 0;
		vkCmdBindDescriptorSets( draw.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				draw.layout, 0, 1, &selection.panelSet, 1, &dynamicOffset );
	}

	const float margin = 8.0f;
	const float panelW = 192.0f;
	const float panelH = selection.pointLight ? 128.0f : 192.0f;
	const float statsH = 52.0f;
	const float outerW = panelW + 12.0f;
	const float outerH = panelH + statsH + 18.0f;
	const float panelX = margin + 6.0f;
	const float panelY = margin + 6.0f;
	const float statsY = panelY + panelH + 8.0f;
	const idVec4 outerColor( 0.02f, 0.03f, 0.04f, 0.78f );
	const idVec4 panelFrameColor = selection.pointLight
			? idVec4( 0.92f, 0.70f, 0.18f, 0.95f )
			: idVec4( 0.15f, 0.78f, 0.95f, 0.95f );
	const idVec4 failColor( 0.85f, 0.24f, 0.20f, 0.95f );
	const idVec4 textColor( 0.96f, 0.96f, 0.92f, 0.98f );
	const idVec4 labelColor( 0.95f, 0.95f, 0.95f, 0.95f );
	const idVec4 &frameColor = drawPanel ? panelFrameColor : failColor;

	VK_ShadowMap_OverlaySolid( draw, margin, margin, outerW, outerH, outerColor );
	VK_ShadowMap_OverlaySolid( draw, panelX - 2.0f, panelY - 2.0f,
			panelW + 4.0f, panelH + 4.0f, frameColor );

	if ( drawPanel ) {
		VK_ShadowMap_OverlayQuad( draw, draw.panelPipeline, panelX, panelY,
				panelW, panelH, frameColor, VK_SHADOW_OVERLAY_SOLID,
				(float)selection.atlasDiv, (float)selection.tileCount,
				selection.uvRect );

		const int columns = Max( 1, selection.pointLight ? 3 : selection.atlasDiv );
		const int rows = Max( 1, selection.pointLight ? 2 : selection.atlasDiv );
		const float tileW = panelW / (float)columns;
		const float tileH = panelH / (float)rows;
		for ( int tileIndex = 0 ; tileIndex < selection.tileCount ; tileIndex++ ) {
			const int col = tileIndex % columns;
			const int row = tileIndex / columns;
			char label[ 8 ];
			idStr::snPrintf( label, sizeof( label ), "%d", tileIndex );
			VK_ShadowMap_OverlayString( draw,
					panelX + col * tileW + 4.0f, panelY + row * tileH + 4.0f,
					0.9f, labelColor, label );
		}
	} else {
		VK_ShadowMap_OverlaySolid( draw, panelX, panelY, panelW, panelH,
				idVec4( 0.02f, 0.02f, 0.03f, 0.92f ) );
	}

	char line1[ 64 ];
	char line2[ 64 ];
	char line3[ 64 ];
	char line4[ 64 ];
	if ( drawPanel ) {
		idStr::snPrintf( line1, sizeof( line1 ), "%s %c L%d %c%d MAP",
				selection.pointLight ? "POINT" : "PROJ",
				selection.globalPass ? 'G' : 'L',
				selection.lightDefIndex,
				selection.pointLight ? 'F' : 'C',
				selection.tileCount );
		idStr::snPrintf( line2, sizeof( line2 ), "%s T%d CAST %d/%d A%d",
				selection.outcome, selection.tileSize,
				selection.staticCasters, selection.dynamicCasters,
				selection.alphaCasters );
	} else {
		idStr::Copynz( line1, "NO MAP", sizeof( line1 ) );
		idStr::Copynz( line2, "NO CAST", sizeof( line2 ) );
	}
	idStr::snPrintf( line3, sizeof( line3 ), "HIT %d/%d NEW %d/%d CMP %d",
			viewPrepared ? vkShadow.projectedCacheHits : 0,
			viewPrepared ? vkShadow.pointCacheHits : 0,
			viewPrepared ? vkShadow.projectedFreshUpdates : 0,
			viewPrepared ? vkShadow.pointFreshUpdates : 0,
			viewPrepared ? vkShadow.composePasses : 0 );
	idStr::snPrintf( line4, sizeof( line4 ), "TILE %d/%d FACE %d FB %d/%d/%d",
			viewPrepared ? vkShadow.atlasTilesRendered : 0,
			viewPrepared ? vkShadow.atlasTilesAllocated : 0,
			viewPrepared ? vkShadow.pointFacesRendered : 0,
			viewPrepared ? vkShadow.budgetFallbacks : 0,
			viewPrepared ? vkShadow.admissionDenied : 0,
			viewPrepared ? vkShadow.subviewFallbacks : 0 );

	VK_ShadowMap_OverlayString( draw, panelX, statsY, 0.9f, textColor, line1 );
	VK_ShadowMap_OverlayString( draw, panelX, statsY + 10.0f, 0.8f, textColor, line2 );
	VK_ShadowMap_OverlayString( draw, panelX, statsY + 20.0f, 0.8f, textColor, line3 );
	VK_ShadowMap_OverlayString( draw, panelX, statsY + 30.0f, 0.8f, textColor, line4 );

	VK_Exec_SetViewScissor( draw.cmd, viewDef, fbHeight );
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
