//----------------------------------------------------------------
// rvVehicleAI.cpp
//
// Copyright 2002-2004 Raven Software
//----------------------------------------------------------------

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include <cfloat>

#include "../Game_local.h"

#ifndef __GAME_VEHICLEAI_H__
#include "VehicleAI.h"
#endif

CLASS_DECLARATION( idAI, rvVehicleAI )
	EVENT( VD_ChoosePathTarget, rvVehicleAI::Event_ChoosePathTarget )
END_CLASS

/*
================
rvVehicleAI::rvVehicleAI
================
*/
rvVehicleAI::rvVehicleAI ( void ) {
	flags = 0;
	nextNodeSearchTime = 0;
}

/*
================
rvVehicleAI::~rvVehicleAI
================
*/
rvVehicleAI::~rvVehicleAI ( void ) {
	if ( gameLocal.GameState() != GAMESTATE_SHUTDOWN && driver.IsValid() ) {
		driver->PostEventMS( &EV_Remove, 0 );
		driver = NULL;
	}
}

/*
================
rvVehicleAI::Spawn
================
*/
void rvVehicleAI::Spawn ( void ) {
	if ( gameLocal.isClient || !g_monsters.GetBool() ) {
		return;
	}
	driver = static_cast<rvVehicleDriver *>( gameLocal.SpawnEntityType( rvVehicleDriver::GetClassType() ) );
}

/*
================
rvVehicleAI::Save
================
*/
void rvVehicleAI::Save ( idSaveGame *savefile ) const {
	driver.Save ( savefile );
	savefile->WriteInt ( flags );
}

/*
================
rvVehicleAI::Restore
================
*/
void rvVehicleAI::Restore ( idRestoreGame *savefile ) {
	driver.Restore ( savefile );
	savefile->ReadInt ( flags );
	nextNodeSearchTime = 0;
}

/*
================
rvVehicleAI::SetVehicle
================
*/
void rvVehicleAI::SetVehicle ( rvVehicleMonster * vehicle ) {
	if ( !driver || !vehicle ) {
		return;
	}

	driver->ProcessEvent ( &AI_EnterVehicle, vehicle );
	driver->SetPathingMode( rvVehicleDriver::VDPM_Custom, this );
	vehicle->ProcessEvent ( &EV_Door_Lock, true );
	vehicle->team = team;
	driver->team = team;

	idEntity *targetNode = NULL;
	for ( const idKeyValue *val = spawnArgs.MatchPrefix( "target", NULL ); val; val = spawnArgs.MatchPrefix( "target", val ) ) {
		idEntity *cand = gameLocal.FindEntity( val->GetValue() );
		if ( cand && rvVehicleDriver::IsValidPathNode( cand ) ) {
			targetNode = cand;
			break;
		}
	}
	if ( !targetNode ) {
		targetNode = const_cast<idEntity *>( FindClosestNode() );
	}
	if ( targetNode ) {
		driver->ProcessEvent ( &AI_ScriptedMove, targetNode, 0.0f, 0 );
	}
}

/*
================
rvVehicleAI::Event_ChoosePathTarget
================
*/
void rvVehicleAI::Event_ChoosePathTarget ( idEntity * current ) {
	if ( !current ) {
		current = const_cast<idEntity*>( FindClosestNode() );
	}

	if ( ( flags & VAIF_Freeze ) == 0 ) {
		idEntity *targetEnt = enemy.ent.GetEntity();
		if ( !targetEnt ) {
			targetEnt = gameLocal.GetLocalPlayer();
		}
		if ( !targetEnt ) {
			idThread::ReturnEntity( NULL );
			return;
		}
		const idVec3 & playerOrigin = targetEnt->GetPhysics()->GetOrigin();
		switch ( flags & 0x03 ) {
		case 1 :
			idThread::ReturnEntity(	MoveCloserTo( playerOrigin, current ) );
			break;

		case 2 :
			idThread::ReturnEntity(	MoveAwayFrom( playerOrigin, current ) );
			break;

		default:
			idThread::ReturnEntity(	NULL );
		}
	} else {
		idThread::ReturnEntity( NULL );
	}

	//PostEventMS( &VD_ChoosePathTarget, gameLocal.random.RandomInt( 100 ) + 100, driver->lastPathTargetInfo.node.GetEntity() );
}

/*
================
rvVehicleAI::OnWakeUp
================
*/
void rvVehicleAI::OnWakeUp ( void ) {
	SetMoveType ( MOVETYPE_CUSTOM );
}

/*
================
rvVehicleAI::CustomMove
================
*/
void rvVehicleAI::CustomMove ( void ) {	
	if ( driver && !driver->pathTargetInfo.node && !(flags & VAIF_Freeze) && gameLocal.time >= nextNodeSearchTime ) {
		const idEntity *node = FindClosestNode();
		if ( node ) {
			driver->ProcessEvent( &AI_ScriptedMove, node, 0.0f, 0 );
		} else {
			nextNodeSearchTime = gameLocal.time + 1000;
		}
	}
}

/*
================
rvVehicleAI::MoveCloserTo
================
*/
const idEntity * rvVehicleAI::MoveCloserTo ( const idVec3 & point, idEntity * current ) {
	const idEntity * best	= NULL;
	const idEntity * fallback = NULL;
	const idEntity * prevNode = driver ? driver->lastPathTargetInfo.node.GetEntity() : NULL;

	if ( current && current->targets.Num() ) {
		const idEntity & target	= *current;
		float shortestDistance	= FLT_MAX;
		float fallbackDistance	= FLT_MAX;

		for ( int i = target.targets.Num() - 1; i >= 0; i-- ) {
			idEntity *cand = target.targets[ i ].GetEntity();
			if ( !cand || !cand->GetPhysics() || !rvVehicleDriver::IsValidPathNode( cand ) ) {
				continue;
			}
			const float distance = ( cand->GetPhysics()->GetOrigin() - point ).LengthSqr();
			if ( cand == prevNode ) {
				if ( distance < fallbackDistance ) {
					fallbackDistance = distance;
					fallback = cand;
				}
				continue;
			}
			if ( shortestDistance > distance ) {
				shortestDistance = distance;
				best = cand;
			}
		}
	}

	return best ? best : fallback;
}

/*
================
rvVehicleAI::MoveAwayFrom
================
*/
const idEntity * rvVehicleAI::MoveAwayFrom ( const idVec3 & point, idEntity * current ) {
	const idEntity * best	= NULL;
	const idEntity * fallback = NULL;
	const idEntity * prevNode = driver ? driver->lastPathTargetInfo.node.GetEntity() : NULL;

	if ( current && current->targets.Num() ) {
		const idEntity & target	= *current;
		float longestDistance	= -1.0f;
		float fallbackDistance	= -1.0f;

		for ( int i = target.targets.Num() - 1; i >= 0; i-- ) {
			idEntity *cand = target.targets[ i ].GetEntity();
			if ( !cand || !cand->GetPhysics() || !rvVehicleDriver::IsValidPathNode( cand ) ) {
				continue;
			}
			const float distance = ( cand->GetPhysics()->GetOrigin() - point ).LengthSqr();
			if ( cand == prevNode ) {
				if ( distance > fallbackDistance ) {
					fallbackDistance = distance;
					fallback = cand;
				}
				continue;
			}
			if ( longestDistance < distance ) {
				longestDistance = distance;
				best = cand;
			}
		}
	}

	return best ? best : fallback;
}

/*
================
rvVehicleAI::FindClosestNode
================
*/
const idEntity * rvVehicleAI::FindClosestNode ( void ) const {
	idEntity * current = 0;
	const idEntity * best = 0;
	float bestDistance = FLT_MAX;
	idVec3 refOrigin = GetPhysics()->GetOrigin();
	if ( driver && driver->vehicleController.GetVehicle() ) {
		refOrigin = driver->vehicleController.GetVehicle()->GetPhysics()->GetOrigin();
	}

	for (;;) {
		current = gameLocal.FindEntityUsingDef( current, "target_vehicle_path" );

		if ( !current ) {
			break;
		}
		if ( !current->GetPhysics() ) {
			continue;
		}

		float dist = ( current->GetPhysics()->GetOrigin() - refOrigin ).LengthSqr();

		if ( dist < bestDistance ) {
			bestDistance = dist;
			best = current;
		}
	}

	return best;
}

/*
================
rvVehicleAI::Think
================
*/
void rvVehicleAI::Think ( void ) {
	idAI::Think();

	if ( fl.isDormant || aifl.dead ) {
		return;
	}

	// Keep the enemy status up to date
	if ( !enemy.ent || enemy.fl.dead ) {
		enemy.fl.dead = false;
		CheckForEnemy ( true );
	}

	//HACK: always choose player as the enemy... something is broken somewhere, 
	// and this is a quick way to get some gameplay out of this for now.  Deadlines pwn.
	if ( driver && driver->IsDriving() ) {
		idPlayer *localPlayer = gameLocal.GetLocalPlayer();
		idEntity *vehicleEnt = driver->vehicleController.GetVehicle();
		if ( localPlayer && vehicleEnt && localPlayer->team != team &&
				localPlayer->health > 0 && !localPlayer->fl.notarget &&
				( !localPlayer->IsHidden() || localPlayer->IsInVehicle() ) ) {
			enemy.ent	= localPlayer;
			enemy.range	= ( enemy.ent->GetPhysics()->GetOrigin() - vehicleEnt->GetPhysics()->GetOrigin() ).Length();
		}
	}
}


