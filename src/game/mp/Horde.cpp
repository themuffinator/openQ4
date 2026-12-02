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

gameStateType_t rvHordeGameState::type = GS_HORDE;

// server tuning; the run-shaping values (waves, lives, The Awakening) are
// serverinfo in gamesys/SysCvar.cpp so clients can show them
static idCVar g_hordePointsBase(		"g_hordePointsBase",		"10",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: wave budget before the per-wave step", 1, 200 );
static idCVar g_hordePointsPerWave(		"g_hordePointsPerWave",		"4",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: budget points added each wave up to the content peak", 0, 100 );
static idCVar g_hordeContentPeak(		"g_hordeContentPeak",		"12",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: wave after which the budget grows more slowly", 1, 99 );
static idCVar g_hordeMaxAlive(			"g_hordeMaxAlive",			"24",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: most counted monsters alive at once before the content peak", 1, 48 );
static idCVar g_hordeLateMaxAlive(		"g_hordeLateMaxAlive",		"32",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: ceiling the alive cap grows to past the content peak", 1, 64 );
static idCVar g_hordeChampions(			"g_hordeChampions",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: allow champion monsters (tougher, harder hitting, shelled)" );
static idCVar g_hordeBossWaves(			"g_hordeBossWaves",			"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: a boss leads every sixth wave from wave 6" );
static idCVar g_hordeBossForce(			"g_hordeBossForce",			"",		CVAR_GAME, "Horde: boss profile id every boss wave uses when it can (gladiator, hovertank, guardian, makron, valkaryne, painlord)" );
static idCVar g_hordeThemedWaves(		"g_hordeThemedWaves",		"1",	CVAR_GAME | CVAR_BOOL | CVAR_ARCHIVE, "Horde: occasional swarm, melee and heavy waves" );
static idCVar g_hordeRallyKills(		"g_hordeRallyKills",		"10",	CVAR_GAME | CVAR_INTEGER | CVAR_ARCHIVE, "Horde: monster kills that bring an eliminated fighter back, 0 to disable", 0, 200 );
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

// gameState packet tags; clear of rvRoundGameState's (0-4)
typedef enum {
	MSG_HORDE_ALIVE = 32,
	MSG_HORDE_SPAWNING,
	MSG_HORDE_BOSS,
	MSG_HORDE_THEME,
	MSG_HORDE_LIVES,
} msgHorde_t;

static const int HORDE_MONSTER_TEAM			= 1;
static const int HORDE_DROP_REMOVE_MSEC		= 30000;
static const int HORDE_BOSS_RETRY_MSEC		= 1000;
static const int HORDE_BOSS_MAX_FAILURES	= 3;
static const int HORDE_SPAWN_ATTEMPTS		= 24;
static const int HORDE_NUDGE_MSEC			= 4000;
static const int HORDE_NUDGE_SWARM_MSEC		= 2500;
static const int HORDE_RING_REFRESH_MSEC	= 350;
static const int HORDE_PACK_THREAT_MSEC		= 3000;
static const float HORDE_ISOLATED_DIST		= 512.0f;
static const int HORDE_REACH_TRIES			= 6;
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
// target checks (HORDE_TRACK_MSEC apart) a monster may spend unable to shoot or
// reach any fighter before it is moved: out of sight, and anywhere
static const int HORDE_STRANDED_HIDDEN		= 3;
static const int HORDE_STRANDED_ANYWHERE	= 10;
static const float HORDE_SPAWN_SCATTER		= 160.0f;

// items a kill may drop, all multiplayer pickups
static const char * const hordeDrops[] = {
	"item_health_small_mp", "item_health_small_mp", "item_armor_shard_mp", "item_armor_small_mp",
	"ammo_machinegun_mp", "ammo_shotgun_mp", "ammo_nailgun_mp", "ammo_hyperblaster_mp", "ammo_grenadelauncher_mp",
};
static const char * const hordeRichDrops[] = {
	"item_health_large_mp", "item_armor_large_mp", "ammo_rocketlauncher_mp", "ammo_railgun_mp", "ammo_lightninggun_mp",
};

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
	runStarted = false;
	bossPending = false;
	bossFailures = 0;
	lastTheme = horde::THEME_NONE;
	lastBoss = -1;
	nextSpawnTime = 0;
	lastDamageTime = 0;
	stallRecoveries = 0;
	nudges = 0;
	swarmYields = 0;
	lofRepositions = 0;
	routeDeferred = 0;
	fighterHits = 0;
	spawnedThisWave = 0;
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
	for ( int i = 0; i < HORDE_MAX_SPOTS; i++ ) {
		spotHeat[ i ] = 0.0f;
		spotHeatTime[ i ] = 0;
		spotTraffic[ i ] = 0.0f;
		spotTrafficTime[ i ] = 0;
	}
	retargetCursor = 0;
	nextFlankSign = 1;
	memset( fighterCrowd, 0, sizeof( fighterCrowd ) );
	killsTowardRally = 0;
	ralliesThisWave = 0;
	monstersAlive = 0;
	waveSpawning = false;
	waveBoss = -1;
	waveTheme = horde::THEME_NONE;
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		waveKills[ i ] = 0;
		waveDeaths[ i ] = 0;
		lives[ i ] = 0;
	}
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

/*
================
rvHordeGameState::HudWaveText
================
*/
idStr rvHordeGameState::HudWaveText( void ) const {
	idStr text = va( common->GetLocalizedString( "#str_41410" ), va( "%d", roundNumber ) );
	if ( roundState == RS_ACTIVE ) {
		// "WAVE 3 | 1 monster": a bar between the two, and the count's own
		// singular (languages that write "Monsters: 1" use the same label)
		text += "  |  ";
		text += va( common->GetLocalizedString( monstersAlive == 1 ? "#str_41411" : "#str_41413" ), va( "%d", monstersAlive ) );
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
	settings.maxAlive = g_hordeMaxAlive.GetInteger();
	settings.lateAliveCap = Max( settings.maxAlive, g_hordeLateMaxAlive.GetInteger() );
	settings.champions = g_hordeChampions.GetBool();
	settings.bossWaves = g_hordeBossWaves.GetBool();
	settings.themedWaves = g_hordeThemedWaves.GetBool();
}

/*
================
rvHordeGameState::ComputeAvailability

A roster entry is fielded only when its entityDef exists, the map has the AAS
hull it paths with, and - for The Awakening's Strogg - The Awakening is
enabled.  Nothing is ever spawned to stand stuck in place.
================
*/
void rvHordeGameState::ComputeAvailability( void ) {
	const bool awakening = HordeAwakeningEnabled();
	int fielded = 0;

	avail = horde::availability_t();
	for ( int i = 0; i < horde::NUM_MONSTER_TYPES; i++ ) {
		const horde::monsterType_t &t = horde::monsterTypes[ i ];
		if ( ( t.flags & horde::MF_AWAKENING ) && !awakening ) {
			continue;
		}
		const idDict *dict = gameLocal.FindEntityDefDict( t.classname, false );
		if ( dict == NULL ) {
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
		if ( dict == NULL || HordeAasFor( dict, b.aasSize ) == NULL ) {
			continue;
		}
		avail.boss[ i ] = true;
	}
	availabilityReady = true;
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
		runStarted = true;
		mapScale = 0.0f;
		ComputeAvailability();
		RemoveMonsters( true );
		for ( int i = 0; i < MAX_CLIENTS; i++ ) {
			lives[ i ] = 0;
		}
	} else if ( newState == GAMEREVIEW || newState == WARMUP ) {
		RemoveMonsters( true );
		runStarted = false;
		waveSpawning = false;
		monstersAlive = 0;
		waveBoss = -1;
		waveTheme = horde::THEME_NONE;
	}
	return true;
}

/*
================
rvHordeGameState::GrantLives

Every fighter starts each wave with si_hordeLives lives.
================
*/
void rvHordeGameState::GrantLives( void ) {
	const int grant = Max( 1, gameLocal.serverInfo.GetInt( "si_hordeLives" ) );
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		lives[ i ] = grant;
		waveKills[ i ] = 0;
		waveDeaths[ i ] = 0;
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
	waveSpawning = false;
	monstersAlive = 0;
	waveBoss = -1;
	waveTheme = horde::THEME_NONE;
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
	ReadSettings();
	fightersAtWaveStart = Max( 1, CountFighters() );
	plan = horde::PlanWave( settings, avail, roundNumber, fightersAtWaveStart, MapScale(), rng, champions, lastTheme, lastBoss,
		g_hordeBossForce.GetString() );
	// the server's snapshot budget, not just the director, bounds the cap
	plan.aliveCap = Min( plan.aliveCap, Max( 1, settings.lateAliveCap ) );
	bossPending = plan.boss >= 0;
	bossFailures = 0;
	waveBoss = plan.boss;
	waveTheme = plan.theme;
	lastTheme = plan.theme;
	if ( plan.boss >= 0 ) {
		lastBoss = plan.boss;
	}
	waveSpawning = true;
	nextSpawnTime = gameLocal.time + settings.firstSpawnDelay;
	lastDamageTime = gameLocal.time;
	stallRecoveries = 0;
	nudges = 0;
	swarmYields = 0;
	lofRepositions = 0;
	routeDeferred = 0;
	fighterHits = 0;
	spawnedThisWave = 0;
	engagedThisWave = 0;
	engageMsecSum = 0;
	fighterDamage = 0;
	attackerKinds = 0;

	gameLocal.Printf( "Horde: wave %d, %d points, %d types, cap %d%s%s%s\n", roundNumber, plan.budget, plan.rosterCount, plan.aliveCap,
		plan.boss >= 0 ? va( ", boss %s", horde::bossProfiles[ plan.boss ].id ) : "",
		plan.theme != horde::THEME_NONE ? va( ", theme %d", plan.theme ) : "",
		plan.champion ? ", champion" : "" );
	AnnounceWave();
}

/*
================
rvHordeGameState::AnnounceWave
================
*/
void rvHordeGameState::AnnounceWave( void ) {
	// openQ4: the announcer calls the wave's kind as it goes live, after "Fight!"
	static const announcerSound_t themeCues[ horde::THEME_COUNT ] = {
		AS_NUM_SOUNDS, AS_HORDE_SWARM, AS_HORDE_CLOSING_IN, AS_HORDE_HEAVY_ASSAULT };
	if ( plan.boss >= 0 ) {
		gameLocal.mpGame.CenterPrint( -1, "#str_41414" );
		gameLocal.mpGame.AnnounceTo( -1, AS_HORDE_BOSS_WAVE );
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

	gameLocal.mpGame.CenterPrint( -1, "#str_41412", idMultiplayerGame::CPARM_INT, roundNumber );

	// a flawless wave - kills and no deaths - is worth a bonus
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		idPlayer *p = static_cast< idPlayer * >( ent );
		if ( p->wantSpectate ) {
			continue;
		}
		gameLocal.mpGame.AddPlayerWin( p, 1 );
		if ( waveKills[ i ] > 0 && waveDeaths[ i ] == 0 ) {
			gameLocal.mpGame.AddPlayerScore( p, 2 );
			gameLocal.mpGame.CenterPrint( i, "#str_41421" );
			gameLocal.mpGame.AnnounceTo( i, AS_HORDE_FLAWLESS );	// openQ4
		}
	}
}

/*
================
rvHordeGameState::RoundEnd
================
*/
void rvHordeGameState::RoundEnd( int winningTeam ) {
	waveSpawning = false;
	bossPending = false;
	if ( winningTeam != TEAM_MARINE ) {
		// the run is lost; nothing left fighting needs to keep running
		RemoveMonsters( true );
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
		gameLocal.mpGame.CenterPrint( -1, "#str_41419" );
		return true;
	}
	if ( roundWinner == TEAM_STROGG ) {
		return true;
	}
	const int waves = gameLocal.serverInfo.GetInt( "si_hordeWaves" );
	if ( waves > 0 && roundWinner == TEAM_MARINE && roundNumber >= waves ) {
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

	if ( gameLocal.isClient || currentState != GAMEON ) {
		return;
	}

	UpdateMonsters();
	if ( roundState == RS_ACTIVE ) {
		RunDirector();
		RecoverStalls();
	}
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

	// the boss deploys first, past the cap
	if ( bossPending ) {
		const horde::bossProfile_t &b = horde::bossProfiles[ plan.boss ];
		if ( SpawnMonster( b.classname, -1, plan.boss, false ) != NULL ) {
			bossPending = false;
			horde::SpendBoss( plan );
			gameLocal.mpGame.CenterPrint( -1, b.nameString );
			// openQ4: the announcer names the boss as it arrives
			if ( BossCue( plan.boss ) != AS_NUM_SOUNDS ) {
				gameLocal.mpGame.AnnounceTo( -1, BossCue( plan.boss ) );
			}
			nextSpawnTime = gameLocal.time + 2500;
		} else if ( ++bossFailures >= HORDE_BOSS_MAX_FAILURES ) {
			// nowhere it fits: the wave goes on as an escort wave
			gameLocal.Warning( "Horde: boss %s could not deploy on this map", b.id );
			bossPending = false;
			nextSpawnTime = gameLocal.time + HORDE_BOSS_RETRY_MSEC;
		} else {
			nextSpawnTime = gameLocal.time + HORDE_BOSS_RETRY_MSEC;
		}
		return;
	}

	if ( plan.budget <= 0 ) {
		waveSpawning = false;
		return;
	}
	if ( monstersAlive >= plan.aliveCap ) {
		nextSpawnTime = gameLocal.time + 250;
		return;
	}
	if ( !SpawnNext() ) {
		nextSpawnTime = gameLocal.time + 1000;
		return;
	}
	nextSpawnTime = gameLocal.time + horde::SpawnInterval( settings, rng, plan.spawned );
}

/*
================
rvHordeGameState::SpawnNext
================
*/
bool rvHordeGameState::SpawnNext( void ) {
	const int type = horde::PickMonster( settings, plan, rng );
	if ( type < 0 ) {
		// nothing affordable is left; a themed wave never goes off theme
		horde::ForfeitBudget( plan );
		waveSpawning = false;
		return true;
	}
	const bool champion = plan.champion && plan.spawned == 0;
	if ( SpawnMonster( horde::monsterTypes[ type ].classname, type, -1, champion ) == NULL ) {
		return false;
	}
	horde::SpendSpawn( plan, type );
	if ( champion ) {
		plan.champion = false;
	}
	if ( plan.budget <= 0 ) {
		waveSpawning = false;
	}
	return true;
}

/*
================
rvHordeGameState::SpotIsClear
================
*/
bool rvHordeGameState::SpotIsClear( const idVec3 &origin, const idBounds &bounds ) const {
	const idTraceModel trm( bounds );
	idClipModel clip( trm );
	return gameLocal.Contents( NULL, origin, &clip, mat3_identity, MASK_MONSTERSOLID, NULL ) == 0;
}

/*
================
rvHordeGameState::FindSpawnPoint

A player spawn, scattered a little so a wave does not stack on the same
spots, dropped to the floor, clear for the monster's hull, standing in a
reachable area of its AAS, and at least g_hordeSpawnMinDist from every living
fighter.  A boss is placed only on the spawn itself.
================
*/
bool rvHordeGameState::FindSpawnPoint( const idBounds &bounds, idVec3 &origin, idAngles &angles, bool boss ) {
	const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
	if ( spots.Num() == 0 ) {
		return false;
	}
	const float minDist = g_hordeSpawnMinDist.GetFloat();
	for ( int attempt = 0; attempt < HORDE_SPAWN_ATTEMPTS; attempt++ ) {
		idPlayerStart *spot = spots[ rng.Int( spots.Num() ) ];
		if ( spot == NULL ) {
			continue;
		}
		idVec3 candidate = spot->GetPhysics()->GetOrigin();
		if ( !boss && attempt > 0 ) {
			const float angle = rng.Float() * idMath::TWO_PI;
			const float radius = rng.Float() * HORDE_SPAWN_SCATTER;
			candidate.x += idMath::Cos( angle ) * radius;
			candidate.y += idMath::Sin( angle ) * radius;
		}
		// down to the floor
		trace_t tr;
		const idVec3 top = candidate + idVec3( 0.0f, 0.0f, 32.0f );
		gameLocal.TraceBounds( NULL, tr, top, top - idVec3( 0.0f, 0.0f, 256.0f ), bounds, MASK_MONSTERSOLID, NULL );
		// a trace that starts inside something reports no movement at all
		if ( tr.fraction <= 0.0f || tr.fraction >= 1.0f ) {
			continue;
		}
		candidate = tr.endpos + idVec3( 0.0f, 0.0f, 1.0f );
		if ( !SpotIsClear( candidate, bounds ) ) {
			continue;
		}
		bool tooClose = false;
		for ( int i = 0; i < gameLocal.numClients && !tooClose; i++ ) {
			idEntity *ent = gameLocal.entities[ i ];
			if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
				continue;
			}
			const idPlayer *p = static_cast< const idPlayer * >( ent );
			if ( p->spectating || p->health <= 0 ) {
				continue;
			}
			tooClose = ( p->GetPhysics()->GetOrigin() - candidate ).LengthSqr() < Square( minDist );
		}
		if ( tooClose ) {
			continue;
		}
		origin = candidate;
		angles = spot->GetPhysics()->GetAxis().ToAngles();
		angles.pitch = angles.roll = 0.0f;
		return true;
	}
	return false;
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
static bool HordeDropToFloor( const idBounds &bounds, idVec3 &point ) {
	trace_t tr;
	const idVec3 top = point + idVec3( 0.0f, 0.0f, 16.0f );
	gameLocal.TraceBounds( NULL, tr, top, top - idVec3( 0.0f, 0.0f, 528.0f ), bounds, MASK_MONSTERSOLID, NULL );
	if ( tr.fraction <= 0.0f || tr.fraction >= 1.0f ) {
		return false;
	}
	point = tr.endpos + idVec3( 0.0f, 0.0f, 1.0f );
	return true;
}

/*
================
rvHordeGameState::BuildLinks

The jump pads and teleporters of the map, as one-way links monster navigation
cannot see. Quake 4's AAS knows nothing of them, so on an arena whose floors
they join most of the map was out of a monster's reach. A teleporter is a
trigger that targets an info_player_teleport: walk into the trigger, come out
at the destination. A jump pad (rvJumpPad) throws whoever touches it at its
target, which is the apex of the arc, not the landing: the arc is integrated
from the pad's launch velocity, worked out as rvJumpPad::Event_FindTargets
does, and swept with a monster's hull until it comes down on a floor.
================
*/
void rvHordeGameState::BuildLinks( void ) {
	linksBuilt = true;
	links.Clear();
	idAAS *reference = gameLocal.GetAAS( "aas48" );
	const idBounds hull = ( reference != NULL && reference->GetSettings() != NULL ) ?
		reference->GetSettings()->boundingBoxes[ 0 ] : idBounds( idVec3( -24, -24, 0 ), idVec3( 24, 24, 88 ) );
	int pads = 0;
	int teleporters = 0;
	for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
		if ( ent->IsType( rvJumpPad::GetClassType() ) ) {
			idEntity *target = ent->targets.Num() ? ent->targets[ 0 ].GetEntity() : NULL;
			if ( target == NULL ) {
				continue;
			}
			const idBounds &padBounds = ent->GetPhysics()->GetAbsBounds();
			idVec3 entry( padBounds.GetCenter().x, padBounds.GetCenter().y, padBounds[ 1 ].z );
			if ( !HordeDropToFloor( hull, entry ) ) {
				continue;
			}
			// the pad's launch velocity (rvJumpPad::Event_FindTargets)
			const idVec3 gravity = gameLocal.GetCurrentGravity( ent );
			const float g = gravity.Length();
			if ( g <= 1.0f ) {
				continue;
			}
			const idVec3 down = gravity / g;
			const idVec3 diff = target->GetPhysics()->GetOrigin() - ent->GetPhysics()->GetOrigin();
			const idVec3 vert = ( diff * down ) * down;
			const float apexTime = idMath::Sqrt( vert.Length() / ( 0.5f * g ) );
			if ( apexTime <= 0.0f ) {
				continue;
			}
			idVec3 horizontal = diff - vert;
			const float span = horizontal.Normalize();
			idVec3 velocity = horizontal * ( span / apexTime ) - gravity * apexTime;
			// fly it with the hull until it lands on a floor
			idVec3 position = entry + idVec3( 0.0f, 0.0f, 2.0f );
			const float step = 0.05f;
			bool landed = false;
			float flight = 0.0f;
			for ( int i = 0; i < 160 && !landed; i++ ) {
				const idVec3 next = position + velocity * step + gravity * ( 0.5f * step * step );
				trace_t tr;
				gameLocal.TraceBounds( NULL, tr, position, next, hull, MASK_MONSTERSOLID, NULL );
				flight += step;
				if ( tr.fraction >= 1.0f ) {
					position = next;
					velocity += gravity * step;
					continue;
				}
				if ( tr.c.normal.z >= 0.7f && velocity * down > 0.0f ) {
					position = tr.endpos;
					landed = true;
					break;
				}
				if ( tr.fraction <= 0.0f && velocity * tr.c.normal >= 0.0f ) {
					break;
				}
				position = tr.endpos;
				velocity -= tr.c.normal * ( velocity * tr.c.normal );
				velocity += gravity * step;
			}
			if ( !landed ) {
				continue;
			}
			hordeLink_t link;
			link.kind = HORDE_LINK_JUMPPAD;
			link.entityNum = ent->entityNumber;
			link.entry = entry;
			link.exit = position + idVec3( 0.0f, 0.0f, 1.0f );
			// AAS travel time is a hundredth of a second at 300 units a second
			link.cost = HORDE_LINK_COST + flight * 100.0f;
			link.numAas = 0;
			links.Append( link );
			pads++;
		} else if ( ent->IsType( idTrigger_Multi::GetClassType() ) ) {
			for ( int t = 0; t < ent->targets.Num(); t++ ) {
				idEntity *dest = ent->targets[ t ].GetEntity();
				if ( dest == NULL || !dest->IsType( idPlayerStart::GetClassType() ) ||
					idStr::Icmp( dest->spawnArgs.GetString( "classname" ), "info_player_teleport" ) != 0 ) {
					continue;
				}
				const idBounds &triggerBounds = ent->GetPhysics()->GetAbsBounds();
				idVec3 entry = triggerBounds.GetCenter();
				idVec3 exit = dest->GetPhysics()->GetOrigin();
				if ( !HordeDropToFloor( hull, entry ) || !HordeDropToFloor( hull, exit ) ) {
					continue;
				}
				hordeLink_t link;
				link.kind = HORDE_LINK_TELEPORTER;
				link.entityNum = ent->entityNumber;
				link.entry = entry;
				link.exit = exit;
				link.cost = HORDE_LINK_COST;
				link.numAas = 0;
				links.Append( link );
				teleporters++;
			}
		}
	}
	gameLocal.Printf( "HORDE_LINKS jumppads=%d teleporters=%d\n", pads, teleporters );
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
		if ( link.aas[ i ] == aas ) {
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
	int toArea, const idVec3 &to, int &link ) {
	link = -1;
	if ( aas == NULL || !fromArea || !toArea ) {
		return 0;
	}
	if ( fromArea == toArea ) {
		return 1;
	}
	const int direct = aas->TravelTimeToGoalArea( fromArea, from, toArea, travelFlags );
	if ( direct > 0 ) {
		return direct;
	}
	if ( !linksBuilt ) {
		BuildLinks();
	}
	int best = 0;
	for ( int i = 0; i < links.Num(); i++ ) {
		int entryArea, exitArea;
		if ( !LinkAreas( links[ i ], aas, flying, entryArea, exitArea ) ) {
			continue;
		}
		const int toEntry = entryArea == fromArea ? 1 : aas->TravelTimeToGoalArea( fromArea, from, entryArea, travelFlags );
		if ( toEntry <= 0 ) {
			continue;
		}
		const int fromExit = exitArea == toArea ? 1 : aas->TravelTimeToGoalArea( exitArea, links[ i ].exit, toArea, travelFlags );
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
int rvHordeGameState::RouteTime( idAI *monster, const idVec3 &goal, int cachedGoalArea ) {
	if ( monster == NULL || monster->aas == NULL ) {
		return 0;
	}
	const idVec3 &from = monster->GetPhysics()->GetOrigin();
	const int fromArea = monster->PointReachableAreaNum( from );
	const int toArea = cachedGoalArea > 0 ? cachedGoalArea : monster->PointReachableAreaNum( goal );
	if ( fromArea > 0 && toArea > 0 ) {
		const int travelFlags = ( ( monster->move.travelFlags & TFL_WALK ) && !( monster->move.travelFlags & TFL_FLY ) ) ?
			( monster->move.travelFlags | TFL_WALKOFFLEDGE ) : monster->move.travelFlags;
		int travelTime = 0;
		idReachability *reach = NULL;
		if ( monster->aas->RouteToGoalArea( fromArea, from, toArea, travelFlags, travelTime, &reach ) && travelTime > 0 ) {
			return travelTime;
		}
	} else {
		const int walk = monster->HordeRouteTime( goal );
		if ( walk > 0 ) {
			return walk;
		}
	}
	int link;
	return LinkedTravelTime( monster->aas, monster->move.travelFlags, monster->move.moveType == MOVETYPE_FLY,
		fromArea, monster->GetPhysics()->GetOrigin(), toArea, goal, link );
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
	if ( record != NULL && record->linkEntrySet && record->linkEntry.Compare( via, 1.0f ) ) {
		return true;	// already on its way there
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
rvHordeGameState::SpotRouteToFighters

The travel time from origin to the nearest living fighter for a monster of
aas's hull, walking or through a jump pad or teleporter; 0 when it can reach
none, 1 when there is no fighter to reach. The probe matches
idAI::PointReachableAreaNum, the travel flags those a Horde monster moves with.
================
*/
int rvHordeGameState::SpotRouteToFighters( idAAS *aas, const idVec3 &origin, bool flying ) {
	const idBounds probe = HordeProbeBounds( aas );
	const int areaFlags = flying ? ( AREA_REACHABLE_WALK | AREA_REACHABLE_FLY ) : AREA_REACHABLE_WALK;
	const int travelFlags = flying ? ( TFL_WALK | TFL_AIR | TFL_FLY ) : ( TFL_WALK | TFL_AIR | TFL_WALKOFFLEDGE );
	const int fromArea = aas->PointReachableAreaNum( origin, probe, areaFlags );
	if ( !fromArea ) {
		return 0;
	}
	bool anyFighter = false;
	int soonest = 0;
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		const idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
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
	int *spotOut ) {
	const idList<idPlayerStart *> &spots = gameLocal.GetSpawnSpots();
	if ( spots.Num() == 0 || aas == NULL || aas->GetSettings() == NULL ) {
		return false;
	}
	const idBounds &hull = aas->GetSettings()->boundingBoxes[ 0 ];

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
	const float farDist = Max( HORDE_SPAWN_FAR_DIST, g_hordeSpawnMinDist.GetFloat() );

	// bearing distribution of active monsters around the fighter cluster so new
	// spawns prefer under-represented pincer approaches
	const bool swarmCoord = SwarmCoordActive();
	int spawnSectorCounts[ horde::SPAWN_SECTORS ];
	int totalActiveMonsters = 0;
	memset( spawnSectorCounts, 0, sizeof( spawnSectorCounts ) );
	if ( swarmCoord && numFighters > 0 ) {
		for ( int mIdx = 0; mIdx < monsters.Num(); mIdx++ ) {
			const idAI *m = monsters[ mIdx ].Monster();
			if ( m == NULL || m->health <= 0 || m->aifl.dead ) {
				continue;
			}
			const idVec3 d = m->GetPhysics()->GetOrigin() - clusterCenter;
			spawnSectorCounts[ horde::AngleToSector( d.x, d.y, horde::SPAWN_SECTORS ) ]++;
			totalActiveMonsters++;
		}
	}

	struct candidate_t {
		idVec3	origin;
		int		spot;
		int		tier;		// 0 far, 1 a fighter could hear it, 2 anywhere, 3 no route
		float	score;
	};
	idList<candidate_t> candidates;
	candidates.SetGranularity( 32 );
	for ( int i = 0; i < spots.Num(); i++ ) {
		if ( spots[ i ] == NULL ) {
			continue;
		}
		idVec3 base = spots[ i ]->GetPhysics()->GetOrigin();
		if ( !HordeDropToFloor( hull, base ) ) {
			continue;
		}
		// a spot taken by the last arrival: a step to the side (never for a boss)
		idVec3 point = base;
		bool clear = SpotIsClear( point, hull );
		for ( int side = 0; side < 4 && !clear && !boss; side++ ) {
			const float angle = ( side + rng.Float() ) * ( idMath::TWO_PI / 4.0f );
			point = base + idVec3( idMath::Cos( angle ), idMath::Sin( angle ), 0.0f ) * HORDE_SPAWN_STEP;
			clear = HordeDropToFloor( hull, point ) && SpotIsClear( point, hull );
		}
		if ( !clear || aas->PointReachableAreaNum( point, hull, AREA_REACHABLE_WALK ) == 0 ) {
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
		if ( numFighters > 0 && nearest < HORDE_SPAWN_HARD_MIN ) {
			continue;
		}
		// Quake 2's PHS keeps MMREX's spawns to the rooms around the fighters;
		// in an open arena a PVS covers nearly everything, so a spot is only
		// heard when a fighter is also a short walk from it
		const int route = SpotRouteToFighters( aas, point, flying );
		const bool reachable = route > 0;
		heard = heard && reachable && route * 3.0f <= HORDE_SPAWN_HEAR_WALK;
		candidate_t c;
		c.origin = point;
		c.spot = i;
		c.tier = !reachable ? 3 : ( heard && !watched && nearest >= farDist ) ? 0 : heard ? 1 : 2;
		const float lift = flying ? ( point.z - clusterZ ) * 0.25f : 0.0f;
		const float reach = numFighters > 0 ? nearest : HORDE_SPAWN_SCORE_DIST;
		c.score = idMath::ClampFloat( 0.0f, 1.0f, ( reach + lift ) / HORDE_SPAWN_SCORE_DIST ) - ( seen ? 1.25f : 0.0f ) -
			SpotHeat( i ) * 0.35f;
		if ( swarmCoord ) {
			const int sec = numFighters > 0 ?
				horde::AngleToSector( point.x - clusterCenter.x, point.y - clusterCenter.y, horde::SPAWN_SECTORS ) : -1;
			c.score += horde::SpawnSwarmAdjustment( swarm, SpotTraffic( i ), sec >= 0 ? spawnSectorCounts[ sec ] : 0, totalActiveMonsters );
		}
		candidates.Append( c );
	}
	for ( int f = 0; f < numFighters; f++ ) {
		gameLocal.pvs.FreeCurrentPVS( hearing[ f ] );
	}

	// the best tier there is, then the finalists within the window of its best score
	int tier = 4;
	for ( int i = 0; i < candidates.Num(); i++ ) {
		tier = Min( tier, candidates[ i ].tier );
	}
	if ( tier > 3 || ( tier == 3 && insist ) ) {
		return false;
	}
	float best = -idMath::INFINITY;
	for ( int i = 0; i < candidates.Num(); i++ ) {
		if ( candidates[ i ].tier == tier ) {
			best = Max( best, candidates[ i ].score );
		}
	}
	int finalists[ 256 ];
	int numFinalists = 0;
	for ( int i = 0; i < candidates.Num() && numFinalists < 256; i++ ) {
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
	fc.ringCacheOrigin = fc.origin;
	fc.ringCacheTime = gameLocal.time;
	fc.ringValidMask = 0u;

	idAAS *aas = gameLocal.GetAAS( "aas48" );
	if ( aas == NULL || aas->GetSettings() == NULL ) {
		aas = gameLocal.GetAAS( "aas32" );
	}
	if ( aas == NULL || aas->GetSettings() == NULL ) {
		return;
	}
	const idBounds &hull = aas->GetSettings()->boundingBoxes[ 0 ];
	const idBounds probe = HordeProbeBounds( aas );
	const idVec3 startTrace = fc.origin + idVec3( 0.0f, 0.0f, 28.0f );

	for ( int s = 0; s < horde::MELEE_RING_SLOTS; s++ ) {
		const float angle = horde::SectorCenterAngle( s, horde::MELEE_RING_SLOTS );
		const idVec3 dir( idMath::Cos( angle ), idMath::Sin( angle ), 0.0f );
		idVec3 candidate = fc.origin + dir * swarm.meleeRingRadius;

		// Do not place a surround slot on the far side of a wall or pillar.
		trace_t wallTr;
		gameLocal.TracePoint( fighter, wallTr, startTrace, candidate + idVec3( 0.0f, 0.0f, 28.0f ), MASK_SOLID, fighter );
		if ( wallTr.fraction < 1.0f ) {
			const float pull = Max( 36.0f, wallTr.fraction * swarm.meleeRingRadius - 18.0f );
			if ( pull < 40.0f ) {
				continue;
			}
			candidate = fc.origin + dir * pull;
		}

		// Drop onto a nearby walkable floor (never off a lethal drop/ledge).
		trace_t floorTr;
		const idVec3 top = candidate + idVec3( 0.0f, 0.0f, 24.0f );
		gameLocal.TraceBounds( fighter, floorTr, top, candidate - idVec3( 0.0f, 0.0f, 44.0f ), hull, MASK_SOLID, fighter );
		if ( floorTr.fraction <= 0.0f || floorTr.fraction >= 1.0f ) {
			continue;
		}
		candidate = floorTr.endpos + idVec3( 0.0f, 0.0f, 1.0f );
		if ( idMath::Fabs( candidate.z - fc.origin.z ) > 42.0f ) {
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
	for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
		hulls[ sz ] = gameLocal.GetAAS( horde::AasSizeName( sz ) );
		if ( hulls[ sz ] != NULL && hulls[ sz ]->GetSettings() != NULL ) {
			probes[ sz ] = HordeProbeBounds( hulls[ sz ] );
		}
	}

	for ( int c = 0; c < MAX_CLIENTS; c++ ) {
		hordeFighterCrowd_t &fc = fighterCrowd[ c ];
		fc.active = false;
		fc.isolated = false;
		fc.meleeLoad = 0.0f;
		fc.rangedLoad = 0.0f;
		memset( fc.ringSlotCount, 0, sizeof( fc.ringSlotCount ) );
		memset( fc.rangedSectorCount, 0, sizeof( fc.rangedSectorCount ) );
		memset( fc.meleeSectorCount, 0, sizeof( fc.meleeSectorCount ) );
		for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
			fc.aasArea[ sz ] = 0;
		}

		if ( c >= gameLocal.numClients ) {
			continue;
		}
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		fc.active = true;
		fc.origin = p->GetPhysics()->GetOrigin();
		fc.viewYawRad = DEG2RAD( p->viewAngles.yaw );
		fc.healthFrac = idMath::ClampFloat( 0.0f, 1.0f, float( p->health ) / 100.0f );
		for ( int sz = 0; sz < horde::AAS_SIZE_COUNT; sz++ ) {
			if ( hulls[ sz ] != NULL && hulls[ sz ]->GetSettings() != NULL ) {
				fc.aasArea[ sz ] = hulls[ sz ]->PointReachableAreaNum( fc.origin, probes[ sz ], AREA_REACHABLE_WALK );
			}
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
		return;
	}

	struct meleeEntry_t {
		int		index;
		int		fighterSlot;
		float	distSqr;
	};
	meleeEntry_t entries[ 64 ];
	int numEntries = 0;

	for ( int i = 0; i < monsters.Num(); i++ ) {
		hordeMonster_t &record = monsters[ i ];
		record.ringOverflow = false;
		idAI *m = record.Monster();
		if ( m == NULL || m->health <= 0 || m->aifl.dead || !record.usesMeleeRing ) {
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
			const float rawDistSqr = ( m->GetPhysics()->GetOrigin() - fighterCrowd[ target->entityNumber ].origin ).LengthSqr();
			// Give pure-melee rushers a modest inner-ring priority over hybrid
			// melee+ranged monsters so overflow falls on monsters that can fire
			// from the outer ring instead of standing idle.
			entries[ numEntries ].distSqr = rawDistSqr + ( m->HordeHasRangedAttack() ? Square( 96.0f ) : 0.0f );
			numEntries++;
		}
	}

	// Insertion sort by distance to fighter (N <= 64): closest claim inner slots first.
	for ( int i = 1; i < numEntries; i++ ) {
		const meleeEntry_t key = entries[ i ];
		int j = i - 1;
		while ( j >= 0 && entries[ j ].distSqr > key.distSqr ) {
			entries[ j + 1 ] = entries[ j ];
			j--;
		}
		entries[ j + 1 ] = key;
	}

	for ( int i = 0; i < numEntries; i++ ) {
		hordeMonster_t &record = monsters[ entries[ i ].index ];
		idAI *m = record.Monster();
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
idPlayer *rvHordeGameState::ChooseTarget( idAI *monster, const hordeMonster_t &record, const int *hunters, bool &reachable, int &queriesUsed ) {
	idPlayer *nearest = NULL;
	idPlayer *best = NULL;
	float nearestDist = idMath::INFINITY;
	float bestCost = idMath::INFINITY;
	idEntity *current = monster->GetEnemy();
	idEntity *attacker = monster->HordeLastAttacker( HORDE_THREAT_MSEC );
	const bool swarmCoord = SwarmCoordActive();
	const int tableSize = record.boss >= 0 ? horde::bossProfiles[ record.boss ].aasSize :
		( record.type >= 0 && record.type < horde::NUM_MONSTER_TYPES ? horde::monsterTypes[ record.type ].aasSize : -1 );
	const float selfWeight = horde::RoleLoadWeight( record.swarmRole );
	bool anyHidden = false;

	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		// an invisible fighter is no choice while it stays hidden
		if ( p->HiddenFromMonsters( monster->GetEyePosition() ) ) {
			anyHidden = true;
			continue;
		}
		const idVec3 &goal = p->GetPhysics()->GetOrigin();
		const float dist = ( goal - monster->GetPhysics()->GetOrigin() ).Length();
		if ( dist < nearestDist ) {
			nearestDist = dist;
			nearest = p;
		}

		const bool canShoot = monster->HordeCanShoot( p, dist );
		int route = 0;
		if ( !canShoot ) {
			const int cachedArea = ( tableSize >= 0 && tableSize < horde::AAS_SIZE_COUNT &&
				monster->aas == gameLocal.GetAAS( horde::AasSizeName( tableSize ) ) ) ? fighterCrowd[ c ].aasArea[ tableSize ] : 0;
			route = RouteTime( monster, goal, cachedArea );
			queriesUsed++;
			if ( route <= 0 ) {
				continue;
			}
		}

		float cost;
		if ( swarmCoord ) {
			const hordeFighterCrowd_t &fc = fighterCrowd[ c ];
			horde::targetCandidate_t cand;
			cand.canShoot = canShoot;
			cand.fireLaneClear = canShoot ? !monster->HordeLineOfFireBlockedByAlly( monster->GetEyePosition(), p ) : true;
			cand.distance = dist;
			cand.routeTime = route;
			cand.healthFrac = fc.active ? fc.healthFrac : idMath::ClampFloat( 0.0f, 1.0f, float( p->health ) / 100.0f );
			cand.isolated = fc.active && fc.isolated;
			cand.meleeLoad = fc.meleeLoad - ( ( p == current && record.usesMeleeRing ) ? selfWeight : 0.0f );
			cand.rangedLoad = fc.rangedLoad - ( ( p == current && !record.usesMeleeRing ) ? selfWeight : 0.0f );
			cand.isCurrent = ( p == current );
			cand.isDirectAttacker = ( p == attacker );
			cand.isPackThreat = fc.packThreatTime > 0 && ( gameLocal.time - fc.packThreatTime ) <= HORDE_PACK_THREAT_MSEC;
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
	const idVec3 &slotPos = fc.ringPos[ record->ringSlot ];
	const float distToFighter = ( myOrg - fc.origin ).ToVec2().Length();
	const float distToSlot = ( myOrg - slotPos ).ToVec2().Length();

	// Once in striking proximity on our slot's side, collapse directly onto the
	// fighter so ReachedPos and melee attacks trigger immediately without ever
	// stalling on an outer waypoint (hybrid overflow monsters still fire their
	// ranged fallback while wrapping wide around the flank beyond 156 u).
	if ( distToFighter <= monster->combat.meleeRange + 24.0f ||
		( distToFighter <= monster->combat.meleeRange + 56.0f && distToSlot < 52.0f ) ) {
		return false;
	}

	const bool useOuterArc = record->ringOverflow && distToFighter > swarm.meleeOuterRadius + 16.0f;
	const float slotAngle = horde::SectorCenterAngle( record->ringSlot, horde::MELEE_RING_SLOTS );
	const float ringRadius = Max( swarm.meleeRingRadius, monster->GetPhysics()->GetBounds().Size().x * 0.5f + 36.0f );
	float wx = 0.0f, wy = 0.0f;
	const bool arcOrOuter = horde::ComputeFlankApproach2D( swarm, fc.origin.x, fc.origin.y, myOrg.x, myOrg.y,
		slotAngle, ringRadius, useOuterArc, wx, wy );

	if ( arcOrOuter && ( ( wx - myOrg.x ) * ( wx - myOrg.x ) + ( wy - myOrg.y ) * ( wy - myOrg.y ) ) > Square( 52.0f ) ) {
		idVec3 candidate( wx, wy, fc.origin.z + 20.0f );
		const idBounds &hull = monster->aas->GetSettings() != NULL ?
			monster->aas->GetSettings()->boundingBoxes[ 0 ] : monster->GetPhysics()->GetBounds();
		if ( HordeDropToFloor( hull, candidate ) && idMath::Fabs( candidate.z - fc.origin.z ) <= 128.0f ) {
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

	// Distance to nearest other ranged Horde monster (or its claimed destination).
	float nearestRanged = 1000.0f;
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
		const float d = ( otherPos - candidate ).ToVec2().Length();
		if ( d < nearestRanged ) {
			nearestRanged = d;
		}
	}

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
idAI *rvHordeGameState::SpawnMonster( const char *classname, int type, int boss, bool champion ) {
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
	if ( !FindReachingSpawnPoint( aas, dict->GetBool( "flying" ), origin, angles, boss >= 0, false, &spawnSpot ) ) {
		return NULL;
	}

	const int naturalHealth = dict->GetInt( "health", "100" );
	int health = naturalHealth;
	if ( boss >= 0 ) {
		health = horde::BossHealth( settings, boss, naturalHealth, fightersAtWaveStart, roundNumber );
	} else if ( champion ) {
		health = horde::ChampionHealth( settings, naturalHealth, roundNumber );
	}
	// si_hordeDifficulty: tougher or softer monsters
	const int difficulty = HordeDifficulty();
	health = Max( 1, (int)( health * hordeDifficultyHealth[ difficulty ] + 0.5f ) );

	idDict args;
	args.Set( "classname", classname );
	args.SetVector( "origin", origin );
	args.SetFloat( "angle", angles.yaw );
	args.Set( "name", va( "horde_w%d_%d", roundNumber, gameLocal.time ) );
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
	args.SetFloat( "awareRange", 1024.0f );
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
	const float rangedMax = dict->GetFloat( "action_rangedAttack_maxRange", "0" );
	if ( rangedMax > 0.0f ) {
		args.SetFloat( "action_rangedAttack_maxRange", Min( rangedMax * 1.5f, HORDE_MAX_RANGE ) );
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
	} else if ( champion ) {
		monster->SetHordeMarker( idAI::HORDE_MARKER_CHAMPION );
		damageScale *= horde::ChampionDamageMult( settings, naturalHealth );
	}
	monster->SetHordeDamageScale( damageScale );

	if ( spawnSpot >= 0 && spawnSpot < HORDE_MAX_SPOTS ) {
		spotTraffic[ spawnSpot ] = horde::BumpSpawnTraffic( swarm, SpotTraffic( spawnSpot ) );
	}

	const int typeFlags = ( type >= 0 && type < horde::NUM_MONSTER_TYPES ) ? horde::monsterTypes[ type ].flags : 0;
	const bool hasRangedTactic = ( monster->combat.tacticalMaskAvailable & AITACTICAL_RANGED_BIT ) != 0;

	hordeMonster_t record;
	record.spawnId = gameLocal.GetSpawnId( monster );
	record.type = type;
	record.boss = boss;
	record.champion = champion;
	record.counted = true;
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
	record.swarmRole = horde::ClassifySwarmRole( boss >= 0, ( typeFlags & horde::MF_HEAVY ) != 0, hasRangedTactic, ( typeFlags & horde::MF_MELEE ) != 0 );
	record.usesMeleeRing = horde::RoleUsesMeleeRing( record.swarmRole, hasRangedTactic );
	record.ringSlot = -1;
	record.ringOverflow = false;
	record.flankSign = nextFlankSign;
	nextFlankSign = -nextFlankSign;
	record.lastRetargetTime = 0;
	record.lastTrackTime = 0;
	record.crowdBlockedMsec = 0;
	monsters.Append( record );
	monstersAlive++;
	spawnedThisWave++;
	return monster;
}

/*
================
rvHordeGameState::FindRecord
================
*/
rvHordeGameState::hordeMonster_t *rvHordeGameState::FindRecord( idAI *monster ) {
	for ( int i = 0; i < monsters.Num(); i++ ) {
		if ( monsters[ i ].Monster() == monster ) {
			return &monsters[ i ];
		}
	}
	return NULL;
}

const rvHordeGameState::hordeMonster_t *rvHordeGameState::FindRecord( const idAI *monster ) const {
	for ( int i = 0; i < monsters.Num(); i++ ) {
		if ( monsters[ i ].Monster() == monster ) {
			return &monsters[ i ];
		}
	}
	return NULL;
}

/*
================
rvHordeGameState::UpdateMonsters

Keeps the alive count honest, removes corpses after g_hordeCorpseTime, and
points every monster without a target at a fighter: a Horde monster knows
where the fighters are.
================
*/
void rvHordeGameState::UpdateMonsters( void ) {
	PinTestTarget();
	const int corpseMsec = SEC2MS( g_hordeCorpseTime.GetInteger() );
	const int retargetMsec = SEC2MS( g_hordeRetargetTime.GetInteger() );
	const bool swarmCoord = SwarmCoordActive();
	const int nudgeDelay = swarmCoord ? HORDE_NUDGE_SWARM_MSEC : HORDE_NUDGE_MSEC;

	// Prune gone entities and expired corpses first so crowd tallies see only active monsters.
	int alive = 0;
	for ( int i = monsters.Num() - 1; i >= 0; i-- ) {
		hordeMonster_t &record = monsters[ i ];
		idAI *monster = record.Monster();
		if ( monster == NULL ) {
			monsters.RemoveIndex( i );
			continue;
		}
		if ( monster->health <= 0 || monster->aifl.dead ) {
			if ( record.deathTime == 0 ) {
				record.deathTime = gameLocal.time;
			}
			if ( gameLocal.time - record.deathTime >= corpseMsec ) {
				monster->PostEventMS( &EV_Remove, 0 );
				monsters.RemoveIndex( i );
			}
			continue;
		}
		if ( record.counted ) {
			alive++;
		}
	}

	// Build fighter crowd loads, cached AAS areas, sector counts and surround rings.
	RefreshFighterCrowd();

	// Legacy per-fighter hunter count for ChooseTarget when g_hordeSwarmCoord is 0.
	int hunters[ MAX_CLIENTS ];
	memset( hunters, 0, sizeof( hunters ) );
	for ( int i = 0; i < monsters.Num(); i++ ) {
		const idAI *monster = monsters[ i ].Monster();
		const idEntity *target = monster != NULL && monster->health > 0 ? const_cast< idAI * >( monster )->GetEnemy() : NULL;
		if ( target != NULL && target->entityNumber >= 0 && target->entityNumber < MAX_CLIENTS ) {
			hunters[ target->entityNumber ]++;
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
		const bool recentHit = monster->HordeLastAttacker( 500 ) != NULL &&
			( record.lastRetargetTime == 0 || gameLocal.time - record.lastRetargetTime >= 500 );
		const bool urgent = enemyGone || record.lastRetargetTime == 0 || recentHit;

		const int phase = gameLocal.time + monster->entityNumber * 97;
		bool retargetDue = false;
		bool trackDue = false;
		if ( swarmCoord ) {
			const int period = Min( HORDE_TRACK_MSEC, Max( 250, retargetMsec ) );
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
					budget.Spend( queriesUsed );
				}
				record.lastRetargetTime = gameLocal.time;
				nextCursor = ( i + 1 ) % count;

				const float weight = horde::RoleLoadWeight( record.swarmRole );
				// its fighter turned invisible and nobody else is in view: it loses
				// them, as Quake 2's monsters do, until one shows itself or hurts it
				if ( best == NULL && enemy != NULL && enemy->IsType( idPlayer::GetClassType() ) &&
					static_cast< idPlayer * >( enemy )->HiddenFromMonsters( monster->GetEyePosition() ) ) {
					if ( enemy->entityNumber >= 0 && enemy->entityNumber < MAX_CLIENTS ) {
						hunters[ enemy->entityNumber ]--;
						if ( record.usesMeleeRing ) {
							fighterCrowd[ enemy->entityNumber ].meleeLoad = Max( 0.0f, fighterCrowd[ enemy->entityNumber ].meleeLoad - weight );
						} else {
							fighterCrowd[ enemy->entityNumber ].rangedLoad = Max( 0.0f, fighterCrowd[ enemy->entityNumber ].rangedLoad - weight );
						}
					}
					monster->ClearEnemy();
					enemy = NULL;
				}
				if ( best != NULL && best != enemy ) {
					if ( enemy != NULL && enemy->entityNumber >= 0 && enemy->entityNumber < MAX_CLIENTS ) {
						hunters[ enemy->entityNumber ]--;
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

		// progress, for stall recovery
		bool progressed = false;
		if ( ( monster->GetPhysics()->GetOrigin() - record.lastProgressOrigin ).LengthSqr() > Square( 48.0f ) ) {
			record.lastProgressOrigin = monster->GetPhysics()->GetOrigin();
			record.lastProgressTime = gameLocal.time;
			progressed = true;
		}
		// a monster that has been running for nudgeDelay without getting
		// anywhere is pressed against a wall or another monster: it drops that
		// move and chooses again (do not count attack/pain actions as moving stalls)
		const bool pausedForAction = swarmCoord && monster->aifl.action;
		if ( progressed || !monster->move.fl.moving || pausedForAction ) {
			record.movingSince = gameLocal.time;
		} else if ( gameLocal.time - record.movingSince >= nudgeDelay && monster->HordeNudge() ) {
			record.movingSince = gameLocal.time;
			record.nudgeCount++;
			if ( swarmCoord ) {
				// Flip flank side and release current ring slot so the monster breaks
				// out around the opposite side instead of repeating the same jammed lane.
				record.flankSign = -record.flankSign;
				record.ringSlot = -1;
			}
			nudges++;
			gameLocal.DPrintf( "Horde: %s was stuck moving; choosing again\n", monster->GetName() );
		}
	}

	retargetCursor = nextCursor;
	AssignRingSlots();
	monstersAlive = alive;
}

/*
================
rvHordeGameState::RecoverStalls

A monster that has not moved for g_hordeStallTime and that no fighter can see
is moved to a fresh spawn, so a wave can never be held hostage by a monster
wedged out of reach. So is a stranded one, which has found no fighter it can
see or get to for HORDE_STRANDED_HIDDEN retarget checks while out of sight,
or HORDE_STRANDED_ANYWHERE in sight: it goes where it can reach a fighter.
================
*/
void rvHordeGameState::RecoverStalls( void ) {
	const int stallMsec = SEC2MS( g_hordeStallTime.GetInteger() );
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
		if ( stalled ) {
			record.lastProgressTime = gameLocal.time;
		}
		if ( gameLocal.InPlayerPVS( monster ) && record.strandedTicks < HORDE_STRANDED_ANYWHERE ) {
			continue;
		}
		idVec3 origin;
		idAngles angles;
		if ( FindReachingSpawnPoint( monster->aas, monster->move.moveType == MOVETYPE_FLY, origin, angles, record.boss >= 0, stranded ) ) {
			monster->Teleport( origin, angles, NULL );
			PlayArrivalEffect( origin );
			monster->HordeNudge();
			record.lastProgressOrigin = origin;
			record.lastProgressTime = gameLocal.time;
			record.strandedTicks = 0;
			stallRecoveries++;
			gameLocal.DPrintf( "Horde: moved %s %s\n", stranded ? "stranded" : "stalled", monster->GetName() );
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
		monsters.RemoveIndex( i );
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
	// Record pack-threat call-for-help when a fighter inflicts meaningful damage
	// (or hits a champion/boss) so nearby monsters weigh rallying onto that threat.
	if ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) &&
		attacker->entityNumber >= 0 && attacker->entityNumber < MAX_CLIENTS ) {
		const hordeMonster_t *rec = FindRecord( monster );
		if ( damage >= 15 || ( rec != NULL && ( rec->boss >= 0 || rec->champion || rec->swarmRole == horde::SWARM_ROLE_HEAVY ) ) ) {
			fighterCrowd[ attacker->entityNumber ].packThreatTime = gameLocal.time;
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
	// a monster killed straight after it arrived warms its spawn spot (MMREX's heat)
	if ( record->spawnSpot >= 0 && record->spawnSpot < HORDE_MAX_SPOTS && gameLocal.time - record->spawnTime < HORDE_HEAT_MSEC ) {
		spotHeat[ record->spawnSpot ] = Min( HORDE_HEAT_MAX, SpotHeat( record->spawnSpot ) + 1.0f );
	}

	idPlayer *killer = ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) ? static_cast< idPlayer * >( attacker ) : NULL;
	gameLocal.DPrintf( "Horde: %s killed by %s\n", monster->GetName(), attacker != NULL ? attacker->GetName() : "nothing" );
	if ( killer != NULL && !killer->spectating ) {
		const int points = record->boss >= 0 ? 10 : ( record->champion ? 3 : 1 );
		gameLocal.mpGame.AddPlayerScore( killer, points );
		if ( killer->entityNumber >= 0 && killer->entityNumber < MAX_CLIENTS ) {
			waveKills[ killer->entityNumber ]++;
		}
	}
	if ( record->boss >= 0 ) {
		gameLocal.mpGame.CenterPrint( -1, "#str_41415" );
		gameLocal.mpGame.AnnounceTo( -1, AS_HORDE_BOSS_DEFEATED );	// openQ4
	}

	DropReward( monster, *record );

	// kills earn an eliminated fighter back; a boss earns it outright
	if ( record->counted ) {
		killsTowardRally += record->boss >= 0 ? Max( 1, g_hordeRallyKills.GetInteger() ) : 1;
		Rally();
	}
}

/*
================
rvHordeGameState::Rally

g_hordeRallyKills monster kills bring one eliminated fighter back, at most
once per wave, so a wave is not lost to one unlucky moment.
================
*/
void rvHordeGameState::Rally( void ) {
	const int needed = g_hordeRallyKills.GetInteger();
	if ( needed <= 0 || ralliesThisWave >= 1 || killsTowardRally < needed || roundState != RS_ACTIVE ) {
		return;
	}
	for ( int i = 0; i < gameLocal.numClients; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) || !IsEliminated( i ) ) {
			continue;
		}
		idPlayer *p = static_cast< idPlayer * >( ent );
		if ( p->wantSpectate ) {
			continue;
		}
		SetEliminated( i, false );
		lives[ i ] = 1;
		p->ServerSpectate( false );
		killsTowardRally = 0;
		ralliesThisWave++;
		gameLocal.mpGame.CenterPrint( -1, "#str_41418", idMultiplayerGame::CPARM_CLIENT, i );
		gameLocal.mpGame.AnnounceTo( i, AS_HORDE_BACK_IN_FIGHT );	// openQ4
		return;
	}
}

/*
================
rvHordeGameState::DropReward
================
*/
void rvHordeGameState::DropReward( idAI *monster, const hordeMonster_t &record ) {
	const bool rich = record.boss >= 0 || record.champion;
	if ( !rich && rng.Float() >= g_hordeDropChance.GetFloat() ) {
		return;
	}
	const char *classname = rich ?
		hordeRichDrops[ rng.Int( sizeof( hordeRichDrops ) / sizeof( hordeRichDrops[ 0 ] ) ) ] :
		hordeDrops[ rng.Int( sizeof( hordeDrops ) / sizeof( hordeDrops[ 0 ] ) ) ];
	if ( gameLocal.FindEntityDefDict( classname, false ) == NULL ) {
		return;
	}
	idDict args;
	args.Set( "classname", classname );
	args.Set( "dropped", "1" );
	args.Set( "no_respawn", "1" );
	args.SetVector( "origin", monster->GetPhysics()->GetAbsBounds().GetCenter() );
	args.SetFloat( "angle", 360.0f * rng.Float() );
	idEntity *item = NULL;
	if ( gameLocal.SpawnEntityDef( args, &item ) && item != NULL ) {
		const float angle = rng.Float() * idMath::TWO_PI;
		item->GetPhysics()->SetLinearVelocity( idVec3( idMath::Cos( angle ) * 100.0f, idMath::Sin( angle ) * 100.0f, 200.0f ) );
		item->PostEventMS( &EV_Remove, HORDE_DROP_REMOVE_MSEC );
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
	lives[ i ] = Max( 0, lives[ i ] - 1 );
	if ( lives[ i ] > 0 ) {
		gameLocal.mpGame.CenterPrint( i, "#str_41417", idMultiplayerGame::CPARM_INT, lives[ i ] );
		if ( lives[ i ] == 1 ) {
			gameLocal.mpGame.AnnounceTo( i, AS_HORDE_LAST_LIFE );	// openQ4
		}
		return;
	}
	SetEliminated( i, true );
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
		lives[ player->entityNumber ] = 0;
		waveKills[ player->entityNumber ] = 0;
		waveDeaths[ player->entityNumber ] = 0;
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
			gameLocal.mpGame.RemoveAnnouncerSound( AS_ROUND_PREPARE );
			gameLocal.mpGame.RemoveAnnouncerSound( waveCue );
			gameLocal.mpGame.RemoveAnnouncerSoundRange( AS_NUMBER_1, AS_NUMBER_20 );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_THREE );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_TWO );
			gameLocal.mpGame.RemoveAnnouncerSound( AS_GENERAL_ONE );
			gameLocal.mpGame.ScheduleAnnouncerSound( waveCue, gameLocal.time );
			if ( waveCue == AS_HORDE_WAVE_WORD ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( number, gameLocal.time );
			}
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_THREE, roundStateTime - 3000 );
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_TWO, roundStateTime - 2000 );
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_ONE, roundStateTime - 1000 );
			break;
		}
		case RS_ACTIVE: {
			localPlayer->GUIMainNotice( common->GetLocalizedString( "#str_41332" ) );
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_ROUND_FIGHT, gameLocal.time );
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
	invalidState.monstersAlive = -1;
	invalidState.waveBoss = -2;
	invalidState.waveTheme = -1;
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		invalidState.lives[ i ] = -1;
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
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		if ( lives[ i ] != previous->lives[ i ] ) {
			outMsg.WriteByte( MSG_HORDE_LIVES );
			outMsg.WriteByte( i );
			outMsg.WriteByte( idMath::ClampInt( 0, 255, lives[ i ] ) );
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
		switch ( index ) {
			case 0:		// MSG_ROUND_STATE
				roundState = (roundState_t)inMsg.ReadByte();
				break;
			case 1:		// MSG_ROUND_NUMBER
				roundNumber = inMsg.ReadByte();
				break;
			case 2:		// MSG_ROUND_STARTTIME
				roundStartTime = inMsg.ReadLong();
				break;
			case 3:		// MSG_ROUND_STATETIME
				roundStateTime = inMsg.ReadLong();
				break;
			case 4:		// MSG_ROUND_WINNER
				roundWinner = inMsg.ReadChar();
				break;
			case MSG_HORDE_ALIVE:
				monstersAlive = inMsg.ReadShort();
				break;
			case MSG_HORDE_SPAWNING:
				waveSpawning = inMsg.ReadByte() != 0;
				break;
			case MSG_HORDE_BOSS:
				waveBoss = inMsg.ReadChar();
				break;
			case MSG_HORDE_THEME:
				waveTheme = inMsg.ReadByte();
				break;
			case MSG_HORDE_LIVES: {
				const int client = inMsg.ReadByte();
				const int count = inMsg.ReadByte();
				if ( client >= 0 && client < MAX_CLIENTS ) {
					lives[ client ] = count;
				}
				break;
			}
			default:
				gameLocal.Error( "rvHordeGameState::UnpackState() - Unknown data identifier '%d'\n", index );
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
		waveBoss != rhs.waveBoss || waveTheme != rhs.waveTheme ) {
		return false;
	}
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		if ( lives[ i ] != rhs.lives[ i ] ) {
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
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		lives[ i ] = rhs.lives[ i ];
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
	for ( size_t i = 0; i < sizeof( hordeDrops ) / sizeof( hordeDrops[ 0 ] ); i++ ) {
		gameLocal.FindEntityDef( hordeDrops[ i ], false );
		declManager->FindEffect( HORDE_ARRIVAL_FX, false );
	}
	for ( size_t i = 0; i < sizeof( hordeRichDrops ) / sizeof( hordeRichDrops[ 0 ] ); i++ ) {
		gameLocal.FindEntityDef( hordeRichDrops[ i ], false );
	}
	declManager->FindMaterial( "models/quaddamage_overlay", false );
	declManager->FindMaterial( "models/haste_overlay", false );
}
