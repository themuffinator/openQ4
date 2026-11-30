// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
//----------------------------------------------------------------
// HordeDirector.h
//
// openQ4 MP-26: the asset-free half of Horde, the co-operative wave mode.
//
// Everything that decides WHAT a wave contains lives here and nothing that
// decides WHERE or HOW it reaches the world: the roster and boss tables, the
// per-wave point budget and its taper past the content peak, fighter and map
// scaling, spawn pacing, the alive cap, unlock waves with featured first
// spawns, roster variety, champions, themed waves and the boss schedule.
//
// The shape follows Muff Mode's Horde for the Quake II Rerelease (MMREX,
// mm_horde*.cpp, mm_horde_ai_rules.h), adapted to Quake 4's Strogg rather
// than copied: Quake 4 monsters are fewer, tougher and costlier to send to a
// client, so the budget starts lower and the alive cap is smaller.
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
	{ "gladiator",	"monster_gladiator_shield",	"#str_41440",  6, 12, 4.0f, 0,				AAS_SIZE_48 },
	{ "hovertank",	"monster_big_hh_tank",		"#str_41441",  6, 12, 2.0f, 0,				AAS_SIZE_96 },
	{ "guardian",	"monster_network_guardian",	"#str_41442", 12, 18, 0.5f, 0,				AAS_SIZE_48 },
	{ "makron",		"monster_makron_jr",		"#str_41443", 18, 20, 1.0f, 0,				AAS_SIZE_96 },
	{ "valkaryne",	"monster_q4x_valkaryne",	"#str_41444", 12, 18, 0.8f, MF_AWAKENING,	AAS_SIZE_48 },
	{ "painlord",	"monster_q4x_pain_lord",	"#str_41445", 18, 22, 0.4f, MF_AWAKENING,	AAS_SIZE_96 },
};
static const int NUM_BOSS_PROFILES = sizeof( bossProfiles ) / sizeof( bossProfiles[ 0 ] );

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
settings_t

Defaults are the game's cvar defaults; the game copies its cvars in each wave.
================
*/
struct settings_t {
	// budget
	int		pointsBase = 10;
	int		pointsPerWave = 4;
	int		contentPeakWave = 12;
	float	lateBudgetFactor = 0.6f;	// share of pointsPerWave added per wave past the peak
	// scaling
	float	playerScaleFactor = 0.4f;	// each extra fighter adds this much of the budget
	int		playerScaleMax = 8;
	float	mapScaleRef = 3000.0f;		// spawn spread diagonal that means "normal sized"
	float	mapScaleFactor = 0.5f;
	// pacing (milliseconds)
	int		spawnIntervalMin = 400;
	int		spawnIntervalMax = 800;
	int		burstCount = 5;
	int		burstRest = 2000;
	int		firstSpawnDelay = 500;
	// population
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
	// champions
	bool	champions = true;
	int		championMaxPerRun = 2;
	float	championChance = 0.6f;
	int		championMinWave = 3;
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
	float	bossBudgetMult = 0.8f;
	float	bossHealthPerFighter = 0.25f;
	float	bossHealthPerWave = 0.03f;		// after the boss unlocks
	float	bossHealthWaveCap = 0.5f;		// at most +50% from waves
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

base + wave * perWave up to the content peak; past it each wave adds only a
share of perWave, so an endless run keeps rising without outrunning the alive
cap.  Scaled by fighter count and map size; never below one point.
================
*/
inline int BaseWaveBudget( const settings_t &s, int wave ) {
	wave = (std::max)( 1, wave );
	const int peak = (std::max)( 1, s.contentPeakWave );
	float budget;
	if ( wave <= peak ) {
		budget = float( s.pointsBase + wave * s.pointsPerWave );
	} else {
		budget = float( s.pointsBase + peak * s.pointsPerWave ) +
			float( wave - peak ) * s.pointsPerWave * (std::max)( 0.0f, s.lateBudgetFactor );
	}
	return (std::max)( 1, int( budget ) );
}

inline int WaveBudget( const settings_t &s, int wave, int fighters, float mapMult ) {
	const float budget = BaseWaveBudget( s, wave ) * PlayerMultiplier( s, fighters ) * mapMult;
	return (std::max)( 1, int( budget + 0.5f ) );
}

/*
================
AliveCap

How many counted monsters may be alive at once.  Grows slowly past the peak
and never past lateAliveCap; the server also clamps it to what its snapshot
budget can carry.
================
*/
inline int AliveCap( const settings_t &s, int wave ) {
	int cap = (std::max)( 1, s.maxAlive );
	if ( wave > s.contentPeakWave ) {
		cap = (std::min)( (std::max)( cap, s.lateAliveCap ), cap + ( wave - s.contentPeakWave ) * (std::max)( 0, s.lateAlivePerWave ) );
	}
	return cap;
}

inline bool IsBossWave( const settings_t &s, int wave ) {
	if ( !s.bossWaves || wave < s.bossMinWave || s.bossInterval <= 0 ) {
		return false;
	}
	return ( ( wave - s.bossMinWave ) % s.bossInterval ) == 0;
}

/*
================
Spawn pacing
================
*/
inline int SpawnInterval( const settings_t &s, random_t &rng, int spawnedThisWave ) {
	const int lo = (std::max)( 50, (std::min)( s.spawnIntervalMin, s.spawnIntervalMax ) );
	const int hi = (std::max)( lo, s.spawnIntervalMax );
	int delay = rng.Range( lo, hi );
	if ( s.burstCount > 0 && spawnedThisWave > 0 && ( spawnedThisWave % s.burstCount ) == 0 ) {
		delay += (std::max)( 0, s.burstRest );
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
SelectBoss

The newest profiles unlocked so far are preferred (those within three waves of
the latest unlock), the most recently fought is skipped when anything else is
available, and g_hordeBossForce names one outright.
================
*/
inline int SelectBoss( const availability_t &avail, int wave, int lastBoss, random_t &rng, const char *force = nullptr ) {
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
	int candidates[ NUM_BOSS_PROFILES ];
	int count = 0;
	for ( int pass = 0; pass < 2 && count == 0; pass++ ) {
		for ( int i = 0; i < NUM_BOSS_PROFILES; i++ ) {
			const bossProfile_t &b = bossProfiles[ i ];
			if ( !avail.boss[ i ] || b.unlockWave > wave || b.unlockWave < newestUnlock - 3 ) {
				continue;
			}
			if ( pass == 0 && i == lastBoss ) {
				continue;
			}
			candidates[ count++ ] = i;
		}
	}
	return count ? candidates[ rng.Int( count ) ] : -1;
}

/*
================
PlanWave

Fixes everything about a wave before its first spawn: its budget, whether it
is a boss or themed wave, which types it may use, which of those it features
first, and whether it carries a champion.
================
*/
inline wavePlan_t PlanWave( const settings_t &s, const availability_t &avail, int wave, int fighters, float mapMult,
	random_t &rng, championState_t &champions, int lastTheme, int lastBoss, const char *bossForce = nullptr ) {
	wavePlan_t plan;
	plan.wave = (std::max)( 1, wave );
	wave = plan.wave;
	plan.budget = WaveBudget( s, wave, fighters, mapMult );
	plan.aliveCap = AliveCap( s, wave );

	// boss
	if ( IsBossWave( s, wave ) ) {
		plan.boss = SelectBoss( avail, wave, lastBoss, rng, bossForce );
		if ( plan.boss >= 0 ) {
			plan.budget = (std::max)( 1, int( plan.budget * s.bossBudgetMult + 0.5f ) );
		}
	}

	// theme: never on a boss wave, never twice running, and only when enough
	// on-theme types are available to fill it
	if ( plan.boss < 0 && s.themedWaves && wave >= s.themeMinWave && rng.Float() < s.themeChance ) {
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

	// roster: every eligible type, trimmed at random down to a size between the
	// wave's minimum variety and all of them, always keeping the cheapest so
	// the budget can be spent to zero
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

	// featured: types that unlock on exactly this wave open it
	for ( int i = 0; i < plan.rosterCount; i++ ) {
		if ( monsterTypes[ plan.roster[ i ] ].unlockWave == wave ) {
			plan.featured[ plan.featuredCount++ ] = plan.roster[ i ];
		}
	}
	plan.featuredLeft = plan.featuredCount ? (std::max)( 0, s.featuredSpawns ) : 0;

	// champion: the run's allowance spread over the waves up to the peak, a
	// flat chance after it; never on a boss wave
	if ( s.champions && plan.boss < 0 && wave >= s.championMinWave ) {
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

/*
================
WaveCleared

A wave ends when nothing is left to spawn and no counted monster is alive.
================
*/
inline bool WaveCleared( const wavePlan_t &plan, bool bossPending, int aliveCounted ) {
	return plan.budget <= 0 && !bossPending && aliveCounted <= 0;
}

} // namespace horde
