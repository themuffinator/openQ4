//----------------------------------------------------------------
// Horde.cpp
//
// openQ4 MP-26: Horde, a co-operative wave mode against Quake 4's Strogg.
// See Horde.h for the shape and HordeDirector.h for the wave rules.
//----------------------------------------------------------------

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "../ai/AI.h"
#include "../ai/AAS.h"
#include "Horde.h"
#include "HordeSnapshot.h"

gameStateType_t rvHordeGameState::type = GS_HORDE;

// server tuning; the run-shaping values (waves, lives, The Awakening) are
// serverinfo in gamesys/SysCvar.cpp so clients can show them
static idCVar g_hordePointsBase(		"g_hordePointsBase",		"6",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: wave budget before the per-wave step", 1, 200 );
static idCVar g_hordePointsPerWave(		"g_hordePointsPerWave",		"5",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: budget points added each wave up to the content peak", 0, 100 );
static idCVar g_hordeContentPeak(		"g_hordeContentPeak",		"12",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: wave after which the budget grows more slowly", 1, 99 );
static idCVar g_hordeMaxAlive(			"g_hordeMaxAlive",			"24",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: most counted monsters alive at once before the content peak", 1, 48 );
static idCVar g_hordeLateMaxAlive(		"g_hordeLateMaxAlive",		"32",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: ceiling the alive cap grows to past the content peak", 1, 64 );
static idCVar g_hordeChampions(			"g_hordeChampions",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: allow champion monsters (tougher, harder hitting, shelled)" );
static idCVar g_hordeBossWaves(			"g_hordeBossWaves",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: a boss leads every sixth wave from wave 6" );
static idCVar g_hordeBossForce(			"g_hordeBossForce",			"",		CVAR_GAME, "Horde: boss profile id every boss wave uses when it can (gladiator, hovertank, guardian, makron, valkaryne, painlord)" );
static idCVar g_hordeThemedWaves(		"g_hordeThemedWaves",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: occasional swarm, melee and heavy waves" );
static idCVar g_hordeRallyKills(		"g_hordeRallyKills",		"12",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: base monster kills that bring an eliminated fighter back (scales with squad size, wave tier, and repeated rallies; 0 disables)", 0, 200 );
static idCVar g_hordeDropChance(		"g_hordeDropChance",		"0.3",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: chance a regular kill drops an item", 0.0f, 1.0f );
static idCVar g_hordeSpawnMinDist(		"g_hordeSpawnMinDist",		"384",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: closest a monster spawns to a living fighter", 64.0f, 4096.0f );
static idCVar g_hordeCorpseTime(		"g_hordeCorpseTime",		"6",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: seconds a monster corpse stays", 1, 60 );
static idCVar g_hordeStallTime(			"g_hordeStallTime",			"30",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: seconds a monster out of every fighter's view may stand still before it is moved", 5, 600 );
static idCVar g_hordeForceRun(			"g_hordeForceRun",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: monsters run wherever they have a run animation instead of walking near their goal or past obstacles" );
static idCVar g_hordeAggressiveRange(	"g_hordeAggressiveRange",	"1500",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: distance from which a monster's attacks start coming faster and harder as it closes in (0 keeps each monster's own)", 0, 8192 );
// a benchmark aid, and a cheat like any unflagged cvar in multiplayer
static idCVar g_hordeTestTarget(		"g_hordeTestTarget",		"0",	CVAR_GAME | CVAR_BOOL, "Horde benchmark: pin every fighter at the best-connected spawn spot and let no monster hurt them (hits still count)" );
static idCVar g_hordeDebugDamage(		"g_hordeDebugDamage",		"0",	CVAR_GAME | CVAR_BOOL | CVAR_NOCHEAT, "Horde: log every hit on a monster, with the time, attacker and weapon" );
static idCVar g_hordeRetargetTime(		"g_hordeRetargetTime",		"6",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: seconds between monsters choosing which fighter to hunt", 1, 60 );
static idCVar g_hordeSeed(				"g_hordeSeed",				"0",	CVAR_GAME | CVAR_INTEGER, "Horde: director seed, 0 for a new one each run" );
static idCVar g_hordeBuildNav(			"g_hordeBuildNav",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: compile and cache the monster navigation a map lacks while it loads" );
static idCVar g_hordeSwarmCoord(		"g_hordeSwarmCoord",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: swarm/crowd coordination (surround rings, ranged crossfire, crowd steering, yielding, and role-weighted targeting)" );
static idCVar g_hordeRouteBudget(		"g_hordeRouteBudget",		"24",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: max AAS reachability queries per server frame during periodic retargeting", 4, 256 );
// MMREX-inspired Horde refinements: adaptive pacing, strategy targeting, wildcards, momentum, profiled loot, anchors, markers
static idCVar g_hordeAdaptivePacing(	"g_hordeAdaptivePacing",	"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: adapt spawn cadence and alive cap smoothly to live combat pressure" );
static idCVar g_hordeTargetModel(		"g_hordeTargetModel",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: strategy-driven bounded utility targeting with reachability gating and switch hysteresis" );
static idCVar g_hordeTargetSpreadWeight("g_hordeTargetSpreadWeight","512",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: target spreading strength across living fighters (512 = baseline)", 0.0f, 4096.0f );
static idCVar g_hordeTargetAggression(	"g_hordeTargetAggression",	"1.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: weight multiplier on fighter threat (powerups, weapons, streaks, firing)", 0.0f, 2.0f );
static idCVar g_hordeTargetOpportunism(	"g_hordeTargetOpportunism",	"1.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: weight multiplier on fighter vulnerability (low health/armor, hurt, last life)", 0.0f, 2.0f );
static idCVar g_hordeWildcardChance(	"g_hordeWildcardChance",	"0.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: opt-in chance (0..1) of a bounded Wildcard modifier wave (0 = off)", 0.0f, 1.0f );
static idCVar g_hordeWildcardBossWaves(	"g_hordeWildcardBossWaves",	"0",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: allow Wildcard modifiers to coincide with boss waves" );
static idCVar g_hordeChampionForce(		"g_hordeChampionForce",		"0",	CVAR_GAME | CVAR_BOOL, "Horde: force a champion monster on every eligible non-boss, non-wildcard wave" );
static idCVar g_hordeWarmupCap(			"g_hordeWarmupCap",			"4",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: max reward-free practice monsters alive during warmup (0 = disabled)", 0, 16 );
static idCVar g_hordeItemRespawnScale(	"g_hordeItemRespawnScale",	"3.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: multiplier on map pickup respawn times (excluding weapons)", 1.0f, 10.0f );
static idCVar g_hordeDropProfileBias(	"g_hordeDropProfileBias",	"0.85",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: probability a regular drop pulls from the killed monster's tailored drop profile", 0.0f, 1.0f );
static idCVar g_hordeChampionDropChance("g_hordeChampionDropChance","1.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: base chance a champion drops a rich reward", 0.0f, 1.0f );
static idCVar g_hordeBossPowerupChance(	"g_hordeBossPowerupChance",	"0.35",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: chance a defeated boss drops a timed powerup instead of rich supplies", 0.0f, 1.0f );
static idCVar g_hordeStreakStep(		"g_hordeStreakStep",		"5",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: monster kills per kill-streak momentum tier", 1, 50 );
static idCVar g_hordeStreakMaxTier(		"g_hordeStreakMaxTier",		"3",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: maximum kill-streak momentum tier (0 = disable momentum)", 0, 10 );
static idCVar g_hordeStreakScoreBonus(	"g_hordeStreakScoreBonus",	"1",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: bonus score points per kill per active momentum tier", 0, 10 );
static idCVar g_hordeStreakDropBonus(	"g_hordeStreakDropBonus",	"0.08",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: extra item drop probability per active momentum tier", 0.0f, 0.5f );
static idCVar g_hordeStreakUpgradeChance("g_hordeStreakUpgradeChance","0.20",CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: per-tier chance a dropped item upgrades one step up its value ladder", 0.0f, 1.0f );
static idCVar g_hordeMomentumMessages(	"g_hordeMomentumMessages",	"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: show center-print notices when reaching a new momentum tier" );
static idCVar g_hordeWaveSurvivalBonus(	"g_hordeWaveSurvivalBonus",	"2",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: bonus points awarded for a flawless wave (kills with zero deaths)", 0, 50 );
static idCVar g_hordeRalliesPerWave(	"g_hordeRalliesPerWave",	"1",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: maximum eliminated fighters rallied back in one wave", 0, 16 );
static idCVar g_hordeRallyProtection(	"g_hordeRallyProtection",	"2.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: seconds of damage immunity granted to a rallied fighter", 0.0f, 15.0f );
static idCVar g_hordeMarkThreshold(		"g_hordeMarkThreshold",		"3",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: mark remaining monsters on the HUD once spawning ends and at most this many survive (0 = bosses only)", 0, 16 );
static idCVar g_hordeMapSpawnChance(	"g_hordeMapSpawnChance",	"0.75",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: probability of using map-authored info_horde_spawn anchors when eligible", 0.0f, 1.0f );
static idCVar g_hordeMapSpawnCooldown(	"g_hordeMapSpawnCooldown",	"3.0",	CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: default cooldown in seconds before reusing a map-authored spawn anchor", 0.0f, 30.0f );
static idCVar g_hordeInterWaveHeal(		"g_hordeInterWaveHeal",		"25",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: health restored to battered surviving fighters between waves (capped at max health, 0 disables)", 0, 100 );
static idCVar g_hordeRallyLoadout(		"g_hordeRallyLoadout",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: grant rallied fighters one modest wave-appropriate backup weapon in later waves" );
static idCVar g_hordeRallyHealthFraction("g_hordeRallyHealthFraction","0.75",CVAR_GAME | CVAR_FLOAT | CVAR_ARCHIVE, "Horde: fraction of max health a rallied fighter returns with (0.25..1.0)", 0.25f, 1.0f );
static idCVar g_hordeSquadRespawn(		"g_hordeSquadRespawn",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: respawn rallied and multi-life fighters beside a safe living squadmate when available" );
static idCVar g_hordeBossRegen(			"g_hordeBossRegen",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: allow bosses to slowly regenerate health after a brief combat damage lull" );
static idCVar g_hordeRewardMagnet(		"g_hordeRewardMagnet",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: gently pull unobstructed nearby monster drops toward the closest living fighter" );
static idCVar g_hordeGauntletShards(	"g_hordeGauntletShards",	"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: Gauntlet melee kills scatter 2-6 armor shards scaled by monster cost" );

// gameState packet tags; clear of rvRoundGameState's (0-4)
typedef enum {
	MSG_HORDE_ALIVE = 32,
	MSG_HORDE_SPAWNING,
	MSG_HORDE_BOSS,
	MSG_HORDE_THEME,
	MSG_HORDE_LIVES,
	MSG_HORDE_WILDCARD,
	MSG_HORDE_BOSS_HEALTH,
	MSG_HORDE_MARKERS,
	MSG_HORDE_RALLY,
	MSG_HORDE_STREAK,
	MSG_HORDE_RADAR,
	MSG_HORDE_OUTCOME,
} msgHorde_t;

static const int HORDE_MONSTER_TEAM			= 1;
static const int HORDE_DROP_REMOVE_MSEC		= 30000;
static const int HORDE_BOSS_RETRY_MSEC		= 1000;
static const int HORDE_SPAWN_ATTEMPTS		= 24;
static const int HORDE_NUDGE_MSEC			= 4000;
static const int HORDE_NUDGE_SWARM_MSEC		= 2500;
static const int HORDE_REACH_TRIES			= 6;
static const int HORDE_RING_REFRESH_MSEC	= 350;
static const int HORDE_PACK_THREAT_MSEC		= 3000;
static const float HORDE_ISOLATED_DIST		= 512.0f;
static const float HORDE_MAX_RANGE			= 2000.0f;
static const float HORDE_FOV				= 200.0f;
// spawn placement (FindReachingSpawnPoint, after MMREX's Horde)
static const float HORDE_SPAWN_FAR_DIST		= 512.0f;	// a far spot is at least this far from every fighter
static const float HORDE_SPAWN_HARD_MIN		= 192.0f;	// no spot nearer a fighter than this
static const float HORDE_SPAWN_WATCH_DIST	= 1024.0f;	// a fighter this near who looks at a spot spoils it
static const float HORDE_SPAWN_SCORE_DIST	= 2048.0f;	// distance that scores in full
static const float HORDE_SPAWN_HEAR_WALK	= 2048.0f;	// a fighter within this walk can hear a spot (with the PVS)
static const float HORDE_SPAWN_VIEW_DOT		= 0.5f;		// in front of a fighter: within 60 degrees of their view
static const float HORDE_SPAWN_FINALIST_WINDOW = 0.08f;
static const float HORDE_SPAWN_STEP			= 72.0f;	// a burst steps this far aside from a taken spot
static const int HORDE_HEAT_MSEC			= 3000;
static const float HORDE_HEAT_MAX			= 6.0f;
static const float HORDE_HEAT_DECAY			= 0.12f;	// per second
// a jump pad or teleporter trip, over its flight (AAS travel time)
static const float HORDE_LINK_COST			= 50.0f;
// si_hordeDifficulty: Easy, Normal, Hard, Nightmare
static const float hordeDifficultyHealth[ 4 ] = { 0.7f, 1.0f, 1.3f, 1.6f };
static const float hordeDifficultyDamage[ 4 ] = { 0.6f, 1.0f, 1.4f, 1.8f };
static const float hordeDifficultyBudget[ 4 ] = { 0.8f, 1.0f, 1.15f, 1.3f };

static int HordeDifficulty( void ) {
	return idMath::ClampInt( 0, 3, gameLocal.serverInfo.GetInt( "si_hordeDifficulty", "1" ) );
}
// how a monster arrives: a Teleport Dropper's spawn effect, and its own
// teleport-in animation where its model has one
static const char * const HORDE_ARRIVAL_FX		= "effects/monsters/teleport2.fx";
static const char * const HORDE_ARRIVAL_ANIM	= "teleport";
// how often a monster that cannot see its fighter learns where it is
static const int HORDE_TRACK_MSEC			= 2000;
// ChooseTarget's weights, in AAS travel time (about a third of a unit of distance)
static const float HORDE_CROWD_COST			= 150.0f;	// each other monster already on a fighter
static const float HORDE_KEEP_BONUS			= 100.0f;	// the fighter it already has
static const float HORDE_THREAT_BONUS		= 250.0f;	// the fighter who just hurt it
static const int HORDE_THREAT_MSEC			= 4000;
// target checks in a row (HORDE_TRACK_MSEC apart once one fails) a monster may
// spend unable to shoot or reach any fighter before it is moved: out of sight,
// and anywhere
static const int HORDE_STRANDED_HIDDEN		= 3;
static const int HORDE_STRANDED_ANYWHERE	= 10;
static const float HORDE_SPAWN_SCATTER		= 160.0f;
static const int HORDE_UNREACH_WINDOW_MSEC	= 12000;
static const float HORDE_STICKY_CLOSE_DIST	= 256.0f;
static const int HORDE_ELIM_REMIND_MSEC		= 20000;
static const int HORDE_BOSS_HP_SYNC_MSEC	= 150;
static const int HORDE_MARKER_SYNC_MSEC		= 500;
static const int HORDE_RADAR_SYNC_MSEC		= 250;
static const int HORDE_WARMUP_SPAWN_MSEC	= 2500;

static bool HordeFilterMatches( const idStr &filter, const char *candidate ) {
	if ( filter.IsEmpty() ) {
		return true;
	}
	if ( candidate == NULL || !candidate[ 0 ] ) {
		return false;
	}
	const char *p = filter.c_str();
	while ( *p ) {
		while ( *p == ' ' || *p == '\t' || *p == ',' || *p == ';' ) {
			p++;
		}
		if ( !*p ) {
			break;
		}
		const char *start = p;
		while ( *p && *p != ' ' && *p != '\t' && *p != ',' && *p != ';' ) {
			p++;
		}
		idStr token( start, 0, int( p - start ) );
		if ( token.Icmp( candidate ) == 0 || token == "*" ) {
			return true;
		}
	}
	return false;
}

float rvHordeGameState::FighterWeaponThreat01( int clientNum, const idPlayer *p ) {
	if ( p == NULL ) {
		return 0.15f;
	}
	const int weaponIdx = p->GetCurrentWeapon();
	if ( clientNum >= 0 && clientNum < MAX_CLIENTS ) {
		hordeFighterCrowd_t &fc = fighterCrowd[ clientNum ];
		const int argCount = p->spawnArgs.GetNumKeyVals();
		if ( fc.weaponCacheIdx == weaponIdx && fc.weaponCacheArgCount == argCount &&
			 fc.weaponCacheTime > 0 && gameLocal.time >= fc.weaponCacheTime && ( gameLocal.time - fc.weaponCacheTime ) < 2000 ) {
			return fc.weaponCacheThreat;
		}
		float threat = 0.20f;
		const char *name = p->spawnArgs.GetString( va( "def_weapon%d", weaponIdx ), "" );
		if ( name == NULL || !name[ 0 ] ) {
			threat = 0.25f;
		} else if ( idStr::FindText( name, "dmg", false ) >= 0 ) {
			threat = 1.00f;
		} else if ( idStr::FindText( name, "railgun", false ) >= 0 || idStr::FindText( name, "rocket", false ) >= 0 ) {
			threat = 0.85f;
		} else if ( idStr::FindText( name, "lightning", false ) >= 0 || idStr::FindText( name, "hyperblaster", false ) >= 0 ) {
			threat = 0.70f;
		} else if ( idStr::FindText( name, "nailgun", false ) >= 0 || idStr::FindText( name, "grenade", false ) >= 0 ||
			idStr::FindText( name, "shotgun", false ) >= 0 ) {
			threat = 0.55f;
		} else if ( idStr::FindText( name, "machinegun", false ) >= 0 ) {
			threat = 0.35f;
		}
		fc.weaponCacheIdx = weaponIdx;
		fc.weaponCacheArgCount = argCount;
		fc.weaponCacheTime = gameLocal.time;
		fc.weaponCacheThreat = threat;
		return threat;
	}
	return 0.25f;
}

/*
================
HordeAwakeningEnabled

The Awakening's Strogg join only when the server asks for them and its content
is mounted - which also means every client shares it (framework/async).
================
*/
static bool HordeAwakeningEnabled( void ) {
	return gameLocal.serverInfo.GetBool( "si_hordeAwakening" ) && FS_AwakeningActive();
}

/*
================
HordeAasFor

The AAS a roster entry paths with: its entityDef's use_aas, else the table's
hull.  NULL when the map has no such file.
================
*/
static idAAS *HordeAasFor( const idDict *dict, int tableSize ) {
	const char *aasName = dict != NULL ? dict->GetString( "use_aas", "" ) : "";
	if ( !aasName[ 0 ] ) {
		aasName = horde::AasSizeName( tableSize );
	}
	return gameLocal.GetAAS( aasName );
}

/*
================
HordeFighter

The player behind ent when it is a fighter still in the wave, else NULL.
================
*/
static idPlayer *HordeFighter( idEntity *ent ) {
	if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
		return NULL;
	}
	idPlayer *p = static_cast< idPlayer * >( ent );
	if ( p->spectating || p->health <= 0 || p->wantSpectate ) {
		return NULL;
	}
	return p;
}

static const int HORDE_STATIC_MASK = MASK_MONSTERSOLID & ~CONTENTS_BODY;

static idBounds HordeProbeBounds( idAAS *aas );
static bool HordeDropToFloor( const idBounds &bounds, idVec3 &point, int mask = MASK_MONSTERSOLID );
static bool HordePointInHazard( const idVec3 &point );

/*
================
rvHordeGameState::rvHordeGameState
================
*/
rvHordeGameState::rvHordeGameState( bool allocPrevious ) : rvRoundGameState( false ) {
	Clear();

	if ( allocPrevious ) {
		previousGameState = new rvHordeGameState( false );
	} else {
		previousGameState = NULL;
	}

	trackPrevious = allocPrevious;
}

/*
================
rvHordeGameState::Clear
================
*/
void rvHordeGameState::Clear( void ) {
	rvRoundGameState::Clear();

	settings = horde::settings_t();
	swarm = horde::swarmSettings_t();
	avail = horde::availability_t();
	champions = horde::championState_t();
	plan = horde::wavePlan_t();
	availabilityReady = false;
	availabilityAwakening = false;
	anchorsBuilt = false;
	mapWeaponsScanned = false;
	mapWeaponAmmoMask = horde::DropAmmoBit( horde::DROP_AMMO_MACHINEGUN );
	hadHumanFighterThisRun = false;
	runStarted = false;
	bossPending = false;
	bossPendingSince = 0;
	bossFailures = 0;
	bossInterleaveDefer = false;
	bossLastDamagedTime = 0;
	lastBossRegenTime = 0;
	bossDamageTotal = 0;
	memset( bossDamageByClient, 0, sizeof( bossDamageByClient ) );
	spawnFailureStreak = 0;
	spawnFailureStartTime = 0;
	lastTheme = horde::THEME_NONE;
	lastBoss = -1;
	memset( bossHistory, -1, sizeof( bossHistory ) );
	bossHistoryCount = 0;
	adaptiveLastWavePressure = 1.0f;
	lastAdaptiveSpawnMult = 1.0f;
	nextSpawnTime = 0;
	nextWarmupSpawnTime = 0;
	lastDamageTime = 0;
	waveStallStage = 0;
	stallRecoveries = 0;
	nudges = 0;
	swarmYields = 0;
	lofRepositions = 0;
	routeDeferred = 0;
	fighterHits = 0;
	spawnedThisWave = 0;
	spawnSerial = 0;
	engagedThisWave = 0;
	engageMsecSum = 0;
	fighterDamage = 0;
	attackerKinds = 0;
	mapScale = 0.0f;
	fightersAtWaveStart = 1;
	monsters.Clear();
	testSpotChosen = false;
	testSpot.Zero();
	linksBuilt = false;
	linkRoutes = 0;
	links.Clear();
	for ( int i = 0; i < horde::NUM_BOSS_PROFILES; i++ ) {
		bossCatalog[ i ].evaluated = false;
		bossCatalog[ i ].eligible = false;
		bossCatalog[ i ].rejectReason = horde::BOSS_ARENA_NO_AAS;
		bossCatalog[ i ].bestMetrics = horde::bossArenaMetrics_t();
		bossCatalog[ i ].eligibleAnchors.Clear();
		bossCatalog[ i ].eligibleSpots.Clear();
		bossCatalog[ i ].eligibleSpotOrigins.Clear();
	}
	anchors.Clear();
	for ( int i = 0; i < HORDE_MAX_SPOTS; i++ ) {
		spotHeat[ i ] = 0.0f;
		spotHeatTime[ i ] = 0;
		spotTraffic[ i ] = 0.0f;
		spotTrafficTime[ i ] = 0;
	}
	retargetCursor = 0;
	nextFlankSign = 1;
	lastRingAssignTime = 0;
	ringAssignDirty = true;
	lastBossHealthSyncTime = 0;
	lastMarkerSyncTime = 0;
	lastRadarSyncTime = 0;
	memset( fighterCrowd, 0, sizeof( fighterCrowd ) );
	killsTowardRally = 0;
	ralliesThisWave = 0;
	rallyCursor = 0;
	magnetDropCount = 0;
	memset( magnetDrops, 0, sizeof( magnetDrops ) );
	monstersAlive = 0;
	waveSpawning = false;
	waveBoss = -1;
	waveTheme = horde::THEME_NONE;
	waveWildcard = horde::WILDCARD_NONE;
	runOutcome = 0;
	runOutcomeWave = 0;
	bossHealth = 0;
	bossMaxHealth = 0;
	rallyProgress = 0;
	rallyTarget = 0;
	streakStep = 5;
	markerCount = 0;
	radarCount = 0;
	memset( radarBlips, 0, sizeof( radarBlips ) );
	for ( int i = 0; i < HORDE_MAX_MARKERS; i++ ) {
		markers[ i ].origin.Zero();
		markers[ i ].kind = HORDE_MARKER_REGULAR;
	}
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		waveKills[ i ] = 0;
		waveDeaths[ i ] = 0;
		killStreak[ i ] = 0;
		rallyProtectEndTime[ i ] = 0;
		lastElimRemindTime[ i ] = 0;
		eliminatedAtTime[ i ] = 0;
		ralliedCountThisWave[ i ] = 0;
		pendingRallyLoadout[ i ] = false;
		lives[ i ] = 0;
		momentumTier[ i ] = 0;
		streakProgress[ i ] = 0;
	}
}

/*
================
rvHordeGameState::ShiftMatchTime

Keeps every server-side Horde timer, cooldown, and stall deadline in step across
match pauses so unpausing never triggers instant stall watchdogs, boss
abandonment, boss regeneration, or premature rally-protection expiry.
================
*/
static void HordeShiftTime( int &timestamp, int deltaMsec ) {
	if ( timestamp > 0 ) {
		const int maxInt = 0x7fffffff;
		timestamp = timestamp > maxInt - deltaMsec ? maxInt : timestamp + deltaMsec;
	}
}

void rvHordeGameState::ShiftMatchTime( int deltaMsec ) {
	rvRoundGameState::ShiftMatchTime( deltaMsec );
	if ( deltaMsec <= 0 ) {
		return;
	}
	HordeShiftTime( bossPendingSince, deltaMsec );
	HordeShiftTime( bossLastDamagedTime, deltaMsec );
	HordeShiftTime( lastBossRegenTime, deltaMsec );
	HordeShiftTime( spawnFailureStartTime, deltaMsec );
	HordeShiftTime( nextSpawnTime, deltaMsec );
	HordeShiftTime( nextWarmupSpawnTime, deltaMsec );
	HordeShiftTime( lastDamageTime, deltaMsec );
	HordeShiftTime( lastBossHealthSyncTime, deltaMsec );
	HordeShiftTime( lastMarkerSyncTime, deltaMsec );
	HordeShiftTime( lastRadarSyncTime, deltaMsec );
	HordeShiftTime( lastRingAssignTime, deltaMsec );

	for ( int i = 0; i < monsters.Num(); i++ ) {
		hordeMonster_t &rec = monsters[ i ];
		HordeShiftTime( rec.deathTime, deltaMsec );
		HordeShiftTime( rec.lastProgressTime, deltaMsec );
		HordeShiftTime( rec.movingSince, deltaMsec );
		HordeShiftTime( rec.spawnTime, deltaMsec );
		HordeShiftTime( rec.firstHitTime, deltaMsec );
		HordeShiftTime( rec.launchLogTime, deltaMsec );
		HordeShiftTime( rec.linkSetTime, deltaMsec );
		HordeShiftTime( rec.unreachTime, deltaMsec );
		HordeShiftTime( rec.lastRetargetTime, deltaMsec );
		HordeShiftTime( rec.lastTrackTime, deltaMsec );
		HordeShiftTime( rec.lastRecoveryAttemptTime, deltaMsec );
	}
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		HordeShiftTime( rallyProtectEndTime[ i ], deltaMsec );
		HordeShiftTime( lastElimRemindTime[ i ], deltaMsec );
		HordeShiftTime( eliminatedAtTime[ i ], deltaMsec );
		HordeShiftTime( fighterCrowd[ i ].lastHurtTime, deltaMsec );
		HordeShiftTime( fighterCrowd[ i ].packThreatTime, deltaMsec );
		HordeShiftTime( fighterCrowd[ i ].ringCacheTime, deltaMsec );
		HordeShiftTime( fighterCrowd[ i ].weaponCacheTime, deltaMsec );
	}
	for ( int i = 0; i < HORDE_MAX_SPOTS; i++ ) {
		HordeShiftTime( spotHeatTime[ i ], deltaMsec );
		HordeShiftTime( spotTrafficTime[ i ], deltaMsec );
	}
	for ( int i = 0; i < anchors.Num(); i++ ) {
		HordeShiftTime( anchors[ i ].lastUsedTime, deltaMsec );
	}
	for ( int i = 0; i < magnetDropCount; i++ ) {
		HordeShiftTime( magnetDrops[ i ].expireTime, deltaMsec );
	}
}

/*
================
rvHordeGameState::PowerupsPaused

Freeze timed powerup countdowns between waves (countdown and wave-clear
intermission) so boss powerup drops and map pickups never bleed away while
nobody is fighting.
================
*/
bool rvHordeGameState::PowerupsPaused( void ) const {
	return currentState == GAMEON && roundState != RS_ACTIVE;
}

/*
================
rvHordeGameState::ItemRespawnScale
================
*/
float rvHordeGameState::ItemRespawnScale( void ) const {
	if ( currentState != GAMEON ) {
		return 1.0f;
	}
	return idMath::ClampFloat( 1.0f, 10.0f, g_hordeItemRespawnScale.GetFloat() );
}

/*
================
rvHordeGameState::PlayerGravityScale
================
*/
float rvHordeGameState::PlayerGravityScale( void ) const {
	if ( currentState == GAMEON && roundState == RS_ACTIVE ) {
		return horde::WildcardInfo( waveWildcard ).gravityScale;
	}
	return 1.0f;
}

/*
================
rvHordeGameState::PlayerProtected
================
*/
bool rvHordeGameState::PlayerProtected( int clientNum ) const {
	return clientNum >= 0 && clientNum < MAX_CLIENTS && rallyProtectEndTime[ clientNum ] > gameLocal.time;
}

/*
================
rvHordeGameState::ModifyPlayerDamage
================
*/
void rvHordeGameState::ModifyPlayerDamage( idPlayer *victim, idEntity *attacker, int &damage, int &armorSave ) const {
	if ( victim == NULL || attacker == victim ) {
		return;
	}
	if ( PlayerProtected( victim->entityNumber ) ) {
		damage = 0;
		armorSave = 0;
	}
}

/*
================
rvHordeGameState::KnockbackScale
================
*/
float rvHordeGameState::KnockbackScale( idPlayer *victim, idEntity *attacker ) const {
	if ( currentState == GAMEON && roundState == RS_ACTIVE ) {
		return horde::WildcardInfo( waveWildcard ).knockbackMult;
	}
	return 1.0f;
}

/*
================
rvHordeGameState::OnMonsterDamagedPlayer
================
*/
void rvHordeGameState::OnMonsterDamagedPlayer( idPlayer *victim, idAI *attacker, int damage ) const {
	if ( currentState != GAMEON || roundState != RS_ACTIVE || victim == NULL || attacker == NULL ||
		damage <= 0 || victim->health <= 0 || victim->spectating || TestTargetActive() ) {
		return;
	}
	if ( horde::WildcardInfo( waveWildcard ).pullOnHit ) {
		idVec3 pull = attacker->GetPhysics()->GetOrigin() - victim->GetPhysics()->GetOrigin();
		const float dist = pull.Length();
		if ( dist > 96.0f && dist < 1400.0f ) {
			pull.z = Max( pull.z, 0.0f );
			pull.Normalize();
			const float speed = idMath::ClampFloat( 180.0f, 380.0f, 160.0f + float( damage ) * 6.0f );
			const idVec3 oldVel = victim->GetPhysics()->GetLinearVelocity();
			idVec3 vel = oldVel + pull * speed;
			vel.z = Max( vel.z, 140.0f );
			victim->GetPhysics()->SetLinearVelocity( vel );
			if ( botManager.IsBot( victim->entityNumber ) ) {
				botManager.OnPlayerKnockback( victim, vel - oldVel );
			}
		}
	}
}

/*
================
rvHordeGameState::ModifyMonsterDamage
================
*/
int rvHordeGameState::ModifyMonsterDamage( idAI *monster, idEntity *inflictor, idEntity *attacker, int damage, const char *damageDefName ) const {
	if ( currentState != GAMEON || roundState != RS_ACTIVE || monster == NULL || damage <= 0 ) {
		return damage;
	}
	// Wildcards never alter boss units (HordeDirector.h contract).
	if ( monster->GetHordeMarker() == idAI::HORDE_MARKER_BOSS ) {
		return damage;
	}
	const horde::wildcardInfo_t &wc = horde::WildcardInfo( waveWildcard );
	if ( ( wc.gauntletMult != 1.0f || wc.nonGauntletMult != 1.0f ) &&
		attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) {
		const bool isGauntlet = ( damageDefName != NULL && idStr::FindText( damageDefName, "gauntlet", false ) >= 0 );
		const float mult = isGauntlet ? wc.gauntletMult : wc.nonGauntletMult;
		return Max( 1, int( float( damage ) * mult + 0.5f ) );
	}
	return damage;
}

/*
================
rvHordeGameState::GetLives
================
*/
int rvHordeGameState::GetLives( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return 0;
	}
	return lives[ clientNum ];
}

int rvHordeGameState::GetMomentumTier( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return 0;
	}
	return momentumTier[ clientNum ];
}

int rvHordeGameState::GetStreakProgress( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return 0;
	}
	return streakProgress[ clientNum ];
}

/*
================
rvHordeGameState::HudWaveText
================
*/
idStr rvHordeGameState::HudWaveText( void ) const {
	const int totalWaves = gameLocal.serverInfo.GetInt( "si_hordeWaves" );
	idStr text = totalWaves > 0
		? va( common->GetLocalizedString( "#str_41423" ), va( "%d", roundNumber ), va( "%d", totalWaves ) )
		: va( common->GetLocalizedString( "#str_41410" ), va( "%d", roundNumber ) );
	if ( roundState == RS_ACTIVE ) {
		// "WAVE 3 | 1 monster": a bar between the two, and the count's own
		// singular (languages that write "Monsters: 1" use the same label)
		text += "  |  ";
		text += va( common->GetLocalizedString( monstersAlive == 1 ? "#str_41411" : "#str_41413" ), va( "%d", monstersAlive ) );
		if ( gameLocal.serverInfo.GetInt( "si_hordeLives" ) > 1 && gameLocal.localClientNum >= 0 && gameLocal.localClientNum < MAX_CLIENTS ) {
			const int myLives = lives[ gameLocal.localClientNum ];
			if ( myLives > 0 ) {
				text += "  |  ";
				text += va( common->GetLocalizedString( myLives == 1 ? "#str_41460" : "#str_41459" ), va( "%d", myLives ) );
			}
		}
	}
	return text;
}

/*
================
rvHordeGameState::ReadSettings
================
*/
void rvHordeGameState::ReadSettings( void ) {
	// si_hordeDifficulty also sizes the waves
	const float budget = hordeDifficultyBudget[ HordeDifficulty() ];
	settings.pointsBase = Max( 1, (int)( g_hordePointsBase.GetInteger() * budget + 0.5f ) );
	settings.pointsPerWave = (int)( g_hordePointsPerWave.GetInteger() * budget + 0.5f );
	settings.contentPeakWave = g_hordeContentPeak.GetInteger();
	// Bound the server's alive cap against the measured MP-08 snapshot budget
	// (3 fragments worst-case full burst = 32 monsters; steady state <= 2.2 frags).
	const int snapshotCap = horde::MaxSafeAliveForBudget();
	settings.maxAlive = Min( g_hordeMaxAlive.GetInteger(), snapshotCap );
	settings.lateAliveCap = Min( Max( settings.maxAlive, g_hordeLateMaxAlive.GetInteger() ), snapshotCap );
	settings.champions = g_hordeChampions.GetBool();
	settings.championForce = g_hordeChampionForce.GetBool();
	settings.bossWaves = g_hordeBossWaves.GetBool();
	settings.themedWaves = g_hordeThemedWaves.GetBool();
	settings.wildcardChance = g_hordeWildcardChance.GetFloat();
	settings.wildcardAllowBossWaves = g_hordeWildcardBossWaves.GetBool();
}

/*
================
rvHordeGameState::BuildSpawnAnchors

Scans the loaded map file for optional mapper-authored Horde spawn anchors
(info_horde_spawn, info_horde_flying_spawn, info_horde_boss_spawn), after
MMREX's level-design anchor system. Stock MP maps with no anchors fall back
automatically to info_player_deathmatch spots.
================
*/
void rvHordeGameState::BuildSpawnAnchors( void ) {
	anchorsBuilt = true;
	anchors.Clear();
	const idMapFile *mapFile = gameLocal.GetMapFile();
	if ( mapFile == NULL ) {
		return;
	}
	const float defaultCooldown = g_hordeMapSpawnCooldown.GetFloat();
	for ( int i = 0; i < mapFile->GetNumEntities(); i++ ) {
		const idMapEntity *mapEnt = mapFile->GetEntity( i );
		if ( mapEnt == NULL ) {
			continue;
		}
		const char *cls = mapEnt->epairs.GetString( "classname", "" );
		hordeAnchorKind_t kind;
		if ( idStr::Icmp( cls, "info_horde_spawn" ) == 0 ) {
			kind = ANCHOR_GROUND;
		} else if ( idStr::Icmp( cls, "info_horde_flying_spawn" ) == 0 ) {
			kind = ANCHOR_FLYING;
		} else if ( idStr::Icmp( cls, "info_horde_boss_spawn" ) == 0 ) {
			kind = ANCHOR_BOSS;
		} else {
			continue;
		}
		hordeSpawnAnchor_t a;
		a.kind = kind;
		a.origin = mapEnt->epairs.GetVector( "origin", "0 0 0" );
		if ( !mapEnt->epairs.GetAngles( "angles", "0 0 0", a.angles ) ) {
			a.angles.Zero();
			a.angles.yaw = mapEnt->epairs.GetFloat( "angle", "0" );
		}
		a.angles.pitch = a.angles.roll = 0.0f;
		a.monsterFilter = mapEnt->epairs.GetString( "horde_monster", "" );
		a.bossFilter = mapEnt->epairs.GetString( "horde_boss", "" );
		a.minWave = mapEnt->epairs.GetInt( "horde_min_wave", "0" );
		a.maxWave = mapEnt->epairs.GetInt( "horde_max_wave", "0" );
		a.weight = Max( 0.05f, mapEnt->epairs.GetFloat( "horde_weight", "1" ) );
		a.cooldownSec = Max( 0.0f, mapEnt->epairs.GetFloat( "horde_cooldown", va( "%.2f", defaultCooldown ) ) );
		a.bossHealthMult = idMath::ClampFloat( 0.25f, 4.0f, mapEnt->epairs.GetFloat( "horde_boss_health_mult", "1" ) );
		a.bossDamageMult = idMath::ClampFloat( 0.25f, 4.0f, mapEnt->epairs.GetFloat( "horde_boss_damage_mult", "1" ) );
		a.lastUsedTime = -100000;
		anchors.Append( a );
	}
	if ( anchors.Num() > 0 ) {
		gameLocal.Printf( "Horde: found %d map spawn anchors\n", anchors.Num() );
	}
}

/*
================
rvHordeGameState::OnMapLoad

Runs once when a Horde map finishes loading on the server: builds jump-pad and
teleporter traversal links, scans map spawn anchors, and computes roster and
boss arena eligibility upfront so boss waves only select bosses that have a
sufficiently large, maneuverable, reachable arena on this map.
================
*/
void rvHordeGameState::OnMapLoad( void ) {
	if ( gameLocal.isClient ) {
		return;
	}
	ReadSettings();
	if ( !linksBuilt ) {
		BuildLinks();
	}
	if ( !anchorsBuilt ) {
		BuildSpawnAnchors();
	}
	if ( !availabilityReady ) {
		ComputeAvailability();
	}
}

/*
================
HordeBossPhysicalHull

Combines the boss's AAS hull with its entityDef size/mins/maxs so static-fit,
open-width sweeps, and ceiling clearance checks reflect the real monster body
(e.g. Gladiator/Guardian are 88u tall even though aas48 is 82u tall).
================
*/
static idBounds HordeBossPhysicalHull( const idDict *dict, const idAAS *aas ) {
	idBounds hull = aas->GetSettings()->boundingBoxes[ 0 ];
	if ( dict == NULL ) {
		return hull;
	}
	if ( dict->FindKey( "mins" ) != NULL && dict->FindKey( "maxs" ) != NULL ) {
		const idVec3 mins = dict->GetVector( "mins", "0 0 0" );
		const idVec3 maxs = dict->GetVector( "maxs", "0 0 0" );
		if ( maxs.x > mins.x && maxs.y > mins.y && maxs.z > mins.z ) {
			hull.AddPoint( mins );
			hull.AddPoint( maxs );
		}
	} else if ( dict->FindKey( "size" ) != NULL ) {
		const idVec3 sz = dict->GetVector( "size", "0 0 0" );
		if ( sz.x > 0.0f && sz.y > 0.0f && sz.z > 0.0f ) {
			hull.AddPoint( idVec3( -0.5f * sz.x, -0.5f * sz.y, 0.0f ) );
			hull.AddPoint( idVec3(  0.5f * sz.x,  0.5f * sz.y, sz.z ) );
		}
	}
	return hull;
}

/*
================
HordeAreaFloorAreaXY

Computes the exact 2D horizontal area of an AAS area's FACE_FLOOR polygons via
the shoelace formula (avoiding AABB inflation on diagonal rooms or corridors).
================
*/
static float HordeAreaFloorAreaXY( const idAASFile *file, int areaNum, bool allowFlyFallback ) {
	if ( file == NULL || areaNum <= 0 || areaNum >= file->GetNumAreas() ) {
		return 0.0f;
	}
	const aasArea_t &area = file->GetArea( areaNum );
	float totalArea = 0.0f;
	for ( int f = 0; f < area.numFaces; f++ ) {
		const int faceIdx = file->GetFaceIndex( area.firstFace + f );
		const aasFace_t &face = file->GetFace( abs( faceIdx ) );
		if ( !( face.flags & FACE_FLOOR ) || face.numEdges < 3 ) {
			continue;
		}
		float signed2 = 0.0f;
		for ( int e = 0; e < face.numEdges; e++ ) {
			const int edgeIdx = file->GetEdgeIndex( face.firstEdge + e );
			const aasEdge_t &edge = file->GetEdge( abs( edgeIdx ) );
			const idVec3 &v0 = file->GetVertex( edge.vertexNum[ edgeIdx < 0 ? 1 : 0 ] );
			const idVec3 &v1 = file->GetVertex( edge.vertexNum[ edgeIdx < 0 ? 0 : 1 ] );
			signed2 += v0.x * v1.y - v1.x * v0.y;
		}
		totalArea += 0.5f * idMath::Fabs( signed2 );
	}
	if ( totalArea <= 0.0f && allowFlyFallback && ( area.flags & AREA_REACHABLE_FLY ) ) {
		const idVec3 sz = area.bounds[ 1 ] - area.bounds[ 0 ];
		if ( sz.x > 0.0f && sz.y > 0.0f ) {
			totalArea = sz.x * sz.y;
		}
	}
	return totalArea;
}

/*
================
HordeBuildManeuverableSCCs

Partitions navigable AAS areas into strongly connected maneuverable components
using iterative Tarjan's SCC over TFL_WALK (plus TFL_FLY when flying and low
curb drops <= 96u). Two areas share a component only when a boss can traverse
between them and return, preventing one-way drop pits or disconnected pockets
from inflating an arena's usable movement space.
================
*/
static void HordeBuildManeuverableSCCs( const idAASFile *file, bool usesFlight, idList<int> &compOfArea, int &numComps ) {
	numComps = 0;
	compOfArea.Clear();
	if ( file == NULL ) {
		return;
	}
	const int numAreas = file->GetNumAreas();
	if ( numAreas <= 1 ) {
		return;
	}
	const int areaMask = usesFlight ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;
	const int reachMask = TFL_WALK | TFL_WALKOFFLEDGE | ( usesFlight ? TFL_FLY : 0 );

	compOfArea.SetNum( numAreas );
	idList<int> disc;
	idList<int> low;
	idList<byte> onStack;
	disc.SetNum( numAreas );
	low.SetNum( numAreas );
	onStack.SetNum( numAreas );
	for ( int i = 0; i < numAreas; i++ ) {
		compOfArea[ i ] = -1;
		disc[ i ] = -1;
		low[ i ] = -1;
		onStack[ i ] = 0;
	}

	struct tarjanFrame_t {
		int				area;
		idReachability *nextReach;
	};
	idList<tarjanFrame_t> callStack;
	idList<int> tarjanStack;
	int timer = 0;

	for ( int start = 1; start < numAreas; start++ ) {
		if ( disc[ start ] >= 0 || !( file->GetArea( start ).flags & areaMask ) ) {
			continue;
		}
		disc[ start ] = low[ start ] = timer++;
		tarjanStack.Append( start );
		onStack[ start ] = 1;
		tarjanFrame_t rootFrame;
		rootFrame.area = start;
		rootFrame.nextReach = file->GetArea( start ).reach;
		callStack.Append( rootFrame );

		while ( callStack.Num() > 0 ) {
			tarjanFrame_t &top = callStack[ callStack.Num() - 1 ];
			const int u = top.area;
			idReachability *r = top.nextReach;
			bool pushed = false;

			while ( r != NULL ) {
				top.nextReach = r->next;
				const int v = r->toAreaNum;
				const bool validReach =
					v > 0 && v < numAreas &&
					r->disableCount == 0 &&
					( r->travelType & reachMask ) != 0 &&
					( r->travelType & TFL_INVALID ) == 0 &&
					( file->GetArea( v ).flags & areaMask ) != 0 &&
					( !( r->travelType & TFL_WALKOFFLEDGE ) || ( r->start.z - r->end.z ) <= 96.0f );
				if ( validReach ) {
					if ( disc[ v ] < 0 ) {
						disc[ v ] = low[ v ] = timer++;
						tarjanStack.Append( v );
						onStack[ v ] = 1;
						tarjanFrame_t childFrame;
						childFrame.area = v;
						childFrame.nextReach = file->GetArea( v ).reach;
						callStack.Append( childFrame );
						pushed = true;
						break;
					} else if ( onStack[ v ] ) {
						low[ u ] = Min( low[ u ], disc[ v ] );
					}
				}
				r = top.nextReach;
			}

			if ( pushed ) {
				continue;
			}
			if ( low[ u ] == disc[ u ] ) {
				while ( tarjanStack.Num() > 0 ) {
					const int w = tarjanStack[ tarjanStack.Num() - 1 ];
					tarjanStack.RemoveIndex( tarjanStack.Num() - 1 );
					onStack[ w ] = 0;
					compOfArea[ w ] = numComps;
					if ( w == u ) {
						break;
					}
				}
				numComps++;
			}
			callStack.RemoveIndex( callStack.Num() - 1 );
			if ( callStack.Num() > 0 ) {
				const int parent = callStack[ callStack.Num() - 1 ].area;
				low[ parent ] = Min( low[ parent ], low[ u ] );
			}
		}
	}
}

/*
================
HordeSampleOpenArenaSpace

Measures true navigable combat-arena space around one sample point for a boss's
hull by stepping 8 radial rays (every 45 deg) through navigable space:
  - Stops at solid walls, pillars, and low overhangs (accounting for hover/flight
    headroom when req.usesFlight is set).
  - For ground/walkable-AAS bosses (!useFlyNav), also verifies continuous
    walkable floor and reachable AAS at each step so narrow balconies or catwalks
    overlooking an open void never masquerade as a wide combat arena.
Computes rotation-invariant openWidth, majorSpan, minorSpan, contiguous local
arena floorArea (star-polygon bounded by local width so long corridors cannot
inflate room area), and vertical floor-to-ceiling clearanceZ.
================
*/
static bool HordeSampleOpenArenaSpace( const idVec3 &sampleIn, const idBounds &physHull,
	idAAS *aas, bool useFlyNav, const horde::bossArenaReq_t &req, bool flyingEntity,
	float &localAreaOut, float &openWidthOut, float &majorSpanOut, float &minorSpanOut, float &clearanceZOut ) {
	localAreaOut = 0.0f;
	openWidthOut = 0.0f;
	majorSpanOut = 0.0f;
	minorSpanOut = 0.0f;
	clearanceZOut = 0.0f;
	if ( aas == NULL ) {
		return false;
	}
	idVec3 pt = sampleIn;
	if ( !flyingEntity ) {
		if ( !HordeDropToFloor( physHull, pt, HORDE_STATIC_MASK ) ) {
			return false;
		}
	}
	if ( HordePointInHazard( pt ) ) {
		return false;
	}
	const idTraceModel trm( physHull );
	idClipModel clip( trm );
	if ( gameLocal.Contents( NULL, pt, &clip, mat3_identity, HORDE_STATIC_MASK, NULL ) != 0 ) {
		idVec3 lifted = pt + idVec3( 0.0f, 0.0f, 4.0f );
		if ( gameLocal.Contents( NULL, lifted, &clip, mat3_identity, HORDE_STATIC_MASK, NULL ) != 0 ) {
			return false;
		}
		pt = lifted;
	}

	const float hullHeight = Max( 1.0f, physHull[ 1 ].z - physHull[ 0 ].z );
	const float maxUp = 512.0f;
	trace_t upTr;
	gameLocal.TraceBounds( NULL, upTr, pt, pt + idVec3( 0.0f, 0.0f, maxUp ), physHull, HORDE_STATIC_MASK, NULL );
	const float clearanceZ = hullHeight + maxUp * upTr.fraction;

	// Lift the bottom of the sweep hull by step height so 16-18u stairs/trims
	// don't read as walls, and expand top slightly for hover/flight bosses so
	// low doorways truncate the arena rather than connecting cramped rooms.
	idBounds stepHull = physHull;
	stepHull[ 0 ].z += Min( 18.0f, hullHeight * 0.25f );
	if ( req.usesFlight && clearanceZ >= req.minClearanceZ ) {
		stepHull[ 1 ].z += Min( 48.0f, Max( 0.0f, req.extraHeadroomZ * 0.5f ) );
	}

	const idBounds stepProbe( idVec3( -16.0f, -16.0f, -32.0f ), idVec3( 16.0f, 16.0f, 48.0f ) );
	const int areaFlags = useFlyNav ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;

	static const float invSqrt2 = 0.70710678f;
	static const idVec3 dirs[ 8 ] = {
		idVec3(  1.0f,      0.0f,     0.0f ),
		idVec3(  invSqrt2,  invSqrt2, 0.0f ),
		idVec3(  0.0f,      1.0f,     0.0f ),
		idVec3( -invSqrt2,  invSqrt2, 0.0f ),
		idVec3( -1.0f,      0.0f,     0.0f ),
		idVec3( -invSqrt2, -invSqrt2, 0.0f ),
		idVec3(  0.0f,     -1.0f,     0.0f ),
		idVec3(  invSqrt2, -invSqrt2, 0.0f ),
	};

	static const float STEP_DIST = 24.0f;
	static const int MAX_STEPS = 18;		// 432 units per ray -> up to 864u arena diameter
	float r[ 8 ];
	for ( int k = 0; k < 8; k++ ) {
		idVec3 cur = pt;
		float dist = 0.0f;
		for ( int s = 0; s < MAX_STEPS; s++ ) {
			const idVec3 next = cur + dirs[ k ] * STEP_DIST;
			trace_t tr;
			gameLocal.TraceBounds( NULL, tr, cur, next, stepHull, HORDE_STATIC_MASK, NULL );
			if ( tr.fraction < 1.0f ) {
				dist += STEP_DIST * tr.fraction;
				break;
			}
			idVec3 advanced = tr.endpos;
			if ( !useFlyNav ) {
				// Ground/walkable-AAS bosses cannot stride out over drops or voids:
				// follow gentle ramps/steps within +/- 36u and stop at cliff edges.
				trace_t floorTr;
				gameLocal.TraceBounds( NULL, floorTr,
					advanced + idVec3( 0.0f, 0.0f, 22.0f ),
					advanced - idVec3( 0.0f, 0.0f, 40.0f ),
					physHull, HORDE_STATIC_MASK, NULL );
				if ( floorTr.fraction >= 1.0f || floorTr.c.normal.z < 0.7f ) {
					break;
				}
				advanced = floorTr.endpos;
				if ( idMath::Fabs( advanced.z - pt.z ) > 96.0f || HordePointInHazard( advanced ) ) {
					break;
				}
				if ( aas->PointReachableAreaNum( advanced, stepProbe, AREA_REACHABLE_WALK ) == 0 ) {
					break;
				}
			} else {
				if ( HordePointInHazard( advanced ) ) {
					break;
				}
				if ( aas->PointReachableAreaNum( advanced, stepProbe, areaFlags ) == 0 ) {
					break;
				}
			}
			cur = advanced;
			dist += STEP_DIST;
		}
		r[ k ] = dist;
	}

	const float span0 = r[ 0 ] + r[ 4 ];
	const float span2 = r[ 2 ] + r[ 6 ];
	const float span1 = r[ 1 ] + r[ 5 ];
	const float span3 = r[ 3 ] + r[ 7 ];
	const float minorAxis = Min( span0, span2 );
	const float minorDiag = Min( span1, span3 );
	float openWidth, majorSpan, minorSpan;
	if ( minorAxis >= minorDiag ) {
		openWidth = minorAxis;
		majorSpan = Max( span0, span2 );
		minorSpan = minorAxis;
	} else {
		openWidth = minorDiag;
		majorSpan = Max( span1, span3 );
		minorSpan = minorDiag;
	}

	// Local star-polygon area around pt, capping individual rays to 1.5x openWidth
	// so a skinny long corridor cannot fake a wide arena's floor area.
	float localArea = 0.0f;
	const float rayCap = Max( 64.0f, openWidth * 1.5f );
	for ( int k = 0; k < 8; k++ ) {
		const float rk = Min( r[ k ], rayCap );
		const float rn = Min( r[ ( k + 1 ) & 7 ], rayCap );
		localArea += 0.5f * invSqrt2 * rk * rn;
	}

	localAreaOut = localArea;
	openWidthOut = openWidth;
	majorSpanOut = majorSpan;
	minorSpanOut = minorSpan;
	clearanceZOut = clearanceZ;
	return true;
}

/*
================
rvHordeGameState::BuildBossPlacementCatalog

Evaluates every boss profile on map load to determine whether the map actually
contains a sufficiently large, maneuverable, reachable arena for that boss —
not just a single static point where its bounding box fits. Records verified
arena anchors and spawn spots per boss so boss waves only select and deploy
bosses that can move and fight cleanly on this map.
================
*/
void rvHordeGameState::BuildBossPlacementCatalog( void ) {
	if ( !linksBuilt ) {
		BuildLinks();
	}
	const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
	int totalMapSpawns = 0;
	for ( int s = 0; s < spots.Num(); s++ ) {
		if ( spots[ s ] != NULL ) {
			totalMapSpawns++;
		}
	}

	int eligibleCount = 0;
	int consideredCount = 0;
	idStr includedList;
	idStr excludedList;

	for ( int i = 0; i < horde::NUM_BOSS_PROFILES; i++ ) {
		hordeBossArenaResult_t &result = bossCatalog[ i ];
		result.evaluated = false;
		result.eligible = false;
		result.rejectReason = horde::BOSS_ARENA_NO_AAS;
		result.bestMetrics = horde::bossArenaMetrics_t();
		result.eligibleAnchors.Clear();
		result.eligibleSpots.Clear();
		result.eligibleSpotOrigins.Clear();

		if ( !avail.boss[ i ] ) {
			continue;
		}
		consideredCount++;
		result.evaluated = true;

		const horde::bossProfile_t &b = horde::bossProfiles[ i ];
		const horde::bossArenaReq_t &req = horde::BossArenaRequirements( i );
		const idDict *dict = gameLocal.FindEntityDefDict( b.classname, false );
		idAAS *aas = HordeAasFor( dict, b.aasSize );
		idAASFile *file = aas != NULL ? aas->GetFile() : NULL;
		if ( aas == NULL || aas->GetSettings() == NULL || file == NULL || file->GetNumAreas() <= 1 ) {
			avail.boss[ i ] = false;
			result.rejectReason = horde::BOSS_ARENA_NO_AAS;
			excludedList += excludedList.Length() ? ", " : "";
			excludedList += va( "%s (%s)", b.id, horde::BossArenaRejectName( result.rejectReason ) );
			gameLocal.Printf( "Horde: boss %s EXCLUDED (%s)\n", b.id, horde::BossArenaRejectName( result.rejectReason ) );
			continue;
		}

		const idBounds physHull = HordeBossPhysicalHull( dict, aas );
		const idBounds probe = HordeProbeBounds( aas );
		const bool flyingEntity = dict != NULL && dict->GetBool( "flying" );
		const bool useFlyNav = ( flyingEntity || req.usesFlight ) && aas->GetSettings()->allowFlyReachabilities;
		const int areaFlags = useFlyNav ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;
		const int travelFlags = useFlyNav ? ( TFL_WALK | TFL_WALKOFFLEDGE | TFL_FLY ) : ( TFL_WALK | TFL_WALKOFFLEDGE );
		const float minSpawnClearanceZ = ( physHull[ 1 ].z - physHull[ 0 ].z ) + ( flyingEntity ? req.extraHeadroomZ : 4.0f );

		// Build maneuverable strongly connected components once for this boss's AAS.
		idList<int> compOfArea;
		int numComps = 0;
		HordeBuildManeuverableSCCs( file, useFlyNav, compOfArea, numComps );

		// Gather candidate boss spawn spots (boss anchors + player spawns/offsets)
		// that fit the boss's real physical hull and stand in a maneuverable component.
		struct bossCandidate_t {
			bool	isAnchor;
			int		index;
			int		area;
			int		comp;
			idVec3	origin;
		};
		idList<bossCandidate_t> cands;

		auto tryCandidateSpot = [&]( const idVec3 &rawPt, idVec3 &outPt, int &outArea, int &outComp ) -> bool {
			idVec3 pt = rawPt;
			if ( !flyingEntity && !HordeDropToFloor( physHull, pt, HORDE_STATIC_MASK ) ) {
				return false;
			}
			if ( HordePointInHazard( pt ) || !SpotFitsStaticGeometry( pt, physHull ) ) {
				return false;
			}
			trace_t ceilTr;
			gameLocal.TraceBounds( NULL, ceilTr, pt, pt + idVec3( 0.0f, 0.0f, 256.0f ), physHull, HORDE_STATIC_MASK, NULL );
			const float spotCeil = ( physHull[ 1 ].z - physHull[ 0 ].z ) + 256.0f * ceilTr.fraction;
			if ( spotCeil < minSpawnClearanceZ ) {
				return false;
			}
			const int area = aas->PointReachableAreaNum( pt, probe, areaFlags );
			if ( area <= 0 || area >= compOfArea.Num() || compOfArea[ area ] < 0 ) {
				return false;
			}
			outPt = pt;
			outArea = area;
			outComp = compOfArea[ area ];
			return true;
		};

		for ( int a = 0; a < anchors.Num(); a++ ) {
			if ( anchors[ a ].kind != ANCHOR_BOSS ) {
				continue;
			}
			if ( !HordeFilterMatches( anchors[ a ].bossFilter, b.id ) && !HordeFilterMatches( anchors[ a ].bossFilter, b.classname ) ) {
				continue;
			}
			idVec3 pt;
			int area = 0, comp = -1;
			if ( tryCandidateSpot( anchors[ a ].origin, pt, area, comp ) ) {
				bossCandidate_t c;
				c.isAnchor = true;
				c.index = a;
				c.area = area;
				c.comp = comp;
				c.origin = pt;
				cands.Append( c );
			}
		}

		static const float stepRadii[ 2 ] = { HORDE_SPAWN_STEP, HORDE_SPAWN_STEP * 1.5f };
		for ( int s = 0; s < spots.Num(); s++ ) {
			if ( spots[ s ] == NULL ) {
				continue;
			}
			const idVec3 base = spots[ s ]->GetPhysics()->GetOrigin();
			idVec3 pt;
			int area = 0, comp = -1;
			bool found = tryCandidateSpot( base, pt, area, comp );
			for ( int r = 0; r < 2 && !found; r++ ) {
				for ( int dir = 0; dir < 8 && !found; dir++ ) {
					const float angle = float( dir ) * ( idMath::TWO_PI / 8.0f );
					const idVec3 offset = base + idVec3( idMath::Cos( angle ), idMath::Sin( angle ), 0.0f ) * stepRadii[ r ];
					if ( tryCandidateSpot( offset, pt, area, comp ) && idMath::Fabs( pt.z - base.z ) <= 64.0f ) {
						found = true;
					}
				}
			}
			if ( found ) {
				bossCandidate_t c;
				c.isAnchor = false;
				c.index = s;
				c.area = area;
				c.comp = comp;
				c.origin = pt;
				cands.Append( c );
			}
		}

		if ( cands.Num() == 0 ) {
			avail.boss[ i ] = false;
			result.rejectReason = horde::BOSS_ARENA_NO_FIT;
			excludedList += excludedList.Length() ? ", " : "";
			excludedList += va( "%s (%s)", b.id, horde::BossArenaRejectName( result.rejectReason ) );
			gameLocal.Printf( "Horde: boss %s EXCLUDED (%s)\n", b.id, horde::BossArenaRejectName( result.rejectReason ) );
			continue;
		}

		// Map each player spawn to its nearest reachable area in this AAS (using a
		// generous probe so spawns slightly tucked beside a pillar still reflect
		// the adjacent room the boss engages them from).
		const idBounds wideProbe( idVec3( -128.0f, -128.0f, -64.0f ), idVec3( 128.0f, 128.0f, 96.0f ) );
		idList<int> mapSpawnAreas;
		idList<idVec3> mapSpawnOrigins;
		for ( int s = 0; s < spots.Num(); s++ ) {
			if ( spots[ s ] == NULL ) {
				continue;
			}
			const idVec3 org = spots[ s ]->GetPhysics()->GetOrigin();
			int sa = aas->PointReachableAreaNum( org, probe, areaFlags );
			if ( sa == 0 ) {
				sa = aas->PointReachableAreaNum( org, wideProbe, areaFlags );
			}
			mapSpawnAreas.Append( sa );
			mapSpawnOrigins.Append( org );
		}

		// Collect unique components that contain at least one fitting candidate spot.
		idList<int> uniqueComps;
		for ( int c = 0; c < cands.Num(); c++ ) {
			uniqueComps.AddUnique( cands[ c ].comp );
		}

		// Precompute per-area floor area only for areas in candidate components.
		const int numAreas = file->GetNumAreas();
		idList<bool> compInUse;
		compInUse.SetNum( numComps );
		for ( int c = 0; c < numComps; c++ ) {
			compInUse[ c ] = false;
		}
		for ( int u = 0; u < uniqueComps.Num(); u++ ) {
			compInUse[ uniqueComps[ u ] ] = true;
		}

		idList<float> areaFloors;
		areaFloors.SetNum( numAreas );
		for ( int a = 0; a < numAreas; a++ ) {
			areaFloors[ a ] = 0.0f;
		}
		for ( int a = 1; a < numAreas; a++ ) {
			const int comp = compOfArea[ a ];
			if ( comp >= 0 && compInUse[ comp ] ) {
				areaFloors[ a ] = HordeAreaFloorAreaXY( file, a, useFlyNav );
			}
		}

		idList<bool> compQualifies;
		compQualifies.SetNum( numComps );
		for ( int c = 0; c < numComps; c++ ) {
			compQualifies[ c ] = false;
		}

		float bestScore = -1.0f;
		horde::bossArenaReject_t bestReject = horde::BOSS_ARENA_NO_FIT;
		horde::bossArenaMetrics_t bestMetrics;

		for ( int u = 0; u < uniqueComps.Num(); u++ ) {
			const int comp = uniqueComps[ u ];
			horde::bossArenaMetrics_t m;

			// 1) Collect all areas in this maneuverable component and its total floor area.
			idList<int> compAreas;
			float compFloorTotal = 0.0f;
			for ( int a = 1; a < numAreas; a++ ) {
				if ( compOfArea[ a ] != comp ) {
					continue;
				}
				compAreas.Append( a );
				compFloorTotal += areaFloors[ a ];
			}
			m.navigableAreas = compAreas.Num();
			if ( m.navigableAreas <= 0 ) {
				continue;
			}

			// 2) Gather up to 32 well-spaced arena sample points: sample the largest-floor-area
			//    AAS centers FIRST so every boss always measures the component's roomiest
			//    open courtyards, then add candidate spawn spots.
			int repArea = 0;
			idVec3 repOrigin( 0.0f, 0.0f, 0.0f );
			for ( int c = 0; c < cands.Num(); c++ ) {
				if ( cands[ c ].comp == comp ) {
					repArea = cands[ c ].area;
					repOrigin = cands[ c ].origin;
					break;
				}
			}
			idList<idVec3> samplePoints;
			auto addSample = [&]( const idVec3 &pt, int cap ) {
				if ( samplePoints.Num() >= cap ) {
					return;
				}
				for ( int s = 0; s < samplePoints.Num(); s++ ) {
					if ( ( samplePoints[ s ] - pt ).LengthSqr() < Square( 72.0f ) ) {
						return;
					}
				}
				samplePoints.Append( pt );
			};
			while ( samplePoints.Num() < 16 ) {
				int bestAreaIdx = -1;
				float bestFloor = 0.0f;
				for ( int k = 0; k < compAreas.Num(); k++ ) {
					const int a = compAreas[ k ];
					if ( areaFloors[ a ] <= bestFloor ) {
						continue;
					}
					const idVec3 &ctr = file->GetArea( a ).center;
					bool tooClose = false;
					for ( int s = 0; s < samplePoints.Num(); s++ ) {
						if ( ( samplePoints[ s ] - ctr ).LengthSqr() < Square( 72.0f ) ) {
							tooClose = true;
							break;
						}
					}
					if ( !tooClose ) {
						bestFloor = areaFloors[ a ];
						bestAreaIdx = a;
					}
				}
				if ( bestAreaIdx < 0 ) {
					break;
				}
				samplePoints.Append( file->GetArea( bestAreaIdx ).center );
			}
			for ( int c = 0; c < cands.Num(); c++ ) {
				if ( cands[ c ].comp == comp ) {
					addSample( cands[ c ].origin, 32 );
				}
			}

			// Playable-map reachability: fraction of map player spawns this arena can
			// engage directly or via jump-pad / teleporter link chains (up to 2 hops).
			float reachFrac = 0.0f;
			if ( totalMapSpawns <= 0 ) {
				reachFrac = 1.0f;
			} else if ( repArea > 0 ) {
				idList<int> frontierAreas;
				idList<idVec3> frontierOrigins;
				frontierAreas.Append( repArea );
				frontierOrigins.Append( repOrigin );
				idList<bool> linkUsed;
				linkUsed.SetNum( links.Num() );
				for ( int li = 0; li < links.Num(); li++ ) {
					linkUsed[ li ] = false;
				}
				// Expand up to 2 link hops (e.g. stacked vertical jump pads).
				for ( int hop = 0; hop < 2; hop++ ) {
					const int frontierCount = frontierAreas.Num();
					for ( int li = 0; li < links.Num(); li++ ) {
						if ( linkUsed[ li ] ) {
							continue;
						}
						int entryArea = 0, exitArea = 0;
						if ( !LinkAreas( links[ li ], aas, useFlyNav, entryArea, exitArea ) ) {
							continue;
						}
						bool canEnter = false;
						for ( int fi = 0; fi < frontierCount; fi++ ) {
							if ( frontierAreas[ fi ] == entryArea ||
								aas->TravelTimeToGoalArea( frontierAreas[ fi ], frontierOrigins[ fi ], entryArea, travelFlags ) > 0 ) {
								canEnter = true;
								break;
							}
						}
						if ( canEnter ) {
							linkUsed[ li ] = true;
							frontierAreas.Append( exitArea );
							frontierOrigins.Append( links[ li ].exit );
						}
					}
				}
				int reachableSpawns = 0;
				for ( int s = 0; s < mapSpawnAreas.Num(); s++ ) {
					const int sa = mapSpawnAreas[ s ];
					if ( sa <= 0 ) {
						continue;
					}
					if ( sa == repArea || compOfArea[ sa ] == comp ) {
						reachableSpawns++;
						continue;
					}
					for ( int fi = 0; fi < frontierAreas.Num(); fi++ ) {
						if ( frontierAreas[ fi ] == sa ||
							aas->TravelTimeToGoalArea( frontierAreas[ fi ], frontierOrigins[ fi ], sa, travelFlags ) > 0 ) {
							reachableSpawns++;
							break;
						}
					}
				}
				reachFrac = float( reachableSpawns ) / float( totalMapSpawns );
			}

			// 3) Measure true local navigable combat arena at each sample point
			//    (floor-checked 8-direction rays stopping at walls AND drop-offs).
			float bestSampleScore = -1.0f;
			horde::bossArenaReject_t bestSampleVerdict = horde::BOSS_ARENA_NO_FIT;
			for ( int s = 0; s < samplePoints.Num(); s++ ) {
				float sArea = 0.0f, sWidth = 0.0f, sMajor = 0.0f, sMinor = 0.0f, sCeil = 0.0f;
				if ( !HordeSampleOpenArenaSpace( samplePoints[ s ], physHull, aas, useFlyNav, req, flyingEntity,
						sArea, sWidth, sMajor, sMinor, sCeil ) ) {
					continue;
				}
				horde::bossArenaMetrics_t sm;
				sm.navigableAreas = m.navigableAreas;
				sm.floorArea = Min( sArea, compFloorTotal > 0.0f ? compFloorTotal : sArea );
				sm.openWidth = sWidth;
				sm.majorSpan = sMajor;
				sm.minorSpan = sMinor;
				sm.clearanceZ = sCeil;
				sm.spawnReachFrac = reachFrac;
				const horde::bossArenaReject_t sv = horde::EvaluateBossArena( req, sm );
				const float sc = horde::BossArenaScore( req, sm );
				if ( ( sv == horde::BOSS_ARENA_OK && bestSampleVerdict != horde::BOSS_ARENA_OK ) ||
					( ( sv == horde::BOSS_ARENA_OK ) == ( bestSampleVerdict == horde::BOSS_ARENA_OK ) && sc > bestSampleScore ) ) {
					bestSampleScore = sc;
					bestSampleVerdict = sv;
					m = sm;
				}
			}

			const horde::bossArenaReject_t verdict = horde::EvaluateBossArena( req, m );
			if ( verdict == horde::BOSS_ARENA_OK ) {
				compQualifies[ comp ] = true;
			}
			const float score = horde::BossArenaScore( req, m );
			if ( ( verdict == horde::BOSS_ARENA_OK && bestReject != horde::BOSS_ARENA_OK ) ||
				( ( verdict == horde::BOSS_ARENA_OK ) == ( bestReject == horde::BOSS_ARENA_OK ) && score > bestScore ) ) {
				bestScore = score;
				bestReject = verdict;
				bestMetrics = m;
			}
		}

		for ( int c = 0; c < cands.Num(); c++ ) {
			if ( !compQualifies[ cands[ c ].comp ] ) {
				continue;
			}
			if ( cands[ c ].isAnchor ) {
				result.eligibleAnchors.AddUnique( cands[ c ].index );
			} else if ( result.eligibleSpots.FindIndex( cands[ c ].index ) < 0 ) {
				result.eligibleSpots.Append( cands[ c ].index );
				result.eligibleSpotOrigins.Append( cands[ c ].origin );
			}
		}

		bestMetrics.validSpots = result.eligibleAnchors.Num() + result.eligibleSpots.Num();
		result.bestMetrics = bestMetrics;
		result.eligible = ( bestMetrics.validSpots > 0 );
		result.rejectReason = result.eligible ? horde::BOSS_ARENA_OK : bestReject;

		if ( result.eligible ) {
			eligibleCount++;
			includedList += includedList.Length() ? ", " : "";
			includedList += b.id;
			gameLocal.Printf(
				"Horde: boss %s INCLUDED (arena: area=%.0f, width=%.0f, span=%.0fx%.0f, ceil=%.0f, reach=%.0f%%, spots=%d)\n",
				b.id, bestMetrics.floorArea, bestMetrics.openWidth, bestMetrics.majorSpan, bestMetrics.minorSpan,
				bestMetrics.clearanceZ, bestMetrics.spawnReachFrac * 100.0f, bestMetrics.validSpots );
		} else {
			avail.boss[ i ] = false;
			excludedList += excludedList.Length() ? ", " : "";
			excludedList += va( "%s (%s)", b.id, horde::BossArenaRejectName( result.rejectReason ) );
			gameLocal.Printf(
				"Horde: boss %s EXCLUDED (%s; best arena: area=%.0f/%.0f, width=%.0f/%.0f, span=%.0fx%.0f/%.0fx%.0f, ceil=%.0f/%.0f, reach=%.0f%%/%.0f%%)\n",
				b.id, horde::BossArenaRejectName( result.rejectReason ),
				bestMetrics.floorArea, req.minFloorArea,
				bestMetrics.openWidth, req.minOpenWidth,
				bestMetrics.majorSpan, bestMetrics.minorSpan, req.minMajorSpan, req.minMinorSpan,
				bestMetrics.clearanceZ, req.minClearanceZ,
				bestMetrics.spawnReachFrac * 100.0f, req.minSpawnReachFrac * 100.0f );
		}
	}

	gameLocal.Printf( "Horde: map-load boss eligibility: %d of %d bosses included%s%s%s%s\n",
		eligibleCount, consideredCount,
		includedList.Length() ? " [included: " : "", includedList.c_str(),
		includedList.Length() ? "]" : "",
		excludedList.Length() ? va( " [excluded: %s]", excludedList.c_str() ) : "" );
}

/*
================
rvHordeGameState::ComputeAvailability

A roster entry is fielded only when its entityDef exists, the map has the AAS
hull it paths with, and - for The Awakening's Strogg - The Awakening is
enabled.  Nothing is ever spawned to stand stuck in place.
================
*/
static bool HordeDictIsAI( const idDict *dict ) {
	if ( dict == NULL ) {
		return false;
	}
	const idTypeInfo *cls = idClass::GetClass( dict->GetString( "spawnclass" ) );
	return cls != NULL && cls->IsType( idAI::GetClassType() );
}

void rvHordeGameState::ComputeAvailability( void ) {
	const bool awakening = HordeAwakeningEnabled();
	int fielded = 0;

	if ( !anchorsBuilt ) {
		BuildSpawnAnchors();
	}

	avail = horde::availability_t();
	for ( int i = 0; i < horde::NUM_MONSTER_TYPES; i++ ) {
		const horde::monsterType_t &t = horde::monsterTypes[ i ];
		if ( ( t.flags & horde::MF_AWAKENING ) && !awakening ) {
			continue;
		}
		const idDict *dict = gameLocal.FindEntityDefDict( t.classname, false );
		if ( !HordeDictIsAI( dict ) ) {
			continue;
		}
		if ( HordeAasFor( dict, t.aasSize ) == NULL ) {
			gameLocal.DPrintf( "Horde: %s has no %s navigation on this map; left out\n", t.classname, dict->GetString( "use_aas", horde::AasSizeName( t.aasSize ) ) );
			continue;
		}
		avail.monster[ i ] = true;
		fielded++;
	}
	for ( int i = 0; i < horde::NUM_BOSS_PROFILES; i++ ) {
		const horde::bossProfile_t &b = horde::bossProfiles[ i ];
		if ( ( b.flags & horde::MF_AWAKENING ) && !awakening ) {
			continue;
		}
		const idDict *dict = gameLocal.FindEntityDefDict( b.classname, false );
		if ( !HordeDictIsAI( dict ) || HordeAasFor( dict, b.aasSize ) == NULL ) {
			continue;
		}
		avail.boss[ i ] = true;
	}
	BuildBossPlacementCatalog();
	availabilityReady = true;
	availabilityAwakening = awakening;
	gameLocal.Printf( "Horde: %d of %d monster types can be fielded on this map%s\n", fielded, horde::NUM_MONSTER_TYPES,
		awakening ? " (with The Awakening)" : "" );
	if ( fielded == 0 ) {
		gameLocal.Warning( "Horde: no monster can path on this map; build its navigation with aasEnsure or set g_hordeBuildNav 1" );
	}
}

/*
================
rvHordeGameState::MapScale

The bounding box diagonal of the map's player spawns sets how far monsters
have to travel; larger maps get a larger budget.
================
*/
float rvHordeGameState::MapScale( void ) {
	if ( mapScale > 0.0f ) {
		return mapScale;
	}
	const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
	idBounds bounds;
	bounds.Clear();
	for ( int i = 0; i < spots.Num(); i++ ) {
		if ( spots[ i ] != NULL ) {
			bounds.AddPoint( spots[ i ]->GetPhysics()->GetOrigin() );
		}
	}
	const float diagonal = bounds.IsCleared() ? 0.0f : ( bounds[ 1 ] - bounds[ 0 ] ).Length();
	mapScale = horde::MapMultiplier( settings, diagonal );
	return mapScale;
}

/*
================
rvHordeGameState::CountFighters
================
*/
int rvHordeGameState::CountFighters( void ) const {
	int count = 0;
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( !p->wantSpectate ) {
			count++;
		}
	}
	return count;
}

int rvHordeGameState::CountLiveFighters( void ) const {
	int count = 0;
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		if ( HordeFighter( gameLocal.entities[ i ] ) != NULL ) {
			count++;
		}
	}
	return count;
}

int rvHordeGameState::CountHumanFighters( void ) const {
	int count = 0;
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( !p->IsFakeClient() && !p->wantSpectate ) {
			count++;
		}
	}
	return count;
}

bool rvHordeGameState::HasEliminatedFighter( void ) const {
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) || !IsEliminated( i ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( !p->wantSpectate ) {
			return true;
		}
	}
	return false;
}

int rvHordeGameState::EffectiveRallyTarget( void ) const {
	const int baseKills = g_hordeRallyKills.GetInteger();
	if ( baseKills <= 0 ) {
		return 0;
	}
	const int fighters = Max( 1, Max( fightersAtWaveStart, CountFighters() ) );
	return horde::EffectiveRallyKills( baseKills, Max( 1, roundNumber ), fighters, ralliesThisWave );
}

static uint32_t HordeAmmoBitForWeaponName( const char *name ) {
	if ( name == NULL || !name[ 0 ] ) {
		return 0u;
	}
	if ( !idStr::Icmp( name, "weapon_machinegun" ) )		return horde::DropAmmoBit( horde::DROP_AMMO_MACHINEGUN );
	if ( !idStr::Icmp( name, "weapon_shotgun" ) )			return horde::DropAmmoBit( horde::DROP_AMMO_SHOTGUN );
	if ( !idStr::Icmp( name, "weapon_nailgun" ) )			return horde::DropAmmoBit( horde::DROP_AMMO_NAILGUN );
	if ( !idStr::Icmp( name, "weapon_hyperblaster" ) )		return horde::DropAmmoBit( horde::DROP_AMMO_HYPERBLASTER );
	if ( !idStr::Icmp( name, "weapon_grenadelauncher" ) )	return horde::DropAmmoBit( horde::DROP_AMMO_GRENADE );
	if ( !idStr::Icmp( name, "weapon_rocketlauncher" ) )	return horde::DropAmmoBit( horde::DROP_AMMO_ROCKET );
	if ( !idStr::Icmp( name, "weapon_railgun" ) )			return horde::DropAmmoBit( horde::DROP_AMMO_RAILGUN );
	if ( !idStr::Icmp( name, "weapon_lightninggun" ) )		return horde::DropAmmoBit( horde::DROP_AMMO_LIGHTNING );
	if ( !idStr::Icmp( name, "weapon_dmg" ) )				return horde::DropAmmoBit( horde::DROP_AMMO_DMG );
	return 0u;
}

void rvHordeGameState::BuildMapWeaponAmmoMask( void ) {
	mapWeaponsScanned = true;
	mapWeaponAmmoMask = horde::DropAmmoBit( horde::DROP_AMMO_MACHINEGUN );
	for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
		const char *cls = ent->spawnArgs.GetString( "classname" );
		const char *wcls = ent->spawnArgs.GetString( "weaponclass" );
		mapWeaponAmmoMask |= HordeAmmoBitForWeaponName( cls );
		mapWeaponAmmoMask |= HordeAmmoBitForWeaponName( wcls );
	}
}

uint32_t rvHordeGameState::LiveAmmoMask( void ) const {
	// Under fixed-loadout rules (Instagib / Weapon Arena), ammo pickups are
	// inhibited; return 0u so drops pivot to armor/health instead of useless ammo.
	if ( gameLocal.mpGame.HasFixedLoadout() ) {
		return 0u;
	}
	uint32_t mask = mapWeaponAmmoMask | horde::DropAmmoBit( horde::DROP_AMMO_MACHINEGUN );
	static const char * const kWeaponNames[] = {
		"weapon_shotgun", "weapon_nailgun", "weapon_hyperblaster",
		"weapon_grenadelauncher", "weapon_rocketlauncher",
		"weapon_railgun", "weapon_lightninggun", "weapon_dmg"
	};
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		for ( int w = 0; w < int( sizeof( kWeaponNames ) / sizeof( kWeaponNames[ 0 ] ) ); w++ ) {
			const int slot = p->SlotForWeapon( kWeaponNames[ w ] );
			if ( slot >= 0 && slot < MAX_WEAPONS && ( p->inventory.weapons & ( 1 << slot ) ) ) {
				mask |= HordeAmmoBitForWeaponName( kWeaponNames[ w ] );
			}
		}
	}
	return mask;
}

/*
================
rvHordeGameState::FindSquadRespawnSpot

Places a returning Horde fighter cleanly beside a safe, clear living squadmate
(solid floor, unobstructed hull, clear LOS, out of recent damage and immediate
monster threat), after MMREX's MM_Horde_RespawnBesideSquad.
================
*/
bool rvHordeGameState::FindSquadRespawnSpot( idPlayer *player, idVec3 &origin, idAngles &angles ) const {
	if ( player == NULL || !g_hordeSquadRespawn.GetBool() ) {
		return false;
	}
	const idBounds hull( idVec3( -16.0f, -16.0f, 0.0f ), idVec3( 16.0f, 16.0f, 72.0f ) );
	const idTraceModel trm( hull );
	idClipModel clip( trm );
	static const float kRingAnglesDeg[ 8 ] = { 180.0f, 135.0f, -135.0f, 90.0f, -90.0f, 45.0f, -45.0f, 0.0f };

	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *ally = HordeFighter( gameLocal.entities[ c ] );
		if ( ally == NULL || ally == player || IsEliminated( c ) || ally->GetPhysics() == NULL ) {
			continue;
		}
		if ( !ally->GetPhysics()->HasGroundContacts() ) {
			continue;
		}
		// Require squadmate to be out of immediate incoming damage
		if ( fighterCrowd[ c ].lastHurtTime > 0 && gameLocal.time - fighterCrowd[ c ].lastHurtTime < 2500 ) {
			continue;
		}
		const idVec3 allyOrg = ally->GetPhysics()->GetOrigin();
		if ( gameLocal.Contents( NULL, allyOrg + idVec3( 0.0f, 0.0f, 24.0f ), NULL, mat3_identity,
				CONTENTS_LAVA | CONTENTS_SLIME | CONTENTS_WATER, NULL ) != 0 ) {
			continue;
		}
		// Do not drop a returning player into a squadmate who is currently swarmed
		bool allySwarmed = false;
		for ( int m = 0; m < monsters.Num(); m++ ) {
			const idAI *ai = monsters[ m ].Monster();
			if ( ai == NULL || ai->health <= 0 || ai->aifl.dead ) {
				continue;
			}
			if ( ( ai->GetPhysics()->GetOrigin() - allyOrg ).LengthSqr() < Square( 220.0f ) ) {
				allySwarmed = true;
				break;
			}
		}
		if ( allySwarmed ) {
			continue;
		}

		const float baseYaw = ally->viewAngles.yaw;
		for ( int k = 0; k < 8; k++ ) {
			const float rad = DEG2RAD( baseYaw + kRingAnglesDeg[ k ] );
			const idVec3 probeStart = allyOrg + idVec3( idMath::Cos( rad ) * 72.0f, idMath::Sin( rad ) * 72.0f, 24.0f );
			trace_t tr;
			gameLocal.TraceBounds( NULL, tr, probeStart, probeStart - idVec3( 0.0f, 0.0f, 112.0f ), hull, MASK_PLAYERSOLID, ally );
			if ( tr.fraction <= 0.0f || tr.fraction >= 1.0f || tr.c.normal.z < 0.7f ) {
				continue;
			}
			const idVec3 cand = tr.endpos + idVec3( 0.0f, 0.0f, 4.0f + CM_BOX_EPSILON );
			if ( idMath::Fabs( cand.z - allyOrg.z ) > 48.0f ) {
				continue;
			}
			if ( gameLocal.Contents( NULL, cand + idVec3( 0.0f, 0.0f, 24.0f ), NULL, mat3_identity,
					CONTENTS_LAVA | CONTENTS_SLIME | CONTENTS_WATER, NULL ) != 0 ) {
				continue;
			}
			if ( gameLocal.Contents( NULL, cand, &clip, mat3_identity, MASK_PLAYERSOLID, NULL ) != 0 ) {
				continue;
			}
			// Require clear line of sight to the squadmate so we never spawn across a thin wall
			trace_t los;
			gameLocal.TracePoint( NULL, los, allyOrg + idVec3( 0.0f, 0.0f, 36.0f ), cand + idVec3( 0.0f, 0.0f, 36.0f ), MASK_SOLID, ally );
			if ( los.fraction < 1.0f ) {
				continue;
			}
			bool monsterTooClose = false;
			for ( int m = 0; m < monsters.Num(); m++ ) {
				const idAI *ai = monsters[ m ].Monster();
				if ( ai == NULL || ai->health <= 0 || ai->aifl.dead ) {
					continue;
				}
				if ( ( ai->GetPhysics()->GetOrigin() - cand ).LengthSqr() < Square( 160.0f ) ) {
					monsterTooClose = true;
					break;
				}
			}
			if ( monsterTooClose ) {
				continue;
			}
			origin = cand;
			angles.Set( 0.0f, baseYaw, 0.0f );
			return true;
		}
	}
	return false;
}

/*
================
rvHordeGameState::SelectRespawnPoint

For mid-wave Horde respawns (rallies and multi-life spawns), first tries a
clear spot beside a safe living squadmate; if everyone is in combat, falls back
to the unobstructed DM spawn farthest from living Strogg (never holding the
player out).
================
*/
bool rvHordeGameState::SelectRespawnPoint( idPlayer *player, idVec3 &origin, idAngles &angles ) {
	if ( player == NULL || currentState != GAMEON || roundState != RS_ACTIVE || TestTargetActive() ) {
		return false;
	}
	if ( FindSquadRespawnSpot( player, origin, angles ) ) {
		return true;
	}
	const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
	if ( spots.Num() == 0 ) {
		return false;
	}
	const idBounds hull( idVec3( -16.0f, -16.0f, 0.0f ), idVec3( 16.0f, 16.0f, 72.0f ) );
	const idTraceModel trm( hull );
	idClipModel clip( trm );
	idPlayerStart *bestSpot = NULL;
	float bestMinDistSqr = -1.0f;
	for ( int i = 0; i < spots.Num(); i++ ) {
		idPlayerStart *spot = spots[ i ];
		if ( spot == NULL ) {
			continue;
		}
		const idVec3 cand = spot->GetPhysics()->GetOrigin() + idVec3( 0.0f, 0.0f, 4.0f + CM_BOX_EPSILON );
		if ( gameLocal.Contents( NULL, cand, &clip, mat3_identity, MASK_PLAYERSOLID, NULL ) != 0 ) {
			continue;
		}
		float minDistSqr = 1e12f;
		for ( int m = 0; m < monsters.Num(); m++ ) {
			const idAI *ai = monsters[ m ].Monster();
			if ( ai == NULL || ai->health <= 0 || ai->aifl.dead ) {
				continue;
			}
			const float d2 = ( ai->GetPhysics()->GetOrigin() - cand ).LengthSqr();
			if ( d2 < minDistSqr ) {
				minDistSqr = d2;
			}
		}
		if ( minDistSqr > bestMinDistSqr ) {
			bestMinDistSqr = minDistSqr;
			bestSpot = spot;
		}
	}
	if ( bestSpot == NULL ) {
		return false;
	}
	bestSpot->PostEventMS( &EV_ActivateTargets, 0, player );
	origin = bestSpot->GetPhysics()->GetOrigin() + idVec3( 0.0f, 0.0f, 4.0f + CM_BOX_EPSILON );
	angles = bestSpot->GetPhysics()->GetAxis().ToAngles();
	angles.pitch = angles.roll = 0.0f;
	return true;
}

float rvHordeGameState::ComputeLiveAdaptiveSpawnMult( void ) const {
	if ( !g_hordeAdaptivePacing.GetBool() || TestTargetActive() ) {
		return 1.0f;
	}
	int liveCount = 0;
	float healthSum = 0.0f;
	int elimCount = 0;
	int totalDeaths = 0;
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( p->wantSpectate ) {
			continue;
		}
		totalDeaths += waveDeaths[ i ];
		if ( IsEliminated( i ) ) {
			elimCount++;
			continue;
		}
		if ( !p->spectating && p->health > 0 ) {
			const float effective = ( float( p->health ) + float( p->inventory.armor ) * 0.5f ) / 100.0f;
			healthSum += idMath::ClampFloat( 0.0f, 1.0f, effective );
			liveCount++;
		}
	}
	const float avgHealthRatio = liveCount > 0 ? ( healthSum / float( liveCount ) ) : 0.0f;
	const float deathPressure = idMath::ClampFloat( 0.0f, 1.0f,
		( float( elimCount ) + float( totalDeaths ) * 0.5f ) / float( Max( 1, fightersAtWaveStart ) ) );
	float clearRatio = 1.0f;
	if ( plan.spawned >= 4 ) {
		const int killed = Max( 0, plan.spawned - monstersAlive );
		clearRatio = float( killed + 1 ) / float( Max( 1, monstersAlive ) );
	}
	float mult = horde::ComputeAdaptiveSpawnMult( avgHealthRatio, deathPressure, clearRatio );
	// Keep opening waves 1-2 genuinely calm and relaxed: adaptive pacing may
	// still ease off if fighters struggle, but never accelerates early spawns.
	if ( roundNumber <= 2 && mult > 1.0f ) {
		mult = 1.0f;
	}
	return mult;
}

/*
================
rvHordeGameState::PlayerIsAlive

A fighter who has died with lives left is only waiting to respawn and still
counts; only elimination (PlayerDeath) takes anyone out of the wave.
================
*/
bool rvHordeGameState::PlayerIsAlive( idPlayer* player ) const {
	if ( player == NULL || player->wantSpectate ) {
		return false;
	}
	if ( player->team < 0 || player->team >= TEAM_MAX ) {
		return false;
	}
	return !IsEliminated( player->entityNumber );
}

/*
================
rvHordeGameState::NewState
================
*/
bool rvHordeGameState::NewState( mpGameState_t newState ) {
	if ( !rvRoundGameState::NewState( newState ) ) {
		return false;
	}
	if ( gameLocal.isClient ) {
		return true;
	}
	if ( newState == GAMEON ) {
		// a fresh run: a new seed, a new champion allowance, nobody's lives
		ReadSettings();
		const int seed = g_hordeSeed.GetInteger();
		rng.Seed( seed != 0 ? uint32_t( seed ) : uint32_t( gameLocal.random.RandomInt( 0x7fffffff ) ^ gameLocal.time ) );
		horde::RollChampionAllowance( settings, rng, champions );
		lastTheme = horde::THEME_NONE;
		lastBoss = -1;
		memset( bossHistory, -1, sizeof( bossHistory ) );
		bossHistoryCount = 0;
		adaptiveLastWavePressure = 1.0f;
		lastAdaptiveSpawnMult = 1.0f;
		rallyCursor = 0;
		hadHumanFighterThisRun = ( CountHumanFighters() > 0 );
		runStarted = true;
		mapScale = 0.0f;
		// the roster and boss arenas were evaluated when the map loaded; only
		// The Awakening turned on or off since then changes them
		if ( !availabilityReady || availabilityAwakening != HordeAwakeningEnabled() ) {
			ComputeAvailability();
		}
		BuildMapWeaponAmmoMask();
		RemoveMonsters( true );
		magnetDropCount = 0;
		waveWildcard = horde::WILDCARD_NONE;
		runOutcome = 0;
		runOutcomeWave = 0;
		bossHealth = 0;
		bossMaxHealth = 0;
		markerCount = 0;
		radarCount = 0;
		lastRadarSyncTime = 0;
		for ( int i = 0; i < MAX_CLIENTS; i++ ) {
			lives[ i ] = 0;
			waveKills[ i ] = 0;
			waveDeaths[ i ] = 0;
			killStreak[ i ] = 0;
			momentumTier[ i ] = 0;
			streakProgress[ i ] = 0;
			rallyProtectEndTime[ i ] = 0;
			lastElimRemindTime[ i ] = 0;
			eliminatedAtTime[ i ] = 0;
			ralliedCountThisWave[ i ] = 0;
			pendingRallyLoadout[ i ] = false;
		}
	} else if ( newState == COUNTDOWN || newState == GAMEREVIEW || newState == WARMUP ) {
		RemoveMonsters( true );
		hadHumanFighterThisRun = false;
		magnetDropCount = 0;
		runStarted = false;
		waveSpawning = false;
		monstersAlive = 0;
		waveBoss = -1;
		waveTheme = horde::THEME_NONE;
		waveWildcard = horde::WILDCARD_NONE;
		if ( newState != GAMEREVIEW ) {
			runOutcome = 0;
			runOutcomeWave = 0;
		}
		bossHealth = 0;
		bossMaxHealth = 0;
		markerCount = 0;
		radarCount = 0;
		lastRadarSyncTime = 0;
		nextWarmupSpawnTime = gameLocal.time + 1500;
		for ( int i = 0; i < MAX_CLIENTS; i++ ) {
			killStreak[ i ] = 0;
			momentumTier[ i ] = 0;
			streakProgress[ i ] = 0;
		}
	}
	return true;
}

/*
================
rvHordeGameState::GrantLives

Every fighter starts each wave with si_hordeLives lives. Survival kill-streak
Momentum carries across cleared waves (resetting on death, disconnect, or run
restart).
================
*/
void rvHordeGameState::GrantLives( void ) {
	const int grant = Max( 1, gameLocal.serverInfo.GetInt( "si_hordeLives" ) );
	streakStep = Max( 1, g_hordeStreakStep.GetInteger() );
	const int maxTier = g_hordeStreakMaxTier.GetInteger();
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		lives[ i ] = grant;
		waveKills[ i ] = 0;
		waveDeaths[ i ] = 0;
		const int tier = horde::PerformanceTier( killStreak[ i ], streakStep, maxTier );
		momentumTier[ i ] = tier;
		streakProgress[ i ] = ( maxTier <= 0 ) ? 0 : ( tier < maxTier ? ( killStreak[ i ] % streakStep ) : streakStep );
		rallyProtectEndTime[ i ] = 0;
		lastElimRemindTime[ i ] = 0;
		eliminatedAtTime[ i ] = 0;
		ralliedCountThisWave[ i ] = 0;
		pendingRallyLoadout[ i ] = false;
	}
}

/*
================
rvHordeGameState::PrepareNextRound
================
*/
void rvHordeGameState::PrepareNextRound( void ) {
	rvRoundGameState::PrepareNextRound();
	GrantLives();
	killsTowardRally = 0;
	ralliesThisWave = 0;
	rallyProgress = 0;
	rallyTarget = 0;
	waveSpawning = false;
	monstersAlive = 0;
	waveBoss = -1;
	waveTheme = horde::THEME_NONE;
	waveWildcard = horde::WILDCARD_NONE;
	runOutcome = 0;
	runOutcomeWave = 0;
	bossHealth = 0;
	bossMaxHealth = 0;
	markerCount = 0;
	lastRadarSyncTime = 0;
}

/*
================
rvHordeGameState::ResetRound

Waves do not restart the map: the world, its items and what the fighters
carry stay as they were.  Eliminated fighters come back for the new wave and
corpses are cleared away.
================
*/
void rvHordeGameState::ResetRound( void ) {
	if ( gameLocal.isClient ) {
		return;
	}
	RemoveMonsters( false );
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		eliminated[ i ] = false;
	}
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		idPlayer *p = static_cast< idPlayer * >( ent );
		if ( p->wantSpectate ) {
			continue;
		}
		if ( p->spectating ) {
			p->ServerSpectate( false );
		} else if ( p->health <= 0 ) {
			p->forceRespawn = true;
		}
	}
}

/*
================
rvHordeGameState::RoundBegin

The wave goes live: plan it, and start spawning shortly after.
================
*/
void rvHordeGameState::RoundBegin( void ) {
	rvRoundGameState::RoundBegin();
	if ( gameLocal.isClient ) {
		return;
	}
	if ( !availabilityReady ) {
		ComputeAvailability();
	}
	if ( !mapWeaponsScanned ) {
		BuildMapWeaponAmmoMask();
	}
	ReadSettings();
	// Ensure any fighter who joined during RS_COUNTDOWN starts the wave with
	// the full si_hordeLives allotment rather than 0 lives (after MMREX), and
	// zero out slots sealed as eliminated so mid-wave joiners never show
	// phantom lives on the HUD or scoreboard.
	const int waveLives = Max( 1, gameLocal.serverInfo.GetInt( "si_hordeLives" ) );
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		if ( IsEliminated( i ) ) {
			lives[ i ] = 0;
			continue;
		}
		if ( i >= gameLocal.numClients ) {
			continue;
		}
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( !p->wantSpectate && lives[ i ] <= 0 ) {
			lives[ i ] = waveLives;
		}
	}
	if ( CountHumanFighters() > 0 ) {
		hadHumanFighterThisRun = true;
	}
	fightersAtWaveStart = Max( 1, CountFighters() );
	plan = horde::PlanWave( settings, avail, roundNumber, fightersAtWaveStart, MapScale(), rng, champions, lastTheme, lastBoss,
		g_hordeBossForce.GetString(), bossHistory, bossHistoryCount );
	if ( g_hordeAdaptivePacing.GetBool() && !TestTargetActive() && roundNumber > FirstRoundNumber() ) {
		const float budgetMult = horde::ComputeAdaptiveBudgetMult( adaptiveLastWavePressure );
		plan.budget = Max( 1, int( plan.budget * budgetMult + 0.5f ) );
		plan.initialBudget = plan.budget;
	}
	// the server's snapshot budget, not just the director, bounds the cap
	plan.aliveCap = Min( plan.aliveCap, Max( 1, settings.lateAliveCap ) );
	bossPending = plan.boss >= 0;
	bossPendingSince = bossPending ? gameLocal.time : 0;
	bossFailures = 0;
	bossInterleaveDefer = false;
	bossLastDamagedTime = gameLocal.time;
	lastBossRegenTime = gameLocal.time;
	bossDamageTotal = 0;
	memset( bossDamageByClient, 0, sizeof( bossDamageByClient ) );
	spawnFailureStreak = 0;
	spawnFailureStartTime = 0;
	waveBoss = plan.boss;
	waveTheme = plan.theme;
	waveWildcard = plan.wildcard;
	bossHealth = 0;
	bossMaxHealth = 0;
	markerCount = 0;
	lastRadarSyncTime = 0;
	lastTheme = plan.theme;
	if ( plan.boss >= 0 ) {
		lastBoss = plan.boss;
		const int keep = Min( bossHistoryCount, int( HORDE_BOSS_HISTORY_MAX ) - 1 );
		for ( int h = keep; h > 0; h-- ) {
			bossHistory[ h ] = bossHistory[ h - 1 ];
		}
		bossHistory[ 0 ] = plan.boss;
		bossHistoryCount = Min( int( HORDE_BOSS_HISTORY_MAX ), bossHistoryCount + 1 );
	}
	waveSpawning = true;
	lastAdaptiveSpawnMult = 1.0f;
	nextSpawnTime = gameLocal.time + horde::WaveFirstSpawnDelay( settings, roundNumber );
	lastDamageTime = gameLocal.time;
	waveStallStage = 0;
	stallRecoveries = 0;
	nudges = 0;
	swarmYields = 0;
	lofRepositions = 0;
	routeDeferred = 0;
	retargetCursor = 0;
	fighterHits = 0;
	spawnedThisWave = 0;
	spawnSerial = 0;
	engagedThisWave = 0;
	engageMsecSum = 0;
	fighterDamage = 0;
	attackerKinds = 0;

	gameLocal.Printf( "Horde: wave %d, %d points, %d types, cap %d%s%s%s%s\n", roundNumber, plan.budget, plan.rosterCount, plan.aliveCap,
		plan.boss >= 0 ? va( ", boss %s", horde::bossProfiles[ plan.boss ].id ) : "",
		plan.theme != horde::THEME_NONE ? va( ", theme %d", plan.theme ) : "",
		plan.wildcard != horde::WILDCARD_NONE ? va( ", wildcard %s", horde::wildcardInfo[ plan.wildcard ].id ) : "",
		plan.champion ? ", champion" : "" );
	AnnounceWave();
}

/*
================
rvHordeGameState::AnnounceWave
================
*/
void rvHordeGameState::AnnounceWave( void ) {
	// openQ4: the announcer calls the wave's kind as it goes live, after the Horde start cue
	static const announcerSound_t themeCues[ horde::THEME_COUNT ] = {
		AS_NUM_SOUNDS, AS_HORDE_SWARM, AS_HORDE_CLOSING_IN, AS_HORDE_HEAVY_ASSAULT };
	static const announcerSound_t wildcardCues[ horde::WILDCARD_COUNT ] = {
		AS_NUM_SOUNDS,
		AS_HORDE_WILDCARD_CLONE_ARMY,
		AS_HORDE_WILDCARD_GLASS_CANNON,
		AS_HORDE_WILDCARD_LOW_GRAVITY,
		AS_HORDE_WILDCARD_PINBALL_NIGHT,
		AS_HORDE_WILDCARD_GAUNTLET_STORM,
		AS_HORDE_WILDCARD_GET_OVER_HERE };
	if ( plan.boss >= 0 ) {
		gameLocal.mpGame.CenterPrint( -1, "#str_41414" );
		gameLocal.mpGame.AnnounceTo( -1, AS_HORDE_BOSS_WAVE );
	} else if ( plan.wildcard != horde::WILDCARD_NONE && plan.wildcard < horde::WILDCARD_COUNT ) {
		gameLocal.mpGame.CenterPrint( -1, horde::wildcardInfo[ plan.wildcard ].banner );
		if ( wildcardCues[ plan.wildcard ] != AS_NUM_SOUNDS ) {
			gameLocal.mpGame.AnnounceTo( -1, wildcardCues[ plan.wildcard ] );
		}
	} else if ( plan.theme != horde::THEME_NONE ) {
		gameLocal.mpGame.CenterPrint( -1, horde::themeInfo[ plan.theme ].banner );
		if ( plan.theme > horde::THEME_NONE && plan.theme < horde::THEME_COUNT && themeCues[ plan.theme ] != AS_NUM_SOUNDS ) {
			gameLocal.mpGame.AnnounceTo( -1, themeCues[ plan.theme ] );
		}
	} else if ( plan.champion ) {
		gameLocal.mpGame.CenterPrint( -1, "#str_41422" );
		gameLocal.mpGame.AnnounceTo( -1, AS_HORDE_CHAMPION );
	}
}

/*
================
rvHordeGameState::BossCue

openQ4: the announcer's line naming a boss, by its profile id.
================
*/
announcerSound_t rvHordeGameState::BossCue( int boss ) {
	static const struct { const char *id; announcerSound_t cue; } cues[] = {
		{ "gladiator", AS_HORDE_BOSS_GLADIATOR }, { "hovertank", AS_HORDE_BOSS_HEAVY_HOVER_TANK },
		{ "guardian", AS_HORDE_BOSS_NETWORK_GUARDIAN }, { "makron", AS_HORDE_BOSS_MAKRON },
		{ "valkaryne", AS_HORDE_BOSS_VALKARYNE }, { "painlord", AS_HORDE_BOSS_PAIN_LORD } };
	if ( boss < 0 || boss >= horde::NUM_BOSS_PROFILES ) {
		return AS_NUM_SOUNDS;
	}
	for ( const auto &entry : cues ) {
		if ( idStr::Icmp( entry.id, horde::bossProfiles[ boss ].id ) == 0 ) {
			return entry.cue;
		}
	}
	return AS_NUM_SOUNDS;
}

/*
================
rvHordeGameState::CheckRoundEnd

Cleared: nothing left to spawn and nothing counted alive.  Lost: every
fighter is out of lives.
================
*/
bool rvHordeGameState::CheckRoundEnd( int &winningTeam ) {
	if ( CountLiveTeamPlayers( TEAM_MARINE ) == 0 ) {
		winningTeam = TEAM_STROGG;
		return true;
	}
	if ( hadHumanFighterThisRun && CountHumanFighters() == 0 ) {
		winningTeam = TEAM_STROGG;
		return true;
	}
	if ( horde::WaveCleared( plan, bossPending, monstersAlive ) && !waveSpawning ) {
		winningTeam = TEAM_MARINE;
		return true;
	}
	return false;
}

/*
================
rvHordeGameState::ResolveRoundTimeout

Waves are untimed (RoundTimeLimitSeconds); kept for completeness.
================
*/
int rvHordeGameState::ResolveRoundTimeout( void ) {
	return monstersAlive > 0 ? TEAM_STROGG : TEAM_MARINE;
}

/*
================
rvHordeGameState::AwardRound
================
*/
void rvHordeGameState::AwardRound( int winningTeam ) {
	roundWinner = winningTeam;
	if ( winningTeam != TEAM_MARINE ) {
		gameLocal.mpGame.CenterPrint( -1, "#str_41419" );
		return;
	}

	// Summarize how hard this wave pushed the team so adaptive pacing can nudge
	// the next wave's budget gently within [0.92, 1.08], award flawless bonuses
	// without overwriting the wave-cleared banner, name the wave's top slayer,
	// and give battered survivors a modest inter-wave breather recovery.
	int totalDeaths = 0;
	int liveCount = 0;
	float healthSum = 0.0f;
	int bestKills = 0;
	int mvpClient = -1;
	const int survivalBonus = g_hordeWaveSurvivalBonus.GetInteger();
	const int interWaveHeal = g_hordeInterWaveHeal.GetInteger();
	const bool canHeal = interWaveHeal > 0 && !gameLocal.mpGame.HasModifier( MPMOD_VAMPIRIC );
	const bool fixedLoadout = gameLocal.mpGame.HasFixedLoadout();
	const int mgAmmoIdx = !fixedLoadout ? rvWeapon::GetAmmoIndexForName( "ammo_machinegun" ) : -1;

	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		idPlayer *p = static_cast< idPlayer * >( ent );
		if ( p->wantSpectate ) {
			gameLocal.mpGame.CenterPrint( i, "#str_41412", idMultiplayerGame::CPARM_INT, roundNumber );
			continue;
		}
		totalDeaths += waveDeaths[ i ];
		if ( waveKills[ i ] > bestKills ) {
			bestKills = waveKills[ i ];
			mvpClient = i;
		}
		if ( !p->spectating && p->health > 0 ) {
			healthSum += idMath::ClampFloat( 0.0f, 1.0f, float( p->health ) / 100.0f );
			liveCount++;
			if ( canHeal && p->health < p->inventory.maxHealth ) {
				p->health = Min( p->inventory.maxHealth, p->health + interWaveHeal );
			}
			if ( mgAmmoIdx >= 0 && mgAmmoIdx < MAX_AMMOTYPES && p->inventory.ammo[ mgAmmoIdx ] < 40 ) {
				p->inventory.ammo[ mgAmmoIdx ] = 40;
			}
		}
		gameLocal.mpGame.AddPlayerWin( p, 1 );
		if ( survivalBonus > 0 && waveKills[ i ] > 0 && waveDeaths[ i ] == 0 ) {
			gameLocal.mpGame.AddPlayerScore( p, survivalBonus );
			rvScorePlums::ServerSend( p, p->GetPhysics()->GetAbsBounds().GetCenter(), survivalBonus );
			gameLocal.mpGame.CenterPrint( i, "#str_41465", idMultiplayerGame::CPARM_INT, roundNumber,
				idMultiplayerGame::CPARM_INT, survivalBonus );
			gameLocal.mpGame.AnnounceTo( i, AS_HORDE_FLAWLESS );	// openQ4
		} else {
			gameLocal.mpGame.CenterPrint( i, "#str_41412", idMultiplayerGame::CPARM_INT, roundNumber );
		}
	}
	if ( mvpClient >= 0 && bestKills > 0 ) {
		idStr mvpName = gameLocal.userInfo[ mvpClient ].GetString( "ui_name", "Marine" );
		gameLocal.ServerSendChatMessage( -1, "server", "#str_41466", va( ": %s^0 (%d)", mvpName.c_str(), bestKills ) );
	}
	const float avgHealth = liveCount > 0 ? ( healthSum / float( liveCount ) ) : 0.0f;
	const float deathStress = idMath::ClampFloat( 0.0f, 1.0f, float( totalDeaths ) / float( Max( 1, fightersAtWaveStart ) ) );
	// Centered around 1.0 (> 1.05 when team dominated, < 0.90 when team struggled).
	adaptiveLastWavePressure = horde::ClampAdaptiveSpawnMult( 1.0f + ( avgHealth - 0.55f ) * 0.45f - deathStress * 0.40f );
}

/*
================
rvHordeGameState::RoundEnd
================
*/
void rvHordeGameState::RoundEnd( int winningTeam ) {
	waveSpawning = false;
	bossPending = false;
	bossHealth = 0;
	bossMaxHealth = 0;
	rallyProgress = 0;
	rallyTarget = 0;
	markerCount = 0;
	lastRadarSyncTime = 0;
	if ( winningTeam != TEAM_MARINE ) {
		// the run is lost; nothing left fighting needs to keep running
		RemoveMonsters( true );
	} else {
		// Sweep any living auxiliary split fragments (e.g. Failed Transfer torso)
		// so they never attack celebrating survivors during inter-wave breather.
		for ( int i = monsters.Num() - 1; i >= 0; i-- ) {
			if ( !monsters[ i ].auxiliary ) {
				continue;
			}
			idAI *aux = monsters[ i ].Monster();
			if ( aux != NULL ) {
				aux->PostEventMS( &EV_Remove, 0 );
			}
			RemoveMonsterAt( i );
		}
	}
}

/*
================
rvHordeGameState::CheckMatchEnd

Lost when the fighters fall or the server empties; won by clearing the last
wave of a finite run.
================
*/
bool rvHordeGameState::CheckMatchEnd( int &winningTeam ) {
	winningTeam = TEAM_NONE;

	if ( CountFighters() == 0 && roundNumber > 0 ) {
		runOutcome = 2;
		runOutcomeWave = roundNumber;
		gameLocal.Printf( "Horde: run lost at wave %d (no fighters remaining)\n", roundNumber );
		gameLocal.mpGame.CenterPrint( -1, "#str_41419" );
		return true;
	}
	// Desertion defeat (after MMREX): if humans were fighting in this run and
	// every human leaves or spectates, end the deserted bot-only match cleanly.
	if ( hadHumanFighterThisRun && CountHumanFighters() == 0 && roundNumber > 0 ) {
		runOutcome = 2;
		runOutcomeWave = roundNumber;
		gameLocal.Printf( "Horde: run lost at wave %d (all human fighters left)\n", roundNumber );
		gameLocal.mpGame.CenterPrint( -1, "#str_41419" );
		return true;
	}
	if ( roundWinner == TEAM_STROGG ) {
		runOutcome = 2;
		runOutcomeWave = Max( 0, roundNumber );
		gameLocal.Printf( "Horde: run lost at wave %d\n", roundNumber );
		return true;
	}
	const int waves = gameLocal.serverInfo.GetInt( "si_hordeWaves" );
	if ( waves > 0 && roundWinner == TEAM_MARINE && roundNumber >= waves ) {
		runOutcome = 1;
		runOutcomeWave = Max( 1, roundNumber );
		gameLocal.Printf( "Horde: run won at wave %d\n", roundNumber );
		gameLocal.mpGame.CenterPrint( -1, "#str_41420", idMultiplayerGame::CPARM_INT, roundNumber );
		return true;
	}
	return false;
}

/*
================
rvHordeGameState::Run
================
*/
void rvHordeGameState::Run( void ) {
	rvRoundGameState::Run();

	if ( gameLocal.isClient ) {
		return;
	}
	if ( currentState == WARMUP ) {
		UpdateMonsters();
		if ( !IsWarmupDelayed() ) {
			RunWarmup();
		}
		return;
	}
	if ( currentState != GAMEON ) {
		return;
	}

	UpdateMonsters();
	ApplyPendingRallyLoadouts();
	UpdateRewardMagnets();
	if ( roundState == RS_ACTIVE ) {
		RunDirector();
		RegenerateBoss();
		RecoverStalls();
		UpdateEliminatedReminders();
	}
}

/*
================
rvHordeGameState::RunWarmup

Spawns a light, reward-free trickle of wave-1 Strogg during warmup while at
least one fighter is in the arena, giving players live target practice while
waiting for ready-up (after MMREX's warmup spawning).
================
*/
void rvHordeGameState::RunWarmup( void ) {
	const int cap = g_hordeWarmupCap.GetInteger();
	if ( cap <= 0 || TestTargetActive() || CountLiveFighters() <= 0 ) {
		return;
	}
	if ( gameLocal.time < nextWarmupSpawnTime ) {
		return;
	}
	if ( !availabilityReady ) {
		ComputeAvailability();
	}
	int livingWarmup = 0;
	for ( int i = 0; i < monsters.Num(); i++ ) {
		const idAI *m = monsters[ i ].Monster();
		if ( m != NULL && m->health > 0 && !m->aifl.dead ) {
			livingWarmup++;
		}
	}
	if ( livingWarmup >= cap ) {
		nextWarmupSpawnTime = gameLocal.time + 1000;
		return;
	}
	int pool[ horde::MAX_MONSTER_TYPES ];
	int poolCount = 0;
	for ( int i = 0; i < horde::NUM_MONSTER_TYPES; i++ ) {
		if ( avail.monster[ i ] && horde::TypeInRange( horde::monsterTypes[ i ], 1 ) ) {
			pool[ poolCount++ ] = i;
		}
	}
	if ( poolCount == 0 ) {
		nextWarmupSpawnTime = gameLocal.time + HORDE_WARMUP_SPAWN_MSEC;
		return;
	}
	const int pick = pool[ gameLocal.random.RandomInt( poolCount ) ];
	SpawnMonster( horde::monsterTypes[ pick ].classname, pick, -1, false, true );
	nextWarmupSpawnTime = gameLocal.time + HORDE_WARMUP_SPAWN_MSEC;
}

/*
================
rvHordeGameState::RunDirector
================
*/
void rvHordeGameState::RunDirector( void ) {
	if ( !waveSpawning ) {
		return;
	}
	if ( gameLocal.time < nextSpawnTime ) {
		return;
	}

	// Boss deploys first during its exclusive window (6s); if placement keeps
	// struggling past that window, interleave regular escorts instead of holding
	// the wave in dead silence, and abandon cleanly after 30s + 8 failures (MMREX).
	if ( bossPending ) {
		const horde::bossProfile_t &b = horde::bossProfiles[ plan.boss ];
		const int bossElapsed = Max( 0, gameLocal.time - bossPendingSince );
		if ( horde::BossPlacementAbandoned( bossElapsed, bossFailures ) ) {
			gameLocal.Warning( "Horde: boss %s could not deploy on this map", b.id );
			bossPending = false;
			nextSpawnTime = gameLocal.time + HORDE_BOSS_RETRY_MSEC;
			return;
		}
		const bool exclusive = horde::BossHoldsSpawnSlot( bossElapsed );
		bool tryBossNow = exclusive || plan.budget <= 0;
		if ( !tryBossNow ) {
			if ( bossInterleaveDefer ) {
				bossInterleaveDefer = false;
			} else {
				tryBossNow = true;
				bossInterleaveDefer = true;
			}
		}
		if ( tryBossNow ) {
			const bool relaxBoss = !exclusive;
			if ( SpawnMonster( b.classname, -1, plan.boss, false, false, false, relaxBoss ) != NULL ) {
				bossPending = false;
				bossInterleaveDefer = false;
				bossLastDamagedTime = gameLocal.time;
				lastBossRegenTime = gameLocal.time;
				horde::SpendBoss( plan );
				gameLocal.mpGame.CenterPrint( -1, b.nameString );
				// openQ4: the announcer names the boss as it arrives
				if ( BossCue( plan.boss ) != AS_NUM_SOUNDS ) {
					gameLocal.mpGame.AnnounceTo( -1, BossCue( plan.boss ) );
				}
				nextSpawnTime = gameLocal.time + 2500;
				return;
			}
			bossFailures++;
			if ( exclusive || plan.budget <= 0 ) {
				nextSpawnTime = gameLocal.time + HORDE_BOSS_RETRY_MSEC;
				return;
			}
		}
	}

	if ( plan.budget <= 0 ) {
		if ( !bossPending ) {
			waveSpawning = false;
		}
		return;
	}
	lastAdaptiveSpawnMult = ComputeLiveAdaptiveSpawnMult();
	const int effectiveAliveCap = horde::AdaptiveAliveCap( plan.aliveCap, lastAdaptiveSpawnMult );
	if ( monstersAlive >= effectiveAliveCap ) {
		// Holding back at the concurrency cap is working as intended, not a placement stall.
		spawnFailureStreak = 0;
		spawnFailureStartTime = 0;
		nextSpawnTime = gameLocal.time + 250;
		return;
	}
	const int failingMs = spawnFailureStartTime > 0 ? Max( 0, gameLocal.time - spawnFailureStartTime ) : 0;
	const horde::spawnRelief_t relief = horde::SpawnReliefForStall( failingMs, spawnFailureStreak );
	if ( relief == horde::SPAWN_RELIEF_EXHAUSTED ) {
		gameLocal.Warning( "Horde: unable to place remaining %d wave-%d points after %d failures; forfeiting remainder",
			plan.budget, roundNumber, spawnFailureStreak );
		horde::ForfeitBudget( plan );
		if ( !bossPending ) {
			waveSpawning = false;
		}
		spawnFailureStreak = 0;
		spawnFailureStartTime = 0;
		return;
	}
	if ( !SpawnNext( relief == horde::SPAWN_RELIEF_RELAXED ) ) {
		if ( spawnFailureStreak == 0 ) {
			spawnFailureStartTime = gameLocal.time;
		}
		spawnFailureStreak++;
		nextSpawnTime = gameLocal.time + 1000;
		return;
	}
	spawnFailureStreak = 0;
	spawnFailureStartTime = 0;
	nextSpawnTime = gameLocal.time + horde::SpawnInterval( settings, rng, plan.spawned, lastAdaptiveSpawnMult, roundNumber );
}

/*
================
rvHordeGameState::SpawnNext
================
*/
bool rvHordeGameState::SpawnNext( bool relaxed ) {
	const int type = horde::PickMonster( settings, plan, rng );
	if ( type < 0 ) {
		// nothing affordable is left; a themed wave never goes off theme
		horde::ForfeitBudget( plan );
		if ( !bossPending ) {
			waveSpawning = false;
		}
		return true;
	}
	const bool champion = plan.champion && plan.spawned == 0;
	if ( SpawnMonster( horde::monsterTypes[ type ].classname, type, -1, champion, false, false, relaxed ) == NULL ) {
		return false;
	}
	horde::SpendSpawn( plan, type );
	if ( champion ) {
		plan.champion = false;
	}
	if ( plan.budget <= 0 && !bossPending ) {
		waveSpawning = false;
	}
	return true;
}

/*
================
rvHordeGameState::SpotIsClear
================
*/
bool rvHordeGameState::SpotIsClear( const idVec3 &origin, const idBounds &bounds, const idClipModel *prebakedClip ) const {
	if ( prebakedClip != NULL ) {
		return gameLocal.Contents( NULL, origin, prebakedClip, mat3_identity, MASK_MONSTERSOLID, NULL ) == 0;
	}
	const idTraceModel trm( bounds );
	idClipModel clip( trm );
	return gameLocal.Contents( NULL, origin, &clip, mat3_identity, MASK_MONSTERSOLID, NULL ) == 0;
}

/*
================
rvHordeGameState::SpotFitsStaticGeometry

Tests world and monsterclip clearance while ignoring transient actors so
initial catalog checks never disqualify a spot because a fighter stood on it.
================
*/
bool rvHordeGameState::SpotFitsStaticGeometry( const idVec3 &origin, const idBounds &bounds ) const {
	const idTraceModel trm( bounds );
	idClipModel clip( trm );
	return gameLocal.Contents( NULL, origin, &clip, mat3_identity, HORDE_STATIC_MASK, NULL ) == 0;
}

/*
================
rvHordeGameState::FirstRoundNumber

si_hordeStartWave: a run can begin at a later wave, which plays as that wave
does in any run (MMREX's g_horde_starting_wave); a finite run never starts
past its last wave.
================
*/
int rvHordeGameState::FirstRoundNumber( void ) const {
	int start = Max( 1, gameLocal.serverInfo.GetInt( "si_hordeStartWave", "1" ) );
	const int waves = gameLocal.serverInfo.GetInt( "si_hordeWaves" );
	if ( waves > 0 ) {
		start = Min( start, waves );
	}
	return start;
}

/*
================
rvHordeGameState::TestTargetActive
================
*/
bool rvHordeGameState::TestTargetActive( void ) const {
	return g_hordeTestTarget.GetBool();
}

/*
================
rvHordeGameState::SwarmCoordActive
================
*/
bool rvHordeGameState::SwarmCoordActive( void ) const {
	return g_hordeSwarmCoord.GetBool();
}

/*
================
rvHordeGameState::PinTestTarget

g_hordeTestTarget: every fighter stands at one spot, the player spawn that the
most other spawns can walk to (aas48, the hull most of the roster uses), so a
benchmark run measures the monsters against the same still target each time.
================
*/
void rvHordeGameState::PinTestTarget( void ) {
	if ( !g_hordeTestTarget.GetBool() ) {
		return;
	}
	if ( !testSpotChosen ) {
		idAAS *aas = gameLocal.GetAAS( "aas48" );
		const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
		if ( aas == NULL || aas->GetSettings() == NULL || spots.Num() == 0 ) {
			return;
		}
		const idBounds &hull = aas->GetSettings()->boundingBoxes[ 0 ];
		const int travelFlags = TFL_WALK | TFL_AIR | TFL_WALKOFFLEDGE;
		int bestCount = -1;
		for ( int i = 0; i < spots.Num(); i++ ) {
			if ( spots[ i ] == NULL ) {
				continue;
			}
			const idVec3 &goal = spots[ i ]->GetPhysics()->GetOrigin();
			const int goalArea = aas->PointReachableAreaNum( goal, hull, AREA_REACHABLE_WALK );
			if ( !goalArea ) {
				continue;
			}
			int count = 0;
			for ( int j = 0; j < spots.Num(); j++ ) {
				if ( j == i || spots[ j ] == NULL ) {
					continue;
				}
				const idVec3 &from = spots[ j ]->GetPhysics()->GetOrigin();
				const int fromArea = aas->PointReachableAreaNum( from, hull, AREA_REACHABLE_WALK );
				if ( fromArea && ( fromArea == goalArea || aas->TravelTimeToGoalArea( fromArea, from, goalArea, travelFlags ) > 0 ) ) {
					count++;
				}
			}
			if ( count > bestCount ) {
				bestCount = count;
				testSpot = goal;
			}
		}
		if ( bestCount < 0 ) {
			return;
		}
		testSpotChosen = true;
		gameLocal.Printf( "HORDE_TEST_TARGET at %d %d %d, reachable from %d of %d spawns\n",
			(int)testSpot.x, (int)testSpot.y, (int)testSpot.z, bestCount, spots.Num() - 1 );
	}
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		p->health = Max( p->health, 100 );
		if ( ( p->GetPhysics()->GetOrigin() - testSpot ).LengthSqr() > Square( 32.0f ) ) {
			p->GetPhysics()->SetOrigin( testSpot );
			p->GetPhysics()->SetLinearVelocity( vec3_origin );
		}
	}
}

/*
================
rvHordeGameState::PlayArrivalEffect

The Teleport Dropper's spawn effect where a monster arrives, sent to clients.
================
*/
void rvHordeGameState::PlayArrivalEffect( const idVec3 &origin ) {
	const idDecl *effect = ( const idDecl * )declManager->FindEffect( HORDE_ARRIVAL_FX, false );
	if ( effect != NULL ) {
		gameLocal.PlayEffect( effect, origin, idVec3( 0.0f, 0.0f, 1.0f ).ToMat3(), false, vec3_origin, true );
	}
}

/*
================
HordeProbeBounds

The probe idAI::PointReachableAreaNum stands a point in for a hull's AAS.
================
*/
static idBounds HordeProbeBounds( idAAS *aas ) {
	idVec3 size = aas->GetSettings()->boundingBoxes[ 0 ][ 1 ] * 2.0f;
	idBounds probe;
	probe[ 0 ] = -size;
	size.z = 32.0f;
	probe[ 1 ] = size;
	return probe;
}

/*
================
HordeDropToFloor

point moved down onto the floor under it (within 512 units), for a monster of
bounds; false when there is none.
================
*/
static bool HordeDropToFloor( const idBounds &bounds, idVec3 &point, int mask ) {
	trace_t tr;
	const idVec3 top = point + idVec3( 0.0f, 0.0f, 16.0f );
	gameLocal.TraceBounds( NULL, tr, top, top - idVec3( 0.0f, 0.0f, 528.0f ), bounds, mask, NULL );
	if ( tr.fraction <= 0.0f || tr.fraction >= 1.0f ) {
		return false;
	}
	point = tr.endpos + idVec3( 0.0f, 0.0f, 1.0f );
	return true;
}

static bool HordePointInHazard( const idVec3 &point ) {
	return gameLocal.Contents( NULL, point + idVec3( 0.0f, 0.0f, 16.0f ), NULL, mat3_identity,
		CONTENTS_LAVA | CONTENTS_SLIME, NULL ) != 0;
}

/*
================
HordeSimulatePadFlight

Simulates a monster hull riding a jump pad with the exact NavAirSteer + Quake
horizontal air-acceleration model used live by idAI::UpdateJumpPadFlight.
When steerTo is NULL, simulates the unsteered ballistic arc.
================
*/
static bool HordeSimulatePadFlight( const idBounds &hull, const idBounds &padBounds, const idVec3 &launchPos,
	const idVec3 &launchVelocity, const idVec3 &gravity, const idVec3 *steerTo, idVec3 &landingOut, float &flightSecondsOut ) {
	const float g = gravity.Length();
	if ( g <= 1.0f ) {
		return false;
	}
	const idVec3 down = gravity / g;
	const float dt = 0.016f;		// 60 Hz MP physics frame (matches NAV_PAD_STEP_SECONDS)
	idVec3 position = launchPos + idVec3( 0.0f, 0.0f, 2.0f );
	idVec3 velocity = launchVelocity;
	int stuckSteps = 0;

	for ( int step = 0; step < 375; step++ ) {
		// Force_Field re-applies launch velocity while the hull still overlaps the pad trigger.
		if ( step > 0 && step < 12 && padBounds.IntersectsBounds( hull.Translate( position ) ) ) {
			velocity = launchVelocity;
		}
		if ( steerTo != NULL ) {
			idVec3 wish;
			if ( NavAirSteer( position, velocity, *steerTo, g, wish ) ) {
				const float add = HORDE_PAD_AIR_WISH_SPEED - ( velocity.x * wish.x + velocity.y * wish.y );
				if ( add > 0.0f ) {
					const float accel = Min( add, HORDE_PAD_AIR_ACCEL * dt * HORDE_PAD_AIR_WISH_SPEED );
					velocity.x += wish.x * accel;
					velocity.y += wish.y * accel;
				}
			}
		}
		const idVec3 next = position + velocity * dt + gravity * ( 0.5f * dt * dt );
		trace_t tr;
		gameLocal.TraceBounds( NULL, tr, position, next, hull, HORDE_STATIC_MASK, NULL );
		if ( tr.fraction >= 1.0f ) {
			position = next;
			velocity += gravity * dt;
			stuckSteps = 0;
			continue;
		}
		if ( tr.c.normal.z >= 0.7f && velocity * down > 0.0f ) {
			if ( HordePointInHazard( tr.endpos ) ) {
				return false;
			}
			landingOut = tr.endpos;
			flightSecondsOut = float( step + 1 ) * dt;
			return true;
		}
		if ( tr.fraction <= 0.0f ) {
			if ( ( velocity * tr.c.normal ) >= 0.0f || ++stuckSteps >= 4 ) {
				return false;
			}
		} else {
			stuckSteps = 0;
		}
		position = tr.endpos;
		const float into = velocity * tr.c.normal;
		if ( into < 0.0f ) {
			velocity -= tr.c.normal * into;
		}
		velocity += gravity * dt;
	}
	return false;
}

/*
================
HordePadLandingSupported

Checks that a candidate landing point sits solidly on walkable floor (center
plus four offset foot probes) rather than perched half-off a shaft lip, mirroring
rvNavMesh::NavLandingSupported.
================
*/
static bool HordePadLandingSupported( const idVec3 &pt, const idBounds &hull, const idBounds &padBounds ) {
	if ( HordePointInHazard( pt ) ) {
		return false;
	}
	if ( padBounds.IntersectsBounds( hull.Translate( pt ) ) ) {
		return false;
	}
	static const float probeOff = 14.0f;
	static const float ox[ 5 ] = { 0.0f,  probeOff, -probeOff, 0.0f,      0.0f };
	static const float oy[ 5 ] = { 0.0f,  0.0f,      0.0f,     probeOff, -probeOff };
	for ( int p = 0; p < 5; p++ ) {
		trace_t tr;
		const idVec3 start( pt.x + ox[ p ], pt.y + oy[ p ], pt.z + 18.0f );
		const idVec3 end( pt.x + ox[ p ], pt.y + oy[ p ], pt.z - 22.0f );
		gameLocal.TracePoint( NULL, tr, start, end, HORDE_STATIC_MASK, NULL );
		if ( tr.fraction >= 1.0f || tr.c.normal.z < 0.7f ) {
			return false;
		}
	}
	return true;
}

/*
================
rvHordeGameState::BuildLinks

The jump pads and teleporters of the map, as one-way links monster navigation
cannot see. Quake 4's AAS knows nothing of them, so on an arena whose floors
they join most of the map was out of a monster's reach. A teleporter is a
trigger that targets an info_player_teleport: walk into the trigger, come out
at the destination.

A jump pad (rvJumpPad) throws whoever touches it toward its target apex. Just
like Bot AI's rvNavMesh::PadLandings, we discover both:
  1. The natural ballistic landing (if it clears the pad's own volume), and
  2. Steered upper-platform landings around the apex across (elevation band,
     octant) buckets, verified with the exact NavAirSteer + air-acceleration
     simulation that idAI::UpdateJumpPadFlight executes live.
This lets monsters ride vertical and shaft jump pads onto higher platforms
instead of bouncing back onto the pad.
================
*/
void rvHordeGameState::BuildLinks( void ) {
	linksBuilt = true;
	links.Clear();
	idAAS *aas48 = gameLocal.GetAAS( "aas48" );
	idAAS *aas32 = gameLocal.GetAAS( "aas32" );
	idAAS *primaryAas = aas48 != NULL ? aas48 : aas32;
	const idBounds primaryHull = ( primaryAas != NULL && primaryAas->GetSettings() != NULL ) ?
		primaryAas->GetSettings()->boundingBoxes[ 0 ] : idBounds( idVec3( -24, -24, 0 ), idVec3( 24, 24, 88 ) );
	int pads = 0;
	int padLinks = 0;
	int steeredLinks = 0;
	int teleporters = 0;
	for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
		if ( ent->IsType( rvJumpPad::GetClassType() ) ) {
			if ( ent->spawnArgs.GetBool( "playerOnly" ) || ent->spawnArgs.GetBool( "onlyVehicle" ) ) {
				continue;
			}
			idEntity *target = ent->targets.Num() ? ent->targets[ 0 ].GetEntity() : NULL;
			if ( target == NULL || target->GetPhysics() == NULL ) {
				continue;
			}
			rvJumpPad *pad = static_cast< rvJumpPad * >( ent );
			idBounds padBounds;
			if ( !pad->GetForceFieldBounds( padBounds ) ) {
				padBounds = ent->GetPhysics()->GetAbsBounds();
			}
			idVec3 entry( padBounds.GetCenter().x, padBounds.GetCenter().y, padBounds[ 1 ].z );
			if ( !HordeDropToFloor( primaryHull, entry, HORDE_STATIC_MASK ) ) {
				if ( aas32 == NULL || aas32->GetSettings() == NULL ||
					!HordeDropToFloor( aas32->GetSettings()->boundingBoxes[ 0 ], entry, HORDE_STATIC_MASK ) ) {
					continue;
				}
			}
			// the pad's launch velocity (rvJumpPad::Event_FindTargets)
			const idVec3 gravity = gameLocal.GetCurrentGravity( ent );
			const float g = gravity.Length();
			if ( g <= 1.0f ) {
				continue;
			}
			const idVec3 down = gravity / g;
			const idVec3 apex = target->GetPhysics()->GetOrigin();
			const idVec3 diff = apex - ent->GetPhysics()->GetOrigin();
			const idVec3 vert = ( diff * down ) * down;
			const float apexTime = idMath::Sqrt( vert.Length() / ( 0.5f * g ) );
			if ( apexTime <= 0.0f ) {
				continue;
			}
			idVec3 horizontal = diff - vert;
			const float span = horizontal.Normalize();
			const idVec3 launchVelocity = horizontal * ( span / apexTime ) - gravity * apexTime;

			// Up to 4 landings per pad (natural + steered upper platforms), matching Bot AI.
			static const int MAX_PAD_LANDINGS = 4;
			idList<idVec3> acceptedExits;

			auto addPadLink = [&]( const idVec3 &exitPt, float flightSec, bool isSteered ) {
				hordeLink_t link;
				link.kind = HORDE_LINK_JUMPPAD;
				link.entityNum = ent->entityNumber;
				link.entry = entry;
				link.exit = exitPt;
				link.apex = apex;
				link.padBounds = padBounds;
				link.steered = isSteered;
				link.cost = HORDE_LINK_COST + flightSec * 100.0f;
				link.numAas = 0;
				links.Append( link );
				acceptedExits.Append( exitPt );
				padLinks++;
				if ( isSteered ) {
					steeredLinks++;
				}
			};

			// 1) Natural unsteered landing (rejected if it falls back onto the pad itself).
			idVec3 natLanding;
			float natFlight = 0.0f;
			if ( HordeSimulatePadFlight( primaryHull, padBounds, entry, launchVelocity, gravity, NULL, natLanding, natFlight ) ) {
				idVec3 exitPt = natLanding + idVec3( 0.0f, 0.0f, 1.0f );
				if ( !padBounds.IntersectsBounds( primaryHull.Translate( exitPt ) ) &&
					( ( exitPt - entry ).ToVec2().LengthSqr() > Square( 48.0f ) || exitPt.z > entry.z + 32.0f ) ) {
					if ( primaryAas != NULL ) {
						const int exitArea = primaryAas->PointReachableAreaNum( exitPt, HordeProbeBounds( primaryAas ), AREA_REACHABLE_WALK );
						if ( exitArea != 0 ) {
							idVec3 pushed = exitPt;
							primaryAas->PushPointIntoAreaNum( exitArea, pushed );
							if ( HordeDropToFloor( primaryHull, pushed, HORDE_STATIC_MASK ) &&
								!padBounds.IntersectsBounds( primaryHull.Translate( pushed ) ) ) {
								exitPt = pushed + idVec3( 0.0f, 0.0f, 1.0f );
							}
						}
					}
					addPadLink( exitPt, natFlight, false );
				}
			}

			// 2) Steered upper-platform landings around the apex across (elevation band, octant)
			//    buckets, scanning aas48 first and falling back to aas32 for narrow ledges.
			idAAS *scanAasList[ 2 ] = { aas48, aas32 };
			for ( int pass = 0; pass < 2 && acceptedExits.Num() < MAX_PAD_LANDINGS; pass++ ) {
				idAAS *scanAas = scanAasList[ pass ];
				idAASFile *file = ( scanAas != NULL && scanAas->GetSettings() != NULL ) ? scanAas->GetFile() : NULL;
				if ( file == NULL || file->GetNumAreas() <= 1 ) {
					continue;
				}
				// The aas32 pass fills the landing slots aas48 left, ledges too narrow for
				// the aas48 hull included; skipped only when both names give one AAS.
				if ( pass == 1 && scanAas == scanAasList[ 0 ] ) {
					continue;
				}
				const idBounds &scanHull = scanAas->GetSettings()->boundingBoxes[ 0 ];

				// Sample launch positions: pad center + walkable floor edges where a hull first enters padBounds.
				idVec3 launches[ 5 ];
				int numLaunches = 0;
				launches[ numLaunches++ ] = entry;
				const idVec3 padCenter = padBounds.GetCenter();
				for ( int side = 0; side < 4; side++ ) {
					idVec3 edge( padCenter.x, padCenter.y, entry.z + 18.0f );
					const int axis = side >> 1;
					edge[ axis ] = ( side & 1 ) ? ( padBounds[ 1 ][ axis ] + scanHull[ 1 ][ axis ] ) :
												  ( padBounds[ 0 ][ axis ] + scanHull[ 0 ][ axis ] );
					if ( HordeDropToFloor( scanHull, edge, HORDE_STATIC_MASK ) && idMath::Fabs( edge.z - entry.z ) <= 24.0f ) {
						launches[ numLaunches++ ] = edge;
					}
				}

				static const float STEER_REACH = 300.0f;
				static const float LEVEL_BAND = 48.0f;
				static const int MAX_BUCKETS = 16;
				struct steerBucket_t {
					idVec3	point;
					float	z;
					int		octant;
					float	distSqr;
				};
				steerBucket_t buckets[ MAX_BUCKETS ];
				int numBuckets = 0;

				const int numAreas = file->GetNumAreas();
				for ( int a = 1; a < numAreas; a++ ) {
					const aasArea_t &area = file->GetArea( a );
					if ( !( area.flags & AREA_REACHABLE_WALK ) ) {
						continue;
					}
					idVec3 cand = area.center;
					if ( cand.z > apex.z + 16.0f ) {
						continue;
					}
					idVec3 aside = cand - apex;
					aside.z = 0.0f;
					const float distSqr = aside.LengthSqr();
					if ( distSqr > Square( STEER_REACH ) ) {
						continue;
					}
					// Push slightly inland away from the shaft apex so monsters aim well onto
					// the platform rather than clipping the underside of the lip.
					idVec3 awayDir = aside;
					if ( awayDir.Normalize() > 0.01f ) {
						idVec3 inland = cand + awayDir * 20.0f;
						scanAas->PushPointIntoAreaNum( a, inland );
						cand = inland;
					}
					if ( !HordeDropToFloor( scanHull, cand, HORDE_STATIC_MASK ) ) {
						continue;
					}
					if ( cand.z > apex.z + 16.0f ) {
						continue;
					}
					// Must move meaningfully away from the pad (especially upward on vertical pads).
					if ( ( cand - entry ).ToVec2().LengthSqr() <= Square( 48.0f ) && cand.z <= entry.z + 32.0f ) {
						continue;
					}
					if ( !HordePadLandingSupported( cand, scanHull, padBounds ) ) {
						continue;
					}
					if ( !SpotFitsStaticGeometry( cand, scanHull ) ) {
						continue;
					}

					const idVec3 finalAside( cand.x - apex.x, cand.y - apex.y, 0.0f );
					const float finalDistSqr = finalAside.LengthSqr();
					if ( finalDistSqr > Square( STEER_REACH ) ) {
						continue;
					}
					const int octant = ( ( finalAside.x >= 0.0f ) ? 0 : 1 ) |
						( ( finalAside.y >= 0.0f ) ? 0 : 2 ) |
						( ( idMath::Fabs( finalAside.x ) >= idMath::Fabs( finalAside.y ) ) ? 0 : 4 );

					int bIdx = 0;
					while ( bIdx < numBuckets &&
						( buckets[ bIdx ].octant != octant || idMath::Fabs( buckets[ bIdx ].z - cand.z ) > LEVEL_BAND ) ) {
						bIdx++;
					}
					if ( bIdx < numBuckets ) {
						if ( finalDistSqr < buckets[ bIdx ].distSqr ) {
							buckets[ bIdx ].point = cand;
							buckets[ bIdx ].z = cand.z;
							buckets[ bIdx ].distSqr = finalDistSqr;
						}
					} else if ( numBuckets < MAX_BUCKETS ) {
						buckets[ numBuckets ].point = cand;
						buckets[ numBuckets ].z = cand.z;
						buckets[ numBuckets ].octant = octant;
						buckets[ numBuckets ].distSqr = finalDistSqr;
						numBuckets++;
					}
				}

				// Try buckets nearest the apex first (least air control needed, highest platform first on tie).
				while ( numBuckets > 0 && acceptedExits.Num() < MAX_PAD_LANDINGS ) {
					int best = 0;
					for ( int k = 1; k < numBuckets; k++ ) {
						// Prefer higher platforms above pad floor when both are well within reach, else nearest to apex.
						const bool kHigh = buckets[ k ].z > entry.z + 40.0f;
						const bool bHigh = buckets[ best ].z > entry.z + 40.0f;
						if ( ( kHigh && !bHigh ) || ( kHigh == bHigh && buckets[ k ].distSqr < buckets[ best ].distSqr ) ) {
							best = k;
						}
					}
					const idVec3 cand = buckets[ best ].point;
					buckets[ best ] = buckets[ --numBuckets ];

					bool duplicate = false;
					for ( int ex = 0; ex < acceptedExits.Num(); ex++ ) {
						if ( ( acceptedExits[ ex ] - cand ).ToVec2().LengthSqr() < Square( 72.0f ) &&
							idMath::Fabs( acceptedExits[ ex ].z - cand.z ) < 48.0f ) {
							duplicate = true;
							break;
						}
					}
					if ( duplicate ) {
						continue;
					}

					// Verify that steered flight from pad center reaches cand cleanly (and,
					// when the pad has walkable entry edges, that at least one reaches it).
					idVec3 landedPt;
					float centreFlight = 0.0f;
					if ( !HordeSimulatePadFlight( scanHull, padBounds, launches[ 0 ], launchVelocity, gravity, &cand, landedPt, centreFlight ) ) {
						continue;
					}
					if ( padBounds.IntersectsBounds( scanHull.Translate( landedPt ) ) ||
						( landedPt - cand ).ToVec2().LengthSqr() > Square( 72.0f ) ||
						idMath::Fabs( landedPt.z - cand.z ) > 36.0f ) {
						continue;
					}
					int edgePasses = 0;
					int edgeTests = 0;
					for ( int l = 1; l < numLaunches; l++ ) {
						edgeTests++;
						idVec3 edgeLand;
						float edgeFlight = 0.0f;
						if ( HordeSimulatePadFlight( scanHull, padBounds, launches[ l ], launchVelocity, gravity, &cand, edgeLand, edgeFlight ) &&
							!padBounds.IntersectsBounds( scanHull.Translate( edgeLand ) ) &&
							( edgeLand - cand ).ToVec2().LengthSqr() <= Square( 96.0f ) &&
							idMath::Fabs( edgeLand.z - cand.z ) <= 40.0f ) {
							edgePasses++;
						}
					}
					if ( edgeTests > 0 && edgePasses == 0 ) {
						continue;
					}
					addPadLink( cand + idVec3( 0.0f, 0.0f, 1.0f ), centreFlight, true );
				}
			}
			if ( acceptedExits.Num() > 0 ) {
				pads++;
			}
		} else if ( ent->IsType( idTrigger_Multi::GetClassType() ) ) {
			// the touch keys as idTrigger_Multi::Spawn reads them: anyTouch overrides
			// noTouch, and noClient leaves the trigger to monsters. Event_Touch lets
			// Horde monsters use a players-only teleporter too.
			const bool noTouch = ent->spawnArgs.GetBool( "noTouch" ) && !ent->spawnArgs.GetBool( "anyTouch" );
			if ( ent->spawnArgs.GetBool( "onlyVehicle" ) || noTouch || ent->spawnArgs.GetBool( "triggerFirst" ) ) {
				continue;
			}
			for ( int t = 0; t < ent->targets.Num(); t++ ) {
				idEntity *dest = ent->targets[ t ].GetEntity();
				if ( dest == NULL || !dest->IsType( idPlayerStart::GetClassType() ) ||
					idStr::Icmp( dest->spawnArgs.GetString( "classname" ), "info_player_teleport" ) != 0 ) {
					continue;
				}
				const idBounds &triggerBounds = ent->GetPhysics()->GetAbsBounds();
				idVec3 entry = triggerBounds.GetCenter();
				idVec3 exit = dest->GetPhysics()->GetOrigin();
				if ( !HordeDropToFloor( primaryHull, entry, HORDE_STATIC_MASK ) || !HordeDropToFloor( primaryHull, exit, HORDE_STATIC_MASK ) ||
					HordePointInHazard( exit ) ) {
					continue;
				}
				hordeLink_t link;
				link.kind = HORDE_LINK_TELEPORTER;
				link.entityNum = ent->entityNumber;
				link.entry = entry;
				link.exit = exit;
				link.apex = exit;
				link.padBounds = triggerBounds;
				link.steered = false;
				link.cost = HORDE_LINK_COST;
				link.numAas = 0;
				links.Append( link );
				teleporters++;
			}
		}
	}
	gameLocal.Printf( "HORDE_LINKS pads=%d padLinks=%d (steered=%d) teleporters=%d\n", pads, padLinks, steeredLinks, teleporters );
}

/*
================
rvHordeGameState::LinkAreas

A link's entry and exit areas in one AAS (cached); false when either end
stands in no area of it.
================
*/
bool rvHordeGameState::LinkAreas( hordeLink_t &link, idAAS *aas, bool flying, int &entryArea, int &exitArea ) {
	for ( int i = 0; i < link.numAas; i++ ) {
		if ( link.aas[ i ] == aas && link.flying[ i ] == flying ) {
			entryArea = link.entryArea[ i ];
			exitArea = link.exitArea[ i ];
			return entryArea != 0 && exitArea != 0;
		}
	}
	const idBounds probe = HordeProbeBounds( aas );
	const int areaFlags = flying ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;
	entryArea = aas->PointReachableAreaNum( link.entry, probe, areaFlags );
	exitArea = aas->PointReachableAreaNum( link.exit, probe, areaFlags );
	if ( link.numAas < HORDE_LINK_MAX_AAS ) {
		link.aas[ link.numAas ] = aas;
		link.flying[ link.numAas ] = flying;
		link.entryArea[ link.numAas ] = entryArea;
		link.exitArea[ link.numAas ] = exitArea;
		link.numAas++;
	}
	return entryArea != 0 && exitArea != 0;
}

/*
================
rvHordeGameState::LinkedTravelTime

The travel time from (fromArea, from) to (toArea, to) for a monster of aas's
hull: walking when it can, else through the one jump pad or teleporter that
makes the trip shortest (walk to its entry, the link's own cost, walk on from
its exit). 0 when neither reaches; link is the link used, -1 for a walk.
================
*/
int rvHordeGameState::LinkedTravelTime( idAAS *aas, int travelFlags, bool flying, int fromArea, const idVec3 &from,
	int toArea, const idVec3 &to, int &link, bool skipDirect, int *queriesOut,
	int *cachedToEntry, int cachedToEntryCount ) {
	link = -1;
	if ( aas == NULL || !fromArea || !toArea ) {
		return 0;
	}
	if ( fromArea == toArea ) {
		return 1;
	}
	if ( !skipDirect ) {
		if ( queriesOut != NULL ) {
			( *queriesOut )++;
		}
		const int direct = aas->TravelTimeToGoalArea( fromArea, from, toArea, travelFlags );
		if ( direct > 0 ) {
			return direct;
		}
	}
	if ( !linksBuilt ) {
		BuildLinks();
	}
	int best = 0;
	// a pad's landings, like a teleporter's destinations, are consecutive links
	// sharing one entry: the walk to it is asked once
	int prevEntryArea = 0;
	int prevToEntry = 0;
	for ( int i = 0; i < links.Num(); i++ ) {
		int entryArea, exitArea;
		if ( !LinkAreas( links[ i ], aas, flying, entryArea, exitArea ) ) {
			continue;
		}
		const bool cacheSlot = cachedToEntry != NULL && i < cachedToEntryCount;
		int toEntry = 0;
		if ( entryArea == fromArea ) {
			toEntry = 1;
		} else if ( cacheSlot && cachedToEntry[ i ] >= 0 ) {
			toEntry = cachedToEntry[ i ];
		} else if ( entryArea == prevEntryArea ) {
			toEntry = prevToEntry;
			if ( cacheSlot ) {
				cachedToEntry[ i ] = toEntry;
			}
		} else {
			if ( queriesOut != NULL ) {
				( *queriesOut )++;
			}
			toEntry = Max( 0, aas->TravelTimeToGoalArea( fromArea, from, entryArea, travelFlags ) );
			if ( cacheSlot ) {
				cachedToEntry[ i ] = toEntry;
			}
		}
		prevEntryArea = entryArea;
		prevToEntry = toEntry;
		if ( toEntry <= 0 ) {
			continue;
		}
		int fromExit = 1;
		if ( exitArea != toArea ) {
			if ( queriesOut != NULL ) {
				( *queriesOut )++;
			}
			fromExit = aas->TravelTimeToGoalArea( exitArea, links[ i ].exit, toArea, travelFlags );
		}
		if ( fromExit <= 0 ) {
			continue;
		}
		const int total = toEntry + (int)links[ i ].cost + fromExit;
		if ( best == 0 || total < best ) {
			best = total;
			link = i;
		}
	}
	return best;
}

/*
================
rvHordeGameState::RouteTime

How long a monster takes to get to goal, walking or through a jump pad or
teleporter; 0 when it cannot.
================
*/
int rvHordeGameState::RouteTime( idAI *monster, const idVec3 &goal, int cachedGoalArea,
	int precomputedFromArea, int *queriesOut, int *cachedToEntry, int cachedToEntryCount ) {
	if ( monster == NULL || monster->aas == NULL ) {
		return 0;
	}
	const idVec3 &org = monster->GetPhysics()->GetOrigin();
	const int fromArea = precomputedFromArea > 0 ? precomputedFromArea : monster->PointReachableAreaNum( org );
	if ( !fromArea ) {
		return 0;
	}
	const int toArea = cachedGoalArea > 0 ? cachedGoalArea : monster->PointReachableAreaNum( goal );
	if ( !toArea ) {
		return 0;
	}
	if ( fromArea == toArea ) {
		return 1;
	}
	if ( queriesOut != NULL ) {
		( *queriesOut )++;
	}
	const int walk = monster->aas->TravelTimeToGoalArea( fromArea, org, toArea, monster->move.travelFlags );
	if ( walk > 0 ) {
		return walk;
	}
	int link;
	return LinkedTravelTime( monster->aas, monster->move.travelFlags, monster->move.moveType == MOVETYPE_FLY,
		fromArea, org, toArea, goal, link, true, queriesOut, cachedToEntry, cachedToEntryCount );
}

/*
================
rvHordeGameState::RouteVia

The entry of the jump pad or teleporter a monster should walk into for a goal
it cannot walk to (idAI::MoveToEnemy asks).
================
*/
bool rvHordeGameState::RouteVia( idAI *monster, const idVec3 &goal, idVec3 &via, int &viaArea ) {
	if ( monster == NULL || monster->aas == NULL ) {
		return false;
	}
	const bool flying = monster->move.moveType == MOVETYPE_FLY;
	const int fromArea = monster->PointReachableAreaNum( monster->GetPhysics()->GetOrigin() );
	const int toArea = monster->PointReachableAreaNum( goal );
	int link;
	if ( LinkedTravelTime( monster->aas, monster->move.travelFlags, flying, fromArea, monster->GetPhysics()->GetOrigin(),
		toArea, goal, link ) <= 0 || link < 0 ) {
		return false;
	}
	int entryArea, exitArea;
	if ( !LinkAreas( links[ link ], monster->aas, flying, entryArea, exitArea ) ) {
		return false;
	}
	via = links[ link ].entry;
	viaArea = entryArea;
	hordeMonster_t *record = FindRecord( monster );
	if ( record != NULL ) {
		record->linkIndex = link;
		record->linkSetTime = gameLocal.time;
		if ( record->linkEntrySet && record->linkEntry.Compare( via, 1.0f ) ) {
			return true;	// already on its way there
		}
	}
	linkRoutes++;
	gameLocal.DPrintf( "Horde: %s heads for %s %d from %s to %s\n", monster->GetName(),
		links[ link ].kind == HORDE_LINK_JUMPPAD ? "jump pad" : "teleporter", links[ link ].entityNum,
		monster->GetPhysics()->GetOrigin().ToString( 0 ), via.ToString( 0 ) );
	if ( record != NULL ) {
		record->linkEntry = via;
		record->linkEntrySet = true;
	}
	return true;
}

/*
================
rvHordeGameState::ChooseJumpPadLanding

Selects the best landing platform for a monster just launched by `pad`:
  1. Uses the exact planned link if the monster was routing to `pad` via RouteVia.
  2. Otherwise chooses the link on `pad` whose exit reaches the monster's enemy
     fastest (or closest), preferring links valid for this monster's AAS hull.
  3. Falls back to the highest valid platform exit on `pad`.
================
*/
bool rvHordeGameState::ChooseJumpPadLanding( idAI *monster, const rvJumpPad *pad, idVec3 &landingOut, bool &steeredOut ) {
	if ( monster == NULL || pad == NULL ) {
		return false;
	}
	if ( !linksBuilt ) {
		BuildLinks();
	}
	const int padEntNum = pad->entityNumber;
	hordeMonster_t *record = FindRecord( monster );
	if ( record != NULL && record->linkIndex >= 0 && record->linkIndex < links.Num() &&
		( gameLocal.time - record->linkSetTime ) < 8000 &&
		links[ record->linkIndex ].kind == HORDE_LINK_JUMPPAD &&
		links[ record->linkIndex ].entityNum == padEntNum ) {
		landingOut = links[ record->linkIndex ].exit;
		steeredOut = links[ record->linkIndex ].steered;
		return true;
	}

	const bool flying = monster->move.moveType == MOVETYPE_FLY;
	idEntity *enemyEnt = monster->GetEnemy();
	const idVec3 enemyPos = enemyEnt != NULL ? enemyEnt->GetPhysics()->GetOrigin() : vec3_zero;
	const int enemyArea = ( enemyEnt != NULL && monster->aas != NULL ) ? monster->PointReachableAreaNum( enemyPos ) : 0;

	int bestLink = -1;
	int bestTravel = 0;
	float bestDistSqr = idMath::INFINITY;
	float bestHeight = -idMath::INFINITY;
	bool bestHasHull = false;

	for ( int i = 0; i < links.Num(); i++ ) {
		hordeLink_t &lnk = links[ i ];
		if ( lnk.kind != HORDE_LINK_JUMPPAD || lnk.entityNum != padEntNum ) {
			continue;
		}
		int entryArea = 0, exitArea = 0;
		const bool hasHull = ( monster->aas != NULL ) && LinkAreas( lnk, monster->aas, flying, entryArea, exitArea );
		if ( bestHasHull && !hasHull ) {
			continue;
		}
		int travel = 0;
		if ( hasHull && enemyArea > 0 ) {
			travel = ( exitArea == enemyArea ) ? 1 :
				monster->aas->TravelTimeToGoalArea( exitArea, lnk.exit, enemyArea, monster->move.travelFlags );
		}
		const float distSqr = enemyEnt != NULL ? ( lnk.exit - enemyPos ).LengthSqr() : 0.0f;

		bool better = false;
		if ( bestLink < 0 || ( hasHull && !bestHasHull ) ) {
			better = true;
		} else if ( enemyEnt != NULL ) {
			if ( travel > 0 && ( bestTravel == 0 || travel < bestTravel ) ) {
				better = true;
			} else if ( travel == 0 && bestTravel == 0 && distSqr < bestDistSqr ) {
				better = true;
			}
		} else if ( lnk.exit.z > bestHeight ) {
			better = true;
		}
		if ( better ) {
			bestLink = i;
			bestTravel = travel;
			bestDistSqr = distSqr;
			bestHeight = lnk.exit.z;
			bestHasHull = hasHull;
		}
	}

	if ( bestLink < 0 ) {
		return false;
	}
	landingOut = links[ bestLink ].exit;
	steeredOut = links[ bestLink ].steered;
	return true;
}

/*
================
rvHordeGameState::SpotRouteToFighters

The travel time from origin to the nearest living fighter for a monster of
aas's hull, walking or through a jump pad or teleporter; 0 when it can reach
none, 1 when there is no fighter to reach. The probe matches
idAI::PointReachableAreaNum, the travel flags those a Horde monster moves with.
================
*/
int rvHordeGameState::SpotRouteToFighters( idAAS *aas, const idVec3 &origin, bool flying,
	int precomputedFromArea, idPlayer *const *precomputedFighters, const int *precomputedFighterAreas, int precomputedNumFighters ) {
	const idBounds probe = HordeProbeBounds( aas );
	const int areaFlags = flying ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;
	const int travelFlags = flying ? ( TFL_WALK | TFL_AIR | TFL_FLY ) : ( TFL_WALK | TFL_AIR | TFL_WALKOFFLEDGE );
	const int fromArea = precomputedFromArea > 0 ? precomputedFromArea : aas->PointReachableAreaNum( origin, probe, areaFlags );
	if ( !fromArea ) {
		return 0;
	}
	if ( precomputedFighters != NULL && precomputedFighterAreas != NULL && precomputedNumFighters >= 0 ) {
		if ( precomputedNumFighters == 0 ) {
			return 1;
		}
		int soonest = 0;
		for ( int f = 0; f < precomputedNumFighters; f++ ) {
			const idVec3 &goal = precomputedFighters[ f ]->GetPhysics()->GetOrigin();
			int link;
			const int time = LinkedTravelTime( aas, travelFlags, flying, fromArea, origin, precomputedFighterAreas[ f ], goal, link );
			if ( time > 0 && ( soonest == 0 || time < soonest ) ) {
				soonest = time;
			}
		}
		return soonest;
	}
	bool anyFighter = false;
	int soonest = 0;
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		anyFighter = true;
		const idVec3 &goal = p->GetPhysics()->GetOrigin();
		const int toArea = aas->PointReachableAreaNum( goal, probe, areaFlags );
		int link;
		const int time = LinkedTravelTime( aas, travelFlags, flying, fromArea, origin, toArea, goal, link );
		if ( time > 0 && ( soonest == 0 || time < soonest ) ) {
			soonest = time;
		}
	}
	return anyFighter ? soonest : 1;
}

/*
================
rvHordeGameState::SpotHeat

How hot a spawn spot is: a monster that dies within HORDE_HEAT_MSEC of
arriving there warms it (MMREX's spawn heat), and the heat cools over time.
================
*/
float rvHordeGameState::SpotHeat( int spot ) {
	if ( spot < 0 || spot >= HORDE_MAX_SPOTS ) {
		return 0.0f;
	}
	const float cooled = spotHeat[ spot ] - HORDE_HEAT_DECAY * MS2SEC( gameLocal.time - spotHeatTime[ spot ] );
	spotHeat[ spot ] = Max( 0.0f, cooled );
	spotHeatTime[ spot ] = gameLocal.time;
	return spotHeat[ spot ];
}

/*
================
rvHordeGameState::SpotTraffic

Short-lived spawn-traffic score that decays independently of death heat so a
burst of monsters spreads across multiple spawn points instead of forming a
single-file conga line from one spot.
================
*/
float rvHordeGameState::SpotTraffic( int spot ) {
	if ( spot < 0 || spot >= HORDE_MAX_SPOTS ) {
		return 0.0f;
	}
	const float elapsed = MS2SEC( gameLocal.time - spotTrafficTime[ spot ] );
	spotTraffic[ spot ] = horde::DecaySpawnTraffic( swarm, spotTraffic[ spot ], elapsed );
	spotTrafficTime[ spot ] = gameLocal.time;
	return spotTraffic[ spot ];
}

/*
================
rvHordeGameState::FindReachingSpawnPoint

Where a monster arrives, after MMREX's Horde (q2rex): the player spawns are
the candidates, each dropped to the floor and clear for the monster's hull
(a burst that finds a spot taken steps a little to the side). A candidate is
*far* when a fighter could hear it (in a fighter's PVS with every door open
and no more than a HORDE_SPAWN_HEAR_WALK walk from one, Quake 4's nearest
thing to Quake 2's PHS), no fighter within 1024 units is
looking at it, and every fighter is at least 512 units (or
g_hordeSpawnMinDist) away. Each scores

    clamp( ( nearest fighter + flyer height bonus ) / 2048, 0, 1 )
        - 1.25 if a fighter sees it - 0.35 x its heat

and one of the spots within 0.08 of the best score is taken at random. The
far candidates are used when there are any, then ones a fighter could hear,
then any. Every candidate must also have a route to a fighter, walking or
through a jump pad or teleporter, unless insist is false and none has. No
spot is closer than HORDE_SPAWN_HARD_MIN to a fighter.
================
*/
bool rvHordeGameState::FindReachingSpawnPoint( idAAS *aas, bool flying, idVec3 &origin, idAngles &angles, bool boss, bool insist,
	int *spotOut, const char *monsterClass, const char *bossId, float *anchorBossHealthMult, float *anchorBossDamageMult, bool relaxed ) {
	if ( anchorBossHealthMult != NULL ) {
		*anchorBossHealthMult = 1.0f;
	}
	if ( anchorBossDamageMult != NULL ) {
		*anchorBossDamageMult = 1.0f;
	}
	const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
	if ( ( spots.Num() == 0 && anchors.Num() == 0 ) || aas == NULL || aas->GetSettings() == NULL ) {
		return false;
	}
	const idBounds &hull = aas->GetSettings()->boundingBoxes[ 0 ];
	const idTraceModel hullTrm( hull );
	const idClipModel hullClip( hullTrm );
	const idBounds probe = HordeProbeBounds( aas );
	const int areaFlags = flying ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;

	// When deploying a boss, restrict spawn candidates to anchors and spots
	// verified during map-load arena analysis to belong to a spacious arena.
	const hordeBossArenaResult_t *bossArenaFilter = NULL;
	if ( boss && bossId != NULL && bossId[ 0 ] ) {
		for ( int bi = 0; bi < horde::NUM_BOSS_PROFILES; bi++ ) {
			if ( !idStr::Icmp( horde::bossProfiles[ bi ].id, bossId ) ) {
				if ( bossCatalog[ bi ].evaluated ) {
					bossArenaFilter = &bossCatalog[ bi ];
				}
				break;
			}
		}
	}

	// the fighters, what they hear and where they look
	idPlayer *fighters[ MAX_CLIENTS ];
	pvsHandle_t hearing[ MAX_CLIENTS ];
	int numFighters = 0;
	idVec3 clusterCenter( 0.0f, 0.0f, 0.0f );
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		fighters[ numFighters ] = p;
		hearing[ numFighters ] = gameLocal.pvs.SetupCurrentPVS( p->GetPVSAreas(), p->GetNumPVSAreas(), PVS_ALL_PORTALS_OPEN );
		clusterCenter += p->GetPhysics()->GetOrigin();
		numFighters++;
	}
	if ( numFighters > 0 ) {
		clusterCenter /= float( numFighters );
	}
	const float clusterZ = clusterCenter.z;
	const float hardMin = relaxed ? ( HORDE_SPAWN_HARD_MIN * 0.5f ) : HORDE_SPAWN_HARD_MIN;
	const float farDist = Max( HORDE_SPAWN_FAR_DIST, g_hordeSpawnMinDist.GetFloat() );

	// bearing distribution of active monsters around the fighter cluster so new
	// spawns prefer under-represented pincer approaches
	const bool swarmCoord = SwarmCoordActive();
	int spawnSectorCounts[ horde::SPAWN_SECTORS ];
	int totalActiveMonsters = 0;
	memset( spawnSectorCounts, 0, sizeof( spawnSectorCounts ) );
	if ( swarmCoord && numFighters > 0 ) {
		for ( int i = 0; i < monsters.Num(); i++ ) {
			const idAI *m = monsters[ i ].Monster();
			if ( m == NULL || m->health <= 0 || m->aifl.dead ) {
				continue;
			}
			const idVec3 delta = m->GetPhysics()->GetOrigin() - clusterCenter;
			spawnSectorCounts[ horde::AngleToSector( delta.x, delta.y, horde::SPAWN_SECTORS ) ]++;
			totalActiveMonsters++;
		}
	}

	// Optional map-authored spawn anchors (info_horde_spawn / flying / boss)
	int fallbackAnchor = -1;
	idVec3 fallbackAnchorOrigin( 0.0f, 0.0f, 0.0f );
	const bool tryAnchors = anchors.Num() > 0 && ( boss || rng.Float() < g_hordeMapSpawnChance.GetFloat() );
	int fighterAreas[ MAX_CLIENTS ];
	for ( int f = 0; f < numFighters; f++ ) {
		fighterAreas[ f ] = aas->PointReachableAreaNum( fighters[ f ]->GetPhysics()->GetOrigin(), probe, areaFlags );
	}

	if ( tryAnchors ) {
		const hordeAnchorKind_t wantKind = boss ? ANCHOR_BOSS : ( flying ? ANCHOR_FLYING : ANCHOR_GROUND );
		int bestAnchor = -1;
		int bestTier = 4;
		float bestScore = -idMath::INFINITY;
		idVec3 bestOrigin( 0.0f, 0.0f, 0.0f );
		const int waveNum = Max( 1, roundNumber );

		for ( int a = 0; a < anchors.Num(); a++ ) {
			const hordeSpawnAnchor_t &anc = anchors[ a ];
			if ( anc.kind != wantKind ) {
				continue;
			}
			if ( anc.minWave > 0 && waveNum < anc.minWave ) {
				continue;
			}
			if ( anc.maxWave > 0 && waveNum > anc.maxWave ) {
				continue;
			}
			if ( !relaxed && anc.cooldownSec > 0.0f && ( gameLocal.time - anc.lastUsedTime ) < SEC2MS( anc.cooldownSec ) ) {
				continue;
			}
			if ( boss ) {
				if ( !HordeFilterMatches( anc.bossFilter, bossId ) && !HordeFilterMatches( anc.bossFilter, monsterClass ) ) {
					continue;
				}
				if ( bossArenaFilter != NULL && bossArenaFilter->eligibleAnchors.FindIndex( a ) < 0 ) {
					continue;
				}
			} else if ( !HordeFilterMatches( anc.monsterFilter, monsterClass ) ) {
				continue;
			}
			idVec3 pt = anc.origin;
			if ( !flying && !HordeDropToFloor( hull, pt ) ) {
				continue;
			}
			if ( HordePointInHazard( pt ) ) {
				continue;
			}
			const int ptArea = SpotIsClear( pt, hull, &hullClip ) ? aas->PointReachableAreaNum( pt, probe, areaFlags ) : 0;
			if ( ptArea == 0 ) {
				continue;
			}
			float nearest = idMath::INFINITY;
			bool heard = numFighters == 0;
			bool seen = false;
			bool watched = false;
			for ( int f = 0; f < numFighters; f++ ) {
				const idPlayer *p = fighters[ f ];
				const float dist = ( p->GetPhysics()->GetOrigin() - pt ).Length();
				nearest = Min( nearest, dist );
				if ( !gameLocal.pvs.InCurrentPVS( hearing[ f ], pt ) ) {
					continue;
				}
				heard = true;
				const idVec3 eye = p->GetEyePosition();
				idVec3 toSpot = pt + idVec3( 0.0f, 0.0f, 40.0f ) - eye;
				const float length = toSpot.Normalize();
				if ( length < 1.0f || toSpot * p->viewAxis[ 0 ] < HORDE_SPAWN_VIEW_DOT ) {
					continue;
				}
				trace_t tr;
				gameLocal.TracePoint( NULL, tr, eye, pt + idVec3( 0.0f, 0.0f, 40.0f ), MASK_OPAQUE, NULL );
				if ( tr.fraction >= 1.0f ) {
					seen = true;
					watched = watched || dist <= HORDE_SPAWN_WATCH_DIST;
				}
			}
			if ( numFighters > 0 && nearest < hardMin ) {
				continue;
			}
			const int route = SpotRouteToFighters( aas, pt, flying, ptArea, fighters, fighterAreas, numFighters );
			const bool reachable = route > 0;
			if ( !reachable && insist ) {
				continue;
			}
			heard = heard && reachable && route * 3.0f <= HORDE_SPAWN_HEAR_WALK;
			const int tier = !reachable ? 3 : ( heard && !watched && nearest >= farDist ) ? 0 : heard ? 1 : 2;
			const float lift = flying ? ( pt.z - clusterZ ) * 0.25f : 0.0f;
			const float reach = numFighters > 0 ? nearest : HORDE_SPAWN_SCORE_DIST;
			float score = idMath::ClampFloat( 0.0f, 1.0f, ( reach + lift ) / HORDE_SPAWN_SCORE_DIST )
				- ( seen ? 1.25f : 0.0f )
				+ 0.15f * idMath::Log( Max( 0.1f, anc.weight ) )
				+ rng.Float() * 0.08f;
			if ( swarmCoord && numFighters > 0 ) {
				const int sec = horde::AngleToSector( pt.x - clusterCenter.x, pt.y - clusterCenter.y, horde::SPAWN_SECTORS );
				score += horde::SpawnSwarmAdjustment( swarm, 0.0f, spawnSectorCounts[ sec ], totalActiveMonsters );
			}
			if ( tier < bestTier || ( tier == bestTier && score > bestScore ) ) {
				bestTier = tier;
				bestScore = score;
				bestAnchor = a;
				bestOrigin = pt;
			}
		}

		// Return immediately only when an anchor has a reachable route; if only
		// unreachable (tier 3) anchors exist, try player spawns first so we never
		// pick an isolated anchor over a reachable map spawn.
		if ( bestAnchor >= 0 && bestTier < 3 ) {
			for ( int f = 0; f < numFighters; f++ ) {
				gameLocal.pvs.FreeCurrentPVS( hearing[ f ] );
			}
			anchors[ bestAnchor ].lastUsedTime = gameLocal.time;
			origin = bestOrigin;
			angles = anchors[ bestAnchor ].angles;
			if ( spotOut != NULL ) {
				*spotOut = -1;
			}
			if ( anchorBossHealthMult != NULL ) {
				*anchorBossHealthMult = anchors[ bestAnchor ].bossHealthMult;
			}
			if ( anchorBossDamageMult != NULL ) {
				*anchorBossDamageMult = anchors[ bestAnchor ].bossDamageMult;
			}
			return true;
		}
		if ( bestAnchor >= 0 && !insist ) {
			fallbackAnchor = bestAnchor;
			fallbackAnchorOrigin = bestOrigin;
		}
	}

	struct candidate_t {
		idVec3	origin;
		int		spot;
		int		tier;		// 0 far, 1 a fighter could hear it, 2 anywhere, 3 no route, 4 relaxed-close
		float	score;
	};
	candidate_t candidates[ HORDE_MAX_SPOTS ];
	int numCandidates = 0;
	// a map with more spots than candidates starts the scan at a random spot, so
	// every spot can take a turn
	const int numSpots = spots.Num();
	const int firstSpot = numSpots > HORDE_MAX_SPOTS ? rng.Int( numSpots ) : 0;
	for ( int k = 0; k < numSpots && numCandidates < HORDE_MAX_SPOTS; k++ ) {
		const int i = ( firstSpot + k ) % numSpots;
		if ( spots[ i ] == NULL ) {
			continue;
		}
		idVec3 base = spots[ i ]->GetPhysics()->GetOrigin();
		if ( bossArenaFilter != NULL ) {
			const int catIdx = bossArenaFilter->eligibleSpots.FindIndex( i );
			if ( catIdx < 0 ) {
				continue;
			}
			base = bossArenaFilter->eligibleSpotOrigins[ catIdx ];
		}
		if ( !HordeDropToFloor( hull, base ) && !flying ) {
			continue;
		}
		// a spot taken by the last arrival: a step to the side (only for bosses when relaxed)
		idVec3 point = base;
		bool clear = !HordePointInHazard( point ) && SpotIsClear( point, hull, &hullClip );
		for ( int side = 0; side < 4 && !clear && ( !boss || relaxed ); side++ ) {
			const float angle = ( side + rng.Float() ) * ( idMath::TWO_PI / 4.0f );
			point = base + idVec3( idMath::Cos( angle ), idMath::Sin( angle ), 0.0f ) * HORDE_SPAWN_STEP;
			const bool floorOk = flying || ( HordeDropToFloor( hull, point ) && idMath::Fabs( point.z - base.z ) <= 64.0f );
			clear = floorOk && !HordePointInHazard( point ) && SpotIsClear( point, hull, &hullClip );
		}
		const int spotArea = clear ? aas->PointReachableAreaNum( point, probe, areaFlags ) : 0;
		if ( spotArea == 0 ) {
			continue;
		}
		float nearest = idMath::INFINITY;
		bool heard = numFighters == 0;
		bool seen = false;
		bool watched = false;
		for ( int f = 0; f < numFighters; f++ ) {
			const idPlayer *p = fighters[ f ];
			const float dist = ( p->GetPhysics()->GetOrigin() - point ).Length();
			nearest = Min( nearest, dist );
			if ( !gameLocal.pvs.InCurrentPVS( hearing[ f ], point ) ) {
				continue;
			}
			heard = true;
			// seen: in front of the fighter and in a clear line from their eyes
			const idVec3 eye = p->GetEyePosition();
			idVec3 toSpot = point + idVec3( 0.0f, 0.0f, 40.0f ) - eye;
			const float length = toSpot.Normalize();
			if ( length < 1.0f || toSpot * p->viewAxis[ 0 ] < HORDE_SPAWN_VIEW_DOT ) {
				continue;
			}
			trace_t tr;
			gameLocal.TracePoint( NULL, tr, eye, point + idVec3( 0.0f, 0.0f, 40.0f ), MASK_OPAQUE, NULL );
			if ( tr.fraction >= 1.0f ) {
				seen = true;
				watched = watched || dist <= HORDE_SPAWN_WATCH_DIST;
			}
		}
		const bool tooClose = numFighters > 0 && nearest < hardMin;
		if ( tooClose && !relaxed ) {
			continue;
		}
		// Quake 2's PHS keeps MMREX's spawns to the rooms around the fighters;
		// in an open arena a PVS covers nearly everything, so a spot is only
		// heard when a fighter is also a short walk from it
		const int route = SpotRouteToFighters( aas, point, flying, spotArea, fighters, fighterAreas, numFighters );
		const bool reachable = route > 0;
		heard = heard && reachable && route * 3.0f <= HORDE_SPAWN_HEAR_WALK;
		candidate_t &c = candidates[ numCandidates++ ];
		c.origin = point;
		c.spot = i;
		c.tier = !reachable ? 3 : tooClose ? 4 : ( heard && !watched && nearest >= farDist ) ? 0 : heard ? 1 : 2;
		const float lift = flying ? ( point.z - clusterZ ) * 0.25f : 0.0f;
		const float reach = numFighters > 0 ? nearest : HORDE_SPAWN_SCORE_DIST;
		c.score = idMath::ClampFloat( 0.0f, 1.0f, ( reach + lift ) / HORDE_SPAWN_SCORE_DIST ) - ( seen ? 1.25f : 0.0f ) -
			SpotHeat( i ) * 0.35f;
		if ( swarmCoord ) {
			const int sec = numFighters > 0 ?
				horde::AngleToSector( point.x - clusterCenter.x, point.y - clusterCenter.y, horde::SPAWN_SECTORS ) : -1;
			c.score += horde::SpawnSwarmAdjustment( swarm, SpotTraffic( i ), sec >= 0 ? spawnSectorCounts[ sec ] : 0, totalActiveMonsters );
		}
	}
	for ( int f = 0; f < numFighters; f++ ) {
		gameLocal.pvs.FreeCurrentPVS( hearing[ f ] );
	}

	// the best tier there is, then the finalists within the window of its best score
	// Tier order: 0 far -> 1 heard -> 2 anywhere -> 4 relaxed-close (reachable) -> 3 no route
	auto tierRank = []( int t ) -> int {
		if ( t == 4 ) return 3;
		if ( t == 3 ) return 4;
		return t;
	};
	int tier = -1;
	int bestRank = 99;
	for ( int i = 0; i < numCandidates; i++ ) {
		const int r = tierRank( candidates[ i ].tier );
		if ( r < bestRank ) {
			bestRank = r;
			tier = candidates[ i ].tier;
		}
	}
	if ( tier < 0 || ( tier == 3 && insist ) ) {
		if ( !insist && fallbackAnchor >= 0 ) {
			anchors[ fallbackAnchor ].lastUsedTime = gameLocal.time;
			origin = fallbackAnchorOrigin;
			angles = anchors[ fallbackAnchor ].angles;
			if ( spotOut != NULL ) {
				*spotOut = -1;
			}
			if ( anchorBossHealthMult != NULL ) {
				*anchorBossHealthMult = anchors[ fallbackAnchor ].bossHealthMult;
			}
			if ( anchorBossDamageMult != NULL ) {
				*anchorBossDamageMult = anchors[ fallbackAnchor ].bossDamageMult;
			}
			return true;
		}
		return false;
	}
	float best = -idMath::INFINITY;
	for ( int i = 0; i < numCandidates; i++ ) {
		if ( candidates[ i ].tier == tier ) {
			best = Max( best, candidates[ i ].score );
		}
	}
	int finalists[ HORDE_MAX_SPOTS ];
	int numFinalists = 0;
	for ( int i = 0; i < numCandidates && numFinalists < HORDE_MAX_SPOTS; i++ ) {
		if ( candidates[ i ].tier == tier && candidates[ i ].score >= best - HORDE_SPAWN_FINALIST_WINDOW ) {
			finalists[ numFinalists++ ] = i;
		}
	}
	if ( numFinalists == 0 ) {
		return false;
	}
	const candidate_t &chosen = candidates[ finalists[ rng.Int( numFinalists ) ] ];
	origin = chosen.origin;
	angles = spots[ chosen.spot ]->GetPhysics()->GetAxis().ToAngles();
	angles.pitch = angles.roll = 0.0f;
	if ( spotOut != NULL ) {
		*spotOut = chosen.spot;
	}
	return true;
}

/*
================
rvHordeGameState::RefreshFighterRing

Validates the MELEE_RING_SLOTS radial surround positions around one living
fighter against solid walls, floor drop-offs and walkable AAS so melee monsters
encircle the fighter instead of queuing into one line.
================
*/
void rvHordeGameState::RefreshFighterRing( int clientNum, idPlayer *fighter ) {
	hordeFighterCrowd_t &fc = fighterCrowd[ clientNum ];
	idVec3 ringCenter = fc.origin;

	// If the fighter jumped, project downward onto the floor beneath them so
	// melee surround rings do not collapse mid-jump.
	if ( fighter != NULL && !fighter->GetPhysics()->HasGroundContacts() ) {
		trace_t downTr;
		gameLocal.TracePoint( fighter, downTr, fc.origin + idVec3( 0.0f, 0.0f, 8.0f ),
			fc.origin - idVec3( 0.0f, 0.0f, 160.0f ), MASK_SOLID, fighter );
		if ( downTr.fraction < 1.0f && downTr.c.normal.z >= 0.7f ) {
			ringCenter.z = downTr.endpos.z + 1.0f;
		} else if ( fc.ringValidMask != 0u && ( fc.origin - fc.ringCacheOrigin ).ToVec2().LengthSqr() < Square( 128.0f ) ) {
			fc.ringCacheTime = gameLocal.time;
			return;
		}
	}

	fc.ringCacheOrigin = fc.origin;
	fc.ringCacheTime = gameLocal.time;
	fc.ringValidMask = 0u;
	ringAssignDirty = true;

	idAAS *aas = gameLocal.GetAAS( "aas48" );
	if ( aas == NULL || aas->GetSettings() == NULL ) {
		aas = gameLocal.GetAAS( "aas32" );
	}
	if ( aas == NULL || aas->GetSettings() == NULL ) {
		aas = gameLocal.GetAAS( "aas96" );
	}
	if ( aas == NULL || aas->GetSettings() == NULL ) {
		return;
	}
	const idBounds &hull = aas->GetSettings()->boundingBoxes[ 0 ];
	const idBounds probe = HordeProbeBounds( aas );
	const idVec3 startTrace = ringCenter + idVec3( 0.0f, 0.0f, 28.0f );

	for ( int s = 0; s < horde::MELEE_RING_SLOTS; s++ ) {
		const float angle = horde::SectorCenterAngle( s, horde::MELEE_RING_SLOTS );
		const idVec3 dir( idMath::Cos( angle ), idMath::Sin( angle ), 0.0f );
		idVec3 candidate = ringCenter + dir * swarm.meleeRingRadius;

		// Do not place a surround slot on the far side of a wall or pillar.
		trace_t wallTr;
		gameLocal.TracePoint( fighter, wallTr, startTrace, candidate + idVec3( 0.0f, 0.0f, 28.0f ), MASK_SOLID, fighter );
		if ( wallTr.fraction < 1.0f ) {
			const float pull = Max( 36.0f, wallTr.fraction * swarm.meleeRingRadius - 18.0f );
			if ( pull < 40.0f ) {
				continue;
			}
			candidate = ringCenter + dir * pull;
		}

		// Drop onto a nearby walkable floor (never off a lethal drop/ledge or into hazards).
		trace_t floorTr;
		const idVec3 top = candidate + idVec3( 0.0f, 0.0f, 24.0f );
		gameLocal.TraceBounds( fighter, floorTr, top, candidate - idVec3( 0.0f, 0.0f, 44.0f ), hull, MASK_SOLID, fighter );
		if ( floorTr.fraction <= 0.0f || floorTr.fraction >= 1.0f ) {
			continue;
		}
		candidate = floorTr.endpos + idVec3( 0.0f, 0.0f, 1.0f );
		if ( idMath::Fabs( candidate.z - ringCenter.z ) > 42.0f || HordePointInHazard( candidate ) ) {
			continue;
		}

		const int area = aas->PointReachableAreaNum( candidate, probe, AREA_REACHABLE_WALK );
		if ( !area ) {
			continue;
		}
		aas->PushPointIntoAreaNum( area, candidate );
		fc.ringPos[ s ] = candidate;
		fc.ringValidMask |= ( 1u << s );
	}
}

/*
================
rvHordeGameState::RefreshFighterCrowd

Builds the per-frame tactical view of every living fighter: cached AAS areas,
health fraction, isolation, role-weighted hunter loads, angular sector counts,
and refreshed melee surround-ring geometry.
================
*/
void rvHordeGameState::RefreshFighterCrowd( void ) {
	idPlayer *activePlayers[ MAX_CLIENTS ];
	int activeSlots[ MAX_CLIENTS ];
	int numActive = 0;

	idAAS *hulls[ horde::AAS_SIZE_COUNT ];
	idBounds probes[ horde::AAS_SIZE_COUNT ];
	bool hullsLoaded = false;

	const int maxStreak = Max( 1, g_hordeStreakStep.GetInteger() * Max( 1, g_hordeStreakMaxTier.GetInteger() ) );
	const bool multiLife = gameLocal.serverInfo.GetInt( "si_hordeLives" ) > 1;

	for ( int c = 0; c < MAX_CLIENTS; c++ ) {
		hordeFighterCrowd_t &fc = fighterCrowd[ c ];
		fc.active = false;
		fc.isolated = false;
		fc.meleeLoad = 0.0f;
		fc.rangedLoad = 0.0f;
		memset( fc.ringSlotCount, 0, sizeof( fc.ringSlotCount ) );
		memset( fc.rangedSectorCount, 0, sizeof( fc.rangedSectorCount ) );
		memset( fc.meleeSectorCount, 0, sizeof( fc.meleeSectorCount ) );

		if ( c >= gameLocal.numClients ) {
			fc.aasAreaValid = false;
			for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
				fc.aasArea[ sz ] = 0;
				fc.aasFlyArea[ sz ] = 0;
			}
			continue;
		}
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			fc.aasAreaValid = false;
			for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
				fc.aasArea[ sz ] = 0;
				fc.aasFlyArea[ sz ] = 0;
			}
			continue;
		}
		fc.active = true;
		fc.origin = p->GetPhysics()->GetOrigin();
		fc.viewYawRad = DEG2RAD( p->viewAngles.yaw );
		fc.healthFrac = idMath::ClampFloat( 0.0f, 1.0f, float( p->health ) / 100.0f );
		// Per-fighter danger and finishability signals (MMREX strategy targeting)
		const float powerup01 = ( p->PowerUpActive( POWERUP_QUADDAMAGE ) || p->PowerUpActive( POWERUP_DOUBLER ) ) ? 1.0f :
			( ( p->PowerUpActive( POWERUP_HASTE ) || p->PowerUpActive( POWERUP_REGENERATION ) || p->PowerUpActive( POWERUP_GUARD ) ) ? 0.65f : 0.0f );
		const float weapon01 = FighterWeaponThreat01( c, p );
		const float streak01 = idMath::ClampFloat( 0.0f, 1.0f, float( killStreak[ c ] ) / float( maxStreak ) );
		const float firing01 = ( p->usercmd.buttons & BUTTON_ATTACK ) != 0 ? 1.0f : 0.0f;
		const float packThreat01 = ( fc.packThreatTime > 0 && ( gameLocal.time - fc.packThreatTime ) <= HORDE_PACK_THREAT_MSEC ) ? 1.0f : 0.0f;
		fc.threat01 = horde::ThreatUtility( powerup01, weapon01, streak01, firing01, packThreat01 );

		const float healthDeficit01 = 1.0f - fc.healthFrac;
		const float armorDeficit01 = 1.0f - idMath::ClampFloat( 0.0f, 1.0f, float( p->inventory.armor ) / 100.0f );
		const float hurt01 = ( fc.lastHurtTime > 0 && ( gameLocal.time - fc.lastHurtTime ) <= 2500 ) ? 1.0f : 0.0f;
		const float dry01 = ( p->weapon != NULL && p->weapon->AmmoAvailable() == 0 ) ? 1.0f : 0.0f;
		const float lastLife01 = ( lives[ c ] <= 1 && multiLife ) ? 1.0f : 0.0f;
		fc.vuln01 = horde::VulnerabilityUtility( healthDeficit01, armorDeficit01, hurt01, dry01, lastLife01, PlayerProtected( c ) );
		fc.isolation01 = 1.0f;

		if ( !fc.aasAreaValid || ( fc.origin - fc.aasAreaOrigin ).LengthSqr() > Square( 8.0f ) ) {
			if ( !hullsLoaded ) {
				for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
					hulls[ sz ] = gameLocal.GetAAS( horde::AasSizeName( sz ) );
					if ( hulls[ sz ] != NULL && hulls[ sz ]->GetSettings() != NULL ) {
						probes[ sz ] = HordeProbeBounds( hulls[ sz ] );
					}
				}
				hullsLoaded = true;
			}
			for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
				if ( hulls[ sz ] != NULL && hulls[ sz ]->GetSettings() != NULL ) {
					// no idPlayer::GetAASLocation fallback: idPlayer::Think refreshes it
					// only in single player, so in multiplayer it keeps the area found
					// when the player entity spawned
					fc.aasArea[ sz ] = hulls[ sz ]->PointReachableAreaNum( fc.origin, probes[ sz ], AREA_REACHABLE_WALK );
					fc.aasFlyArea[ sz ] = hulls[ sz ]->PointReachableAreaNum( fc.origin, probes[ sz ], AREA_REACHABLE_WALK | AREA_REACHABLE_FLY );
				} else {
					fc.aasArea[ sz ] = 0;
					fc.aasFlyArea[ sz ] = 0;
				}
			}
			fc.aasAreaOrigin = fc.origin;
			fc.aasAreaValid = true;
		}
		activePlayers[ numActive ] = p;
		activeSlots[ numActive ] = c;
		numActive++;
	}

	// Isolation: separated > HORDE_ISOLATED_DIST from the closest living teammate.
	if ( numActive > 1 ) {
		const float isoSqr = Square( HORDE_ISOLATED_DIST );
		for ( int i = 0; i < numActive; i++ ) {
			const int ci = activeSlots[ i ];
			float nearestSqr = idMath::INFINITY;
			for ( int j = 0; j < numActive; j++ ) {
				if ( i == j ) {
					continue;
				}
				const int cj = activeSlots[ j ];
				const float dSqr = ( fighterCrowd[ ci ].origin - fighterCrowd[ cj ].origin ).LengthSqr();
				nearestSqr = Min( nearestSqr, dSqr );
			}
			fighterCrowd[ ci ].isolated = nearestSqr > isoSqr;
			fighterCrowd[ ci ].isolation01 = horde::IsolationUtility( idMath::Sqrt( nearestSqr ), numActive - 1 );
		}
	}

	// Refresh cached melee surround rings only when a fighter moved or timer expired.
	if ( SwarmCoordActive() ) {
		for ( int i = 0; i < numActive; i++ ) {
			const int c = activeSlots[ i ];
			hordeFighterCrowd_t &fc = fighterCrowd[ c ];
			if ( fc.ringCacheTime == 0 || gameLocal.time - fc.ringCacheTime >= HORDE_RING_REFRESH_MSEC ||
				( fc.origin - fc.ringCacheOrigin ).LengthSqr() > Square( 32.0f ) ) {
				RefreshFighterRing( c, activePlayers[ i ] );
			}
		}
	}

	// Tally role-weighted hunter loads and angular firing/melee sector occupancy.
	for ( int i = 0; i < monsters.Num(); i++ ) {
		const hordeMonster_t &record = monsters[ i ];
		const idAI *m = record.Monster();
		if ( m == NULL || m->health <= 0 || m->aifl.dead ) {
			continue;
		}
		const idEntity *target = const_cast< idAI * >( m )->GetEnemy();
		if ( target == NULL || target->entityNumber < 0 || target->entityNumber >= MAX_CLIENTS ) {
			continue;
		}
		hordeFighterCrowd_t &fc = fighterCrowd[ target->entityNumber ];
		if ( !fc.active ) {
			continue;
		}
		const float weight = horde::RoleLoadWeight( record.swarmRole );
		const idVec3 delta = m->GetPhysics()->GetOrigin() - fc.origin;
		const int sector = horde::AngleToSector( delta.x, delta.y, horde::RANGED_SECTORS );
		if ( record.usesMeleeRing ) {
			fc.meleeLoad += weight;
			fc.meleeSectorCount[ sector ]++;
		} else {
			fc.rangedLoad += weight;
			// Count ranged monsters by their chosen attack destination when moving
			// so two ranged monsters heading for the same sector spread early.
			const idVec3 pos = ( m->move.fl.moving && m->move.moveCommand == MOVE_TO_ATTACK ) ?
				m->move.moveDest : m->GetPhysics()->GetOrigin();
			const idVec3 rDelta = pos - fc.origin;
			fc.rangedSectorCount[ horde::AngleToSector( rDelta.x, rDelta.y, horde::RANGED_SECTORS ) ]++;
		}
	}
}

/*
================
rvHordeGameState::AssignRingSlots

Assigns each melee Horde monster a radial surround slot around its fighter.
Closer monsters claim inner slots first so a monster arriving at melee range is
never displaced by one across the arena; monsters beyond capacity are marked
ringOverflow so they orbit wide or use ranged fallback.
================
*/
void rvHordeGameState::AssignRingSlots( void ) {
	if ( !SwarmCoordActive() ) {
		for ( int i = 0; i < monsters.Num(); i++ ) {
			monsters[ i ].ringSlot = -1;
			monsters[ i ].ringOverflow = false;
		}
		ringAssignDirty = false;
		return;
	}
	if ( !ringAssignDirty && lastRingAssignTime > 0 && ( gameLocal.time - lastRingAssignTime ) < 100 ) {
		return;
	}
	lastRingAssignTime = gameLocal.time;
	ringAssignDirty = false;
	for ( int c = 0; c < MAX_CLIENTS; c++ ) {
		memset( fighterCrowd[ c ].ringSlotCount, 0, sizeof( fighterCrowd[ c ].ringSlotCount ) );
	}

	struct meleeEntry_t {
		int		index;
		int		fighterSlot;
		idAI *	monster;
		float	priorityDist;
	};
	meleeEntry_t entries[ 64 ];
	int numEntries = 0;

	for ( int i = 0; i < monsters.Num(); i++ ) {
		hordeMonster_t &record = monsters[ i ];
		record.ringOverflow = false;
		idAI *m = record.Monster();
		if ( m == NULL || m->health <= 0 || m->aifl.dead || m->IsHidden() ||
			m->move.moveType == MOVETYPE_FLY || !record.usesMeleeRing ) {
			record.ringSlot = -1;
			continue;
		}
		idEntity *target = m->GetEnemy();
		if ( target == NULL || target->entityNumber < 0 || target->entityNumber >= MAX_CLIENTS ||
			!fighterCrowd[ target->entityNumber ].active ) {
			record.ringSlot = -1;
			continue;
		}
		if ( numEntries < 64 ) {
			entries[ numEntries ].index = i;
			entries[ numEntries ].fighterSlot = target->entityNumber;
			entries[ numEntries ].monster = m;
			const float rawDist = ( m->GetPhysics()->GetOrigin() - fighterCrowd[ target->entityNumber ].origin ).Length();
			// Linear inner-ring priority for pure-melee rushers over hybrid monsters
			// so overflow falls on monsters that can fire from the outer ring.
			entries[ numEntries ].priorityDist = rawDist + ( m->HordeHasRangedAttack() ? 96.0f : 0.0f );
			numEntries++;
		}
	}

	// Insertion sort by priority distance to fighter (N <= 64): closest claim inner slots first.
	for ( int i = 1; i < numEntries; i++ ) {
		const meleeEntry_t key = entries[ i ];
		int j = i - 1;
		while ( j >= 0 && entries[ j ].priorityDist > key.priorityDist ) {
			entries[ j + 1 ] = entries[ j ];
			j--;
		}
		entries[ j + 1 ] = key;
	}

	for ( int i = 0; i < numEntries; i++ ) {
		hordeMonster_t &record = monsters[ entries[ i ].index ];
		idAI *m = entries[ i ].monster;
		hordeFighterCrowd_t &fc = fighterCrowd[ entries[ i ].fighterSlot ];
		const idVec3 delta = m->GetPhysics()->GetOrigin() - fc.origin;
		const float bearing = std::atan2( delta.y, delta.x );
		bool overflow = false;
		const int slot = horde::SelectMeleeRingSlot( swarm, fc.ringValidMask, fc.ringSlotCount,
			bearing, fc.viewYawRad, record.ringSlot, m->entityNumber, record.flankSign, overflow );
		record.ringSlot = slot;
		record.ringOverflow = overflow;
		if ( slot >= 0 && slot < horde::MELEE_RING_SLOTS ) {
			fc.ringSlotCount[ slot ]++;
		}
	}
}

/*
================
rvHordeGameState::ChooseTarget

The fighter a monster should go after. With swarm coordination enabled, weighs
clear-LOF shooting vs route time, role-separated hunter loads (with melee-ring
saturation), finishability of wounded fighters, fighter isolation, target
hysteresis, direct threat and pack call-for-help. Without it, uses the baseline
crowd formula for A/B comparison.
================
*/
idPlayer *rvHordeGameState::ChooseTarget( idAI *monster, hordeMonster_t &record, const int *hunters, bool &reachable, int &queriesUsed ) {
	idPlayer *nearest = NULL;
	idPlayer *best = NULL;
	float nearestDist = idMath::INFINITY;
	float bestCost = idMath::INFINITY;
	float bestScore = -1.0f;
	float bestAccess = 0.0f;
	float currentScore = -1.0f;
	float currentAccess = 0.0f;
	idPlayer *currentFighter = NULL;

	idEntity *current = monster->GetEnemy();
	idEntity *attacker = monster->HordeLastAttacker( HORDE_THREAT_MSEC );
	const bool swarmCoord = SwarmCoordActive();
	const bool strategyModel = g_hordeTargetModel.GetBool();
	const int tableSize = record.boss >= 0 ? horde::bossProfiles[ record.boss ].aasSize :
		( record.type >= 0 && record.type < horde::NUM_MONSTER_TYPES ? horde::monsterTypes[ record.type ].aasSize : -1 );
	const float selfWeight = horde::RoleLoadWeight( record.swarmRole );
	bool anyHidden = false;

	// Sticky close-range engagement (MMREX): when already actively fighting a
	// visible, unprotected fighter within 256 units, hold focus without query thrash.
	// Melee-only monsters verify a clear waist-level line so a railing or gap cannot trap them.
	if ( strategyModel && current != NULL ) {
		idPlayer *curP = HordeFighter( current );
		if ( curP != NULL && !curP->HiddenFromMonsters( monster->GetEyePosition() ) && !PlayerProtected( curP->entityNumber ) ) {
			const idVec3 &mOrg = monster->GetPhysics()->GetOrigin();
			const idVec3 curDelta = curP->GetPhysics()->GetOrigin() - mOrg;
			const float curDist = curDelta.Length();
			if ( curDist <= HORDE_STICKY_CLOSE_DIST && monster->CanSee( curP, false ) ) {
				bool canStick = monster->HordeCanShoot( curP, curDist );
				if ( !canStick && idMath::Fabs( curDelta.z ) <= 48.0f && curDist <= monster->combat.meleeRange + 48.0f ) {
					trace_t directTr;
					gameLocal.TracePoint( monster, directTr, mOrg + idVec3( 0.0f, 0.0f, 28.0f ),
						curP->GetPhysics()->GetOrigin() + idVec3( 0.0f, 0.0f, 28.0f ), MASK_SOLID, monster );
					canStick = ( directTr.fraction >= 1.0f );
				}
				if ( canStick ) {
					horde::UnreachMaskClear( record.unreachMask, curP->entityNumber );
					reachable = true;
					return curP;
				}
			}
		}
	}

	// Strategy targeting weights (computed once per retarget)
	const bool flying = ( monster->move.moveType == MOVETYPE_FLY );
	const float bulk01 = horde::HullBulkForAas( tableSize >= 0 ? tableSize : horde::AAS_SIZE_48 );
	horde::strategyWeights_t stratW = horde::StrategyWeights( record.strategy );
	stratW = horde::ApplySizeToWeights( stratW, bulk01 );
	stratW = horde::ApplyWeightTuning( stratW,
		horde::NormalizedSpreadWeight( g_hordeTargetSpreadWeight.GetFloat() ),
		g_hordeTargetAggression.GetFloat(),
		g_hordeTargetOpportunism.GetFloat() );
	const float gateSharpen = horde::GateSharpen( stratW.gateBias, bulk01, flying );
	if ( record.unreachMask != 0u && gameLocal.time - record.unreachTime >= HORDE_UNREACH_WINDOW_MSEC ) {
		record.unreachMask = 0u;
	}

	// Hoist monster origin, AAS area, hull match, and per-link entry travel cache outside the fighter loop.
	const idVec3 &monsterOrg = monster->GetPhysics()->GetOrigin();
	const idVec3 monsterEye = monster->GetEyePosition();
	const int monsterFromArea = ( monster->aas != NULL ) ? monster->PointReachableAreaNum( monsterOrg ) : 0;
	const bool tableAasMatches = ( tableSize >= 0 && tableSize < horde::AAS_SIZE_COUNT &&
		monster->aas != NULL && monster->aas == gameLocal.GetAAS( horde::AasSizeName( tableSize ) ) );
	static const int ENTRY_CACHE_LINKS = 64;	// 16 jump pads at four landings each
	int cachedToEntry[ ENTRY_CACHE_LINKS ];
	const int cachedToEntryCount = Min( links.Num(), ENTRY_CACHE_LINKS );
	for ( int li = 0; li < cachedToEntryCount; li++ ) {
		cachedToEntry[ li ] = -1;
	}

	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		// an invisible fighter is no choice while it stays hidden
		if ( p->HiddenFromMonsters( monsterEye ) ) {
			anyHidden = true;
			continue;
		}
		const idVec3 &goal = p->GetPhysics()->GetOrigin();
		const float dist = ( goal - monsterOrg ).Length();
		if ( dist < nearestDist ) {
			nearestDist = dist;
			nearest = p;
		}

		const bool canShoot = monster->HordeCanShoot( p, dist );
		const bool fireLaneClear = canShoot ? !monster->HordeLineOfFireBlockedByAlly( monsterEye, p ) : false;
		int route = 0;
		if ( !canShoot ) {
			const int cachedArea = tableAasMatches
				? ( flying ? fighterCrowd[ c ].aasFlyArea[ tableSize ] : fighterCrowd[ c ].aasArea[ tableSize ] )
				: 0;
			route = RouteTime( monster, goal, cachedArea, monsterFromArea, &queriesUsed, cachedToEntry, cachedToEntryCount );
			if ( route <= 0 ) {
				if ( record.unreachMask != 0u && gameLocal.time - record.unreachTime >= HORDE_UNREACH_WINDOW_MSEC ) {
					record.unreachMask = 0u;
				}
				horde::UnreachMaskSet( record.unreachMask, c );
				record.unreachTime = gameLocal.time;
				continue;
			}
		} else if ( fireLaneClear ) {
			horde::UnreachMaskClear( record.unreachMask, c );
		}

		if ( strategyModel ) {
			const hordeFighterCrowd_t &fc = fighterCrowd[ c ];
			const float effectiveDist = canShoot ? dist : ( float( route ) * 3.0f );
			const float rawLoad = record.usesMeleeRing ? fc.meleeLoad : fc.rangedLoad;
			// Compare post-assignment load symmetrically so heavies/bosses (weight > 1)
			// never penalize their own incumbent target more heavily than a challenger.
			const float otherLoad = Max( 0.0f, rawLoad - ( p == current ? selfWeight : 0.0f ) );
			const float postLoad = otherLoad + selfWeight;
			const int cmpLoad = int( postLoad + 0.5f );
			const float loadSpan = record.usesMeleeRing ? Max( 2.0f, swarm.meleeRingSoftCap ) : 3.5f;

			const bool localPackThreat = fc.packThreatTime > 0 &&
				( gameLocal.time - fc.packThreatTime ) <= HORDE_PACK_THREAT_MSEC &&
				( monsterOrg - fc.packThreatOrigin ).LengthSqr() <= Square( 768.0f );

			horde::targetTerms_t terms;
			terms.prox = horde::ProximityUtility( effectiveDist, stratW.proxHalf );
			terms.free = horde::LoadUtility( cmpLoad, loadSpan );
			terms.threat = Min( 1.0f, fc.threat01 + ( p == attacker ? 0.50f : ( localPackThreat ? 0.15f : 0.0f ) ) );
			terms.vuln = fc.vuln01;
			terms.isolation = fc.isolation01;

			float access01 = canShoot
				? ( fireLaneClear ? 1.0f : 0.65f )
				: idMath::ClampFloat( 0.45f, 0.95f, 1.0f - float( route ) / 1200.0f );
			access01 *= horde::UnreachFactor( horde::UnreachMaskTest( record.unreachMask, c ),
				gameLocal.time - record.unreachTime, HORDE_UNREACH_WINDOW_MSEC );
			// Symmetric smooth overflow attenuation so saturated melee rings shed excess
			// hunters onto less crowded fighters instead of locking them on the incumbent.
			if ( swarmCoord && record.usesMeleeRing && postLoad > swarm.meleeRingSoftCap ) {
				const float excess = postLoad - swarm.meleeRingSoftCap;
				access01 *= idMath::ClampFloat( 0.45f, 0.92f, 1.0f / ( 1.0f + excess * 0.25f ) );
			}
			float score = horde::ComputeGatedTargetScore( terms, stratW, access01, gateSharpen );
			// Ensure a direct attacker reliably overcomes switch hysteresis when reachable.
			if ( p == attacker ) {
				score += 0.08f * access01;
			}
			if ( p == current ) {
				currentFighter = p;
				currentScore = score;
				currentAccess = access01;
			}
			if ( score > bestScore ) {
				bestScore = score;
				bestAccess = access01;
				best = p;
			}
		} else {
			float cost;
			if ( swarmCoord ) {
				const hordeFighterCrowd_t &fc = fighterCrowd[ c ];
				horde::targetCandidate_t cand;
				cand.canShoot = canShoot;
				cand.fireLaneClear = canShoot ? fireLaneClear : true;
				cand.distance = dist;
				cand.routeTime = route;
				cand.healthFrac = fc.active ? fc.healthFrac : idMath::ClampFloat( 0.0f, 1.0f, float( p->health ) / 100.0f );
				cand.isolated = fc.active && fc.isolated;
				cand.meleeLoad = fc.meleeLoad - ( ( p == current && record.usesMeleeRing ) ? selfWeight : 0.0f );
				cand.rangedLoad = fc.rangedLoad - ( ( p == current && !record.usesMeleeRing ) ? selfWeight : 0.0f );
				cand.isCurrent = ( p == current );
				cand.isDirectAttacker = ( p == attacker );
				cand.isPackThreat = fc.packThreatTime > 0 && ( gameLocal.time - fc.packThreatTime ) <= HORDE_PACK_THREAT_MSEC &&
					( monsterOrg - fc.packThreatOrigin ).LengthSqr() <= Square( 768.0f );
				cand.role = record.swarmRole;
				cand.usesMeleeRing = record.usesMeleeRing;
				cost = horde::ScoreTarget( swarm, cand );
			} else {
				cost = canShoot ? ( dist / 6.0f ) : (float)route;
				cost += HORDE_CROWD_COST * ( hunters[ c ] - ( p == current ? 1 : 0 ) );
				if ( p == current ) {
					cost -= HORDE_KEEP_BONUS;
				}
				if ( p == attacker ) {
					cost -= HORDE_THREAT_BONUS;
				}
			}

			if ( cost < bestCost ) {
				bestCost = cost;
				best = p;
			}
		}
	}

	// Switch hysteresis with abandon/rescue escape when strategy model is active
	if ( strategyModel && currentFighter != NULL && best != NULL && best != currentFighter ) {
		const float margin = horde::TargetSwitchMargin( 0.05f, stratW.switchScale );
		if ( !horde::ShouldSwitchTarget( bestScore, currentScore, margin, currentAccess, bestAccess ) ) {
			best = currentFighter;
		}
	}

	// fighters hiding is not the monster being stranded
	reachable = best != NULL || anyHidden;
	return best != NULL ? best : nearest;
}

/*
================
rvHordeGameState::MoveGoal

Returns the radial surround-ring slot or intermediate flanking arc waypoint for
a melee Horde monster pursuing its fighter. Returns false when the monster is
already within striking proximity on its slot's side or has no valid ring goal,
falling back cleanly to direct enemy pursuit.
================
*/
bool rvHordeGameState::MoveGoal( idAI *monster, idVec3 &goalPos, int &goalArea, bool &isFlank ) {
	isFlank = false;
	if ( !SwarmCoordActive() || monster == NULL || monster->aas == NULL || monster->move.moveType == MOVETYPE_FLY ) {
		return false;
	}
	const hordeMonster_t *record = FindRecord( monster );
	if ( record == NULL || !record->usesMeleeRing || record->ringSlot < 0 || record->ringSlot >= horde::MELEE_RING_SLOTS ) {
		return false;
	}
	idEntity *target = monster->GetEnemy();
	if ( target == NULL || target->entityNumber < 0 || target->entityNumber >= MAX_CLIENTS ) {
		return false;
	}
	const hordeFighterCrowd_t &fc = fighterCrowd[ target->entityNumber ];
	if ( !fc.active || ( fc.ringValidMask & ( 1u << record->ringSlot ) ) == 0u ) {
		return false;
	}

	const idVec3 &myOrg = monster->GetPhysics()->GetOrigin();
	// On a different floor than the fighter, use full 3D AAS routing instead of 2D ring flank projection.
	if ( idMath::Fabs( myOrg.z - fc.origin.z ) > 96.0f ) {
		return false;
	}
	idVec3 slotPos = fc.ringPos[ record->ringSlot ];
	const float distToFighter = ( myOrg - fc.origin ).ToVec2().Length();
	const float distToSlot = ( myOrg - slotPos ).ToVec2().Length();

	// Once in striking proximity on our slot's side, collapse directly onto the
	// fighter so ReachedPos and melee attacks trigger immediately without ever
	// stalling on an outer waypoint (hybrid overflow monsters still fire their
	// ranged fallback while wrapping wide around the flank).
	if ( distToFighter <= monster->combat.meleeRange + 24.0f ||
		( !record->ringOverflow && distToFighter <= monster->combat.meleeRange + 56.0f && distToSlot < 52.0f ) ) {
		return false;
	}

	const bool useOuterArc = record->ringOverflow && distToFighter > monster->combat.meleeRange + 48.0f;
	const float slotAngle = horde::SectorCenterAngle( record->ringSlot, horde::MELEE_RING_SLOTS );
	const float monsterHalfX = monster->GetPhysics()->GetBounds().Size().x * 0.5f;
	const float ringRadius = Max( swarm.meleeRingRadius, monsterHalfX + 36.0f );
	float wx = 0.0f, wy = 0.0f;
	const bool arcOrOuter = horde::ComputeFlankApproach2D( swarm, fc.origin.x, fc.origin.y, myOrg.x, myOrg.y,
		slotAngle, ringRadius, useOuterArc, wx, wy );

	const idBounds &hull = monster->aas->GetSettings() != NULL ?
		monster->aas->GetSettings()->boundingBoxes[ 0 ] : monster->GetPhysics()->GetBounds();
	// For overflow outer-ring staging, hold the outer staging point instead of bouncing back
	// to the inner ring once within 52u; for non-overflow flank arcs, advance to the inner slot.
	const bool keepOuter = useOuterArc || ( ( wx - myOrg.x ) * ( wx - myOrg.x ) + ( wy - myOrg.y ) * ( wy - myOrg.y ) ) > Square( 52.0f );
	if ( arcOrOuter && keepOuter ) {
		idVec3 candidate( wx, wy, fc.origin.z + 20.0f );
		if ( HordeDropToFloor( hull, candidate ) && idMath::Fabs( candidate.z - fc.origin.z ) <= 128.0f && !HordePointInHazard( candidate ) ) {
			const int area = monster->PointReachableAreaNum( candidate );
			if ( area > 0 ) {
				monster->aas->PushPointIntoAreaNum( area, candidate );
				goalPos = candidate;
				goalArea = area;
				isFlank = true;
				return true;
			}
		}
		// If the outer/flank waypoint fell off a ledge or into a wall and we are
		// overflowed, still use our validated inner slot rather than funneling center.
	}

	// Offset inner ring slot outward for large hulls (e.g. aas96 bosses) so they
	// stand clear of the fighter's collision box, validating floor and hazard safety.
	if ( monsterHalfX > 24.0f ) {
		const idVec3 outward( idMath::Cos( slotAngle ), idMath::Sin( slotAngle ), 0.0f );
		idVec3 shifted = slotPos + outward * ( monsterHalfX - 24.0f );
		trace_t wallTr;
		gameLocal.TracePoint( monster, wallTr, slotPos + idVec3( 0.0f, 0.0f, 28.0f ),
			shifted + idVec3( 0.0f, 0.0f, 28.0f ), MASK_SOLID, monster );
		if ( wallTr.fraction >= 1.0f ) {
			shifted.z = fc.origin.z + 20.0f;
			if ( HordeDropToFloor( hull, shifted ) && idMath::Fabs( shifted.z - fc.origin.z ) <= 128.0f && !HordePointInHazard( shifted ) ) {
				slotPos = shifted;
			}
		}
	}

	const int slotArea = monster->PointReachableAreaNum( slotPos );
	if ( slotArea <= 0 ) {
		return false;
	}
	goalPos = slotPos;
	monster->aas->PushPointIntoAreaNum( slotArea, goalPos );
	goalArea = slotArea;
	isFlank = true;
	return true;
}

/*
================
rvHordeGameState::ScoreAttackPos

Evaluates a candidate ranged firing position for crossfire spread, clear line of
fire past friendly monsters, avoidance of melee traffic lanes and spacing from
nearby ranged allies.
================
*/
bool rvHordeGameState::ScoreAttackPos( idAI *monster, const idVec3 &candidate, float &scoreOut ) {
	if ( !SwarmCoordActive() || monster == NULL ) {
		return false;
	}
	idEntity *target = monster->GetEnemy();
	if ( target == NULL || target->entityNumber < 0 || target->entityNumber >= MAX_CLIENTS ) {
		return false;
	}
	const hordeFighterCrowd_t &fc = fighterCrowd[ target->entityNumber ];
	if ( !fc.active ) {
		return false;
	}

	const idVec3 eyeAtCandidate = candidate - monster->GetPhysics()->GetGravityNormal() * monster->combat.visStandHeight;
	const bool clearFire = !monster->HordeLineOfFireBlockedByAlly( eyeAtCandidate, target );

	// Copy ranged sector counts excluding self so the monster does not penalize
	// its own current firing sector.
	int rangedCounts[ horde::RANGED_SECTORS ];
	memcpy( rangedCounts, fc.rangedSectorCount, sizeof( rangedCounts ) );
	const hordeMonster_t *selfRec = FindRecord( monster );
	if ( selfRec != NULL && !selfRec->usesMeleeRing ) {
		const idVec3 selfPos = ( monster->move.fl.moving && monster->move.moveCommand == MOVE_TO_ATTACK ) ?
			monster->move.moveDest : monster->GetPhysics()->GetOrigin();
		const int selfSec = horde::AngleToSector( selfPos.x - fc.origin.x, selfPos.y - fc.origin.y, horde::RANGED_SECTORS );
		if ( rangedCounts[ selfSec ] > 0 ) {
			rangedCounts[ selfSec ]--;
		}
	}

	// Distance to nearest other ranged Horde monster on the same floor (or its claimed destination).
	float nearestRangedSqr = Square( 1000.0f );
	for ( int i = 0; i < monsters.Num(); i++ ) {
		if ( monsters[ i ].usesMeleeRing ) {
			continue;
		}
		const idAI *other = monsters[ i ].Monster();
		if ( other == NULL || other == monster || other->health <= 0 || other->aifl.dead ) {
			continue;
		}
		const idVec3 otherPos = ( other->move.fl.moving && other->move.moveCommand == MOVE_TO_ATTACK ) ?
			other->move.moveDest : other->GetPhysics()->GetOrigin();
		if ( idMath::Fabs( otherPos.z - candidate.z ) > 96.0f ) {
			continue;
		}
		const float dSqr = ( otherPos - candidate ).ToVec2().LengthSqr();
		if ( dSqr < nearestRangedSqr ) {
			nearestRangedSqr = dSqr;
		}
	}
	const float nearestRanged = idMath::Sqrt( nearestRangedSqr );

	const idVec3 &myOrg = monster->GetPhysics()->GetOrigin();
	horde::attackSpotInput_t in;
	in.candidateX = candidate.x;
	in.candidateY = candidate.y;
	in.fighterX = fc.origin.x;
	in.fighterY = fc.origin.y;
	in.selfX = myOrg.x;
	in.selfY = myOrg.y;
	in.minRange = monster->combat.attackRange[ 0 ];
	in.maxRange = Max( in.minRange + 64.0f, monster->combat.attackRange[ 1 ] );
	in.preferredRange = in.minRange + ( in.maxRange - in.minRange ) * 0.55f;
	in.fireLaneClear = clearFire;
	in.nearestRangedDist = nearestRanged;
	in.rangedSectorCounts = rangedCounts;
	in.meleeSectorCounts = fc.meleeSectorCount;

	scoreOut = horde::ScoreAttackSpot( swarm, in );
	return true;
}

/*
================
rvHordeGameState::RequestYield
================
*/
bool rvHordeGameState::RequestYield( idAI *blocker, idAI *mover, const idVec3 &moveDir ) {
	if ( !SwarmCoordActive() || blocker == NULL || mover == NULL || blocker == mover ) {
		return false;
	}
	if ( blocker->team != mover->team || !blocker->HordeTargeting() ) {
		return false;
	}
	if ( blocker->HordeYieldStep( moveDir ) ) {
		swarmYields++;
		return true;
	}
	return false;
}

/*
================
rvHordeGameState::IsMeleeOverflow
================
*/
bool rvHordeGameState::IsMeleeOverflow( const idAI *monster ) const {
	if ( !SwarmCoordActive() || monster == NULL ) {
		return false;
	}
	const hordeMonster_t *record = FindRecord( monster );
	if ( record == NULL ) {
		return false;
	}
	return record->ringOverflow || record->crowdBlockedMsec >= 500;
}

/*
================
rvHordeGameState::FlankSign
================
*/
int rvHordeGameState::FlankSign( const idAI *monster ) const {
	const hordeMonster_t *record = FindRecord( monster );
	return ( record != NULL && record->flankSign < 0 ) ? -1 : 1;
}

/*
================
rvHordeGameState::RecordLofReposition
================
*/
void rvHordeGameState::RecordLofReposition( idAI *monster ) {
	if ( monster != NULL ) {
		lofRepositions++;
	}
}

/*
================
rvHordeGameState::SpawnMonster
================
*/
idAI *rvHordeGameState::SpawnMonster( const char *classname, int type, int boss, bool champion, bool warmup, bool insist, bool relaxed ) {
	const idDict *dict = gameLocal.FindEntityDefDict( classname, false );
	if ( dict == NULL ) {
		return NULL;
	}
	const int tableSize = boss >= 0 ? horde::bossProfiles[ boss ].aasSize :
		( type >= 0 ? horde::monsterTypes[ type ].aasSize : horde::AAS_SIZE_48 );
	idAAS *aas = HordeAasFor( dict, tableSize );
	if ( aas == NULL || aas->GetSettings() == NULL ) {
		return NULL;
	}
	idVec3 origin;
	idAngles angles;
	// the hull has to stand in an area its navigation covers, from which it
	// can get to a fighter when any spot can
	int spawnSpot = -1;
	float anchorBossHealthMult = 1.0f;
	float anchorBossDamageMult = 1.0f;
	const char *bossId = ( boss >= 0 && boss < horde::NUM_BOSS_PROFILES ) ? horde::bossProfiles[ boss ].id : NULL;
	if ( !FindReachingSpawnPoint( aas, dict->GetBool( "flying" ), origin, angles, boss >= 0, insist, &spawnSpot,
			classname, bossId, &anchorBossHealthMult, &anchorBossDamageMult, relaxed ) ) {
		return NULL;
	}

	const int naturalHealth = dict->GetInt( "health", "100" );
	int health = naturalHealth;
	if ( boss >= 0 ) {
		health = horde::BossHealth( settings, boss, naturalHealth, fightersAtWaveStart, roundNumber );
		health = Max( 1, int( health * anchorBossHealthMult + 0.5f ) );
	} else if ( champion ) {
		health = horde::ChampionHealth( settings, naturalHealth, roundNumber );
	}
	// Wildcard health multiplier (e.g. Glass Cannon 0.45x; bosses are exempt).
	const horde::wildcardInfo_t &wc = horde::WildcardInfo( waveWildcard );
	if ( !warmup && boss < 0 && wc.healthMult != 1.0f ) {
		health = Max( 1, int( float( health ) * wc.healthMult + 0.5f ) );
	}
	// si_hordeDifficulty: tougher or softer monsters
	const int difficulty = HordeDifficulty();
	health = Max( 1, (int)( health * hordeDifficultyHealth[ difficulty ] + 0.5f ) );

	idDict args;
	args.Set( "classname", classname );
	args.SetVector( "origin", origin );
	args.SetFloat( "angle", angles.yaw );
	args.Set( "name", va( "horde_w%d_%d_%d", roundNumber, gameLocal.time, ++spawnSerial ) );
	args.SetInt( "team", HORDE_MONSTER_TEAM );
	args.SetInt( "health", health );
	// a Horde monster is awake and hunting from the moment it arrives
	args.SetBool( "ambush", false );
	args.SetBool( "passive", false );
	// No "hide" key, and "trigger_anim" only with the activation below:
	// idAI::Begin waits hidden for an activation whenever trigger_anim is
	// present, whatever its value. Like a Teleport Dropper's pod (rvSpawner), a
	// monster whose model has a "teleport" animation arrives with it, activated
	// at once by the fighter nearest the spot.
	idPlayer *arrivalFighter = NULL;
	float arrivalDist = idMath::INFINITY;
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		const float dist = p != NULL ? ( p->GetPhysics()->GetOrigin() - origin ).LengthSqr() : idMath::INFINITY;
		if ( dist < arrivalDist ) {
			arrivalDist = dist;
			arrivalFighter = p;
		}
	}
	const idDeclModelDef *modelDef = static_cast< const idDeclModelDef * >(
		declManager->FindType( DECL_MODELDEF, dict->GetString( "model" ), false ) );
	const bool arrivalAnim = arrivalFighter != NULL && modelDef != NULL && modelDef->GetAnim( HORDE_ARRIVAL_ANIM ) != 0;
	if ( arrivalAnim ) {
		args.Set( "trigger_anim", HORDE_ARRIVAL_ANIM );
	}
	args.SetFloat( "visRange", 8192.0f );
	args.SetFloat( "earRange", 8192.0f );
	// Preserve Gladiator's stock close-quarters awareRange (200) so it fights with its
	// railgun instead of melee-rushing from 1024 units away.
	if ( idStr::Icmp( classname, "monster_gladiator" ) == 0 ) {
		const float defAware = dict->GetFloat( "awareRange", "200" );
		args.SetFloat( "awareRange", defAware > 0.0f ? defAware : 200.0f );
	} else {
		args.SetFloat( "awareRange", 1024.0f );
	}
	args.SetFloat( "maxLostVisTime", 3600.0f );
	// Quake 4's monsters were tuned for campaign corridors, where the player
	// is never far off. Across a deathmatch arena that tuning leaves them
	// standing still: a monster looks for a firing spot only within
	// searchRange of itself (1024 by default) and, finding none, falls back to
	// standing as a turret or running off to hide. A Horde monster always
	// closes in when it has nothing better to do, looks further for a firing
	// spot, and never hides or takes cover (arenas carry no cover features).
	args.SetBool( "tactical_rush", true );
	args.SetBool( "tactical_hide", false );
	args.SetBool( "tactical_cover", false );
	args.SetBool( "tactical_passive", false );
	args.Set( "searchRange", "0 2048" );
	// Campaign ranges suit corridors. Across an arena a monster in sight of its
	// fighter was mostly too far to use its gun, and mostly saw them from the
	// side while it ran, where it would not open fire. A ranged monster reaches
	// half as far again (up to HORDE_MAX_RANGE) and stands off a quarter
	// further, and every monster sees and opens fire across HORDE_FOV degrees.
	static const char * const hordeRangedMaxKeys[] = {
		"action_rangedAttack_maxRange",
		"action_nailgunAttack_maxRange",
		"action_railgunAttack_maxRange",
		"action_blasterAttack_maxRange",
		"action_heavyBlasterAttack_maxRange",
		"action_rocketAttack_maxRange",
		"action_plasmaAttack_maxRange",
		"action_lightningAttack_maxRange",
		"action_machinegunAttack_maxRange",
		"action_grenadeAttack_maxRange",
		"action_cannonAttack_maxRange",
		"action_DMGAttack_maxRange",
		"action_whipAttack_maxRange",
	};
	for ( int k = 0; k < int( sizeof( hordeRangedMaxKeys ) / sizeof( hordeRangedMaxKeys[ 0 ] ) ); k++ ) {
		const float rangedMax = dict->GetFloat( hordeRangedMaxKeys[ k ], "0" );
		if ( rangedMax > 0.0f ) {
			args.SetFloat( hordeRangedMaxKeys[ k ], Min( rangedMax * 1.5f, HORDE_MAX_RANGE ) );
		}
	}
	if ( dict->GetBool( "tactical_ranged" ) ) {
		idVec2 attackRange = dict->GetVec2( "attackRange", "0 1000" );
		attackRange.y = Min( attackRange.y * 1.25f, HORDE_MAX_RANGE );
		args.SetVec2( "attackRange", attackRange );
	}
	args.SetFloat( "fov", Max( dict->GetFloat( "fov", "90" ), HORDE_FOV ) );
	// attacks come faster the closer a monster is to its fighter, from
	// aggressiveRange in: start that pressure from across the arena
	args.SetFloat( "aggressiveRange", Max( dict->GetFloat( "aggressiveRange", "0" ), g_hordeAggressiveRange.GetFloat() ) );
	// a monster spawned out of every fighter's connected areas would otherwise
	// go dormant and never come looking
	args.SetBool( "neverDormant", true );

	idEntity *ent = NULL;
	if ( !gameLocal.SpawnEntityDef( args, &ent ) || ent == NULL ) {
		return NULL;
	}
	if ( !ent->IsType( idAI::GetClassType() ) ) {
		ent->PostEventMS( &EV_Remove, 0 );
		return NULL;
	}
	idAI *monster = static_cast< idAI * >( ent );
	monster->SetHordeTargeting( true );
	if ( g_hordeForceRun.GetBool() ) {
		monster->HordeForceRun();
	}
	if ( arrivalAnim ) {
		monster->ProcessEvent( &EV_Activate, arrivalFighter );
	}
	PlayArrivalEffect( origin );
	float damageScale = hordeDifficultyDamage[ difficulty ];
	if ( boss >= 0 ) {
		monster->SetHordeMarker( idAI::HORDE_MARKER_BOSS );
		damageScale *= horde::BossDamageMult( settings, boss, roundNumber ) * anchorBossDamageMult;
	} else if ( champion ) {
		monster->SetHordeMarker( idAI::HORDE_MARKER_CHAMPION );
		damageScale *= horde::ChampionDamageMult( settings, naturalHealth );
		monster->SetHordeSpeedScale( horde::ChampionSpeedMult( settings, naturalHealth ) );
	}
	if ( !warmup && boss < 0 && wc.damageMult != 1.0f ) {
		damageScale *= wc.damageMult;
	}
	monster->SetHordeDamageScale( damageScale );

	if ( spawnSpot >= 0 && spawnSpot < HORDE_MAX_SPOTS ) {
		spotTraffic[ spawnSpot ] = horde::BumpSpawnTraffic( swarm, SpotTraffic( spawnSpot ) );
	}

	const int typeFlags = ( type >= 0 && type < horde::NUM_MONSTER_TYPES ) ? horde::monsterTypes[ type ].flags : 0;
	const bool hasRangedCapability = ( monster->combat.tacticalMaskAvailable & AITACTICAL_RANGED_BIT ) != 0 ||
		( typeFlags & horde::MF_RANGED ) != 0 || monster->HordeHasRangedAttack();

	hordeMonster_t record;
	record.spawnId = gameLocal.GetSpawnId( monster );
	record.type = type;
	record.boss = boss;
	record.champion = champion;
	record.counted = !warmup;
	record.auxiliary = false;
	record.warmup = warmup;
	record.maxHealth = health;
	record.deathTime = 0;
	record.lastProgressTime = gameLocal.time;
	record.lastProgressOrigin = origin;
	record.movingSince = gameLocal.time;
	record.strandedTicks = 0;
	record.spawnTime = gameLocal.time;
	record.firstHitTime = 0;
	record.nudgeCount = 0;
	record.spawnSpot = spawnSpot;
	record.launchLogTime = 0;
	record.linkEntrySet = false;
	record.linkIndex = -1;
	record.linkSetTime = 0;
	record.strategy = horde::StrategyForType( type, boss );
	record.unreachMask = 0u;
	record.unreachTime = 0;
	record.swarmRole = horde::ClassifySwarmRole( boss >= 0, ( typeFlags & horde::MF_HEAVY ) != 0, hasRangedCapability, ( typeFlags & horde::MF_MELEE ) != 0 );
	record.usesMeleeRing = ( monster->move.moveType != MOVETYPE_FLY ) && horde::RoleUsesMeleeRing( record.swarmRole, hasRangedCapability );
	record.ringSlot = -1;
	record.ringOverflow = false;
	record.flankSign = nextFlankSign;
	nextFlankSign = -nextFlankSign;
	record.lastRetargetTime = 0;
	record.lastTrackTime = 0;
	record.lastRecoveryAttemptTime = 0;
	record.crowdBlockedMsec = 0;
	record.lastDamageWasGauntlet = false;
	monsters.Append( record );
	monster->SetHordeRecordIndex( monsters.Num() - 1 );
	ringAssignDirty = true;
	if ( record.counted ) {
		monstersAlive++;
		spawnedThisWave++;
	}
	return monster;
}

/*
================
rvHordeGameState::RegisterAuxiliaryMonster

Adopts dynamically spawned split monsters (e.g. a Failed Transfer's crawling
torso) under Horde targeting, hit feedback, difficulty/wildcard scaling, radar
tracking, and corpse cleanup without inflating the wave's monster count.
================
*/
void rvHordeGameState::RegisterAuxiliaryMonster( idAI *parent, idAI *child ) {
	if ( gameLocal.isClient || child == NULL || FindRecord( child ) != NULL ) {
		return;
	}
	const hordeMonster_t *parentRec = ( parent != NULL ) ? FindRecord( parent ) : NULL;
	const bool isWarmup = parentRec != NULL ? parentRec->warmup : ( currentState == WARMUP );
	const int difficulty = HordeDifficulty();
	const horde::wildcardInfo_t &wc = horde::WildcardInfo( waveWildcard );

	child->team = HORDE_MONSTER_TEAM;
	child->SetHordeTargeting( true );
	child->fl.neverDormant = true;
	child->combat.tacticalMaskAvailable |= AITACTICAL_MELEE_BIT;
	child->combat.tacticalMaskAvailable &= ~( AITACTICAL_HIDE_BIT | AITACTICAL_COVER_BITS | AITACTICAL_PASSIVE_BIT );
	if ( g_hordeForceRun.GetBool() ) {
		child->HordeForceRun();
	}

	int health = Max( 1, child->health );
	if ( !isWarmup && wc.healthMult != 1.0f ) {
		health = Max( 1, int( float( health ) * wc.healthMult + 0.5f ) );
	}
	health = Max( 1, int( float( health ) * hordeDifficultyHealth[ difficulty ] + 0.5f ) );
	child->health = health;

	float damageScale = parent != NULL ? parent->GetHordeDamageScale() : hordeDifficultyDamage[ difficulty ];
	child->SetHordeDamageScale( damageScale );

	const bool hasRangedTactic = ( child->combat.tacticalMaskAvailable & AITACTICAL_RANGED_BIT ) != 0;
	hordeMonster_t record;
	record.spawnId = gameLocal.GetSpawnId( child );
	record.type = parentRec != NULL ? parentRec->type : -1;
	record.boss = -1;
	record.champion = false;
	record.counted = false;
	record.auxiliary = true;
	record.warmup = isWarmup;
	record.maxHealth = health;
	record.deathTime = 0;
	record.lastProgressTime = gameLocal.time;
	record.lastProgressOrigin = child->GetPhysics()->GetOrigin();
	record.movingSince = gameLocal.time;
	record.strandedTicks = 0;
	record.spawnTime = gameLocal.time;
	record.firstHitTime = 0;
	record.nudgeCount = 0;
	record.spawnSpot = -1;
	record.launchLogTime = 0;
	record.linkEntrySet = false;
	record.linkIndex = -1;
	record.linkSetTime = 0;
	record.strategy = horde::STRAT_SWARM;
	record.unreachMask = 0u;
	record.unreachTime = 0;
	record.swarmRole = horde::SWARM_ROLE_MELEE;
	record.usesMeleeRing = horde::RoleUsesMeleeRing( record.swarmRole, hasRangedTactic );
	record.ringSlot = -1;
	record.ringOverflow = false;
	record.flankSign = nextFlankSign;
	nextFlankSign = -nextFlankSign;
	record.lastRetargetTime = 0;
	record.lastTrackTime = 0;
	record.lastRecoveryAttemptTime = 0;
	record.crowdBlockedMsec = 0;
	record.lastDamageWasGauntlet = false;
	monsters.Append( record );
	child->SetHordeRecordIndex( monsters.Num() - 1 );
	ringAssignDirty = true;
}

/*
================
rvHordeGameState::RemoveMonsterAt
================
*/
void rvHordeGameState::RemoveMonsterAt( int index ) {
	if ( index < 0 || index >= monsters.Num() ) {
		return;
	}
	if ( idAI *removed = monsters[ index ].Monster() ) {
		removed->SetHordeRecordIndex( -1 );
	}
	const int lastIdx = monsters.Num() - 1;
	if ( index != lastIdx ) {
		monsters[ index ] = monsters[ lastIdx ];
		if ( idAI *moved = monsters[ index ].Monster() ) {
			moved->SetHordeRecordIndex( index );
		}
	}
	monsters.SetNum( lastIdx, false );
	ringAssignDirty = true;
}

/*
================
rvHordeGameState::FindRecord
================
*/
rvHordeGameState::hordeMonster_t *rvHordeGameState::FindRecord( idAI *monster ) {
	if ( monster == NULL ) {
		return NULL;
	}
	const int sid = gameLocal.GetSpawnId( monster );
	const int hint = monster->HordeRecordIndex();
	if ( hint >= 0 && hint < monsters.Num() && monsters[ hint ].spawnId == sid ) {
		return &monsters[ hint ];
	}
	for ( int i = 0; i < monsters.Num(); i++ ) {
		if ( monsters[ i ].spawnId == sid ) {
			monster->SetHordeRecordIndex( i );
			return &monsters[ i ];
		}
	}
	return NULL;
}

const rvHordeGameState::hordeMonster_t *rvHordeGameState::FindRecord( const idAI *monster ) const {
	if ( monster == NULL ) {
		return NULL;
	}
	const int sid = gameLocal.GetSpawnId( monster );
	const int hint = monster->HordeRecordIndex();
	if ( hint >= 0 && hint < monsters.Num() && monsters[ hint ].spawnId == sid ) {
		return &monsters[ hint ];
	}
	for ( int i = 0; i < monsters.Num(); i++ ) {
		if ( monsters[ i ].spawnId == sid ) {
			return &monsters[ i ];
		}
	}
	return NULL;
}

/*
================
rvHordeGameState::UpdateMonsters

Keeps the alive count honest, removes corpses after g_hordeCorpseTime, refreshes
per-fighter crowd state and surround rings, and points every monster at its best
fighter within the per-frame reachability query budget.
================
*/
void rvHordeGameState::UpdateMonsters( void ) {
	PinTestTarget();
	const int corpseMsec = SEC2MS( g_hordeCorpseTime.GetInteger() );
	const int retargetMsec = Max( 500, SEC2MS( g_hordeRetargetTime.GetInteger() ) );
	const bool swarmCoord = SwarmCoordActive();
	const int nudgeDelay = swarmCoord ? HORDE_NUDGE_SWARM_MSEC : HORDE_NUDGE_MSEC;

	// Prune gone entities and expired corpses first so crowd tallies see only active monsters.
	int alive = 0;
	for ( int i = monsters.Num() - 1; i >= 0; i-- ) {
		hordeMonster_t &record = monsters[ i ];
		idAI *monster = record.Monster();
		if ( monster == NULL ) {
			RemoveMonsterAt( i );
			continue;
		}
		if ( monster->health <= 0 || monster->aifl.dead ) {
			if ( record.deathTime == 0 ) {
				record.deathTime = gameLocal.time;
				ringAssignDirty = true;
			}
			if ( gameLocal.time - record.deathTime >= corpseMsec ) {
				monster->PostEventMS( &EV_Remove, 0 );
				RemoveMonsterAt( i );
			}
			continue;
		}
		if ( record.counted ) {
			alive++;
		}
	}

	// Build fighter crowd loads, cached AAS areas, sector counts and surround rings.
	RefreshFighterCrowd();

	// Legacy per-fighter hunter count for ChooseTarget only when both strategyModel and swarmCoord are off.
	int hunters[ MAX_CLIENTS ];
	memset( hunters, 0, sizeof( hunters ) );
	if ( !swarmCoord && !g_hordeTargetModel.GetBool() ) {
		for ( int i = 0; i < monsters.Num(); i++ ) {
			const idAI *monster = monsters[ i ].Monster();
			const idEntity *target = monster != NULL && monster->health > 0 ? const_cast< idAI * >( monster )->GetEnemy() : NULL;
			if ( target != NULL && target->entityNumber >= 0 && target->entityNumber < MAX_CLIENTS ) {
				hunters[ target->entityNumber ]++;
			}
		}
	}

	// Per-frame reachability query budget for periodic retargeting, serviced in
	// round-robin order so every monster gets fair updates across frames.
	horde::queryBudget_t budget;
	budget.Reset( g_hordeRouteBudget.GetInteger() );
	const int count = monsters.Num();
	const int startIdx = count > 0 ? ( retargetCursor % count ) : 0;
	int nextCursor = startIdx;

	for ( int step = 0; step < count; step++ ) {
		const int i = ( startIdx + step ) % count;
		hordeMonster_t &record = monsters[ i ];
		idAI *monster = record.Monster();
		if ( monster == NULL || monster->health <= 0 || monster->aifl.dead ) {
			continue;
		}

		// Sync dynamic melee-ring membership if a ground monster loses its ranged weapon mid-fight
		// (e.g. Light Tank or Gladiator after weapon destruction).
		if ( !record.usesMeleeRing && monster->move.moveType != MOVETYPE_FLY &&
			!monster->HordeHasRangedAttack() && !( monster->combat.tacticalMaskAvailable & AITACTICAL_RANGED_BIT ) ) {
			record.usesMeleeRing = true;
			ringAssignDirty = true;
		}

		// Quake 4's walking monsters route only along walks; a campaign map is
		// built so that is enough, but an arena joins its floors with drops
		// from ledges, and without them most of the map is out of reach. Set
		// every update because a change of move type resets the flags.
		if ( ( monster->move.travelFlags & TFL_WALK ) && !( monster->move.travelFlags & TFL_FLY ) ) {
			monster->move.travelFlags |= TFL_WALKOFFLEDGE;
		}

		idEntity *enemy = monster->GetEnemy();
		const bool enemyGone = enemy == NULL || enemy->health <= 0 ||
			( enemy->IsType( idPlayer::GetClassType() ) && static_cast< idPlayer * >( enemy )->spectating );
		idEntity *recentAttacker = monster->HordeLastAttacker( 500 );
		const bool recentHit = recentAttacker != NULL && recentAttacker != enemy &&
			( record.lastRetargetTime == 0 || gameLocal.time - record.lastRetargetTime >= 500 );
		const bool urgent = enemyGone || record.lastRetargetTime == 0 || recentHit;

		const int phase = gameLocal.time + monster->entityNumber * 97;
		bool retargetDue = false;
		bool trackDue = false;
		if ( swarmCoord ) {
			// Honor g_hordeRetargetTime instead of clamping it down to HORDE_TRACK_MSEC,
			// except for a monster that has started to look stranded:
			// HORDE_STRANDED_* count checks HORDE_TRACK_MSEC apart.
			const int basePeriod = Max( 500, retargetMsec );
			const int period = record.strandedTicks > 0 ? Min( HORDE_TRACK_MSEC, basePeriod ) : basePeriod;
			const int stagger = ( monster->entityNumber * 97 ) % period;
			retargetDue = record.lastRetargetTime == 0 || ( gameLocal.time - record.lastRetargetTime ) >= period + ( stagger % 250 );
			trackDue = record.lastTrackTime == 0 || ( gameLocal.time - record.lastTrackTime ) >= HORDE_TRACK_MSEC;
		} else {
			retargetDue = ( ( phase % Max( 1, retargetMsec ) ) < gameLocal.msec ) || ( ( phase % HORDE_TRACK_MSEC ) < gameLocal.msec );
			trackDue = ( phase % HORDE_TRACK_MSEC ) < gameLocal.msec;
		}

		if ( urgent || retargetDue ) {
			if ( !urgent && swarmCoord && budget.Exhausted() ) {
				routeDeferred++;
			} else {
				bool reachable = false;
				int queriesUsed = 0;
				idPlayer *best = ChooseTarget( monster, record, hunters, reachable, queriesUsed );
				if ( queriesUsed > 0 ) {
					budget.Consume( queriesUsed );
				}
				record.lastRetargetTime = gameLocal.time;
				if ( !urgent ) {
					nextCursor = ( i + 1 ) % count;
				}

				const float weight = horde::RoleLoadWeight( record.swarmRole );
				// its fighter turned invisible and nobody else is in view: it loses
				// them, as Quake 2's monsters do, until one shows itself or hurts it
				if ( best == NULL && enemy != NULL && enemy->IsType( idPlayer::GetClassType() ) &&
					static_cast< idPlayer * >( enemy )->HiddenFromMonsters( monster->GetEyePosition() ) ) {
					if ( enemy->entityNumber >= 0 && enemy->entityNumber < MAX_CLIENTS ) {
						hunters[ enemy->entityNumber ] = Max( 0, hunters[ enemy->entityNumber ] - 1 );
						if ( record.usesMeleeRing ) {
							fighterCrowd[ enemy->entityNumber ].meleeLoad = Max( 0.0f, fighterCrowd[ enemy->entityNumber ].meleeLoad - weight );
						} else {
							fighterCrowd[ enemy->entityNumber ].rangedLoad = Max( 0.0f, fighterCrowd[ enemy->entityNumber ].rangedLoad - weight );
						}
					}
					monster->ClearEnemy();
					enemy = NULL;
					ringAssignDirty = true;
				}
				if ( best != NULL && best != enemy ) {
					if ( enemy != NULL && enemy->entityNumber >= 0 && enemy->entityNumber < MAX_CLIENTS ) {
						hunters[ enemy->entityNumber ] = Max( 0, hunters[ enemy->entityNumber ] - 1 );
						if ( record.usesMeleeRing ) {
							fighterCrowd[ enemy->entityNumber ].meleeLoad = Max( 0.0f, fighterCrowd[ enemy->entityNumber ].meleeLoad - weight );
						} else {
							fighterCrowd[ enemy->entityNumber ].rangedLoad = Max( 0.0f, fighterCrowd[ enemy->entityNumber ].rangedLoad - weight );
						}
					}
					hunters[ best->entityNumber ]++;
					if ( record.usesMeleeRing ) {
						fighterCrowd[ best->entityNumber ].meleeLoad += weight;
					} else {
						fighterCrowd[ best->entityNumber ].rangedLoad += weight;
					}
					record.ringSlot = -1;
					ringAssignDirty = true;
					monster->SetEnemy( best );
				}
				if ( reachable ) {
					record.strandedTicks = 0;
				} else if ( !urgent && best != NULL ) {
					record.strandedTicks++;
				}
			}
		}
		if ( trackDue ) {
			record.lastTrackTime = gameLocal.time;
			monster->HordeTrackEnemy();
		}
		if ( record.linkEntrySet && ( monster->GetPhysics()->GetOrigin() - record.linkEntry ).LengthSqr() < Square( 64.0f ) ) {
			record.linkEntrySet = false;
			gameLocal.DPrintf( "Horde: %s reached its link entry, velocity %s\n", monster->GetName(),
				monster->GetPhysics()->GetLinearVelocity().ToString( 0 ) );
		}
		// a jump pad throwing it (developer log)
		if ( monster->GetPhysics()->GetLinearVelocity().z > 400.0f && gameLocal.time - record.launchLogTime > 2000 ) {
			record.launchLogTime = gameLocal.time;
			gameLocal.DPrintf( "Horde: %s launched at %s\n", monster->GetName(), monster->GetPhysics()->GetOrigin().ToString( 0 ) );
		}

		// track continuous time spent physically crowd-blocked by teammates
		const int crowdSince = monster->HordeCrowdBlockTime();
		record.crowdBlockedMsec = ( crowdSince > 0 && gameLocal.time >= crowdSince ) ? ( gameLocal.time - crowdSince ) : 0;

		// progress, for stall recovery: ignore pure vertical airborne bouncing
		// (e.g. a monster bouncing on a jump pad) so stall tracking stays honest.
		bool progressed = false;
		const idVec3 curOrigin = monster->GetPhysics()->GetOrigin();
		const idVec3 progressDelta = curOrigin - record.lastProgressOrigin;
		const float horizProgressSqr = progressDelta.x * progressDelta.x + progressDelta.y * progressDelta.y;
		const bool groundedVertical = monster->move.fl.onGround && idMath::Fabs( progressDelta.z ) > 48.0f;
		if ( horizProgressSqr > Square( 48.0f ) || groundedVertical ) {
			record.lastProgressOrigin = curOrigin;
			record.lastProgressTime = gameLocal.time;
			progressed = true;
		}
		// a monster that has been running for nudgeDelay without getting
		// anywhere is pressed against a wall or another monster: it drops that
		// move and chooses again (do not count attack/pain actions or active
		// jump-pad flight as moving stalls)
		const bool pausedForAction = ( swarmCoord && monster->aifl.action ) || monster->InJumpPadFlight();
		if ( progressed || !monster->move.fl.moving || pausedForAction ) {
			record.movingSince = gameLocal.time;
		} else if ( gameLocal.time - record.movingSince >= nudgeDelay ) {
			idEntity *blocker = monster->move.obstacle.GetEntity();
			const bool allyCrowdBlocked = record.crowdBlockedMsec > 0 ||
				( blocker != NULL && blocker->IsType( idAI::GetClassType() ) && static_cast< idAI * >( blocker )->team == monster->team );
			if ( monster->HordeNudge() ) {
				record.movingSince = gameLocal.time;
				record.nudgeCount++;
				// Only mark a fighter unreachable on geometry/pathing stalls, not temporary ally traffic jams.
				if ( !allyCrowdBlocked && enemy != NULL && enemy->entityNumber >= 0 && enemy->entityNumber < MAX_CLIENTS ) {
					if ( record.unreachMask != 0u && gameLocal.time - record.unreachTime >= HORDE_UNREACH_WINDOW_MSEC ) {
						record.unreachMask = 0u;
					}
					horde::UnreachMaskSet( record.unreachMask, enemy->entityNumber );
					record.unreachTime = gameLocal.time;
				}
				if ( swarmCoord ) {
					// Flip flank side and release current ring slot so the monster breaks
					// out around the opposite side instead of repeating the same jammed lane.
					record.flankSign = -record.flankSign;
					record.ringSlot = -1;
					ringAssignDirty = true;
				}
				nudges++;
				gameLocal.DPrintf( "Horde: %s was stuck moving; choosing again\n", monster->GetName() );
			}
		}
	}

	// Stamp FIFO rally wait times for mid-wave joiners entering sealed slots
	// so late arrivals queue behind earlier fallen fighters instead of cutting ahead.
	if ( currentState == GAMEON && roundState == RS_ACTIVE ) {
		for ( int c = 0; c < gameLocal.numClients && c < MAX_CLIENTS; c++ ) {
			if ( !IsEliminated( c ) || eliminatedAtTime[ c ] > 0 ) {
				continue;
			}
			idEntity *ent = gameLocal.entities[ c ];
			if ( ent != NULL && ent->IsType( idPlayer::GetClassType() ) && !static_cast< idPlayer * >( ent )->wantSpectate ) {
				eliminatedAtTime[ c ] = gameLocal.time;
				lives[ c ] = 0;
			}
		}
	}

	retargetCursor = nextCursor;
	AssignRingSlots();
	monstersAlive = alive;
	UpdateReplicatedCombatState();
}

/*
================
rvHordeGameState::UpdateReplicatedCombatState

Synchronizes the active boss health bar (throttled to avoid reliable-channel
chatter) and up to HORDE_MAX_MARKERS quantized threat markers for bosses and
the final remaining monsters of a wave.
================
*/
void rvHordeGameState::UpdateReplicatedCombatState( void ) {
	// Tactical radar contacts (4 Hz, 32-bit packed): active across WARMUP and
	// GAMEON (including inter-wave countdowns) so players always see non-PVS
	// threats and Marine squadmates without the radar blinking out between waves.
	const bool wantRadar = ( currentState == WARMUP || currentState == GAMEON );
	if ( !wantRadar ) {
		radarCount = 0;
	} else if ( lastRadarSyncTime == 0 || gameLocal.time - lastRadarSyncTime >= HORDE_RADAR_SYNC_MSEC ) {
		lastRadarSyncTime = gameLocal.time;
		int rCount = 0;
		// Pass 0 = bosses, pass 1 = champions
		for ( int pass = 0; pass < 2 && rCount < horde::RADAR_MAX_BLIPS; pass++ ) {
			for ( int i = 0; i < monsters.Num() && rCount < horde::RADAR_MAX_BLIPS; i++ ) {
				const hordeMonster_t &rec = monsters[ i ];
				const idAI *m = rec.Monster();
				if ( m == NULL || m->health <= 0 || m->aifl.dead || m->IsHidden() ) {
					continue;
				}
				const int rKind = rec.boss >= 0 ? horde::RADAR_BOSS : ( rec.champion ? horde::RADAR_CHAMPION : horde::RADAR_REGULAR );
				if ( ( pass == 0 && rKind != horde::RADAR_BOSS ) || ( pass == 1 && rKind != horde::RADAR_CHAMPION ) ) {
					continue;
				}
				const idVec3 pos = m->GetPhysics()->GetOrigin();
				radarBlips[ rCount++ ] = horde::PackRadarContact( pos.x, pos.y, pos.z, rKind );
			}
		}
		// Pass 2 = living Marine squadmates (prioritized ahead of regular Strogg
		// so allies never get crowded out in high-population late waves)
		for ( int c = 0; c < gameLocal.numClients && rCount < horde::RADAR_MAX_BLIPS; c++ ) {
			const idEntity *ent = gameLocal.entities[ c ];
			if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
				continue;
			}
			const idPlayer *p = static_cast< const idPlayer * >( ent );
			if ( p->spectating || p->wantSpectate || p->health <= 0 ) {
				continue;
			}
			const idVec3 pos = p->GetPhysics()->GetOrigin();
			radarBlips[ rCount++ ] = horde::PackRadarContact( pos.x, pos.y, pos.z, horde::RADAR_ALLY );
		}
		// Pass 3 = regular monsters (warmup or wave)
		for ( int i = 0; i < monsters.Num() && rCount < horde::RADAR_MAX_BLIPS; i++ ) {
			const hordeMonster_t &rec = monsters[ i ];
			if ( rec.boss >= 0 || rec.champion ) {
				continue;
			}
			const idAI *m = rec.Monster();
			if ( m == NULL || m->health <= 0 || m->aifl.dead || m->IsHidden() ) {
				continue;
			}
			const idVec3 pos = m->GetPhysics()->GetOrigin();
			radarBlips[ rCount++ ] = horde::PackRadarContact( pos.x, pos.y, pos.z, horde::RADAR_REGULAR );
		}
		radarCount = rCount;
	}

	if ( currentState != GAMEON || roundState != RS_ACTIVE ) {
		bossHealth = 0;
		bossMaxHealth = 0;
		rallyProgress = 0;
		rallyTarget = 0;
		markerCount = 0;
		return;
	}

	// Rally progress HUD state: only shown while at least one fighter is out
	// and another rally is still available this wave. If nobody is eliminated
	// anymore (disconnect or voluntary spectate), clear stale rally credit.
	const int rallyNeeded = EffectiveRallyTarget();
	const int maxRallies = g_hordeRalliesPerWave.GetInteger();
	const bool anyElim = HasEliminatedFighter();
	if ( !anyElim ) {
		killsTowardRally = 0;
	}
	if ( rallyNeeded > 0 && maxRallies > 0 && ralliesThisWave < maxRallies && anyElim ) {
		rallyTarget = Min( 255, rallyNeeded );
		rallyProgress = idMath::ClampInt( 0, rallyTarget, killsTowardRally );
	} else {
		rallyProgress = 0;
		rallyTarget = 0;
	}

	// Active boss health bar
	int curBossHp = 0;
	int curBossMaxHp = 0;
	bool hasChampion = false;
	for ( int i = 0; i < monsters.Num(); i++ ) {
		const hordeMonster_t &rec = monsters[ i ];
		const idAI *m = rec.Monster();
		if ( m == NULL || m->health <= 0 || m->aifl.dead || m->IsHidden() ) {
			continue;
		}
		if ( rec.boss >= 0 && curBossHp <= 0 ) {
			curBossHp = m->health;
			curBossMaxHp = Max( rec.maxHealth, m->health );
		} else if ( rec.champion && rec.counted ) {
			hasChampion = true;
		}
	}
	if ( curBossHp <= 0 ) {
		bossHealth = 0;
		bossMaxHealth = 0;
	} else if ( bossHealth == 0 || bossMaxHealth != curBossMaxHp ||
		gameLocal.time - lastBossHealthSyncTime >= HORDE_BOSS_HP_SYNC_MSEC ) {
		bossHealth = curBossHp;
		bossMaxHealth = curBossMaxHp;
		lastBossHealthSyncTime = gameLocal.time;
	}

	// Threat markers: always mark active bosses and champions; mark regular
	// remaining monsters once spawning ends and monstersAlive <= g_hordeMarkThreshold.
	const int markThreshold = g_hordeMarkThreshold.GetInteger();
	const bool markRemnants = !waveSpawning && monstersAlive > 0 && markThreshold > 0 && monstersAlive <= markThreshold;
	const bool wantMarkers = curBossHp > 0 || hasChampion || markRemnants;
	if ( !wantMarkers ) {
		markerCount = 0;
		return;
	}
	if ( markerCount > 0 && gameLocal.time - lastMarkerSyncTime < HORDE_MARKER_SYNC_MSEC ) {
		return;
	}
	lastMarkerSyncTime = gameLocal.time;

	int count = 0;
	for ( int pass = 0; pass < 3 && count < HORDE_MAX_MARKERS; pass++ ) {
		for ( int i = 0; i < monsters.Num() && count < HORDE_MAX_MARKERS; i++ ) {
			const hordeMonster_t &rec = monsters[ i ];
			if ( !rec.counted ) {
				continue;
			}
			const idAI *m = rec.Monster();
			if ( m == NULL || m->health <= 0 || m->aifl.dead || m->IsHidden() ) {
				continue;
			}
			int kind = HORDE_MARKER_REGULAR;
			if ( rec.boss >= 0 ) {
				kind = HORDE_MARKER_BOSS;
			} else if ( rec.champion ) {
				kind = HORDE_MARKER_CHAMPION;
			}
			// Pass 0 = bosses, pass 1 = champions (always marked), pass 2 = regular remnants
			if ( ( pass == 0 && kind != HORDE_MARKER_BOSS ) ||
				 ( pass == 1 && kind != HORDE_MARKER_CHAMPION ) ||
				 ( pass == 2 && ( !markRemnants || kind != HORDE_MARKER_REGULAR ) ) ) {
				continue;
			}
			const idBounds &absB = m->GetPhysics()->GetAbsBounds();
			idVec3 pos = m->GetPhysics()->GetOrigin();
			pos.z = absB[ 0 ].z + ( absB[ 1 ].z - absB[ 0 ].z ) * 0.75f;
			// Quantize to 8-unit grid so stationary monsters do not resend state
			pos.x = floorf( pos.x / 8.0f + 0.5f ) * 8.0f;
			pos.y = floorf( pos.y / 8.0f + 0.5f ) * 8.0f;
			pos.z = floorf( pos.z / 8.0f + 0.5f ) * 8.0f;
			markers[ count ].origin = pos;
			markers[ count ].kind = kind;
			count++;
		}
	}
	markerCount = count;
}

/*
================
rvHordeGameState::UpdateEliminatedReminders

Sends eliminated fighters an occasional progress update on how many kills
remain until a rally, or lets them know they rejoin on the next wave.
================
*/
void rvHordeGameState::UpdateEliminatedReminders( void ) {
	const int rallyNeeded = EffectiveRallyTarget();
	const bool rallyOpen = rallyNeeded > 0 && ralliesThisWave < g_hordeRalliesPerWave.GetInteger();
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		if ( !IsEliminated( i ) ) {
			continue;
		}
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( p->wantSpectate ) {
			continue;
		}
		if ( gameLocal.time - lastElimRemindTime[ i ] < HORDE_ELIM_REMIND_MSEC ) {
			continue;
		}
		lastElimRemindTime[ i ] = gameLocal.time;
		if ( rallyOpen ) {
			const int remaining = Max( 1, rallyNeeded - killsTowardRally );
			gameLocal.mpGame.CenterPrint( i, "#str_41457", idMultiplayerGame::CPARM_INT, remaining );
		} else {
			gameLocal.mpGame.CenterPrint( i, "#str_41458" );
		}
	}
}

/*
================
rvHordeGameState::ApplyPendingRallyLoadouts

Once a rallied fighter finishes respawning into the arena:
1) Starts their rally spawn-protection timer at actual arrival so they receive
   the full grace window beside their squad.
2) Brings them back battle-scarred (g_hordeRallyHealthFraction of max health,
   0 armor) so dying still carries real tension and challenge.
3) Optionally grants one modest wave-tier backup weapon with capped starter
   reserve (skipped under fixed-loadout modifiers) so late-wave returnees can
   contribute without turning death into a free heavy-weapon/ammo farm.
================
*/
void rvHordeGameState::ApplyPendingRallyLoadouts( void ) {
	const float healthFrac = idMath::ClampFloat( 0.25f, 1.0f, g_hordeRallyHealthFraction.GetFloat() );
	const float protectSec = Max( 0.0f, g_hordeRallyProtection.GetFloat() );
	const bool grantBackup = g_hordeRallyLoadout.GetBool() && !gameLocal.mpGame.HasFixedLoadout();
	for ( int i = 0; i < gameLocal.numClients && i < MAX_CLIENTS; i++ ) {
		if ( !pendingRallyLoadout[ i ] ) {
			continue;
		}
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			pendingRallyLoadout[ i ] = false;
			continue;
		}
		idPlayer *p = static_cast< idPlayer * >( ent );
		if ( p->spectating || p->health <= 0 ) {
			continue;
		}
		pendingRallyLoadout[ i ] = false;
		rallyProtectEndTime[ i ] = protectSec > 0.0f ? ( gameLocal.time + SEC2MS( protectSec ) ) : 0;
		if ( healthFrac < 0.999f ) {
			const int targetHealth = Max( 1, int( float( p->inventory.maxHealth ) * healthFrac + 0.5f ) );
			p->health = Min( p->health, targetHealth );
		}
		if ( !grantBackup ) {
			continue;
		}
		if ( roundNumber >= 7 ) {
			const int hbSlot = p->SlotForWeapon( "weapon_hyperblaster" );
			if ( hbSlot >= 0 && hbSlot < MAX_WEAPONS && !( p->inventory.weapons & ( 1 << hbSlot ) ) ) {
				const int ammoIdx = rvWeapon::GetAmmoIndexForName( "ammo_hyperblaster" );
				const int before = ( ammoIdx >= 0 && ammoIdx < MAX_AMMOTYPES ) ? p->inventory.ammo[ ammoIdx ] : 0;
				p->GiveItem( "weapon_hyperblaster" );
				if ( ammoIdx >= 0 && ammoIdx < MAX_AMMOTYPES ) {
					p->inventory.ammo[ ammoIdx ] = Min( p->inventory.ammo[ ammoIdx ], Max( before, 40 ) );
				}
			}
		} else if ( roundNumber >= 3 ) {
			const int sgSlot = p->SlotForWeapon( "weapon_shotgun" );
			if ( sgSlot >= 0 && sgSlot < MAX_WEAPONS && !( p->inventory.weapons & ( 1 << sgSlot ) ) ) {
				const int ammoIdx = rvWeapon::GetAmmoIndexForName( "ammo_shotgun" );
				const int before = ( ammoIdx >= 0 && ammoIdx < MAX_AMMOTYPES ) ? p->inventory.ammo[ ammoIdx ] : 0;
				p->GiveItem( "weapon_shotgun" );
				if ( ammoIdx >= 0 && ammoIdx < MAX_AMMOTYPES ) {
					p->inventory.ammo[ ammoIdx ] = Min( p->inventory.ammo[ ammoIdx ], Max( before, 12 ) );
				}
			}
		}
	}
}

/*
================
rvHordeGameState::RegenerateBoss

After a 3-second combat damage lull, active bosses slowly knit themselves back
together (MMREX regenerate_bosses) so passive hit-and-run stalling cannot wear
a boss down without sustained pressure.
================
*/
void rvHordeGameState::RegenerateBoss( void ) {
	if ( !g_hordeBossRegen.GetBool() || TestTargetActive() ) {
		return;
	}
	if ( gameLocal.time - lastBossRegenTime < 1000 || gameLocal.time - bossLastDamagedTime < 3000 ) {
		return;
	}
	lastBossRegenTime = gameLocal.time;
	const int difficulty = HordeDifficulty();
	for ( int i = 0; i < monsters.Num(); i++ ) {
		const hordeMonster_t &rec = monsters[ i ];
		if ( rec.boss < 0 || rec.boss >= horde::NUM_BOSS_PROFILES ) {
			continue;
		}
		idAI *boss = rec.Monster();
		if ( boss == NULL || boss->health <= 0 || boss->aifl.dead || boss->health >= rec.maxHealth ) {
			continue;
		}
		const float rate = horde::BossRegenRate( 0.0020f, 0.00025f, 0.0008f, 0.0065f,
			roundNumber, horde::bossProfiles[ rec.boss ].unlockWave, difficulty );
		if ( rate <= 0.0f ) {
			continue;
		}
		const int healed = Max( 1, int( float( rec.maxHealth ) * rate + 0.5f ) );
		boss->health = Min( rec.maxHealth, boss->health + healed );
	}
}

/*
================
rvHordeGameState::RegisterMagnetDrop / UpdateRewardMagnets

Gently pulls newly dropped Horde supplies and Gauntlet armor shards toward the
nearest unobstructed living fighter for 5 seconds so close-quarters loot hops
cleanly over corpses and steps without forcing awkward scavenging (after MMREX).
================
*/
void rvHordeGameState::RegisterMagnetDrop( idEntity *ent ) {
	if ( ent == NULL || !g_hordeRewardMagnet.GetBool() ) {
		return;
	}
	hordeDropMagnet_t entry;
	entry.spawnId = gameLocal.GetSpawnId( ent );
	entry.expireTime = gameLocal.time + 5000;
	entry.kind = DROP_GENERIC;
	entry.ammoIdx = -1;
	entry.ammoName[ 0 ] = '\0';

	const char *cls = ent->spawnArgs.GetString( "classname", "" );
	if ( idStr::FindText( cls, "item_health_mega", false ) == 0 || idStr::FindText( cls, "item_health_shard", false ) == 0 ) {
		entry.kind = DROP_HEALTH_MEGA;
	} else if ( idStr::FindText( cls, "item_health", false ) == 0 ) {
		entry.kind = DROP_HEALTH;
	} else if ( idStr::FindText( cls, "item_armor", false ) == 0 ) {
		entry.kind = DROP_ARMOR;
	} else if ( idStr::FindText( cls, "ammo_", false ) == 0 ) {
		const idKeyValue *kv = ent->spawnArgs.MatchPrefix( "inv_ammo_", NULL );
		if ( kv != NULL ) {
			const char *ammoName = kv->GetKey().c_str() + 4;	// strip "inv_"
			const int ammoIdx = rvWeapon::GetAmmoIndexForName( ammoName );
			if ( ammoIdx >= 0 && ammoIdx < MAX_AMMOTYPES ) {
				entry.kind = DROP_AMMO;
				entry.ammoIdx = ammoIdx;
				idStr::Copynz( entry.ammoName, ammoName, sizeof( entry.ammoName ) );
			}
		}
	}

	if ( magnetDropCount < HORDE_MAX_MAGNET_DROPS ) {
		magnetDrops[ magnetDropCount++ ] = entry;
	} else {
		// Evict oldest entry (slot 0) to bound active tracking strictly
		memmove( &magnetDrops[ 0 ], &magnetDrops[ 1 ], sizeof( hordeDropMagnet_t ) * ( HORDE_MAX_MAGNET_DROPS - 1 ) );
		magnetDrops[ HORDE_MAX_MAGNET_DROPS - 1 ] = entry;
	}
}

bool rvHordeGameState::PlayerCanUseDrop( idPlayer *p, const hordeDropMagnet_t &drop ) {
	if ( p == NULL ) {
		return false;
	}
	switch ( drop.kind ) {
	case DROP_HEALTH_MEGA:
		return p->health < p->inventory.maxHealth * 2;
	case DROP_HEALTH:
		return p->health < p->inventory.maxHealth;
	case DROP_ARMOR: {
		if ( p->PowerUpActive( POWERUP_SCOUT ) ) {
			return false;
		}
		const int cap = p->PowerUpActive( POWERUP_GUARD ) ? p->inventory.maxarmor : ( p->inventory.maxarmor * 2 );
		return p->inventory.armor < cap;
	}
	case DROP_AMMO: {
		if ( drop.ammoIdx >= 0 && drop.ammoIdx < MAX_AMMOTYPES ) {
			const int maxAmmo = p->inventory.MaxAmmoForAmmoClass( p, drop.ammoName );
			if ( maxAmmo > 0 ) {
				return p->inventory.ammo[ drop.ammoIdx ] < maxAmmo;
			}
		}
		return true;
	}
	default:
		return true;
	}
}

void rvHordeGameState::UpdateRewardMagnets( void ) {
	if ( magnetDropCount <= 0 ) {
		return;
	}
	if ( !g_hordeRewardMagnet.GetBool() ) {
		magnetDropCount = 0;
		return;
	}
	const float dt = MS2SEC( gameLocal.msec );
	if ( dt <= 0.0f ) {
		return;
	}
	for ( int i = magnetDropCount - 1; i >= 0; i-- ) {
		if ( gameLocal.time >= magnetDrops[ i ].expireTime ) {
			magnetDrops[ i ] = magnetDrops[ --magnetDropCount ];
			continue;
		}
		idEntityPtr<idEntity> ptr;
		if ( !ptr.SetSpawnId( magnetDrops[ i ].spawnId ) ) {
			magnetDrops[ i ] = magnetDrops[ --magnetDropCount ];
			continue;
		}
		idEntity *item = ptr.GetEntity();
		if ( item == NULL || item->IsHidden() || item->GetPhysics() == NULL || item->GetPhysics()->GetContents() == 0 ) {
			magnetDrops[ i ] = magnetDrops[ --magnetDropCount ];
			continue;
		}
		const hordeDropMagnet_t &drop = magnetDrops[ i ];
		const idVec3 itemPos = item->GetPhysics()->GetOrigin();
		idPlayer *best = NULL;
		float bestDistSqr = Square( 360.0f );
		idVec3 bestTarget = vec3_origin;
		for ( int c = 0; c < gameLocal.numClients; c++ ) {
			idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
			if ( p == NULL || p->GetPhysics() == NULL ) {
				continue;
			}
			const idVec3 target = p->GetPhysics()->GetOrigin() + idVec3( 0.0f, 0.0f, 32.0f );
			const float distSqr = ( target - itemPos ).LengthSqr();
			if ( distSqr >= bestDistSqr ) {
				continue;
			}
			if ( !PlayerCanUseDrop( p, drop ) ) {
				continue;
			}
			trace_t tr;
			gameLocal.TracePoint( item, tr, itemPos + idVec3( 0.0f, 0.0f, 8.0f ), target, MASK_SOLID, item );
			if ( tr.fraction < 1.0f ) {
				continue;
			}
			bestDistSqr = distSqr;
			best = p;
			bestTarget = target;
		}
		if ( best == NULL || bestDistSqr <= Square( 48.0f ) ) {
			continue;
		}
		idVec3 dir = bestTarget - itemPos;
		if ( dir.Normalize() < 1e-4f ) {
			continue;
		}
		idPhysics *phys = item->GetPhysics();
		idVec3 vel = phys->GetLinearVelocity();
		vel += dir * ( 680.0f * dt );
		if ( phys->HasGroundContacts() && bestDistSqr > Square( 56.0f ) && vel.z < 95.0f ) {
			vel.z = 95.0f;
		}
		const float speed = vel.Length();
		if ( speed > 260.0f ) {
			vel *= ( 260.0f / speed );
		}
		phys->SetLinearVelocity( vel );
		item->BecomeActive( TH_PHYSICS );
	}
}

/*
================
rvHordeGameState::RecoverStalls

A monster that has not moved for g_hordeStallTime and that no fighter can see
is moved to a fresh spawn, so a wave can never be held hostage by a monster
wedged out of reach. So is a stranded one, which has found no fighter it can
see or get to for HORDE_STRANDED_HIDDEN retarget checks while out of sight,
or HORDE_STRANDED_ANYWHERE in sight: it goes where it can reach a fighter.
An escalating wave-level no-damage watchdog catches stragglers even when they
keep pacing back and forth without making contact.
================
*/
void rvHordeGameState::RecoverStalls( void ) {
	const int stallMsec = Max( 1000, SEC2MS( g_hordeStallTime.GetInteger() ) );
	auto anyFighterSees = []( idAI *m ) -> bool {
		if ( !gameLocal.InPlayerPVS( m ) ) {
			return false;
		}
		for ( int c = 0; c < gameLocal.numClients; c++ ) {
			idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
			if ( p != NULL && p->CanSee( m, false ) ) {
				return true;
			}
		}
		return false;
	};
	for ( int i = 0; i < monsters.Num(); i++ ) {
		hordeMonster_t &record = monsters[ i ];
		idAI *monster = record.Monster();
		if ( monster == NULL || monster->health <= 0 || monster->aas == NULL || monster->aas->GetSettings() == NULL ) {
			continue;
		}
		const bool stalled = gameLocal.time - record.lastProgressTime >= stallMsec;
		const bool stranded = record.strandedTicks >= HORDE_STRANDED_HIDDEN;
		if ( !stalled && !stranded ) {
			continue;
		}
		// at most one attempt, and one round of line-of-sight traces, every 2 s
		if ( record.lastRecoveryAttemptTime != 0 && gameLocal.time - record.lastRecoveryAttemptTime < 2000 ) {
			continue;
		}
		record.lastRecoveryAttemptTime = gameLocal.time;
		if ( anyFighterSees( monster ) && record.strandedTicks < HORDE_STRANDED_ANYWHERE ) {
			continue;
		}
		idVec3 origin;
		idAngles angles;
		const char *cls = monster->spawnArgs.GetString( "classname", NULL );
		const char *bossId = ( record.boss >= 0 && record.boss < horde::NUM_BOSS_PROFILES ) ? horde::bossProfiles[ record.boss ].id : NULL;
		if ( FindReachingSpawnPoint( monster->aas, monster->move.moveType == MOVETYPE_FLY, origin, angles,
				record.boss >= 0, stranded, NULL, cls, bossId, NULL, NULL, true ) &&
				monster->HordeTeleportTo( origin, angles ) ) {
			const idVec3 landedOrigin = monster->GetPhysics()->GetOrigin();
			PlayArrivalEffect( landedOrigin );
			record.spawnSpot = -1;
			record.linkEntrySet = false;
			record.linkIndex = -1;
			record.linkSetTime = 0;
			record.ringSlot = -1;
			record.lastRetargetTime = 0;
			record.lastProgressOrigin = landedOrigin;
			record.lastProgressTime = gameLocal.time;
			record.strandedTicks = 0;
			record.unreachMask = 0u;
			stallRecoveries++;
			gameLocal.DPrintf( "Horde: moved %s %s\n", stranded ? "stranded" : "stalled", monster->GetName() );
		}
	}

	// Escalating wave-level watchdog when spawning is finished and no monster
	// has taken damage for g_hordeStallTime.
	if ( !waveSpawning && monstersAlive > 0 && !TestTargetActive() && gameLocal.time - lastDamageTime >= stallMsec ) {
		lastDamageTime = gameLocal.time - stallMsec / 2;
		if ( waveStallStage == 0 ) {
			// Stage 1: refresh every living monster's target awareness and clear unreach penalties
			for ( int i = 0; i < monsters.Num(); i++ ) {
				hordeMonster_t &record = monsters[ i ];
				idAI *monster = record.Monster();
				if ( monster == NULL || monster->health <= 0 || monster->aifl.dead ) {
					continue;
				}
				record.unreachMask = 0u;
				record.lastRetargetTime = 0;
				monster->HordeTrackEnemy();
			}
			waveStallStage = 1;
			gameLocal.DPrintf( "Horde: wave stall watchdog stage 1 (retargeted %d monsters)\n", monstersAlive );
		} else {
			// Stage 2+: relocate out-of-sight stragglers (or all at stage 3+) to a fresh reaching spawn
			for ( int i = 0; i < monsters.Num(); i++ ) {
				hordeMonster_t &record = monsters[ i ];
				idAI *monster = record.Monster();
				if ( monster == NULL || monster->health <= 0 || monster->aifl.dead || monster->aas == NULL || monster->aas->GetSettings() == NULL ) {
					continue;
				}
				if ( anyFighterSees( monster ) && waveStallStage < 3 ) {
					continue;
				}
				idVec3 origin;
				idAngles angles;
				const char *cls = monster->spawnArgs.GetString( "classname", NULL );
				const char *bossId = ( record.boss >= 0 && record.boss < horde::NUM_BOSS_PROFILES ) ? horde::bossProfiles[ record.boss ].id : NULL;
				if ( FindReachingSpawnPoint( monster->aas, monster->move.moveType == MOVETYPE_FLY, origin, angles,
						record.boss >= 0, true, NULL, cls, bossId, NULL, NULL, true ) &&
						monster->HordeTeleportTo( origin, angles ) ) {
					const idVec3 landedOrigin = monster->GetPhysics()->GetOrigin();
					PlayArrivalEffect( landedOrigin );
					record.spawnSpot = -1;
					record.linkEntrySet = false;
					record.linkIndex = -1;
					record.linkSetTime = 0;
					record.ringSlot = -1;
					record.lastRetargetTime = 0;
					record.lastProgressOrigin = landedOrigin;
					record.lastProgressTime = gameLocal.time;
					record.strandedTicks = 0;
					record.unreachMask = 0u;
					stallRecoveries++;
				}
			}
			waveStallStage++;
			gameLocal.DPrintf( "Horde: wave stall watchdog stage %d\n", waveStallStage );
		}
	}
}

/*
================
rvHordeGameState::RemoveMonsters
================
*/
void rvHordeGameState::RemoveMonsters( bool everything ) {
	for ( int i = monsters.Num() - 1; i >= 0; i-- ) {
		idAI *monster = monsters[ i ].Monster();
		const bool corpse = monster == NULL || monster->health <= 0;
		if ( !everything && !corpse ) {
			continue;
		}
		if ( monster != NULL ) {
			monster->PostEventMS( &EV_Remove, 0 );
		}
		RemoveMonsterAt( i );
	}
	// Also sweep untracked auxiliary/split Strogg (e.g. Failed Transfer torso/legs)
	// so split fragments never linger across wave transitions or run resets.
	for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
		if ( !ent->IsType( idAI::GetClassType() ) ) {
			continue;
		}
		idAI *ai = static_cast< idAI * >( ent );
		if ( ai->team != HORDE_MONSTER_TEAM ) {
			continue;
		}
		if ( FindRecord( ai ) != NULL ) {
			continue;
		}
		// RemoveMonsters only runs on wave transitions (ResetRound) or full
		// resets, so any untracked Horde AI (e.g. a living split torso) should
		// never carry over into countdown or the next wave.
		ai->PostEventMS( &EV_Remove, 0 );
	}
	if ( everything ) {
		monstersAlive = 0;
	}
}

/*
================
rvHordeGameState::KillAllMonsters
================
*/
void rvHordeGameState::KillAllMonsters( void ) {
	if ( gameLocal.isClient ) {
		return;
	}
	horde::ForfeitBudget( plan );
	bossPending = false;
	waveSpawning = false;
	// a benchmark wants to know why monsters never reached its target
	if ( g_hordeTestTarget.GetBool() ) {
		for ( int i = 0; i < monsters.Num(); i++ ) {
			const hordeMonster_t &record = monsters[ i ];
			idAI *monster = record.Monster();
			if ( monster == NULL || monster->health <= 0 || record.firstHitTime != 0 ) {
				continue;
			}
			const idStr line = monster->HordeDebugLine();
			// what blocks its sight of its target, if anything
			idEntity *target = monster->GetEnemy();
			idStr sight = "-";
			if ( target != NULL ) {
				trace_t tr;
				const idVec3 to = target->IsType( idActor::GetClassType() ) ? static_cast< idActor * >( target )->GetEyePosition() : target->GetPhysics()->GetOrigin();
				gameLocal.TracePoint( monster, tr, monster->GetEyePosition(), to, MASK_OPAQUE, monster );
				idEntity *hit = tr.fraction < 1.0f ? gameLocal.GetTraceEntity( tr ) : NULL;
				sight = va( "cansee=%d hidden=%d frac=%.2f hit=%s eye_dz=%d", monster->CanSee( target, false ) ? 1 : 0, target->IsHidden() ? 1 : 0,
					tr.fraction, hit != NULL ? hit->GetClassname() : "-", (int)( to.z - monster->GetEyePosition().z ) );
			}
			gameLocal.Printf( "HORDE_UNENGAGED age=%d target_dist=%d stranded=%d nudges=%d %s %s\n", gameLocal.time - record.spawnTime,
				(int)( monster->GetPhysics()->GetOrigin() - testSpot ).Length(), record.strandedTicks, record.nudgeCount, sight.c_str(), line.c_str() );
		}
	}
	for ( int i = 0; i < monsters.Num(); i++ ) {
		idAI *monster = monsters[ i ].Monster();
		if ( monster != NULL && monster->health > 0 ) {
			monster->health = 0;
			monster->Killed( gameLocal.world, gameLocal.world, 0, vec3_origin, INVALID_JOINT );
		}
	}
}

/*
================
rvHordeGameState::MonsterHurtFighter
================
*/
void rvHordeGameState::MonsterHurtFighter( idAI *monster, idPlayer *victim, int damage ) {
	hordeMonster_t *record = FindRecord( monster );
	if ( record == NULL || victim == NULL || damage <= 0 ) {
		return;
	}
	lastDamageTime = gameLocal.time;
	waveStallStage = 0;
	if ( victim->entityNumber >= 0 && victim->entityNumber < MAX_CLIENTS ) {
		fighterCrowd[ victim->entityNumber ].lastHurtTime = gameLocal.time;
		horde::UnreachMaskClear( record->unreachMask, victim->entityNumber );
	}
	if ( record->warmup || record->auxiliary ) {
		return;
	}
	if ( record->firstHitTime == 0 ) {
		record->firstHitTime = Max( 1, gameLocal.time );
		engagedThisWave++;
		engageMsecSum += gameLocal.time - record->spawnTime;
	}
	fighterHits++;
	fighterDamage += damage;
	gameLocal.DPrintf( "Horde: %s hurt %s for %d\n", monster->spawnArgs.GetString( "classname" ), victim->GetName(), damage );
	attackerKinds |= record->boss >= 0 ? 0x80000000u : 1u << idMath::ClampInt( 0, 30, record->type );
}

/*
================
rvHordeGameState::MonsterDamaged
================
*/
void rvHordeGameState::MonsterDamaged( idAI *monster, idEntity *attacker, int damage, const char *damageDefName ) {
	if ( monster == NULL ) {
		return;
	}
	lastDamageTime = gameLocal.time;
	waveStallStage = 0;
	if ( damage > 0 && attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) {
		monster->SetHordeLastAttacker( attacker );
	}
	hordeMonster_t *rec = FindRecord( monster );
	if ( rec != NULL ) {
		rec->lastDamageWasGauntlet = ( damageDefName != NULL && idStr::FindText( damageDefName, "gauntlet", false ) >= 0 );
		if ( rec->boss >= 0 && damage > 0 ) {
			bossLastDamagedTime = gameLocal.time;
			bossDamageTotal += uint64_t( damage );
			if ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) &&
				attacker->entityNumber >= 0 && attacker->entityNumber < MAX_CLIENTS ) {
				const idPlayer *p = static_cast< const idPlayer * >( attacker );
				if ( !p->wantSpectate ) {
					bossDamageByClient[ attacker->entityNumber ] += uint64_t( damage );
				}
			}
		}
	}
	// Record pack-threat call-for-help when a fighter inflicts meaningful damage
	// (or hits a champion/boss) so nearby monsters weigh rallying onto that threat.
	if ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) &&
		attacker->entityNumber >= 0 && attacker->entityNumber < MAX_CLIENTS ) {
		if ( damage >= 15 || ( rec != NULL && ( rec->boss >= 0 || rec->champion || rec->swarmRole == horde::SWARM_ROLE_HEAVY ) ) ) {
			fighterCrowd[ attacker->entityNumber ].packThreatTime = gameLocal.time;
			fighterCrowd[ attacker->entityNumber ].packThreatOrigin = monster->GetPhysics()->GetOrigin();
		}
	}
	if ( !g_hordeDebugDamage.GetBool() ) {
		return;
	}
	gameLocal.Printf( "HORDE_DAMAGE %d %s (%s) took %d from %s (%s) via %s, health %d\n", gameLocal.time, monster->GetName(),
		monster->spawnArgs.GetString( "classname" ), damage, attacker != NULL ? attacker->GetName() : "-",
		attacker != NULL ? attacker->GetClassname() : "-", damageDefName != NULL ? damageDefName : "-", monster->health );
}

/*
================
rvHordeGameState::GetAttackerKinds
================
*/
int rvHordeGameState::GetAttackerKinds( void ) const {
	int kinds = 0;
	for ( unsigned int bits = attackerKinds; bits != 0; bits &= bits - 1 ) {
		kinds++;
	}
	return kinds;
}

/*
================
rvHordeGameState::MonsterKilled
================
*/
void rvHordeGameState::MonsterKilled( idAI *monster, idEntity *attacker ) {
	if ( gameLocal.isClient || monster == NULL ) {
		return;
	}
	hordeMonster_t *record = FindRecord( monster );
	if ( record == NULL || record->deathTime != 0 ) {
		return;
	}
	record->deathTime = gameLocal.time;
	lastDamageTime = gameLocal.time;
	waveStallStage = 0;
	// a monster killed straight after it arrived warms its spawn spot (MMREX's heat)
	if ( record->spawnSpot >= 0 && record->spawnSpot < HORDE_MAX_SPOTS && gameLocal.time - record->spawnTime < HORDE_HEAT_MSEC ) {
		spotHeat[ record->spawnSpot ] = Min( HORDE_HEAT_MAX, SpotHeat( record->spawnSpot ) + 1.0f );
	}
	if ( record->warmup || record->auxiliary ) {
		return;
	}

	idPlayer *killer = ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) ? static_cast< idPlayer * >( attacker ) : NULL;
	gameLocal.DPrintf( "Horde: %s killed by %s\n", monster->GetName(), attacker != NULL ? attacker->GetName() : "nothing" );
	int momentum = 0;
	if ( killer != NULL && !killer->wantSpectate ) {
		const int k = killer->entityNumber;
		if ( k >= 0 && k < MAX_CLIENTS ) {
			waveKills[ k ]++;
			if ( !killer->spectating && killer->health > 0 ) {
				const int step = Max( 1, g_hordeStreakStep.GetInteger() );
				const int maxTier = g_hordeStreakMaxTier.GetInteger();
				const int prevTier = horde::PerformanceTier( killStreak[ k ], step, maxTier );
				killStreak[ k ]++;
				momentum = horde::PerformanceTier( killStreak[ k ], step, maxTier );
				streakStep = step;
				momentumTier[ k ] = momentum;
				streakProgress[ k ] = ( maxTier <= 0 ) ? 0 : ( momentum < maxTier ? ( killStreak[ k ] % step ) : step );
				if ( momentum > prevTier && g_hordeMomentumMessages.GetBool() ) {
					gameLocal.mpGame.CenterPrint( k, "#str_41456", idMultiplayerGame::CPARM_INT, momentum );
					gameLocal.mpGame.AnnounceNumbered( k, AS_HORDE_MOMENTUM, momentum );
				}
			}
		}
		const int basePoints = record->boss >= 0 ? 10 : ( record->champion ? 3 : 1 );
		const int bonusPoints = horde::MomentumScoreBonus( momentum, g_hordeStreakScoreBonus.GetInteger() );
		const int killScore = basePoints + bonusPoints;
		gameLocal.mpGame.AddPlayerScore( killer, killScore );
		rvScorePlums::ServerSend( killer, monster->GetPhysics()->GetAbsBounds().GetCenter(), killScore );
	}
	if ( record->boss >= 0 ) {
		bossHealth = 0;
		bossMaxHealth = 0;
		bool earnedExtraLife = false;
		if ( killer != NULL && !killer->wantSpectate && killer->entityNumber >= 0 && killer->entityNumber < MAX_CLIENTS ) {
			const int k = killer->entityNumber;
			if ( horde::BossDamageEarnsLife( bossDamageTotal, bossDamageByClient[ k ] ) ) {
				lives[ k ]++;
				earnedExtraLife = true;
				if ( IsEliminated( k ) ) {
					SetEliminated( k, false );
					eliminatedAtTime[ k ] = 0;
					pendingRallyLoadout[ k ] = true;
					if ( killer->spectating ) {
						killer->ServerSpectate( false );
					} else if ( killer->health <= 0 ) {
						killer->forceRespawn = true;
					}
				}
			}
		}
		bossDamageTotal = 0;
		memset( bossDamageByClient, 0, sizeof( bossDamageByClient ) );
		if ( earnedExtraLife && killer != NULL ) {
			gameLocal.mpGame.CenterPrint( -1, "#str_41469", idMultiplayerGame::CPARM_CLIENT, killer->entityNumber );
		} else {
			gameLocal.mpGame.CenterPrint( -1, "#str_41415" );
		}
		gameLocal.mpGame.AnnounceTo( -1, AS_HORDE_BOSS_DEFEATED );	// openQ4
		if ( earnedExtraLife && killer != NULL ) {
			gameLocal.mpGame.AnnounceTo( killer->entityNumber, AS_HORDE_EXTRA_LIFE );
		}
	}

	DropReward( monster, *record, momentum );
	if ( g_hordeGauntletShards.GetBool() && killer != NULL && record->lastDamageWasGauntlet ) {
		DropGauntletShards( monster, *record );
	}

	// Kills earn an eliminated fighter back only while someone is actually
	// eliminated and rallies remain this wave. Champions count double; defeating
	// a boss completes the active rally immediately.
	const int maxRallies = g_hordeRalliesPerWave.GetInteger();
	const int rallyNeeded = EffectiveRallyTarget();
	if ( record->counted && rallyNeeded > 0 && ralliesThisWave < maxRallies && HasEliminatedFighter() ) {
		if ( record->boss >= 0 ) {
			killsTowardRally = Max( killsTowardRally, rallyNeeded );
		} else {
			killsTowardRally += horde::RallyKillCredit( record->champion );
		}
		Rally();
	}
}

/*
================
rvHordeGameState::Rally

Brings back the longest-waiting eliminated fighter (preferring fighters who
have not yet been rallied this wave) once the scaled kill target is met.
Respawning beside the squad and applying comeback health/protection/backup kit
happen when the player's body enters the world (SelectRespawnPoint +
ApplyPendingRallyLoadouts).
================
*/
void rvHordeGameState::Rally( void ) {
	const int needed = EffectiveRallyTarget();
	const int maxRallies = g_hordeRalliesPerWave.GetInteger();
	if ( !horde::RallyReady( killsTowardRally, needed, ralliesThisWave, maxRallies ) ||
		roundState != RS_ACTIVE || gameLocal.numClients <= 0 ) {
		return;
	}
	const int start = ( rallyCursor >= 0 ) ? ( rallyCursor % gameLocal.numClients ) : 0;
	int best = -1;
	int bestRalliedCount = 0x7fffffff;
	int bestElimTime = 0x7fffffff;
	for ( int step = 0; step < gameLocal.numClients; step++ ) {
		const int i = ( start + step ) % gameLocal.numClients;
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) || !IsEliminated( i ) ) {
			continue;
		}
		const idPlayer *p = static_cast< const idPlayer * >( ent );
		if ( p->wantSpectate ) {
			continue;
		}
		const int rCount = ralliedCountThisWave[ i ];
		const int eTime = eliminatedAtTime[ i ];
		if ( best < 0 || rCount < bestRalliedCount || ( rCount == bestRalliedCount && eTime < bestElimTime ) ) {
			best = i;
			bestRalliedCount = rCount;
			bestElimTime = eTime;
		}
	}
	if ( best < 0 ) {
		return;
	}
	idPlayer *p = static_cast< idPlayer * >( gameLocal.entities[ best ] );
	SetEliminated( best, false );
	eliminatedAtTime[ best ] = 0;
	lives[ best ] = 1;
	ralliedCountThisWave[ best ]++;
	pendingRallyLoadout[ best ] = true;
	p->ServerSpectate( false );
	const float protectSec = Max( 0.0f, g_hordeRallyProtection.GetFloat() );
	rallyProtectEndTime[ best ] = protectSec > 0.0f ? ( gameLocal.time + SEC2MS( protectSec ) ) : 0;
	killsTowardRally = 0;
	ralliesThisWave++;
	rallyCursor = ( best + 1 ) % gameLocal.numClients;
	gameLocal.mpGame.CenterPrint( -1, "#str_41418", idMultiplayerGame::CPARM_CLIENT, best );
	gameLocal.mpGame.AnnounceTo( best, AS_HORDE_BACK_IN_FIGHT );	// openQ4
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		if ( i != best && gameLocal.entities[ i ] != NULL && gameLocal.entities[ i ]->IsType( idPlayer::GetClassType() ) ) {
			gameLocal.mpGame.AnnounceTo( i, AS_HORDE_TEAMMATE_RALLIED );
		}
	}
}

/*
================
rvHordeGameState::DropReward

Profiled drops after MMREX: each monster type favors ammo/supplies matching its
own weapon and role, filtered against weapons actually present on the map or
carried by living fighters, with momentum upgrades and gentle reward magnetism.
================
*/
void rvHordeGameState::DropReward( idAI *monster, const hordeMonster_t &record, int momentumTier ) {
	if ( gameLocal.mpGame.IsInstagib() ) {
		return;
	}
	const uint32_t ammoMask = LiveAmmoMask();
	const bool allowHealth = !gameLocal.mpGame.HasModifier( MPMOD_VAMPIRIC );
	const bool allowPowerups = !gameLocal.mpGame.PickupInhibited( "powerup_quad_damage" );
	horde::dropItem_t item = horde::DROP_NONE;
	if ( record.boss >= 0 ) {
		const float powerupChance = allowPowerups ? g_hordeBossPowerupChance.GetFloat() : 0.0f;
		item = horde::PickBossDrop( rng, powerupChance, ammoMask, allowHealth );
	} else if ( record.champion ) {
		item = horde::PickChampionDrop( momentumTier, rng, g_hordeChampionDropChance.GetFloat(),
			g_hordeStreakDropBonus.GetFloat(), g_hordeStreakUpgradeChance.GetFloat(), ammoMask, allowHealth );
	} else {
		item = horde::PickRegularDrop( settings, record.type, roundNumber, momentumTier, rng,
			g_hordeDropChance.GetFloat(), g_hordeDropProfileBias.GetFloat(),
			g_hordeStreakDropBonus.GetFloat(), g_hordeStreakUpgradeChance.GetFloat(), ammoMask, allowHealth );
	}
	const char *classname = horde::DropClassname( item );
	if ( classname == NULL || gameLocal.mpGame.PickupInhibited( classname ) ||
		gameLocal.FindEntityDefDict( classname, false ) == NULL ) {
		return;
	}
	idDict args;
	args.Set( "classname", classname );
	args.Set( "dropped", "1" );
	args.Set( "no_respawn", "1" );
	args.SetVector( "origin", monster->GetPhysics()->GetAbsBounds().GetCenter() );
	args.SetFloat( "angle", 360.0f * rng.Float() );
	idEntity *ent = NULL;
	if ( gameLocal.SpawnEntityDef( args, &ent ) && ent != NULL ) {
		if ( ent->GetPhysics() != NULL ) {
			const float angle = rng.Float() * idMath::TWO_PI;
			const float hSpeed = 75.0f + rng.Float() * 80.0f;
			const float vSpeed = 190.0f + rng.Float() * 70.0f;
			ent->GetPhysics()->SetLinearVelocity( idVec3( idMath::Cos( angle ) * hSpeed, idMath::Sin( angle ) * hSpeed, vSpeed ) );
		}
		ent->PostEventMS( &EV_Remove, HORDE_DROP_REMOVE_MSEC );
		RegisterMagnetDrop( ent );
	}
}

/*
================
rvHordeGameState::DropGauntletShards

Finishing a monster with the Gauntlet scatters 2-6 armor shards scaled by the
monster's director point cost (independent of its normal reward drop, after
MMREX's Chainfist armor shards).
================
*/
void rvHordeGameState::DropGauntletShards( idAI *monster, const hordeMonster_t &record ) {
	const char *shardClass = horde::DropClassname( horde::DROP_ARMOR_SHARD );
	if ( shardClass == NULL || gameLocal.mpGame.PickupInhibited( shardClass ) ||
		gameLocal.FindEntityDefDict( shardClass, false ) == NULL ) {
		return;
	}
	int cost = 1;
	if ( record.boss >= 0 && record.boss < horde::NUM_BOSS_PROFILES ) {
		cost = horde::bossProfiles[ record.boss ].cost;
	} else if ( record.type >= 0 && record.type < horde::NUM_MONSTER_TYPES ) {
		cost = horde::monsterTypes[ record.type ].cost;
	}
	const int shardCount = horde::GauntletShardCount( cost );
	const idVec3 center = monster->GetPhysics()->GetAbsBounds().GetCenter();
	for ( int s = 0; s < shardCount; s++ ) {
		idDict args;
		args.Set( "classname", shardClass );
		args.Set( "dropped", "1" );
		args.Set( "no_respawn", "1" );
		args.SetVector( "origin", center );
		args.SetFloat( "angle", 360.0f * rng.Float() );
		idEntity *ent = NULL;
		if ( gameLocal.SpawnEntityDef( args, &ent ) && ent != NULL ) {
			if ( ent->GetPhysics() != NULL ) {
				const float angle = rng.Float() * idMath::TWO_PI;
				const float hSpeed = 70.0f + rng.Float() * 90.0f;
				const float vSpeed = 200.0f + rng.Float() * 90.0f;
				ent->GetPhysics()->SetLinearVelocity( idVec3( idMath::Cos( angle ) * hSpeed, idMath::Sin( angle ) * hSpeed, vSpeed ) );
			}
			ent->PostEventMS( &EV_Remove, HORDE_DROP_REMOVE_MSEC );
			RegisterMagnetDrop( ent );
		}
	}
}

/*
================
rvHordeGameState::PlayerDeath

A death costs a life; the last one eliminates the fighter until a rally or
the next wave.
================
*/
void rvHordeGameState::PlayerDeath( idPlayer* dead, idPlayer* killer ) {
	if ( dead == NULL || gameLocal.isClient ) {
		return;
	}
	if ( currentState != GAMEON || roundState != RS_ACTIVE ) {
		return;
	}
	const int i = dead->entityNumber;
	if ( i < 0 || i >= MAX_CLIENTS ) {
		return;
	}
	waveDeaths[ i ]++;
	killStreak[ i ] = 0;
	momentumTier[ i ] = 0;
	streakProgress[ i ] = 0;
	rallyProtectEndTime[ i ] = 0;
	pendingRallyLoadout[ i ] = false;
	lives[ i ] = Max( 0, lives[ i ] - 1 );
	if ( lives[ i ] > 0 ) {
		gameLocal.mpGame.CenterPrint( i, "#str_41417", idMultiplayerGame::CPARM_INT, lives[ i ] );
		if ( lives[ i ] == 1 ) {
			gameLocal.mpGame.AnnounceTo( i, AS_HORDE_LAST_LIFE );	// openQ4
		}
		return;
	}
	const bool hadEliminated = HasEliminatedFighter();
	SetEliminated( i, true );
	eliminatedAtTime[ i ] = gameLocal.time;
	if ( !hadEliminated ) {
		killsTowardRally = 0;
	}
	lastElimRemindTime[ i ] = gameLocal.time;
	gameLocal.mpGame.CenterPrint( i, "#str_41416" );
	gameLocal.mpGame.AnnounceTo( i, AS_HORDE_OUT_UNTIL_NEXT );	// openQ4

	// the last fighter standing hears about it
	if ( CountLiveTeamPlayers( TEAM_MARINE ) == 1 ) {
		for ( int j = 0; j < gameLocal.numClients; j++ ) {
			idEntity *ent = gameLocal.entities[ j ];
			if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
				continue;
			}
			idPlayer *p = static_cast< idPlayer * >( ent );
			if ( PlayerIsAlive( p ) ) {
				gameLocal.mpGame.CenterPrint( j, "#str_41336" );
				gameLocal.mpGame.AnnounceTo( j, AS_MATCH_LAST_STANDING );
				break;
			}
		}
	}
}

/*
================
rvHordeGameState::AllowRespawn
================
*/
bool rvHordeGameState::AllowRespawn( idPlayer* player ) {
	if ( player == NULL ) {
		return false;
	}
	if ( currentState != GAMEON ) {
		return true;
	}
	return !IsEliminated( player->entityNumber );
}

/*
================
rvHordeGameState::ClientDisconnect
================
*/
void rvHordeGameState::ClientDisconnect( idPlayer* player ) {
	rvRoundGameState::ClientDisconnect( player );
	if ( player != NULL && player->entityNumber >= 0 && player->entityNumber < MAX_CLIENTS ) {
		const int c = player->entityNumber;
		lives[ c ] = 0;
		waveKills[ c ] = 0;
		waveDeaths[ c ] = 0;
		killStreak[ c ] = 0;
		momentumTier[ c ] = 0;
		streakProgress[ c ] = 0;
		bossDamageByClient[ c ] = 0;
		rallyProtectEndTime[ c ] = 0;
		lastElimRemindTime[ c ] = 0;
		eliminatedAtTime[ c ] = 0;
		ralliedCountThisWave[ c ] = 0;
		pendingRallyLoadout[ c ] = false;
	}
	if ( !HasEliminatedFighter() ) {
		killsTowardRally = 0;
	}
}

/*
================
rvHordeGameState::GameStateChanged

Client-side notices for the wave edges.
================
*/
void rvHordeGameState::GameStateChanged( void ) {
	rvHordeGameState *previous = static_cast< rvHordeGameState * >( previousGameState );
	idPlayer *localPlayer = gameLocal.GetLocalPlayer();

	rvGameState::GameStateChanged();

	if ( localPlayer == NULL || previous == NULL ) {
		return;
	}
	if ( roundState == previous->roundState && roundNumber == previous->roundNumber ) {
		return;
	}

	switch ( roundState ) {
		case RS_COUNTDOWN: {
			const int waves = gameLocal.serverInfo.GetInt( "si_hordeWaves" );
			localPlayer->GUIMainNotice( waves > 0 ?
				va( common->GetLocalizedString( "#str_41423" ), va( "%d", roundNumber ), va( "%d", waves ) ) :
				va( common->GetLocalizedString( "#str_41410" ), va( "%d", roundNumber ) ), true );
			// openQ4: "Wave" and its number, or the final wave of a finite run;
			// Quake 4's announcer says "Prepare to fight" as before
			const announcerSound_t number = idMultiplayerGame::AnnouncerNumber( roundNumber );
			const announcerSound_t waveCue = ( waves > 0 && roundNumber >= waves ) ? AS_HORDE_FINAL_WAVE :
				( number != AS_NUM_SOUNDS ? AS_HORDE_WAVE_WORD : AS_ROUND_PREPARE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_PREPARE_TO_FIGHT );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_ROUND_PREPARE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_WAVE_BEGINS_IN );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_BEGINS_IN );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_HORDE_WAVE_WORD );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_HORDE_FINAL_WAVE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_HORDE_WAVE_CLEARED );
			gameLocal.mpGame.RemoveAnnouncerSoundRange( AS_NUMBER_1, AS_NUMBER_20 );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_THREE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_TWO );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_ONE );
			gameLocal.mpGame.ScheduleAnnouncerSound( waveCue, gameLocal.time );
			if ( waveCue == AS_HORDE_WAVE_WORD ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( number, gameLocal.time );
			}
			const int remainingMsec = roundStateTime - gameLocal.time;
			if ( remainingMsec >= 7000 ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_WAVE_BEGINS_IN, roundStateTime - 5000 );
			} else if ( remainingMsec >= 6500 ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_BEGINS_IN, roundStateTime - 4900 );
			}
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_THREE, roundStateTime - 3000 );
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_TWO, roundStateTime - 2000 );
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_ONE, roundStateTime - 1000 );
			break;
		}
		case RS_ACTIVE: {
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_PREPARE_TO_FIGHT );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_ROUND_PREPARE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_WAVE_BEGINS_IN );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_BEGINS_IN );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_THREE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_TWO );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_ONE );
			// openQ4: match the wave-start banner text to the randomly picked
			// announcer callout (or keep stock "FIGHT!" when g_announcer == 0).
			static const struct {
				announcerSound_t	cue;
				const char *		banner;
			} hordeFightCalls[] = {
				{ AS_HORDE_FIGHT_INCOMING,			"#str_41470" },
				{ AS_HORDE_FIGHT_LOCK_AND_LOAD,		"#str_41471" },
				{ AS_HORDE_FIGHT_HERE_THEY_COME,	"#str_41472" },
				{ AS_HORDE_FIGHT_HOLD_THE_LINE,		"#str_41473" },
				{ AS_HORDE_FIGHT_WEAPONS_FREE,		"#str_41474" },
				{ AS_HORDE_FIGHT_STAND_YOUR_GROUND,	"#str_41475" },
				{ AS_HORDE_FIGHT_SURVIVE,			"#str_41476" },
				{ AS_HORDE_FIGHT_GIVE_THEM_HELL,	"#str_41477" },
			};
			const int numFightCalls = sizeof( hordeFightCalls ) / sizeof( hordeFightCalls[ 0 ] );
			if ( g_announcer.GetInteger() != 0 ) {
				static int lastFightPick = -1;
				int pick = gameLocal.random.RandomInt( numFightCalls );
				if ( numFightCalls > 1 && pick == lastFightPick ) {
					pick = ( pick + 1 + gameLocal.random.RandomInt( numFightCalls - 1 ) ) % numFightCalls;
				}
				lastFightPick = pick;
				localPlayer->GUIMainNotice( common->GetLocalizedString( hordeFightCalls[ pick ].banner ) );
				gameLocal.mpGame.ScheduleAnnouncerSound( hordeFightCalls[ pick ].cue, gameLocal.time );
			} else {
				localPlayer->GUIMainNotice( common->GetLocalizedString( "#str_41332" ) );
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_HORDE_FIGHT, gameLocal.time );
			}
			break;
		}
		case RS_COMPLETE: {
			// openQ4: a cleared wave is called; a lost wave ends the run, and the
			// match end calls the defeat (MultiplayerGame.cpp, the summary)
			if ( roundWinner == TEAM_MARINE ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_HORDE_WAVE_CLEARED, gameLocal.time );
			}
			break;
		}
		default:
			break;
	}
}

/*
================
rvHordeGameState::SendState
================
*/
void rvHordeGameState::SendState( const idMessageSender &sender, int clientNum ) {
	idBitMsg	outMsg;
	byte		msgBuf[ MAX_GAME_MESSAGE_SIZE ];

	assert( ( gameLocal.isServer || gameLocal.isRepeater ) && trackPrevious );

	if ( clientNum == -1 && (rvHordeGameState&)(*this) == (rvHordeGameState&)(*previousGameState) ) {
		return;
	}

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteByte( GAME_RELIABLE_MESSAGE_GAMESTATE );
	WriteState( outMsg );
	sender.Send( outMsg );

	if ( clientNum == -1 ) {
		outMsg.ReadByte();
		ReceiveState( outMsg );
	}
}

/*
================
rvHordeGameState::ReceiveState
================
*/
void rvHordeGameState::ReceiveState( const idBitMsg& msg ) {
	if ( !rvGameState::BaseUnpackState( msg ) ) {
		return;
	}

	UnpackState( msg );

	if ( gameLocal.localClientNum >= 0 ) {
		GameStateChanged();
	}

	(rvHordeGameState&)(*previousGameState) = (rvHordeGameState&)(*this);
}

/*
================
rvHordeGameState::SendInitialState
================
*/
void rvHordeGameState::SendInitialState( const idMessageSender &sender, int clientNum ) {
	rvGameState *previousState = previousGameState;
	rvHordeGameState invalidState( false );
	invalidState.roundState = RS_STATE_COUNT;
	invalidState.roundNumber = -1;
	invalidState.roundStartTime = roundStartTime ^ 1;
	invalidState.roundStateTime = roundStateTime ^ 1;
	invalidState.roundWinner = ( roundWinner == TEAM_NONE ) ? -2 : TEAM_NONE;
	invalidState.monstersAlive = -1;
	invalidState.waveSpawning = !waveSpawning;
	invalidState.waveBoss = -2;
	invalidState.waveTheme = -1;
	invalidState.waveWildcard = -1;
	invalidState.runOutcome = -1;
	invalidState.runOutcomeWave = -1;
	invalidState.bossHealth = -1;
	invalidState.bossMaxHealth = -1;
	invalidState.rallyProgress = -1;
	invalidState.rallyTarget = -1;
	invalidState.streakStep = -1;
	invalidState.markerCount = -1;
	invalidState.radarCount = -1;
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		invalidState.lives[ i ] = -1;
		invalidState.momentumTier[ i ] = -1;
		invalidState.streakProgress[ i ] = -1;
	}

	previousGameState = &invalidState;
	SendState( sender, clientNum );
	previousGameState = previousState;
}

/*
================
rvHordeGameState::PackState
================
*/
void rvHordeGameState::PackState( idBitMsg& outMsg ) {
	rvRoundGameState::PackState( outMsg );

	rvHordeGameState *previous = static_cast< rvHordeGameState * >( previousGameState );
	if ( monstersAlive != previous->monstersAlive ) {
		outMsg.WriteByte( MSG_HORDE_ALIVE );
		outMsg.WriteShort( idMath::ClampInt( 0, 32767, monstersAlive ) );
	}
	if ( waveSpawning != previous->waveSpawning ) {
		outMsg.WriteByte( MSG_HORDE_SPAWNING );
		outMsg.WriteByte( waveSpawning ? 1 : 0 );
	}
	if ( waveBoss != previous->waveBoss ) {
		outMsg.WriteByte( MSG_HORDE_BOSS );
		outMsg.WriteChar( waveBoss );
	}
	if ( waveTheme != previous->waveTheme ) {
		outMsg.WriteByte( MSG_HORDE_THEME );
		outMsg.WriteByte( idMath::ClampInt( 0, 255, waveTheme ) );
	}
	if ( waveWildcard != previous->waveWildcard ) {
		outMsg.WriteByte( MSG_HORDE_WILDCARD );
		outMsg.WriteByte( idMath::ClampInt( 0, 255, waveWildcard ) );
	}
	if ( runOutcome != previous->runOutcome || runOutcomeWave != previous->runOutcomeWave ) {
		outMsg.WriteByte( MSG_HORDE_OUTCOME );
		outMsg.WriteByte( idMath::ClampInt( 0, 2, runOutcome ) );
		outMsg.WriteByte( idMath::ClampInt( 0, 255, runOutcomeWave ) );
	}
	if ( bossHealth != previous->bossHealth || bossMaxHealth != previous->bossMaxHealth ) {
		outMsg.WriteByte( MSG_HORDE_BOSS_HEALTH );
		outMsg.WriteLong( Max( 0, bossHealth ) );
		outMsg.WriteLong( Max( 0, bossMaxHealth ) );
	}
	if ( rallyProgress != previous->rallyProgress || rallyTarget != previous->rallyTarget ) {
		outMsg.WriteByte( MSG_HORDE_RALLY );
		outMsg.WriteByte( idMath::ClampInt( 0, 255, rallyProgress ) );
		outMsg.WriteByte( idMath::ClampInt( 0, 255, rallyTarget ) );
	}
	bool markersChanged = ( markerCount != previous->markerCount );
	for ( int i = 0; !markersChanged && i < markerCount; i++ ) {
		if ( markers[ i ].kind != previous->markers[ i ].kind || markers[ i ].origin != previous->markers[ i ].origin ) {
			markersChanged = true;
		}
	}
	if ( markersChanged ) {
		const int n = idMath::ClampInt( 0, HORDE_MAX_MARKERS, markerCount );
		outMsg.WriteByte( MSG_HORDE_MARKERS );
		outMsg.WriteByte( n );
		for ( int i = 0; i < n; i++ ) {
			outMsg.WriteByte( idMath::ClampInt( 0, 255, markers[ i ].kind ) );
			outMsg.WriteShort( idMath::ClampInt( -32767, 32767, int( markers[ i ].origin.x ) ) );
			outMsg.WriteShort( idMath::ClampInt( -32767, 32767, int( markers[ i ].origin.y ) ) );
			outMsg.WriteShort( idMath::ClampInt( -32767, 32767, int( markers[ i ].origin.z ) ) );
		}
	}
	bool radarChanged = ( radarCount != previous->radarCount );
	for ( int i = 0; !radarChanged && i < radarCount && i < horde::RADAR_MAX_BLIPS; i++ ) {
		if ( radarBlips[ i ] != previous->radarBlips[ i ] ) {
			radarChanged = true;
		}
	}
	if ( radarChanged ) {
		const int n = idMath::ClampInt( 0, horde::RADAR_MAX_BLIPS, radarCount );
		outMsg.WriteByte( MSG_HORDE_RADAR );
		outMsg.WriteByte( n );
		for ( int i = 0; i < n; i++ ) {
			outMsg.WriteLong( int( radarBlips[ i ] ) );
		}
	}
	const bool stepChanged = ( streakStep != previous->streakStep );
	bool sentStep = false;
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		if ( lives[ i ] != previous->lives[ i ] ) {
			outMsg.WriteByte( MSG_HORDE_LIVES );
			outMsg.WriteByte( i );
			outMsg.WriteByte( idMath::ClampInt( 0, 255, lives[ i ] ) );
		}
		if ( momentumTier[ i ] != previous->momentumTier[ i ] ||
			streakProgress[ i ] != previous->streakProgress[ i ] ||
			( stepChanged && ( momentumTier[ i ] > 0 || ( i == 0 && !sentStep ) ) ) ) {
			outMsg.WriteByte( MSG_HORDE_STREAK );
			outMsg.WriteByte( i );
			outMsg.WriteByte( idMath::ClampInt( 0, 255, momentumTier[ i ] ) );
			outMsg.WriteByte( idMath::ClampInt( 0, 255, streakProgress[ i ] ) );
			outMsg.WriteByte( idMath::ClampInt( 1, 255, streakStep ) );
			sentStep = true;
		}
	}
}

/*
================
rvHordeGameState::UnpackState

The round fields and Horde's share one tagged stream.
================
*/
void rvHordeGameState::UnpackState( const idBitMsg& inMsg ) {
	while ( inMsg.GetRemainingData() ) {
		const int index = inMsg.ReadByte();
		if ( inMsg.IsReadOverflowed() ) {
			return;
		}
		switch ( index ) {
			case 0: {		// MSG_ROUND_STATE
				const int rs = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				if ( rs >= 0 && rs < RS_STATE_COUNT ) {
					roundState = static_cast< roundState_t >( rs );
				}
				break;
			}
			case 1: {		// MSG_ROUND_NUMBER
				const int rn = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				roundNumber = Max( 0, rn );
				break;
			}
			case 2: {		// MSG_ROUND_STARTTIME
				const int t = inMsg.ReadLong();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				roundStartTime = t;
				break;
			}
			case 3: {		// MSG_ROUND_STATETIME
				const int t = inMsg.ReadLong();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				roundStateTime = t;
				break;
			}
			case 4: {		// MSG_ROUND_WINNER
				const int w = inMsg.ReadChar();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				roundWinner = w;
				break;
			}
			case MSG_HORDE_ALIVE: {
				const int alive = inMsg.ReadShort();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				monstersAlive = Max( 0, alive );
				break;
			}
			case MSG_HORDE_SPAWNING: {
				const int sp = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				waveSpawning = sp != 0;
				break;
			}
			case MSG_HORDE_BOSS: {
				const int boss = inMsg.ReadChar();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				waveBoss = ( boss >= 0 && boss < horde::NUM_BOSS_PROFILES ) ? boss : -1;
				break;
			}
			case MSG_HORDE_THEME: {
				const int theme = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				waveTheme = ( theme >= horde::THEME_NONE && theme < horde::THEME_COUNT ) ? theme : horde::THEME_NONE;
				break;
			}
			case MSG_HORDE_WILDCARD: {
				const int wc = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				waveWildcard = ( wc >= horde::WILDCARD_NONE && wc < horde::WILDCARD_COUNT ) ? wc : horde::WILDCARD_NONE;
				break;
			}
			case MSG_HORDE_BOSS_HEALTH: {
				const int hp = inMsg.ReadLong();
				const int maxHp = inMsg.ReadLong();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				bossHealth = Max( 0, hp );
				bossMaxHealth = Max( 0, maxHp );
				break;
			}
			case MSG_HORDE_RALLY: {
				const int prog = inMsg.ReadByte();
				const int targ = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				rallyProgress = Max( 0, prog );
				rallyTarget = Max( 0, targ );
				break;
			}
			case MSG_HORDE_MARKERS: {
				const int n = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				markerCount = idMath::ClampInt( 0, HORDE_MAX_MARKERS, n );
				for ( int i = 0; i < n; i++ ) {
					const int kind = inMsg.ReadByte();
					const short mx = inMsg.ReadShort();
					const short my = inMsg.ReadShort();
					const short mz = inMsg.ReadShort();
					if ( inMsg.IsReadOverflowed() ) {
						markerCount = Min( markerCount, i );
						return;
					}
					if ( i < HORDE_MAX_MARKERS ) {
						markers[ i ].kind = idMath::ClampInt( HORDE_MARKER_REGULAR, HORDE_MARKER_BOSS, kind );
						markers[ i ].origin.Set( float( mx ), float( my ), float( mz ) );
					}
				}
				break;
			}
			case MSG_HORDE_RADAR: {
				const int n = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				radarCount = idMath::ClampInt( 0, horde::RADAR_MAX_BLIPS, n );
				for ( int i = 0; i < n; i++ ) {
					const uint32_t packed = uint32_t( inMsg.ReadLong() );
					if ( inMsg.IsReadOverflowed() ) {
						radarCount = Min( radarCount, i );
						return;
					}
					if ( i < horde::RADAR_MAX_BLIPS ) {
						radarBlips[ i ] = packed;
					}
				}
				break;
			}
			case MSG_HORDE_LIVES: {
				const int client = inMsg.ReadByte();
				const int count = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				if ( client >= 0 && client < MAX_CLIENTS ) {
					lives[ client ] = count;
				}
				break;
			}
			case MSG_HORDE_STREAK: {
				const int client = inMsg.ReadByte();
				const int tier = inMsg.ReadByte();
				const int prog = inMsg.ReadByte();
				const int step = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				streakStep = Max( 1, step );
				if ( client >= 0 && client < MAX_CLIENTS ) {
					momentumTier[ client ] = tier;
					streakProgress[ client ] = prog;
				}
				break;
			}
			case MSG_HORDE_OUTCOME: {
				const int outcome = inMsg.ReadByte();
				const int wave = inMsg.ReadByte();
				if ( inMsg.IsReadOverflowed() ) {
					return;
				}
				runOutcome = ( outcome >= 0 && outcome <= 2 ) ? outcome : 0;
				runOutcomeWave = Max( 0, wave );
				break;
			}
			default:
				gameLocal.Warning( "rvHordeGameState::UnpackState() - Unknown data identifier '%d'\n", index );
				return;
		}
	}
}

/*
================
rvHordeGameState::operator==
================
*/
bool rvHordeGameState::operator==( const rvHordeGameState& rhs ) const {
	if ( !rvRoundGameState::operator==( rhs ) ) {
		return false;
	}
	if ( monstersAlive != rhs.monstersAlive || waveSpawning != rhs.waveSpawning ||
		waveBoss != rhs.waveBoss || waveTheme != rhs.waveTheme ||
		waveWildcard != rhs.waveWildcard || runOutcome != rhs.runOutcome ||
		runOutcomeWave != rhs.runOutcomeWave || bossHealth != rhs.bossHealth ||
		bossMaxHealth != rhs.bossMaxHealth || rallyProgress != rhs.rallyProgress ||
		rallyTarget != rhs.rallyTarget || streakStep != rhs.streakStep ||
		markerCount != rhs.markerCount || radarCount != rhs.radarCount ) {
		return false;
	}
	for ( int i = 0; i < markerCount && i < HORDE_MAX_MARKERS; i++ ) {
		if ( markers[ i ].kind != rhs.markers[ i ].kind || markers[ i ].origin != rhs.markers[ i ].origin ) {
			return false;
		}
	}
	for ( int i = 0; i < radarCount && i < horde::RADAR_MAX_BLIPS; i++ ) {
		if ( radarBlips[ i ] != rhs.radarBlips[ i ] ) {
			return false;
		}
	}
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		if ( lives[ i ] != rhs.lives[ i ] || momentumTier[ i ] != rhs.momentumTier[ i ] ||
			streakProgress[ i ] != rhs.streakProgress[ i ] ) {
			return false;
		}
	}
	return true;
}

/*
================
rvHordeGameState::operator=
================
*/
rvHordeGameState& rvHordeGameState::operator=( const rvHordeGameState& rhs ) {
	rvRoundGameState::operator=( rhs );
	monstersAlive = rhs.monstersAlive;
	waveSpawning = rhs.waveSpawning;
	waveBoss = rhs.waveBoss;
	waveTheme = rhs.waveTheme;
	waveWildcard = rhs.waveWildcard;
	runOutcome = rhs.runOutcome;
	runOutcomeWave = rhs.runOutcomeWave;
	bossHealth = rhs.bossHealth;
	bossMaxHealth = rhs.bossMaxHealth;
	rallyProgress = rhs.rallyProgress;
	rallyTarget = rhs.rallyTarget;
	streakStep = rhs.streakStep;
	markerCount = rhs.markerCount;
	for ( int i = 0; i < HORDE_MAX_MARKERS; i++ ) {
		markers[ i ] = rhs.markers[ i ];
	}
	radarCount = rhs.radarCount;
	for ( int i = 0; i < horde::RADAR_MAX_BLIPS; i++ ) {
		radarBlips[ i ] = rhs.radarBlips[ i ];
	}
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		lives[ i ] = rhs.lives[ i ];
		momentumTier[ i ] = rhs.momentumTier[ i ];
		streakProgress[ i ] = rhs.streakProgress[ i ];
	}
	return *this;
}

/*
================
rvHordeGameState::IsType

A Horde state is a round state too: the HUD, bots and debug output that ask
for the round machine find it.
================
*/
bool rvHordeGameState::IsType( gameStateType_t t ) const {
	return t == rvHordeGameState::type || t == rvRoundGameState::GetClassType();
}

/*
================
rvHordeGameState::GetClassType
================
*/
gameStateType_t rvHordeGameState::GetClassType( void ) {
	return rvHordeGameState::type;
}

/*
================
rvHordeGameState::EnsureNavigation

Quake 4 shipped no AAS for its multiplayer maps.  A Horde server compiles the
hulls its roster paths with the first time it loads such a map and keeps them
in the save path (engine command aasEnsure); later loads find them, and
aasEnsure rebuilds the ones it made under older rules. Runs before the game
loads the map's collision, since the compiler loads its own; returns whether
anything was built, so the caller reloads that collision.
================
*/
bool rvHordeGameState::EnsureNavigation( const char *mapName ) {
	if ( !g_hordeBuildNav.GetBool() || mapName == NULL || !mapName[ 0 ] ) {
		return false;
	}
	idStr map = mapName;
	map.BackSlashesToSlashes();
	map.StripFileExtension();
	bool missing = false;
	for ( int size = 0; size < horde::AAS_SIZE_COUNT && !missing; size++ ) {
		idStr aasFile = map;
		aasFile.SetFileExtension( horde::AasSizeName( size ) );
		missing = fileSystem->ReadFile( aasFile.c_str(), NULL, NULL ) < 0;
	}
	// aasEnsure records what it built (<map>.aasensure); a new record means it built
	idStr record = map;
	record.SetFileExtension( "aasensure" );
	ID_TIME_T before = 0;
	const bool hadRecord = fileSystem->ReadFile( record.c_str(), NULL, &before ) >= 0;
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, va( "aasEnsure \"%s\" %s %s %s\n", map.c_str(),
		horde::AasSizeName( horde::AAS_SIZE_32 ), horde::AasSizeName( horde::AAS_SIZE_48 ), horde::AasSizeName( horde::AAS_SIZE_96 ) ) );
	ID_TIME_T after = 0;
	const bool hasRecord = fileSystem->ReadFile( record.c_str(), NULL, &after ) >= 0;
	return missing || ( hasRecord && ( !hadRecord || after != before ) );
}

/*
================
rvHordeGameState::PrecacheRoster

Monsters arrive mid-match - spawned on the server, in the snapshot on a
client - so their models, animations, sounds and effects load with the map.
The Awakening's entries are cached only where it is enabled.
================
*/
void rvHordeGameState::PrecacheRoster( void ) {
	const bool awakening = HordeAwakeningEnabled();
	for ( int i = 0; i < horde::NUM_MONSTER_TYPES; i++ ) {
		const horde::monsterType_t &t = horde::monsterTypes[ i ];
		if ( ( t.flags & horde::MF_AWAKENING ) && !awakening ) {
			continue;
		}
		const idDict *dict = gameLocal.FindEntityDefDict( t.classname, false );
		if ( dict != NULL ) {
			gameLocal.CacheDictionaryMedia( dict );
		}
	}
	for ( int i = 0; i < horde::NUM_BOSS_PROFILES; i++ ) {
		const horde::bossProfile_t &b = horde::bossProfiles[ i ];
		if ( ( b.flags & horde::MF_AWAKENING ) && !awakening ) {
			continue;
		}
		const idDict *dict = gameLocal.FindEntityDefDict( b.classname, false );
		if ( dict != NULL ) {
			gameLocal.CacheDictionaryMedia( dict );
		}
	}
	// Failed Transfers split dynamically on fatal damage; precache both halves so
	// the first split mid-wave never hitches loading models/sounds.
	static const char *splitDefs[] = {
		"monster_failed_transfer_torso",
		"monster_failed_transfer_legs"
	};
	for ( int i = 0; i < 2; i++ ) {
		const idDict *dict = gameLocal.FindEntityDefDict( splitDefs[ i ], false );
		if ( dict != NULL ) {
			gameLocal.CacheDictionaryMedia( dict );
		}
	}
	declManager->FindEffect( HORDE_ARRIVAL_FX, false );
	for ( int i = horde::DROP_NONE + 1; i < horde::DROP_COUNT; i++ ) {
		const char *dropClass = horde::DropClassname( static_cast< horde::dropItem_t >( i ) );
		if ( dropClass != NULL ) {
			const idDict *dict = gameLocal.FindEntityDefDict( dropClass, false );
			if ( dict != NULL ) {
				gameLocal.CacheDictionaryMedia( dict );
			}
		}
	}
	declManager->FindMaterial( "models/quaddamage_overlay", false );
	declManager->FindMaterial( "models/haste_overlay", false );
}
