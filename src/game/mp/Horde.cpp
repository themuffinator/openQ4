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
static const int HORDE_REACH_TRIES			= 6;
static const float HORDE_MAX_RANGE			= 2000.0f;
static const float HORDE_FOV				= 200.0f;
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
SpotRouteToFighters

The AAS travel time from origin to the nearest living fighter for a monster of
aas's hull, 0 when it can reach none, 1 when there is no fighter to reach. The probe matches
idAI::PointReachableAreaNum, and the travel flags those a Horde monster
moves with.
================
*/
static int SpotRouteToFighters( idAAS *aas, const idVec3 &origin, bool flying ) {
	idVec3 size = aas->GetSettings()->boundingBoxes[ 0 ][ 1 ] * 2.0f;
	idBounds probe;
	probe[ 0 ] = -size;
	size.z = 32.0f;
	probe[ 1 ] = size;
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
		const int time = !toArea ? 0 : toArea == fromArea ? 1 : aas->TravelTimeToGoalArea( fromArea, origin, toArea, travelFlags );
		if ( time > 0 && ( soonest == 0 || time < soonest ) ) {
			soonest = time;
		}
	}
	return anyFighter ? soonest : 1;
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
	settings.pointsBase = g_hordePointsBase.GetInteger();
	settings.pointsPerWave = g_hordePointsPerWave.GetInteger();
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
rvHordeGameState::TestTargetActive
================
*/
bool rvHordeGameState::TestTargetActive( void ) const {
	return g_hordeTestTarget.GetBool();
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
rvHordeGameState::FindReachingSpawnPoint

A spawn point a monster can get from to a fighter. An arena's floors are
joined by jump pads and teleporters, which monster navigation cannot use, so
a monster placed on the wrong floor would never reach anyone. With insist
false the last candidate is taken anyway when none reaches, so a fighter
holding an unreachable spot does not stop the wave from spawning.
================
*/
bool rvHordeGameState::FindReachingSpawnPoint( idAAS *aas, bool flying, idVec3 &origin, idAngles &angles, bool boss, bool insist ) {
	const idBounds &hull = aas->GetSettings()->boundingBoxes[ 0 ];
	bool found = false;
	int bestTime = 0;
	for ( int tries = 0; tries < HORDE_REACH_TRIES; tries++ ) {
		idVec3 candidate;
		idAngles candidateAngles;
		if ( !FindSpawnPoint( hull, candidate, candidateAngles, boss ) ||
			aas->PointReachableAreaNum( candidate, hull, AREA_REACHABLE_WALK ) == 0 ) {
			continue;
		}
		// of the candidates, the one with the shortest walk to a fighter (each is
		// already g_hordeSpawnMinDist from them): monsters arrive into the fight
		// instead of across the map from it
		const int time = SpotRouteToFighters( aas, candidate, flying );
		if ( !found || ( time > 0 && ( bestTime == 0 || time < bestTime ) ) ) {
			origin = candidate;
			angles = candidateAngles;
			found = true;
			bestTime = time;
		}
	}
	return found && ( bestTime > 0 || !insist );
}

/*
================
rvHordeGameState::ChooseTarget

The fighter a monster should go after. Each fighter it can fight costs what it
takes to reach a fight with them: nothing much when it can shoot them from
where it stands, otherwise the walk there (AAS travel time, about a third of
the distance). Each other monster already on that fighter adds to the cost so
the monsters spread out, the one it has gets a little off so it does not flip
between two, and the fighter who just hurt it a lot off. A fighter it can
neither shoot nor reach is no choice at all; with no such choice it takes the
nearest fighter and reachable is false.
================
*/
idPlayer *rvHordeGameState::ChooseTarget( idAI *monster, const int *hunters, bool &reachable ) const {
	idPlayer *nearest = NULL;
	idPlayer *best = NULL;
	float nearestDist = idMath::INFINITY;
	float bestCost = idMath::INFINITY;
	idEntity *current = monster->GetEnemy();
	idEntity *attacker = monster->HordeLastAttacker( HORDE_THREAT_MSEC );
	for ( int c = 0; c < gameLocal.numClients; c++ ) {
		idPlayer *p = HordeFighter( gameLocal.entities[ c ] );
		if ( p == NULL ) {
			continue;
		}
		const idVec3 &goal = p->GetPhysics()->GetOrigin();
		const float dist = ( goal - monster->GetPhysics()->GetOrigin() ).Length();
		if ( dist < nearestDist ) {
			nearestDist = dist;
			nearest = p;
		}
		float cost;
		if ( monster->HordeCanShoot( p, dist ) ) {
			cost = dist / 6.0f;
		} else {
			const int route = monster->HordeRouteTime( goal );
			if ( route <= 0 ) {
				continue;
			}
			cost = (float)route;
		}
		cost += HORDE_CROWD_COST * ( hunters[ c ] - ( p == current ? 1 : 0 ) );
		if ( p == current ) {
			cost -= HORDE_KEEP_BONUS;
		}
		if ( p == attacker ) {
			cost -= HORDE_THREAT_BONUS;
		}
		if ( cost < bestCost ) {
			bestCost = cost;
			best = p;
		}
	}
	reachable = best != NULL;
	return best != NULL ? best : nearest;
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
	if ( !FindReachingSpawnPoint( aas, dict->GetBool( "flying" ), origin, angles, boss >= 0, false ) ) {
		return NULL;
	}

	const int naturalHealth = dict->GetInt( "health", "100" );
	int health = naturalHealth;
	if ( boss >= 0 ) {
		health = horde::BossHealth( settings, boss, naturalHealth, fightersAtWaveStart, roundNumber );
	} else if ( champion ) {
		health = horde::ChampionHealth( settings, naturalHealth, roundNumber );
	}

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
	if ( boss >= 0 ) {
		monster->SetHordeMarker( idAI::HORDE_MARKER_BOSS );
	} else if ( champion ) {
		monster->SetHordeMarker( idAI::HORDE_MARKER_CHAMPION );
		monster->SetHordeDamageScale( horde::ChampionDamageMult( settings, naturalHealth ) );
	}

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
	int alive = 0;

	// how many living monsters hunt each fighter, for ChooseTarget's spread
	int hunters[ MAX_CLIENTS ];
	memset( hunters, 0, sizeof( hunters ) );
	for ( int i = 0; i < monsters.Num(); i++ ) {
		const idAI *monster = monsters[ i ].Monster();
		const idEntity *target = monster != NULL && monster->health > 0 ? const_cast< idAI * >( monster )->GetEnemy() : NULL;
		if ( target != NULL && target->entityNumber >= 0 && target->entityNumber < MAX_CLIENTS ) {
			hunters[ target->entityNumber ]++;
		}
	}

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

		// Quake 4's walking monsters route only along walks; a campaign map is
		// built so that is enough, but an arena joins its floors with drops
		// from ledges, and without them most of the map is out of reach. Set
		// every update because a change of move type resets the flags.
		if ( ( monster->move.travelFlags & TFL_WALK ) && !( monster->move.travelFlags & TFL_FLY ) ) {
			monster->move.travelFlags |= TFL_WALKOFFLEDGE;
		}

		// hunt: Horde chooses every monster's target (ChooseTarget) at once
		// when it has none or its fighter is out of the fight, and again every
		// HORDE_TRACK_MSEC, staggered so the monsters do not all switch
		// together (and at least every g_hordeRetargetTime). A monster with no
		// fighter it can shoot or reach counts a stranded check each time;
		// RecoverStalls moves it after a few. An arena's
		// floors are joined by jump pads and teleporters, which monster
		// navigation has no notion of, so many fighters are out of its reach.
		idEntity *enemy = monster->GetEnemy();
		const bool enemyGone = enemy == NULL || enemy->health <= 0 ||
			( enemy->IsType( idPlayer::GetClassType() ) && static_cast< idPlayer * >( enemy )->spectating );
		const int phase = gameLocal.time + monster->entityNumber * 97;
		const bool retargetTick = ( phase % Max( 1, retargetMsec ) ) < gameLocal.msec;
		const bool trackTick = ( phase % HORDE_TRACK_MSEC ) < gameLocal.msec;
		if ( enemyGone || trackTick || retargetTick ) {
			bool reachable = false;
			idPlayer *best = ChooseTarget( monster, hunters, reachable );
			if ( best != NULL && best != enemy ) {
				if ( enemy != NULL && enemy->entityNumber >= 0 && enemy->entityNumber < MAX_CLIENTS ) {
					hunters[ enemy->entityNumber ]--;
				}
				hunters[ best->entityNumber ]++;
				monster->SetEnemy( best );
			}
			if ( reachable ) {
				record.strandedTicks = 0;
			} else if ( trackTick && best != NULL ) {
				record.strandedTicks++;
			}
		}
		if ( trackTick ) {
			monster->HordeTrackEnemy();
		}

		// progress, for stall recovery
		bool progressed = false;
		if ( ( monster->GetPhysics()->GetOrigin() - record.lastProgressOrigin ).LengthSqr() > Square( 48.0f ) ) {
			record.lastProgressOrigin = monster->GetPhysics()->GetOrigin();
			record.lastProgressTime = gameLocal.time;
			progressed = true;
		}
		// a monster that has been running for HORDE_NUDGE_MSEC without getting
		// anywhere is pressed against a wall or another monster: it drops that
		// move and chooses again
		if ( progressed || !monster->move.fl.moving ) {
			record.movingSince = gameLocal.time;
		} else if ( gameLocal.time - record.movingSince >= HORDE_NUDGE_MSEC && monster->HordeNudge() ) {
			record.movingSince = gameLocal.time;
			record.nudgeCount++;
			nudges++;
			gameLocal.DPrintf( "Horde: %s was stuck moving; choosing again\n", monster->GetName() );
		}
	}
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
	if ( !g_hordeDebugDamage.GetBool() || monster == NULL ) {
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
