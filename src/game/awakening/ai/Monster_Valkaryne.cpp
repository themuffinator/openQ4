#include "../../Game_local.h"
#include "../../Projectile.h"
#include "../ScriptEvents.h"

/*
===============================================================================

	riMonsterValkaryne

	monster_q4x_valkaryne, the final boss (m09_valkaryne). The map script
	moves her between two modes with docked() and undock():

	Docked: plugged into her platform. She idles on "plugin", cannot move and
	takes no damage. Her one action (action_pluginAttackBig) fires one of
	three docked volleys at random: twin railguns, grenades or the long
	death ray (the expansion fired only the death ray).

	Those volleys start 200 units out, and inside that she had nothing: an
	enemy standing against her was safe. Her definition still carries what
	was meant for it, commented out: action_pluginAttackShockwave, range 0 to
	200, played on her plugged-in pose with "fx_stomp_wave" and the Makron's
	stomp (Frame_StompAttack), beside the live keys
	"def_valkarye_shockwave_damage" and "snd_shockwave". openQ4 gives her that
	attack: the sound, then the ground burst and a ring that runs outward
	along her floor as the Makron's does (its start, width and speed), hurting
	enemies it passes who have not jumped it. The ring stops at 512 units, her
	attack range; the half second between sound and ring is openQ4's.

	The blast wave. Her source exports two more clips her definition never
	declares, plugin_wave_attack and ranged_wave_attack (ContentRepairs adds
	them to her model): four seconds gathering, then both gun arms kick. The
	rest of the attack was left in pieces: a "projectile spread" recording as
	long as the plugged-in clip, two effects (blastwave_fly, blastwave_impact),
	a commented-out "def_projectile" "projectile_blastewave" with no such
	definition, and a cvar nothing read, ai_valkaryneShots, "Number of
	projectiles the Valkaryne shoots", 60. openQ4 puts them together: at the
	recoil she fires that many bolts in a 90 degree fan ahead of her, each the
	stock monster blaster bolt (projectile_blaster_base, which the missing
	definition's name points at) wearing her two effects and scaled to her
	shockwave's damage ("def_valkarye_shockwave_damage", 35). The fan's middle is
	pitched to pass an enemy in front of her at knee height, so the wave is
	jumped, or met from behind a pillar or behind her. She uses it plugged in
	and on foot, at most once every twenty seconds, on an enemy she can see
	between 200 and 1,024 units ("aggressiveRange") ahead. The fan, the knee
	height and the twenty seconds are openQ4's.

	Undocked: undock() plays "plugin_to_idle" and hands her her attacks back.
	The expansion's code gave her ranged and melee attacks and turned her only
	in steps ("turn_right_90" / "turn_left_90"), and only once her enemy had
	left her field of view. That left her standing idle in ordinary play:

	- Inside 400 units she can only swing, and a swing starts only with the
	  enemy within five degrees of straight ahead. Nothing turned her towards
	  an enemy she could see, so she stood and watched.
	- With her enemy in sight but her guns blocked, or on a ledge her arms
	  cannot reach, she had no attack and no reason to move.
	- With no firing position inside her 512 unit attack range (an enemy on
	  the arena's entrance ledge), she fell back to standing still.
	- Carried by a script mover (the first shaft's splines) she played her
	  turn steps back and forth for the whole ride.

	openQ4 keeps her authored ranges, timers and animations and adds what was
	missing around them. She faces the enemy she last saw whenever she stands:
	a turn step (the clips rotate 45 degrees) for 45 degrees or more, her
	"turn_rate" for the rest. An enemy her arms cannot reach is shot instead.
	An enemy she cannot get near is shot from where she stands, as far as her
	plugged-in volleys reach, and she walks towards one she has had nothing
	to do about for three seconds. With nowhere inside her attack range to
	fight from she takes any place she can see her enemy from, out to that
	same reach, and looks for a closer one again every eight seconds. Her
	evade, jump back and leap actions, for
	which her definition sets animations, sounds and timers but which the
	expansion never switched on, are hers once she is undocked.

	She spawns with her ranged and melee attacks off, as the expansion's did:
	she fights only after the script has docked and undocked her. Her attacks
	themselves are frame commands in her model def.

	The finale's Valkaryne ("valk" on m09) names the map's docking script in
	"requestDocking" (valkaryne_dock: she vanishes, is docked() and reappears
	on her platform). Nothing in the shipped scripts ever runs it, and the
	expansion's code parsed the key without calling it, so she never docked:
	she walked about harmless and could be killed before the Makron sphere,
	skipping the fight the script builds around the sphere (it undocks her when
	the sphere dies). On original-script saves she asks for it when she first has an enemy,
	which the intro gives her with becomeAggressive() just as it starts the
	sphere's shields. The key names the function without its map_m09
	namespace, so a name that does not resolve is looked up as the one script
	function of that name in any namespace. Whether she asked is kept in her
	spawn args, which the savegame carries. Corrected fresh M09 maps start docking
	during the intro and supply the versioned callback explicitly. Before phase
	two she is immune even during the handoff to that script.

===============================================================================
*/

class riMonsterValkaryne : public idAI {
public:
	CLASS_PROTOTYPE( riMonsterValkaryne );

							riMonsterValkaryne( void );

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

	virtual void			AdjustHealthByDamage( int damage );
	virtual bool			Pain( idEntity *inflictor, idEntity *attacker, int damage, const idVec3 &dir, int location );

protected:
	virtual bool			CanMove( void ) const;
	virtual const char *	GetIdleAnimName( void );
	virtual bool			CheckActions( void );
	virtual void			OnStopAction( void );
	virtual bool			HordeHasRangedAttack( void ) const { return true; }

private:
	void					InitTransientCaches( void );
	void					SetDocked( bool dock );
	bool					RequestDocking( void );
	bool					DamageProtected( void ) const;

	rvAIAction				actionPluginAttackBig;
	bool					docked;
	bool					undockRequested;
	int						nextTurnTime;
	int						quietActionTime;	// actionTime when she last had something to do; not saved
	int						shockwaveTime;		// next stage of a shockwave in progress; not saved
	idList<int>				shockwaveHitEnts;	// entities already struck by the active shockwave ring; not saved
	int						vantageEndTime;		// when a long-range position search lapses; not saved
	int						nextWaveTime;		// earliest next blast wave, -1 until first checked; not saved
	float					cachedAuthoredReach;// not saved
	int						cachedBlastWaveContent; // -1 uncached, 0 no, 1 yes; not saved
	bool					cachedHasRequestDocking; // not saved

	bool					BlastWaveContent( void ) const;
	bool					BlastWaveReady( void );
	void					StartBlastWave( void );
	void					FireBlastWave( void );

	float					AuthoredReach( void ) const;
	void					NoticeShotsAtBody( void );

	bool					CheckMobileActions( void );

	void					Event_Docked( void );
	void					Event_Undock( void );
	void					Event_Shockwave( const idVec3 &origin, float radius );

	stateResult_t			State_Killed( const stateParms_t &parms );
	stateResult_t			State_Undock( const stateParms_t &parms );
	stateResult_t			State_Torso_PluginAttackBig( const stateParms_t &parms );
	stateResult_t			State_Torso_PluginShockwave( const stateParms_t &parms );
	stateResult_t			State_Torso_BlastWave( const stateParms_t &parms );
	stateResult_t			Frame_BlastWave( const stateParms_t &parms );
	stateResult_t			State_Torso_TurnRight90( const stateParms_t &parms );
	stateResult_t			State_Torso_TurnLeft90( const stateParms_t &parms );
	stateResult_t			TurnNinety( const stateParms_t &parms, const char *anim );

	CLASS_STATES_PROTOTYPE( riMonsterValkaryne );
};

// the shockwave's ring, one step outward a frame
static const idEventDef EV_Valkaryne_Shockwave( "<valkaryneShockwave>", "vf" );

CLASS_DECLARATION( idAI, riMonsterValkaryne )
	EVENT( EV_Valkaryne_Docked,		riMonsterValkaryne::Event_Docked )
	EVENT( EV_Valkaryne_Undock,		riMonsterValkaryne::Event_Undock )
	EVENT( EV_Valkaryne_Shockwave,	riMonsterValkaryne::Event_Shockwave )
END_CLASS

CLASS_STATES_DECLARATION( riMonsterValkaryne )
	STATE( "State_Killed",			riMonsterValkaryne::State_Killed )
	STATE( "Undock",				riMonsterValkaryne::State_Undock )
	STATE( "Torso_PluginAttackBig",	riMonsterValkaryne::State_Torso_PluginAttackBig )
	STATE( "Torso_PluginShockwave",	riMonsterValkaryne::State_Torso_PluginShockwave )
	STATE( "Torso_BlastWave",		riMonsterValkaryne::State_Torso_BlastWave )
	STATE( "Frame_BlastWave",		riMonsterValkaryne::Frame_BlastWave )
	STATE( "Torso_TurnRight90",		riMonsterValkaryne::State_Torso_TurnRight90 )
	STATE( "Torso_TurnLeft90",		riMonsterValkaryne::State_Torso_TurnLeft90 )
END_CLASS_STATES

static const int	VALKARYNE_TURN_DELAY	= 250;
// the expansion's turn steps: past this share of her head's look range
static const float	VALKARYNE_TURN_FRACTION	= 0.75f;
// what the "turn_left_90" and "turn_right_90" clips actually rotate her
static const float	VALKARYNE_TURN_STEP		= 45.0f;
// action time with an enemy, standing, and nothing to do before she closes in
static const int	VALKARYNE_QUIET_TIME	= 3000;
// how long she keeps a long-range vantage before looking for a closer place
static const int	VALKARYNE_VANTAGE_TIME	= 8000;
// the leap carries her 193 units: it is for an enemy just outside her arms
static const float	VALKARYNE_LEAP_MARGIN	= 200.0f;
// The shockwave ring: the Makron's start, width and step a frame
// (monster_makron's stomp_start_size, stomp_width and stomp_speed).
static const float	VALKARYNE_SHOCKWAVE_START	= 32.0f;
static const float	VALKARYNE_SHOCKWAVE_WIDTH	= 32.0f;
static const float	VALKARYNE_SHOCKWAVE_STEP	= 12.0f;
// it runs along her own floor: her perch sits up to 22 units above it
static const float	VALKARYNE_SHOCKWAVE_BELOW	= 48.0f;
static const float	VALKARYNE_SHOCKWAVE_ABOVE	= 16.0f;
static const float	VALKARYNE_SHOCKWAVE_EYE		= 48.0f;
static const int	VALKARYNE_SHOCKWAVE_WINDUP	= 500;
static const int	VALKARYNE_SHOCKWAVE_RECOVER	= 900;

// The blast wave. The cvar is the expansion's, which registered it and never
// read it; the ceiling is openQ4's (each bolt is an entity).
static idCVar ai_valkaryneShots( "ai_valkaryneShots", "60", CVAR_GAME | CVAR_INTEGER, "Number of projectiles the Valkaryne shoots", 1, 180 );
static const char * const	VALKARYNE_BLASTWAVE_BOLT	= "projectile_blaster_base";
static const char * const	VALKARYNE_BLASTWAVE_FLY		= "effects/monsters/valkaryne/blastwave_fly.fx";
static const char * const	VALKARYNE_BLASTWAVE_IMPACT	= "effects/monsters/valkaryne/blastwave_impact.fx";
// Degrees. 60 bolts across 90 are 1.5 apart: 27 units at the wave's 1,024
// unit range, less than a player is wide, so it cannot pass either side of one.
static const float	VALKARYNE_BLASTWAVE_FAN		= 90.0f;
static const float	VALKARYNE_BLASTWAVE_KNEE	= 16.0f;	// where its middle passes a standing enemy
static const int	VALKARYNE_BLASTWAVE_FIRST	= 8000;
static const int	VALKARYNE_BLASTWAVE_INTERVAL	= 20000;

/*
================
riMonsterValkaryne::riMonsterValkaryne
================
*/
riMonsterValkaryne::riMonsterValkaryne( void ) {
	docked = false;
	undockRequested = false;
	nextTurnTime = 0;
	quietActionTime = -1;
	shockwaveTime = 0;
	shockwaveHitEnts.Clear();
	vantageEndTime = 0;
	nextWaveTime = -1;
	cachedAuthoredReach = 1000.0f;
	cachedBlastWaveContent = -1;
	cachedHasRequestDocking = false;
}

/*
================
riMonsterValkaryne::InitTransientCaches
================
*/
void riMonsterValkaryne::InitTransientCaches( void ) {
	cachedAuthoredReach = spawnArgs.GetVec2( "attackRange", "0 1000" )[1];
	cachedHasRequestDocking = ( spawnArgs.GetString( "requestDocking" )[0] != '\0' );
	cachedBlastWaveContent = -1;
	cachedBlastWaveContent = BlastWaveContent() ? 1 : 0;
}

/*
================
riMonsterValkaryne::Spawn
================
*/
void riMonsterValkaryne::Spawn( void ) {
	actionPluginAttackBig.Init( spawnArgs, "action_pluginAttackBig", "Torso_PluginAttackBig", AIACTIONF_ATTACK );

	// the plug-in attack is hers until the script undocks her
	actionPluginAttackBig.fl.disabled = false;
	actionRangedAttack.fl.disabled = true;
	actionMeleeAttack.fl.disabled = true;

	NoticeShotsAtBody();
	InitTransientCaches();
}

/*
================
riMonsterValkaryne::NoticeShotsAtBody

An AI notices a shot (for its evades) when the shot's line passes its
collision box grown by "shotAtReactionRange", 16 units unless its definition
says otherwise. Hers says nothing, her box is 80 units tall and she stands
266: fire at her body passed 74 units over the box and never counted, so the
evades her definition sets up could not start. Grown by 160 it reaches her
head. A definition that gives the key keeps its own value.
================
*/
void riMonsterValkaryne::NoticeShotsAtBody( void ) {
	if ( !spawnArgs.FindKey( "shotAtReactionRange" ) ) {
		spawnArgs.Set( "shotAtReactionRange", "160" );
	}
	cachedShotAtReactionRange = spawnArgs.GetFloat( "shotAtReactionRange", "16" );
}

/*
================
riMonsterValkaryne::Save
================
*/
void riMonsterValkaryne::Save( idSaveGame *savefile ) const {
	actionPluginAttackBig.Save( savefile );
	savefile->WriteBool( docked );
	savefile->WriteBool( undockRequested );
	savefile->WriteInt( nextTurnTime );
}

/*
================
riMonsterValkaryne::Restore
================
*/
void riMonsterValkaryne::Restore( idRestoreGame *savefile ) {
	actionPluginAttackBig.Restore( savefile );
	savefile->ReadBool( docked );
	savefile->ReadBool( undockRequested );
	savefile->ReadInt( nextTurnTime );
	quietActionTime = -1;
	shockwaveTime = 0;
	shockwaveHitEnts.Clear();
	vantageEndTime = 0;
	nextWaveTime = -1;
	NoticeShotsAtBody();
	InitTransientCaches();
	if ( docked || spawnArgs.GetBool( "openq4_dockingComplete" ) ) {
		fl.neverDormant = true;
	}
	// a save made during a long-range search: her range is the definition's
	combat.attackRange[1] = Min( combat.attackRange[1], AuthoredReach() );
	if ( docked ) {
		// Older saves may have been made before docking suspended gravity.
		if ( !spawnArgs.FindKey( "openq4_dockedPreviousNoGravity" ) ) {
			spawnArgs.SetBool( "openq4_dockedPreviousNoGravity", move.fl.noGravity );
		}
		move.fl.noGravity = true;
		physicsObj.SetLinearVelocity( vec3_origin );
	}
}

/*
================
riMonsterValkaryne::SetDocked
================
*/
void riMonsterValkaryne::SetDocked( bool dock ) {
	if ( DebugActions() ) {
		gameLocal.Printf( "%d %s: %s\n", gameLocal.time, name.c_str(), dock ? "docked" : "undocked" );
	}
	// CanMove suppresses navigation, but the monster physics still applies
	// gravity. The descent's scripted perches are attachment points, including
	// one above open space: a plugged-in Valkaryne must remain at that point.
	// Keep the previous policy in saved spawn args without changing the save
	// layout, and restore it when the mobile phase starts.
	if ( dock && !docked ) {
		spawnArgs.SetBool( "openq4_dockedPreviousNoGravity", move.fl.noGravity );
		move.fl.noGravity = true;
		physicsObj.SetLinearVelocity( vec3_origin );
	} else if ( !dock && docked ) {
		move.fl.noGravity = spawnArgs.GetBool( "openq4_dockedPreviousNoGravity", "0" );
		spawnArgs.Delete( "openq4_dockedPreviousNoGravity" );
	}
	docked = dock;
	// Once the script has plugged her in she is part of a fight or a ride,
	// and stays awake for it whatever areas the player's connects to. (An AI
	// in an area closed off from the player's sleeps where it stands.)
	fl.neverDormant = true;
	actionPluginAttackBig.fl.disabled = !dock;
	actionRangedAttack.fl.disabled = dock;
	actionMeleeAttack.fl.disabled = dock;

	// Her definition gives these animations, sounds and timers, and like her
	// ranged and melee attacks it never switches them on: the expansion's code
	// enabled those two and left these. They are part of her mobile phase.
	actionEvadeLeft.fl.disabled = dock;
	actionEvadeRight.fl.disabled = dock;
	actionJumpBack.fl.disabled = dock;
	actionLeapAttack.fl.disabled = dock;
	if ( !dock ) {
		// The leap has no range of its own. Without one it would replace her
		// guns across her whole attack range, so it covers the band just
		// outside her arms' reach.
		if ( actionLeapAttack.minRange == 0.0f && actionLeapAttack.maxRange <= 0.0f ) {
			actionLeapAttack.minRange = actionMeleeAttack.maxRange;
			actionLeapAttack.maxRange = actionMeleeAttack.maxRange + VALKARYNE_LEAP_MARGIN;
		}
		quietActionTime = -1;
		// not the moment she steps off her platform
		nextWaveTime = gameLocal.time + VALKARYNE_BLASTWAVE_FIRST;
	}
}

/*
================
FindScriptFunctionAnyNamespace

The script function called name, or, when no function of that name is in
the global namespace, the only one in any other namespace.
================
*/
static const function_t *FindScriptFunctionAnyNamespace( const char *name ) {
	const function_t *func = gameLocal.program.FindFunction( name );
	if ( func != NULL || strstr( name, "::" ) != NULL ) {
		return func;
	}
	for ( int i = 0; i < gameLocal.program.NumFunctions(); i++ ) {
		const function_t *candidate = gameLocal.program.GetFunction( i );
		if ( candidate->eventdef != NULL || candidate->def == NULL || candidate->def->scope == NULL ||
			 candidate->def->scope->Type() != ev_namespace ) {
			continue;
		}
		// functions are named by their global name ("map_m09::valkaryne_dock")
		const char *unscoped = candidate->Name();
		for ( const char *sep = strstr( unscoped, "::" ); sep != NULL; sep = strstr( unscoped, "::" ) ) {
			unscoped = sep + 2;
		}
		if ( idStr::Icmp( unscoped, name ) ) {
			continue;
		}
		if ( func != NULL ) {
			// more than one: ambiguous
			return NULL;
		}
		func = candidate;
	}
	return func;
}

/*
================
riMonsterValkaryne::RequestDocking

Starts the "requestDocking" script, once; true when it did.
================
*/
bool riMonsterValkaryne::RequestDocking( void ) {
	if ( !cachedHasRequestDocking ) {
		return false;
	}
	const char *funcName = spawnArgs.GetString( "requestDocking" );
	if ( !funcName[0] || spawnArgs.GetBool( "openq4_dockingRequested" ) ||
		spawnArgs.GetBool( "openq4_dockingComplete" ) ) {
		return false;
	}
	spawnArgs.SetBool( "openq4_dockingRequested", true );

	const function_t *func = FindScriptFunctionAnyNamespace( funcName );
	if ( func == NULL || func->eventdef != NULL || func->type->NumParameters() != 0 ) {
		gameLocal.Warning( "%s: no docking script '%s'", name.c_str(), funcName );
		return false;
	}
	idThread *thread = new idThread();
	thread->CallFunction( func, false );
	thread->DelayedStart( 0 );
	return true;
}

/*
================
riMonsterValkaryne::AdjustHealthByDamage
================
*/
bool riMonsterValkaryne::DamageProtected( void ) const {
	// The finale must not be killed during its intro or the frame before its
	// docking thread runs. Cinematic copies without a docking request retain
	// their authored damage rules. Store the phase in already-serialized args.
	const bool awaitingSphere = cachedHasRequestDocking &&
		!spawnArgs.GetBool( "openq4_dockingComplete" ) && actionRangedAttack.fl.disabled;
	// One carried by a script mover (the first shaft's, which the script goes
	// on to command) is scenery until that script plugs her in.
	return docked || undockRequested || awaitingSphere || GetBindMaster() != NULL;
}

void riMonsterValkaryne::AdjustHealthByDamage( int damage ) {
	if ( !DamageProtected() ) {
		health -= damage;
	}
}

bool riMonsterValkaryne::Pain( idEntity *inflictor, idEntity *attacker, int damage, const idVec3 &dir, int location ) {
	// Health-only immunity still let shots interrupt every docked volley.
	// The sphere's scripted pain animation remains under the map's control.
	return !DamageProtected() && idAI::Pain( inflictor, attacker, damage, dir, location );
}

/*
================
riMonsterValkaryne::CanMove
================
*/
bool riMonsterValkaryne::CanMove( void ) const {
	return !docked && idAI::CanMove();
}

/*
================
riMonsterValkaryne::GetIdleAnimName
================
*/
const char *riMonsterValkaryne::GetIdleAnimName( void ) {
	return docked ? "plugin" : idAI::GetIdleAnimName();
}

/*
================
riMonsterValkaryne::CheckActions
================
*/
bool riMonsterValkaryne::CheckActions( void ) {
	if ( hordeTargeting && !docked && actionRangedAttack.fl.disabled ) {
		SetDocked( false );
	}

	if ( undockRequested ) {
		PerformAction( "Undock", 4, true );
		return true;
	}

	if ( !hordeTargeting && !docked && enemy.ent && RequestDocking() ) {
		return true;
	}

	if ( docked ) {
		// inside her volleys' minimum range: the shockwave, on the volleys' timer
		if ( enemy.ent && IsEnemyVisible() && enemy.range < actionPluginAttackBig.minRange &&
			 !actionPluginAttackBig.fl.disabled && actionTimerSpecialAttack.IsDone( actionTime ) ) {
			PerformAction( "Torso_PluginShockwave", 4, true );
			actionTimerSpecialAttack.Reset( actionTime, actionPluginAttackBig.diversity, 2.0f - combat.aggressiveScale );
			return true;
		}
		// the blast wave takes a volley's turn
		if ( !actionPluginAttackBig.fl.disabled && actionTimerSpecialAttack.IsDone( actionTime ) && BlastWaveReady() ) {
			StartBlastWave();
			actionTimerSpecialAttack.Reset( actionTime, actionPluginAttackBig.diversity, 2.0f - combat.aggressiveScale );
			return true;
		}
		if ( PerformAction( &actionPluginAttackBig, (checkAction_t)&idAI::CheckAction_RangedAttack, &actionTimerSpecialAttack ) ) {
			return true;
		}
		return idAI::CheckActions();
	}

	return CheckMobileActions();
}

/*
================
riMonsterValkaryne::OnStopAction
================
*/
void riMonsterValkaryne::OnStopAction( void ) {
	AnimTurn( 0.0f, true );
	idAI::OnStopAction();
}

/*
================
riMonsterValkaryne::AuthoredReach

The far end of her definition's attack range, which a vantage search widens
for a while.
================
*/
float riMonsterValkaryne::AuthoredReach( void ) const {
	return cachedAuthoredReach;
}

/*
================
riMonsterValkaryne::CheckMobileActions

Undocked: face the enemy, turn in steps, attack, and never stand with an
enemy and nothing to do.
================
*/
bool riMonsterValkaryne::CheckMobileActions( void ) {
	if ( GetBindMaster() != NULL ) {
		// carried by a script mover, which turns her: no turn steps of her own
		return idAI::CheckActions();
	}

	if ( actionRangedAttack.fl.disabled ) {
		// Never undocked: Cryofac's set-piece Valkarynes, and one the script
		// has yet to plug in. She has no attacks, and keeps the expansion's
		// turn steps as they were; what follows is for the fight.
		if ( !move.fl.moving && gameLocal.time > nextTurnTime ) {
			const float delta = idMath::AngleNormalize180( move.ideal_yaw - move.current_yaw );
			const float limit = lookMax.yaw * VALKARYNE_TURN_FRACTION;
			if ( delta > limit || ( delta > 0.0f && !enemy.fl.inFov ) ) {
				PerformAction( "Torso_TurnRight90", 4, true );
				return true;
			}
			if ( delta < -limit || ( delta < 0.0f && !enemy.fl.inFov ) ) {
				PerformAction( "Torso_TurnLeft90", 4, true );
				return true;
			}
		}
		return idAI::CheckActions();
	}

	const bool hasEnemy = enemy.ent != NULL;
	if ( hasEnemy ) {
		// With no firing position in reach she walks at her enemy instead of
		// standing as a turret. Ranged combat still comes first.
		combat.tacticalMaskAvailable |= AITACTICAL_MELEE_BIT;
		if ( !move.fl.moving ) {
			TurnToward( enemy.lastKnownPosition );
		}
	}

	if ( !move.fl.moving && gameLocal.time > nextTurnTime ) {
		const float delta = idMath::AngleNormalize180( move.ideal_yaw - move.current_yaw );
		if ( delta >= VALKARYNE_TURN_STEP ) {
			PerformAction( "Torso_TurnRight90", 4, true );
			return true;
		}
		if ( delta <= -VALKARYNE_TURN_STEP ) {
			PerformAction( "Torso_TurnLeft90", 4, true );
			return true;
		}
	}

	if ( quietActionTime < 0 || !hasEnemy || move.fl.moving ) {
		quietActionTime = actionTime;
	}
	const bool quiet = actionTime - quietActionTime > VALKARYNE_QUIET_TIME;

	// standing with her enemy ahead: the blast wave, when it is due
	if ( !move.fl.moving && !HordeRangedFireBlocked() && BlastWaveReady() ) {
		StartBlastWave();
		quietActionTime = actionTime;
		return true;
	}

	const float authoredReach = AuthoredReach();
	const float longReach = Max( authoredReach, actionPluginAttackBig.maxRange );
	bool vantage = combat.attackRange[1] > authoredReach;
	if ( vantage && ( !hasEnemy || gameLocal.time > vantageEndTime ) ) {
		// look again for a place inside her own range
		combat.attackRange[1] = authoredReach;
		vantage = false;
		ForceTacticalUpdate();
	}

	// Her authored attacks leave two holes, filled here for this one check
	// and put back, so her saved action settings stay the definition's.
	const float authoredMinRange = actionRangedAttack.minRange;
	const float authoredMaxRange = actionRangedAttack.maxRange;
	const bool authoredMeleeOff = actionMeleeAttack.fl.disabled;
	if ( hasEnemy && enemy.range < authoredMinRange && !TestMelee() ) {
		// inside her guns' minimum range, but above or below her arms or
		// behind something: shoot
		actionRangedAttack.minRange = 0.0f;
		actionMeleeAttack.fl.disabled = true;
	}
	if ( hasEnemy && ( quiet || vantage || combat.tacticalCurrent == AITACTICAL_TURRET ) ) {
		// she cannot get nearer: her guns reach as far as they do plugged in
		actionRangedAttack.maxRange = Max( authoredMaxRange, longReach );
	}
	const bool acted = idAI::CheckActions();
	actionRangedAttack.minRange = authoredMinRange;
	actionRangedAttack.maxRange = authoredMaxRange;
	actionMeleeAttack.fl.disabled = authoredMeleeOff;

	if ( acted ) {
		quietActionTime = actionTime;
		return true;
	}
	if ( quiet ) {
		// an enemy, and nothing she can do about it from here
		quietActionTime = actionTime;
		if ( combat.tacticalCurrent == AITACTICAL_TURRET && !vantage ) {
			// No place inside her range to fight from, and no way to her
			// enemy: ranged combat may take any place she can see it from.
			if ( DebugActions() ) {
				gameLocal.Printf( "%d %s: seeking a vantage\n", gameLocal.time, name.c_str() );
			}
			combat.attackRange[1] = longReach;
			vantageEndTime = gameLocal.time + VALKARYNE_VANTAGE_TIME;
			ForceTacticalUpdate();
		} else {
			if ( DebugActions() ) {
				gameLocal.Printf( "%d %s: closing in\n", gameLocal.time, name.c_str() );
			}
			MoveToEnemy();
		}
	}
	return false;
}

/*
================
riMonsterValkaryne::Event_Docked
================
*/
void riMonsterValkaryne::Event_Docked( void ) {
	if ( undockRequested || spawnArgs.GetBool( "openq4_dockingComplete" ) ) {
		return;
	}
	SetDocked( true );
}

/*
================
riMonsterValkaryne::Event_Undock
================
*/
void riMonsterValkaryne::Event_Undock( void ) {
	if ( health <= 0 || spawnArgs.GetBool( "openq4_dockingComplete" ) ) {
		return;
	}
	// An early sphere kill still consumes the one-time docking request.
	spawnArgs.SetBool( "openq4_dockingRequested", true );
	undockRequested = true;
}

/*
================
riMonsterValkaryne::State_Killed
================
*/
stateResult_t riMonsterValkaryne::State_Killed( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			disablePain = true;
			StopAnimState( ANIMCHANNEL_TORSO );
			StopAnimState( ANIMCHANNEL_LEGS );
			if ( head ) {
				StopAnimState( ANIMCHANNEL_HEAD );
			}
			OverrideAnim( ANIMCHANNEL_LEGS );
			PlayAnim( ANIMCHANNEL_TORSO, "death", 0 );
			return SRESULT_STAGE( STAGE_WAIT );

		case STAGE_WAIT:
			if ( AnimDone( ANIMCHANNEL_TORSO, 0 ) ) {
				if ( spawnArgs.GetBool( "remove_on_death" ) ) {
					PostState( "State_Remove" );
				} else {
					PostState( "State_Dead" );
				}
				return SRESULT_DONE;
			}
			return SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}

/*
================
riMonsterValkaryne::State_Undock
================
*/
stateResult_t riMonsterValkaryne::State_Undock( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			PlayAnim( ANIMCHANNEL_TORSO, "plugin_to_idle", parms.blendFrames );
			return SRESULT_STAGE( STAGE_WAIT );

		case STAGE_WAIT:
			if ( AnimDone( ANIMCHANNEL_TORSO, parms.blendFrames ) ) {
				SetDocked( false );
				undockRequested = false;
				spawnArgs.SetBool( "openq4_dockingComplete", true );
				return SRESULT_DONE;
			}
			return SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}

/*
================
riMonsterValkaryne::State_Torso_PluginAttackBig
================
*/
stateResult_t riMonsterValkaryne::State_Torso_PluginAttackBig( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT: {
			// Three docked volleys are authored: twin railguns
			// (plugin_range_attack1), grenades (2) and the death ray (_big).
			// Her definition's action draws only from the numbered two; the
			// expansion's code ignored that draw and always fired the death
			// ray. openQ4 fires all three, one in three each: PerformAction's
			// saved draw (actionAnimNum) for two of them, the death ray for
			// the third. A draw that is not a docked volley keeps the ray.
			const idAnim *chosen = actionAnimNum > 0 ? animator.GetAnim( actionAnimNum ) : NULL;
			const char *volley = chosen && !idStr::Icmpn( chosen->FullName(), "plugin_range_attack", 19 ) &&
				gameLocal.random.RandomInt( 3 ) != 0 ? chosen->FullName() : "plugin_range_attack_big";
			if ( DebugActions() ) {
				gameLocal.Printf( "%d %s:   volley %s\n", gameLocal.time, name.c_str(), volley );
			}
			OverrideAnim( ANIMCHANNEL_LEGS );
			PlayAnim( ANIMCHANNEL_TORSO, volley, parms.blendFrames );
			// Commit the beam to the position telegraphed by its windup. The
			// recovered clip locks at frame 70 and fires at 96 at double rate:
			// only about half a second to escape its wide spread. At the
			// campaign's run speed that makes the exposed descent pipes lethal
			// even while running. Keep the damage and burst, but give the whole
			// windup to move out of the aimed area. This flag and the recorded
			// enemy positions already survive saves and reset when actions end.
			// The two short volleys follow the same rule.
			enemy.fl.lockOrigin = true;
			return SRESULT_STAGE( STAGE_WAIT );
		}

		case STAGE_WAIT:
			return AnimDone( ANIMCHANNEL_TORSO, parms.blendFrames ) ? SRESULT_DONE : SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}

/*
================
riMonsterValkaryne::State_Torso_PluginShockwave

She keeps her plugged-in pose, as the definition's commented-out
"plugin_shockwave_attack" did (idle_plugin with the effect and the stomp).
================
*/
stateResult_t riMonsterValkaryne::State_Torso_PluginShockwave( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_WINDUP,
		STAGE_RECOVER
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			StartSound( "snd_shockwave", SND_CHANNEL_WEAPON, 0, false, NULL );
			shockwaveTime = gameLocal.time + VALKARYNE_SHOCKWAVE_WINDUP;
			return SRESULT_STAGE( STAGE_WINDUP );

		case STAGE_WINDUP: {
			if ( gameLocal.time < shockwaveTime ) {
				return SRESULT_WAIT;
			}
			const idVec3 origin = physicsObj.GetOrigin();
			if ( DebugActions() ) {
				gameLocal.Printf( "%d %s: shockwave\n", gameLocal.time, name.c_str() );
			}
			gameLocal.PlayEffect( gameLocal.GetEffect( spawnArgs, "fx_stomp_wave" ), origin, idVec3( 0.0f, 0.0f, 1.0f ).ToMat3(), false, origin );
			shockwaveHitEnts.Clear();
			PostEventMS( &EV_Valkaryne_Shockwave, 0, origin, VALKARYNE_SHOCKWAVE_START );
			shockwaveTime = gameLocal.time + VALKARYNE_SHOCKWAVE_RECOVER;
			return SRESULT_STAGE( STAGE_RECOVER );
		}

		case STAGE_RECOVER:
			return gameLocal.time < shockwaveTime ? SRESULT_WAIT : SRESULT_DONE;
	}
	return SRESULT_ERROR;
}

/*
================
riMonsterValkaryne::BlastWaveContent

The two clips are on her model, and the bolt and its effects exist. Spawn
and Restore ask too, which loads the effects with the map.
================
*/
bool riMonsterValkaryne::BlastWaveContent( void ) const {
	if ( cachedBlastWaveContent >= 0 ) {
		return cachedBlastWaveContent != 0;
	}
	return animator.GetAnim( "plugin_wave_attack" ) != 0 && animator.GetAnim( "ranged_wave_attack" ) != 0 &&
		gameLocal.FindEntityDefDict( VALKARYNE_BLASTWAVE_BOLT, false ) != NULL &&
		declManager->FindEffect( VALKARYNE_BLASTWAVE_FLY, false ) != NULL &&
		declManager->FindEffect( VALKARYNE_BLASTWAVE_IMPACT, false ) != NULL;
}

/*
================
riMonsterValkaryne::BlastWaveReady

Due, and an enemy she can see is ahead of her inside the wave's range.
================
*/
bool riMonsterValkaryne::BlastWaveReady( void ) {
	if ( nextWaveTime < 0 ) {
		nextWaveTime = gameLocal.time + VALKARYNE_BLASTWAVE_FIRST;
	}
	if ( gameLocal.time < nextWaveTime || !enemy.ent || !IsEnemyVisible() ) {
		return false;
	}
	if ( enemy.range < actionPluginAttackBig.minRange || enemy.range > combat.aggressiveRange ) {
		return false;
	}
	if ( ( enemy.lastKnownPosition - physicsObj.GetOrigin() ) * viewAxis[ 0 ] <= 0.0f ) {
		return false;
	}
	return BlastWaveContent();
}

/*
================
riMonsterValkaryne::StartBlastWave
================
*/
void riMonsterValkaryne::StartBlastWave( void ) {
	nextWaveTime = gameLocal.time + VALKARYNE_BLASTWAVE_INTERVAL;
	PerformAction( "Torso_BlastWave", 4, true );
}

/*
================
riMonsterValkaryne::State_Torso_BlastWave

The clip for her stance. Its frame command fires the wave.
================
*/
stateResult_t riMonsterValkaryne::State_Torso_BlastWave( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			OverrideAnim( ANIMCHANNEL_LEGS );
			PlayAnim( ANIMCHANNEL_TORSO, docked ? "plugin_wave_attack" : "ranged_wave_attack", parms.blendFrames );
			return SRESULT_STAGE( STAGE_WAIT );

		case STAGE_WAIT:
			return AnimDone( ANIMCHANNEL_TORSO, parms.blendFrames ) ? SRESULT_DONE : SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}

/*
================
riMonsterValkaryne::Frame_BlastWave

The clips' recoil frame.
================
*/
stateResult_t riMonsterValkaryne::Frame_BlastWave( const stateParms_t &parms ) {
	FireBlastWave();
	return SRESULT_OK;
}

/*
================
riMonsterValkaryne::FireBlastWave

ai_valkaryneShots bolts from between her gun arms, in a fan across her front.
The fan's middle is pitched to pass an enemy ahead of her at knee height; its
ends stay level.
================
*/
void riMonsterValkaryne::FireBlastWave( void ) {
	const bool mpMode = gameLocal.isMultiplayer;
	const char *boltDefName = mpMode ? "projectile_blaster" : VALKARYNE_BLASTWAVE_BOLT;
	const idDict *base = gameLocal.FindEntityDefDict( boltDefName, false );
	if ( aifl.dead || !base || ( !mpMode && !BlastWaveContent() ) ) {
		return;
	}
	idDict bolt = *base;
	if ( !mpMode ) {
		bolt.Set( "fx_fly", VALKARYNE_BLASTWAVE_FLY );
		bolt.Set( "fx_impact", VALKARYNE_BLASTWAVE_IMPACT );
	}
	// The stock bolt's damage is 8, which made a four-second charge cost one
	// or two hits of that. At the user's choice each bolt does the damage her
	// definition names for her shockwave, the only figure the content gives
	// either wave (the Makron's stomp, 35). It is applied as a scale on the
	// stock bolt's own damage, not by giving the bolts that definition: its
	// 400 knockback, three bolts at once, threw a player hard enough to die
	// of the landing.
	float power = 1.0f;
	const idDict *stock = gameLocal.FindEntityDefDict( bolt.GetString( "def_damage" ), false );
	const idDict *wave = gameLocal.FindEntityDefDict( spawnArgs.GetString( "def_valkarye_shockwave_damage" ), false );
	if ( stock && wave && stock->GetFloat( "damage" ) > 0.0f && wave->GetFloat( "damage" ) > 0.0f ) {
		power = wave->GetFloat( "damage" ) / stock->GetFloat( "damage" );
	}

	const idVec3 up = -physicsObj.GetGravityNormal();
	idVec3 forward = viewAxis[ 0 ] - up * ( viewAxis[ 0 ] * up );
	forward.Normalize();
	const idVec3 right = forward.Cross( up );

	// between her two top barrels
	idVec3 muzzle = physicsObj.GetOrigin() + up * 128.0f + forward * 64.0f;
	const jointHandle_t leftBarrel = animator.GetJointHandle( "l_ranged_barrell_top" );
	const jointHandle_t rightBarrel = animator.GetJointHandle( "r_ranged_barrell_top" );
	idVec3 leftOrigin, rightOrigin;
	idMat3 unused;
	if ( leftBarrel != INVALID_JOINT && rightBarrel != INVALID_JOINT &&
		 GetJointWorldTransform( leftBarrel, gameLocal.time, leftOrigin, unused ) &&
		 GetJointWorldTransform( rightBarrel, gameLocal.time, rightOrigin, unused ) ) {
		muzzle = ( leftOrigin + rightOrigin ) * 0.5f;
	}

	// Knee height when the way there is clear. From her platform a near
	// enemy's knees are behind the platform's own rim, so try the chest and
	// the head before giving up and firing level.
	idVec3 middle = forward;
	if ( enemy.ent ) {
		static const float heights[] = { VALKARYNE_BLASTWAVE_KNEE, 40.0f, 64.0f };
		for ( int i = 0; i < sizeof( heights ) / sizeof( heights[0] ); i++ ) {
			const idVec3 target = enemy.lastKnownPosition + up * heights[ i ];
			const idVec3 toEnemy = target - muzzle;
			const float height = toEnemy * up;
			const float distance = ( toEnemy - up * height ).Length();
			if ( distance <= 1.0f || toEnemy * forward <= 0.0f ) {
				break;
			}
			trace_t tr;
			gameLocal.TracePoint( this, tr, muzzle, target, MASK_SHOT_RENDERMODEL, this );
			if ( tr.fraction >= 1.0f || gameLocal.GetTraceEntity( tr ) == enemy.ent ) {
				middle = forward * distance + up * height;
				middle.Normalize();
				break;
			}
		}
	}

	int shots = idMath::ClampInt( 1, 180, ai_valkaryneShots.GetInteger() );
	if ( mpMode ) {
		// Keep multiplayer fan within Horde snapshot/entity budgets and visible on remote clients.
		shots = Min( shots, 12 );
	}
	if ( DebugActions() ) {
		gameLocal.Printf( "%d %s: blast wave, %d bolts from %d %d %d, enemy at %d, damage x%.2f\n", gameLocal.time, name.c_str(), shots,
			(int)muzzle.x, (int)muzzle.y, (int)muzzle.z, enemy.ent ? (int)enemy.range : -1, power );
	}

	// as idAI::AttackProjectile starts one: from inside her, out to the muzzle
	trace_t start;
	gameLocal.TracePoint( this, start, physicsObj.GetAbsBounds().GetCenter(), muzzle, MASK_SHOT_RENDERMODEL, this );
	projectile = NULL;
	for ( int i = 0; i < shots; i++ ) {
		const float angle = shots > 1 ? DEG2RAD( VALKARYNE_BLASTWAVE_FAN * ( (float)i / ( shots - 1 ) - 0.5f ) ) : 0.0f;
		idVec3 dir = middle * idMath::Cos( angle ) + right * idMath::Sin( angle );
		dir.Normalize();
		idProjectile *shot = CreateProjectile( &bolt, start.endpos, dir );
		if ( shot ) {
			shot->Launch( start.endpos, dir, vec3_origin, 0.0f, power );
		}
		projectile = NULL;
	}
	lastAttackTime = gameLocal.time;
}

/*
================
riMonsterValkaryne::Event_Shockwave

One step of the ring: enemies standing in it on her floor, in sight of its
centre, take the shockwave's damage once as it passes.
================
*/
void riMonsterValkaryne::Event_Shockwave( const idVec3 &origin, float radius ) {
	if ( aifl.dead || radius > combat.attackRange[1] ) {
		return;
	}

	idEntity *entities[ 512 ];
	const int count = gameLocal.EntitiesWithinRadius( origin, radius, entities, 512 );
	const char *damageDef = spawnArgs.GetString( "def_valkarye_shockwave_damage" );
	for ( int i = 0; i < count; i++ ) {
		idEntity *ent = entities[ i ];
		if ( !ent || ent == this || !ent->fl.takedamage || !ent->IsType( idActor::GetClassType() ) ||
			 static_cast<idActor *>( ent )->team == team ) {
			continue;
		}
		if ( shockwaveHitEnts.FindIndex( ent->entityNumber ) >= 0 ) {
			continue;
		}
		const idVec3 &target = ent->GetPhysics()->GetOrigin();
		const float height = target.z - origin.z;
		if ( height < -VALKARYNE_SHOCKWAVE_BELOW || height > VALKARYNE_SHOCKWAVE_ABOVE ) {
			continue;
		}
		const float dist = ( target - origin ).LengthFast();
		if ( dist < radius - VALKARYNE_SHOCKWAVE_WIDTH || dist > radius ) {
			continue;
		}
		// in sight of her body: her feet sit inside her platform
		modelTrace_t result;
		if ( gameRenderWorld ) {
			if ( gameRenderWorld->FastWorldTrace( result, origin + idVec3( 0.0f, 0.0f, VALKARYNE_SHOCKWAVE_EYE ), ent->GetPhysics()->GetCenterMass() ) ) {
				continue;
			}
		} else {
			trace_t tr;
			gameLocal.TracePoint( this, tr, origin + idVec3( 0.0f, 0.0f, VALKARYNE_SHOCKWAVE_EYE ), ent->GetPhysics()->GetCenterMass(), MASK_OPAQUE, this );
			if ( tr.fraction < 1.0f && gameLocal.GetTraceEntity( tr ) != ent ) {
				continue;
			}
		}
		idVec3 dir = target - origin;
		if ( dir.LengthSqr() > 1e-4f ) {
			dir.NormalizeFast();
		} else {
			dir = viewAxis[ 0 ];
		}
		if ( DebugActions() ) {
			gameLocal.Printf( "%d %s: shockwave hits %s at %d\n", gameLocal.time, name.c_str(), ent->GetName(), (int)dist );
		}
		shockwaveHitEnts.Append( ent->entityNumber );
		ent->Damage( this, this, dir, damageDef, 1.0f, 0 );
	}

	const float stepRadius = VALKARYNE_SHOCKWAVE_STEP * ( (float)gameLocal.msec * 0.06f );
	PostEventMS( &EV_Valkaryne_Shockwave, gameLocal.msec, origin, radius + Max( 1.0f, stepRadius ) );
}

/*
================
riMonsterValkaryne::TurnNinety
================
*/
stateResult_t riMonsterValkaryne::TurnNinety( const stateParms_t &parms, const char *anim ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			OverrideAnim( ANIMCHANNEL_LEGS );
			PlayAnim( ANIMCHANNEL_TORSO, anim, parms.blendFrames );
			AnimTurn( 90.0f, true );
			return SRESULT_STAGE( STAGE_WAIT );

		case STAGE_WAIT:
			if ( !move.fl.moving && !AnimDone( ANIMCHANNEL_TORSO, 0 ) ) {
				return SRESULT_WAIT;
			}
			nextTurnTime = gameLocal.time + VALKARYNE_TURN_DELAY;
			AnimTurn( 0.0f, true );
			return SRESULT_DONE;
	}
	return SRESULT_ERROR;
}

/*
================
riMonsterValkaryne::State_Torso_TurnRight90
================
*/
stateResult_t riMonsterValkaryne::State_Torso_TurnRight90( const stateParms_t &parms ) {
	return TurnNinety( parms, "turn_right_90" );
}

/*
================
riMonsterValkaryne::State_Torso_TurnLeft90
================
*/
stateResult_t riMonsterValkaryne::State_Torso_TurnLeft90( const stateParms_t &parms ) {
	return TurnNinety( parms, "turn_left_90" );
}
