// Shared SP/MP VR presentation. Quake 4 SDK EULA; see src/game/LICENSE.
#ifndef __GAME_VRWRISTCORE_H__
#define __GAME_VRWRISTCORE_H__

/*
===============================================================================

	What the wrist displays decide (VR-09, VRWristDisplay.h), free of the
	engine so tools/tests/native/VRWristCoreTest.cpp runs it directly.

===============================================================================
*/

#include <cmath>

// how the ammunition reads
enum vrWristTone_t {
	VR_WRIST_TONE_NORMAL,
	VR_WRIST_TONE_WARN,			// running low
	VR_WRIST_TONE_LOW			// empty: the magazine or everything
};

enum vrWristAmmoLabel_t {
	VR_WRIST_LABEL_NONE,
	VR_WRIST_LABEL_RELOAD,		// the magazine is empty, more is carried
	VR_WRIST_LABEL_NO_AMMO		// nothing left at all
};

struct vrWristAmmo_t {
	float	fill;				// the bar, 0..1
	int		tone;				// vrWristTone_t
	int		label;				// vrWristAmmoLabel_t
};

// The weapon hand's reading. A weapon with a magazine fills by its magazine
// and warns at a quarter of it; one without (and every weapon in
// multiplayer, which shows one count) fills by its maximum and warns at an
// eighth; one that needs no ammunition is always full.
inline vrWristAmmo_t VRWrist_Ammo( bool infinite, bool usesClip, int clip, int clipSize, int total, int maxAmmo ) {
	vrWristAmmo_t result = { 1.0f, VR_WRIST_TONE_NORMAL, VR_WRIST_LABEL_NONE };
	if ( infinite ) {
		return result;
	}
	if ( total <= 0 ) {
		result.fill = 0.0f;
		result.tone = VR_WRIST_TONE_LOW;
		result.label = VR_WRIST_LABEL_NO_AMMO;
		return result;
	}
	if ( usesClip ) {
		result.fill = clipSize > 0 ? static_cast<float>( clip ) / static_cast<float>( clipSize ) : 0.0f;
		if ( clip <= 0 ) {
			result.tone = VR_WRIST_TONE_LOW;
			result.label = VR_WRIST_LABEL_RELOAD;
		} else if ( clip * 4 <= clipSize ) {
			result.tone = VR_WRIST_TONE_WARN;
		}
	} else {
		result.fill = maxAmmo > 0 ? static_cast<float>( total ) / static_cast<float>( maxAmmo ) : 1.0f;
		if ( maxAmmo > 0 && total * 8 <= maxAmmo ) {
			result.tone = VR_WRIST_TONE_WARN;
		}
	}
	result.fill = result.fill < 0.0f ? 0.0f : ( result.fill > 1.0f ? 1.0f : result.fill );
	return result;
}

// Health reads low at a quarter of its maximum or under, while alive.
inline bool VRWrist_LowHealth( int health, int maxHealth ) {
	return health > 0 && health * 4 <= ( maxHealth > 1 ? maxHealth : 1 );
}

// A display nearer the eyes than start fades out by end, metres: a gun
// raised to the face never puts a panel over its sights.
const float VR_WRIST_NEAR_FADE_START = 0.30f;
const float VR_WRIST_NEAR_FADE_END = 0.18f;

inline float VRWrist_NearFade( float metres ) {
	if ( !std::isfinite( metres ) ) {
		return 0.0f;
	}
	const float t = ( metres - VR_WRIST_NEAR_FADE_END ) / ( VR_WRIST_NEAR_FADE_START - VR_WRIST_NEAR_FADE_END );
	return t < 0.0f ? 0.0f : ( t > 1.0f ? 1.0f : t );
}

// Where on the damage ring an attacker lies, radians clockwise from the top
// as seen: ahead and left are the direction toward it along the head's
// forward and left axes. Ahead reads at the top, right at the right, behind
// at the bottom.
inline float VRWrist_HitAngle( float ahead, float left ) {
	return std::atan2( -left, ahead );
}

// The ring's strength age milliseconds after a hit that shows for life
// milliseconds; reduced flashing caps it at 0.40.
inline float VRWrist_HitAlpha( int age, int life, bool reducedFlashing ) {
	if ( age < 0 || life <= 0 || age >= life ) {
		return 0.0f;
	}
	const float fade = 1.0f - static_cast<float>( age ) / static_cast<float>( life );
	float alpha = fade * fade * 0.9f;
	if ( reducedFlashing && alpha > 0.4f ) {
		alpha = 0.4f;
	}
	return alpha;
}

// Magnetic docking of the two wrist displays when the hands come close
// together (for example, cupping a Blaster pistol grip or holding both wrists
// side by side). The vitals block (health/armor) glides up and clips cleanly
// onto the top rail of the weapon/ammo block in its exact plane, preventing
// overlap, and unclips smoothly back to the off-hand wrist once the hands part.
struct vrWristDockState_t {
	bool	docked;			// hysteresis-latched target state
	float	pos;			// spring position: 0 = on off-hand wrist, 1 = docked above ammo
	float	vel;			// spring velocity (units per second)
	float	arc;			// mid-flight vertical arc lift (0 at rest, peaks at 1.0 mid-transition)
	float	seamFlash;		// brief 0..1 magnetic lock gleam along the seam upon clipping in
	bool	flashArmed;		// armed when docking begins; fires when the panel seats
	float	flashAge;		// seconds since the lock gleam began (-1 when idle)
};

inline void VRWrist_ResetDock( vrWristDockState_t &state ) {
	state.docked = false;
	state.pos = 0.0f;
	state.vel = 0.0f;
	state.arc = 0.0f;
	state.seamFlash = 0.0f;
	state.flashArmed = false;
	state.flashAge = -1.0f;
}

// Hysteresis docking decision from the two panels' natural positions in metres:
// - pistolGripTwoHanded always docks while both panels are visible (both hands
//   share the Blaster grip, where their wrist displays otherwise collide);
// - otherwise docks when the 3D centre distance falls below 1.45 * panelWidth
//   or when their projected boxes would crowd each other within 16 cm of depth;
// - once docked, keeps a ~30% wider release margin so hovering near the edge
//   never chatters. A rifle foregrip (~24 cm ahead along the barrel) stays
//   outside both thresholds and remains dimmed on the foregrip wrist.
inline bool VRWrist_ShouldDock( bool bothVisible, bool alreadyDocked, bool pistolGripTwoHanded,
		float distMetres, float viewHorizMetres, float viewVertMetres, float viewDepthMetres,
		float panelWidthMetres, float combinedHeightMetres ) {
	if ( !bothVisible || !std::isfinite( distMetres ) || !std::isfinite( viewHorizMetres )
			|| !std::isfinite( viewVertMetres ) || !std::isfinite( viewDepthMetres )
			|| !std::isfinite( panelWidthMetres ) || !std::isfinite( combinedHeightMetres ) ) {
		return false;
	}
	if ( pistolGripTwoHanded ) {
		return true;
	}
	const float w = panelWidthMetres > 0.04f ? panelWidthMetres : 0.04f;
	const float h = combinedHeightMetres > 0.03f ? combinedHeightMetres : 0.03f;
	const float ah = std::fabs( viewHorizMetres );
	const float av = std::fabs( viewVertMetres );
	const float ad = std::fabs( viewDepthMetres );
	if ( !alreadyDocked ) {
		const bool near3D = distMetres < w * 1.45f;
		const bool overlapView = ah < w * 1.12f && av < h * 0.72f && ad < 0.16f;
		return near3D || overlapView;
	}
	const bool stillNear3D = distMetres < w * 1.95f;
	const bool stillOverlapView = ah < w * 1.42f && av < h * 0.95f && ad < 0.21f;
	return stillNear3D || stillOverlapView;
}

// Advances the docking spring over dtSeconds with C1-continuous position and
// velocity (no discontinuity if the hands reverse mid-transition):
// - clipping in uses a brisk slightly-underdamped spring (omega 12, zeta 0.85)
//   for a tactile magnetic seat;
// - unclipping uses a smooth critically-damped release (omega 10.5, zeta 1.0)
//   with zero overshoot;
// - reducedMotion moves both ways on a quicker critically-damped spring
//   (omega 24, zeta 1.0) with no overshoot and no arc;
// - arc peaks smoothly mid-flight so the vitals plate arcs up onto the top rail
//   rather than cutting sideways through the ammo block.
inline void VRWrist_StepDock( vrWristDockState_t &state, bool targetDocked, float dtSeconds,
		bool reducedMotion, bool reducedFlashing ) {
	if ( !std::isfinite( dtSeconds ) || dtSeconds < 0.0f ) {
		dtSeconds = 0.0f;
	} else if ( dtSeconds > 0.05f ) {
		dtSeconds = 0.05f;
	}
	if ( targetDocked && !state.docked ) {
		state.flashArmed = true;
		state.flashAge = -1.0f;
	} else if ( !targetDocked ) {
		state.flashArmed = false;
	}
	state.docked = targetDocked;

	const float target = targetDocked ? 1.0f : 0.0f;
	if ( dtSeconds > 0.0f ) {
		// Sub-step at <= 8 ms so the spring is identically smooth from 20 to 240 Hz.
		const int steps = dtSeconds > 0.008f ? static_cast<int>( std::ceil( dtSeconds / 0.008f ) ) : 1;
		const float h = dtSeconds / static_cast<float>( steps );
		const float omega = reducedMotion ? 24.0f : ( targetDocked ? 12.0f : 10.5f );
		const float zeta = ( reducedMotion || !targetDocked ) ? 1.0f : 0.85f;
		for ( int i = 0; i < steps; i++ ) {
			const float disp = state.pos - target;
			const float accel = -( omega * omega ) * disp - ( 2.0f * zeta * omega ) * state.vel;
			state.vel += accel * h;
			state.pos += state.vel * h;
		}
		if ( !std::isfinite( state.pos ) || !std::isfinite( state.vel ) ) {
			state.pos = target;
			state.vel = 0.0f;
		}
		if ( state.pos < 0.0f ) {
			state.pos = 0.0f;
			if ( state.vel < 0.0f ) {
				state.vel = 0.0f;
			}
		} else if ( state.pos > 1.03f ) {
			state.pos = 1.03f;
			if ( state.vel > 0.0f ) {
				state.vel = 0.0f;
			}
		}
		if ( std::fabs( state.pos - target ) < 0.001f && std::fabs( state.vel ) < 0.01f ) {
			state.pos = target;
			state.vel = 0.0f;
		}
	}

	const float clamped = state.pos < 0.0f ? 0.0f : ( state.pos > 1.0f ? 1.0f : state.pos );
	state.arc = reducedMotion ? 0.0f : ( 4.0f * clamped * ( 1.0f - clamped ) );

	// Brief magnetic-lock seam gleam once the vitals plate seats on the ammo rail.
	if ( state.flashArmed && state.pos >= 0.90f ) {
		state.flashArmed = false;
		state.flashAge = 0.0f;
	}
	const float flashDuration = 0.28f;
	if ( reducedFlashing ) {
		state.seamFlash = 0.0f;
		state.flashAge = -1.0f;
	} else if ( state.flashAge >= 0.0f ) {
		state.flashAge += dtSeconds;
		if ( state.flashAge >= flashDuration ) {
			state.flashAge = -1.0f;
			state.seamFlash = 0.0f;
		} else {
			const float u = state.flashAge / flashDuration;
			state.seamFlash = std::sin( 3.14159265f * u ) * ( 1.0f - u );
		}
	} else {
		state.seamFlash = 0.0f;
	}
}

#endif /* !__GAME_VRWRISTCORE_H__ */
