
#include "../../idlib/precompiled.h"
#pragma hdrstop

// RAVEN BEGIN
#include "../Game_local.h"
// RAVEN END
#include "AAS_local.h"

#define SUBSAMPLE_WALK_PATH		1
#define SUBSAMPLE_FLY_PATH		0

const int		maxWalkPathIterations		= 10;
const float		maxWalkPathDistance			= 500.0f;
const float		walkPathSampleDistance		= 8.0f;

const int		maxFlyPathIterations		= 10;
const float		maxFlyPathDistance			= 500.0f;
const float		flyPathSampleDistance		= 8.0f;


/*
============
idAASLocal::EdgeSplitPoint

  calculates split point of the edge with the plane
  returns true if the split point is between the edge vertices
============
*/
bool idAASLocal::EdgeSplitPoint( idVec3 &split, int edgeNum, const idPlane &plane ) const {
	const aasEdge_t *edge;
	idVec3 v1, v2;
	float d1, d2;

	edge = &file->GetEdge( edgeNum );
	v1 = file->GetVertex( edge->vertexNum[0] );
	v2 = file->GetVertex( edge->vertexNum[1] );
	d1 = v1 * plane.Normal() - plane.Dist();
	d2 = v2 * plane.Normal() - plane.Dist();

	//if ( (d1 < CM_CLIP_EPSILON && d2 < CM_CLIP_EPSILON) || (d1 > -CM_CLIP_EPSILON && d2 > -CM_CLIP_EPSILON) ) {
	if ( FLOATSIGNBITSET( d1 ) == FLOATSIGNBITSET( d2 ) ) {
		return false;
	}
	const float denom = d1 - d2;
	if ( idMath::Fabs( denom ) < 1e-6f ) {
		return false;
	}
	split = v1 + (d1 / denom) * (v2 - v1);
	return true;
}

// RAVEN BEGIN
// rjohnson: optimized function
/*
============
idAASLocal::FloorEdgeSplitPoint

  calculates either the closest or furthest point on the floor of the area which also lies on the pathPlane
  the point has to be on the front side of the frontPlane to be valid
============
*/
bool idAASLocal::FloorEdgeSplitPoint( idVec3 &bestSplit, int areaNum, const idPlane &pathPlane, const idPlane &frontPlane, bool closest ) const {
	int i, j, faceNum, edgeNum;
	const aasArea_t *area;
	const aasFace_t *face;
	idVec3 split;
	float dist, bestDist;
	const aasEdge_t *edge;
	idVec3 v1, v2;
	float d1, d2;

	area = &file->GetArea( areaNum );
	if ( closest ) {
		bestDist = maxWalkPathDistance;

		for ( i = area->numFaces-1; i >= 0; i-- ) {
			faceNum = file->GetFaceIndex( area->firstFace + i );
			face = &file->GetFace( abs(faceNum) );

			if ( !(face->flags & FACE_FLOOR ) ) {
				continue;
			}

			for ( j = face->numEdges-1; j >= 0; j-- ) {
				edgeNum = file->GetEdgeIndex( face->firstEdge + j );

				edge = &file->GetEdge( abs( edgeNum ) );
				v1 = file->GetVertex( edge->vertexNum[0] );
				v2 = file->GetVertex( edge->vertexNum[1] );
				d1 = v1 * pathPlane.Normal() - pathPlane.Dist();
				d2 = v2 * pathPlane.Normal() - pathPlane.Dist();

				//if ( (d1 < CM_CLIP_EPSILON && d2 < CM_CLIP_EPSILON) || (d1 > -CM_CLIP_EPSILON && d2 > -CM_CLIP_EPSILON) ) {
				if ( FLOATSIGNBITSET( d1 ) == FLOATSIGNBITSET( d2 ) ) {
					continue;
				}
				const float denom = d1 - d2;
				if ( idMath::Fabs( denom ) < 1e-6f ) {
					continue;
				}

				split = v1 + (d1 / denom) * (v2 - v1);
				dist = frontPlane.Distance( split );
				if ( dist >= -0.1f && dist < bestDist ) {
					bestDist = dist;
					bestSplit = split;
				}
			}
		}

		return ( bestDist < maxWalkPathDistance );

	} else {
		bestDist = -0.1f;

		for ( i = area->numFaces-1; i >= 0; i-- ) {
			faceNum = file->GetFaceIndex( area->firstFace + i );
			face = &file->GetFace( abs(faceNum) );

			if ( !(face->flags & FACE_FLOOR ) ) {
				continue;
			}

			for ( j = face->numEdges-1; j >= 0; j-- ) {
				edgeNum = file->GetEdgeIndex( face->firstEdge + j );

				edge = &file->GetEdge( abs( edgeNum ) );
				v1 = file->GetVertex( edge->vertexNum[0] );
				v2 = file->GetVertex( edge->vertexNum[1] );
				d1 = v1 * pathPlane.Normal() - pathPlane.Dist();
				d2 = v2 * pathPlane.Normal() - pathPlane.Dist();

				//if ( (d1 < CM_CLIP_EPSILON && d2 < CM_CLIP_EPSILON) || (d1 > -CM_CLIP_EPSILON && d2 > -CM_CLIP_EPSILON) ) {
				if ( FLOATSIGNBITSET( d1 ) == FLOATSIGNBITSET( d2 ) ) {
					continue;
				}
				const float denom = d1 - d2;
				if ( idMath::Fabs( denom ) < 1e-6f ) {
					continue;
				}

				split = v1 + (d1 / denom) * (v2 - v1);
				dist = frontPlane.Distance( split );
				if ( dist > bestDist ) {
					bestDist = dist;
					bestSplit = split;
				}
			}
		}

		return ( bestDist > -0.1f );
	}
}
// RAVEN END

/*
============
idAASLocal::WalkPathValid

  returns true if one can walk in a straight line between origin and goalOrigin
============
*/
bool idAASLocal::WalkPathValid( int areaNum, const idVec3 &origin, int goalAreaNum, const idVec3 &goalOrigin, int travelFlags, idVec3 &endPos, int &endAreaNum ) const {
	int curAreaNum, lastAreaNum, lastAreas[4], lastAreaIndex;
	idPlane pathPlane, frontPlane, farPlane;
	idReachability *reach;
	const aasArea_t *area;
	idVec3 p, dir;

	if ( file == NULL ) {
		endPos = goalOrigin;
		endAreaNum = 0;
		return true;
	}

	if ( areaNum <= 0 || areaNum >= file->GetNumAreas() ) {
		endPos = origin;
		endAreaNum = 0;
		return false;
	}

	endPos = origin;
	endAreaNum = areaNum;

	const idVec3 &gravityDir = file->GetSettings().gravityDir;
	const float maxVerticalGap = file->GetSettings().maxStepHeight * 2.0f + 4.0f;
	idVec3 moveDir = goalOrigin - origin;
	moveDir -= ( moveDir * gravityDir ) * gravityDir;
	if ( moveDir.Normalize() < 0.001f ) {
		if ( areaNum == goalAreaNum || ( goalAreaNum == 0 && idMath::Fabs( ( goalOrigin - origin ) * gravityDir ) <= maxVerticalGap ) ) {
			endPos = goalOrigin;
			return true;
		}
		return false;
	}

	lastAreas[0] = lastAreas[1] = lastAreas[2] = lastAreas[3] = areaNum;
	lastAreaIndex = 0;

	pathPlane.SetNormal( moveDir.Cross( gravityDir ) );
	pathPlane.Normalize();
	pathPlane.FitThroughPoint( origin );

	frontPlane.SetNormal( moveDir );
	frontPlane.FitThroughPoint( origin );

	farPlane.SetNormal( moveDir );
	farPlane.FitThroughPoint( goalOrigin );

	curAreaNum = areaNum;
	lastAreaNum = curAreaNum;
	idVec3 prevEndPos = origin;

	for ( int iter = 0; iter < 512; iter++ ) {

		// find the furthest floor face split point on the path
		if ( !FloorEdgeSplitPoint( endPos, curAreaNum, pathPlane, frontPlane, false ) ) {
			if ( curAreaNum == goalAreaNum ) {
				endAreaNum = curAreaNum;
				return true;
			}
			if ( curAreaNum != areaNum ) {
				endAreaNum = curAreaNum;
				return false;
			}
			endPos = origin;
		}

		// if we reached the goal area we're done
		if ( curAreaNum == goalAreaNum ) {
			endAreaNum = curAreaNum;
			return true;
		}

		// if we found a point near or further than the goal we're done,
		// provided the floor elevation at goalOrigin (interpolated along the
		// area's floor span so steep/tall ramps stay valid) is compatible
		if ( farPlane.Distance( endPos ) > -0.5f ) {
			idVec3 floorPoint = endPos;
			const float segProj = ( endPos - prevEndPos ) * moveDir;
			if ( segProj > 0.01f ) {
				const float t = idMath::ClampFloat( 0.0f, 1.0f, ( ( goalOrigin - prevEndPos ) * moveDir ) / segProj );
				floorPoint = prevEndPos + ( endPos - prevEndPos ) * t;
			}
			if ( idMath::Fabs( ( floorPoint - goalOrigin ) * gravityDir ) > maxVerticalGap ) {
				endAreaNum = curAreaNum;
				return false;
			}
			endAreaNum = curAreaNum;
			return true;
		}

		frontPlane.SetDist( frontPlane.Normal() * endPos );

		area = &file->GetArea( curAreaNum );

		const float maxStepHeight = file->GetSettings().maxStepHeight;
		const idVec3 absGravPad(
			idMath::Fabs( gravityDir.x ) * maxStepHeight + 0.5f,
			idMath::Fabs( gravityDir.y ) * maxStepHeight + 0.5f,
			idMath::Fabs( gravityDir.z ) * maxStepHeight + 0.5f );

		for ( reach = area->reach; reach; reach = reach->next ) {
			if ( reach->travelType != TFL_WALK ) {
				continue;
			}

			// if the reachability goes back to a previous area
			if ( reach->toAreaNum == lastAreas[0] || reach->toAreaNum == lastAreas[1] ||
					reach->toAreaNum == lastAreas[2] || reach->toAreaNum == lastAreas[3] ) {
				continue;
			}

			const aasArea_t &toArea = file->GetArea( reach->toAreaNum );

			// if undesired travel flags are required to travel through the area
			if ( toArea.travelFlags & ~travelFlags ) {
				continue;
			}

			// don't optimize through an area near a ledge
			if ( toArea.flags & AREA_LEDGE ) {
				continue;
			}

			// Exact AABB reject before scanning all floor faces/edges of toArea:
			// any valid split point p must lie within maxStepHeight along gravity and 0.2u orthogonally of endPos.
			if ( endPos.x < toArea.bounds[0].x - absGravPad.x || endPos.x > toArea.bounds[1].x + absGravPad.x ||
					endPos.y < toArea.bounds[0].y - absGravPad.y || endPos.y > toArea.bounds[1].y + absGravPad.y ||
					endPos.z < toArea.bounds[0].z - absGravPad.z || endPos.z > toArea.bounds[1].z + absGravPad.z ) {
				continue;
			}

			// find the closest floor face split point on the path
			if ( !FloorEdgeSplitPoint( p, reach->toAreaNum, pathPlane, frontPlane, true ) ) {
				continue;
			}

			// direction parallel to gravity
			dir = ( gravityDir * endPos * gravityDir ) -
						( gravityDir * p * gravityDir );
			if ( dir.LengthSqr() > Square( maxStepHeight ) ) {
				continue;
			}

			// direction orthogonal to gravity
			dir = endPos - p - dir;
			if ( dir.LengthSqr() > Square( 0.2f ) ) {
				continue;
			}

			break;
		}

		if ( !reach ) {
			endAreaNum = curAreaNum;
			return false;
		}

		lastAreas[lastAreaIndex] = curAreaNum;
		lastAreaIndex = ( lastAreaIndex + 1 ) & 3;

		prevEndPos = p;
		curAreaNum = reach->toAreaNum;
	}

	endAreaNum = curAreaNum;
	return false;
}

/*
============
idAASLocal::SubSampleWalkPath
============
*/
idVec3 idAASLocal::SubSampleWalkPath( int areaNum, const idVec3 &origin, const idVec3 &start, const idVec3 &end, int travelFlags, int &endAreaNum ) const {
	int i, numSamples, curAreaNum;
	idVec3 dir, point, nextPoint, endPos;

	dir = end - start;
	numSamples = (int) (dir.Length() / walkPathSampleDistance) + 1;
	point = start;
	if ( numSamples <= 1 ) {
		return point;
	}

	const float maxDistSqr = Square( maxWalkPathDistance );
	const float invNumSamples = 1.0f / (float)numSamples;
	for ( i = 1; i < numSamples; i++ ) {
		nextPoint = start + dir * ( (float)i * invNumSamples );
		if ( ( origin - nextPoint ).LengthSqr() > maxDistSqr ) {
			return point;
		}
		if ( !idAASLocal::WalkPathValid( areaNum, origin, 0, nextPoint, travelFlags, endPos, curAreaNum ) ) {
			return point;
		}
		point = nextPoint;
		endAreaNum = curAreaNum;
	}
	return point;
}

/*
============
idAASLocal::WalkPathToGoal

  FIXME: don't stop optimizing on first failure ?
============
*/
bool idAASLocal::WalkPathToGoal( aasPath_t &path, int areaNum, const idVec3 &origin, int goalAreaNum, const idVec3 &goalOrigin, int travelFlags ) const {
	int i, travelTime, curAreaNum, lastAreas[4], lastAreaIndex, endAreaNum;
	idReachability *reach = NULL;
	idVec3 endPos;

	path.type = PATHTYPE_WALK;
	path.moveGoal = origin;
	path.moveAreaNum = areaNum;
	path.secondaryGoal = origin;
	path.reachability = NULL;

	if ( file == NULL || areaNum == goalAreaNum ) {
		path.moveGoal = goalOrigin;
		return true;
	}

	lastAreas[0] = lastAreas[1] = lastAreas[2] = lastAreas[3] = areaNum;
	lastAreaIndex = 0;

	curAreaNum = areaNum;

	for ( i = 0; i < maxWalkPathIterations; i++ ) {

		idReachability *nextReach = NULL;
		if ( !idAASLocal::RouteToGoalArea( curAreaNum, path.moveGoal, goalAreaNum, travelFlags, travelTime, &nextReach ) ) {
			break;
		}

		if ( !nextReach ) {
			return ( i > 0 );
		}

		// no need to check through the first area
		if ( areaNum != curAreaNum ) {
			// only optimize a limited distance ahead
			if ( (nextReach->start - origin).LengthSqr() > Square( maxWalkPathDistance ) ) {
#if SUBSAMPLE_WALK_PATH
				path.moveGoal = SubSampleWalkPath( areaNum, origin, path.moveGoal, nextReach->start, travelFlags, path.moveAreaNum );
#endif
				return true;
			}

			if ( !idAASLocal::WalkPathValid( areaNum, origin, 0, nextReach->start, travelFlags, endPos, endAreaNum ) ) {
#if SUBSAMPLE_WALK_PATH
				path.moveGoal = SubSampleWalkPath( areaNum, origin, path.moveGoal, nextReach->start, travelFlags, path.moveAreaNum );
#endif
				return true;
			}
		}

		reach = nextReach;
		// RAVEN BEGIN
		// cdr: Alternate Routes Bug
		path.reachability = reach;
		// RAVEN END

		path.moveGoal = reach->start;
		path.moveAreaNum = curAreaNum;

		if ( reach->travelType != TFL_WALK ) {
			break;
		}

		if ( !idAASLocal::WalkPathValid( areaNum, origin, 0, reach->end, travelFlags, endPos, endAreaNum ) ) {
			// Avoid deadlocking at reach->start once we have reached it when the first routed
			// TFL_WALK reachability enters an AREA_LEDGE or crosses a >0.2u step boundary.
			if ( i == 0 && ( reach->start - origin ).ToVec2().LengthSqr() <= Square( 16.0f ) ) {
				path.moveGoal = reach->end;
				path.moveAreaNum = reach->toAreaNum;
			}
			return true;
		}

		path.moveGoal = reach->end;
		path.moveAreaNum = reach->toAreaNum;

		if ( reach->toAreaNum == goalAreaNum ) {
			if ( !idAASLocal::WalkPathValid( areaNum, origin, 0, goalOrigin, travelFlags, endPos, endAreaNum ) ) {
#if SUBSAMPLE_WALK_PATH
				path.moveGoal = SubSampleWalkPath( areaNum, origin, path.moveGoal, goalOrigin, travelFlags, path.moveAreaNum );
#endif
				return true;
			}
			path.moveGoal = goalOrigin;
			path.moveAreaNum = goalAreaNum;
			return true;
		}

		lastAreas[lastAreaIndex] = curAreaNum;
		lastAreaIndex = ( lastAreaIndex + 1 ) & 3;

		curAreaNum = reach->toAreaNum;

		if ( curAreaNum == lastAreas[0] || curAreaNum == lastAreas[1] ||
				curAreaNum == lastAreas[2] || curAreaNum == lastAreas[3] ) {
			common->Warning( "idAASLocal::WalkPathToGoal: local routing minimum going from area %d to area %d", areaNum, goalAreaNum );
			break;
		}
	}

	if ( !reach ) {
		return false;
	}

	switch( reach->travelType ) {
		case TFL_WALKOFFLEDGE:
			path.type = PATHTYPE_WALKOFFLEDGE;
			path.secondaryGoal = reach->end;
			path.reachability = reach;
			break;
		case TFL_BARRIERJUMP:
			path.type = PATHTYPE_BARRIERJUMP;
			path.secondaryGoal = reach->end;
			path.reachability = reach;
			break;
		case TFL_JUMP:
			path.type = PATHTYPE_JUMP;
			path.secondaryGoal = reach->end;
			path.reachability = reach;
			break;
		default:
			path.secondaryGoal = reach->end;
			break;
	}

	return true;
}

/*
============
idAASLocal::FlyPathValid

  returns true if one can fly in a straight line between origin and goalOrigin
============
*/
bool idAASLocal::FlyPathValid( int areaNum, const idVec3 &origin, int goalAreaNum, const idVec3 &goalOrigin, int travelFlags, idVec3 &endPos, int &endAreaNum ) const {
	aasTrace_t trace;

	if ( file == NULL ) {
		endPos = goalOrigin;
		endAreaNum = 0;
		return true;
	}

	trace.travelFlags = ~travelFlags;
	file->Trace( trace, origin, goalOrigin );

	endPos = trace.endpos;
	endAreaNum = trace.lastAreaNum;

	if ( trace.fraction >= 1.0f ) {
		return true;
	}

	return false;
}

/*
============
idAASLocal::SubSampleFlyPath
============
*/
idVec3 idAASLocal::SubSampleFlyPath( int areaNum, const idVec3 &origin, const idVec3 &start, const idVec3 &end, int travelFlags, int &endAreaNum ) const {
	int i, numSamples, curAreaNum;
	idVec3 dir, point, nextPoint, endPos;

	dir = end - start;
	numSamples = (int) (dir.Length() / flyPathSampleDistance) + 1;

	point = start;
	for ( i = 1; i < numSamples; i++ ) {
		nextPoint = start + dir * ((float) i / numSamples);
		if ( (origin - nextPoint).LengthSqr() > Square( maxFlyPathDistance ) ) {
			return point;
		}
		if ( !idAASLocal::FlyPathValid( areaNum, origin, 0, nextPoint, travelFlags, endPos, curAreaNum ) ) {
			return point;
		}
		point = nextPoint;
		endAreaNum = curAreaNum;
	}
	return point;
}

/*
============
idAASLocal::FlyPathToGoal

  FIXME: don't stop optimizing on first failure ?
============
*/
bool idAASLocal::FlyPathToGoal( aasPath_t &path, int areaNum, const idVec3 &origin, int goalAreaNum, const idVec3 &goalOrigin, int travelFlags ) const {
	int i, travelTime, curAreaNum, lastAreas[4], lastAreaIndex, endAreaNum;
	idReachability *reach = NULL;
	idVec3 endPos;

	path.type = PATHTYPE_WALK;
	path.moveGoal = origin;
	path.moveAreaNum = areaNum;
	path.secondaryGoal = origin;
	path.reachability = NULL;

	if ( file == NULL || areaNum == goalAreaNum ) {
		path.moveGoal = goalOrigin;
		return true;
	}

	lastAreas[0] = lastAreas[1] = lastAreas[2] = lastAreas[3] = areaNum;
	lastAreaIndex = 0;

	curAreaNum = areaNum;

	for ( i = 0; i < maxFlyPathIterations; i++ ) {

		idReachability *nextReach = NULL;
		if ( !idAASLocal::RouteToGoalArea( curAreaNum, path.moveGoal, goalAreaNum, travelFlags, travelTime, &nextReach ) ) {
			break;
		}

		if ( !nextReach ) {
			return ( i > 0 );
		}

		// no need to check through the first area
		if ( areaNum != curAreaNum ) {
			if ( (nextReach->start - origin).LengthSqr() > Square( maxFlyPathDistance ) ) {
#if SUBSAMPLE_FLY_PATH
				path.moveGoal = SubSampleFlyPath( areaNum, origin, path.moveGoal, nextReach->start, travelFlags, path.moveAreaNum );
#endif
				return true;
			}

			if ( !idAASLocal::FlyPathValid( areaNum, origin, 0, nextReach->start, travelFlags, endPos, endAreaNum ) ) {
#if SUBSAMPLE_FLY_PATH
				path.moveGoal = SubSampleFlyPath( areaNum, origin, path.moveGoal, nextReach->start, travelFlags, path.moveAreaNum );
#endif
				return true;
			}
		}

		reach = nextReach;
		path.reachability = reach;
		path.moveGoal = reach->start;
		path.moveAreaNum = curAreaNum;

		if ( !idAASLocal::FlyPathValid( areaNum, origin, 0, reach->end, travelFlags, endPos, endAreaNum ) ) {
			if ( i == 0 && ( reach->start - origin ).LengthSqr() <= Square( 16.0f ) ) {
				path.moveGoal = reach->end;
				path.moveAreaNum = reach->toAreaNum;
			}
			return true;
		}

		path.moveGoal = reach->end;
		path.moveAreaNum = reach->toAreaNum;

		if ( reach->toAreaNum == goalAreaNum ) {
			if ( !idAASLocal::FlyPathValid( areaNum, origin, 0, goalOrigin, travelFlags, endPos, endAreaNum ) ) {
#if SUBSAMPLE_FLY_PATH
				path.moveGoal = SubSampleFlyPath( areaNum, origin, path.moveGoal, goalOrigin, travelFlags, path.moveAreaNum );
#endif
				return true;
			}
			path.moveGoal = goalOrigin;
			path.moveAreaNum = goalAreaNum;
			return true;
		}

		lastAreas[lastAreaIndex] = curAreaNum;
		lastAreaIndex = ( lastAreaIndex + 1 ) & 3;

		curAreaNum = reach->toAreaNum;

		if ( curAreaNum == lastAreas[0] || curAreaNum == lastAreas[1] ||
				curAreaNum == lastAreas[2] || curAreaNum == lastAreas[3] ) {
			common->Warning( "idAASLocal::FlyPathToGoal: local routing minimum going from area %d to area %d", areaNum, goalAreaNum );
			break;
		}
	}

	if ( !reach ) {
		return false;
	}

	return true;
}

typedef struct wallEdge_s {
	int					edgeNum;
	int					verts[2];
	struct wallEdge_s *	next;
} wallEdge_t;

/*
============
idAASLocal::SortWallEdges
============
*/
void idAASLocal::SortWallEdges( int *edges, int numEdges ) const {
	int i, j, k, numSequences;
	wallEdge_t **sequenceFirst, **sequenceLast, *wallEdges, *wallEdge;

	if ( numEdges <= 1 ) {
		return;
	}

	OPENQ4_ALLOC16_SCRATCH( wallEdge_t, wallEdgesScratch, numEdges );
	OPENQ4_ALLOC16_SCRATCH( wallEdge_t *, sequenceFirstScratch, numEdges );
	OPENQ4_ALLOC16_SCRATCH( wallEdge_t *, sequenceLastScratch, numEdges );
	wallEdges = wallEdgesScratch;
	sequenceFirst = sequenceFirstScratch;
	sequenceLast = sequenceLastScratch;

	for ( i = 0; i < numEdges; i++ ) {
		wallEdges[i].edgeNum = edges[i];
		GetEdgeVertexNumbers( edges[i], wallEdges[i].verts );
		wallEdges[i].next = NULL;
		sequenceFirst[i] = &wallEdges[i];
		sequenceLast[i] = &wallEdges[i];
	}
	numSequences = numEdges;

	for ( i = 0; i < numSequences; i++ ) {
		for ( j = i+1; j < numSequences; j++ ) {
			if ( sequenceFirst[i]->verts[0] == sequenceLast[j]->verts[1] ) {
				sequenceLast[j]->next = sequenceFirst[i];
				sequenceFirst[i] = sequenceFirst[j];
				break;
			}
			if ( sequenceLast[i]->verts[1] == sequenceFirst[j]->verts[0] ) {
				sequenceLast[i]->next = sequenceFirst[j];
				sequenceLast[i] = sequenceLast[j];
				break;
			}
		}
		if ( j < numSequences ) {
			numSequences--;
			sequenceFirst[j] = sequenceFirst[numSequences];
			sequenceLast[j] = sequenceLast[numSequences];
			// Only sequence i gained a new endpoint; re-test i against remaining suffixes.
			i--;
		}
	}

	k = 0;
	for ( i = 0; i < numSequences; i++ ) {
		for ( wallEdge = sequenceFirst[i]; wallEdge; wallEdge = wallEdge->next ) {
			edges[k++] = wallEdge->edgeNum;
		}
	}
}

/*
============
idAASLocal::GetWallEdges
============
*/
int idAASLocal::GetWallEdges( int areaNum, const idBounds &bounds, int travelFlags, int *edges, int maxEdges ) const {
	int i, j, k, l, face1Num, face2Num, edge1Num, edge2Num, numEdges, absEdge1Num;
	int curArea, queueStart, queueEnd;
	const aasArea_t *area;
	const aasFace_t *face1, *face2;
	idReachability *reach;

	if ( !file || maxEdges <= 0 ) {
		return 0;
	}

	const int numAreas = file->GetNumAreas();
	if ( areaNum <= 0 || areaNum >= numAreas ) {
		return 0;
	}

	const int badTravelFlags = ~travelFlags;
	numEdges = 0;

	if ( wallEdgeVisitedStamp.Num() < numAreas ) {
		wallEdgeVisitedStamp.SetNum( numAreas, false );
		memset( wallEdgeVisitedStamp.Ptr(), 0, numAreas * sizeof( unsigned int ) );
		wallEdgeVisitToken = 0;
	}
	if ( wallEdgeAreaQueue.Num() < numAreas ) {
		wallEdgeAreaQueue.SetNum( numAreas, false );
	}
	wallEdgeVisitToken++;
	if ( wallEdgeVisitToken == 0 ) {
		memset( wallEdgeVisitedStamp.Ptr(), 0, wallEdgeVisitedStamp.Num() * sizeof( unsigned int ) );
		wallEdgeVisitToken = 1;
	}
	unsigned int *areasVisited = wallEdgeVisitedStamp.Ptr();
	int *areaQueue = wallEdgeAreaQueue.Ptr();
	const unsigned int visitToken = wallEdgeVisitToken;

	queueStart = 0;
	queueEnd = 0;
	areaQueue[queueEnd++] = areaNum;
	areasVisited[areaNum] = visitToken;

	while ( queueStart < queueEnd ) {
		curArea = areaQueue[queueStart++];

		area = &file->GetArea( curArea );

		// Hoist traversable reachability edge numbers once per area
		const int MAX_CACHED_REACH_EDGES = 64;
		int reachEdges[MAX_CACHED_REACH_EDGES];
		int numReachEdges = 0;
		bool reachEdgesOverflow = false;
		for ( reach = area->reach; reach; reach = reach->next ) {
			if ( ( reach->travelType & travelFlags ) && !( reach->travelType & TFL_INVALID ) ) {
				const int toArea = reach->toAreaNum;
				if ( toArea > 0 && toArea < numAreas && !( file->GetArea( toArea ).travelFlags & badTravelFlags ) ) {
					if ( numReachEdges < MAX_CACHED_REACH_EDGES ) {
						reachEdges[numReachEdges++] = reach->edgeNum;
					} else {
						reachEdgesOverflow = true;
					}
					if ( areasVisited[toArea] != visitToken &&
							bounds.IntersectsBounds( file->GetArea( toArea ).bounds ) ) {
						areaQueue[queueEnd++] = toArea;
						areasVisited[toArea] = visitToken;
					}
				}
			}
		}

		// Collect FACE_FLOOR faces once so the common 1-floor-face case skips O(faces^2) shared-edge scans.
		const int MAX_FLOOR_FACES = 32;
		const aasFace_t *floorFaces[MAX_FLOOR_FACES];
		int floorFaceNums[MAX_FLOOR_FACES];
		int numFloorFaces = 0;
		bool floorFacesOverflow = false;
		for ( i = 0; i < area->numFaces; i++ ) {
			face1Num = file->GetFaceIndex( area->firstFace + i );
			face1 = &file->GetFace( abs( face1Num ) );
			if ( !( face1->flags & FACE_FLOOR ) ) {
				continue;
			}
			if ( numFloorFaces < MAX_FLOOR_FACES ) {
				floorFaces[numFloorFaces] = face1;
				floorFaceNums[numFloorFaces] = face1Num;
				numFloorFaces++;
			} else {
				floorFacesOverflow = true;
			}
		}

		for ( i = 0; i < area->numFaces; i++ ) {
			face1Num = file->GetFaceIndex( area->firstFace + i );
			face1 = &file->GetFace( abs(face1Num) );

			if ( !(face1->flags & FACE_FLOOR ) ) {
				continue;
			}

			for ( j = 0; j < face1->numEdges; j++ ) {
				edge1Num = file->GetEdgeIndex( face1->firstEdge + j );
				// Flip edge orientation when the floor face is negatively indexed in this area
				// so obstacle wall quads always extrude outward into solid rather than into the room.
				if ( face1Num < 0 ) {
					edge1Num = -edge1Num;
				}
				absEdge1Num = abs( edge1Num );

				// test if the edge is shared by another floor face of this area
				bool sharedFloorEdge = false;
				if ( numFloorFaces > 1 || floorFacesOverflow ) {
					if ( !floorFacesOverflow ) {
						for ( k = 0; k < numFloorFaces; k++ ) {
							if ( floorFaceNums[k] == face1Num ) {
								continue;
							}
							face2 = floorFaces[k];
							for ( l = 0; l < face2->numEdges; l++ ) {
								edge2Num = abs( file->GetEdgeIndex( face2->firstEdge + l ) );
								if ( edge2Num == absEdge1Num ) {
									sharedFloorEdge = true;
									break;
								}
							}
							if ( sharedFloorEdge ) {
								break;
							}
						}
					} else {
						for ( k = 0; k < area->numFaces; k++ ) {
							if ( k == i ) {
								continue;
							}
							face2Num = file->GetFaceIndex( area->firstFace + k );
							face2 = &file->GetFace( abs(face2Num) );

							if ( !(face2->flags & FACE_FLOOR ) ) {
								continue;
							}

							for ( l = 0; l < face2->numEdges; l++ ) {
								edge2Num = abs( file->GetEdgeIndex( face2->firstEdge + l ) );
								if ( edge2Num == absEdge1Num ) {
									sharedFloorEdge = true;
									break;
								}
							}
							if ( sharedFloorEdge ) {
								break;
							}
						}
					}
				}
				if ( sharedFloorEdge ) {
					continue;
				}

				// test if the edge is used by a traversable reachability
				bool usedByReach = false;
				for ( k = 0; k < numReachEdges; k++ ) {
					if ( reachEdges[k] == absEdge1Num ) {
						usedByReach = true;
						break;
					}
				}
				if ( !usedByReach && reachEdgesOverflow ) {
					for ( reach = area->reach; reach; reach = reach->next ) {
						const int toArea = reach->toAreaNum;
						if ( ( reach->travelType & travelFlags ) && !( reach->travelType & TFL_INVALID ) &&
								toArea > 0 && toArea < numAreas &&
								!( file->GetArea( toArea ).travelFlags & badTravelFlags ) ) {
							if ( reach->edgeNum == absEdge1Num ) {
								usedByReach = true;
								break;
							}
						}
					}
				}
				if ( usedByReach ) {
					continue;
				}

				// test if the edge is already in the list
				for ( k = 0; k < numEdges; k++ ) {
					if ( edge1Num == edges[k] ) {
						break;
					}
				}
				if ( k < numEdges ) {
					continue;
				}

				// add the edge to the list
				edges[numEdges++] = edge1Num;
				if ( numEdges >= maxEdges ) {
					return numEdges;
				}
			}
		}
	}
	return numEdges;
}
