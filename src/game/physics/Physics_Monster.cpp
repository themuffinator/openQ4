
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"

CLASS_DECLARATION( idPhysics_Actor, idPhysics_Monster )
END_CLASS

const float OVERCLIP = 1.001f;

/*
=====================
idPhysics_Monster::CheckGround
=====================
*/
void idPhysics_Monster::CheckGround( monsterPState_t &state ) {
	trace_t groundTrace;
	idVec3 down;

	if ( fly || gravityNormal == vec3_zero ) {
		state.onGround = false;
		groundEntityPtr = NULL;
		return;
	}

	down = state.origin + gravityNormal * CONTACT_EPSILON;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	gameLocal.Translation( self, groundTrace, state.origin, down, clipModel, clipModel->GetAxis(), clipMask, self );
// RAVEN END

	if ( groundTrace.fraction == 1.0f ) {
		state.onGround = false;
		groundEntityPtr = NULL;
		return;
	}

	if ( ( groundTrace.c.normal * -gravityNormal ) < minFloorCosine ) {
		state.onGround = false;
		groundEntityPtr = NULL;
		return;
	}

	groundEntityPtr = gameLocal.entities[ groundTrace.c.entityNum ];
	state.onGround = true;

	// let the entity know about the collision
	self->Collide( groundTrace, state.velocity );

	// apply impact to a non world floor entity
	if ( groundTrace.c.entityNum != ENTITYNUM_WORLD && groundEntityPtr.GetEntity() ) {
		impactInfo_t info;
		groundEntityPtr.GetEntity()->GetImpactInfo( self, groundTrace.c.id, groundTrace.c.point, &info );
		if ( info.invMass != 0.0f ) {
			groundEntityPtr.GetEntity()->ApplyImpulse( self, groundTrace.c.id, groundTrace.c.point, state.velocity  / ( info.invMass * 10.0f ) );
		}
	}
}

/*
=====================
idPhysics_Monster::SlideMove
=====================
*/
monsterMoveResult_t idPhysics_Monster::SlideMove( idVec3 &start, idVec3 &velocity, const idVec3 &delta, trace_t *firstImpact ) {
	const int MAX_CLIP_PLANES = 5;
	idVec3 planes[MAX_CLIP_PLANES];
	int numPlanes = 0;
	trace_t tr;
	idVec3 move;
	bool hitAny = false;

	blockingEntity = NULL;
	if ( firstImpact ) {
		memset( firstImpact, 0, sizeof( *firstImpact ) );
		firstImpact->fraction = 1.0f;
	}

	move = delta;
	for ( int bump = 0; bump < 4; bump++ ) {
		if ( move.LengthSqr() < 1e-8f ) {
			return hitAny ? MM_SLIDING : MM_OK;
		}
// RAVEN BEGIN
// ddynerman: multiple collision worlds
		gameLocal.Translation( self, tr, start, start + move, clipModel, clipModel->GetAxis(), clipMask, self );
// RAVEN END

		if ( tr.fraction > 0.0f ) {
			start = tr.endpos;
		}

		if ( tr.fraction >= 1.0f ) {
			return hitAny ? MM_SLIDING : MM_OK;
		}

		hitAny = true;
		if ( tr.c.entityNum != ENTITYNUM_NONE ) {
			blockingEntity = gameLocal.entities[ tr.c.entityNum ];
		}
		if ( firstImpact && firstImpact->fraction >= 1.0f ) {
			*firstImpact = tr;
		}

		// Guard against degenerate/startsolid zero normals so we do not burn bumps on a no-op projection
		if ( tr.c.normal.LengthSqr() < 1e-6f ) {
			velocity.Zero();
			return MM_BLOCKED;
		}

		// Scale remaining movement delta by unused fraction to prevent wall-slide speed surges
		move *= ( 1.0f - tr.fraction );

		if ( numPlanes >= MAX_CLIP_PLANES ) {
			velocity.Zero();
			return MM_BLOCKED;
		}

		int p;
		for ( p = 0; p < numPlanes; p++ ) {
			if ( tr.c.normal * planes[p] > 0.99f ) {
				move.ProjectOntoPlane( tr.c.normal, OVERCLIP );
				velocity.ProjectOntoPlane( tr.c.normal, OVERCLIP );
				// Nudge slightly off a grazed duplicate plane so floating-point precision
				// does not cause repeated zero-fraction hits.
				if ( tr.fraction == 0.0f ) {
					move += tr.c.normal * 0.01f;
				}
				break;
			}
		}
		if ( p < numPlanes ) {
			if ( move * delta <= 0.0f ) {
				return MM_BLOCKED;
			}
			continue;
		}
		planes[numPlanes++] = tr.c.normal;

		// Multi-plane clip with 2-plane obtuse-corner fallback, crease resolution, and 3-plane corner detection
		bool clipped = false;
		for ( int i = 0; i < numPlanes; i++ ) {
			if ( move * planes[i] >= 0.0f ) {
				continue;
			}
			idVec3 clipMove = move;
			idVec3 clipVel = velocity;
			clipMove.ProjectOntoPlane( planes[i], OVERCLIP );
			clipVel.ProjectOntoPlane( planes[i], OVERCLIP );

			bool planeValid = true;
			for ( int j = 0; j < numPlanes; j++ ) {
				if ( j == i ) {
					continue;
				}
				if ( clipMove * planes[j] < 0.0f ) {
					// First try sliding purely along planes[j]: on obtuse/chamfered corners
					// (n_i . n_j > 0) this moves cleanly away from planes[i] instead of collapsing
					// horizontal motion onto a vertical wall-wall crease.
					idVec3 secondMove = clipMove;
					idVec3 secondVel = clipVel;
					secondMove.ProjectOntoPlane( planes[j], OVERCLIP );
					secondVel.ProjectOntoPlane( planes[j], OVERCLIP );
					if ( secondMove * planes[i] >= 0.0f ) {
						bool secondValid = true;
						for ( int k = 0; k < numPlanes; k++ ) {
							if ( k == i || k == j ) {
								continue;
							}
							if ( secondMove * planes[k] < 0.0f ) {
								secondValid = false;
								break;
							}
						}
						if ( secondValid ) {
							clipMove = secondMove;
							clipVel = secondVel;
							continue;
						}
					}

					// Fall back to the 2-plane crease between planes[i] and planes[j]
					idVec3 crease = planes[i].Cross( planes[j] );
					const float creaseLenSqr = crease.LengthSqr();
					if ( creaseLenSqr < 1e-6f ) {
						planeValid = false;
						break;
					}
					crease *= idMath::InvSqrt( creaseLenSqr );
					clipMove = crease * ( crease * move );
					clipVel = crease * ( crease * velocity );

					for ( int k = 0; k < numPlanes; k++ ) {
						if ( k == i || k == j ) {
							continue;
						}
						if ( clipMove * planes[k] < 0.0f ) {
							planeValid = false;
							break;
						}
					}
					break;
				}
			}

			if ( !planeValid ) {
				continue;
			}

			move = clipMove;
			velocity = clipVel;
			clipped = true;
			break;
		}

		if ( !clipped ) {
			if ( numPlanes >= 2 ) {
				velocity.Zero();
				return MM_BLOCKED;
			}
			move.ProjectOntoPlane( tr.c.normal, OVERCLIP );
			velocity.ProjectOntoPlane( tr.c.normal, OVERCLIP );
		}

		if ( move * delta <= 0.0f ) {
			return MM_BLOCKED;
		}
	}

	return hitAny ? MM_BLOCKED : MM_OK;
}

/*
=====================
idPhysics_Monster::StepMove

  move start into the delta direction
  the velocity is clipped conform any collisions
=====================
*/
monsterMoveResult_t idPhysics_Monster::StepMove( idVec3 &start, idVec3 &velocity, const idVec3 &delta ) {
	trace_t tr, noStepImpact, stepImpact;
	idVec3 up, down, noStepPos, noStepVel, stepPos, stepVel;
	monsterMoveResult_t result1, result2;
	idEntity *noStepBlockingEntity;
	float	stepdist;
	float	nostepdist;

	if ( delta == vec3_origin ) {
		return MM_OK;
	}

	// try to move without stepping up
	noStepPos = start;
	noStepVel = velocity;
	result1 = SlideMove( noStepPos, noStepVel, delta, &noStepImpact );
	noStepBlockingEntity = blockingEntity;

	if ( result1 == MM_OK ) {
		velocity = noStepVel;
// RAVEN BEGIN
// bdube: dont step when there is no gravity
		if ( gravityNormal == vec3_zero || forceDeltaMove ) {
// RAVEN END		
			start = noStepPos;
			return MM_OK;
		}

		// try to step down so that we walk down slopes and stairs at a normal rate
		down = noStepPos + gravityNormal * maxStepHeight;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
		gameLocal.Translation( self, tr, noStepPos, down, clipModel, clipModel->GetAxis(), clipMask, self );
// RAVEN END
		if ( tr.fraction < 1.0f && ( tr.c.normal * -gravityNormal ) >= minFloorCosine ) {
			start = tr.endpos;
			return MM_STEPPED;
		} else {
			start = noStepPos;
			return MM_OK;
		}
	}

// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
	idEntity *firstBlockEntity = ( noStepImpact.fraction < 1.0f && noStepImpact.c.entityNum != ENTITYNUM_NONE )
		? gameLocal.entities[ noStepImpact.c.entityNum ]
		: noStepBlockingEntity;
	if ( firstBlockEntity && firstBlockEntity->IsType( idActor::GetClassType() ) ) {
// RAVEN END
		// try to step down in case walking into an actor while going down steps;
		// only commit the step-down when there is walkable ground beneath
		if ( gravityNormal != vec3_zero && !forceDeltaMove ) {
			down = noStepPos + gravityNormal * maxStepHeight;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
			gameLocal.Translation( self, tr, noStepPos, down, clipModel, clipModel->GetAxis(), clipMask, self );
// RAVEN END
			if ( tr.fraction < 1.0f && ( tr.c.normal * -gravityNormal ) >= minFloorCosine ) {
				start = tr.endpos;
			} else {
				start = noStepPos;
			}
		} else {
			start = noStepPos;
		}
		velocity = noStepVel;
		blockingEntity = firstBlockEntity;
		if ( noStepImpact.fraction < 1.0f ) {
			self->Collide( noStepImpact, velocity );
		}
		return result1;
	}

	if ( gravityNormal == vec3_zero ) {
		start = noStepPos;
		velocity = noStepVel;
		blockingEntity = noStepBlockingEntity;
		if ( noStepImpact.fraction < 1.0f ) {
			self->Collide( noStepImpact, velocity );
		}
		return result1;
	}

	// try to step up
	up = start - gravityNormal * maxStepHeight;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	gameLocal.Translation( self, tr, start, up, clipModel, clipModel->GetAxis(), clipMask, self );
// RAVEN END	
	if ( tr.fraction == 0.0f ) {
		if ( result1 == MM_SLIDING && !forceDeltaMove ) {
			down = noStepPos + gravityNormal * maxStepHeight;
			gameLocal.Translation( self, tr, noStepPos, down, clipModel, clipModel->GetAxis(), clipMask, self );
			if ( tr.fraction < 1.0f && ( tr.c.normal * -gravityNormal ) >= minFloorCosine ) {
				noStepPos = tr.endpos;
			}
		}
		start = noStepPos;
		velocity = noStepVel;
		blockingEntity = noStepBlockingEntity;
		if ( noStepImpact.fraction < 1.0f ) {
			self->Collide( noStepImpact, velocity );
		}
		return result1;
	}

	const float actualStepUp = ( tr.endpos - start ) * -gravityNormal;

	// try to move at the stepped up position; even if result2 is MM_BLOCKED at the end of the step,
	// let horizontal displacement comparison below decide whether the step-up beat noStepPos.
	stepPos = tr.endpos;
	stepVel = velocity;
	result2 = SlideMove( stepPos, stepVel, delta, &stepImpact );
	if ( result2 == MM_BLOCKED && ( stepPos - tr.endpos ).LengthSqr() < 1e-4f ) {
		if ( result1 == MM_SLIDING && !forceDeltaMove ) {
			down = noStepPos + gravityNormal * maxStepHeight;
			gameLocal.Translation( self, tr, noStepPos, down, clipModel, clipModel->GetAxis(), clipMask, self );
			if ( tr.fraction < 1.0f && ( tr.c.normal * -gravityNormal ) >= minFloorCosine ) {
				noStepPos = tr.endpos;
			}
		}
		start = noStepPos;
		velocity = noStepVel;
		blockingEntity = noStepBlockingEntity;
		if ( noStepImpact.fraction < 1.0f ) {
			self->Collide( noStepImpact, velocity );
		}
		return result1;
	}

	// step down again by the actual step-up distance (plus stair descent allowance)
	const float downDist = forceDeltaMove ? actualStepUp : ( actualStepUp + maxStepHeight );
	down = stepPos + gravityNormal * downDist;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	gameLocal.Translation( self, tr, stepPos, down, clipModel, clipModel->GetAxis(), clipMask, self );
// RAVEN END
	if ( tr.fraction < 1.0f ) {
		stepPos = tr.endpos;
	} else {
		// stepped over a barrier onto a drop-off: return to pre-step elevation
		stepPos += gravityNormal * actualStepUp;
	}

	// compare horizontal displacement orthogonal to gravity so vertical trim height
	// does not falsely outscore a clean horizontal slide
	idVec3 dNoStep = noStepPos - start;
	dNoStep -= ( dNoStep * gravityNormal ) * gravityNormal;
	idVec3 dStep = stepPos - start;
	dStep -= ( dStep * gravityNormal ) * gravityNormal;
	nostepdist = dNoStep.LengthSqr();
	stepdist = dStep.LengthSqr();
	const bool steepFloor = ( tr.fraction >= 1.0f ) || ( ( tr.c.normal * -gravityNormal ) < minFloorCosine );
	if ( ( nostepdist >= stepdist ) || steepFloor ) {
		if ( result1 == MM_SLIDING && !forceDeltaMove ) {
			down = noStepPos + gravityNormal * maxStepHeight;
			gameLocal.Translation( self, tr, noStepPos, down, clipModel, clipModel->GetAxis(), clipMask, self );
			if ( tr.fraction < 1.0f && ( tr.c.normal * -gravityNormal ) >= minFloorCosine ) {
				noStepPos = tr.endpos;
			}
		}
		start = noStepPos;
		velocity = noStepVel;
		blockingEntity = noStepBlockingEntity;
		if ( noStepImpact.fraction < 1.0f ) {
			self->Collide( noStepImpact, velocity );
		}
		return result1;
	}

	start = stepPos;
	velocity = stepVel;
	if ( stepImpact.fraction < 1.0f ) {
		self->Collide( stepImpact, velocity );
	}

	return MM_STEPPED;
}

/*
================
idPhysics_Monster::Activate
================
*/
void idPhysics_Monster::Activate( void ) {
	current.atRest = -1;
	self->BecomeActive( TH_PHYSICS );
}

/*
================
idPhysics_Monster::Rest
================
*/
void idPhysics_Monster::Rest( void ) {
	current.atRest = gameLocal.time;
	current.velocity.Zero();
	knockbackVelocity.Zero();
	self->BecomeInactive( TH_PHYSICS );
}

/*
================
idPhysics_Monster::PutToRest
================
*/
void idPhysics_Monster::PutToRest( void ) {
	Rest();
}

/*
================
idPhysics_Monster::idPhysics_Monster
================
*/
idPhysics_Monster::idPhysics_Monster( void ) {

	memset( &current, 0, sizeof( current ) );
	current.atRest = -1;
	saved = current;
	
	delta.Zero();
	maxStepHeight = 18.0f;
	minFloorCosine = 0.7f;
	moveResult = MM_OK;
	forceDeltaMove = false;
	fly = false;
	useVelocityMove = false;
	noImpact = false;
	blockingEntity = NULL;
	knockbackVelocity.Zero();
}

/*
================
idPhysics_Monster_SavePState
================
*/
void idPhysics_Monster_SavePState( idSaveGame *savefile, const monsterPState_t &state ) {
	savefile->WriteInt( state.atRest );
	savefile->WriteBool( state.onGround );
	savefile->WriteVec3( state.origin );
	savefile->WriteVec3( state.velocity );
	savefile->WriteVec3( state.localOrigin );
	savefile->WriteVec3( state.pushVelocity );

	savefile->WriteVec3( state.lastPushVelocity );	// cnicholson: Added unsaved var
}

/*
================
idPhysics_Monster_RestorePState
================
*/
void idPhysics_Monster_RestorePState( idRestoreGame *savefile, monsterPState_t &state ) {
	savefile->ReadInt( state.atRest );
	savefile->ReadBool( state.onGround );
	savefile->ReadVec3( state.origin );
	savefile->ReadVec3( state.velocity );
	savefile->ReadVec3( state.localOrigin );
	savefile->ReadVec3( state.pushVelocity );

	savefile->ReadVec3( state.lastPushVelocity );	// cnicholson: Added unrestored var
}

/*
================
idPhysics_Monster::Save
================
*/
void idPhysics_Monster::Save( idSaveGame *savefile ) const {

	idPhysics_Monster_SavePState( savefile, current );
	idPhysics_Monster_SavePState( savefile, saved );

	savefile->WriteFloat( maxStepHeight );
	savefile->WriteFloat( minFloorCosine );
	savefile->WriteVec3( delta );

	savefile->WriteBool( forceDeltaMove );
	savefile->WriteBool( fly );
	savefile->WriteBool( useVelocityMove );
	savefile->WriteBool( noImpact );
	
	savefile->WriteInt( (int)moveResult );
	savefile->WriteObject( blockingEntity );
}

/*
================
idPhysics_Monster::Restore
================
*/
void idPhysics_Monster::Restore( idRestoreGame *savefile ) {

	idPhysics_Monster_RestorePState( savefile, current );
	idPhysics_Monster_RestorePState( savefile, saved );

	savefile->ReadFloat( maxStepHeight );
	savefile->ReadFloat( minFloorCosine );
	savefile->ReadVec3( delta );

	savefile->ReadBool( forceDeltaMove );
	savefile->ReadBool( fly );
	savefile->ReadBool( useVelocityMove );
	savefile->ReadBool( noImpact );

	savefile->ReadInt( (int &)moveResult );
	savefile->ReadObject( blockingEntity );
	knockbackVelocity.Zero();
}

/*
================
idPhysics_Monster::SetDelta
================
*/
void idPhysics_Monster::SetDelta( const idVec3 &d ) {
	delta = d;
	if ( delta != vec3_origin ) {
		Activate();
	}
}

/*
================
idPhysics_Monster::SetMaxStepHeight
================
*/
void idPhysics_Monster::SetMaxStepHeight( const float newMaxStepHeight ) {
	maxStepHeight = newMaxStepHeight;
}

/*
================
idPhysics_Monster::SetMinFloorCosine
================
*/
void idPhysics_Monster::SetMinFloorCosine( const float newMinFloorCosine ) {
	minFloorCosine = newMinFloorCosine;
}

/*
================
idPhysics_Monster::GetMaxStepHeight
================
*/
float idPhysics_Monster::GetMaxStepHeight( void ) const {
	return maxStepHeight;
}

/*
================
idPhysics_Monster::OnGround
================
*/
bool idPhysics_Monster::OnGround( void ) const {
	return current.onGround;
}

/*
================
idPhysics_Monster::GetSlideMoveEntity
================
*/
idEntity *idPhysics_Monster::GetSlideMoveEntity( void ) const {
	return blockingEntity;
}

/*
================
idPhysics_Monster::GetMoveResult
================
*/
monsterMoveResult_t idPhysics_Monster::GetMoveResult( void ) const {
	return moveResult;
}

/*
================
idPhysics_Monster::ForceDeltaMove
================
*/
void idPhysics_Monster::ForceDeltaMove( bool force ) {
	forceDeltaMove = force;
}

/*
================
idPhysics_Monster::UseFlyMove
================
*/
void idPhysics_Monster::UseFlyMove( bool force ) {
	fly = force;
}

/*
================
idPhysics_Monster::UseVelocityMove
================
*/
void idPhysics_Monster::UseVelocityMove( bool force ) {
	useVelocityMove = force;
}

/*
================
idPhysics_Monster::EnableImpact
================
*/
void idPhysics_Monster::EnableImpact( void ) {
	noImpact = false;
}

/*
================
idPhysics_Monster::DisableImpact
================
*/
void idPhysics_Monster::DisableImpact( void ) {
	noImpact = true;
}

/*
================
idPhysics_Monster::Evaluate
================
*/
bool idPhysics_Monster::Evaluate( int timeStepMSec, int endTimeMSec ) {
	idVec3 masterOrigin, oldOrigin;
	idMat3 masterAxis;
	float timeStep;

	if ( timeStepMSec <= 0 ) {
		return false;
	}

	timeStep = MS2SEC( timeStepMSec );

	moveResult = MM_OK;
	blockingEntity = NULL;
	oldOrigin = current.origin;

	// if bound to a master
	if ( masterEntity ) {
		self->GetMasterPosition( masterOrigin, masterAxis );
		current.origin = masterOrigin + current.localOrigin * masterAxis;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
		clipModel->Link( self, 0, current.origin, clipModel->GetAxis() );
// RAVEN END
		current.velocity = ( current.origin - oldOrigin ) / timeStep;
		masterDeltaYaw = masterYaw;
		masterYaw = masterAxis[0].ToYaw();
		masterDeltaYaw = idMath::AngleNormalize180( masterYaw - masterDeltaYaw );
		return true;
	}

	// if the monster is at rest
	if ( current.atRest >= 0 ) {
		return true;
	}

	// Stationary flying monsters can rest cleanly without unlinking/relinking or sweeping ground contacts every frame
	if ( fly && current.velocity == vec3_origin && current.pushVelocity == vec3_origin && delta == vec3_origin ) {
		ClearContacts();
		current.lastPushVelocity.Zero();
		Rest();
		return true;
	}

	ActivateContactEntities();

	// move the monster velocity into the frame of a pusher
	current.velocity -= current.pushVelocity;

	// If a grounded monster was carried upward by an elevator/pusher that just stopped,
	// strip the residual upward push component so stopping elevators do not launch grounded AI.
	if ( current.onGround && !fly && !forceDeltaMove && current.pushVelocity == vec3_origin && current.lastPushVelocity != vec3_origin ) {
		const float prevUpPush = ( gravityNormal != vec3_zero ) ? -( current.lastPushVelocity * gravityNormal ) : current.lastPushVelocity.z;
		if ( prevUpPush > 1.0f ) {
			const float curUp = ( gravityNormal != vec3_zero ) ? -( current.velocity * gravityNormal ) : current.velocity.z;
			const float strip = Min( curUp, prevUpPush );
			if ( strip > 0.0f ) {
				if ( gravityNormal != vec3_zero ) {
					current.velocity += gravityNormal * strip;
				} else {
					current.velocity.z -= strip;
				}
			}
		}
	}

	clipModel->Unlink();

	// check if on the ground
	idPhysics_Monster::CheckGround( current );

	// if not on the ground or moving upwards
	float upspeed;
	if ( gravityNormal != vec3_zero ) {
		upspeed = -( current.velocity * gravityNormal );
	} else {
		upspeed = current.velocity.z;
	}
	if ( fly || ( !forceDeltaMove && ( !current.onGround || upspeed > 1.0f ) ) ) {
		knockbackVelocity.Zero();
		const bool falling = ( !fly && upspeed < 0.0f );
		if ( falling ) {
			moveResult = MM_FALLING;
		}
		else {
			current.onGround = false;
			moveResult = MM_OK;
		}
		delta = current.velocity * timeStep;
		bool landedOnWalkableFloor = false;
		if ( delta != vec3_origin ) {
			trace_t airImpact;
			const monsterMoveResult_t slideResult = idPhysics_Monster::SlideMove( current.origin, current.velocity, delta, &airImpact );
			if ( airImpact.fraction < 1.0f ) {
				self->Collide( airImpact, current.velocity );
				if ( !fly && gravityNormal != vec3_zero && ( airImpact.c.normal * -gravityNormal ) >= minFloorCosine ) {
					landedOnWalkableFloor = true;
				}
			}
			moveResult = ( falling && slideResult == MM_OK ) ? MM_FALLING : slideResult;
			delta.Zero();
		}

		if ( !fly && !landedOnWalkableFloor ) {
			current.velocity += gravityVector * timeStep;
		}
	} else {
		if ( !forceDeltaMove && !useVelocityMove && knockbackVelocity != vec3_origin ) {
			delta += knockbackVelocity * timeStep;
			const float decay = Max( 0.0f, 1.0f - 8.0f * timeStep );
			knockbackVelocity *= decay;
			if ( knockbackVelocity.LengthSqr() < 1.0f ) {
				knockbackVelocity.Zero();
			}
		}

		if ( useVelocityMove ) {
			delta = current.velocity * timeStep;
		} else {
			current.velocity = delta / timeStep;
		}

		if ( !forceDeltaMove ) {
			current.velocity -= ( current.velocity * gravityNormal ) * gravityNormal;
		}

		if ( delta == vec3_origin ) {
			Rest();
		} else {
			// try moving into the desired direction
// RAVEN BEGIN
// jshepard: flying creatures, even if not using fly move, shouldn't use step move
			if( self->IsType( idAI::GetClassType() ) && ((idAI*)self)->move.moveType == MOVETYPE_FLY ) {
				trace_t flyImpact;
				moveResult = idPhysics_Monster::SlideMove( current.origin, current.velocity, delta, &flyImpact );
				if ( flyImpact.fraction < 1.0f ) {
					self->Collide( flyImpact, current.velocity );
				}
			} else {
				moveResult = idPhysics_Monster::StepMove( current.origin, current.velocity, delta );
				if ( moveResult == MM_BLOCKED ) {
					knockbackVelocity.Zero();
				}
			}
			delta.Zero();
// RAVEN END
			if ( !forceDeltaMove ) {
				current.velocity -= ( current.velocity * gravityNormal ) * gravityNormal;
			}
		}
	}
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	clipModel->Link( self, 0, current.origin, clipModel->GetAxis() );
// RAVEN END

	// get all the ground contacts (flying monsters do not need per-frame downward contact sweeps)
	if ( fly ) {
		ClearContacts();
	} else {
		EvaluateContacts();
	}

	// move the monster velocity back into the world frame (even after Rest(), so
	// stationary monsters riding a descending elevator keep the pusher velocity
	// and do not get launched upward on the next tick when pushVelocity is subtracted)
	current.velocity += current.pushVelocity;
	current.lastPushVelocity = current.pushVelocity;
	current.pushVelocity.Zero();
	
	if ( IsOutsideWorld() ) {
		gameLocal.Warning( "clip model outside world bounds for entity '%s' at (%s)", self->name.c_str(), current.origin.ToString(0) );
		Rest();
	}

// RAVEN BEGIN
// bdube: determine if we moved this frame
	return true;
// RAVEN END
}

/*
================
idPhysics_Monster::UpdateTime
================
*/
void idPhysics_Monster::UpdateTime( int endTimeMSec ) {
}

/*
================
idPhysics_Monster::GetTime
================
*/
int idPhysics_Monster::GetTime( void ) const {
	return gameLocal.time;
}

/*
================
idPhysics_Monster::GetImpactInfo
================
*/
void idPhysics_Monster::GetImpactInfo( const int id, const idVec3 &point, impactInfo_t *info ) const {
	info->invMass = invMass;
	info->invInertiaTensor.Zero();
	info->position.Zero();
	info->velocity = current.velocity;
}

/*
================
idPhysics_Monster::ApplyImpulse
================
*/
void idPhysics_Monster::ApplyImpulse( const int id, const idVec3 &point, const idVec3 &impulse ) {
	if ( noImpact ) {
		return;
	}
	const idVec3 dv = impulse * invMass;
	current.velocity += dv;
	if ( current.onGround && !fly && !forceDeltaMove && !useVelocityMove ) {
		const idAI *ai = ( self && self->IsType( idAI::GetClassType() ) ) ? static_cast<const idAI *>( self ) : NULL;
		if ( !ai || ( !ai->aifl.scripted && !ai->move.fl.disabled ) ) {
			idVec3 horizDv = dv;
			if ( gravityNormal != vec3_zero ) {
				horizDv -= ( horizDv * gravityNormal ) * gravityNormal;
			}
			knockbackVelocity += horizDv;
		}
	}
	Activate();
}

/*
================
idPhysics_Monster::IsAtRest
================
*/
bool idPhysics_Monster::IsAtRest( void ) const {
	return current.atRest >= 0;
}

/*
================
idPhysics_Monster::GetRestStartTime
================
*/
int idPhysics_Monster::GetRestStartTime( void ) const {
	return current.atRest;
}

/*
================
idPhysics_Monster::SaveState
================
*/
void idPhysics_Monster::SaveState( void ) {
	saved = current;
}

/*
================
idPhysics_Monster::RestoreState
================
*/
void idPhysics_Monster::RestoreState( void ) {
	current = saved;
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	clipModel->Link( self, 0, current.origin, clipModel->GetAxis() );
// RAVEN END

	EvaluateContacts();
}

/*
================
idPhysics_Player::SetOrigin
================
*/
void idPhysics_Monster::SetOrigin( const idVec3 &newOrigin, int id ) {
	idVec3 masterOrigin;
	idMat3 masterAxis;

	current.localOrigin = newOrigin;
	if ( masterEntity ) {
		self->GetMasterPosition( masterOrigin, masterAxis );
		current.origin = masterOrigin + newOrigin * masterAxis;
	}
	else {
		current.origin = newOrigin;
	}
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	clipModel->Link( self, 0, current.origin, clipModel->GetAxis() );
// RAVEN END
	Activate();
}

/*
================
idPhysics_Player::SetAxis
================
*/
void idPhysics_Monster::SetAxis( const idMat3 &newAxis, int id ) {
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	clipModel->Link( self, 0, clipModel->GetOrigin(), newAxis );
// RAVEN END
	Activate();
}

/*
================
idPhysics_Monster::Translate
================
*/
void idPhysics_Monster::Translate( const idVec3 &translation, int id ) {
	idVec3 masterOrigin;
	idMat3 masterAxis;

	current.origin += translation;
	if ( masterEntity ) {
		self->GetMasterPosition( masterOrigin, masterAxis );
		current.localOrigin = ( current.origin - masterOrigin ) * masterAxis.Transpose();
	}
	else {
		current.localOrigin = current.origin;
	}
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	clipModel->Link( self, 0, current.origin, clipModel->GetAxis() );
// RAVEN END
	Activate();
}

/*
================
idPhysics_Monster::Rotate
================
*/
void idPhysics_Monster::Rotate( const idRotation &rotation, int id ) {
	idVec3 masterOrigin;
	idMat3 masterAxis;

	current.origin *= rotation;
	if ( masterEntity ) {
		self->GetMasterPosition( masterOrigin, masterAxis );
		current.localOrigin = ( current.origin - masterOrigin ) * masterAxis.Transpose();
	}
	else {
		current.localOrigin = current.origin;
	}
// RAVEN BEGIN
// ddynerman: multiple clip worlds
	clipModel->Link( self, 0, current.origin, clipModel->GetAxis() * rotation.ToMat3() );
// RAVEN END
	Activate();
}

/*
================
idPhysics_Monster::SetLinearVelocity
================
*/
void idPhysics_Monster::SetLinearVelocity( const idVec3 &newLinearVelocity, int id ) {
	current.velocity = newLinearVelocity;
	Activate();
}

/*
================
idPhysics_Monster::GetLinearVelocity
================
*/
const idVec3 &idPhysics_Monster::GetLinearVelocity( int id ) const {
	return current.velocity;
}

/*
================
idPhysics_Monster::SetPushed
================
*/
void idPhysics_Monster::SetPushed( int deltaTime ) {
	if ( deltaTime <= 0 ) {
		return;
	}
	// velocity with which the monster is pushed
	current.pushVelocity += ( current.origin - saved.origin ) / ( deltaTime * idMath::M_MS2SEC );
}

/*
================
idPhysics_Monster::GetPushedLinearVelocity
================
*/
const idVec3 &idPhysics_Monster::GetPushedLinearVelocity( const int id ) const {
	return current.lastPushVelocity;
}

/*
================
idPhysics_Monster::SetMaster

  the binding is never orientated
================
*/
void idPhysics_Monster::SetMaster( idEntity *master, const bool orientated ) {
	idVec3 masterOrigin;
	idMat3 masterAxis;

	if ( master ) {
		if ( !masterEntity ) {
			// transform from world space to master space
			self->GetMasterPosition( masterOrigin, masterAxis );
			current.localOrigin = ( current.origin - masterOrigin ) * masterAxis.Transpose();
			masterEntity = master;
			masterYaw = masterAxis[0].ToYaw();
		}
		ClearContacts();
	}
	else {
		if ( masterEntity ) {
			masterEntity = NULL;
			Activate();
		}
	}
}

const float	MONSTER_VELOCITY_MAX			= 4000;
const int	MONSTER_VELOCITY_TOTAL_BITS		= 16;
const int	MONSTER_VELOCITY_EXPONENT_BITS	= idMath::BitsForInteger( idMath::BitsForFloat( MONSTER_VELOCITY_MAX ) ) + 1;
const int	MONSTER_VELOCITY_MANTISSA_BITS	= MONSTER_VELOCITY_TOTAL_BITS - 1 - MONSTER_VELOCITY_EXPONENT_BITS;

/*
================
idPhysics_Monster::WriteToSnapshot
================
*/
void idPhysics_Monster::WriteToSnapshot( idBitMsgDelta &msg ) const {
	msg.WriteFloat( current.origin[0] );
	msg.WriteFloat( current.origin[1] );
	msg.WriteFloat( current.origin[2] );
	msg.WriteFloat( current.velocity[0], MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	msg.WriteFloat( current.velocity[1], MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	msg.WriteFloat( current.velocity[2], MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	msg.WriteDeltaFloat( current.origin[0], current.localOrigin[0] );
	msg.WriteDeltaFloat( current.origin[1], current.localOrigin[1] );
	msg.WriteDeltaFloat( current.origin[2], current.localOrigin[2] );
	msg.WriteDeltaFloat( 0.0f, current.pushVelocity[0], MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	msg.WriteDeltaFloat( 0.0f, current.pushVelocity[1], MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	msg.WriteDeltaFloat( 0.0f, current.pushVelocity[2], MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	msg.WriteLong( current.atRest );
	msg.WriteBits( current.onGround, 1 );
}

/*
================
idPhysics_Monster::ReadFromSnapshot
================
*/
void idPhysics_Monster::ReadFromSnapshot( const idBitMsgDelta &msg ) {
	const idVec3 prevOrigin = current.origin;
	const idVec3 prevLocalOrigin = current.localOrigin;
	current.origin[0] = msg.ReadFloat();
	current.origin[1] = msg.ReadFloat();
	current.origin[2] = msg.ReadFloat();
	current.velocity[0] = msg.ReadFloat( MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	current.velocity[1] = msg.ReadFloat( MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	current.velocity[2] = msg.ReadFloat( MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	current.localOrigin[0] = msg.ReadDeltaFloat( current.origin[0] );
	current.localOrigin[1] = msg.ReadDeltaFloat( current.origin[1] );
	current.localOrigin[2] = msg.ReadDeltaFloat( current.origin[2] );
	current.pushVelocity[0] = msg.ReadDeltaFloat( 0.0f, MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	current.pushVelocity[1] = msg.ReadDeltaFloat( 0.0f, MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	current.pushVelocity[2] = msg.ReadDeltaFloat( 0.0f, MONSTER_VELOCITY_EXPONENT_BITS, MONSTER_VELOCITY_MANTISSA_BITS );
	current.atRest = msg.ReadLong();
	current.onGround = msg.ReadBits( 1 ) != 0;
	auto isFiniteVec3 = []( const idVec3 &v ) {
		return !FLOAT_IS_NAN( v.x ) && !FLOAT_IS_NAN( v.y ) && !FLOAT_IS_NAN( v.z );
	};
	if ( !isFiniteVec3( current.origin ) ) {
		current.origin = isFiniteVec3( prevOrigin ) ? prevOrigin : vec3_origin;
	}
	if ( !isFiniteVec3( current.velocity ) ) {
		current.velocity.Zero();
	}
	if ( !isFiniteVec3( current.localOrigin ) ) {
		current.localOrigin = isFiniteVec3( prevLocalOrigin ) ? prevLocalOrigin : current.origin;
	}
	if ( !isFiniteVec3( current.pushVelocity ) ) {
		current.pushVelocity.Zero();
	}
	if ( clipModel ) {
		clipModel->Link( self, 0, current.origin, clipModel->GetAxis() );
	}
}
