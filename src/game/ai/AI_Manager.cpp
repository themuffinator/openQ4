
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "AI.h"
#include "AI_Manager.h"

// openQ4 MP-26: the campaign lets one monster a frame think in full (see, choose
// a tactic, decide on an attack) and the rest coast; tuned for a handful of
// monsters, that left each of Horde's two dozen with a full think about every
// 0.4 s. A multiplayer server lets this many think in full each frame.
static idCVar ai_mpComplexThinks( "ai_mpComplexThinks", "6", CVAR_GAME | CVAR_INTEGER | CVAR_NOCHEAT,
	"monsters that think in full each frame on a multiplayer server (Horde); the campaign keeps one", 1, 64 );

static int AI_ComplexThinksPerFrame( void ) {
	return gameLocal.isMultiplayer ? ai_mpComplexThinks.GetInteger() : 1;
}

// Keep serialized collection limits stable instead of coupling the save format
// to container growth or a future entity-number expansion.
static const int MAX_SAVEGAME_AI_TEAM_MEMBERS = 4096;
static const int MAX_SAVEGAME_AI_AVOIDS = 4096;
static_assert( MAX_GENTITIES <= MAX_SAVEGAME_AI_TEAM_MEMBERS, "AI team savegame limit must cover every entity slot" );

idVec4 aiTeamColor[AITEAM_NUM] = { idVec4 ( 0.0f, 1.0f, 0.0f, 1.0f ),
								   idVec4 ( 1.0f, 0.0f, 0.0f, 1.0f ) };

rvAIManager aiManager;

/*
================
rvAIManager::rvAIManager
================
*/
rvAIManager::rvAIManager ( void ) {
	Clear();
}

/*
================
rvAIManager::IsActive
================
*/
bool rvAIManager::IsActive( void ){
	// openQ4 MP-26: a multiplayer server runs monsters now (Horde). Retail
	// switched the manager off in multiplayer, so its frame never ran: the
	// first monsters in its think rotation kept the full thinks for good and
	// every other one only ever coasted (never looking, choosing a tactic or
	// deciding to attack), and a reach it marked blocked stayed blocked. A
	// client's monsters are replicas that do not think.
	if( gameLocal.isMultiplayer && gameLocal.isClient ){
		return false;
	}

	return true;
}

/*
================
rvAIManager::RunFrame 
================
*/
void rvAIManager::RunFrame ( void ){
	if ( !IsActive() ) {
		return;
	}

	// Rotate the next K active AIs to the back and stamp them for a complex think this frame
	// so every active monster gets exact round-robin fairness regardless of entityNumber or count.
	// Prune corpses, hidden, dormant, stopped, frozen, or noSimpleThink AIs without spending slots.
	idAI *firstRotated = NULL;
	int pop = AI_ComplexThinksPerFrame();
	while ( pop > 0 && !simpleThink.IsListEmpty() ) {
		idAI *nextAI = simpleThink.Next();
		if ( nextAI == firstRotated ) {
			break;
		}
		if ( nextAI->aifl.dead || nextAI->IsHidden() || nextAI->fl.isDormant ||
			!( nextAI->thinkFlags & TH_THINK ) || nextAI->IsFrozenSolid() || nextAI->noSimpleThinkArg ) {
			nextAI->simpleThinkNode.Remove();
			continue;
		}
		if ( !firstRotated ) {
			firstRotated = nextAI;
		}
		nextAI->complexThinkFrame = gameLocal.framenum;
		nextAI->simpleThinkNode.AddToEnd ( simpleThink );
		pop--;
	}

	// Display current ai speeds
	if ( ai_speeds.GetBool ( ) && thinkCount > 0 ) {		
		gameLocal.Printf ( "ai:%6i  n:%2i s:%2i all:%5.2f t:%5.2f e:%5.2f m:%5.f\n", 
			gameLocal.framenum, thinkCount, simpleThinkCount, 
			timerThink.Milliseconds(),
			timerTactical.Milliseconds(),
			timerFindEnemy.Milliseconds(),
			timerMove.Milliseconds() );
	}

	// RAVEN BEGIN
	// cdr: Alternate Routes Bug
	int i;
	int j;
	// look for reaches that are no longer blocked
	for ( i=0; i<blockedReaches.Num(); i++ ) {
		aiBlocked_t& b = blockedReaches[i];

		// check all blockers for changes in position
		for ( j=0; j<b.blockers.Num(); j++ ) {
			if (gameLocal.GetTime()>b.time) {
				break;
			}

			idEntityPtr<idEntity> blockent = b.blockers[j];
			if (!blockent.IsValid() || (blockent->GetPhysics()->GetOrigin() - b.positions[j]).LengthSqr()>100.0f) {
				break;
			}
			if (blockent->IsType(idAI::GetClassType())) {
				idAI* blockentAI = static_cast<idAI*>(blockent.GetEntity());
				if (blockentAI->move.fl.moving && blockentAI->move.moveDest.Dist2XY(b.positions[j])>100.0f) {
					break;
				}
			}
		}

		// if any one of the blockers moved or no longer exists, re-enable this reach
		if ( !b.blockers.Num() || j<b.blockers.Num() ) {
			if ( b.aas && b.reach ) {
				b.aas->SetReachabilityState(b.reach, true);
			}
			blockedReaches.RemoveIndex(i);
			i--;
			continue;
		}

		// DEBUG GRAPHICS
		if ( ai_debugMove.GetBool() && b.reach ) {
			gameRenderWorld->DebugLine( colorRed, b.reach->start, b.reach->start + idVec3(0,0,40.0f), gameLocal.msec );
			for ( j=0; j<b.blockers.Num(); j++ ) {
				if (b.blockers[j].IsValid()) {
					gameRenderWorld->DebugArrow( colorRed, b.blockers[j]->GetPhysics()->GetOrigin(), b.reach->start, 8, gameLocal.msec );
				}
			}
		}
	}
	// RAVEN END

	timerThink.Clear ( );
	timerTactical.Clear ( );
	timerFindEnemy.Clear ( );
	timerMove.Clear ( );
	
	gameDebug.SetStatInt( "ai_thinkCount", thinkCount );

	thinkCount	= 0;
	simpleThinkCount = 0;
	
	// Draw any debugging information
	DebugDraw ( );
}

/*
================
rvAIManager::Clear
================
*/
void rvAIManager::Clear( void ) {
	thinkCount = 0;
	simpleThinkCount = 0;
	timerThink.Clear ( );
	timerFindEnemy.Clear ( );
	timerTactical.Clear ( );
	timerMove.Clear ( );

	UnMarkAllReachBlocked();
	blockedReaches.Clear ( );
	helpers.Clear ( );
	simpleThink.Clear ( );
	avoids.Clear ( );
	for ( int i = 0; i < AITEAM_NUM; i++ ) {
		teams[i].Clear ( );
	}
	
	memset ( &teamTimers, 0, sizeof(teamTimers) );
	aasStateGeneration++;
}

/*
================
rvAIManager::UnMarkAllReachBlocked
================
*/
void rvAIManager::UnMarkAllReachBlocked( void )
{
	for ( int i=0; i<blockedReaches.Num(); i++ ) {
		if ( blockedReaches[i].aas && blockedReaches[i].reach ) {
			blockedReaches[i].aas->SetReachabilityState(blockedReaches[i].reach, true);
		}
	}
}

/*
================
rvAIManager::ReMarkAllReachBlocked
================
*/
void rvAIManager::ReMarkAllReachBlocked( void )
{
	for ( int i=0; i<blockedReaches.Num(); i++ ) {
		if ( blockedReaches[i].aas && blockedReaches[i].reach ) {
			blockedReaches[i].aas->SetReachabilityState(blockedReaches[i].reach, false);
		}
	}
}

/*
================
rvAIManager::MarkReachBlocked
================
*/
void rvAIManager::MarkReachBlocked(idAAS* aas, idReachability* reach, idEntity *const *blockers, int numBlockers) {
	if ( !aas || !reach || !blockers || numBlockers <= 0 ) {
		return;
	}

	// only if not already blocked
	if (!(reach->travelType&TFL_INVALID)) {
		aiBlocked_t blocked;
		blocked.aas = aas;
		blocked.reach = reach;
		blocked.time = gameLocal.GetTime() + 5000.0f;
		
		for (int i=0; i<numBlockers; i++) {
			if (blockers[i] && blockers[i]->GetPhysics() && (blockers[i]->GetPhysics()->IsAtRest() || blockers[i]->GetPhysics()->GetLinearVelocity().LengthSqr()<2500.0f)) {
				blocked.blockers.Append(blockers[i]);
				blocked.positions.Append(blockers[i]->GetPhysics()->GetOrigin());
			}
		}
		if (blocked.blockers.Num()) {
			aas->SetReachabilityState(reach, false);
			blockedReaches.Append(blocked);
		}
	}

}

/*
================
rvAIManager::ReactToPlayerAttack
================
*/
void rvAIManager::ReactToPlayerAttack ( idPlayer* player, const idVec3 &origin, const idVec3 &dir ){
	idActor* actor;
	float expandSize;

	if ( !player || player->fl.notarget ) {
		return;
	}

	idVec3 shotDir = dir;
	if ( shotDir.Normalize() < 1e-4f ) {
		return;
	}
	
	// Check all enemies and see if they need to react
	for ( actor = GetEnemyTeam ( (aiTeam_t)player->team ); actor; actor = actor->teamNode.Next() ) {
		// Skip non ai entities
		if ( !actor->IsType ( idAI::Type ) ) {
			continue;
		}			

		idAI *curAI = static_cast<idAI*>(actor);
		if ( curAI->IsHidden() || curAI->aifl.dead || curAI->fl.isDormant || curAI->combat.fl.ignoreEnemies ) {
			continue;
		}

		// Cheap projection & perpendicular distance reject before LineIntersection / TracePoint.
		// The reject sphere must contain the expanded box, corners included.
		const idBounds &absBounds = curAI->GetPhysics()->GetAbsBounds();
		const idVec3 toAI = absBounds.GetCenter() - origin;
		expandSize = curAI->GetShotAtReactionRange();
		const idBounds expandedBounds = absBounds.Expand( expandSize );
		const float hitRadius = expandedBounds.GetRadius( absBounds.GetCenter() );
		const float shotDist = toAI * shotDir;
		if ( shotDist < -hitRadius || shotDist > curAI->combat.visRange + hitRadius ) {
			continue;
		}
		const float perpDistSqr = toAI.LengthSqr() - shotDist * shotDist;
		if ( perpDistSqr > hitRadius * hitRadius ) {
			continue;
		}

		// See if it will pass through an expanded bounding box
		if ( !expandedBounds.LineIntersection ( origin, origin + shotDir * curAI->combat.visRange ) ) {
			 continue;
		}

		// Ignore shots blocked by solid geometry before reaching the AI
		if ( shotDist > 0.0f ) {
			trace_t tr;
			idEntity *passEnt = ( player->IsInVehicle() && player->GetVehicleController().GetVehicle() )
				? static_cast<idEntity *>( player->GetVehicleController().GetVehicle() )
				: static_cast<idEntity *>( player );
			gameLocal.TracePoint( player, tr, origin, origin + shotDir * shotDist, MASK_OPAQUE, passEnt );
			if ( tr.fraction < 1.0f && gameLocal.GetTraceEntity( tr ) != curAI ) {
				continue;
			}
		}
		 
		curAI->ReactToShotAt ( player, origin, shotDir );
	}
}

/*
================
rvAIManager::Save
================
*/
void rvAIManager::Save( idSaveGame *savefile ) const {
	int i;
	int j;

	// Write out team list
	for ( i = 0; i < AITEAM_NUM; i ++ ) {
		idActor* actor;
		const int memberCount = teams[i].Num();
		if ( memberCount > MAX_SAVEGAME_AI_TEAM_MEMBERS ) {
			gameLocal.Error( "rvAIManager::Save: invalid member count %d for team %d", memberCount, i );
		}
		savefile->WriteInt( memberCount );
		for( actor = teams[i].Next(); actor != NULL; actor = actor->teamNode.Next() ) {
			savefile->WriteObject( actor );
		}
	}

	// Write out team timers
	for ( i = 0; i < AITEAM_NUM; i ++ ) {
		for ( j = 0; j < AITEAMTIMER_MAX; j ++ ) {
			savefile->WriteInt ( teamTimers[i][j] );
		}
	}

	// Write out avoidance volumes
	if ( avoids.Num() > MAX_SAVEGAME_AI_AVOIDS ) {
		gameLocal.Error( "rvAIManager::Save: invalid avoid count %d", avoids.Num() );
	}
	savefile->WriteInt ( avoids.Num ( ) );
	for ( i = 0; i < avoids.Num ( ); i ++ ) {
		savefile->WriteVec3 ( avoids[i].origin );
		savefile->WriteFloat ( avoids[i].radius );
		savefile->WriteInt ( avoids[i].team );
	}
}

/*
================
rvAIManager::Restore
================
*/
void rvAIManager::Restore( idRestoreGame *savefile ){
	int i;
	int j;

	Clear ( );

	// Write out team list
	for ( i = 0; i < AITEAM_NUM; i ++ ) {
		idActor* actor;
		savefile->ReadInt( j );
		if ( j < 0 || j > MAX_SAVEGAME_AI_TEAM_MEMBERS ) {
			savefile->Error( "rvAIManager::Restore: invalid member count %d for team %d", j, i );
		}
		for ( ; j > 0; j -- ) {
			savefile->ReadObject ( actor );
			if ( actor ) {
				actor->teamNode.AddToEnd ( teams[i] );
			}
		}
	}
	
	// Read team timers
	memset ( teamTimers, 0, sizeof(teamTimers) );
	for ( i = 0; i < AITEAM_NUM; i ++ ) {
		for ( j = 0; j < AITEAMTIMER_MAX; j ++ ) {
			savefile->ReadInt ( teamTimers[i][j] );
		}
	}

	// Read in team timers
	savefile->ReadInt ( j );
	if ( j < 0 || j > MAX_SAVEGAME_AI_AVOIDS ) {
		savefile->Error( "rvAIManager::Restore: invalid avoid count %d", j );
	}
	avoids.SetNum ( j );
	for ( i = 0; i < j; i ++ ) {
		savefile->ReadVec3 ( avoids[i].origin );
		savefile->ReadFloat ( avoids[i].radius );
		savefile->ReadInt ( avoids[i].team );
	}
}

/*
=====================
rvAIManager::AddTeammate
=====================
*/
void rvAIManager::AddTeammate ( idActor* actor ) {
	if ( !actor || actor->team < 0 || actor->team >= AITEAM_NUM ) {
		return;
	}
	// If its already in a team least then ignore the call.
	// NOTE: You have to call removeteammate before addteammate to switch the
	//       actor from one team to another
	if ( actor->teamNode.InList ( ) ) {
		return;
	}
	actor->teamNode.AddToEnd ( teams[actor->team] );
}

/*
=====================
rvAIManager::RemoveTeammate
=====================
*/
void rvAIManager::RemoveTeammate ( idActor* actor ) {
	actor->teamNode.Remove ( );
}

/*
=====================
rvAIManager::IsSimpleThink

Determines whether or not the given AI entity should be simple thinking this frame
=====================
*/
bool rvAIManager::IsSimpleThink ( idAI* ai ) {	

	// no simple think if simple thinking is disabled or we are the head node 
	if ( ai_disableSimpleThink.GetBool() ) {
		return false;
	}

	// openQ4: an actor scripted to follow a moving goal needs its path every
	// frame; a simple think keeps steering at where the goal used to be.
	// Also exclude dead, hidden, dormant, stopped, or frozen AIs so they never
	// enter simpleThink and starve living AIs of complex-think slots.
	if ( ai->noSimpleThinkArg || ai->aifl.dead || ai->IsHidden() || ai->fl.isDormant ||
		!( ai->thinkFlags & TH_THINK ) || ai->IsFrozenSolid() ) {
		ai->simpleThinkNode.Remove();
		return false;
	}

	// Add to simple think list on first active think
	if ( !ai->simpleThinkNode.InList ( ) ) {
		ai->simpleThinkNode.AddToEnd ( simpleThink );
		if ( ai->complexThinkFrame == gameLocal.framenum ) {
			return false;
		}
		const int complexThinks = AI_ComplexThinksPerFrame();
		int count = 0;
		for ( idAI *node = simpleThink.Next(); node != NULL && count <= complexThinks; node = node->simpleThinkNode.Next() ) {
			count++;
		}
		if ( count <= complexThinks ) {
			ai->complexThinkFrame = gameLocal.framenum;
			return false;
		}
		simpleThinkCount++;
		return true;
	}
	
	// O(1) check against the fair round-robin frame stamp set in RunFrame()
	if ( ai->complexThinkFrame == gameLocal.framenum ) {
		return false;
	}
	
	simpleThinkCount++;
	return true;
}

/*
================
rvAIManager::GetEnemyTeam
================
*/
idActor* rvAIManager::GetEnemyTeam ( aiTeam_t team ) {
	switch ( team ) {
		case AITEAM_MARINE:
			return teams[AITEAM_STROGG].Next();
		case AITEAM_STROGG:
			return teams[AITEAM_MARINE].Next();
	}
	return NULL;		
}

/*
================
rvAIManager::GetAllyTeam
================
*/
idActor* rvAIManager::GetAllyTeam ( aiTeam_t team ) {
	switch ( team ) {
		case AITEAM_MARINE:
			return teams[AITEAM_MARINE].Next();
		case AITEAM_STROGG:
			return teams[AITEAM_STROGG].Next();
	}
	return NULL;		
}

/*
================
rvAIManager::ValidateDestination

Validate whether or not the destinations is a destination
================
*/
bool rvAIManager::ValidateDestination ( idAI* ai, const idVec3& dest, bool skipCurrent, idActor* skipActor ) const {
	int			i;
	idBounds	bounds;
	idAI*		ignore;

	if ( !ai ) {
		return false;
	}

	// Check avoidance volumes first (usually empty or small and purely spherical)
	for ( i = avoids.Num() - 1; i >= 0; i -- ) {
		const aiAvoid_t& avoid = avoids[i];
		// Skip all avoids that arent meant for this team
		if ( avoid.team != -1 && ai->team != avoid.team ) {
			continue;
		}
		// Skip if within range of the avoid
		if ( (avoid.origin - dest).LengthSqr ( ) < Square ( avoid.radius ) ) {
			if ( ai_debugMove.GetBool() || ai_debugTactical.GetBool() ) {
				gameRenderWorld->DebugCircle( colorRed, avoid.origin, idVec3(0,0,1), avoid.radius, 25 );
			}
			return false;
		}
	}
	
	ignore = (!skipCurrent && !ai->SkipCurrentDestination ( )) ? ai : NULL;

	bounds = ai->GetPhysics()->GetBounds ( );
	bounds.TranslateSelf ( dest );
	bounds.ExpandSelf ( 16.0f );

	// All teams and all actors on those teams		
	for ( i = 0; i < AITEAM_NUM; i ++ ) {
		idActor* actor;
		for ( actor = teams[i].Next(); actor; actor = actor->teamNode.Next() ) {
			// Ignored or dead?
			if ( actor == ignore || actor == skipActor || actor->IsHidden ( ) || actor->health <= 0 ) {
				continue;
			}
			
			// If the actor is AI that is moving we should check their destination rather than where they are now
			if ( actor->IsType ( idAI::Type ) ) {
				idAI* aiactor = static_cast<idAI*>(actor);
				if ( aiactor->move.moveCommand >= NUM_NONMOVING_COMMANDS ) {
					const idBounds &otherLocal = aiactor->GetPhysics()->GetBounds();
					const idVec3 &otherDest = aiactor->move.moveDest;
					if ( bounds[1][0] >= otherLocal[0][0] + otherDest.x && bounds[0][0] <= otherLocal[1][0] + otherDest.x &&
						 bounds[1][1] >= otherLocal[0][1] + otherDest.y && bounds[0][1] <= otherLocal[1][1] + otherDest.y &&
						 bounds[1][2] >= otherLocal[0][2] + otherDest.z && bounds[0][2] <= otherLocal[1][2] + otherDest.z ) {
						return false;
					}
					continue;
				}
			}

			// Does the destination overlap this actor?
			if ( bounds.IntersectsBounds ( actor->GetPhysics()->GetAbsBounds ( ) ) ) {
				return false;
			}
		}
	}
	
	return true;
}

/*
================
rvAIManager::NearestTeammateToPoint

Returns the teammate closest to the given point with the given parameters
================
*/
idActor* rvAIManager::NearestTeammateToPoint ( idActor* from, idVec3 point, bool nonPlayer, float maxRange, bool checkFOV, bool checkLOS ) {
	idActor* actor = NULL;
	idActor* closestActor = NULL;
	float	distSqr;
	float	bestDistSqr;

	closestActor = 0x0;
	bestDistSqr  = Square ( maxRange );

	// Iterate through all teammates
	for( actor = aiManager.GetAllyTeam ( (aiTeam_t)from->team ); actor; actor = actor->teamNode.Next() ) {
		//Hidden?
		if ( actor->fl.hidden )	{
			continue;
		}
		//Self?
		if ( actor == from ) {
			continue;
		}
		//Player?
		if ( nonPlayer && actor->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		//Dead?
		if ( actor->health <= 0 ) {
			continue;
		}

		//Calc Range and check to see if closer before doing any complicated checks
		distSqr = (point - actor->GetPhysics()->GetOrigin()).LengthSqr();
		if ( distSqr >= bestDistSqr ) {
			continue;
		}

		//point in actor's in FOV?
		if ( checkFOV && !actor->CheckFOV( point ) ) {
			continue;
		}
		//actor has clear LOS to point?
		if ( checkLOS && !actor->CanSeeFrom ( actor->GetEyePosition ( ), point, false ) ) {
			continue;
		}
		// New best actor
		bestDistSqr = distSqr;
		closestActor = actor;
	}
	return closestActor;
}

/*
================
rvAIManager::NearestTeammateEnemy

Returns the closest enemy of an ally. 
================
*/
idEntity* rvAIManager::NearestTeammateEnemy( idActor* from, float maxRange, bool checkFOV, bool checkLOS, idActor** closestAllyWithEnemy ) {
	idActor*	actor;
	idAI*		allyAI;
	idEntity*	allyEnemy;
	idEntity*	closestAllyEnemy;
	float		distSqr;
	float		bestDistSqr;

	bestDistSqr			= Square ( maxRange );
	closestAllyEnemy	= NULL;

	// Optionally return the ally whos enemy it is
	if ( closestAllyWithEnemy ) {
		*closestAllyWithEnemy = NULL;
	}
	
	idAI* fromAI = ( from && from->IsType( idAI::Type ) ) ? static_cast<idAI*>(from) : NULL;
	for( actor = aiManager.GetAllyTeam ( (aiTeam_t)from->team ); actor; actor = actor->teamNode.Next() ) 	{
		//Hidden?
		if ( actor->fl.hidden )	{
			continue;
		}
		//Self?
		if ( actor == from ) {
			continue;
		}
		//Dead?
		if ( actor->health <= 0 ) {
			continue;
		}

		allyAI = actor->IsType( idAI::Type ) ? static_cast<idAI*>(actor) : NULL;
		if ( !allyAI ) {
			//player?
			allyEnemy = actor->EnemyWithMostHealth();
		} else {
			allyEnemy = allyAI->GetEnemy();
			if ( allyAI->enemy.fl.dead ) {
				continue;
			}
		}
		const bool enemyHidden = allyEnemy && allyEnemy->IsHidden() &&
			!( allyEnemy->IsType( idActor::GetClassType() ) && static_cast<idActor *>( allyEnemy )->IsInVehicle() );
		if ( !allyEnemy || allyEnemy->health <= 0 || allyEnemy->fl.notarget || enemyHidden ) {
			continue;
		}
		if ( fromAI && !fromAI->IsAllowedTarget( allyEnemy ) ) {
			continue;
		}

		//Calc Range and check to see if closer before doing any complicated checks
		distSqr = (actor->GetPhysics()->GetOrigin() - from->GetPhysics()->GetOrigin()).LengthSqr ( );
		if ( distSqr >= bestDistSqr ) {
			continue;
		}

		//point in actor's in FOV?
		if ( checkFOV ) {
			if ( !from->CheckFOV( actor->GetPhysics()->GetOrigin() ) ) {
				continue;
			}
		}
		//actor has clear LOS to point?
		if ( checkLOS ) {
			if ( !from->CanSee( actor, false ) ) {
				continue;
			}
		}

		bestDistSqr = distSqr;
		closestAllyEnemy = allyEnemy;
		
		if ( closestAllyWithEnemy ) {
			*closestAllyWithEnemy = actor;
		}
	}
	return closestAllyEnemy;
}

/*
================
rvAIManager::LocalTeamHasEnemies

Returns true if nearby members of my team have any enemies or if any nearby enemies have enemies that are nearby members of my team
================
*/
bool rvAIManager::LocalTeamHasEnemies ( idAI* self, float maxBuddyRange, float maxEnemyRange, bool checkPVS ) {
	idActor* actor = NULL;

	if ( !self ) {
		return false;
	}

	const idVec3 selfOrigin = self->GetPhysics()->GetOrigin();
	const float maxBuddyRangeSqr = Square( maxBuddyRange );
	const float maxEnemyRangeSqr = Square( maxEnemyRange );

	// Iterate through all teammates
	for( actor = aiManager.GetAllyTeam ( (aiTeam_t)self->team ); actor; actor = actor->teamNode.Next() ) {
		//Hidden?
		if ( actor->fl.hidden )	{
			continue;
		}
		//Dead?
		if ( actor->health <= 0 ) {
			continue;
		}
		const idVec3 actorOrigin = actor->GetPhysics()->GetOrigin();
		//close enough?
		if ( actor != self && ( selfOrigin - actorOrigin ).LengthSqr() > maxBuddyRangeSqr ) {
			continue;
		}
		pvsHandle_t pvs;
		pvs.i = -1;
		pvs.h = 0;
		bool pvsSetUp = false;
		if ( actor->IsType( idAI::GetClassType() ) ) {
			idAI *allyAI = static_cast<idAI *>( actor );
			idEntity *allyEnemy = allyAI->GetEnemy();
			const bool enemyHidden = allyEnemy && allyEnemy->IsHidden() &&
				!( allyEnemy->IsType( idActor::GetClassType() ) && static_cast<idActor *>( allyEnemy )->IsInVehicle() );
			if ( allyEnemy && allyEnemy->health > 0 && !enemyHidden
				&& ( actorOrigin - allyEnemy->GetPhysics()->GetOrigin() ).LengthSqr() <= maxEnemyRangeSqr ) {
				if ( !checkPVS ) {
					return true;
				}
				pvs = gameLocal.pvs.SetupCurrentPVS( actor->GetPVSAreas(), actor->GetNumPVSAreas() );
				pvsSetUp = true;
				const bool inPVS = ( pvs.i >= 0 && pvs.i < MAX_CURRENT_PVS
					&& gameLocal.pvs.InCurrentPVS( pvs, allyEnemy->GetPVSAreas(), allyEnemy->GetNumPVSAreas() ) );
				if ( inPVS ) {
					gameLocal.pvs.FreeCurrentPVS( pvs );
					return true;
				}
			}
			// Skip checking self's own ClosestEnemyToPoint here so callers like
			// rvAIMedic::SituationAllowsPatient can distinguish squad combat from self.
			if ( actor == self ) {
				if ( pvsSetUp ) {
					gameLocal.pvs.FreeCurrentPVS( pvs );
				}
				continue;
			}
		}
		if ( pvsSetUp ) {
			gameLocal.pvs.FreeCurrentPVS( pvs );
		}
		//Anyone mad at him?
		if ( actor->ClosestEnemyToPoint( actorOrigin, maxEnemyRange, true, checkPVS ) ) {
			return true;
		}
	}
	return false;
}

/*
================
rvAIManager::ActorIsBehindActor

Returns true if the given 'ambuser' is behind the given 'victim'
================
*/
bool rvAIManager::ActorIsBehindActor( idActor* ambusher, idActor* victim ) {
	idVec3 dir2Ambusher = ambusher->GetPhysics()->GetOrigin() - victim->GetPhysics()->GetOrigin();
	float dist = dir2Ambusher.Normalize();
	if ( DotProduct(dir2Ambusher, victim->viewAxis[0] ) < 0  && dist < 200.0f ) {
		return true;
	}
	return false;
}

/*
===============================================================================

	rvAIManager - Helpers

===============================================================================
*/

/*
=====================
rvAIManager::RegisterHelper
=====================
*/
void rvAIManager::RegisterHelper ( rvAIHelper* helper ) {
	helper->helperNode.AddToEnd ( helpers );
	UpdateHelpers ( );
}

/*
=====================
rvAIManager::UnregisterHelper
=====================
*/
void rvAIManager::UnregisterHelper ( rvAIHelper* helper ) {
	helper->helperNode.Remove ( );
	UpdateHelpers ( );
}

/*
=====================
rvAIManager::FindClosestHelper
=====================
*/
rvAIHelper* rvAIManager::FindClosestHelper ( const idVec3& origin ) {
	rvAIHelper* helper;
	rvAIHelper*	bestHelper;
	float		bestDistSqr;
	float		distSqr;
	
	bestDistSqr = idMath::INFINITY;
	bestHelper  = NULL;
	for ( helper = helpers.Next(); helper; helper = helper->helperNode.Next( ) ) {
		distSqr = (origin - helper->GetPhysics()->GetOrigin()).LengthSqr ( );
		if ( distSqr < bestDistSqr ) {
			bestDistSqr = distSqr;
			bestHelper = helper;
		}
	}	
	return bestHelper;
}

/*
================
rvAIManager::UpdateHelpers
================
*/
void rvAIManager::UpdateHelpers ( void ) {
	int	i;
	
	for ( i = 0; i < AITEAM_NUM; i ++ ) {
		idActor* actor;
		for ( actor = teams[i].Next(); actor; actor = actor->teamNode.Next() ) {
			if ( actor->IsHidden ( ) || !actor->IsType ( idAI::Type ) ) {
				continue;
			}
			static_cast<idAI*>(actor)->UpdateHelper ( );
		}
	}
}

/*
===============================================================================

	rvAIManager - Debugging

===============================================================================
*/

/*
================
rvAIManager::DebugDraw
================
*/
void rvAIManager::DebugDraw ( void ) {
	// Draw helpers?
	if ( ai_debugHelpers.GetBool ( ) ) {
		DebugDrawHelpers ( );
		
		int i;
		for ( i = 0; i < avoids.Num(); i ++ ) {
			const aiAvoid_t& avoid = avoids[i];
			gameRenderWorld->DebugCircle ( colorOrange, avoid.origin, idVec3(0,0,1), avoid.radius, 10, 0 );
		}
	}
	
	
}

/*
================
rvAIManager::DebugDrawHelpers
================
*/
void rvAIManager::DebugDrawHelpers ( void ) {
	rvAIHelper* helper;
	for ( helper = helpers.Next(); helper; helper = helper->helperNode.Next( ) ) {		
		helper->DrawDebugEntityInfo ( );
	}
}
