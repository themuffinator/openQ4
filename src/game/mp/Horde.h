//----------------------------------------------------------------
// Horde.h
//
// openQ4 MP-26: Horde, a co-operative wave mode against Quake 4's Strogg.
//
// Every player fights on the Marine side against waves of server-spawned
// monsters.  A wave is a round of the round machine (rvRoundGameState): it
// counts down, goes live, and ends either cleared - everything it was going to
// send is dead - or lost, when every fighter is out of lives.  A finite run
// (si_hordeWaves) is won by clearing its last wave; an endless run (0) lasts
// until the fighters fall.
//
// What a wave contains is decided by the asset-free director in
// HordeDirector.h.  This class decides where monsters come from, keeps
// count, hands out lives, rallies and drops, and tells the players.
//
// The Awakening: with si_hordeAwakening set and The Awakening's content
// mounted on the server, its Strogg join the roster and its bosses the boss
// table.  Mounting it changes the decl set every client must share, so such a
// server runs over q4xbase and clients without The Awakening are refused at
// connect (framework/async/AsyncClient.cpp); see docs/user/horde.md.
//----------------------------------------------------------------

#ifndef __MP_HORDE_H__
#define __MP_HORDE_H__

#include "RoundGameState.h"
#include "HordeDirector.h"
#include "HordeSwarm.h"
#include "HordeRadar.h"

class idAI;
class rvJumpPad;

// Shared between Horde jump-pad link discovery (BuildLinks) and live monster
// air steering (idAI::UpdateJumpPadFlight) so discovered landings match live flight.
static const float HORDE_PAD_AIR_WISH_SPEED	= 340.0f;
static const float HORDE_PAD_AIR_ACCEL		= 1.85f;

class rvHordeGameState : public rvRoundGameState {
public:
					rvHordeGameState( bool allocPrevious = true );

	virtual void	Clear( void );
	virtual void	ShiftMatchTime( int deltaMsec );
	virtual void	Run( void );
	virtual bool	NewState( mpGameState_t newState );
	virtual void	GameStateChanged( void );

	virtual void	SendState( const idMessageSender &sender, int clientNum = -1 );
	virtual void	ReceiveState( const idBitMsg& msg );
	virtual void	SendInitialState( const idMessageSender &sender, int clientNum );
	virtual void	PackState( idBitMsg& outMsg );
	virtual void	UnpackState( const idBitMsg& inMsg );

	virtual void	ClientDisconnect( idPlayer* player );
	virtual bool	AllowRespawn( idPlayer* player );
	virtual void	PlayerDeath( idPlayer* dead, idPlayer* killer );

	// server: a monster this mode owns has died
	void			MonsterKilled( idAI* monster, idEntity* attacker );
	// server: a monster this mode owns hurt a fighter
	void			MonsterHurtFighter( idAI* monster, idPlayer* victim, int damage );
	// server: something hit a monster this mode owns (logged with g_hordeDebugDamage)
	void			MonsterDamaged( idAI* monster, idEntity* attacker, int damage, const char* damageDefName );
	// server: track auxiliary split monsters (e.g. Failed Transfer torso) under Horde rules
	void			RegisterAuxiliaryMonster( idAI *parent, idAI *child );
	// server: console helpers for testing and hosting (hordeKillAll, hordeSkipWave)
	void			KillAllMonsters( void );

	// Horde threat markers replicated for the native HUD overlay (bosses and
	// final remaining monsters, visible through walls and outside PVS).
	enum {
		HORDE_MAX_MARKERS = 8,
		HORDE_MARKER_REGULAR = 0,
		HORDE_MARKER_CHAMPION = 1,
		HORDE_MARKER_BOSS = 2,
	};
	struct hordeThreatMarker_t {
		idVec3			origin;
		int				kind;
	};

	// gameplay hooks called by Player, Actor, Item and MultiplayerGame
	bool			PowerupsPaused( void ) const;
	float			ItemRespawnScale( void ) const;
	float			PlayerGravityScale( void ) const;
	void			ModifyPlayerDamage( idPlayer *victim, idEntity *attacker, int &damage, int &armorSave ) const;
	float			KnockbackScale( idPlayer *victim, idEntity *attacker ) const;
	void			OnMonsterDamagedPlayer( idPlayer *victim, idAI *attacker, int damage ) const;
	int				ModifyMonsterDamage( idAI *monster, idEntity *inflictor, idEntity *attacker, int damage, const char *damageDefName ) const;
	bool			PlayerProtected( int clientNum ) const;
	bool			SelectRespawnPoint( idPlayer *player, idVec3 &origin, idAngles &angles );

	// replicated for the HUD and scoreboard
	int				GetWave( void ) const				{ return roundNumber; }
	int				GetRunOutcome( void ) const			{ return runOutcome; }
	int				GetRunOutcomeWave( void ) const		{ return runOutcomeWave; }
	int				GetMonstersAlive( void ) const		{ return monstersAlive; }
	bool			IsWaveSpawning( void ) const		{ return waveSpawning; }
	int				GetWaveBoss( void ) const			{ return waveBoss; }
	int				GetWaveTheme( void ) const			{ return waveTheme; }
	int				GetWaveWildcard( void ) const		{ return waveWildcard; }
	int				GetBossHealth( void ) const			{ return bossHealth; }
	int				GetBossMaxHealth( void ) const		{ return bossMaxHealth; }
	int				GetRallyProgress( void ) const		{ return rallyProgress; }
	int				GetRallyTarget( void ) const		{ return rallyTarget; }
	int				GetMomentumTier( int clientNum ) const;
	int				GetStreakProgress( int clientNum ) const;
	int				GetStreakStep( void ) const			{ return streakStep; }
	int				GetMarkerCount( void ) const		{ return markerCount; }
	const hordeThreatMarker_t &GetMarker( int index ) const { return markers[ index ]; }
	int				GetRadarCount( void ) const			{ return radarCount; }
	uint32_t		GetRadarBlip( int index ) const		{ return radarBlips[ index ]; }
	float			GetAdaptiveSpawnMult( void ) const	{ return lastAdaptiveSpawnMult; }
	int				GetNudges( void ) const				{ return nudges; }
	int				GetRecoveries( void ) const			{ return stallRecoveries; }
	int				GetSwarmYields( void ) const		{ return swarmYields; }
	int				GetLofRepositions( void ) const		{ return lofRepositions; }
	int				GetRouteDeferred( void ) const		{ return routeDeferred; }
	// this wave: monsters spawned, how many of them have hurt a fighter, and
	// their mean time from arrival to that first hit (ms)
	int				GetSpawnedThisWave( void ) const	{ return spawnedThisWave; }
	int				GetEngagedThisWave( void ) const	{ return engagedThisWave; }
	int				GetMeanEngageMsec( void ) const		{ return engagedThisWave ? engageMsecSum / engagedThisWave : 0; }
	// g_hordeTestTarget: fighters are pinned at one spot and cannot be hurt (benchmarks)
	bool			TestTargetActive( void ) const;
	// g_hordeSwarmCoord: crowd/swarm coordination active (for A/B benchmarks)
	bool			SwarmCoordActive( void ) const;
	// server: the jump pad or teleporter entry a monster should walk into for a
	// goal it cannot walk to (idAI::MoveToEnemy asks)
	bool			RouteVia( idAI *monster, const idVec3 &goal, idVec3 &via, int &viaArea );
	// picks the best upper-platform landing for a monster launched by pad
	bool			ChooseJumpPadLanding( idAI *monster, const rvJumpPad *pad, idVec3 &landingOut, bool &steeredOut );
	// server: radial surround-ring slot or flanking arc goal around monster's enemy
	bool			MoveGoal( idAI *monster, idVec3 &goalPos, int &goalArea, bool &isFlank );
	// server: scores a candidate ranged attack position for crossfire & clear LOF
	bool			ScoreAttackPos( idAI *monster, const idVec3 &candidate, float &scoreOut );
	// server: asks a stationary ally plugging a lane to sidestep out of the way
	bool			RequestYield( idAI *blocker, idAI *mover, const idVec3 &moveDir );
	// server: true when a melee monster is queued outside a full surround ring or crowd-blocked
	bool			IsMeleeOverflow( const idAI *monster ) const;
	// server: deterministic per-monster flank sign (+1 or -1) for consistent passing
	int				FlankSign( const idAI *monster ) const;
	// server: telemetry when a ranged monster repositions out of a friendly-blocked lane
	void			RecordLofReposition( idAI *monster );
	// waves start here (si_hordeStartWave) instead of at 1
	virtual int		FirstRoundNumber( void ) const;
	// openQ4: Horde keeps pre-match COUNTDOWN non-combative, while allowing
	// fighters to move, pick up supplies, and ready their weapons between waves.
	virtual bool	WeaponsLocked( void ) const { return rvGameState::WeaponsLocked(); }
	virtual bool	PickupsDisabled( void ) const { return rvGameState::PickupsDisabled(); }
	// this wave: times monsters hurt a fighter, the damage, and how many
	// monster kinds (each boss counted as one) landed a hit
	int				GetFighterHits( void ) const		{ return fighterHits; }
	int				GetFighterDamage( void ) const		{ return fighterDamage; }
	int				GetAttackerKinds( void ) const;
	int				GetLives( int clientNum ) const;
	// text for the HUD's round line: "WAVE 3 - 12 MONSTERS"
	idStr			HudWaveText( void ) const;

	bool				operator==( const rvHordeGameState& rhs ) const;
	rvHordeGameState&	operator=( const rvHordeGameState& rhs );

	virtual	bool	IsType( gameStateType_t type ) const;
	static gameStateType_t GetClassType( void );

	// the AAS hulls Horde's roster paths with, compiled for a map that ships
	// none (Game_local.cpp, before the map's collision loads)
	// true when it compiled anything
	static bool		EnsureNavigation( const char *mapName );
	// server and client: load every roster entry's media with the map
	static void		PrecacheRoster( void );
	// server: run on map load to build traversal links, scan spawn anchors,
	// and evaluate which bosses have sufficiently large playable arenas
	void			OnMapLoad( void );

protected:
	virtual void	RoundBegin( void );
	virtual void	PrepareNextRound( void );
	virtual void	RoundEnd( int winningTeam );
	virtual bool	CheckRoundEnd( int &winningTeam );
	virtual int		ResolveRoundTimeout( void );
	virtual bool	CheckMatchEnd( int &winningTeam );
	virtual bool	IsEliminationMode( void ) const { return true; }
	virtual bool	PlayerIsAlive( idPlayer* player ) const;
	virtual int		RoundTimeLimitSeconds( void ) const { return 0; }
	virtual void	AwardRound( int winningTeam );
	virtual void	ResetRound( void );

private:
	struct hordeMonster_t {
		// a spawn id rather than an idEntityPtr, whose copy assignment takes a
		// non-const reference and so cannot live in an idList
		int					spawnId;
		idAI *				Monster( void ) const {
			idEntityPtr<idAI> ptr;
			return ptr.SetSpawnId( spawnId ) ? ptr.GetEntity() : NULL;
		}
		int					type;			// monsterTypes index, -1 for a boss
		int					boss;			// bossProfiles index, -1 otherwise
		bool				champion;
		bool				counted;		// counts toward the wave
		bool				auxiliary;		// split/child monster (not wave-counted, cleaned on wave end)
		bool				warmup;			// reward-free warmup practice monster
		int					maxHealth;		// initial spawned health (for boss bar)
		int					deathTime;		// 0 while alive
		int					lastProgressTime;
		idVec3				lastProgressOrigin;
		int					movingSince;	// running without progress since; reset while standing
		int					spawnTime;
		int					firstHitTime;	// first time it hurt a fighter, 0 until then
		int					nudgeCount;
		int					spawnSpot;		// the player spawn it arrived at, -1 when moved there
		int					launchLogTime;
		idVec3				linkEntry;
		bool				linkEntrySet;
		int					linkIndex;
		int					linkSetTime;
		int					strandedTicks;	// retarget checks in a row that found no fighter it can see or reach
		// strategy targeting & unreachable target memory (after MMREX)
		horde::strategy_t	strategy;
		uint32_t			unreachMask;
		int					unreachTime;
		// swarm/crowd coordination state
		horde::swarmRole_t	swarmRole;
		bool				usesMeleeRing;
		int					ringSlot;		// [0..MELEE_RING_SLOTS-1] or -1
		bool				ringOverflow;	// true when inner melee ring was full
		int					flankSign;		// +1 or -1; flipped on stall/nudge
		int					lastRetargetTime;
		int					lastTrackTime;
		int					lastRecoveryAttemptTime;
		int					crowdBlockedMsec;
		bool				lastDamageWasGauntlet;
	};

	struct hordeFighterCrowd_t {
		bool				active;
		idVec3				origin;
		float				viewYawRad;
		float				healthFrac;
		bool				isolated;
		float				isolation01;
		float				threat01;
		float				vuln01;
		int					lastHurtTime;
		float				meleeLoad;
		float				rangedLoad;
		uint32_t			ringValidMask;
		idVec3				ringPos[ horde::MELEE_RING_SLOTS ];
		int					ringSlotCount[ horde::MELEE_RING_SLOTS ];
		idVec3				ringCacheOrigin;
		int					ringCacheTime;
		int					rangedSectorCount[ horde::RANGED_SECTORS ];
		int					meleeSectorCount[ horde::RANGED_SECTORS ];
		int					packThreatTime;
		idVec3				packThreatOrigin;
		int					aasArea[ horde::AAS_SIZE_COUNT ];
		int					aasFlyArea[ horde::AAS_SIZE_COUNT ];
		idVec3				aasAreaOrigin;
		bool				aasAreaValid;
		int					weaponCacheIdx;
		int					weaponCacheArgCount;
		int					weaponCacheTime;
		float				weaponCacheThreat;
	};

	// Optional map-authored spawn anchors (info_horde_spawn, info_horde_flying_spawn,
	// info_horde_boss_spawn), scanned from the map file's entity list.
	enum hordeAnchorKind_t {
		ANCHOR_GROUND = 0,
		ANCHOR_FLYING,
		ANCHOR_BOSS,
	};
	struct hordeSpawnAnchor_t {
		hordeAnchorKind_t	kind;
		idVec3				origin;
		idAngles			angles;
		idStr				monsterFilter;
		idStr				bossFilter;
		int					minWave;
		int					maxWave;
		float				weight;
		float				cooldownSec;
		float				bossHealthMult;
		float				bossDamageMult;
		int					lastUsedTime;
	};

	struct hordeBossArenaResult_t {
		bool						evaluated;
		bool						eligible;
		horde::bossArenaReject_t	rejectReason;
		horde::bossArenaMetrics_t	bestMetrics;
		idList<int>					eligibleAnchors;
		idList<int>					eligibleSpots;
		idList<idVec3>				eligibleSpotOrigins;
	};
	hordeBossArenaResult_t			bossCatalog[ horde::NUM_BOSS_PROFILES ];

	void			ReadSettings( void );
	void			ComputeAvailability( void );
	void			BuildSpawnAnchors( void );
	void			BuildBossPlacementCatalog( void );
	void			BuildMapWeaponAmmoMask( void );
	uint32_t		LiveAmmoMask( void ) const;
	float			MapScale( void );
	int				CountFighters( void ) const;
	int				CountLiveFighters( void ) const;
	int				CountHumanFighters( void ) const;
	bool			HasEliminatedFighter( void ) const;
	int				EffectiveRallyTarget( void ) const;
	float			ComputeLiveAdaptiveSpawnMult( void ) const;
	void			RunDirector( void );
	void			RunWarmup( void );
	bool			SpawnNext( bool relaxed = false );
	idAI *			SpawnMonster( const char *classname, int type, int boss, bool champion, bool warmup = false, bool insist = false, bool relaxed = false );
	bool			FindSquadRespawnSpot( idPlayer *player, idVec3 &origin, idAngles &angles ) const;
	void			PlayArrivalEffect( const idVec3 &origin );
	void			PinTestTarget( void );
	// a spawn point from which a monster of this hull can walk (or fly) to a fighter
	bool			FindReachingSpawnPoint( idAAS *aas, bool flying, idVec3 &origin, idAngles &angles, bool boss, bool insist,
						int *spotOut = NULL, const char *monsterClass = NULL, const char *bossId = NULL,
						float *anchorBossHealthMult = NULL, float *anchorBossDamageMult = NULL, bool relaxed = false );
	float			SpotHeat( int spot );
	float			SpotTraffic( int spot );
	void			RefreshFighterCrowd( void );
	void			RefreshFighterRing( int clientNum, idPlayer *fighter );
	void			AssignRingSlots( void );
	int				SpotRouteToFighters( idAAS *aas, const idVec3 &origin, bool flying,
						int precomputedFromArea = 0, idPlayer *const *precomputedFighters = NULL,
						const int *precomputedFighterAreas = NULL, int precomputedNumFighters = -1 );
	// jump pads and teleporters, as links monster navigation cannot see
	enum {
		HORDE_LINK_JUMPPAD,
		HORDE_LINK_TELEPORTER,
		HORDE_LINK_MAX_AAS = 8,
		HORDE_MAX_SPOTS = 128,
		HORDE_BOSS_HISTORY_MAX = 4
	};
	struct hordeLink_t {
		int					kind;
		int					entityNum;
		idVec3				entry;			// on the floor where a monster walks into it
		idVec3				exit;			// where it comes down or out (supported inland landing)
		idVec3				apex;			// jump pad target apex
		idBounds			padBounds;		// jump pad force-field volume bounds
		bool				steered;		// true when monster air steering is required to reach exit
		float				cost;			// AAS travel time for the trip itself
		idAAS *				aas[ HORDE_LINK_MAX_AAS ];
		bool				flying[ HORDE_LINK_MAX_AAS ];
		int					entryArea[ HORDE_LINK_MAX_AAS ];
		int					exitArea[ HORDE_LINK_MAX_AAS ];
		int					numAas;
	};
	void			BuildLinks( void );
	bool			LinkAreas( hordeLink_t &link, idAAS *aas, bool flying, int &entryArea, int &exitArea );
	int				LinkedTravelTime( idAAS *aas, int travelFlags, bool flying, int fromArea, const idVec3 &from,
						int toArea, const idVec3 &to, int &link, bool skipDirect = false, int *queriesOut = NULL,
						int *cachedToEntry = NULL, int cachedToEntryCount = 0 );
	int				RouteTime( idAI *monster, const idVec3 &goal, int cachedGoalArea = 0,
						int precomputedFromArea = 0, int *queriesOut = NULL,
						int *cachedToEntry = NULL, int cachedToEntryCount = 0 );
	// the fighter a monster should hunt (see Horde.cpp); failing that, the nearest one
	idPlayer *		ChooseTarget( idAI *monster, hordeMonster_t &record, const int *hunters, bool &reachable, int &queriesUsed );
	bool			SpotIsClear( const idVec3 &origin, const idBounds &bounds, const idClipModel *prebakedClip = NULL ) const;
	bool			SpotFitsStaticGeometry( const idVec3 &origin, const idBounds &bounds ) const;
	void			RemoveMonsterAt( int index );
	float			FighterWeaponThreat01( int clientNum, const idPlayer *p );
	void			UpdateMonsters( void );
	void			UpdateReplicatedCombatState( void );
	void			UpdateEliminatedReminders( void );
	void			ApplyPendingRallyLoadouts( void );
	void			RegenerateBoss( void );
	void			RegisterMagnetDrop( idEntity *ent );
	void			UpdateRewardMagnets( void );
	struct hordeDropMagnet_t;
	static bool		PlayerCanUseDrop( idPlayer *p, const hordeDropMagnet_t &drop );
	void			RecoverStalls( void );
	void			RemoveMonsters( bool everything );
	void			GrantLives( void );
	void			Rally( void );
	void			DropReward( idAI *monster, const hordeMonster_t &record, int momentumTier );
	void			DropGauntletShards( idAI *monster, const hordeMonster_t &record );
	void			AnnounceWave( void );
	static announcerSound_t	BossCue( int boss );
	hordeMonster_t *FindRecord( idAI *monster );
	const hordeMonster_t *FindRecord( const idAI *monster ) const;

	enum {
		HORDE_MAX_MAGNET_DROPS = 48
	};
	enum hordeDropKind_t {
		DROP_GENERIC = 0,
		DROP_HEALTH_MEGA,
		DROP_HEALTH,
		DROP_ARMOR,
		DROP_AMMO
	};
	struct hordeDropMagnet_t {
		int					spawnId;
		int					expireTime;
		hordeDropKind_t		kind;
		int					ammoIdx;
		char				ammoName[ 64 ];
	};

	// director state (server)
	horde::settings_t		settings;
	horde::swarmSettings_t	swarm;
	horde::availability_t	avail;
	horde::random_t			rng;
	horde::championState_t	champions;
	horde::wavePlan_t		plan;
	bool					availabilityReady;
	bool					availabilityAwakening;	// HordeAwakeningEnabled() when avail was computed
	bool					anchorsBuilt;
	bool					mapWeaponsScanned;
	uint32_t				mapWeaponAmmoMask;
	bool					hadHumanFighterThisRun;
	bool					runStarted;
	bool					bossPending;
	int						bossPendingSince;
	int						bossFailures;
	bool					bossInterleaveDefer;
	int						bossLastDamagedTime;
	int						lastBossRegenTime;
	uint64_t				bossDamageTotal;
	uint64_t				bossDamageByClient[ MAX_CLIENTS ];
	int						spawnFailureStreak;
	int						spawnFailureStartTime;
	int						lastTheme;
	int						lastBoss;
	int						bossHistory[ HORDE_BOSS_HISTORY_MAX ];
	int						bossHistoryCount;
	float					adaptiveLastWavePressure;
	float					lastAdaptiveSpawnMult;
	int						nextSpawnTime;
	int						nextWarmupSpawnTime;
	int						lastDamageTime;		// last time any monster was hurt, for stall recovery
	int						waveStallStage;		// escalating wave-level stall watchdog stage
	int						stallRecoveries;
	int						nudges;				// stuck moves dropped this wave
	int						swarmYields;		// stationary allies that sidestepped for a teammate
	int						lofRepositions;		// ranged monsters that shifted out of an ally-blocked lane
	int						routeDeferred;		// periodic retargets deferred to next frame by query budget
	int						spawnedThisWave;
	int						spawnSerial;		// monotonic suffix for unique spawned entity names
	int						engagedThisWave;
	int						engageMsecSum;
	bool					testSpotChosen;
	idVec3					testSpot;
	bool					linksBuilt;
	int						linkRoutes;			// times a monster was sent to a jump pad or teleporter
	idList<hordeLink_t>		links;
	idList<hordeSpawnAnchor_t> anchors;
	float					spotHeat[ HORDE_MAX_SPOTS ];
	int						spotHeatTime[ HORDE_MAX_SPOTS ];
	float					spotTraffic[ HORDE_MAX_SPOTS ];
	int						spotTrafficTime[ HORDE_MAX_SPOTS ];
	int						retargetCursor;		// round-robin start index for budgeted retargets
	int						nextFlankSign;		// alternates +1/-1 across spawned monsters
	int						lastRingAssignTime;
	bool					ringAssignDirty;
	int						lastBossHealthSyncTime;
	int						lastMarkerSyncTime;
	int						lastRadarSyncTime;
	hordeFighterCrowd_t		fighterCrowd[ MAX_CLIENTS ];
	int						fighterHits;
	int						fighterDamage;
	unsigned int			attackerKinds;		// bit per monsterTypes index, the top bit for bosses
	float					mapScale;
	int						fightersAtWaveStart;
	idList<hordeMonster_t>	monsters;

	// per player (server)
	int						waveKills[ MAX_CLIENTS ];
	int						waveDeaths[ MAX_CLIENTS ];
	int						killStreak[ MAX_CLIENTS ];
	int						rallyProtectEndTime[ MAX_CLIENTS ];
	int						lastElimRemindTime[ MAX_CLIENTS ];
	int						eliminatedAtTime[ MAX_CLIENTS ];
	int						ralliedCountThisWave[ MAX_CLIENTS ];
	bool					pendingRallyLoadout[ MAX_CLIENTS ];
	int						killsTowardRally;
	int						ralliesThisWave;
	int						rallyCursor;
	hordeDropMagnet_t		magnetDrops[ HORDE_MAX_MAGNET_DROPS ];
	int						magnetDropCount;

	// replicated
	int						monstersAlive;
	bool					waveSpawning;
	int						waveBoss;			// bossProfiles index on a boss wave, else -1
	int						waveTheme;
	int						waveWildcard;
	int						runOutcome;			// 0 = active/none, 1 = won, 2 = lost
	int						runOutcomeWave;		// final wave reached at run end
	int						bossHealth;
	int						bossMaxHealth;
	int						rallyProgress;
	int						rallyTarget;
	int						streakStep;
	int						markerCount;
	hordeThreatMarker_t		markers[ HORDE_MAX_MARKERS ];
	int						radarCount;
	uint32_t				radarBlips[ horde::RADAR_MAX_BLIPS ];
	int						lives[ MAX_CLIENTS ];
	int						momentumTier[ MAX_CLIENTS ];
	int						streakProgress[ MAX_CLIENTS ];

	static gameStateType_t type;
};

#endif // __MP_HORDE_H__
