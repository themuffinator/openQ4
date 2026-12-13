/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company. 

This file is part of the Doom 3 GPL Source Code (?Doom 3 Source Code?).  

Doom 3 Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/




#include "RenderGeometry.h"
#include "../imagetools/ImageTools.h"
#include "../renderer/GpuSkinning.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

/*
==============================================================================

TRIANGLE MESH PROCESSING

The functions in this file have no vertex / index count limits.

Truly identical vertexes that match in position, normal, and texcoord can
be merged away.

Vertexes that match in position and texcoord, but have distinct normals will
remain distinct for all purposes.  This is usually a poor choice for models,
as adding a bevel face will not add any more vertexes, and will tend to
look better.

Match in position and normal, but differ in texcoords are referenced together
for calculating tangent vectors for bump mapping.
Artists should take care to have identical texels in all maps (bump/diffuse/specular)
in this case

Vertexes that only match in position are merged for shadow edge finding.

Degenerate triangles.

Overlapped triangles, even if normals or texcoords differ, must be removed.
for the silhoette based stencil shadow algorithm to function properly.
Is this true???
Is the overlapped triangle problem just an example of the trippled edge problem?

Interpenetrating triangles are not currently clipped to surfaces.
Do they effect the shadows?

if vertexes are intended to deform apart, make sure that no vertexes
are on top of each other in the base frame, or the sil edges may be
calculated incorrectly.

We might be able to identify this from topology.

Dangling edges are acceptable, but three way edges are not.

Are any combinations of two way edges unacceptable, like one facing
the backside of the other?


Topology is determined by a collection of triangle indexes.

The edge list can be built up from this, and stays valid even under
deformations.

Somewhat non-intuitively, concave edges cannot be optimized away, or the
stencil shadow algorithm miscounts.

Face normals are needed for generating shadow volumes and for calculating
the silhouette, but they will change with any deformation.

Vertex normals and vertex tangents will change with each deformation,
but they may be able to be transformed instead of recalculated.

bounding volume, both box and sphere will change with deformation.

silhouette indexes
shade indexes
texture indexes

  shade indexes will only be > silhouette indexes if there is facet shading present

	lookups from texture to sil and texture to shade?

The normal and tangent vector smoothing is simple averaging, no attempt is
made to better handle the cases where the distribution around the shared vertex
is highly uneven.


  we may get degenerate triangles even with the uniquing and removal
  if the vertexes have different texcoords.

==============================================================================
*/

// this shouldn't change anything, but previously renderbumped models seem to need it
#define USE_INVA

// instead of using the texture T vector, cross the normal and S vector for an orthogonal axis
#define DERIVE_UNSMOOTHED_BITANGENT

// the silhouette edge scratch rests at this size and grows for larger surfaces
const int MIN_SIL_EDGES			= 0x10000;
const int SILEDGE_HASH_SIZE		= 1024;

// Per-thread silhouette edge scratch so R_CleanupTriangles / R_IdentifySilEdges
// can run concurrently across idJobSystem workers with zero shared scratch.
struct triSurfSilEdgeScratch_t {
	int						numSilEdges = 0;
	int						numPlanes = 0;
	int						duplicatedEdges = 0;
	int						tripledEdges = 0;
	bool					maxSilEdgesExceeded = false;
	std::vector<silEdge_t>	edges;
	std::vector<int>		hashBuckets;
	std::vector<int>		nextChain;
	int						hashMask = SILEDGE_HASH_SIZE - 1;

	void EnsureCapacity( const int capacity ) {
		const int targetCapacity = Max( MIN_SIL_EDGES, capacity );
		if ( static_cast<int>( edges.size() ) < targetCapacity ) {
			edges.resize( static_cast<size_t>( targetCapacity ) );
			nextChain.resize( static_cast<size_t>( targetCapacity ) );
		}
		int desiredBuckets = SILEDGE_HASH_SIZE;
		const int scaled = targetCapacity / ( MIN_SIL_EDGES / SILEDGE_HASH_SIZE );
		while ( desiredBuckets < scaled && desiredBuckets < ( 1 << 20 ) ) {
			desiredBuckets <<= 1;
		}
		if ( static_cast<int>( hashBuckets.size() ) != desiredBuckets ) {
			hashBuckets.assign( static_cast<size_t>( desiredBuckets ), -1 );
			hashMask = desiredBuckets - 1;
		} else {
			std::fill( hashBuckets.begin(), hashBuckets.end(), -1 );
		}
	}

	void ShrinkToDefault( void ) {
		if ( static_cast<int>( edges.size() ) > MIN_SIL_EDGES ) {
			std::vector<silEdge_t>( MIN_SIL_EDGES ).swap( edges );
			std::vector<int>( MIN_SIL_EDGES ).swap( nextChain );
			std::vector<int>( SILEDGE_HASH_SIZE, -1 ).swap( hashBuckets );
			hashMask = SILEDGE_HASH_SIZE - 1;
		}
	}

	int GenerateKey( int v1, int v2 ) const {
		return ( ( v1 + v2 ) & hashMask );
	}
};

static thread_local triSurfSilEdgeScratch_t	silEdgeScratch;
static thread_local triSurfCleanupResult_t *triSurfWorkerResult = NULL;

static std::atomic<int>			triSurfReferenceId{ 0 };
static bool						triSurfDataInitialized;

template< class AllocatorType, class ElementType >
class idThreadSafeTriBlockAlloc {
public:
	ElementType *Alloc( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.Alloc();
	}
	void Free( ElementType *ptr ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.Free( ptr );
	}
	void Shutdown( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.Shutdown();
	}
	int GetAllocCount( void ) const {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.GetAllocCount();
	}
private:
	mutable std::mutex	mutex;
	AllocatorType		inner;
};

template< class AllocatorType, class ElementType >
class idThreadSafeTriDynamicAlloc {
public:
	void Init( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.Init();
	}
	void Shutdown( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.Shutdown();
	}
	void SetLockMemory( bool lockMem ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.SetLockMemory( lockMem );
	}
	void FreeEmptyBaseBlocks( void ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.FreeEmptyBaseBlocks();
	}
	ElementType *Alloc( const int num ) {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.Alloc( num );
	}
	ElementType *Resize( ElementType *ptr, const int num ) {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.Resize( ptr, num );
	}
	void Free( ElementType *ptr ) {
		std::lock_guard<std::mutex> lock( mutex );
		inner.Free( ptr );
	}
	const char *CheckMemory( const ElementType *ptr ) const {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.CheckMemory( ptr );
	}
	int GetBaseBlockMemory( void ) const {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.GetBaseBlockMemory();
	}
	int GetFreeBlockMemory( void ) const {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.GetFreeBlockMemory();
	}
	int GetNumFreeBlocks( void ) const {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.GetNumFreeBlocks();
	}
	int GetNumEmptyBaseBlocks( void ) const {
		std::lock_guard<std::mutex> lock( mutex );
		return inner.GetNumEmptyBaseBlocks();
	}
private:
	mutable std::mutex	mutex;
	AllocatorType		inner;
};

static idThreadSafeTriBlockAlloc<idBlockAlloc<srfTriangles_t, 1<<8, 0>, srfTriangles_t> srfTrianglesAllocator;

#ifdef USE_TRI_DATA_ALLOCATOR
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<idDrawVert, 1<<20, 1<<10, 0>, idDrawVert>	triVertexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<glIndex_t, 1<<18, 1<<10, 0>, glIndex_t>		triIndexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<shadowCache_t, 1<<18, 1<<10, 0>, shadowCache_t> triShadowVertexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<idPlane, 1<<17, 1<<10, 0>, idPlane>			triPlaneAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<glIndex_t, 1<<17, 1<<10, 0>, glIndex_t>		triSilIndexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<silEdge_t, 1<<17, 1<<10, 0>, silEdge_t>		triSilEdgeAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<dominantTri_t, 1<<16, 1<<10, 0>, dominantTri_t> triDominantTrisAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<int, 1<<16, 1<<10, 0>, int>					triMirroredVertAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<int, 1<<16, 1<<10, 0>, int>					triDupVertAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<float, 1<<16, 1<<10, 0>, float>				gpuSkinningJointPaletteAllocator;
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<rvSilTraceVertT, 1<<18, 1<<10, 0>, rvSilTraceVertT> silTraceVertexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicBlockAlloc<float, 1<<16, 1<<10, 0>, float>				skinToModelTransformAllocator;
#endif
#else
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<idDrawVert, 1<<20, 1<<10>, idDrawVert>				triVertexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<glIndex_t, 1<<18, 1<<10>, glIndex_t>				triIndexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<shadowCache_t, 1<<18, 1<<10>, shadowCache_t>		triShadowVertexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<idPlane, 1<<17, 1<<10>, idPlane>					triPlaneAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<glIndex_t, 1<<17, 1<<10>, glIndex_t>				triSilIndexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<silEdge_t, 1<<17, 1<<10>, silEdge_t>				triSilEdgeAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<dominantTri_t, 1<<16, 1<<10>, dominantTri_t>		triDominantTrisAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<int, 1<<16, 1<<10>, int>							triMirroredVertAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<int, 1<<16, 1<<10>, int>							triDupVertAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<float, 1<<16, 1<<10>, float>						gpuSkinningJointPaletteAllocator;
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<rvSilTraceVertT, 1<<18, 1<<10>, rvSilTraceVertT>	silTraceVertexAllocator;
static idThreadSafeTriDynamicAlloc<idDynamicAlloc<float, 1<<16, 1<<10>, float>						skinToModelTransformAllocator;
#endif
#endif


/*
===============
R_InitTriSurfData
===============
*/
void R_InitTriSurfData( void ) {
	if ( triSurfDataInitialized ) {
		return;
	}

	silEdgeScratch.EnsureCapacity( MIN_SIL_EDGES );

	// initialize allocators for triangle surfaces
	triVertexAllocator.Init();
	triIndexAllocator.Init();
	triShadowVertexAllocator.Init();
	triPlaneAllocator.Init();
	triSilIndexAllocator.Init();
	triSilEdgeAllocator.Init();
	triDominantTrisAllocator.Init();
	triMirroredVertAllocator.Init();
	triDupVertAllocator.Init();
	gpuSkinningJointPaletteAllocator.Init();
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	silTraceVertexAllocator.Init();
	skinToModelTransformAllocator.Init();
#endif

	// never swap out triangle surfaces
	triVertexAllocator.SetLockMemory( true );
	triIndexAllocator.SetLockMemory( true );
	triShadowVertexAllocator.SetLockMemory( true );
	triPlaneAllocator.SetLockMemory( true );
	triSilIndexAllocator.SetLockMemory( true );
	triSilEdgeAllocator.SetLockMemory( true );
	triDominantTrisAllocator.SetLockMemory( true );
	triMirroredVertAllocator.SetLockMemory( true );
	triDupVertAllocator.SetLockMemory( true );
	gpuSkinningJointPaletteAllocator.SetLockMemory( true );
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	silTraceVertexAllocator.SetLockMemory( true );
	skinToModelTransformAllocator.SetLockMemory( true );
#endif

	triSurfDataInitialized = true;
}

/*
===============
R_ShutdownTriSurfData
===============
*/
void R_ShutdownTriSurfData( void ) {
	if ( !triSurfDataInitialized ) {
		return;
	}
	triSurfDataInitialized = false;

	std::vector<silEdge_t>().swap( silEdgeScratch.edges );
	std::vector<int>().swap( silEdgeScratch.nextChain );
	std::vector<int>().swap( silEdgeScratch.hashBuckets );
	silEdgeScratch.numSilEdges = 0;
	srfTrianglesAllocator.Shutdown();
	triVertexAllocator.Shutdown();
	triIndexAllocator.Shutdown();
	triShadowVertexAllocator.Shutdown();
	triPlaneAllocator.Shutdown();
	triSilIndexAllocator.Shutdown();
	triSilEdgeAllocator.Shutdown();
	triDominantTrisAllocator.Shutdown();
	triMirroredVertAllocator.Shutdown();
	triDupVertAllocator.Shutdown();
	gpuSkinningJointPaletteAllocator.Shutdown();
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	silTraceVertexAllocator.Shutdown();
	skinToModelTransformAllocator.Shutdown();
#endif
}


/*
===============
R_ShowTriMemory_f
===============
*/
void R_ShowTriSurfMemory_f( const idCmdArgs &args ) {
	common->Printf( "%6zu kB in %d triangle surfaces\n",
		( srfTrianglesAllocator.GetAllocCount() * sizeof( srfTriangles_t ) ) >> 10,
			srfTrianglesAllocator.GetAllocCount() );

	common->Printf( "%6d kB vertex memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triVertexAllocator.GetBaseBlockMemory() >> 10, triVertexAllocator.GetFreeBlockMemory() >> 10,
			triVertexAllocator.GetNumFreeBlocks(), triVertexAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB index memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triIndexAllocator.GetBaseBlockMemory() >> 10, triIndexAllocator.GetFreeBlockMemory() >> 10,
			triIndexAllocator.GetNumFreeBlocks(), triIndexAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB shadow vert memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triShadowVertexAllocator.GetBaseBlockMemory() >> 10, triShadowVertexAllocator.GetFreeBlockMemory() >> 10,
			triShadowVertexAllocator.GetNumFreeBlocks(), triShadowVertexAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB tri plane memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triPlaneAllocator.GetBaseBlockMemory() >> 10, triPlaneAllocator.GetFreeBlockMemory() >> 10,
			triPlaneAllocator.GetNumFreeBlocks(), triPlaneAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB sil index memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triSilIndexAllocator.GetBaseBlockMemory() >> 10, triSilIndexAllocator.GetFreeBlockMemory() >> 10,
			triSilIndexAllocator.GetNumFreeBlocks(), triSilIndexAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB sil edge memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triSilEdgeAllocator.GetBaseBlockMemory() >> 10, triSilEdgeAllocator.GetFreeBlockMemory() >> 10,
			triSilEdgeAllocator.GetNumFreeBlocks(), triSilEdgeAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB dominant tri memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triDominantTrisAllocator.GetBaseBlockMemory() >> 10, triDominantTrisAllocator.GetFreeBlockMemory() >> 10,
			triDominantTrisAllocator.GetNumFreeBlocks(), triDominantTrisAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB mirror vert memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triMirroredVertAllocator.GetBaseBlockMemory() >> 10, triMirroredVertAllocator.GetFreeBlockMemory() >> 10,
			triMirroredVertAllocator.GetNumFreeBlocks(), triMirroredVertAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6d kB dup vert memory (%d kB free in %d blocks, %d empty base blocks)\n",
		triDupVertAllocator.GetBaseBlockMemory() >> 10, triDupVertAllocator.GetFreeBlockMemory() >> 10,
			triDupVertAllocator.GetNumFreeBlocks(), triDupVertAllocator.GetNumEmptyBaseBlocks() );
	common->Printf( "%6d kB GPU joint palette memory (%d kB free in %d blocks, %d empty base blocks)\n",
		gpuSkinningJointPaletteAllocator.GetBaseBlockMemory() >> 10,
		gpuSkinningJointPaletteAllocator.GetFreeBlockMemory() >> 10,
		gpuSkinningJointPaletteAllocator.GetNumFreeBlocks(),
		gpuSkinningJointPaletteAllocator.GetNumEmptyBaseBlocks() );

	common->Printf( "%6zu kB total triangle memory\n",
		( srfTrianglesAllocator.GetAllocCount() * sizeof( srfTriangles_t ) +
			triVertexAllocator.GetBaseBlockMemory() +
			triIndexAllocator.GetBaseBlockMemory() +
			triShadowVertexAllocator.GetBaseBlockMemory() +
			triPlaneAllocator.GetBaseBlockMemory() +
			triSilIndexAllocator.GetBaseBlockMemory() +
			triSilEdgeAllocator.GetBaseBlockMemory() +
			triDominantTrisAllocator.GetBaseBlockMemory() +
			triMirroredVertAllocator.GetBaseBlockMemory() +
			triDupVertAllocator.GetBaseBlockMemory() +
			gpuSkinningJointPaletteAllocator.GetBaseBlockMemory() ) >> 10 );
}

/*
=================
R_TriSurfMemory

For memory profiling
=================
*/
int R_TriSurfMemory( const srfTriangles_t *tri ) {
	int total = 0;

	if ( !tri ) {
		return total;
	}

	// used as a flag in interations
	if ( tri == LIGHT_TRIS_DEFERRED ) {
		return total;
	}

	if ( tri->shadowVertexes != NULL ) {
		total += tri->numVerts * sizeof( tri->shadowVertexes[0] );
	} else if ( tri->verts != NULL ) {
		if ( tri->ambientSurface == NULL || tri->verts != tri->ambientSurface->verts ) {
			total += tri->numVerts * sizeof( tri->verts[0] );
		}
	}
	if ( tri->facePlanes != NULL ) {
		total += tri->numIndexes / 3 * sizeof( tri->facePlanes[0] );
	}
	if ( tri->indexes != NULL ) {
		if ( tri->ambientSurface == NULL || tri->indexes != tri->ambientSurface->indexes ) {
			total += tri->numIndexes * sizeof( tri->indexes[0] );
		}
	}
	if ( tri->silIndexes != NULL ) {
		total += tri->numIndexes * sizeof( tri->silIndexes[0] );
	}
	if ( tri->silEdges != NULL ) {
		total += tri->numSilEdges * sizeof( tri->silEdges[0] );
	}
	if ( tri->dominantTris != NULL ) {
		total += tri->numVerts * sizeof( tri->dominantTris[0] );
	}
	if ( tri->mirroredVerts != NULL ) {
		total += tri->numMirroredVerts * sizeof( tri->mirroredVerts[0] );
	}
	if ( tri->dupVerts != NULL ) {
		total += tri->numDupVerts * 2 * sizeof( tri->dupVerts[0] );
	}
	if ( tri->gpuSkinningJointPaletteAlloc != NULL ) {
		total += tri->numGpuSkinningJointPaletteAllocJoints
			* GPU_SKINNING_JOINT_FLOATS * sizeof( tri->gpuSkinningJointPaletteAlloc[0] );
	}
	if ( tri->previousPositions != NULL ) {
		total += tri->numPreviousPositions * sizeof( tri->previousPositions[0] );
	}
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( tri->silTraceVertsAlloc != NULL ) {
		total += tri->numAllocedSilTraceVerts * sizeof( rvSilTraceVertT );
	}
	if ( tri->skinToModelTransformsAlloc != NULL ) {
		total += tri->numAllocedSkinToModelTransforms * 16 * sizeof( tri->skinToModelTransformsAlloc[0] );
	}
#endif

	total += sizeof( *tri );

	return total;
}

/*
==============
R_FreeTriSurfVertCache

TAG_TEMP blocks live in the shared per-frame space and are recycled wholesale
by idVertexCache::EndFrame; abandoning the pointer is the correct disposal
(idVertexCache::Free fatals on them), mirroring R_TouchVertexCache's tag
awareness. Dynamic (temp) headers are never recycled into static blocks
(segregated free header lists), so the tag check stays reliable for stale
pointers from the normal AllocFrameTemp paths. Caveat: AllocFrameTemp's
static-overflow fallback returns an already-deferred-freed STATIC header,
which IS recycled — callers must not store such blocks on heap tri surfs
across frames (the packed light-tris path uses a frame-local tri copy for
exactly this reason).
==============
*/
// GPU vertex-cache release is renderer-owned; see the freeVertexCaches hook

/*
==============
R_FreeStaticTriSurfVertexCaches
==============
*/
void R_FreeStaticTriSurfVertexCaches( srfTriangles_t *tri ) {
	if ( RenderGeo_GetHooks().freeVertexCaches != NULL ) {
		RenderGeo_GetHooks().freeVertexCaches( tri );
	}
}

/*
==============
R_ReallyFreeStaticTriSurf

This does the actual free
==============
*/
void R_ReallyFreeStaticTriSurf( srfTriangles_t *tri ) {
	if ( !tri ) {
		return;
	}

	// A light interaction surface borrows the verts of its ambient surface, and
	// its indexes and sil edges when it uses them whole. Drop those pointers
	// while the owner is still allocated, so nothing below frees a block the
	// owner holds. An owner that was freed while this reference was outstanding
	// is released at the end, once tri no longer compares against it.
	srfTriangles_t *releaseOwner = NULL;
	if ( tri->topAmbientSurface != NULL ) {
		srfTriangles_t *owner = tri->topAmbientSurface;
		tri->topAmbientSurface = NULL;
		if ( tri->verts == owner->verts && owner->referenceCount > 0 ) {
			--owner->referenceCount;
			tri->verts = NULL;
			if ( tri->indexes != NULL && tri->indexes == owner->indexes ) {
				tri->indexes = NULL;
				tri->numAllocedIndices = 0;
			}
			if ( tri->silEdges != NULL && tri->silEdges == owner->silEdges ) {
				tri->silEdges = NULL;
			}
			if ( owner->referenceCount == 0 && owner->deferredOwnerFree ) {
				releaseOwner = owner;
			}
		}
	}

	R_FreeStaticTriSurfVertexCaches( tri );

	if ( tri->previousPositions != NULL ) {
		Mem_Free16( tri->previousPositions );
		tri->previousPositions = NULL;
		tri->numPreviousPositions = 0;
	}

	if ( tri->referenceCount > 0 ) {
		// Referrers still point at tri. They draw from its verts and may borrow
		// its indexes, sil edges, sil-trace verts, skin transforms and joint
		// palette, so keep every array; the final referrer frees tri.
		tri->nextDeferredFree = NULL;
		tri->deferredOwnerFree = true;
		R_ReallyFreeStaticTriSurf( releaseOwner );
		return;
	}

	if ( tri->verts != NULL ) {
		// R_CreateLightTris points tri->verts at the verts of the ambient surface
		if ( tri->ambientSurface == NULL || tri->verts != tri->ambientSurface->verts ) {
			triVertexAllocator.Free( tri->verts );
		}
		tri->verts = NULL;
	}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( tri->silTraceVertsAlloc != NULL ) {
		silTraceVertexAllocator.Free( reinterpret_cast<rvSilTraceVertT *>( tri->silTraceVertsAlloc ) );
		tri->silTraceVertsAlloc = NULL;
		tri->silTraceVerts = NULL;
		tri->numAllocedSilTraceVerts = 0;
	}

	if ( tri->skinToModelTransformsAlloc != NULL ) {
		skinToModelTransformAllocator.Free( tri->skinToModelTransformsAlloc );
		tri->skinToModelTransformsAlloc = NULL;
		tri->skinToModelTransforms = NULL;
		tri->numSkinToModelTransforms = 0;
		tri->numAllocedSkinToModelTransforms = 0;
	}
#endif

	// A deformed surface borrows its silhouette/deform arrays (a deformInfo's
	// indexes, say) and owns none of them, except an index buffer it allocated
	// itself, which numAllocedIndices records: a dynamic packed MD5R surface's
	// materialized draw indexes, and a wound or decal overlay's (ModelOverlay).
	// Release that one owned allocation without changing the ownership
	// contract for the remaining deformed-surface pointers. openQ4: this was
	// MD5R-only, and overlays, deformed since they follow the animated mesh,
	// leaked theirs whenever they grew, were hidden for a shadow-only pass or
	// were freed.
	if ( tri->deformedSurface && tri->indexes != NULL && tri->numAllocedIndices > 0 ) {
		if ( tri->ambientSurface == NULL || tri->indexes != tri->ambientSurface->indexes ) {
			triIndexAllocator.Free( tri->indexes );
		}
		tri->indexes = NULL;
		tri->numAllocedIndices = 0;
	}

	if ( !tri->deformedSurface ) {
		if ( tri->indexes != NULL ) {
			// if a surface is completely inside a light volume R_CreateLightTris points tri->indexes at the indexes of the ambient surface
			if ( tri->ambientSurface == NULL || tri->indexes != tri->ambientSurface->indexes ) {
				triIndexAllocator.Free( tri->indexes );
			}
			tri->indexes = NULL;
		}
		if ( tri->silIndexes != NULL ) {
			triSilIndexAllocator.Free( tri->silIndexes );
			tri->silIndexes = NULL;
		}
		if ( tri->silEdges != NULL ) {
			const bool sharedAmbientSilEdges =
				( tri->ambientSurface != NULL && tri->silEdges == tri->ambientSurface->silEdges );
			if ( !sharedAmbientSilEdges ) {
				triSilEdgeAllocator.Free( tri->silEdges );
			}
			tri->silEdges = NULL;
		}
		if ( tri->dominantTris != NULL ) {
			triDominantTrisAllocator.Free( tri->dominantTris );
			tri->dominantTris = NULL;
		}
		if ( tri->mirroredVerts != NULL ) {
			triMirroredVertAllocator.Free( tri->mirroredVerts );
			tri->mirroredVerts = NULL;
		}
		if ( tri->dupVerts != NULL ) {
			triDupVertAllocator.Free( tri->dupVerts );
			tri->dupVerts = NULL;
		}
	}

	if ( tri->facePlanes != NULL ) {
		triPlaneAllocator.Free( tri->facePlanes );
		tri->facePlanes = NULL;
	}

	if ( tri->shadowVertexes != NULL ) {
		triShadowVertexAllocator.Free( tri->shadowVertexes );
		tri->shadowVertexes = NULL;
	}

	if ( tri->gpuSkinningJointPaletteAlloc != NULL ) {
		gpuSkinningJointPaletteAllocator.Free( tri->gpuSkinningJointPaletteAlloc );
		tri->gpuSkinningJointPaletteAlloc = NULL;
		tri->gpuSkinningJointPalette = NULL;
		tri->numGpuSkinningJoints = 0;
		tri->numGpuSkinningJointPaletteAllocJoints = 0;
	}

	// tri no longer reads tri->ambientSurface
	R_ReallyFreeStaticTriSurf( releaseOwner );

#ifdef _DEBUG
	memset( tri, 0, sizeof( srfTriangles_t ) );
#endif

	srfTrianglesAllocator.Free( tri );
}

/*
==============
R_CheckStaticTriSurfMemory
==============
*/
void R_CheckStaticTriSurfMemory( const srfTriangles_t *tri ) {
	if ( !tri ) {
		return;
	}

	// A release build compiles assert() away and leaves these locals
	// unreferenced, which /we4189 makes a hard error on the MSVC x64 lane, so
	// each one is discarded explicitly. verify() is not the answer here: its
	// asserts-enabled form is a GCC statement expression, which MSVC cannot
	// parse at all.
	if ( tri->verts != NULL ) {
		// R_CreateLightTris points tri->verts at the verts of the ambient surface
		if ( tri->ambientSurface == NULL || tri->verts != tri->ambientSurface->verts ) {
			const char *error = triVertexAllocator.CheckMemory( tri->verts );
			assert( error == NULL );
			(void)error;
		}
	}

	if ( !tri->deformedSurface ) {
		if ( tri->indexes != NULL ) {
			// if a surface is completely inside a light volume R_CreateLightTris points tri->indexes at the indexes of the ambient surface
			if ( tri->ambientSurface == NULL || tri->indexes != tri->ambientSurface->indexes ) {
				const char *error = triIndexAllocator.CheckMemory( tri->indexes );
				assert( error == NULL );
				(void)error;
			}
		}
	}

	if ( tri->shadowVertexes != NULL ) {
		const char *error = triShadowVertexAllocator.CheckMemory( tri->shadowVertexes );
		assert( error == NULL );
		(void)error;
	}
}


/*
==============
R_FreeStaticTriSurf

This will defer the free until the current frame has run through the back end.
==============
*/
void R_FreeStaticTriSurf( srfTriangles_t *tri ) {
	if ( !tri ) {
		return;
	}

	if ( tri->nextDeferredFree ) {
		common->Error( "R_FreeStaticTriSurf: freed a freed triangle" );
	}

	// the renderer defers frees until the frame's back end has completed;
	// command-line utilities (dmap) free immediately
	if ( RenderGeo_GetHooks().deferFree != NULL && RenderGeo_GetHooks().deferFree( tri ) ) {
		return;
	}
	R_ReallyFreeStaticTriSurf( tri );
}

/*
==============
R_AllocStaticTriSurf
==============
*/
srfTriangles_t *R_AllocStaticTriSurf( void ) {
	srfTriangles_t *tris = srfTrianglesAllocator.Alloc();
	memset( tris, 0, sizeof( srfTriangles_t ) );
	return tris;
}

/*
=================
R_CopyStaticTriSurf

This only duplicates the indexes and verts, not any of the derived data.
=================
*/
srfTriangles_t *R_CopyStaticTriSurf( const srfTriangles_t *tri ) {
	srfTriangles_t	*newTri;

	newTri = R_AllocStaticTriSurf();
	R_AllocStaticTriSurfVerts( newTri, tri->numVerts );
	R_AllocStaticTriSurfIndexes( newTri, tri->numIndexes );
	newTri->numVerts = tri->numVerts;
	newTri->numIndexes = tri->numIndexes;
	newTri->surfaceFlags = tri->surfaceFlags;
	if ( tri->numVerts > 0 ) {
		memcpy( newTri->verts, tri->verts, tri->numVerts * sizeof( newTri->verts[0] ) );
	}
	if ( tri->numIndexes > 0 ) {
		memcpy( newTri->indexes, tri->indexes, tri->numIndexes * sizeof( newTri->indexes[0] ) );
	}
	R_CopyStaticGpuSkinning( newTri, tri );

	return newTri;
}

/*
===============
RenderGeo_FreeEmptyBaseBlocks

Allocator maintenance for the renderer's purge path; the allocators are
library-private so the renderer cannot reach them directly.
===============
*/
void RenderGeo_FreeEmptyBaseBlocks( void ) {
	triVertexAllocator.FreeEmptyBaseBlocks();
	triIndexAllocator.FreeEmptyBaseBlocks();
	triShadowVertexAllocator.FreeEmptyBaseBlocks();
	triPlaneAllocator.FreeEmptyBaseBlocks();
	triSilIndexAllocator.FreeEmptyBaseBlocks();
	triSilEdgeAllocator.FreeEmptyBaseBlocks();
	triDominantTrisAllocator.FreeEmptyBaseBlocks();
	triMirroredVertAllocator.FreeEmptyBaseBlocks();
	triDupVertAllocator.FreeEmptyBaseBlocks();
	gpuSkinningJointPaletteAllocator.FreeEmptyBaseBlocks();
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	silTraceVertexAllocator.FreeEmptyBaseBlocks();
	skinToModelTransformAllocator.FreeEmptyBaseBlocks();
#endif
}

/*
=================
R_AllocStaticTriSurfVerts
=================
*/
void R_AllocStaticTriSurfVerts( srfTriangles_t *tri, int numVerts ) {
	assert( tri->verts == NULL );
	tri->verts = triVertexAllocator.Alloc( numVerts );
	tri->numAllocedVerts = numVerts;
}

/*
=================
R_AllocStaticTriSurfIndexes
=================
*/
void R_AllocStaticTriSurfIndexes( srfTriangles_t *tri, int numIndexes ) {
	assert( tri->indexes == NULL );
	tri->indexes = triIndexAllocator.Alloc( numIndexes );
	tri->numAllocedIndices = numIndexes;
}

/*
=================
R_AllocStaticTriSurfShadowVerts
=================
*/
void R_AllocStaticTriSurfShadowVerts( srfTriangles_t *tri, int numVerts ) {
	assert( tri->shadowVertexes == NULL );
	tri->shadowVertexes = triShadowVertexAllocator.Alloc( numVerts );
}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
/*
=================
R_AllocStaticTriSurfSilTraceVerts
=================
*/
void R_AllocStaticTriSurfSilTraceVerts( srfTriangles_t *tri, int numVerts ) {
	if ( tri->silTraceVertsAlloc != NULL ) {
		if ( tri->numAllocedSilTraceVerts >= numVerts ) {
			tri->silTraceVerts = tri->silTraceVertsAlloc;
			return;
		}
		silTraceVertexAllocator.Free( reinterpret_cast<rvSilTraceVertT *>( tri->silTraceVertsAlloc ) );
		tri->silTraceVertsAlloc = NULL;
		tri->silTraceVerts = NULL;
		tri->numAllocedSilTraceVerts = 0;
	}

	tri->silTraceVertsAlloc = silTraceVertexAllocator.Alloc( numVerts );
	tri->silTraceVerts = tri->silTraceVertsAlloc;
	tri->numAllocedSilTraceVerts = numVerts;
}

/*
=================
R_AllocStaticSkinToModelTransforms
=================
*/
void R_AllocStaticSkinToModelTransforms( srfTriangles_t *tri, int numTransforms ) {
	if ( tri->skinToModelTransformsAlloc != NULL ) {
		if ( tri->numAllocedSkinToModelTransforms >= numTransforms ) {
			tri->skinToModelTransforms = tri->skinToModelTransformsAlloc;
			tri->numSkinToModelTransforms = numTransforms;
			return;
		}

		skinToModelTransformAllocator.Free( tri->skinToModelTransformsAlloc );
		tri->skinToModelTransformsAlloc = NULL;
		tri->skinToModelTransforms = NULL;
		tri->numAllocedSkinToModelTransforms = 0;
	}

	tri->skinToModelTransformsAlloc = skinToModelTransformAllocator.Alloc( 16 * numTransforms );
	tri->skinToModelTransforms = tri->skinToModelTransformsAlloc;
	tri->numSkinToModelTransforms = numTransforms;
	tri->numAllocedSkinToModelTransforms = numTransforms;
}
#endif

/*
=================
R_ClearStaticGpuSkinningJointPalette

Clear the visible contract while retaining an owned allocation for reuse by a
later snapshot. This prevents stale eligibility without creating frame churn.
=================
*/
void R_ClearStaticGpuSkinningJointPalette( srfTriangles_t *tri ) {
	if ( tri == NULL ) {
		return;
	}

	tri->gpuSkinningBindPoseVerts = NULL;
	tri->gpuSkinningVerts = NULL;
	tri->numGpuSkinningVerts = 0;
	tri->gpuSkinningJointPalette = NULL;
	tri->numGpuSkinningJoints = 0;
	tri->gpuSkinningPaletteGeneration = 0;
	tri->gpuSkinningFallbackReason = 0;
	tri->gpuSkinningSignedWeights = false;
	tri->gpuSkinningPrevalidatedJoints = 0;
	tri->gpuSkinningDeferred = false;
}

/*
=================
R_AllocStaticGpuSkinningJointPalette
=================
*/
bool R_AllocStaticGpuSkinningJointPalette( srfTriangles_t *tri, int numJoints ) {
	if ( tri == NULL || numJoints <= 0 || numJoints > GPU_SKINNING_MAX_JOINTS ) {
		return false;
	}

	if ( tri->gpuSkinningJointPaletteAlloc != NULL
		&& tri->numGpuSkinningJointPaletteAllocJoints < numJoints ) {
		gpuSkinningJointPaletteAllocator.Free( tri->gpuSkinningJointPaletteAlloc );
		tri->gpuSkinningJointPaletteAlloc = NULL;
		tri->numGpuSkinningJointPaletteAllocJoints = 0;
	}

	if ( tri->gpuSkinningJointPaletteAlloc == NULL ) {
		tri->gpuSkinningJointPaletteAlloc = gpuSkinningJointPaletteAllocator.Alloc(
			numJoints * GPU_SKINNING_JOINT_FLOATS );
		if ( tri->gpuSkinningJointPaletteAlloc == NULL ) {
			return false;
		}
		tri->numGpuSkinningJointPaletteAllocJoints = numJoints;
	}

	tri->gpuSkinningJointPalette = tri->gpuSkinningJointPaletteAlloc;
	tri->numGpuSkinningJoints = numJoints;
	return true;
}

/*
=================
R_ReferenceStaticGpuSkinning

Reference immutable sidecars and a snapshot palette without taking ownership.
=================
*/
void R_ReferenceStaticGpuSkinning( srfTriangles_t *tri, const srfTriangles_t *reference ) {
	if ( tri == NULL ) {
		return;
	}

	if ( tri->gpuSkinningJointPaletteAlloc != NULL ) {
		gpuSkinningJointPaletteAllocator.Free( tri->gpuSkinningJointPaletteAlloc );
	}
	tri->gpuSkinningJointPaletteAlloc = NULL;
	tri->numGpuSkinningJointPaletteAllocJoints = 0;

	if ( reference == NULL ) {
		R_ClearStaticGpuSkinningJointPalette( tri );
		return;
	}

	tri->gpuSkinningBindPoseVerts = reference->gpuSkinningBindPoseVerts;
	tri->gpuSkinningVerts = reference->gpuSkinningVerts;
	tri->numGpuSkinningVerts = reference->numGpuSkinningVerts;
	tri->gpuSkinningJointPalette = reference->gpuSkinningJointPalette;
	tri->numGpuSkinningJoints = reference->numGpuSkinningJoints;
	tri->gpuSkinningPaletteGeneration = reference->gpuSkinningPaletteGeneration;
	tri->gpuSkinningFallbackReason = reference->gpuSkinningFallbackReason;
	tri->gpuSkinningSignedWeights = reference->gpuSkinningSignedWeights;
	tri->gpuSkinningPrevalidatedJoints = reference->gpuSkinningPrevalidatedJoints;
	// deferral describes the reference's own ambient stream, never this one
	tri->gpuSkinningDeferred = false;
}

/*
=================
R_CopyStaticGpuSkinning
=================
*/
bool R_CopyStaticGpuSkinning( srfTriangles_t *tri, const srfTriangles_t *source ) {
	if ( tri == NULL || source == NULL ) {
		return false;
	}
	if ( tri == source ) {
		return true;
	}

	tri->gpuSkinningBindPoseVerts = source->gpuSkinningBindPoseVerts;
	tri->gpuSkinningVerts = source->gpuSkinningVerts;
	tri->numGpuSkinningVerts = source->numGpuSkinningVerts;
	tri->gpuSkinningFallbackReason = source->gpuSkinningFallbackReason;
	tri->gpuSkinningSignedWeights = source->gpuSkinningSignedWeights;
	tri->gpuSkinningPaletteGeneration = source->gpuSkinningPaletteGeneration;
	tri->gpuSkinningPrevalidatedJoints = source->gpuSkinningPrevalidatedJoints;
	tri->gpuSkinningDeferred = false;

	if ( source->gpuSkinningJointPalette == NULL || source->numGpuSkinningJoints <= 0 ) {
		tri->gpuSkinningJointPalette = NULL;
		tri->numGpuSkinningJoints = 0;
		return true;
	}

	if ( !R_AllocStaticGpuSkinningJointPalette( tri, source->numGpuSkinningJoints ) ) {
		R_ClearStaticGpuSkinningJointPalette( tri );
		return false;
	}

	memcpy( tri->gpuSkinningJointPalette, source->gpuSkinningJointPalette,
		source->numGpuSkinningJoints * GPU_SKINNING_JOINT_FLOATS
			* sizeof( source->gpuSkinningJointPalette[0] ) );
	tri->gpuSkinningPaletteGeneration = source->gpuSkinningPaletteGeneration;
	return true;
}

/*
=================
R_AllocStaticTriSurfPlanes
=================
*/
void R_AllocStaticTriSurfPlanes( srfTriangles_t *tri, int numIndexes ) {
	if ( tri->facePlanes ) {
		triPlaneAllocator.Free( tri->facePlanes );
	}
	tri->facePlanes = triPlaneAllocator.Alloc( numIndexes / 3 );
}

/*
=================
R_ResizeStaticTriSurfVerts
=================
*/
void R_ResizeStaticTriSurfVerts( srfTriangles_t *tri, int numVerts ) {
#ifdef USE_TRI_DATA_ALLOCATOR
	tri->verts = triVertexAllocator.Resize( tri->verts, numVerts );
	tri->numAllocedVerts = numVerts;
#else
	assert( false );
#endif
}

/*
=================
R_ResizeStaticTriSurfIndexes
=================
*/
void R_ResizeStaticTriSurfIndexes( srfTriangles_t *tri, int numIndexes ) {
#ifdef USE_TRI_DATA_ALLOCATOR
	tri->indexes = triIndexAllocator.Resize( tri->indexes, numIndexes );
	tri->numAllocedIndices = numIndexes;
#else
	assert( false );
#endif
}

/*
=================
R_ResizeStaticTriSurfShadowVerts
=================
*/
void R_ResizeStaticTriSurfShadowVerts( srfTriangles_t *tri, int numVerts ) {
#ifdef USE_TRI_DATA_ALLOCATOR
	tri->shadowVertexes = triShadowVertexAllocator.Resize( tri->shadowVertexes, numVerts );
#else
	assert( false );
#endif
}

/*
=================
R_ReferenceStaticTriSurfVerts
=================
*/
void R_ReferenceStaticTriSurfVerts( srfTriangles_t *tri, const srfTriangles_t *reference ) {
	tri->verts = reference->verts;
	tri->numAllocedVerts = reference->numAllocedVerts;
	tri->topAmbientSurface = ( reference->topAmbientSurface != NULL )
		? reference->topAmbientSurface
		: const_cast<srfTriangles_t *>( reference );
	++tri->topAmbientSurface->referenceCount;
	tri->myID = triSurfReferenceId.fetch_add( 1, std::memory_order_relaxed ) + 1;
	R_ReferenceStaticGpuSkinning( tri, reference );
}

/*
=================
R_ReferenceStaticTriSurfIndexes
=================
*/
void R_ReferenceStaticTriSurfIndexes( srfTriangles_t *tri, const srfTriangles_t *reference ) {
	tri->indexes = reference->indexes;
	tri->numAllocedIndices = reference->numAllocedIndices;
}

/*
=================
R_FreeStaticTriSurfSilIndexes
=================
*/
void R_FreeStaticTriSurfSilIndexes( srfTriangles_t *tri ) {
	triSilIndexAllocator.Free( tri->silIndexes );
	tri->silIndexes = NULL;
}

/*
===============
R_RangeCheckIndexes

Check for syntactically incorrect indexes, like out of range values.
Does not check for semantics, like degenerate triangles.

No vertexes is acceptable if no indexes.
No indexes is acceptable.
More vertexes than are referenced by indexes are acceptable.
===============
*/
void R_RangeCheckIndexes( const srfTriangles_t *tri ) {
	int		i;

	if ( tri->numIndexes < 0 ) {
		common->Error( "R_RangeCheckIndexes: numIndexes < 0" );
	}
	if ( tri->numVerts < 0 ) {
		common->Error( "R_RangeCheckIndexes: numVerts < 0" );
	}

	// must specify an integral number of triangles
	if ( tri->numIndexes % 3 != 0 ) {
		common->Error( "R_RangeCheckIndexes: numIndexes %% 3" );
	}

	for ( i = 0 ; i < tri->numIndexes ; i++ ) {
		if ( tri->indexes[i] < 0 || tri->indexes[i] >= tri->numVerts ) {
			common->Error( "R_RangeCheckIndexes: index out of range" );
		}
	}

	// this should not be possible unless there are unused verts
	if ( tri->numVerts > tri->numIndexes ) {
		// FIXME: find the causes of these
		// common->Printf( "R_RangeCheckIndexes: tri->numVerts > tri->numIndexes\n" );
	}
}

/*
=================
R_BoundTriSurf
=================
*/
void R_BoundTriSurf( srfTriangles_t *tri ) {
	SIMDProcessor->MinMax( tri->bounds[0], tri->bounds[1], tri->verts, tri->numVerts );
}

/*
=================
R_CreateSilRemap
=================
*/
static void R_CreateSilRemap( const srfTriangles_t *tri, std::vector<int> &remap ) {
	int		i, j, hashKey;
	const idDrawVert *v1, *v2;

	remap.clear();
	if ( tri->numVerts == 0 ) {
		return;
	}

	remap.assign( static_cast<size_t>( tri->numVerts ), 0 );

	if ( RenderGeo_GetHooks().useSilRemap != NULL && !RenderGeo_GetHooks().useSilRemap() ) {
		for ( i = 0 ; i < tri->numVerts ; i++ ) {
			remap[i] = i;
		}
		return;
	}

	idHashIndex		hash( 1024, tri->numVerts );

	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		v1 = &tri->verts[i];

		// see if there is an earlier vert that it can map to
		hashKey = hash.GenerateKey( v1->xyz );
		for ( j = hash.First( hashKey ); j >= 0; j = hash.Next( j ) ) {
			v2 = &tri->verts[j];
			if ( v2->xyz[0] == v1->xyz[0]
				&& v2->xyz[1] == v1->xyz[1]
				&& v2->xyz[2] == v1->xyz[2] ) {
				remap[i] = j;
				break;
			}
		}
		if ( j < 0 ) {
			remap[i] = i;
			hash.Add( hashKey, i );
		}
	}
}

/*
=================
R_CreateSilIndexes

Uniquing vertexes only on xyz before creating sil edges reduces
the edge count by about 20% on Q3 models
=================
*/
void R_CreateSilIndexes( srfTriangles_t *tri ) {
	int		i;

	if ( tri->silIndexes ) {
		triSilIndexAllocator.Free( tri->silIndexes );
		tri->silIndexes = NULL;
	}

	std::vector<int> remap;
	R_CreateSilRemap( tri, remap );

	// remap indexes to the first one
	tri->silIndexes = triSilIndexAllocator.Alloc( tri->numIndexes );
	for ( i = 0; i < tri->numIndexes; i++ ) {
		tri->silIndexes[i] = remap[tri->indexes[i]];
	}
}

/*
=====================
R_CreateDupVerts
=====================
*/
void R_CreateDupVerts( srfTriangles_t *tri ) {
	int i;

	if ( tri == NULL || tri->numVerts <= 0 || tri->indexes == NULL || tri->silIndexes == NULL ) {
		return;
	}

	if ( tri->dupVerts != NULL ) {
		triDupVertAllocator.Free( tri->dupVerts );
		tri->dupVerts = NULL;
		tri->numDupVerts = 0;
	}

	OPENQ4_ALLOC16_SCRATCH( int, remap, tri->numVerts );

	// initialize vertex remap in case there are unused verts
	for ( i = 0; i < tri->numVerts; i++ ) {
		remap[i] = i;
	}

	// set the remap based on how the silhouette indexes are remapped
	for ( i = 0; i < tri->numIndexes; i++ ) {
		remap[tri->indexes[i]] = tri->silIndexes[i];
	}

	// create duplicate vertex index based on the vertex remap
	OPENQ4_ALLOC16_SCRATCH( int, tempDupVerts, tri->numVerts * 2 );
	tri->numDupVerts = 0;
	for ( i = 0; i < tri->numVerts; i++ ) {
		if ( remap[i] != i ) {
			tempDupVerts[tri->numDupVerts*2+0] = i;
			tempDupVerts[tri->numDupVerts*2+1] = remap[i];
			tri->numDupVerts++;
		}
	}

	tri->dupVerts = triDupVertAllocator.Alloc( tri->numDupVerts * 2 );
	if ( tri->numDupVerts > 0 ) {
		memcpy( tri->dupVerts, tempDupVerts, tri->numDupVerts * 2 * sizeof( tri->dupVerts[0] ) );
	}
}

/*
=====================
R_DeriveFacePlanes

Writes the facePlanes values, overwriting existing ones if present
=====================
*/
void R_DeriveFacePlanes( srfTriangles_t *tri ) {
	idPlane *	planes;

	if ( !tri->facePlanes ) {
		R_AllocStaticTriSurfPlanes( tri, tri->numIndexes );
	}
	planes = tri->facePlanes;

#if 1
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( tri->silTraceVerts != NULL ) {
		const rvSilTraceVertT *silTraceVerts = reinterpret_cast<const rvSilTraceVertT *>( tri->silTraceVerts );
		for ( int i = 0; i < tri->numIndexes; i += 3, ++planes ) {
			const int i1 = tri->indexes[i + 0];
			const int i2 = tri->indexes[i + 1];
			const int i3 = tri->indexes[i + 2];
			planes->FromPoints(
				silTraceVerts[i1].xyzw.ToVec3(),
				silTraceVerts[i2].xyzw.ToVec3(),
				silTraceVerts[i3].xyzw.ToVec3() );
		}
		tri->facePlanesCalculated = true;
		return;
	}
#endif

	SIMDProcessor->DeriveTriPlanes( planes, tri->verts, tri->numVerts, tri->indexes, tri->numIndexes );

#else

	for ( int i = 0; i < tri->numIndexes; i+= 3, planes++ ) {
		int		i1, i2, i3;
		idVec3	d1, d2, normal;
		idVec3	*v1, *v2, *v3;

		i1 = tri->indexes[i + 0];
		i2 = tri->indexes[i + 1];
		i3 = tri->indexes[i + 2];

		v1 = &tri->verts[i1].xyz;
		v2 = &tri->verts[i2].xyz;
		v3 = &tri->verts[i3].xyz;

		d1[0] = v2->x - v1->x;
		d1[1] = v2->y - v1->y;
		d1[2] = v2->z - v1->z;

		d2[0] = v3->x - v1->x;
		d2[1] = v3->y - v1->y;
		d2[2] = v3->z - v1->z;

		normal[0] = d2.y * d1.z - d2.z * d1.y;
		normal[1] = d2.z * d1.x - d2.x * d1.z;
		normal[2] = d2.x * d1.y - d2.y * d1.x;

		float sqrLength, invLength;

		sqrLength = normal.x * normal.x + normal.y * normal.y + normal.z * normal.z;
		invLength = idMath::RSqrt( sqrLength );

		(*planes)[0] = normal[0] * invLength;
		(*planes)[1] = normal[1] * invLength;
		(*planes)[2] = normal[2] * invLength;

		planes->FitThroughPoint( *v1 );
	}

#endif

	tri->facePlanesCalculated = true;
}

/*
=====================
R_CreateVertexNormals

Averages together the contributions of all faces that are
used by a vertex, creating drawVert->normal
=====================
*/
void R_CreateVertexNormals( srfTriangles_t *tri ) {
	int		i, j;
	const idPlane *planes;

	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		tri->verts[i].normal.Zero();
	}

	if ( !tri->facePlanes || !tri->facePlanesCalculated ) {
		R_DeriveFacePlanes( tri );
	}
	if ( !tri->silIndexes ) {
		R_CreateSilIndexes( tri );
	}
	planes = tri->facePlanes;
	for ( i = 0 ; i < tri->numIndexes ; i += 3, planes++ ) {
		for ( j = 0 ; j < 3 ; j++ ) {
			int index = tri->silIndexes[i+j];
			tri->verts[index].normal += planes->Normal();
		}
	}

	// normalize and replicate from silIndexes to all indexes
	for ( i = 0 ; i < tri->numIndexes ; i++ ) {
		tri->verts[tri->indexes[i]].normal = tri->verts[tri->silIndexes[i]].normal;
		tri->verts[tri->indexes[i]].normal.Normalize();
	}
}

/*
===============
R_DefineEdge
===============
*/
static void R_DefineEdge( triSurfSilEdgeScratch_t &scratch, int v1, int v2, int planeNum ) {
	int		i, hashKey;

	// check for degenerate edge
	if ( v1 == v2 ) {
		return;
	}
	silEdge_t *edges = scratch.edges.data();
	hashKey = scratch.GenerateKey( v1, v2 );
	// search for a matching other side
	for ( i = scratch.hashBuckets[hashKey]; i >= 0 && i < scratch.numSilEdges; i = scratch.nextChain[i] ) {
		if ( edges[i].v1 == v1 && edges[i].v2 == v2 ) {
			scratch.duplicatedEdges++;
			// allow it to still create a new edge
			continue;
		}
		if ( edges[i].v2 == v1 && edges[i].v1 == v2 ) {
			if ( edges[i].p2 != scratch.numPlanes )  {
				scratch.tripledEdges++;
				// allow it to still create a new edge
				continue;
			}
			// this is a matching back side
			edges[i].p2 = planeNum;
			return;
		}

	}

	// define the new edge
	if ( scratch.numSilEdges == static_cast<int>( scratch.edges.size() ) ) {
		if ( triSurfWorkerResult != NULL ) {
			triSurfWorkerResult->maxSilEdgesExceeded = true;
		} else {
			common->DWarning( "MAX_SIL_EDGES" );
		}
		return;
	}

	const int edgeIdx = scratch.numSilEdges;
	scratch.nextChain[edgeIdx] = scratch.hashBuckets[hashKey];
	scratch.hashBuckets[hashKey] = edgeIdx;

	edges[edgeIdx].p1 = planeNum;
	edges[edgeIdx].p2 = scratch.numPlanes;
	edges[edgeIdx].v1 = v1;
	edges[edgeIdx].v2 = v2;

	scratch.numSilEdges++;
}

/*
=================
SilEdgeSort
=================
*/
static int SilEdgeSort( const void *a, const void *b ) {
	if ( ((silEdge_t *)a)->p1 < ((silEdge_t *)b)->p1 ) {
		return -1;
	}
	if ( ((silEdge_t *)a)->p1 > ((silEdge_t *)b)->p1 ) {
		return 1;
	}
	if ( ((silEdge_t *)a)->p2 < ((silEdge_t *)b)->p2 ) {
		return -1;
	}
	if ( ((silEdge_t *)a)->p2 > ((silEdge_t *)b)->p2 ) {
		return 1;
	}
	return 0;
}

/*
=================
R_IdentifySilEdges

If the surface will not deform, coplanar edges (polygon interiors)
can never create silhouette plains, and can be omited
=================
*/
static std::atomic<int>	c_coplanarSilEdges{ 0 };
static std::atomic<int>	c_totalSilEdges{ 0 };

void R_IdentifySilEdges( srfTriangles_t *tri, bool omitCoplanarEdges ) {
	int		i;
	int		numTris;
	int		shared, single;

	omitCoplanarEdges = false;	// optimization doesn't work for some reason

	numTris = tri->numIndexes / 3;

	triSurfSilEdgeScratch_t &scratch = silEdgeScratch;
	// every triangle defines at most three edges
	scratch.EnsureCapacity( tri->numIndexes );
	scratch.numSilEdges = 0;
	scratch.numPlanes = numTris;
	scratch.duplicatedEdges = 0;
	scratch.tripledEdges = 0;

	for ( i = 0 ; i < numTris ; i++ ) {
		int		i1, i2, i3;

		i1 = tri->silIndexes[ i*3 + 0 ];
		i2 = tri->silIndexes[ i*3 + 1 ];
		i3 = tri->silIndexes[ i*3 + 2 ];

		// create the edges
		R_DefineEdge( scratch, i1, i2, i );
		R_DefineEdge( scratch, i2, i3, i );
		R_DefineEdge( scratch, i3, i1, i );
	}

	if ( scratch.duplicatedEdges || scratch.tripledEdges ) {
		if ( triSurfWorkerResult != NULL ) {
			triSurfWorkerResult->duplicatedEdges += scratch.duplicatedEdges;
			triSurfWorkerResult->tripledEdges += scratch.tripledEdges;
		} else if ( RenderGeo_GetHooks().reportSilEdgeWarnings != NULL && RenderGeo_GetHooks().reportSilEdgeWarnings() ) {
			common->DWarning( "%i duplicated edge directions, %i tripled edges", scratch.duplicatedEdges, scratch.tripledEdges );
		}
	}

	// if we know that the vertexes aren't going
	// to deform, we can remove interior triangulation edges
	// on otherwise planar polygons.
	// I earlier believed that I could also remove concave
	// edges, because they are never silhouettes in the conventional sense,
	// but they are still needed to balance out all the true sil edges
	// for the shadow algorithm to function
	int		c_coplanarCulled;
	silEdge_t *edges = scratch.edges.data();

	c_coplanarCulled = 0;
	if ( omitCoplanarEdges ) {
		for ( i = 0 ; i < scratch.numSilEdges ; i++ ) {
			int			i1, i2, i3;
			idPlane		plane;
			int			base;
			int			j;
			float		d;

			if ( edges[i].p2 == scratch.numPlanes ) {	// the fake dangling edge
				continue;
			}

			base = edges[i].p1 * 3;
			i1 = tri->silIndexes[ base + 0 ];
			i2 = tri->silIndexes[ base + 1 ];
			i3 = tri->silIndexes[ base + 2 ];

			plane.FromPoints( tri->verts[i1].xyz, tri->verts[i2].xyz, tri->verts[i3].xyz );

			// check to see if points of second triangle are not coplanar
			base = edges[i].p2 * 3;
			for ( j = 0 ; j < 3 ; j++ ) {
				i1 = tri->silIndexes[ base + j ];
				d = plane.Distance( tri->verts[i1].xyz );
				if ( d != 0 ) {		// even a small epsilon causes problems
					break;
				}
			}

			if ( j == 3 ) {
				// we can cull this sil edge
				const int numRemainingEdges = scratch.numSilEdges - i - 1;
				if ( numRemainingEdges > 0 ) {
					memmove( &edges[i], &edges[i+1], numRemainingEdges * sizeof( edges[i] ) );
				}
				c_coplanarCulled++;
				scratch.numSilEdges--;
				i--;
			}
		}
		if ( c_coplanarCulled ) {
			c_coplanarSilEdges.fetch_add( c_coplanarCulled, std::memory_order_relaxed );
//			common->Printf( "%i of %i sil edges coplanar culled\n", c_coplanarCulled,
//				c_coplanarCulled + scratch.numSilEdges );
		}
	}
	c_totalSilEdges.fetch_add( scratch.numSilEdges, std::memory_order_relaxed );

	// sort the sil edges based on plane number
	if ( scratch.numSilEdges > 1 ) {
		qsort( edges, scratch.numSilEdges, sizeof( edges[0] ), SilEdgeSort );
	}

	// count up the distribution.
	// a perfectly built model should only have shared
	// edges, but most models will have some interpenetration
	// and dangling edges
	shared = 0;
	single = 0;
	for ( i = 0 ; i < scratch.numSilEdges ; i++ ) {
		if ( edges[i].p2 == scratch.numPlanes ) {
			single++;
		} else {
			shared++;
		}
	}

	if ( !single ) {
		tri->perfectHull = true;
	} else {
		tri->perfectHull = false;
	}

	tri->numSilEdges = scratch.numSilEdges;
	tri->silEdges = triSilEdgeAllocator.Alloc( scratch.numSilEdges );
	if ( scratch.numSilEdges > 0 ) {
		memcpy( tri->silEdges, edges, scratch.numSilEdges * sizeof( tri->silEdges[0] ) );
	}

	// give back what a large surface needed
	scratch.ShrinkToDefault();
}

/*
===============
R_FaceNegativePolarity

Returns true if the texture polarity of the face is negative, false if it is positive or zero
===============
*/
static bool R_FaceNegativePolarity( const srfTriangles_t *tri, int firstIndex ) {
	idDrawVert	*a, *b, *c;
	float	area;
	float		d0[5], d1[5];

	a = tri->verts + tri->indexes[firstIndex + 0];
	b = tri->verts + tri->indexes[firstIndex + 1];
	c = tri->verts + tri->indexes[firstIndex + 2];

	d0[3] = b->st[0] - a->st[0];
	d0[4] = b->st[1] - a->st[1];

	d1[3] = c->st[0] - a->st[0];
	d1[4] = c->st[1] - a->st[1];

	area = d0[3] * d1[4] - d0[4] * d1[3];
	if ( area >= 0 ) {
		return false;
	}
	return true;
}

/*
==================
R_DeriveFaceTangents
==================
*/
typedef struct {
	idVec3		tangents[2];
	bool	negativePolarity;
	bool	degenerate;
} faceTangents_t;

static void	R_DeriveFaceTangents( const srfTriangles_t *tri, faceTangents_t *faceTangents ) {
	int		i;
	int			c_textureDegenerateFaces;
	int			c_positive, c_negative;
	faceTangents_t	*ft;
	idDrawVert	*a, *b, *c;

	//
	// calculate tangent vectors for each face in isolation
	//
	c_positive = 0;
	c_negative = 0;
	c_textureDegenerateFaces = 0;
	for ( i = 0 ; i < tri->numIndexes ; i+=3 ) {
		float	area;
		idVec3	temp;
		float		d0[5], d1[5];

		ft = &faceTangents[i/3];

		a = tri->verts + tri->indexes[i + 0];
		b = tri->verts + tri->indexes[i + 1];
		c = tri->verts + tri->indexes[i + 2];

		d0[0] = b->xyz[0] - a->xyz[0];
		d0[1] = b->xyz[1] - a->xyz[1];
		d0[2] = b->xyz[2] - a->xyz[2];
		d0[3] = b->st[0] - a->st[0];
		d0[4] = b->st[1] - a->st[1];

		d1[0] = c->xyz[0] - a->xyz[0];
		d1[1] = c->xyz[1] - a->xyz[1];
		d1[2] = c->xyz[2] - a->xyz[2];
		d1[3] = c->st[0] - a->st[0];
		d1[4] = c->st[1] - a->st[1];

		area = d0[3] * d1[4] - d0[4] * d1[3];
		if ( fabs( area ) < 1e-20f ) {
			ft->negativePolarity = false;
			ft->degenerate = true;
			ft->tangents[0].Zero();
			ft->tangents[1].Zero();
			c_textureDegenerateFaces++;
			continue;
		}
		if ( area > 0.0f ) {
			ft->negativePolarity = false;
			c_positive++;
		} else {
			ft->negativePolarity = true;
			c_negative++;
		}
		ft->degenerate = false;

#ifdef USE_INVA
		float inva = area < 0.0f ? -1 : 1;		// was = 1.0f / area;

        temp[0] = (d0[0] * d1[4] - d0[4] * d1[0]) * inva;
        temp[1] = (d0[1] * d1[4] - d0[4] * d1[1]) * inva;
        temp[2] = (d0[2] * d1[4] - d0[4] * d1[2]) * inva;
		temp.Normalize();
		ft->tangents[0] = temp;
        
        temp[0] = (d0[3] * d1[0] - d0[0] * d1[3]) * inva;
        temp[1] = (d0[3] * d1[1] - d0[1] * d1[3]) * inva;
        temp[2] = (d0[3] * d1[2] - d0[2] * d1[3]) * inva;
		temp.Normalize();
		ft->tangents[1] = temp;
#else
        temp[0] = (d0[0] * d1[4] - d0[4] * d1[0]);
        temp[1] = (d0[1] * d1[4] - d0[4] * d1[1]);
        temp[2] = (d0[2] * d1[4] - d0[4] * d1[2]);
		temp.Normalize();
		ft->tangents[0] = temp;
        
        temp[0] = (d0[3] * d1[0] - d0[0] * d1[3]);
        temp[1] = (d0[3] * d1[1] - d0[1] * d1[3]);
        temp[2] = (d0[3] * d1[2] - d0[2] * d1[3]);
		temp.Normalize();
		ft->tangents[1] = temp;
#endif
	}
}



/*
===================
R_DuplicateMirroredVertexes

Modifies the surface to bust apart any verts that are shared by both positive and
negative texture polarities, so tangent space smoothing at the vertex doesn't
degenerate.

This will create some identical vertexes (which will eventually get different tangent
vectors), so never optimize the resulting mesh, or it will get the mirrored edges back.

Reallocates tri->verts and changes tri->indexes in place
Silindexes are unchanged by this.

sets mirroredVerts and mirroredVerts[]

===================
*/
typedef struct {
	bool	polarityUsed[2];
	int			negativeRemap;
} tangentVert_t;

static void	R_DuplicateMirroredVertexes( srfTriangles_t *tri ) {
	tangentVert_t	*vert;
	int				i, j;
	int				totalVerts;
	int				numMirror;

	if ( tri == NULL || tri->numVerts <= 0 || tri->numIndexes <= 0 || tri->verts == NULL || tri->indexes == NULL ) {
		return;
	}
	if ( tri->mirroredVerts != NULL ) {
		triMirroredVertAllocator.Free( tri->mirroredVerts );
		tri->mirroredVerts = NULL;
		tri->numMirroredVerts = 0;
	}

	OPENQ4_ALLOC16_SCRATCH( tangentVert_t, tverts, tri->numVerts );
	if ( tri->numVerts > 0 ) {
		memset( tverts, 0, tri->numVerts * sizeof( *tverts ) );
	}

	// determine texture polarity of each surface

	// mark each vert with the polarities it uses
	for ( i = 0 ; i < tri->numIndexes ; i+=3 ) {
		int	polarity;

		polarity = R_FaceNegativePolarity( tri, i );
		for ( j = 0 ; j < 3 ; j++ ) {
			tverts[tri->indexes[i+j]].polarityUsed[ polarity ] = true;
		}
	}

	// now create new verts as needed
	totalVerts = tri->numVerts;
	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		vert = &tverts[i];
		if ( vert->polarityUsed[0] && vert->polarityUsed[1] ) {
			vert->negativeRemap = totalVerts;
			totalVerts++;	
		}
	}

	tri->numMirroredVerts = totalVerts - tri->numVerts;

	// now create the new list
	if ( totalVerts == tri->numVerts ) {
		tri->mirroredVerts = NULL;
		return;
	}

	tri->mirroredVerts = triMirroredVertAllocator.Alloc( tri->numMirroredVerts );

#ifdef USE_TRI_DATA_ALLOCATOR
	tri->verts = triVertexAllocator.Resize( tri->verts, totalVerts );
	tri->numAllocedVerts = totalVerts;
#else
	idDrawVert *oldVerts = tri->verts;
	R_AllocStaticTriSurfVerts( tri, totalVerts );
	if ( tri->numVerts > 0 ) {
		memcpy( tri->verts, oldVerts, tri->numVerts * sizeof( tri->verts[0] ) );
	}
	triVertexAllocator.Free( oldVerts );
#endif

	// create the duplicates
	numMirror = 0;
	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		j = tverts[i].negativeRemap;
		if ( j ) {
			tri->verts[j] = tri->verts[i];
			tri->mirroredVerts[numMirror] = i;
			numMirror++;
		}
	}

	tri->numVerts = totalVerts;
	// change the indexes (evaluate face polarity at most once per triangle)
	for ( i = 0 ; i + 2 < tri->numIndexes ; i += 3 ) {
		const int r0 = tverts[tri->indexes[i + 0]].negativeRemap;
		const int r1 = tverts[tri->indexes[i + 1]].negativeRemap;
		const int r2 = tverts[tri->indexes[i + 2]].negativeRemap;
		if ( ( r0 | r1 | r2 ) != 0 && R_FaceNegativePolarity( tri, i ) ) {
			if ( r0 ) {
				tri->indexes[i + 0] = r0;
			}
			if ( r1 ) {
				tri->indexes[i + 1] = r1;
			}
			if ( r2 ) {
				tri->indexes[i + 2] = r2;
			}
		}
	}
}

/*
=================
R_DeriveTangentsWithoutNormals

Build texture space tangents for bump mapping
If a surface is deformed, this must be recalculated

This assumes that any mirrored vertexes have already been duplicated, so
any shared vertexes will have the tangent spaces smoothed across.

Texture wrapping slightly complicates this, but as long as the normals
are shared, and the tangent vectors are projected onto the normals, the
separate vertexes should wind up with identical tangent spaces.

mirroring a normalmap WILL cause a slightly visible seam unless the normals
are completely flat around the edge's full bilerp support.

Vertexes which are smooth shaded must have their tangent vectors
in the same plane, which will allow a seamless
rendering as long as the normal map is even on both sides of the
seam.

A smooth shaded surface may have multiple tangent vectors at a vertex
due to texture seams or mirroring, but it should only have a single
normal vector.

Each triangle has a pair of tangent vectors in it's plane

Should we consider having vertexes point at shared tangent spaces
to save space or speed transforms?

this version only handles bilateral symetry
=================
*/
void R_DeriveTangentsWithoutNormals( srfTriangles_t *tri ) {
	int			i, j;
	faceTangents_t	*ft;
	idDrawVert		*vert;

	OPENQ4_ALLOC16_SCRATCH( faceTangents_t, faceTangents, tri->numIndexes / 3 );
	R_DeriveFaceTangents( tri, faceTangents );

	// clear the tangents
	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		tri->verts[i].tangents[0].Zero();
		tri->verts[i].tangents[1].Zero();
	}

	// sum up the neighbors
	for ( i = 0 ; i < tri->numIndexes ; i+=3 ) {
		ft = &faceTangents[i/3];

		// for each vertex on this face
		for ( j = 0 ; j < 3 ; j++ ) {
			vert = &tri->verts[tri->indexes[i+j]];

			vert->tangents[0] += ft->tangents[0];
			vert->tangents[1] += ft->tangents[1];
		}
	}

#if 0
	// sum up both sides of the mirrored verts
	// so the S vectors exactly mirror, and the T vectors are equal
	for ( i = 0 ; i < tri->numMirroredVerts ; i++ ) {
		idDrawVert	*v1, *v2;

		v1 = &tri->verts[ tri->numVerts - tri->numMirroredVerts + i ];
		v2 = &tri->verts[ tri->mirroredVerts[i] ];

		v1->tangents[0] -= v2->tangents[0];
		v1->tangents[1] += v2->tangents[1];

		v2->tangents[0] = vec3_origin - v1->tangents[0];
		v2->tangents[1] = v1->tangents[1];
	}
#endif


	// project the summed vectors onto the normal plane
	// and normalize.  The tangent vectors will not necessarily
	// be orthogonal to each other, but they will be orthogonal
	// to the surface normal.
	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		vert = &tri->verts[i];
		for ( j = 0 ; j < 2 ; j++ ) {
			float	d;

			d = vert->tangents[j] * vert->normal;
			vert->tangents[j] = vert->tangents[j] - d * vert->normal;
			vert->tangents[j].Normalize();
		}
	}

	tri->tangentsCalculated = true;
}

static ID_INLINE void VectorNormalizeFast2( const idVec3 &v, idVec3 &out) {
	float	ilength;

	ilength = idMath::RSqrt( v[0]*v[0] + v[1]*v[1] + v[2]*v[2] );
	out[0] = v[0] * ilength;
	out[1] = v[1] * ilength;
	out[2] = v[2] * ilength;
}

/*
===================
R_BuildDominantTris

Find the largest triangle that uses each vertex
===================
*/
void R_BuildDominantTris( srfTriangles_t *tri ) {
	dominantTri_t *dt;

	tri->dominantTris = dt = triDominantTrisAllocator.Alloc( tri->numVerts );
	if ( tri->numVerts <= 0 ) {
		return;
	}
	memset( dt, 0, tri->numVerts * sizeof( dt[0] ) );
	if ( tri->numIndexes < 3 ) {
		return;
	}

	// Track the maximum triangle area seen for each vertex in a single O(M + V) pass
	// without heap-allocating or qsorting an indexSort_t array.
	OPENQ4_ALLOC16_SCRATCH( float, maxArea, tri->numVerts );
	for ( int i = 0; i < tri->numVerts; i++ ) {
		maxArea[i] = -1.0f;
	}

	const int numIndexes = tri->numIndexes - ( tri->numIndexes % 3 );
	for ( int idx = 0; idx < numIndexes; idx += 3 ) {
		const int i1 = tri->indexes[idx + 0];
		const int i2 = tri->indexes[idx + 1];
		const int i3 = tri->indexes[idx + 2];

		const idDrawVert *a = tri->verts + i1;
		const idDrawVert *b = tri->verts + i2;
		const idDrawVert *c = tri->verts + i3;

		const float d0x = b->xyz[0] - a->xyz[0];
		const float d0y = b->xyz[1] - a->xyz[1];
		const float d0z = b->xyz[2] - a->xyz[2];
		const float d1x = c->xyz[0] - a->xyz[0];
		const float d1y = c->xyz[1] - a->xyz[1];
		const float d1z = c->xyz[2] - a->xyz[2];

		idVec3 normal;
		normal[0] = ( d1y * d0z - d1z * d0y );
		normal[1] = ( d1z * d0x - d1x * d0z );
		normal[2] = ( d1x * d0y - d1y * d0x );

		const float area = normal.Length();
		const bool beat1 = ( area >= maxArea[i1] );
		const bool beat2 = ( area >= maxArea[i2] );
		const bool beat3 = ( area >= maxArea[i3] );
		if ( !beat1 && !beat2 && !beat3 ) {
			continue;
		}

		// Compute the per-triangle normalization scales once and share across winning vertices.
		const float d0s = b->st[0] - a->st[0];
		const float d0t = b->st[1] - a->st[1];
		const float d1s = c->st[0] - a->st[0];
		const float d1t = c->st[1] - a->st[1];

		float normLen = area;
		if ( normLen < 0.001f ) {
			normLen = 0.001f;
		}
		const float normScale = 1.0f / normLen;

		const float texArea = d0s * d1t - d0t * d1s;
		const float texSign = ( texArea > 0.0f ) ? 1.0f : -1.0f;

		idVec3 tangent;
		tangent[0] = ( d0x * d1t - d0t * d1x );
		tangent[1] = ( d0y * d1t - d0t * d1y );
		tangent[2] = ( d0z * d1t - d0t * d1z );
		float tanLen = tangent.Length();
		if ( tanLen < 0.001f ) {
			tanLen = 0.001f;
		}
		const float tanScale = texSign / tanLen;

		idVec3 bitangent;
		bitangent[0] = ( d0s * d1x - d0x * d1s );
		bitangent[1] = ( d0s * d1y - d0y * d1s );
		bitangent[2] = ( d0s * d1z - d0z * d1s );
		float bitanLen = bitangent.Length();
		if ( bitanLen < 0.001f ) {
			bitanLen = 0.001f;
		}
#ifdef DERIVE_UNSMOOTHED_BITANGENT
		const float bitanScale = texSign;
#else
		const float bitanScale = texSign / bitanLen;
#endif

		if ( beat1 ) {
			maxArea[i1] = area;
			dt[i1].v2 = i2;
			dt[i1].v3 = i3;
			dt[i1].normalizationScale[0] = tanScale;
			dt[i1].normalizationScale[1] = bitanScale;
			dt[i1].normalizationScale[2] = normScale;
		}
		if ( beat2 ) {
			maxArea[i2] = area;
			dt[i2].v2 = i3;
			dt[i2].v3 = i1;
			dt[i2].normalizationScale[0] = tanScale;
			dt[i2].normalizationScale[1] = bitanScale;
			dt[i2].normalizationScale[2] = normScale;
		}
		if ( beat3 ) {
			maxArea[i3] = area;
			dt[i3].v2 = i1;
			dt[i3].v3 = i2;
			dt[i3].normalizationScale[0] = tanScale;
			dt[i3].normalizationScale[1] = bitanScale;
			dt[i3].normalizationScale[2] = normScale;
		}
	}
}

/*
====================
R_DeriveUnsmoothedTangents

Uses the single largest area triangle for each vertex, instead of smoothing over all
====================
*/
void R_DeriveUnsmoothedTangents( srfTriangles_t *tri ) {
	if ( tri->tangentsCalculated ) {
		return;
	}

#if 1

	SIMDProcessor->DeriveUnsmoothedTangents( tri->verts, tri->dominantTris, tri->numVerts );

#else

	for ( int i = 0 ; i < tri->numVerts ; i++ ) {
		idVec3		temp;
		float		d0[5], d1[5];
		idDrawVert	*a, *b, *c;
		dominantTri_t	*dt = &tri->dominantTris[i];

		a = tri->verts + i;
		b = tri->verts + dt->v2;
		c = tri->verts + dt->v3;

		d0[0] = b->xyz[0] - a->xyz[0];
		d0[1] = b->xyz[1] - a->xyz[1];
		d0[2] = b->xyz[2] - a->xyz[2];
		d0[3] = b->st[0] - a->st[0];
		d0[4] = b->st[1] - a->st[1];

		d1[0] = c->xyz[0] - a->xyz[0];
		d1[1] = c->xyz[1] - a->xyz[1];
		d1[2] = c->xyz[2] - a->xyz[2];
		d1[3] = c->st[0] - a->st[0];
		d1[4] = c->st[1] - a->st[1];

		a->normal[0] = dt->normalizationScale[2] * ( d1[1] * d0[2] - d1[2] * d0[1] );
		a->normal[1] = dt->normalizationScale[2] * ( d1[2] * d0[0] - d1[0] * d0[2] );
		a->normal[2] = dt->normalizationScale[2] * ( d1[0] * d0[1] - d1[1] * d0[0] );

		a->tangents[0][0] = dt->normalizationScale[0] * ( d0[0] * d1[4] - d0[4] * d1[0] );
		a->tangents[0][1] = dt->normalizationScale[0] * ( d0[1] * d1[4] - d0[4] * d1[1] );
		a->tangents[0][2] = dt->normalizationScale[0] * ( d0[2] * d1[4] - d0[4] * d1[2] );

#ifdef DERIVE_UNSMOOTHED_BITANGENT
		// derive the bitangent for a completely orthogonal axis,
		// instead of using the texture T vector
		a->tangents[1][0] = dt->normalizationScale[1] * ( a->normal[2] * a->tangents[0][1] - a->normal[1] * a->tangents[0][2] );
		a->tangents[1][1] = dt->normalizationScale[1] * ( a->normal[0] * a->tangents[0][2] - a->normal[2] * a->tangents[0][0] );
		a->tangents[1][2] = dt->normalizationScale[1] * ( a->normal[1] * a->tangents[0][0] - a->normal[0] * a->tangents[0][1] );
#else
		// calculate the bitangent from the texture T vector
		a->tangents[1][0] = dt->normalizationScale[1] * ( d0[3] * d1[0] - d0[0] * d1[3] );
		a->tangents[1][1] = dt->normalizationScale[1] * ( d0[3] * d1[1] - d0[1] * d1[3] );
		a->tangents[1][2] = dt->normalizationScale[1] * ( d0[3] * d1[2] - d0[2] * d1[3] );
#endif
	}

#endif

	tri->tangentsCalculated = true;
}

/*
==================
R_DeriveTangents

This is called once for static surfaces, and every frame for deforming surfaces

Builds tangents, normals, and face planes
==================
*/
void R_DeriveTangents( srfTriangles_t *tri, bool allocFacePlanes ) {
	int				i;
	idPlane			*planes;

	if ( tri->dominantTris != NULL ) {
		R_DeriveUnsmoothedTangents( tri );
		return;
	}

	if ( tri->tangentsCalculated ) {
		return;
	}

	if ( triSurfWorkerResult != NULL ) {
		triSurfWorkerResult->tangentIndexes += tri->numIndexes;
	} else if ( RenderGeo_GetHooks().countTangentIndexes != NULL ) {
		RenderGeo_GetHooks().countTangentIndexes( tri->numIndexes );
	}

	if ( !tri->facePlanes && allocFacePlanes ) {
		R_AllocStaticTriSurfPlanes( tri, tri->numIndexes );
	}
	planes = tri->facePlanes;

#if 1

	OPENQ4_ALLOC16_SCRATCH( idPlane, scratchPlanes, !planes ? ( tri->numIndexes / 3 ) : 0 );
	if ( !planes ) {
		planes = scratchPlanes;
	}

	SIMDProcessor->DeriveTangents( planes, tri->verts, tri->numVerts, tri->indexes, tri->numIndexes );

#else

	for ( i = 0; i < tri->numVerts; i++ ) {
		tri->verts[i].normal.Zero();
		tri->verts[i].tangents[0].Zero();
		tri->verts[i].tangents[1].Zero();
	}

	for ( i = 0; i < tri->numIndexes; i += 3 ) {
		// make face tangents
		float		d0[5], d1[5];
		idDrawVert	*a, *b, *c;
		idVec3		temp, normal, tangents[2];

		a = tri->verts + tri->indexes[i + 0];
		b = tri->verts + tri->indexes[i + 1];
		c = tri->verts + tri->indexes[i + 2];

		d0[0] = b->xyz[0] - a->xyz[0];
		d0[1] = b->xyz[1] - a->xyz[1];
		d0[2] = b->xyz[2] - a->xyz[2];
		d0[3] = b->st[0] - a->st[0];
		d0[4] = b->st[1] - a->st[1];

		d1[0] = c->xyz[0] - a->xyz[0];
		d1[1] = c->xyz[1] - a->xyz[1];
		d1[2] = c->xyz[2] - a->xyz[2];
		d1[3] = c->st[0] - a->st[0];
		d1[4] = c->st[1] - a->st[1];

		// normal
		temp[0] = d1[1] * d0[2] - d1[2] * d0[1];
		temp[1] = d1[2] * d0[0] - d1[0] * d0[2];
		temp[2] = d1[0] * d0[1] - d1[1] * d0[0];
		VectorNormalizeFast2( temp, normal );

#ifdef USE_INVA
		float area = d0[3] * d1[4] - d0[4] * d1[3];
		float inva = area < 0.0f ? -1 : 1;		// was = 1.0f / area;

        temp[0] = (d0[0] * d1[4] - d0[4] * d1[0]) * inva;
        temp[1] = (d0[1] * d1[4] - d0[4] * d1[1]) * inva;
        temp[2] = (d0[2] * d1[4] - d0[4] * d1[2]) * inva;
		VectorNormalizeFast2( temp, tangents[0] );
        
        temp[0] = (d0[3] * d1[0] - d0[0] * d1[3]) * inva;
        temp[1] = (d0[3] * d1[1] - d0[1] * d1[3]) * inva;
        temp[2] = (d0[3] * d1[2] - d0[2] * d1[3]) * inva;
		VectorNormalizeFast2( temp, tangents[1] );
#else
        temp[0] = (d0[0] * d1[4] - d0[4] * d1[0]);
        temp[1] = (d0[1] * d1[4] - d0[4] * d1[1]);
        temp[2] = (d0[2] * d1[4] - d0[4] * d1[2]);
		VectorNormalizeFast2( temp, tangents[0] );
        
        temp[0] = (d0[3] * d1[0] - d0[0] * d1[3]);
        temp[1] = (d0[3] * d1[1] - d0[1] * d1[3]);
        temp[2] = (d0[3] * d1[2] - d0[2] * d1[3]);
		VectorNormalizeFast2( temp, tangents[1] );
#endif

		// sum up the tangents and normals for each vertex on this face
		for ( int j = 0 ; j < 3 ; j++ ) {
			vert = &tri->verts[tri->indexes[i+j]];
			vert->normal += normal;
			vert->tangents[0] += tangents[0];
			vert->tangents[1] += tangents[1];
		}

		if ( planes ) {
			planes->Normal() = normal;
			planes->FitThroughPoint( a->xyz );
			planes++;
		}
	}

#endif

#if 0

	if ( tri->silIndexes != NULL ) {
		for ( i = 0; i < tri->numVerts; i++ ) {
			tri->verts[i].normal.Zero();
		}
		for ( i = 0; i < tri->numIndexes; i++ ) {
			tri->verts[tri->silIndexes[i]].normal += planes[i/3].Normal();
		}
		for ( i = 0 ; i < tri->numIndexes ; i++ ) {
			tri->verts[tri->indexes[i]].normal = tri->verts[tri->silIndexes[i]].normal;
		}
	}

#else

	int *dupVerts = tri->dupVerts;
	idDrawVert *verts = tri->verts;

	// add the normal of a duplicated vertex (dupVerts[i*2+0]) to the canonical first vertex (dupVerts[i*2+1])
	for ( i = 0; i < tri->numDupVerts; i++ ) {
		verts[dupVerts[i*2+1]].normal += verts[dupVerts[i*2+0]].normal;
	}

	// copy summed canonical vertex normals back to duplicated vertices
	for ( i = 0; i < tri->numDupVerts; i++ ) {
		verts[dupVerts[i*2+0]].normal = verts[dupVerts[i*2+1]].normal;
	}

#endif

#if 0
	// sum up both sides of the mirrored verts
	// so the S vectors exactly mirror, and the T vectors are equal
	for ( i = 0 ; i < tri->numMirroredVerts ; i++ ) {
		idDrawVert	*v1, *v2;

		v1 = &tri->verts[ tri->numVerts - tri->numMirroredVerts + i ];
		v2 = &tri->verts[ tri->mirroredVerts[i] ];

		v1->tangents[0] -= v2->tangents[0];
		v1->tangents[1] += v2->tangents[1];

		v2->tangents[0] = vec3_origin - v1->tangents[0];
		v2->tangents[1] = v1->tangents[1];
	}
#endif

	// project the summed vectors onto the normal plane
	// and normalize.  The tangent vectors will not necessarily
	// be orthogonal to each other, but they will be orthogonal
	// to the surface normal.
#if 1

	SIMDProcessor->NormalizeTangents( tri->verts, tri->numVerts );

#else

	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		idDrawVert *vert = &tri->verts[i];

		VectorNormalizeFast2( vert->normal, vert->normal );

		// project the tangent vectors
		for ( int j = 0 ; j < 2 ; j++ ) {
			float d;

			d = vert->tangents[j] * vert->normal;
			vert->tangents[j] = vert->tangents[j] - d * vert->normal;
			VectorNormalizeFast2( vert->tangents[j], vert->tangents[j] );
		}
	}

#endif

	tri->tangentsCalculated = true;
	tri->facePlanesCalculated = ( tri->facePlanes != NULL );
}

/*
=================
R_RemoveDuplicatedTriangles

silIndexes must have already been calculated

silIndexes are used instead of indexes, because duplicated
triangles could have different texture coordinates.
=================
*/
void R_RemoveDuplicatedTriangles( srfTriangles_t *tri ) {
	if ( tri == NULL || tri->indexes == NULL || tri->silIndexes == NULL || tri->numIndexes < 3 ) {
		return;
	}

	const int numTris = tri->numIndexes / 3;
	idHashIndex hash( Max( 1024, idMath::CeilPowerOfTwo( numTris ) ), numTris );
	int c_removed = 0;
	int writeTri = 0;

	// check for completely duplicated triangles
	// any rotation of the triangle is still the same, but a mirroring
	// is considered different
	for ( int readTri = 0; readTri < numTris; ++readTri ) {
		const int srcBase = readTri * 3;
		int a = tri->silIndexes[srcBase + 0];
		int b = tri->silIndexes[srcBase + 1];
		int c = tri->silIndexes[srcBase + 2];

		// Canonicalize cyclic rotation lexicographically so all rotations
		// (including triangles with repeated indices) produce the same key.
		auto rotLess = []( int x0, int x1, int x2, int y0, int y1, int y2 ) -> bool {
			if ( x0 != y0 ) { return x0 < y0; }
			if ( x1 != y1 ) { return x1 < y1; }
			return x2 < y2;
		};
		int ca = a, cb = b, cc = c;
		if ( rotLess( b, c, a, ca, cb, cc ) ) {
			ca = b; cb = c; cc = a;
		}
		if ( rotLess( c, a, b, ca, cb, cc ) ) {
			ca = c; cb = a; cc = b;
		}
		const int hashKey = static_cast<int>(
			( static_cast<uint32_t>( ca ) * 73856093u ) ^
			( static_cast<uint32_t>( cb ) * 19349663u ) ^
			( static_cast<uint32_t>( cc ) * 83492791u ) );
		bool duplicate = false;
		for ( int h = hash.First( hashKey ); h >= 0; h = hash.Next( h ) ) {
			const int hBase = h * 3;
			const int ha = tri->silIndexes[hBase + 0];
			const int hb = tri->silIndexes[hBase + 1];
			const int hc = tri->silIndexes[hBase + 2];
			if ( ( ha == a && hb == b && hc == c ) ||
				 ( hb == a && hc == b && ha == c ) ||
				 ( hc == a && ha == b && hb == c ) ) {
				duplicate = true;
				break;
			}
		}
		if ( duplicate ) {
			c_removed++;
			continue;
		}

		if ( writeTri != readTri ) {
			const int dstBase = writeTri * 3;
			tri->indexes[dstBase + 0] = tri->indexes[srcBase + 0];
			tri->indexes[dstBase + 1] = tri->indexes[srcBase + 1];
			tri->indexes[dstBase + 2] = tri->indexes[srcBase + 2];
			tri->silIndexes[dstBase + 0] = a;
			tri->silIndexes[dstBase + 1] = b;
			tri->silIndexes[dstBase + 2] = c;
		}
		hash.Add( hashKey, writeTri );
		writeTri++;
	}

	tri->numIndexes = writeTri * 3;

	if ( c_removed ) {
		common->Printf( "removed %i duplicated triangles\n", c_removed );
	}

}

/*
=================
R_RemoveDegenerateTriangles

silIndexes must have already been calculated
=================
*/
void R_RemoveDegenerateTriangles( srfTriangles_t *tri ) {
	if ( tri == NULL || tri->indexes == NULL || tri->silIndexes == NULL || tri->numIndexes < 3 ) {
		return;
	}

	// check for completely degenerate triangles in a single O(N) compaction pass
	int c_removed = 0;
	int writeIdx = 0;
	for ( int i = 0; i + 2 < tri->numIndexes; i += 3 ) {
		const glIndex_t a = tri->silIndexes[i];
		const glIndex_t b = tri->silIndexes[i + 1];
		const glIndex_t c = tri->silIndexes[i + 2];
		if ( a == b || a == c || b == c ) {
			c_removed++;
			continue;
		}
		if ( writeIdx != i ) {
			tri->indexes[writeIdx + 0] = tri->indexes[i + 0];
			tri->indexes[writeIdx + 1] = tri->indexes[i + 1];
			tri->indexes[writeIdx + 2] = tri->indexes[i + 2];
			tri->silIndexes[writeIdx + 0] = a;
			tri->silIndexes[writeIdx + 1] = b;
			tri->silIndexes[writeIdx + 2] = c;
		}
		writeIdx += 3;
	}
	tri->numIndexes = writeIdx;

	// this doesn't free the memory used by the unused verts

	if ( c_removed ) {
		if ( triSurfWorkerResult != NULL ) {
			triSurfWorkerResult->removedDegenerate += c_removed;
		} else {
			common->Printf( "removed %i degenerate triangles\n", c_removed );
		}
	}
}

/*
=================
R_TestDegenerateTextureSpace
=================
*/
void R_TestDegenerateTextureSpace( srfTriangles_t *tri ) {
	int		c_degenerate;
	int		i;

	// check for triangles with a degenerate texture space
	c_degenerate = 0;
	for ( i = 0; i < tri->numIndexes; i += 3 ) {
		const idDrawVert &a = tri->verts[tri->indexes[i+0]];
		const idDrawVert &b = tri->verts[tri->indexes[i+1]];
		const idDrawVert &c = tri->verts[tri->indexes[i+2]];

		if ( a.st == b.st || b.st == c.st || c.st == a.st ) {
			c_degenerate++;
		}
	}

	if ( c_degenerate ) {
//		common->Printf( "%d triangles with a degenerate texture space\n", c_degenerate );
	}
}

/*
=================
R_RemoveUnusedVerts
=================
*/
void R_RemoveUnusedVerts( srfTriangles_t *tri ) {
	int		i;
	int		*mark;
	int		index;
	int		used;

	if ( tri == NULL || tri->numVerts <= 0 || tri->verts == NULL ) {
		return;
	}

	mark = (int *)R_ClearedStaticAlloc( tri->numVerts * sizeof( *mark ) );

	for ( i = 0 ; i < tri->numIndexes ; i++ ) {
		index = tri->indexes[i];
		if ( index < 0 || index >= tri->numVerts ) {
			R_StaticFree( mark );
			common->Error( "R_RemoveUnusedVerts: bad index" );
		}
		mark[ index ] = 1;

		if ( tri->silIndexes ) {
			index = tri->silIndexes[i];
			if ( index < 0 || index >= tri->numVerts ) {
				R_StaticFree( mark );
				common->Error( "R_RemoveUnusedVerts: bad index" );
			}
			mark[ index ] = 1;
		}
	}

	used = 0;
	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		if ( !mark[i] ) {
			continue;
		}
		mark[i] = used + 1;
		used++;
	}

	if ( used != tri->numVerts ) {
		const int oldNumVerts = tri->numVerts;
		for ( i = 0 ; i < tri->numIndexes ; i++ ) {
			tri->indexes[i] = mark[ tri->indexes[i] ] - 1;
			if ( tri->silIndexes ) {
				tri->silIndexes[i] = mark[ tri->silIndexes[i] ] - 1;
			}
		}
		tri->numVerts = used;

		for ( i = 0 ; i < oldNumVerts ; i++ ) {
			index = mark[ i ];
			if ( !index ) {
				continue;
			}
			tri->verts[ index - 1 ] = tri->verts[i];
		}

		// this doesn't realloc the arrays to save the memory used by the unused verts
	}

	R_StaticFree( mark );
}

/*
=================
R_MergeSurfaceList

Only deals with vertexes and indexes, not silhouettes, planes, etc.
Does NOT perform a cleanup triangles, so there may be duplicated verts in the result.
=================
*/
srfTriangles_t	*R_MergeSurfaceList( const srfTriangles_t **surfaces, int numSurfaces ) {
	srfTriangles_t	*newTri;
	const srfTriangles_t	*tri;
	int				i, j;
	int				totalVerts;
	int				totalIndexes;

	totalVerts = 0;
	totalIndexes = 0;
	for ( i = 0 ; i < numSurfaces ; i++ ) {
		totalVerts += surfaces[i]->numVerts;
		totalIndexes += surfaces[i]->numIndexes;
	}

	newTri = R_AllocStaticTriSurf();
	newTri->numVerts = totalVerts;
	newTri->numIndexes = totalIndexes;
	R_AllocStaticTriSurfVerts( newTri, newTri->numVerts );
	R_AllocStaticTriSurfIndexes( newTri, newTri->numIndexes );

	totalVerts = 0;
	totalIndexes = 0;
	for ( i = 0 ; i < numSurfaces ; i++ ) {
		tri = surfaces[i];
		if ( tri->numVerts > 0 ) {
			memcpy( newTri->verts + totalVerts, tri->verts, tri->numVerts * sizeof( *tri->verts ) );
		}
		for ( j = 0 ; j < tri->numIndexes ; j++ ) {
			newTri->indexes[ totalIndexes + j ] = totalVerts + tri->indexes[j];
		}
		totalVerts += tri->numVerts;
		totalIndexes += tri->numIndexes;
	}

	return newTri;
}

/*
=================
R_MergeTriangles

Only deals with vertexes and indexes, not silhouettes, planes, etc.
Does NOT perform a cleanup triangles, so there may be duplicated verts in the result.
=================
*/
srfTriangles_t	*R_MergeTriangles( const srfTriangles_t *tri1, const srfTriangles_t *tri2 ) {
	const srfTriangles_t	*tris[2];

	tris[0] = tri1;
	tris[1] = tri2;

	return R_MergeSurfaceList( tris, 2 );
}

/*
=================
R_ReverseTriangles

Lit two sided surfaces need to have the triangles actually duplicated,
they can't just turn on two sided lighting, because the normal and tangents
are wrong on the other sides.

This should be called before R_CleanupTriangles
=================
*/
void R_ReverseTriangles( srfTriangles_t *tri ) {
	int			i;

	// flip the normal on each vertex
	// If the surface is going to have generated normals, this won't matter,
	// but if it has explicit normals, this will keep it on the correct side
	for ( i = 0 ; i < tri->numVerts ; i++ ) {
		tri->verts[i].normal = vec3_origin - tri->verts[i].normal;
	}

	// flip the index order to make them back sided
	for ( i = 0 ; i < tri->numIndexes ; i+= 3 ) {
		glIndex_t	temp;

		temp = tri->indexes[ i + 0 ];
		tri->indexes[ i + 0 ] = tri->indexes[ i + 1 ];
		tri->indexes[ i + 1 ] = temp;
	}
}

/*
=================
R_CleanupTriangles

FIXME: allow createFlat and createSmooth normals, as well as explicit
=================
*/
void R_CleanupTriangles( srfTriangles_t *tri, bool createNormals, bool identifySilEdges, bool useUnsmoothedTangents ) {
	R_RangeCheckIndexes( tri );

	R_CreateSilIndexes( tri );

//	R_RemoveDuplicatedTriangles( tri );	// this may remove valid overlapped transparent triangles

	R_RemoveDegenerateTriangles( tri );

	R_TestDegenerateTextureSpace( tri );

//	R_RemoveUnusedVerts( tri );

	if ( identifySilEdges ) {
		R_IdentifySilEdges( tri, true );	// assume it is non-deformable, and omit coplanar edges
	}

	// bust vertexes that share a mirrored edge into separate vertexes
	R_DuplicateMirroredVertexes( tri );

	// optimize the index order (not working?)
//	R_OrderIndexes( tri->numIndexes, tri->indexes );

	R_CreateDupVerts( tri );

	R_BoundTriSurf( tri );

	if ( useUnsmoothedTangents ) {
		R_BuildDominantTris( tri );
		R_DeriveUnsmoothedTangents( tri );
	} else if ( !createNormals ) {
		R_DeriveFacePlanes( tri );
		R_DeriveTangentsWithoutNormals( tri );
	} else {
		R_DeriveTangents( tri );
	}
}

void R_CleanupTrianglesWorker( srfTriangles_t *tri, bool createNormals, bool identifySilEdges, bool useUnsmoothedTangents, triSurfCleanupResult_t &result ) {
	// Restores the thread's previous sink on every exit, including a
	// common->Error thrown from the cleanup, so it never keeps pointing at a
	// result that unwinding has destroyed.
	struct workerResultScope_t {
		triSurfCleanupResult_t *previous;
		explicit workerResultScope_t( triSurfCleanupResult_t *current ) : previous( triSurfWorkerResult ) {
			triSurfWorkerResult = current;
		}
		~workerResultScope_t() {
			triSurfWorkerResult = previous;
		}
		workerResultScope_t( const workerResultScope_t & ) = delete;
		workerResultScope_t &operator=( const workerResultScope_t & ) = delete;
	};

	result = {};
	workerResultScope_t scope( &result );
	R_CleanupTriangles( tri, createNormals, identifySilEdges, useUnsmoothedTangents );
}

void R_ReportCleanupTrianglesResult( const triSurfCleanupResult_t &result ) {
	if ( result.removedDegenerate > 0 ) {
		common->Printf( "removed %i degenerate triangles\n", result.removedDegenerate );
	}
	if ( result.maxSilEdgesExceeded ) {
		common->DWarning( "MAX_SIL_EDGES" );
	}
	if ( ( result.duplicatedEdges > 0 || result.tripledEdges > 0 ) &&
		RenderGeo_GetHooks().reportSilEdgeWarnings != NULL &&
		RenderGeo_GetHooks().reportSilEdgeWarnings() ) {
		common->DWarning( "%i duplicated edge directions, %i tripled edges", result.duplicatedEdges, result.tripledEdges );
	}
	if ( result.tangentIndexes > 0 && RenderGeo_GetHooks().countTangentIndexes != NULL ) {
		RenderGeo_GetHooks().countTangentIndexes( result.tangentIndexes );
	}
}

/*
===================================================================================

DEFORMED SURFACES

===================================================================================
*/

/*
===================
R_BuildDeformInfo
===================
*/
deformInfo_t *R_BuildDeformInfo( int numVerts, const idDrawVert *verts, int numIndexes, const int *indexes, bool useUnsmoothedTangents ) {
	deformInfo_t	*deform;
	srfTriangles_t	tri;
	int				i;

	memset( &tri, 0, sizeof( tri ) );

	tri.numVerts = numVerts;
	R_AllocStaticTriSurfVerts( &tri, tri.numVerts );
	if ( tri.numVerts > 0 ) {
		SIMDProcessor->Memcpy( tri.verts, verts, tri.numVerts * sizeof( tri.verts[0] ) );
	}

	tri.numIndexes = numIndexes;
	R_AllocStaticTriSurfIndexes( &tri, tri.numIndexes );

	// don't memcpy, so we can change the index type from int to short without changing the interface
	for ( i = 0 ; i < tri.numIndexes ; i++ ) {
		tri.indexes[i] = indexes[i];
	}

	R_RangeCheckIndexes( &tri );
	R_CreateSilIndexes( &tri );

// should we order the indexes here?

//	R_RemoveDuplicatedTriangles( &tri );
//	R_RemoveDegenerateTriangles( &tri );
//	R_RemoveUnusedVerts( &tri );
	R_IdentifySilEdges( &tri, false );			// we cannot remove coplanar edges, because
												// they can deform to silhouettes

	R_DuplicateMirroredVertexes( &tri );		// split mirror points into multiple points

	R_CreateDupVerts( &tri );

	if ( useUnsmoothedTangents ) {
		R_BuildDominantTris( &tri );
	}

	deform = (deformInfo_t *)R_ClearedStaticAlloc( sizeof( *deform ) );

	deform->numSourceVerts = numVerts;
	deform->numOutputVerts = tri.numVerts;

	deform->numIndexes = numIndexes;
	deform->indexes = tri.indexes;

	deform->silIndexes = tri.silIndexes;

	deform->numSilEdges = tri.numSilEdges;
	deform->silEdges = tri.silEdges;

	deform->dominantTris = tri.dominantTris;

	deform->numMirroredVerts = tri.numMirroredVerts;
	deform->mirroredVerts = tri.mirroredVerts;

	deform->numDupVerts = tri.numDupVerts;
	deform->dupVerts = tri.dupVerts;

	if ( tri.verts ) {
		triVertexAllocator.Free( tri.verts );
	}

	if ( tri.facePlanes ) {
		triPlaneAllocator.Free( tri.facePlanes );
	}

	return deform;
}

/*
===================
R_AllocDeformInfo

Allocates a deformInfo_t with the given counts without running any derivation.
Used by the generated-cache readers, whose payloads already carry the fully
range-validated derived arrays; re-deriving them only to overwrite the results
with the cached bytes wasted the cache hit. Array NULL-ness matches
R_BuildDeformInfo exactly: the allocators return NULL for Alloc(0), so
R_FreeDeformInfo and R_FreeStaticTriSurf behave identically.
If the derivation in R_BuildDeformInfo ever changes, bump
MD5_MODEL_GENERATED_CACHE_PARSER_VERSION and
STATIC_MODEL_GENERATED_CACHE_PARSER_VERSION so stale payloads regenerate.
===================
*/
deformInfo_t *R_AllocDeformInfo( int numSourceVerts, int numOutputVerts, int numIndexes,
								 int numMirroredVerts, int numDupVerts, int numSilEdges,
								 bool allocDominantTris ) {
	deformInfo_t *deform = (deformInfo_t *)R_ClearedStaticAlloc( sizeof( *deform ) );

	deform->numSourceVerts = numSourceVerts;
	deform->numOutputVerts = numOutputVerts;

	deform->numIndexes = numIndexes;
	deform->indexes = triIndexAllocator.Alloc( numIndexes );
	deform->silIndexes = triSilIndexAllocator.Alloc( numIndexes );

	deform->numMirroredVerts = numMirroredVerts;
	deform->mirroredVerts = triMirroredVertAllocator.Alloc( numMirroredVerts );

	deform->numDupVerts = numDupVerts;
	deform->dupVerts = triDupVertAllocator.Alloc( numDupVerts * 2 );

	deform->numSilEdges = numSilEdges;
	deform->silEdges = triSilEdgeAllocator.Alloc( numSilEdges );

	deform->dominantTris = allocDominantTris ? triDominantTrisAllocator.Alloc( numOutputVerts ) : NULL;

	return deform;
}

/*
===================
R_FreeDeformInfo
===================
*/
void R_FreeDeformInfo( deformInfo_t *deformInfo ) {
	if ( deformInfo == NULL ) {
		return;
	}
	if ( deformInfo->indexes != NULL ) {
		triIndexAllocator.Free( deformInfo->indexes );
	}
	if ( deformInfo->silIndexes != NULL ) {
		triSilIndexAllocator.Free( deformInfo->silIndexes );
	}
	if ( deformInfo->silEdges != NULL ) {
		triSilEdgeAllocator.Free( deformInfo->silEdges );
	}
	if ( deformInfo->dominantTris != NULL ) {
		triDominantTrisAllocator.Free( deformInfo->dominantTris );
	}
	if ( deformInfo->mirroredVerts != NULL ) {
		triMirroredVertAllocator.Free( deformInfo->mirroredVerts );
	}
	if ( deformInfo->dupVerts != NULL ) {
		triDupVertAllocator.Free( deformInfo->dupVerts );
	}
	R_StaticFree( deformInfo );
}

/*
===================
R_DeformInfoMemoryUsed
===================
*/
int R_DeformInfoMemoryUsed( deformInfo_t *deformInfo ) {
	int total = 0;

	if ( deformInfo == NULL ) {
		return total;
	}

	if ( deformInfo->indexes != NULL ) {
		total += deformInfo->numIndexes * sizeof( deformInfo->indexes[0] );
	}
	if ( deformInfo->silIndexes != NULL ) {
		total += deformInfo->numIndexes * sizeof( deformInfo->silIndexes[0] );
	}
	if ( deformInfo->silEdges != NULL ) {
		total += deformInfo->numSilEdges * sizeof( deformInfo->silEdges[0] );
	}
	if ( deformInfo->dominantTris != NULL ) {
		total += deformInfo->numOutputVerts * sizeof( deformInfo->dominantTris[0] );
	}
	if ( deformInfo->mirroredVerts != NULL ) {
		total += deformInfo->numMirroredVerts * sizeof( deformInfo->mirroredVerts[0] );
	}
	if ( deformInfo->dupVerts != NULL ) {
		total += deformInfo->numDupVerts * 2 * sizeof( deformInfo->dupVerts[0] );
	}

	total += sizeof( *deformInfo );
	return total;
}
