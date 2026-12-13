// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan Hardware Ray Tracing Core (RT-02):
	- Bindless 2D texture array (generation-tracked, PARTIALLY_BOUND)
	- Persistent static geometry pool (device-local + VMA virtual allocator + BDA)
	- Per-frame dynamic geometry & previous-position history
	- Static BLAS cache with async compaction & LRU memory budget
	- Dynamic BLAS pool with refit/rebuild selection
	- Per-view TLAS, material table, light table, emissive triangle CDF
	- Automatic Rule 6 light calibration & fallback recovery

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"
#include "../RayTracingScene.h"
#include "../BlueNoiseCore.h"

#undef snprintf
#undef vsnprintf
#ifndef INT_MAX
#define INT_MAX		2147483647
#endif
#ifndef INT_MIN
#define INT_MIN		( -2147483647 - 1 )
#endif
#ifndef UINT_MAX
#define UINT_MAX	0xffffffffu
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "volk.h"
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "VulkanGpuFrameTiming.h"
#include "vk_Image.h"
#include "vk_ExecutorHooks.h"
#include "vk_RayTracing.h"

static_assert( sizeof( vkRTVertex_t ) == 64, "vkRTVertex_t must match GLSL RTVertex" );
static_assert( sizeof( vkRTInstanceDesc_t ) == 64, "vkRTInstanceDesc_t must match GLSL RTInstanceDesc" );
static_assert( sizeof( vkRTMaterial_t ) == 128, "vkRTMaterial_t must match GLSL RTMaterial" );
static_assert( sizeof( vkRTLight_t ) == 160, "vkRTLight_t must match GLSL RTLight" );
static_assert( sizeof( vkRTEmissiveTri_t ) == 64, "vkRTEmissiveTri_t must match GLSL RTEmissiveTri" );
static_assert( sizeof( vkRTFrameParams_t ) == 464, "vkRTFrameParams_t must match GLSL RTFrameParams" );
static_assert( sizeof( vkRTLightGridCell_t ) == 128, "vkRTLightGridCell_t must match GLSL RTLightGridCell" );
static_assert( sizeof( vkRTIrradCacheCell_t ) == 32, "vkRTIrradCacheCell_t must match GLSL RTIrradCacheCell" );
static_assert( sizeof( vkRTShadowDrawBlock_t ) == 144, "vkRTShadowDrawBlock_t size mismatch" );

// Capacities (sized for 8 GB RTX 4060 class within 256 MiB RT memory budget)
static const uint32_t RT_STATIC_VERT_POOL_BYTES   = 24u * 1024u * 1024u; // ~393K static vertices
static const uint32_t RT_STATIC_INDEX_POOL_BYTES  =  6u * 1024u * 1024u; // ~1.57M static indices
static const uint32_t RT_DYNAMIC_VERT_POOL_BYTES  = 12u * 1024u * 1024u; // ~196K dynamic verts/frame
static const uint32_t RT_DYNAMIC_INDEX_POOL_BYTES =  3u * 1024u * 1024u; // ~786K dynamic indices/frame
static const uint32_t RT_STAGING_RING_BYTES       = 12u * 1024u * 1024u; // per-slot static staging
static const uint32_t RT_SCRATCH_BUFFER_BYTES     = 16u * 1024u * 1024u; // reusable AS scratch
static const uint32_t RT_MAX_INSTANCES            = 4096u;
static const uint32_t RT_MAX_MATERIALS            = 4096u;
static const uint32_t RT_MAT_DEDUP_SLOTS          = 8192u; // power-of-2 (>= 2 * RT_MAX_MATERIALS)
static const uint32_t RT_MAX_LIGHTS               = 512u;
static const uint32_t RT_MAX_EMISSIVE_TRIS        = 16384u;
static const uint32_t RT_SHADOW_DRAW_RING_BYTES   = 4u * 1024u * 1024u;
static const uint32_t RT_MAX_COMPACT_QUERIES      = 1024u;
static const uint32_t RT_MAX_NEW_STATIC_PER_FRAME = 1024u;
static const uint32_t RT_STATIC_BUILD_BATCH_CAP   = 256u;
static const uint32_t RT_DYN_BUILD_BATCH_CAP      = 64u;
static const uint32_t RT_MAX_DYNAMIC_BLAS_PER_SLOT = 512u;
static const uint64_t RT_DYNAMIC_BLAS_IDLE_FRAMES = 120ull;
// Dynamic BLAS key namespaces in bits 60-63 (surface pointer keys leave them
// clear). Frame-temporary keys are slot positions, never one surface's
// identity, so their slots always take a full build.
static const uint64_t RT_DYN_KEY_GUI_QUAD         = 1ull << 60;
static const uint64_t RT_DYN_KEY_FRAME_TEMP       = 2ull << 60;
static const uint64_t RT_DYN_KEY_NAMESPACE_MASK   = 15ull << 60;

static idCVar r_rtPrebuildWorldBlas( "r_rtPrebuildWorldBlas", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE,
	"pre-build and compact static .proc world BLASes during level load when r_rayTracing > 0" );

struct vkRTBuffer_t {
	VkBuffer        buffer;
	VmaAllocation   allocation;
	void *          mapped;
	VkDeviceAddress address;
	VkDeviceSize    size;
	bool            hostCoherent;
	bool            deviceLocal;
};

struct vkRTMatDedupKey_t {
	const idMaterial *material;
	const float *     regs;
	bool              isSurfaceGui;

	bool operator==( const vkRTMatDedupKey_t &o ) const {
		return material == o.material && regs == o.regs && isSurfaceGui == o.isSurfaceGui;
	}
};

struct vkRTMatDedupHash_t {
	size_t operator()( const vkRTMatDedupKey_t &k ) const {
		uint64_t h = reinterpret_cast<uintptr_t>( k.material ) * 11400714819323198485ull;
		h ^= reinterpret_cast<uintptr_t>( k.regs ) * 14029467366897019727ull;
		h ^= k.isSurfaceGui ? 0x9E3779B97F4A7C15ull : 0ull;
		return static_cast<size_t>( h ^ ( h >> 33 ) );
	}
};

struct vkRTMatDedupVal_t {
	uint32_t matIdx;
	bool     alphaTest;
	bool     translucent;
	bool     emissive;
};

struct vkRTMatDedupSlot_t {
	uint32_t          gen;
	vkRTMatDedupKey_t key;
	vkRTMatDedupVal_t val;
};

struct vkRTStaticGeoKey_t {
	uint64_t ptr;
	uint64_t cacheSerial;
	uint32_t numVerts;
	uint32_t numIndexes;
	uint32_t flags; // bit0 = alphaTest

	bool operator==( const vkRTStaticGeoKey_t &o ) const {
		return ptr == o.ptr && cacheSerial == o.cacheSerial && numVerts == o.numVerts
			&& numIndexes == o.numIndexes && flags == o.flags;
	}
};

struct vkRTStaticGeoKeyHash_t {
	size_t operator()( const vkRTStaticGeoKey_t &k ) const {
		uint64_t h = ( k.ptr ^ ( k.cacheSerial * 0x9e3779b97f4a7c15ull ) ) * 11400714819323198485ull;
		h ^= ( uint64_t( k.numVerts ) << 32 ) ^ uint64_t( k.numIndexes ) ^ ( uint64_t( k.flags ) << 24 );
		return static_cast<size_t>( h ^ ( h >> 33 ) );
	}
};

struct vkRTCachedEmissiveTri_t {
	idVec3   p0;
	idVec3   p1;
	idVec3   p2;
	idVec3   localCentroid;
	float    localArea;
	uint32_t primId;
};

struct vkRTStaticBlasEntry_t {
	vkRTStaticGeoKey_t                  key;
	VmaVirtualAllocation                vertAlloc;
	VmaVirtualAllocation                indexAlloc;
	uint32_t                            vertOffsetElem;
	uint32_t                            indexOffsetElem;
	uint32_t                            numVerts;
	uint32_t                            numIndexes;
	bool                                alphaTest;

	VkAccelerationStructureKHR          blas;
	vkRTBuffer_t                        blasBuf;
	VkDeviceAddress                     blasAddress;
	uint64_t                            uncompactedBytes;
	uint64_t                            currentBytes;
	bool                                compacted;
	bool                                compactPending;
	uint32_t                            compactQuerySlot;
	int                                 compactFrameSlot;
	int                                 pendingBuildIndex;
	uint64_t                            lastUsedFrame;

	// P3 CPU optimization: cached local-space emissive triangle subset for static meshes
	bool                                emissiveCacheBuilt;
	uint32_t                            emissiveTriStep;
	std::vector<vkRTCachedEmissiveTri_t> cachedEmissiveTris;
};

struct vkRTDynamicBlasSlot_t {
	VkAccelerationStructureKHR blas;
	vkRTBuffer_t               blasBuf;
	VkDeviceAddress            blasAddress;
	uint64_t                   entitySurfKey;
	const void *               indexSource; // index data of the last full build; a refit needs the same
	uint32_t                   indexFingerprint; // sampled index values of that build
	VkDeviceSize               updateScratchSize;
	uint32_t                   maxPrimitives;
	uint32_t                   maxVerts;
	bool                       alphaTest;
	bool                       valid;
	uint64_t                   lastUsedFrame;
};

struct vkRTDeferredAS_t {
	VkAccelerationStructureKHR as;
	VkBuffer                   buffer;
	VmaAllocation              allocation;
	VmaVirtualAllocation       vertAlloc;
	VmaVirtualAllocation       indexAlloc;
};

struct vkRTState_t {
	bool                       gpuInitialized;
	bool                       fallbackWarned;
	bool                       lastPublishedValid;
	bool                       lastPublishedAvailable;
	int                        lastPublishedStatusCode;
	char                       faultReason[ 128 ];
	uint64_t                   frameCounter;
	int                        activeSlot;
	int                        activeEye;
	bool                       eyeReusedSharedScene;
	int                        lastActiveMode;
	bool                       lastForceFallback;
	const viewDef_t *          preparedView;
	bool                       viewReady;
	bool                       cameraChanged[ 2 ];
	idVec3                     prevCamOrigin[ 2 ];
	idMat3                     prevCamAxis[ 2 ];
	float                      prevViewProj[ 2 ][ 16 ];
	float                      prevProjMatrix[ 2 ][ 16 ];
	bool                       hasPrevViewProj[ 2 ];
	uint32_t                   accumFrame[ 2 ];
	bool                       lightGridBuiltInPrepare;

	// RT-13 shared per-frame TLAS/scene state reused across stereo/VR eyes
	int                        sharedSceneFrameCount;
	const idRenderWorld *      sharedSceneWorld;
	uint32_t                   sharedNumDirectLights;
	uint32_t                   sharedNumTotalLights;
	uint32_t                   sharedNumEmissiveTris;
	uint32_t                   sharedNumInstances;
	float                      sharedAmbRatio;
	bool                       sharedHasSkyCube;
	float                      sharedSkyColor[ 3 ];
	idImage *                  sharedSkyImage;
	float                      sharedGridCenter[ 4 ];
	std::vector<uint32_t>      sharedBindlessUsed;
	uint32_t                   sharedBindlessStamp[ VK_MAX_IMAGES ];
	uint32_t                   sharedBindlessStampGen;
	int                        lastCinFrameCount;
	uint32_t                   materialClassDeclGen;

	// Descriptors (per-slot x 2 eyes for RT-13 stereo/VR isolation)
	VkDescriptorPool           descriptorPool;
	VkDescriptorSetLayout      sceneSetLayout;
	VkDescriptorSet            sceneSets[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	uint32_t                   bindlessCapacity;
	uint32_t                   bindlessGenerations[ VK_FRAMES_IN_FLIGHT ][ 2 ][ VK_MAX_IMAGES ];
	VkImageView                lastSkyView[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	VkSampler                  lastSkySampler[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	uint32_t                   lastSkyGen[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	VkSampler                  fallbackSampler;

	// P0-8 persistent 1x1x6 fallback cubemap so binding 11 is always valid across reloadImages
	VkImage                    dummyCubeImg;
	VkImageView                dummyCubeView;
	VmaAllocation              dummyCubeAlloc;

	// RT-08 Clean-room 64x64 RGBA16_UNORM Void-and-Cluster Blue Noise texture
	VkImage                    blueNoiseImg;
	VkImageView                blueNoiseView;
	VmaAllocation              blueNoiseAlloc;
	VkSampler                  blueNoiseSampler;
	bool                       blueNoiseUploaded;
	std::vector<uint16_t>      blueNoiseCpu;

	// RT-09 Cascaded spatial light grid (per-slot SSBO) & RT-10 World-space irradiance cache
	vkRTBuffer_t               lightGridBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               irradAccumBuf;
	vkRTBuffer_t               irradResolvedBuf;
	bool                       irradCacheNeedsClear;
	uint64_t                   auxBufferBytes;

	// Persistent static geometry pools
	vkRTBuffer_t               staticVertPool;
	vkRTBuffer_t               staticIndexPool;
	VmaVirtualBlock            staticVertBlock;
	VmaVirtualBlock            staticIndexBlock;

	// Per-slot staging, dynamic geometry, tables, TLAS, shadow draw UBO
	vkRTBuffer_t               stagingRings[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   stagingCursor[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               dynVertBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               dynIndexBufs[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   dynVertCursor[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   dynIndexCursor[ VK_FRAMES_IN_FLIGHT ];

	vkRTBuffer_t               instanceBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               materialBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               lightBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               emissiveBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               frameUboBufs[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	vkRTBuffer_t               tlasInstanceBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               shadowDrawUboBufs[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   shadowDrawCursor[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   shadowDrawFlushedCursor[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   shadowDrawAlign;
	uint32_t                   preparedEyesInSlot[ VK_FRAMES_IN_FLIGHT ]; // bitmask of prepared eyes (0/1)
	bool                       shadowRingOverflowWarned;

	// Per-slot AS scratch buffers (eliminates inter-frame AS build serialization bubbles)
	vkRTBuffer_t               scratchBufs[ VK_FRAMES_IN_FLIGHT ];

	// Per-slot TLAS (shared across both stereo/VR eyes per frame!)
	VkAccelerationStructureKHR tlas[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               tlasBufs[ VK_FRAMES_IN_FLIGHT ];
	VkAccelerationStructureKHR lastBoundTlas[ VK_FRAMES_IN_FLIGHT ][ 2 ];

	// Static BLAS cache & async compaction queries
	std::unordered_map<vkRTStaticGeoKey_t, vkRTStaticBlasEntry_t *, vkRTStaticGeoKeyHash_t> staticBlasMap;
	VkQueryPool                compactQueryPools[ VK_FRAMES_IN_FLIGHT ];
	vkRTStaticBlasEntry_t *    compactPendingEntries[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_COMPACT_QUERIES ];
	uint32_t                   compactPendingCount[ VK_FRAMES_IN_FLIGHT ];

	// Dynamic BLAS pool per frame slot + O(1) key->slot map (P3)
	vkRTDynamicBlasSlot_t      dynamicBlas[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_DYNAMIC_BLAS_PER_SLOT ];
	std::unordered_map<uint64_t, uint32_t> dynBlasKeyMap[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   dynamicBlasUsed[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   dynamicBlasHighWater[ VK_FRAMES_IN_FLIGHT ];

	// Cached material surface classification (glass/water/metal/mirror/lit-decal) & reusable scratch buffers
	std::unordered_map<const idMaterial *, uint8_t> materialClassCache;
	std::vector<vkRTMatDedupSlot_t>                 scratchMatDedupTable;
	uint32_t                                        scratchMatDedupGen;
	std::vector<vkRTLight_t>                        scratchLights;
	std::vector<vkRTLight_t>                        scratchAmbientLights;
	std::vector<idVec3>                             scratchDirectLightOrigins;
	std::vector<idVec3>                             scratchSurfLightOrigins;
	std::vector<VkBufferCopy>                       scratchVertCopies;
	std::vector<VkBufferCopy>                       scratchIndexCopies;
	std::vector<vkRTStaticBlasEntry_t *>            scratchNewStaticBuilds;
	std::vector<vkRTInstanceDesc_t>                 scratchInstances;
	std::vector<vkRTMaterial_t>                     scratchMaterials;
	std::vector<VkAccelerationStructureInstanceKHR> scratchTlasInstances;
	std::vector<vkRTEmissiveTri_t>                  scratchEmissiveTris;
	std::vector<uint32_t>                           scratchEmissivePrimIds;
	std::vector<uint32_t>                           scratchBindlessSlots;
	std::vector<VkDescriptorImageInfo>              scratchBindlessInfos;
	std::vector<VkWriteDescriptorSet>               scratchBindlessWrites;
	std::vector<vkRTGpuPackJob_t>                   scratchGpuPackJobs;
	std::vector<uint8_t>                            scratchInstValid;
	std::vector<vkRTStaticBlasEntry_t *>            scratchEvictCandidates;

	// Deferred AS destruction queues
	std::vector<vkRTDeferredAS_t> deferredAS[ VK_FRAMES_IN_FLIGHT ];

	// Cached last-view frame params & telemetry
	vkRTFrameParams_t          lastFrameParams[ 2 ];
	bool                       viewHasPortalSky;
	bool                       portalSkyDrawnThisFrame;
	float                      lastPrepareMsec;
	float                      lastFrontEndMsec;
	uint32_t                   lastInstanceCount;
	uint32_t                   lastMaterialCount;
	uint32_t                   lastLightCount;
	uint32_t                   lastEmissiveTriCount;
	uint32_t                   lastStaticBlasCount;
	uint32_t                   lastCompactedBlasCount;
	uint32_t                   lastDynamicBlasCount;
	uint32_t                   lastDynRefitCount;
	uint32_t                   lastDynRebuildCount;
	uint32_t                   lastDynGpuPackCount;
	uint64_t                   staticBlasBytes;
	uint64_t                   staticBlasUncompactedBytes;
	uint64_t                   dynamicBlasBytes;
	uint64_t                   tlasBytes;
};

static vkRTState_t vkRT;
static vkRTFrameSnapshot_t vkRTSnap;
static std::atomic<bool> vkRTGpuInitialized{ false };
static std::atomic<bool> vkRTFaultClaimed{ false };
static std::atomic<bool> vkRTRuntimeFaultLatched{ false };

void VK_RayTracing_SnapshotFrameState( void ) {
	vkRTSnap.rayTracing          = r_rayTracing.GetInteger();
	vkRTSnap.forceFallback       = r_rtForceFallback.GetBool();
	vkRTSnap.shadows             = r_rtShadows.GetBool();
	vkRTSnap.ao                  = r_rtAO.GetBool();
	vkRTSnap.reflections         = r_rtReflections.GetBool();
	vkRTSnap.gi                  = r_rtGI.GetBool();
	vkRTSnap.restir              = r_rtReSTIR.GetBool();
	vkRTSnap.denoise             = r_rtDenoise.GetBool();
	vkRTSnap.primaryRays         = r_rtPrimaryRays.GetBool();
	vkRTSnap.referenceAccumulate = r_rtReferenceAccumulate.GetBool();
	vkRTSnap.lightGrid           = r_rtLightGrid.GetBool();
	vkRTSnap.irradianceCache     = r_rtIrradianceCache.GetBool();
	vkRTSnap.sh1Detail           = r_rtSH1Detail.GetBool();
	vkRTSnap.upscale             = r_rtUpscale.GetBool();
	vkRTSnap.taau                = r_rtTAAU.GetInteger();
	vkRTSnap.litParticles        = r_rtLitParticles.GetBool();
	vkRTSnap.halfResEffects      = r_rtHalfResEffects.GetBool();
	vkRTSnap.deterministic       = r_rtDeterministic.GetBool();
	vkRTSnap.pbrMaterials        = r_pbrMaterials.GetBool();
	vkRTSnap.rShadows            = r_shadows.GetBool();
	vkRTSnap.skipDecals          = r_skipDecals.GetBool();
	vkRTSnap.skipDynamicTextures = r_skipDynamicTextures.GetBool();
	vkRTSnap.stereoActive        = ( tr.desktopStereoLayout != STEREO3D_OFF )
		|| ( tr.vrFrame.active && tr.vrFrame.stereo );
	vkRTSnap.takingScreenshot    = R_SubmittedTakingScreenshot();
	// Only genuine multi-tile captures (size > window or non-zero tile offset) invalidate
	// temporal history; a 1x1 window-sized screenshot must preserve exact displayed rendering.
	vkRTSnap.tiledScreenshot     = ( tr.tiledViewport[ 0 ] != 0 )
		&& ( tr.tiledViewport[ 0 ] != tr.tiledWindow[ 0 ]
			|| tr.tiledViewport[ 1 ] != tr.tiledWindow[ 1 ]
			|| tr.viewportOffset[ 0 ] != 0
			|| tr.viewportOffset[ 1 ] != 0 );
	vkRTSnap.bounces             = r_rtBounces.GetInteger();
	vkRTSnap.samplesPerPixel     = r_rtSamplesPerPixel.GetInteger();
	vkRTSnap.debug               = r_rtDebug.GetInteger();
	vkRTSnap.memoryBudgetMB      = r_rtMemoryBudgetMB.GetInteger();
	vkRTSnap.scale               = r_rtScale.GetFloat();
	vkRTSnap.lightRadius         = r_rtLightRadius.GetFloat();
	vkRTSnap.indirectScale       = r_rtIndirectScale.GetFloat();
	vkRTSnap.emissiveScale       = r_rtEmissiveScale.GetFloat();
	vkRTSnap.lightScale          = r_lightScale.GetFloat();
	vkRTSnap.znear               = r_znear.GetFloat();
	vkRTSnap.offsetUnits         = r_offsetUnits.GetFloat();
	vkRTSnap.offsetFactor        = r_offsetFactor.GetFloat();
}

const vkRTFrameSnapshot_t &VK_RT_FrameSnapshot( void ) {
	return vkRTSnap;
}

bool VK_RayTracing_HasPendingRetirements( void ) {
	if ( !vkRT.gpuInitialized ) {
		return false;
	}
	for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
		if ( !vkRT.deferredAS[ s ].empty() ) {
			return true;
		}
	}
	return VK_RT_HasPendingPassRetirements();
}

static uint32_t FloatToBits( float f ) {
	uint32_t u = 0;
	memcpy( &u, &f, sizeof( u ) );
	return u;
}

static float BitsToFloat( uint32_t u ) {
	float f = 0.0f;
	memcpy( &f, &u, sizeof( f ) );
	return f;
}

// Power-of-two alignments only: the round-up is a mask.
static VkDeviceSize AlignUp( VkDeviceSize value, VkDeviceSize alignment ) {
	if ( alignment <= 1 ) return value;
	assert( ( alignment & ( alignment - 1 ) ) == 0 );
	return ( value + alignment - 1 ) & ~( alignment - 1 );
}

static bool VK_RT_CreateBuffer( vkRTBuffer_t &out, VkDeviceSize size, VkBufferUsageFlags usage,
		bool hostVisible, bool needBDA, VkDeviceSize minAlignment = 0 ) {
	memset( &out, 0, sizeof( out ) );
	if ( vkCtx.allocator == VK_NULL_HANDLE || size == 0 ) {
		return false;
	}
	VkBufferCreateInfo bci = {};
	bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	bci.size = size;
	bci.usage = usage | ( needBDA ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0u );
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VmaAllocationCreateInfo aci = {};
	aci.usage = VMA_MEMORY_USAGE_AUTO;
	if ( hostVisible ) {
		aci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
	} else {
		aci.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
		if ( size < ( 4ull << 20 ) ) {
			aci.flags = 0;
		}
	}

	VmaAllocationInfo allocInfo = {};
	const VkResult cr = ( minAlignment > 0 )
		? vmaCreateBufferWithAlignment( vkCtx.allocator, &bci, &aci, minAlignment, &out.buffer, &out.allocation, &allocInfo )
		: vmaCreateBuffer( vkCtx.allocator, &bci, &aci, &out.buffer, &out.allocation, &allocInfo );
	if ( cr != VK_SUCCESS ) {
		memset( &out, 0, sizeof( out ) );
		return false;
	}
	out.size = size;
	out.mapped = hostVisible ? allocInfo.pMappedData : NULL;
	VkMemoryPropertyFlags memFlags = 0;
	vmaGetAllocationMemoryProperties( vkCtx.allocator, out.allocation, &memFlags );
	out.hostCoherent = hostVisible && ( ( memFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ) != 0 );
	out.deviceLocal = ( memFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ) != 0;
	if ( needBDA ) {
		VkBufferDeviceAddressInfo bdai = {};
		bdai.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
		bdai.buffer = out.buffer;
		out.address = vkGetBufferDeviceAddress( vkCtx.device, &bdai );
	}
	return true;
}

static inline void VK_RT_FlushBuffer( const vkRTBuffer_t &buf, VkDeviceSize offset, VkDeviceSize size ) {
	if ( !buf.hostCoherent && buf.allocation != VK_NULL_HANDLE && size > 0 ) {
		vmaFlushAllocation( vkCtx.allocator, buf.allocation, offset, size );
	}
}

static void VK_RT_DestroyBuffer( vkRTBuffer_t &buf ) {
	if ( buf.buffer != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
		vmaDestroyBuffer( vkCtx.allocator, buf.buffer, buf.allocation );
	}
	memset( &buf, 0, sizeof( buf ) );
}

static void VK_RT_DeferDestroyAS( int slot, VkAccelerationStructureKHR as, vkRTBuffer_t &buf,
		VmaVirtualAllocation vertAlloc = VK_NULL_HANDLE, VmaVirtualAllocation indexAlloc = VK_NULL_HANDLE ) {
	if ( as == VK_NULL_HANDLE && buf.buffer == VK_NULL_HANDLE
			&& vertAlloc == VK_NULL_HANDLE && indexAlloc == VK_NULL_HANDLE ) {
		return;
	}
	vkRTDeferredAS_t item = { as, buf.buffer, buf.allocation, vertAlloc, indexAlloc };
	vkRT.deferredAS[ slot ].push_back( item );
	memset( &buf, 0, sizeof( buf ) );
}

static void VK_RT_FlushDeferredAS( int slot ) {
	if ( slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return;
	}
	auto &list = vkRT.deferredAS[ slot ];
	for ( auto &item : list ) {
		if ( item.as != VK_NULL_HANDLE && vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
			vkDestroyAccelerationStructureKHR( vkCtx.device, item.as, NULL );
		}
		if ( item.buffer != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, item.buffer, item.allocation );
		}
		if ( item.vertAlloc != VK_NULL_HANDLE && vkRT.staticVertBlock != VK_NULL_HANDLE ) {
			vmaVirtualFree( vkRT.staticVertBlock, item.vertAlloc );
		}
		if ( item.indexAlloc != VK_NULL_HANDLE && vkRT.staticIndexBlock != VK_NULL_HANDLE ) {
			vmaVirtualFree( vkRT.staticIndexBlock, item.indexAlloc );
		}
	}
	list.clear();
}

static void VK_RT_LatchFault( const char *reason ) {
	if ( !vkRTFaultClaimed.exchange( true, std::memory_order_acq_rel ) ) {
		idStr::Copynz( vkRT.faultReason, reason != NULL ? reason : "runtime RT allocation failure", sizeof( vkRT.faultReason ) );
		vkRTRuntimeFaultLatched.store( true, std::memory_order_release );
		common->Warning( "Vulkan RT: falling back to rasterized Vulkan (%s)", vkRT.faultReason );
		VK_RayTracing_PublishAvailabilityCVars();
	}
}

void VK_RayTracing_PublishAvailabilityCVars( void ) {
	// Never mutate cvarSystem from the Vulkan render thread (r_vkRenderThread 1/2):
	// VK_Backend_PrepareThreadedFrame / CompleteThreadedFrame publish on the main thread.
	if ( R_RenderThread_OnRenderThread() ) {
		return;
	}
	const bool hwReady = vkCtx.initialized && vkCtx.rayTracingSupported;
	const bool forcedOff = r_rtForceFallback.GetBool();
	const bool faulted = vkRTRuntimeFaultLatched.load( std::memory_order_acquire );
	const bool available = hwReady && !forcedOff && !faulted;
	const int statusCode = available ? 3
		: ( !vkCtx.initialized ? 0 : ( !vkCtx.rayTracingSupported ? 1 : 2 ) );
	if ( vkRT.lastPublishedValid
			&& vkRT.lastPublishedAvailable == available
			&& vkRT.lastPublishedStatusCode == statusCode ) {
		return;
	}
	vkRT.lastPublishedValid = true;
	vkRT.lastPublishedAvailable = available;
	vkRT.lastPublishedStatusCode = statusCode;
	cvarSystem->SetCVarBool( "r_rayTracingAvailable", available, CVAR_ROM );
	static const char *const kStatusNames[ 4 ] = {
		"requires_vulkan",
		"no_rt_extensions",
		"fallback_active",
		"ready"
	};
	cvarSystem->SetCVarString( "r_rayTracingStatus", kStatusNames[ statusCode ], CVAR_ROM );
}

bool VK_RayTracing_IsAvailable( void ) {
	const bool forcedOff = R_RenderThread_OnRenderThread()
		? vkRTSnap.forceFallback : r_rtForceFallback.GetBool();
	return vkCtx.initialized && vkCtx.rayTracingSupported
		&& !forcedOff
		&& !vkRTRuntimeFaultLatched.load( std::memory_order_acquire );
}

int VK_RayTracing_ActiveMode( void ) {
	const int req = R_RenderThread_OnRenderThread()
		? vkRTSnap.rayTracing : r_rayTracing.GetInteger();
	if ( req <= 0 ) {
		return 0;
	}
	if ( !VK_RayTracing_IsAvailable() ) {
		if ( !vkRT.fallbackWarned ) {
			vkRT.fallbackWarned = true;
			const bool faulted = vkRTRuntimeFaultLatched.load( std::memory_order_acquire );
			const bool forcedOff = R_RenderThread_OnRenderThread()
				? vkRTSnap.forceFallback : r_rtForceFallback.GetBool();
			const char *why = forcedOff ? "r_rtForceFallback 1"
				: ( faulted ? vkRT.faultReason : vkCtx.rayTracingUnavailableReason );
			common->Warning( "Vulkan RT: r_rayTracing %d requested but unavailable (%s); using rasterized Vulkan",
					req, why != NULL ? why : "unsupported" );
		}
		return 0;
	}
	return idMath::ClampInt( 0, 2, req );
}

static void VK_RT_DestroyGpuResources( void );

static bool VK_RT_EnsureGpuInitialized( void ) {
	if ( vkRT.gpuInitialized ) {
		return true;
	}
	if ( !VK_RayTracing_IsAvailable() ) {
		return false;
	}

	auto failInit = []( const char *reason ) -> bool {
		VK_RT_DestroyGpuResources();
		VK_RT_LatchFault( reason );
		return false;
	};

	if ( vkCtx.rtMaxBindlessImages < 64u ) {
		return failInit( "device bindless image limit too small for RT" );
	}
	if ( vkCtx.deviceProperties.limits.maxColorAttachments < 5u ) {
		return failInit( "device maxColorAttachments < 5 for RT G-buffer motion/geoN" );
	}
	vkRT.bindlessCapacity = Min( (uint32_t)VK_MAX_IMAGES, vkCtx.rtMaxBindlessImages );
	memset( vkRT.bindlessGenerations, 0, sizeof( vkRT.bindlessGenerations ) );

	// Fallback linear repeat sampler for bindless slots without a sampler
	VkSamplerCreateInfo sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	sci.magFilter = VK_FILTER_LINEAR;
	sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	sci.maxLod = 12.0f;
	if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkRT.fallbackSampler ) != VK_SUCCESS ) {
		return failInit( "failed to create RT fallback sampler" );
	}

	// Point repeat sampler & 64x64 RGBA16_UNORM clean-room blue-noise texture (RT-08)
	VkSamplerCreateInfo bnSci = {};
	bnSci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	bnSci.magFilter = VK_FILTER_NEAREST;
	bnSci.minFilter = VK_FILTER_NEAREST;
	bnSci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	bnSci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	bnSci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	bnSci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
	if ( vkCreateSampler( vkCtx.device, &bnSci, NULL, &vkRT.blueNoiseSampler ) != VK_SUCCESS ) {
		return failInit( "failed to create RT blue-noise sampler" );
	}
	{
		const VkFormat bnFmt = ( vkCtx.rtBlueNoiseFormat != VK_FORMAT_UNDEFINED )
			? vkCtx.rtBlueNoiseFormat : VK_FORMAT_R16G16B16A16_UNORM;
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = bnFmt;
		ici.extent = { 64u, 64u, 1u };
		ici.mipLevels = 1u;
		ici.arrayLayers = 1u;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		VmaAllocationCreateInfo aci = {};
		aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if ( vmaCreateImage( vkCtx.allocator, &ici, &aci, &vkRT.blueNoiseImg, &vkRT.blueNoiseAlloc, NULL ) != VK_SUCCESS ) {
			return failInit( "failed to create RT blue-noise image" );
		}
		VkImageViewCreateInfo ivci = {};
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = vkRT.blueNoiseImg;
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = bnFmt;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1u;
		ivci.subresourceRange.layerCount = 1u;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkRT.blueNoiseView ) != VK_SUCCESS ) {
			return failInit( "failed to create RT blue-noise image view" );
		}
		// Deterministic Void-and-Cluster table shared with the shadow filters
		// (BlueNoiseCore.h), generated once per module rather than per start.
		vkRT.blueNoiseCpu = BlueNoiseCore_CachedRGBA16();
		vkRT.blueNoiseUploaded = false;
	}

	// P0-8: Persistent RT-owned 1x1x6 black cubemap for binding 11 fallback so
	// reloadImages can never leave binding 11 pointing at a destroyed VkImageView.
	{
		VkImageCreateInfo cci = {};
		cci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		cci.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
		cci.imageType = VK_IMAGE_TYPE_2D;
		cci.format = VK_FORMAT_R8G8B8A8_UNORM;
		cci.extent = { 1u, 1u, 1u };
		cci.mipLevels = 1u;
		cci.arrayLayers = 6u;
		cci.samples = VK_SAMPLE_COUNT_1_BIT;
		cci.tiling = VK_IMAGE_TILING_OPTIMAL;
		cci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		cci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		VmaAllocationCreateInfo caci = {};
		caci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if ( vmaCreateImage( vkCtx.allocator, &cci, &caci, &vkRT.dummyCubeImg, &vkRT.dummyCubeAlloc, NULL ) != VK_SUCCESS ) {
			return failInit( "failed to create RT dummy cubemap image" );
		}
		VkImageViewCreateInfo civci = {};
		civci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		civci.image = vkRT.dummyCubeImg;
		civci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
		civci.format = VK_FORMAT_R8G8B8A8_UNORM;
		civci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		civci.subresourceRange.levelCount = 1u;
		civci.subresourceRange.layerCount = 6u;
		if ( vkCreateImageView( vkCtx.device, &civci, NULL, &vkRT.dummyCubeView ) != VK_SUCCESS ) {
			return failInit( "failed to create RT dummy cubemap view" );
		}
	}

	// Descriptor set layout for unified RT Scene Set (Set 0 in compute, Set 7 in hybrid shadow)
	// Bindings 0..12 core RT, 13 blue noise (RT-08), 14 light grid (RT-09), 15..16 irradiance cache (RT-10)
	VkDescriptorSetLayoutBinding bindings[ 17 ];
	memset( bindings, 0, sizeof( bindings ) );
	const VkShaderStageFlags rtStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

	bindings[ 0 ].binding = 0;
	bindings[ 0 ].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
	bindings[ 0 ].descriptorCount = 1;
	bindings[ 0 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

	for ( uint32_t b = 1; b <= 8; ++b ) {
		bindings[ b ].binding = b;
		bindings[ b ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		bindings[ b ].descriptorCount = 1;
		bindings[ b ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
	}

	bindings[ 9 ].binding = 9;
	bindings[ 9 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	bindings[ 9 ].descriptorCount = 1;
	bindings[ 9 ].stageFlags = rtStages;

	bindings[ 10 ].binding = 10;
	bindings[ 10 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	bindings[ 10 ].descriptorCount = vkRT.bindlessCapacity;
	bindings[ 10 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

	bindings[ 11 ].binding = 11;
	bindings[ 11 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	bindings[ 11 ].descriptorCount = 1;
	bindings[ 11 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

	bindings[ 12 ].binding = 12;
	bindings[ 12 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
	bindings[ 12 ].descriptorCount = 1;
	bindings[ 12 ].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

	bindings[ 13 ].binding = 13;
	bindings[ 13 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	bindings[ 13 ].descriptorCount = 1;
	bindings[ 13 ].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

	for ( uint32_t b = 14; b <= 16; ++b ) {
		bindings[ b ].binding = b;
		bindings[ b ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		bindings[ b ].descriptorCount = 1;
		// Bindings 14 (rtLightGrid) and 16 (rtIrradResolved) are readonly in soft_particle_rt.frag;
		// binding 15 (rtIrradAccum) stays compute-only (no fragmentStoresAndAtomics required).
		bindings[ b ].stageFlags = ( b == 15u )
			? VK_SHADER_STAGE_COMPUTE_BIT
			: ( VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT );
	}

	VkDescriptorBindingFlags bindingFlags[ 17 ];
	memset( bindingFlags, 0, sizeof( bindingFlags ) );
	bindingFlags[ 10 ] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;

	VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {};
	flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
	flagsInfo.bindingCount = 17;
	flagsInfo.pBindingFlags = bindingFlags;

	VkDescriptorSetLayoutCreateInfo dslci = {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.pNext = &flagsInfo;
	dslci.bindingCount = 17;
	dslci.pBindings = bindings;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkRT.sceneSetLayout ) != VK_SUCCESS ) {
		return failInit( "failed to create RT scene descriptor set layout" );
	}

	const uint32_t totalSceneSets = (uint32_t)VK_FRAMES_IN_FLIGHT * 2u;
	VkDescriptorPoolSize poolSizes[ 5 ] = {};
	poolSizes[ 0 ] = { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, totalSceneSets };
	poolSizes[ 1 ] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, totalSceneSets * 11u };
	poolSizes[ 2 ] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, totalSceneSets };
	poolSizes[ 3 ] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, totalSceneSets * ( vkRT.bindlessCapacity + 2u ) };
	poolSizes[ 4 ] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, totalSceneSets };

	VkDescriptorPoolCreateInfo dpci = {};
	dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	dpci.maxSets = totalSceneSets;
	dpci.poolSizeCount = 5;
	dpci.pPoolSizes = poolSizes;
	if ( vkCreateDescriptorPool( vkCtx.device, &dpci, NULL, &vkRT.descriptorPool ) != VK_SUCCESS ) {
		return failInit( "failed to create RT descriptor pool" );
	}

	VkDescriptorSetLayout layouts[ VK_FRAMES_IN_FLIGHT * 2 ];
	for ( uint32_t i = 0; i < totalSceneSets; ++i ) {
		layouts[ i ] = vkRT.sceneSetLayout;
	}
	VkDescriptorSet rawSets[ VK_FRAMES_IN_FLIGHT * 2 ] = {};
	VkDescriptorSetAllocateInfo dsai = {};
	dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	dsai.descriptorPool = vkRT.descriptorPool;
	dsai.descriptorSetCount = totalSceneSets;
	dsai.pSetLayouts = layouts;
	if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, rawSets ) != VK_SUCCESS ) {
		return failInit( "failed to allocate RT scene descriptor sets" );
	}
	for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
		vkRT.sceneSets[ s ][ 0 ] = rawSets[ s * 2 + 0 ];
		vkRT.sceneSets[ s ][ 1 ] = rawSets[ s * 2 + 1 ];
	}

	// Persistent static vertex & index pools (device-local + BDA + AS input + SSBO, aligned for BDA spec compliance)
	const VkBufferUsageFlags staticGeoUsage =
		VK_BUFFER_USAGE_TRANSFER_DST_BIT
		| VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
		| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
	if ( !VK_RT_CreateBuffer( vkRT.staticVertPool, RT_STATIC_VERT_POOL_BYTES, staticGeoUsage, false, true, sizeof( vkRTVertex_t ) )
			|| !VK_RT_CreateBuffer( vkRT.staticIndexPool, RT_STATIC_INDEX_POOL_BYTES, staticGeoUsage, false, true, 16 ) ) {
		return failInit( "failed to allocate RT persistent static geometry pools" );
	}

	VmaVirtualBlockCreateInfo vbci = {};
	vbci.size = RT_STATIC_VERT_POOL_BYTES;
	if ( vmaCreateVirtualBlock( &vbci, &vkRT.staticVertBlock ) != VK_SUCCESS ) {
		return failInit( "failed to create static vertex virtual block" );
	}
	vbci.size = RT_STATIC_INDEX_POOL_BYTES;
	if ( vmaCreateVirtualBlock( &vbci, &vkRT.staticIndexBlock ) != VK_SUCCESS ) {
		return failInit( "failed to create static index virtual block" );
	}

	// Per-slot AS build scratch buffers (spec-aligned to minAccelerationStructureScratchOffsetAlignment)
	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; ++slot ) {
		if ( !VK_RT_CreateBuffer( vkRT.scratchBufs[ slot ], RT_SCRATCH_BUFFER_BYTES,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, true, vkCtx.rtMinScratchAlignment ) ) {
			return failInit( "failed to allocate RT scratch buffer" );
		}
	}

	// RT-10 persistent hashed world-space irradiance cache (4 MiB accum + 8 MiB resolved = 12 MiB)
	const VkDeviceSize irradAccumBytes = static_cast<VkDeviceSize>( RT_IRRAD_CACHE_ENTRIES ) * 16ull;
	const VkDeviceSize irradResolvedBytes = static_cast<VkDeviceSize>( RT_IRRAD_CACHE_ENTRIES ) * sizeof( vkRTIrradCacheCell_t );
	if ( !VK_RT_CreateBuffer( vkRT.irradAccumBuf, irradAccumBytes,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, false )
			|| !VK_RT_CreateBuffer( vkRT.irradResolvedBuf, irradResolvedBytes,
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, false ) ) {
		return failInit( "failed to allocate RT world-space irradiance cache buffers" );
	}
	vkRT.irradCacheNeedsClear = true;
	vkRT.auxBufferBytes = irradAccumBytes + irradResolvedBytes
		+ static_cast<VkDeviceSize>( VK_FRAMES_IN_FLIGHT ) * RT_SCRATCH_BUFFER_BYTES;

	vkRT.shadowDrawAlign = static_cast<uint32_t>( AlignUp( sizeof( vkRTShadowDrawBlock_t ),
		Max( (VkDeviceSize)64, vkCtx.deviceProperties.limits.minUniformBufferOffsetAlignment ) ) );

	// Per-frame-slot rings & tables
	const VkBufferUsageFlags dynGeoUsage =
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
		| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
	const VkDeviceSize lightGridBytes = static_cast<VkDeviceSize>( RT_LIGHT_GRID_CELLS ) * sizeof( vkRTLightGridCell_t );
	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; ++slot ) {
		if ( !VK_RT_CreateBuffer( vkRT.stagingRings[ slot ], RT_STAGING_RING_BYTES, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.dynVertBufs[ slot ], RT_DYNAMIC_VERT_POOL_BYTES, dynGeoUsage, true, true, sizeof( vkRTVertex_t ) )
				|| !VK_RT_CreateBuffer( vkRT.dynIndexBufs[ slot ], RT_DYNAMIC_INDEX_POOL_BYTES, dynGeoUsage, true, true, 16 )
				|| !VK_RT_CreateBuffer( vkRT.instanceBufs[ slot ], RT_MAX_INSTANCES * sizeof( vkRTInstanceDesc_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.materialBufs[ slot ], RT_MAX_MATERIALS * sizeof( vkRTMaterial_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.lightBufs[ slot ], RT_MAX_LIGHTS * sizeof( vkRTLight_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.emissiveBufs[ slot ], RT_MAX_EMISSIVE_TRIS * sizeof( vkRTEmissiveTri_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.frameUboBufs[ slot ][ 0 ], sizeof( vkRTFrameParams_t ), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.frameUboBufs[ slot ][ 1 ], sizeof( vkRTFrameParams_t ), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.tlasInstanceBufs[ slot ], RT_MAX_INSTANCES * sizeof( VkAccelerationStructureInstanceKHR ),
					VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true, true, 16 )
				|| !VK_RT_CreateBuffer( vkRT.shadowDrawUboBufs[ slot ], RT_SHADOW_DRAW_RING_BYTES, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.lightGridBufs[ slot ], lightGridBytes,
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false, false ) ) {
			return failInit( "failed to allocate per-frame RT buffers" );
		}
		vkRT.auxBufferBytes += lightGridBytes
			+ RT_STAGING_RING_BYTES
			+ RT_DYNAMIC_VERT_POOL_BYTES
			+ RT_DYNAMIC_INDEX_POOL_BYTES
			+ RT_MAX_INSTANCES * sizeof( vkRTInstanceDesc_t )
			+ RT_MAX_MATERIALS * sizeof( vkRTMaterial_t )
			+ RT_MAX_LIGHTS * sizeof( vkRTLight_t )
			+ RT_MAX_EMISSIVE_TRIS * sizeof( vkRTEmissiveTri_t )
			+ 2u * sizeof( vkRTFrameParams_t )
			+ RT_MAX_INSTANCES * sizeof( VkAccelerationStructureInstanceKHR )
			+ RT_SHADOW_DRAW_RING_BYTES;

		VkQueryPoolCreateInfo qpci = {};
		qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
		qpci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
		qpci.queryCount = RT_MAX_COMPACT_QUERIES;
		if ( vkCreateQueryPool( vkCtx.device, &qpci, NULL, &vkRT.compactQueryPools[ slot ] ) != VK_SUCCESS ) {
			return failInit( "failed to create RT compaction query pool" );
		}

		// Write static buffer, dummy cubemap, & blue-noise bindings once per slot x eye (bindings 1..9, 11..16)
		for ( int eye = 0; eye < 2; ++eye ) {
			VkDescriptorBufferInfo bufInfos[ 13 ] = {};
			bufInfos[ 0 ]  = { vkRT.staticVertPool.buffer, 0, vkRT.staticVertPool.size };
			bufInfos[ 1 ]  = { vkRT.staticIndexPool.buffer, 0, vkRT.staticIndexPool.size };
			bufInfos[ 2 ]  = { vkRT.dynVertBufs[ slot ].buffer, 0, vkRT.dynVertBufs[ slot ].size };
			bufInfos[ 3 ]  = { vkRT.dynIndexBufs[ slot ].buffer, 0, vkRT.dynIndexBufs[ slot ].size };
			bufInfos[ 4 ]  = { vkRT.instanceBufs[ slot ].buffer, 0, vkRT.instanceBufs[ slot ].size };
			bufInfos[ 5 ]  = { vkRT.materialBufs[ slot ].buffer, 0, vkRT.materialBufs[ slot ].size };
			bufInfos[ 6 ]  = { vkRT.lightBufs[ slot ].buffer, 0, vkRT.lightBufs[ slot ].size };
			bufInfos[ 7 ]  = { vkRT.emissiveBufs[ slot ].buffer, 0, vkRT.emissiveBufs[ slot ].size };
			bufInfos[ 8 ]  = { vkRT.frameUboBufs[ slot ][ eye ].buffer, 0, sizeof( vkRTFrameParams_t ) };
			bufInfos[ 9 ]  = { vkRT.shadowDrawUboBufs[ slot ].buffer, 0, sizeof( vkRTShadowDrawBlock_t ) };
			bufInfos[ 10 ] = { vkRT.lightGridBufs[ slot ].buffer, 0, vkRT.lightGridBufs[ slot ].size };
			bufInfos[ 11 ] = { vkRT.irradAccumBuf.buffer, 0, vkRT.irradAccumBuf.size };
			bufInfos[ 12 ] = { vkRT.irradResolvedBuf.buffer, 0, vkRT.irradResolvedBuf.size };

			VkDescriptorImageInfo skyInitInfo = {};
			skyInitInfo.sampler = vkRT.fallbackSampler;
			skyInitInfo.imageView = vkRT.dummyCubeView;
			skyInitInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			VkDescriptorImageInfo bnInfo = {};
			bnInfo.sampler = vkRT.blueNoiseSampler;
			bnInfo.imageView = vkRT.blueNoiseView;
			bnInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

			VkWriteDescriptorSet writes[ 15 ];
			memset( writes, 0, sizeof( writes ) );
			for ( int i = 0; i < 8; ++i ) {
				writes[ i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[ i ].dstSet = vkRT.sceneSets[ slot ][ eye ];
				writes[ i ].dstBinding = (uint32_t)( i + 1 );
				writes[ i ].descriptorCount = 1;
				writes[ i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[ i ].pBufferInfo = &bufInfos[ i ];
			}
			writes[ 8 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ 8 ].dstSet = vkRT.sceneSets[ slot ][ eye ];
			writes[ 8 ].dstBinding = 9;
			writes[ 8 ].descriptorCount = 1;
			writes[ 8 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			writes[ 8 ].pBufferInfo = &bufInfos[ 8 ];

			writes[ 9 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ 9 ].dstSet = vkRT.sceneSets[ slot ][ eye ];
			writes[ 9 ].dstBinding = 11;
			writes[ 9 ].descriptorCount = 1;
			writes[ 9 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[ 9 ].pImageInfo = &skyInitInfo;

			writes[ 10 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ 10 ].dstSet = vkRT.sceneSets[ slot ][ eye ];
			writes[ 10 ].dstBinding = 12;
			writes[ 10 ].descriptorCount = 1;
			writes[ 10 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			writes[ 10 ].pBufferInfo = &bufInfos[ 9 ];

			writes[ 11 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ 11 ].dstSet = vkRT.sceneSets[ slot ][ eye ];
			writes[ 11 ].dstBinding = 13;
			writes[ 11 ].descriptorCount = 1;
			writes[ 11 ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[ 11 ].pImageInfo = &bnInfo;

			for ( int i = 0; i < 3; ++i ) {
				writes[ 12 + i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[ 12 + i ].dstSet = vkRT.sceneSets[ slot ][ eye ];
				writes[ 12 + i ].dstBinding = (uint32_t)( 14 + i );
				writes[ 12 + i ].descriptorCount = 1;
				writes[ 12 + i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[ 12 + i ].pBufferInfo = &bufInfos[ 10 + i ];
			}

			vkUpdateDescriptorSets( vkCtx.device, 15, writes, 0, NULL );
			vkRT.lastSkyView[ slot ][ eye ] = vkRT.dummyCubeView;
			vkRT.lastSkySampler[ slot ][ eye ] = vkRT.fallbackSampler;
			vkRT.lastSkyGen[ slot ][ eye ] = 0u;
		}
	}

	if ( !VK_RT_InitPasses() ) {
		return failInit( "failed to initialize RT pass shaders/pipelines" );
	}
	vkRT.gpuInitialized = true;
	vkRTGpuInitialized.store( true, std::memory_order_release );
	common->Printf( "Vulkan RT: initialized GPU subsystem (bindless=%u, staticPool=%uMiB, budget=%dMiB)\n",
			vkRT.bindlessCapacity,
			( RT_STATIC_VERT_POOL_BYTES + RT_STATIC_INDEX_POOL_BYTES ) / ( 1024u * 1024u ),
			vkRTSnap.memoryBudgetMB );
	return true;
}

void VK_RayTracing_Init( void ) {
	// Value-initialize cleanly (never memset vkRT: it holds std::unordered_map / std::vector!)
	vkRT = vkRTState_t{};
	vkRTGpuInitialized.store( false, std::memory_order_release );
	vkRTFaultClaimed.store( false, std::memory_order_release );
	vkRTRuntimeFaultLatched.store( false, std::memory_order_release );
	VK_RayTracing_SnapshotFrameState();
	VK_RayTracing_PublishAvailabilityCVars();
}

static void VK_RT_ClearStaticBlasCache( bool immediate ) {
	const int slot = vkRT.activeSlot;
	for ( auto &kv : vkRT.staticBlasMap ) {
		vkRTStaticBlasEntry_t *entry = kv.second;
		if ( entry == NULL ) continue;
		if ( entry->vertAlloc != VK_NULL_HANDLE && vkRT.staticVertBlock != VK_NULL_HANDLE ) {
			vmaVirtualFree( vkRT.staticVertBlock, entry->vertAlloc );
		}
		if ( entry->indexAlloc != VK_NULL_HANDLE && vkRT.staticIndexBlock != VK_NULL_HANDLE ) {
			vmaVirtualFree( vkRT.staticIndexBlock, entry->indexAlloc );
		}
		if ( immediate ) {
			if ( entry->blas != VK_NULL_HANDLE && vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
				vkDestroyAccelerationStructureKHR( vkCtx.device, entry->blas, NULL );
			}
			VK_RT_DestroyBuffer( entry->blasBuf );
		} else {
			VK_RT_DeferDestroyAS( slot, entry->blas, entry->blasBuf );
		}
		delete entry;
	}
	vkRT.staticBlasMap.clear();
	vkRT.staticBlasBytes = 0;
	vkRT.staticBlasUncompactedBytes = 0;
	vkRT.lastStaticBlasCount = 0;
	vkRT.lastCompactedBlasCount = 0;
	for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
		vkRT.compactPendingCount[ s ] = 0;
	}
}

static void VK_RT_DestroyGpuResources( void ) {
	VK_RT_ShutdownPasses();
	VK_RT_ClearStaticBlasCache( true );

	for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
		VK_RT_FlushDeferredAS( s );
		for ( uint32_t d = 0; d < RT_MAX_DYNAMIC_BLAS_PER_SLOT; ++d ) {
			auto &db = vkRT.dynamicBlas[ s ][ d ];
			if ( db.blas != VK_NULL_HANDLE && vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
				vkDestroyAccelerationStructureKHR( vkCtx.device, db.blas, NULL );
			}
			VK_RT_DestroyBuffer( db.blasBuf );
			memset( &db, 0, sizeof( db ) );
		}
		if ( vkRT.tlas[ s ] != VK_NULL_HANDLE && vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
			vkDestroyAccelerationStructureKHR( vkCtx.device, vkRT.tlas[ s ], NULL );
			vkRT.tlas[ s ] = VK_NULL_HANDLE;
		}
		VK_RT_DestroyBuffer( vkRT.tlasBufs[ s ] );
		if ( vkRT.compactQueryPools[ s ] != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
			vkDestroyQueryPool( vkCtx.device, vkRT.compactQueryPools[ s ], NULL );
			vkRT.compactQueryPools[ s ] = VK_NULL_HANDLE;
		}
		VK_RT_DestroyBuffer( vkRT.stagingRings[ s ] );
		VK_RT_DestroyBuffer( vkRT.dynVertBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.dynIndexBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.instanceBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.materialBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.lightBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.emissiveBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.frameUboBufs[ s ][ 0 ] );
		VK_RT_DestroyBuffer( vkRT.frameUboBufs[ s ][ 1 ] );
		VK_RT_DestroyBuffer( vkRT.tlasInstanceBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.shadowDrawUboBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.lightGridBufs[ s ] );
		vkRT.sceneSets[ s ][ 0 ] = VK_NULL_HANDLE;
		vkRT.sceneSets[ s ][ 1 ] = VK_NULL_HANDLE;
		vkRT.dynBlasKeyMap[ s ].clear();
		vkRT.dynamicBlasUsed[ s ] = 0;
		vkRT.dynamicBlasHighWater[ s ] = 0;
		vkRT.preparedEyesInSlot[ s ] = 0u;
		VK_RT_DestroyBuffer( vkRT.scratchBufs[ s ] );
	}

	VK_RT_DestroyBuffer( vkRT.irradAccumBuf );
	VK_RT_DestroyBuffer( vkRT.irradResolvedBuf );
	vkRT.irradCacheNeedsClear = true;
	vkRT.auxBufferBytes = 0;

	if ( vkRT.staticVertBlock != VK_NULL_HANDLE ) {
		vmaDestroyVirtualBlock( vkRT.staticVertBlock );
		vkRT.staticVertBlock = VK_NULL_HANDLE;
	}
	if ( vkRT.staticIndexBlock != VK_NULL_HANDLE ) {
		vmaDestroyVirtualBlock( vkRT.staticIndexBlock );
		vkRT.staticIndexBlock = VK_NULL_HANDLE;
	}
	VK_RT_DestroyBuffer( vkRT.staticVertPool );
	VK_RT_DestroyBuffer( vkRT.staticIndexPool );

	if ( vkCtx.device != VK_NULL_HANDLE ) {
		if ( vkRT.dummyCubeView != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkRT.dummyCubeView, NULL );
			vkRT.dummyCubeView = VK_NULL_HANDLE;
		}
		if ( vkRT.dummyCubeImg != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkRT.dummyCubeImg, vkRT.dummyCubeAlloc );
			vkRT.dummyCubeImg = VK_NULL_HANDLE;
			vkRT.dummyCubeAlloc = VK_NULL_HANDLE;
		}
		if ( vkRT.blueNoiseView != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkRT.blueNoiseView, NULL );
			vkRT.blueNoiseView = VK_NULL_HANDLE;
		}
		if ( vkRT.blueNoiseImg != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkRT.blueNoiseImg, vkRT.blueNoiseAlloc );
			vkRT.blueNoiseImg = VK_NULL_HANDLE;
			vkRT.blueNoiseAlloc = VK_NULL_HANDLE;
		}
		if ( vkRT.blueNoiseSampler != VK_NULL_HANDLE ) {
			vkDestroySampler( vkCtx.device, vkRT.blueNoiseSampler, NULL );
			vkRT.blueNoiseSampler = VK_NULL_HANDLE;
		}
		vkRT.blueNoiseUploaded = false;
		vkRT.blueNoiseCpu.clear();
		if ( vkRT.descriptorPool != VK_NULL_HANDLE ) {
			vkDestroyDescriptorPool( vkCtx.device, vkRT.descriptorPool, NULL );
			vkRT.descriptorPool = VK_NULL_HANDLE;
		}
		if ( vkRT.sceneSetLayout != VK_NULL_HANDLE ) {
			vkDestroyDescriptorSetLayout( vkCtx.device, vkRT.sceneSetLayout, NULL );
			vkRT.sceneSetLayout = VK_NULL_HANDLE;
		}
		if ( vkRT.fallbackSampler != VK_NULL_HANDLE ) {
			vkDestroySampler( vkCtx.device, vkRT.fallbackSampler, NULL );
			vkRT.fallbackSampler = VK_NULL_HANDLE;
		}
	}

	vkRT.gpuInitialized = false;
	vkRTGpuInitialized.store( false, std::memory_order_release );
	vkRT.preparedView = NULL;
	vkRT.viewReady = false;
	vkRT.hasPrevViewProj[ 0 ] = false;
	vkRT.hasPrevViewProj[ 1 ] = false;
	vkRT.accumFrame[ 0 ] = 0;
	vkRT.accumFrame[ 1 ] = 0;
	vkRT.tlasBytes = 0;
	vkRT.dynamicBlasBytes = 0;
	vkRT.shadowRingOverflowWarned = false;
	memset( vkRT.lastBoundTlas, 0, sizeof( vkRT.lastBoundTlas ) );
	memset( vkRT.lastSkyView, 0, sizeof( vkRT.lastSkyView ) );
	memset( vkRT.lastSkySampler, 0, sizeof( vkRT.lastSkySampler ) );
	memset( vkRT.lastSkyGen, 0, sizeof( vkRT.lastSkyGen ) );
	memset( vkRT.bindlessGenerations, 0, sizeof( vkRT.bindlessGenerations ) );
}

void VK_RayTracing_Shutdown( void ) {
	if ( vkCtx.device != VK_NULL_HANDLE && vkRT.gpuInitialized ) {
		vkDeviceWaitIdle( vkCtx.device );
	}
	VK_RT_DestroyGpuResources();
	vkRTFaultClaimed.store( false, std::memory_order_release );
	vkRTRuntimeFaultLatched.store( false, std::memory_order_release );
	vkRT.fallbackWarned = false;
	vkRT.materialClassCache.clear();
	vkRT.scratchMatDedupTable.clear();
	vkRT.scratchMatDedupGen = 0u;
	VK_RayTracing_PublishAvailabilityCVars();
}

void VK_RayTracing_OnImagesReloaded( void ) {
	if ( !vkRTGpuInitialized.load( std::memory_order_acquire ) ) {
		return;
	}
	R_RenderThread_Sync( "ray tracing image reload" );
	if ( !vkRT.gpuInitialized ) {
		return;
	}
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "ray tracing image reload idle wait" );
			return;
		}
	}
	memset( vkRT.bindlessGenerations, 0, sizeof( vkRT.bindlessGenerations ) );
	memset( vkRT.lastSkyGen, 0, sizeof( vkRT.lastSkyGen ) );
	if ( vkCtx.device != VK_NULL_HANDLE && vkRT.dummyCubeView != VK_NULL_HANDLE ) {
		VkDescriptorImageInfo skyInfo = { vkRT.fallbackSampler, vkRT.dummyCubeView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		VkWriteDescriptorSet writes[ VK_FRAMES_IN_FLIGHT * 2 ];
		uint32_t writeCount = 0u;
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
			for ( int eye = 0; eye < 2; ++eye ) {
				if ( vkRT.sceneSets[ s ][ eye ] == VK_NULL_HANDLE ) continue;
				VkWriteDescriptorSet &w = writes[ writeCount++ ];
				memset( &w, 0, sizeof( w ) );
				w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				w.dstSet = vkRT.sceneSets[ s ][ eye ];
				w.dstBinding = 11;
				w.descriptorCount = 1;
				w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				w.pImageInfo = &skyInfo;
				vkRT.lastSkyView[ s ][ eye ] = vkRT.dummyCubeView;
				vkRT.lastSkySampler[ s ][ eye ] = vkRT.fallbackSampler;
				vkRT.lastSkyGen[ s ][ eye ] = 0u;
			}
		}
		if ( writeCount > 0u ) {
			vkUpdateDescriptorSets( vkCtx.device, writeCount, writes, 0, NULL );
		}
	}
}

void VK_RayTracing_OnWorldChanged( void ) {
	// Zero-cost fast path in Mode 0 when RT GPU resources were never initialized.
	if ( !vkRTGpuInitialized.load( std::memory_order_acquire ) ) {
		return;
	}
	// P0-3: synchronize the Vulkan render thread before waiting on device idle or
	// mutating static/dynamic BLAS caches & material classification tables.
	R_RenderThread_Sync( "ray tracing world change" );
	if ( !vkRT.gpuInitialized ) {
		return;
	}
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "ray tracing world change idle wait" );
			return;
		}
	}
	VK_RT_ClearStaticBlasCache( true );
	for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
		VK_RT_FlushDeferredAS( s );
		for ( uint32_t d = 0; d < RT_MAX_DYNAMIC_BLAS_PER_SLOT; ++d ) {
			auto &db = vkRT.dynamicBlas[ s ][ d ];
			if ( db.blas != VK_NULL_HANDLE && vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
				vkDestroyAccelerationStructureKHR( vkCtx.device, db.blas, NULL );
			}
			VK_RT_DestroyBuffer( db.blasBuf );
			memset( &db, 0, sizeof( db ) );
		}
		vkRT.dynBlasKeyMap[ s ].clear();
		vkRT.dynamicBlasUsed[ s ] = 0;
		vkRT.dynamicBlasHighWater[ s ] = 0;
		vkRT.preparedEyesInSlot[ s ] = 0u;
	}
	vkRT.dynamicBlasBytes = 0;
	vkRT.lastDynamicBlasCount = 0;
	vkRT.materialClassCache.clear();
	memset( vkRT.bindlessGenerations, 0, sizeof( vkRT.bindlessGenerations ) );
	memset( vkRT.lastSkyView, 0, sizeof( vkRT.lastSkyView ) );
	memset( vkRT.lastSkySampler, 0, sizeof( vkRT.lastSkySampler ) );
	memset( vkRT.lastSkyGen, 0, sizeof( vkRT.lastSkyGen ) );
	// Re-bind persistent dummy cubemap to binding 11 so reloadImages cannot leave stale sky views
	if ( vkCtx.device != VK_NULL_HANDLE && vkRT.dummyCubeView != VK_NULL_HANDLE ) {
		VkDescriptorImageInfo skyInfo = { vkRT.fallbackSampler, vkRT.dummyCubeView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		VkWriteDescriptorSet writes[ VK_FRAMES_IN_FLIGHT * 2 ];
		uint32_t writeCount = 0u;
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
			for ( int eye = 0; eye < 2; ++eye ) {
				if ( vkRT.sceneSets[ s ][ eye ] == VK_NULL_HANDLE ) continue;
				VkWriteDescriptorSet &w = writes[ writeCount++ ];
				memset( &w, 0, sizeof( w ) );
				w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				w.dstSet = vkRT.sceneSets[ s ][ eye ];
				w.dstBinding = 11;
				w.descriptorCount = 1;
				w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				w.pImageInfo = &skyInfo;
				vkRT.lastSkyView[ s ][ eye ] = vkRT.dummyCubeView;
				vkRT.lastSkySampler[ s ][ eye ] = vkRT.fallbackSampler;
				vkRT.lastSkyGen[ s ][ eye ] = 0u;
			}
		}
		if ( writeCount > 0u ) {
			vkUpdateDescriptorSets( vkCtx.device, writeCount, writes, 0, NULL );
		}
	}
	vkRT.hasPrevViewProj[ 0 ] = false;
	vkRT.hasPrevViewProj[ 1 ] = false;
	vkRT.accumFrame[ 0 ] = 0;
	vkRT.accumFrame[ 1 ] = 0;
	vkRT.sharedSceneWorld = NULL;
	vkRT.irradCacheNeedsClear = true;
	VK_RT_ResetPassHistory();
}

void VK_RayTracing_ResetAccumulation( void ) {
	vkRT.accumFrame[ 0 ] = 0;
	vkRT.accumFrame[ 1 ] = 0;
	vkRT.hasPrevViewProj[ 0 ] = false;
	vkRT.hasPrevViewProj[ 1 ] = false;
	vkRT.irradCacheNeedsClear = true;
	VK_RT_ResetPassHistory();
}

void VK_RT_RequestIrradCacheClear( void ) {
	vkRT.irradCacheNeedsClear = true;
}

static void VK_RT_ProcessPendingCompactions( VkCommandBuffer cmd, int slot ) {
	const uint32_t count = vkRT.compactPendingCount[ slot ];
	if ( count == 0 || vkRT.compactQueryPools[ slot ] == VK_NULL_HANDLE ) {
		return;
	}
	// This slot's fence just finished before BeginFrame, so query results are ready!
	uint64_t compactedSizes[ RT_MAX_COMPACT_QUERIES ];
	memset( compactedSizes, 0, sizeof( compactedSizes ) );
	const VkResult qres = vkGetQueryPoolResults(
		vkCtx.device,
		vkRT.compactQueryPools[ slot ],
		0,
		count,
		sizeof( uint64_t ) * count,
		compactedSizes,
		sizeof( uint64_t ),
		VK_QUERY_RESULT_64_BIT );
	if ( qres != VK_SUCCESS ) {
		for ( uint32_t i = 0; i < count; ++i ) {
			if ( vkRT.compactPendingEntries[ slot ][ i ] != NULL ) {
				vkRT.compactPendingEntries[ slot ][ i ]->compactPending = false;
			}
		}
		vkRT.compactPendingCount[ slot ] = 0;
		return;
	}

	bool anyCopied = false;
	for ( uint32_t i = 0; i < count; ++i ) {
		vkRTStaticBlasEntry_t *entry = vkRT.compactPendingEntries[ slot ][ i ];
		vkRT.compactPendingEntries[ slot ][ i ] = NULL;
		if ( entry == NULL || !entry->compactPending || entry->blas == VK_NULL_HANDLE ) {
			continue;
		}
		entry->compactPending = false;
		const uint64_t cSize = compactedSizes[ i ];
		if ( cSize == 0 || cSize >= entry->currentBytes ) {
			entry->compacted = true;
			continue;
		}
		vkRTBuffer_t compactBuf = {};
		if ( !VK_RT_CreateBuffer( compactBuf, cSize,
				VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
			continue;
		}
		VkAccelerationStructureCreateInfoKHR asci = {};
		asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		asci.buffer = compactBuf.buffer;
		asci.size = cSize;
		asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		VkAccelerationStructureKHR compactAs = VK_NULL_HANDLE;
		if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &compactAs ) != VK_SUCCESS ) {
			VK_RT_DestroyBuffer( compactBuf );
			continue;
		}
		VkCopyAccelerationStructureInfoKHR copyInfo = {};
		copyInfo.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
		copyInfo.src = entry->blas;
		copyInfo.dst = compactAs;
		copyInfo.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
		vkCmdCopyAccelerationStructureKHR( cmd, &copyInfo );
		anyCopied = true;

		// Defer-destroy the uncompacted BLAS after this slot completes
		VK_RT_DeferDestroyAS( slot, entry->blas, entry->blasBuf );
		vkRT.staticBlasBytes -= entry->currentBytes;
		entry->blas = compactAs;
		entry->blasBuf = compactBuf;
		entry->currentBytes = cSize;
		vkRT.staticBlasBytes += cSize;
		VkAccelerationStructureDeviceAddressInfoKHR dai = {};
		dai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		dai.accelerationStructure = compactAs;
		entry->blasAddress = vkGetAccelerationStructureDeviceAddressKHR( vkCtx.device, &dai );
		entry->compacted = true;
		vkRT.lastCompactedBlasCount++;
	}
	vkRT.compactPendingCount[ slot ] = 0;

	if ( anyCopied ) {
		VkMemoryBarrier2 barrier = {};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &barrier;
		vkCmdPipelineBarrier2( cmd, &dep );
	}
}

void VK_RayTracing_BeginFrame( int slot ) {
	if ( !R_RenderThread_OnRenderThread() ) {
		VK_RayTracing_SnapshotFrameState();
	}
	vkRT.activeSlot = slot;
	vkRT.activeEye = 0;
	vkRT.eyeReusedSharedScene = false;
	vkRT.preparedView = NULL;
	vkRT.viewReady = false;
	vkRT.portalSkyDrawnThisFrame = false;
	vkRT.lightGridBuiltInPrepare = false;
	VK_RayTracing_PublishAvailabilityCVars();

	const vkRTFrameSnapshot_t &snap = vkRTSnap;
	const int activeMode = VK_RayTracing_ActiveMode();
	const bool forceFallback = snap.forceFallback;
	// P1-5: detect mode transitions (e.g. 2->0->2) or fallback toggles so stale temporal
	// history, reservoirs, and irradiance cache never bleed across mode switches.
	if ( vkRT.gpuInitialized ) {
		// Always flush deferred AS destructions once this slot's fence has retired,
		// even when r_rayTracing == 0, so AS objects never leak across mode toggles.
		VK_RT_FlushDeferredAS( slot );
		VK_RT_BeginPassFrame( slot );
		if ( activeMode != vkRT.lastActiveMode || forceFallback != vkRT.lastForceFallback ) {
			if ( vkRT.lastActiveMode != 0 || activeMode != 0 ) {
				VK_RayTracing_ResetAccumulation();
			}
			vkRT.lastActiveMode = activeMode;
			vkRT.lastForceFallback = forceFallback;
		}
	}

	// Keep r_rayTracing 0 completely zero-cost
	if ( snap.rayTracing <= 0 ) {
		vkRT.fallbackWarned = false;
		return;
	}
	if ( !vkRT.gpuInitialized ) {
		return;
	}
	// Reclaim idle dynamic BLAS slots within [0..dynamicBlasHighWater)
	uint32_t newHighWater = 0u;
	const uint32_t scanEnd = Min( vkRT.dynamicBlasHighWater[ slot ], RT_MAX_DYNAMIC_BLAS_PER_SLOT );
	for ( uint32_t d = 0u; d < scanEnd; ++d ) {
		auto &db = vkRT.dynamicBlas[ slot ][ d ];
		if ( db.blas != VK_NULL_HANDLE ) {
			if ( vkRT.frameCounter > db.lastUsedFrame + RT_DYNAMIC_BLAS_IDLE_FRAMES ) {
				if ( vkRT.dynamicBlasBytes >= db.blasBuf.size ) {
					vkRT.dynamicBlasBytes -= db.blasBuf.size;
				}
				vkRT.dynBlasKeyMap[ slot ].erase( db.entitySurfKey );
				if ( vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
					vkDestroyAccelerationStructureKHR( vkCtx.device, db.blas, NULL );
				}
				VK_RT_DestroyBuffer( db.blasBuf );
				memset( &db, 0, sizeof( db ) );
			} else {
				newHighWater = d + 1u;
			}
		}
	}
	vkRT.dynamicBlasHighWater[ slot ] = newHighWater;
	vkRT.stagingCursor[ slot ] = 0;
	vkRT.dynVertCursor[ slot ] = 0;
	vkRT.dynIndexCursor[ slot ] = 0;
	vkRT.shadowDrawCursor[ slot ] = 0;
	vkRT.shadowDrawFlushedCursor[ slot ] = 0;
	vkRT.preparedEyesInSlot[ slot ] = 0u;
	vkRT.dynamicBlasUsed[ slot ] = 0;
	vkRT.frameCounter++;
}

static void VK_RT_EnforceMemoryBudget( int slot ) {
	const uint64_t budgetBytes = static_cast<uint64_t>( Max( 32, vkRTSnap.memoryBudgetMB ) ) << 20;
	uint64_t passImgBytes = 0, passResBytes = 0;
	VK_RT_GetPassMemoryBytes( passImgBytes, passResBytes );
	const uint64_t totalUsed = vkRT.staticBlasBytes + vkRT.dynamicBlasBytes + vkRT.tlasBytes
		+ vkRT.auxBufferBytes
		+ RT_STATIC_VERT_POOL_BYTES + RT_STATIC_INDEX_POOL_BYTES + passImgBytes + passResBytes;
	if ( totalUsed <= budgetBytes || vkRT.staticBlasMap.size() < 32 ) {
		return;
	}
	auto &candidates = vkRT.scratchEvictCandidates;
	candidates.clear();
	for ( auto &kv : vkRT.staticBlasMap ) {
		vkRTStaticBlasEntry_t *e = kv.second;
		// Use a 60-frame LRU grace period so visible-room geometry is not thrashed when fixed
		// pass targets alone approach a small r_rtMemoryBudgetMB setting.
		if ( e != NULL && !e->compactPending && vkRT.frameCounter > e->lastUsedFrame + 60ull ) {
			candidates.push_back( e );
		}
	}
	if ( candidates.empty() ) {
		return;
	}
	std::sort( candidates.begin(), candidates.end(), []( const vkRTStaticBlasEntry_t *a, const vkRTStaticBlasEntry_t *b ) {
		return a->lastUsedFrame < b->lastUsedFrame;
	} );
	uint64_t reclaimed = 0;
	const uint64_t targetReclaim = totalUsed - ( budgetBytes * 7 / 8 );
	for ( vkRTStaticBlasEntry_t *e : candidates ) {
		if ( reclaimed >= targetReclaim ) break;
		vkRT.staticBlasMap.erase( e->key );
		vkRT.staticBlasBytes -= e->currentBytes;
		vkRT.staticBlasUncompactedBytes -= e->uncompactedBytes;
		if ( e->compacted && vkRT.lastCompactedBlasCount > 0 ) vkRT.lastCompactedBlasCount--;
		reclaimed += e->currentBytes;
		// Defer both AS destruction and static virtual-pool frees behind slot retirement.
		VK_RT_DeferDestroyAS( slot, e->blas, e->blasBuf, e->vertAlloc, e->indexAlloc );
		delete e;
	}
}

static uint32_t VK_RT_RegisterBindlessImage( idImage *img, bool elideWhite = false ) {
	if ( img == NULL || ( elideWhite && img == globalImages->whiteImage ) ) {
		return RT_TEX_INVALID;
	}
	const unsigned int texnum = img->GetDeviceHandle();
	if ( !img->IsLoaded() || texnum >= vkRT.bindlessCapacity ) {
		return RT_TEX_INVALID;
	}
	vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
	if ( entry == NULL || !entry->inUse || entry->view == VK_NULL_HANDLE || entry->viewType != VK_IMAGE_VIEW_TYPE_2D ) {
		return RT_TEX_INVALID;
	}
	if ( entry->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
		VK_Exec_TransitionImageForSampling( img );
	}
	const int slot = ( vkRT.activeSlot >= 0 && vkRT.activeSlot < VK_FRAMES_IN_FLIGHT ) ? vkRT.activeSlot : 0;
	const int eye = ( vkRT.activeEye == 1 ) ? 1 : 0;
	if ( eye == 0 && vkRTSnap.stereoActive ) {
		if ( vkRT.sharedBindlessStamp[ texnum ] != vkRT.sharedBindlessStampGen ) {
			vkRT.sharedBindlessStamp[ texnum ] = vkRT.sharedBindlessStampGen;
			vkRT.sharedBindlessUsed.push_back( texnum );
		}
	}
	if ( vkRT.bindlessGenerations[ slot ][ eye ][ texnum ] != entry->generation ) {
		VkDescriptorImageInfo imgInfo = {};
		imgInfo.sampler = entry->sampler != VK_NULL_HANDLE ? entry->sampler : vkRT.fallbackSampler;
		imgInfo.imageView = entry->view;
		imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		vkRT.scratchBindlessSlots.push_back( texnum );
		vkRT.scratchBindlessInfos.push_back( imgInfo );
		vkRT.bindlessGenerations[ slot ][ eye ][ texnum ] = entry->generation;
	}
	return texnum;
}

static void VK_RT_FlushBindlessUpdates( int slot, int eye ) {
	const size_t count = vkRT.scratchBindlessInfos.size();
	if ( count == 0 ) {
		return;
	}
	vkRT.scratchBindlessWrites.resize( count );
	for ( size_t i = 0; i < count; ++i ) {
		VkWriteDescriptorSet &w = vkRT.scratchBindlessWrites[ i ];
		memset( &w, 0, sizeof( w ) );
		w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		w.dstSet = vkRT.sceneSets[ slot ][ eye ];
		w.dstBinding = 10;
		w.dstArrayElement = vkRT.scratchBindlessSlots[ i ];
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		w.pImageInfo = &vkRT.scratchBindlessInfos[ i ];
	}
	vkUpdateDescriptorSets( vkCtx.device, static_cast<uint32_t>( count ), vkRT.scratchBindlessWrites.data(), 0, NULL );
	vkRT.scratchBindlessSlots.clear();
	vkRT.scratchBindlessInfos.clear();
}

static void VK_RT_UpdateSkyCubeDescriptor( idImage *skyImg, int eye ) {
	const int slot = ( vkRT.activeSlot >= 0 && vkRT.activeSlot < VK_FRAMES_IN_FLIGHT ) ? vkRT.activeSlot : 0;
	VkImageView view = vkRT.dummyCubeView;
	VkSampler samp = vkRT.fallbackSampler;
	uint32_t gen = 0u;
	if ( skyImg != NULL && skyImg->IsLoaded() ) {
		vkImageEntry_t *e = VK_Image_GetEntry( skyImg->GetDeviceHandle() );
		if ( e != NULL && e->inUse && e->isCube && e->view != VK_NULL_HANDLE ) {
			if ( e->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
				VK_Exec_TransitionImageForSampling( skyImg );
			}
			view = e->view;
			samp = e->sampler != VK_NULL_HANDLE ? e->sampler : vkRT.fallbackSampler;
			gen = e->generation;
		}
	}
	if ( view == VK_NULL_HANDLE ) {
		return;
	}
	// P0-8: Include entry->generation so driver handle recycling after reloadImages never skips the update.
	if ( view == vkRT.lastSkyView[ slot ][ eye ]
			&& samp == vkRT.lastSkySampler[ slot ][ eye ]
			&& gen == vkRT.lastSkyGen[ slot ][ eye ] ) {
		return;
	}
	VkDescriptorImageInfo info = {};
	info.sampler = samp;
	info.imageView = view;
	info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet write = {};
	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.dstSet = vkRT.sceneSets[ slot ][ eye ];
	write.dstBinding = 11;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &info;
	vkUpdateDescriptorSets( vkCtx.device, 1, &write, 0, NULL );
	vkRT.lastSkyView[ slot ][ eye ] = view;
	vkRT.lastSkySampler[ slot ][ eye ] = samp;
	vkRT.lastSkyGen[ slot ][ eye ] = gen;
}

// Pack idDrawVert into 64-byte RTVertex (with optional previous positions and smooth
// normal derivation when an off-screen/shadow-only dynamic mesh leaves vertex normals zeroed).
static void VK_RT_PackVertices( vkRTVertex_t *dst, const idDrawVert *src, int count,
		const glIndex_t *indices, int numIndexes, const idVec3 *prevPos ) {
	bool hasZeroNormal = false;
	for ( int i = 0; i < count; ++i ) {
		const idDrawVert &v = src[ i ];
		vkRTVertex_t &o = dst[ i ];
		o.posU[ 0 ] = v.xyz.x;
		o.posU[ 1 ] = v.xyz.y;
		o.posU[ 2 ] = v.xyz.z;
		o.posU[ 3 ] = v.st.x;
		const float nLenSq = v.normal.LengthSqr();
		if ( nLenSq < 1e-6f ) {
			hasZeroNormal = true;
			o.normV[ 0 ] = 0.0f;
			o.normV[ 1 ] = 0.0f;
			o.normV[ 2 ] = 0.0f;
		} else {
			o.normV[ 0 ] = v.normal.x;
			o.normV[ 1 ] = v.normal.y;
			o.normV[ 2 ] = v.normal.z;
		}
		o.normV[ 3 ] = v.st.y;
		o.tangentS[ 0 ] = v.tangents[ 0 ].x;
		o.tangentS[ 1 ] = v.tangents[ 0 ].y;
		o.tangentS[ 2 ] = v.tangents[ 0 ].z;
		const idVec3 crossN = v.normal.Cross( v.tangents[ 0 ] );
		o.tangentS[ 3 ] = ( crossN * v.tangents[ 1 ] < 0.0f ) ? -1.0f : 1.0f;
		if ( prevPos != NULL ) {
			o.prevPosCol[ 0 ] = prevPos[ i ].x;
			o.prevPosCol[ 1 ] = prevPos[ i ].y;
			o.prevPosCol[ 2 ] = prevPos[ i ].z;
		} else {
			o.prevPosCol[ 0 ] = v.xyz.x;
			o.prevPosCol[ 1 ] = v.xyz.y;
			o.prevPosCol[ 2 ] = v.xyz.z;
		}
		const uint32_t packedColor = ( uint32_t( v.color[ 0 ] ) )
			| ( uint32_t( v.color[ 1 ] ) << 8 )
			| ( uint32_t( v.color[ 2 ] ) << 16 )
			| ( uint32_t( v.color[ 3 ] ) << 24 );
		o.prevPosCol[ 3 ] = BitsToFloat( packedColor );
	}
	if ( hasZeroNormal && indices != NULL && numIndexes >= 3 ) {
		for ( int t = 0; t + 2 < numIndexes; t += 3 ) {
			const int i0 = static_cast<int>( indices[ t + 0 ] );
			const int i1 = static_cast<int>( indices[ t + 1 ] );
			const int i2 = static_cast<int>( indices[ t + 2 ] );
			if ( i0 < 0 || i0 >= count || i1 < 0 || i1 >= count || i2 < 0 || i2 >= count ) {
				continue;
			}
			// Quake 4 triangles are CW (R_DeriveFacePlanes): outward normal is (p2 - p0) x (p1 - p0).
			const idVec3 fn = ( src[ i2 ].xyz - src[ i0 ].xyz ).Cross( src[ i1 ].xyz - src[ i0 ].xyz );
			const int triIdx[ 3 ] = { i0, i1, i2 };
			for ( int k = 0; k < 3; ++k ) {
				const int vi = triIdx[ k ];
				if ( src[ vi ].normal.LengthSqr() < 1e-6f ) {
					dst[ vi ].normV[ 0 ] += fn.x;
					dst[ vi ].normV[ 1 ] += fn.y;
					dst[ vi ].normV[ 2 ] += fn.z;
				}
			}
		}
		for ( int i = 0; i < count; ++i ) {
			if ( src[ i ].normal.LengthSqr() < 1e-6f ) {
				idVec3 n( dst[ i ].normV[ 0 ], dst[ i ].normV[ 1 ], dst[ i ].normV[ 2 ] );
				if ( n.LengthSqr() > 1e-12f ) {
					n.Normalize();
				} else {
					n.Set( 0.0f, 0.0f, 1.0f );
				}
				dst[ i ].normV[ 0 ] = n.x;
				dst[ i ].normV[ 1 ] = n.y;
				dst[ i ].normV[ 2 ] = n.z;
			}
		}
	}
}

static const idDrawVert *VK_RT_GetTriVerts( const srfTriangles_t *tri ) {
	if ( tri == NULL || tri->numVerts <= 0 ) {
		return NULL;
	}
	if ( tri->ambientCache != NULL && tri->ambientCache->virtMem != NULL
			&& ( tri->ambientCache->tag == TAG_USED || tri->ambientCache->tag == TAG_TEMP || tri->ambientCache->tag == TAG_FIXED ) ) {
		return reinterpret_cast<const idDrawVert *>(
			static_cast<const byte *>( tri->ambientCache->virtMem ) + tri->ambientCache->offset );
	}
	return tri->verts;
}

static const glIndex_t *VK_RT_GetTriIndexes( const srfTriangles_t *tri ) {
	if ( tri == NULL || tri->numIndexes <= 0 ) {
		return NULL;
	}
	if ( tri->indexes != NULL ) {
		return tri->indexes;
	}
	if ( tri->indexCache != NULL && tri->indexCache->virtMem != NULL
			&& ( tri->indexCache->tag == TAG_USED || tri->indexCache->tag == TAG_TEMP || tri->indexCache->tag == TAG_FIXED ) ) {
		return reinterpret_cast<const glIndex_t *>(
			static_cast<const byte *>( tri->indexCache->virtMem ) + tri->indexCache->offset );
	}
	return NULL;
}

// Evaluate texture matrix from stage (mirrors R_GetShaderTextureMatrix).
// P1-1: Only write [0..2]; preserve [3] which packs matFlags, IOR, opacity, and indirectEmissiveWeight!
static void VK_RT_EvalTexMatrix( const shaderStage_t *stage, const float *regs, float outS[ 4 ], float outT[ 4 ] ) {
	outS[ 0 ] = 1.0f; outS[ 1 ] = 0.0f; outS[ 2 ] = 0.0f;
	outT[ 0 ] = 0.0f; outT[ 1 ] = 1.0f; outT[ 2 ] = 0.0f;
	if ( stage == NULL || regs == NULL || !stage->texture.hasMatrix ) {
		return;
	}
	float m[ 16 ];
	RB_GetShaderTextureMatrix( regs, &stage->texture, m );
	outS[ 0 ] = m[ 0 ]; outS[ 1 ] = m[ 4 ]; outS[ 2 ] = m[ 12 ];
	outT[ 0 ] = m[ 1 ]; outT[ 1 ] = m[ 5 ]; outT[ 2 ] = m[ 13 ];
}

uint8_t VK_RT_ClassifyMaterial( const idMaterial *material ) {
	if ( material == NULL ) {
		return 0u;
	}
	const uint32_t curDeclGen = R_MaterialDeclGeneration();
	if ( vkRT.materialClassDeclGen != curDeclGen ) {
		vkRT.materialClassCache.clear();
		vkRT.materialClassDeclGen = curDeclGen;
	}
	auto it = vkRT.materialClassCache.find( material );
	if ( it != vkRT.materialClassCache.end() ) {
		return it->second;
	}
	uint8_t cls = 0u;
	const char *name = material->GetName();
	if ( name != NULL && name[ 0 ] != '\0' ) {
		if ( idStr::FindText( name, "glass", false ) >= 0 || idStr::FindText( name, "window", false ) >= 0 ) {
			cls |= RT_CLASS_GLASS;
		}
		if ( idStr::FindText( name, "water", false ) >= 0 || idStr::FindText( name, "liquid", false ) >= 0 || idStr::FindText( name, "slime", false ) >= 0 ) {
			cls |= RT_CLASS_WATER;
		}
		if ( material->GetSurfaceType() == SURFTYPE_METAL
				|| idStr::FindText( name, "metal", false ) >= 0
				|| idStr::FindText( name, "steel", false ) >= 0
				|| idStr::FindText( name, "chrome", false ) >= 0 ) {
			cls |= RT_CLASS_METAL;
		}
	} else if ( material->GetSurfaceType() == SURFTYPE_METAL ) {
		cls |= RT_CLASS_METAL;
	}

	// RT-12: Detect eligible mirror surfaces (stock `mirror` SS_SUBVIEW or DI_MIRROR_RENDER /
	// DI_REFLECTION_RENDER), live screen materials (DI_REMOTE_RENDER / cinematic), and
	// opaque/alpha-tested lit decals (soft-alpha decals stay on the raster overlay pass).
	bool hasMirrorStage = false;
	bool hasNonMirrorSubview = false;
	bool hasLiveScreenStage = false;
	bool hasDiffuseLit = material->HasPBR();
	bool hasAlphaTestStage = false;
	const int numStages = material->GetNumStages();
	for ( int s = 0; s < numStages; ++s ) {
		const shaderStage_t *st = material->GetStage( s );
		if ( st == NULL ) continue;
		if ( st->texture.dynamic == DI_MIRROR_RENDER || st->texture.dynamic == DI_REFLECTION_RENDER ) {
			hasMirrorStage = true;
		} else if ( st->texture.dynamic == DI_REMOTE_RENDER ) {
			hasNonMirrorSubview = true;
			hasLiveScreenStage = true;
		} else if ( st->texture.dynamic == DI_XRAY_RENDER || st->texture.dynamic == DI_REFRACTION_RENDER ) {
			hasNonMirrorSubview = true;
		}
		if ( st->texture.cinematic != NULL ) {
			hasLiveScreenStage = true;
		}
		if ( st->lighting == SL_DIFFUSE ) {
			hasDiffuseLit = true;
		}
		if ( st->hasAlphaTest ) {
			hasAlphaTestStage = true;
		}
	}
	const bool isStockSubviewMirror = ( material->GetSort() == SS_SUBVIEW )
		&& !material->IsPortalSky() && !hasNonMirrorSubview;
	if ( ( hasMirrorStage || isStockSubviewMirror ) && !hasNonMirrorSubview
			&& material->GetEntityGui() == 0 && material->GlobalGui() == NULL ) {
		cls |= RT_CLASS_MIRROR;
	}
	if ( hasLiveScreenStage ) {
		cls |= RT_CLASS_LIVE_SCREEN;
	}
	if ( hasDiffuseLit && ( material->Coverage() == MC_OPAQUE || material->Coverage() == MC_PERFORATED || hasAlphaTestStage )
			&& !material->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
		cls |= RT_CLASS_LIT_DECAL;
	}

	if ( vkRT.materialClassCache.size() < 8192 ) {
		vkRT.materialClassCache[ material ] = cls;
	}
	return cls;
}

// RT-12: Shared predicate for surfaces that Mode 2 owns directly (translucent glass/water,
// eligible mirror subviews, and — in raster-primary mode — opaque/alpha-tested lit decals) so
// VK_RT_RenderGBuffer and vk_GuiExecutor.cpp's pass 0/1 overlay filter stay 100% in sync.
bool VK_RayTracing_SurfaceOwnedByPathTracer( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->material == NULL || surf->space == NULL || surf->space->surfaceGuiSpace ) {
		return false;
	}
	const idMaterial *mat = surf->material;
	if ( !mat->IsDrawn() || mat->IsPortalSky() || VK_RayTracing_MaterialIsSky( mat )
			|| mat->GetSort() >= SS_POST_PROCESS || mat->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
		return false;
	}
	const deform_t deform = mat->Deform();
	if ( deform == DFRM_SPRITE || deform == DFRM_RECTSPRITE || deform == DFRM_TUBE
			|| deform == DFRM_PARTICLE || deform == DFRM_PARTICLE2 || deform == DFRM_FLARE ) {
		return false;
	}
	const uint8_t cls = VK_RT_ClassifyMaterial( mat );
	if ( ( cls & RT_CLASS_MIRROR ) != 0u ) {
		return true;
	}
	if ( surf->decalColorCache != NULL ) {
		// Fading lit decals require per-vertex alpha fade over the underlying surface;
		// keep them on the raster post-composite overlay pass so fade stays exact.
		return false;
	}
	const bool isDecal = ( mat->GetSort() >= SS_DECAL && mat->GetSort() < SS_FAR );
	if ( isDecal ) {
		return !vkRTSnap.primaryRays && !vkRTSnap.skipDecals && ( cls & RT_CLASS_LIT_DECAL ) != 0u;
	}
	if ( mat->Coverage() == MC_TRANSLUCENT && ( cls & ( RT_CLASS_GLASS | RT_CLASS_WATER ) ) != 0u ) {
		return true;
	}
	return false;
}

static void VK_RT_TranslateMaterial( const idMaterial *material, const float *regs, bool isSurfaceGui,
		vkRTMaterial_t &outMat, bool &outAlphaTest, bool &outTranslucent, bool &outEmissive ) {
	memset( &outMat, 0, sizeof( outMat ) );
	outMat.texIndices[ 0 ] = RT_TEX_INVALID;
	outMat.texIndices[ 1 ] = RT_TEX_INVALID;
	outMat.texIndices[ 2 ] = RT_TEX_INVALID;
	outMat.texIndices[ 3 ] = RT_TEX_INVALID;
	outMat.diffuseColor[ 0 ] = outMat.diffuseColor[ 1 ] = outMat.diffuseColor[ 2 ] = 1.0f;
	outMat.diffuseColor[ 3 ] = -1.0f; // opaque by default
	outMat.specularColor[ 0 ] = outMat.specularColor[ 1 ] = outMat.specularColor[ 2 ] = 0.25f;
	outMat.specularColor[ 3 ] = 0.72f; // default roughness
	outMat.emissiveColor[ 3 ] = 0.0f;  // default metallic
	outMat.uvMatrixS[ 0 ] = 1.0f;
	outMat.uvMatrixT[ 1 ] = 1.0f;
	outMat.uvMatrixT[ 3 ] = 1.0f; // IOR
	outMat.bumpUvS[ 0 ] = 1.0f;
	outMat.bumpUvS[ 3 ] = 1.0f; // opacity
	outMat.bumpUvT[ 1 ] = 1.0f;
	outMat.bumpUvT[ 3 ] = 1.0f; // indirect emissive weight

	outAlphaTest = false;
	outTranslucent = false;
	outEmissive = false;
	if ( material == NULL ) {
		return;
	}
	if ( !material->IsDrawn() ) {
		// Invisible shadow-proxy surface (`textures/common/shadow`, `shadow2`):
		// occludes shadow rays only; invisible to primary, reflection, GI and AO rays.
		outMat.uvMatrixS[ 3 ] = BitsToFloat( RT_MAT_SHADOW_ONLY );
		return;
	}

	uint32_t matFlags = 0u;
	const uint8_t matCls = VK_RT_ClassifyMaterial( material );
	// P1-7: Gate glass/water translucency strictly on Coverage() == MC_TRANSLUCENT so
	// opaque window_frame / water_pipe brushes remain solid shadow casters!
	const bool isTranslucentCov = ( material->Coverage() == MC_TRANSLUCENT );
	const bool nameGlass = isTranslucentCov && ( ( matCls & RT_CLASS_GLASS ) != 0u );
	const bool nameWater = isTranslucentCov && ( ( matCls & RT_CLASS_WATER ) != 0u );
	const bool isMirror = ( matCls & RT_CLASS_MIRROR ) != 0u;
	const bool nameMetal = ( matCls & RT_CLASS_METAL ) != 0u;

	if ( isTranslucentCov ) {
		outTranslucent = true;
		matFlags |= RT_MAT_TRANSLUCENT;
	}
	if ( isMirror ) {
		matFlags |= RT_MAT_MIRROR | RT_MAT_REFLECTIVE;
		outMat.diffuseColor[ 0 ] = outMat.diffuseColor[ 1 ] = outMat.diffuseColor[ 2 ] = 0.92f;
		outMat.specularColor[ 3 ] = 0.045f;
		outMat.emissiveColor[ 3 ] = 1.0f;
	} else if ( nameGlass ) {
		matFlags |= RT_MAT_GLASS | RT_MAT_REFLECTIVE;
		outMat.specularColor[ 3 ] = 0.06f;
		outMat.uvMatrixT[ 3 ] = 1.48f;
		outMat.bumpUvS[ 3 ] = 0.25f;
	} else if ( nameWater ) {
		matFlags |= RT_MAT_WATER | RT_MAT_REFLECTIVE;
		outMat.specularColor[ 3 ] = 0.05f;
		outMat.uvMatrixT[ 3 ] = 1.333f;
		outMat.bumpUvS[ 3 ] = 0.35f;
	} else if ( nameMetal ) {
		outMat.specularColor[ 3 ] = 0.34f;
		// Classic (non-PBR) stock metal textures author full diffuse albedo without
		// metallic energy conservation; keep derived metallic subtle so (1 - metallic)
		// preserves stock diffuse luminance on Strogg metal walls while keeping crisp
		// metallic Fresnel reflections (RT-07 / RT-09). Authored PBR keeps its own.
		outMat.emissiveColor[ 3 ] = 0.12f;
		matFlags |= RT_MAT_REFLECTIVE;
	}

	// Authored PBR material path (preserves exact authored maps & scalars, respects r_pbrMaterials)
	auto imageIsHardwareLinear = []( const idImage *img ) -> bool {
		return img != NULL && ( img->GetOpts().format == FMT_SRGBA8 || img->GetUsage() == TD_PBR_COLOR );
	};
	idImage *finalDiffImg = NULL;
	const bool isPBR = vkRTSnap.pbrMaterials && material->HasPBR()
		&& material->GetPBRInfo().workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS;
	if ( isPBR ) {
		const pbrMaterialInfo_t &pbr = material->GetPBRInfo();
		matFlags |= RT_MAT_PBR;
		if ( pbr.normalFormat == PBR_NORMAL_TANGENT_XYZ ) matFlags |= RT_MAT_NORMAL_XYZ;
		else if ( pbr.normalFormat == PBR_NORMAL_TANGENT_RG ) matFlags |= RT_MAT_NORMAL_RG;

		if ( pbr.albedo.present && pbr.albedo.image != NULL ) {
			outMat.texIndices[ 0 ] = VK_RT_RegisterBindlessImage( pbr.albedo.image );
			finalDiffImg = pbr.albedo.image;
		}
		if ( pbr.normal.present && pbr.normal.image != NULL ) {
			outMat.texIndices[ 1 ] = VK_RT_RegisterBindlessImage( pbr.normal.image );
		}
		if ( pbr.orm.present && pbr.orm.image != NULL ) {
			outMat.texIndices[ 2 ] = VK_RT_RegisterBindlessImage( pbr.orm.image );
			matFlags |= RT_MAT_ORM_PACKED;
		}
		const float pbrRough = ( regs != NULL && pbr.roughnessRegister >= 0 ) ? regs[ pbr.roughnessRegister ] : 0.5f;
		const float pbrMetal = ( regs != NULL && pbr.metallicRegister >= 0 ) ? regs[ pbr.metallicRegister ] : 0.0f;
		const float rough = idMath::ClampFloat( 0.045f, 1.0f, pbrRough );
		const float metal = idMath::ClampFloat( 0.0f, 1.0f, pbrMetal );
		outMat.specularColor[ 3 ] = rough;
		outMat.emissiveColor[ 3 ] = metal;
		if ( ( 1.0f - rough ) >= 0.25f || metal >= 0.25f ) {
			matFlags |= RT_MAT_REFLECTIVE;
		}
		if ( pbr.emissive.present && pbr.emissive.image != NULL ) {
			outMat.texIndices[ 3 ] = VK_RT_RegisterBindlessImage( pbr.emissive.image );
			if ( imageIsHardwareLinear( pbr.emissive.image ) ) {
				matFlags |= RT_MAT_EMIS_LINEAR_TEX;
			}
			for ( int c = 0; c < 3; ++c ) {
				const int reg = pbr.emissiveColorRegisters[ c ];
				outMat.emissiveColor[ c ] = ( regs != NULL && reg >= 0 ) ? Max( 0.0f, regs[ reg ] ) : 1.0f;
			}
			if ( outMat.emissiveColor[ 0 ] + outMat.emissiveColor[ 1 ] + outMat.emissiveColor[ 2 ] > 1e-3f ) {
				outEmissive = true;
				matFlags |= RT_MAT_EMISSIVE;
			}
		}
	}

	// Stock Quake 4 multi-stage translation.
	// P1-2: Track image binding separately from stage properties so PBR materials still
	// extract alphaTest, vertexColor, diffuse tint, and UV matrices from SL_DIFFUSE/SL_BUMP!
	bool hasDiffuseImg = ( outMat.texIndices[ 0 ] != RT_TEX_INVALID );
	bool hasAmbientAlphaImg = false;
	bool hasBumpImg = ( outMat.texIndices[ 1 ] != RT_TEX_INVALID );
	bool hasSpecImg = ( outMat.texIndices[ 2 ] != RT_TEX_INVALID );
	bool hasDiffuseProps = false;
	bool hasBumpProps = false;
	bool hasSpecProps = isPBR;
	bool sawModulate = false;
	bool sawInverseModulate = false;
	const int numStages = material->GetNumStages();

	for ( int s = 0; s < numStages; ++s ) {
		const shaderStage_t *st = material->GetStage( s );
		if ( st == NULL ) continue;
		if ( regs != NULL && regs[ st->conditionRegister ] == 0.0f ) continue;

		float col[ 4 ] = { 1.0f, 1.0f, 1.0f, 1.0f };
		if ( regs != NULL ) {
			col[ 0 ] = Max( 0.0f, regs[ st->color.registers[ 0 ] ] );
			col[ 1 ] = Max( 0.0f, regs[ st->color.registers[ 1 ] ] );
			col[ 2 ] = Max( 0.0f, regs[ st->color.registers[ 2 ] ] );
			col[ 3 ] = Max( 0.0f, regs[ st->color.registers[ 3 ] ] );
		}

		// RT-12: Live security cameras (DI_REMOTE_RENDER) and video maps (cinematic).
		// R_RemoteRender already writes the captured subview into st->texture.image;
		// cinematic stages upload frames into globalImages->cinematicImage.
		idImage *stageImg = st->texture.image;
		bool isLiveScreen = false;
		if ( st->texture.dynamic == DI_REMOTE_RENDER && stageImg != NULL ) {
			isLiveScreen = true;
		} else if ( st->texture.cinematic != NULL ) {
			if ( stageImg == NULL ) {
				stageImg = globalImages->cinematicImage;
			}
			isLiveScreen = ( stageImg != NULL );
		}

		if ( st->lighting == SL_DIFFUSE ) {
			if ( st->vertexColor == SVC_MODULATE ) sawModulate = true;
			else if ( st->vertexColor == SVC_INVERSE_MODULATE ) sawInverseModulate = true;
			if ( !hasDiffuseProps ) {
				if ( !hasDiffuseImg || hasAmbientAlphaImg ) {
					outMat.texIndices[ 0 ] = VK_RT_RegisterBindlessImage( stageImg, true );
					finalDiffImg = stageImg;
					hasDiffuseImg = true;
					hasAmbientAlphaImg = false;
				}
				if ( isMirror ) {
					// Preserve authored mirror tint/grime while keeping bright reflectance floor
					const float tintLum = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
					if ( tintLum > 0.05f ) {
						outMat.diffuseColor[ 0 ] = idMath::ClampFloat( 0.0f, 1.0f, col[ 0 ] ) * 0.92f;
						outMat.diffuseColor[ 1 ] = idMath::ClampFloat( 0.0f, 1.0f, col[ 1 ] ) * 0.92f;
						outMat.diffuseColor[ 2 ] = idMath::ClampFloat( 0.0f, 1.0f, col[ 2 ] ) * 0.92f;
					}
				} else if ( !isPBR ) {
					outMat.diffuseColor[ 0 ] = col[ 0 ];
					outMat.diffuseColor[ 1 ] = col[ 1 ];
					outMat.diffuseColor[ 2 ] = col[ 2 ];
				}
				VK_RT_EvalTexMatrix( st, regs, outMat.uvMatrixS, outMat.uvMatrixT );
				if ( st->hasAlphaTest ) {
					// Preserve 0.0 (keep all) and >1.0 (full burn-away dissolve) thresholds.
					outMat.diffuseColor[ 3 ] = ( regs != NULL ) ? idMath::ClampFloat( 0.0f, 1.01f, regs[ st->alphaTestRegister ] ) : 0.5f;
					outAlphaTest = true;
					matFlags |= RT_MAT_ALPHA_TEST;
				}
				hasDiffuseProps = true;
			}
		} else if ( st->lighting == SL_BUMP && !hasBumpProps ) {
			if ( !hasBumpImg ) {
				outMat.texIndices[ 1 ] = VK_RT_RegisterBindlessImage( stageImg );
				hasBumpImg = true;
			}
			VK_RT_EvalTexMatrix( st, regs, outMat.bumpUvS, outMat.bumpUvT );
			hasBumpProps = true;
		} else if ( st->lighting == SL_SPECULAR && !hasSpecProps ) {
			if ( !hasSpecImg ) {
				outMat.texIndices[ 2 ] = VK_RT_RegisterBindlessImage( stageImg );
				hasSpecImg = true;
			}
			outMat.specularColor[ 0 ] = col[ 0 ];
			outMat.specularColor[ 1 ] = col[ 1 ];
			outMat.specularColor[ 2 ] = col[ 2 ];
			const float specLum = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
			if ( !nameGlass && !nameWater && !isMirror ) {
				if ( nameMetal ) {
					outMat.specularColor[ 3 ] = idMath::ClampFloat( 0.16f, 0.65f, 0.58f - specLum * 0.35f );
					outMat.emissiveColor[ 3 ] = idMath::ClampFloat( 0.08f, 0.16f, 0.08f + specLum * 0.08f );
				} else {
					outMat.specularColor[ 3 ] = idMath::ClampFloat( 0.24f, 0.88f, 0.82f - specLum * 0.38f );
				}
				if ( ( 1.0f - outMat.specularColor[ 3 ] ) >= 0.25f || outMat.emissiveColor[ 3 ] >= 0.25f ) {
					matFlags |= RT_MAT_REFLECTIVE;
				}
			}
			hasSpecProps = true;
		} else if ( st->lighting == SL_AMBIENT ) {
			const int srcB = st->drawStateBits & GLS_SRCBLEND_BITS;
			const int dstB = st->drawStateBits & GLS_DSTBLEND_BITS;
			const bool isAdditive = ( dstB == GLS_DSTBLEND_ONE )
				&& ( srcB == GLS_SRCBLEND_ONE || srcB == GLS_SRCBLEND_SRC_ALPHA );
			const bool isOpaqueUnlit = ( srcB == GLS_SRCBLEND_ONE && dstB == GLS_DSTBLEND_ZERO );
			if ( st->hasAlphaTest && !outAlphaTest ) {
				outMat.diffuseColor[ 3 ] = ( regs != NULL ) ? idMath::ClampFloat( 0.0f, 1.01f, regs[ st->alphaTestRegister ] ) : 0.5f;
				outAlphaTest = true;
				matFlags |= RT_MAT_ALPHA_TEST;
				if ( !hasDiffuseImg && stageImg != NULL ) {
					outMat.texIndices[ 0 ] = VK_RT_RegisterBindlessImage( stageImg, true );
					finalDiffImg = stageImg;
					VK_RT_EvalTexMatrix( st, regs, outMat.uvMatrixS, outMat.uvMatrixT );
					hasDiffuseImg = true;
					hasAmbientAlphaImg = true;
				}
			}
			// A `maskcolor` stage writes only destination alpha, and its makealpha()
			// image has white RGB; ambient stages precede the diffuse stage, so it
			// would otherwise pass as an unlit emitter (RT-07). Also reject additive
			// cubemap/texgen reflection stages (TT_CUBIC / TG_REFLECT_CUBE) that are
			// not 2D emitters.
			const bool writesColor = ( st->drawStateBits & GLS_COLORMASK ) == 0;
			const bool is2DExplicit = isLiveScreen
				|| ( st->texture.texgen == TG_EXPLICIT
					&& ( stageImg == NULL || stageImg->GetOpts().textureType == TT_2D ) );
			if ( writesColor && !isMirror && !outEmissive && is2DExplicit
					&& ( isAdditive || isSurfaceGui || isLiveScreen || ( isOpaqueUnlit && !hasDiffuseImg ) ) ) {
				// Scale GUI emission by stage alpha so faded/invisible GUI overlay quads emit zero
				// instead of turning dark backing panels into 0.85-radiance glowing slabs (RT-12).
				const float alphaWeight = isSurfaceGui ? idMath::ClampFloat( 0.0f, 1.0f, col[ 3 ] ) : 1.0f;
				const float eLum = ( 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ] ) * alphaWeight;
				if ( eLum > 0.02f || ( isLiveScreen && alphaWeight > 0.02f ) ) {
					const uint32_t emisTex = VK_RT_RegisterBindlessImage( stageImg, !isLiveScreen );
					if ( stageImg == NULL || stageImg == globalImages->whiteImage || emisTex != RT_TEX_INVALID ) {
						outMat.texIndices[ 3 ] = emisTex;
						if ( imageIsHardwareLinear( stageImg ) ) {
							matFlags |= RT_MAT_EMIS_LINEAR_TEX;
						}
						if ( !hasDiffuseProps && st->texture.hasMatrix ) {
							VK_RT_EvalTexMatrix( st, regs, outMat.uvMatrixS, outMat.uvMatrixT );
						}
						// Convert sRGB stage color to linear radiance
						outMat.emissiveColor[ 0 ] = powf( Max( col[ 0 ] * alphaWeight, 0.0f ), 2.2f );
						outMat.emissiveColor[ 1 ] = powf( Max( col[ 1 ] * alphaWeight, 0.0f ), 2.2f );
						outMat.emissiveColor[ 2 ] = powf( Max( col[ 2 ] * alphaWeight, 0.0f ), 2.2f );
						if ( isLiveScreen && eLum <= 0.02f ) {
							outMat.emissiveColor[ 0 ] = outMat.emissiveColor[ 1 ] = outMat.emissiveColor[ 2 ] = 0.85f;
						}
						if ( !hasDiffuseImg ) {
							outMat.texIndices[ 0 ] = outMat.texIndices[ 3 ];
							finalDiffImg = stageImg;
							outMat.diffuseColor[ 0 ] = outMat.diffuseColor[ 1 ] = outMat.diffuseColor[ 2 ] = 0.05f;
						}
						outEmissive = true;
						matFlags |= RT_MAT_EMISSIVE;
					}
				}
			}
		}
	}

	if ( finalDiffImg != NULL && imageIsHardwareLinear( finalDiffImg ) ) {
		matFlags |= RT_MAT_ALBEDO_LINEAR_TEX;
	}

	// Propagate single-layer vertex-color modulation to RT_EvaluateHit (avoid blacking out
	// two-layer vertex blends that pair SVC_MODULATE + SVC_INVERSE_MODULATE).
	if ( sawModulate && !sawInverseModulate ) {
		matFlags |= RT_MAT_SVC_MODULATE;
	} else if ( sawInverseModulate && !sawModulate ) {
		matFlags |= RT_MAT_SVC_INVERSE;
	}

	// Preserve packed matFlags in uvMatrixS[3]
	outMat.uvMatrixS[ 3 ] = BitsToFloat( matFlags );
}

// The alpha-test decision VK_RT_TranslateMaterial makes, without registering
// images and with every stage counted (no registers to evaluate conditions):
// the first diffuse stage's alpha test, or any alpha-tested ambient stage.
static bool VK_RT_MaterialHintsAlphaTest( const idMaterial *material ) {
	if ( material == NULL || !material->IsDrawn() ) {
		return false;
	}
	bool sawDiffuse = false;
	const int numStages = material->GetNumStages();
	for ( int s = 0; s < numStages; ++s ) {
		const shaderStage_t *st = material->GetStage( s );
		if ( st == NULL ) continue;
		if ( st->lighting == SL_DIFFUSE ) {
			if ( !sawDiffuse ) {
				sawDiffuse = true;
				if ( st->hasAlphaTest ) return true;
			}
		} else if ( st->lighting == SL_AMBIENT && st->hasAlphaTest ) {
			return true;
		}
	}
	return false;
}

// Reclaim static virtual-pool ranges from entries unreferenced for > VK_FRAMES_IN_FLIGHT+1
// frames so mega-maps never permanently stall static BLAS allocation on pool exhaustion.
static bool VK_RT_EvictStaticPoolForSpace( int slot, VkDeviceSize needVertBytes, VkDeviceSize needIndexBytes ) {
	const uint64_t safeAge = static_cast<uint64_t>( VK_FRAMES_IN_FLIGHT ) + 2ull;
	auto &candidates = vkRT.scratchEvictCandidates;
	candidates.clear();
	for ( auto &kv : vkRT.staticBlasMap ) {
		vkRTStaticBlasEntry_t *e = kv.second;
		if ( e != NULL && !e->compactPending && e->pendingBuildIndex < 0
				&& vkRT.frameCounter > e->lastUsedFrame + safeAge ) {
			candidates.push_back( e );
		}
	}
	if ( candidates.empty() ) {
		return false;
	}
	std::sort( candidates.begin(), candidates.end(), []( const vkRTStaticBlasEntry_t *a, const vkRTStaticBlasEntry_t *b ) {
		return a->lastUsedFrame < b->lastUsedFrame;
	} );
	VkDeviceSize freedV = 0, freedI = 0;
	const VkDeviceSize goalV = needVertBytes * 4u;
	const VkDeviceSize goalI = needIndexBytes * 4u;
	bool evictedAny = false;
	for ( vkRTStaticBlasEntry_t *e : candidates ) {
		if ( evictedAny && freedV >= goalV && freedI >= goalI ) {
			break;
		}
		vkRT.staticBlasMap.erase( e->key );
		vkRT.staticBlasBytes -= e->currentBytes;
		vkRT.staticBlasUncompactedBytes -= e->uncompactedBytes;
		if ( e->compacted && vkRT.lastCompactedBlasCount > 0 ) vkRT.lastCompactedBlasCount--;
		freedV += static_cast<VkDeviceSize>( e->numVerts ) * sizeof( vkRTVertex_t );
		freedI += static_cast<VkDeviceSize>( e->numIndexes ) * sizeof( uint32_t );
		// Safe to return virtual-pool subranges immediately: no in-flight slot has referenced
		// this entry for > VK_FRAMES_IN_FLIGHT+1 frames; still defer AS object teardown cleanly.
		if ( e->vertAlloc != VK_NULL_HANDLE && vkRT.staticVertBlock != VK_NULL_HANDLE ) {
			vmaVirtualFree( vkRT.staticVertBlock, e->vertAlloc );
		}
		if ( e->indexAlloc != VK_NULL_HANDLE && vkRT.staticIndexBlock != VK_NULL_HANDLE ) {
			vmaVirtualFree( vkRT.staticIndexBlock, e->indexAlloc );
		}
		VK_RT_DeferDestroyAS( slot, e->blas, e->blasBuf );
		delete e;
		evictedAny = true;
	}
	return evictedAny;
}

static vkRTStaticBlasEntry_t *VK_RT_GetOrQueueStaticBlas( const srfTriangles_t *tri, bool alphaTest,
		std::vector<VkBufferCopy> &vertCopies, std::vector<VkBufferCopy> &indexCopies,
		std::vector<vkRTStaticBlasEntry_t *> &newBuilds, int slot ) {
	vkRTStaticGeoKey_t key;
	key.ptr = static_cast<uint64_t>( reinterpret_cast<uintptr_t>( tri ) );
	// P2-3: Immutable static geometry (tri->verts != NULL && !deformedSurface) uses cacheSerial = 0
	// so off-screen BSP surfaces (ambientCache == NULL) share the exact same BLAS once visible!
	const bool immutableStatic = ( tri->verts != NULL && !tri->deformedSurface );
	key.cacheSerial = ( !immutableStatic && tri->ambientCache != NULL )
		? static_cast<uint64_t>( tri->ambientCache->serial ) : 0ull;
	key.numVerts = static_cast<uint32_t>( tri->numVerts );
	key.numIndexes = static_cast<uint32_t>( tri->numIndexes );
	key.flags = alphaTest ? 1u : 0u;

	auto it = vkRT.staticBlasMap.find( key );
	if ( it != vkRT.staticBlasMap.end() ) {
		it->second->lastUsedFrame = vkRT.frameCounter;
		return it->second;
	}
	if ( newBuilds.size() >= RT_MAX_NEW_STATIC_PER_FRAME ) {
		return NULL;
	}

	const idDrawVert *srcVerts = VK_RT_GetTriVerts( tri );
	const uint32_t primCountCheck = static_cast<uint32_t>( tri->numIndexes / 3 );
	if ( vkCtx.rtMaxPrimitiveCount > 0 && static_cast<uint64_t>( primCountCheck ) > vkCtx.rtMaxPrimitiveCount ) {
		return NULL;
	}
	const glIndex_t *srcIndices = VK_RT_GetTriIndexes( tri );
	if ( srcVerts == NULL || srcIndices == NULL || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
		return NULL;
	}

	const VkDeviceSize vertBytes = static_cast<VkDeviceSize>( tri->numVerts ) * sizeof( vkRTVertex_t );
	const VkDeviceSize indexBytes = static_cast<VkDeviceSize>( tri->numIndexes ) * sizeof( uint32_t );
	const VkDeviceSize stagingNeed = AlignUp( vertBytes, 64 ) + AlignUp( indexBytes, 64 );
	if ( vkRT.stagingCursor[ slot ] + stagingNeed > RT_STAGING_RING_BYTES ) {
		return NULL;
	}

	VmaVirtualAllocation vertAlloc = VK_NULL_HANDLE;
	VmaVirtualAllocation indexAlloc = VK_NULL_HANDLE;
	VkDeviceSize vertPoolOffset = 0;
	VkDeviceSize indexPoolOffset = 0;

	VmaVirtualAllocationCreateInfo vaci = {};
	vaci.size = vertBytes;
	vaci.alignment = sizeof( vkRTVertex_t );
	if ( vmaVirtualAllocate( vkRT.staticVertBlock, &vaci, &vertAlloc, &vertPoolOffset ) != VK_SUCCESS ) {
		if ( !VK_RT_EvictStaticPoolForSpace( slot, vertBytes, indexBytes )
				|| vmaVirtualAllocate( vkRT.staticVertBlock, &vaci, &vertAlloc, &vertPoolOffset ) != VK_SUCCESS ) {
			return NULL;
		}
	}
	vaci.size = indexBytes;
	vaci.alignment = sizeof( uint32_t );
	if ( vmaVirtualAllocate( vkRT.staticIndexBlock, &vaci, &indexAlloc, &indexPoolOffset ) != VK_SUCCESS ) {
		if ( !VK_RT_EvictStaticPoolForSpace( slot, vertBytes, indexBytes )
				|| vmaVirtualAllocate( vkRT.staticIndexBlock, &vaci, &indexAlloc, &indexPoolOffset ) != VK_SUCCESS ) {
			vmaVirtualFree( vkRT.staticVertBlock, vertAlloc );
			return NULL;
		}
	}

	// Stage packed RTVertex + uint32 indices into per-slot staging ring
	byte *stagingBase = static_cast<byte *>( vkRT.stagingRings[ slot ].mapped );
	const VkDeviceSize vStageOff = AlignUp( vkRT.stagingCursor[ slot ], 64 );
	VK_RT_PackVertices( reinterpret_cast<vkRTVertex_t *>( stagingBase + vStageOff ),
			srcVerts, tri->numVerts, srcIndices, tri->numIndexes, NULL );
	const VkDeviceSize iStageOff = AlignUp( vStageOff + vertBytes, 64 );
	uint32_t *dstIdx = reinterpret_cast<uint32_t *>( stagingBase + iStageOff );
	if ( sizeof( glIndex_t ) == sizeof( uint32_t ) ) {
		memcpy( dstIdx, srcIndices, static_cast<size_t>( tri->numIndexes ) * sizeof( uint32_t ) );
	} else {
		for ( int i = 0; i < tri->numIndexes; ++i ) {
			dstIdx[ i ] = static_cast<uint32_t>( srcIndices[ i ] );
		}
	}
	vkRT.stagingCursor[ slot ] = static_cast<uint32_t>( AlignUp( iStageOff + indexBytes, 64 ) );

	VkBufferCopy vc = { vStageOff, vertPoolOffset, vertBytes };
	VkBufferCopy ic = { iStageOff, indexPoolOffset, indexBytes };
	vertCopies.push_back( vc );
	indexCopies.push_back( ic );

	vkRTStaticBlasEntry_t *entry = new vkRTStaticBlasEntry_t{};
	entry->key = key;
	entry->vertAlloc = vertAlloc;
	entry->indexAlloc = indexAlloc;
	entry->vertOffsetElem = static_cast<uint32_t>( vertPoolOffset / sizeof( vkRTVertex_t ) );
	entry->indexOffsetElem = static_cast<uint32_t>( indexPoolOffset / sizeof( uint32_t ) );
	entry->numVerts = static_cast<uint32_t>( tri->numVerts );
	entry->numIndexes = static_cast<uint32_t>( tri->numIndexes );
	entry->alphaTest = alphaTest;
	entry->pendingBuildIndex = static_cast<int>( newBuilds.size() );
	entry->lastUsedFrame = vkRT.frameCounter;

	vkRT.staticBlasMap[ key ] = entry;
	newBuilds.push_back( entry );
	return entry;
}

struct vkRTPendingDynBlas_t {
	uint32_t        dynSlotIdx;
	uint64_t        entitySurfKey;
	const void *    indexSource;
	uint32_t        indexFingerprint;
	uint32_t        vertByteOff;
	uint32_t        indexByteOff;
	uint32_t        numVerts;
	uint32_t        primCount;
	bool            alphaTest;
	VkDeviceAddress blasAddress;
};

static std::vector<vkRTPendingDynBlas_t> vkRTScratchPendingDynBuilds;

// Up to sixteen index values spread over the array. A recycled index address
// with an equal count can hold other indices, and a refit is only valid over
// the indices of the slot's last full build.
static uint32_t VK_RT_IndexFingerprint( const glIndex_t *indexes, int numIndexes ) {
	uint32_t hash = 2166136261u;
	const int samples = Min( numIndexes, 16 );
	for ( int i = 0; i < samples; ++i ) {
		const int at = ( samples > 1 )
			? static_cast<int>( static_cast<uint64_t>( numIndexes - 1 ) * static_cast<uint64_t>( i )
				/ static_cast<uint64_t>( samples - 1 ) )
			: 0;
		hash = ( hash ^ static_cast<uint32_t>( indexes[ at ] ) ) * 16777619u;
	}
	return hash;
}

// Persistent O(1) key-matched dynamic BLAS slot allocator (RT-11 / P3): keeps every animated
// entity/surface bound to the same slot across frames so MODE_UPDATE_KHR refits succeed cleanly.
static int VK_RT_AcquireDynamicBlasSlot( int slot, uint64_t entitySurfKey, bool usedInFrame[ RT_MAX_DYNAMIC_BLAS_PER_SLOT ] ) {
	auto &keyMap = vkRT.dynBlasKeyMap[ slot ];
	auto it = keyMap.find( entitySurfKey );
	if ( it != keyMap.end() ) {
		const uint32_t idx = it->second;
		if ( idx < RT_MAX_DYNAMIC_BLAS_PER_SLOT && !usedInFrame[ idx ] ) {
			const vkRTDynamicBlasSlot_t &db = vkRT.dynamicBlas[ slot ][ idx ];
			if ( db.valid && db.blas != VK_NULL_HANDLE && db.entitySurfKey == entitySurfKey ) {
				usedInFrame[ idx ] = true;
				return static_cast<int>( idx );
			}
		}
	}
	int emptyIdx = -1;
	int lruIdx = -1;
	uint64_t oldestFrame = UINT64_MAX;
	for ( int i = 0; i < (int)RT_MAX_DYNAMIC_BLAS_PER_SLOT; ++i ) {
		if ( usedInFrame[ i ] ) {
			continue;
		}
		const vkRTDynamicBlasSlot_t &db = vkRT.dynamicBlas[ slot ][ i ];
		if ( emptyIdx < 0 && ( !db.valid || db.blas == VK_NULL_HANDLE ) ) {
			emptyIdx = i;
			break;
		} else if ( db.lastUsedFrame < oldestFrame ) {
			oldestFrame = db.lastUsedFrame;
			lruIdx = i;
		}
	}
	const int pick = ( emptyIdx >= 0 ) ? emptyIdx : lruIdx;
	if ( pick >= 0 ) {
		const vkRTDynamicBlasSlot_t &oldDb = vkRT.dynamicBlas[ slot ][ pick ];
		if ( oldDb.valid && oldDb.entitySurfKey != entitySurfKey ) {
			auto oit = keyMap.find( oldDb.entitySurfKey );
			if ( oit != keyMap.end() && oit->second == static_cast<uint32_t>( pick ) ) {
				keyMap.erase( oit );
			}
		}
		keyMap[ entitySurfKey ] = static_cast<uint32_t>( pick );
		usedInFrame[ pick ] = true;
		if ( static_cast<uint32_t>( pick ) + 1u > vkRT.dynamicBlasHighWater[ slot ] ) {
			vkRT.dynamicBlasHighWater[ slot ] = static_cast<uint32_t>( pick ) + 1u;
		}
	}
	return pick;
}

// Reserve dynamic vertex & index pool ranges; GPU-skinned surfaces queue a compute pack job
// directly from vkExec.vertexRings[slot] without CPU VK_RT_PackVertices repacking (RT-11).
static bool VK_RT_QueueDynamicBlas( int slot, uint32_t dynSlotIdx,
		const srfTriangles_t *tri, bool alphaTest, uint64_t entitySurfKey,
		std::vector<vkRTGpuPackJob_t> &gpuPackJobs, VkBuffer &gpuSrcBufOut, uint32_t &gpuSrcGenOut,
		std::vector<vkRTPendingDynBlas_t> &pendingBuilds,
		uint32_t &outVertOffsetElem, uint32_t &outIndexOffsetElem, uint32_t &outPendingIdx,
		bool &outUsedGpuSkin ) {
	outUsedGpuSkin = false;
	if ( dynSlotIdx >= RT_MAX_DYNAMIC_BLAS_PER_SLOT || tri == NULL || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
		return false;
	}
	const uint32_t primCountCheck = static_cast<uint32_t>( tri->numIndexes / 3 );
	if ( vkCtx.rtMaxPrimitiveCount > 0 && static_cast<uint64_t>( primCountCheck ) > vkCtx.rtMaxPrimitiveCount ) {
		return false;
	}
	const glIndex_t *srcIndices = VK_RT_GetTriIndexes( tri );
	if ( srcIndices == NULL ) {
		return false;
	}

	VkBuffer gpuSrcBuf = VK_NULL_HANDLE;
	uint32_t gpuSrcByteOff = 0u;
	uint32_t gpuSrcGen = 0u;
	const bool useGpuSkin = VK_Exec_GetGpuSkinnedVertices( tri, slot, gpuSrcBuf, gpuSrcByteOff, gpuSrcGen )
		&& ( gpuSrcByteOff & 15u ) == 0u
		&& ( gpuSrcBufOut == VK_NULL_HANDLE || ( gpuSrcBufOut == gpuSrcBuf && gpuSrcGenOut == gpuSrcGen ) );

	const idDrawVert *srcVerts = useGpuSkin ? NULL : VK_RT_GetTriVerts( tri );
	if ( !useGpuSkin && srcVerts == NULL ) {
		return false;
	}

	// Align to 256 bytes so CPU-packed and GPU-packed surfaces never share a cache line / atom.
	const uint32_t vertBytes = static_cast<uint32_t>( tri->numVerts ) * sizeof( vkRTVertex_t );
	const uint32_t indexBytes = static_cast<uint32_t>( tri->numIndexes ) * sizeof( uint32_t );
	const uint32_t vOff = static_cast<uint32_t>( AlignUp( vkRT.dynVertCursor[ slot ], 256u ) );
	const uint32_t iOff = static_cast<uint32_t>( AlignUp( vkRT.dynIndexCursor[ slot ], 16u ) );
	if ( vOff + vertBytes > RT_DYNAMIC_VERT_POOL_BYTES || iOff + indexBytes > RT_DYNAMIC_INDEX_POOL_BYTES ) {
		return false;
	}

	if ( useGpuSkin ) {
		gpuSrcBufOut = gpuSrcBuf;
		gpuSrcGenOut = gpuSrcGen;
		vkRTGpuPackJob_t job;
		job.srcWordOffset = gpuSrcByteOff / 4u;
		job.dstVertOffset = vOff / sizeof( vkRTVertex_t );
		job.numVerts = static_cast<uint32_t>( tri->numVerts );
		gpuPackJobs.push_back( job );
	} else {
		VK_RT_PackVertices( reinterpret_cast<vkRTVertex_t *>( static_cast<byte *>( vkRT.dynVertBufs[ slot ].mapped ) + vOff ),
				srcVerts, tri->numVerts, srcIndices, tri->numIndexes, NULL );
	}

	uint32_t *dstIdx = reinterpret_cast<uint32_t *>( static_cast<byte *>( vkRT.dynIndexBufs[ slot ].mapped ) + iOff );
	if ( sizeof( glIndex_t ) == sizeof( uint32_t ) ) {
		memcpy( dstIdx, srcIndices, static_cast<size_t>( tri->numIndexes ) * sizeof( uint32_t ) );
	} else {
		for ( int i = 0; i < tri->numIndexes; ++i ) {
			dstIdx[ i ] = static_cast<uint32_t>( srcIndices[ i ] );
		}
	}
	vkRT.dynVertCursor[ slot ] = vOff + vertBytes;
	vkRT.dynIndexCursor[ slot ] = iOff + indexBytes;

	vkRTPendingDynBlas_t req;
	req.dynSlotIdx = dynSlotIdx;
	req.entitySurfKey = entitySurfKey;
	req.indexSource = srcIndices;
	req.indexFingerprint = VK_RT_IndexFingerprint( srcIndices, tri->numIndexes );
	req.vertByteOff = vOff;
	req.indexByteOff = iOff;
	req.numVerts = static_cast<uint32_t>( tri->numVerts );
	req.primCount = static_cast<uint32_t>( tri->numIndexes / 3 );
	req.alphaTest = alphaTest;
	req.blasAddress = 0;
	outPendingIdx = static_cast<uint32_t>( pendingBuilds.size() );
	pendingBuilds.push_back( req );
	outVertOffsetElem = vOff / sizeof( vkRTVertex_t );
	outIndexOffsetElem = iOff / sizeof( uint32_t );
	outUsedGpuSkin = useGpuSkin;
	return true;
}

// P3 GPU optimization: batch all dynamic BLAS builds/refits into minimal vkCmdBuildAccelerationStructuresKHR calls.
static void VK_RT_RecordDynamicBlasBatch( VkCommandBuffer cmd, int slot,
		std::vector<vkRTPendingDynBlas_t> &pendingBuilds, VkDeviceSize &scratchCursor,
		uint32_t &refitCount, uint32_t &rebuildCount ) {
	if ( pendingBuilds.empty() ) {
		return;
	}
	VkAccelerationStructureGeometryKHR batchGeoms[ RT_DYN_BUILD_BATCH_CAP ];
	VkAccelerationStructureBuildGeometryInfoKHR batchBgis[ RT_DYN_BUILD_BATCH_CAP ];
	VkAccelerationStructureBuildRangeInfoKHR batchRanges[ RT_DYN_BUILD_BATCH_CAP ];
	const VkAccelerationStructureBuildRangeInfoKHR *batchRangePtrs[ RT_DYN_BUILD_BATCH_CAP ];
	uint32_t batchCount = 0u;

	auto flushBatch = [&]() {
		if ( batchCount == 0u ) {
			return;
		}
		vkCmdBuildAccelerationStructuresKHR( cmd, batchCount, batchBgis, batchRangePtrs );
		batchCount = 0u;
	};

	for ( size_t di = 0; di < pendingBuilds.size(); ++di ) {
		vkRTPendingDynBlas_t &req = pendingBuilds[ di ];
		const uint32_t primCount = req.primCount;
		const uint32_t numVertsU = req.numVerts;
		VkAccelerationStructureGeometryKHR geom = {};
		geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
		geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
		geom.flags = req.alphaTest ? 0u : VK_GEOMETRY_OPAQUE_BIT_KHR;
		geom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
		geom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
		geom.geometry.triangles.vertexData.deviceAddress = vkRT.dynVertBufs[ slot ].address + req.vertByteOff;
		geom.geometry.triangles.vertexStride = sizeof( vkRTVertex_t );
		geom.geometry.triangles.maxVertex = numVertsU - 1u;
		geom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
		geom.geometry.triangles.indexData.deviceAddress = vkRT.dynIndexBufs[ slot ].address + req.indexByteOff;

		vkRTDynamicBlasSlot_t &db = vkRT.dynamicBlas[ slot ][ req.dynSlotIdx ];
		// A refit must keep the topology of the slot's last build. A frame-temporary
		// slot holds another surface every frame, and a surface's own slot needs the
		// index data it was built from, since an address can be reused; the sampled
		// index values catch a reused address that now holds other indices.
		const uint64_t keySpace = req.entitySurfKey & RT_DYN_KEY_NAMESPACE_MASK;
		const bool sameTopology = db.indexFingerprint == req.indexFingerprint
			&& ( keySpace == RT_DYN_KEY_GUI_QUAD
				|| ( keySpace != RT_DYN_KEY_FRAME_TEMP && db.indexSource == req.indexSource ) );
		const bool canUpdate = db.valid && db.blas != VK_NULL_HANDLE
			&& db.entitySurfKey == req.entitySurfKey && sameTopology
			&& db.maxPrimitives == primCount && db.maxVerts == numVertsU && db.alphaTest == req.alphaTest;

		VkAccelerationStructureBuildGeometryInfoKHR bgi = {};
		bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
		bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
		bgi.mode = canUpdate ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
		bgi.geometryCount = 1;
		bgi.pGeometries = &geom;

		VkAccelerationStructureBuildSizesInfoKHR sizes = {};
		VkDeviceSize scratchNeed = 0;
		if ( canUpdate && db.updateScratchSize > 0 ) {
			scratchNeed = db.updateScratchSize;
		} else {
			sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
			vkGetAccelerationStructureBuildSizesKHR( vkCtx.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
					&bgi, &primCount, &sizes );
			scratchNeed = canUpdate ? sizes.updateScratchSize : sizes.buildScratchSize;
			if ( canUpdate ) {
				db.updateScratchSize = sizes.updateScratchSize;
			}
		}
		const vkRTBuffer_t &slotScratch = vkRT.scratchBufs[ slot ];
		const VkDeviceSize align = Max( (VkDeviceSize)16, static_cast<VkDeviceSize>( vkCtx.rtMinScratchAlignment ) );
		VkDeviceAddress scratchAddr = AlignUp( slotScratch.address + scratchCursor, align );
		scratchCursor = scratchAddr - slotScratch.address;
		if ( batchCount >= RT_DYN_BUILD_BATCH_CAP ) {
			flushBatch();
		}
		if ( scratchCursor + scratchNeed > slotScratch.size ) {
			flushBatch();
			VkMemoryBarrier2 mb = {};
			mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
			mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
			mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
			mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
			mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
			VkDependencyInfo dep = {};
			dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
			dep.memoryBarrierCount = 1;
			dep.pMemoryBarriers = &mb;
			vkCmdPipelineBarrier2( cmd, &dep );
			scratchAddr = AlignUp( slotScratch.address, align );
			scratchCursor = scratchAddr - slotScratch.address;
			if ( scratchCursor + scratchNeed > slotScratch.size ) {
				continue;
			}
		}

		if ( !canUpdate ) {
			// A full build goes into the slot's own structure when that fits without
			// being oversized: the structure was created with its buffer's size, and
			// this frame slot's last submission retired before BeginFrame, so the GPU
			// no longer reads it. Otherwise make a structure of the needed size.
			const VkDeviceSize asNeed = sizes.accelerationStructureSize;
			const bool buildInPlace = db.valid && db.blas != VK_NULL_HANDLE && db.blasBuf.buffer != VK_NULL_HANDLE
				&& db.blasBuf.size >= asNeed && db.blasBuf.size <= asNeed * 4u;
			if ( !buildInPlace ) {
				if ( db.blas != VK_NULL_HANDLE ) {
					vkRT.dynamicBlasBytes -= db.blasBuf.size;
					VK_RT_DeferDestroyAS( slot, db.blas, db.blasBuf );
					db.blas = VK_NULL_HANDLE;
				}
				if ( !VK_RT_CreateBuffer( db.blasBuf, asNeed,
						VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
					db.valid = false;
					continue;
				}
				VkAccelerationStructureCreateInfoKHR asci = {};
				asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
				asci.buffer = db.blasBuf.buffer;
				asci.size = asNeed;
				asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
				if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &db.blas ) != VK_SUCCESS ) {
					db.blas = VK_NULL_HANDLE;
					VK_RT_DestroyBuffer( db.blasBuf );
					db.valid = false;
					continue;
				}
				VkAccelerationStructureDeviceAddressInfoKHR dai = {};
				dai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
				dai.accelerationStructure = db.blas;
				db.blasAddress = vkGetAccelerationStructureDeviceAddressKHR( vkCtx.device, &dai );
				vkRT.dynamicBlasBytes += db.blasBuf.size;
			}
			db.entitySurfKey = req.entitySurfKey;
			db.indexSource = req.indexSource;
			db.indexFingerprint = req.indexFingerprint;
			db.updateScratchSize = sizes.updateScratchSize;
			db.maxPrimitives = primCount;
			db.maxVerts = numVertsU;
			db.alphaTest = req.alphaTest;
			db.valid = true;
			rebuildCount++;
		} else {
			refitCount++;
		}

		const uint32_t k = batchCount++;
		batchGeoms[ k ] = geom;
		bgi.pGeometries = &batchGeoms[ k ];
		bgi.srcAccelerationStructure = canUpdate ? db.blas : VK_NULL_HANDLE;
		bgi.dstAccelerationStructure = db.blas;
		bgi.scratchData.deviceAddress = scratchAddr;
		batchBgis[ k ] = bgi;
		scratchCursor += scratchNeed;

		VkAccelerationStructureBuildRangeInfoKHR range = {};
		range.primitiveCount = primCount;
		batchRanges[ k ] = range;
		batchRangePtrs[ k ] = &batchRanges[ k ];

		db.lastUsedFrame = vkRT.frameCounter;
		req.blasAddress = db.blasAddress;
	}
	flushBatch();
}

static bool VK_RT_Invert4x4( const float m[ 16 ], float invOut[ 16 ] ) {
	double inv[ 16 ];
	double a[ 16 ];
	for ( int i = 0; i < 16; ++i ) a[ i ] = m[ i ];

	inv[ 0 ] =  a[ 5 ]*a[ 10 ]*a[ 15 ] - a[ 5 ]*a[ 11 ]*a[ 14 ] - a[ 9 ]*a[ 6 ]*a[ 15 ] + a[ 9 ]*a[ 7 ]*a[ 14 ] + a[ 13 ]*a[ 6 ]*a[ 11 ] - a[ 13 ]*a[ 7 ]*a[ 10 ];
	inv[ 4 ] = -a[ 4 ]*a[ 10 ]*a[ 15 ] + a[ 4 ]*a[ 11 ]*a[ 14 ] + a[ 8 ]*a[ 6 ]*a[ 15 ] - a[ 8 ]*a[ 7 ]*a[ 14 ] - a[ 12 ]*a[ 6 ]*a[ 11 ] + a[ 12 ]*a[ 7 ]*a[ 10 ];
	inv[ 8 ] =  a[ 4 ]*a[ 9 ]*a[ 15 ] - a[ 4 ]*a[ 11 ]*a[ 13 ] - a[ 8 ]*a[ 5 ]*a[ 15 ] + a[ 8 ]*a[ 7 ]*a[ 13 ] + a[ 12 ]*a[ 5 ]*a[ 11 ] - a[ 12 ]*a[ 7 ]*a[ 9 ];
	inv[ 12 ] = -a[ 4 ]*a[ 9 ]*a[ 14 ] + a[ 4 ]*a[ 10 ]*a[ 13 ] + a[ 8 ]*a[ 5 ]*a[ 14 ] - a[ 8 ]*a[ 6 ]*a[ 13 ] - a[ 12 ]*a[ 5 ]*a[ 10 ] + a[ 12 ]*a[ 6 ]*a[ 9 ];

	inv[ 1 ] = -a[ 1 ]*a[ 10 ]*a[ 15 ] + a[ 1 ]*a[ 11 ]*a[ 14 ] + a[ 9 ]*a[ 2 ]*a[ 15 ] - a[ 9 ]*a[ 3 ]*a[ 14 ] - a[ 13 ]*a[ 2 ]*a[ 11 ] + a[ 13 ]*a[ 3 ]*a[ 10 ];
	inv[ 5 ] =  a[ 0 ]*a[ 10 ]*a[ 15 ] - a[ 0 ]*a[ 11 ]*a[ 14 ] - a[ 8 ]*a[ 2 ]*a[ 15 ] + a[ 8 ]*a[ 3 ]*a[ 14 ] + a[ 12 ]*a[ 2 ]*a[ 11 ] - a[ 12 ]*a[ 3 ]*a[ 10 ];
	inv[ 9 ] = -a[ 0 ]*a[ 9 ]*a[ 15 ] + a[ 0 ]*a[ 11 ]*a[ 13 ] + a[ 8 ]*a[ 1 ]*a[ 15 ] - a[ 8 ]*a[ 3 ]*a[ 13 ] - a[ 12 ]*a[ 1 ]*a[ 11 ] + a[ 12 ]*a[ 3 ]*a[ 9 ];
	inv[ 13 ] =  a[ 0 ]*a[ 9 ]*a[ 14 ] - a[ 0 ]*a[ 10 ]*a[ 13 ] - a[ 8 ]*a[ 1 ]*a[ 14 ] + a[ 8 ]*a[ 2 ]*a[ 13 ] + a[ 12 ]*a[ 1 ]*a[ 10 ] - a[ 12 ]*a[ 2 ]*a[ 9 ];

	inv[ 2 ] =  a[ 1 ]*a[ 6 ]*a[ 15 ] - a[ 1 ]*a[ 7 ]*a[ 14 ] - a[ 5 ]*a[ 2 ]*a[ 15 ] + a[ 5 ]*a[ 3 ]*a[ 14 ] + a[ 13 ]*a[ 2 ]*a[ 7 ] - a[ 13 ]*a[ 3 ]*a[ 6 ];
	inv[ 6 ] = -a[ 0 ]*a[ 6 ]*a[ 15 ] + a[ 0 ]*a[ 7 ]*a[ 14 ] + a[ 4 ]*a[ 2 ]*a[ 15 ] - a[ 4 ]*a[ 3 ]*a[ 14 ] - a[ 12 ]*a[ 2 ]*a[ 7 ] + a[ 12 ]*a[ 3 ]*a[ 6 ];
	inv[ 10 ] =  a[ 0 ]*a[ 5 ]*a[ 15 ] - a[ 0 ]*a[ 7 ]*a[ 13 ] - a[ 4 ]*a[ 1 ]*a[ 15 ] + a[ 4 ]*a[ 3 ]*a[ 13 ] + a[ 12 ]*a[ 1 ]*a[ 7 ] - a[ 12 ]*a[ 3 ]*a[ 5 ];
	inv[ 14 ] = -a[ 0 ]*a[ 5 ]*a[ 14 ] + a[ 0 ]*a[ 6 ]*a[ 13 ] + a[ 4 ]*a[ 1 ]*a[ 14 ] - a[ 4 ]*a[ 2 ]*a[ 13 ] - a[ 12 ]*a[ 1 ]*a[ 6 ] + a[ 12 ]*a[ 2 ]*a[ 5 ];

	inv[ 3 ] = -a[ 1 ]*a[ 6 ]*a[ 11 ] + a[ 1 ]*a[ 7 ]*a[ 10 ] + a[ 5 ]*a[ 2 ]*a[ 11 ] - a[ 5 ]*a[ 3 ]*a[ 10 ] - a[ 9 ]*a[ 2 ]*a[ 7 ] + a[ 9 ]*a[ 3 ]*a[ 6 ];
	inv[ 7 ] =  a[ 0 ]*a[ 6 ]*a[ 11 ] - a[ 0 ]*a[ 7 ]*a[ 10 ] - a[ 4 ]*a[ 2 ]*a[ 11 ] + a[ 4 ]*a[ 3 ]*a[ 10 ] + a[ 8 ]*a[ 2 ]*a[ 7 ] - a[ 8 ]*a[ 3 ]*a[ 6 ];
	inv[ 11 ] = -a[ 0 ]*a[ 5 ]*a[ 11 ] + a[ 0 ]*a[ 7 ]*a[ 9 ] + a[ 4 ]*a[ 1 ]*a[ 11 ] - a[ 4 ]*a[ 3 ]*a[ 9 ] - a[ 8 ]*a[ 1 ]*a[ 7 ] + a[ 8 ]*a[ 3 ]*a[ 5 ];
	inv[ 15 ] =  a[ 0 ]*a[ 5 ]*a[ 10 ] - a[ 0 ]*a[ 6 ]*a[ 9 ] - a[ 4 ]*a[ 1 ]*a[ 10 ] + a[ 4 ]*a[ 2 ]*a[ 9 ] + a[ 8 ]*a[ 1 ]*a[ 6 ] - a[ 8 ]*a[ 2 ]*a[ 5 ];

	double det = a[ 0 ]*inv[ 0 ] + a[ 1 ]*inv[ 4 ] + a[ 2 ]*inv[ 8 ] + a[ 3 ]*inv[ 12 ];
	if ( fabs( det ) < 1e-12 ) {
		return false;
	}
	det = 1.0 / det;
	for ( int i = 0; i < 16; ++i ) {
		invOut[ i ] = static_cast<float>( inv[ i ] * det );
	}
	return true;
}

static void VK_RT_BuildLightRecord( const idVec3 &origin, const idVec3 &radius, const idPlane lightProject[ 4 ],
		const idMaterial *lightShader, const float *regs, idImage *falloffImage,
		bool pointLight, bool parallel, bool noShadows, bool ambient, bool offscreen,
		std::vector<vkRTLight_t> &outLights ) {
	if ( lightShader == NULL || outLights.size() >= RT_MAX_LIGHTS ) {
		return;
	}
	if ( lightShader->IsFogLight() || lightShader->IsBlendLight() ) {
		return;
	}

	const float lightScale = Max( 0.0f, vkRTSnap.lightScale );
	// Classic shades an ambient light with the constant tangent-space ambient
	// vector (tr.ambientLightVector, quantized like the interaction pass pushes
	// it); on an unbumped surface its response is the vector's z, 0.780.
	const float ambientResponse = ( (float)(byte)( 255 * tr.ambientLightVector[ 2 ] ) / 255.0f ) * 2.0f - 1.0f;
	const int numStages = lightShader->GetNumStages();
	for ( int s = 0; s < numStages && outLights.size() < RT_MAX_LIGHTS; ++s ) {
		const shaderStage_t *st = lightShader->GetStage( s );
		if ( st == NULL ) continue;
		if ( regs != NULL && regs[ st->conditionRegister ] == 0.0f ) continue;

		float col[ 3 ] = { 1.0f, 1.0f, 1.0f };
		if ( regs != NULL ) {
			col[ 0 ] = Max( 0.0f, regs[ st->color.registers[ 0 ] ] );
			col[ 1 ] = Max( 0.0f, regs[ st->color.registers[ 1 ] ] );
			col[ 2 ] = Max( 0.0f, regs[ st->color.registers[ 2 ] ] );
		}
		// Calibrate authored light color to linear space matching classic Quake 4's
		// sRGB-clamped interaction brightness. Direct lights leave headroom for
		// traced bounce light. An ambient light is the linear equivalent of the
		// classic ambient interaction: the bounce gain (0.08-0.20) is far too
		// small to stand in for a fill light, so scaling the fill down left
		// every stock multiplayer map, each lit by one map-wide ambient light,
		// 1.5 EV darker than classic (RT-07, Rule 6).
		// Linear addition of ambient + direct lights under-predicts classic sRGB
		// additive blending ((a + d)^2.2 > a^2.2 + d^2.2); 1.18x sRGB on ambient fill
		// paired with 0.90x on direct lights (headroom for multi-bounce GI) keeps SP & MP
		// maps aligned with classic luminance under Rule 6.
		const float effScale = ambient ? ( lightScale * ambientResponse * 1.18f ) : ( lightScale * 0.90f );
		col[ 0 ] = powf( Max( col[ 0 ] * effScale, 0.0f ), 2.2f );
		col[ 1 ] = powf( Max( col[ 1 ] * effScale, 0.0f ), 2.2f );
		col[ 2 ] = powf( Max( col[ 2 ] * effScale, 0.0f ), 2.2f );
		if ( col[ 0 ] + col[ 1 ] + col[ 2 ] <= 1e-4f ) {
			continue;
		}

		vkRTLight_t lr;
		memset( &lr, 0, sizeof( lr ) );
		const float minR = Min( radius.x, Min( radius.y, radius.z ) );
		const float maxR = Max( radius.x, Max( radius.y, radius.z ) );
		const float softR = idMath::ClampFloat( 1.5f, 12.0f, minR * 0.035f );
		lr.originRadius[ 0 ] = origin.x;
		lr.originRadius[ 1 ] = origin.y;
		lr.originRadius[ 2 ] = origin.z;
		lr.originRadius[ 3 ] = softR;

		uint32_t lflags = 0u;
		if ( pointLight ) lflags |= RT_LIGHT_POINT;
		if ( parallel ) lflags |= RT_LIGHT_PARALLEL;
		if ( ambient ) lflags |= RT_LIGHT_AMBIENT;
		if ( noShadows || !vkRTSnap.rShadows ) lflags |= RT_LIGHT_NO_SHADOWS;
		if ( offscreen ) lflags |= RT_LIGHT_OFFSCREEN;

		lr.colorFlags[ 0 ] = col[ 0 ];
		lr.colorFlags[ 1 ] = col[ 1 ];
		lr.colorFlags[ 2 ] = col[ 2 ];
		lr.colorFlags[ 3 ] = BitsToFloat( lflags );

		const uint32_t fallTex = VK_RT_RegisterBindlessImage( falloffImage != NULL ? falloffImage : globalImages->whiteImage, true );
		const uint32_t projTex = VK_RT_RegisterBindlessImage( st->texture.image != NULL ? st->texture.image : globalImages->whiteImage, true );

		lr.boxRadius[ 0 ] = radius.x;
		lr.boxRadius[ 1 ] = radius.y;
		lr.boxRadius[ 2 ] = radius.z;
		lr.boxRadius[ 3 ] = BitsToFloat( fallTex );

		lr.projTex[ 0 ] = BitsToFloat( projTex );
		lr.projTex[ 1 ] = Max( maxR, 256.0f );
		lr.projTex[ 2 ] = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
		lr.projTex[ 3 ] = 0.35f;

		// P1-3: Keep raw lightProject[0..3] untouched for [0,1] bounds checks,
		// 7-plane spatial light-grid culling, and RT_LightVolumeShadowTMax box-clipping.
		// Store stage texture matrices (scrolling/rotating/scaled lights) separately in
		// projUvS / projUvT so they transform ONLY the projection texture UV!
		for ( int c = 0; c < 4; ++c ) {
			lr.lightProj0[ c ] = lightProject[ 0 ][ c ];
			lr.lightProj1[ c ] = lightProject[ 1 ][ c ];
			lr.lightProj2[ c ] = lightProject[ 2 ][ c ];
			lr.lightProj3[ c ] = lightProject[ 3 ][ c ];
		}
		lr.projUvS[ 0 ] = 1.0f; lr.projUvS[ 1 ] = 0.0f; lr.projUvS[ 2 ] = 0.0f; lr.projUvS[ 3 ] = 0.0f;
		lr.projUvT[ 0 ] = 0.0f; lr.projUvT[ 1 ] = 1.0f; lr.projUvT[ 2 ] = 0.0f; lr.projUvT[ 3 ] = 0.0f;
		if ( st->texture.hasMatrix && regs != NULL ) {
			float tm[ 16 ];
			RB_GetShaderTextureMatrix( regs, &st->texture, tm );
			lr.projUvS[ 0 ] = tm[ 0 ]; lr.projUvS[ 1 ] = tm[ 4 ]; lr.projUvS[ 2 ] = tm[ 12 ]; lr.projUvS[ 3 ] = 1.0f;
			lr.projUvT[ 0 ] = tm[ 1 ]; lr.projUvT[ 1 ] = tm[ 5 ]; lr.projUvT[ 2 ] = tm[ 13 ]; lr.projUvT[ 3 ] = 0.0f;
		}
		outLights.push_back( lr );
	}
}

bool VK_RayTracing_PrepareView( const viewDef_t *viewDef ) {
	vkRT.preparedView = NULL;
	vkRT.viewReady = false;
	vkRT.eyeReusedSharedScene = false;
	if ( viewDef == NULL || viewDef->viewEntitys == NULL ) {
		return false;
	}
	const int mode = VK_RayTracing_ActiveMode();
	if ( mode <= 0 ) {
		return false;
	}
	// Skip subviews (portal-sky backdrops, mirrors, security cameras) and independent GUI 3D renderDefs.
	// RT-13: Stereo 3D & OpenXR VR eye views are supported natively with a single shared
	// per-frame TLAS and fully isolated per-eye temporal history / ReSTIR reservoirs!
	if ( viewDef->isSubview || viewDef->isXraySubview
			|| ( viewDef->renderFlags & ( RF_PORTAL_SKY | RF_INDEPENDENT_VIEW ) ) != 0 ) {
		return false;
	}
	if ( !VK_RT_EnsureGpuInitialized() ) {
		return false;
	}

	const auto prepStart = std::chrono::steady_clock::now();
	const int slot = VK_Exec_ActiveFrameSlot();
	const int eye = VK_Exec_ActiveVREye();
	if ( ( vkRT.preparedEyesInSlot[ slot ] & ( 1u << eye ) ) != 0u ) {
		// This eye in this open command buffer already owns its RT frame state; fall back cleanly.
		return false;
	}
	const bool reuseSharedScene = ( eye == 1 )
		&& ( ( vkRT.preparedEyesInSlot[ slot ] & 1u ) != 0u )
		&& vkRT.tlas[ slot ] != VK_NULL_HANDLE
		&& vkRT.sharedSceneFrameCount == backEnd.frameCount
		&& vkRT.sharedSceneWorld == viewDef->renderWorld;
	if ( vkRT.preparedEyesInSlot[ slot ] != 0u && !reuseSharedScene ) {
		// Never overwrite an active slot's SSBOs or TLAS mid-command-buffer while Eye 0 is unsubmitted.
		return false;
	}
	vkRT.activeSlot = slot;
	vkRT.activeEye = eye;
	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return false;
	}

	vkRT.preparedEyesInSlot[ slot ] |= ( 1u << eye );
	vkRT.eyeReusedSharedScene = reuseSharedScene;
	struct vkRTPrepareSlotGuard_t {
		int  slot;
		int  eye;
		bool armed;
		~vkRTPrepareSlotGuard_t() {
			if ( armed ) {
				vkRT.preparedEyesInSlot[ slot ] &= ~( 1u << eye );
				if ( eye == 0 ) {
					vkRT.sharedSceneFrameCount = -1;
				}
			}
		}
	} prepareGuard = { slot, eye, true };
	vkGpuPhaseScope prepPhase( cmd, VK_GPU_PHASE_RT_PREPARE );

	uint32_t numDirectLights = vkRT.sharedNumDirectLights;
	uint32_t numTotalLights = vkRT.sharedNumTotalLights;
	uint32_t numEmissiveTris = vkRT.sharedNumEmissiveTris;
	uint32_t instCount = vkRT.sharedNumInstances;
	float ambRatio = vkRT.sharedAmbRatio;
	bool hasSkyCube = vkRT.sharedHasSkyCube;
	float skyColor[ 3 ] = { vkRT.sharedSkyColor[ 0 ], vkRT.sharedSkyColor[ 1 ], vkRT.sharedSkyColor[ 2 ] };

	if ( reuseSharedScene ) {
		// RT-13: Eye 1 reuses Eye 0's shared TLAS, BLAS, materials, lights, and emissives with
		// zero duplicate BVH builds! Sync Eye 1's scene descriptor set lazily against Eye 0.
		vkRT.scratchBindlessSlots.clear();
		vkRT.scratchBindlessInfos.clear();
		for ( uint32_t texnum : vkRT.sharedBindlessUsed ) {
			if ( texnum >= vkRT.bindlessCapacity ) continue;
			const uint32_t gen0 = vkRT.bindlessGenerations[ slot ][ 0 ][ texnum ];
			if ( vkRT.bindlessGenerations[ slot ][ 1 ][ texnum ] != gen0 ) {
				vkImageEntry_t *entry = VK_Image_GetEntry( texnum );
				if ( entry != NULL && entry->inUse && entry->view != VK_NULL_HANDLE ) {
					VkDescriptorImageInfo imgInfo = {};
					imgInfo.sampler = entry->sampler != VK_NULL_HANDLE ? entry->sampler : vkRT.fallbackSampler;
					imgInfo.imageView = entry->view;
					imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
					vkRT.scratchBindlessSlots.push_back( texnum );
					vkRT.scratchBindlessInfos.push_back( imgInfo );
					vkRT.bindlessGenerations[ slot ][ 1 ][ texnum ] = gen0;
				}
			}
		}
		VK_RT_FlushBindlessUpdates( slot, 1 );
		if ( vkRT.lastBoundTlas[ slot ][ 1 ] != vkRT.tlas[ slot ] ) {
			VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
			asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
			asWrite.accelerationStructureCount = 1;
			asWrite.pAccelerationStructures = &vkRT.tlas[ slot ];

			VkWriteDescriptorSet tlasDescWrite = {};
			tlasDescWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			tlasDescWrite.pNext = &asWrite;
			tlasDescWrite.dstSet = vkRT.sceneSets[ slot ][ 1 ];
			tlasDescWrite.dstBinding = 0;
			tlasDescWrite.descriptorCount = 1;
			tlasDescWrite.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
			vkUpdateDescriptorSets( vkCtx.device, 1, &tlasDescWrite, 0, NULL );
			vkRT.lastBoundTlas[ slot ][ 1 ] = vkRT.tlas[ slot ];
		}
		VK_RT_UpdateSkyCubeDescriptor( vkRT.sharedSkyImage, 1 );
	} else {

	// Process any completed async BLAS compactions from the previous cycle of this slot
	VK_RT_ProcessPendingCompactions( cmd, slot );
	VK_RT_EnforceMemoryBudget( slot );

	// One-shot GPU upload of the 64x64 clean-room blue-noise texture (RT-08, supporting probed fallback formats)
	// and initialization of the persistent 1x1x6 black fallback cubemap (P0-8).
	if ( !vkRT.blueNoiseUploaded && vkRT.blueNoiseImg != VK_NULL_HANDLE && !vkRT.blueNoiseCpu.empty() ) {
		const VkFormat bnFmt = ( vkCtx.rtBlueNoiseFormat != VK_FORMAT_UNDEFINED )
			? vkCtx.rtBlueNoiseFormat : VK_FORMAT_R16G16B16A16_UNORM;
		const VkDeviceSize bnBytes = ( bnFmt == VK_FORMAT_R8G8B8A8_UNORM )
			? static_cast<VkDeviceSize>( vkRT.blueNoiseCpu.size() )
			: static_cast<VkDeviceSize>( vkRT.blueNoiseCpu.size() ) * sizeof( uint16_t );
		const VkDeviceSize bnOff = AlignUp( vkRT.stagingCursor[ slot ], 64 );
		if ( bnOff + bnBytes <= RT_STAGING_RING_BYTES ) {
			byte *dstBn = static_cast<byte *>( vkRT.stagingRings[ slot ].mapped ) + bnOff;
			if ( bnFmt == VK_FORMAT_R16G16B16A16_UNORM ) {
				memcpy( dstBn, vkRT.blueNoiseCpu.data(), bnBytes );
			} else if ( bnFmt == VK_FORMAT_R8G8B8A8_UNORM ) {
				for ( size_t i = 0; i < vkRT.blueNoiseCpu.size(); ++i ) {
					dstBn[ i ] = static_cast<byte>( vkRT.blueNoiseCpu[ i ] >> 8 );
				}
			} else {
				// VK_FORMAT_R16G16B16A16_SFLOAT: pack [0..1] unorm values into IEEE-754 half-floats
				uint16_t *dstF16 = reinterpret_cast<uint16_t *>( dstBn );
				for ( size_t i = 0; i < vkRT.blueNoiseCpu.size(); ++i ) {
					const float v = static_cast<float>( vkRT.blueNoiseCpu[ i ] ) * ( 1.0f / 65535.0f );
					uint32_t bits = FloatToBits( v );
					uint32_t exp = ( ( bits >> 23 ) & 0xFFu );
					uint32_t mant = bits & 0x7FFFFFu;
					uint16_t h = 0u;
					if ( exp > 112u ) {
						h = static_cast<uint16_t>( ( ( exp - 112u ) << 10 ) | ( mant >> 13 ) );
					}
					dstF16[ i ] = h;
				}
			}
			VK_RT_FlushBuffer( vkRT.stagingRings[ slot ], bnOff, bnBytes );
			vkRT.stagingCursor[ slot ] = static_cast<uint32_t>( AlignUp( bnOff + bnBytes, 64 ) );

			VkImageMemoryBarrier2 toDst[ 2 ] = {};
			uint32_t imgBarCount = 1u;
			toDst[ 0 ].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
			toDst[ 0 ].srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
			toDst[ 0 ].srcAccessMask = VK_ACCESS_2_NONE;
			toDst[ 0 ].dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
			toDst[ 0 ].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			toDst[ 0 ].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			toDst[ 0 ].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toDst[ 0 ].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDst[ 0 ].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toDst[ 0 ].image = vkRT.blueNoiseImg;
			toDst[ 0 ].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			if ( vkRT.dummyCubeImg != VK_NULL_HANDLE ) {
				toDst[ 1 ] = toDst[ 0 ];
				toDst[ 1 ].image = vkRT.dummyCubeImg;
				toDst[ 1 ].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6 };
				imgBarCount = 2u;
			}
			VkDependencyInfo dep0 = {};
			dep0.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
			dep0.imageMemoryBarrierCount = imgBarCount;
			dep0.pImageMemoryBarriers = toDst;
			vkCmdPipelineBarrier2( cmd, &dep0 );

			VkBufferImageCopy region = {};
			region.bufferOffset = bnOff;
			region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			region.imageExtent = { 64u, 64u, 1u };
			vkCmdCopyBufferToImage( cmd, vkRT.stagingRings[ slot ].buffer, vkRT.blueNoiseImg,
					VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );

			if ( vkRT.dummyCubeImg != VK_NULL_HANDLE ) {
				VkClearColorValue black = {};
				VkImageSubresourceRange cubeRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 6 };
				vkCmdClearColorImage( cmd, vkRT.dummyCubeImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &cubeRange );
			}

			VkImageMemoryBarrier2 toRead[ 2 ] = { toDst[ 0 ], toDst[ 1 ] };
			for ( uint32_t bi = 0; bi < imgBarCount; ++bi ) {
				toRead[ bi ].srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
				toRead[ bi ].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
				toRead[ bi ].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
				toRead[ bi ].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
				toRead[ bi ].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				toRead[ bi ].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			}
			VkDependencyInfo dep1 = {};
			dep1.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
			dep1.imageMemoryBarrierCount = imgBarCount;
			dep1.pImageMemoryBarriers = toRead;
			vkCmdPipelineBarrier2( cmd, &dep1 );

			vkRT.blueNoiseUploaded = true;
		}
	}
	if ( vkRT.irradCacheNeedsClear && vkRT.irradAccumBuf.buffer != VK_NULL_HANDLE && vkRT.irradResolvedBuf.buffer != VK_NULL_HANDLE ) {
		// Synchronize prior in-flight compute reads/writes on single-buffered irradiance cache before vkCmdFillBuffer.
		{
			VkMemoryBarrier2 pre = {};
			pre.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
			pre.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			pre.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
			pre.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			pre.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			VkDependencyInfo preDep = {};
			preDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
			preDep.memoryBarrierCount = 1;
			preDep.pMemoryBarriers = &pre;
			vkCmdPipelineBarrier2( cmd, &preDep );
		}
		vkCmdFillBuffer( cmd, vkRT.irradAccumBuf.buffer, 0, VK_WHOLE_SIZE, 0 );
		vkCmdFillBuffer( cmd, vkRT.irradResolvedBuf.buffer, 0, VK_WHOLE_SIZE, 0 );
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
		vkRT.irradCacheNeedsClear = false;
	}

	const vkRTFrameSnapshot_t &snap = vkRTSnap;
	// RT-12: Pre-update active cinematic video maps and transition live remote-render screens
	// BEFORE Step 2 registers bindless textures so bindless descriptors observe fresh views/generations
	// (including under r_rtPrimaryRays 1 where the G-buffer pass is skipped).
	if ( !snap.skipDynamicTextures ) {
		bool updatedCin = ( vkRT.lastCinFrameCount == backEnd.frameCount );
		for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
			const drawSurf_t *ds = viewDef->drawSurfs[ i ];
			if ( ds == NULL || ds->material == NULL || !ds->material->IsDrawn() ) continue;
			if ( ( VK_RT_ClassifyMaterial( ds->material ) & RT_CLASS_LIVE_SCREEN ) == 0u ) continue;
			const int ns = ds->material->GetNumStages();
			for ( int s = 0; s < ns; ++s ) {
				const shaderStage_t *st = ds->material->GetStage( s );
				if ( st == NULL ) continue;
				if ( st->texture.dynamic == DI_REMOTE_RENDER && st->texture.image != NULL && st->texture.image->IsLoaded() ) {
					VK_Exec_TransitionImageForSampling( st->texture.image );
				} else if ( !updatedCin && st->texture.cinematic != NULL && globalImages->cinematicImage != NULL ) {
					cinData_t cin = st->texture.cinematic->ImageForTime(
						static_cast<int>( 1000.0f * ( viewDef->floatTime + viewDef->renderView.shaderParms[ 11 ] ) ) );
					if ( cin.image != NULL && cin.imageHeight != cin.imageWidth * 6 ) {
						// Shares the executor's residency record, so neither side uploads
						// an unchanged decode again or trusts a frame the other replaced.
						if ( !VK_Exec_CinematicResident( st->texture.cinematic, cin.frameSerial ) ) {
							globalImages->cinematicImage->UploadScratch( cin.image, cin.imageWidth, cin.imageHeight );
							VK_Exec_NoteCinematicUpload( st->texture.cinematic, cin.frameSerial );
						}
						VK_Exec_TransitionImageForSampling( globalImages->cinematicImage );
						vkRT.lastCinFrameCount = backEnd.frameCount;
						updatedCin = true;
					}
				}
			}
		}
	}

	// 1. Gather all lights, partitioned into [0..numDirect-1] direct and [numDirect..total-1] ambient
	// so ReSTIR-DI never wastes RIS candidates on ambient lights and ambient loops run in O(numAmbient).
	auto &lights = vkRT.scratchLights;
	auto &ambientLights = vkRT.scratchAmbientLights;
	auto &directLightOrigins = vkRT.scratchDirectLightOrigins;
	lights.clear();
	ambientLights.clear();
	directLightOrigins.clear();
	vkRT.scratchBindlessSlots.clear();
	vkRT.scratchBindlessInfos.clear();
	vkRT.sharedBindlessUsed.clear();
	if ( ++vkRT.sharedBindlessStampGen == 0u ) {
		memset( vkRT.sharedBindlessStamp, 0, sizeof( vkRT.sharedBindlessStamp ) );
		vkRT.sharedBindlessStampGen = 1u;
	}
	const bool stereoActive = snap.stereoActive;

	for ( const viewLight_t *vl = viewDef->viewLights; vl != NULL; vl = vl->next ) {
		if ( vl->lightShader == NULL ) continue;
		const bool isAmbient = vl->lightShader->IsAmbientLight();
		// A viewLight with no visible interactions in this view is occluded/culled for primary
		// surfaces (in stereo, keep visible-room viewLights enabled so Eye 1's right edge does not pop).
		const bool hasVisibleInteractions = stereoActive || ( vl->localInteractions != NULL
			|| vl->globalInteractions != NULL || vl->translucentInteractions != NULL );
		const bool noShad = !vl->lightShader->LightCastsShadows()
			|| ( vl->lightDef != NULL && vl->lightDef->parms.noShadows );
		idVec3 lightOriginOrDir = vl->globalLightOrigin;
		if ( vl->parallel && vl->lightDef != NULL ) {
			lightOriginOrDir = vl->globalLightOrigin - vl->lightDef->parms.origin;
			if ( lightOriginOrDir.LengthSqr() > 1e-6f ) {
				lightOriginOrDir.Normalize();
			} else {
				lightOriginOrDir.Set( 0.0f, 0.0f, 1.0f );
			}
		}
		VK_RT_BuildLightRecord(
			lightOriginOrDir, vl->lightRadius, vl->lightProject,
			vl->lightShader, vl->shaderRegisters, vl->falloffImage,
			vl->pointLight, vl->parallel, noShad, isAmbient, !hasVisibleInteractions,
			isAmbient ? ambientLights : lights );
	}
	const rtSceneSet_t *sceneSet = viewDef->rtSceneSet;
	vkRT.viewHasPortalSky = ( sceneSet != NULL && sceneSet->hasPortalSky );
	if ( sceneSet != NULL ) {
		vkRT.lastFrontEndMsec = sceneSet->cpuBuildMsec;
		for ( int i = 0; i < sceneSet->numExtraLights; ++i ) {
			const rtSceneLight_t &el = sceneSet->extraLights[ i ];
			// Beyond-view extraLights illuminate secondary bounces & reflections
			// behind the camera, never leaking through walls onto primary surfaces.
			VK_RT_BuildLightRecord(
				el.globalLightOrigin, el.lightRadius, el.lightProject,
				el.lightShader, el.shaderRegisters, el.falloffImage,
				el.pointLight, el.parallel, el.noShadows, el.ambient, true,
				el.ambient ? ambientLights : lights );
		}
	} else {
		vkRT.lastFrontEndMsec = 0.0f;
	}

	// Reserve slots for ambient lights so dense direct-light rooms never starve ambient fill.
	const size_t reserveAmbient = Min<size_t>( ambientLights.size(), 64u );
	const size_t maxDirect = RT_MAX_LIGHTS - reserveAmbient;
	if ( lights.size() > maxDirect ) {
		lights.resize( maxDirect );
	}
	numDirectLights = static_cast<uint32_t>( lights.size() );
	// Compact flat array of non-parallel direct light origins for fast emissive double-count checks
	for ( size_t li = 0; li < lights.size(); ++li ) {
		const uint32_t lf = FloatToBits( lights[ li ].colorFlags[ 3 ] );
		if ( ( lf & RT_LIGHT_PARALLEL ) == 0u ) {
			directLightOrigins.push_back( idVec3(
				lights[ li ].originRadius[ 0 ],
				lights[ li ].originRadius[ 1 ],
				lights[ li ].originRadius[ 2 ] ) );
		}
	}
	for ( size_t ai = 0; ai < ambientLights.size() && lights.size() < RT_MAX_LIGHTS; ++ai ) {
		lights.push_back( ambientLights[ ai ] );
	}
	numTotalLights = static_cast<uint32_t>( lights.size() );

	// 2. Collect scene surfaces (visible view drawSurfs + beyond-view extraSurfs)
	auto &vertCopies = vkRT.scratchVertCopies;
	auto &indexCopies = vkRT.scratchIndexCopies;
	auto &newStaticBuilds = vkRT.scratchNewStaticBuilds;
	auto &instances = vkRT.scratchInstances;
	auto &materials = vkRT.scratchMaterials;
	auto &tlasInstances = vkRT.scratchTlasInstances;
	auto &emissiveTris = vkRT.scratchEmissiveTris;
	auto &emissivePrimIds = vkRT.scratchEmissivePrimIds;
	auto &surfLightOrigins = vkRT.scratchSurfLightOrigins;
	vertCopies.clear();
	indexCopies.clear();
	newStaticBuilds.clear();
	instances.clear();
	materials.clear();
	tlasInstances.clear();
	emissiveTris.clear();
	emissivePrimIds.clear();
	if ( vkRT.scratchMatDedupTable.size() != RT_MAT_DEDUP_SLOTS ) {
		vkRT.scratchMatDedupTable.assign( RT_MAT_DEDUP_SLOTS, vkRTMatDedupSlot_t{} );
		vkRT.scratchMatDedupGen = 1u;
	} else {
		++vkRT.scratchMatDedupGen;
		if ( vkRT.scratchMatDedupGen == 0u ) {
			for ( size_t si = 0; si < vkRT.scratchMatDedupTable.size(); ++si ) {
				vkRT.scratchMatDedupTable[ si ].gen = 0u;
			}
			vkRT.scratchMatDedupGen = 1u;
		}
	}
	const uint32_t matDedupGen = vkRT.scratchMatDedupGen;
	vkRTMatDedupSlot_t * const matDedupTable = vkRT.scratchMatDedupTable.data();
	const vkRTMatDedupHash_t matDedupHasher;

	VkDeviceSize scratchCursor = 0;
	uint32_t dynBlasCount = 0;
	bool dynUsedInFrame[ RT_MAX_DYNAMIC_BLAS_PER_SLOT ] = {};
	auto &gpuPackJobs = vkRT.scratchGpuPackJobs;
	gpuPackJobs.clear();
	VkBuffer gpuSkinSrcBuf = VK_NULL_HANDLE;
	uint32_t gpuSkinSrcGen = 0u;
	auto &pendingDynBuilds = vkRTScratchPendingDynBuilds;
	pendingDynBuilds.clear();
	const int curViewId = viewDef->renderView.viewID;
	const uint64_t maxInstCap = ( vkCtx.rtMaxInstanceCount > 0 )
		? Min<uint64_t>( RT_MAX_INSTANCES, vkCtx.rtMaxInstanceCount ) : static_cast<uint64_t>( RT_MAX_INSTANCES );
	uint32_t guiQuadOrdinal = 0u;
	uint32_t frameTempOrdinal = 0u;

	auto addSurfaceToScene = [&]( const srfTriangles_t *tri, const idMaterial *shader, const float *regs,
			const float modelMatrix[ 16 ], int entityId, int suppressViewId, int allowViewId, int suppressShadowViewId,
			bool noShadows, bool noSelfShadow, bool weaponDepthHack, bool isDynamic, bool isSurfaceGui,
			bool isShadowOnly ) {
		if ( tri == NULL || shader == NULL || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
			return;
		}
		if ( static_cast<uint64_t>( instances.size() ) >= maxInstCap ) {
			return;
		}
		// Skies stay out of the BLAS, cube-texgen domes included: a ray that leaves the
		// level misses and samples the sky (RT_SampleSky) instead of hitting a dark dome,
		// and shadow rays toward distant lights are not blocked by it.
		if ( shader->IsPortalSky() || VK_RayTracing_MaterialIsSky( shader ) || shader->GetSort() >= SS_POST_PROCESS ) {
			return;
		}
		// Skip decals, pure particle/beam/flare sprites, MF_NEED_CURRENT_RENDER distort surfaces,
		// and non-glass/water/mirror translucent BSE smoke/dust/haze cards from the BLAS.
		if ( !isShadowOnly ) {
			const float sort = shader->GetSort();
			const deform_t deform = shader->Deform();
			if ( ( sort >= SS_DECAL && sort < SS_FAR ) || deform == DFRM_SPRITE
					|| deform == DFRM_RECTSPRITE || deform == DFRM_TUBE
					|| deform == DFRM_PARTICLE || deform == DFRM_PARTICLE2 || deform == DFRM_FLARE ) {
				return;
			}
			if ( shader->Coverage() == MC_TRANSLUCENT && !isSurfaceGui ) {
				const uint8_t cls = VK_RT_ClassifyMaterial( shader );
				if ( ( cls & ( RT_CLASS_GLASS | RT_CLASS_WATER | RT_CLASS_MIRROR ) ) == 0u
						|| shader->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
					return;
				}
			}
		}
		const bool shadowSuppressed = noShadows || ( suppressShadowViewId != 0 && suppressShadowViewId == curViewId );
		if ( isShadowOnly && shadowSuppressed ) {
			return;
		}

		uint32_t matIdx = 0u;
		bool alphaTest = false, translucent = false, emissive = false;
		const vkRTMatDedupKey_t mKey = { shader, regs, isSurfaceGui };
		uint32_t mSlot = static_cast<uint32_t>( matDedupHasher( mKey ) ) & ( RT_MAT_DEDUP_SLOTS - 1u );
		bool mFound = false;
		for ( uint32_t probe = 0u; probe < RT_MAT_DEDUP_SLOTS; ++probe ) {
			vkRTMatDedupSlot_t &entry = matDedupTable[ mSlot ];
			if ( entry.gen != matDedupGen ) {
				break;
			}
			if ( entry.key == mKey ) {
				matIdx = entry.val.matIdx;
				alphaTest = entry.val.alphaTest;
				translucent = entry.val.translucent;
				emissive = entry.val.emissive;
				mFound = true;
				break;
			}
			mSlot = ( mSlot + 1u ) & ( RT_MAT_DEDUP_SLOTS - 1u );
		}
		if ( !mFound ) {
			if ( materials.size() >= RT_MAX_MATERIALS ) {
				return;
			}
			vkRTMaterial_t mat;
			VK_RT_TranslateMaterial( shader, regs, isSurfaceGui, mat, alphaTest, translucent, emissive );
			matIdx = static_cast<uint32_t>( materials.size() );
			materials.push_back( mat );
			vkRTMatDedupSlot_t &entry = matDedupTable[ mSlot ];
			entry.gen = matDedupGen;
			entry.key = mKey;
			entry.val = vkRTMatDedupVal_t{ matIdx, alphaTest, translucent, emissive };
		}
		// Skip non-emissive / transparent zero-alpha world-GUI overlay quads so coplanar GUI
		// layers never z-fight or turn invisible hit-regions into opaque slabs in BVH traversal.
		if ( isSurfaceGui && !emissive ) {
			return;
		}

		// Determine instance mask honoring exact id Tech 4 shadow, AO, & per-view suppression rules.
		// P2-9: Keep opaque noShadows brushes & opaque emissives in RT_MASK_EMISSIVE (which casts AO
		// but never casts shadows) while keeping translucent surfaces strictly in RT_MASK_NO_SHADOW
		// so translucent glass/water/beams never falsely occlude RTAO!
		uint32_t mask = 0u;
		uint32_t instFlags = 0u;
		if ( isDynamic ) instFlags |= RT_INST_DYNAMIC;
		if ( noSelfShadow ) instFlags |= RT_INST_NO_SELF_SHADOW;
		if ( shader->ShouldCreateBackSides() || shader->GetCullType() == CT_TWO_SIDED ) instFlags |= RT_INST_TWO_SIDED;
		if ( alphaTest ) instFlags |= RT_INST_ALPHA_TEST;
		if ( translucent ) instFlags |= RT_INST_TRANSLUCENT;
		if ( emissive ) instFlags |= RT_INST_EMISSIVE;

		// Skip view-exclusive models belonging to another viewID (e.g. other player's view weapon)
		if ( allowViewId != 0 && allowViewId != curViewId ) {
			return;
		}
		const bool isPlayerBody = ( suppressViewId != 0 && suppressViewId == curViewId );
		const bool isViewWeapon = weaponDepthHack || ( allowViewId != 0 && allowViewId == curViewId );
		if ( isViewWeapon ) {
			mask = RT_MASK_VIEW_WEAPON;
			instFlags |= RT_INST_WEAPON;
		} else if ( isShadowOnly ) {
			mask = noSelfShadow ? RT_MASK_SHADOW_ONLY_NOSELF : RT_MASK_SHADOW_ONLY;
		} else if ( isPlayerBody ) {
			if ( shadowSuppressed || translucent ) {
				return; // Suppressed non-shadow/translucent player parts (teeth/eyes/head) must not hit RT_PRIMARY_MASK
			}
			mask = RT_MASK_PLAYER_BODY;
			instFlags |= RT_INST_PLAYER_BODY;
		} else if ( translucent ) {
			mask = RT_MASK_NO_SHADOW;
		} else if ( shadowSuppressed ) {
			mask = RT_MASK_EMISSIVE;
		} else if ( noSelfShadow ) {
			mask = RT_MASK_NOSELF_CASTER;
		} else {
			mask = RT_MASK_OPAQUE_CASTER;
		}
		// Never OR RT_MASK_EMISSIVE onto isPlayerBody so glowing marine armor stays excluded from RT_PRIMARY_MASK!
		if ( emissive && !translucent && !isViewWeapon && !isShadowOnly && !isPlayerBody ) {
			mask |= RT_MASK_EMISSIVE;
		}

		uint32_t vertOffsetElem = 0, indexOffsetElem = 0;
		VkDeviceAddress blasAddr = 0;
		vkRTStaticBlasEntry_t *staticEntry = NULL;
		// Keep persistent static world/model surfaces (including beyond-view BSP areas whose
		// ambientCache is NULL) in the compacted static BLAS cache; reserve the dynamic pool
		// for animated, deformed, packed-frame, or temp-cached geometry.
		const bool isTempCache = ( tri->ambientCache != NULL
			&& ( tri->ambientCache->tag == TAG_TEMP || tri->ambientCache->tag == TAG_FIXED ) );
		const bool hasStaticGeo = ( tri->ambientCache != NULL && tri->ambientCache->tag == TAG_USED )
			|| ( tri->verts != NULL && tri->indexes != NULL && !R_TriHasPrimBatchMesh( tri ) );
		bool useDynPool = isDynamic || tri->deformedSurface || isTempCache || !hasStaticGeo;

		// Shadow-only proxy brushes are filtered strictly by hardware TLAS masks
		// (RT_MASK_SHADOW_ONLY / RT_MASK_SHADOW_ONLY_NOSELF) so they stay FORCE_OPAQUE
		// and never exit hardware BVH traversal into shader candidate testing.
		const bool nonOpaqueCandidate = alphaTest && !isShadowOnly;
		if ( !useDynPool ) {
			staticEntry = VK_RT_GetOrQueueStaticBlas( tri, nonOpaqueCandidate, vertCopies, indexCopies, newStaticBuilds, slot );
			if ( staticEntry != NULL ) {
				vertOffsetElem = staticEntry->vertOffsetElem;
				indexOffsetElem = staticEntry->indexOffsetElem;
				blasAddr = staticEntry->blasAddress;
				if ( blasAddr == 0 ) {
					if ( staticEntry->pendingBuildIndex >= 0 ) {
						blasAddr = ( 1ull << 63 ) | static_cast<uint64_t>( staticEntry->pendingBuildIndex );
					} else {
						staticEntry = NULL;
						useDynPool = true;
					}
				}
			} else {
				useDynPool = true;
			}
		}

		bool usedGpuSkin = false;
		if ( useDynPool ) {
			instFlags |= RT_INST_DYNAMIC;
			// World-GUI quads key on (entityId, ordinal). Model surfaces, skinned and
			// deformed ones included, persist across frames and key on (entityId,
			// tri) so each refits in its own slot. Frame-allocated tris (effect
			// submit copies, deform outputs) get a new address every frame, so they
			// key on their order in the frame and rebuild in the same slots.
			const uint64_t dynKey = isSurfaceGui
				? ( RT_DYN_KEY_GUI_QUAD | ( static_cast<uint64_t>( entityId & 0xFFFF ) << 32 ) | static_cast<uint64_t>( guiQuadOrdinal++ ) )
				: ( R_FrameMemoryContains( tri )
					? ( RT_DYN_KEY_FRAME_TEMP | static_cast<uint64_t>( frameTempOrdinal++ ) )
					: ( ( static_cast<uint64_t>( entityId & 0xFFFF ) << 32 ) ^ static_cast<uint64_t>( reinterpret_cast<uintptr_t>( tri ) ) ) );
			const int dynSlotIdx = VK_RT_AcquireDynamicBlasSlot( slot, dynKey, dynUsedInFrame );
			uint32_t pendingDynIdx = 0u;
			if ( dynSlotIdx < 0 || !VK_RT_QueueDynamicBlas( slot, static_cast<uint32_t>( dynSlotIdx ),
					tri, nonOpaqueCandidate, dynKey, gpuPackJobs, gpuSkinSrcBuf, gpuSkinSrcGen, pendingDynBuilds,
					vertOffsetElem, indexOffsetElem, pendingDynIdx, usedGpuSkin ) ) {
				return;
			}
			blasAddr = ( 1ull << 62 ) | static_cast<uint64_t>( pendingDynIdx );
			dynBlasCount++;
		}

		const uint32_t instIdx = static_cast<uint32_t>( instances.size() );

		vkRTInstanceDesc_t desc;
		memset( &desc, 0, sizeof( desc ) );
		desc.geo[ 0 ] = vertOffsetElem;
		desc.geo[ 1 ] = indexOffsetElem;
		desc.geo[ 2 ] = matIdx;
		desc.geo[ 3 ] = ( static_cast<uint32_t>( entityId ) & 0xFFFFu ) | ( ( instFlags & 0xFFu ) << 16u );
		// Column-major OpenGL modelMatrix -> row-major 3x4 rows
		desc.modelRow0[ 0 ] = modelMatrix[ 0 ]; desc.modelRow0[ 1 ] = modelMatrix[ 4 ]; desc.modelRow0[ 2 ] = modelMatrix[ 8 ];  desc.modelRow0[ 3 ] = modelMatrix[ 12 ];
		desc.modelRow1[ 0 ] = modelMatrix[ 1 ]; desc.modelRow1[ 1 ] = modelMatrix[ 5 ]; desc.modelRow1[ 2 ] = modelMatrix[ 9 ];  desc.modelRow1[ 3 ] = modelMatrix[ 13 ];
		desc.modelRow2[ 0 ] = modelMatrix[ 2 ]; desc.modelRow2[ 1 ] = modelMatrix[ 6 ]; desc.modelRow2[ 2 ] = modelMatrix[ 10 ]; desc.modelRow2[ 3 ] = modelMatrix[ 14 ];
		instances.push_back( desc );

		VkAccelerationStructureInstanceKHR tInst = {};
		for ( int c = 0; c < 4; ++c ) {
			tInst.transform.matrix[ 0 ][ c ] = desc.modelRow0[ c ];
			tInst.transform.matrix[ 1 ][ c ] = desc.modelRow1[ c ];
			tInst.transform.matrix[ 2 ][ c ] = desc.modelRow2[ c ];
		}
		tInst.instanceCustomIndex = instIdx & 0xFFFFFFu;
		tInst.mask = mask & 0xFFu;
		tInst.instanceShaderBindingTableRecordOffset = 0;
		tInst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
		if ( !nonOpaqueCandidate ) {
			tInst.flags |= VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
		} else {
			tInst.flags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
		}
		tInst.accelerationStructureReference = blasAddr;
		tlasInstances.push_back( tInst );

		// Extract emissive triangles for ReSTIR-DI / path-traced emissive area lighting (RT-04/RT-05).
		// P1-6: Ceiling triStep = (numTris + 63) / 64; keep physical area in v0Area[3] and fold
		// triStep into radiance + CDF weight so spherical-triangle & area fallback agree with zero pop!
		// P3: Cache local-space emissive triangles on static BLAS entries to eliminate per-frame mesh walks.
		if ( emissive && !isViewWeapon && !usedGpuSkin && emissiveTris.size() < RT_MAX_EMISSIVE_TRIS ) {
			const vkRTMaterial_t &matRef = materials[ matIdx ];
			const float eLum = 0.2126f * matRef.emissiveColor[ 0 ] + 0.7152f * matRef.emissiveColor[ 1 ] + 0.0722f * matRef.emissiveColor[ 2 ];
			if ( eLum > 0.02f ) {
				const bool isIdentityModel =
					( desc.modelRow0[ 0 ] == 1.0f && desc.modelRow0[ 1 ] == 0.0f && desc.modelRow0[ 2 ] == 0.0f && desc.modelRow0[ 3 ] == 0.0f
					&& desc.modelRow1[ 0 ] == 0.0f && desc.modelRow1[ 1 ] == 1.0f && desc.modelRow1[ 2 ] == 0.0f && desc.modelRow1[ 3 ] == 0.0f
					&& desc.modelRow2[ 0 ] == 0.0f && desc.modelRow2[ 1 ] == 0.0f && desc.modelRow2[ 2 ] == 1.0f && desc.modelRow2[ 3 ] == 0.0f );
				auto xform = [&]( const idVec3 &p ) -> idVec3 {
					return idVec3(
						desc.modelRow0[ 0 ] * p.x + desc.modelRow0[ 1 ] * p.y + desc.modelRow0[ 2 ] * p.z + desc.modelRow0[ 3 ],
						desc.modelRow1[ 0 ] * p.x + desc.modelRow1[ 1 ] * p.y + desc.modelRow1[ 2 ] * p.z + desc.modelRow1[ 3 ],
						desc.modelRow2[ 0 ] * p.x + desc.modelRow2[ 1 ] * p.y + desc.modelRow2[ 2 ] * p.z + desc.modelRow2[ 3 ] );
				};
				// Pre-filter directLightOrigins against this surface's world-space AABB (+48 units)
				const idVec3 *nearbyLights = directLightOrigins.data();
				size_t nearbyLightCount = directLightOrigins.size();
				if ( nearbyLightCount > 0u && !isDynamic && !tri->bounds.IsCleared() ) {
					const idVec3 bCenter = ( tri->bounds[ 0 ] + tri->bounds[ 1 ] ) * 0.5f;
					const idVec3 bHalf = ( tri->bounds[ 1 ] - tri->bounds[ 0 ] ) * 0.5f;
					const float wx = desc.modelRow0[ 0 ] * bCenter.x + desc.modelRow0[ 1 ] * bCenter.y + desc.modelRow0[ 2 ] * bCenter.z + desc.modelRow0[ 3 ];
					const float wy = desc.modelRow1[ 0 ] * bCenter.x + desc.modelRow1[ 1 ] * bCenter.y + desc.modelRow1[ 2 ] * bCenter.z + desc.modelRow1[ 3 ];
					const float wz = desc.modelRow2[ 0 ] * bCenter.x + desc.modelRow2[ 1 ] * bCenter.y + desc.modelRow2[ 2 ] * bCenter.z + desc.modelRow2[ 3 ];
					const float ex = fabsf( desc.modelRow0[ 0 ] ) * bHalf.x + fabsf( desc.modelRow0[ 1 ] ) * bHalf.y + fabsf( desc.modelRow0[ 2 ] ) * bHalf.z + 48.0f;
					const float ey = fabsf( desc.modelRow1[ 0 ] ) * bHalf.x + fabsf( desc.modelRow1[ 1 ] ) * bHalf.y + fabsf( desc.modelRow1[ 2 ] ) * bHalf.z + 48.0f;
					const float ez = fabsf( desc.modelRow2[ 0 ] ) * bHalf.x + fabsf( desc.modelRow2[ 1 ] ) * bHalf.y + fabsf( desc.modelRow2[ 2 ] ) * bHalf.z + 48.0f;
					surfLightOrigins.clear();
					for ( size_t li = 0; li < nearbyLightCount; ++li ) {
						const idVec3 &lo = directLightOrigins[ li ];
						if ( fabsf( lo.x - wx ) <= ex && fabsf( lo.y - wy ) <= ey && fabsf( lo.z - wz ) <= ez ) {
							surfLightOrigins.push_back( lo );
						}
					}
					nearbyLights = surfLightOrigins.data();
					nearbyLightCount = surfLightOrigins.size();
				}

				auto emitTri = [&]( const idVec3 &p0, const idVec3 &p1, const idVec3 &p2,
						const idVec3 *cachedCentroid, float cachedArea, uint32_t primId, float stepWeight ) {
					if ( emissiveTris.size() >= RT_MAX_EMISSIVE_TRIS ) return;
					const idVec3 w0 = isIdentityModel ? p0 : xform( p0 );
					const idVec3 w1 = isIdentityModel ? p1 : xform( p1 );
					const idVec3 w2 = isIdentityModel ? p2 : xform( p2 );
					const float area = ( isIdentityModel && cachedArea >= 0.0f )
						? cachedArea : ( 0.5f * ( w1 - w0 ).Cross( w2 - w0 ).Length() );
					if ( area * stepWeight < 0.5f ) return;
					const idVec3 centroid = ( isIdentityModel && cachedCentroid != NULL )
						? *cachedCentroid : ( ( w0 + w1 + w2 ) * ( 1.0f / 3.0f ) );

					float doubleCountAtten = 1.0f;
					for ( size_t li = 0; li < nearbyLightCount; ++li ) {
						if ( ( centroid - nearbyLights[ li ] ).LengthSqr() < 48.0f * 48.0f ) {
							doubleCountAtten = 0.25f;
							break;
						}
					}
					const float radScale = doubleCountAtten * stepWeight;
					vkRTEmissiveTri_t et;
					et.v0Area[ 0 ] = w0.x; et.v0Area[ 1 ] = w0.y; et.v0Area[ 2 ] = w0.z; et.v0Area[ 3 ] = area;
					et.v1Weight[ 0 ] = w1.x; et.v1Weight[ 1 ] = w1.y; et.v1Weight[ 2 ] = w1.z; et.v1Weight[ 3 ] = area * eLum * radScale;
					et.v2Cdf[ 0 ] = w2.x; et.v2Cdf[ 1 ] = w2.y; et.v2Cdf[ 2 ] = w2.z; et.v2Cdf[ 3 ] = 0.0f;
					et.radiance[ 0 ] = matRef.emissiveColor[ 0 ] * radScale;
					et.radiance[ 1 ] = matRef.emissiveColor[ 1 ] * radScale;
					et.radiance[ 2 ] = matRef.emissiveColor[ 2 ] * radScale;
					et.radiance[ 3 ] = BitsToFloat( instIdx );
					emissiveTris.push_back( et );
					emissivePrimIds.push_back( primId );
				};

				if ( staticEntry != NULL ) {
					if ( !staticEntry->emissiveCacheBuilt ) {
						const idDrawVert *ev = VK_RT_GetTriVerts( tri );
						const glIndex_t *ei = VK_RT_GetTriIndexes( tri );
						const int numTris = tri->numIndexes / 3;
						const int triStep = Max( 1, ( numTris + 63 ) / 64 );
						staticEntry->emissiveTriStep = static_cast<uint32_t>( triStep );
						if ( ev != NULL && ei != NULL ) {
							staticEntry->cachedEmissiveTris.reserve( static_cast<size_t>( Min( numTris, 64 ) ) );
							for ( int t = 0; t + 2 < tri->numIndexes; t += triStep * 3 ) {
								vkRTCachedEmissiveTri_t ct;
								ct.p0 = ev[ ei[ t + 0 ] ].xyz;
								ct.p1 = ev[ ei[ t + 1 ] ].xyz;
								ct.p2 = ev[ ei[ t + 2 ] ].xyz;
								ct.localCentroid = ( ct.p0 + ct.p1 + ct.p2 ) * ( 1.0f / 3.0f );
								ct.localArea = 0.5f * ( ct.p1 - ct.p0 ).Cross( ct.p2 - ct.p0 ).Length();
								ct.primId = static_cast<uint32_t>( t / 3 );
								staticEntry->cachedEmissiveTris.push_back( ct );
							}
						}
						staticEntry->emissiveCacheBuilt = true;
					}
					const float stepW = static_cast<float>( Max( 1u, staticEntry->emissiveTriStep ) );
					for ( const auto &ct : staticEntry->cachedEmissiveTris ) {
						emitTri( ct.p0, ct.p1, ct.p2, &ct.localCentroid, ct.localArea, ct.primId, stepW );
					}
				} else {
					const idDrawVert *ev = VK_RT_GetTriVerts( tri );
					const glIndex_t *ei = VK_RT_GetTriIndexes( tri );
					if ( ev != NULL && ei != NULL ) {
						const int numTris = tri->numIndexes / 3;
						const int triStep = Max( 1, ( numTris + 63 ) / 64 );
						const float stepW = static_cast<float>( triStep );
						for ( int t = 0; t + 2 < tri->numIndexes; t += triStep * 3 ) {
							emitTri( ev[ ei[ t + 0 ] ].xyz, ev[ ei[ t + 1 ] ].xyz, ev[ ei[ t + 2 ] ].xyz,
								NULL, -1.0f, static_cast<uint32_t>( t / 3 ), stepW );
						}
					}
				}
			}
		}
	};

	// Visible drawSurfs in the view
	for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
		const drawSurf_t *ds = viewDef->drawSurfs[ i ];
		if ( ds == NULL || ds->geo == NULL || ds->space == NULL || ds->material == NULL ) continue;
		const idRenderEntityLocal *ent = ds->space->entityDef;
		const int entId = ent != NULL ? ent->index : 0;
		const bool noShad = ( ent != NULL && ent->parms.noShadow ) || !ds->material->SurfaceCastsShadow();
		const bool noSelf = ( ent != NULL && ent->parms.noSelfShadow ) || ds->material->TestMaterialFlag( MF_NOSELFSHADOW );
		// Every non-DM_STATIC model takes the dynamic pool, as the beyond-view scene
		// set does: skinned MD5 surfaces route through rt_skin_pack.comp refits, and
		// an MD3 reallocates its surfaces on every update, so a static BLAS keyed by
		// the recycled address would keep an old pose.
		const dynamicModel_t dynKind = ( ent != NULL && ent->parms.hModel != NULL )
			? ent->parms.hModel->IsDynamicModel() : DM_STATIC;
		const bool isSkinnedModel = ds->geo->gpuSkinningDeferred
			|| ( ent != NULL && ent->parms.numJoints > 0 );
		const bool isDyn = ds->geo->deformedSurface
			|| isSkinnedModel
			|| dynKind != DM_STATIC
			|| ds->space->surfaceGuiSpace;
		addSurfaceToScene(
			ds->geo, ds->material, ds->shaderRegisters, ds->space->modelMatrix,
			entId,
			ent != NULL ? ent->parms.suppressSurfaceInViewID : 0,
			ent != NULL ? ent->parms.allowSurfaceInViewID : 0,
			ent != NULL ? ent->parms.suppressShadowInViewID : 0,
			noShad, noSelf, ds->space->weaponDepthHack, isDyn, ds->space->surfaceGuiSpace, false );
	}

	// Off-screen beyond-view surfaces from RT-02 scene set
	if ( sceneSet != NULL ) {
		for ( int i = 0; i < sceneSet->numExtraSurfs; ++i ) {
			const rtSceneSurf_t &es = sceneSet->extraSurfs[ i ];
			addSurfaceToScene(
				es.tri, es.material, es.shaderRegisters, es.modelMatrix,
				es.entityIndex, es.suppressSurfaceInViewID, es.allowSurfaceInViewID, es.suppressShadowInViewID,
				es.noShadows, es.noSelfShadow, es.weaponDepthHack, es.isDynamic, es.isSurfaceGui,
				es.isShadowOnly );
		}
	}

	vkRT.dynamicBlasUsed[ slot ] = dynBlasCount;

	if ( tlasInstances.empty() ) {
		VK_RT_FlushBindlessUpdates( slot, eye );
		return false;
	}

	// 2B. Flush CPU-packed dynamic geometry, dispatch GPU skinning -> RTVertex pack (RT-11),
	//     and record batched persistent dynamic BLAS MODE_UPDATE refits / builds before TLAS build.
	if ( vkRT.dynVertCursor[ slot ] > 0 ) {
		VK_RT_FlushBuffer( vkRT.dynVertBufs[ slot ], 0, vkRT.dynVertCursor[ slot ] );
	}
	if ( vkRT.dynIndexCursor[ slot ] > 0 ) {
		VK_RT_FlushBuffer( vkRT.dynIndexBufs[ slot ], 0, vkRT.dynIndexCursor[ slot ] );
	}
	if ( !gpuPackJobs.empty() && gpuSkinSrcBuf != VK_NULL_HANDLE ) {
		// Wait for VK_GpuSkinning_PrepareView compute writes in vertexRings[slot]
		VkMemoryBarrier2 prePack = {};
		prePack.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		prePack.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		prePack.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		prePack.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		prePack.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
		VkDependencyInfo depPre = {};
		depPre.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		depPre.memoryBarrierCount = 1;
		depPre.pMemoryBarriers = &prePack;
		vkCmdPipelineBarrier2( cmd, &depPre );

		VK_RT_RunSkinPackJobs( cmd, slot, gpuSkinSrcBuf, gpuSkinSrcGen, vkRT.dynVertBufs[ slot ].buffer,
				gpuPackJobs.data(), static_cast<uint32_t>( gpuPackJobs.size() ) );

		// P0-9: Make GPU-packed vertices in dynVertBufs[slot] visible to AS build vertex inputs
		// (VK_ACCESS_2_SHADER_READ_BIT per Vulkan spec) & RT compute/fragment SSBO reads.
		VkMemoryBarrier2 postPack = {};
		postPack.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		postPack.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		postPack.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		postPack.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
			| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		postPack.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
		VkDependencyInfo depPost = {};
		depPost.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		depPost.memoryBarrierCount = 1;
		depPost.pMemoryBarriers = &postPack;
		vkCmdPipelineBarrier2( cmd, &depPost );
	}
	uint32_t dynRefitCount = 0u;
	uint32_t dynRebuildCount = 0u;
	if ( !pendingDynBuilds.empty() ) {
		VK_RT_RecordDynamicBlasBatch( cmd, slot, pendingDynBuilds, scratchCursor, dynRefitCount, dynRebuildCount );
	}
	vkRT.lastDynRefitCount = dynRefitCount;
	vkRT.lastDynRebuildCount = dynRebuildCount;
	vkRT.lastDynGpuPackCount = static_cast<uint32_t>( gpuPackJobs.size() );

	// 3. Copy newly staged static vertices & indices to device-local static pools and build their BLASes
	if ( !vertCopies.empty() || !indexCopies.empty() ) {
		VK_RT_FlushBuffer( vkRT.stagingRings[ slot ], 0, vkRT.stagingCursor[ slot ] );
		if ( !vertCopies.empty() ) {
			vkCmdCopyBuffer( cmd, vkRT.stagingRings[ slot ].buffer, vkRT.staticVertPool.buffer,
					static_cast<uint32_t>( vertCopies.size() ), vertCopies.data() );
		}
		if ( !indexCopies.empty() ) {
			vkCmdCopyBuffer( cmd, vkRT.stagingRings[ slot ].buffer, vkRT.staticIndexPool.buffer,
					static_cast<uint32_t>( indexCopies.size() ), indexCopies.data() );
		}
		VkMemoryBarrier2 copyBar = {};
		copyBar.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		copyBar.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		copyBar.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		copyBar.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		copyBar.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &copyBar;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	if ( !newStaticBuilds.empty() ) {
		const uint32_t compactCap = RT_MAX_COMPACT_QUERIES;
		vkCmdResetQueryPool( cmd, vkRT.compactQueryPools[ slot ], 0, compactCap );
		vkRT.compactPendingCount[ slot ] = 0;

		// Batch static BLAS builds into minimal vkCmdBuildAccelerationStructuresKHR calls
		VkAccelerationStructureGeometryKHR batchGeoms[ RT_STATIC_BUILD_BATCH_CAP ];
		VkAccelerationStructureBuildGeometryInfoKHR batchBgis[ RT_STATIC_BUILD_BATCH_CAP ];
		VkAccelerationStructureBuildRangeInfoKHR batchRanges[ RT_STATIC_BUILD_BATCH_CAP ];
		const VkAccelerationStructureBuildRangeInfoKHR *batchRangePtrs[ RT_STATIC_BUILD_BATCH_CAP ];
		uint32_t batchCount = 0;

		auto flushStaticBatch = [&]() {
			if ( batchCount == 0 ) {
				return;
			}
			vkCmdBuildAccelerationStructuresKHR( cmd, batchCount, batchBgis, batchRangePtrs );
			batchCount = 0;
		};

		for ( size_t bi = 0; bi < newStaticBuilds.size(); ++bi ) {
			vkRTStaticBlasEntry_t *entry = newStaticBuilds[ bi ];
			entry->pendingBuildIndex = -1;
			auto retireFailedEntry = [&]() {
				vkRT.staticBlasMap.erase( entry->key );
				// Defer freeing virtual-pool allocations behind slot retirement so already-recorded
				// vkCmdCopyBuffer commands into those byte ranges never race with the peer slot.
				vkRTBuffer_t emptyBuf = {};
				VK_RT_DeferDestroyAS( slot, VK_NULL_HANDLE, emptyBuf, entry->vertAlloc, entry->indexAlloc );
				delete entry;
				newStaticBuilds[ bi ] = NULL;
			};
			const uint32_t primCount = entry->numIndexes / 3;
			VkAccelerationStructureGeometryKHR geom = {};
			geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
			geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
			geom.flags = entry->alphaTest ? 0u : VK_GEOMETRY_OPAQUE_BIT_KHR;
			geom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
			geom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
			geom.geometry.triangles.vertexData.deviceAddress = vkRT.staticVertPool.address
				+ static_cast<VkDeviceSize>( entry->vertOffsetElem ) * sizeof( vkRTVertex_t );
			geom.geometry.triangles.vertexStride = sizeof( vkRTVertex_t );
			geom.geometry.triangles.maxVertex = entry->numVerts - 1;
			geom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
			geom.geometry.triangles.indexData.deviceAddress = vkRT.staticIndexPool.address
				+ static_cast<VkDeviceSize>( entry->indexOffsetElem ) * sizeof( uint32_t );

			VkAccelerationStructureBuildGeometryInfoKHR bgi = {};
			bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
			bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
			bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR
				| VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
			bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
			bgi.geometryCount = 1;
			bgi.pGeometries = &geom;

			VkAccelerationStructureBuildSizesInfoKHR sizes = {};
			sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
			vkGetAccelerationStructureBuildSizesKHR( vkCtx.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
					&bgi, &primCount, &sizes );

			if ( batchCount >= RT_STATIC_BUILD_BATCH_CAP ) {
				flushStaticBatch();
			}
			const vkRTBuffer_t &slotScratch = vkRT.scratchBufs[ slot ];
			const VkDeviceSize align = Max( (VkDeviceSize)16, static_cast<VkDeviceSize>( vkCtx.rtMinScratchAlignment ) );
			VkDeviceAddress scratchAddr = AlignUp( slotScratch.address + scratchCursor, align );
			scratchCursor = scratchAddr - slotScratch.address;
			if ( scratchCursor + sizes.buildScratchSize > slotScratch.size ) {
				flushStaticBatch();
				VkMemoryBarrier2 mb = {};
				mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
				mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
				mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
				mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
				mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
				VkDependencyInfo dep = {};
				dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
				dep.memoryBarrierCount = 1;
				dep.pMemoryBarriers = &mb;
				vkCmdPipelineBarrier2( cmd, &dep );
				scratchAddr = AlignUp( slotScratch.address, align );
				scratchCursor = scratchAddr - slotScratch.address;
			}

			if ( scratchCursor + sizes.buildScratchSize > slotScratch.size
					|| !VK_RT_CreateBuffer( entry->blasBuf, sizes.accelerationStructureSize,
						VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
				retireFailedEntry();
				continue;
			}
			VkAccelerationStructureCreateInfoKHR asci = {};
			asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
			asci.buffer = entry->blasBuf.buffer;
			asci.size = sizes.accelerationStructureSize;
			asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
			if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &entry->blas ) != VK_SUCCESS ) {
				VK_RT_DestroyBuffer( entry->blasBuf );
				retireFailedEntry();
				continue;
			}
			entry->uncompactedBytes = sizes.accelerationStructureSize;
			entry->currentBytes = sizes.accelerationStructureSize;
			vkRT.staticBlasBytes += entry->currentBytes;
			vkRT.staticBlasUncompactedBytes += entry->uncompactedBytes;

			VkAccelerationStructureDeviceAddressInfoKHR dai = {};
			dai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
			dai.accelerationStructure = entry->blas;
			entry->blasAddress = vkGetAccelerationStructureDeviceAddressKHR( vkCtx.device, &dai );

			const uint32_t k = batchCount++;
			batchGeoms[ k ] = geom;
			bgi.pGeometries = &batchGeoms[ k ];
			bgi.dstAccelerationStructure = entry->blas;
			bgi.scratchData.deviceAddress = scratchAddr;
			batchBgis[ k ] = bgi;
			scratchCursor += sizes.buildScratchSize;

			VkAccelerationStructureBuildRangeInfoKHR range = {};
			range.primitiveCount = primCount;
			batchRanges[ k ] = range;
			batchRangePtrs[ k ] = &batchRanges[ k ];
		}
		flushStaticBatch();

		// Barrier before writing compacted sizes
		VkMemoryBarrier2 postBuild = {};
		postBuild.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		postBuild.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		postBuild.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
		postBuild.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		postBuild.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &postBuild;
		vkCmdPipelineBarrier2( cmd, &dep );

		VkAccelerationStructureKHR compactHandles[ RT_MAX_COMPACT_QUERIES ];
		uint32_t compactBatch = 0;
		for ( vkRTStaticBlasEntry_t *entry : newStaticBuilds ) {
			if ( entry != NULL && entry->blas != VK_NULL_HANDLE && vkRT.compactPendingCount[ slot ] < compactCap ) {
				const uint32_t qSlot = vkRT.compactPendingCount[ slot ]++;
				compactHandles[ compactBatch++ ] = entry->blas;
				entry->compactPending = true;
				entry->compactQuerySlot = qSlot;
				entry->compactFrameSlot = slot;
				vkRT.compactPendingEntries[ slot ][ qSlot ] = entry;
			}
		}
		if ( compactBatch > 0 ) {
			vkCmdWriteAccelerationStructuresPropertiesKHR(
				cmd, compactBatch, compactHandles,
				VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
				vkRT.compactQueryPools[ slot ], 0 );
		}
	}

	// Resolve deferred new-static (bit 63) and dynamic (bit 62) BLAS addresses into TLAS instances
	// P0-10: track failed BLAS instances using reusable scratchInstValid (zero per-frame heap alloc).
	auto &instValid = vkRT.scratchInstValid;
	instValid.assign( instances.size(), 0u );
	bool anyInstFailed = false;
	size_t validCount = 0;
	for ( size_t i = 0; i < tlasInstances.size(); ++i ) {
		VkAccelerationStructureInstanceKHR &inst = tlasInstances[ i ];
		if ( ( inst.accelerationStructureReference & ( 1ull << 63 ) ) != 0 ) {
			const size_t newIdx = static_cast<size_t>( inst.accelerationStructureReference & ~( 1ull << 63 ) );
			inst.accelerationStructureReference = ( newIdx < newStaticBuilds.size() && newStaticBuilds[ newIdx ] != NULL )
				? newStaticBuilds[ newIdx ]->blasAddress : 0;
		} else if ( ( inst.accelerationStructureReference & ( 1ull << 62 ) ) != 0 ) {
			const size_t dynPIdx = static_cast<size_t>( inst.accelerationStructureReference & ~( 1ull << 62 ) );
			inst.accelerationStructureReference = ( dynPIdx < pendingDynBuilds.size() )
				? pendingDynBuilds[ dynPIdx ].blasAddress : 0;
		}
		if ( inst.accelerationStructureReference != 0 ) {
			if ( inst.instanceCustomIndex < instValid.size() ) {
				instValid[ inst.instanceCustomIndex ] = 1u;
			}
			if ( validCount != i ) {
				tlasInstances[ validCount ] = inst;
			}
			validCount++;
		} else {
			anyInstFailed = true;
		}
	}
	tlasInstances.resize( validCount );
	if ( tlasInstances.empty() ) {
		VK_RT_FlushBindlessUpdates( slot, eye );
		return false;
	}

	// P0-10: Prune any emissive triangle whose backing static/dynamic BLAS failed to build.
	if ( anyInstFailed && !emissiveTris.empty() ) {
		size_t kept = 0u;
		for ( size_t ei = 0u; ei < emissiveTris.size(); ++ei ) {
			const uint32_t eInst = FloatToBits( emissiveTris[ ei ].radiance[ 3 ] );
			if ( eInst < instValid.size() && instValid[ eInst ] != 0u ) {
				if ( kept != ei ) {
					emissiveTris[ kept ] = emissiveTris[ ei ];
					emissivePrimIds[ kept ] = emissivePrimIds[ ei ];
				}
				kept++;
			}
		}
		emissiveTris.resize( kept );
		emissivePrimIds.resize( kept );
	}

	// Normalize emissive triangle prefix CDF, then pack primId into v1Weight[3] for GPU textured emission sampling
	if ( !emissiveTris.empty() ) {
		double totalW = 0.0;
		for ( const auto &et : emissiveTris ) {
			totalW += static_cast<double>( Max( et.v1Weight[ 3 ], 1e-6f ) );
		}
		double running = 0.0;
		for ( size_t i = 0; i < emissiveTris.size(); ++i ) {
			running += static_cast<double>( Max( emissiveTris[ i ].v1Weight[ 3 ], 1e-6f ) );
			emissiveTris[ i ].v2Cdf[ 3 ] = ( i + 1 == emissiveTris.size() ) ? 1.0f : static_cast<float>( running / totalW );
			emissiveTris[ i ].v1Weight[ 3 ] = BitsToFloat( emissivePrimIds[ i ] );
		}
	}

	// 4. Upload per-frame tables & TLAS instance buffer
	memcpy( vkRT.instanceBufs[ slot ].mapped, instances.data(), instances.size() * sizeof( vkRTInstanceDesc_t ) );
	VK_RT_FlushBuffer( vkRT.instanceBufs[ slot ], 0, instances.size() * sizeof( vkRTInstanceDesc_t ) );

	memcpy( vkRT.materialBufs[ slot ].mapped, materials.data(), materials.size() * sizeof( vkRTMaterial_t ) );
	VK_RT_FlushBuffer( vkRT.materialBufs[ slot ], 0, materials.size() * sizeof( vkRTMaterial_t ) );

	if ( !lights.empty() ) {
		memcpy( vkRT.lightBufs[ slot ].mapped, lights.data(), lights.size() * sizeof( vkRTLight_t ) );
		VK_RT_FlushBuffer( vkRT.lightBufs[ slot ], 0, lights.size() * sizeof( vkRTLight_t ) );
	}
	if ( !emissiveTris.empty() ) {
		memcpy( vkRT.emissiveBufs[ slot ].mapped, emissiveTris.data(), emissiveTris.size() * sizeof( vkRTEmissiveTri_t ) );
		VK_RT_FlushBuffer( vkRT.emissiveBufs[ slot ], 0, emissiveTris.size() * sizeof( vkRTEmissiveTri_t ) );
	}

	const VkDeviceSize tlasInstBytes = tlasInstances.size() * sizeof( VkAccelerationStructureInstanceKHR );
	memcpy( vkRT.tlasInstanceBufs[ slot ].mapped, tlasInstances.data(), tlasInstBytes );
	VK_RT_FlushBuffer( vkRT.tlasInstanceBufs[ slot ], 0, tlasInstBytes );

	// Barrier: all BLAS builds + host writes + prior-frame TLAS scratch writes visible before TLAS build
	{
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_HOST_BIT;
		mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_HOST_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
		mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR
			| VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR
			| VK_ACCESS_2_SHADER_READ_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	// 5. Build per-frame TLAS (shared across stereo/VR eyes)
	instCount = static_cast<uint32_t>( tlasInstances.size() );
	numEmissiveTris = static_cast<uint32_t>( emissiveTris.size() );
	VkAccelerationStructureGeometryKHR tlasGeom = {};
	tlasGeom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	tlasGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
	tlasGeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
	tlasGeom.geometry.instances.arrayOfPointers = VK_FALSE;
	tlasGeom.geometry.instances.data.deviceAddress = vkRT.tlasInstanceBufs[ slot ].address;

	VkAccelerationStructureBuildGeometryInfoKHR tlasBgi = {};
	tlasBgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
	tlasBgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
	tlasBgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
	tlasBgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
	tlasBgi.geometryCount = 1;
	tlasBgi.pGeometries = &tlasGeom;

	VkAccelerationStructureBuildSizesInfoKHR tlasSizes = {};
	tlasSizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	vkGetAccelerationStructureBuildSizesKHR( vkCtx.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
			&tlasBgi, &instCount, &tlasSizes );

	const vkRTBuffer_t &tlasScratch = vkRT.scratchBufs[ slot ];
	const VkDeviceSize tlasScratchAlign = Max( (VkDeviceSize)16, static_cast<VkDeviceSize>( vkCtx.rtMinScratchAlignment ) );
	const VkDeviceAddress tlasScratchAddr = AlignUp( tlasScratch.address, tlasScratchAlign );
	if ( ( tlasScratchAddr - tlasScratch.address ) + tlasSizes.buildScratchSize > tlasScratch.size ) {
		VK_RT_FlushBindlessUpdates( slot, eye );
		VK_RT_LatchFault( "TLAS scratch requirement exceeds scratch buffer" );
		return false;
	}
	if ( vkRT.tlas[ slot ] == VK_NULL_HANDLE || vkRT.tlasBufs[ slot ].size < tlasSizes.accelerationStructureSize ) {
		if ( vkRT.tlas[ slot ] != VK_NULL_HANDLE ) {
			vkRT.tlasBytes -= vkRT.tlasBufs[ slot ].size;
			VK_RT_DeferDestroyAS( slot, vkRT.tlas[ slot ], vkRT.tlasBufs[ slot ] );
			vkRT.tlas[ slot ] = VK_NULL_HANDLE;
			vkRT.lastBoundTlas[ slot ][ 0 ] = VK_NULL_HANDLE;
			vkRT.lastBoundTlas[ slot ][ 1 ] = VK_NULL_HANDLE;
		}
		const VkDeviceSize allocSize = AlignUp( tlasSizes.accelerationStructureSize * 2, 4096 );
		if ( !VK_RT_CreateBuffer( vkRT.tlasBufs[ slot ], allocSize,
				VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
			VK_RT_FlushBindlessUpdates( slot, eye );
			VK_RT_LatchFault( "failed to allocate TLAS storage buffer" );
			return false;
		}
		VkAccelerationStructureCreateInfoKHR asci = {};
		asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		asci.buffer = vkRT.tlasBufs[ slot ].buffer;
		asci.size = allocSize;
		asci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
		if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &vkRT.tlas[ slot ] ) != VK_SUCCESS ) {
			VK_RT_DestroyBuffer( vkRT.tlasBufs[ slot ] );
			VK_RT_FlushBindlessUpdates( slot, eye );
			VK_RT_LatchFault( "failed to create TLAS" );
			return false;
		}
		vkRT.tlasBytes += allocSize;
	}

	tlasBgi.dstAccelerationStructure = vkRT.tlas[ slot ];
	tlasBgi.scratchData.deviceAddress = tlasScratchAddr;
	VkAccelerationStructureBuildRangeInfoKHR tlasRange = {};
	tlasRange.primitiveCount = instCount;
	const VkAccelerationStructureBuildRangeInfoKHR *pTlasRange = &tlasRange;
	vkCmdBuildAccelerationStructuresKHR( cmd, 1, &tlasBgi, &pTlasRange );

	// Flush all batched bindless texture writes in one call and update TLAS descriptor only on handle change
	VK_RT_FlushBindlessUpdates( slot, eye );
	if ( vkRT.lastBoundTlas[ slot ][ eye ] != vkRT.tlas[ slot ] ) {
		VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
		asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
		asWrite.accelerationStructureCount = 1;
		asWrite.pAccelerationStructures = &vkRT.tlas[ slot ];

		VkWriteDescriptorSet tlasDescWrite = {};
		tlasDescWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		tlasDescWrite.pNext = &asWrite;
		tlasDescWrite.dstSet = vkRT.sceneSets[ slot ][ eye ];
		tlasDescWrite.dstBinding = 0;
		tlasDescWrite.descriptorCount = 1;
		tlasDescWrite.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		vkUpdateDescriptorSets( vkCtx.device, 1, &tlasDescWrite, 0, NULL );
		vkRT.lastBoundTlas[ slot ][ eye ] = vkRT.tlas[ slot ];
	}

	idImage *skyImg = sceneSet != NULL ? sceneSet->skyCubeImage : NULL;
	VK_RT_UpdateSkyCubeDescriptor( skyImg, eye );

	ambRatio = sceneSet != NULL ? sceneSet->ambientEnergyRatio : 0.0f;
	hasSkyCube = ( sceneSet != NULL && sceneSet->hasSky && sceneSet->skyCubeImage != NULL );
	if ( hasSkyCube ) {
		skyColor[ 0 ] = sceneSet->skyColor[ 0 ] * 0.10f;
		skyColor[ 1 ] = sceneSet->skyColor[ 1 ] * 0.10f;
		skyColor[ 2 ] = sceneSet->skyColor[ 2 ] * 0.10f;
	} else {
		skyColor[ 0 ] = skyColor[ 1 ] = skyColor[ 2 ] = 0.0f;
	}

	// Save shared per-frame scene metadata for RT-13 Eye 1 reuse
	vkRT.sharedSceneFrameCount = backEnd.frameCount;
	vkRT.sharedSceneWorld = viewDef->renderWorld;
	vkRT.sharedNumDirectLights = numDirectLights;
	vkRT.sharedNumTotalLights = numTotalLights;
	vkRT.sharedNumEmissiveTris = numEmissiveTris;
	vkRT.sharedNumInstances = static_cast<uint32_t>( instances.size() );
	vkRT.sharedAmbRatio = ambRatio;
	vkRT.sharedHasSkyCube = hasSkyCube;
	vkRT.sharedSkyColor[ 0 ] = skyColor[ 0 ];
	vkRT.sharedSkyColor[ 1 ] = skyColor[ 1 ];
	vkRT.sharedSkyColor[ 2 ] = skyColor[ 2 ];
	vkRT.sharedSkyImage = skyImg;

	vkRT.lastInstanceCount = instCount;
	vkRT.lastMaterialCount = static_cast<uint32_t>( materials.size() );
	vkRT.lastLightCount = numTotalLights;
	vkRT.lastEmissiveTriCount = numEmissiveTris;
	vkRT.lastStaticBlasCount = static_cast<uint32_t>( vkRT.staticBlasMap.size() );
	vkRT.lastDynamicBlasCount = dynBlasCount;

	// Barrier: TLAS + SSBOs ready for fragment & compute ray queries
	{
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_HOST_BIT;
		mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_2_HOST_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
	}
	} // end !reuseSharedScene

	// 6. Populate Per-Eye Frame UBO (camera, asymmetric/mono matrices, Rule 6 calibration, tuning)
	vkRTFrameParams_t fp;
	memset( &fp, 0, sizeof( fp ) );

	// OpenGL world-to-clip viewProj = projectionMatrix * worldSpace.modelViewMatrix
	myGlMultMatrix( viewDef->worldSpace.modelViewMatrix, viewDef->projectionMatrix, fp.viewProj );
	if ( !VK_RT_Invert4x4( fp.viewProj, fp.invViewProj ) ) {
		memcpy( fp.invViewProj, fp.viewProj, sizeof( fp.invViewProj ) );
	}
	memcpy( fp.viewMatrix, viewDef->worldSpace.modelViewMatrix, sizeof( fp.viewMatrix ) );

	// Track per-eye camera & projection stability for reference accumulation, zoom, & tiled screenshots
	const vkRTFrameSnapshot_t &frameSnap = vkRTSnap;
	const idVec3 camOrg = viewDef->renderView.vieworg;
	const idMat3 camAxis = viewDef->renderView.viewaxis;
	// Compare the jitter-free projection: temporal AA and r_jitter move [8]/[9]
	// every frame, which would restart reference accumulation on a still camera.
	float projCmp[ 16 ];
	memcpy( projCmp, viewDef->projectionMatrix, sizeof( projCmp ) );
	if ( viewDef->temporalNeutralProjectionValid ) {
		projCmp[ 8 ] = viewDef->temporalNeutralProjectionOffset.x;
		projCmp[ 9 ] = viewDef->temporalNeutralProjectionOffset.y;
	}
	bool projChanged = !vkRT.hasPrevViewProj[ eye ];
	if ( !projChanged ) {
		for ( int pi = 0; pi < 16; ++pi ) {
			if ( fabsf( projCmp[ pi ] - vkRT.prevProjMatrix[ eye ][ pi ] ) > 1e-5f ) {
				projChanged = true;
				break;
			}
		}
	}
	const bool camMoved = projChanged || frameSnap.tiledScreenshot
		|| ( camOrg - vkRT.prevCamOrigin[ eye ] ).LengthSqr() > 1e-4f
		|| fabs( camAxis[ 0 ] * vkRT.prevCamAxis[ eye ][ 0 ] - 1.0f ) > 1e-5f
		|| fabs( camAxis[ 1 ] * vkRT.prevCamAxis[ eye ][ 1 ] - 1.0f ) > 1e-5f;
	vkRT.cameraChanged[ eye ] = camMoved;
	if ( vkRT.hasPrevViewProj[ eye ] && !frameSnap.tiledScreenshot ) {
		memcpy( fp.prevViewProj, vkRT.prevViewProj[ eye ], sizeof( fp.prevViewProj ) );
	} else {
		memcpy( fp.prevViewProj, fp.viewProj, sizeof( fp.prevViewProj ) );
	}
	const bool refAccumRequested = frameSnap.referenceAccumulate && !frameSnap.tiledScreenshot;
	if ( camMoved || !refAccumRequested ) {
		vkRT.accumFrame[ eye ] = 1;
	} else {
		vkRT.accumFrame[ eye ]++;
	}
	memcpy( vkRT.prevViewProj[ eye ], fp.viewProj, sizeof( vkRT.prevViewProj[ eye ] ) );
	memcpy( vkRT.prevProjMatrix[ eye ], projCmp, sizeof( vkRT.prevProjMatrix[ eye ] ) );
	vkRT.prevCamOrigin[ eye ] = camOrg;
	vkRT.prevCamAxis[ eye ] = camAxis;
	vkRT.hasPrevViewProj[ eye ] = true;

	fp.cameraOrigin[ 0 ] = camOrg.x; fp.cameraOrigin[ 1 ] = camOrg.y; fp.cameraOrigin[ 2 ] = camOrg.z; fp.cameraOrigin[ 3 ] = frameSnap.znear;
	fp.cameraForward[ 0 ] = camAxis[ 0 ].x; fp.cameraForward[ 1 ] = camAxis[ 0 ].y; fp.cameraForward[ 2 ] = camAxis[ 0 ].z; fp.cameraForward[ 3 ] = 16384.0f;
	fp.cameraRight[ 0 ] = -camAxis[ 1 ].x; fp.cameraRight[ 1 ] = -camAxis[ 1 ].y; fp.cameraRight[ 2 ] = -camAxis[ 1 ].z; fp.cameraRight[ 3 ] = tanf( DEG2RAD( viewDef->renderView.fov_x * 0.5f ) );
	fp.cameraUp[ 0 ] = camAxis[ 2 ].x; fp.cameraUp[ 1 ] = camAxis[ 2 ].y; fp.cameraUp[ 2 ] = camAxis[ 2 ].z; fp.cameraUp[ 3 ] = tanf( DEG2RAD( viewDef->renderView.fov_y * 0.5f ) );

	const uint32_t vpW = static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
	const uint32_t vpH = static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
	uint32_t traceW = vpW;
	uint32_t traceH = vpH;
	float traceScale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, traceW, traceH, traceScale );
	VK_RT_BeginViewJitter( viewDef, eye );
	fp.viewportInfo[ 0 ] = traceW;
	fp.viewportInfo[ 1 ] = traceH;
	// Always advance per-frame RNG deterministically via frameCounter (starts at 0 and
	// increments by 1 per frame) so SVGF & ReSTIR-DI converge cleanly even in deterministic mode.
	fp.viewportInfo[ 2 ] = static_cast<uint32_t>( vkRT.frameCounter );
	fp.viewportInfo[ 3 ] = vkRT.accumFrame[ eye ];

	uint32_t frameFlags = 0u;
	if ( mode == 1 ) frameFlags |= RT_FLAG_HYBRID;
	if ( mode == 2 ) frameFlags |= RT_FLAG_PATHTRACE;
	if ( frameSnap.restir && !frameSnap.tiledScreenshot ) frameFlags |= RT_FLAG_RESTIR;
	if ( frameSnap.denoise ) frameFlags |= RT_FLAG_DENOISE;
	if ( frameSnap.primaryRays ) frameFlags |= RT_FLAG_PRIMARY_RAYS;
	if ( refAccumRequested ) frameFlags |= RT_FLAG_REFERENCE_ACC;
	if ( VK_Exec_ActiveLowerOrigin() ) frameFlags |= RT_FLAG_LOWER_ORIGIN;
	if ( !frameSnap.tiledScreenshot && VK_RT_HasMotionHistory( viewDef ) ) frameFlags |= RT_FLAG_HAS_MOTION;
	if ( frameSnap.shadows ) frameFlags |= RT_FLAG_SHADOWS;
	if ( frameSnap.ao ) frameFlags |= RT_FLAG_AO;
	if ( frameSnap.reflections ) frameFlags |= RT_FLAG_REFLECTIONS;
	// The light-grid and irradiance-cache pipelines are optional; a missing one keeps its flag clear.
	if ( frameSnap.lightGrid && vkCtx.rtSubgroupBallotSupported && VK_RT_LightGridAvailable() ) frameFlags |= RT_FLAG_LIGHT_GRID;
	if ( frameSnap.irradianceCache && !refAccumRequested && VK_RT_IrradianceCacheAvailable() ) frameFlags |= RT_FLAG_IRRAD_CACHE;
	if ( mode == 2 && frameSnap.sh1Detail && !refAccumRequested && !frameSnap.primaryRays ) frameFlags |= RT_FLAG_SH1_DETAIL;
	if ( mode == 1 && frameSnap.gi ) frameFlags |= RT_FLAG_HYBRID_GI;

	// Pack direct light count in low 16 bits, total light count (direct + ambient) in high 16 bits.
	// Pack instance count in counts[2] low 16 bits, dynamic bindless capacity in high 16 bits.
	fp.counts[ 0 ] = ( numDirectLights & 0xFFFFu ) | ( ( numTotalLights & 0xFFFFu ) << 16u );
	fp.counts[ 1 ] = numEmissiveTris;
	fp.counts[ 2 ] = ( vkRT.sharedNumInstances & 0xFFFFu ) | ( ( vkRT.bindlessCapacity & 0xFFFFu ) << 16u );
	fp.counts[ 3 ] = frameFlags;

	// Automatic Rule 6 calibration derived from this map's authored light distribution.
	// Calibrated for unbiased ReSTIR temporal MIS, energy-compensated VNDF, and physical bounce-2+ albedo.
	const float indirectGain = idMath::ClampFloat( 0.080f, 0.130f, 0.112f - ambRatio * 0.025f );
	const float emissiveGain = 0.08f;
	const float ambientCarry = 1.0f;
	fp.calibration[ 0 ] = indirectGain;
	fp.calibration[ 1 ] = emissiveGain;
	fp.calibration[ 2 ] = ambientCarry;
	fp.calibration[ 3 ] = idMath::ClampFloat( 0.0f, 4.0f, frameSnap.lightRadius );

	fp.skyInfo[ 0 ] = skyColor[ 0 ];
	fp.skyInfo[ 1 ] = skyColor[ 1 ];
	fp.skyInfo[ 2 ] = skyColor[ 2 ];
	fp.skyInfo[ 3 ] = hasSkyCube ? 1.0f : 0.0f;

	fp.tuning[ 0 ] = static_cast<float>( idMath::ClampInt( 1, 6, frameSnap.bounces ) );
	fp.tuning[ 1 ] = static_cast<float>( idMath::ClampInt( 1, 16, frameSnap.samplesPerPixel ) );
	fp.tuning[ 2 ] = static_cast<float>( idMath::ClampInt( 0, 10, frameSnap.debug ) );
	fp.tuning[ 3 ] = frameSnap.deterministic ? 42.0f : static_cast<float>( ( vkRT.frameCounter * 7919u ) & 0xFFFFu );

	fp.vpRect[ 0 ] = static_cast<float>( viewDef->viewport.x1 );
	fp.vpRect[ 1 ] = static_cast<float>( viewDef->viewport.y1 );
	fp.vpRect[ 2 ] = static_cast<float>( vpW );
	fp.vpRect[ 3 ] = static_cast<float>( vpH );

	// Camera-snapped cascaded light grid origin (RT-09): reuse Eye 0's snapped center for Eye 1
	if ( reuseSharedScene ) {
		memcpy( fp.gridCenter, vkRT.sharedGridCenter, sizeof( fp.gridCenter ) );
	} else {
		const float baseCellSize = 64.0f;
		fp.gridCenter[ 0 ] = floorf( camOrg.x / baseCellSize ) * baseCellSize;
		fp.gridCenter[ 1 ] = floorf( camOrg.y / baseCellSize ) * baseCellSize;
		fp.gridCenter[ 2 ] = floorf( camOrg.z / baseCellSize ) * baseCellSize;
		fp.gridCenter[ 3 ] = baseCellSize;
		memcpy( vkRT.sharedGridCenter, fp.gridCenter, sizeof( vkRT.sharedGridCenter ) );
	}

	fp.cacheInfo[ 0 ] = 24.0f; // base voxel size in world units
	fp.cacheInfo[ 1 ] = static_cast<float>( vkRT.frameCounter & 0xFFFFu );
	fp.cacheInfo[ 2 ] = idMath::ClampFloat( 0.0f, 3.0f, frameSnap.indirectScale );
	fp.cacheInfo[ 3 ] = traceScale;
	VK_RT_GetJitterPx( eye, fp.jitterInfo, fp.jitterInfo + 2 );

	memcpy( vkRT.frameUboBufs[ slot ][ eye ].mapped, &fp, sizeof( fp ) );
	VK_RT_FlushBuffer( vkRT.frameUboBufs[ slot ][ eye ], 0, sizeof( fp ) );
	vkRT.lastFrameParams[ eye ] = fp;

	// 7. Render the 5-MRT RT G-buffer when needed (Mode 2 or Mode 1 with RTAO/RTR/Hybrid GI/debug).
	// P3 GPU overlap: dispatch cascaded spatial light-grid build right before G-buffer rasterization
	// with no trailing barrier so it overlaps with the graphics G-buffer pass on the GPU.
	// When r_rtLitParticles is active in shadows-only Mode 1 (needGBuffer == false), emit a barrier
	// immediately so fragment-stage soft_particle_rt.frag sees the populated light grid cleanly.
	const bool needGBuffer = ( mode == 2 && !frameSnap.primaryRays )
		|| ( mode == 1 && ( frameSnap.ao || frameSnap.reflections || frameSnap.gi || frameSnap.debug >= 2 ) );
	const bool wantEarlyLightGrid = !reuseSharedScene
		&& frameSnap.lightGrid && vkCtx.rtSubgroupBallotSupported && VK_RT_LightGridAvailable()
		&& ( ( needGBuffer && ( mode == 2 || frameSnap.reflections || frameSnap.gi ) )
			|| frameSnap.litParticles );
	if ( wantEarlyLightGrid ) {
		VkMemoryBarrier2 uboBar = {};
		uboBar.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		uboBar.srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
		uboBar.srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT;
		uboBar.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		uboBar.dstAccessMask = VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
		VkDependencyInfo uboDep = {};
		uboDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		uboDep.memoryBarrierCount = 1;
		uboDep.pMemoryBarriers = &uboBar;
		vkCmdPipelineBarrier2( cmd, &uboDep );
		VK_RT_RunLightGridBuild( cmd, slot, !needGBuffer );
		vkRT.lightGridBuiltInPrepare = true;
	}
	prepPhase.End();
	if ( needGBuffer ) {
		if ( !VK_RT_RenderGBuffer( viewDef ) ) {
			return false;
		}
	}

	const auto prepEnd = std::chrono::steady_clock::now();
	if ( !reuseSharedScene ) {
		vkRT.lastPrepareMsec = static_cast<float>(
			std::chrono::duration_cast<std::chrono::microseconds>( prepEnd - prepStart ).count() ) * 0.001f;
	}

	prepareGuard.armed = false;
	vkRT.preparedView = viewDef;
	vkRT.viewReady = true;
	return true;
}

bool VK_RayTracing_ViewReady( const viewDef_t *viewDef ) {
	return vkRT.viewReady && vkRT.preparedView == viewDef && viewDef != NULL;
}

VkDescriptorSetLayout VK_RT_GetSceneSetLayout( void ) {
	return vkRT.sceneSetLayout;
}

VkDescriptorSet VK_RayTracing_SceneDescriptorSet( int slot ) {
	if ( !vkRT.gpuInitialized || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return VK_NULL_HANDLE;
	}
	const int eye = ( vkRT.activeEye == 1 ) ? 1 : 0;
	return vkRT.sceneSets[ slot ][ eye ];
}

const vkRTFrameParams_t &VK_RT_GetLastFrameParams( void ) {
	const int eye = ( vkRT.activeEye == 1 ) ? 1 : 0;
	return vkRT.lastFrameParams[ eye ];
}

bool VK_RT_GetViewCameraChanged( void ) {
	const int eye = ( vkRT.activeEye == 1 ) ? 1 : 0;
	return vkRT.cameraChanged[ eye ];
}

int VK_RT_ActiveEye( void ) {
	return ( vkRT.activeEye == 1 ) ? 1 : 0;
}

bool VK_RT_EyeReusedSharedScene( void ) {
	return vkRT.eyeReusedSharedScene;
}

bool VK_RT_LightGridBuiltInPrepare( void ) {
	return vkRT.lightGridBuiltInPrepare;
}

uint64_t VK_RT_FrameCounter( void ) {
	return vkRT.frameCounter;
}

void VK_RayTracing_MarkPortalSkyDrawn( void ) {
	vkRT.portalSkyDrawnThisFrame = true;
}

bool VK_RT_ViewHasPortalSky( void ) {
	return vkRT.portalSkyDrawnThisFrame || vkRT.viewHasPortalSky;
}

int VK_RayTracing_AllocShadowDrawBlock( const viewDef_t *viewDef, const viewLight_t *vLight,
		const drawSurf_t *surf, bool localReceiver ) {
	if ( !vkRT.gpuInitialized || viewDef == NULL || vLight == NULL || surf == NULL || surf->space == NULL ) {
		return -1;
	}
	const int slot = VK_Exec_ActiveFrameSlot();
	// The stride is a multiple of the UBO offset alignment but need not be a
	// power of two (a 144-byte block takes 192 at 64-byte alignment), so round
	// up by division, not a mask.
	const uint32_t stride = Max( 1u, vkRT.shadowDrawAlign );
	const uint32_t offset = ( ( vkRT.shadowDrawCursor[ slot ] + stride - 1u ) / stride ) * stride;
	if ( offset + sizeof( vkRTShadowDrawBlock_t ) > RT_SHADOW_DRAW_RING_BYTES ) {
		if ( !vkRT.shadowRingOverflowWarned ) {
			vkRT.shadowRingOverflowWarned = true;
			common->Warning( "Vulkan RT: shadowDrawUboBufs ring overflow (%u bytes); extra RT shadow draws skipped",
				RT_SHADOW_DRAW_RING_BYTES );
		}
		return -1;
	}
	vkRT.shadowDrawCursor[ slot ] = offset + stride;

	vkRTShadowDrawBlock_t blk;
	memset( &blk, 0, sizeof( blk ) );
	const float *mm = surf->space->modelMatrix;
	blk.modelRow0[ 0 ] = mm[ 0 ]; blk.modelRow0[ 1 ] = mm[ 4 ]; blk.modelRow0[ 2 ] = mm[ 8 ];  blk.modelRow0[ 3 ] = mm[ 12 ];
	blk.modelRow1[ 0 ] = mm[ 1 ]; blk.modelRow1[ 1 ] = mm[ 5 ]; blk.modelRow1[ 2 ] = mm[ 9 ];  blk.modelRow1[ 3 ] = mm[ 13 ];
	blk.modelRow2[ 0 ] = mm[ 2 ]; blk.modelRow2[ 1 ] = mm[ 6 ]; blk.modelRow2[ 2 ] = mm[ 10 ]; blk.modelRow2[ 3 ] = mm[ 14 ];

	const float minR = Min( vLight->lightRadius.x, Min( vLight->lightRadius.y, vLight->lightRadius.z ) );
	const float maxR = Max( vLight->lightRadius.x, Max( vLight->lightRadius.y, vLight->lightRadius.z ) );
	const float softR = idMath::ClampFloat( 1.5f, 12.0f, minR * 0.035f );
	idVec3 lightOrgOrDir = vLight->globalLightOrigin;
	if ( vLight->parallel && vLight->lightDef != NULL ) {
		lightOrgOrDir = vLight->globalLightOrigin - vLight->lightDef->parms.origin;
		if ( lightOrgOrDir.LengthSqr() > 1e-6f ) {
			lightOrgOrDir.Normalize();
		} else {
			lightOrgOrDir.Set( 0.0f, 0.0f, 1.0f );
		}
	}
	blk.lightOriginRadius[ 0 ] = lightOrgOrDir.x;
	blk.lightOriginRadius[ 1 ] = lightOrgOrDir.y;
	blk.lightOriginRadius[ 2 ] = lightOrgOrDir.z;
	blk.lightOriginRadius[ 3 ] = softR;

	const idRenderEntityLocal *ent = surf->space->entityDef;
	const bool isWorldArea = ent != NULL && ent->parms.hModel != NULL
		&& idStr::Icmpn( ent->parms.hModel->Name(), "_area", 5 ) == 0;
	const bool noSelf = localReceiver
		|| ( ent != NULL && ent->parms.noSelfShadow )
		|| ( surf->material != NULL && surf->material->TestMaterialFlag( MF_NOSELFSHADOW ) );
	// Never exclude an entire BSP portal area (_areaN) by entityId: ordinary walls
	// in _areaN still shadow noSelfShadow world surfaces. Hardware TLAS masks
	// (RT_SHADOW_MASK_SKIP_NOSELF) skip noSelfShadow casters in BVH traversal so
	// world localInteractions and noSelfShadow receivers stay on the single-query
	// TerminateOnFirstHitEXT fast path; other entities still pass their entityId.
	// Every instance of a noSelfShadow entity drawn in this view lies outside
	// RT_SHADOW_MASK_SKIP_NOSELF, and view-weapon instances carry only
	// RT_MASK_VIEW_WEAPON, which no shadow ray mask includes, so neither needs
	// own-entity rejection: an id would only force the slow closest-hit path.
	// View weapons render inside the player's own torso capsule in world space, so
	// exclude RT_MASK_PLAYER_BODY (and noSelfShadow casters) to match classic self-shadowing.
	const bool isViewWeapon = surf->space->weaponDepthHack;
	const uint32_t excludeId = ( noSelf && !isViewWeapon && !isWorldArea && ent != NULL && ent->index > 0
			&& !ent->parms.noSelfShadow )
		? ( static_cast<uint32_t>( ent->index ) & 0xFFFFu ) : 0xFFFFu;
	uint32_t rayMask = ( noSelf || isViewWeapon ) ? RT_SHADOW_MASK_SKIP_NOSELF : RT_SHADOW_MASK;
	if ( isViewWeapon ) {
		rayMask &= ~RT_MASK_PLAYER_BODY;
	}

	blk.shadowFlags[ 0 ] = excludeId;
	blk.shadowFlags[ 1 ] = rayMask;
	// Point and parallel lights clip their shadow rays to their own box, as
	// classic shadows them only from casters inside it (RT_LightVolumeShadowTMax).
	const bool boxClip = vLight->pointLight || vLight->parallel;
	blk.shadowFlags[ 2 ] = ( vLight->parallel ? 1u : 0u ) | ( boxClip ? 2u : 0u );
	blk.shadowFlags[ 3 ] = ( vkRTSnap.lightRadius > 0.01f ) ? 2u : 1u;

	blk.shadowBias[ 0 ] = 0.45f; // normal bias
	blk.shadowBias[ 1 ] = 0.25f; // tMin
	// A parallel ray ends where it leaves the light's box, however large the box.
	blk.shadowBias[ 2 ] = boxClip ? 65536.0f : Max( maxR * 2.0f, 4096.0f );
	blk.shadowBias[ 3 ] = static_cast<float>( vkRTSnap.debug );
	for ( int c = 0; c < 4; ++c ) {
		blk.lightProjS[ c ] = vLight->lightProject[ 0 ][ c ];
		blk.lightProjT[ c ] = vLight->lightProject[ 1 ][ c ];
		blk.lightProjF[ c ] = vLight->lightProject[ 3 ][ c ];
	}

	memcpy( static_cast<byte *>( vkRT.shadowDrawUboBufs[ slot ].mapped ) + offset, &blk, sizeof( blk ) );
	return static_cast<int>( offset );
}

void VK_RayTracing_FlushShadowDrawRing( void ) {
	if ( !vkRT.gpuInitialized ) {
		return;
	}
	const int slot = VK_Exec_ActiveFrameSlot();
	const uint32_t start = vkRT.shadowDrawFlushedCursor[ slot ];
	const uint32_t end = vkRT.shadowDrawCursor[ slot ];
	if ( end > start ) {
		VK_RT_FlushBuffer( vkRT.shadowDrawUboBufs[ slot ], start, end - start );
		vkRT.shadowDrawFlushedCursor[ slot ] = end;
	}
}

void VK_RayTracing_PrebuildWorldBLAS( const idRenderWorldLocal *world ) {
	if ( world == NULL || world->numPortalAreas <= 0 || world->localModels.Num() <= 0 ) {
		return;
	}
	if ( r_rayTracing.GetInteger() <= 0 || !r_rtPrebuildWorldBlas.GetBool() || !VK_RayTracing_IsAvailable() ) {
		return;
	}
	if ( vkCtx.device == VK_NULL_HANDLE || vkCtx.presentationBlocked || !VK_Device_UploadReady() ) {
		return;
	}
	R_RenderThread_Sync( "rt prebuild" );
	if ( !VK_RT_EnsureGpuInitialized() ) {
		return;
	}

	// Ensure slot 0 staging/scratch/query resources are idle before recording load-time builds.
	VK_Device_FlushUploadBatch();
	VK_Device_WaitUploadBatch();
	if ( vkCtx.presentationBlocked ) {
		return;
	}
	if ( vkCtx.frameFences[ 0 ] != VK_NULL_HANDLE ) {
		const VkResult waited = vkWaitForFences( vkCtx.device, 1, &vkCtx.frameFences[ 0 ], VK_TRUE, UINT64_MAX );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "ray tracing world prebuild fence wait" );
			return;
		}
	}

	struct prebuildSurface_t {
		const srfTriangles_t *tri;
		bool                  alphaTest;
	};
	std::vector<prebuildSurface_t> candidates;
	candidates.reserve( 512 );

	for ( int m = 0; m < world->localModels.Num(); ++m ) {
		idRenderModel *model = world->localModels[ m ];
		if ( model == NULL ) {
			continue;
		}
		const int numSurfs = model->NumSurfaces();
		for ( int s = 0; s < numSurfs; ++s ) {
			const modelSurface_t *ms = model->Surface( s );
			if ( ms == NULL || ms->geometry == NULL || ms->shader == NULL ) {
				continue;
			}
			const srfTriangles_t *tri = ms->geometry;
			const idMaterial *shader = ms->shader;
			if ( tri->verts == NULL || tri->deformedSurface || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
				continue;
			}
			if ( shader->IsPortalSky() || VK_RayTracing_MaterialIsSky( shader ) || shader->GetSort() >= SS_POST_PROCESS ) {
				continue;
			}
			const float sort = shader->GetSort();
			const deform_t deform = shader->Deform();
			if ( ( sort >= SS_DECAL && sort < SS_FAR ) || deform == DFRM_SPRITE
					|| deform == DFRM_RECTSPRITE || deform == DFRM_TUBE
					|| deform == DFRM_PARTICLE || deform == DFRM_PARTICLE2 || deform == DFRM_FLARE ) {
				continue;
			}
			if ( shader->Coverage() == MC_TRANSLUCENT ) {
				const uint8_t cls = VK_RT_ClassifyMaterial( shader );
				if ( ( cls & ( RT_CLASS_GLASS | RT_CLASS_WATER | RT_CLASS_MIRROR ) ) == 0u
						|| shader->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
					continue;
				}
			}
			// Key the prebuild the way the frame will look it up.
			candidates.push_back( { tri, VK_RT_MaterialHintsAlphaTest( shader ) } );
		}
	}

	if ( candidates.empty() ) {
		return;
	}

	const int startMs = Sys_Milliseconds();
	const int slot = 0;
	static const size_t PREBUILD_BATCH_CAP = 64u;
	std::vector<VkBufferCopy> vertCopies;
	std::vector<VkBufferCopy> indexCopies;
	std::vector<vkRTStaticBlasEntry_t *> newBuilds;
	vertCopies.reserve( PREBUILD_BATCH_CAP );
	indexCopies.reserve( PREBUILD_BATCH_CAP );
	newBuilds.reserve( PREBUILD_BATCH_CAP );

	int totalBuilt = 0;
	int totalCompacted = 0;
	int totalBatches = 0;
	VkDeviceSize totalUncompactedBytes = 0;
	VkDeviceSize totalCompactedBytes = 0;

	struct buildBatchCtx_t {
		const std::vector<VkBufferCopy> *           vertCopies;
		const std::vector<VkBufferCopy> *           indexCopies;
		std::vector<vkRTStaticBlasEntry_t *> *      newBuilds;
		std::vector<vkRTStaticBlasEntry_t *> *      builtEntries;
		int                                         slot;
	};

	auto executeBatch = [&]() -> bool {
		if ( newBuilds.empty() || vkCtx.presentationBlocked ) {
			return false;
		}
		if ( vkRT.stagingCursor[ slot ] > 0 ) {
			VK_RT_FlushBuffer( vkRT.stagingRings[ slot ], 0, vkRT.stagingCursor[ slot ] );
		}

		std::vector<vkRTStaticBlasEntry_t *> builtEntries;
		builtEntries.reserve( newBuilds.size() );
		buildBatchCtx_t ctx = { &vertCopies, &indexCopies, &newBuilds, &builtEntries, slot };

		auto recordBuild = []( VkCommandBuffer cmd, void *user ) {
			buildBatchCtx_t &c = *static_cast<buildBatchCtx_t *>( user );
			const int s = c.slot;
			if ( !c.vertCopies->empty() ) {
				vkCmdCopyBuffer( cmd, vkRT.stagingRings[ s ].buffer, vkRT.staticVertPool.buffer,
					static_cast<uint32_t>( c.vertCopies->size() ), c.vertCopies->data() );
			}
			if ( !c.indexCopies->empty() ) {
				vkCmdCopyBuffer( cmd, vkRT.stagingRings[ s ].buffer, vkRT.staticIndexPool.buffer,
					static_cast<uint32_t>( c.indexCopies->size() ), c.indexCopies->data() );
			}
			VkMemoryBarrier2 copyBar = {};
			copyBar.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
			copyBar.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			copyBar.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			copyBar.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR
				| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			copyBar.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
			VkDependencyInfo copyDep = {};
			copyDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
			copyDep.memoryBarrierCount = 1;
			copyDep.pMemoryBarriers = &copyBar;
			vkCmdPipelineBarrier2( cmd, &copyDep );

			const uint32_t resetCount = static_cast<uint32_t>( Min<size_t>( c.newBuilds->size(), RT_MAX_COMPACT_QUERIES ) );
			if ( resetCount > 0 ) {
				vkCmdResetQueryPool( cmd, vkRT.compactQueryPools[ s ], 0, resetCount );
			}

			VkAccelerationStructureGeometryKHR batchGeoms[ RT_STATIC_BUILD_BATCH_CAP ];
			VkAccelerationStructureBuildGeometryInfoKHR batchBgis[ RT_STATIC_BUILD_BATCH_CAP ];
			VkAccelerationStructureBuildRangeInfoKHR batchRanges[ RT_STATIC_BUILD_BATCH_CAP ];
			const VkAccelerationStructureBuildRangeInfoKHR *batchRangePtrs[ RT_STATIC_BUILD_BATCH_CAP ];
			uint32_t batchCount = 0;
			VkDeviceSize scratchCursor = 0;
			const vkRTBuffer_t &slotScratch = vkRT.scratchBufs[ s ];
			const VkDeviceSize align = Max( (VkDeviceSize)16, static_cast<VkDeviceSize>( vkCtx.rtMinScratchAlignment ) );

			auto flushBuilds = [&]() {
				if ( batchCount == 0 ) return;
				vkCmdBuildAccelerationStructuresKHR( cmd, batchCount, batchBgis, batchRangePtrs );
				batchCount = 0;
			};

			for ( size_t bi = 0; bi < c.newBuilds->size(); ++bi ) {
				vkRTStaticBlasEntry_t *entry = ( *c.newBuilds )[ bi ];
				if ( entry == NULL ) continue;
				entry->pendingBuildIndex = -1;
				const uint32_t primCount = entry->numIndexes / 3;

				VkAccelerationStructureGeometryKHR geom = {};
				geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
				geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
				geom.flags = entry->alphaTest ? 0u : VK_GEOMETRY_OPAQUE_BIT_KHR;
				geom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
				geom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
				geom.geometry.triangles.vertexData.deviceAddress = vkRT.staticVertPool.address
					+ static_cast<VkDeviceSize>( entry->vertOffsetElem ) * sizeof( vkRTVertex_t );
				geom.geometry.triangles.vertexStride = sizeof( vkRTVertex_t );
				geom.geometry.triangles.maxVertex = entry->numVerts - 1;
				geom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
				geom.geometry.triangles.indexData.deviceAddress = vkRT.staticIndexPool.address
					+ static_cast<VkDeviceSize>( entry->indexOffsetElem ) * sizeof( uint32_t );

				VkAccelerationStructureBuildGeometryInfoKHR bgi = {};
				bgi.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
				bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
				bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR
					| VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
				bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
				bgi.geometryCount = 1;
				bgi.pGeometries = &geom;

				VkAccelerationStructureBuildSizesInfoKHR sizes = {};
				sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
				vkGetAccelerationStructureBuildSizesKHR( vkCtx.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
					&bgi, &primCount, &sizes );

				if ( batchCount >= RT_STATIC_BUILD_BATCH_CAP ) {
					flushBuilds();
				}
				VkDeviceAddress scratchAddr = AlignUp( slotScratch.address + scratchCursor, align );
				scratchCursor = scratchAddr - slotScratch.address;
				if ( scratchCursor + sizes.buildScratchSize > slotScratch.size ) {
					flushBuilds();
					VkMemoryBarrier2 mb = {};
					mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
					mb.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
					mb.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
					mb.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
					mb.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
					VkDependencyInfo dep = {};
					dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
					dep.memoryBarrierCount = 1;
					dep.pMemoryBarriers = &mb;
					vkCmdPipelineBarrier2( cmd, &dep );
					scratchAddr = AlignUp( slotScratch.address, align );
					scratchCursor = scratchAddr - slotScratch.address;
				}

				if ( scratchCursor + sizes.buildScratchSize > slotScratch.size
						|| !VK_RT_CreateBuffer( entry->blasBuf, sizes.accelerationStructureSize,
							VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
					vkRT.staticBlasMap.erase( entry->key );
					if ( entry->vertAlloc != VK_NULL_HANDLE ) vmaVirtualFree( vkRT.staticVertBlock, entry->vertAlloc );
					if ( entry->indexAlloc != VK_NULL_HANDLE ) vmaVirtualFree( vkRT.staticIndexBlock, entry->indexAlloc );
					delete entry;
					( *c.newBuilds )[ bi ] = NULL;
					continue;
				}
				VkAccelerationStructureCreateInfoKHR asci = {};
				asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
				asci.buffer = entry->blasBuf.buffer;
				asci.size = sizes.accelerationStructureSize;
				asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
				if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &entry->blas ) != VK_SUCCESS ) {
					VK_RT_DestroyBuffer( entry->blasBuf );
					vkRT.staticBlasMap.erase( entry->key );
					if ( entry->vertAlloc != VK_NULL_HANDLE ) vmaVirtualFree( vkRT.staticVertBlock, entry->vertAlloc );
					if ( entry->indexAlloc != VK_NULL_HANDLE ) vmaVirtualFree( vkRT.staticIndexBlock, entry->indexAlloc );
					delete entry;
					( *c.newBuilds )[ bi ] = NULL;
					continue;
				}
				entry->uncompactedBytes = sizes.accelerationStructureSize;
				entry->currentBytes = sizes.accelerationStructureSize;
				vkRT.staticBlasBytes += entry->currentBytes;
				vkRT.staticBlasUncompactedBytes += entry->uncompactedBytes;

				VkAccelerationStructureDeviceAddressInfoKHR dai = {};
				dai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
				dai.accelerationStructure = entry->blas;
				entry->blasAddress = vkGetAccelerationStructureDeviceAddressKHR( vkCtx.device, &dai );

				const uint32_t k = batchCount++;
				batchGeoms[ k ] = geom;
				bgi.pGeometries = &batchGeoms[ k ];
				bgi.dstAccelerationStructure = entry->blas;
				bgi.scratchData.deviceAddress = scratchAddr;
				batchBgis[ k ] = bgi;
				scratchCursor += sizes.buildScratchSize;

				VkAccelerationStructureBuildRangeInfoKHR range = {};
				range.primitiveCount = primCount;
				batchRanges[ k ] = range;
				batchRangePtrs[ k ] = &batchRanges[ k ];
				c.builtEntries->push_back( entry );
			}
			flushBuilds();

			if ( !c.builtEntries->empty() ) {
				VkMemoryBarrier2 postBuild = {};
				postBuild.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
				postBuild.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
				postBuild.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
				postBuild.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
				postBuild.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
				VkDependencyInfo postDep = {};
				postDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
				postDep.memoryBarrierCount = 1;
				postDep.pMemoryBarriers = &postBuild;
				vkCmdPipelineBarrier2( cmd, &postDep );

				VkAccelerationStructureKHR handles[ PREBUILD_BATCH_CAP ];
				uint32_t count = 0;
				for ( vkRTStaticBlasEntry_t *entry : *c.builtEntries ) {
					if ( count < PREBUILD_BATCH_CAP && entry->blas != VK_NULL_HANDLE ) {
						handles[ count++ ] = entry->blas;
					}
				}
				if ( count > 0 ) {
					vkCmdWriteAccelerationStructuresPropertiesKHR( cmd, count, handles,
						VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
						vkRT.compactQueryPools[ s ], 0 );
				}
			}
		};

		if ( !VK_Device_RecordUpload( recordBuild, &ctx ) ) {
			return false;
		}
		VK_Device_FlushUploadBatch();
		VK_Device_WaitUploadBatch();
		vkRT.stagingCursor[ slot ] = 0;
		vertCopies.clear();
		indexCopies.clear();
		newBuilds.clear();
		if ( vkCtx.presentationBlocked ) {
			return false;
		}

		totalBatches++;
		totalBuilt += static_cast<int>( builtEntries.size() );
		for ( vkRTStaticBlasEntry_t *entry : builtEntries ) {
			totalUncompactedBytes += entry->uncompactedBytes;
		}

		// Immediately compact the newly built BLASes and release uncompacted storage.
		const uint32_t qCount = static_cast<uint32_t>( Min<size_t>( builtEntries.size(), PREBUILD_BATCH_CAP ) );
		if ( qCount > 0 ) {
			uint64_t compactSizes[ PREBUILD_BATCH_CAP ] = {};
			if ( vkGetQueryPoolResults( vkCtx.device, vkRT.compactQueryPools[ slot ], 0, qCount,
					qCount * sizeof( uint64_t ), compactSizes, sizeof( uint64_t ),
					VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT ) == VK_SUCCESS ) {
				struct compactJob_t {
					vkRTStaticBlasEntry_t *      entry;
					VkAccelerationStructureKHR   oldAs;
					vkRTBuffer_t                 oldBuf;
					VkAccelerationStructureKHR   newAs;
					vkRTBuffer_t                 newBuf;
					VkDeviceSize                 newSize;
				};
				std::vector<compactJob_t> jobs;
				jobs.reserve( qCount );
				for ( uint32_t i = 0; i < qCount; ++i ) {
					vkRTStaticBlasEntry_t *entry = builtEntries[ i ];
					const VkDeviceSize cSize = compactSizes[ i ];
					if ( entry == NULL || entry->blas == VK_NULL_HANDLE || cSize == 0 || cSize >= entry->currentBytes ) {
						continue;
					}
					vkRTBuffer_t cBuf = {};
					if ( !VK_RT_CreateBuffer( cBuf, cSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
						continue;
					}
					VkAccelerationStructureCreateInfoKHR asci = {};
					asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
					asci.buffer = cBuf.buffer;
					asci.size = cSize;
					asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
					VkAccelerationStructureKHR cAs = VK_NULL_HANDLE;
					if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &cAs ) != VK_SUCCESS ) {
						VK_RT_DestroyBuffer( cBuf );
						continue;
					}
					jobs.push_back( { entry, entry->blas, entry->blasBuf, cAs, cBuf, cSize } );
				}
				if ( !jobs.empty() ) {
					auto recordCompact = []( VkCommandBuffer cmd, void *user ) {
						const auto &jobList = *static_cast<const std::vector<compactJob_t> *>( user );
						for ( const compactJob_t &j : jobList ) {
							VkCopyAccelerationStructureInfoKHR ci = {};
							ci.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
							ci.src = j.oldAs;
							ci.dst = j.newAs;
							ci.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
							vkCmdCopyAccelerationStructureKHR( cmd, &ci );
						}
					};
					if ( VK_Device_RecordUpload( recordCompact, &jobs ) ) {
						VK_Device_FlushUploadBatch();
						VK_Device_WaitUploadBatch();
						if ( !vkCtx.presentationBlocked ) {
							for ( compactJob_t &j : jobs ) {
								vkDestroyAccelerationStructureKHR( vkCtx.device, j.oldAs, NULL );
								VK_RT_DestroyBuffer( j.oldBuf );
								vkRT.staticBlasBytes -= j.entry->currentBytes;
								j.entry->blas = j.newAs;
								j.entry->blasBuf = j.newBuf;
								j.entry->currentBytes = j.newSize;
								vkRT.staticBlasBytes += j.newSize;
								VkAccelerationStructureDeviceAddressInfoKHR dai = {};
								dai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
								dai.accelerationStructure = j.newAs;
								j.entry->blasAddress = vkGetAccelerationStructureDeviceAddressKHR( vkCtx.device, &dai );
								j.entry->compacted = true;
								vkRT.lastCompactedBlasCount++;
								totalCompacted++;
							}
						}
					} else {
						for ( compactJob_t &j : jobs ) {
							vkDestroyAccelerationStructureKHR( vkCtx.device, j.newAs, NULL );
							VK_RT_DestroyBuffer( j.newBuf );
						}
					}
				}
			}
		}
		for ( vkRTStaticBlasEntry_t *entry : builtEntries ) {
			totalCompactedBytes += entry->currentBytes;
		}
		common->LoadingCheckpoint();
		return true;
	};

	vkRT.stagingCursor[ slot ] = 0;
	for ( size_t ci = 0; ci < candidates.size() && !vkCtx.presentationBlocked; ++ci ) {
		const size_t beforeCount = newBuilds.size();
		vkRTStaticBlasEntry_t *e = VK_RT_GetOrQueueStaticBlas( candidates[ ci ].tri, candidates[ ci ].alphaTest,
			vertCopies, indexCopies, newBuilds, slot );
		if ( e == NULL && !newBuilds.empty() ) {
			// Staging ring filled mid-batch: execute current batch and retry this surface.
			executeBatch();
			e = VK_RT_GetOrQueueStaticBlas( candidates[ ci ].tri, candidates[ ci ].alphaTest,
				vertCopies, indexCopies, newBuilds, slot );
			if ( e == NULL ) {
				// Static geometry pool reached capacity; stop gracefully without thrashing.
				break;
			}
		} else if ( e == NULL && beforeCount == 0 ) {
			break;
		}
		if ( newBuilds.size() >= PREBUILD_BATCH_CAP ) {
			executeBatch();
		}
	}
	if ( !newBuilds.empty() ) {
		executeBatch();
	}
	vkRT.stagingCursor[ slot ] = 0;
	vkRT.compactPendingCount[ slot ] = 0;

	if ( totalBuilt > 0 ) {
		const double mib = 1.0 / ( 1024.0 * 1024.0 );
		common->Printf( "Vulkan RT: pre-built %d static world BLASes (%d compacted, %d batches, %.2f -> %.2f MiB) in %d msec\n",
			totalBuilt, totalCompacted, totalBatches,
			static_cast<double>( totalUncompactedBytes ) * mib,
			static_cast<double>( totalCompactedBytes ) * mib,
			Sys_Milliseconds() - startMs );
	}
}

void VK_RayTracing_PrintInfo( void ) {
	const double mib = 1.0 / ( 1024.0 * 1024.0 );
	uint64_t passImgBytes = 0, passResBytes = 0;
	VK_RT_GetPassMemoryBytes( passImgBytes, passResBytes );
	const double staticMib = static_cast<double>( vkRT.staticBlasBytes ) * mib;
	const double uncompMib = static_cast<double>( vkRT.staticBlasUncompactedBytes ) * mib;
	const double dynMib = static_cast<double>( vkRT.dynamicBlasBytes ) * mib;
	const double tlasMib = static_cast<double>( vkRT.tlasBytes ) * mib;
	const double passMib = static_cast<double>( passImgBytes + passResBytes + vkRT.auxBufferBytes ) * mib;
	const double poolMib = vkRT.gpuInitialized
		? static_cast<double>( RT_STATIC_VERT_POOL_BYTES + RT_STATIC_INDEX_POOL_BYTES ) * mib : 0.0;

	common->Printf( "Vulkan RT: available=%d requested=%d active=%d status=%s reason=\"%s\"\n",
			VK_RayTracing_IsAvailable() ? 1 : 0,
			r_rayTracing.GetInteger(),
			VK_RayTracing_ActiveMode(),
			r_rayTracingStatus.GetString(),
			vkRTRuntimeFaultLatched.load( std::memory_order_acquire ) ? vkRT.faultReason : vkCtx.rayTracingUnavailableReason );
	if ( vkRT.gpuInitialized ) {
		common->Printf( "Vulkan RT: scene instances=%u materials=%u lights=%u emissiveTris=%u frontEnd=%.2fms prepare=%.2fms accumFrame=%u taau=%d litParticles=%d\n",
				vkRT.lastInstanceCount, vkRT.lastMaterialCount, vkRT.lastLightCount, vkRT.lastEmissiveTriCount,
				vkRT.lastFrontEndMsec, vkRT.lastPrepareMsec, vkRT.accumFrame[ 0 ],
				vkRTSnap.taau, vkRTSnap.litParticles ? 1 : 0 );
		common->Printf( "Vulkan RT: BLAS static=%u (compacted=%u, %.2f/%.2f MiB) dynamic=%u (refit=%u rebuild=%u gpuPack=%u, %.2f MiB) TLAS=%.2f MiB geoPools=%.1f MiB targets=%.2f MiB budget=%d MiB hotVRAM(dv=%d inst=%d mat=%d lgt=%d)\n",
				vkRT.lastStaticBlasCount, vkRT.lastCompactedBlasCount, staticMib, uncompMib,
				vkRT.lastDynamicBlasCount, vkRT.lastDynRefitCount, vkRT.lastDynRebuildCount, vkRT.lastDynGpuPackCount,
				dynMib, tlasMib, poolMib, passMib, r_rtMemoryBudgetMB.GetInteger(),
				vkRT.dynVertBufs[ 0 ].deviceLocal ? 1 : 0,
				vkRT.instanceBufs[ 0 ].deviceLocal ? 1 : 0,
				vkRT.materialBufs[ 0 ].deviceLocal ? 1 : 0,
				vkRT.lightBufs[ 0 ].deviceLocal ? 1 : 0 );
	}
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
