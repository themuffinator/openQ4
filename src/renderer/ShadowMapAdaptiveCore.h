// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __SHADOWMAP_ADAPTIVE_CORE_H__
#define __SHADOWMAP_ADAPTIVE_CORE_H__

/*
===============================================================================

	Adaptive shadow-map resolution tiers and VRAM-aware cache budgeting
	(REN-18).

	Backend-neutral, header-only policy shared by the front end, OpenGL, and
	Vulkan shadow pools:
	- World-space light-radius texel density scaling so small wall sconces and
	  large hall lights maintain balanced world texel density instead of
	  spending full 512/1024 cubemaps on tiny fixtures.
	- Camera-rotation-invariant analytic bounding-sphere angular coverage and
	  distance tiering so panning the camera in place never thrashes cached
	  shadow maps.
	- Distance/coverage deadband plus consecutive-frame dwell and cooldown
	  hysteresis so walking across a tier boundary does not oscillate cache
	  slots.
	- Dual-watermark VRAM occupancy hysteresis (ramping quality pressure
	  between 80% and 90% occupancy and relaxing only after sustained headroom
	  below 72%) that smoothly downscales the farthest non-dominant cached
	  lights instead of spilling or evicting active lights.
	- Optional smooth distance shadow fade-out below the minimum shadowable
	  screen footprint (off by default).

===============================================================================
*/

#include <cmath>
#include <cstdint>

static const int SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE = 128;
static const int SHADOWMAP_ADAPTIVE_MAX_POINT_SIZE = 2048;
static const int SHADOWMAP_ADAPTIVE_MAX_PROJECTED_SIZE = 4096;
static const int SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS = 256;

typedef struct shadowMapAdaptiveConfig_s {
	bool	adaptiveEnabled;
	bool	autoBudgetEnabled;
	int		minSize;					// power-of-two floor (default 128)
	int		maxSize;					// power-of-two ceiling (r_shadowMapPointSize / r_shadowMapSize)
	float	referenceRadius;			// world radius that maps 1:1 to maxSize (default 384.0)
	int		hysteresisFrames;			// consecutive frames before tier switch commits (default 12)
	int		cooldownFrames;				// frames after a switch before reversing direction (default 30)
	float	distanceFadeScale;			// 0 = off; >0 scales minimum shadowable angular footprint
	float	tanHalfFovY;				// tan(fov_y * 0.5), clamped > 0.1
} shadowMapAdaptiveConfig_t;

typedef struct shadowMapAdaptiveLightInput_s {
	float	worldRadius;				// world-space bounding sphere radius (>= 1.0)
	float	centerDistance;				// camera-to-light-center distance (>= 0.0)
	float	surfaceDistance;			// max(0.0, centerDistance - worldRadius)
	bool	isDominant;					// parallel sun, global, distant sky, view-scoped/flashlight
	bool	isPointLight;				// true = point cube, false = projected/atlas tile
} shadowMapAdaptiveLightInput_t;

typedef struct shadowMapAdaptiveHysteresisEntry_s {
	bool	valid;
	int		currentSize;
	int		pendingSize;
	int		pendingFrames;
	int		lastChangeFrame;
	int		lastTouchedFrame;
} shadowMapAdaptiveHysteresisEntry_t;

typedef struct shadowMapVramBudgetConfig_s {
	double	safetyMarginFraction;		// default 0.10 (usable ceiling = 90% of driver budget)
	double	lowWatermark;				// default 0.80 (start ramping pressure)
	double	highWatermark;				// default 0.90 (reach 1-halving full pressure; >90% ramps to 2)
	double	recoveryWatermark;			// default 0.72 (sustained headroom required before relaxing)
	int		recoveryHysteresisFrames;	// default 60 frames before relaxing pressure
	double	minBudgetBytes;				// floor cache budget (e.g. 12 minimum cubes or 64 MiB)
} shadowMapVramBudgetConfig_t;

typedef struct shadowMapVramBudgetState_s {
	bool	initialized;
	float	occupancy;					// current liveUsage / effectiveCeiling
	float	pressureBias;				// smooth [0.0 .. 2.0] quality step-down pressure
	int		headroomFrames;				// consecutive frames below recoveryWatermark
	double	effectiveCeilingBytes;		// effective device/limit ceiling after safety margin
	double	effectiveCacheBudgetBytes;	// dynamic shadow-cache byte budget
} shadowMapVramBudgetState_t;

typedef struct shadowMapAdaptiveAssignItem_s {
	int		lightIndex;
	int		baseSize;					// size before VRAM pressure step-down
	int		finalSize;					// output size after farthest-first pressure step-down
	float	importance;					// higher = nearer / larger / more dominant (protected first)
	bool	isDominant;
} shadowMapAdaptiveAssignItem_t;

static inline shadowMapAdaptiveConfig_t ShadowMapAdaptive_DefaultConfig(
		bool adaptiveEnabled, bool autoBudgetEnabled, int maxSize, int minSize,
		int hysteresisFrames, float distanceFadeScale, float tanHalfFovY ) {
	shadowMapAdaptiveConfig_t cfg;
	cfg.adaptiveEnabled = adaptiveEnabled;
	cfg.autoBudgetEnabled = autoBudgetEnabled;
	cfg.maxSize = maxSize;
	cfg.minSize = minSize;
	cfg.referenceRadius = 384.0f;
	cfg.hysteresisFrames = hysteresisFrames < 0 ? 0 : hysteresisFrames;
	cfg.cooldownFrames = cfg.hysteresisFrames > 0 ? ( cfg.hysteresisFrames * 2 + 6 ) : 0;
	cfg.distanceFadeScale = distanceFadeScale < 0.0f ? 0.0f : ( distanceFadeScale > 1.0f ? 1.0f : distanceFadeScale );
	cfg.tanHalfFovY = ( std::isfinite( static_cast<double>( tanHalfFovY ) ) && tanHalfFovY > 0.1f )
		? tanHalfFovY : 0.75f;
	return cfg;
}

static inline shadowMapVramBudgetConfig_t ShadowMapVramBudget_DefaultConfig( void ) {
	shadowMapVramBudgetConfig_t cfg;
	cfg.safetyMarginFraction = 0.10;
	cfg.lowWatermark = 0.80;
	cfg.highWatermark = 0.90;
	cfg.recoveryWatermark = 0.72;
	cfg.recoveryHysteresisFrames = 60;
	cfg.minBudgetBytes = 64.0 * 1048576.0;
	return cfg;
}

static inline int ShadowMapAdaptive_FloorPowerOfTwo( int value ) {
	if ( value <= 1 ) {
		return 1;
	}
	int pot = 1;
	while ( pot <= value / 2 ) {
		pot <<= 1;
	}
	return pot;
}

static inline int ShadowMapAdaptive_CeilPowerOfTwo( int value ) {
	if ( value <= 1 ) {
		return 1;
	}
	int pot = 1;
	while ( pot < value && pot < ( 1 << 29 ) ) {
		pot <<= 1;
	}
	return pot;
}

static inline int ShadowMapAdaptive_ClampTierSize( int size, int minSize, int maxSize ) {
	const int safeMax = ShadowMapAdaptive_FloorPowerOfTwo(
		maxSize < SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE ? SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE : maxSize );
	int safeMin = ShadowMapAdaptive_FloorPowerOfTwo(
		minSize < SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE ? SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE : minSize );
	if ( safeMin > safeMax ) {
		safeMin = safeMax;
	}
	int clamped = ShadowMapAdaptive_FloorPowerOfTwo( size );
	if ( clamped < safeMin ) {
		clamped = safeMin;
	}
	if ( clamped > safeMax ) {
		clamped = safeMax;
	}
	return clamped;
}

// Camera-rotation-invariant projected angular coverage: projected diameter of
// the light's bounding sphere divided by the vertical viewport span at that
// depth. Turning the camera in place never changes this value.
static inline float ShadowMapAdaptive_AngularCoverage(
		const shadowMapAdaptiveLightInput_t &input, float tanHalfFovY ) {
	const float radius = ( std::isfinite( static_cast<double>( input.worldRadius ) ) && input.worldRadius > 1.0f )
		? input.worldRadius : 1.0f;
	const float dist = ( std::isfinite( static_cast<double>( input.centerDistance ) ) && input.centerDistance > 0.0f )
		? input.centerDistance : 0.0f;
	if ( dist <= radius ) {
		return 4.0f;
	}
	const float safeTan = ( std::isfinite( static_cast<double>( tanHalfFovY ) ) && tanHalfFovY > 0.1f )
		? tanHalfFovY : 0.75f;
	const float coverage = radius / ( dist * safeTan );
	if ( !std::isfinite( static_cast<double>( coverage ) ) ) {
		return 4.0f;
	}
	return coverage > 4.0f ? 4.0f : ( coverage < 0.0f ? 0.0f : coverage );
}

// Computes the raw power-of-two target resolution before temporal hysteresis
// and VRAM pressure step-down. When adaptiveEnabled is false, always returns
// the clamped maxSize (exact uniform-size behavior).
static inline int ShadowMapAdaptive_ComputeIdealSize(
		const shadowMapAdaptiveLightInput_t &input,
		const shadowMapAdaptiveConfig_t &config,
		float *outCoverage = nullptr ) {
	const int safeMax = ShadowMapAdaptive_ClampTierSize( config.maxSize, SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE, config.maxSize );
	const int safeMin = ShadowMapAdaptive_ClampTierSize( config.minSize, SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE, safeMax );
	const float coverage = ShadowMapAdaptive_AngularCoverage( input, config.tanHalfFovY );
	if ( outCoverage != nullptr ) {
		*outCoverage = coverage;
	}
	if ( !config.adaptiveEnabled ) {
		return safeMax;
	}
	// Reserve full resolution for dominant lights (sun, global, flashlight,
	// distant sky) and any light volume the camera is standing right inside.
	const float radius = ( std::isfinite( static_cast<double>( input.worldRadius ) ) && input.worldRadius > 1.0f )
		? input.worldRadius : 1.0f;
	const float surfaceDist = ( std::isfinite( static_cast<double>( input.surfaceDistance ) ) && input.surfaceDistance > 0.0f )
		? input.surfaceDistance : 0.0f;
	if ( input.isDominant ) {
		return safeMax;
	}

	// 1) World-space texel density cap: small sconces need fewer texels to
	// achieve the same world-space texel density as large hall lights.
	const float refRadius = config.referenceRadius > 16.0f ? config.referenceRadius : 384.0f;
	const float radiusRatio = radius / refRadius;
	int radiusTier = safeMax;
	if ( radiusRatio < 0.999f ) {
		const int idealFromRadius = static_cast<int>( std::ceil( static_cast<double>( safeMax ) * static_cast<double>( radiusRatio ) ) );
		radiusTier = ShadowMapAdaptive_ClampTierSize( ShadowMapAdaptive_CeilPowerOfTwo( idealFromRadius ), safeMin, safeMax );
		// Preserve close-up sharpness when the viewer walks right up to a small
		// light fixture (surfaceDist < 0.5 * radius): allow one tier boost.
		if ( surfaceDist <= radius * 0.5f && radiusTier < safeMax ) {
			radiusTier = ShadowMapAdaptive_ClampTierSize( radiusTier * 2, safeMin, safeMax );
		}
	}

	// 2) View-space angular coverage and distance tiering: a light whose radius
	// comes within 192 units of the eye, or that covers much of the view, keeps
	// full resolution; past that the tier steps down with coverage alone.
	int coverageTier = safeMax;
	if ( surfaceDist <= 192.0f || coverage >= 0.65f ) {
		coverageTier = safeMax;
	} else if ( coverage >= 0.30f ) {
		coverageTier = safeMax / 2;
	} else if ( coverage >= 0.14f ) {
		coverageTier = safeMax / 4;
	} else {
		coverageTier = safeMax / 8;
	}
	coverageTier = ShadowMapAdaptive_ClampTierSize( coverageTier, safeMin, safeMax );

	// Camera right inside or adjacent to a medium/large light stays full-res.
	if ( surfaceDist <= 0.0f && radiusTier >= safeMax ) {
		return safeMax;
	}
	return radiusTier < coverageTier ? radiusTier : coverageTier;
}

// Applies spatial deadband + consecutive-frame dwell + direction-reversal
// cooldown so walking across a tier boundary never thrashes static cache slots.
static inline int ShadowMapAdaptive_ApplyHysteresis(
		shadowMapAdaptiveHysteresisEntry_t &state,
		int rawTarget,
		float coverage,
		float surfaceDist,
		int frame,
		const shadowMapAdaptiveConfig_t &config ) {
	const int safeMax = ShadowMapAdaptive_ClampTierSize( config.maxSize, SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE, config.maxSize );
	const int safeMin = ShadowMapAdaptive_ClampTierSize( config.minSize, SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE, safeMax );
	const int target = ShadowMapAdaptive_ClampTierSize( rawTarget, safeMin, safeMax );

	if ( !state.valid || state.currentSize <= 0
			|| state.currentSize < safeMin || state.currentSize > safeMax ) {
		state.valid = true;
		state.currentSize = target;
		state.pendingSize = target;
		state.pendingFrames = 0;
		state.lastChangeFrame = frame;
		state.lastTouchedFrame = frame;
		return state.currentSize;
	}

	state.lastTouchedFrame = frame;
	if ( target == state.currentSize ) {
		state.pendingSize = state.currentSize;
		state.pendingFrames = 0;
		return state.currentSize;
	}

	// Fast upgrade if the player stepped straight inside a light volume.
	if ( target > state.currentSize && surfaceDist <= 0.0f && coverage >= 1.5f ) {
		state.currentSize = target;
		state.pendingSize = target;
		state.pendingFrames = 0;
		state.lastChangeFrame = frame;
		return state.currentSize;
	}

	// Spatial deadband: require clear margin past the tier threshold before
	// initiating a transition so minor camera jitter stays locked to currentSize.
	const bool steppingUp = target > state.currentSize;
	if ( steppingUp ) {
		// Upgrading to full/half requires +15% margin over the downgrade threshold.
		if ( target == safeMax && surfaceDist > 164.0f && coverage < 0.75f ) {
			state.pendingSize = state.currentSize;
			state.pendingFrames = 0;
			return state.currentSize;
		}
		if ( target == safeMax / 2 && surfaceDist > 440.0f && coverage < 0.35f ) {
			state.pendingSize = state.currentSize;
			state.pendingFrames = 0;
			return state.currentSize;
		}
	} else if ( state.currentSize == safeMax && surfaceDist < 220.0f && coverage > 0.85f && target >= safeMax / 2 ) {
		// A near light filling the view keeps full resolution through a one-step
		// downgrade. Coverage alone keeps it at full there, so this holds a
		// radius- or VRAM-driven step; a deeper cut still goes through.
		state.pendingSize = state.currentSize;
		state.pendingFrames = 0;
		return state.currentSize;
	}

	// Direction-reversal cooldown after a recent tier transition.
	const int framesSinceChange = frame >= state.lastChangeFrame ? ( frame - state.lastChangeFrame ) : config.cooldownFrames;
	if ( config.cooldownFrames > 0 && framesSinceChange < config.cooldownFrames ) {
		state.pendingSize = state.currentSize;
		state.pendingFrames = 0;
		return state.currentSize;
	}

	if ( state.pendingSize == target ) {
		state.pendingFrames++;
	} else {
		state.pendingSize = target;
		state.pendingFrames = 1;
	}

	if ( state.pendingFrames >= config.hysteresisFrames ) {
		state.currentSize = target;
		state.pendingFrames = 0;
		state.lastChangeFrame = frame;
	}
	return state.currentSize;
}

// Optional smooth distance shadow fade-out strictly below the minimum
// shadowable angular footprint. Returns 0.0 (full shadow) when disabled or
// above threshold, ramping smoothly to 1.0 (unshadowed) only for tiny distant
// non-dominant lights.
static inline float ShadowMapAdaptive_ComputeDistanceFade(
		const shadowMapAdaptiveLightInput_t &input,
		const shadowMapAdaptiveConfig_t &config ) {
	if ( config.distanceFadeScale <= 0.0f || input.isDominant ) {
		return 0.0f;
	}
	const float surfaceDist = ( std::isfinite( static_cast<double>( input.surfaceDistance ) ) && input.surfaceDistance > 0.0f )
		? input.surfaceDistance : 0.0f;
	if ( surfaceDist <= 256.0f ) {
		return 0.0f;
	}
	const float coverage = ShadowMapAdaptive_AngularCoverage( input, config.tanHalfFovY );
	const float fadeStart = 0.09f * config.distanceFadeScale;
	const float fadeEnd = 0.03f * config.distanceFadeScale;
	if ( coverage >= fadeStart ) {
		return 0.0f;
	}
	if ( coverage <= fadeEnd ) {
		return 1.0f;
	}
	const float t = ( fadeStart - coverage ) / ( fadeStart - fadeEnd );
	// Smoothstep for pop-free disappearance.
	return t * t * ( 3.0f - 2.0f * t );
}

// Dual-watermark VRAM occupancy controller with asymmetric hysteresis.
// - Honors explicitLimitBytes (e.g. r_vkTextureMemoryLimit or r_shadowMapAutoBudgetMegs)
//   when > 0; otherwise applies safetyMarginFraction to liveBudgetBytes.
// - Smoothly ramps pressureBias from 0.0 -> 1.0 across [lowWatermark, highWatermark]
//   (default 80%..90%) and 1.0 -> 2.0 above highWatermark.
// - Relaxes pressureBias only after recoveryHysteresisFrames consecutive frames
//   below recoveryWatermark (default 72%).
static inline void ShadowMapVramBudget_Update(
		shadowMapVramBudgetState_t &state,
		double liveUsageBytes,
		double liveBudgetBytes,
		double explicitLimitBytes,
		double configuredCacheBytes,
		const shadowMapVramBudgetConfig_t &config ) {
	const double safeMargin = ( config.safetyMarginFraction >= 0.0 && config.safetyMarginFraction < 0.5 )
		? config.safetyMarginFraction : 0.10;
	double ceilingBytes = 0.0;
	if ( explicitLimitBytes > 0.0 ) {
		ceilingBytes = explicitLimitBytes;
	} else if ( liveBudgetBytes > 0.0 ) {
		ceilingBytes = liveBudgetBytes * ( 1.0 - safeMargin );
	} else {
		ceilingBytes = configuredCacheBytes;
	}
	if ( ceilingBytes < config.minBudgetBytes ) {
		ceilingBytes = config.minBudgetBytes;
	}

	const double safeUsage = liveUsageBytes > 0.0 ? liveUsageBytes : 0.0;
	const double occupancy = safeUsage / ceilingBytes;
	state.occupancy = static_cast<float>( occupancy );
	state.effectiveCeilingBytes = ceilingBytes;

	const double lowW = config.lowWatermark > 0.1 ? config.lowWatermark : 0.80;
	const double highW = config.highWatermark > lowW + 0.01 ? config.highWatermark : ( lowW + 0.10 );
	const double recW = ( config.recoveryWatermark > 0.05 && config.recoveryWatermark < lowW )
		? config.recoveryWatermark : ( lowW - 0.08 );

	float targetPressure = 0.0f;
	if ( occupancy > lowW ) {
		if ( occupancy <= highW ) {
			targetPressure = static_cast<float>( ( occupancy - lowW ) / ( highW - lowW ) );
		} else {
			const double excess = ( occupancy - highW ) / 0.08;
			targetPressure = 1.0f + static_cast<float>( excess > 1.0 ? 1.0 : excess );
		}
	}

	if ( !state.initialized ) {
		state.initialized = true;
		state.pressureBias = targetPressure;
		state.headroomFrames = 0;
	} else if ( targetPressure > state.pressureBias ) {
		// Absorb pressure smoothly without sudden cliff drops.
		state.headroomFrames = 0;
		const float delta = targetPressure - state.pressureBias;
		const float step = delta * 0.35f;
		state.pressureBias += ( step < 0.05f ? ( delta < 0.05f ? delta : 0.05f ) : step );
		if ( state.pressureBias > 2.0f ) {
			state.pressureBias = 2.0f;
		}
	} else if ( targetPressure < state.pressureBias ) {
		// Grow quality back only after sustained headroom below recoveryWatermark.
		if ( occupancy <= recW ) {
			state.headroomFrames++;
			if ( state.headroomFrames >= config.recoveryHysteresisFrames ) {
				state.pressureBias -= 0.05f;
				if ( state.pressureBias < targetPressure ) {
					state.pressureBias = targetPressure;
				}
			}
		} else {
			state.headroomFrames = 0;
		}
	} else {
		if ( occupancy <= recW ) {
			state.headroomFrames++;
		} else {
			state.headroomFrames = 0;
		}
	}

	// Dynamic point-cache byte budget: stays bounded by configured cache budget
	// and scales down smoothly under VRAM pressure while never dropping below
	// the configured minimum safety floor.
	const double maxCache = configuredCacheBytes > config.minBudgetBytes
		? configuredCacheBytes : config.minBudgetBytes;
	double dynamicBudget = maxCache;
	if ( explicitLimitBytes > 0.0 && explicitLimitBytes < dynamicBudget ) {
		dynamicBudget = explicitLimitBytes * 0.5;
	}
	if ( state.pressureBias > 0.0f ) {
		// At pressureBias = 1.0 -> 50% cache budget; at 2.0 -> 25% cache budget.
		const double scale = std::pow( 0.5, static_cast<double>( state.pressureBias ) );
		dynamicBudget = maxCache * scale;
		// Half the explicit limit caps the budget only where it does without
		// pressure (a limit below the cache size); otherwise the first pressure
		// step would cut the budget to that half at once.
		if ( explicitLimitBytes > 0.0 && explicitLimitBytes < maxCache && explicitLimitBytes * 0.5 < dynamicBudget ) {
			dynamicBudget = explicitLimitBytes * 0.5;
		}
	}
	if ( dynamicBudget < config.minBudgetBytes ) {
		dynamicBudget = config.minBudgetBytes;
	}
	state.effectiveCacheBudgetBytes = dynamicBudget;
}

// Smoothly downscales the farthest (lowest-importance) non-dominant lights
// proportionally to pressureBias [0.0 .. 2.0] instead of spilling or evicting
// active lights. Dominant lights keep their baseSize.
static inline void ShadowMapAdaptive_ApplyPressureStepDown(
		shadowMapAdaptiveAssignItem_t *items,
		int count,
		float pressureBias,
		int minSize ) {
	if ( items == nullptr || count <= 0 ) {
		return;
	}
	const int safeMin = ShadowMapAdaptive_FloorPowerOfTwo(
		minSize < SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE ? SHADOWMAP_ADAPTIVE_MIN_FACE_SIZE : minSize );
	for ( int i = 0; i < count; ++i ) {
		items[i].finalSize = items[i].baseSize;
	}
	if ( pressureBias <= 0.001f ) {
		return;
	}
	if ( count > SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS ) {
		count = SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS;
	}

	// Collect indices of non-dominant lights sorted ascending by importance
	// (farthest / smallest lights first).
	int order[SHADOWMAP_ADAPTIVE_MAX_ASSIGN_LIGHTS];
	int nonDominantCount = 0;
	for ( int i = 0; i < count; ++i ) {
		if ( items[i].isDominant ) {
			continue;
		}
		int slot = nonDominantCount++;
		while ( slot > 0 && items[order[slot - 1]].importance > items[i].importance ) {
			order[slot] = order[slot - 1];
			--slot;
		}
		order[slot] = i;
	}
	if ( nonDominantCount <= 0 ) {
		return;
	}

	const float clampedBias = pressureBias > 2.0f ? 2.0f : pressureBias;
	const float firstShare = clampedBias > 1.0f ? 1.0f : clampedBias;
	const float secondShare = clampedBias > 1.0f ? ( clampedBias - 1.0f ) : 0.0f;
	const int firstCount = static_cast<int>( std::ceil( static_cast<double>( nonDominantCount ) * static_cast<double>( firstShare ) - 1.0e-6 ) );
	const int secondCount = static_cast<int>( std::ceil( static_cast<double>( nonDominantCount ) * static_cast<double>( secondShare ) - 1.0e-6 ) );

	for ( int k = 0; k < firstCount && k < nonDominantCount; ++k ) {
		shadowMapAdaptiveAssignItem_t &item = items[order[k]];
		const int halved = item.finalSize / 2;
		item.finalSize = halved >= safeMin ? halved : safeMin;
	}
	for ( int k = 0; k < secondCount && k < nonDominantCount; ++k ) {
		shadowMapAdaptiveAssignItem_t &item = items[order[k]];
		const int halved = item.finalSize / 2;
		item.finalSize = halved >= safeMin ? halved : safeMin;
	}
}

#endif // !__SHADOWMAP_ADAPTIVE_CORE_H__
