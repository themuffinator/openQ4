// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VOLUMETRIC_LIGHTING_H__
#define __VOLUMETRIC_LIGHTING_H__

/*
===============================================================================

	Shadowed volumetric lighting (REN-09).

	The froxel leaf (r_rendererFroxelVolumetrics) scatters light from the
	view's interaction lights through a homogeneous medium. Each admitted light
	stage adds one scissored pass, run while the light's own shadow map is
	still bound: a jittered march from the eye to the opaque depth, clipped to
	the light's bounds, that evaluates the stage's projection and falloff
	images and the light's shadow map at every step. The passes add into one
	scattering target, which is composited over the opaque scene before fog,
	blend lights and translucent surfaces, so glass, particles and BSE effects
	sit in front of the medium instead of under it.

	Lights drawn with stencil shadows have no map to sample. By default they
	add no scattering at all (r_volumetricStencilLights 0), so a beam never
	leaks through a wall the stencil volume would have shadowed; 1 lets them
	scatter unshadowed. Fog, blend and ambient lights never scatter: stock fog
	and blend lights keep their classic look.

	Stock fog lights do shape the medium. Each fog volume in view is a patch of
	thicker air, as dense as the classic fog pass draws it and tinted by the
	fog's colour: every scattering light whose volume reaches into it marches
	the overlap again with that density, attenuated by the fog between the eye
	and each step, into a second target. That target is added after the classic
	fog and blend lights have drawn, so the glow sits in the fog instead of
	under it (r_volumetricFogVolumes; black fog absorbs and adds nothing).

	What one light adds along a view ray is bounded: its haze never grows
	brighter than r_volumetricLightLimit times the light's own colour, however
	long the ray runs through it. A light authored to cast no shadows (the
	fill lights that stand in for bounced light) has no shafts to show and
	only lifts the whole room; it is held to r_volumetricFillLimit instead.

	The leaf is off by default, follows the r_rendererModernQuality master and
	leaves the frame byte-identical when either is off. Both backends share
	this policy, the light records and the status report.

===============================================================================
*/

class idImage;
struct viewDef_s;
struct viewLight_s;

const int VOLUMETRIC_MAX_STEPS = 16;
const int VOLUMETRIC_MAX_LIGHT_STAGES = 4;
const int VOLUMETRIC_MAX_FOG_VOLUMES = 8;
// The classic fog image reaches 1 - exp( -VOLUMETRIC_FOG_OPTICAL_DEPTH ) at the
// fog distance (R_FogImage: alpha 1 - 0.982^(255 d), d the distance over the
// fog distance times 64/63), so a fog volume's extinction is this over its
// fog distance.
const float VOLUMETRIC_FOG_OPTICAL_DEPTH = 4.7f;
// A surface the engine lights shows albedo * E; the same light scattered
// evenly by a medium shows sigma * E / 4 per unit length (the isotropic phase
// function 1/(4 pi) against the surface's 1/pi). Both haze and fog marches
// apply this factor in the phase function so intensity 1.0 corresponds to
// unit single-scattering albedo.
const float VOLUMETRIC_ISOTROPIC_PHASE = 0.25f;
// Coupling between in-scattered haze luminance and composite scene
// transmittance: exp( -extinction * dist - k * luma(scatter) ). Keeps overall
// room brightness aligned with the un-volumetric scene while preserving dark
// shadows and crisp shafts.
const float VOLUMETRIC_TRANSMITTANCE_COUPLING = 0.85f;
// Unshadowed fill lights stand in for bounced light and have no shadow shafts;
// scale their ambient haze down relative to hero shadow-casting lights so
// dense fill rigs do not wash interiors out.
const float VOLUMETRIC_FILL_HAZE_SCALE = 0.20f;

typedef enum volumetricLightOutcome_e {
	VOLUMETRIC_LIGHT_SHADOW_MAPPED,		// scattered, shadowed by its own map
	VOLUMETRIC_LIGHT_UNSHADOWED,		// scattered, the light casts no shadows
	VOLUMETRIC_LIGHT_STENCIL_UNSHADOWED,	// scattered unshadowed by r_volumetricStencilLights 1
	VOLUMETRIC_LIGHT_SKIPPED_STENCIL,	// stencil-shadowed, r_volumetricStencilLights 0
	VOLUMETRIC_LIGHT_SKIPPED_NO_MAP,	// its shadow map failed this view
	VOLUMETRIC_LIGHT_SKIPPED_DISTANCE,	// entirely past r_froxelVolumetricMaxDistance
	VOLUMETRIC_LIGHT_SKIPPED_BUDGET,	// past r_volumetricMaxLights
	VOLUMETRIC_LIGHT_SKIPPED_NO_STAGE,	// no enabled stage with visible colour
	VOLUMETRIC_LIGHT_SKIPPED_FAILED,	// the backend could not draw the pass
	VOLUMETRIC_LIGHT_OUTCOME_COUNT
} volumetricLightOutcome_t;

typedef enum volumetricShadowKind_e {
	VOLUMETRIC_SHADOW_NONE,
	VOLUMETRIC_SHADOW_PROJECTED,	// atlas tile(s), cascades for sunlight
	VOLUMETRIC_SHADOW_POINT,		// depth cube
	VOLUMETRIC_SHADOW_RT			// hardware ray-query TLAS shadow (RT-13)
} volumetricShadowKind_t;

// Settings for one view; constant across its lights.
typedef struct volumetricViewSettings_s {
	bool		requested;		// leaf and master on
	bool		active;			// requested and this view may run it
	const char *	declineReason;		// why requested but not active, else ""
	float		extinction;		// per world unit
	float		scattering;		// in-scattering per world unit
	float		anisotropy;		// Henyey-Greenstein g
	float		maxDistance;
	int		steps;
	int		resolutionDivisor;	// 1 full, 2 half
	int		stencilPolicy;		// 0 skip, 1 unshadowed
	int		maxLights;		// 0 unlimited
	float		noiseOffset;		// per-frame march offset under TAA, else 0
	int		debug;			// 1 show the scattering alone, 2 the same with no shadow term
	float		lightLimit;		// most one light adds, as a multiple of its colour; 0 unbounded
	float		fillLimit;		// the same for a light authored to cast no shadows
	float		totalLimit;		// combined per-channel soft ceiling at composite; 0 unbounded
	bool		fogVolumes;		// stock fog lights thicken the medium
	float		fogIntensity;		// in-scattering of a fog volume as a multiple of its extinction
} volumetricViewSettings_t;

// One light stage in world space, as both backends upload it.
typedef struct volumetricLightStage_s {
	idImage *	image;
	float		projectS[4];
	float		projectT[4];
	float		projectQ[4];
	float		falloff[4];
	float		color[4];		// unscaled rgb stage colour (lightScale * overBright), a unused
	bool		hasMatrix;		// stage has texture matrix: preserve sampler wrap/clamp outside [0,1]
} volumetricLightStage_t;

typedef struct volumetricLightRecord_s {
	int		stageCount;
	volumetricLightStage_t stages[VOLUMETRIC_MAX_LIGHT_STAGES];
	float		origin[4];		// xyz globalLightOrigin (or unit dir to light if parallel); w 1 local, 0 parallel
	float		boundsMin[4];		// world bounds of the light volume
	float		boundsMax[4];
	idImage *	falloffImage;
	float		hazeScale;		// scale applied to stage colours in the ambient haze pass (sun/fill scaling)
	float		priority;		// ranking score for r_volumetricMaxLights budget selection
	bool		fill;			// authored to cast no shadows: bounded by the fill limit
} volumetricLightRecord_t;

// A stock fog light as a patch of the medium: its world bounds, its true
// frustum planes (handling rotated boxes and projected fog frustums), its
// top entering plane, the extinction the classic fog pass draws it with and
// the albedo its colour gives the light scattered in it.
typedef struct volumetricFogVolume_s {
	float		boundsMin[4];
	float		boundsMax[4];
	float		projectS[4];		// vLight->lightProject[0]
	float		projectT[4];		// vLight->lightProject[1]
	float		projectQ[4];		// vLight->lightProject[2]
	float		falloff[4];		// vLight->lightProject[3]
	float		fogPlane[4];		// vLight->fogPlane (outward normal of top face)
	float		edgeFadeInv[4];		// xyz inverse UV edge fade per axis, w inverse world top-plane fade distance
	float		albedo[4];		// rgb, a unused
	float		extinction;		// per world unit
	int		scissor[4];		// x1, y1, x2, y2 of the fog light in the view
} volumetricFogVolume_t;

// The shadow map a light's receivers sampled, in world space. Projected
// lights (and parallel sunlight, cascaded) use rows/atlasRects/splitDepths;
// point lights the radial depth cube.
const int VOLUMETRIC_MAX_CASCADES = 4;
typedef struct volumetricShadowParams_s {
	volumetricShadowKind_t kind;
	idImage *	image;			// OpenGL: the depth texture or cube to sample raw
	int		cascadeCount;
	float		rows[VOLUMETRIC_MAX_CASCADES][4][4];	// clip rows S, T, depth, W per cascade
	float		atlasRects[VOLUMETRIC_MAX_CASCADES][4];	// u0, v0, u1, v1 in the bound texture
	float		splitDepths[VOLUMETRIC_MAX_CASCADES];	// view depth of each interior split
	float		depthBias[VOLUMETRIC_MAX_CASCADES];
	float		pointFar;
	float		pointBias;
	float		pointDepthMode;		// 1 raw red depth, 0 packed rg (OpenGL colour cube)
} volumetricShadowParams_t;

typedef struct volumetricViewStats_s {
	int		frame;
	bool		subview;		// this view is a mirror, remote camera or other subview
	int		views;			// views that scattered and composited this frame
	int		subviews;		// of those, subviews
	int		viewsDeclined;		// requested views the leaf declined this frame
	int		lights;
	int		passes;
	int		fillLights;		// scattering lights held to the fill limit
	int		fogVolumes;		// fog volumes that thicken the medium in this frame's views
	int		fogVolumesDark;		// fog lights left out: black fog absorbs, it does not glow
	int		fogPasses;		// light stages marched through a fog volume
	bool		fogComposited;		// the fog scattering target was added to a view
	int		outcomes[VOLUMETRIC_LIGHT_OUTCOME_COUNT];
	int		width;
	int		height;
	bool		composited;
	const char *	declineReason;
} volumetricViewStats_t;

bool		R_Volumetric_Requested();
// Fills the settings of view; backendDecline names a backend limit (an
// unsupported tier, a missing target or shader) and leaves it inactive.
void		R_Volumetric_BuildViewSettings( const struct viewDef_s *view,
			const char *backendDecline, volumetricViewSettings_t &settings );
// The inverse view-projection (OpenGL clip space to world, column-major),
// the eye, the view's forward axis, and fast exact eye-depth parameters
// (depthRow, rayScale) for the composite shader. False for a singular projection.
bool		R_Volumetric_ViewTransforms( const struct viewDef_s *view, float clipToWorld[16],
			float eye[4], float forward[4], float depthRow[4], float rayScale[4] );
// Builds the world-space stage records of vLight. False when no enabled stage
// has visible colour. overBright is the scale the frame applies after the
// interactions (backEnd.overBright on GL, 1 where none follows).
bool		R_Volumetric_BuildLightRecord( const struct viewLight_s *vLight,
			float lightScale, float overBright, volumetricLightRecord_t &record );
// Priority score for budget selection when more than r_volumetricMaxLights
// scatter in a view: prefers shadow-mapped hero lights, sunlight, nearby
// bright lights and larger screen coverage over distant fill lights.
float		R_Volumetric_LightPriority( const struct viewDef_s *view,
			const struct viewLight_s *vLight, const volumetricLightRecord_t &record,
			volumetricShadowKind_t shadow );
// The policy of a light that has stages: shadow is the map the backend can
// sample for it now (NONE for none), stencilShadowed true when its shadows
// are stencil volumes. budgetUsed counts the lights already scattered.
volumetricLightOutcome_t R_Volumetric_ClassifyLight( const volumetricViewSettings_t &settings,
			const struct viewDef_s *view, const volumetricLightRecord_t &record,
			volumetricShadowKind_t shadow, bool stencilShadowed, bool mapExpected,
			int budgetUsed );
// Rows, splits and bias of a projected light's map; composedRects are its
// cascade rectangles in the texture the backend binds.
void		R_Volumetric_FillProjectedShadow( const struct shadowMapProjectedLightState_s &state,
			const float composedRects[][4], volumetricShadowParams_t &params );
bool		R_Volumetric_OutcomeScatters( volumetricLightOutcome_t outcome );
// Scissor-sized half or full resolution extent of a width x height scene.
void		R_Volumetric_TargetExtent( const volumetricViewSettings_t &settings,
			int sceneWidth, int sceneHeight, int &width, int &height );
// Packs the per-view constants both shaders read:
// params0 = extinction, scattering, anisotropy, maxDistance
// params1 = steps, noiseOffset, debug, resolutionDivisor
void		R_Volumetric_PackViewParams( const volumetricViewSettings_t &settings,
			float params0[4], float params1[4] );
// The medium of one march pass: the haze (fog NULL) or a fog volume, whose
// in-scattering per world unit (params0[1]) is its extinction. params2 =
// (light limit, totalLimit, 0, 0).
void		R_Volumetric_PackMediumParams( const volumetricViewSettings_t &settings,
			const volumetricLightRecord_t &record, const volumetricFogVolume_t *fog,
			float params0[4], float params2[4] );

// The fog lights of view that thicken the medium, at most
// VOLUMETRIC_MAX_FOG_VOLUMES prioritized by proximity and screen area (culled
// past maxDistance). dark counts the fog lights left out because their colour
// scatters nothing.
int		R_Volumetric_CollectFogVolumes( const struct viewDef_s *view, const volumetricViewSettings_t &settings,
			volumetricFogVolume_t *volumes, int &dark );
// The march of light through fog: the overlap of their bounds, the screen
// rectangle both cover and the stage colour scale (the fog's albedo times the
// fog intensity). False when they do not meet.
bool		R_Volumetric_FogPass( const volumetricViewSettings_t &settings,
			const volumetricLightRecord_t &record, const int lightScissor[4],
			const volumetricFogVolume_t &fog, float boundsMin[4], float boundsMax[4],
			int scissor[4], float colorScale[4] );

// The scratch targets of a view: its depth copy and its scattering target.
// The main view, capture-backed mirrors and remote cameras differ in size, and
// one pair resized for each of them is reallocated several times a frame, so
// each backend keeps a few pairs and a view takes the pair of its own size.
const int VOLUMETRIC_TARGET_SLOTS = 4;
typedef struct volumetricTargetPool_s {
	int		sceneWidth[VOLUMETRIC_TARGET_SLOTS];
	int		sceneHeight[VOLUMETRIC_TARGET_SLOTS];
	int		divisor[VOLUMETRIC_TARGET_SLOTS];
	int		lastUse[VOLUMETRIC_TARGET_SLOTS];	// 0 never used
	int		clock;
} volumetricTargetPool_t;
// The slot holding targets of this size, else the least recently used one,
// which the backend then resizes.
int		R_Volumetric_ChooseTargetSlot( volumetricTargetPool_t &pool, int sceneWidth, int sceneHeight, int divisor );

// Status: each backend records the views of its last frame.
void		R_Volumetric_BeginViewStats( volumetricViewStats_t &stats, const volumetricViewSettings_t &settings,
			const struct viewDef_s *view );
void		R_Volumetric_CountOutcome( volumetricViewStats_t &stats, volumetricLightOutcome_t outcome );
// A light that scattered: counts its outcome and whether the fill limit held it.
void		R_Volumetric_CountScattered( volumetricViewStats_t &stats, volumetricLightOutcome_t outcome,
			const volumetricLightRecord_t &record );
void		R_Volumetric_PublishViewStats( const char *backend, const volumetricViewStats_t &stats );
const char *	R_Volumetric_OutcomeName( volumetricLightOutcome_t outcome );
void		R_Volumetric_PrintStatus();
// A backend created or resized a scattering or depth target. The status
// reports the running count: it must hold still while the views do.
void		R_Volumetric_NoteTargetAllocation();
void		R_Volumetric_RegisterCommands();
// Nonzero while the leaf is requested; changes whenever a setting that shapes
// the scattered light does, so temporal history resets with it.
unsigned int	R_Volumetric_ConfigSignature();

// OpenGL backend (draw_volumetric.cpp).
void		RB_Volumetric_GL_BeginView( const struct viewDef_s *view );
void		RB_Volumetric_GL_DeclineView( const char *reason );
void		RB_Volumetric_GL_InjectLight( const struct viewLight_s *vLight,
			const volumetricShadowParams_t *shadow, bool stencilShadowed, bool mapExpected );
void		RB_Volumetric_GL_Composite();
void		RB_Volumetric_GL_CompositeFog();
void		RB_Volumetric_GL_Shutdown();

#endif /* !__VOLUMETRIC_LIGHTING_H__ */
