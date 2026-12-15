/*
===============================================================================

AAS_Find.cpp

This file has all aas search classes.

===============================================================================
*/

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "AI.h"
#include "AI_Manager.h"
#include "AI_Util.h"
#include "AAS_Find.h"

/*
===============================================================================

	rvAASFindGoalForHide

===============================================================================
*/

/*
============
rvAASFindGoalForHide::rvAASFindGoalForHide
============
*/
rvAASFindGoalForHide::rvAASFindGoalForHide( const idVec3 &hideFromPos ) {
	int			numPVSAreas;
	idBounds	bounds( hideFromPos - idVec3( 16, 16, 0 ), hideFromPos + idVec3( 16, 16, 64 ) );

	// setup PVS
	numPVSAreas = gameLocal.pvs.GetPVSAreas( bounds, PVSAreas, idEntity::MAX_PVS_AREAS );
	hidePVS		= gameLocal.pvs.SetupCurrentPVS( PVSAreas, numPVSAreas );
}

/*
============
rvAASFindGoalForHide::~rvAASFindGoalForHide
============
*/
rvAASFindGoalForHide::~rvAASFindGoalForHide() {
	gameLocal.pvs.FreeCurrentPVS( hidePVS );
}

/*
rvAASFindGoalForHide
rvAASFindHide::TestArea
============
*/
bool rvAASFindGoalForHide::TestArea( class idAAS *aas, int areaNum, const aasArea_t& area ) {
	int	numPVSAreas;
	int	PVSAreas[ idEntity::MAX_PVS_AREAS ];

	numPVSAreas = gameLocal.pvs.GetPVSAreas( idBounds( area.center ).Expand( 16.0f ).TranslateSelf(idVec3(0,0,1)), PVSAreas, idEntity::MAX_PVS_AREAS );
	if ( numPVSAreas > 0 && !gameLocal.pvs.InCurrentPVS( hidePVS, PVSAreas, numPVSAreas ) ) {
		return true;
	}

	return false;
}

/*
===============================================================================

	rvAASFindGoalOutOfRange

===============================================================================
*/

/*
============
rvAASFindGoalOutOfRange::rvAASFindGoalOutOfRange
============
*/
rvAASFindGoalOutOfRange::rvAASFindGoalOutOfRange( idAI* _owner, const idVec3& _avoidOrigin, float distance ) {
	owner = _owner;
	avoidOrigin = _avoidOrigin;
	minimumDistanceSqr = Square( Max( 0.0f, distance ) );
}

/*
============
rvAASFindAreaOutOfRange::TestArea
============
*/
bool rvAASFindGoalOutOfRange::TestPoint ( idAAS* aas, const idVec3& pos, const float zAllow ) {
	// FindNearestGoal bounds travel relative to the AI, not separation from
	// the entity being avoided. Without this test it accepts the current
	// position and reports a successful move aside without taking a step.
	if ( ( pos - avoidOrigin ).LengthSqr() < minimumDistanceSqr ) {
		return false;
	}
	return aiManager.ValidateDestination ( owner, pos );
}

/*
===============================================================================

rvAASFindGoalForAttack

Find a position to move to that allows the ai to at their target

===============================================================================
*/

// rvAASFindGoalForAttack::areaVerdicts values
static const byte ATTACK_AREA_UNTESTED	= 0;
static const byte ATTACK_AREA_PASSED	= 1;
static const byte ATTACK_AREA_FAILED	= 2;

/*
============
rvAASFindGoalForAttack::rvAASFindGoalForAttack
============
*/
rvAASFindGoalForAttack::rvAASFindGoalForAttack( idAI* _owner ) {
	owner			= _owner;
	areaRevisited	= false;
	cachedIndex		= 0;
	cachedAreaNum	= 0;
	enemyOrigin.Zero();
	isHordeSearch	= false;
	targetPVS.i		= -1;
	targetPVS.h		= 0;
	bestGoal.areaNum = 0;
	bestGoal.origin.Zero();
	bestGoalScore	= -idMath::INFINITY;
	testedCount		= 0;
	validTested		= 0;
	sampleCursor	= 0;
	sampleStride	= 1;
}

/*
============
rvAASFindGoalForAttack::~rvAASFindGoalForAttack
============
*/
rvAASFindGoalForAttack::~rvAASFindGoalForAttack ( void ) {
}

/*
============
rvAASFindGoalForAttack::Init
============
*/
void rvAASFindGoalForAttack::Init ( void ) {
	// Forget the verdicts of any earlier search; TestArea sizes and clears the table
	areaVerdicts.SetNum( 0, false );
	areaRevisited = false;

	// setup PVS
	if ( !owner || !owner->enemy.ent ) {
		targetPVS.i = -1;
		return;
	}
	int	numPVSAreas;
	enemyOrigin = owner->enemy.ent->GetPhysics()->GetOrigin();
	isHordeSearch = owner->HordeTargeting();
	numPVSAreas = gameLocal.pvs.GetPVSAreas( owner->enemy.ent->GetPhysics()->GetAbsBounds(), PVSAreas, idEntity::MAX_PVS_AREAS );
	targetPVS	= gameLocal.pvs.SetupCurrentPVS( PVSAreas, numPVSAreas );
	
	cachedGoals.SetGranularity ( 64 );
}

/*
============
rvAASFindGoalForAttack::Finish
============
*/
void rvAASFindGoalForAttack::Finish ( void ) {
	if ( targetPVS.i >= 0 ) {
		gameLocal.pvs.FreeCurrentPVS( targetPVS );
		targetPVS.i = -1;
	}
}

/*
============
rvAASFindGoalForAttack::TestArea
============
*/
bool rvAASFindGoalForAttack::TestArea( class idAAS *aas, int areaNum, const aasArea_t& area ) {
	int	numPVSAreas;
	int	PVSAreas[ idEntity::MAX_PVS_AREAS ];

	areaRevisited = false;
	if ( !owner || !owner->enemy.ent || targetPVS.i < 0 ) {
		return false;
	}

	// Cap Horde goal collection once enough local attack spots are gathered.
	if ( isHordeSearch && cachedGoals.Num() >= 128 ) {
		return false;
	}

	// SPFA can relax an area more than once. A revisit gets the verdict of the
	// area's first test, so FindNearestGoal labels the flood as it would without
	// this table, but the area's goals are collected only on that first test.
	idAASFile *file = aas ? aas->GetFile() : NULL;
	if ( !file || areaNum <= 0 || areaNum >= file->GetNumAreas() ) {
		return false;
	}
	if ( areaVerdicts.Num() != file->GetNumAreas() ) {
		areaVerdicts.SetNum( file->GetNumAreas(), false );
		memset( areaVerdicts.Ptr(), ATTACK_AREA_UNTESTED, areaVerdicts.Num() * sizeof( byte ) );
	}
	if ( areaVerdicts[areaNum] != ATTACK_AREA_UNTESTED ) {
		areaRevisited = true;
		return areaVerdicts[areaNum] == ATTACK_AREA_PASSED;
	}

	cachedAreaNum = areaNum;

	// If the whole area is out of range then skip it (consistent enemyOrigin across TestArea/TestPoint)
	bool passed = true;
	const float maxRange = owner->combat.attackRange[1];
	if ( area.bounds.IsCleared() ) {
		if ( ( area.center - enemyOrigin ).LengthSqr() > Square( maxRange ) ) {
			passed = false;
		}
	} else if ( area.bounds.ShortestDistance( enemyOrigin ) > maxRange ) {
		passed = false;
	}

	// Out of pvs?
	if ( passed ) {
		numPVSAreas = gameLocal.pvs.GetPVSAreas( idBounds( area.center ).Expand( 16.0f ), PVSAreas, idEntity::MAX_PVS_AREAS );
		passed = numPVSAreas > 0 && gameLocal.pvs.InCurrentPVS( targetPVS, PVSAreas, numPVSAreas );
	}

	areaVerdicts[areaNum] = passed ? ATTACK_AREA_PASSED : ATTACK_AREA_FAILED;
	return passed;
}

/*
============
rvAASFindGoalForAttack::TestPoint
============
*/
bool rvAASFindGoalForAttack::TestPoint ( class idAAS *aas, const idVec3& point, const float zAllow ) {
	if ( !owner || !owner->enemy.ent ) {
		return false;
	}
	// The area's goals were collected when it was first tested
	if ( areaRevisited ) {
		return false;
	}
	if ( isHordeSearch && cachedGoals.Num() >= 128 ) {
		return false;
	}

	const bool canFly = ( owner->move.moveType == MOVETYPE_FLY );
	idVec3 localPoint = point;
	if ( canFly && zAllow > localPoint.z ) {
		float bestZ = enemyOrigin.z;
		if ( bestZ > localPoint.z ) {
			localPoint.z = Min( bestZ, zAllow );
		}
	}

	// Out of attack range?
	const float distSqr = ( localPoint - enemyOrigin ).LengthSqr();
	if ( distSqr < Square( owner->combat.attackRange[0] ) || distSqr > Square( owner->combat.attackRange[1] ) ) {
		return false;
	}

	// If tethered make sure the point is within the tether range
	if ( owner->tether ) {
		idVec3 tetherPoint = point;
		if ( canFly && zAllow > tetherPoint.z ) {
			float bestZ = owner->tether.GetEntity()->GetPhysics()->GetOrigin().z;
			if ( bestZ > tetherPoint.z ) {
				tetherPoint.z = Min( bestZ, zAllow );
			}
		}
		if ( !owner->tether->ValidateDestination ( owner, tetherPoint ) ) {
			return false;
		}
		// Keep the validated flying tether altitude if it remains in attack range.
		if ( canFly ) {
			const float tetherDistSqr = ( tetherPoint - enemyOrigin ).LengthSqr();
			if ( tetherDistSqr >= Square( owner->combat.attackRange[0] ) && tetherDistSqr <= Square( owner->combat.attackRange[1] ) ) {
				localPoint = tetherPoint;
			}
		}
	}
	
	aasGoal_t& goal = cachedGoals.Alloc ( );
	goal.areaNum = cachedAreaNum;
	goal.origin  = localPoint;
	
	return false;
}

/*
============
rvAASFindGoalForAttack::TestCachedGoal
============
*/
bool rvAASFindGoalForAttack::TestCachedGoal ( int index ) {
	if ( !owner || !owner->enemy.ent ) {
		return false;
	}
	const aasGoal_t& goal = cachedGoals[index];
	
	// Out of attack range?
	const float distSqr = ( goal.origin - owner->enemy.ent->GetPhysics()->GetOrigin() ).LengthSqr();
	if ( distSqr < Square( owner->combat.attackRange[0] ) || distSqr > Square( owner->combat.attackRange[1] ) ) {
		return false;
	}	

	// Someone already there?
	if ( !aiManager.ValidateDestination ( owner, goal.origin, true ) ) {
		return false;
	}

	// Can we see the enemy from this position?
	if ( !owner->CanSeeFrom ( goal.origin - owner->GetPhysics()->GetGravityNormal ( ) * owner->combat.visStandHeight, owner->GetEnemy(), false ) ) {
		return false;
	}

	return true;
}

/*
============
rvAASFindGoalForAttack::TestCachedPoints
============
*/
bool rvAASFindGoalForAttack::TestCachedGoals ( int count, aasGoal_t& goal ) {
	int i;
	
	goal.areaNum = 0;
	if ( !owner || !owner->enemy.ent ) {
		return false;
	}

	// openQ4 MP-26: in Horde, first sample a coprime spread across the local
	// BFS prefix (near-to-mid combat zone) so ranged shooters step into diverse
	// unobstructed crossfire angles nearby instead of trekking across the map;
	// only fall back to the distant tail if no local spot is valid.
	if ( owner->HordeTargeting() && gameLocal.mpGame.HordeSwarmCoordActive() ) {
		const int total = cachedGoals.Num();
		if ( total <= 0 ) {
			return false;
		}
		const int nearCap = Min( total, 96 );
		if ( testedCount == 0 ) {
			int stride = ( nearCap > 16 ) ? Max( 1, nearCap / 16 ) : 1;
			while ( stride < nearCap ) {
				int a = stride;
				int b = nearCap;
				while ( b != 0 ) {
					const int t = a % b;
					a = b;
					b = t;
				}
				if ( a == 1 ) {
					break;
				}
				stride++;
			}
			sampleStride = ( stride < nearCap ) ? stride : 1;
			sampleCursor = ( owner->entityNumber * 5 ) % nearCap;
		}
		const int perCall = Max( count * 2, 4 );
		for ( i = 0; i < perCall && testedCount < total; i++, testedCount++ ) {
			const int idx = ( testedCount < nearCap )
				? ( ( sampleCursor + testedCount * sampleStride ) % nearCap )
				: testedCount;
			if ( !TestCachedGoal( idx ) ) {
				continue;
			}
			validTested++;
			float score = 0.0f;
			if ( !gameLocal.mpGame.HordeScoreAttackPos( owner, cachedGoals[ idx ].origin, score ) ) {
				goal = cachedGoals[ idx ];
				return true;
			}
			if ( bestGoal.areaNum == 0 || score > bestGoalScore ) {
				bestGoal = cachedGoals[ idx ];
				bestGoalScore = score;
			}
			// Clear firing lane in an uncrowded crossfire sector, or enough valid
			// candidates inspected: pick the best spot without stalling further.
			if ( ( bestGoalScore >= 210.0f && validTested >= 3 ) || validTested >= 8 ) {
				goal = bestGoal;
				return true;
			}
		}
		// Finish as soon as the near prefix yielded at least one valid spot,
		// or once the full cache has been exhausted.
		if ( bestGoal.areaNum != 0 && ( testedCount >= nearCap || testedCount >= 48 || testedCount >= total ) ) {
			goal = bestGoal;
			return true;
		}
		return testedCount < total;
	}
	
	// Test as many points as we are allowed to test
	for ( i = 0; i < count && cachedIndex < cachedGoals.Num(); cachedIndex ++, i ++ ) {
		// Retest simple checks
		if ( TestCachedGoal( cachedIndex ) ) {
			goal = cachedGoals[cachedIndex];
			return true;
		}
	}
	
	return !(cachedIndex >= cachedGoals.Num());
}

/*
===============================================================================

rvAASFindGoalForTether
	
Find a goal to move to that is within the given tether.

===============================================================================
*/

/*
============
rvAASFindGoalForTether::rvAASFindGoalForTether
============
*/
rvAASFindGoalForTether::rvAASFindGoalForTether( idAI* _owner, rvAITether* _tether ) {
	owner  = _owner;
	tether = _tether;
}

/*
============
rvAASFindGoalForTether::rvAASFindGoalForTether
============
*/
rvAASFindGoalForTether::~rvAASFindGoalForTether( void ) {
}

/*
============
rvAASFindGoalForTether::TestArea
============
*/
bool rvAASFindGoalForTether::TestArea( class idAAS *aas, int areaNum, const aasArea_t& area ) {
	if ( !tether ) {
		return false;
	}
	// Test super class first
	if ( !idAASCallback::TestArea ( aas, areaNum, area ) ) {
		return false;
	}

	// Make sure the area bounds is remotely valid for the tether
	idBounds tempBounds = area.bounds.IsCleared() ? idBounds( area.center ) : area.bounds;
	if ( area.ceiling > tempBounds[1].z ) {
		tempBounds[1].z = area.ceiling;
	}
	if ( !tether->ValidateBounds ( tempBounds ) ) {
		return false;
	}
	return true;
}

/*
============
rvAASFindGoalForTether::TestPoint
============
*/
bool rvAASFindGoalForTether::TestPoint ( class idAAS* aas, const idVec3& point, const float zAllow ) {
	if ( !tether || !owner ) {
		return false;
	}	
	
	idVec3 localPoint = point;
	if ( owner->move.moveType == MOVETYPE_FLY && zAllow > localPoint.z ) {
		float bestZ = tether->GetPhysics()->GetOrigin().z;
		if ( bestZ > localPoint.z ) {
			localPoint.z = Min( bestZ, zAllow );
		}
	}
	if ( !tether->ValidateDestination ( owner, localPoint ) ) {
		return false;
	}
	
	if ( !aiManager.ValidateDestination ( owner, localPoint ) ) {
		return false;
	}
	
	return true;
}
