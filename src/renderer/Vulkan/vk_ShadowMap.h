// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VK_SHADOWMAP_H__
#define __VK_SHADOWMAP_H__

#include "../ShadowMapProjected.h"

typedef struct classicInteractionDomainView_s classicInteractionDomainView_t;

/*
===============================================================================

	Vulkan shadow maps (Phase F2a projected + F2b point,
	docs/dev/archive/2026-10-18/plans/2026-07-19-vulkan-phase-f.md).

	One module-owned per-view depth atlas serves projected/parallel lights,
	with a lazily populated scratch cube pool large enough for both receiver
	ownerships of every admitted point light. Exact-signature opaque
	static-only passes may reuse resident depth: projected entries copy
	between transfer-only cache images and the current atlas tile, while point
	entries retain identity-owned cubes. Both compose live moving and cutout
	casters over static depth: projected maps over the restored tile, point
	maps over a scratch copy of the resident cube (r_shadowMapPointCompose).
	Each prepared light carries
	the retail LOCAL/GLOBAL receiver ownership split: LOCAL maps contain global
	casters, while GLOBAL maps contain global + local casters. Include after
	tr_local.h (idPlane/viewLight_t) and volk.h (VkDescriptorSet).

===============================================================================
*/

// Pipeline and rendering metadata must select the same optional stencil attachment.
bool VK_ShadowMap_UseStencilAttachment();

typedef enum vkShadowReceiverPass_e {
	VK_SHADOW_RECEIVER_LOCAL = 0,
	VK_SHADOW_RECEIVER_GLOBAL,
	VK_SHADOW_RECEIVER_PASS_COUNT
} vkShadowReceiverPass_t;

// One admitted light can need two distinct LOCAL/GLOBAL resources. Keep the
// point pool large enough for every ownership in the bounded light table;
// cube images and descriptor sets are still created lazily as a view needs
// them, so ordinary maps do not pay the maximum image allocation. A stock
// Air Defense 2 door/portal view exceeds 64 shadowing lights; table overflow
// can lose a map-only caster before sticky stencil recovery on the next view.
// Keep descriptor capacity (vk_GuiExecutor) and admission capacity tied to this
// same bound so increasing one does not simply move the failure elsewhere.
static const int VK_SHADOW_MAX_LIGHTS = 256;
static const int VK_SHADOW_MAX_POINT_CUBES =
	VK_SHADOW_MAX_LIGHTS * VK_SHADOW_RECEIVER_PASS_COUNT;
// Resident cache records of either class. Point cubes set the bound (a dense
// stock view lights forty point lights, and one without a slot re-renders six
// faces every view); the projected cvar still stops at sixteen.
static const int VK_SHADOW_MAX_CACHE_SLOTS = SHADOWMAP_POINT_CACHE_MAX_SLOTS;
// Persistent scratch tiles for projected cached-static + dynamic-caster compose
// (r_vkShadowComposeDirtyRect): avoids full-tile static depth copies every view.
static const int VK_SHADOW_MAX_COMPOSE_TILES = 8;

// Per-receiver-pass resource state. resourcePass identifies the pass that
// owns/rendered the contents; when no local casters exist the LOCAL and
// GLOBAL states can safely alias one tile/cube.
typedef struct vkShadowPassState_s {
	bool				valid;
	vkShadowReceiverPass_t resourcePass;
	bool				unionLocalDepth; // fresh PCSS GLOBAL stores only local casters
	bool				copiedLocalDepth; // fresh GLOBAL started from a copy of the LOCAL block
	bool				cacheHit;		// exact resident entry supplies this pass
	bool				cacheUpdate;	// fresh render will publish this entry
	bool				composeDynamic;	// the cached entry holds STATIC depth, and this
									// view's dynamic casters are drawn over it after
									// publication/restore (the GL
									// SHADOWMAP_RENDER_COMPOSE_DYNAMIC contract): over
									// the atlas tile for a projected light, over a
									// scratch copy of the resident cube for a point one
	bool				sharesStatic;	// GLOBAL pass of a light whose local casters are all
									// live: its static depth is the LOCAL pass's resident
									// entry (cacheEntry names it), restored or published
									// by that pass in the same view. This pass owns no
									// entry and renders no static depth: it composes its
									// live casters over a copy, in a scratch cube for a
									// point light and in its atlas block for a projected one
	int					cacheEntry;	// class-specific resident slot, -1 when uncached
	int					cacheSignature;
	int					tileX;			// atlas block origin, image (top-left) coordinates
	int					tileY;
	int					cubeIndex;		// point cube pool slot (pointLight only): an
									// uncached map, or the composed copy receivers
									// sample while cacheEntry stays its static source
	VkDescriptorSet		pointSet;		// cube set-7 descriptor set for the active frame slot (pointLight only)
	VkDescriptorSet		residentSet;	// projected exact hit read where it lives: the cache
									// entry's own set-7 descriptor set for the active frame
									// slot. atlasRects then address that image, the pass
									// holds no atlas block and tileX/tileY stay 0
	int					composeTileSlot; // 0 = atlas/static, 1..VK_SHADOW_MAX_COMPOSE_TILES = persistent compose tile index + 1
	float				invMapSize;		// projected: 1 / edge of the image atlasRects address,
									// the atlas or the resident block
	float				atlasRects[ SHADOWMAP_PROJECTED_MAX_CASCADES ][ 4 ];
										// composed per-cascade UV rects; v spans inverted
	// r_shadowMapTranslucentMoments: this ownership's translucent casters
	// accumulated into a moment-atlas block (GL RB_RenderTranslucentShadowMap)
	bool				momentValid;
	int					momentX;		// block origin in the moment atlas (image coordinates)
	int					momentY;
	int					momentTile;		// projected: cascade tile edge; point: cube face tile edge
	float				momentAtlas[ 4 ];	// receiver mapping. Projected: depth-atlas UV to
										// moment UV scale, bias u, bias v. Point: face block
										// origin u, v and face tile UV size. w: 1 / moment atlas size
} vkShadowPassState_t;

// Per-view, per-light shared state plus the two ownership-specific maps the
// interaction pass consumes.
typedef struct vkShadowLightState_s {
	const viewLight_t *	vLight;
	bool				valid;			// at least one receiver pass is valid
	bool				pointLight;		// F2b: depth-cube path instead of an atlas tile
	int					tileSize;		// atlas tile edge, or the cube face size for point lights
	float				pointFar;		// padded radial far envelope (pointLight only)
	float				pointLightOrigin[ 3 ];	// receiver state matching the rendered/cache map
	shadowMapProjectedLightState_t projectedState;
										// full shared CSM state (projected lights only)
	float				invAtlasSize[ 2 ];
	float				constantBias;	// point-light effective normalized receiver bias
	float				normalBias;	// point-light effective normalized slope bias
	float				texelDepthBias;	// point-light receiver value
	float				normalOffsetWorld;	// point: per-distance texel factor
	vkShadowPassState_t	passes[ VK_SHADOW_RECEIVER_PASS_COUNT ];
} vkShadowLightState_t;

// CPU phase: classify + gate the view's lights, build projected states /
// claim point cubes, and allocate atlas tiles. stencilFallbackAvailable is
// the active target's real attachment + pipeline capability, so scheduling
// cannot select an unusable fallback. Returns the number of shadow-map-ready
// lights.
int		VK_ShadowMap_PrepareViewLights( const viewDef_t *viewDef,
			bool stencilFallbackAvailable );

// GPU phase: frame-scope interruption that renders every prepared light's
// casters into the atlas / its depth cube, then resumes main rendering with
// LOAD
bool	VK_ShadowMap_RenderAtlas( const viewDef_t *viewDef );

// Shared fixed-classic ownership is a whole-view transaction. Preflight may
// allocate private images/descriptors and reserve cache entries, but it emits
// no attachment writes. Commit consumes only the sealed domain records and is
// structurally infallible; Abort releases every private reservation so the
// unchanged classic interaction walker can own the view instead.
bool	VK_ShadowMap_PreflightClassicInteractionView(
			const classicInteractionDomainView_t *view );
void	VK_ShadowMap_CommitClassicInteractionView(
			const classicInteractionDomainView_t *view );
void	VK_ShadowMap_AbortClassicInteractionView(
			const classicInteractionDomainView_t *view );

// prepared state for a light, or NULL when retained stencil handles it
const vkShadowLightState_t *VK_ShadowMap_LightState( const viewLight_t *vLight );

// ownership-specific prepared resource for a light, or NULL when that
// receiver chain must use its retained stencil fallback
const vkShadowPassState_t *VK_ShadowMap_PassState(
	const vkShadowLightState_t *lightState, vkShadowReceiverPass_t receiverPass );

// Phase F3: per-light-class resource truth behind the tr_local.h hook
// RB_ShadowMapResourcesKnownGood, so the front end may stop generating and
// linking stencil volumes for shadow-mapped lights. Per-view atlas/cube/
// material admission still happens after that decision; a miss draws the
// light unshadowed for one frame and marks it sticky, which is the OpenGL
// contract.
bool	VK_ShadowMap_ResourcesKnownGood( bool pointLight );
// False while recent views have filled the memory-bounded scratch cube pool to
// within a quarter of its limit: a point pass may then find no cube, so the
// front end keeps point lights' stencil volumes for it to fall back on.
bool	VK_ShadowMap_PointPoolHasRoom( void );

// Phase F3 sticky fallback contract (GL RB_ShadowMapMarkStencilFallbackSticky
// parity): a hard shadow-map failure records that later front-end frames must
// retain this light's stencil volume too
void	VK_ShadowMap_MarkStencilFallbackSticky( const viewLight_t *vLight );

// mark every still-valid prepared light sticky and drop it from the table:
// the caller could not run or consume the shadow pass this view
void	VK_ShadowMap_AbandonPreparedLights( void );

// r_shadowMapDebugOverlay: draw the selected shadow map as a top-left
// mini-map with a stats readout (GL RB_ShadowMapDebugOverlayDraw parity).
// Must be called at the end of the interaction pass, inside the open main
// rendering scope; it issues its own viewport and restores the view scissor.
void	VK_ShadowMap_DebugOverlayDraw( const viewDef_t *viewDef );

// Applies a shadow resource resize deferred from a recording frame, and
// creates or releases the translucent moment atlas as
// r_shadowMapTranslucentMoments asks; called before the next frame begins
// recording.
void	VK_ShadowMap_BeginFrame( void );

// The front end's translucent-moment tier (Interaction.cpp): true when the
// cvar is on and this device can accumulate moments, so translucent casters
// join the translucent chains instead of the binary depth path.
bool	VK_ShadowMap_TranslucentMomentsAvailable( void );

// device-shutdown hook (device idle by contract)
void	VK_ShadowMap_Shutdown( void );

#endif /* !__VK_SHADOWMAP_H__ */
