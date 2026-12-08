#include "../../Game_local.h"
#include "../../ai/Monster_Turret.h"

/*
===============================================================================

	riMonsterTurret

	The expansion's version of rvMonsterTurret. Awakening turret spawns become one
	(the campaign-scoped substitution below), and without the keys that switch its
	additions on it behaves exactly like the stock turret.

	"dynamicAccuracy": every burst starts wild and tightens as it goes: over
	"accuracyLerpTime" milliseconds its blaster spread falls from
	"dynamicAccuracyMax" to "dynamicAccuracyMin" (the m01 beach turrets).

	"delayedTracking": it lets its target get "10 degrees" away before it
	turns ("snd_turn"), stops with "snd_stop", and only fires again once it
	is facing its target and "lockDelay" seconds have passed since it stopped
	(the m04 prison turrets).

	"scanAnim": it sweeps until an enemy is visible, then drops back to
	"idle" to track it (the prison security cameras).

===============================================================================
*/

class riMonsterTurret : public rvMonsterTurret {
public:
	CLASS_PROTOTYPE( riMonsterTurret );

							riMonsterTurret( void );

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );

protected:
	virtual bool			CheckActions( void );
	virtual void			OnDeath( void );

private:
	void					ReadSpawnArgs( void );
	bool					UpdateTracking( void );

	bool					dynamicAccuracy;
	int						accuracyLerpTime;
	float					accuracyMin;
	float					accuracyMax;
	int						burstStartTime;

	bool					turning;
	int						holdFireUntil;

	// Transient cached spawnArgs (not saved)
	bool					delayedTracking;
	int						lockDelayMs;
	idStr					scanAnimName;
	int						scanAnimNum;
	int						idleAnimNum;
	float					lastDynamicAccuracy;

	stateResult_t			State_Combat( const stateParms_t &parms );
	stateResult_t			State_Torso_BlasterAttack( const stateParms_t &parms );

	CLASS_STATES_PROTOTYPE( riMonsterTurret );
};

CLASS_DECLARATION( rvMonsterTurret, riMonsterTurret )
END_CLASS

CLASS_STATES_DECLARATION( riMonsterTurret )
	STATE( "State_Combat",			riMonsterTurret::State_Combat )
	STATE( "Torso_BlasterAttack",	riMonsterTurret::State_Torso_BlasterAttack )
END_CLASS_STATES

SPAWNCLASS_SUBSTITUTION_FOR_GAME( "q4xbase", rvMonsterTurret, riMonsterTurret )

static const float TURRET_TRACKING_SLACK = 10.0f;

/*
================
riMonsterTurret::riMonsterTurret
================
*/
riMonsterTurret::riMonsterTurret( void ) {
	dynamicAccuracy = false;
	accuracyLerpTime = 0;
	accuracyMin = 0.0f;
	accuracyMax = 0.0f;
	burstStartTime = 0;
	turning = false;
	holdFireUntil = 0;
	delayedTracking = false;
	lockDelayMs = 1500;
	scanAnimNum = 0;
	idleAnimNum = 0;
	lastDynamicAccuracy = -1.0f;
}

/*
================
riMonsterTurret::ReadSpawnArgs
================
*/
void riMonsterTurret::ReadSpawnArgs( void ) {
	dynamicAccuracy = spawnArgs.GetBool( "dynamicAccuracy" );
	accuracyLerpTime = spawnArgs.GetInt( "accuracyLerpTime", "4000" );
	accuracyMin = spawnArgs.GetFloat( "dynamicAccuracyMin", "0.25" );
	accuracyMax = spawnArgs.GetFloat( "dynamicAccuracyMax", "5.0" );
	delayedTracking = spawnArgs.GetBool( "delayedTracking" );
	lockDelayMs = SEC2MS( spawnArgs.GetFloat( "lockDelay", "1.5" ) );
	scanAnimName = spawnArgs.GetString( "scanAnim" );
	scanAnimNum = scanAnimName.Length() ? animator.GetAnim( scanAnimName.c_str() ) : 0;
	idleAnimNum = animator.GetAnim( "idle" );
	lastDynamicAccuracy = -1.0f;
}

/*
================
riMonsterTurret::OnDeath
================
*/
void riMonsterTurret::OnDeath( void ) {
	if ( turning ) {
		StopSound( SND_CHANNEL_WEAPON, false );
		turning = false;
	}
	rvMonsterTurret::OnDeath();
}

/*
================
riMonsterTurret::Spawn
================
*/
void riMonsterTurret::Spawn( void ) {
	ReadSpawnArgs();
}

/*
================
riMonsterTurret::Save
================
*/
void riMonsterTurret::Save( idSaveGame *savefile ) const {
	savefile->WriteInt( burstStartTime );
	savefile->WriteBool( turning );
	savefile->WriteInt( holdFireUntil );
}

/*
================
riMonsterTurret::Restore
================
*/
void riMonsterTurret::Restore( idRestoreGame *savefile ) {
	savefile->ReadInt( burstStartTime );
	savefile->ReadBool( turning );
	savefile->ReadInt( holdFireUntil );
	ReadSpawnArgs();
}

/*
================
riMonsterTurret::UpdateTracking

Delayed tracking: true once the turret faces its target and may fire.
================
*/
bool riMonsterTurret::UpdateTracking( void ) {
	const float yawDelta = idMath::Fabs( idMath::AngleNormalize180( move.ideal_yaw - move.current_yaw ) );
	const bool facing = yawDelta < 0.5f;

	if ( !turning && yawDelta > TURRET_TRACKING_SLACK ) {
		StartSound( "snd_turn", SND_CHANNEL_WEAPON, 0, false, NULL );
		turning = true;
	} else if ( turning && facing ) {
		StopSound( SND_CHANNEL_WEAPON, false );
		StartSound( "snd_stop", SND_CHANNEL_WEAPON, 0, false, NULL );
		holdFireUntil = gameLocal.time + lockDelayMs;
		turning = false;
	}

	return facing && gameLocal.time >= holdFireUntil;
}

/*
================
riMonsterTurret::CheckActions
================
*/
bool riMonsterTurret::CheckActions( void ) {
	if ( !delayedTracking ) {
		return rvMonsterTurret::CheckActions();
	}
	if ( UpdateTracking() && PerformAction( &actionBlasterAttack, (checkAction_t)&idAI::CheckAction_RangedAttack, &actionTimerRangedAttack ) ) {
		return true;
	}
	return idAI::CheckActions();
}

/*
================
riMonsterTurret::State_Combat
================
*/
stateResult_t riMonsterTurret::State_Combat( const stateParms_t &parms ) {
	if ( !enemy.ent ) {
		CheckForEnemy( true );
	}

	// A teammate can supply an unseen enemy before our first combat frame.
	// Always initialize the pose, and keep sweeping until there is something
	// this camera can actually see. Do not restart the cycle on every frame.
	if ( scanAnimName.Length() && scanAnimNum > 0 ) {
		const bool watching = IsEnemyVisible();
		const char *anim = watching ? "idle" : scanAnimName.c_str();
		const int animNum = watching ? idleAnimNum : scanAnimNum;
		const idAnimBlend *blend = animator.CurrentAnim( ANIMCHANNEL_ALL );
		const idAnim *current = blend ? blend->Anim() : NULL;
		if ( animNum > 0 && ( current == NULL || idStr::Icmp( current->Name(), anim ) ) ) {
			animator.CycleAnim( ANIMCHANNEL_ALL, animNum, gameLocal.time, 0 );
		}
		if ( !watching ) {
			return SRESULT_WAIT;
		}
	}

	FaceEnemy();
	UpdateAction();
	return SRESULT_WAIT;
}

/*
================
riMonsterTurret::State_Torso_BlasterAttack
================
*/
stateResult_t riMonsterTurret::State_Torso_BlasterAttack( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_FIRE,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			DisableAnimState( ANIMCHANNEL_LEGS );
			shots = Max( 1, (int)( ( minShots + gameLocal.random.RandomInt( Max( 0, maxShots - minShots ) + 1 ) ) * combat.aggressiveScale ) );
			burstStartTime = gameLocal.time;
			if ( dynamicAccuracy ) {
				const float initialAcc = ( accuracyLerpTime > 0 ) ? accuracyMax : accuracyMin;
				lastDynamicAccuracy = initialAcc;
				spawnArgs.SetFloat( "attack_blaster_accuracy", initialAcc );
			}
			return SRESULT_STAGE( STAGE_FIRE );

		case STAGE_FIRE:
			PlayAnim( ANIMCHANNEL_TORSO, "range_attack", 2 );
			return SRESULT_STAGE( STAGE_WAIT );

		case STAGE_WAIT:
			if ( AnimDone( ANIMCHANNEL_TORSO, 2 ) ) {
				if ( --shots <= 0 || !enemy.ent || !IsEnemyVisible() || !enemy.fl.inFov || HordeRangedFireBlocked() ) {
					return SRESULT_DONE;
				}
				return SRESULT_STAGE( STAGE_FIRE );
			}
			if ( dynamicAccuracy ) {
				const float settled = accuracyLerpTime > 0 ? idMath::ClampFloat( 0.0f, 1.0f, (float)( gameLocal.time - burstStartTime ) / accuracyLerpTime ) : 1.0f;
				const float nextAcc = ( 1.0f - settled ) * ( accuracyMax - accuracyMin ) + accuracyMin;
				if ( idMath::Fabs( nextAcc - lastDynamicAccuracy ) > 0.01f ) {
					lastDynamicAccuracy = nextAcc;
					spawnArgs.SetFloat( "attack_blaster_accuracy", nextAcc );
				}
			}
			return SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}
