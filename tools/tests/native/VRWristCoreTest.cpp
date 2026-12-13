// Copyright (C) 2026 DarkMatter Productions
// The wrist displays' decisions (src/game/VRWristCore.h, VR-09).
#include "../../../src/game/VRWristCore.h"
#include <cstdio>
#include <cstdlib>
#include <limits>

static void Check( bool condition, const char *message ) {
	if ( !condition ) {
		std::fprintf( stderr, "VR wrist: %s\n", message );
		std::exit( 1 );
	}
}

static bool Near( float a, float b, float tolerance = 0.0001f ) {
	return std::fabs( a - b ) <= tolerance;
}

static void TestAmmo( void ) {
	// the blaster and the gauntlet: full, nothing to warn of
	vrWristAmmo_t ammo = VRWrist_Ammo( true, false, 0, 0, -1, 0 );
	Check( Near( ammo.fill, 1.0f ) && ammo.tone == VR_WRIST_TONE_NORMAL && ammo.label == VR_WRIST_LABEL_NONE, "infinite ammunition reads full" );
	// a machinegun's magazine of 40, full
	ammo = VRWrist_Ammo( false, true, 40, 40, 200, 300 );
	Check( Near( ammo.fill, 1.0f ) && ammo.tone == VR_WRIST_TONE_NORMAL, "a full magazine fills the bar" );
	// a quarter left warns
	ammo = VRWrist_Ammo( false, true, 10, 40, 170, 300 );
	Check( Near( ammo.fill, 0.25f ) && ammo.tone == VR_WRIST_TONE_WARN && ammo.label == VR_WRIST_LABEL_NONE, "a quarter of the magazine warns" );
	ammo = VRWrist_Ammo( false, true, 11, 40, 170, 300 );
	Check( ammo.tone == VR_WRIST_TONE_NORMAL, "more than a quarter does not" );
	// empty magazine, more carried: reload
	ammo = VRWrist_Ammo( false, true, 0, 40, 160, 300 );
	Check( Near( ammo.fill, 0.0f ) && ammo.tone == VR_WRIST_TONE_LOW && ammo.label == VR_WRIST_LABEL_RELOAD, "an empty magazine asks for a reload" );
	// nothing at all
	ammo = VRWrist_Ammo( false, true, 0, 40, 0, 300 );
	Check( ammo.tone == VR_WRIST_TONE_LOW && ammo.label == VR_WRIST_LABEL_NO_AMMO, "nothing left reads no ammo" );
	// without a magazine (or in multiplayer): by the maximum, warning at an eighth
	ammo = VRWrist_Ammo( false, false, 0, 0, 25, 50 );
	Check( Near( ammo.fill, 0.5f ) && ammo.tone == VR_WRIST_TONE_NORMAL, "a weapon without a magazine fills by its maximum" );
	ammo = VRWrist_Ammo( false, false, 0, 0, 6, 50 );
	Check( ammo.tone == VR_WRIST_TONE_WARN && ammo.label == VR_WRIST_LABEL_NONE, "an eighth of the maximum warns" );
	ammo = VRWrist_Ammo( false, false, 0, 0, 0, 50 );
	Check( ammo.label == VR_WRIST_LABEL_NO_AMMO, "an empty weapon without a magazine reads no ammo" );
	// more than the maximum (a pickup over it) never overfills
	ammo = VRWrist_Ammo( false, false, 0, 0, 80, 50 );
	Check( Near( ammo.fill, 1.0f ), "the bar never overfills" );
}

static void TestHealth( void ) {
	Check( VRWrist_LowHealth( 25, 100 ), "a quarter of health is low" );
	Check( !VRWrist_LowHealth( 26, 100 ), "more than a quarter is not" );
	Check( !VRWrist_LowHealth( 0, 100 ), "the dead are not low" );
	Check( VRWrist_LowHealth( 50, 200 ) && !VRWrist_LowHealth( 51, 200 ), "the quarter follows the maximum" );
}

static void TestNearFade( void ) {
	Check( Near( VRWrist_NearFade( 0.5f ), 1.0f ), "at arm's length the display is whole" );
	Check( Near( VRWrist_NearFade( 0.30f ), 1.0f ), "the fade starts at 30 cm" );
	Check( Near( VRWrist_NearFade( 0.18f ), 0.0f ) && Near( VRWrist_NearFade( 0.05f ), 0.0f ), "it is gone by 18 cm" );
	Check( Near( VRWrist_NearFade( 0.24f ), 0.5f ), "half way between" );
	Check( Near( VRWrist_NearFade( std::numeric_limits<float>::quiet_NaN() ), 0.0f )
		&& Near( VRWrist_NearFade( std::numeric_limits<float>::infinity() ), 0.0f )
		&& Near( VRWrist_NearFade( -std::numeric_limits<float>::infinity() ), 0.0f ), "non-finite distances fade out safely" );
}

static void TestHitRing( void ) {
	const float quarter = 1.5707963f;
	Check( Near( VRWrist_HitAngle( 1.0f, 0.0f ), 0.0f ), "a hit from ahead shows at the top" );
	Check( Near( VRWrist_HitAngle( 0.0f, -1.0f ), quarter ), "a hit from the right shows at the right" );
	Check( Near( VRWrist_HitAngle( 0.0f, 1.0f ), -quarter ), "a hit from the left shows at the left" );
	Check( Near( std::fabs( VRWrist_HitAngle( -1.0f, 0.0f ) ), 2.0f * quarter ), "a hit from behind shows at the bottom" );
	Check( Near( VRWrist_HitAlpha( 0, 900, false ), 0.9f ), "a fresh hit shows strongly" );
	Check( Near( VRWrist_HitAlpha( 0, 900, true ), 0.4f ), "reduced flashing caps it at 0.40" );
	Check( VRWrist_HitAlpha( 450, 900, false ) < VRWrist_HitAlpha( 100, 900, false ), "it fades" );
	Check( Near( VRWrist_HitAlpha( 900, 900, false ), 0.0f ) && Near( VRWrist_HitAlpha( -5, 900, false ), 0.0f ), "and is gone after its time" );
}

static void TestDocking( void ) {
	const float w = 0.11f;
	const float h = 0.088f;
	// Normal two-hand glance (32 cm apart): stays undocked.
	Check( !VRWrist_ShouldDock( true, false, false, 0.32f, 0.32f, 0.04f, 0.02f, w, h ),
		"hands 32 cm apart stay undocked" );
	// Rifle foregrip (24 cm ahead along barrel): stays undocked so it dims instead of jumping off the barrel.
	Check( !VRWrist_ShouldDock( true, false, false, 0.24f, 0.03f, 0.05f, 0.24f, w, h ),
		"rifle foregrip 24 cm ahead stays undocked" );
	// Blaster pistol grip two-handed: docks immediately.
	Check( VRWrist_ShouldDock( true, false, true, 0.14f, 0.04f, 0.09f, 0.02f, w, h ),
		"pistol-grip two-handed hold docks" );
	// Close wrists without two-handed grip (11 cm): docks by 3D proximity.
	Check( VRWrist_ShouldDock( true, false, false, 0.11f, 0.08f, 0.07f, 0.02f, w, h ),
		"wrists within 1.45 * width dock" );
	// View-plane overlap within 14 cm depth: docks even if 3D dist slightly exceeds 1.45 * width.
	Check( VRWrist_ShouldDock( true, false, false, 0.165f, 0.05f, 0.04f, 0.14f, w, h ),
		"overlapping panels within 16 cm depth dock" );
	// Hysteresis: at 18 cm (between engage 16 cm and release 21.45 cm), keeps previous state.
	Check( !VRWrist_ShouldDock( true, false, false, 0.18f, 0.17f, 0.05f, 0.03f, w, h ),
		"hysteresis band stays undocked when approaching" );
	Check( VRWrist_ShouldDock( true, true, false, 0.18f, 0.17f, 0.05f, 0.03f, w, h ),
		"hysteresis band stays docked when parting" );
	// Past release margin (24 cm): undocks cleanly.
	Check( !VRWrist_ShouldDock( true, true, false, 0.24f, 0.22f, 0.09f, 0.03f, w, h ),
		"separating past release margin undocks" );
	// Hidden panel never docks.
	Check( !VRWrist_ShouldDock( false, true, true, 0.05f, 0.0f, 0.0f, 0.0f, w, h ),
		"hidden panel forces undocked" );
	// Non-finite distances never dock.
	Check( !VRWrist_ShouldDock( true, true, false, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 0.0f, w, h ),
		"non-finite distance stays safely undocked" );

	// Spring clip-in, mid-flight arc, lock seam gleam, and smooth mid-flight reversal.
	vrWristDockState_t state;
	VRWrist_ResetDock( state );
	float peakArc = 0.0f;
	float peakFlash = 0.0f;
	float prevPos = 0.0f;
	for ( int i = 0; i < 80; i++ ) {
		VRWrist_StepDock( state, true, 1.0f / 60.0f, false, false );
		if ( state.arc > peakArc ) {
			peakArc = state.arc;
		}
		if ( state.seamFlash > peakFlash ) {
			peakFlash = state.seamFlash;
		}
		// VRWrist_StepDock clamps the spring to [0, 1.03], so the bounds alone
		// prove nothing: the slightly underdamped seat must overshoot by well
		// under 2%, short of the clamp.
		Check( state.pos > 0.0f && state.pos < 1.02f, "clip-in overshoot stays small and short of the clamps" );
		if ( i < 8 ) {
			Check( state.pos >= prevPos, "clip-in advances monotonically toward dock" );
		}
		prevPos = state.pos;
	}
	Check( Near( state.pos, 1.0f, 0.005f ), "clip-in settles cleanly at 1.0" );
	Check( peakArc > 0.85f && Near( state.arc, 0.0f, 0.01f ), "arc peaks mid-flight and rests at 0" );
	Check( peakFlash > 0.25f && Near( state.seamFlash, 0.0f, 0.01f ), "seam gleam fires on arrival and fades out" );

	// Mid-flight reversal: start unclipping, then re-clip halfway through with zero jump.
	VRWrist_StepDock( state, false, 0.08f, false, false );
	const float midPos = state.pos;
	Check( midPos > 0.2f && midPos < 0.95f, "unclip moves smoothly partway after 80 ms" );
	VRWrist_StepDock( state, true, 1.0f / 90.0f, false, false );
	Check( std::fabs( state.pos - midPos ) < 0.12f, "mid-flight reversal is continuous with no jump" );

	// Full unclip settles cleanly to 0 with no negative overshoot. The clamp at 0
	// would hide an undershoot, so 0 must come from the settle snap, which a
	// critically damped step reaches only from within 0.002 of rest.
	prevPos = state.pos;
	for ( int i = 0; i < 80; i++ ) {
		VRWrist_StepDock( state, false, 1.0f / 60.0f, false, false );
		Check( state.pos > 0.0f || prevPos < 0.002f, "critically damped unclip settles to zero without undershooting" );
		prevPos = state.pos;
	}
	Check( Near( state.pos, 0.0f, 0.005f ) && Near( state.vel, 0.0f, 0.02f ), "unclip settles cleanly at 0" );

	// Reduced motion disables arc; reduced flashing disables seam gleam.
	VRWrist_ResetDock( state );
	for ( int i = 0; i < 30; i++ ) {
		VRWrist_StepDock( state, true, 1.0f / 60.0f, true, true );
		Check( Near( state.arc, 0.0f ), "reduced motion suppresses arc lift" );
		Check( Near( state.seamFlash, 0.0f ), "reduced flashing suppresses seam gleam" );
		Check( state.pos <= 1.0001f, "reduced motion has no overshoot" );
	}
	Check( Near( state.pos, 1.0f, 0.005f ), "reduced motion settles quickly at 1.0" );
}

int main() {
	TestAmmo();
	TestHealth();
	TestNearFade();
	TestHitRing();
	TestDocking();
	std::printf( "VR wrist core: all checks passed\n" );
	return 0;
}
