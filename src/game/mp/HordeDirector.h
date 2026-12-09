// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
//----------------------------------------------------------------
// HordeDirector.h
//
// openQ4 MP-26: the asset-free half of Horde, the co-operative wave mode.
//
// Everything that decides WHAT a wave contains, HOW monsters weigh targets,
// HOW adaptive pressure paces spawning and WHAT kills drop lives here and
// nothing that decides WHERE or HOW entities reach the world: the roster and
// boss tables, the per-wave point budget and its taper past the content peak,
// fighter and map scaling, adaptive pacing, spawn bursts, the alive cap,
// unlock waves with featured first spawns, roster variety, champions, themed
// waves, opt-in wildcard waves, the boss schedule, strategy-driven targeting,
// kill-streak momentum and profiled loot drops.
//
// The shape follows Muff Mode's Horde for the Quake II Rerelease (MMREX,
// mm_horde*.cpp, mm_horde_ai_rules.h, mm_horde_tables.cpp), adapted to
// Quake 4's Strogg rather than copied: Quake 4 monsters are fewer, tougher
// and costlier to send to a client, so the budget starts lower and the alive
// cap is smaller.
//
// The header depends only on the C++ standard library so the native contract
// test (tools/tests/native/HordeDirectorTest.cpp) drives the exact code the
// game module runs, with fixed seeds.
//----------------------------------------------------------------
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace horde {

// what a roster entry needs before it may be picked
enum monsterFlags_t {
	MF_AWAKENING	= 1 << 0,	// needs The Awakening's content mounted on the server
	MF_SWARM		= 1 << 1,	// cheap, numerous
	MF_MELEE		= 1 << 2,	// closes in to fight
	MF_HEAVY		= 1 << 3,	// slow and tough
	MF_RANGED		= 1 << 4,	// prefers to shoot from range
};

// AAS hull a roster entry paths with; matches def/aas.def's file extensions
enum aasSize_t {
	AAS_SIZE_32 = 0,
	AAS_SIZE_48,
	AAS_SIZE_96,
	AAS_SIZE_COUNT
};

inline const char *AasSizeName( int size ) {
	static const char *const names[ AAS_SIZE_COUNT ] = { "aas32", "aas48", "aas96" };
	return ( size >= 0 && size < AAS_SIZE_COUNT ) ? names[ size ] : "";
}

struct monsterType_t {
	const char *	classname;
	int				unlockWave;		// first wave it may appear in
	int				lastWave;		// last wave it is picked by weight (0 = no limit)
	int				cost;			// budget points per spawn
	float			weight;			// pick weight on its unlock wave
	float			weightPerWave;	// added per wave after unlock
	int				flags;			// monsterFlags_t
	int				aasSize;		// aasSize_t
};

// Quake 4's Strogg first, then The Awakening's additions.  Bosses are not in
// this table; they come from bossProfiles below.  Append only: a type index is
// carried in the wave plan and in the native test's expected sequences.
static const monsterType_t monsterTypes[] = {
	// chaff
	{ "monster_strogg_marine",			1, 12, 1, 1.00f, -0.09f, MF_SWARM | MF_RANGED,	AAS_SIZE_32 },
	{ "monster_failed_transfer",		1, 10, 1, 0.70f, -0.06f, MF_SWARM | MF_MELEE,	AAS_SIZE_32 },
	{ "monster_strogg_marine_sgun",		2, 14, 1, 0.85f, -0.07f, MF_SWARM | MF_RANGED,	AAS_SIZE_32 },
	{ "monster_slimy_transfer",			3, 10, 1, 0.60f, -0.05f, MF_SWARM | MF_MELEE,	AAS_SIZE_32 },
	// early
	{ "monster_tactical",				2,  0, 2, 0.90f, -0.02f, MF_RANGED,				AAS_SIZE_32 },
	{ "monster_strogg_marine_mgun",		3,  0, 2, 0.90f, -0.02f, MF_RANGED,				AAS_SIZE_32 },
	{ "monster_grunt",					3,  0, 2, 1.05f,  0.03f, MF_MELEE,				AAS_SIZE_48 },
	{ "monster_tactical_railgun",		4,  0, 2, 0.70f,  0.04f, MF_RANGED,				AAS_SIZE_32 },
	// mid
	{ "monster_berserker",				5,  0, 3, 0.90f,  0.06f, MF_MELEE,				AAS_SIZE_48 },
	{ "monster_gunner",					5,  0, 3, 0.90f,  0.06f, MF_RANGED,				AAS_SIZE_48 },
	{ "monster_iron_maiden",			6,  0, 3, 0.75f,  0.05f, MF_RANGED,				AAS_SIZE_32 },
	{ "monster_gladiator",				7,  0, 4, 0.90f,  0.14f, MF_HEAVY | MF_RANGED,	AAS_SIZE_48 },
	// heavy
	{ "monster_lt_tank",				8,  0, 5, 0.90f,  0.15f, MF_HEAVY,				AAS_SIZE_48 },
	{ "monster_hh_tank",				9,  0, 5, 0.90f,  0.15f, MF_HEAVY | MF_RANGED,	AAS_SIZE_48 },
	// The Awakening
	{ "monster_q4x_grunt_elite",		5,  0, 3, 0.70f,  0.06f, MF_AWAKENING | MF_MELEE,				AAS_SIZE_48 },
	{ "monster_q4x_retch",				6,  0, 3, 0.75f,  0.05f, MF_AWAKENING | MF_RANGED,				AAS_SIZE_96 },
	{ "monster_q4x_gunner_elite",		8,  0, 4, 0.80f,  0.12f, MF_AWAKENING | MF_RANGED,				AAS_SIZE_48 },
	{ "monster_q4x_walker",				10, 0, 6, 0.85f,  0.15f, MF_AWAKENING | MF_HEAVY | MF_RANGED,	AAS_SIZE_32 },
	{ "monster_q4x_tank",				11, 0, 7, 0.80f,  0.15f, MF_AWAKENING | MF_HEAVY,				AAS_SIZE_48 },
};
static const int NUM_MONSTER_TYPES = sizeof( monsterTypes ) / sizeof( monsterTypes[ 0 ] );
static const int MAX_MONSTER_TYPES = 32;

struct bossProfile_t {
	const char *	id;				// stable name for logs, g_hordeBossForce and the native test
	const char *	classname;
	const char *	nameString;		// #str_ id announced with the boss
	int				unlockWave;
	int				cost;			// budget points the boss takes from its wave
	float			healthMult;		// on top of the entityDef's health, before fighter scaling
	int				flags;			// monsterFlags_t (MF_AWAKENING)
	int				aasSize;
};

// Quake 4's large Strogg that fit a multiplayer arena; Harvester and the
// Stream Protector need hulls (aas250, aas128) no stock arena has.
static const bossProfile_t bossProfiles[] = {
	{ "gladiator",	"monster_gladiator",		"#str_41440",  6, 12, 4.0f, 0,				AAS_SIZE_48 },
	{ "hovertank",	"monster_big_hh_tank",		"#str_41441",  6, 12, 2.0f, 0,				AAS_SIZE_96 },
	{ "guardian",	"monster_network_guardian",	"#str_41442", 12, 18, 0.5f, 0,				AAS_SIZE_48 },
	{ "makron",		"monster_makron_jr",		"#str_41443", 18, 20, 1.0f, 0,				AAS_SIZE_96 },
	{ "valkaryne",	"monster_q4x_valkaryne",	"#str_41444", 12, 18, 0.8f, MF_AWAKENING,	AAS_SIZE_48 },
	{ "painlord",	"monster_q4x_pain_lord",	"#str_41445", 18, 22, 0.4f, MF_AWAKENING,	AAS_SIZE_96 },
};
static const int NUM_BOSS_PROFILES = sizeof( bossProfiles ) / sizeof( bossProfiles[ 0 ] );

/*
================
Boss Arena Sizing Requirements (evaluated on map load)

AAS areas are already Minkowski-eroded by the boss's hull half-width, so floor
area, open movement width, and spatial spans measure usable movement room beyond
the boss's own body. Every boss requires not only static fit, but enough open
width, contiguous floor space, maneuverable span, ceiling clearance (especially
for hover/flight phases), and reachability into the playable map to fight
without getting wedged in cramped rooms or corridors.
================
*/
struct bossArenaReq_t {
	float	minFloorArea;		// connected maneuverable eroded floor area (sq units)
	float	minOpenWidth;		// rotation-invariant 2D open center-travel diameter (units)
	float	minMajorSpan;		// connected arena extent along primary horizontal axis (units)
	float	minMinorSpan;		// connected arena extent along orthogonal horizontal axis (units)
	float	minClearanceZ;		// usable floor-to-ceiling clearance for the boss's footprint (units)
	float	minSpawnReachFrac;	// minimum share of map player spawns reachable from the arena
	float	extraHeadroomZ;		// extra headroom above physical hull height (hover, flight, leaps)
	bool	usesFlight;			// true if boss hovers or has a flying combat phase
};

struct bossArenaMetrics_t {
	float	floorArea = 0.0f;
	float	openWidth = 0.0f;
	float	majorSpan = 0.0f;
	float	minorSpan = 0.0f;
	float	clearanceZ = 0.0f;
	float	spawnReachFrac = 0.0f;
	int		navigableAreas = 0;
	int		validSpots = 0;
};

enum bossArenaReject_t {
	BOSS_ARENA_OK = 0,
	BOSS_ARENA_NO_AAS,
	BOSS_ARENA_NO_FIT,
	BOSS_ARENA_TOO_SMALL_AREA,
	BOSS_ARENA_TOO_NARROW,
	BOSS_ARENA_TOO_CRAMPED_SPAN,
	BOSS_ARENA_LOW_CEILING,
	BOSS_ARENA_ISOLATED,
};

// Indexed in exact step with bossProfiles[].
// floorArea, openWidth, majorSpan, and minorSpan all describe the single best
// contiguous navigable combat room/arena (in eroded boss movement space,
// stopping at both walls and unwalkable ledges/drop-offs) rather than summing
// disconnected hallways across the whole map.
static const bossArenaReq_t bossArenaReqs[ NUM_BOSS_PROFILES ] = {
	// gladiator  (aas48, 48x48x88 ground walker: ~200x250+ physical open room)
	{ 28000.0f, 150.0f, 200.0f, 150.0f, 104.0f, 0.35f,  16.0f, false },
	// hovertank  (aas96, 94x94x96 hovering tank: ~300x345+ physical open arena + headroom)
	{ 48000.0f, 200.0f, 250.0f, 200.0f, 152.0f, 0.35f,  56.0f, true  },
	// guardian   (aas48, 48x48x88 ground + MOVETYPE_FLY strafe: ~280x330+ physical tall arena)
	{ 65000.0f, 230.0f, 280.0f, 230.0f, 200.0f, 0.35f, 112.0f, true  },
	// makron     (aas96, 96x96x96 ground + flying Phase 2: ~335x395+ physical tall arena)
	{ 68000.0f, 240.0f, 300.0f, 240.0f, 200.0f, 0.35f, 104.0f, true  },
	// valkaryne  (aas48, Awakening ground boss with leap/jump-back/shockwave)
	{ 42000.0f, 185.0f, 240.0f, 185.0f, 128.0f, 0.35f,  40.0f, false },
	// painlord   (aas96, Awakening heavy fast ground boss)
	{ 52000.0f, 210.0f, 260.0f, 210.0f, 120.0f, 0.35f,  24.0f, false },
};

inline const bossArenaReq_t &BossArenaRequirements( int bossIndex ) {
	if ( bossIndex < 0 || bossIndex >= NUM_BOSS_PROFILES ) {
		return bossArenaReqs[ 0 ];
	}
	return bossArenaReqs[ bossIndex ];
}

inline const char *BossArenaRejectName( bossArenaReject_t reason ) {
	switch ( reason ) {
		case BOSS_ARENA_OK:					return "ok";
		case BOSS_ARENA_NO_AAS:				return "no AAS navigation";
		case BOSS_ARENA_NO_FIT:				return "no fitting spawn spot";
		case BOSS_ARENA_TOO_SMALL_AREA:		return "arena floor area too small";
		case BOSS_ARENA_TOO_NARROW:			return "arena too narrow to maneuver";
		case BOSS_ARENA_TOO_CRAMPED_SPAN:	return "arena dimensions too cramped";
		case BOSS_ARENA_LOW_CEILING:		return "ceiling clearance too low";
		case BOSS_ARENA_ISOLATED:			return "arena isolated from playable spawns";
		default:							return "insufficient arena";
	}
}

inline bossArenaReject_t EvaluateBossArena( const bossArenaReq_t &req, const bossArenaMetrics_t &m ) {
	if ( m.navigableAreas <= 0 ) {
		return BOSS_ARENA_NO_FIT;
	}
	if ( m.floorArea < req.minFloorArea ) {
		return BOSS_ARENA_TOO_SMALL_AREA;
	}
	if ( m.openWidth < req.minOpenWidth ) {
		return BOSS_ARENA_TOO_NARROW;
	}
	if ( m.majorSpan < req.minMajorSpan || m.minorSpan < req.minMinorSpan ) {
		return BOSS_ARENA_TOO_CRAMPED_SPAN;
	}
	if ( m.clearanceZ < req.minClearanceZ ) {
		return BOSS_ARENA_LOW_CEILING;
	}
	if ( m.spawnReachFrac < req.minSpawnReachFrac ) {
		return BOSS_ARENA_ISOLATED;
	}
	return BOSS_ARENA_OK;
}

// Normalized bottleneck score for ranking arenas (values >= 1.0 satisfy every
// metric; values < 1.0 show how close the tightest failing metric came).
inline float BossArenaScore( const bossArenaReq_t &req, const bossArenaMetrics_t &m ) {
	if ( m.navigableAreas <= 0 ) {
		return 0.0f;
	}
	auto ratio = []( float actual, float required ) -> float {
		return required > 0.0f ? ( actual / required ) : 1.0f;
	};
	float bottleneck = ratio( m.floorArea, req.minFloorArea );
	bottleneck = (std::min)( bottleneck, ratio( m.openWidth, req.minOpenWidth ) );
	bottleneck = (std::min)( bottleneck, ratio( m.majorSpan, req.minMajorSpan ) );
	bottleneck = (std::min)( bottleneck, ratio( m.minorSpan, req.minMinorSpan ) );
	bottleneck = (std::min)( bottleneck, ratio( m.clearanceZ, req.minClearanceZ ) );
	bottleneck = (std::min)( bottleneck, ratio( m.spawnReachFrac, req.minSpawnReachFrac ) );
	return bottleneck;
}

enum waveTheme_t {
	THEME_NONE = 0,
	THEME_SWARM,		// chaff only, a bigger budget
	THEME_MELEE,		// everything closes in
	THEME_HEAVY,		// few, tough, a smaller budget
	THEME_COUNT
};

struct themeInfo_t {
	int				minWave;
	float			budgetMult;
	int				requiredFlags;	// every pick must carry one of these
	const char *	banner;			// #str_ id
};

static const themeInfo_t themeInfo[ THEME_COUNT ] = {
	{ 0, 1.00f, 0,			"" },
	{ 3, 1.30f, MF_SWARM,	"#str_41430" },
	{ 4, 1.10f, MF_MELEE,	"#str_41431" },
	{ 7, 0.80f, MF_HEAVY,	"#str_41432" },
};

/*
================
Opt-in Wildcard Waves (after MMREX's Wildcard Waves)

Disabled by default (wildcardChance = 0). When enabled, a Wildcard replaces
theme, roster trim, featured spawns and champion rolls for that wave so
modifiers never stack, and never alters boss units.
================
*/
enum wildcard_t {
	WILDCARD_NONE = 0,
	WILDCARD_CLONE_ARMY,		// one eligible regular monster type fills the wave
	WILDCARD_GLASS_CANNON,		// fragile but lethal regular monsters
	WILDCARD_LOW_GRAVITY,		// 55% gravity on fighters and monsters for this wave
	WILDCARD_PINBALL_NIGHT,		// 65% gravity, 3x knockback on fighters, 85% monster damage
	WILDCARD_GAUNTLET_STORM,	// 4x player gauntlet damage against non-boss monsters
	WILDCARD_GET_OVER_HERE,		// 85% regular monster damage + capped pull toward attacker
	WILDCARD_COUNT
};

struct wildcardInfo_t {
	const char *	id;
	const char *	banner;			// #str_ id
	int				minWave;
	int				weight;
	float			healthMult;
	float			damageMult;
	float			gravityScale;
	float			knockbackMult;
	float			gauntletMult;
	float			nonGauntletMult;
	bool			pullOnHit;
};

static const wildcardInfo_t wildcardInfo[ WILDCARD_COUNT ] = {
	{ "none",			"",				0, 0, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, false },
	{ "clone_army",		"#str_41450",	3, 7, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, false },
	{ "glass_cannon",	"#str_41451",	4, 8, 0.45f, 1.75f, 1.00f, 1.00f, 1.00f, 1.00f, false },
	{ "low_gravity",	"#str_41452",	3, 4, 1.00f, 1.00f, 0.55f, 1.00f, 1.00f, 1.00f, false },
	{ "pinball_night",	"#str_41453",	4, 4, 1.00f, 0.85f, 0.65f, 3.00f, 1.00f, 1.00f, false },
	{ "gauntlet_storm",	"#str_41454",	3, 5, 1.00f, 1.00f, 1.00f, 1.00f, 4.00f, 0.65f, false },
	{ "get_over_here",	"#str_41455",	4, 4, 1.00f, 0.85f, 1.00f, 1.00f, 1.00f, 1.00f, true  },
};

inline const wildcardInfo_t &WildcardInfo( int wildcard ) {
	if ( wildcard <= WILDCARD_NONE || wildcard >= WILDCARD_COUNT ) {
		return wildcardInfo[ WILDCARD_NONE ];
	}
	return wildcardInfo[ wildcard ];
}

/*
================
settings_t

Defaults are the game's cvar defaults; the game copies its cvars in each wave.
================
*/
struct settings_t {
	// budget: calm early waves that build steady momentum up to the content peak
	int		pointsBase = 6;
	int		pointsPerWave = 5;
	int		contentPeakWave = 12;
	float	lateBudgetFactor = 0.6f;	// share of pointsPerWave added per wave past the peak
	// scaling
	float	playerScaleFactor = 0.4f;	// each extra fighter adds this much of the budget
	int		playerScaleMax = 8;
	float	mapScaleRef = 3000.0f;		// spawn spread diagonal that means "normal sized"
	float	mapScaleFactor = 0.5f;
	// pacing (milliseconds, baseline mid/late wave; WavePacingScale eases early waves)
	int		spawnIntervalMin = 400;
	int		spawnIntervalMax = 800;
	int		burstCount = 5;
	int		burstRest = 2000;
	int		firstSpawnDelay = 500;
	// population: ramps steadily from earlyAliveMin on wave 1 up to maxAlive, then lateAliveCap
	int		earlyAliveMin = 6;
	int		maxAlive = 24;
	int		lateAlivePerWave = 1;
	int		lateAliveCap = 32;
	// roster
	int		featuredSpawns = 2;
	int		waveMinTypes = 2;
	int		waveTypeRamp = 3;			// one more required type every N waves
	float	weightFloor = 0.12f;
	// themes
	bool	themedWaves = true;
	float	themeChance = 0.2f;
	int		themeMinWave = 4;
	// wildcards (opt-in)
	float	wildcardChance = 0.0f;
	bool	wildcardAllowBossWaves = false;
	// champions (held off during the relaxed waves 1-3 opening)
	bool	champions = true;
	bool	championForce = false;
	int		championMaxPerRun = 2;
	float	championChance = 0.6f;
	int		championMinWave = 4;
	float	championHealthMult = 3.0f;
	int		championHealthFloor = 300;
	int		championHealthPerWave = 10;
	int		championHealthFloorCap = 600;	// the floor stops growing here (wave 30)
	float	championDamageMult = 1.5f;
	float	championSpeedMult = 1.2f;
	// bosses
	bool	bossWaves = true;
	int		bossMinWave = 6;
	int		bossInterval = 6;
	int		bossTierWindow = 3;
	int		bossRepeatWindow = 2;
	float	bossBudgetMult = 0.8f;
	float	bossHealthPerFighter = 0.25f;
	float	bossHealthPerWave = 0.03f;		// after the boss unlocks
	float	bossHealthWaveCap = 0.5f;		// at most +50% from waves
	float	bossDamageMult = 1.15f;			// base boss outgoing damage multiplier
	float	bossDamagePerWave = 0.015f;		// after the boss unlocks
	float	bossDamageWaveCap = 0.35f;		// at most +35% from waves
};

/*
================
random_t

A small deterministic generator so a fixed seed reproduces a run on every
platform; idRandom's sequence is not part of any contract.
================
*/
class random_t {
public:
	explicit	random_t( uint32_t seed = 0x9e3779b9u ) { Seed( seed ); }
	void		Seed( uint32_t seed ) { state = seed ? seed : 0x9e3779b9u; }
	uint32_t	Next( void ) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return state;
	}
	// [0, 1)
	float		Float( void ) { return ( Next() >> 8 ) * ( 1.0f / 16777216.0f ); }
	// [0, n)
	int			Int( int n ) { return n > 0 ? int( Next() % uint32_t( n ) ) : 0; }
	int			Range( int lo, int hi ) { return hi > lo ? lo + Int( hi - lo + 1 ) : lo; }
	uint32_t	State( void ) const { return state; }
private:
	uint32_t	state;
};

/*
================
Scaling
================
*/
inline float PlayerMultiplier( const settings_t &s, int fighters ) {
	const int counted = (std::max)( 1, (std::min)( fighters, (std::max)( 1, s.playerScaleMax ) ) );
	return 1.0f + ( counted - 1 ) * (std::max)( 0.0f, s.playerScaleFactor );
}

// diagonal: the bounding box diagonal of the map's player spawns, in units
inline float MapMultiplier( const settings_t &s, float diagonal ) {
	if ( !( diagonal > 0.0f ) || !( s.mapScaleRef > 0.0f ) ) {
		return 1.0f;
	}
	const float ratio = diagonal / s.mapScaleRef;
	return (std::min)( 2.0f, (std::max)( 0.5f, 1.0f + ( ratio - 1.0f ) * s.mapScaleFactor ) );
}

/*
================
WaveBudget

Calm opening waves (waves 1-4 eased smoothly by WaveOpeningBudgetScale) that
build steady wave-to-wave momentum up to the content peak; past the peak each
wave adds a reduced share of pointsPerWave so endless runs escalate cleanly
without outrunning the alive cap.  Scaled by fighter count and map size.
================
*/
inline float WaveOpeningBudgetScale( int wave ) {
	switch ( wave ) {
		case 1: return 0.55f;
		case 2: return 0.70f;
		case 3: return 0.84f;
		case 4: return 0.94f;
		default: return 1.00f;
	}
}

inline int BaseWaveBudget( const settings_t &s, int wave ) {
	wave = (std::max)( 1, wave );
	const int peak = (std::max)( 1, s.contentPeakWave );
	float budget;
	if ( wave <= peak ) {
		budget = float( s.pointsBase + wave * s.pointsPerWave ) * WaveOpeningBudgetScale( wave );
	} else {
		budget = float( s.pointsBase + peak * s.pointsPerWave ) +
			float( wave - peak ) * s.pointsPerWave * (std::max)( 0.0f, s.lateBudgetFactor );
	}
	return (std::max)( 1, int( budget + 0.5f ) );
}

inline int WaveBudget( const settings_t &s, int wave, int fighters, float mapMult ) {
	const float budget = BaseWaveBudget( s, wave ) * PlayerMultiplier( s, fighters ) * mapMult;
	return (std::max)( 1, int( budget + 0.5f ) );
}

/*
================
AliveCap

How many counted monsters may be alive at once.  Starts relaxed on wave 1
(earlyAliveMin, default 6) and steps up steadily each wave to maxAlive (24)
by wave 10, then grows +1/wave past the content peak up to lateAliveCap (32,
bounded by the measured MP-08 snapshot budget).
================
*/
inline int AliveCap( const settings_t &s, int wave ) {
	wave = (std::max)( 1, wave );
	const int hi = (std::max)( 1, s.maxAlive );
	const int lo = (std::max)( 1, (std::min)( hi, s.earlyAliveMin ) );
	const int peak = (std::max)( 1, s.contentPeakWave );
	if ( wave <= peak ) {
		const int rampWaves = (std::max)( 1, peak - 3 );	// wave 1 -> wave 10 for peak 12
		const float t = (std::min)( 1.0f, float( wave - 1 ) / float( rampWaves ) );
		return lo + int( float( hi - lo ) * t + 0.5f );
	}
	return (std::min)( (std::max)( hi, s.lateAliveCap ), hi + ( wave - peak ) * (std::max)( 0, s.lateAlivePerWave ) );
}

inline bool IsBossWave( const settings_t &s, int wave ) {
	if ( !s.bossWaves || wave < s.bossMinWave || s.bossInterval <= 0 ) {
		return false;
	}
	return ( ( wave - s.bossMinWave ) % s.bossInterval ) == 0;
}

inline float ClampFiniteFloat( float value, float fallback, float lo, float hi ) {
	if ( lo > hi ) {
		std::swap( lo, hi );
	}
	if ( !std::isfinite( value ) ) {
		value = fallback;
	}
	if ( !std::isfinite( value ) ) {
		value = lo;
	}
	return (std::min)( hi, (std::max)( lo, value ) );
}

inline float Probability( float value, float fallback = 0.0f ) {
	return ClampFiniteFloat( value, fallback, 0.0f, 1.0f );
}

/*
================
Adaptive pacing (after MMREX's AdaptivePressureMult)

Speeds spawns up when fighters are coasting (high health, few deaths, fast
clear rate) and eases off both spawn cadence and effective alive cap when they
are getting hammered.
================
*/
inline float ClampAdaptiveSpawnMult( float mult ) {
	return ClampFiniteFloat( mult, 1.0f, 0.65f, 1.35f );
}

inline float ComputeAdaptiveSpawnMult( float healthFrac, float deathPressure, float clearRatio ) {
	healthFrac = Probability( healthFrac, 1.0f );
	deathPressure = Probability( deathPressure, 0.0f );
	clearRatio = ClampFiniteFloat( clearRatio, 1.0f, 0.0f, 100.0f );

	float mult = 1.0f;
	if ( healthFrac > 0.65f && deathPressure < 0.35f && clearRatio > 1.1f ) {
		const float coast = (std::min)( { ( healthFrac - 0.65f ) / 0.35f,
			( 0.35f - deathPressure ) / 0.35f,
			( clearRatio - 1.1f ) / 0.9f } );
		mult = 1.0f + 0.35f * Probability( coast );
	} else if ( healthFrac < 0.40f || deathPressure > 0.75f || clearRatio < 0.55f ) {
		float struggle = 0.0f;
		if ( healthFrac < 0.40f ) {
			struggle = (std::max)( struggle, ( 0.40f - healthFrac ) / 0.40f );
		}
		if ( deathPressure > 0.75f ) {
			struggle = (std::max)( struggle, ( deathPressure - 0.75f ) / 0.25f );
		}
		if ( clearRatio < 0.55f ) {
			struggle = (std::max)( struggle, ( 0.55f - clearRatio ) / 0.55f );
		}
		mult = 1.0f - 0.35f * Probability( struggle );
	}
	return ClampAdaptiveSpawnMult( mult );
}

inline float ComputeAdaptiveBudgetMult( float prevWavePressure ) {
	prevWavePressure = ClampAdaptiveSpawnMult( prevWavePressure );
	if ( prevWavePressure > 1.05f ) {
		return ClampFiniteFloat( prevWavePressure, 1.0f, 1.0f, 1.08f );
	}
	if ( prevWavePressure < 0.90f ) {
		return ClampFiniteFloat( prevWavePressure, 1.0f, 0.92f, 1.0f );
	}
	return 1.0f;
}

inline int AdaptiveAliveCap( int baseCap, float adaptiveMult ) {
	if ( baseCap <= 0 ) {
		return 0;
	}
	const float scale = (std::min)( ClampAdaptiveSpawnMult( adaptiveMult ), 1.0f );
	return (std::max)( 1, int( float( baseCap ) * scale + 0.5f ) );
}

/*
================
Spawn pacing

Early waves trickle in smaller, calmer squads with generous breathers between
bursts; each subsequent wave tightens the rhythm smoothly into a steady siege.
================
*/
inline float WavePacingScale( int wave ) {
	static const float table[] = {
		2.15f,	// wave 1: calm and relaxed
		1.85f,	// wave 2: gentle step
		1.58f,	// wave 3: building rhythm
		1.36f,	// wave 4: steady engagements
		1.18f,	// wave 5: rising pressure
		1.06f,	// wave 6: first boss wave
		1.00f,	// wave 7: baseline mid-run
		0.98f,	// wave 8
		0.95f,	// wave 9
		0.92f,	// wave 10
		0.90f,	// wave 11
		0.88f,	// wave 12+: peak intensity
	};
	const int idx = (std::max)( 0, (std::min)( int( sizeof( table ) / sizeof( table[ 0 ] ) ) - 1, wave - 1 ) );
	return table[ idx ];
}

inline int WaveBurstCount( const settings_t &s, int wave ) {
	if ( s.burstCount <= 0 ) {
		return 0;
	}
	wave = (std::max)( 1, wave );
	float frac = 1.0f;
	if ( wave == 1 ) {
		frac = 0.40f;	// squads of 2 when burstCount = 5
	} else if ( wave <= 3 ) {
		frac = 0.60f;	// squads of 3
	} else if ( wave <= 5 ) {
		frac = 0.80f;	// squads of 4
	} else if ( wave >= 10 ) {
		frac = 1.20f;	// squads of 6 late-run
	}
	return (std::max)( 1, int( float( s.burstCount ) * frac + 0.5f ) );
}

inline int WaveFirstSpawnDelay( const settings_t &s, int wave ) {
	const int base = (std::max)( 100, s.firstSpawnDelay );
	wave = (std::max)( 1, wave );
	if ( wave == 1 ) {
		return int( base * 2.8f + 0.5f );	// ~1.4s breath on wave 1
	}
	if ( wave == 2 ) {
		return int( base * 2.2f + 0.5f );	// ~1.1s on wave 2
	}
	if ( wave == 3 ) {
		return int( base * 1.7f + 0.5f );	// ~0.85s on wave 3
	}
	if ( wave == 4 ) {
		return int( base * 1.3f + 0.5f );	// ~0.65s on wave 4
	}
	return base;
}

inline int SpawnInterval( const settings_t &s, random_t &rng, int spawnedThisWave, float adaptiveMult = 1.0f, int wave = 7 ) {
	const float pace = WavePacingScale( wave );
	const int lo = (std::max)( 50, int( float( (std::min)( s.spawnIntervalMin, s.spawnIntervalMax ) ) * pace + 0.5f ) );
	const int hi = (std::max)( lo, int( float( (std::max)( s.spawnIntervalMin, s.spawnIntervalMax ) ) * pace + 0.5f ) );
	int delay = rng.Range( lo, hi );
	if ( adaptiveMult != 1.0f ) {
		const float mult = ClampAdaptiveSpawnMult( adaptiveMult );
		delay = (std::max)( 100, int( float( delay ) / mult + 0.5f ) );
	}
	const int burst = WaveBurstCount( s, wave );
	if ( burst > 0 && spawnedThisWave > 0 && ( spawnedThisWave % burst ) == 0 ) {
		const int rest = int( float( (std::max)( 0, s.burstRest ) ) * ( 0.5f + 0.5f * pace ) + 0.5f );
		delay += rest;
	}
	return delay;
}

/*
================
Effective weight
================
*/
inline bool TypeUnlocked( const monsterType_t &t, int wave ) {
	return wave >= t.unlockWave;
}

inline bool TypeInRange( const monsterType_t &t, int wave ) {
	return TypeUnlocked( t, wave ) && ( t.lastWave <= 0 || wave <= t.lastWave );
}

inline float TypeWeight( const settings_t &s, const monsterType_t &t, int wave ) {
	if ( !TypeUnlocked( t, wave ) ) {
		return 0.0f;
	}
	float w = t.weight + float( wave - t.unlockWave ) * t.weightPerWave;
	if ( t.lastWave > 0 && wave > t.lastWave ) {
		w = 0.0f;
	}
	return (std::max)( w, wave > s.contentPeakWave ? s.weightFloor : 0.01f );
}

/*
================
championState_t

The run's champion allowance is rolled once when the run starts and spent a
champion at a time across the waves before the content peak; past the peak a
flat chance keeps endless runs supplied.
================
*/
struct championState_t {
	int		remaining = 0;
	int		spawnedThisRun = 0;
};

inline void RollChampionAllowance( const settings_t &s, random_t &rng, championState_t &state ) {
	state.remaining = 0;
	state.spawnedThisRun = 0;
	if ( !s.champions ) {
		return;
	}
	for ( int i = 0; i < (std::max)( 0, s.championMaxPerRun ); i++ ) {
		if ( rng.Float() < s.championChance ) {
			state.remaining++;
		}
	}
}

/*
================
wavePlan_t
================
*/
struct wavePlan_t {
	int		wave = 0;
	int		budget = 0;			// points still to spend this wave
	int		initialBudget = 0;
	int		aliveCap = 0;
	int		theme = THEME_NONE;
	int		wildcard = WILDCARD_NONE;
	int		cloneType = -1;		// monsterTypes index when wildcard == WILDCARD_CLONE_ARMY
	int		boss = -1;			// bossProfiles index, -1 for none
	bool	champion = false;	// the first regular spawn of the wave is a champion
	int		rosterCount = 0;
	int		roster[ MAX_MONSTER_TYPES ] = {};
	int		featuredCount = 0;
	int		featured[ MAX_MONSTER_TYPES ] = {};
	int		featuredLeft = 0;	// featured spawns still owed
	int		spawned = 0;		// regular spawns made this wave
};

/*
================
availability_t

Which roster entries and boss profiles this server can actually field: the
game clears an entry whose entityDef is missing, whose AAS hull the map has
no file for, or which needs The Awakening when it is not mounted.
================
*/
struct availability_t {
	bool	monster[ MAX_MONSTER_TYPES ] = {};
	bool	boss[ NUM_BOSS_PROFILES ] = {};
	void	All( bool awakening ) {
		for ( int i = 0; i < NUM_MONSTER_TYPES; i++ ) {
			monster[ i ] = awakening || !( monsterTypes[ i ].flags & MF_AWAKENING );
		}
		for ( int i = 0; i < NUM_BOSS_PROFILES; i++ ) {
			boss[ i ] = awakening || !( bossProfiles[ i ].flags & MF_AWAKENING );
		}
	}
};

// The cheapest type a wave can spend its last points on: one still in its wave
// range when there is any, so a retired type (lastWave) stays retired instead
// of joining every later wave as the budget's filler.
inline int CheapestAvailable( const availability_t &avail, int wave, int requiredFlags ) {
	for ( int pass = 0; pass < 2; pass++ ) {
		int best = -1;
		for ( int i = 0; i < NUM_MONSTER_TYPES; i++ ) {
			const monsterType_t &t = monsterTypes[ i ];
			if ( !avail.monster[ i ] || !( pass == 0 ? TypeInRange( t, wave ) : TypeUnlocked( t, wave ) ) ) {
				continue;
			}
			if ( requiredFlags && !( t.flags & requiredFlags ) ) {
				continue;
			}
			if ( best < 0 || t.cost < monsterTypes[ best ].cost ) {
				best = i;
			}
		}
		if ( best >= 0 ) {
			return best;
		}
	}
	return -1;
}

// the game module's idlib redirects the C string functions, so the header
// compares names itself
inline bool StringsEqual( const char *a, const char *b ) {
	if ( a == nullptr || b == nullptr ) {
		return a == b;
	}
	while ( *a != 0 && *a == *b ) {
		a++;
		b++;
	}
	return *a == *b;
}

/*
================
SelectBossWithHistory / SelectBoss

Profiles unlocked since the previous scheduled boss wave or within tierWindow
of the newest unlocked boss form the selection band, so boss cadence never
skips a tier (after MMREX's MM_Horde_BossInSelectionBand). The repeatWindow
most recent bosses are skipped when anything else is available, relaxing
oldest-first when a tier has fewer alternatives. g_hordeBossForce names one
outright.
================
*/
inline bool BossInSelectionBand( int bossUnlockWave, int newestUnlock, int tierWindow,
	int wave, int firstBossWave, int bossInterval ) {
	const int prevBossWave = wave <= (std::max)( 1, firstBossWave )
		? 0
		: wave - (std::max)( 1, bossInterval );
	return bossUnlockWave > prevBossWave ||
		bossUnlockWave >= newestUnlock - (std::max)( 0, tierWindow );
}

inline int SelectBossWithHistory( const availability_t &avail, int wave,
	const int *history, int historyCount, int repeatWindow, int tierWindow,
	int bossMinWave, int bossInterval, random_t &rng, const char *force = nullptr ) {
	if ( force && force[ 0 ] ) {
		for ( int i = 0; i < NUM_BOSS_PROFILES; i++ ) {
			if ( avail.boss[ i ] && StringsEqual( bossProfiles[ i ].id, force ) ) {
				return i;
			}
		}
	}
	int newestUnlock = 0;
	for ( int i = 0; i < NUM_BOSS_PROFILES; i++ ) {
		if ( avail.boss[ i ] && bossProfiles[ i ].unlockWave <= wave ) {
			newestUnlock = (std::max)( newestUnlock, bossProfiles[ i ].unlockWave );
		}
	}
	if ( newestUnlock == 0 ) {
		return -1;
	}
	const int maxExcl = history != nullptr && historyCount > 0
		? (std::min)( historyCount, (std::max)( 0, repeatWindow ) )
		: 0;
	int candidates[ NUM_BOSS_PROFILES ];
	int count = 0;
	for ( int excluded = maxExcl; excluded >= 0 && count == 0; excluded-- ) {
		for ( int i = 0; i < NUM_BOSS_PROFILES; i++ ) {
			const bossProfile_t &b = bossProfiles[ i ];
			if ( !avail.boss[ i ] || b.unlockWave > wave ||
				!BossInSelectionBand( b.unlockWave, newestUnlock, tierWindow, wave, bossMinWave, bossInterval ) ) {
				continue;
			}
			bool recent = false;
			for ( int h = 0; h < excluded; h++ ) {
				if ( history[ h ] == i ) {
					recent = true;
					break;
				}
			}
			if ( recent ) {
				continue;
			}
			candidates[ count++ ] = i;
		}
	}
	return count ? candidates[ rng.Int( count ) ] : -1;
}

inline int SelectBoss( const availability_t &avail, int wave, int lastBoss, random_t &rng, const char *force = nullptr ) {
	const int history[ 1 ] = { lastBoss };
	return SelectBossWithHistory( avail, wave, lastBoss >= 0 ? history : nullptr, lastBoss >= 0 ? 1 : 0,
		1, 3, 6, 6, rng, force );
}

inline int SelectWildcard( const settings_t &s, int wave, bool isBossWave, random_t &rng ) {
	const float chance = Probability( s.wildcardChance );
	if ( chance <= 0.0f || ( isBossWave && !s.wildcardAllowBossWaves ) ) {
		return WILDCARD_NONE;
	}
	if ( rng.Float() >= chance ) {
		return WILDCARD_NONE;
	}
	int totalWeight = 0;
	for ( int i = WILDCARD_NONE + 1; i < WILDCARD_COUNT; i++ ) {
		if ( wave >= wildcardInfo[ i ].minWave && wildcardInfo[ i ].weight > 0 ) {
			totalWeight += wildcardInfo[ i ].weight;
		}
	}
	if ( totalWeight <= 0 ) {
		return WILDCARD_NONE;
	}
	int roll = rng.Int( totalWeight );
	for ( int i = WILDCARD_NONE + 1; i < WILDCARD_COUNT; i++ ) {
		if ( wave < wildcardInfo[ i ].minWave || wildcardInfo[ i ].weight <= 0 ) {
			continue;
		}
		if ( roll < wildcardInfo[ i ].weight ) {
			return i;
		}
		roll -= wildcardInfo[ i ].weight;
	}
	return WILDCARD_NONE;
}

/*
================
PlanWave

Fixes everything about a wave before its first spawn: its budget, whether it
is a boss, wildcard or themed wave, which types it may use, which of those it
features first, and whether it carries a champion.
================
*/
inline wavePlan_t PlanWave( const settings_t &s, const availability_t &avail, int wave, int fighters, float mapMult,
	random_t &rng, championState_t &champions, int lastTheme, int lastBoss, const char *bossForce = nullptr,
	const int *bossHistory = nullptr, int bossHistoryCount = 0 ) {
	wavePlan_t plan;
	plan.wave = (std::max)( 1, wave );
	wave = plan.wave;
	plan.budget = WaveBudget( s, wave, fighters, mapMult );
	plan.aliveCap = AliveCap( s, wave );

	// boss
	if ( IsBossWave( s, wave ) ) {
		if ( bossHistory != nullptr && bossHistoryCount > 0 ) {
			plan.boss = SelectBossWithHistory( avail, wave, bossHistory, bossHistoryCount,
				s.bossRepeatWindow, s.bossTierWindow, s.bossMinWave, s.bossInterval, rng, bossForce );
		} else {
			plan.boss = SelectBoss( avail, wave, lastBoss, rng, bossForce );
		}
		if ( plan.boss >= 0 ) {
			plan.budget = (std::max)( 1, int( plan.budget * s.bossBudgetMult + 0.5f ) );
		}
	}

	// opt-in wildcard: replaces theme, roster trim, featured spawns and champion
	plan.wildcard = SelectWildcard( s, wave, plan.boss >= 0, rng );
	if ( plan.wildcard == WILDCARD_CLONE_ARMY ) {
		int cloneCandidates[ MAX_MONSTER_TYPES ];
		int cloneCount = 0;
		for ( int i = 0; i < NUM_MONSTER_TYPES; i++ ) {
			const monsterType_t &t = monsterTypes[ i ];
			if ( avail.monster[ i ] && TypeInRange( t, wave ) && t.cost <= plan.budget ) {
				cloneCandidates[ cloneCount++ ] = i;
			}
		}
		if ( cloneCount > 0 ) {
			plan.cloneType = cloneCandidates[ rng.Int( cloneCount ) ];
		} else {
			plan.wildcard = WILDCARD_NONE;
		}
	}

	// theme: never on a boss or wildcard wave, never twice running, and only
	// when enough on-theme types are available to fill it
	if ( plan.boss < 0 && plan.wildcard == WILDCARD_NONE && s.themedWaves && wave >= s.themeMinWave && rng.Float() < s.themeChance ) {
		int candidates[ THEME_COUNT ];
		int count = 0;
		for ( int theme = THEME_NONE + 1; theme < THEME_COUNT; theme++ ) {
			if ( theme == lastTheme || wave < themeInfo[ theme ].minWave ) {
				continue;
			}
			int onTheme = 0;
			for ( int i = 0; i < NUM_MONSTER_TYPES; i++ ) {
				if ( avail.monster[ i ] && TypeInRange( monsterTypes[ i ], wave ) &&
					( monsterTypes[ i ].flags & themeInfo[ theme ].requiredFlags ) ) {
					onTheme++;
				}
			}
			if ( onTheme >= 2 ) {
				candidates[ count++ ] = theme;
			}
		}
		if ( count ) {
			plan.theme = candidates[ rng.Int( count ) ];
			plan.budget = (std::max)( 1, int( plan.budget * themeInfo[ plan.theme ].budgetMult + 0.5f ) );
		}
	}
	const int requiredFlags = themeInfo[ plan.theme ].requiredFlags;

	// roster: Clone Army fields only its chosen type; otherwise every eligible
	// type, trimmed at random down to a size between the wave's minimum variety
	// and all of them, always keeping the cheapest so the budget spends down
	if ( plan.wildcard == WILDCARD_CLONE_ARMY && plan.cloneType >= 0 ) {
		plan.roster[ plan.rosterCount++ ] = plan.cloneType;
	} else {
		int eligible[ MAX_MONSTER_TYPES ];
		int eligibleCount = 0;
		for ( int i = 0; i < NUM_MONSTER_TYPES; i++ ) {
			const monsterType_t &t = monsterTypes[ i ];
			if ( !avail.monster[ i ] || !TypeInRange( t, wave ) ) {
				continue;
			}
			if ( requiredFlags && !( t.flags & requiredFlags ) ) {
				continue;
			}
			eligible[ eligibleCount++ ] = i;
		}
		const int cheapest = CheapestAvailable( avail, wave, requiredFlags );
		if ( eligibleCount > 0 ) {
			const int minTypes = (std::min)( eligibleCount, (std::max)( 1, s.waveMinTypes + ( wave - 1 ) / (std::max)( 1, s.waveTypeRamp ) ) );
			const int keep = rng.Range( minTypes, eligibleCount );
			// shuffle, then keep the first 'keep'
			for ( int i = eligibleCount - 1; i > 0; i-- ) {
				const int j = rng.Int( i + 1 );
				std::swap( eligible[ i ], eligible[ j ] );
			}
			for ( int i = 0; i < keep; i++ ) {
				plan.roster[ plan.rosterCount++ ] = eligible[ i ];
			}
			if ( cheapest >= 0 && std::find( plan.roster, plan.roster + plan.rosterCount, cheapest ) == plan.roster + plan.rosterCount ) {
				plan.roster[ plan.rosterCount++ ] = cheapest;
			}
		} else if ( cheapest >= 0 ) {
			plan.roster[ plan.rosterCount++ ] = cheapest;
		}
	}

	// featured: types that unlock on exactly this wave open it (skipped on wildcards)
	if ( plan.wildcard == WILDCARD_NONE ) {
		for ( int i = 0; i < plan.rosterCount; i++ ) {
			if ( monsterTypes[ plan.roster[ i ] ].unlockWave == wave ) {
				plan.featured[ plan.featuredCount++ ] = plan.roster[ i ];
			}
		}
		plan.featuredLeft = plan.featuredCount ? (std::max)( 0, s.featuredSpawns ) : 0;
	}

	// champion: the run's allowance spread over the waves up to the peak, a
	// flat chance after it; never on a boss or wildcard wave
	if ( plan.boss < 0 && plan.wildcard == WILDCARD_NONE ) {
		if ( s.champions && wave >= s.championMinWave ) {
			float chance;
			if ( wave <= s.contentPeakWave ) {
				const int wavesLeft = (std::max)( 1, s.contentPeakWave - wave + 1 );
				chance = champions.remaining > 0 ? float( champions.remaining ) / float( wavesLeft ) : 0.0f;
			} else {
				const int span = (std::max)( 1, s.contentPeakWave - s.championMinWave + 1 );
				chance = float( (std::max)( 0, s.championMaxPerRun ) ) * s.championChance / float( span );
			}
			if ( rng.Float() < chance ) {
				plan.champion = true;
				if ( champions.remaining > 0 ) {
					champions.remaining--;
				}
				champions.spawnedThisRun++;
			}
		}
		if ( s.championForce ) {
			plan.champion = true;
		}
	}

	plan.initialBudget = plan.budget;
	return plan;
}

/*
================
PickMonster

The next regular spawn: a featured type while any are owed, otherwise a
weighted pick from the roster among types the remaining budget affords, and
finally the cheapest type.  Returns -1 when nothing is affordable, which ends
the wave's spawning (a themed wave forfeits leftovers rather than going off
theme).  Does not spend; the caller spends once the spawn succeeds.
================
*/
inline int PickMonster( const settings_t &s, const wavePlan_t &plan, random_t &rng ) {
	if ( plan.budget <= 0 || plan.rosterCount == 0 ) {
		return -1;
	}
	if ( plan.featuredLeft > 0 && plan.featuredCount > 0 ) {
		const int pick = plan.featured[ rng.Int( plan.featuredCount ) ];
		if ( monsterTypes[ pick ].cost <= plan.budget ) {
			return pick;
		}
	}
	float total = 0.0f;
	for ( int i = 0; i < plan.rosterCount; i++ ) {
		const monsterType_t &t = monsterTypes[ plan.roster[ i ] ];
		if ( t.cost <= plan.budget ) {
			total += TypeWeight( s, t, plan.wave );
		}
	}
	if ( total > 0.0f ) {
		float r = rng.Float() * total;
		for ( int i = 0; i < plan.rosterCount; i++ ) {
			const monsterType_t &t = monsterTypes[ plan.roster[ i ] ];
			if ( t.cost > plan.budget ) {
				continue;
			}
			r -= TypeWeight( s, t, plan.wave );
			if ( r <= 0.0f ) {
				return plan.roster[ i ];
			}
		}
		// rounding: the last affordable entry
		for ( int i = plan.rosterCount - 1; i >= 0; i-- ) {
			if ( monsterTypes[ plan.roster[ i ] ].cost <= plan.budget ) {
				return plan.roster[ i ];
			}
		}
	}
	return -1;
}

// records a successful regular spawn against the plan
inline void SpendSpawn( wavePlan_t &plan, int type ) {
	if ( type < 0 || type >= NUM_MONSTER_TYPES ) {
		return;
	}
	plan.budget = (std::max)( 0, plan.budget - monsterTypes[ type ].cost );
	if ( plan.featuredLeft > 0 && std::find( plan.featured, plan.featured + plan.featuredCount, type ) != plan.featured + plan.featuredCount ) {
		plan.featuredLeft--;
	}
	plan.spawned++;
}

// nothing affordable is left (a themed wave never goes off theme): the rest
// of the budget is dropped and the wave stops spawning
inline void ForfeitBudget( wavePlan_t &plan ) {
	plan.budget = 0;
	plan.featuredLeft = 0;
}

// the boss takes its cost from the wave when it deploys
inline void SpendBoss( wavePlan_t &plan ) {
	if ( plan.boss >= 0 && plan.boss < NUM_BOSS_PROFILES ) {
		plan.budget = (std::max)( 0, plan.budget - bossProfiles[ plan.boss ].cost );
	}
}

/*
================
Champion and boss strength
================
*/
inline int ChampionHealth( const settings_t &s, int naturalHealth, int wave ) {
	const int floorHealth = (std::min)( s.championHealthFloor + (std::max)( 0, wave ) * s.championHealthPerWave,
		(std::max)( s.championHealthFloor, s.championHealthFloorCap ) );
	return (std::max)( int( naturalHealth * s.championHealthMult ), floorHealth );
}

// the damage and speed bonus fades for monsters that are already strong:
// full below the health floor, none once natural health reaches four times it
inline float ChampionBonusScale( const settings_t &s, int naturalHealth ) {
	const float floorHealth = float( (std::max)( 1, s.championHealthFloor ) );
	const float t = ( float( naturalHealth ) - floorHealth ) / ( floorHealth * 3.0f );
	return 1.0f - (std::min)( 1.0f, (std::max)( 0.0f, t ) );
}

inline float ChampionDamageMult( const settings_t &s, int naturalHealth ) {
	return 1.0f + ( s.championDamageMult - 1.0f ) * ChampionBonusScale( s, naturalHealth );
}

inline float ChampionSpeedMult( const settings_t &s, int naturalHealth ) {
	return 1.0f + ( s.championSpeedMult - 1.0f ) * ChampionBonusScale( s, naturalHealth );
}

inline int BossHealth( const settings_t &s, int bossIndex, int naturalHealth, int fighters, int wave ) {
	if ( bossIndex < 0 || bossIndex >= NUM_BOSS_PROFILES ) {
		return naturalHealth;
	}
	const bossProfile_t &b = bossProfiles[ bossIndex ];
	const float fighterMult = 1.0f + (std::max)( 0, fighters - 1 ) * (std::max)( 0.0f, s.bossHealthPerFighter );
	const float waveMult = 1.0f + (std::min)( (std::max)( 0.0f, s.bossHealthWaveCap ),
		(std::max)( 0, wave - b.unlockWave ) * s.bossHealthPerWave );
	return (std::max)( 1, int( naturalHealth * b.healthMult * fighterMult * waveMult + 0.5f ) );
}

inline float BossDamageMult( const settings_t &s, int bossIndex, int wave ) {
	if ( bossIndex < 0 || bossIndex >= NUM_BOSS_PROFILES ) {
		return 1.0f;
	}
	const bossProfile_t &b = bossProfiles[ bossIndex ];
	const float waveMult = 1.0f + (std::min)( (std::max)( 0.0f, s.bossDamageWaveCap ),
		(std::max)( 0, wave - b.unlockWave ) * (std::max)( 0.0f, s.bossDamagePerWave ) );
	return ClampFiniteFloat( s.bossDamageMult, 1.15f, 0.1f, 10.0f ) * waveMult;
}

/*
================
WaveCleared

A wave ends when nothing is left to spawn and no counted monster is alive.
================
*/
inline bool WaveCleared( const wavePlan_t &plan, bool bossPending, int aliveCounted ) {
	return plan.budget <= 0 && !bossPending && aliveCounted <= 0;
}

/*
================
Strategy-driven targeting (after MMREX's mm_horde_ai_rules.h)

Each monster combines bounded [0,1] utility terms into a weighted mean (where
every strategy keeps max(weight)/total <= 0.35 so no single term dominates),
then multiplies by a reachability gate shaped by the monster's hull bulk.
Higher score wins.
================
*/
enum strategy_t {
	STRAT_BALANCED = 0,
	STRAT_SWARM,
	STRAT_HUNTER,
	STRAT_ARTILLERY,
	STRAT_BRUISER,
	STRAT_COUNT
};

struct strategyWeights_t {
	float	prox = 0.0f;
	float	free = 0.0f;
	float	threat = 0.0f;
	float	vuln = 0.0f;
	float	isolation = 0.0f;
	float	proxHalf = 768.0f;		// effective units where proximity reads 0.5
	float	gateBias = 0.0f;		// added to hull-derived reachability sharpening
	float	switchScale = 1.0f;		// multiplier on base retarget switch margin
};

struct targetTerms_t {
	float	prox = 0.0f;
	float	free = 0.0f;
	float	threat = 0.0f;
	float	vuln = 0.0f;
	float	isolation = 0.0f;
};

static const float TARGET_GATE_FLOOR = 0.05f;
static const float TARGET_MAX_WEIGHT = 8.0f;
static const float TARGET_MAX_TUNING = 2.0f;

inline strategy_t StrategyForType( int type, int boss ) {
	if ( boss >= 0 ) {
		return STRAT_BRUISER;
	}
	if ( type < 0 || type >= NUM_MONSTER_TYPES ) {
		return STRAT_BALANCED;
	}
	const int flags = monsterTypes[ type ].flags;
	if ( flags & MF_HEAVY ) {
		return STRAT_BRUISER;
	}
	if ( flags & MF_SWARM ) {
		return STRAT_SWARM;
	}
	if ( flags & MF_MELEE ) {
		return STRAT_HUNTER;
	}
	if ( flags & MF_RANGED ) {
		return STRAT_ARTILLERY;
	}
	return STRAT_BALANCED;
}

// Every strategy keeps max(weight)/total <= 0.35.
inline strategyWeights_t StrategyWeights( strategy_t strategy ) {
	switch ( strategy ) {
		case STRAT_SWARM:		return { 1.8f, 1.8f, 0.5f, 0.8f, 0.3f,  640.0f, -0.10f, 0.75f };
		case STRAT_HUNTER:		return { 1.5f, 1.0f, 0.5f, 1.5f, 1.3f,  768.0f, -0.10f, 0.85f };
		case STRAT_ARTILLERY:	return { 1.0f, 1.3f, 1.7f, 0.7f, 0.4f, 1280.0f,  0.10f, 1.30f };
		case STRAT_BRUISER:		return { 1.3f, 1.2f, 1.5f, 0.7f, 0.3f, 1152.0f,  0.35f, 1.60f };
		case STRAT_BALANCED:
		default:				return { 1.6f, 1.4f, 0.9f, 0.9f, 0.5f,  768.0f,  0.00f, 1.00f };
	}
}

inline float ProximityUtility( float distanceUnits, float halfUnits ) {
	const float half = ClampFiniteFloat( halfUnits, 768.0f, 1.0f, 1.0e6f );
	const float dist = ClampFiniteFloat( distanceUnits, 0.0f, 0.0f, 1.0e9f );
	return half / ( half + dist );
}

inline float LoadUtility( int monstersTargeting, float loadSpan = 3.0f ) {
	const float span = ClampFiniteFloat( loadSpan, 3.0f, 1.0f, 1024.0f );
	const float load = float( (std::max)( 0, monstersTargeting ) );
	return 1.0f - Probability( load / span );
}

// Score challengers as they would read after this monster switches to them,
// avoiding the free one-attacker advantage that would otherwise cause thrash.
inline int ComparableTargetLoad( int cachedLoad, bool isIncumbent, bool hasIncumbent ) {
	if ( !hasIncumbent || isIncumbent ) {
		return (std::max)( 0, cachedLoad );
	}
	return (std::max)( 0, cachedLoad ) + 1;
}

inline float IsolationUtility( float nearestAllyUnits, int allyCount, float spanUnits = 1024.0f ) {
	if ( allyCount <= 0 ) {
		return 1.0f;
	}
	const float span = ClampFiniteFloat( spanUnits, 1024.0f, 1.0f, 1.0e6f );
	const float nearest = ClampFiniteFloat( nearestAllyUnits, 0.0f, 0.0f, 1.0e9f );
	return Probability( nearest / span );
}

// Per-moment danger signal (sub-weights sum to 1.0).
inline float ThreatUtility( float powerup01, float weapon01, float streak01, float firing01, float hurtBy01 ) {
	return Probability(
		0.30f * Probability( powerup01 ) +
		0.24f * Probability( weapon01 ) +
		0.16f * Probability( streak01 ) +
		0.10f * Probability( firing01 ) +
		0.20f * Probability( hurtBy01 ) );
}

// Per-moment finishability signal (sub-weights sum to 1.0).
inline float VulnerabilityUtility( float healthDeficit01, float armorDeficit01, float hurt01,
	float dry01, float lastLife01, bool protectedNow ) {
	float score =
		0.36f * Probability( healthDeficit01 ) +
		0.22f * Probability( armorDeficit01 ) +
		0.18f * Probability( hurt01 ) +
		0.12f * Probability( dry01 ) +
		0.12f * Probability( lastLife01 );
	if ( protectedNow ) {
		score *= 0.25f;
	}
	return Probability( score );
}

inline float HullBulkForAas( int aasSize ) {
	switch ( aasSize ) {
		case AAS_SIZE_32:	return 0.00f;
		case AAS_SIZE_48:	return 0.45f;
		case AAS_SIZE_96:	return 0.95f;
		default:			return 0.45f;
	}
}

inline float GateSharpen( float gateBias, float bulk01, bool flying ) {
	const float bias = ClampFiniteFloat( gateBias, 0.0f, -1.0f, 1.0f );
	const float bulk = Probability( bulk01 );
	const float agility = flying ? 1.0f : 0.2f;
	return Probability( bias + bulk * ( 1.0f - agility ) );
}

inline float GateFromAccess( float access01, float sharpen, float gateFloor = TARGET_GATE_FLOOR ) {
	const float access = Probability( access01, 1.0f );
	const float sharp = Probability( sharpen );
	const float floorVal = Probability( gateFloor, TARGET_GATE_FLOOR );
	const float shaped = access * ( 1.0f - sharp + sharp * access );
	return Probability( floorVal + ( 1.0f - floorVal ) * shaped );
}

inline bool UnreachMaskTest( uint32_t mask, int clientSlot ) {
	return ( clientSlot >= 0 && clientSlot < 32 ) && ( ( mask & ( 1u << clientSlot ) ) != 0 );
}

inline void UnreachMaskSet( uint32_t &mask, int clientSlot ) {
	if ( clientSlot >= 0 && clientSlot < 32 ) {
		mask |= ( 1u << clientSlot );
	}
}

inline void UnreachMaskClear( uint32_t &mask, int clientSlot ) {
	if ( clientSlot >= 0 && clientSlot < 32 ) {
		mask &= ~( 1u << clientSlot );
	}
}

inline float UnreachFactor( bool marked, int ageMsec, int windowMsec, float floorFactor = 0.12f ) {
	if ( !marked || windowMsec <= 0 || ageMsec < 0 || ageMsec >= windowMsec ) {
		return 1.0f;
	}
	const float floorVal = Probability( floorFactor, 0.12f );
	const float progress = float( ageMsec ) / float( windowMsec );
	return Probability( floorVal + ( 1.0f - floorVal ) * progress );
}

inline float NormalizedSpreadWeight( float spreadCvar, float reference = 512.0f ) {
	const float ref = ClampFiniteFloat( reference, 512.0f, 1.0f, 1.0e6f );
	const float raw = ClampFiniteFloat( spreadCvar, 512.0f, 0.0f, 1.0e6f );
	return ClampFiniteFloat( raw / ref, 1.0f, 0.0f, TARGET_MAX_WEIGHT );
}

inline strategyWeights_t ApplySizeToWeights( strategyWeights_t w, float bulk01 ) {
	const float bulk = Probability( bulk01 );
	w.isolation = (std::max)( 0.0f, w.isolation ) * ( 1.0f - 0.50f * bulk );
	w.prox = (std::max)( 0.0f, w.prox ) * ( 1.0f - 0.25f * bulk );
	w.proxHalf = ClampFiniteFloat( w.proxHalf, 768.0f, 1.0f, 8192.0f ) * ( 1.0f + 0.25f * bulk );
	return w;
}

inline strategyWeights_t ApplyWeightTuning( strategyWeights_t w, float spreadNorm, float threatMult, float vulnMult ) {
	const float spread = ClampFiniteFloat( spreadNorm, 1.0f, 0.0f, TARGET_MAX_WEIGHT );
	const float threat = ClampFiniteFloat( threatMult, 1.0f, 0.0f, TARGET_MAX_TUNING );
	const float vuln = ClampFiniteFloat( vulnMult, 1.0f, 0.0f, TARGET_MAX_TUNING );
	w.free = ClampFiniteFloat( (std::max)( 0.0f, w.free ) * spread, 0.0f, 0.0f, TARGET_MAX_WEIGHT );
	w.threat = ClampFiniteFloat( (std::max)( 0.0f, w.threat ) * threat, 0.0f, 0.0f, TARGET_MAX_WEIGHT );
	w.vuln = ClampFiniteFloat( (std::max)( 0.0f, w.vuln ) * vuln, 0.0f, 0.0f, TARGET_MAX_WEIGHT );
	w.prox = ClampFiniteFloat( (std::max)( 0.0f, w.prox ), 0.0f, 0.0f, TARGET_MAX_WEIGHT );
	w.isolation = ClampFiniteFloat( (std::max)( 0.0f, w.isolation ), 0.0f, 0.0f, TARGET_MAX_WEIGHT );
	return w;
}

inline float ComputeCoreUtility( const targetTerms_t &t, const strategyWeights_t &w ) {
	const float wp = (std::max)( 0.0f, w.prox );
	const float wf = (std::max)( 0.0f, w.free );
	const float wt = (std::max)( 0.0f, w.threat );
	const float wv = (std::max)( 0.0f, w.vuln );
	const float wi = (std::max)( 0.0f, w.isolation );
	const float total = wp + wf + wt + wv + wi;
	if ( !( total > 0.0f ) ) {
		return 0.0f;
	}
	const float sum =
		wp * Probability( t.prox ) +
		wf * Probability( t.free ) +
		wt * Probability( t.threat ) +
		wv * Probability( t.vuln ) +
		wi * Probability( t.isolation );
	return Probability( sum / total );
}

inline float ComputeGatedTargetScore( const targetTerms_t &t, const strategyWeights_t &w,
	float access01, float sharpen, float gateFloor = TARGET_GATE_FLOOR ) {
	return ComputeCoreUtility( t, w ) * GateFromAccess( access01, sharpen, gateFloor );
}

inline float TargetSwitchMargin( float baseMargin, float switchScale ) {
	return Probability( ClampFiniteFloat( baseMargin, 0.05f, 0.0f, 1.0f ) * ClampFiniteFloat( switchScale, 1.0f, 0.0f, 8.0f ) );
}

inline bool ShouldSwitchTarget( float bestScore, float currentScore, float margin,
	float currentAccess, float bestAccess, float abandonThreshold = 0.25f, float rescueThreshold = 0.55f ) {
	if ( !std::isfinite( bestScore ) || !std::isfinite( currentScore ) ) {
		return false;
	}
	const float curAcc = Probability( currentAccess, 1.0f );
	const float bstAcc = Probability( bestAccess, 1.0f );
	const float effective = ( curAcc < Probability( abandonThreshold, 0.25f ) && bstAcc >= Probability( rescueThreshold, 0.55f ) )
		? 0.0f
		: Probability( margin, 0.05f );
	return bestScore > currentScore + effective;
}

/*
================
Kill-streak momentum and profiled loot (after MMREX's mm_horde_tables.cpp)
================
*/
inline int PerformanceTier( int killStreak, int killsPerTier, int maxTier ) {
	if ( killStreak <= 0 || maxTier <= 0 ) {
		return 0;
	}
	return (std::min)( maxTier, killStreak / (std::max)( 1, killsPerTier ) );
}

inline float EffectiveDropChance( float baseChance, float bonusPerTier, int tier ) {
	return Probability( Probability( baseChance ) + float( (std::max)( 0, tier ) ) * Probability( bonusPerTier ) );
}

inline int MomentumScoreBonus( int tier, int bonusPerTier ) {
	return (std::max)( 0, tier ) * (std::max)( 0, bonusPerTier );
}

enum dropItem_t {
	DROP_NONE = 0,
	DROP_HEALTH_SHARD,
	DROP_HEALTH_SMALL,
	DROP_HEALTH_LARGE,
	DROP_HEALTH_MEGA,
	DROP_ARMOR_SHARD,
	DROP_ARMOR_SMALL,
	DROP_ARMOR_LARGE,
	DROP_AMMO_MACHINEGUN,
	DROP_AMMO_SHOTGUN,
	DROP_AMMO_NAILGUN,
	DROP_AMMO_HYPERBLASTER,
	DROP_AMMO_GRENADE,
	DROP_AMMO_ROCKET,
	DROP_AMMO_RAILGUN,
	DROP_AMMO_LIGHTNING,
	DROP_AMMO_DMG,
	DROP_POWERUP_QUAD,
	DROP_POWERUP_HASTE,
	DROP_POWERUP_REGEN,
	DROP_POWERUP_INVIS,
	DROP_COUNT
};

inline const char *DropClassname( dropItem_t item ) {
	switch ( item ) {
		case DROP_HEALTH_SHARD:		return "item_health_shard_mp";
		case DROP_HEALTH_SMALL:		return "item_health_small_mp";
		case DROP_HEALTH_LARGE:		return "item_health_large_mp";
		case DROP_HEALTH_MEGA:		return "item_health_mega";
		case DROP_ARMOR_SHARD:		return "item_armor_shard_mp";
		case DROP_ARMOR_SMALL:		return "item_armor_small_mp";
		case DROP_ARMOR_LARGE:		return "item_armor_large_mp";
		case DROP_AMMO_MACHINEGUN:	return "ammo_machinegun_mp";
		case DROP_AMMO_SHOTGUN:		return "ammo_shotgun_mp";
		case DROP_AMMO_NAILGUN:		return "ammo_nailgun_mp";
		case DROP_AMMO_HYPERBLASTER:return "ammo_hyperblaster_mp";
		case DROP_AMMO_GRENADE:		return "ammo_grenadelauncher_mp";
		case DROP_AMMO_ROCKET:		return "ammo_rocketlauncher_mp";
		case DROP_AMMO_RAILGUN:		return "ammo_railgun_mp";
		case DROP_AMMO_LIGHTNING:	return "ammo_lightninggun_mp";
		case DROP_AMMO_DMG:			return "ammo_dmg_mp";
		case DROP_POWERUP_QUAD:		return "powerup_quad_damage";
		case DROP_POWERUP_HASTE:	return "powerup_haste";
		case DROP_POWERUP_REGEN:	return "powerup_regeneration";
		case DROP_POWERUP_INVIS:	return "powerup_invisibility";
		default:					return nullptr;
	}
}

// Momentum tier upgrades a dropped item one step up its value ladder,
// keeping ammo upgrades inside allowedAmmoMask so a map never gets useless ammo
// (0u disables all ammo drops, e.g. under fixed-loadout modifiers).
inline uint32_t DropAmmoBit( dropItem_t item ) {
	if ( item >= DROP_AMMO_MACHINEGUN && item <= DROP_AMMO_DMG ) {
		return 1u << ( int( item ) - int( DROP_AMMO_MACHINEGUN ) );
	}
	return 0u;
}

inline bool DropIsHealth( dropItem_t item ) {
	return item >= DROP_HEALTH_SHARD && item <= DROP_HEALTH_MEGA;
}

inline bool DropAllowedForAmmoMask( dropItem_t item, uint32_t allowedAmmoMask, bool allowHealth = true ) {
	if ( !allowHealth && DropIsHealth( item ) ) {
		return false;
	}
	const uint32_t bit = DropAmmoBit( item );
	if ( bit == 0u ) {
		return true;
	}
	if ( allowedAmmoMask == 0u ) {
		return false;
	}
	if ( item == DROP_AMMO_MACHINEGUN ) {
		return true;
	}
	return ( allowedAmmoMask & bit ) != 0u;
}

inline dropItem_t UpgradeDrop( dropItem_t item, uint32_t allowedAmmoMask = ~0u, bool allowHealth = true ) {
	dropItem_t upgraded = item;
	switch ( item ) {
		case DROP_HEALTH_SHARD:		upgraded = DROP_HEALTH_SMALL; break;
		case DROP_HEALTH_SMALL:		upgraded = DROP_HEALTH_LARGE; break;
		case DROP_HEALTH_LARGE:		upgraded = DROP_HEALTH_MEGA; break;
		case DROP_ARMOR_SHARD:		upgraded = DROP_ARMOR_SMALL; break;
		case DROP_ARMOR_SMALL:		upgraded = DROP_ARMOR_LARGE; break;
		case DROP_AMMO_MACHINEGUN:	upgraded = DROP_AMMO_HYPERBLASTER; break;
		case DROP_AMMO_SHOTGUN:		upgraded = DROP_AMMO_NAILGUN; break;
		case DROP_AMMO_NAILGUN:		upgraded = DROP_AMMO_ROCKET; break;
		case DROP_AMMO_GRENADE:		upgraded = DROP_AMMO_ROCKET; break;
		case DROP_AMMO_HYPERBLASTER:upgraded = DROP_AMMO_LIGHTNING; break;
		case DROP_AMMO_ROCKET:		upgraded = DROP_AMMO_DMG; break;
		case DROP_AMMO_RAILGUN:		upgraded = DROP_AMMO_DMG; break;
		default:					upgraded = item; break;
	}
	return DropAllowedForAmmoMask( upgraded, allowedAmmoMask, allowHealth ) ? upgraded : item;
}

struct monsterDropProfile_t {
	dropItem_t	items[ 6 ];
};

// One drop profile per monsterTypes[] row (same order).
static const monsterDropProfile_t monsterDropProfiles[ NUM_MONSTER_TYPES ] = {
	// monster_strogg_marine
	{ { DROP_AMMO_HYPERBLASTER, DROP_AMMO_MACHINEGUN, DROP_AMMO_MACHINEGUN, DROP_HEALTH_SMALL, DROP_ARMOR_SHARD, DROP_NONE } },
	// monster_failed_transfer
	{ { DROP_HEALTH_SMALL, DROP_HEALTH_SMALL, DROP_HEALTH_SHARD, DROP_ARMOR_SHARD, DROP_ARMOR_SHARD, DROP_NONE } },
	// monster_strogg_marine_sgun
	{ { DROP_AMMO_SHOTGUN, DROP_AMMO_SHOTGUN, DROP_AMMO_SHOTGUN, DROP_HEALTH_SMALL, DROP_ARMOR_SHARD, DROP_NONE } },
	// monster_slimy_transfer
	{ { DROP_HEALTH_SMALL, DROP_HEALTH_SMALL, DROP_ARMOR_SHARD, DROP_ARMOR_SHARD, DROP_AMMO_GRENADE, DROP_NONE } },
	// monster_tactical
	{ { DROP_AMMO_HYPERBLASTER, DROP_AMMO_HYPERBLASTER, DROP_AMMO_MACHINEGUN, DROP_HEALTH_SMALL, DROP_ARMOR_SMALL, DROP_NONE } },
	// monster_strogg_marine_mgun
	{ { DROP_AMMO_MACHINEGUN, DROP_AMMO_MACHINEGUN, DROP_AMMO_MACHINEGUN, DROP_HEALTH_SMALL, DROP_ARMOR_SHARD, DROP_NONE } },
	// monster_grunt
	{ { DROP_HEALTH_SMALL, DROP_HEALTH_SMALL, DROP_ARMOR_SHARD, DROP_ARMOR_SMALL, DROP_AMMO_SHOTGUN, DROP_NONE } },
	// monster_tactical_railgun
	{ { DROP_AMMO_RAILGUN, DROP_AMMO_RAILGUN, DROP_AMMO_RAILGUN, DROP_HEALTH_SMALL, DROP_ARMOR_SMALL, DROP_NONE } },
	// monster_berserker
	{ { DROP_HEALTH_SMALL, DROP_HEALTH_LARGE, DROP_ARMOR_SMALL, DROP_ARMOR_SHARD, DROP_AMMO_LIGHTNING, DROP_NONE } },
	// monster_gunner
	{ { DROP_AMMO_GRENADE, DROP_AMMO_GRENADE, DROP_AMMO_NAILGUN, DROP_AMMO_NAILGUN, DROP_HEALTH_SMALL, DROP_ARMOR_SMALL } },
	// monster_iron_maiden
	{ { DROP_AMMO_ROCKET, DROP_AMMO_ROCKET, DROP_AMMO_LIGHTNING, DROP_HEALTH_LARGE, DROP_ARMOR_SMALL, DROP_NONE } },
	// monster_gladiator
	{ { DROP_AMMO_RAILGUN, DROP_AMMO_RAILGUN, DROP_AMMO_NAILGUN, DROP_ARMOR_SMALL, DROP_HEALTH_LARGE, DROP_NONE } },
	// monster_lt_tank
	{ { DROP_AMMO_ROCKET, DROP_AMMO_ROCKET, DROP_AMMO_HYPERBLASTER, DROP_ARMOR_SMALL, DROP_HEALTH_LARGE, DROP_NONE } },
	// monster_hh_tank
	{ { DROP_AMMO_ROCKET, DROP_AMMO_ROCKET, DROP_AMMO_LIGHTNING, DROP_ARMOR_LARGE, DROP_HEALTH_LARGE, DROP_NONE } },
	// Awakening: monster_q4x_grunt_elite
	{ { DROP_HEALTH_LARGE, DROP_HEALTH_SMALL, DROP_ARMOR_SMALL, DROP_AMMO_SHOTGUN, DROP_AMMO_NAILGUN, DROP_NONE } },
	// Awakening: monster_q4x_retch
	{ { DROP_AMMO_LIGHTNING, DROP_AMMO_HYPERBLASTER, DROP_HEALTH_LARGE, DROP_ARMOR_SMALL, DROP_NONE, DROP_NONE } },
	// Awakening: monster_q4x_gunner_elite
	{ { DROP_AMMO_GRENADE, DROP_AMMO_ROCKET, DROP_AMMO_NAILGUN, DROP_ARMOR_SMALL, DROP_HEALTH_LARGE, DROP_NONE } },
	// Awakening: monster_q4x_walker
	{ { DROP_AMMO_ROCKET, DROP_AMMO_RAILGUN, DROP_ARMOR_LARGE, DROP_HEALTH_LARGE, DROP_AMMO_DMG, DROP_NONE } },
	// Awakening: monster_q4x_tank
	{ { DROP_AMMO_ROCKET, DROP_AMMO_DMG, DROP_ARMOR_LARGE, DROP_HEALTH_LARGE, DROP_AMMO_LIGHTNING, DROP_NONE } },
};

struct waveLootEntry_t {
	dropItem_t	item;
	int			unlockWave;
	int			lastWave;
	float		weight;
};

static const waveLootEntry_t waveLootTable[] = {
	{ DROP_HEALTH_SMALL,		1,  0, 1.15f },
	{ DROP_HEALTH_LARGE,		3,  0, 0.75f },
	{ DROP_ARMOR_SHARD,			1,  6, 0.90f },
	{ DROP_ARMOR_SMALL,			2,  0, 0.75f },
	{ DROP_ARMOR_LARGE,			6,  0, 0.40f },
	{ DROP_AMMO_MACHINEGUN,		1,  0, 1.00f },
	{ DROP_AMMO_SHOTGUN,		1,  0, 1.00f },
	{ DROP_AMMO_NAILGUN,		2,  0, 0.95f },
	{ DROP_AMMO_HYPERBLASTER,	3,  0, 0.90f },
	{ DROP_AMMO_GRENADE,		3,  0, 0.85f },
	{ DROP_AMMO_ROCKET,			5,  0, 0.80f },
	{ DROP_AMMO_LIGHTNING,		5,  0, 0.75f },
	{ DROP_AMMO_RAILGUN,		6,  0, 0.70f },
	{ DROP_AMMO_DMG,			9,  0, 0.35f },
};
static const int NUM_WAVE_LOOT = sizeof( waveLootTable ) / sizeof( waveLootTable[ 0 ] );

static const dropItem_t championDropPool[] = {
	DROP_HEALTH_LARGE, DROP_HEALTH_LARGE, DROP_ARMOR_SMALL, DROP_ARMOR_LARGE,
	DROP_ARMOR_LARGE, DROP_AMMO_ROCKET, DROP_AMMO_RAILGUN, DROP_AMMO_LIGHTNING, DROP_AMMO_DMG,
};

static const dropItem_t bossPowerupPool[] = {
	DROP_POWERUP_QUAD, DROP_POWERUP_HASTE, DROP_POWERUP_REGEN, DROP_POWERUP_INVIS,
};

inline dropItem_t PickWaveGenericDrop( const settings_t &s, int wave, random_t &rng,
	uint32_t allowedAmmoMask = ~0u, bool allowHealth = true ) {
	const int lootWave = (std::min)( (std::max)( 1, wave ), (std::max)( 1, s.contentPeakWave ) );
	float total = 0.0f;
	for ( int i = 0; i < NUM_WAVE_LOOT; i++ ) {
		const waveLootEntry_t &e = waveLootTable[ i ];
		if ( lootWave >= e.unlockWave && ( e.lastWave <= 0 || lootWave <= e.lastWave ) &&
			e.weight > 0.0f && DropAllowedForAmmoMask( e.item, allowedAmmoMask, allowHealth ) ) {
			total += e.weight;
		}
	}
	if ( !( total > 0.0f ) ) {
		return allowHealth ? DROP_HEALTH_SMALL : DROP_ARMOR_SMALL;
	}
	float r = rng.Float() * total;
	for ( int i = 0; i < NUM_WAVE_LOOT; i++ ) {
		const waveLootEntry_t &e = waveLootTable[ i ];
		if ( lootWave < e.unlockWave || ( e.lastWave > 0 && lootWave > e.lastWave ) ||
			e.weight <= 0.0f || !DropAllowedForAmmoMask( e.item, allowedAmmoMask, allowHealth ) ) {
			continue;
		}
		r -= e.weight;
		if ( r <= 0.0f ) {
			return e.item;
		}
	}
	return allowHealth ? DROP_HEALTH_SMALL : DROP_ARMOR_SMALL;
}

inline dropItem_t PickRegularDrop( const settings_t &s, int monsterType, int wave, int momentumTier,
	random_t &rng, float baseChance, float profileBias, float streakDropBonus, float streakUpgradeChance,
	uint32_t allowedAmmoMask = ~0u, bool allowHealth = true ) {
	const float chance = EffectiveDropChance( baseChance, streakDropBonus, momentumTier );
	if ( rng.Float() >= chance ) {
		return DROP_NONE;
	}
	dropItem_t item = DROP_NONE;
	if ( monsterType >= 0 && monsterType < NUM_MONSTER_TYPES && rng.Float() < Probability( profileBias, 0.85f ) ) {
		dropItem_t choices[ 6 ];
		int count = 0;
		for ( int i = 0; i < 6; i++ ) {
			const dropItem_t cand = monsterDropProfiles[ monsterType ].items[ i ];
			if ( cand != DROP_NONE && DropAllowedForAmmoMask( cand, allowedAmmoMask, allowHealth ) ) {
				choices[ count++ ] = cand;
			}
		}
		if ( count > 0 ) {
			item = choices[ rng.Int( count ) ];
		}
	}
	if ( item == DROP_NONE ) {
		item = PickWaveGenericDrop( s, wave, rng, allowedAmmoMask, allowHealth );
	}
	const float upChance = EffectiveDropChance( 0.0f, streakUpgradeChance, momentumTier );
	if ( item != DROP_NONE && upChance > 0.0f && rng.Float() < upChance ) {
		item = UpgradeDrop( item, allowedAmmoMask, allowHealth );
	}
	return item;
}

inline dropItem_t PickChampionDrop( int momentumTier, random_t &rng, float championDropChance,
	float streakDropBonus, float streakUpgradeChance, uint32_t allowedAmmoMask = ~0u, bool allowHealth = true ) {
	const float chance = EffectiveDropChance( championDropChance, streakDropBonus, momentumTier );
	if ( rng.Float() >= chance ) {
		return DROP_NONE;
	}
	const int poolSize = int( sizeof( championDropPool ) / sizeof( championDropPool[ 0 ] ) );
	dropItem_t eligible[ 16 ];
	int count = 0;
	for ( int i = 0; i < poolSize && count < 16; i++ ) {
		if ( DropAllowedForAmmoMask( championDropPool[ i ], allowedAmmoMask, allowHealth ) ) {
			eligible[ count++ ] = championDropPool[ i ];
		}
	}
	dropItem_t item = count > 0 ? eligible[ rng.Int( count ) ] : ( allowHealth ? DROP_HEALTH_LARGE : DROP_ARMOR_LARGE );
	const float upChance = EffectiveDropChance( 0.0f, streakUpgradeChance, momentumTier );
	if ( upChance > 0.0f && rng.Float() < upChance ) {
		item = UpgradeDrop( item, allowedAmmoMask, allowHealth );
	}
	return item;
}

inline dropItem_t PickBossDrop( random_t &rng, float powerupChance, uint32_t allowedAmmoMask = ~0u, bool allowHealth = true ) {
	if ( rng.Float() < Probability( powerupChance, 0.35f ) ) {
		const int pSize = int( sizeof( bossPowerupPool ) / sizeof( bossPowerupPool[ 0 ] ) );
		return bossPowerupPool[ rng.Int( pSize ) ];
	}
	const int poolSize = int( sizeof( championDropPool ) / sizeof( championDropPool[ 0 ] ) );
	dropItem_t eligible[ 16 ];
	int count = 0;
	for ( int i = 0; i < poolSize && count < 16; i++ ) {
		if ( DropAllowedForAmmoMask( championDropPool[ i ], allowedAmmoMask, allowHealth ) ) {
			eligible[ count++ ] = championDropPool[ i ];
		}
	}
	return count > 0 ? eligible[ rng.Int( count ) ] : ( allowHealth ? DROP_HEALTH_LARGE : DROP_ARMOR_LARGE );
}

/*
================
Rallying, Boss Carry/Regen, Gauntlet Shards, and Placement Relief (after MMREX)
================
*/
inline int EffectiveRallyKills( int baseKills, int wave, int fighters, int ralliesUsedThisWave ) {
	if ( baseKills <= 0 ) {
		return 0;
	}
	const int safeWave = (std::max)( 1, wave );
	const int extraFighters = (std::min)( 6, (std::max)( 0, fighters - 2 ) );
	const int waveBonus = ( safeWave - 1 ) / 4;
	const int raw = baseKills + extraFighters * 2 + waveBonus;
	const float repeatMult = 1.0f + 0.5f * float( (std::max)( 0, ralliesUsedThisWave ) );
	return (std::min)( 255, (std::max)( 1, int( float( raw ) * repeatMult + 0.5f ) ) );
}

inline bool RallyReady( int kills, int killsRequired, int used, int maxPerWave ) {
	return maxPerWave > 0 && used < maxPerWave && killsRequired > 0 && kills >= killsRequired;
}

inline int RallyKillCredit( bool isChampion ) {
	return isChampion ? 2 : 1;
}

// Dealing strictly more than half of a boss's total taken damage and landing
// the killing blow awards an extra life for the remainder of the wave (MMREX).
inline bool BossDamageEarnsLife( uint64_t totalBossDamage, uint64_t playerBossDamage ) {
	return totalBossDamage > 0 && playerBossDamage > totalBossDamage / 2;
}

inline float BossRegenRate( float baseRate, float perWave, float perDifficulty, float maxRate,
	int wave, int bossUnlockWave, int difficulty ) {
	baseRate = ClampFiniteFloat( baseRate, 0.0020f, 0.0f, 0.05f );
	perWave = ClampFiniteFloat( perWave, 0.00025f, 0.0f, 0.01f );
	perDifficulty = ClampFiniteFloat( perDifficulty, 0.0008f, 0.0f, 0.02f );
	maxRate = ClampFiniteFloat( maxRate, 0.0065f, 0.0f, 0.05f );
	if ( baseRate <= 0.0f || maxRate <= 0.0f ) {
		return 0.0f;
	}
	const int wavesPast = (std::max)( 0, wave - (std::max)( 1, bossUnlockWave ) );
	const int safeDiff = (std::max)( 0, (std::min)( 3, difficulty ) );
	const float rate = baseRate + float( wavesPast ) * perWave + float( safeDiff ) * perDifficulty;
	return (std::min)( maxRate, (std::max)( 0.0f, rate ) );
}

// Gauntlet melee finishers shed 2-6 armor shards scaled by monster point cost (MMREX Chainfist shards).
inline int GauntletShardCount( int monsterCost ) {
	const int safeCost = (std::max)( 1, monsterCost );
	return (std::min)( 6, (std::max)( 2, ( safeCost + 1 ) / 2 ) );
}

static const int HORDE_BOSS_EXCLUSIVE_MSEC = 6000;
static const int HORDE_BOSS_ABANDON_MSEC = 30000;
static const int HORDE_BOSS_ABANDON_FAILURES = 8;

inline bool BossHoldsSpawnSlot( int elapsedMs ) {
	return elapsedMs < HORDE_BOSS_EXCLUSIVE_MSEC;
}

inline bool BossPlacementAbandoned( int elapsedMs, int failures ) {
	return elapsedMs >= HORDE_BOSS_ABANDON_MSEC && failures >= HORDE_BOSS_ABANDON_FAILURES;
}

enum spawnRelief_t {
	SPAWN_RELIEF_NONE = 0,
	SPAWN_RELIEF_RELAXED,
	SPAWN_RELIEF_EXHAUSTED
};

inline spawnRelief_t SpawnReliefForStall( int failingMs, int failureStreak ) {
	if ( failureStreak < 8 || failingMs < 12000 ) {
		return SPAWN_RELIEF_NONE;
	}
	if ( failureStreak < 30 || failingMs < 60000 ) {
		return SPAWN_RELIEF_RELAXED;
	}
	return SPAWN_RELIEF_EXHAUSTED;
}

} // namespace horde
