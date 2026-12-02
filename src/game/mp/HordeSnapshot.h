//----------------------------------------------------------------
// HordeSnapshot.h
//
// openQ4 MP-26: dependency-free monster snapshot layout and MP-08 packet
// budget model.  Included by both src/game/ai/AI_Network.cpp (the wire
// writer/reader) and tools/tests/native/HordeSnapshotTest.cpp so the bit
// layout and alive-cap derivation cannot drift apart.
//----------------------------------------------------------------

#ifndef __MP_HORDE_SNAPSHOT_H__
#define __MP_HORDE_SNAPSHOT_H__

#include <cmath>
#include <cstdint>

namespace horde {

inline int SnapMin( int a, int b ) { return a < b ? a : b; }
inline int SnapMax( int a, int b ) { return a > b ? a : b; }

// Protocol 2.42 entity block layout for idAI (mirrored verbatim by AI_Network.cpp)
constexpr int AI_NET_FLAG_DEAD_BIT		= 1 << 0;
constexpr int AI_NET_FLAG_HIDDEN_BIT	= 1 << 1;
constexpr int AI_NET_FLAG_RAGDOLL_BIT	= 1 << 2;
constexpr int AI_NET_FLAG_BITS			= 3;
constexpr int AI_NET_MARKER_BITS		= 2;
constexpr int AI_NET_ANIM_CHANNELS		= 4;
constexpr int AI_NET_ANIM_BITS			= 11;		// 2047 anims per model
constexpr int AI_NET_MAX_ANIM			= ( 1 << AI_NET_ANIM_BITS ) - 1;

// Field bit widths in idAI::WriteToSnapshot / ReadFromSnapshot
constexpr int SNAP_ORIGIN_AXIS_BITS		= 32;		// WriteFloat
constexpr int SNAP_YAW_BITS				= 16;		// WriteBits(..., 16)
constexpr int SNAP_HEALTH_BITS			= 16;		// WriteShort
constexpr int SNAP_CYCLE_BITS			= 1;		// WriteBits(..., 1)
constexpr int SNAP_STARTTIME_BITS		= 32;		// WriteLong
constexpr int SNAP_RATE_BITS			= 32;		// WriteFloat

// MP-08 network transport constants (src/framework/async/MsgChannel.h/.cpp, protocol 2.42)
constexpr int MP08_FRAGMENT_BYTES		= 1132;		// fits 1280-byte IPv4/IPv6 MTU
constexpr int MP08_MAX_MESSAGE_BYTES	= 16384;	// MAX_MESSAGE_SIZE
constexpr int MP08_RELIABLE_RESERVE		= MP08_MAX_MESSAGE_BYTES / 4;
constexpr int MP08_UNRELIABLE_CAP		= MP08_MAX_MESSAGE_BYTES - MP08_RELIABLE_RESERVE;	// 12288 bytes

// Per-entity snapshot framing overhead in idGameLocal::ServerWriteSnapshot
// (entityNum + spawnId/entityDef/delta header bits).
constexpr int ENTITY_FRAMING_BYTES_FULL		= 10;
constexpr int ENTITY_FRAMING_BYTES_DELTA	= 4;

// Default reservation inside a Horde snapshot frame for players, projectiles,
// pickups, gameState and snapshot headers before sizing monster capacity.
constexpr int HORDE_NON_MONSTER_RESERVE_BYTES	= 1300;
// Target upper bound on worst-case full-burst fragments (3 * 1132 = 3396 B,
// keeping steady-state 20 Hz updates well under ~2.2 fragments / ~45 KB/s).
constexpr int HORDE_TARGET_MAX_FRAGMENTS		= 3;

inline int BitsToBytesCeil( int bits ) {
	return bits <= 0 ? 0 : ( bits + 7 ) / 8;
}

// Exact payload bit size of a full (non-delta) idAI snapshot record with
// `activeAnimChannels` in [0..AI_NET_ANIM_CHANNELS] playing anim > 0.
inline int FullMonsterPayloadBits( int activeAnimChannels ) {
	const int active = SnapMax( 0, SnapMin( AI_NET_ANIM_CHANNELS, activeAnimChannels ) );
	const int inactive = AI_NET_ANIM_CHANNELS - active;
	const int baseBits = 3 * SNAP_ORIGIN_AXIS_BITS + SNAP_YAW_BITS + SNAP_HEALTH_BITS +
		AI_NET_FLAG_BITS + AI_NET_MARKER_BITS;
	const int activeAnimBits = active * ( AI_NET_ANIM_BITS + SNAP_CYCLE_BITS + SNAP_STARTTIME_BITS + SNAP_RATE_BITS );
	const int inactiveAnimBits = inactive * AI_NET_ANIM_BITS;
	return baseBits + activeAnimBits + inactiveAnimBits;
}

inline int FullMonsterBytes( int activeAnimChannels ) {
	return BitsToBytesCeil( FullMonsterPayloadBits( activeAnimChannels ) ) + ENTITY_FRAMING_BYTES_FULL;
}

// Exact idBitMsgDelta bit cost for an incremental monster update: each field
// writes 1 bit when unchanged, or (1 + fieldBits) when changed.
inline int DeltaMonsterPayloadBits( bool moved, bool turned, bool healthChanged,
	bool flagsChanged, bool markerChanged, int activeAnimChannels, int animTransitions ) {
	const int active = SnapMax( 0, SnapMin( AI_NET_ANIM_CHANNELS, activeAnimChannels ) );
	const int changed = SnapMax( 0, SnapMin( active, animTransitions ) );
	const int unchangedActive = active - changed;
	const int inactive = AI_NET_ANIM_CHANNELS - active;

	int bits = 0;
	bits += 3 * ( moved ? ( 1 + SNAP_ORIGIN_AXIS_BITS ) : 1 );
	bits += turned ? ( 1 + SNAP_YAW_BITS ) : 1;
	bits += healthChanged ? ( 1 + SNAP_HEALTH_BITS ) : 1;
	bits += flagsChanged ? ( 1 + AI_NET_FLAG_BITS ) : 1;
	bits += markerChanged ? ( 1 + AI_NET_MARKER_BITS ) : 1;
	// Unchanged inactive channels: 1 delta bit for anim == 0.
	bits += inactive * 1;
	// Unchanged active channels: 4 delta bits (anim, cycle, startTime, rate).
	bits += unchangedActive * 4;
	// Transitioned active channels: all 4 sub-fields written with delta bits.
	bits += changed * ( 4 + AI_NET_ANIM_BITS + SNAP_CYCLE_BITS + SNAP_STARTTIME_BITS + SNAP_RATE_BITS );
	return bits;
}

inline int DeltaMonsterBytes( bool moved, bool turned, bool healthChanged,
	bool flagsChanged, bool markerChanged, int activeAnimChannels, int animTransitions ) {
	return BitsToBytesCeil( DeltaMonsterPayloadBits( moved, turned, healthChanged, flagsChanged, markerChanged,
		activeAnimChannels, animTransitions ) ) + ENTITY_FRAMING_BYTES_DELTA;
}

// Estimates total unreliable snapshot bytes for a Horde frame.
inline int EstimateHordeSnapshotBytes( int fullSpawns, int movingWithAnim, int movingSteady, int idle,
	int reservedNonMonsterBytes = HORDE_NON_MONSTER_RESERVE_BYTES ) {
	const int fullB = SnapMax( 0, fullSpawns ) * FullMonsterBytes( AI_NET_ANIM_CHANNELS );
	const int moveAnimB = SnapMax( 0, movingWithAnim ) * DeltaMonsterBytes( true, true, true, false, false, 2, 1 );
	const int moveSteadyB = SnapMax( 0, movingSteady ) * DeltaMonsterBytes( true, true, false, false, false, 2, 0 );
	const int idleB = SnapMax( 0, idle ) * DeltaMonsterBytes( false, false, false, false, false, 2, 0 );
	return SnapMax( 0, reservedNonMonsterBytes ) + fullB + moveAnimB + moveSteadyB + idleB;
}

// Derives the safe living-monster cap from the measured worst-case full-state
// monster cost so even a simultaneous full-baseline burst stays within
// `maxFragments` MP-08 fragments (3 * 1132 - 1300 = 2096 B -> 2096 / 65 = 32).
inline int MaxSafeAliveForBudget( int maxFragments = HORDE_TARGET_MAX_FRAGMENTS,
	int reservedNonMonsterBytes = HORDE_NON_MONSTER_RESERVE_BYTES ) {
	const int budgetBytes = SnapMin( MP08_UNRELIABLE_CAP, SnapMax( 1, maxFragments ) * MP08_FRAGMENT_BYTES );
	const int availBytes = SnapMax( 0, budgetBytes - SnapMax( 0, reservedNonMonsterBytes ) );
	const int worstPerMonster = FullMonsterBytes( AI_NET_ANIM_CHANNELS );
	return SnapMax( 1, availBytes / worstPerMonster );
}

// Quantization / clamping helpers matching idAI::WriteToSnapshot & ReadFromSnapshot.
inline uint16_t EncodeYaw16( float yawDegrees ) {
	const int raw = static_cast<int>( yawDegrees * ( 65536.0f / 360.0f ) );
	return static_cast<uint16_t>( raw & 0xffff );
}

inline float DecodeYaw16( uint16_t encoded ) {
	float angle = static_cast<float>( encoded ) * ( 360.0f / 65536.0f );
	while ( angle > 180.0f ) {
		angle -= 360.0f;
	}
	while ( angle <= -180.0f ) {
		angle += 360.0f;
	}
	return angle;
}

inline int16_t ClampHealth16( int health ) {
	return static_cast<int16_t>( SnapMax( -32768, SnapMin( 32767, health ) ) );
}

inline float SanitizeAnimRate( float rate ) {
	if ( !( rate > 0.0f ) || rate > 16.0f ) {
		return 1.0f;
	}
	return rate;
}

inline int SanitizeAnimNum( int anim ) {
	if ( anim < 0 || anim > AI_NET_MAX_ANIM ) {
		return 0;
	}
	return anim;
}

} // namespace horde

#endif // __MP_HORDE_SNAPSHOT_H__
