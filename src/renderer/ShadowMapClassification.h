// Copyright (C) 2004 Id Software, Inc.
//

#ifndef __SHADOWMAP_CLASSIFICATION_H__
#define __SHADOWMAP_CLASSIFICATION_H__

typedef struct viewLight_s viewLight_t;
typedef struct renderLight_s renderLight_t;

static const int SHADOWMAP_CLASSIFICATION_MAX_CASCADES = 4;

typedef enum {
	SHADOWMAP_LIGHT_PROJECTED = 0,
	SHADOWMAP_LIGHT_POINT,
	SHADOWMAP_LIGHT_PARALLEL,
	SHADOWMAP_LIGHT_GLOBAL
} shadowMapLightClass_t;

typedef struct shadowMapLightClassification_s {
	shadowMapLightClass_t	lightClass;
	bool					projectedLight;
	bool					pointLight;
	bool					distantPointLight;
	bool					ordinaryProjectedLight;
	bool					parallelLight;
	bool					globalLight;
	bool					projectedCSMGateApplies;
	bool					projectedCSMEnabled;
	bool					csmEnabled;
	int						cascadeCount;
	int						atlasDiv;
	int						tileCount;
} shadowMapLightClassification_t;

// An off-centre point source whose complete radius box lies in front of it
// can use a fitted perspective map instead of spending six faces on empty sky.
// That covers the wide sources too (R_ShadowMapWideSourceAxis) while sunlight
// is cascaded.
bool R_ShadowMapUsesDistantPointProjection( const renderLight_t &parms );
// A parallel light or a distant point light whose map, with
// r_shadowMapDistantFarShell on, holds every caster by the stencil rule: the
// faces turned away from the light.
bool R_ShadowMapLightStoresFarShell( const struct viewLight_s *vLight );

// A wide source: a large point light whose source sits just outside one face
// of an enormous radius box, the way Quake 4 lights its outdoor areas
// (mcc_landing's outdoor_Main: 280 units above a box 4352 by 6256 wide). Aimed
// at the box centre, the box reaches behind the source, so it is not a distant
// source; as a cube, a character two thousand units below it is two or three
// texels wide and its shadow is filtered away. Seen down the axis it lies
// outside of, the whole box is in front of the source, and the cascades fitted
// to the view give the player's surroundings the texels a cube cannot.
//
// Returns the light-space axis to look down (0-2) and, in *sign, which way
// along it (+1 or -1), or -1 when the light is not one. Only while cascades
// are on: one map over such a fan is coarser than the cube it replaces.
static const float SHADOWMAP_WIDE_SOURCE_MIN_DISTANCE = 1024.0f;
static const float SHADOWMAP_WIDE_SOURCE_MAX_SPREAD = 24.0f;
int R_ShadowMapWideSourceAxis( const renderLight_t &parms, float *sign );
// The pure form, for the self-test: cascading on or off passed in.
int R_ShadowMapWideSourceAxisFor( const renderLight_t &parms, bool cascaded, float *sign );

// Receiver filtering is expressed in shadow texels, but a texel from a
// distant-source projection covers substantially more world space than one
// from a local projector. Keep the source-aware policy in one place so
// the cascade fitter, legacy receiver, and modern descriptor agree.
typedef struct shadowMapProjectedFilterSettings_s {
	bool					distantSource;
	float				filterScale;
	float				filterRadius;
	int					filterTaps;
	int					filterMode;
	float				pcssLightRadius;
	float				pcssMaxRadius;
	float				effectiveFilterRadius;
	// Tangent of half the apparent diameter of a sun-like light (parallel, or
	// a distant point source), for PCSS-lite; 0 for every other light, which
	// keeps the point-source penumbra rule (r_shadowMapSunAngle).
	float				sunPenumbraTan;
} shadowMapProjectedFilterSettings_t;
// The largest tangent the settings hand out: Vulkan carries it in the
// fraction of a slot whose whole part is a flag.
static const float SHADOWMAP_SUN_PENUMBRA_MAX_TAN = 0.25f;

// Point receivers express depth bias in normalized radial depth and normal
// offset in cube texels.  On very large authored lights both therefore grow
// into a large world-space displacement.  Keep their common CPU policy in one
// place so classic/shared GL and Vulkan upload identical effective values.
static const float SHADOWMAP_POINT_RECEIVER_MAX_SLOPE = 4.0f;

typedef struct shadowMapPointReceiverSettings_s {
	float				constantBias;
	float				normalBias;
	float				texelBiasScale;
	float				normalOffsetScale;
	float				worldBiasScale;
} shadowMapPointReceiverSettings_t;

shadowMapLightClassification_t R_ClassifyShadowMapLight( const viewLight_t *vLight );
// Preserve projection coefficients exactly: quantizing to world-coordinate
// precision can erase entire rows of a large light's projection.
int R_ShadowMapHashFloat( int hash, float value );
shadowMapProjectedFilterSettings_t R_ShadowMapProjectedFilterSettings( const viewLight_t *vLight );
float R_ShadowMapPointFarDistance( const viewLight_t *vLight );
shadowMapPointReceiverSettings_t R_ClampShadowMapPointReceiverSettings(
	float farDistance, int faceSize, float constantBias, float normalBias,
	float texelBiasScale, float normalOffsetScale, float maxWorldBias );
shadowMapPointReceiverSettings_t R_ShadowMapPointReceiverSettings(
	float farDistance, int faceSize );
shadowMapPointReceiverSettings_t R_ShadowMapPointStorageAdjustedReceiverSettings(
	const shadowMapPointReceiverSettings_t &baseSettings,
	float farDistance, int faceSize, bool depthCompare, bool highPrecision );
// Mirrored or invalid model transforms make authored front-face winding
// unreliable. Invalid/unknown inputs return true so AUTO culling can fall
// back conservatively to two-sided depth.
bool R_ShadowMapCasterTransformNeedsTwoSided( const float modelMatrix[ 16 ] );
// 1 when the transform keeps the authored winding, -1 when it mirrors it, 0
// when it is singular, non-finite or missing and no winding can be trusted.
int R_ShadowMapCasterTransformWinding( const float modelMatrix[ 16 ] );

// The triangles of a caster that a shadow map stores, named by the shell the
// light sees. NEAR keeps the triangles whose front faces the light and FAR
// the ones that face away from it. In a light's view the engine's winding
// makes a front-facing triangle the rasterizer's back face, so NEAR discards
// the rasterizer's front face and FAR its back face, on both renderers.
enum shadowMapCasterFaces_t {
	SHADOWMAP_CASTER_FACES_BOTH = 0,
	SHADOWMAP_CASTER_FACES_NEAR,
	SHADOWMAP_CASTER_FACES_FAR
};

// r_shadowMapCasterCulling:
//   0  both sides of every caster
//   1  the near shell of every caster, in the material's authored orientation
//   2  automatic: the near shell of a sealed hull the light is outside of,
//      and for every other caster the triangles that face away from the light
//   3  the triangles that face away from the light, for every caster
//   4  the automatic mode before this rule: the near shell of a sealed hull,
//      both sides of every other caster. Kept for comparison.
//
// A stencil volume is built from the triangles that face away from the light
// and from nothing else: R_CreateShadowVolume and the turbo path both skip a
// facing triangle. A one-sided surface lit from its front therefore casts no
// stencil shadow, and the levels are lit on that understanding: a lamp shines
// through the floor panel it hangs over, the ceiling trim it sits against, the
// catwalk between it and the room below. Drawn into a map, the same triangle
// blocks its light. A sealed hull has the same silhouette from either shell,
// so it keeps the near one, which holds a contact shadow against the bias a
// far shell gives up; open geometry has no such choice and follows the
// stencil rule.
//
// Which face the rasterizer reports for a triangle depends on more than the
// triangle. A mirrored model transform swaps the faces, and so does a
// mirrored projection (windingMirrored, from
// R_ShadowMapLightMirrorsCasterWinding): the answer here is always the face
// to discard, with both taken into account. A transform with no usable
// winding stores both sides.
static const int SHADOWMAP_CASTER_CULLING_MAX = 4;
int R_ShadowMapCasterCullingMode( void );
shadowMapCasterFaces_t R_ShadowMapCasterFaces( int cullingMode,
	const viewLight_t *vLight, bool windingMirrored, bool haveGeometry,
	bool perfectHull, const float modelMatrix[ 16 ],
	const float boundsMin[ 3 ], const float boundsMax[ 3 ],
	int materialCull );
// A sealed hull is only safe for one-sided near-shell rendering when its
// light is outside the caster. Invalid/unknown inputs return true so AUTO
// culling fails conservatively to two-sided depth.
bool R_ShadowMapLightOriginInsideCasterBounds( const viewLight_t *vLight,
	const float modelMatrix[ 16 ], const float boundsMin[ 3 ],
	const float boundsMax[ 3 ] );
// Point lights are the dominant shadowing class in Quake 4: ten thousand
// authored against five hundred projectors, forty in one dense stock view.
// The static cube cache is therefore sized for a whole view and bounded by
// memory, not by a fixed handful of slots: a light without a slot re-renders
// six faces every view. Both backends keep this many slot records.
static const int SHADOWMAP_POINT_CACHE_MAX_SLOTS = 96;
// Slots that are always available, so a large cube size cannot starve the
// cache below what earlier builds offered.
static const int SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS = 12;
// The memory point cubes of this face size may fill, in MiB.
// r_shadowMapPointCacheMegs is the figure for cubes of up to 512 texels a side,
// which every shadow level but the top one uses: 512 MiB holds all 64 of them.
// A 1024 cube has four times the texels, and the same figure held 21: half of
// a dense view's lights, the rest rendered again every frame. Larger cubes get
// three times the figure, 1536 MiB at the default, which holds 64 at 1024.
static const int SHADOWMAP_POINT_CACHE_BASE_FACE_SIZE = 512;
static const int SHADOWMAP_POINT_CACHE_LARGE_CUBE_BUDGET_SCALE = 3;
int R_ShadowMapPointCacheBudgetMegsFor( int configuredMegs, int faceSize );
// Usable point cache slots for a cube of faceSize texels whose six faces
// cost bytesPerTexel each: r_shadowMapPointCacheSize, bounded by
// r_shadowMapPointCacheMegs (scaled for the cube size) and by maxSlots.
int R_ShadowMapPointCacheSlotLimit( int faceSize, int bytesPerTexel,
	int maxSlots );
// The pure form, for the self-test.
int R_ShadowMapPointCacheSlotLimitFor( int requestedSlots, int budgetMegs,
	int faceSize, int bytesPerTexel, int maxSlots );
// A caster is live (drawn every view over the cached static depth) while its
// entity changed within about a quarter of a second, counted in rendered
// frames. One frame is not enough: the game updates an entity once a tic, so
// at twice the tic rate and above a walking character read as static on the
// frames between tics, joined the static signature and forced the cached map
// to be re-rendered every tic.
static const int SHADOWMAP_DYNAMIC_CASTER_WINDOW_MSEC = 250;
static const int SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES = 2;
static const int SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES = 500;
// Called once per rendered frame with a millisecond clock.
void R_ShadowMapBeginFrame( int nowMsec );
int R_ShadowMapDynamicCasterFrames( void );
// The oldest frame a caster's last change may date from and still count as
// live: the current frame less the window, except that it never moves back.
// The window is counted in frames from a frame time that drops at once on a
// fast frame, so it can grow by several frames from one frame to the next.
// Taken afresh each frame, a caster that had just aged out of it was live
// again for a frame or two, and each such visit took the caster out of its
// lights' static maps and put it back: two renders of every one of them.
int R_ShadowMapLiveCasterSinceFrame( void );
// The pure form, for the self-test.
int R_ShadowMapAdvanceLiveCasterSince( int liveSince, int updatedFrame, int frame, int windowFrames );
// The light's shape changed within the last two game tics' worth of frames:
// it is moving, and every view of it needs a new map.
int R_ShadowMapMovingLightFramesFor( float frameMsec );
bool R_ShadowMapLightIsMoving( const idRenderLightLocal *lightDef, int frame );
// A moving light draws its maps directly. Through the static cache each view
// published a map that the next view could not use, copied it and drew the
// live casters over the copy.
bool R_ShadowMapMovingLightSkipsCache( const viewLight_t *vLight, int frame );
// A receiver pass that finds no caster for its map has failed only if stencil
// has something to draw for it: a volume linked in this view, or one the
// front end left out because the light was going to render shadow maps
// (viewLight_t::shadowMapElidedStencilMask). A light whose casters are all
// turned away has neither, and sending it to the stencil fallback restores
// nothing: OpenGL marked it, let it go after the clean views, and marked it
// again for as long as it was in view, and Vulkan never let it go.
// receiverMask is SHADOWMAP_RECEIVER_MASK_LOCAL or _GLOBAL.
bool R_ShadowMapEmptyPassHasStencilVolumes( const viewLight_t *vLight, int receiverMask );
// The pure form, for the self-test. Global volumes shadow both ownerships,
// local ones the global receivers only.
bool R_ShadowMapEmptyPassNeedsStencil( bool globalVolumesLinked, bool localVolumesLinked,
	int elidedStencilMask, int receiverMask );
// Whether the LOCAL and GLOBAL ownerships of a light hold the same resident
// depth, so that one cache entry can serve both. The LOCAL map takes the
// global casters and the GLOBAL map the local ones as well. A resident entry
// holds static depth, so the two are the same whenever no local caster is
// drawn into it: none exists, or the ones that do are all live and are drawn
// over a copy of the entry in each view (dynamicsComposed). A local caster
// that is static or translucent makes them different maps.
bool R_ShadowMapOwnershipsShareResidentDepth( bool localStaticCasters, bool localTranslucentCasters,
	bool localDynamicCasters, bool dynamicsComposed );
// The pure form, for the self-test: the window in frames for a smoothed frame
// interval in milliseconds.
int R_ShadowMapDynamicCasterFramesFor( float frameMsec );
// Frames an unused resident map is kept: r_shadowMapResidentFrames counted at
// 60 frames a second and scaled up to the rate frames are being drawn at.
int R_ShadowMapResidentFramesFor( int configuredFrames, float frameMsec );
int R_ShadowMapResidentFrames( void );
// The projected atlas is shared by every projected, parallel and distant point
// light of a view, and each of them asks for one block per receiver ownership.
// Blocks are placed as power-of-two squares inside the largest power-of-two
// square the atlas holds, so a set of them fits exactly when their areas do,
// in whatever order they are asked for.
//
// The edge a block of atlasDiv tiles a side occupies, and the edge of the
// square the blocks of an atlas are cut from.
int R_ShadowMapAtlasBlockEdge( int tileSize, int atlasDiv );
int R_ShadowMapAtlasRootEdge( int atlasSize );
// How many such blocks the atlas holds.
int R_ShadowMapAtlasBlockCapacity( int atlasSize, int tileSize, int atlasDiv );

// One atlas light of a view. A light keeps the tile it would have alone
// (r_shadowMapSize) while the view fits. When it does not, lights give up
// resolution one halving at a time, those covering the least world first,
// because a small light spends the same texels on less surface. No light goes
// below minTileSize.
typedef struct shadowMapAtlasRequest_s {
	int		tileSize;		// in: the tile edge the light has alone; out: its edge in this view
	int		minTileSize;	// the smallest edge it may be given
	int		atlasDiv;		// 1, or 2 for the four-tile block of a cascaded light
	int		passes;			// receiver ownerships that need a block of their own, 1 or 2
	float	extent;			// world size of what the light covers
} shadowMapAtlasRequest_t;

static const int SHADOWMAP_ATLAS_MAX_REQUESTS = 64;
// The smallest tile a light is cut down to: two halvings, never under 128.
int R_ShadowMapAtlasMinTileSize( int tileSize );
// Returns whether the requests fit the atlas once their tile sizes are set.
bool R_ShadowMapFitAtlasTiles( int atlasSize, shadowMapAtlasRequest_t *requests, int count );
// The tile edge a back end gives a light: the one assigned for this view
// (viewLight_t::shadowMapTileSize), else r_shadowMapSize, and never more than
// maxBlockSize allows. 0 when no tile of 128 fits.
int R_ShadowMapProjectedTileSize( const viewLight_t *vLight, int atlasDiv, int maxBlockSize );

// The static projected cache keeps the depth of a light's static casters; a
// pass without an entry draws them again every view. It is not bounded by a
// count of entries, because the tiles of a view are no longer one size:
// r_shadowMapProjectedCacheSize says how many full-size (r_shadowMapSize)
// maps' worth of tile texels may stay resident, and a map cut down for a
// crowded view takes its share of one. Eight hold eight full-size maps, as
// eight slots always did, or the thirty-two half-size ones of a crowded view.
//
// A map is counted by its tile, so a cascaded light's block of four tiles
// costs what its one slot cost: the memory ceiling is what it was, eight
// blocks of the largest kind at full size.
//
// Both back ends keep this many entry records. Only Vulkan needs the bound:
// its resident tiles are images of their own. OpenGL keeps them in the atlas,
// which is allocated whole and so is the bound there.
static const int SHADOWMAP_PROJECTED_CACHE_MAX_SLOTS = 64;
// Tile texels the cache may hold; 0 turns it off.
long long R_ShadowMapProjectedCacheTexelBudget( void );
// The pure form, for the self-test.
long long R_ShadowMapProjectedCacheTexelBudgetFor( int cacheSize, int tileSize );
// Whether a map with tiles of tileSize texels a side may be added to a cache
// that already holds residentTexels.
bool R_ShadowMapProjectedCacheAdmits( long long budgetTexels, long long residentTexels, int tileSize );

// A cutout (perforated) caster's coverage can change while its entity does
// not: through a stage condition, alpha reference, alpha scale or texture
// matrix that follows time or a parm, through a video or render-target image,
// or through a deform. Such a caster has to be drawn every view, over the
// cached static depth. Most cutouts of the stock world (grates, railings,
// fences) have none of those: the registers their alpha stages read are
// literals and those stages sample ordinary images. They are as static as their entity and
// belong in the cached depth, like any opaque caster. Treating every cutout
// as live made each light that reaches one copy and redraw its map every
// view for the same result: eleven of the fourteen point lights composed in
// convoy2's start view had no other live caster.
//
// False for a material that is not perforated.
bool R_ShadowMapCutoutCoverageAnimates( const idMaterial *shader );
// What the baked coverage of a static cutout depends on beyond its material:
// the storage of its alpha images and the hashed-alpha settings. Folded into
// the static caster signature so a change renders the map again.
int R_ShadowMapCutoutCoverageSignature( const idMaterial *shader, int hash );

// Adaptive shadow-map resolution tiers & VRAM-aware auto-budgeting (REN-18).
typedef struct shadowMapAdaptiveViewStats_s {
	bool	adaptiveEnabled;
	bool	autoBudgetEnabled;
	float	vramOccupancy;
	float	vramPressureBias;
	int		effectiveBudgetMegs;
	int		pointLightsAssigned;
	int		tierCounts[ 5 ];	// 128, 256, 512, 1024, 2048
	int		fadedOutLights;
	int		tierTransitions;
} shadowMapAdaptiveViewStats_t;

bool R_ShadowMapAdaptiveActive( void );
void R_ShadowMapPublishLiveVramSample( double usageBytes, double budgetBytes, double explicitLimitBytes );
float R_ShadowMapVramPressureBias( void );
float R_ShadowMapVramOccupancy( void );
int R_ShadowMapEffectivePointCacheBudgetMegs( int maxFaceSize );
int R_ShadowMapPointFaceSize( const viewLight_t *vLight, int maxFaceSize );
int R_ShadowMapAdaptiveProjectedTargetSize( const viewDef_t *viewDef, const viewLight_t *vLight, int maxTileSize );
void R_ShadowMapAdaptiveAssignPointLights( viewDef_t *viewDef );
void R_ShadowMapAdaptiveResetHistory( void );
// Drops a freed light def's tier history: its handle can be reused, and the
// next light at that index must not inherit the old light's tier.
void R_ShadowMapAdaptiveForgetLight( const idRenderWorldLocal *renderWorld, int lightIndex );
shadowMapAdaptiveViewStats_t R_ShadowMapAdaptiveGetViewStats( void );

// pins the cache-size, live-caster window and atlas policies
bool R_ShadowMapCachePolicySelfTest( void );
// Conservative cube-face rejection, shared by GL and Vulkan. Invalid bounds
// or transforms remain visible. Face order is +X,-X,+Y,-Y,+Z,-Z.
bool R_ShadowMapCasterOutsidePointFace( const viewLight_t *vLight,
	const float modelMatrix[ 16 ], const float boundsMin[ 3 ],
	const float boundsMax[ 3 ], int cubeFace );
const char *R_ShadowMapLightClassName( shadowMapLightClass_t lightClass );

#endif /* !__SHADOWMAP_CLASSIFICATION_H__ */
