#include "../../Game_local.h"
#include "../../ai/AI_Manager.h"

/*
===============================================================================

	riMonsterRetch

	monster_q4x_retch: a Strogg support unit that buffs its allies.

	When it has no buff running it looks for another AI on its team that is not
	itself a retch and not already buffed, and picks one of two buffs at random:
	a defense buff (the ally takes defenseBoostMult of the damage it would) or
	a damage buff (the ally deals damageBoostMult). The ally and the retch get
	a matching overlay, and the retch plays its "buff" animation while a beam
	(fx_buffBeam) runs from its DM_muzzle1 joint to the ally. The buff lasts
	until either of them dies.

	It also strafes (action_strafe) while it has a clear shot, and holds its
	lightning while it rushes in to melee.

	Its def asks for aas96, which m02_trianfac does not ship and
	m01_stranarus_trench2 ships empty, so the four retches there could never
	move. Its bounds fit aas48, so a retch without its own AAS walks on that.

===============================================================================
*/

class riMonsterRetch : public idAI {
public:
	CLASS_PROTOTYPE( riMonsterRetch );

							riMonsterRetch( void );
	virtual					~riMonsterRetch( void );

	void					Spawn( void );
	void					Save( idSaveGame *savefile ) const;
	void					Restore( idRestoreGame *savefile );
	virtual void			Think( void );

protected:
	virtual bool			CheckActions( void );
	virtual void			OnDeath( void );
	virtual void			OnTacticalChange( aiTactical_t oldTactical );

private:
	bool					FindBuffTarget( void );
	bool					ApplyBuff( idAI *ally );
	void					Event_RestoreBuff( void );
	void					ClearBuff( void );
	void					UpdateBuffBeam( void );
	void					StopBuffBeam( void );
	void					UseFallbackAAS( void );

	bool					CheckAction_Strafe( rvAIAction *action, int animNum );

	rvAIAction				actionStrafe;

	idEntityPtr<idAI>		buffTarget;
	bool					defenseBuff;
	rvClientEntityPtr<rvClientEffect>	buffBeam;
	// Transient caches (never saved)
	jointHandle_t			muzzleJoint;
	int						nextBuffSearchTime;

	stateResult_t			State_Buff( const stateParms_t &parms );
	stateResult_t			State_BuffStop( const stateParms_t &parms );

	CLASS_STATES_PROTOTYPE( riMonsterRetch );
};

const idEventDef EV_RetchRestoreBuff( "<retchRestoreBuff>", NULL );

CLASS_DECLARATION( idAI, riMonsterRetch )
	EVENT( EV_RetchRestoreBuff, riMonsterRetch::Event_RestoreBuff )
END_CLASS

CLASS_STATES_DECLARATION( riMonsterRetch )
	STATE( "Buff",	riMonsterRetch::State_Buff )
	STATE( "BuffStop",	riMonsterRetch::State_BuffStop )
END_CLASS_STATES

static const char * const RETCH_DEFENSE_OVERLAY = "common/defense_boost_overlay";
static const char * const RETCH_DAMAGE_OVERLAY = "common/damage_boost_overlay";
static const float RETCH_BEAM_RANGE = 4096.0f;
static const char * const RETCH_FALLBACK_AAS = "aas48";

// AI_Move.cpp
bool ValidForBounds( const idAASSettings *settings, const idBounds &bounds );

/*
================
riMonsterRetch::riMonsterRetch
================
*/
riMonsterRetch::riMonsterRetch( void ) {
	defenseBuff = false;
	muzzleJoint = INVALID_JOINT;
	nextBuffSearchTime = 0;
}

riMonsterRetch::~riMonsterRetch( void ) {
	ClearBuff();
}

/*
================
riMonsterRetch::Spawn
================
*/
void riMonsterRetch::Spawn( void ) {
	actionStrafe.Init( spawnArgs, "action_strafe", NULL, 0 );
	buffTarget = NULL;
	muzzleJoint = animator.GetJointHandle( "DM_muzzle1" );
	nextBuffSearchTime = 0;
	UseFallbackAAS();
}

/*
================
riMonsterRetch::UseFallbackAAS

idAI's Spawn and Restore leave the AAS unset when the map lacks the def's.
================
*/
void riMonsterRetch::UseFallbackAAS( void ) {
	if ( aas != NULL ) {
		return;
	}
	idAAS *fallback = gameLocal.GetAAS( RETCH_FALLBACK_AAS );
	const idAASSettings *settings = fallback != NULL ? fallback->GetSettings() : NULL;
	if ( settings == NULL || !ValidForBounds( settings, physicsObj.GetBounds() ) ) {
		return;
	}
	aas = fallback;
	physicsObj.SetMaxStepHeight( settings->maxStepHeight );
	gameLocal.DPrintf( "%s: navigating with %s\n", name.c_str(), RETCH_FALLBACK_AAS );
}

/*
================
riMonsterRetch::Save
================
*/
void riMonsterRetch::Save( idSaveGame *savefile ) const {
	actionStrafe.Save( savefile );
	buffTarget.Save( savefile );
	savefile->WriteBool( defenseBuff );
}

/*
================
riMonsterRetch::Restore

Rebuild effects after the whole object graph has restored. v3 also needs its
buff ownership and scales reconstructed; v4 already persisted them on the ally.
================
*/
void riMonsterRetch::Restore( idRestoreGame *savefile ) {
	actionStrafe.Restore( savefile );
	buffTarget.Restore( savefile );
	savefile->ReadBool( defenseBuff );

	muzzleJoint = animator.GetJointHandle( "DM_muzzle1" );
	nextBuffSearchTime = 0;
	UseFallbackAAS();

	PostEventMS( &EV_RetchRestoreBuff, 0 );
}

void riMonsterRetch::Event_RestoreBuff( void ) {
	// buffBeam is not saved, but a beam running at the save comes back bound to this retch
	// (and State_Buff may have started another before this event ran). Stop them both; the
	// next UpdateBuffBeam starts a fresh one rather than the old one looping unsteered.
	StopBuffBeam();
	StopEffect( "fx_buffBeam" );
	idAI *ally = buffTarget.GetEntity();
	// The boost loops running at the save come back bound to both bodies as well, and
	// ApplyBuff plays them again, so stop the restored ones. A v3 save leaves the ally
	// without an owner until ApplyBuff runs; a boost bound to it then is this retch's.
	const idDecl *boostFx = gameLocal.GetEffect( spawnArgs, defenseBuff ? "fx_defenseBoost" : "fx_damageBoost" );
	if ( boostFx != NULL ) {
		StopEffect( boostFx );
		if ( ally != NULL && ( ally->GetRetchBuffOwner() == this || ally->GetRetchBuffOwner() == NULL ) ) {
			ally->StopEffect( boostFx );
		}
	}
	if ( aifl.dead || ally == NULL || ally->aifl.dead || ally->IsHidden() || !ApplyBuff( ally ) ) {
		ClearBuff();
	}
}

void riMonsterRetch::Think( void ) {
	idAI *ally = buffTarget.GetEntity();
	if ( GetRetchBuffOwner() == this && ( ally == NULL || ally->aifl.dead || ally->IsHidden() ) ) {
		ClearBuff();
	}
	idAI::Think();
}

/*
================
riMonsterRetch::ApplyBuff
================
*/
bool riMonsterRetch::ApplyBuff( idAI *ally ) {
	const idMaterial *overlay = declManager->FindMaterial( defenseBuff ? RETCH_DEFENSE_OVERLAY : RETCH_DAMAGE_OVERLAY );
	const float dealt = defenseBuff ? 1.0f : spawnArgs.GetFloat( "damageBoostMult", "1" );
	const float taken = defenseBuff ? spawnArgs.GetFloat( "defenseBoostMult", "1" ) : 1.0f;
	// A v4 restore already owns its saved modifiers. Recreate its effects
	// without recalculating an active buff from possibly changed spawn args.
	if ( ally->GetRetchBuffOwner() != this && !ally->ApplyRetchBuff( this, dealt, taken, overlay ) ) {
		return false;
	}
	if ( GetRetchBuffOwner() != this ) {
		ApplyRetchBuff( this, 1.0f, 1.0f, overlay );
	}
	if ( DebugActions() ) {
		gameLocal.Printf( "%d %s: buffs %s (%s)\n", gameLocal.time, name.c_str(), ally->GetName(), defenseBuff ? "defense" : "damage" );
	}
	const idDecl *boostFx = gameLocal.GetEffect( spawnArgs, defenseBuff ? "fx_defenseBoost" : "fx_damageBoost" );
	if ( boostFx != NULL ) {
		ally->PlayEffect( boostFx, ally->GetAnimator()->GetJointHandle( "origin" ), vec3_origin, mat3_identity, true );
		PlayEffect( boostFx, animator.GetJointHandle( "origin" ), vec3_origin, mat3_identity, true );
	}
	return true;
}

/*
================
riMonsterRetch::ClearBuff
================
*/
void riMonsterRetch::ClearBuff( void ) {
	idAI *ally = buffTarget.GetEntity();
	const idDecl *boostFx = gameLocal.GetEffect( spawnArgs, defenseBuff ? "fx_defenseBoost" : "fx_damageBoost" );
	if ( ally != NULL && ally->GetRetchBuffOwner() == this ) {
		ally->ClearRetchBuff( this );
		if ( boostFx != NULL ) {
			ally->StopEffect( boostFx );
		}
	}
	if ( boostFx != NULL ) {
		StopEffect( boostFx );
	}
	ClearRetchBuff( this );
	buffTarget = NULL;
	StopBuffBeam();
}

/*
================
riMonsterRetch::FindBuffTarget
================
*/
bool riMonsterRetch::FindBuffTarget( void ) {
	if ( gameLocal.time < nextBuffSearchTime ) {
		return false;
	}
	const float maxRange = Min( RETCH_BEAM_RANGE, Max( combat.visRange, 1024.0f ) );
	const float maxRangeSqr = Square( maxRange );
	const idVec3 &myOrigin = physicsObj.GetOrigin();
	idAI *bestAlly = NULL;
	float bestScore = -1.0f;
	for ( idActor *actor = aiManager.GetAllyTeam( (aiTeam_t)team ); actor != NULL; actor = actor->teamNode.Next() ) {
		if ( actor == this || !actor->IsType( idAI::GetClassType() ) || actor->IsType( riMonsterRetch::GetClassType() ) ) {
			continue;
		}
		idAI *ally = static_cast<idAI *>( actor );
		if ( ally->aifl.dead || ally->IsHidden() || ally->fl.isDormant || ally->IsFrozenSolid() || ally->GetRetchBuffOwner() != NULL ) {
			continue;
		}
		const float distSqr = ( ally->GetPhysics()->GetOrigin() - myOrigin ).LengthSqr();
		if ( distSqr > maxRangeSqr ) {
			continue;
		}
		// Prioritize high-value allies (bosses/heavies) nearby over weak chaff.
		const float dist = Max( 128.0f, idMath::Sqrt( distSqr ) );
		const float score = float( Max( 1, ally->health ) ) / dist;
		if ( score <= bestScore || !CanSee( ally, false ) ) {
			continue;
		}
		bestScore = score;
		bestAlly = ally;
	}
	if ( bestAlly == NULL ) {
		nextBuffSearchTime = gameLocal.time + 500;
		return false;
	}
	defenseBuff = ( gameLocal.random.RandomInt( 2 ) == 0 );
	if ( !ApplyBuff( bestAlly ) ) {
		nextBuffSearchTime = gameLocal.time + 500;
		return false;
	}
	buffTarget = bestAlly;
	TurnToward( bestAlly->GetPhysics()->GetOrigin() );
	return true;
}

/*
================
riMonsterRetch::UpdateBuffBeam

Runs the beam from the retch's muzzle to the middle of its ally.
================
*/
void riMonsterRetch::UpdateBuffBeam( void ) {
	idAI *ally = buffTarget.GetEntity();
	if ( ally == NULL ) {
		StopBuffBeam();
		return;
	}

	idVec3 start;
	idMat3 axis;
	if ( muzzleJoint != INVALID_JOINT ) {
		GetJointWorldTransform( muzzleJoint, gameLocal.time, start, axis );
	} else {
		start = GetEyePosition();
	}

	idVec3 dir = ally->GetPhysics()->GetAbsBounds().GetCenter() - start;
	if ( dir.Normalize() < VECTOR_EPSILON ) {
		dir = viewAxis[0];
	}
	trace_t tr;
	gameLocal.TracePoint( this, tr, start, start + dir * RETCH_BEAM_RANGE, MASK_SHOT_RENDERMODEL, this );

	rvClientEffect *beam = buffBeam.GetEntity();
	if ( beam != NULL && beam->GetBindMaster().GetEntity() == this ) {
		// Bound to the retch: its origin is kept in the retch's local space, SetAxis takes a
		// world axis, and the end point stays in world space.
		beam->SetOrigin( ( start - renderEntity.origin ) * renderEntity.axis.Transpose() );
		beam->SetAxis( dir.ToMat3() );
		beam->SetEndOrigin( tr.endpos );
		return;
	}
	// Bound to the retch, so a save restores it onto the retch's effect list (where
	// Event_RestoreBuff stops it) and removing the retch removes it. Stop( false ) unbinds
	// a beam as it fades, so a beam stopped elsewhere is replaced.
	const idDecl *beamFx = gameLocal.GetEffect( spawnArgs, "fx_buffBeam" );
	buffBeam = ( beamFx != NULL ) ? PlayEffect( beamFx, start, dir.ToMat3(), true, tr.endpos ) : NULL;
}

/*
================
riMonsterRetch::StopBuffBeam
================
*/
void riMonsterRetch::StopBuffBeam( void ) {
	rvClientEffect *beam = buffBeam.GetEntity();
	if ( beam != NULL ) {
		beam->Stop();
	}
	buffBeam = NULL;
}

/*
================
riMonsterRetch::CheckAction_Strafe
================
*/
bool riMonsterRetch::CheckAction_Strafe( rvAIAction *action, int animNum ) {
	if ( !enemy.fl.visible || !enemy.fl.inFov || !move.fl.done ) {
		return false;
	}
	return animNum == -1 || TestAnimMove( animNum );
}

/*
================
riMonsterRetch::CheckActions
================
*/
bool riMonsterRetch::CheckActions( void ) {
	if ( CheckPainActions() ) {
		return true;
	}

	idAI *ally = buffTarget.GetEntity();

	// the buff ends when the ally dies or hides
	if ( ally != NULL && ( ally->aifl.dead || ally->IsHidden() ) ) {
		ClearBuff();
		ally = NULL;
	}

	if ( ally == NULL && FindBuffTarget() ) {
		PerformAction( "Buff", 2, true );
		return true;
	}

	if ( PerformAction( &actionStrafe, (checkAction_t)&riMonsterRetch::CheckAction_Strafe ) ) {
		return true;
	}
	return idAI::CheckActions();
}

/*
================
riMonsterRetch::OnTacticalChange
================
*/
void riMonsterRetch::OnTacticalChange( aiTactical_t oldTactical ) {
	actionRangedAttack.fl.disabled = ( combat.tacticalCurrent == AITACTICAL_MELEE );
}

/*
================
riMonsterRetch::OnDeath
================
*/
void riMonsterRetch::OnDeath( void ) {
	ClearBuff();
	idAI::OnDeath();
}

/*
================
riMonsterRetch::State_Buff
================
*/
stateResult_t riMonsterRetch::State_Buff( const stateParms_t &parms ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT
	};
	switch ( parms.stage ) {
		case STAGE_INIT:
			PostAnimState( ANIMCHANNEL_TORSO, "BuffStop", 0, 0, SFLAG_ONCLEAR );
			OverrideAnim( ANIMCHANNEL_LEGS );
			PlayAnim( ANIMCHANNEL_TORSO, "buff", parms.blendFrames );
			return SRESULT_STAGE( STAGE_WAIT );

		case STAGE_WAIT:
			UpdateBuffBeam();
			if ( AnimDone( ANIMCHANNEL_TORSO, parms.blendFrames ) ) {
				StopBuffBeam();
				return SRESULT_DONE;
			}
			return SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}


/*
================
riMonsterRetch::State_BuffStop
================
*/
stateResult_t riMonsterRetch::State_BuffStop( const stateParms_t &parms ) {
	StopBuffBeam();
	return SRESULT_DONE;
}
