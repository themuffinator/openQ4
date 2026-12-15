
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "AAS_local.h"
#include "../Game_local.h"		// for print and error
#include "AI_Manager.h"

#define CACHETYPE_AREA				1
#define CACHETYPE_PORTAL			2

#define MAX_ROUTING_CACHE_MEMORY	(2*1024*1024)

#define LEDGE_TRAVELTIME_PANALTY	250

static ID_INLINE unsigned short SaturatingTravelTime( unsigned int travelTime ) {
	return ( travelTime > 0xFFFFu ) ? 0xFFFFu : (unsigned short)travelTime;
}

/*
============
idRoutingCache::idRoutingCache
============
*/
idRoutingCache::idRoutingCache( int size ) {
	areaNum = 0;
	cluster = 0;
	next = prev = NULL;
	time_next = time_prev = NULL;
	travelFlags = 0;
	startTravelTime = 0;
	type = 0;
	this->size = size;
	// Allocate travelTimes (2-byte aligned) and reachabilities (1-byte aligned)
	// in a single contiguous zeroed block to halve per-cache heap churn and improve locality.
	travelTimes = (unsigned short *) Mem_ClearedAlloc( size * ( sizeof( unsigned short ) + sizeof( byte ) ), MA_AAS );
	reachabilities = (byte *)( travelTimes + size );
}

/*
============
idRoutingCache::~idRoutingCache
============
*/
idRoutingCache::~idRoutingCache( void ) {
	Mem_Free( travelTimes );
	travelTimes = NULL;
	reachabilities = NULL;
}

/*
============
idRoutingCache::Size
============
*/
int idRoutingCache::Size( void ) const {
	return sizeof( idRoutingCache ) + size * sizeof( reachabilities[0] ) + size * sizeof( travelTimes[0] );
}

/*
============
idAASLocal::AreaTravelTime
============
*/
unsigned short idAASLocal::AreaTravelTime( int areaNum, const idVec3 &start, const idVec3 &end ) const {
	float dist;

	dist = ( end - start ).Length();

	const aasArea_t &area = file->GetArea( areaNum );
	if ( ( area.flags & AREA_CROUCH ) || ( area.travelFlags & TFL_CROUCH ) ) {
		dist *= 100.0f / 100.0f;
	} else if ( area.travelFlags & TFL_WATER ) {
		dist *= 100.0f / 150.0f;
	} else {
		dist *= 100.0f / 300.0f;
	}
	if ( dist < 1.0f ) {
		return 1;
	}
	if ( dist >= 65535.0f ) {
		return 0xFFFFu;
	}
	return (unsigned short) idMath::FtoiFast( dist );
}

/*
============
idAASLocal::CalculateAreaTravelTimes
============
*/
void idAASLocal::CalculateAreaTravelTimes(void) {
	int n, i, j, numReach, numRevReach, t, maxt;
	byte *bytePtr;
	idReachability *reach, *rev_reach;

	// get total memory for all area travel times and build O(1) reachability lookup table
	const int numAreas = file->GetNumAreas();
	int totalReaches = 0;
	numAreaTravelTimes = 0;
	areaReachOffset = (int *) Mem_ClearedAlloc( numAreas * sizeof( int ), MA_AAS );
	// A count can be MAX_REACH_PER_AREA (256), which does not fit in a byte
	areaReachCount = (unsigned short *) Mem_ClearedAlloc( numAreas * sizeof( unsigned short ), MA_AAS );

	for ( n = 0; n < numAreas; n++ ) {
		areaReachOffset[n] = totalReaches;
		numReach = 0;
		for ( reach = file->GetArea( n ).reach; reach; reach = reach->next ) {
			numReach++;
		}
		if ( numReach > MAX_REACH_PER_AREA ) {
			gameLocal.Error( "i >= MAX_REACH_PER_AREA on area %d at %g,%g,%g", n, file->GetArea( n ).center.x, file->GetArea( n ).center.y, file->GetArea( n ).center.z );
		}
		areaReachCount[n] = (unsigned short)numReach;
		totalReaches += numReach;

		if ( !(file->GetArea( n ).flags & (AREA_REACHABLE_WALK|AREA_REACHABLE_FLY)) ) {
			continue;
		}

		numRevReach = 0;
		for ( rev_reach = file->GetArea( n ).rev_reach; rev_reach; rev_reach = rev_reach->rev_next ) {
			numRevReach++;
		}
		numAreaTravelTimes += numReach * numRevReach;
	}
	areaReachTable = ( totalReaches > 0 ) ? (idReachability **) Mem_ClearedAlloc( totalReaches * sizeof( idReachability * ), MA_AAS ) : NULL;
//RAVEN BEGIN
//amccarthy: Added memory allocation tag
	areaTravelTimes = (unsigned short *) Mem_Alloc( numAreaTravelTimes * sizeof( unsigned short ),MA_AAS );
//RAVEN END
	bytePtr = (byte *) areaTravelTimes;

	for ( n = 0; n < numAreas; n++ ) {
		const int reachBase = areaReachOffset[n];
		for ( i = 0, reach = file->GetArea( n ).reach; reach; reach = reach->next, i++ ) {
			if ( areaReachTable ) {
				areaReachTable[reachBase + i] = reach;
			}
		}

		if ( !(file->GetArea( n ).flags & (AREA_REACHABLE_WALK|AREA_REACHABLE_FLY)) ) {
			continue;
		}

		// for each reachability that starts in this area calculate the travel time
		// towards all the reachabilities that lead towards this area
		for ( maxt = i = 0, reach = file->GetArea( n ).reach; reach; reach = reach->next, i++ ) {
			assert( i < MAX_REACH_PER_AREA );
			if ( i >= MAX_REACH_PER_AREA ) {
// RAVEN BEGIN
// bdube: better error message
				gameLocal.Error( "i >= MAX_REACH_PER_AREA on area %d at %g,%g,%g", n, file->GetArea( n ).center.x, file->GetArea( n ).center.y, file->GetArea( n ).center.z );
// RAVEN END
			}
			reach->number = i;
			reach->disableCount = 0;
			reach->areaTravelTimes = (unsigned short *) bytePtr;
			for ( j = 0, rev_reach = file->GetArea( n ).rev_reach; rev_reach; rev_reach = rev_reach->rev_next, j++ ) {
				t = AreaTravelTime( n, reach->start, rev_reach->end );
				reach->areaTravelTimes[j] = t;
				if ( t > maxt ) {
					maxt = t;
				}
			}
			bytePtr += j * sizeof( unsigned short );
		}

		// if this area is a portal
		if ( file->GetArea( n ).cluster < 0 ) {
			// set the maximum travel time through this portal
			file->SetPortalMaxTravelTime( -file->GetArea( n ).cluster, maxt );
		}
	}

	assert( bytePtr >= (byte *) areaTravelTimes );
	assert( (uintptr_t) ( bytePtr - (byte *) areaTravelTimes ) <= numAreaTravelTimes * sizeof( unsigned short ) );
}

/*
============
idAASLocal::DeleteAreaTravelTimes
============
*/
void idAASLocal::DeleteAreaTravelTimes( void ) {
	Mem_Free( areaTravelTimes );
	areaTravelTimes = NULL;
	numAreaTravelTimes = 0;
	Mem_Free( areaReachTable );
	areaReachTable = NULL;
	Mem_Free( areaReachOffset );
	areaReachOffset = NULL;
	Mem_Free( areaReachCount );
	areaReachCount = NULL;
}

/*
============
idAASLocal::SetupRoutingCache
============
*/
void idAASLocal::SetupRoutingCache( void ) {
	int i;
	byte *bytePtr;

	areaCacheIndexSize = 0;
	for ( i = 0; i < file->GetNumClusters(); i++ ) {
		areaCacheIndexSize += file->GetCluster( i ).numReachableAreas;
	}
//RAVEN BEGIN
//amccarthy: Added memory allocation tag
	areaCacheIndex = (idRoutingCache ***) Mem_ClearedAlloc( file->GetNumClusters() * sizeof( idRoutingCache ** ) +
													areaCacheIndexSize * sizeof( idRoutingCache *), MA_AAS );
//RAVEN END
	bytePtr = ((byte *)areaCacheIndex) + file->GetNumClusters() * sizeof( idRoutingCache ** );
	for ( i = 0; i < file->GetNumClusters(); i++ ) {
		areaCacheIndex[i] = ( idRoutingCache ** ) bytePtr;
		bytePtr += file->GetCluster( i ).numReachableAreas * sizeof( idRoutingCache * );
	}

	portalCacheIndexSize = file->GetNumAreas();
//RAVEN BEGIN
//amccarthy: Added memory allocation tag
	portalCacheIndex = (idRoutingCache **) Mem_ClearedAlloc( portalCacheIndexSize * sizeof( idRoutingCache * ), MA_AAS );

	areaUpdate = (idRoutingUpdate *) Mem_ClearedAlloc( file->GetNumAreas() * sizeof( idRoutingUpdate ),MA_AAS );
	portalUpdate = (idRoutingUpdate *) Mem_ClearedAlloc( (file->GetNumPortals()+1) * sizeof( idRoutingUpdate ),MA_AAS );

	goalAreaTravelTimes = (unsigned short *) Mem_ClearedAlloc( file->GetNumAreas() * sizeof( unsigned short ),MA_AAS );
//RAVEN END

	cacheListStart = cacheListEnd = NULL;
	totalCacheMemory = 0;
	numPortalCaches = 0;
}

/*
============
idAASLocal::DeleteClusterCache
============
*/
void idAASLocal::DeleteClusterCache( int clusterNum ) {
	int i;
	idRoutingCache *cache;

// RAVEN BEGIN
// rjohnson: init these variables for proper shutdown during init of aas
	if ( !areaCacheIndex ) {
		return;
	}
// RAVEN END

	for ( i = 0; i < file->GetCluster( clusterNum ).numReachableAreas; i++ ) {
		for ( cache = areaCacheIndex[clusterNum][i]; cache; cache = areaCacheIndex[clusterNum][i] ) {
			areaCacheIndex[clusterNum][i] = cache->next;
			UnlinkCache( cache );
			delete cache;
		}
	}
}

/*
============
idAASLocal::DeletePortalCache
============
*/
void idAASLocal::DeletePortalCache( void ) {
	int i;
	idRoutingCache *cache;

// RAVEN BEGIN
// rjohnson: init these variables for proper shutdown during init of aas
	if ( !portalCacheIndex || numPortalCaches <= 0 ) {
		return;
	}
// RAVEN END

	for ( i = 0; i < file->GetNumAreas() && numPortalCaches > 0; i++ ) {
		for ( cache = portalCacheIndex[i]; cache; cache = portalCacheIndex[i] ) {
			portalCacheIndex[i] = cache->next;
			UnlinkCache( cache );
			delete cache;
			if ( numPortalCaches > 0 ) {
				numPortalCaches--;
			}
		}
	}
	numPortalCaches = 0;
}

/*
============
idAASLocal::ShutdownRoutingCache
============
*/
void idAASLocal::ShutdownRoutingCache( void ) {
	int i;

	for ( i = 0; i < file->GetNumClusters(); i++ ) {
		DeleteClusterCache( i );
	}

	DeletePortalCache();

	Mem_Free( areaCacheIndex );
	areaCacheIndex = NULL;
	areaCacheIndexSize = 0;
	Mem_Free( portalCacheIndex );
	portalCacheIndex = NULL;
	portalCacheIndexSize = 0;
// RAVEN BEGIN
// rjohnson: init these variables for proper shutdown during init of aas
	if ( areaUpdate ) {
		Mem_Free( areaUpdate );
		areaUpdate = NULL;
	}
	if ( portalUpdate ) {
		Mem_Free( portalUpdate );
		portalUpdate = NULL;
	}
	if ( goalAreaTravelTimes ) {
		Mem_Free( goalAreaTravelTimes );
		goalAreaTravelTimes = NULL;
	}
// RAVEN END

	cacheListStart = cacheListEnd = NULL;
	totalCacheMemory = 0;
	numPortalCaches = 0;
}

/*
============
idAASLocal::SetupRouting
============
*/
bool idAASLocal::SetupRouting( void ) {
// RAVEN BEGIN
// rjohnson: init these variables for proper shutdown during init of aas
	areaCacheIndex = NULL;
	portalCacheIndex = NULL;
	areaUpdate = NULL;
	portalUpdate = NULL;
	goalAreaTravelTimes = NULL;
	areaTravelTimes = NULL;
	numAreaTravelTimes = 0;
	areaReachTable = NULL;
	areaReachOffset = NULL;
	areaReachCount = NULL;
	numPortalCaches = 0;
// RAVEN END

	CalculateAreaTravelTimes();
	SetupRoutingCache();
	return true;
}

/*
============
idAASLocal::ShutdownRouting
============
*/
void idAASLocal::ShutdownRouting( void ) {
	DeleteAreaTravelTimes();
	ShutdownRoutingCache();
}

/*
============
idAASLocal::RoutingStats
============
*/
void idAASLocal::RoutingStats( void ) const {
	idRoutingCache *cache;
	int numAreaCache, numPortalCache;
	int totalAreaCacheMemory, totalPortalCacheMemory;

	numAreaCache = numPortalCache = 0;
	totalAreaCacheMemory = totalPortalCacheMemory = 0;
	for ( cache = cacheListStart; cache; cache = cache->time_next ) {
		if ( cache->type == CACHETYPE_AREA ) {
			numAreaCache++;
			totalAreaCacheMemory += sizeof( idRoutingCache ) + cache->size * (sizeof( unsigned short ) + sizeof( byte ));
		} else {
			numPortalCache++;
			totalPortalCacheMemory += sizeof( idRoutingCache ) + cache->size * (sizeof( unsigned short ) + sizeof( byte ));
		}
	}

	gameLocal.Printf( "%6d area cache (%d KB)\n", numAreaCache, totalAreaCacheMemory >> 10 );
	gameLocal.Printf( "%6d portal cache (%d KB)\n", numPortalCache, totalPortalCacheMemory >> 10 );
	gameLocal.Printf( "%6d total cache (%d KB)\n", numAreaCache + numPortalCache, totalCacheMemory >> 10 );
	gameLocal.Printf( "%6d area travel times (%zu KB)\n", numAreaTravelTimes, ( numAreaTravelTimes * sizeof( unsigned short ) ) >> 10 );
	gameLocal.Printf( "%6d area cache entries (%zu KB)\n", areaCacheIndexSize, ( areaCacheIndexSize * sizeof( idRoutingCache * ) ) >> 10 );
	gameLocal.Printf( "%6d portal cache entries (%zu KB)\n", portalCacheIndexSize, ( portalCacheIndexSize * sizeof( idRoutingCache * ) ) >> 10 );
}

/*
============
idAASLocal::RemoveRoutingCacheUsingArea
============
*/
void idAASLocal::RemoveRoutingCacheUsingArea( int areaNum ) {
	int clusterNum;

	clusterNum = file->GetArea( areaNum ).cluster;
	if ( clusterNum > 0 ) {
		// remove all the cache in the cluster the area is in
		DeleteClusterCache( clusterNum );
	}
	else if ( clusterNum < 0 ) {
		// if this is a portal remove all cache in both the front and back cluster
		DeleteClusterCache( file->GetPortal( -clusterNum ).clusters[0] );
		DeleteClusterCache( file->GetPortal( -clusterNum ).clusters[1] );
	}
	DeletePortalCache();
	aiManager.BumpAASStateGeneration();
}

/*
============
idAASLocal::DisableArea
============
*/
void idAASLocal::DisableArea( int areaNum ) {
	assert( areaNum > 0 && areaNum < file->GetNumAreas() );

	if ( file->GetArea( areaNum ).travelFlags & TFL_INVALID ) {
		return;
	}

	file->SetAreaTravelFlag( areaNum, TFL_INVALID );

	RemoveRoutingCacheUsingArea( areaNum );
}

/*
============
idAASLocal::EnableArea
============
*/
void idAASLocal::EnableArea( int areaNum ) {
	assert( areaNum > 0 && areaNum < file->GetNumAreas() );

	if ( !( file->GetArea( areaNum ).travelFlags & TFL_INVALID ) ) {
		return;
	}

	file->RemoveAreaTravelFlag( areaNum, TFL_INVALID );

	RemoveRoutingCacheUsingArea( areaNum );
}

/*
============
idAASLocal::SetAreaState_r
============
*/
bool idAASLocal::SetAreaState_r( int nodeNum, const idBounds &bounds, const int areaContents, bool disabled ) {
	int res;
	const aasNode_t *node;
	bool foundClusterPortal = false;

	while( nodeNum != 0 ) {
		if ( nodeNum < 0 ) {
			// if this area is a cluster portal
			if ( file->GetArea( -nodeNum ).contents & areaContents ) {
				if ( disabled ) {
					DisableArea( -nodeNum );
				} else {
					EnableArea( -nodeNum );
				}
				foundClusterPortal |= true;
			}
			break;
		}
		node = &file->GetNode( nodeNum );
		res = bounds.PlaneSide( file->GetPlane( node->planeNum ) );
		if ( res == PLANESIDE_BACK ) {
			nodeNum = node->children[1];
		}
		else if ( res == PLANESIDE_FRONT ) {
			nodeNum = node->children[0];
		}
		else {
			foundClusterPortal |= SetAreaState_r( node->children[1], bounds, areaContents, disabled );
			nodeNum = node->children[0];
		}
	}

	return foundClusterPortal;
}

/*
============
idAASLocal::SetAreaState
============
*/
bool idAASLocal::SetAreaState( const idBounds &bounds, const int areaContents, bool disabled ) {
	idBounds expBounds;

	if ( !file ) {
		return false;
	}

	expBounds[0] = bounds[0] - file->GetSettings().boundingBoxes[0][1];
	expBounds[1] = bounds[1] - file->GetSettings().boundingBoxes[0][0];

	// find all areas within or touching the bounds with the given contents and disable/enable them for routing
	return SetAreaState_r( 1, expBounds, areaContents, disabled );
}

/*
============
idAASLocal::GetBoundsAreas_r
============
*/
void idAASLocal::GetBoundsAreas_r( int nodeNum, const idBounds &bounds, idList<int> &areas ) const {
	int res;
	const aasNode_t *node;

	while( nodeNum != 0 ) {
		if ( nodeNum < 0 ) {
			areas.AddUnique( -nodeNum );
			break;
		}
		node = &file->GetNode( nodeNum );
		res = bounds.PlaneSide( file->GetPlane( node->planeNum ) );
		if ( res == PLANESIDE_BACK ) {
			nodeNum = node->children[1];
		}
		else if ( res == PLANESIDE_FRONT ) {
			nodeNum = node->children[0];
		}
		else {
			GetBoundsAreas_r( node->children[1], bounds, areas );
			nodeNum = node->children[0];
		}
	}
}

/*
============
idAASLocal::SetObstacleState
============
*/
void idAASLocal::SetObstacleState( const idRoutingObstacle *obstacle, bool enable ) {
	int i;
	const aasArea_t *area;
	idReachability *reach, *rev_reach;
	bool inside;

	if ( !obstacle ) {
		return;
	}

	for ( i = 0; i < obstacle->areas.Num(); i++ ) {

		RemoveRoutingCacheUsingArea( obstacle->areas[i] );

		area = &file->GetArea( obstacle->areas[i] );

		for ( rev_reach = area->rev_reach; rev_reach; rev_reach = rev_reach->rev_next ) {

			inside = false;

			if ( obstacle->bounds.ContainsPoint( rev_reach->end ) ) {
				inside = true;
			}
			else {
				for ( reach = area->reach; reach; reach = reach->next ) {
					if ( obstacle->bounds.LineIntersection( rev_reach->end, reach->start ) ) {
						inside = true;
						break;
					}
				}
			}

			if ( inside ) {
				if ( enable ) {
					if ( rev_reach->disableCount > 0 ) {
						rev_reach->disableCount--;
						if ( rev_reach->disableCount == 0 ) {
							rev_reach->travelType &= ~TFL_INVALID;
						}
					} else if ( rev_reach->travelType & TFL_INVALID ) {
						rev_reach->travelType &= ~TFL_INVALID;
					}
				}
				else {
					rev_reach->travelType |= TFL_INVALID;
					if ( rev_reach->disableCount < 255 ) {
						rev_reach->disableCount++;
					}
				}
				RemoveRoutingCacheUsingArea( rev_reach->fromAreaNum );
			}
		}
	}
}

// RAVEN BEGIN
// cdr: Alternate Routes Bug

/*
============
idAASLocal::SetReachabilityState
============
*/
void idAASLocal::SetReachabilityState( idReachability* reach, bool enable ) {
	if ( !file || !reach ) {
		return;
	}
	if ( enable ) {
		if ( reach->disableCount > 0 ) {
			reach->disableCount--;
			if ( reach->disableCount == 0 ) {
				reach->travelType &= ~TFL_INVALID;
				RemoveRoutingCacheUsingArea( reach->fromAreaNum );
			}
		} else if ( reach->travelType & TFL_INVALID ) {
			reach->travelType &= ~TFL_INVALID;
			RemoveRoutingCacheUsingArea( reach->fromAreaNum );
		}
	} else {
		const bool wasValid = ( ( reach->travelType & TFL_INVALID ) == 0 );
		reach->travelType |= TFL_INVALID;
		if ( reach->disableCount < 255 ) {
			reach->disableCount++;
		}
		if ( wasValid ) {
			RemoveRoutingCacheUsingArea( reach->fromAreaNum );
		}
	}
}
// RAVEN END


/*
============
idAASLocal::AddObstacle
============
*/
aasHandle_t idAASLocal::AddObstacle( const idBounds &bounds ) {
	idRoutingObstacle *obstacle;

	if ( !file ) {
		return -1;
	}

	obstacle = new idRoutingObstacle;
	obstacle->bounds[0] = bounds[0] - file->GetSettings().boundingBoxes[0][1];
	obstacle->bounds[1] = bounds[1] - file->GetSettings().boundingBoxes[0][0];
	GetBoundsAreas_r( 1, obstacle->bounds, obstacle->areas );
	SetObstacleState( obstacle, false );

	for ( int i = 0; i < obstacleList.Num(); i++ ) {
		if ( obstacleList[i] == NULL ) {
			obstacleList[i] = obstacle;
			return i;
		}
	}
	obstacleList.Append( obstacle );
	return obstacleList.Num() - 1;
}

/*
============
idAASLocal::RemoveObstacle
============
*/
void idAASLocal::RemoveObstacle( const aasHandle_t handle ) {
	if ( !file ) {
		return;
	}
	if ( ( handle >= 0 ) && ( handle < obstacleList.Num() ) && obstacleList[handle] != NULL ) {
		SetObstacleState( obstacleList[handle], true );

		delete obstacleList[handle];
		obstacleList[handle] = NULL;
	}
}

/*
============
idAASLocal::RemoveAllObstacles
============
*/
void idAASLocal::RemoveAllObstacles( void ) {
	int i;

	if ( !file ) {
		return;
	}

	for ( i = 0; i < obstacleList.Num(); i++ ) {
		if ( obstacleList[i] != NULL ) {
			SetObstacleState( obstacleList[i], true );
			delete obstacleList[i];
		}
	}
	obstacleList.Clear();
}

/*
============
idAASLocal::LinkCache

  link the cache in the cache list sorted from oldest to newest cache
============
*/
void idAASLocal::LinkCache( idRoutingCache *cache ) const {

	// if the cache is already linked
	if ( cache->time_next || cache->time_prev || cacheListStart == cache ) {
		UnlinkCache( cache );
	}

	totalCacheMemory += cache->Size();

	// add cache to the end of the list
	cache->time_next = NULL;
	cache->time_prev = cacheListEnd;
	if ( cacheListEnd ) {
		cacheListEnd->time_next = cache;
	}
	cacheListEnd = cache;
	if ( !cacheListStart ) {
		cacheListStart = cache;
	}
}

/*
============
idAASLocal::UnlinkCache
============
*/
void idAASLocal::UnlinkCache( idRoutingCache *cache ) const {

	totalCacheMemory -= cache->Size();

	// unlink the cache
	if ( cache->time_next ) {
		cache->time_next->time_prev = cache->time_prev;
	} else {
		cacheListEnd = cache->time_prev;
	}
	if ( cache->time_prev ) {
		cache->time_prev->time_next = cache->time_next;
	} else {
		cacheListStart = cache->time_next;
	}
	cache->time_next = cache->time_prev = NULL;
}

/*
============
idAASLocal::DeleteOldestCache
============
*/
void idAASLocal::DeleteOldestCache( void ) const {
	idRoutingCache *cache;

	assert( cacheListStart );

	// unlink the oldest cache
	cache = cacheListStart;
	UnlinkCache( cache );

	// unlink the oldest cache from the area or portal cache index
	if ( cache->next ) {
		cache->next->prev = cache->prev;
	}
	if ( cache->prev ) {
		cache->prev->next = cache->next;
	}
	else if ( cache->type == CACHETYPE_AREA ) {
		areaCacheIndex[cache->cluster][ClusterAreaNum( cache->cluster, cache->areaNum )] = cache->next;
	}
	else if ( cache->type == CACHETYPE_PORTAL ) {
		portalCacheIndex[cache->areaNum] = cache->next;
	}

	if ( cache->type == CACHETYPE_PORTAL && numPortalCaches > 0 ) {
		numPortalCaches--;
	}

	delete cache;
}

/*
============
idAASLocal::GetAreaReachability
============
*/
idReachability *idAASLocal::GetAreaReachability( int areaNum, int reachabilityNum ) const {
	if ( areaReachTable && areaNum >= 0 && areaNum < file->GetNumAreas() ) {
		if ( reachabilityNum >= 0 && reachabilityNum < areaReachCount[areaNum] ) {
			return areaReachTable[areaReachOffset[areaNum] + reachabilityNum];
		}
		return NULL;
	}
	idReachability *reach;

	for ( reach = file->GetArea( areaNum ).reach; reach; reach = reach->next ) {
		if ( --reachabilityNum < 0 ) {
			return reach;
		}
	}
	return NULL;
}

/*
============
idAASLocal::ClusterAreaNum
============
*/
ID_INLINE int idAASLocal::ClusterAreaNum( int clusterNum, int areaNum ) const {
	const int areaCluster = file->GetArea( areaNum ).cluster;
	if ( areaCluster > 0 ) {
		return ( areaCluster == clusterNum ) ? file->GetArea( areaNum ).clusterAreaNum : -1;
	}
	if ( areaCluster < 0 ) {
		const aasPortal_t &portal = file->GetPortal( -areaCluster );
		if ( portal.clusters[0] == clusterNum ) {
			return portal.clusterAreaNum[0];
		}
		if ( portal.clusters[1] == clusterNum ) {
			return portal.clusterAreaNum[1];
		}
	}
	return -1;
}

/*
============
idAASLocal::UpdateAreaRoutingCache
============
*/
void idAASLocal::UpdateAreaRoutingCache( idRoutingCache *areaCache ) const {
	int i, nextAreaNum, cluster, badTravelFlags, clusterAreaNum, numReachableAreas;
	unsigned short t;
	idRoutingUpdate *updateListStart, *updateListEnd, *curUpdate, *nextUpdate;
	idReachability *reach;
	const aasArea_t *nextArea;

	// number of reachability areas within this cluster
	numReachableAreas = file->GetCluster( areaCache->cluster ).numReachableAreas;

	// number of the start area within the cluster
	clusterAreaNum = ClusterAreaNum( areaCache->cluster, areaCache->areaNum );
	if ( clusterAreaNum < 0 || clusterAreaNum >= numReachableAreas ) {
		return;
	}

	areaCache->travelTimes[clusterAreaNum] = areaCache->startTravelTime;
	badTravelFlags = ~areaCache->travelFlags;

	// initialize first update
	curUpdate = &areaUpdate[clusterAreaNum];
	curUpdate->areaNum = areaCache->areaNum;
	curUpdate->areaTravelTimes = NULL;
	curUpdate->tmpTravelTime = areaCache->startTravelTime;
	curUpdate->next = NULL;
	curUpdate->prev = NULL;
	updateListStart = curUpdate;
	updateListEnd = curUpdate;

	// while there are updates in the list
	while( updateListStart ) {

		curUpdate = updateListStart;
		if ( curUpdate->next ) {
			curUpdate->next->prev = NULL;
		}
		else {
			updateListEnd = NULL;
		}
		updateListStart = curUpdate->next;

		curUpdate->isInList = false;

		for ( i = 0, reach = file->GetArea( curUpdate->areaNum ).rev_reach; reach; reach = reach->rev_next, i++ ) {

			// if the reachability uses an undesired travel type
			if ( reach->travelType & badTravelFlags ) {
				continue;
			}

			// next area the reversed reachability leads to
			nextAreaNum = reach->fromAreaNum;
			nextArea = &file->GetArea( nextAreaNum );

			// if traveling through the next area requires an undesired travel flag
			if ( nextArea->travelFlags & badTravelFlags ) {
				continue;
			}

			// get the cluster number of the area
			cluster = nextArea->cluster;
			// don't leave the cluster, however do flood into cluster portals
			if ( cluster > 0 && cluster != areaCache->cluster ) {
				continue;
			}

			// get the number of the area in the cluster
			clusterAreaNum = ClusterAreaNum( areaCache->cluster, nextAreaNum );
			if ( clusterAreaNum < 0 || clusterAreaNum >= numReachableAreas ) {
				continue;	// should never happen
			}

			assert( clusterAreaNum < areaCache->size );

			// time already travelled plus the traveltime through the current area
			// plus the travel time of the reachability towards the next area
			const unsigned short areaTime = curUpdate->areaTravelTimes ? curUpdate->areaTravelTimes[i] : 0;
			t = SaturatingTravelTime( (unsigned int)curUpdate->tmpTravelTime + (unsigned int)areaTime + (unsigned int)reach->travelTime );

			if ( !areaCache->travelTimes[clusterAreaNum] || t < areaCache->travelTimes[clusterAreaNum] ) {

				areaCache->travelTimes[clusterAreaNum] = t;
				areaCache->reachabilities[clusterAreaNum] = reach->number; // reversed reachability used to get into this area
				nextUpdate = &areaUpdate[clusterAreaNum];
				nextUpdate->areaNum = nextAreaNum;
				nextUpdate->tmpTravelTime = t;
				nextUpdate->areaTravelTimes = reach->areaTravelTimes;

				// if we are not allowed to fly
				if ( badTravelFlags & TFL_FLY ) {
					// avoid areas near ledges
					if ( file->GetArea( nextAreaNum ).flags & AREA_LEDGE ) {
						nextUpdate->tmpTravelTime = SaturatingTravelTime( (unsigned int)nextUpdate->tmpTravelTime + LEDGE_TRAVELTIME_PANALTY );
					}
				}

				if ( !nextUpdate->isInList ) {
					nextUpdate->next = NULL;
					nextUpdate->prev = updateListEnd;
					if ( updateListEnd ) {
						updateListEnd->next = nextUpdate;
					}
					else {
						updateListStart = nextUpdate;
					}
					updateListEnd = nextUpdate;
					nextUpdate->isInList = true;
				}
			}
		}
	}
}

/*
============
idAASLocal::GetAreaRoutingCache
============
*/
idRoutingCache *idAASLocal::GetAreaRoutingCache( int clusterNum, int areaNum, int travelFlags ) const {
	int clusterAreaNum;
	idRoutingCache *cache, *clusterCache;

	if ( clusterNum <= 0 || clusterNum >= file->GetNumClusters() ) {
		return NULL;
	}

	// number of the area in the cluster
	clusterAreaNum = ClusterAreaNum( clusterNum, areaNum );
	if ( clusterAreaNum < 0 || clusterAreaNum >= file->GetCluster( clusterNum ).numReachableAreas ) {
		return NULL;
	}
	// pointer to the cache for the area in the cluster
	clusterCache = areaCacheIndex[clusterNum][clusterAreaNum];
	// check if cache without undesired travel flags already exists
	for ( cache = clusterCache; cache; cache = cache->next ) {
		if ( cache->travelFlags == travelFlags ) {
			break;
		}
	}
	// if no cache found
	if ( !cache ) {
		cache = new idRoutingCache( file->GetCluster( clusterNum ).numReachableAreas );
		cache->type = CACHETYPE_AREA;
		cache->cluster = clusterNum;
		cache->areaNum = areaNum;
		cache->startTravelTime = 1;
		cache->travelFlags = travelFlags;
		cache->prev = NULL;
		cache->next = clusterCache;
		if ( clusterCache ) {
			clusterCache->prev = cache;
		}
		areaCacheIndex[clusterNum][clusterAreaNum] = cache;
		UpdateAreaRoutingCache( cache );
	}
	LinkCache( cache );
	return cache;
}

/*
============
idAASLocal::UpdatePortalRoutingCache
============
*/
void idAASLocal::UpdatePortalRoutingCache( idRoutingCache *portalCache ) const {
	int i, portalNum, clusterAreaNum;
	unsigned short t;
	const aasPortal_t *portal;
	const aasCluster_t *cluster;
	idRoutingCache *cache;
	idRoutingUpdate *updateListStart, *updateListEnd, *curUpdate, *nextUpdate;

	curUpdate = &portalUpdate[ file->GetNumPortals() ];
	curUpdate->cluster = portalCache->cluster;
	curUpdate->areaNum = portalCache->areaNum;
	curUpdate->tmpTravelTime = portalCache->startTravelTime;

	//put the area to start with in the current read list
	curUpdate->next = NULL;
	curUpdate->prev = NULL;
	updateListStart = curUpdate;
	updateListEnd = curUpdate;

	// while there are updates in the current list
	while( updateListStart ) {

		curUpdate = updateListStart;
		// remove the current update from the list
		if ( curUpdate->next ) {
			curUpdate->next->prev = NULL;
		}
		else {
			updateListEnd = NULL;
		}
		updateListStart = curUpdate->next;
		// current update is removed from the list
		curUpdate->isInList = false;

		if ( curUpdate->cluster <= 0 || curUpdate->cluster >= file->GetNumClusters() ) {
			continue;
		}

		cluster = &file->GetCluster( curUpdate->cluster );
		cache = GetAreaRoutingCache( curUpdate->cluster, curUpdate->areaNum, portalCache->travelFlags );
		if ( !cache ) {
			continue;
		}

		// take all portals of the cluster
		for ( i = 0; i < cluster->numPortals; i++ ) {
			portalNum = file->GetPortalIndex( cluster->firstPortal + i );
			assert( portalNum < portalCache->size );
			portal = &file->GetPortal( portalNum );

			clusterAreaNum = ClusterAreaNum( curUpdate->cluster, portal->areaNum );
			if ( clusterAreaNum < 0 || clusterAreaNum >= cluster->numReachableAreas ) {
				continue;
			}

			t = cache->travelTimes[clusterAreaNum];
			if ( t == 0 ) {
				continue;
			}
			t = SaturatingTravelTime( (unsigned int)t + (unsigned int)curUpdate->tmpTravelTime );

			if ( !portalCache->travelTimes[portalNum] || t < portalCache->travelTimes[portalNum] ) {

				portalCache->travelTimes[portalNum] = t;
				portalCache->reachabilities[portalNum] = cache->reachabilities[clusterAreaNum];
				nextUpdate = &portalUpdate[portalNum];
				if ( portal->clusters[0] == curUpdate->cluster ) {
					nextUpdate->cluster = portal->clusters[1];
				}
				else {
					nextUpdate->cluster = portal->clusters[0];
				}
				nextUpdate->areaNum = portal->areaNum;
				// add travel time through the actual portal area for the next update
				nextUpdate->tmpTravelTime = SaturatingTravelTime( (unsigned int)t + (unsigned int)portal->maxAreaTravelTime );

				if ( !nextUpdate->isInList ) {

					nextUpdate->next = NULL;
					nextUpdate->prev = updateListEnd;
					if ( updateListEnd ) {
						updateListEnd->next = nextUpdate;
					}
					else {
						updateListStart = nextUpdate;
					}
					updateListEnd = nextUpdate;
					nextUpdate->isInList = true;
				}
			}
		}
	}
}

/*
============
idAASLocal::GetPortalRoutingCache
============
*/
idRoutingCache *idAASLocal::GetPortalRoutingCache( int clusterNum, int areaNum, int travelFlags ) const {
	idRoutingCache *cache;

	// check if cache without undesired travel flags already exists
	for ( cache = portalCacheIndex[areaNum]; cache; cache = cache->next ) {
		if ( cache->travelFlags == travelFlags ) {
			break;
		}
	}
	// if no cache found
	if ( !cache ) {
		cache = new idRoutingCache( file->GetNumPortals() );
		cache->type = CACHETYPE_PORTAL;
		cache->cluster = clusterNum;
		cache->areaNum = areaNum;
		cache->startTravelTime = 1;
		cache->travelFlags = travelFlags;
		cache->prev = NULL;
		cache->next = portalCacheIndex[areaNum];
		if ( portalCacheIndex[areaNum] ) {
			portalCacheIndex[areaNum]->prev = cache;
		}
		portalCacheIndex[areaNum] = cache;
		numPortalCaches++;
		UpdatePortalRoutingCache( cache );
	}
	LinkCache( cache );
	return cache;
}

/*
============
idAASLocal::RouteToGoalArea
============
*/
bool idAASLocal::RouteToGoalArea( int areaNum, const idVec3 origin, int goalAreaNum, int travelFlags, int &travelTime, idReachability **reach ) const {
	int clusterNum, goalClusterNum, portalNum, i, clusterAreaNum;
	unsigned short int t, bestTime;
	const aasPortal_t *portal;
	const aasCluster_t *cluster;
	idRoutingCache *areaCache, *portalCache, *clusterCache;
	idReachability *bestReach, *r, *nextr;

	travelTime = 0;
	*reach = NULL;

	if ( !file ) {
		return false;
	}

	if ( areaNum == goalAreaNum ) {
		return true;
	}

	if ( areaNum <= 0 || areaNum >= file->GetNumAreas() ) {
// RAVEN BEGIN
// bgeisler:
//		gameLocal.Printf( "RouteToGoalArea: areaNum %d out of range\n", areaNum );
// RAVEN END
		return false;
	}
	if ( goalAreaNum <= 0 || goalAreaNum >= file->GetNumAreas() ) {
// RAVEN BEGIN
// bgeisler:
//		gameLocal.Printf( "RouteToGoalArea: goalAreaNum %d out of range\n", goalAreaNum );
// RAVEN END
		return false;
	}

	while( totalCacheMemory > MAX_ROUTING_CACHE_MEMORY ) {
		DeleteOldestCache();
	}

	clusterNum = file->GetArea( areaNum ).cluster;
	goalClusterNum = file->GetArea( goalAreaNum ).cluster;

	// if the source area is a cluster portal, read directly from the portal cache
	if ( clusterNum < 0 ) {
		// if the goal area is a portal
		if ( goalClusterNum < 0 ) {
			// just assume the goal area is part of the front cluster
			portal = &file->GetPortal( -goalClusterNum );
			goalClusterNum = portal->clusters[0] > 0 ? portal->clusters[0] : portal->clusters[1];
		}
		if ( goalClusterNum <= 0 ) {
			return false;
		}
		// get the portal routing cache
		portalCache = GetPortalRoutingCache( goalClusterNum, goalAreaNum, travelFlags );
		if ( !portalCache->travelTimes[-clusterNum] ) {
			return false;
		}
		*reach = GetAreaReachability( areaNum, portalCache->reachabilities[-clusterNum] );
		if ( !*reach ) {
			return false;
		}
		travelTime = portalCache->travelTimes[-clusterNum] + AreaTravelTime( areaNum, origin, (*reach)->start );
		return true;
	}

	if ( clusterNum <= 0 ) {
		return false;
	}

	bestTime = 0;
	bestReach = NULL;

	// check if the goal area is a portal of the source area cluster
	if ( goalClusterNum < 0 ) {
		portal = &file->GetPortal( -goalClusterNum );
		if ( portal->clusters[0] == clusterNum || portal->clusters[1] == clusterNum) {
			goalClusterNum = clusterNum;
		}
	}

	// if both areas are in the same cluster
	if ( clusterNum > 0 && goalClusterNum > 0 && clusterNum == goalClusterNum ) {
		clusterCache = GetAreaRoutingCache( clusterNum, goalAreaNum, travelFlags );
		clusterAreaNum = ClusterAreaNum( clusterNum, areaNum );
		if ( clusterCache && clusterAreaNum >= 0 && clusterAreaNum < clusterCache->size && clusterCache->travelTimes[clusterAreaNum] ) {
			bestReach = GetAreaReachability( areaNum, clusterCache->reachabilities[clusterAreaNum] );
			if ( bestReach ) {
				bestTime = SaturatingTravelTime( (unsigned int)clusterCache->travelTimes[clusterAreaNum] + (unsigned int)AreaTravelTime( areaNum, origin, bestReach->start ) );
			} else {
				clusterCache = NULL;
			}
		}
		else {
			clusterCache = NULL;
		}
	}
	else {
		clusterCache = NULL;
	}

	clusterNum = file->GetArea( areaNum ).cluster;
	goalClusterNum = file->GetArea( goalAreaNum ).cluster;

	// if the goal area is a portal
	if ( goalClusterNum < 0 ) {
		// just assume the goal area is part of the front cluster
		portal = &file->GetPortal( -goalClusterNum );
		goalClusterNum = portal->clusters[0] > 0 ? portal->clusters[0] : portal->clusters[1];
	}
	if ( goalClusterNum <= 0 ) {
		if ( bestReach ) {
			*reach = bestReach;
			travelTime = bestTime;
			return true;
		}
		return false;
	}

	// the cluster the area is in
	cluster = &file->GetCluster( clusterNum );
	// current area inside the current cluster
	clusterAreaNum = ClusterAreaNum( clusterNum, areaNum );
	// if the area is not a reachable area
	if ( clusterAreaNum < 0 || clusterAreaNum >= cluster->numReachableAreas ) {
		return false;
	}

	// Exact same-cluster lower-bound pruning: when both areas lie in the same cluster
	// and goalAreaNum is an interior area (not a portal), any route leaving and re-entering
	// this cluster must traverse at least one portal reachable from goalAreaNum plus
	// areaCache (>= 1) + AreaTravelTime (>= 1). Skip the expensive world-wide portal cache
	// build whenever no external route can strictly beat bestTime.
	if ( clusterCache && bestReach && bestTime > 0 && file->GetArea( goalAreaNum ).cluster == clusterNum ) {
		if ( cluster->numPortals <= 1 ) {
			*reach = bestReach;
			travelTime = bestTime;
			return true;
		}
		unsigned int minGoalPortalTime = 0xFFFFu;
		for ( i = 0; i < cluster->numPortals; i++ ) {
			portalNum = file->GetPortalIndex( cluster->firstPortal + i );
			portal = &file->GetPortal( portalNum );
			const int portalClusterArea = ClusterAreaNum( clusterNum, portal->areaNum );
			if ( portalClusterArea >= 0 && portalClusterArea < clusterCache->size ) {
				const unsigned int pt = clusterCache->travelTimes[portalClusterArea];
				if ( pt > 0u && pt < minGoalPortalTime ) {
					minGoalPortalTime = pt;
				}
			}
		}
		if ( minGoalPortalTime == 0xFFFFu || (unsigned int)bestTime <= minGoalPortalTime + 2u ) {
			*reach = bestReach;
			travelTime = bestTime;
			return true;
		}
	}

	// get the portal routing cache
	portalCache = GetPortalRoutingCache( goalClusterNum, goalAreaNum, travelFlags );

	// find the portal of the source area cluster leading towards the goal area
	for ( i = 0; i < cluster->numPortals; i++ ) {
		portalNum = file->GetPortalIndex( cluster->firstPortal + i );

		// if the goal area isn't reachable from the portal
		const unsigned int portalToGoal = portalCache->travelTimes[portalNum];
		if ( !portalToGoal ) {
			continue;
		}

		portal = &file->GetPortal( portalNum );

		// Exact lower bound before requesting areaCache:
		// final time >= portalToGoal + portal->maxAreaTravelTime + areaCache (>= 1) + AreaTravelTime (>= 1).
		if ( bestTime && SaturatingTravelTime( portalToGoal + (unsigned int)portal->maxAreaTravelTime + 2u ) >= bestTime ) {
			continue;
		}

		// get the cache of the portal area
		areaCache = GetAreaRoutingCache( clusterNum, portal->areaNum, travelFlags );
		// if the portal is not reachable from this area
		if ( !areaCache || !areaCache->travelTimes[clusterAreaNum] ) {
			continue;
		}

		const unsigned int baseT32 = portalToGoal + (unsigned int)areaCache->travelTimes[clusterAreaNum] + (unsigned int)portal->maxAreaTravelTime;
		// Exact lower bound before reach lookup and AreaTravelTime (which is always >= 1).
		if ( bestTime && SaturatingTravelTime( baseT32 + 1u ) >= bestTime ) {
			continue;
		}

		r = GetAreaReachability( areaNum, areaCache->reachabilities[clusterAreaNum] );
		if ( !r ) {
			continue;
		}

		if ( clusterCache ) {
			// if the next reachability from the portal leads back into the cluster
			nextr = GetAreaReachability( portal->areaNum, portalCache->reachabilities[portalNum] );
			if ( !nextr || file->GetArea( nextr->toAreaNum ).cluster < 0 || file->GetArea( nextr->toAreaNum ).cluster == clusterNum ) {
				continue;
			}
		}

		// the total travel time is the travel time from the portal area to the goal area
		// plus the travel time from the source area towards the portal area
		// NOTE:	Should add the exact travel time through the portal area.
		//			However we add the largest travel time through the portal area.
		//			We cannot directly calculate the exact travel time through the portal area
		//			because the reachability used to travel into the portal area is not known.
		const unsigned int t32 = baseT32 + (unsigned int)AreaTravelTime( areaNum, origin, r->start );
		t = SaturatingTravelTime( t32 );

		// if the time is better than the one already found
		if ( !bestTime || t < bestTime ) {
			bestReach = r;
			bestTime = t;
		}
	}

	if ( !bestReach ) {
		return false;
	}

	*reach = bestReach;
	travelTime = bestTime;

	return true;
}

/*
============
idAASLocal::TravelTimeToGoalArea
============
*/
int idAASLocal::TravelTimeToGoalArea( int areaNum, const idVec3 &origin, int goalAreaNum, int travelFlags ) const {
	int travelTime;
	idReachability *reach;

	if ( !file ) {
		return 0;
	}

	if ( !RouteToGoalArea( areaNum, origin, goalAreaNum, travelFlags, travelTime, &reach ) ) {
		return 0;
	}
	return travelTime;
}

/*
============
idAASLocal::FindNearestGoal
============
*/
bool idAASLocal::FindNearestGoal( aasGoal_t &goal, int areaNum, const idVec3 origin, const idVec3 &target, int travelFlags, float minDistance, float maxDistance, aasObstacle_t *obstacles, int numObstacles, idAASCallback &callback ) const {
	int i, k, badTravelFlags, nextAreaNum;
	aasGoal_t			bestGoal;
	unsigned short t, bestTravelTime;
	idRoutingUpdate *updateListStart, *updateListEnd, *curUpdate, *nextUpdate;
	idReachability *reach;
	const aasArea_t *nextArea;
	idVec3 v1, v2, p;
	float targetDist, dist;	

	if ( file == NULL || areaNum <= 0 || areaNum >= file->GetNumAreas() ) {
		goal.areaNum = areaNum;
		goal.origin = origin;
		return false;
	}

	// setup obstacles
	for ( k = 0; k < numObstacles; k++ ) {
		obstacles[k].expAbsBounds[0] = obstacles[k].absBounds[0] - file->GetSettings().boundingBoxes[0][1];
		obstacles[k].expAbsBounds[1] = obstacles[k].absBounds[1] - file->GetSettings().boundingBoxes[0][0];
	}
	
	badTravelFlags = ~travelFlags;
	SIMDProcessor->Memset( goalAreaTravelTimes, 0, file->GetNumAreas() * sizeof( unsigned short ) );

	const float targetDistSqr = (target - origin).LengthSqr();
	targetDist = ( targetDistSqr > 0.0f ) ? idMath::Sqrt( targetDistSqr ) : 0.0f;
	const float maxDistanceSqr = ( maxDistance > 0.0f ) ? Square( maxDistance ) : 0.0f;

	// initialize first update
	goalAreaTravelTimes[areaNum] = 1;
	curUpdate = &areaUpdate[areaNum];
	curUpdate->areaNum = areaNum;
	curUpdate->tmpTravelTime = 1;
	curUpdate->start = origin;
	curUpdate->next = NULL;
	curUpdate->prev = NULL;

	callback.Init ( );

	// if the first area is valid goal, just return the origin
	curUpdate->cluster = (int)callback.Test ( (idAASLocal*)this, areaNum, origin, minDistance, maxDistance, &origin, goal );
	if ( curUpdate->cluster == idAASCallback::TEST_OK ) {
		callback.Finish ( );
		return true;
	}

	updateListStart = curUpdate;
	updateListEnd = curUpdate;

	bestTravelTime = 0;	
	bestGoal.areaNum = 0;

	// while there are updates in the list
	while ( updateListStart ) {

		curUpdate = updateListStart;
		if ( curUpdate->next ) {
			curUpdate->next->prev = NULL;
		}
		else {
			updateListEnd = NULL;
		}
		updateListStart = curUpdate->next;

		curUpdate->isInList = false;

		// if we already found a closer location
		if ( bestTravelTime && curUpdate->tmpTravelTime >= bestTravelTime ) {
			continue;
		}

		for ( i = 0, reach = file->GetArea( curUpdate->areaNum ).reach; reach; reach = reach->next, i++ ) {

			// if the reachability uses an undesired travel type
			if ( reach->travelType & badTravelFlags ) {
				continue;
			}

			// next area the reversed reachability leads to
			nextAreaNum = reach->toAreaNum;
			nextArea = &file->GetArea( nextAreaNum );

			// if traveling through the next area requires an undesired travel flag
			if ( nextArea->travelFlags & badTravelFlags ) {
				continue;
			}

			unsigned int t32 = (unsigned int)curUpdate->tmpTravelTime +
					(unsigned int)AreaTravelTime( curUpdate->areaNum, curUpdate->start, reach->start ) +
					(unsigned int)reach->travelTime;

			// Early-out before normalizing/projecting when the base travel time
			// (before any non-negative target-proximity penalty) is already beaten.
			const unsigned short baseT = SaturatingTravelTime( t32 );
			if ( ( bestTravelTime && baseT >= bestTravelTime ) ||
				 ( goalAreaTravelTimes[nextAreaNum] && baseT >= goalAreaTravelTimes[nextAreaNum] ) ) {
				continue;
			}

			// avoid moving closer to the target (skip when target == origin or path stays outside targetDist)
			if ( targetDist > 0.0f ) {
				v1 = reach->end - curUpdate->start;
				const float v1LenSqr = v1.LengthSqr();
				v2 = target - curUpdate->start;
				float distSqr;
				if ( v1LenSqr > 1e-6f ) {
					const float proj = ( v2 * v1 ) / v1LenSqr;
					if ( proj >= 0.0f && proj <= 1.0f ) {
						p = curUpdate->start + v1 * proj;
						distSqr = ( target - p ).LengthSqr();
					} else {
						distSqr = ( target - reach->end ).LengthSqr();
					}
				} else {
					distSqr = ( target - reach->end ).LengthSqr();
				}
				if ( distSqr < targetDistSqr ) {
					dist = idMath::Sqrt( distSqr );
					const float penalty = Min( ( targetDist - dist ) * 10.0f, 30000.0f );
					t32 += (unsigned int)idMath::FtoiFast( penalty );
				}
			}
			t = SaturatingTravelTime( t32 );

			// if we already found a closer location
			if ( bestTravelTime && t >= bestTravelTime ) {
				continue;
			}

			// if this is not the best path towards the next area
			if ( goalAreaTravelTimes[nextAreaNum] && t >= goalAreaTravelTimes[nextAreaNum] ) {
				continue;
			}

			// path may not go through any obstacles
			for ( k = 0; k < numObstacles; k++ ) {
				// If the start of the movement vector is inside the expanded bounds then we are already too
				// close to the obstacle, so use its unexpanded bounds instead.
				if ( obstacles[k].expAbsBounds.ContainsPoint ( curUpdate->start ) ) {
					if ( obstacles[k].absBounds.LineIntersection( curUpdate->start, reach->end ) ) {
						break;
					}
				// if the movement vector intersects the expanded obstacle bounds
				} else if ( obstacles[k].expAbsBounds.LineIntersection( curUpdate->start, reach->end ) ) {
					break;
				}
			}
			if ( k < numObstacles ) {
				continue;
			}

			// If outside of max distance skip this area without tainting parent state.
			// Cheap AABB sphere reject/accept before running multi-pass PushPointIntoAreaNum.
			if ( maxDistance > 0.0f ) {
				if ( !nextArea->bounds.IsCleared() && nextArea->bounds.ShortestDistance( origin ) > maxDistance ) {
					continue;
				}
				if ( ( origin - nextArea->center ).LengthSqr() > maxDistanceSqr ) {
					idVec3 point = origin;
					file->PushPointIntoAreaNum ( nextAreaNum, point );
					if ( (origin - point).LengthSqr() > maxDistanceSqr ) {
						continue;
					}
				}
			}

			nextUpdate = &areaUpdate[nextAreaNum];
			// Preserve flood state across AREA_LEDGE areas so searches (hide/tether/attack)
			// do not die when crossing a stair landing, catwalk, or balcony border.
			int nextCluster = ( nextArea->flags & AREA_LEDGE ) ? curUpdate->cluster : (int)idAASCallback::TEST_BADPOINT;

			// don't put goal near a ledge
			if ( !( nextArea->flags & AREA_LEDGE ) ) {

				// add travel time through the area
				unsigned short goalTime = SaturatingTravelTime( (unsigned int)t + (unsigned int)AreaTravelTime( reach->toAreaNum, reach->end, nextArea->center ) );

				if ( !bestTravelTime || goalTime < bestTravelTime ) {
					aasGoal_t candidateGoal;
					// if the area is not visible to the target
					nextCluster = (int)callback.Test ( (idAASLocal*)this, reach->toAreaNum, origin, minDistance, maxDistance, NULL, candidateGoal );
					switch ( nextCluster ) {
						case idAASCallback::TEST_OK:
							bestGoal = candidateGoal;
							bestTravelTime = goalTime;
							break;
						case idAASCallback::TEST_BADAREA:
							if ( curUpdate->cluster != idAASCallback::TEST_BADAREA ) {
								goalAreaTravelTimes[nextAreaNum] = t;
								continue;
							}
							break;
					}
				}
			}

			nextUpdate->cluster = nextCluster;

			goalAreaTravelTimes[nextAreaNum] = t;
			nextUpdate->areaNum = nextAreaNum;
			nextUpdate->tmpTravelTime = t;
			nextUpdate->start = reach->end;

			// if we are not allowed to fly
			if ( badTravelFlags & TFL_FLY ) {
				// avoid areas near ledges
				if ( file->GetArea( nextAreaNum ).flags & AREA_LEDGE ) {
					nextUpdate->tmpTravelTime = SaturatingTravelTime( (unsigned int)nextUpdate->tmpTravelTime + LEDGE_TRAVELTIME_PANALTY );
				}
			}

			if ( !nextUpdate->isInList ) {
				nextUpdate->next = NULL;
				nextUpdate->prev = updateListEnd;
				if ( updateListEnd ) {
					updateListEnd->next = nextUpdate;
				} else {
					updateListStart = nextUpdate;
				}
				updateListEnd = nextUpdate;
				nextUpdate->isInList = true;
			}
		}
	}

	callback.Finish ( );

	if ( bestGoal.areaNum ) {
		goal = bestGoal;
		return true;
	}

	return false;
}
