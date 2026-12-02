//----------------------------------------------------------------
// HordeSnapshotTest.cpp
//
// Native contract for openQ4 MP-26 monster snapshot encoding and alive-cap
// sizing against MP-08's packet and fragment budgets.
//----------------------------------------------------------------

#include "src/game/mp/HordeSnapshot.h"
#include "src/game/mp/HordeDirector.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

int failures = 0;

void Check( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "FAIL: %s\n", msg );
		failures++;
	}
}

float AngularErrorDeg( float a, float b ) {
	float d = a - b;
	while ( d > 180.0f ) d -= 360.0f;
	while ( d < -180.0f ) d += 360.0f;
	return std::fabs( d );
}

} // namespace

int main() {
	// 1. Exact bit-width accounting for idAI::WriteToSnapshot (protocol 2.42).
	const int full0 = horde::FullMonsterPayloadBits( 0 );
	const int full4 = horde::FullMonsterPayloadBits( 4 );
	Check( full0 == ( 96 + 16 + 16 + 3 + 2 + 4 * 11 ), "full payload with 0 active anims matches exact bit layout (177 bits)" );
	Check( full4 == ( 96 + 16 + 16 + 3 + 2 + 4 * 76 ), "full payload with 4 active anims matches exact bit layout (437 bits)" );
	Check( horde::FullMonsterBytes( 4 ) == 65, "worst-case full monster snapshot record is 65 bytes (55 payload + 10 framing)" );

	// 2. Delta compression efficiency: idle vs steady movement vs transition.
	const int idleBytes = horde::DeltaMonsterBytes( false, false, false, false, false, 2, 0 );
	const int moveBytes = horde::DeltaMonsterBytes( true, true, false, false, false, 2, 0 );
	const int transBytes = horde::DeltaMonsterBytes( true, true, true, false, false, 2, 1 );
	Check( idleBytes <= 7, "idle monster delta fits in <= 7 bytes including framing" );
	Check( moveBytes <= 22, "steady moving monster delta fits in <= 22 bytes including framing" );
	Check( transBytes <= 34, "moving + damaged + anim transition delta fits in <= 34 bytes" );

	// 3. Alive-cap derivation against MP-08's 1132-byte fragment size and 12288-byte cap.
	const int derivedCap = horde::MaxSafeAliveForBudget();
	const horde::settings_t defaults;
	Check( derivedCap == 32, "derived worst-case 3-fragment full-burst alive cap is exactly 32" );
	Check( defaults.maxAlive <= derivedCap, "default g_hordeMaxAlive (24) fits within derived snapshot alive cap" );
	Check( defaults.lateAliveCap <= derivedCap, "default g_hordeLateMaxAlive (32) matches derived snapshot alive cap" );

	// 4. Live frame bandwidth envelope at early cap (24) and late cap (32).
	const int steady24 = horde::EstimateHordeSnapshotBytes( 0, 8, 14, 2 );
	const int steady32 = horde::EstimateHordeSnapshotBytes( 0, 12, 18, 2 );
	const int burst32 = horde::EstimateHordeSnapshotBytes( 32, 0, 0, 0 );
	Check( steady24 <= 2 * horde::MP08_FRAGMENT_BYTES,
		"24 living monsters steady-state snapshot fits in <= 2 MP-08 fragments (2264 B)" );
	Check( steady32 <= 3 * horde::MP08_FRAGMENT_BYTES,
		"32 living monsters steady-state snapshot fits in <= 3 MP-08 fragments (3396 B)" );
	Check( burst32 <= 3 * horde::MP08_FRAGMENT_BYTES,
		"32 worst-case full-state monsters still fit inside 3 MP-08 fragments (3396 B)" );
	Check( burst32 * 3 <= horde::MP08_UNRELIABLE_CAP,
		"32-monster full burst uses under a third of the 12288-byte unreliable snapshot cap" );

	// 5. Quantization & sanitization round-trips (yaw 16-bit, health 16-bit, anim & rate).
	const float testAngles[] = { -180.0f, -135.25f, -90.0f, -0.1f, 0.0f, 45.5f, 179.9f, 180.0f, 270.0f, 359.5f };
	for ( float yaw : testAngles ) {
		const uint16_t enc = horde::EncodeYaw16( yaw );
		const float dec = horde::DecodeYaw16( enc );
		Check( dec > -180.0f && dec <= 180.0f, "decoded 16-bit yaw lies in (-180, 180]" );
		Check( AngularErrorDeg( yaw, dec ) < 0.01f, "16-bit yaw round-trip error < 0.01 deg" );
	}
	Check( horde::ClampHealth16( -50000 ) == -32768, "health clamps at int16 min" );
	Check( horde::ClampHealth16( 50000 ) == 32767, "health clamps at int16 max" );
	Check( horde::ClampHealth16( 3600 ) == 3600, "boss health 3600 round-trips exactly" );
	Check( horde::SanitizeAnimNum( -1 ) == 0 && horde::SanitizeAnimNum( 2048 ) == 0, "out-of-range anim clamped to 0" );
	Check( horde::SanitizeAnimNum( 2047 ) == 2047, "max 11-bit anim 2047 preserved" );
	Check( horde::SanitizeAnimRate( 0.0f ) == 1.0f && horde::SanitizeAnimRate( -2.0f ) == 1.0f &&
		horde::SanitizeAnimRate( 32.0f ) == 1.0f && horde::SanitizeAnimRate( std::nanf( "" ) ) == 1.0f,
		"invalid anim rates sanitize to 1.0" );
	Check( std::fabs( horde::SanitizeAnimRate( 1.35f ) - 1.35f ) < 1e-6f, "champion playback rate 1.35x preserved" );

	std::printf( "HordeSnapshotTest: full=%dB idle=%dB move=%dB trans=%dB steady24=%dB steady32=%dB burst32=%dB cap=%d (%d failures)\n",
		horde::FullMonsterBytes( 4 ), idleBytes, moveBytes, transBytes, steady24, steady32, burst32, derivedCap, failures );
	return failures == 0 ? 0 : 1;
}
