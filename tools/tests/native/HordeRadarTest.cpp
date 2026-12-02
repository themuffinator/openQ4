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

	std::printf( "HordeRadarTest: 32-bit packing, heading-up projection, chamfered rim clamp & elevation ok (%d failures)\n", failures );
	return failures == 0 ? 0 : 1;
}
