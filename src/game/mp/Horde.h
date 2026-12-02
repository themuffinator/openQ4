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

class idAI;

class rvHordeGameState : public rvRoundGameState {
public:
					rvHordeGameState( bool allocPrevious = true );

	virtual void	Clear( void );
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
	// server: console helpers for testing and hosting (hordeKillAll, hordeSkipWave)
	void			KillAllMonsters( void );

	// replicated for the HUD and scoreboard
	int				GetWave( void ) const				{ return roundNumber; }
	int				GetMonstersAlive( void ) const		{ return monstersAlive; }
	bool			IsWaveSpawning( void ) const		{ return waveSpawning; }
	int				GetWaveBoss( void ) const			{ return waveBoss; }
	int				GetWaveTheme( void ) const			{ return waveTheme; }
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
	// g_hordeSwarmCoord: tactical swarm/crowd coordination enabled
	bool			SwarmCoordActive( void ) const;
	// server: the jump pad or teleporter entry a monster should walk into for a
	// goal it cannot walk to (idAI::MoveToEnemy asks)
	bool			RouteVia( idAI *monster, const idVec3 &goal, idVec3 &via, int &viaArea );
	// server: radial surround-ring or flank arc waypoint for a melee monster
	bool			MoveGoal( idAI *monster, idVec3 &goalPos, int &goalArea, bool &isFlank );
	// server: score a candidate ranged attack position for crossfire & clear LOF
	bool			ScoreAttackPos( idAI *monster, const idVec3 &candidate, float &scoreOut );
	// server: ask a stationary ally blocking a lane to sidestep
	bool			RequestYield( idAI *blocker, idAI *mover, const idVec3 &moveDir );
	// server: true when a melee monster is overflowed / crowd-blocked behind teammates
	bool			IsMeleeOverflow( const idAI *monster ) const;
	// server: deterministic per-monster flank sign (+1 or -1)
	int				FlankSign( const idAI *monster ) const;
	// server: record ranged line-of-fire reposition telemetry
	void			RecordLofReposition( idAI *monster );
	// waves start here (si_hordeStartWave) instead of at 1
	virtual int		FirstRoundNumber( void ) const;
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
		int					strandedTicks;	// retarget checks in a row that found no fighter it can see or reach
		horde::swarmRole_t	swarmRole;
		bool				usesMeleeRing;
		int					ringSlot;		// assigned MELEE_RING_SLOTS index, or -1
		bool				ringOverflow;	// inner melee ring full; flank wide / use ranged fallback
		int					flankSign;		// +1 or -1 preferred orbit/yield side
		int					lastRetargetTime;
		int					lastTrackTime;
		int					crowdBlockedMsec;
	};

	// per-fighter tactical crowd snapshot refreshed each server frame
	struct hordeFighterCrowd_t {
		bool				active;
		bool				isolated;
		idVec3				origin;
		float				viewYawRad;
		float				healthFrac;
		float				meleeLoad;
		float				rangedLoad;
		int					aasArea[ horde::AAS_SIZE_COUNT ];
		unsigned int		ringValidMask;
		idVec3				ringPos[ horde::MELEE_RING_SLOTS ];
		int					ringSlotCount[ horde::MELEE_RING_SLOTS ];
		int					rangedSectorCount[ horde::RANGED_SECTORS ];
		int					meleeSectorCount[ horde::RANGED_SECTORS ];
		idVec3				ringCacheOrigin;
		int					ringCacheTime;
		int					packThreatTime;
	};

	void			ReadSettings( void );
	void			ComputeAvailability( void );
	float			MapScale( void );
	int				CountFighters( void ) const;
	void			RunDirector( void );
	bool			SpawnNext( void );
	idAI *			SpawnMonster( const char *classname, int type, int boss, bool champion );
	bool			FindSpawnPoint( const idBounds &bounds, idVec3 &origin, idAngles &angles, bool boss );
	void			PlayArrivalEffect( const idVec3 &origin );
	void			PinTestTarget( void );
	// a spawn point from which a monster of this hull can walk (or fly) to a fighter
	bool			FindReachingSpawnPoint( idAAS *aas, bool flying, idVec3 &origin, idAngles &angles, bool boss, bool insist, int *spotOut = NULL );
	float			SpotHeat( int spot );
	float			SpotTraffic( int spot );
	void			RefreshFighterCrowd( void );
	void			RefreshFighterRing( int clientNum, idPlayer *fighter );
	void			AssignRingSlots( void );
	int				SpotRouteToFighters( idAAS *aas, const idVec3 &origin, bool flying );
	// jump pads and teleporters, as links monster navigation cannot see
	enum {
		HORDE_LINK_JUMPPAD,
		HORDE_LINK_TELEPORTER,
		HORDE_LINK_MAX_AAS = 4,
		HORDE_MAX_SPOTS = 128
	};
	struct hordeLink_t {
		int					kind;
		int					entityNum;
		idVec3				entry;			// on the floor where a monster walks into it
		idVec3				exit;			// where it comes down or out
		float				cost;			// AAS travel time for the trip itself
		idAAS *				aas[ HORDE_LINK_MAX_AAS ];
		int					entryArea[ HORDE_LINK_MAX_AAS ];
		int					exitArea[ HORDE_LINK_MAX_AAS ];
		int					numAas;
	};
	void			BuildLinks( void );
	bool			LinkAreas( hordeLink_t &link, idAAS *aas, bool flying, int &entryArea, int &exitArea );
	int				LinkedTravelTime( idAAS *aas, int travelFlags, bool flying, int fromArea, const idVec3 &from,
						int toArea, const idVec3 &to, int &link );
	int				RouteTime( idAI *monster, const idVec3 &goal, int cachedGoalArea = 0 );
	// the fighter a monster should hunt (see Horde.cpp); failing that, the nearest one
	idPlayer *		ChooseTarget( idAI *monster, const hordeMonster_t &record, const int *hunters, bool &reachable, int &queriesUsed );
	bool			SpotIsClear( const idVec3 &origin, const idBounds &bounds ) const;
	void			UpdateMonsters( void );
	void			RecoverStalls( void );
	void			RemoveMonsters( bool everything );
	void			GrantLives( void );
	void			Rally( void );
	void			DropReward( idAI *monster, const hordeMonster_t &record );
	void			AnnounceWave( void );
	static announcerSound_t	BossCue( int boss );
	hordeMonster_t *FindRecord( idAI *monster );
	const hordeMonster_t *FindRecord( const idAI *monster ) const;

	// director state (server)
	horde::settings_t		settings;
	horde::swarmSettings_t	swarm;
	horde::availability_t	avail;
	horde::random_t			rng;
	horde::championState_t	champions;
	horde::wavePlan_t		plan;
	bool					availabilityReady;
	bool					runStarted;
	bool					bossPending;
	int						bossFailures;
	int						lastTheme;
	int						lastBoss;
	int						nextSpawnTime;
	int						lastDamageTime;		// last time any monster was hurt, for stall recovery
	int						stallRecoveries;
	int						nudges;				// stuck moves dropped this wave
	int						swarmYields;		// stationary allies that sidestepped for a teammate
	int						lofRepositions;		// ranged monsters that shifted out of an ally-blocked lane
	int						routeDeferred;		// periodic retargets deferred to next frame by query budget
	int						spawnedThisWave;
	int						engagedThisWave;
	int						engageMsecSum;
	bool					testSpotChosen;
	idVec3					testSpot;
	bool					linksBuilt;
	int						linkRoutes;			// times a monster was sent to a jump pad or teleporter
	idList<hordeLink_t>		links;
	float					spotHeat[ HORDE_MAX_SPOTS ];
	int						spotHeatTime[ HORDE_MAX_SPOTS ];
	float					spotTraffic[ HORDE_MAX_SPOTS ];
	int						spotTrafficTime[ HORDE_MAX_SPOTS ];
	int						retargetCursor;		// round-robin start index for budgeted retargets
	int						nextFlankSign;		// alternates +1/-1 across spawned monsters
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
	int						killsTowardRally;
	int						ralliesThisWave;

	// replicated
	int						monstersAlive;
	bool					waveSpawning;
	int						waveBoss;			// bossProfiles index on a boss wave, else -1
	int						waveTheme;
	int						lives[ MAX_CLIENTS ];

	static gameStateType_t type;
};

#endif // __MP_HORDE_H__
