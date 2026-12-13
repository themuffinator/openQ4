// Copyright (C) 2004 Id Software, Inc.
//

#include "tr_local.h"
#include "ShadowMapClassification.h"
#include "ShadowMapAdaptiveCore.h"

#include <cmath>

int R_ShadowMapHashFloat( const int hash, const float value ) {
	unsigned int bits = 0;
	static_assert( sizeof( bits ) == sizeof( value ), "shadow cache requires 32-bit floats" );
	// Signed zero has identical projection behavior. memcpy avoids aliasing
	// violations and float-to-int overflow for large or non-finite inputs.
	if ( value != 0.0f ) {
		memcpy( &bits, &value, sizeof( bits ) );
	}
	return static_cast<int>( ( static_cast<unsigned int>( hash ) ^ bits ) * 16777619u );
}

static shadowMapLightClass_t R_ShadowMapLightClassForViewLight( const viewLight_t *vLight ) {
	if ( vLight == NULL ) {
		return SHADOWMAP_LIGHT_PROJECTED;
	}
	if ( vLight->lightDef != NULL && vLight->lightDef->parms.globalLight ) {
		return SHADOWMAP_LIGHT_GLOBAL;
	}
	if ( vLight->parallel ) {
		return SHADOWMAP_LIGHT_PARALLEL;
	}
	if ( vLight->pointLight ) {
		return SHADOWMAP_LIGHT_POINT;
	}
	return SHADOWMAP_LIGHT_PROJECTED;
}

static bool R_ShadowMapProjectedLightIsViewScoped( const viewLight_t *vLight ) {
	if ( vLight == NULL || vLight->lightDef == NULL ) {
		return false;
	}
	const renderLight_t &parms = vLight->lightDef->parms;
	return parms.allowLightInViewID != 0 || parms.suppressLightInViewID != 0;
}

static bool R_ShadowMapProjectedLightUsesStockFlashlightShader( const viewLight_t *vLight ) {
	if ( vLight == NULL ) {
		return false;
	}

	const idMaterial *lightShader = vLight->lightShader;
	if ( lightShader == NULL && vLight->lightDef != NULL ) {
		lightShader = vLight->lightDef->lightShader;
	}
	if ( lightShader == NULL ) {
		return false;
	}

	const char *shaderName = lightShader->GetName();
	return shaderName != NULL && idStr::Icmp( shaderName, "gfx/lights/flashlight" ) == 0;
}

static bool R_ShadowMapProjectedLightNeedsAuthoredSingleProjection( const viewLight_t *vLight ) {
	return R_ShadowMapProjectedLightIsViewScoped( vLight )
		|| R_ShadowMapProjectedLightUsesStockFlashlightShader( vLight );
}

idCVar r_shadowMapDistantFarShell( "r_shadowMapDistantFarShell", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"distant point and parallel lights store every shadow caster by the stencil rule, the faces turned away from the light, and their receivers keep r_shadowMapDistantFarShellBias of the receiver bias; 0 = sealed hulls keep their near shell, the earlier face verdict and the whole bias" );
idCVar r_shadowMapDistantFarShellBias( "r_shadowMapDistantFarShellBias", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"share of the receiver depth bias, normal offset and filter-tap bias kept by the receivers of a light whose map holds only far faces (r_shadowMapDistantFarShell): a receiver that faces the light is not in such a map, and the bias only lets light through to a receiver close behind a caster", 0.0f, 1.0f );
idCVar r_shadowMapWideSources( "r_shadowMapWideSources", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"while sunlight is cascaded, a large point light whose source sits just outside one face of its radius box "
	"(the big outdoor lights) is shadowed through fitted cascades seen down that axis instead of one cube; 0 keeps the cube" );

static bool R_ShadowMapCentreDistantPointSource( const renderLight_t &parms ) {
	idVec3 direction = parms.lightCenter;
	const float distance = direction.Normalize();
	const float extent = idMath::Fabs( direction.x * parms.lightRadius.x )
		+ idMath::Fabs( direction.y * parms.lightRadius.y )
		+ idMath::Fabs( direction.z * parms.lightRadius.z );
	return std::isfinite( static_cast<double>( distance ) )
		&& std::isfinite( static_cast<double>( extent ) )
		&& distance > extent + Max( 1.0f, distance * 0.01f );
}

int R_ShadowMapWideSourceAxisFor( const renderLight_t &parms, const bool cascaded, float *sign ) {
	if ( sign != NULL ) {
		*sign = 1.0f;
	}
	if ( !cascaded || !parms.pointLight || parms.parallel
			|| R_ShadowMapCentreDistantPointSource( parms ) ) {
		return -1;
	}
	const float distance = parms.lightCenter.Length();
	if ( !std::isfinite( static_cast<double>( distance ) )
			|| distance < SHADOWMAP_WIDE_SOURCE_MIN_DISTANCE ) {
		return -1;
	}
	// the projection pads its fan by the same share
	const float pad = 1.0f + 2.0f * Max( 0.0f, r_shadowMapProjectionPad.GetFloat() );	// R_ShadowMapProjectionPad
	int bestAxis = -1;
	float bestSpread = SHADOWMAP_WIDE_SOURCE_MAX_SPREAD;
	for ( int axis = 0; axis < 3; ++axis ) {
		// how far the source stands off the face it lies outside of
		const float margin = idMath::Fabs( parms.lightCenter[axis] ) - idMath::Fabs( parms.lightRadius[axis] );
		if ( !( margin >= 1.0f ) ) {
			continue;
		}
		// the widest the box reaches sideways of the source on that face
		float lateral = 0.0f;
		for ( int other = 0; other < 3; ++other ) {
			if ( other != axis ) {
				lateral = Max( lateral, idMath::Fabs( parms.lightCenter[other] )
					+ idMath::Fabs( parms.lightRadius[other] ) );
			}
		}
		const float spread = lateral / margin * pad;
		if ( std::isfinite( static_cast<double>( spread ) ) && spread <= bestSpread ) {
			bestSpread = spread;
			bestAxis = axis;
		}
	}
	if ( bestAxis >= 0 && sign != NULL ) {
		// from the source towards the box
		*sign = parms.lightCenter[bestAxis] > 0.0f ? -1.0f : 1.0f;
	}
	return bestAxis;
}

int R_ShadowMapWideSourceAxis( const renderLight_t &parms, float *sign ) {
	const bool cascaded = r_shadowMapWideSources.GetBool()
		&& r_shadowMapCSM.GetBool() && r_shadowMapCascadeCount.GetInteger() > 1;
	return R_ShadowMapWideSourceAxisFor( parms, cascaded, sign );
}

bool R_ShadowMapUsesDistantPointProjection( const renderLight_t &parms ) {
	if ( !parms.pointLight || parms.parallel ) {
		return false;
	}
	return R_ShadowMapCentreDistantPointSource( parms )
		|| R_ShadowMapWideSourceAxis( parms, NULL ) >= 0;
}

shadowMapLightClassification_t R_ClassifyShadowMapLight( const viewLight_t *vLight ) {
	shadowMapLightClassification_t classification;
	memset( &classification, 0, sizeof( classification ) );

	classification.lightClass = R_ShadowMapLightClassForViewLight( vLight );
	// Parallel (sun) lights carry pointLight=true with a faked far-away origin;
	// radial cube-map depth saturates for them, so they route through the
	// projected machinery with a synthesized orthographic projection instead
	// (R_ShadowMapBuildParallelClipPlanes).
	classification.distantPointLight = vLight != NULL && vLight->lightDef != NULL
		&& r_shadowMapPointLights.GetBool()
		&& R_ShadowMapUsesDistantPointProjection( vLight->lightDef->parms );
	classification.pointLight = vLight != NULL && vLight->pointLight && !vLight->parallel
		&& !classification.distantPointLight;
	classification.projectedLight = !classification.pointLight;
	classification.ordinaryProjectedLight = classification.lightClass == SHADOWMAP_LIGHT_PROJECTED;
	classification.parallelLight = classification.lightClass == SHADOWMAP_LIGHT_PARALLEL;
	classification.globalLight = classification.lightClass == SHADOWMAP_LIGHT_GLOBAL;
	classification.projectedCSMGateApplies = classification.ordinaryProjectedLight;
	// Player weapon lights, including the stock flashlight projector, must keep
	// their authored projection instead of being camera-fitted into cascades.
	classification.projectedCSMEnabled = classification.projectedCSMGateApplies
		&& r_shadowMapProjectedCSM.GetBool()
		&& !R_ShadowMapProjectedLightNeedsAuthoredSingleProjection( vLight );
	classification.cascadeCount = 1;
	classification.atlasDiv = classification.pointLight ? 3 : 1;
	classification.tileCount = classification.pointLight ? 6 : 1;

	if ( vLight == NULL || classification.pointLight ) {
		return classification;
	}

	const int requestedCascadeCount = idMath::ClampInt( 1, SHADOWMAP_CLASSIFICATION_MAX_CASCADES, r_shadowMapCascadeCount.GetInteger() );
	classification.csmEnabled = r_shadowMapCSM.GetBool()
		&& requestedCascadeCount > 1
		&& ( !classification.projectedCSMGateApplies || classification.projectedCSMEnabled );

	if ( classification.csmEnabled ) {
		classification.cascadeCount = requestedCascadeCount;
		classification.atlasDiv = 2;
		classification.tileCount = requestedCascadeCount;
	}

	return classification;
}

shadowMapProjectedFilterSettings_t R_ShadowMapProjectedFilterSettings( const viewLight_t *vLight ) {
	shadowMapProjectedFilterSettings_t settings;
	memset( &settings, 0, sizeof( settings ) );

	const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );
	// A global point light still uses the independently tuned point-light cube
	// policy. This specialization covers parallel sunlight, global projectors,
	// and distant point sources fitted into the projected path.
	settings.distantSource = classification.projectedLight && vLight != NULL
		&& ( vLight->parallel || classification.globalLight || classification.distantPointLight );
	settings.filterScale = settings.distantSource
		? idMath::ClampFloat( 0.0f, 1.0f, r_shadowMapDistantFilterScale.GetFloat() )
		: 1.0f;
	settings.filterRadius = Max( 0.0f, r_shadowMapFilterRadius.GetFloat() ) * settings.filterScale;
	settings.filterTaps = idMath::ClampInt( 1, 13, r_shadowMapFilterTaps.GetInteger() );
	settings.filterMode = idMath::ClampInt( 0, 3, r_shadowMapFilterMode.GetInteger() );
	settings.pcssLightRadius = Max( 0.0f, r_shadowMapPCSSLightRadius.GetFloat() ) * settings.filterScale;
	settings.pcssMaxRadius = Max( 0.0f, r_shadowMapPCSSMaxRadius.GetFloat() ) * settings.filterScale;
	settings.effectiveFilterRadius = settings.filterRadius;
	if ( settings.filterMode == 2 ) {
		settings.effectiveFilterRadius = Max( settings.effectiveFilterRadius,
			Max( settings.pcssLightRadius, settings.pcssMaxRadius ) );
	}
	// Sunlight: rays that arrive parallel, or from a point source far outside
	// its own box. A global projector keeps the point-source rule.
	const bool sunLike = classification.projectedLight && vLight != NULL
		&& ( vLight->parallel || classification.distantPointLight );
	if ( sunLike && settings.filterMode == 2 ) {
		const float halfAngle = DEG2RAD( idMath::ClampFloat( 0.0f, 10.0f, r_shadowMapSunAngle.GetFloat() ) * 0.5f );
		settings.sunPenumbraTan = idMath::ClampFloat( 0.0f, SHADOWMAP_SUN_PENUMBRA_MAX_TAN, idMath::Tan( halfAngle ) );
	}
	return settings;
}

float R_ShadowMapPointFarDistance( const viewLight_t *vLight ) {
	if ( vLight == NULL ) {
		return 1.0f;
	}

	idVec3 adjustedRadius = vLight->lightRadius;
	if ( vLight->lightDef != NULL ) {
		const renderLight_t &parms = vLight->lightDef->parms;
		for ( int component = 0; component < 3; ++component ) {
			adjustedRadius[ component ] = parms.lightRadius[ component ]
				+ idMath::Fabs( parms.lightCenter[ component ] );
		}
	}

	const float farDistance = adjustedRadius.Length()
		* r_shadowMapPointFarScale.GetFloat();
	return std::isfinite( static_cast<double>( farDistance ) )
		? Max( farDistance, 1.0f ) : 1.0f;
}

static float R_ShadowMapNonNegativeFinite( float value ) {
	return std::isfinite( static_cast<double>( value ) ) && value > 0.0f
		? value : 0.0f;
}

shadowMapPointReceiverSettings_t R_ClampShadowMapPointReceiverSettings(
		float farDistance, int faceSize, float constantBias, float normalBias,
		float texelBiasScale, float normalOffsetScale, float maxWorldBias ) {
	shadowMapPointReceiverSettings_t settings;
	settings.constantBias = R_ShadowMapNonNegativeFinite( constantBias );
	settings.normalBias = R_ShadowMapNonNegativeFinite( normalBias );
	settings.texelBiasScale = R_ShadowMapNonNegativeFinite( texelBiasScale );
	settings.normalOffsetScale =
		R_ShadowMapNonNegativeFinite( normalOffsetScale );
	settings.worldBiasScale = 1.0f;

	const double safeFar =
		std::isfinite( static_cast<double>( farDistance ) )
			&& farDistance > 0.0f
		? static_cast<double>( farDistance ) : 1.0;
	const double safeFace = static_cast<double>( Max( 1, faceSize ) );
	const double cap = static_cast<double>(
		R_ShadowMapNonNegativeFinite( maxWorldBias ) );
	const double scalarDepthBias =
		static_cast<double>( settings.constantBias )
		+ static_cast<double>( settings.normalBias );
	const double texelDepthBias =
		( static_cast<double>( settings.texelBiasScale ) / safeFace )
		* ( 1.0 + static_cast<double>(
			SHADOWMAP_POINT_RECEIVER_MAX_SLOPE ) );
	const double depthWorldBias = safeFar
		* Max( scalarDepthBias, texelDepthBias );
	const double normalOffsetWorldBias = safeFar
		* ( 2.0 * static_cast<double>( settings.normalOffsetScale )
			/ safeFace );
	const double requestedWorldBias =
		depthWorldBias + normalOffsetWorldBias;

	if ( cap > 0.0 && requestedWorldBias > cap ) {
		settings.worldBiasScale = static_cast<float>(
			cap / requestedWorldBias );
		settings.constantBias *= settings.worldBiasScale;
		settings.normalBias *= settings.worldBiasScale;
		settings.texelBiasScale *= settings.worldBiasScale;
		settings.normalOffsetScale *= settings.worldBiasScale;
	}

	return settings;
}

shadowMapPointReceiverSettings_t R_ShadowMapPointReceiverSettings(
		float farDistance, int faceSize ) {
	return R_ClampShadowMapPointReceiverSettings(
		farDistance, faceSize,
		r_shadowMapPointBias.GetFloat(),
		r_shadowMapPointNormalBias.GetFloat(),
		r_shadowMapTexelBiasScale.GetFloat(),
		r_shadowMapNormalOffsetScale.GetFloat(),
		r_shadowMapPointMaxWorldBias.GetFloat() );
}

shadowMapPointReceiverSettings_t R_ShadowMapPointStorageAdjustedReceiverSettings(
		const shadowMapPointReceiverSettings_t &baseSettings,
		float farDistance, int faceSize, bool depthCompare,
		bool highPrecision ) {
	if ( depthCompare ) {
		return baseSettings;
	}

	// Manual color depth needs a quantization-aware constant floor. Re-run the
	// common clamp after adding it: on an enormous light one fp16 step alone can
	// exceed the configured world-space budget, and the cap deliberately wins
	// that otherwise unsatisfiable tradeoff. Keep this outside the GL backend so
	// modern receivers sampling the same color cube use identical coefficients.
	const float storageStep = highPrecision
		? 1.0f / 2048.0f : 1.0f / 65025.0f;
	return R_ClampShadowMapPointReceiverSettings(
		farDistance, faceSize,
		Max( baseSettings.constantBias, storageStep * 1.5f ),
		baseSettings.normalBias,
		baseSettings.texelBiasScale,
		baseSettings.normalOffsetScale,
		r_shadowMapPointMaxWorldBias.GetFloat() );
}

int R_ShadowMapDynamicCasterFramesFor( float frameMsec ) {
	if ( !std::isfinite( static_cast<double>( frameMsec ) ) || frameMsec <= 0.0f ) {
		return SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES;
	}
	const double frames = std::ceil(
		static_cast<double>( SHADOWMAP_DYNAMIC_CASTER_WINDOW_MSEC ) / frameMsec );
	if ( frames >= static_cast<double>( SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES ) ) {
		return SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES;
	}
	return Max( SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES, static_cast<int>( frames ) );
}

// A moving light is updated once a game tic, so on a fast display it holds
// still on the frames between tics. Seventy milliseconds bridge two tics at
// thirty or sixty a second. The casters' quarter second is not used: it would
// keep a light that has stopped out of the cache that long, drawing its maps
// afresh every frame meanwhile.
static const int SHADOWMAP_MOVING_LIGHT_WINDOW_MSEC = 70;

int R_ShadowMapMovingLightFramesFor( float frameMsec ) {
	if ( !std::isfinite( static_cast<double>( frameMsec ) ) || frameMsec <= 0.0f ) {
		return SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES;
	}
	const double frames = std::ceil(
		static_cast<double>( SHADOWMAP_MOVING_LIGHT_WINDOW_MSEC ) / frameMsec ) + 1.0;
	if ( frames >= static_cast<double>( SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES ) ) {
		return SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES;
	}
	return Max( 2, static_cast<int>( frames ) );
}

// Written once per frame before the front end runs; front-end jobs only read.
static int shadowMapMovingLightFrames = SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES;
static int shadowMapDynamicCasterFrames = SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES;
static int shadowMapLastFrameMsec = 0;
static float shadowMapSmoothedFrameMsec = 0.0f;
static int shadowMapLiveCasterSinceFrame = 0;
static int shadowMapLiveCasterUpdatedFrame = 0;

int R_ShadowMapAdvanceLiveCasterSince( const int liveSince, const int updatedFrame,
		const int frame, const int windowFrames ) {
	const int fromWindow = frame - windowFrames;
	if ( frame < updatedFrame ) {
		// the frame counter started again: nothing older is worth keeping
		return fromWindow;
	}
	return Max( liveSince, fromWindow );
}

static void R_ShadowMapUpdateFrameWindows( const int nowMsec ) {
	const int elapsed = nowMsec - shadowMapLastFrameMsec;
	shadowMapLastFrameMsec = nowMsec;
	if ( elapsed <= 0 || elapsed > 1000 ) {
		// first frame, a clock that did not advance, or a load: keep the estimate
		if ( shadowMapSmoothedFrameMsec <= 0.0f ) {
			shadowMapDynamicCasterFrames = SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES;
		}
		return;
	}
	// A fast frame shortens the interval at once and a slow one lengthens it
	// gradually, so a hitch cannot close the window on a moving caster.
	const float sample = static_cast<float>( elapsed );
	if ( shadowMapSmoothedFrameMsec <= 0.0f || sample < shadowMapSmoothedFrameMsec ) {
		shadowMapSmoothedFrameMsec = sample;
	} else {
		shadowMapSmoothedFrameMsec += ( sample - shadowMapSmoothedFrameMsec ) * 0.05f;
	}
	shadowMapDynamicCasterFrames =
		R_ShadowMapDynamicCasterFramesFor( shadowMapSmoothedFrameMsec );
	shadowMapMovingLightFrames =
		R_ShadowMapMovingLightFramesFor( shadowMapSmoothedFrameMsec );
}

void R_ShadowMapBeginFrame( int nowMsec ) {
	R_ShadowMapUpdateFrameWindows( nowMsec );
	// tr.frameCount is already this frame's: BeginFrame advances it first
	shadowMapLiveCasterSinceFrame = R_ShadowMapAdvanceLiveCasterSince(
		shadowMapLiveCasterSinceFrame, shadowMapLiveCasterUpdatedFrame,
		tr.frameCount, shadowMapDynamicCasterFrames );
	shadowMapLiveCasterUpdatedFrame = tr.frameCount;
}

int R_ShadowMapLiveCasterSinceFrame( void ) {
	return shadowMapLiveCasterSinceFrame;
}

bool R_ShadowMapLightIsMoving( const idRenderLightLocal *lightDef, int frame ) {
	return lightDef != NULL && lightDef->lastMovedFrameNum > 0
		&& lightDef->lastMovedFrameNum >= frame - shadowMapMovingLightFrames;
}

bool R_ShadowMapMovingLightSkipsCache( const viewLight_t *vLight, int frame ) {
	return !r_shadowMapCacheMovingLights.GetBool() && vLight != NULL
		&& R_ShadowMapLightIsMoving( vLight->lightDef, frame );
}

int R_ShadowMapDynamicCasterFrames( void ) {
	return shadowMapDynamicCasterFrames;
}

// r_shadowMapResidentFrames is a count of frames at 60 a second: its default
// of 120 keeps the map of a light that has left the view for two seconds.
// Counted in frames as drawn, the same setting kept it 0.83 seconds under
// Enhanced's 144 Hz cap and a quarter of a second at 480 Hz, and a glance away
// from a room rendered its maps again on the glance back. Nothing is freed
// when a map expires; only its depth is thrown away. A display slower than 60
// a second keeps the count it always had.
int R_ShadowMapResidentFramesFor( int configuredFrames, float frameMsec ) {
	const int configured = Max( 1, configuredFrames );
	if ( !std::isfinite( static_cast<double>( frameMsec ) ) || frameMsec <= 0.0f ) {
		return configured;
	}
	// less a thousandth: sixty a second in single precision is not quite it
	const double frames = std::ceil(
		static_cast<double>( configured ) * ( 1000.0 / 60.0 ) / frameMsec - 1.0e-3 );
	if ( frames >= 1048576.0 ) {
		return 1048576;
	}
	return Max( configured, static_cast<int>( frames ) );
}

int R_ShadowMapResidentFrames( void ) {
	return R_ShadowMapResidentFramesFor(
		r_shadowMapResidentFrames.GetInteger(), shadowMapSmoothedFrameMsec );
}

bool R_ShadowMapEmptyPassNeedsStencil( const bool globalVolumesLinked, const bool localVolumesLinked,
		const int elidedStencilMask, const int receiverMask ) {
	if ( globalVolumesLinked ) {
		return true;
	}
	if ( localVolumesLinked && ( receiverMask & SHADOWMAP_RECEIVER_MASK_GLOBAL ) != 0 ) {
		return true;
	}
	return ( elidedStencilMask & receiverMask ) != 0;
}

bool R_ShadowMapOwnershipsShareResidentDepth( const bool localStaticCasters,
		const bool localTranslucentCasters, const bool localDynamicCasters,
		const bool dynamicsComposed ) {
	if ( localStaticCasters || localTranslucentCasters ) {
		return false;
	}
	return !localDynamicCasters || dynamicsComposed;
}

bool R_ShadowMapEmptyPassHasStencilVolumes( const viewLight_t *vLight, const int receiverMask ) {
	return vLight != NULL && R_ShadowMapEmptyPassNeedsStencil(
		vLight->globalShadows != NULL, vLight->localShadows != NULL,
		vLight->shadowMapElidedStencilMask, receiverMask );
}

int R_ShadowMapPointCacheSlotLimitFor( int requestedSlots, int budgetMegs,
		int faceSize, int bytesPerTexel, int maxSlots ) {
	const int slotCeiling = idMath::ClampInt( 0,
		SHADOWMAP_POINT_CACHE_MAX_SLOTS, maxSlots );
	const int requested = idMath::ClampInt( 0, slotCeiling, requestedSlots );
	if ( requested <= SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS ) {
		return requested;
	}
	// 64-bit: six 2048 faces of eight bytes are 201 MiB each.
	const double entryBytes = 6.0
		* static_cast<double>( Max( 1, faceSize ) )
		* static_cast<double>( Max( 1, faceSize ) )
		* static_cast<double>( Max( 1, bytesPerTexel ) );
	const double budgetBytes = static_cast<double>( Max( 0, budgetMegs ) )
		* 1048576.0;
	const double affordable = std::floor( budgetBytes / entryBytes );
	const int budgetSlots = affordable >= static_cast<double>( slotCeiling )
		? slotCeiling : static_cast<int>( affordable );
	return Min( requested,
		Max( SHADOWMAP_POINT_CACHE_MIN_BUDGET_SLOTS, budgetSlots ) );
}

int R_ShadowMapPointCacheBudgetMegsFor( int configuredMegs, int faceSize ) {
	const int megs = Max( 0, configuredMegs );
	if ( faceSize <= SHADOWMAP_POINT_CACHE_BASE_FACE_SIZE ) {
		return megs;
	}
	// the cvar's ceiling is 8192: three times it is far inside an int
	return megs * SHADOWMAP_POINT_CACHE_LARGE_CUBE_BUDGET_SCALE;
}
int R_ShadowMapPointCacheSlotLimit( int faceSize, int bytesPerTexel,
		int maxSlots ) {
	return R_ShadowMapPointCacheSlotLimitFor(
		r_shadowMapPointCacheSize.GetInteger(),
		R_ShadowMapPointCacheBudgetMegsFor( r_shadowMapPointCacheMegs.GetInteger(), faceSize ),
		faceSize, bytesPerTexel, maxSlots );
}

int R_ShadowMapAtlasBlockEdge( int tileSize, int atlasDiv ) {
	if ( tileSize <= 0 || atlasDiv <= 0 ) {
		return 0;
	}
	const long long blockSize = static_cast<long long>( tileSize ) * atlasDiv;
	long long edge = 1;
	while ( edge < blockSize ) {
		edge <<= 1;
	}
	return edge > 0x40000000 ? 0 : static_cast<int>( edge );
}

int R_ShadowMapAtlasRootEdge( int atlasSize ) {
	if ( atlasSize <= 0 ) {
		return 0;
	}
	int edge = 1;
	while ( edge <= atlasSize / 2 ) {
		edge <<= 1;
	}
	return edge;
}

int R_ShadowMapAtlasBlockCapacity( int atlasSize, int tileSize, int atlasDiv ) {
	const int blockEdge = R_ShadowMapAtlasBlockEdge( tileSize, atlasDiv );
	const int rootEdge = R_ShadowMapAtlasRootEdge( atlasSize );
	if ( blockEdge <= 0 || rootEdge <= 0 ) {
		return 0;
	}
	const int perRow = rootEdge / blockEdge;
	return perRow * perRow;
}

int R_ShadowMapAtlasMinTileSize( int tileSize ) {
	return Min( tileSize, Max( 128, tileSize / 4 ) );
}

static long long R_ShadowMapAtlasRequestArea( const shadowMapAtlasRequest_t &request ) {
	const long long edge = R_ShadowMapAtlasBlockEdge( request.tileSize, request.atlasDiv );
	return edge * edge * Max( 1, request.passes );
}

bool R_ShadowMapFitAtlasTiles( int atlasSize, shadowMapAtlasRequest_t *requests, int count ) {
	const long long rootEdge = R_ShadowMapAtlasRootEdge( atlasSize );
	const long long capacity = rootEdge * rootEdge;
	if ( requests == NULL || count <= 0 ) {
		return true;
	}
	count = Min( count, SHADOWMAP_ATLAS_MAX_REQUESTS );

	long long demand = 0;
	int order[SHADOWMAP_ATLAS_MAX_REQUESTS];
	int wanted[SHADOWMAP_ATLAS_MAX_REQUESTS];
	for ( int i = 0; i < count; ++i ) {
		wanted[i] = requests[i].tileSize;
		demand += R_ShadowMapAtlasRequestArea( requests[i] );
		// ascending extent; among equals the later light gives way first
		int slot = i;
		while ( slot > 0 && requests[order[slot - 1]].extent >= requests[i].extent ) {
			order[slot] = order[slot - 1];
			--slot;
		}
		order[slot] = i;
	}

	// One halving for each light in turn before any light takes a second:
	// the view loses resolution evenly from its smallest lights up.
	while ( demand > capacity ) {
		bool halved = false;
		for ( int i = 0; i < count && demand > capacity; ++i ) {
			shadowMapAtlasRequest_t &request = requests[order[i]];
			const int smaller = request.tileSize / 2;
			if ( smaller < request.minTileSize || smaller < 1 ) {
				continue;
			}
			demand -= R_ShadowMapAtlasRequestArea( request );
			request.tileSize = smaller;
			demand += R_ShadowMapAtlasRequestArea( request );
			halved = true;
		}
		if ( !halved ) {
			break;
		}
	}

	// A round halves every light once, and the last light of a round can free
	// far more than the round still needed: a cascaded sun's block is four
	// tiles on a side, so its one halving releases three quarters of a Quality
	// atlas after the spotlight beside it has already given up its own. Hand
	// the room back, largest light first, a doubling at a time.
	for ( int i = count - 1; i >= 0 && demand <= capacity; --i ) {
		shadowMapAtlasRequest_t &request = requests[order[i]];
		while ( request.tileSize * 2 <= wanted[order[i]] ) {
			const long long before = R_ShadowMapAtlasRequestArea( request );
			request.tileSize *= 2;
			const long long after = R_ShadowMapAtlasRequestArea( request );
			if ( demand - before + after > capacity ) {
				request.tileSize /= 2;
				break;
			}
			demand += after - before;
		}
	}
	return demand <= capacity;
}

int R_ShadowMapProjectedTileSize( const viewLight_t *vLight, int atlasDiv, int maxBlockSize ) {
	const int maxTileSize = maxBlockSize / Max( 1, atlasDiv );
	if ( maxTileSize < 128 ) {
		return 0;
	}
	const int wanted = ( vLight != NULL && vLight->shadowMapTileSize > 0 )
		? vLight->shadowMapTileSize : r_shadowMapSize.GetInteger();
	return idMath::ClampInt( 128, maxTileSize, wanted );
}

long long R_ShadowMapProjectedCacheTexelBudgetFor( int cacheSize, int tileSize ) {
	const long long tiles = idMath::ClampInt( 0, 16, cacheSize );
	const long long edge = idMath::ClampInt( 128, 4096, tileSize );
	return tiles * edge * edge;
}

long long R_ShadowMapProjectedCacheTexelBudget( void ) {
	return R_ShadowMapProjectedCacheTexelBudgetFor(
		r_shadowMapProjectedCacheSize.GetInteger(), r_shadowMapSize.GetInteger() );
}

bool R_ShadowMapProjectedCacheAdmits( long long budgetTexels, long long residentTexels, int tileSize ) {
	if ( tileSize <= 0 || budgetTexels <= 0 ) {
		return false;
	}
	const long long tile = static_cast<long long>( tileSize ) * tileSize;
	return Max( 0LL, residentTexels ) + tile <= budgetTexels;
}

// Pins the pure policies above: the point cache holds a dense view's lights
// at the shipped cube size inside its memory bound, never fewer than the
// twelve slots it always had; the live-caster window spans a game tic at
// every display rate; a view's atlas lights are cut down, smallest first,
// until they fit; and the projected cache is counted in texels, so smaller
// tiles take a proportional share of it.
bool R_ShadowMapCachePolicySelfTest( void ) {
	// Quality and Ultra cut four tiles, Enhanced sixteen; Maximum's cascades
	// take a quarter of its atlas each
	if ( R_ShadowMapAtlasBlockCapacity( 4096, 2048, 1 ) != 4
			|| R_ShadowMapAtlasBlockCapacity( 8192, 4096, 1 ) != 4
			|| R_ShadowMapAtlasBlockCapacity( 4096, 1024, 1 ) != 16
			|| R_ShadowMapAtlasBlockCapacity( 16384, 4096, 2 ) != 4
			|| R_ShadowMapAtlasBlockCapacity( 4096, 2048, 2 ) != 1
			|| R_ShadowMapAtlasBlockCapacity( 4096, 4096, 2 ) != 0
			|| R_ShadowMapAtlasBlockCapacity( 0, 1024, 1 ) != 0
			|| R_ShadowMapAtlasBlockCapacity( 4096, 0, 1 ) != 0
			// blocks are power-of-two squares inside a power-of-two root
			|| R_ShadowMapAtlasBlockEdge( 1500, 1 ) != 2048
			|| R_ShadowMapAtlasBlockEdge( 1024, 2 ) != 2048
			|| R_ShadowMapAtlasRootEdge( 6000 ) != 4096
			|| R_ShadowMapAtlasRootEdge( 4096 ) != 4096
			|| R_ShadowMapAtlasMinTileSize( 2048 ) != 512
			|| R_ShadowMapAtlasMinTileSize( 256 ) != 128
			|| R_ShadowMapAtlasMinTileSize( 128 ) != 128 ) {
		return false;
	}
	{
		// Quality: two lights with both ownerships fill the four tiles and
		// keep their size
		shadowMapAtlasRequest_t fits[2] = {
			{ 2048, 512, 1, 2, 300.0f }, { 2048, 512, 1, 2, 900.0f } };
		if ( !R_ShadowMapFitAtlasTiles( 4096, fits, 2 )
				|| fits[0].tileSize != 2048 || fits[1].tileSize != 2048 ) {
			return false;
		}
		// a third light: the two smallest halve, the largest keeps its tile
		shadowMapAtlasRequest_t three[3] = {
			{ 2048, 512, 1, 2, 900.0f }, { 2048, 512, 1, 2, 300.0f }, { 2048, 512, 1, 2, 600.0f } };
		if ( !R_ShadowMapFitAtlasTiles( 4096, three, 3 )
				|| three[0].tileSize != 2048 || three[1].tileSize != 1024 || three[2].tileSize != 1024 ) {
			return false;
		}
		// thirty-two lights at the floor are the most the atlas takes
		shadowMapAtlasRequest_t many[33];
		for ( int i = 0; i < 33; ++i ) {
			const shadowMapAtlasRequest_t request = { 2048, 512, 1, 2, static_cast<float>( i ) };
			many[i] = request;
		}
		if ( !R_ShadowMapFitAtlasTiles( 4096, many, 32 ) || many[0].tileSize != 512 || many[31].tileSize != 512 ) {
			return false;
		}
		for ( int i = 0; i < 33; ++i ) {
			many[i].tileSize = 2048;
		}
		if ( R_ShadowMapFitAtlasTiles( 4096, many, 33 ) || many[32].tileSize != 512 ) {
			return false;
		}
		// a cascaded light's block is the whole Quality atlas until it halves,
		// and the spotlight that halved before it takes its tile back from
		// the three quarters that frees
		shadowMapAtlasRequest_t cascaded[2] = {
			{ 2048, 512, 2, 1, 1.0e9f }, { 2048, 512, 1, 1, 400.0f } };
		if ( !R_ShadowMapFitAtlasTiles( 4096, cascaded, 2 )
				|| cascaded[0].tileSize != 1024 || cascaded[1].tileSize != 2048 ) {
			return false;
		}
		// with both ownerships the same spotlight still fits beside the sun
		shadowMapAtlasRequest_t cascadedBoth[2] = {
			{ 2048, 512, 2, 1, 1.0e9f }, { 2048, 512, 1, 2, 400.0f } };
		if ( !R_ShadowMapFitAtlasTiles( 4096, cascadedBoth, 2 )
				|| cascadedBoth[0].tileSize != 1024 || cascadedBoth[1].tileSize != 2048 ) {
			return false;
		}
		// nothing is handed back that the atlas cannot hold
		shadowMapAtlasRequest_t full[3] = {
			{ 2048, 512, 2, 1, 1.0e9f }, { 2048, 512, 1, 2, 400.0f }, { 2048, 512, 1, 2, 500.0f } };
		if ( !R_ShadowMapFitAtlasTiles( 4096, full, 3 )
				|| full[0].tileSize != 1024 || full[1].tileSize != 1024 || full[2].tileSize != 2048 ) {
			return false;
		}
	}
	{
		// The projected cache is counted in full-size maps. Quality's eight
		// hold eight maps of 2048 tiles and no ninth, as eight slots did, or
		// thirty-two of the 1024 tiles a crowded view is cut to.
		const long long quality = R_ShadowMapProjectedCacheTexelBudgetFor( 8, 2048 );
		const long long full = 2048LL * 2048LL;
		if ( quality != 8 * full
				|| !R_ShadowMapProjectedCacheAdmits( quality, 7 * full, 2048 )
				|| R_ShadowMapProjectedCacheAdmits( quality, 8 * full, 2048 )
				|| !R_ShadowMapProjectedCacheAdmits( quality, 31 * ( full / 4 ), 1024 )
				|| R_ShadowMapProjectedCacheAdmits( quality, 32 * ( full / 4 ), 1024 )
				// a mixed view: two full maps and twenty-four half-size ones
				|| !R_ShadowMapProjectedCacheAdmits( quality, 2 * full + 23 * ( full / 4 ), 1024 )
				// a tile larger than the whole budget is never resident
				|| R_ShadowMapProjectedCacheAdmits( R_ShadowMapProjectedCacheTexelBudgetFor( 1, 1024 ), 0, 2048 )
				// 0 turns the cache off; the count and the tile are clamped
				|| R_ShadowMapProjectedCacheTexelBudgetFor( 0, 2048 ) != 0
				|| R_ShadowMapProjectedCacheAdmits( 0, 0, 128 )
				|| R_ShadowMapProjectedCacheAdmits( quality, 0, 0 )
				|| R_ShadowMapProjectedCacheTexelBudgetFor( 99, 2048 ) != 16 * full
				|| R_ShadowMapProjectedCacheTexelBudgetFor( 8, 16 ) != 8LL * 128 * 128 ) {
			return false;
		}
	}
	const int maxSlots = SHADOWMAP_POINT_CACHE_MAX_SLOTS;
	// 512 cubes of colour and depth are 12 MiB each: 42 fit in 512 MiB
	if ( R_ShadowMapPointCacheSlotLimitFor( 64, 512, 512, 8, maxSlots ) != 42 ) {
		return false;
	}
	// depth-only 512 cubes are 6 MiB: the requested 64 fit
	if ( R_ShadowMapPointCacheSlotLimitFor( 64, 512, 512, 4, maxSlots ) != 64 ) {
		return false;
	}
	// Cubes above 512 get three times the configured figure: the top shadow
	// level's 1024 depth cubes are 24 MiB each and all 64 fit in 1536 MiB,
	// where 512 MiB held 21. Cubes of 512 and below keep the figure itself.
	if ( R_ShadowMapPointCacheBudgetMegsFor( 512, 512 ) != 512
			|| R_ShadowMapPointCacheBudgetMegsFor( 512, 256 ) != 512
			|| R_ShadowMapPointCacheBudgetMegsFor( 512, 1024 ) != 1536
			|| R_ShadowMapPointCacheBudgetMegsFor( 512, 2048 ) != 1536
			|| R_ShadowMapPointCacheBudgetMegsFor( -5, 1024 ) != 0
			|| R_ShadowMapPointCacheSlotLimitFor( 64, 512, 1024, 4, maxSlots ) != 21
			|| R_ShadowMapPointCacheSlotLimitFor( 64,
				R_ShadowMapPointCacheBudgetMegsFor( 512, 1024 ), 1024, 4, maxSlots ) != 64
			|| R_ShadowMapPointCacheSlotLimitFor( 64,
				R_ShadowMapPointCacheBudgetMegsFor( 512, 1024 ), 1024, 8, maxSlots ) != 32 ) {
		return false;
	}
	// 2048 cubes are 192 MiB each, yet the first twelve slots stay available
	if ( R_ShadowMapPointCacheSlotLimitFor( 64, 512, 2048, 8, maxSlots ) != 12 ) {
		return false;
	}
	// an explicit small count is honoured, the record bound is never exceeded
	if ( R_ShadowMapPointCacheSlotLimitFor( 4, 512, 512, 8, maxSlots ) != 4
			|| R_ShadowMapPointCacheSlotLimitFor( 0, 512, 512, 8, maxSlots ) != 0
			|| R_ShadowMapPointCacheSlotLimitFor( 4096, 1 << 20, 128, 4, maxSlots ) != maxSlots
			|| R_ShadowMapPointCacheSlotLimitFor( 64, 512, 512, 8, 16 ) != 16 ) {
		return false;
	}
	// 60 Hz tics are 16.7 ms apart: the window must exceed one tic's worth of
	// frames at 60, 144, 240 and 1000 frames a second, with room to spare
	const float frameMsec[] = { 16.667f, 6.944f, 4.167f, 1.0f };
	for ( int i = 0; i < 4; ++i ) {
		const int frames = R_ShadowMapDynamicCasterFramesFor( frameMsec[i] );
		const float ticFrames = 16.667f / frameMsec[i];
		if ( frames < SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES
				|| frames > SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES
				|| static_cast<float>( frames ) < ticFrames * 4.0f ) {
			return false;
		}
	}
	// a stalled or broken clock holds casters live rather than freezing them
	// a resident map keeps its two seconds at any display rate, and the frames
	// it always had below sixty a second
	if ( R_ShadowMapResidentFramesFor( 120, 1000.0f / 60.0f ) != 120
			|| R_ShadowMapResidentFramesFor( 120, 1000.0f / 30.0f ) != 120
			|| R_ShadowMapResidentFramesFor( 120, 1000.0f / 144.0f ) != 288
			|| R_ShadowMapResidentFramesFor( 120, 2.0f ) != 1000
			|| R_ShadowMapResidentFramesFor( 120, 0.0f ) != 120
			|| R_ShadowMapResidentFramesFor( 0, 1000.0f / 60.0f ) != 1
			|| R_ShadowMapResidentFramesFor( 3600, 1.0e-6f ) != 1048576 ) {
		return false;
	}
	if ( R_ShadowMapDynamicCasterFramesFor( 0.0f ) != SHADOWMAP_DYNAMIC_CASTER_MAX_FRAMES
			|| R_ShadowMapDynamicCasterFramesFor( 1000.0f ) != SHADOWMAP_DYNAMIC_CASTER_MIN_FRAMES ) {
		return false;
	}
	// The frame a change must postdate to count as live never moves back. A
	// frame rate that doubles doubles the window: the caster that aged out at
	// frame 1000 under a 15-frame window must not be live again at frame 1001
	// under a 30-frame one.
	int liveSince = 0;
	int updated = 0;
	for ( int frame = 900; frame <= 1000; ++frame ) {
		liveSince = R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, frame, 15 );
		updated = frame;
	}
	if ( liveSince != 985 ) {
		return false;
	}
	for ( int frame = 1001; frame <= 1040; ++frame ) {
		const int next = R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, frame, 30 );
		if ( next < liveSince || next != Max( 985, frame - 30 ) ) {
			return false;
		}
		liveSince = next;
		updated = frame;
	}
	// a window that shrinks is followed at once, and a frame counter that
	// starts again does not leave every caster of the new count looking old
	if ( R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, 1041, 4 ) != 1037
			|| R_ShadowMapAdvanceLiveCasterSince( liveSince, updated, 10, 30 ) != -20 ) {
		return false;
	}
	// A pass with nothing to cast is a failed map only where stencil has a
	// volume for it. A light with no volume at all has not failed.
	const int local = SHADOWMAP_RECEIVER_MASK_LOCAL;
	const int global = SHADOWMAP_RECEIVER_MASK_GLOBAL;
	if ( R_ShadowMapEmptyPassNeedsStencil( false, false, 0, local )
			|| R_ShadowMapEmptyPassNeedsStencil( false, false, 0, global ) ) {
		return false;
	}
	// a noSelfShadow caster's volume shadows global receivers and no local one
	if ( R_ShadowMapEmptyPassNeedsStencil( false, false, global, local )
			|| !R_ShadowMapEmptyPassNeedsStencil( false, false, global, global )
			|| R_ShadowMapEmptyPassNeedsStencil( false, true, 0, local )
			|| !R_ShadowMapEmptyPassNeedsStencil( false, true, 0, global ) ) {
		return false;
	}
	// any other caster's volume shadows both
	if ( !R_ShadowMapEmptyPassNeedsStencil( false, false, local | global, local )
			|| !R_ShadowMapEmptyPassNeedsStencil( false, false, local | global, global )
			|| !R_ShadowMapEmptyPassNeedsStencil( true, false, 0, local )
			|| !R_ShadowMapEmptyPassNeedsStencil( true, false, 0, global ) ) {
		return false;
	}
	// One resident entry serves both ownerships while no local caster is drawn
	// into it: none at all, or live ones that are composed over a copy.
	return R_ShadowMapOwnershipsShareResidentDepth( false, false, false, false )
		&& R_ShadowMapOwnershipsShareResidentDepth( false, false, false, true )
		&& R_ShadowMapOwnershipsShareResidentDepth( false, false, true, true )
		// live local casters baked into the map make the GLOBAL one differ
		&& !R_ShadowMapOwnershipsShareResidentDepth( false, false, true, false )
		// and so does a static or a translucent local caster, composed or not
		&& !R_ShadowMapOwnershipsShareResidentDepth( true, false, false, true )
		&& !R_ShadowMapOwnershipsShareResidentDepth( false, true, false, true )
		&& !R_ShadowMapOwnershipsShareResidentDepth( true, false, true, true );
}

bool R_ShadowMapCasterTransformNeedsTwoSided( const float modelMatrix[ 16 ] ) {
	return R_ShadowMapCasterTransformWinding( modelMatrix ) <= 0;
}

int R_ShadowMapCasterTransformWinding( const float modelMatrix[ 16 ] ) {
	if ( modelMatrix == NULL ) {
		return 0;
	}

	// Evaluate the affine linear transform in double precision so large, but
	// finite, float scales do not overflow before the validity check.
	const double determinant =
		static_cast<double>( modelMatrix[ 0 ] ) *
			( static_cast<double>( modelMatrix[ 5 ] ) * static_cast<double>( modelMatrix[ 10 ] )
			- static_cast<double>( modelMatrix[ 9 ] ) * static_cast<double>( modelMatrix[ 6 ] ) )
		- static_cast<double>( modelMatrix[ 4 ] ) *
			( static_cast<double>( modelMatrix[ 1 ] ) * static_cast<double>( modelMatrix[ 10 ] )
			- static_cast<double>( modelMatrix[ 9 ] ) * static_cast<double>( modelMatrix[ 2 ] ) )
		+ static_cast<double>( modelMatrix[ 8 ] ) *
			( static_cast<double>( modelMatrix[ 1 ] ) * static_cast<double>( modelMatrix[ 6 ] )
			- static_cast<double>( modelMatrix[ 5 ] ) * static_cast<double>( modelMatrix[ 2 ] ) );
	// A singular transform has no reliable winding either. It can arise from
	// malformed or transient entity state; AUTO must fail conservatively rather
	// than culling one side of the collapsed caster.
	if ( !std::isfinite( determinant ) || determinant == 0.0 ) {
		return 0;
	}
	return determinant > 0.0 ? 1 : -1;
}

int R_ShadowMapCasterCullingMode( void ) {
	return idMath::ClampInt( 0, SHADOWMAP_CASTER_CULLING_MAX,
		r_shadowMapCasterCulling.GetInteger() );
}

static shadowMapCasterFaces_t R_ShadowMapSwapCasterFaces(
		const shadowMapCasterFaces_t faces ) {
	switch ( faces ) {
	case SHADOWMAP_CASTER_FACES_NEAR:
		return SHADOWMAP_CASTER_FACES_FAR;
	case SHADOWMAP_CASTER_FACES_FAR:
		return SHADOWMAP_CASTER_FACES_NEAR;
	default:
		return faces;
	}
}

bool R_ShadowMapLightStoresFarShell( const viewLight_t *vLight ) {
	if ( vLight == NULL || vLight->lightDef == NULL || !r_shadowMapDistantFarShell.GetBool() ) {
		return false;
	}
	const renderLight_t &parms = vLight->lightDef->parms;
	return parms.parallel || R_ShadowMapUsesDistantPointProjection( parms );
}

shadowMapCasterFaces_t R_ShadowMapCasterFaces( const int cullingMode,
		const viewLight_t *vLight, const bool windingMirrored,
		const bool haveGeometry, const bool perfectHull,
		const float modelMatrix[ 16 ], const float boundsMin[ 3 ],
		const float boundsMax[ 3 ], const int materialCull ) {
	const int mode = idMath::ClampInt( 0, SHADOWMAP_CASTER_CULLING_MAX,
		cullingMode );
	if ( mode == 0 ) {
		return SHADOWMAP_CASTER_FACES_BOTH;
	}
	// A near-shell store honours the side the material was authored to show.
	shadowMapCasterFaces_t nearShell =
		materialCull == CT_TWO_SIDED ? SHADOWMAP_CASTER_FACES_BOTH
		: ( materialCull == CT_BACK_SIDED ? SHADOWMAP_CASTER_FACES_FAR
			: SHADOWMAP_CASTER_FACES_NEAR );
	if ( windingMirrored ) {
		nearShell = R_ShadowMapSwapCasterFaces( nearShell );
	}
	if ( mode == 1 ) {
		// The shell is named by the side the material shows, and the caster
		// passes keep one front face for the whole pass. A reflected model
		// reaches the rasterizer wound the other way round, so the face to
		// discard is the other one, as for every mode below. Without this the
		// forced near shell of a mirrored model was its far shell on Vulkan,
		// and only OpenGL's per-surface front face hid it there.
		if ( haveGeometry && R_ShadowMapCasterTransformWinding( modelMatrix ) < 0 ) {
			return R_ShadowMapSwapCasterFaces( nearShell );
		}
		return nearShell;
	}
	if ( !haveGeometry ) {
		return SHADOWMAP_CASTER_FACES_BOTH;
	}
	const int winding = R_ShadowMapCasterTransformWinding( modelMatrix );
	if ( winding == 0 ) {
		return SHADOWMAP_CASTER_FACES_BOTH;
	}
	// A light whose map stores the far shell takes it for sealed hulls too:
	// stencil builds every volume from the faces turned away from the light,
	// and such a light's receivers keep almost none of the bias a near shell
	// needs (R_BuildShadowMapProjectedLightState).
	if ( ( mode == 4 || ( mode == 2 && !R_ShadowMapLightStoresFarShell( vLight ) ) ) && perfectHull ) {
		if ( winding < 0 || R_ShadowMapLightOriginInsideCasterBounds( vLight,
				modelMatrix, boundsMin, boundsMax ) ) {
			return SHADOWMAP_CASTER_FACES_BOTH;
		}
		return nearShell;
	}
	if ( mode == 4 ) {
		// the earlier automatic mode drew open geometry two-sided
		return SHADOWMAP_CASTER_FACES_BOTH;
	}
	// The stencil rule looks at the triangle, never at the material: the side
	// of its plane the light is on. A mirrored transform or projection leaves
	// that answer alone and swaps the face the rasterizer reports.
	const bool swapped = ( winding < 0 ) != windingMirrored;
	return swapped ? SHADOWMAP_CASTER_FACES_NEAR
		: SHADOWMAP_CASTER_FACES_FAR;
}

bool R_ShadowMapLightOriginInsideCasterBounds( const viewLight_t *vLight,
		const float modelMatrix[ 16 ], const float boundsMin[ 3 ],
		const float boundsMax[ 3 ] ) {
	if ( vLight == NULL || modelMatrix == NULL
			|| boundsMin == NULL || boundsMax == NULL ) {
		return true;
	}

	idVec3 localLightOrigin;
	R_GlobalPointToLocal( modelMatrix, vLight->globalLightOrigin,
		localLightOrigin );
	for ( int component = 0; component < 3; ++component ) {
		const float local = localLightOrigin[ component ];
		const float minimum = boundsMin[ component ];
		const float maximum = boundsMax[ component ];
		if ( !std::isfinite( static_cast<double>( local ) )
				|| !std::isfinite( static_cast<double>( minimum ) )
				|| !std::isfinite( static_cast<double>( maximum ) )
				|| minimum > maximum ) {
			return true;
		}
		if ( local < minimum || local > maximum ) {
			return false;
		}
	}
	return true;
}

bool R_ShadowMapCasterOutsidePointFace( const viewLight_t *vLight,
		const float modelMatrix[ 16 ], const float boundsMin[ 3 ],
		const float boundsMax[ 3 ], int cubeFace ) {
	if ( vLight == NULL || modelMatrix == NULL || boundsMin == NULL ||
			boundsMax == NULL || cubeFace < 0 || cubeFace >= 6 ) {
		return false;
	}
	for ( int index = 0; index < 16; ++index ) {
		if ( !std::isfinite( modelMatrix[index] ) ) {
			return false;
		}
	}
	if ( modelMatrix[3] != 0.0f || modelMatrix[7] != 0.0f ||
			modelMatrix[11] != 0.0f || modelMatrix[15] != 1.0f ) {
		return false;
	}
	double center[3], extent[3];
	for ( int axis = 0; axis < 3; ++axis ) {
		if ( !std::isfinite( boundsMin[axis] ) || !std::isfinite( boundsMax[axis] ) ||
				boundsMin[axis] > boundsMax[axis] ) {
			return false;
		}
		center[axis] = ( static_cast<double>( boundsMin[axis] ) + boundsMax[axis] ) * 0.5;
		extent[axis] = ( static_cast<double>( boundsMax[axis] ) - boundsMin[axis] ) * 0.5;
	}
	double delta[3], worldExtent[3];
	for ( int row = 0; row < 3; ++row ) {
		delta[row] = static_cast<double>( modelMatrix[12 + row] ) - vLight->globalLightOrigin[row];
		worldExtent[row] = 0.0;
		for ( int column = 0; column < 3; ++column ) {
			const double coefficient = modelMatrix[column * 4 + row];
			delta[row] += coefficient * center[column];
			worldExtent[row] += std::fabs( coefficient ) * extent[column];
		}
		if ( !std::isfinite( delta[row] ) || !std::isfinite( worldExtent[row] ) ) {
			return false;
		}
	}
	// The world AABB encloses scale, shear, rotation, and reflections. Its
	// support radius for each 45-degree plane is the sum of the two relevant
	// extents: tighter and cheaper than an enclosing sphere (no square root).
	const int axis = cubeFace >> 1;
	const double forward = ( cubeFace & 1 ) ? -delta[axis] : delta[axis];
	for ( int side = 1; side <= 2; ++side ) {
		const int other = ( axis + side ) % 3;
		if ( forward - std::fabs( delta[other] ) + worldExtent[axis] + worldExtent[other] < -1.0 ) {
			return true;
		}
	}
	return false;
}

// The registers a cutout stage's coverage is read from: whether the stage is
// on, its alpha scale, its alpha reference and its texture matrix. A register
// is constant when the parser folded it to a literal; one that follows time,
// an entity parm, a global or a table is written by an expression every view
// (idMaterial::GetConstantRegisterValue). The material's whole-register
// constness (idMaterial::ConstantRegisters()) is not asked: an animated glow
// stage beside a fixed alpha stage does not move the holes, and that answer
// also follows r_useConstantMaterials.
static bool R_ShadowMapCutoutStageRegistersConstant( const idMaterial *shader, const shaderStage_t *pStage ) {
	float value = 0.0f;
	if ( !shader->GetConstantRegisterValue( pStage->conditionRegister, value )
			|| !shader->GetConstantRegisterValue( pStage->color.registers[3], value )
			|| !shader->GetConstantRegisterValue( pStage->alphaTestRegister, value ) ) {
		return false;
	}
	if ( pStage->texture.hasMatrix ) {
		for ( int row = 0; row < 2; ++row ) {
			for ( int column = 0; column < 3; ++column ) {
				if ( !shader->GetConstantRegisterValue( pStage->texture.matrix[row][column], value ) ) {
					return false;
				}
			}
		}
	}
	return true;
}

bool R_ShadowMapCutoutCoverageAnimates( const idMaterial *shader ) {
	if ( shader == NULL || shader->Coverage() != MC_PERFORATED ) {
		return false;
	}
	if ( !r_shadowMapStaticCutouts.GetBool() || shader->Deform() != DFRM_NONE ) {
		return true;
	}
	const int stageCount = shader->GetNumStages();
	for ( int stage = 0; stage < stageCount; ++stage ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( pStage == NULL || !pStage->hasAlphaTest ) {
			continue;
		}
		if ( !R_ShadowMapCutoutStageRegistersConstant( shader, pStage ) ) {
			return true;
		}
		// a video or a render target changes under a constant material
		if ( pStage->texture.cinematic != NULL || pStage->texture.dynamic != DI_STATIC ) {
			return true;
		}
		// An image that is not there yet is not the coverage the cutout will
		// have: stay live until it is, and the signature then renders the map.
		const idImage *image = pStage->texture.image;
		if ( image == NULL || !image->IsLoaded() || image->IsDefaulted() ) {
			return true;
		}
	}
	return false;
}

int R_ShadowMapCutoutCoverageSignature( const idMaterial *shader, int hash ) {
	if ( shader == NULL || shader->Coverage() != MC_PERFORATED ) {
		return hash;
	}
	unsigned int h = static_cast<unsigned int>( hash );
	const int stageCount = shader->GetNumStages();
	for ( int stage = 0; stage < stageCount; ++stage ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( pStage == NULL || !pStage->hasAlphaTest ) {
			continue;
		}
		const idImage *image = pStage->texture.image;
		const uint64_t generation = image != NULL ? image->GetStorageGeneration() : 0;
		h = ( h ^ static_cast<unsigned int>( generation ) ) * 16777619u;
		h = ( h ^ static_cast<unsigned int>( generation >> 32 ) ) * 16777619u;
		h = ( h ^ static_cast<unsigned int>( pStage->alphaTestMode ) ) * 16777619u;
	}
	h = ( h ^ ( r_shadowMapHashedAlpha.GetBool() ? 1u : 0u ) ) * 16777619u;
	h = ( h ^ ( r_shadowMapStableAlphaHash.GetBool() ? 1u : 0u ) ) * 16777619u;
	return static_cast<int>( h );
}

const char *R_ShadowMapLightClassName( shadowMapLightClass_t lightClass ) {
	switch ( lightClass ) {
	case SHADOWMAP_LIGHT_POINT:
		return "point";
	case SHADOWMAP_LIGHT_PARALLEL:
		return "parallel";
	case SHADOWMAP_LIGHT_GLOBAL:
		return "global";
	default:
		return "projected";
	}
}

/*
====================
Adaptive shadow-map resolution tiers and VRAM-aware auto-budgeting (REN-18)
====================
*/

static const int SHADOWMAP_ADAPTIVE_HISTORY_SLOTS = 512;

typedef struct shadowMapAdaptiveLightRecord_s {
	const idRenderWorldLocal *renderWorld;
	int						lightIndex;
	bool					pointLight;		// currentSize is a cube face size, not a projected tile size
	shadowMapAdaptiveHysteresisEntry_t hysteresis;
} shadowMapAdaptiveLightRecord_t;

static shadowMapAdaptiveLightRecord_t g_shadowMapAdaptiveHistory[ SHADOWMAP_ADAPTIVE_HISTORY_SLOTS ];
// A record was made since the history was last reset.
static bool g_shadowMapAdaptiveHistoryUsed = false;
static shadowMapVramBudgetState_t g_shadowMapVramBudgetState;
static shadowMapAdaptiveViewStats_t g_shadowMapAdaptiveStats;
static double g_shadowMapLiveVramUsageBytes = 0.0;
static double g_shadowMapLiveVramBudgetBytes = 0.0;
static double g_shadowMapLiveVramExplicitLimitBytes = 0.0;
static bool g_shadowMapLiveVramSampleValid = false;
static int g_shadowMapVramUpdatedFrame = -1;

bool R_ShadowMapAdaptiveActive( void ) {
	return r_shadowMapAdaptiveResolution.GetBool() || r_shadowMapAutoBudget.GetBool();
}

void R_ShadowMapAdaptiveResetHistory( void ) {
	memset( g_shadowMapAdaptiveHistory, 0, sizeof( g_shadowMapAdaptiveHistory ) );
	g_shadowMapAdaptiveHistoryUsed = false;
	memset( &g_shadowMapVramBudgetState, 0, sizeof( g_shadowMapVramBudgetState ) );
	memset( &g_shadowMapAdaptiveStats, 0, sizeof( g_shadowMapAdaptiveStats ) );
	g_shadowMapVramUpdatedFrame = -1;
}

void R_ShadowMapAdaptiveForgetLight( const idRenderWorldLocal *renderWorld, int lightIndex ) {
	if ( !g_shadowMapAdaptiveHistoryUsed || renderWorld == NULL || lightIndex < 0 ) {
		return;
	}
	for ( int i = 0; i < SHADOWMAP_ADAPTIVE_HISTORY_SLOTS; ++i ) {
		shadowMapAdaptiveLightRecord_t &rec = g_shadowMapAdaptiveHistory[ i ];
		if ( rec.renderWorld == renderWorld && rec.lightIndex == lightIndex ) {
			memset( &rec, 0, sizeof( rec ) );
		}
	}
}

void R_ShadowMapPublishLiveVramSample( double usageBytes, double budgetBytes, double explicitLimitBytes ) {
	g_shadowMapLiveVramUsageBytes = usageBytes > 0.0 ? usageBytes : 0.0;
	g_shadowMapLiveVramBudgetBytes = budgetBytes > 0.0 ? budgetBytes : 0.0;
	g_shadowMapLiveVramExplicitLimitBytes = explicitLimitBytes > 0.0 ? explicitLimitBytes : 0.0;
	g_shadowMapLiveVramSampleValid = ( budgetBytes > 0.0 || explicitLimitBytes > 0.0 || usageBytes > 0.0 );
}

float R_ShadowMapVramPressureBias( void ) {
	return r_shadowMapAutoBudget.GetBool() ? g_shadowMapVramBudgetState.pressureBias : 0.0f;
}

float R_ShadowMapVramOccupancy( void ) {
	return r_shadowMapAutoBudget.GetBool() ? g_shadowMapVramBudgetState.occupancy : 0.0f;
}

int R_ShadowMapEffectivePointCacheBudgetMegs( int maxFaceSize ) {
	const int configuredMegs = R_ShadowMapPointCacheBudgetMegsFor(
		r_shadowMapPointCacheMegs.GetInteger(), maxFaceSize );
	if ( !r_shadowMapAutoBudget.GetBool() || !g_shadowMapVramBudgetState.initialized ) {
		return configuredMegs;
	}
	const int dynamicMegs = static_cast<int>(
		std::floor( g_shadowMapVramBudgetState.effectiveCacheBudgetBytes / 1048576.0 ) );
	return Max( 64, Min( configuredMegs, dynamicMegs ) );
}

shadowMapAdaptiveViewStats_t R_ShadowMapAdaptiveGetViewStats( void ) {
	return g_shadowMapAdaptiveStats;
}

static int R_ShadowMapTierBucketIndex( int size ) {
	if ( size <= 128 ) {
		return 0;
	}
	if ( size <= 256 ) {
		return 1;
	}
	if ( size <= 512 ) {
		return 2;
	}
	if ( size <= 1024 ) {
		return 3;
	}
	return 4;
}

static void R_ShadowMapInitAdaptiveRecord( shadowMapAdaptiveLightRecord_t &rec,
		const idRenderWorldLocal *renderWorld, int lightIndex, bool pointLight, int frame ) {
	memset( &rec, 0, sizeof( rec ) );
	rec.renderWorld = renderWorld;
	rec.lightIndex = lightIndex;
	rec.pointLight = pointLight;
	rec.hysteresis.lastTouchedFrame = frame;
	g_shadowMapAdaptiveHistoryUsed = true;
}

static shadowMapAdaptiveLightRecord_t *R_ShadowMapFindOrCreateAdaptiveRecord(
		const idRenderWorldLocal *renderWorld, int lightIndex, bool pointLight, int frame, bool allowCreate ) {
	if ( renderWorld == NULL || lightIndex < 0 ) {
		return NULL;
	}
	shadowMapAdaptiveLightRecord_t *emptySlot = NULL;
	shadowMapAdaptiveLightRecord_t *oldestSlot = NULL;
	for ( int i = 0; i < SHADOWMAP_ADAPTIVE_HISTORY_SLOTS; ++i ) {
		shadowMapAdaptiveLightRecord_t &rec = g_shadowMapAdaptiveHistory[ i ];
		if ( rec.hysteresis.valid && rec.renderWorld == renderWorld && rec.lightIndex == lightIndex ) {
			if ( rec.pointLight == pointLight ) {
				return &rec;
			}
			// The index holds the other kind of light now, whose sizes are on
			// another scale: it starts afresh.
			if ( !allowCreate ) {
				return NULL;
			}
			R_ShadowMapInitAdaptiveRecord( rec, renderWorld, lightIndex, pointLight, frame );
			return &rec;
		}
		if ( !rec.hysteresis.valid ) {
			if ( emptySlot == NULL ) {
				emptySlot = &rec;
			}
		} else if ( oldestSlot == NULL || rec.hysteresis.lastTouchedFrame < oldestSlot->hysteresis.lastTouchedFrame ) {
			oldestSlot = &rec;
		}
	}
	if ( !allowCreate ) {
		return NULL;
	}
	shadowMapAdaptiveLightRecord_t *chosen = emptySlot != NULL ? emptySlot : oldestSlot;
	if ( chosen != NULL ) {
		R_ShadowMapInitAdaptiveRecord( *chosen, renderWorld, lightIndex, pointLight, frame );
	}
	return chosen;
}

// The light's handle in the view's world, or -1 for a light already freed
// that draws until its deferred free (FreeLightDef): the handle may belong to
// a new light by then, which must not share or inherit its record.
static int R_ShadowMapAdaptiveLightIndex( const viewDef_t *viewDef, const idRenderLightLocal *lightDef ) {
	if ( viewDef == NULL || viewDef->renderWorld == NULL || lightDef == NULL ) {
		return -1;
	}
	const idList<idRenderLightLocal *> &lightDefs = viewDef->renderWorld->lightDefs;
	const int index = lightDef->index;
	if ( index < 0 || index >= lightDefs.Num() || lightDefs[ index ] != lightDef ) {
		return -1;
	}
	return index;
}

static void R_ShadowMapUpdateVramBudgetForFrame( int frame, int maxFaceSize ) {
	if ( !r_shadowMapAutoBudget.GetBool() ) {
		g_shadowMapVramBudgetState.pressureBias = 0.0f;
		g_shadowMapVramBudgetState.occupancy = 0.0f;
		return;
	}
	if ( g_shadowMapVramUpdatedFrame == frame && g_shadowMapVramBudgetState.initialized ) {
		return;
	}
	g_shadowMapVramUpdatedFrame = frame;

	const double configuredCacheBytes = static_cast<double>(
		R_ShadowMapPointCacheBudgetMegsFor( r_shadowMapPointCacheMegs.GetInteger(), maxFaceSize ) ) * 1048576.0;
	double explicitLimitBytes = g_shadowMapLiveVramExplicitLimitBytes;
	const int cvarLimitMegs = r_shadowMapAutoBudgetMegs.GetInteger();
	if ( cvarLimitMegs > 0 ) {
		const double cvarBytes = static_cast<double>( cvarLimitMegs ) * 1048576.0;
		explicitLimitBytes = ( explicitLimitBytes > 0.0 ) ? Min( explicitLimitBytes, cvarBytes ) : cvarBytes;
	}
	const double liveUsage = g_shadowMapLiveVramSampleValid ? g_shadowMapLiveVramUsageBytes : 0.0;
	const double liveBudget = g_shadowMapLiveVramSampleValid ? g_shadowMapLiveVramBudgetBytes : configuredCacheBytes;

	shadowMapVramBudgetConfig_t cfg = ShadowMapVramBudget_DefaultConfig();
	// Scale recovery dwell for high-refresh displays just like r_shadowMapResidentFrames.
	cfg.recoveryHysteresisFrames = R_ShadowMapResidentFramesFor( 60, shadowMapSmoothedFrameMsec );
	ShadowMapVramBudget_Update(
		g_shadowMapVramBudgetState,
		liveUsage,
		liveBudget,
		explicitLimitBytes,
		configuredCacheBytes,
		cfg );
}

// r_shadowMapAdaptiveHysteresisFrames scaled for the frame rate, for projected
// and point lights alike. 0 changes a tier at once: no dwell and no cooldown,
// where R_ShadowMapResidentFramesFor would keep at least one frame.
static int R_ShadowMapAdaptiveHysteresisFrames( void ) {
	const int frames = r_shadowMapAdaptiveHysteresisFrames.GetInteger();
	return frames > 0 ? R_ShadowMapResidentFramesFor( frames, shadowMapSmoothedFrameMsec ) : 0;
}

static float R_ShadowMapViewTanHalfFovY( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return 0.75f;
	}
	const float fovY = viewDef->renderView.fov_y > 1.0f ? viewDef->renderView.fov_y : 75.0f;
	const float tanHalf = idMath::Tan( DEG2RAD( fovY * 0.5f ) );
	return ( std::isfinite( static_cast<double>( tanHalf ) ) && tanHalf > 0.1f ) ? tanHalf : 0.75f;
}

static shadowMapAdaptiveLightInput_t R_ShadowMapBuildAdaptiveInput(
		const viewDef_t *viewDef, const viewLight_t *vLight,
		const shadowMapLightClassification_t &classification ) {
	shadowMapAdaptiveLightInput_t input;
	memset( &input, 0, sizeof( input ) );
	input.isPointLight = classification.pointLight;
	input.worldRadius = 256.0f;
	input.centerDistance = 0.0f;
	input.surfaceDistance = 0.0f;
	input.isDominant = classification.parallelLight
		|| classification.globalLight
		|| classification.distantPointLight
		|| R_ShadowMapProjectedLightNeedsAuthoredSingleProjection( vLight );

	if ( vLight == NULL || viewDef == NULL ) {
		input.isDominant = true;
		return input;
	}

	const idRenderLightLocal *lightDef = vLight->lightDef;
	idVec3 lightCenter = vLight->globalLightOrigin;
	if ( classification.pointLight ) {
		const idVec3 r = lightDef != NULL ? lightDef->parms.lightRadius : vLight->lightRadius;
		input.worldRadius = Max( Max( idMath::Fabs( r.x ), idMath::Fabs( r.y ) ), Max( idMath::Fabs( r.z ), 1.0f ) );
		if ( lightDef != NULL ) {
			lightCenter = lightDef->parms.origin;
		}
	} else if ( lightDef != NULL ) {
		const renderLight_t &parms = lightDef->parms;
		const float targetLen = parms.target.Length();
		const float endLen = parms.end.Length();
		float farHalf = Max( parms.right.Length(), parms.up.Length() );
		if ( targetLen > 0.0f && endLen > targetLen ) {
			farHalf *= endLen / targetLen;
		}
		input.worldRadius = Max( Max( targetLen * 0.5f, farHalf ), 1.0f );
		// target is in the light's own space (R_DeriveLightData).
		lightCenter = parms.origin + parms.axis * ( parms.target * 0.5f );
	}

	const float dist = ( lightCenter - viewDef->renderView.vieworg ).Length();
	input.centerDistance = std::isfinite( static_cast<double>( dist ) ) ? Max( dist, 0.0f ) : 0.0f;
	input.surfaceDistance = Max( 0.0f, input.centerDistance - input.worldRadius );
	return input;
}

int R_ShadowMapPointFaceSize( const viewLight_t *vLight, int maxFaceSize ) {
	const int safeMax = idMath::ClampInt( 128, 2048, maxFaceSize );
	if ( vLight != NULL && vLight->shadowMapPointSize >= 128 ) {
		return idMath::ClampInt( 128, safeMax, vLight->shadowMapPointSize );
	}
	return safeMax;
}

int R_ShadowMapAdaptiveProjectedTargetSize( const viewDef_t *viewDef, const viewLight_t *vLight, int maxTileSize ) {
	if ( viewDef == NULL || vLight == NULL || maxTileSize <= 128 ) {
		return maxTileSize;
	}
	const bool adaptive = r_shadowMapAdaptiveResolution.GetBool();
	const bool autoBudget = r_shadowMapAutoBudget.GetBool();
	const float fadeScale = r_shadowMapDistanceFade.GetFloat();
	if ( !adaptive && !autoBudget && fadeScale <= 0.0f ) {
		return maxTileSize;
	}

	const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );
	const shadowMapAdaptiveLightInput_t input = R_ShadowMapBuildAdaptiveInput( viewDef, vLight, classification );
	const int minSize = idMath::ClampInt( 128, maxTileSize, r_shadowMapAdaptiveMinSize.GetInteger() );
	const int hysteresis = R_ShadowMapAdaptiveHysteresisFrames();
	const shadowMapAdaptiveConfig_t cfg = ShadowMapAdaptive_DefaultConfig(
		adaptive, autoBudget, maxTileSize, minSize, hysteresis, fadeScale, R_ShadowMapViewTanHalfFovY( viewDef ) );

	if ( fadeScale > 0.0f ) {
		const_cast<viewLight_t *>( vLight )->shadowMapFade = ShadowMapAdaptive_ComputeDistanceFade( input, cfg );
	}
	if ( !adaptive && !autoBudget ) {
		return maxTileSize;
	}

	float coverage = 4.0f;
	int rawTarget = ShadowMapAdaptive_ComputeIdealSize( input, cfg, &coverage );
	if ( autoBudget && !input.isDominant && g_shadowMapVramBudgetState.pressureBias >= 1.0f ) {
		rawTarget = ShadowMapAdaptive_ClampTierSize( rawTarget / 2, minSize, maxTileSize );
	}

	const int lightIndex = R_ShadowMapAdaptiveLightIndex( viewDef, vLight->lightDef );
	if ( viewDef->isSubview ) {
		shadowMapAdaptiveLightRecord_t *rec = R_ShadowMapFindOrCreateAdaptiveRecord(
			viewDef->renderWorld, lightIndex, input.isPointLight, tr.frameCount, false );
		if ( rec != NULL && rec->hysteresis.valid ) {
			return ShadowMapAdaptive_ClampTierSize( rec->hysteresis.currentSize, minSize, maxTileSize );
		}
		return rawTarget;
	}

	shadowMapAdaptiveLightRecord_t *rec = R_ShadowMapFindOrCreateAdaptiveRecord(
		viewDef->renderWorld, lightIndex, input.isPointLight, tr.frameCount, true );
	if ( rec == NULL ) {
		return rawTarget;
	}
	return ShadowMapAdaptive_ApplyHysteresis(
		rec->hysteresis, rawTarget, coverage, input.surfaceDistance, tr.frameCount, cfg );
}

void R_ShadowMapAdaptiveAssignPointLights( viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return;
	}
	const bool adaptive = r_shadowMapAdaptiveResolution.GetBool();
	const bool autoBudget = r_shadowMapAutoBudget.GetBool();
	const float fadeScale = r_shadowMapDistanceFade.GetFloat();
	const int maxPointSize = idMath::ClampInt( 128, 2048, r_shadowMapPointSize.GetInteger() );

	if ( !adaptive && !autoBudget && fadeScale <= 0.0f ) {
		if ( !viewDef->isSubview ) {
			if ( g_shadowMapVramBudgetState.initialized
					|| g_shadowMapAdaptiveStats.pointLightsAssigned > 0
					|| g_shadowMapAdaptiveStats.adaptiveEnabled
					|| g_shadowMapAdaptiveStats.autoBudgetEnabled
					|| g_shadowMapAdaptiveStats.fadedOutLights > 0 ) {
				R_ShadowMapAdaptiveResetHistory();
			}
			g_shadowMapAdaptiveStats.effectiveBudgetMegs = R_ShadowMapPointCacheBudgetMegsFor(
				r_shadowMapPointCacheMegs.GetInteger(), maxPointSize );
		}
		for ( viewLight_t *vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
			vLight->shadowMapPointSize = 0;
			vLight->shadowMapFade = 0.0f;
		}
		return;
	}

	if ( !adaptive && !autoBudget ) {
		// Distance fade only: keep uniform r_shadowMapPointSize, only compute fade.
		const int minSize = idMath::ClampInt( 128, maxPointSize, r_shadowMapAdaptiveMinSize.GetInteger() );
		const shadowMapAdaptiveConfig_t fadeCfg = ShadowMapAdaptive_DefaultConfig(
			false, false, maxPointSize, minSize, 0, fadeScale, R_ShadowMapViewTanHalfFovY( viewDef ) );
		int fadedOnly = 0;
		for ( viewLight_t *vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
			vLight->shadowMapPointSize = 0;
			vLight->shadowMapFade = 0.0f;
			const idRenderLightLocal *lightDef = vLight->lightDef;
			if ( lightDef == NULL || lightDef->lightShader == NULL || !lightDef->lightShader->LightCastsShadows() ) {
				continue;
			}
			const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );
			if ( !classification.pointLight ) {
				continue;
			}
			const shadowMapAdaptiveLightInput_t input = R_ShadowMapBuildAdaptiveInput( viewDef, vLight, classification );
			vLight->shadowMapFade = ShadowMapAdaptive_ComputeDistanceFade( input, fadeCfg );
			if ( vLight->shadowMapFade >= 0.999f ) {
				fadedOnly++;
			}
		}
		if ( !viewDef->isSubview ) {
			if ( g_shadowMapVramBudgetState.initialized
					|| g_shadowMapAdaptiveStats.adaptiveEnabled
					|| g_shadowMapAdaptiveStats.autoBudgetEnabled ) {
				R_ShadowMapAdaptiveResetHistory();
			}
			g_shadowMapAdaptiveStats.fadedOutLights = fadedOnly;
			g_shadowMapAdaptiveStats.effectiveBudgetMegs = R_ShadowMapPointCacheBudgetMegsFor(
				r_shadowMapPointCacheMegs.GetInteger(), maxPointSize );
		}
		return;
	}

	if ( !viewDef->isSubview ) {
		R_ShadowMapUpdateVramBudgetForFrame( tr.frameCount, maxPointSize );
	}

	const int minSize = idMath::ClampInt( 128, maxPointSize, r_shadowMapAdaptiveMinSize.GetInteger() );
	const int hysteresis = R_ShadowMapAdaptiveHysteresisFrames();
	const float tanHalfFovY = R_ShadowMapViewTanHalfFovY( viewDef );
	const shadowMapAdaptiveConfig_t cfg = ShadowMapAdaptive_DefaultConfig(
		adaptive, autoBudget, maxPointSize, minSize, hysteresis, fadeScale, tanHalfFovY );

	viewLight_t *pointLights[ SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS ];
	shadowMapAdaptiveAssignItem_t items[ SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS ];
	float coverages[ SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS ];
	float surfaceDists[ SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS ];
	int pointCount = 0;
	int fadedCount = 0;

	for ( viewLight_t *vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
		const idRenderLightLocal *lightDef = vLight->lightDef;
		if ( lightDef == NULL || lightDef->lightShader == NULL || !lightDef->lightShader->LightCastsShadows() ) {
			continue;
		}
		const shadowMapLightClassification_t classification = R_ClassifyShadowMapLight( vLight );
		if ( !classification.pointLight ) {
			continue;
		}
		const shadowMapAdaptiveLightInput_t input = R_ShadowMapBuildAdaptiveInput( viewDef, vLight, classification );
		vLight->shadowMapFade = ShadowMapAdaptive_ComputeDistanceFade( input, cfg );
		if ( vLight->shadowMapFade >= 0.999f ) {
			fadedCount++;
		}
		if ( pointCount >= SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS ) {
			vLight->shadowMapPointSize = maxPointSize;
			continue;
		}
		float coverage = 4.0f;
		const int idealSize = ShadowMapAdaptive_ComputeIdealSize( input, cfg, &coverage );
		pointLights[ pointCount ] = vLight;
		coverages[ pointCount ] = coverage;
		surfaceDists[ pointCount ] = input.surfaceDistance;
		items[ pointCount ].lightIndex = R_ShadowMapAdaptiveLightIndex( viewDef, lightDef );
		items[ pointCount ].baseSize = idealSize;
		items[ pointCount ].finalSize = idealSize;
		// Importance favors near, large-coverage lights; dominant lights sort first.
		items[ pointCount ].importance = input.isDominant
			? 1.0e9f
			: ( coverage * 1000.0f + input.worldRadius / Max( 64.0f, input.centerDistance ) );
		items[ pointCount ].isDominant = input.isDominant || input.surfaceDistance <= 0.0f;
		pointCount++;
	}

	const float pressureBias = autoBudget ? g_shadowMapVramBudgetState.pressureBias : 0.0f;
	if ( pressureBias > 0.001f && pointCount > 0 ) {
		ShadowMapAdaptive_ApplyPressureStepDown( items, pointCount, pressureBias, minSize );
	}

	int transitions = 0;
	int tierCounts[ 5 ] = { 0, 0, 0, 0, 0 };
	for ( int i = 0; i < pointCount; ++i ) {
		int assignedSize = items[ i ].finalSize;
		const int lightIndex = items[ i ].lightIndex;
		if ( viewDef->isSubview ) {
			shadowMapAdaptiveLightRecord_t *rec = R_ShadowMapFindOrCreateAdaptiveRecord(
				viewDef->renderWorld, lightIndex, true, tr.frameCount, false );
			if ( rec != NULL && rec->hysteresis.valid ) {
				assignedSize = ShadowMapAdaptive_ClampTierSize( rec->hysteresis.currentSize, minSize, maxPointSize );
			}
		} else {
			shadowMapAdaptiveLightRecord_t *rec = R_ShadowMapFindOrCreateAdaptiveRecord(
				viewDef->renderWorld, lightIndex, true, tr.frameCount, true );
			if ( rec != NULL ) {
				const bool wasValid = rec->hysteresis.valid;
				const int prevSize = rec->hysteresis.currentSize;
				assignedSize = ShadowMapAdaptive_ApplyHysteresis(
					rec->hysteresis, assignedSize, coverages[ i ], surfaceDists[ i ], tr.frameCount, cfg );
				if ( wasValid && assignedSize != prevSize ) {
					transitions++;
				}
			}
		}
		pointLights[ i ]->shadowMapPointSize = assignedSize;
		tierCounts[ R_ShadowMapTierBucketIndex( assignedSize ) ]++;
	}

	if ( !viewDef->isSubview ) {
		g_shadowMapAdaptiveStats.adaptiveEnabled = adaptive;
		g_shadowMapAdaptiveStats.autoBudgetEnabled = autoBudget;
		g_shadowMapAdaptiveStats.vramOccupancy = autoBudget ? g_shadowMapVramBudgetState.occupancy : 0.0f;
		g_shadowMapAdaptiveStats.vramPressureBias = pressureBias;
		g_shadowMapAdaptiveStats.effectiveBudgetMegs = R_ShadowMapEffectivePointCacheBudgetMegs( maxPointSize );
		g_shadowMapAdaptiveStats.pointLightsAssigned = pointCount;
		for ( int t = 0; t < 5; ++t ) {
			g_shadowMapAdaptiveStats.tierCounts[ t ] = tierCounts[ t ];
		}
		g_shadowMapAdaptiveStats.fadedOutLights = fadedCount;
		g_shadowMapAdaptiveStats.tierTransitions = transitions;
	}
}
