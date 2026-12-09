// openQ4 additions to the SDK game sources; see src/game/LICENSE.
//
// Pure, engine-independent core for engine-driven cinematic depth of field
// (REN-13). Evaluates candidate framed/speaking actors, detects camera cuts,
// computes adaptive thin-lens parameters from the camera field of view, and
// pulls focus smoothly in log space without mutating game or save state.

#ifndef __GAME_CINEMATIC_DEPTH_OF_FIELD_CORE_H__
#define __GAME_CINEMATIC_DEPTH_OF_FIELD_CORE_H__

#include <cmath>
#include <cstddef>
#include <cstring>

static const int CIN_DOF_MAX_CANDIDATES = 64;
static const int CIN_DOF_NO_ENTITY = -1;

enum cinematicDofMode_t {
	CIN_DOF_MODE_OFF = 0,
	CIN_DOF_MODE_FADE_OUT,
	CIN_DOF_MODE_DIRECTED,
	CIN_DOF_MODE_SPEAKER,
	CIN_DOF_MODE_ACTOR,
	CIN_DOF_MODE_ESTABLISHING
};

struct cinematicDofVec3_t {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct cinematicDofCamera_t {
	cinematicDofVec3_t	origin;
	cinematicDofVec3_t	forward;	// viewaxis[0]
	cinematicDofVec3_t	left;		// viewaxis[1] (idTech 4 +Y is left)
	cinematicDofVec3_t	up;			// viewaxis[2]
	float				fovX = 75.0f;
	float				fovY = 48.0f;
	int					cameraEntityId = CIN_DOF_NO_ENTITY;
	int					cutIndex = -1;
	bool				forcedCut = false;
	int					timeMsec = 0;
};

struct cinematicDofCandidate_t {
	int					entityId = CIN_DOF_NO_ENTITY;
	cinematicDofVec3_t	focusPoint;
	float				subjectRadius = 12.0f;	// head/upper-body radius in world units
	bool				isSpeaking = false;
	bool				isActor = true;
	bool				isAnimatedCinematic = false;
	bool				visible = true;
};

struct cinematicDofConfig_t {
	float	fStop = 2.0f;				// portrait / medium actor shot aperture
	float	farFStop = 2.8f;			// aperture for distant framed actors
	float	establishFStop = 4.5f;		// gentle aperture when no actor is framed
	float	maxBlur = 16.0f;			// pixels at 1080p for actor shots
	float	establishMaxBlur = 6.0f;	// softer cap for establishing/space shots
	float	focusRangeFraction = 0.12f;	// keeps whole face/shoulders sharp
	float	minFocusRange = 10.0f;		// world units each side
	float	maxFocusRange = 36.0f;		// world units each side
	float	establishFocusRange = 28.0f;
	float	cutPullRate = 12.0f;		// fast log-space settle on camera cuts (/s)
	float	subjectPullRate = 4.5f;		// smooth rack focus between actors (/s)
	float	trackPullRate = 14.0f;		// tight tracking of same moving actor (/s)
	float	fadeInSeconds = 0.0f;		// 0 = immediate full lens on cinematic cut start
	float	fadeOutSeconds = 0.35f;
	int		speakerHoldMsec = 650;		// brief hold between syllables/pauses
	float	cutOriginThreshold = 48.0f;
	float	cutAngleDegrees = 35.0f;
	float	cutFovDegrees = 12.0f;
};

// Optional per-scene direction override (REN-13 part 2).
// When active == true, overrides automatic selection or lens parameters for a
// matching map/camera/cut/frame window.
struct cinematicDofOverride_t {
	bool	active = false;
	bool	disableDof = false;
	bool	hasFocusDistance = false;
	float	focusDistance = 0.0f;		// >0 explicit distance, 0 = autofocus
	bool	hasFocusEntity = false;
	int		focusEntityId = CIN_DOF_NO_ENTITY;
	bool	hasFStop = false;
	float	fStop = 2.0f;
	bool	hasFocalLength = false;
	float	focalLength = 0.0f;			// mm; 0 = from camera FOV
	bool	hasFocusRange = false;
	float	focusRange = 0.0f;
	bool	hasMaxBlur = false;
	float	maxBlur = 0.0f;
	float	pullRate = 0.0f;			// >0 overrides focus pull rate (/s)
};

struct cinematicDofState_t {
	bool				initialized = false;
	bool				active = false;
	int					lastCameraEntityId = CIN_DOF_NO_ENTITY;
	int					lastCutIndex = -1;
	int					lastTimeMsec = -1;
	cinematicDofVec3_t	lastOrigin;
	cinematicDofVec3_t	lastForward;
	float				lastFovX = 75.0f;
	float				currentFocusDistance = 0.0f;
	float				currentFStop = 2.0f;
	float				currentFocalLength = 0.0f;
	float				currentFocusRange = 14.0f;
	float				currentMaxBlur = 16.0f;
	float				currentBlend = 0.0f;
	int					trackedEntityId = CIN_DOF_NO_ENTITY;
	int					lastSpeakerEntityId = CIN_DOF_NO_ENTITY;
	int					speakerHoldUntilMsec = 0;
	bool				wasCut = false;
	cinematicDofMode_t	lastMode = CIN_DOF_MODE_OFF;
};

struct cinematicDofResult_t {
	float				amount = 0.0f;
	float				focusDistance = 0.0f;	// 0 = GPU autofocus
	float				fStop = 2.8f;
	float				focalLength = 0.0f;		// 0 = from camera FOV
	float				focusRange = 0.0f;
	float				maxBlur = 0.0f;
	cinematicDofMode_t	mode = CIN_DOF_MODE_OFF;
	bool				cutDetected = false;
	int					selectedEntityId = CIN_DOF_NO_ENTITY;
	bool				selectedSpeaking = false;
	float				selectedScore = 0.0f;
	int					candidateCount = 0;
};

inline float CinematicDofCore_Clamp( float v, float lo, float hi ) {
	if ( !( v == v ) ) {
		return lo;
	}
	return v < lo ? lo : ( v > hi ? hi : v );
}

inline float CinematicDofCore_Dot( const cinematicDofVec3_t &a, const cinematicDofVec3_t &b ) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline cinematicDofVec3_t CinematicDofCore_Sub( const cinematicDofVec3_t &a, const cinematicDofVec3_t &b ) {
	cinematicDofVec3_t r;
	r.x = a.x - b.x;
	r.y = a.y - b.y;
	r.z = a.z - b.z;
	return r;
}

inline float CinematicDofCore_Length( const cinematicDofVec3_t &v ) {
	return std::sqrt( v.x * v.x + v.y * v.y + v.z * v.z );
}

inline float CinematicDofCore_Ease( float t ) {
	t = CinematicDofCore_Clamp( t, 0.0f, 1.0f );
	return t * t * ( 3.0f - 2.0f * t );
}

inline float CinematicDofCore_Lerp( float a, float b, float t ) {
	return a + ( b - a ) * t;
}

inline float CinematicDofCore_LogLerp( float a, float b, float t ) {
	if ( a <= 0.0f || b <= 0.0f ) {
		return b;
	}
	const float la = std::log( a );
	const float lb = std::log( b );
	return std::exp( la + ( lb - la ) * t );
}

inline void CinematicDofCore_Reset( cinematicDofState_t &state ) {
	state = cinematicDofState_t();
}

inline const char *CinematicDofCore_ModeName( cinematicDofMode_t mode ) {
	switch ( mode ) {
	case CIN_DOF_MODE_FADE_OUT:		return "fade-out";
	case CIN_DOF_MODE_DIRECTED:		return "directed";
	case CIN_DOF_MODE_SPEAKER:		return "auto-speaker";
	case CIN_DOF_MODE_ACTOR:		return "auto-actor";
	case CIN_DOF_MODE_ESTABLISHING:	return "auto-establishing";
	case CIN_DOF_MODE_OFF:
	default:						return "off";
	}
}

inline bool CinematicDofCore_DetectCut( const cinematicDofState_t &state, const cinematicDofCamera_t &cam,
		const cinematicDofConfig_t &cfg ) {
	if ( !state.initialized ) {
		return true;
	}
	if ( cam.forcedCut ) {
		return true;
	}
	if ( cam.cameraEntityId != state.lastCameraEntityId ) {
		return true;
	}
	if ( cam.cutIndex >= 0 && state.lastCutIndex >= 0 && cam.cutIndex != state.lastCutIndex ) {
		return true;
	}
	if ( state.lastTimeMsec >= 0 && ( cam.timeMsec < state.lastTimeMsec || cam.timeMsec - state.lastTimeMsec > 500 ) ) {
		return true;
	}
	const float originDelta = CinematicDofCore_Length( CinematicDofCore_Sub( cam.origin, state.lastOrigin ) );
	if ( originDelta > cfg.cutOriginThreshold ) {
		return true;
	}
	const float cosLimit = std::cos( CinematicDofCore_Clamp( cfg.cutAngleDegrees, 1.0f, 179.0f ) * 3.14159265358979f / 180.0f );
	if ( CinematicDofCore_Dot( cam.forward, state.lastForward ) < cosLimit ) {
		return true;
	}
	if ( std::fabs( cam.fovX - state.lastFovX ) > cfg.cutFovDegrees ) {
		return true;
	}
	return false;
}

// Projects a candidate into camera view space and scores it as a cinematic
// focus subject. Returns 0 if outside the view or occluded.
inline float CinematicDofCore_ScoreCandidate( const cinematicDofCamera_t &cam,
		const cinematicDofCandidate_t &cand, int trackedEntityId, int lastSpeakerEntityId,
		bool speakerHoldActive, bool isCut, float &outDepth ) {
	outDepth = 0.0f;
	if ( !cand.visible || cand.entityId == CIN_DOF_NO_ENTITY ) {
		return 0.0f;
	}
	const cinematicDofVec3_t delta = CinematicDofCore_Sub( cand.focusPoint, cam.origin );
	const float depth = CinematicDofCore_Dot( delta, cam.forward );
	if ( depth < 8.0f || depth > 2800.0f ) {
		return 0.0f;
	}
	const float tanHalfX = std::tan( CinematicDofCore_Clamp( cam.fovX, 5.0f, 165.0f ) * 0.5f * 3.14159265358979f / 180.0f );
	const float tanHalfY = std::tan( CinematicDofCore_Clamp( cam.fovY, 5.0f, 165.0f ) * 0.5f * 3.14159265358979f / 180.0f );
	const float leftCoord = CinematicDofCore_Dot( delta, cam.left );
	const float upCoord = CinematicDofCore_Dot( delta, cam.up );
	const float ndcX = -leftCoord / ( depth * tanHalfX );
	const float ndcY = upCoord / ( depth * tanHalfY );

	if ( std::fabs( ndcX ) > 1.05f || std::fabs( ndcY ) > 1.05f ) {
		return 0.0f;
	}

	// Headroom-aware center weight: faces sit slightly above vertical center.
	const float dy = ndcY - 0.06f;
	const float radial2 = ndcX * ndcX + dy * dy;
	const float centerWeight = std::exp( -2.2f * radial2 );

	// Apparent angular prominence in frame (favors close/medium shots over
	// tiny background extras, without over-weighting extreme foreground clipping).
	const float radius = CinematicDofCore_Clamp( cand.subjectRadius, 4.0f, 96.0f );
	const float angularSize = radius / ( depth * tanHalfY );
	const float sizeWeight = 0.25f + 0.75f * ( 1.0f - std::exp( -7.5f * angularSize ) );

	// Actor class weight.
	const float typeWeight = cand.isActor ? 1.0f : ( cand.isAnimatedCinematic ? 0.72f : 0.45f );

	// Speaking / lip-sync priority: strong boost when reasonably framed so we
	// track the active speaker without ever pulling focus to an off-screen voice.
	float speakWeight = 1.0f;
	const bool wellFramed = std::fabs( ndcX ) < 0.88f && std::fabs( ndcY ) < 0.88f;
	if ( wellFramed && cand.isSpeaking ) {
		speakWeight = 2.6f;
	} else if ( wellFramed && speakerHoldActive && cand.entityId == lastSpeakerEntityId ) {
		speakWeight = 1.65f;
	}

	// Hysteresis avoids ping-ponging between two equally framed characters.
	float stickyWeight = 1.0f;
	if ( !isCut && cand.entityId == trackedEntityId ) {
		stickyWeight = 1.18f;
	}

	outDepth = depth;
	return centerWeight * sizeWeight * typeWeight * speakWeight * stickyWeight;
}

inline void CinematicDofCore_AdaptiveLens( float targetDepth, bool hasSubject,
		const cinematicDofConfig_t &cfg, float &outFStop, float &outFocusRange, float &outMaxBlur ) {
	if ( !hasSubject ) {
		outFStop = CinematicDofCore_Clamp( cfg.establishFStop, 0.8f, 16.0f );
		outFocusRange = CinematicDofCore_Clamp( cfg.establishFocusRange, 4.0f, 128.0f );
		outMaxBlur = CinematicDofCore_Clamp( cfg.establishMaxBlur, 1.0f, 64.0f );
		return;
	}
	const float d = CinematicDofCore_Clamp( targetDepth, 8.0f, 4096.0f );
	// Gently stop down from portrait aperture (depth <= 160) toward far aperture
	// (depth >= 480) so distant subjects never look like miniature tilt-shift.
	const float farT = CinematicDofCore_Ease( ( d - 160.0f ) / 320.0f );
	outFStop = CinematicDofCore_Lerp(
		CinematicDofCore_Clamp( cfg.fStop, 0.8f, 16.0f ),
		CinematicDofCore_Clamp( cfg.farFStop, 0.8f, 16.0f ),
		farT );
	outFocusRange = CinematicDofCore_Clamp( d * cfg.focusRangeFraction, cfg.minFocusRange, cfg.maxFocusRange );
	outMaxBlur = CinematicDofCore_Clamp( cfg.maxBlur, 1.0f, 64.0f );
}

// Advances the cinematic DoF state for one frame while a cinematic camera owns
// the view. When cameraActive is false, smoothly fades out any active lens.
inline cinematicDofResult_t CinematicDofCore_Step( cinematicDofState_t &state, bool cameraActive,
		const cinematicDofCamera_t &cam, const cinematicDofCandidate_t *candidates, int numCandidates,
		float fallbackDepth, const cinematicDofOverride_t *overrideSpec, const cinematicDofConfig_t &cfg ) {
	cinematicDofResult_t out;
	out.candidateCount = numCandidates > 0 ? numCandidates : 0;

	const float dt = ( state.lastTimeMsec < 0 || cam.timeMsec < state.lastTimeMsec )
		? 0.0f
		: CinematicDofCore_Clamp( static_cast<float>( cam.timeMsec - state.lastTimeMsec ) * 0.001f, 0.0f, 0.25f );

	if ( !cameraActive ) {
		if ( state.currentBlend > 0.001f && cfg.fadeOutSeconds > 0.0f && dt > 0.0f ) {
			state.currentBlend = CinematicDofCore_Clamp( state.currentBlend - dt / cfg.fadeOutSeconds, 0.0f, 1.0f );
		} else if ( !state.active || dt == 0.0f ) {
			if ( state.currentBlend <= 0.001f ) {
				state.currentBlend = 0.0f;
			}
		}
		state.active = false;
		state.lastTimeMsec = cam.timeMsec;
		if ( state.currentBlend <= 0.001f ) {
			CinematicDofCore_Reset( state );
			return out;
		}
		out.amount = CinematicDofCore_Ease( state.currentBlend );
		out.focusDistance = state.currentFocusDistance;
		out.fStop = state.currentFStop;
		out.focalLength = state.currentFocalLength;
		out.focusRange = state.currentFocusRange;
		out.maxBlur = state.currentMaxBlur;
		out.mode = CIN_DOF_MODE_FADE_OUT;
		state.lastMode = out.mode;
		return out;
	}

	const bool firstFrame = !state.initialized || !state.active;
	const bool isCut = firstFrame || CinematicDofCore_DetectCut( state, cam, cfg );
	out.cutDetected = isCut;

	// If a directed override explicitly disables DoF for this shot, fade cleanly.
	if ( overrideSpec != NULL && overrideSpec->active && overrideSpec->disableDof ) {
		if ( firstFrame || isCut || cfg.fadeOutSeconds <= 0.0f ) {
			state.currentBlend = 0.0f;
		} else if ( dt > 0.0f ) {
			state.currentBlend = CinematicDofCore_Clamp( state.currentBlend - dt / cfg.fadeOutSeconds, 0.0f, 1.0f );
		}
		state.initialized = true;
		state.active = true;
		state.lastCameraEntityId = cam.cameraEntityId;
		state.lastCutIndex = cam.cutIndex;
		state.lastTimeMsec = cam.timeMsec;
		state.lastOrigin = cam.origin;
		state.lastForward = cam.forward;
		state.lastFovX = cam.fovX;
		state.trackedEntityId = CIN_DOF_NO_ENTITY;
		if ( state.currentBlend > 0.001f ) {
			out.amount = CinematicDofCore_Ease( state.currentBlend );
			out.focusDistance = state.currentFocusDistance;
			out.fStop = state.currentFStop;
			out.focalLength = state.currentFocalLength;
			out.focusRange = state.currentFocusRange;
			out.maxBlur = state.currentMaxBlur;
			out.mode = CIN_DOF_MODE_FADE_OUT;
		} else {
			out.mode = CIN_DOF_MODE_OFF;
		}
		state.lastMode = out.mode;
		return out;
	}

	// Score all framed candidates.
	const bool speakerHoldActive = !isCut && state.lastSpeakerEntityId != CIN_DOF_NO_ENTITY
		&& cam.timeMsec <= state.speakerHoldUntilMsec;

	int bestIdx = -1;
	float bestScore = 0.0f;
	float bestDepth = 0.0f;
	if ( candidates != NULL && numCandidates > 0 ) {
		for ( int i = 0; i < numCandidates; ++i ) {
			float candDepth = 0.0f;
			const float score = CinematicDofCore_ScoreCandidate(
				cam, candidates[ i ], state.trackedEntityId, state.lastSpeakerEntityId,
				speakerHoldActive, isCut, candDepth );
			if ( score > bestScore ) {
				bestScore = score;
				bestIdx = i;
				bestDepth = candDepth;
			}
		}
	}

	bool hasSubject = bestIdx >= 0;
	int targetEntity = hasSubject ? candidates[ bestIdx ].entityId : CIN_DOF_NO_ENTITY;
	bool targetSpeaking = hasSubject ? candidates[ bestIdx ].isSpeaking : false;
	float targetDepth = hasSubject ? bestDepth : ( fallbackDepth > 8.0f ? fallbackDepth : 0.0f );
	cinematicDofMode_t mode = hasSubject
		? ( targetSpeaking ? CIN_DOF_MODE_SPEAKER : CIN_DOF_MODE_ACTOR )
		: CIN_DOF_MODE_ESTABLISHING;

	float targetFStop = cfg.fStop;
	float targetFocusRange = cfg.minFocusRange;
	float targetMaxBlur = cfg.maxBlur;
	float targetFocalLength = 0.0f;	// 0 = derived from camera FOV on 36 mm sensor

	CinematicDofCore_AdaptiveLens( targetDepth, hasSubject, cfg, targetFStop, targetFocusRange, targetMaxBlur );

	// Apply per-scene direction override if active.
	float overridePullRate = 0.0f;
	if ( overrideSpec != NULL && overrideSpec->active ) {
		mode = CIN_DOF_MODE_DIRECTED;
		if ( overrideSpec->hasFocusEntity && overrideSpec->focusEntityId != CIN_DOF_NO_ENTITY && candidates != NULL ) {
			for ( int i = 0; i < numCandidates; ++i ) {
				if ( candidates[ i ].entityId == overrideSpec->focusEntityId ) {
					const float d = CinematicDofCore_Dot(
						CinematicDofCore_Sub( candidates[ i ].focusPoint, cam.origin ), cam.forward );
					if ( d >= 8.0f ) {
						hasSubject = true;
						targetEntity = candidates[ i ].entityId;
						targetSpeaking = candidates[ i ].isSpeaking;
						targetDepth = d;
						CinematicDofCore_AdaptiveLens( targetDepth, true, cfg, targetFStop, targetFocusRange, targetMaxBlur );
					}
					break;
				}
			}
		} else if ( overrideSpec->hasFocusDistance ) {
			targetDepth = overrideSpec->focusDistance > 0.0f
				? CinematicDofCore_Clamp( overrideSpec->focusDistance, 8.0f, 65536.0f )
				: 0.0f;
			targetEntity = CIN_DOF_NO_ENTITY;
			targetSpeaking = false;
			hasSubject = targetDepth > 0.0f;
			CinematicDofCore_AdaptiveLens( targetDepth, hasSubject, cfg, targetFStop, targetFocusRange, targetMaxBlur );
		}
		if ( overrideSpec->hasFStop ) {
			targetFStop = CinematicDofCore_Clamp( overrideSpec->fStop, 0.5f, 32.0f );
		}
		if ( overrideSpec->hasFocalLength ) {
			targetFocalLength = CinematicDofCore_Clamp( overrideSpec->focalLength, 0.0f, 600.0f );
		}
		if ( overrideSpec->hasFocusRange ) {
			targetFocusRange = CinematicDofCore_Clamp( overrideSpec->focusRange, 0.0f, 2048.0f );
		}
		if ( overrideSpec->hasMaxBlur ) {
			targetMaxBlur = CinematicDofCore_Clamp( overrideSpec->maxBlur, 1.0f, 64.0f );
		}
		overridePullRate = overrideSpec->pullRate;
	}

	if ( targetSpeaking && targetEntity != CIN_DOF_NO_ENTITY ) {
		state.lastSpeakerEntityId = targetEntity;
		state.speakerHoldUntilMsec = cam.timeMsec + cfg.speakerHoldMsec;
	} else if ( isCut ) {
		state.lastSpeakerEntityId = CIN_DOF_NO_ENTITY;
		state.speakerHoldUntilMsec = 0;
	}

	const bool subjectChanged = targetEntity != state.trackedEntityId;

	if ( firstFrame ) {
		state.currentFocusDistance = targetDepth;
		state.currentFStop = targetFStop;
		state.currentFocalLength = targetFocalLength;
		state.currentFocusRange = targetFocusRange;
		state.currentMaxBlur = targetMaxBlur;
		state.currentBlend = cfg.fadeInSeconds > 0.0f
			? CinematicDofCore_Clamp( dt > 0.0f ? dt / cfg.fadeInSeconds : 0.25f, 0.25f, 1.0f )
			: 1.0f;
	} else {
		float pullRate = cfg.trackPullRate;
		if ( overridePullRate > 0.0f ) {
			pullRate = overridePullRate;
		} else if ( isCut ) {
			pullRate = cfg.cutPullRate;
		} else if ( subjectChanged ) {
			pullRate = cfg.subjectPullRate;
		}
		const float alpha = dt > 0.0f ? ( 1.0f - std::exp( -pullRate * dt ) ) : 0.0f;
		const float lensAlpha = dt > 0.0f ? ( 1.0f - std::exp( -( isCut ? cfg.cutPullRate : 6.0f ) * dt ) ) : 0.0f;

		if ( targetDepth > 0.0f ) {
			if ( state.currentFocusDistance <= 0.0f ) {
				state.currentFocusDistance = targetDepth;
			} else if ( alpha > 0.0f ) {
				state.currentFocusDistance = CinematicDofCore_LogLerp( state.currentFocusDistance, targetDepth, alpha );
			}
		} else {
			state.currentFocusDistance = 0.0f;
		}
		if ( isCut ) {
			// A hard camera cut switches lenses immediately while the focus
			// distance pulls briskly to the newly framed subject.
			state.currentFStop = targetFStop;
			state.currentFocusRange = targetFocusRange;
			state.currentMaxBlur = targetMaxBlur;
			state.currentFocalLength = targetFocalLength;
		} else if ( lensAlpha > 0.0f ) {
			state.currentFStop = CinematicDofCore_Lerp( state.currentFStop, targetFStop, lensAlpha );
			state.currentFocusRange = CinematicDofCore_Lerp( state.currentFocusRange, targetFocusRange, lensAlpha );
			state.currentMaxBlur = CinematicDofCore_Lerp( state.currentMaxBlur, targetMaxBlur, lensAlpha );
			state.currentFocalLength = ( targetFocalLength > 0.0f && state.currentFocalLength > 0.0f )
				? CinematicDofCore_Lerp( state.currentFocalLength, targetFocalLength, lensAlpha )
				: targetFocalLength;
		}
		if ( cfg.fadeInSeconds > 0.0f && dt > 0.0f ) {
			state.currentBlend = CinematicDofCore_Clamp( state.currentBlend + dt / cfg.fadeInSeconds, 0.0f, 1.0f );
		} else if ( cfg.fadeInSeconds <= 0.0f ) {
			state.currentBlend = 1.0f;
		}
	}

	state.initialized = true;
	state.active = true;
	state.lastCameraEntityId = cam.cameraEntityId;
	state.lastCutIndex = cam.cutIndex;
	state.lastTimeMsec = cam.timeMsec;
	state.lastOrigin = cam.origin;
	state.lastForward = cam.forward;
	state.lastFovX = cam.fovX;
	state.trackedEntityId = targetEntity;
	state.wasCut = isCut;
	state.lastMode = mode;

	out.amount = CinematicDofCore_Ease( state.currentBlend );
	out.focusDistance = state.currentFocusDistance;
	out.fStop = state.currentFStop;
	out.focalLength = state.currentFocalLength;
	out.focusRange = state.currentFocusRange;
	out.maxBlur = state.currentMaxBlur;
	out.mode = mode;
	out.selectedEntityId = targetEntity;
	out.selectedSpeaking = targetSpeaking;
	out.selectedScore = bestScore;
	return out;
}

#endif /* !__GAME_CINEMATIC_DEPTH_OF_FIELD_CORE_H__ */
