// Compile the production triangle-surface release (R_ReallyFreeStaticTriSurf),
// the light-tris borrows (R_ReferenceStaticTriSurfVerts/Indexes) and the
// deferred drain (R_FreeDeferredTriSurfs) against tracking allocators.
//
// A light interaction surface borrows the verts of its ambient surface, and its
// indexes and sil edges when it uses them whole. In every order the deferred
// lists allow, each block must be released exactly once, by its owner; an
// owner freed before its light tris must keep every array they draw from until
// the last of them is released; and no light tris may read its ambient surface
// once that surface has been released.
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

// the engine builds with the retail MD5R ABI
#define Q4SDK_MD5R

typedef int glIndex_t;
struct idDrawVert { float xyz[3]; };
struct rvSilTraceVertT { float xyzw[4]; };
struct silEdge_t { int p1, p2, v1, v2; };
struct idPlane { float abcd[4]; };
struct dominantTri_t { int v2, v3; float normalizationScale[3]; };
struct shadowCache_t { float xyzw[4]; };
struct idVec3 { float x, y, z; };
struct rvMesh { int unused; };

struct srfTriangles_t;
static bool SurfaceLive( const srfTriangles_t *tri );
static void Fail( const std::string &message );

// A surface pointer that reports any read through a released surface.
class SurfaceRef {
public:
	SurfaceRef() = default;
	SurfaceRef &operator=( srfTriangles_t *tri ) {
		target = tri;
		return *this;
	}
	operator srfTriangles_t *() const {
		return target;
	}
	srfTriangles_t *operator->() const {
		if ( target == NULL ) {
			Fail( "read through a null surface pointer" );
		} else if ( !SurfaceLive( target ) ) {
			Fail( "read through a released surface" );
		}
		return target;
	}
private:
	srfTriangles_t *target;
};

// The srfTriangles_t fields the production functions touch.
struct srfTriangles_t {
	bool						deformedSurface;
	int							numVerts;
	idDrawVert *				verts;
	rvSilTraceVertT *			silTraceVerts;
	rvSilTraceVertT *			silTraceVertsAlloc;
	int							numAllocedSilTraceVerts;
	int							numIndexes;
	glIndex_t *					indexes;
	glIndex_t *					silIndexes;
	int							numMirroredVerts;
	int *						mirroredVerts;
	int							numDupVerts;
	int *						dupVerts;
	int							numSilEdges;
	silEdge_t *					silEdges;
	idPlane *					facePlanes;
	dominantTri_t *				dominantTris;
	shadowCache_t *				shadowVertexes;
	SurfaceRef					ambientSurface;
	srfTriangles_t *			nextDeferredFree;
	rvMesh *					primBatchMesh;
	float *						skinToModelTransforms;
	float *						skinToModelTransformsAlloc;
	int							numSkinToModelTransforms;
	int							numAllocedSkinToModelTransforms;
	int							numAllocedVerts;
	int							numAllocedIndices;
	int							referenceCount;
	bool						deferredOwnerFree;
	SurfaceRef					topAmbientSurface;
	int							myID;
	float *						gpuSkinningJointPalette;
	float *						gpuSkinningJointPaletteAlloc;
	int							numGpuSkinningJoints;
	int							numGpuSkinningJointPaletteAllocJoints;
	idVec3 *					previousPositions;
	int							numPreviousPositions;
};

struct frameData_t {
	srfTriangles_t *			firstDeferredFreeTriSurf;
	srfTriangles_t *			lastDeferredFreeTriSurf;
};

static std::string					currentScenario;
static std::vector<std::string>		failures;
static int							scenarioCount;

static void Fail( const std::string &message ) {
	failures.push_back( currentScenario + ": " + message );
}

static void Expect( bool condition, const char *message ) {
	if ( !condition ) {
		Fail( message );
	}
}

// Released blocks stay allocated (quarantined), so a stale pointer can never
// reach a recycled block; releasing a block that is not held is reported.
template< class T >
class TrackingAlloc {
public:
	explicit TrackingAlloc( const char *allocatorName ) : name( allocatorName ) {}

	T *Alloc( int count ) {
		T *block = static_cast<T *>( std::calloc( count > 0 ? static_cast<size_t>( count ) : 1u, sizeof( T ) ) );
		live.insert( block );
		blocks.push_back( block );
		return block;
	}

	void Free( T *block ) {
		if ( block == NULL ) {
			return;
		}
		if ( live.erase( block ) == 0 ) {
			Fail( std::string( name ) + " released a block it does not hold (double or foreign free)" );
		}
	}

	bool Live( const T *block ) const { return live.count( block ) != 0; }

	void Finish() {
		if ( !live.empty() ) {
			Fail( std::string( name ) + " still holds " + std::to_string( live.size() ) + " block(s) (leak)" );
		}
		for ( T *block : blocks ) {
			std::free( block );
		}
		blocks.clear();
		live.clear();
	}

private:
	const char *			name;
	std::set<const T *>		live;
	std::vector<T *>		blocks;
};

class SurfaceAlloc {
public:
	srfTriangles_t *Alloc( void ) {
		srfTriangles_t *tri = static_cast<srfTriangles_t *>( std::calloc( 1, sizeof( srfTriangles_t ) ) );
		live.insert( tri );
		surfaces.push_back( tri );
		return tri;
	}

	void Free( srfTriangles_t *tri ) {
		if ( live.erase( tri ) == 0 ) {
			Fail( "srfTrianglesAllocator released a surface twice" );
			return;
		}
		for ( const srfTriangles_t *other : live ) {
			if ( other->topAmbientSurface == tri ) {
				Fail( "srfTrianglesAllocator released an owner that a counted referrer still points at" );
			}
		}
		// a released surface reads as garbage from now on, as recycled memory would
		std::memset( static_cast<void *>( tri ), 0xA5, sizeof( *tri ) );
	}

	bool Live( const srfTriangles_t *tri ) const { return live.count( tri ) != 0; }

	void Finish() {
		if ( !live.empty() ) {
			Fail( "srfTrianglesAllocator still holds " + std::to_string( live.size() ) + " surface(s) (leak)" );
		}
		for ( srfTriangles_t *tri : surfaces ) {
			std::free( tri );
		}
		surfaces.clear();
		live.clear();
	}

private:
	std::set<const srfTriangles_t *>	live;
	std::vector<srfTriangles_t *>		surfaces;
};

static TrackingAlloc<idDrawVert>		triVertexAllocator( "triVertexAllocator" );
static TrackingAlloc<glIndex_t>			triIndexAllocator( "triIndexAllocator" );
static TrackingAlloc<shadowCache_t>		triShadowVertexAllocator( "triShadowVertexAllocator" );
static TrackingAlloc<idPlane>			triPlaneAllocator( "triPlaneAllocator" );
static TrackingAlloc<glIndex_t>			triSilIndexAllocator( "triSilIndexAllocator" );
static TrackingAlloc<silEdge_t>			triSilEdgeAllocator( "triSilEdgeAllocator" );
static TrackingAlloc<dominantTri_t>		triDominantTrisAllocator( "triDominantTrisAllocator" );
static TrackingAlloc<int>				triMirroredVertAllocator( "triMirroredVertAllocator" );
static TrackingAlloc<int>				triDupVertAllocator( "triDupVertAllocator" );
static TrackingAlloc<float>				gpuSkinningJointPaletteAllocator( "gpuSkinningJointPaletteAllocator" );
static TrackingAlloc<rvSilTraceVertT>	silTraceVertexAllocator( "silTraceVertexAllocator" );
static TrackingAlloc<float>				skinToModelTransformAllocator( "skinToModelTransformAllocator" );
static SurfaceAlloc						srfTrianglesAllocator;
static std::atomic<int>					triSurfReferenceId{ 0 };

static bool SurfaceLive( const srfTriangles_t *tri ) {
	return srfTrianglesAllocator.Live( tri );
}

static void Mem_Free16( void *block ) {
	std::free( block );
}

// vertex caches are renderer-owned and not under test
static void R_FreeStaticTriSurfVertexCaches( srfTriangles_t * ) {
}

// the borrower takes the palette pointer but never the allocation
static void R_ReferenceStaticGpuSkinning( srfTriangles_t *tri, const srfTriangles_t *reference ) {
	tri->gpuSkinningJointPaletteAlloc = NULL;
	tri->numGpuSkinningJointPaletteAllocJoints = 0;
	tri->gpuSkinningJointPalette = reference->gpuSkinningJointPalette;
	tri->numGpuSkinningJoints = reference->numGpuSkinningJoints;
}

void R_ReallyFreeStaticTriSurf( srfTriangles_t *tri );
void R_ReferenceStaticTriSurfVerts( srfTriangles_t *tri, const srfTriangles_t *reference );
void R_ReferenceStaticTriSurfIndexes( srfTriangles_t *tri, const srfTriangles_t *reference );
void R_FreeDeferredTriSurfs( frameData_t *frame );

// @PRODUCTION_REFERENCE@

// @PRODUCTION_FREE@

// @PRODUCTION_DRAIN@

enum surfaceKind_t {
	SURFACE_CLASSIC,		// static or MD5 surface, every array in a tri allocator
	SURFACE_STATIC_MD5R,	// MD5R prim-batch surface with its own sil-trace verts
	SURFACE_PACKED_MD5R,	// dynamic packed MD5R surface, sil edges in model memory
	SURFACE_KIND_COUNT
};

static const char *const surfaceKindNames[SURFACE_KIND_COUNT] = { "classic", "static MD5R", "packed MD5R" };

// packed MD5R sil edges live in the model, never in a tri allocator
static silEdge_t	modelSilEdges[4];
static rvMesh		primBatchMesh;

// The blocks an ambient surface owns, recorded when it is built: once it is
// released its own fields read as garbage.
struct ambient_t {
	srfTriangles_t *	tri;
	idDrawVert *		verts;
	glIndex_t *			indexes;
	glIndex_t *			silIndexes;
	silEdge_t *			silEdges;
	idPlane *			facePlanes;
	dominantTri_t *		dominantTris;
	rvSilTraceVertT *	silTraceVerts;
	float *				skinToModelTransforms;
	float *				palette;
};

static ambient_t MakeAmbient( surfaceKind_t kind, bool withVerts = true ) {
	ambient_t ambient = {};
	srfTriangles_t *tri = srfTrianglesAllocator.Alloc();
	ambient.tri = tri;
	tri->numVerts = 8;
	if ( withVerts ) {
		tri->verts = ambient.verts = triVertexAllocator.Alloc( 8 );
		tri->numAllocedVerts = 8;
	}
	tri->numIndexes = 12;
	tri->indexes = ambient.indexes = triIndexAllocator.Alloc( 12 );
	tri->numAllocedIndices = 12;
	tri->numSilEdges = 4;
	tri->gpuSkinningJointPaletteAlloc = ambient.palette = gpuSkinningJointPaletteAllocator.Alloc( 24 );
	tri->gpuSkinningJointPalette = tri->gpuSkinningJointPaletteAlloc;
	tri->numGpuSkinningJoints = 2;
	tri->numGpuSkinningJointPaletteAllocJoints = 2;
	if ( kind == SURFACE_PACKED_MD5R ) {
		// owns only its draw indexes and its sil-trace and transform arrays
		tri->deformedSurface = true;
		tri->silEdges = modelSilEdges;
		tri->skinToModelTransformsAlloc = ambient.skinToModelTransforms = skinToModelTransformAllocator.Alloc( 16 );
		tri->skinToModelTransforms = tri->skinToModelTransformsAlloc;
		tri->numSkinToModelTransforms = 1;
		tri->numAllocedSkinToModelTransforms = 1;
	} else {
		tri->silIndexes = ambient.silIndexes = triSilIndexAllocator.Alloc( 12 );
		tri->silEdges = ambient.silEdges = triSilEdgeAllocator.Alloc( 4 );
		tri->facePlanes = ambient.facePlanes = triPlaneAllocator.Alloc( 4 );
		tri->dominantTris = ambient.dominantTris = triDominantTrisAllocator.Alloc( 8 );
	}
	if ( kind != SURFACE_CLASSIC ) {
		tri->primBatchMesh = &primBatchMesh;
		tri->silTraceVertsAlloc = ambient.silTraceVerts = silTraceVertexAllocator.Alloc( 8 );
		tri->silTraceVerts = tri->silTraceVertsAlloc;
		tri->numAllocedSilTraceVerts = 8;
	}
	return ambient;
}

// As R_CreateLightTris builds them: the prim-batch surface shares the sil edges,
// sil-trace verts and transforms and packs its own indexes, while the flat
// surface references the ambient indexes when every triangle is lit. A packed
// MD5R surface the retail builder rejects keeps the shared arrays and takes the
// flat path.
static srfTriangles_t *MakeLightTris( const ambient_t &ambient, bool referenceIndexes, bool flatFallback = false ) {
	srfTriangles_t *source = ambient.tri;
	srfTriangles_t *tri = srfTrianglesAllocator.Alloc();
	tri->ambientSurface = source;
	tri->numVerts = source->numVerts;
	R_ReferenceStaticTriSurfVerts( tri, source );
	if ( source->primBatchMesh != NULL ) {
		tri->primBatchMesh = source->primBatchMesh;
		tri->silTraceVerts = source->silTraceVerts;
		tri->silEdges = source->silEdges;
		tri->numSilEdges = source->numSilEdges;
		tri->skinToModelTransforms = source->skinToModelTransforms;
		tri->skinToModelTransformsAlloc = NULL;
		tri->numSkinToModelTransforms = source->numSkinToModelTransforms;
		if ( !flatFallback ) {
			tri->indexes = triIndexAllocator.Alloc( 6 );
			tri->numAllocedIndices = 6;
			tri->numIndexes = 6;
			return tri;
		}
	}
	if ( referenceIndexes ) {
		R_ReferenceStaticTriSurfIndexes( tri, source );
		tri->numIndexes = source->numIndexes;
	} else {
		tri->indexes = triIndexAllocator.Alloc( 6 );
		tri->numAllocedIndices = 6;
		tri->numIndexes = 6;
	}
	return tri;
}

static bool AmbientWhole( const ambient_t &ambient ) {
	return srfTrianglesAllocator.Live( ambient.tri )
		&& ( ambient.verts == NULL || triVertexAllocator.Live( ambient.verts ) )
		&& triIndexAllocator.Live( ambient.indexes )
		&& ( ambient.silIndexes == NULL || triSilIndexAllocator.Live( ambient.silIndexes ) )
		&& ( ambient.silEdges == NULL || triSilEdgeAllocator.Live( ambient.silEdges ) )
		&& ( ambient.facePlanes == NULL || triPlaneAllocator.Live( ambient.facePlanes ) )
		&& ( ambient.dominantTris == NULL || triDominantTrisAllocator.Live( ambient.dominantTris ) )
		&& ( ambient.silTraceVerts == NULL || silTraceVertexAllocator.Live( ambient.silTraceVerts ) )
		&& ( ambient.skinToModelTransforms == NULL || skinToModelTransformAllocator.Live( ambient.skinToModelTransforms ) )
		&& gpuSkinningJointPaletteAllocator.Live( ambient.palette )
		&& ambient.tri->verts == ambient.verts
		&& ambient.tri->indexes == ambient.indexes
		&& ambient.tri->silTraceVerts == ambient.silTraceVerts
		&& ambient.tri->skinToModelTransforms == ambient.skinToModelTransforms
		&& ambient.tri->gpuSkinningJointPalette == ambient.palette;
}

// one deferred list, appended in order as R_GeoDeferFree does
static void Drain( std::initializer_list<srfTriangles_t *> tris ) {
	frameData_t frame = {};
	for ( srfTriangles_t *tri : tris ) {
		tri->nextDeferredFree = NULL;
		if ( frame.lastDeferredFreeTriSurf != NULL ) {
			frame.lastDeferredFreeTriSurf->nextDeferredFree = tri;
		} else {
			frame.firstDeferredFreeTriSurf = tri;
		}
		frame.lastDeferredFreeTriSurf = tri;
	}
	R_FreeDeferredTriSurfs( &frame );
	Expect( frame.firstDeferredFreeTriSurf == NULL && frame.lastDeferredFreeTriSurf == NULL,
		"the drained list is left empty" );
}

static void Begin( surfaceKind_t kind, const char *name ) {
	currentScenario = std::string( surfaceKindNames[kind] ) + ", " + name;
	++scenarioCount;
}

static void Finish( void ) {
	triVertexAllocator.Finish();
	triIndexAllocator.Finish();
	triShadowVertexAllocator.Finish();
	triPlaneAllocator.Finish();
	triSilIndexAllocator.Finish();
	triSilEdgeAllocator.Finish();
	triDominantTrisAllocator.Finish();
	triMirroredVertAllocator.Finish();
	triDupVertAllocator.Finish();
	gpuSkinningJointPaletteAllocator.Finish();
	silTraceVertexAllocator.Finish();
	skinToModelTransformAllocator.Finish();
	srfTrianglesAllocator.Finish();
}

int main( void ) {
	for ( int k = 0; k < SURFACE_KIND_COUNT; ++k ) {
		const surfaceKind_t kind = static_cast<surfaceKind_t>( k );
		{
			Begin( kind, "light tris before the ambient surface" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *lit = MakeLightTris( ambient, true );
			Drain( { lit, ambient.tri } );
			Finish();
		}
		{
			Begin( kind, "ambient surface before its light tris" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *lit = MakeLightTris( ambient, true );
			Drain( { ambient.tri, lit } );
			Finish();
		}
		{
			Begin( kind, "ambient surface drained a batch early" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *lit = MakeLightTris( ambient, true );
			Drain( { ambient.tri } );
			Expect( AmbientWhole( ambient ), "an owner freed under a light tris keeps every array" );
			Expect( lit->verts == ambient.verts, "the light tris still draws the owner's verts" );
			Drain( { lit } );
			Finish();
		}
		{
			Begin( kind, "two light tris in different batches" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *first = MakeLightTris( ambient, true );
			srfTriangles_t *second = MakeLightTris( ambient, false );
			Drain( { ambient.tri, first } );
			Expect( AmbientWhole( ambient ), "the owner outlives its remaining light tris" );
			Drain( { second } );
			Finish();
		}
		{
			Begin( kind, "light tris with their own indexes around the ambient surface" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *first = MakeLightTris( ambient, false );
			srfTriangles_t *second = MakeLightTris( ambient, true );
			Drain( { first, ambient.tri, second } );
			Finish();
		}
		{
			Begin( kind, "light tris released at once" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *lit = MakeLightTris( ambient, true );
			R_ReallyFreeStaticTriSurf( lit );
			Expect( AmbientWhole( ambient ), "releasing a light tris leaves its owner untouched" );
			Expect( ambient.tri->referenceCount == 0 && !ambient.tri->deferredOwnerFree,
				"releasing a light tris returns its reference" );
			Drain( { ambient.tri } );
			Finish();
		}
		{
			Begin( kind, "ambient surface released at once under its light tris" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *lit = MakeLightTris( ambient, true );
			R_ReallyFreeStaticTriSurf( ambient.tri );
			Expect( AmbientWhole( ambient ), "an owner released under a light tris keeps every array" );
			R_ReallyFreeStaticTriSurf( lit );
			Finish();
		}
		if ( kind != SURFACE_CLASSIC ) {
			Begin( kind, "rejected prim-batch build on the flat path, ambient first" );
			ambient_t ambient = MakeAmbient( kind );
			srfTriangles_t *lit = MakeLightTris( ambient, true, true );
			Drain( { ambient.tri } );
			Expect( AmbientWhole( ambient ), "the owner keeps the arrays the flat light tris shares" );
			Drain( { lit } );
			Finish();
		}
	}
	{
		Begin( SURFACE_PACKED_MD5R, "ambient surface without CPU verts drained a batch early" );
		ambient_t ambient = MakeAmbient( SURFACE_PACKED_MD5R, false );
		srfTriangles_t *lit = MakeLightTris( ambient, true );
		Drain( { ambient.tri } );
		Expect( AmbientWhole( ambient ), "an owner without verts still outlives its light tris" );
		Drain( { lit } );
		Finish();
	}

	for ( const std::string &failure : failures ) {
		std::printf( "FAIL %s\n", failure.c_str() );
	}
	if ( !failures.empty() ) {
		return 1;
	}
	std::printf( "triangle-surface ownership: %d scenarios passed\n", scenarioCount );
	return 0;
}
