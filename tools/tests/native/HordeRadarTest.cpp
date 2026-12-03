//----------------------------------------------------------------
// HordeRadarTest.cpp
//
// Native contract for openQ4 MP-26 tactical radar wire packing, heading-up
// projection, 45-degree chamfered octagonal rim clamping, and elevation cues.
//----------------------------------------------------------------

#include "src/game/mp/HordeRadar.h"

#include <cmath>
#include <cstdio>

namespace {

int failures = 0;

void Check( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", msg );
		failures++;
	}
}

} // namespace

int main() {
	// 1. 32-bit wire packing round-trip across positive/negative coords and all 4 kinds.
	struct sample_t { float x, y, z; int kind; };
	const sample_t samples[] = {
		{ 0.0f, 0.0f, 0.0f, horde::RADAR_REGULAR },
		{ 1024.0f, -2048.0f, 256.0f, horde::RADAR_CHAMPION },
		{ -12340.0f, 9870.0f, -1500.0f, horde::RADAR_BOSS },
		{ 16368.0f, -16384.0f, 4064.0f, horde::RADAR_ALLY },
		{ -16384.0f, 16368.0f, -4096.0f, horde::RADAR_REGULAR },
	};
	for ( const auto &s : samples ) {
		const uint32_t packed = horde::PackRadarContact( s.x, s.y, s.z, s.kind );
		float ux = 0, uy = 0, uz = 0;
		int ukind = -1;
		horde::UnpackRadarContact( packed, ux, uy, uz, ukind );
		Check( ukind == s.kind, "radar contact kind round-trips cleanly" );
		Check( std::fabs( ux - s.x ) <= horde::RADAR_XY_QUANT * 0.51f, "radar x quantization error <= 8u" );
		Check( std::fabs( uy - s.y ) <= horde::RADAR_XY_QUANT * 0.51f, "radar y quantization error <= 8u" );
		Check( std::fabs( uz - s.z ) <= horde::RADAR_Z_QUANT * 0.51f, "radar z quantization error <= 16u" );
	}

	// 2. Heading-up projection: facing +X (yaw=0), target straight ahead maps to (0, -0.5).
	{
		const auto p = horde::ProjectRadarBlip( 0, 0, 0, 0.0f, 700, 0, 0, 1400.0f );
		Check( !p.clamped && std::fabs( p.nx ) < 1e-4f && std::fabs( p.ny + 0.5f ) < 1e-4f,
			"target straight ahead at half range projects to (0, -0.5)" );
		Check( p.elevation == horde::RADAR_LEVEL, "level target reports RADAR_LEVEL" );
	}
	// Facing +X (yaw=0), target at -Y (right of viewer) maps to (+0.5, 0).
	{
		const auto p = horde::ProjectRadarBlip( 0, 0, 0, 0.0f, 0, -700, 180, 1400.0f );
		Check( !p.clamped && std::fabs( p.nx - 0.5f ) < 1e-4f && std::fabs( p.ny ) < 1e-4f,
			"target to right at half range projects to (+0.5, 0)" );
		Check( p.elevation == horde::RADAR_ABOVE, "elevated target (>+96u) reports RADAR_ABOVE" );
	}
	// Facing +Y (yaw=90), target at +Y (straight ahead) maps to (0, -0.5), and +X is to viewer's right.
	{
		const auto ahead = horde::ProjectRadarBlip( 100, 200, 50, 90.0f, 100, 900, -100, 1400.0f );
		Check( !ahead.clamped && std::fabs( ahead.nx ) < 1e-4f && std::fabs( ahead.ny + 0.5f ) < 1e-4f,
			"yaw=90 ahead projects to top" );
		Check( ahead.elevation == horde::RADAR_BELOW, "lower target (<-96u) reports RADAR_BELOW" );
		const auto right = horde::ProjectRadarBlip( 100, 200, 50, 90.0f, 800, 200, 50, 1400.0f );
		Check( !right.clamped && std::fabs( right.nx - 0.5f ) < 1e-4f && std::fabs( right.ny ) < 1e-4f,
			"yaw=90 +X target projects to right" );
	}

	// 3. Octagonal rim clamping: out-of-range diagonal contact clamps flush onto |x|+|y| == 2 - cut.
	{
		const auto diag = horde::ProjectRadarBlip( 0, 0, 0, 0.0f, 4000, -4000, 0, 1400.0f );
		const float diagSum = std::fabs( diag.nx ) + std::fabs( diag.ny );
		Check( diag.clamped, "far diagonal contact is clamped" );
		Check( std::fabs( diagSum - ( 2.0f - horde::RADAR_CHAMFER_RATIO ) ) < 1e-4f,
			"far diagonal contact lands flush on 45-degree chamfered corner" );
		Check( std::fabs( diag.nx - ( -diag.ny ) ) < 1e-4f, "clamping preserves exact 45-degree bearing" );
	}
	// 4. Bandwidth check: full 40-blip packed payload fits in 160 bytes.
	Check( horde::RADAR_MAX_BLIPS * sizeof( uint32_t ) == 160, "max 40-blip radar payload is 160 bytes" );

	// 5. Sweep bearing & arc crossing (including 2*pi -> 0 wraparound).
	{
		const float top = horde::RadarBlipAngle( 0.0f, -1.0f );
		const float right = horde::RadarBlipAngle( 1.0f, 0.0f );
		const float bottom = horde::RadarBlipAngle( 0.0f, 1.0f );
		const float left = horde::RadarBlipAngle( -1.0f, 0.0f );
		Check( std::fabs( top ) < 1e-4f, "straight ahead maps to bearing 0" );
		Check( std::fabs( right - horde::RADAR_TWO_PI * 0.25f ) < 1e-4f, "right maps to pi/2" );
		Check( std::fabs( bottom - horde::RADAR_TWO_PI * 0.5f ) < 1e-4f, "behind maps to pi" );
		Check( std::fabs( left - horde::RADAR_TWO_PI * 0.75f ) < 1e-4f, "left maps to 3*pi/2" );

		Check( horde::RadarAngleInSweep( 1.0f, 1.8f, right ), "clockwise sweep crosses right bearing" );
		Check( !horde::RadarAngleInSweep( 1.8f, 2.5f, right ), "sweep past right does not re-trigger it" );
		Check( horde::RadarAngleInSweep( horde::RADAR_TWO_PI - 0.2f, 0.2f, top ), "wraparound sweep crosses bearing 0" );
		Check( !horde::RadarAngleInSweep( horde::RADAR_TWO_PI - 0.2f, 0.2f, bottom ), "wraparound sweep skips opposite bearing" );

		// Relative sweep crossing: catches fast viewer mouse rotation without firing on snaps (>135 deg).
		Check( horde::RadarBeamCrossed( 1.0f, 1.8f, right, right ), "stationary crossing detects sweep over right" );
		Check( !horde::RadarBeamCrossed( 1.8f, 2.2f, right, right ), "stationary beam past target does not re-trigger" );
		Check( horde::RadarBeamCrossed( horde::RADAR_TWO_PI - 0.15f, 0.15f, top, top ), "wraparound relative crossing detects top" );
		Check( !horde::RadarBeamCrossed( horde::RADAR_TWO_PI - 0.15f, 0.15f, bottom, bottom ), "wraparound relative crossing ignores opposite bearing" );
		// Fast mouse turn right: target bearing swings CCW across a slowly advancing CW beam.
		Check( horde::RadarBeamCrossed( 1.0f, 1.05f, 1.35f, 0.70f ), "fast viewer turn right still triggers radar ping" );
		// Fast mouse turn left: target bearing swings CW across the beam in the opposite relative direction.
		Check( horde::RadarBeamCrossed( 1.0f, 1.05f, 0.70f, 1.35f ), "fast viewer turn left still triggers radar ping" );
		// Instant large snap (>135 deg / 2.356 rad) should be rejected rather than firing spurious pings.
		Check( !horde::RadarBeamCrossed( 1.0f, 1.05f, 2.50f, 5.50f ), "large angle snap (>135 deg) does not false-trigger" );

		// High-uptime sweep angle precision: stays in [0, 2*pi) and advances cleanly at multi-hour uptime.
		const int highUptimeMs = 100000000;	// ~27.8 hours
		const float aHigh0 = horde::RadarSweepAngle( highUptimeMs );
		const float aHigh1 = horde::RadarSweepAngle( highUptimeMs + 100 );
		Check( aHigh0 >= 0.0f && aHigh0 < horde::RADAR_TWO_PI, "high-uptime sweep angle stays in [0, 2*pi)" );
		Check( std::fabs( horde::RadarWrapSignedAngle( aHigh1 - aHigh0 ) - 100.0f * horde::RADAR_SWEEP_RAD_PER_MS ) < 1e-4f,
			"high-uptime sweep angle advances smoothly without float precision jitter" );
	}

	// 6. Phosphor echo decay monotonically fades from 1.0 at scan time to 0.0 at fade duration.
	{
		const float f0 = horde::RadarEchoFade( 0 );
		const float fMid = horde::RadarEchoFade( horde::RADAR_ECHO_FADE_MSEC / 2 );
		const float fEnd = horde::RadarEchoFade( horde::RADAR_ECHO_FADE_MSEC );
		Check( std::fabs( f0 - 1.0f ) < 1e-4f, "fresh scan starts at full alpha" );
		Check( fMid > 0.2f && fMid < 0.6f, "mid-life echo fades smoothly" );
		Check( fEnd == 0.0f && horde::RadarEchoFade( -5 ) == 0.0f, "expired or invalid echo has 0 alpha" );
	}

	std::printf( "HordeRadarTest: 32-bit packing, heading-up projection, chamfered rim clamp, sweep & decay ok (%d failures)\n", failures );
	return failures == 0 ? 0 : 1;
}
