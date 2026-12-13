// Copyright (C) 2026 DarkMatter Productions
//
// Shadowed volumetric lighting (REN-09): the backend-neutral policy, light
// records and status. See VolumetricLighting.h.

#include "tr_local.h"
#include "VolumetricLighting.h"
#include "ShadowMapProjected.h"
#include "ShadowMapClassification.h"

#include <cmath>

extern idCVar r_rendererModernQuality;
extern idCVar r_rendererFroxelVolumetrics;
extern idCVar r_froxelVolumetricDensity;
extern idCVar r_froxelVolumetricMaxDistance;
extern idCVar r_froxelVolumetricSlices;

idCVar r_volumetricIntensity( "r_volumetricIntensity", "24.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: in-scattered light as a multiple of r_froxelVolumetricDensity with physically normalized phase (how bright beams are for a given haze thickness)", 0.0f, 64.0f );
idCVar r_volumetricAnisotropy( "r_volumetricAnisotropy", "0.52", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: forward scattering of the medium (0 scatters evenly, towards 0.9 the light gathers around its source as you look into it)", 0.0f, 0.9f );
idCVar r_volumetricSunIntensity( "r_volumetricSunIntensity", "0.24", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: scale of sunlight and other parallel, global or distant lights, whose beams cross the whole view instead of one room", 0.0f, 4.0f );
idCVar r_volumetricResolution( "r_volumetricResolution", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"volumetric lighting resolution: 1 full, 2 half (depth-aware upsampled)", 1, 2, idCmdSystem::ArgCompletion_Integer<1,2> );
idCVar r_volumetricStencilLights( "r_volumetricStencilLights", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"volumetric lighting for lights drawn with stencil shadows, which have no shadow map to sample: 0 add no scattering, 1 scatter unshadowed (beams pass through their casters)", 0, 1, idCmdSystem::ArgCompletion_Integer<0,1> );
idCVar r_volumetricMaxLights( "r_volumetricMaxLights", "32", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"volumetric lighting: most lights that scatter in one view, prioritized by shadow casters and prominence (0 = no limit)", 0, 256 );
idCVar r_volumetricSubviews( "r_volumetricSubviews", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"volumetric lighting in mirrors, remote cameras and other subviews" );
idCVar r_volumetricLightLimit( "r_volumetricLightLimit", "0.25", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: the brightest one light's haze gets along a view ray, as a multiple of the light's own colour, approached smoothly (0 = no limit)", 0.0f, 8.0f );
idCVar r_volumetricFillLimit( "r_volumetricFillLimit", "0.02", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: r_volumetricLightLimit for lights authored to cast no shadows, the fill lights that stand in for bounced light: they have no shafts to show and only lift the whole room (0 = no limit)", 0.0f, 8.0f );
idCVar r_volumetricTotalLimit( "r_volumetricTotalLimit", "0.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: soft per-channel ceiling on combined haze from all overlapping lights at composite, keeping busy rooms from washing out (0 = no limit)", 0.0f, 8.0f );
idCVar r_volumetricFogVolumes( "r_volumetricFogVolumes", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"volumetric lighting: fog lights thicken the medium, so lights glow and cast shafts inside the map's fog volumes" );
idCVar r_volumetricFogIntensity( "r_volumetricFogIntensity", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"volumetric lighting: light scattered in a fog volume as a multiple of the fog's density (1 scatters all the light the fog's colour allows)", 0.0f, 8.0f );
idCVar r_volumetricDebug( "r_volumetricDebug", "0", CVAR_RENDERER | CVAR_INTEGER,
	"volumetric lighting: 1 show the in-scattered light alone over black, 2 the same with every scattering light unshadowed (the reference its shadow maps are judged against)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );

// The cvar defaults, which a non-finite value falls back to. Keep each equal to
// its cvar's default string; the froxel pair is defined in TemporalPresentation.cpp.
// tools/tests/renderer_advanced_lighting.py checks them.
static const float VOLUMETRIC_DEFAULT_DENSITY = 0.00006f;		// r_froxelVolumetricDensity
static const float VOLUMETRIC_DEFAULT_MAX_DISTANCE = 2048.0f;	// r_froxelVolumetricMaxDistance
static const float VOLUMETRIC_DEFAULT_INTENSITY = 24.0f;		// r_volumetricIntensity
static const float VOLUMETRIC_DEFAULT_ANISOTROPY = 0.52f;		// r_volumetricAnisotropy
static const float VOLUMETRIC_DEFAULT_SUN_INTENSITY = 0.24f;	// r_volumetricSunIntensity
static const float VOLUMETRIC_DEFAULT_LIGHT_LIMIT = 0.25f;		// r_volumetricLightLimit
static const float VOLUMETRIC_DEFAULT_FILL_LIMIT = 0.02f;		// r_volumetricFillLimit
static const float VOLUMETRIC_DEFAULT_TOTAL_LIMIT = 0.35f;		// r_volumetricTotalLimit
static const float VOLUMETRIC_DEFAULT_FOG_INTENSITY = 1.0f;	// r_volumetricFogIntensity

static volumetricViewStats_t	rg_volumetricStats[2];
static const char *		rg_volumetricStatsBackend[2] = { "", "" };
static int			rg_volumetricTargetAllocations = 0;

bool R_Volumetric_Requested() {
	return r_rendererModernQuality.GetBool() && r_rendererFroxelVolumetrics.GetBool();
}

static float R_Volumetric_ClampFinite( float value, float minimum, float maximum, float fallback ) {
	if ( !std::isfinite( value ) ) {
		value = fallback;
	}
	return value < minimum ? minimum : ( value > maximum ? maximum : value );
}

void R_Volumetric_BuildViewSettings( const viewDef_t *view, const char *backendDecline,
		volumetricViewSettings_t &settings ) {
	memset( &settings, 0, sizeof( settings ) );
	settings.declineReason = "";
	settings.requested = R_Volumetric_Requested();
	if ( !settings.requested ) {
		settings.declineReason = "off";
		return;
	}
	if ( view == NULL || view->viewLights == NULL || view->viewEntitys == NULL ) {
		settings.declineReason = "no-3d-view";
		return;
	}
	if ( view->isSubview && !r_volumetricSubviews.GetBool() ) {
		settings.declineReason = "subview";
		return;
	}
	if ( r_skipInteractions.GetBool() ) {
		settings.declineReason = "interactions-skipped";
		return;
	}
	if ( backendDecline != NULL && backendDecline[0] != '\0' ) {
		settings.declineReason = backendDecline;
		return;
	}
	settings.extinction = R_Volumetric_ClampFinite( r_froxelVolumetricDensity.GetFloat(), 0.00001f, 0.01f, VOLUMETRIC_DEFAULT_DENSITY );
	settings.scattering = settings.extinction
		* R_Volumetric_ClampFinite( r_volumetricIntensity.GetFloat(), 0.0f, 64.0f, VOLUMETRIC_DEFAULT_INTENSITY );
	settings.anisotropy = R_Volumetric_ClampFinite( r_volumetricAnisotropy.GetFloat(), 0.0f, 0.9f, VOLUMETRIC_DEFAULT_ANISOTROPY );
	settings.maxDistance = R_Volumetric_ClampFinite( r_froxelVolumetricMaxDistance.GetFloat(), 64.0f, 8192.0f, VOLUMETRIC_DEFAULT_MAX_DISTANCE );
	settings.steps = idMath::ClampInt( 4, VOLUMETRIC_MAX_STEPS, r_froxelVolumetricSlices.GetInteger() );
	settings.resolutionDivisor = r_volumetricResolution.GetInteger() >= 2 ? 2 : 1;
	settings.stencilPolicy = idMath::ClampInt( 0, 1, r_volumetricStencilLights.GetInteger() );
	settings.maxLights = Max( 0, r_volumetricMaxLights.GetInteger() );
	settings.debug = idMath::ClampInt( 0, 2, r_volumetricDebug.GetInteger() );
	settings.lightLimit = R_Volumetric_ClampFinite( r_volumetricLightLimit.GetFloat(), 0.0f, 8.0f, VOLUMETRIC_DEFAULT_LIGHT_LIMIT );
	settings.fillLimit = R_Volumetric_ClampFinite( r_volumetricFillLimit.GetFloat(), 0.0f, 8.0f, VOLUMETRIC_DEFAULT_FILL_LIMIT );
	settings.totalLimit = R_Volumetric_ClampFinite( r_volumetricTotalLimit.GetFloat(), 0.0f, 8.0f, VOLUMETRIC_DEFAULT_TOTAL_LIMIT );
	settings.fogIntensity = R_Volumetric_ClampFinite( r_volumetricFogIntensity.GetFloat(), 0.0f, 8.0f, VOLUMETRIC_DEFAULT_FOG_INTENSITY );
	// An x-ray subview draws no fog, and r_skipFogLights none anywhere.
	settings.fogVolumes = r_volumetricFogVolumes.GetBool() && settings.fogIntensity > 0.0f
		&& !r_skipFogLights.GetBool() && !view->isXraySubview;
	// Under temporal AA the march start turns through four offsets, so the
	// history averages four times the steps; without it the pattern holds
	// still and the composite filter takes the dither out.
	settings.noiseOffset = view->temporalJitterEnabled
		? 0.25f * static_cast<float>( tr.frameCount & 3 ) : 0.0f;
	settings.active = true;
}

bool R_Volumetric_ViewTransforms( const viewDef_t *view, float clipToWorld[16], float eye[4], float forward[4],
		float depthRow[4], float rayScale[4] ) {
	if ( view == NULL ) {
		return false;
	}
	// The depth buffer holds the view drawn with exactly this projection,
	// temporal jitter included.
	float modelViewProjection[16];
	myGlMultMatrix( view->worldSpace.modelViewMatrix, view->projectionMatrix, modelViewProjection );
	idMat4 inverse;
	memcpy( inverse.ToFloatPtr(), modelViewProjection, sizeof( modelViewProjection ) );
	// Inverting the array read row-major inverts the column-major matrix too.
	if ( !inverse.InverseSelf() ) {
		return false;
	}
	memcpy( clipToWorld, inverse.ToFloatPtr(), 16 * sizeof( float ) );

	// Fast exact eye-space depth reconstruction for the composite bilateral
	// filter: works identically for standard, TAA-jittered, VR asymmetric and
	// oblique mirror near-plane projections.
	idMat4 invProj;
	memcpy( invProj.ToFloatPtr(), view->projectionMatrix, 16 * sizeof( float ) );
	if ( !invProj.InverseSelf() ) {
		return false;
	}
	const float *ip = invProj.ToFloatPtr();
	const float zScale = idMath::Fabs( ip[14] ) > 1.0e-6f ? ( -1.0f / ip[14] ) : 1.0f;
	depthRow[0] = ip[3] * zScale;
	depthRow[1] = ip[7] * zScale;
	depthRow[2] = ip[11] * zScale;
	depthRow[3] = ip[15] * zScale;
	rayScale[0] = ip[0];
	rayScale[1] = ip[12];
	rayScale[2] = ip[5];
	rayScale[3] = ip[13];

	const idVec3 &origin = view->renderView.vieworg;
	const idVec3 &axis = view->renderView.viewaxis[0];
	eye[0] = origin.x;
	eye[1] = origin.y;
	eye[2] = origin.z;
	eye[3] = 1.0f;
	forward[0] = axis.x;
	forward[1] = axis.y;
	forward[2] = axis.z;
	forward[3] = 0.0f;
	return true;
}

bool R_Volumetric_BuildLightRecord( const viewLight_t *vLight, float lightScale, float overBright,
		volumetricLightRecord_t &record ) {
	memset( &record, 0, sizeof( record ) );
	if ( vLight == NULL || vLight->lightShader == NULL || vLight->shaderRegisters == NULL ) {
		return false;
	}
	const idMaterial *lightShader = vLight->lightShader;
	if ( lightShader->IsFogLight() || lightShader->IsBlendLight() || lightShader->IsAmbientLight() ) {
		return false;
	}
	const float *regs = vLight->shaderRegisters;
	const float colorScale = lightScale * overBright;
	record.hazeScale = 1.0f;
	record.fill = !lightShader->LightCastsShadows()
		|| ( vLight->lightDef != NULL && vLight->lightDef->parms.noShadows );
	const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );
	if ( classification.parallelLight || classification.globalLight || classification.distantPointLight ) {
		// A sun's beam runs the whole integration distance; a room light's
		// crosses one room. One haze would wash the outdoors out or leave
		// the corridors bare.
		record.hazeScale *= R_Volumetric_ClampFinite( r_volumetricSunIntensity.GetFloat(), 0.0f, 4.0f, VOLUMETRIC_DEFAULT_SUN_INTENSITY );
	}
	if ( record.fill ) {
		record.hazeScale *= VOLUMETRIC_FILL_HAZE_SCALE;
	}
	for ( int stageNum = 0; stageNum < lightShader->GetNumStages() && record.stageCount < VOLUMETRIC_MAX_LIGHT_STAGES; stageNum++ ) {
		const shaderStage_t *stage = lightShader->GetStage( stageNum );
		if ( stage == NULL || !regs[ stage->conditionRegister ] || stage->texture.image == NULL ) {
			continue;
		}
		float color[3];
		for ( int c = 0; c < 3; c++ ) {
			color[c] = colorScale * regs[ stage->color.registers[c] ];
			if ( !std::isfinite( color[c] ) || color[c] < 0.0f ) {
				color[c] = 0.0f;
			}
		}
		if ( color[0] + color[1] + color[2] <= 0.0001f ) {
			continue;
		}
		volumetricLightStage_t &out = record.stages[record.stageCount++];
		out.image = stage->texture.image;
		out.hasMatrix = stage->texture.hasMatrix;
		idPlane planes[3] = { vLight->lightProject[0], vLight->lightProject[1], vLight->lightProject[2] };
		if ( stage->texture.hasMatrix ) {
			// The texture matrix multiplies the S, T and Q texgen exactly as the
			// interactions bake it (RB_BakeTextureMatrixIntoTexgen).
			float m[16];
			RB_GetShaderTextureMatrix( regs, &stage->texture, m );
			const idPlane s = planes[0];
			const idPlane t = planes[1];
			const idPlane q = planes[2];
			for ( int i = 0; i < 4; i++ ) {
				planes[0][i] = s[i] * m[0] + t[i] * m[4] + q[i] * m[12];
				planes[1][i] = s[i] * m[1] + t[i] * m[5] + q[i] * m[13];
			}
		}
		for ( int i = 0; i < 4; i++ ) {
			out.projectS[i] = planes[0][i];
			out.projectT[i] = planes[1][i];
			out.projectQ[i] = planes[2][i];
			out.falloff[i] = vLight->lightProject[3][i];
		}
		out.color[0] = color[0];
		out.color[1] = color[1];
		out.color[2] = color[2];
		out.color[3] = 1.0f;
	}
	if ( record.stageCount == 0 ) {
		return false;
	}
	record.falloffImage = vLight->falloffImage;
	if ( vLight->parallel ) {
		// Parallel light: store exact unit direction toward the source so
		// large world coordinates never distort the phase angle.
		idVec3 dir;
		if ( vLight->lightDef != NULL ) {
			dir = vLight->globalLightOrigin - vLight->lightDef->parms.origin;
		} else {
			dir = vLight->globalLightOrigin;
		}
		if ( dir.LengthSqr() > 1.0e-6f ) {
			dir.Normalize();
		} else {
			dir.Set( 0.0f, 0.0f, 1.0f );
		}
		record.origin[0] = dir.x;
		record.origin[1] = dir.y;
		record.origin[2] = dir.z;
		record.origin[3] = 0.0f;
	} else {
		record.origin[0] = vLight->globalLightOrigin.x;
		record.origin[1] = vLight->globalLightOrigin.y;
		record.origin[2] = vLight->globalLightOrigin.z;
		record.origin[3] = 1.0f;
	}
	idBounds bounds;
	bounds.Clear();
	if ( vLight->frustumTris != NULL ) {
		bounds = vLight->frustumTris->bounds;
	}
	if ( bounds.IsCleared() ) {
		bounds[0].Set( -1.0e6f, -1.0e6f, -1.0e6f );
		bounds[1].Set( 1.0e6f, 1.0e6f, 1.0e6f );
	}
	for ( int i = 0; i < 3; i++ ) {
		record.boundsMin[i] = bounds[0][i];
		record.boundsMax[i] = bounds[1][i];
	}
	return true;
}

static float R_Volumetric_DistanceToBounds( const idVec3 &point, const float boundsMin[4], const float boundsMax[4] ) {
	float distanceSquared = 0.0f;
	for ( int i = 0; i < 3; i++ ) {
		const float below = boundsMin[i] - point[i];
		const float above = point[i] - boundsMax[i];
		const float outside = Max( 0.0f, Max( below, above ) );
		distanceSquared += outside * outside;
	}
	return idMath::Sqrt( distanceSquared );
}

float R_Volumetric_LightPriority( const viewDef_t *view, const viewLight_t *vLight,
		const volumetricLightRecord_t &record, volumetricShadowKind_t shadow ) {
	float base = 1.5f;
	if ( record.origin[3] < 0.5f ) {
		base = 6.0f;
	} else if ( shadow != VOLUMETRIC_SHADOW_NONE ) {
		base = 4.0f;
	} else if ( record.fill ) {
		base = 0.5f;
	}
	float brightness = 0.0f;
	for ( int i = 0; i < record.stageCount; i++ ) {
		const float *c = record.stages[i].color;
		brightness = Max( brightness, Max( c[0], Max( c[1], c[2] ) ) );
	}
	brightness = idMath::ClampFloat( 0.1f, 4.0f, brightness );
	float screenFraction = 0.25f;
	float proximity = 1.0f;
	if ( view != NULL && vLight != NULL ) {
		const float viewArea = static_cast<float>( Max( 1, ( view->viewport.x2 - view->viewport.x1 + 1 )
			* ( view->viewport.y2 - view->viewport.y1 + 1 ) ) );
		const float rectArea = static_cast<float>( Max( 1, ( vLight->scissorRect.x2 - vLight->scissorRect.x1 + 1 )
			* ( vLight->scissorRect.y2 - vLight->scissorRect.y1 + 1 ) ) );
		screenFraction = idMath::ClampFloat( 0.01f, 1.0f, rectArea / viewArea );
		const float dist = R_Volumetric_DistanceToBounds( view->renderView.vieworg, record.boundsMin, record.boundsMax );
		proximity = 1.0f / ( 1.0f + dist * ( 1.0f / 512.0f ) );
	}
	return base * brightness * ( 0.25f + screenFraction ) * proximity;
}

volumetricLightOutcome_t R_Volumetric_ClassifyLight( const volumetricViewSettings_t &settings,
		const viewDef_t *view, const volumetricLightRecord_t &record,
		volumetricShadowKind_t shadow, bool stencilShadowed, bool mapExpected, int budgetUsed ) {
	if ( record.stageCount <= 0 ) {
		return VOLUMETRIC_LIGHT_SKIPPED_NO_STAGE;
	}
	if ( view != NULL ) {
		// The march stops at maxDistance from the eye: a light volume wholly
		// past it adds nothing.
		const idVec3 &eye = view->renderView.vieworg;
		float distanceSquared = 0.0f;
		for ( int i = 0; i < 3; i++ ) {
			const float below = record.boundsMin[i] - eye[i];
			const float above = eye[i] - record.boundsMax[i];
			const float outside = Max( 0.0f, Max( below, above ) );
			distanceSquared += outside * outside;
		}
		if ( distanceSquared > settings.maxDistance * settings.maxDistance ) {
			return VOLUMETRIC_LIGHT_SKIPPED_DISTANCE;
		}
	}
	volumetricLightOutcome_t outcome;
	if ( shadow != VOLUMETRIC_SHADOW_NONE ) {
		outcome = VOLUMETRIC_LIGHT_SHADOW_MAPPED;
	} else if ( mapExpected ) {
		// It should have had a map and has none this view: unshadowed beams
		// would cross the very casters its interactions are shadowed by.
		return VOLUMETRIC_LIGHT_SKIPPED_NO_MAP;
	} else if ( stencilShadowed ) {
		if ( settings.stencilPolicy == 0 ) {
			return VOLUMETRIC_LIGHT_SKIPPED_STENCIL;
		}
		outcome = VOLUMETRIC_LIGHT_STENCIL_UNSHADOWED;
	} else {
		outcome = VOLUMETRIC_LIGHT_UNSHADOWED;
	}
	if ( settings.maxLights > 0 && budgetUsed >= settings.maxLights ) {
		return VOLUMETRIC_LIGHT_SKIPPED_BUDGET;
	}
	return outcome;
}

void R_Volumetric_FillProjectedShadow( const shadowMapProjectedLightState_t &state,
		const float composedRects[][4], volumetricShadowParams_t &params ) {
	params.kind = VOLUMETRIC_SHADOW_PROJECTED;
	params.cascadeCount = idMath::ClampInt( 1, VOLUMETRIC_MAX_CASCADES,
		Min( state.cascadeCount, SHADOWMAP_PROJECTED_MAX_CASCADES ) );
	float texelDepthSteps[SHADOWMAP_PROJECTED_MAX_CASCADES];
	R_ShadowMapProjectedTexelDepthSteps( state, texelDepthSteps );
	for ( int c = 0; c < params.cascadeCount; c++ ) {
		for ( int r = 0; r < 4; r++ ) {
			for ( int i = 0; i < 4; i++ ) {
				params.rows[c][r][i] = state.clipPlanes[c][r][i];
			}
		}
		for ( int i = 0; i < 4; i++ ) {
			params.atlasRects[c][i] = composedRects[c][i];
		}
		params.splitDepths[c] = state.splitDepths[c];
		// The receivers' flat-surface bias plus two texel depth steps, so the
		// medium just in front of a lit wall does not shadow itself.
		params.depthBias[c] = Max( 0.0f, r_shadowMapBias.GetFloat() ) * state.biasScale[c]
			+ Max( state.texelDepthBias[c], 0.0f )
			+ 2.0f * Max( texelDepthSteps[c], 0.0f );
	}
}

/*
==================
R_Volumetric_CollectFogVolumes

A fog light is a volume of thicker air defined by its six frustum planes
(lightProject[0..3] and fogPlane). The classic pass fogs a surface by
1 - exp( -4.7 d / fogDistance ) of its distance d (R_FogImage), so the
volume's extinction is 4.7 over the fog distance. The fog colour is what the
fog looks like lit by the room; its hue is the albedo of the light scattered
in it, and black fog, which maps use to hide the distance, absorbs. When more
than VOLUMETRIC_MAX_FOG_VOLUMES are visible, the closest and largest on screen
within maxDistance are kept.
==================
*/
int R_Volumetric_CollectFogVolumes( const viewDef_t *view, const volumetricViewSettings_t &settings,
		volumetricFogVolume_t *volumes, int &dark ) {
	dark = 0;
	if ( view == NULL || !settings.active || !settings.fogVolumes ) {
		return 0;
	}
	float scores[VOLUMETRIC_MAX_FOG_VOLUMES];
	int count = 0;
	const float viewArea = static_cast<float>( Max( 1, ( view->viewport.x2 - view->viewport.x1 + 1 )
		* ( view->viewport.y2 - view->viewport.y1 + 1 ) ) );
	const idVec3 &eye = view->renderView.vieworg;
	for ( const viewLight_t *vLight = view->viewLights; vLight != NULL; vLight = vLight->next ) {
		const idMaterial *lightShader = vLight->lightShader;
		if ( lightShader == NULL || !lightShader->IsFogLight() || lightShader->GetNumStages() < 1
				|| vLight->shaderRegisters == NULL || vLight->frustumTris == NULL
				|| vLight->scissorRect.IsEmpty() ) {
			continue;
		}
		// as RB_FogPass: stage 0 carries the colour and, in alpha, the distance
		const shaderStage_t *stage = lightShader->GetStage( 0 );
		const float *regs = vLight->shaderRegisters;
		float color[3];
		float brightest = 0.0f;
		for ( int c = 0; c < 3; c++ ) {
			color[c] = regs[ stage->color.registers[c] ];
			if ( !std::isfinite( color[c] ) || color[c] < 0.0f ) {
				color[c] = 0.0f;
			}
			brightest = Max( brightest, color[c] );
		}
		if ( brightest < 0.004f ) {
			dark++;
			continue;
		}
		const idBounds &bounds = vLight->frustumTris->bounds;
		if ( bounds.IsCleared() ) {
			continue;
		}
		float boundsMin[4] = { bounds[0][0], bounds[0][1], bounds[0][2], 0.0f };
		float boundsMax[4] = { bounds[1][0], bounds[1][1], bounds[1][2], 0.0f };
		const float dist = R_Volumetric_DistanceToBounds( eye, boundsMin, boundsMax );
		if ( dist > settings.maxDistance ) {
			continue;
		}
		float distance = regs[ stage->color.registers[3] ];
		if ( !std::isfinite( distance ) || distance <= 1.0f ) {
			distance = DEFAULT_FOG_DISTANCE;
		}
		const float rectArea = static_cast<float>( Max( 1, ( vLight->scissorRect.x2 - vLight->scissorRect.x1 + 1 )
			* ( vLight->scissorRect.y2 - vLight->scissorRect.y1 + 1 ) ) );
		const float score = ( rectArea / viewArea ) / ( 1.0f + dist * ( 1.0f / 512.0f ) );
		int slot = count;
		if ( count >= VOLUMETRIC_MAX_FOG_VOLUMES ) {
			int worst = 0;
			for ( int i = 1; i < VOLUMETRIC_MAX_FOG_VOLUMES; i++ ) {
				if ( scores[i] < scores[worst] ) {
					worst = i;
				}
			}
			if ( score <= scores[worst] ) {
				continue;
			}
			slot = worst;
		} else {
			count++;
		}
		scores[slot] = score;
		volumetricFogVolume_t &fog = volumes[slot];
		memset( &fog, 0, sizeof( fog ) );
		for ( int i = 0; i < 3; i++ ) {
			fog.boundsMin[i] = bounds[0][i];
			fog.boundsMax[i] = bounds[1][i];
			// the hue at full strength, dimmed by the root of the brightness:
			// a dim fog still shows a lamp held in it
			fog.albedo[i] = Min( 1.0f, color[i] / idMath::Sqrt( brightest ) );
		}
		fog.albedo[3] = 1.0f;
		for ( int i = 0; i < 4; i++ ) {
			fog.projectS[i] = vLight->lightProject[0][i];
			fog.projectT[i] = vLight->lightProject[1][i];
			fog.projectQ[i] = vLight->lightProject[2][i];
			fog.falloff[i] = vLight->lightProject[3][i];
			fog.fogPlane[i] = vLight->fogPlane[i];
		}
		const idVec3 aabbSize = bounds[1] - bounds[0];
		const bool isBox = vLight->pointLight && vLight->lightProject[2].Normal().LengthSqr() < 1.0e-8f;
		const float spanS = isBox && vLight->lightProject[0].Normal().Length() > 1.0e-6f
			? ( 1.0f / vLight->lightProject[0].Normal().Length() ) : Max( 1.0f, aabbSize.x );
		const float spanT = isBox && vLight->lightProject[1].Normal().Length() > 1.0e-6f
			? ( 1.0f / vLight->lightProject[1].Normal().Length() ) : Max( 1.0f, aabbSize.y );
		const float spanF = vLight->lightProject[3].Normal().Length() > 1.0e-6f
			? ( 1.0f / vLight->lightProject[3].Normal().Length() ) : Max( 1.0f, aabbSize.z );
		const float fadeS = Min( 0.08f, 12.0f / Max( 1.0f, spanS ) );
		const float fadeT = Min( 0.08f, 12.0f / Max( 1.0f, spanT ) );
		const float fadeF = Min( 0.08f, 12.0f / Max( 1.0f, spanF ) );
		const float fogHeight = idMath::Fabs( vLight->fogPlane[0] ) * aabbSize.x
			+ idMath::Fabs( vLight->fogPlane[1] ) * aabbSize.y
			+ idMath::Fabs( vLight->fogPlane[2] ) * aabbSize.z;
		const float topFadeDist = idMath::ClampFloat( 4.0f, 16.0f, 0.08f * Max( 1.0f, fogHeight ) );
		fog.edgeFadeInv[0] = 1.0f / Max( 0.004f, fadeS );
		fog.edgeFadeInv[1] = 1.0f / Max( 0.004f, fadeT );
		fog.edgeFadeInv[2] = 1.0f / Max( 0.004f, fadeF );
		fog.edgeFadeInv[3] = 1.0f / topFadeDist;
		fog.extinction = VOLUMETRIC_FOG_OPTICAL_DEPTH / distance;
		fog.scissor[0] = vLight->scissorRect.x1;
		fog.scissor[1] = vLight->scissorRect.y1;
		fog.scissor[2] = vLight->scissorRect.x2;
		fog.scissor[3] = vLight->scissorRect.y2;
	}
	return count;
}

bool R_Volumetric_FogPass( const volumetricViewSettings_t &settings,
		const volumetricLightRecord_t &record, const int lightScissor[4],
		const volumetricFogVolume_t &fog, float boundsMin[4], float boundsMax[4],
		int scissor[4], float colorScale[4] ) {
	if ( settings.fogIntensity <= 0.0f ) {
		return false;
	}
	for ( int i = 0; i < 3; i++ ) {
		boundsMin[i] = Max( record.boundsMin[i], fog.boundsMin[i] );
		boundsMax[i] = Min( record.boundsMax[i], fog.boundsMax[i] );
		if ( boundsMax[i] <= boundsMin[i] ) {
			return false;
		}
	}
	boundsMin[3] = 0.0f;
	boundsMax[3] = 0.0f;
	scissor[0] = Max( lightScissor[0], fog.scissor[0] );
	scissor[1] = Max( lightScissor[1], fog.scissor[1] );
	scissor[2] = Min( lightScissor[2], fog.scissor[2] );
	scissor[3] = Min( lightScissor[3], fog.scissor[3] );
	if ( scissor[2] < scissor[0] || scissor[3] < scissor[1] ) {
		return false;
	}
	for ( int i = 0; i < 3; i++ ) {
		colorScale[i] = fog.albedo[i] * settings.fogIntensity;
	}
	colorScale[3] = 1.0f;
	return true;
}

bool R_Volumetric_OutcomeScatters( volumetricLightOutcome_t outcome ) {
	return outcome == VOLUMETRIC_LIGHT_SHADOW_MAPPED
		|| outcome == VOLUMETRIC_LIGHT_UNSHADOWED
		|| outcome == VOLUMETRIC_LIGHT_STENCIL_UNSHADOWED;
}

void R_Volumetric_TargetExtent( const volumetricViewSettings_t &settings,
		int sceneWidth, int sceneHeight, int &width, int &height ) {
	const int divisor = Max( 1, settings.resolutionDivisor );
	width = Max( 1, ( sceneWidth + divisor - 1 ) / divisor );
	height = Max( 1, ( sceneHeight + divisor - 1 ) / divisor );
}

int R_Volumetric_ChooseTargetSlot( volumetricTargetPool_t &pool, int sceneWidth, int sceneHeight, int divisor ) {
	int slot = -1;
	for ( int i = 0; i < VOLUMETRIC_TARGET_SLOTS; i++ ) {
		if ( pool.lastUse[i] != 0 && pool.sceneWidth[i] == sceneWidth && pool.sceneHeight[i] == sceneHeight
				&& pool.divisor[i] == divisor ) {
			slot = i;
			break;
		}
	}
	if ( slot < 0 ) {
		slot = 0;
		for ( int i = 1; i < VOLUMETRIC_TARGET_SLOTS; i++ ) {
			if ( pool.lastUse[i] < pool.lastUse[slot] ) {
				slot = i;
			}
		}
		pool.sceneWidth[slot] = sceneWidth;
		pool.sceneHeight[slot] = sceneHeight;
		pool.divisor[slot] = divisor;
	}
	pool.lastUse[slot] = ++pool.clock;
	return slot;
}

void R_Volumetric_PackViewParams( const volumetricViewSettings_t &settings,
		float params0[4], float params1[4] ) {
	params0[0] = settings.extinction;
	params0[1] = settings.scattering;
	params0[2] = settings.anisotropy;
	params0[3] = settings.maxDistance;
	params1[0] = static_cast<float>( settings.steps );
	params1[1] = settings.noiseOffset;
	params1[2] = settings.debug != 0 ? 1.0f : 0.0f;
	params1[3] = static_cast<float>( settings.resolutionDivisor );
}

void R_Volumetric_PackMediumParams( const volumetricViewSettings_t &settings,
		const volumetricLightRecord_t &record, const volumetricFogVolume_t *fog,
		float params0[4], float params2[4] ) {
	if ( fog != NULL ) {
		params0[1] = fog->extinction;
		// Fog volumes bound their own patch, so fill lights inside a fog volume
		// take the light limit; divide out fogIntensity so the cap bounds the
		// share after the stage colour scale.
		const float limit = settings.lightLimit;
		params2[0] = limit > 0.0f ? ( limit / Max( 1.0e-4f, settings.fogIntensity ) ) : 0.0f;
	} else {
		params0[1] = settings.scattering * record.hazeScale;
		params2[0] = record.fill ? settings.fillLimit : settings.lightLimit;
	}
	params2[1] = settings.totalLimit;
	params2[2] = 0.0f;
	params2[3] = 0.0f;
}

void R_Volumetric_BeginViewStats( volumetricViewStats_t &stats, const volumetricViewSettings_t &settings,
		const viewDef_t *view ) {
	memset( &stats, 0, sizeof( stats ) );
	stats.frame = tr.frameCount;
	stats.subview = view != NULL && view->isSubview;
	stats.declineReason = settings.declineReason;
}

void R_Volumetric_CountOutcome( volumetricViewStats_t &stats, volumetricLightOutcome_t outcome ) {
	if ( outcome >= 0 && outcome < VOLUMETRIC_LIGHT_OUTCOME_COUNT ) {
		stats.outcomes[outcome]++;
	}
	stats.lights++;
}

void R_Volumetric_CountScattered( volumetricViewStats_t &stats, volumetricLightOutcome_t outcome,
		const volumetricLightRecord_t &record ) {
	R_Volumetric_CountOutcome( stats, outcome );
	if ( record.fill ) {
		stats.fillLights++;
	}
}

void R_Volumetric_PublishViewStats( const char *backend, const volumetricViewStats_t &stats ) {
	if ( !stats.composited && stats.declineReason != NULL && idStr::Cmp( stats.declineReason, "no-3d-view" ) == 0 ) {
		// GUI and other 2D views have no lights to scatter; they say nothing.
		return;
	}
	const int slot = ( backend != NULL && idStr::Icmp( backend, "Vulkan" ) == 0 ) ? 1 : 0;
	// A frame's first view replaces the record; its later views add to it.
	volumetricViewStats_t &record = rg_volumetricStats[slot];
	const int composited = stats.composited ? 1 : 0;
	const int subview = stats.composited && stats.subview ? 1 : 0;
	if ( record.frame != stats.frame ) {
		record = stats;
		record.views = composited;
		record.subviews = subview;
		record.viewsDeclined = 1 - composited;
	} else {
		record.views += composited;
		record.subviews += subview;
		record.viewsDeclined += 1 - composited;
		record.lights += stats.lights;
		record.passes += stats.passes;
		record.fillLights += stats.fillLights;
		record.fogVolumes += stats.fogVolumes;
		record.fogVolumesDark += stats.fogVolumesDark;
		record.fogPasses += stats.fogPasses;
		record.fogComposited = record.fogComposited || stats.fogComposited;
		for ( int i = 0; i < VOLUMETRIC_LIGHT_OUTCOME_COUNT; i++ ) {
			record.outcomes[i] += stats.outcomes[i];
		}
		record.composited = record.composited || stats.composited;
		if ( stats.width * stats.height > record.width * record.height ) {
			record.width = stats.width;
			record.height = stats.height;
		}
		if ( record.declineReason == NULL || record.declineReason[0] == '\0' ) {
			record.declineReason = stats.declineReason;
		}
	}
	rg_volumetricStatsBackend[slot] = slot == 1 ? "Vulkan" : "OpenGL";
}

void R_Volumetric_NoteTargetAllocation() {
	rg_volumetricTargetAllocations++;
}

const char *R_Volumetric_OutcomeName( volumetricLightOutcome_t outcome ) {
	switch ( outcome ) {
	case VOLUMETRIC_LIGHT_SHADOW_MAPPED: return "shadowMapped";
	case VOLUMETRIC_LIGHT_UNSHADOWED: return "unshadowed";
	case VOLUMETRIC_LIGHT_STENCIL_UNSHADOWED: return "stencilUnshadowed";
	case VOLUMETRIC_LIGHT_SKIPPED_STENCIL: return "skippedStencil";
	case VOLUMETRIC_LIGHT_SKIPPED_NO_MAP: return "skippedNoMap";
	case VOLUMETRIC_LIGHT_SKIPPED_DISTANCE: return "skippedDistance";
	case VOLUMETRIC_LIGHT_SKIPPED_BUDGET: return "skippedBudget";
	case VOLUMETRIC_LIGHT_SKIPPED_NO_STAGE: return "skippedNoStage";
	case VOLUMETRIC_LIGHT_SKIPPED_FAILED: return "skippedFailed";
	default: return "unknown";
	}
}

void R_Volumetric_PrintStatus() {
	R_RenderThread_Sync( "volumetric status" );
	const bool requested = R_Volumetric_Requested();
	common->Printf( "Volumetric lighting: requested=%d leaf=%d master=%d density=%.6f intensity=%.2f sun=%.2f anisotropy=%.2f distance=%.0f steps=%d resolution=1/%d stencilLights=%d maxLights=%d subviews=%d lightLimit=%.2f fillLimit=%.2f totalLimit=%.2f fogVolumes=%d fogIntensity=%.2f targetAllocations=%d\n",
		requested ? 1 : 0, r_rendererFroxelVolumetrics.GetBool() ? 1 : 0, r_rendererModernQuality.GetBool() ? 1 : 0,
		r_froxelVolumetricDensity.GetFloat(), r_volumetricIntensity.GetFloat(), r_volumetricSunIntensity.GetFloat(), r_volumetricAnisotropy.GetFloat(),
		r_froxelVolumetricMaxDistance.GetFloat(), idMath::ClampInt( 4, VOLUMETRIC_MAX_STEPS, r_froxelVolumetricSlices.GetInteger() ),
		r_volumetricResolution.GetInteger() >= 2 ? 2 : 1, r_volumetricStencilLights.GetInteger(),
		r_volumetricMaxLights.GetInteger(), r_volumetricSubviews.GetBool() ? 1 : 0,
		r_volumetricLightLimit.GetFloat(), r_volumetricFillLimit.GetFloat(), r_volumetricTotalLimit.GetFloat(),
		r_volumetricFogVolumes.GetBool() ? 1 : 0, r_volumetricFogIntensity.GetFloat(),
		rg_volumetricTargetAllocations );
	for ( int slot = 0; slot < 2; slot++ ) {
		const volumetricViewStats_t &stats = rg_volumetricStats[slot];
		if ( rg_volumetricStatsBackend[slot][0] == '\0' ) {
			continue;
		}
		const int age = tr.frameCount - stats.frame;
		common->Printf( "Volumetric lighting %s: effective=%d frame=%d age=%d views=%d subviews=%d viewsDeclined=%d target=%dx%d lights=%d passes=%d fillLights=%d fogVolumes=%d fogVolumesDark=%d fogPasses=%d fogEffective=%d decline=%s",
			rg_volumetricStatsBackend[slot], stats.composited ? 1 : 0, stats.frame, age, stats.views,
			stats.subviews, stats.viewsDeclined,
			stats.width, stats.height, stats.lights, stats.passes, stats.fillLights,
			stats.fogVolumes, stats.fogVolumesDark, stats.fogPasses, stats.fogComposited ? 1 : 0,
			stats.declineReason != NULL && stats.declineReason[0] != '\0' ? stats.declineReason : "none" );
		for ( int i = 0; i < VOLUMETRIC_LIGHT_OUTCOME_COUNT; i++ ) {
			common->Printf( " %s=%d", R_Volumetric_OutcomeName( static_cast<volumetricLightOutcome_t>( i ) ), stats.outcomes[i] );
		}
		common->Printf( "\n" );
	}
}

unsigned int R_Volumetric_ConfigSignature() {
	if ( !R_Volumetric_Requested() ) {
		return 0u;
	}
	unsigned int hash = 2166136261u;
	const float values[] = {
		r_froxelVolumetricDensity.GetFloat(), r_volumetricIntensity.GetFloat(),
		r_volumetricAnisotropy.GetFloat(), r_froxelVolumetricMaxDistance.GetFloat(),
		r_volumetricSunIntensity.GetFloat(), r_volumetricLightLimit.GetFloat(),
		r_volumetricFillLimit.GetFloat(), r_volumetricTotalLimit.GetFloat(),
		r_volumetricFogVolumes.GetBool() ? 1.0f : 0.0f, r_volumetricFogIntensity.GetFloat(),
		static_cast<float>( r_froxelVolumetricSlices.GetInteger() ),
		static_cast<float>( r_volumetricResolution.GetInteger() ),
		static_cast<float>( r_volumetricStencilLights.GetInteger() ),
		static_cast<float>( r_volumetricMaxLights.GetInteger() ),
		r_volumetricSubviews.GetBool() ? 1.0f : 0.0f, static_cast<float>( r_volumetricDebug.GetInteger() )
	};
	for ( size_t i = 0; i < sizeof( values ) / sizeof( values[0] ); i++ ) {
		unsigned int bits = 0;
		memcpy( &bits, &values[i], sizeof( bits ) );
		hash = ( hash ^ bits ) * 16777619u;
	}
	return hash | 1u;
}

static void R_Volumetric_PrintStatus_f( const idCmdArgs &args ) {
	R_Volumetric_PrintStatus();
}

void R_Volumetric_RegisterCommands() {
	cmdSystem->AddCommand( "rendererVolumetricStatus", R_Volumetric_PrintStatus_f, CMD_FL_RENDERER,
		"report requested and effective volumetric lighting (REN-09) and how each light was treated" );
}
