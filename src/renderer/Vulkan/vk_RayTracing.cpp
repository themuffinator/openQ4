// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan Hardware Ray Tracing Core (RT-02):
	- Bindless 2D texture array (generation-tracked, UPDATE_AFTER_BIND)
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
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "volk.h"
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "vk_Image.h"
#include "vk_ExecutorHooks.h"
#include "vk_RayTracing.h"

static_assert( sizeof( vkRTVertex_t ) == 64, "vkRTVertex_t must match GLSL RTVertex" );
static_assert( sizeof( vkRTInstanceDesc_t ) == 64, "vkRTInstanceDesc_t must match GLSL RTInstanceDesc" );
static_assert( sizeof( vkRTMaterial_t ) == 128, "vkRTMaterial_t must match GLSL RTMaterial" );
static_assert( sizeof( vkRTLight_t ) == 128, "vkRTLight_t must match GLSL RTLight" );
static_assert( sizeof( vkRTEmissiveTri_t ) == 64, "vkRTEmissiveTri_t must match GLSL RTEmissiveTri" );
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
static const uint32_t RT_SHADOW_DRAW_RING_BYTES   = 2u * 1024u * 1024u;
static const uint32_t RT_MAX_COMPACT_QUERIES      = 256u;
static const uint32_t RT_MAX_NEW_STATIC_PER_FRAME = 256u;
static const uint32_t RT_MAX_DYNAMIC_BLAS_PER_SLOT = 512u;
static const uint64_t RT_DYNAMIC_BLAS_IDLE_FRAMES = 120ull;

struct vkRTBuffer_t {
	VkBuffer        buffer;
	VmaAllocation   allocation;
	void *          mapped;
	VkDeviceAddress address;
	VkDeviceSize    size;
	bool            hostCoherent;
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

struct vkRTStaticBlasEntry_t {
	vkRTStaticGeoKey_t         key;
	VmaVirtualAllocation       vertAlloc;
	VmaVirtualAllocation       indexAlloc;
	uint32_t                   vertOffsetElem;
	uint32_t                   indexOffsetElem;
	uint32_t                   numVerts;
	uint32_t                   numIndexes;
	bool                       alphaTest;

	VkAccelerationStructureKHR blas;
	vkRTBuffer_t               blasBuf;
	VkDeviceAddress            blasAddress;
	uint64_t                   uncompactedBytes;
	uint64_t                   currentBytes;
	bool                       compacted;
	bool                       compactPending;
	uint32_t                   compactQuerySlot;
	int                        compactFrameSlot;
	int                        pendingBuildIndex;
	uint64_t                   lastUsedFrame;
};

struct vkRTDynamicBlasSlot_t {
	VkAccelerationStructureKHR blas;
	vkRTBuffer_t               blasBuf;
	VkDeviceAddress            blasAddress;
	uint64_t                   entitySurfKey;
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
};

struct vkRTState_t {
	bool                       gpuInitialized;
	bool                       runtimeFaultLatched;
	bool                       fallbackWarned;
	bool                       lastPublishedValid;
	bool                       lastPublishedAvailable;
	int                        lastPublishedStatusCode;
	char                       faultReason[ 128 ];
	uint64_t                   frameCounter;
	int                        activeSlot;
	const viewDef_t *          preparedView;
	bool                       viewReady;
	bool                       cameraChanged;
	idVec3                     prevCamOrigin;
	idMat3                     prevCamAxis;
	float                      prevViewProj[ 16 ];
	bool                       hasPrevViewProj;
	uint32_t                   accumFrame;

	// Descriptors
	VkDescriptorPool           descriptorPool;
	VkDescriptorSetLayout      sceneSetLayout;
	VkDescriptorSet            sceneSets[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   bindlessCapacity;
	uint32_t                   bindlessGenerations[ VK_FRAMES_IN_FLIGHT ][ VK_MAX_IMAGES ];
	VkImageView                lastSkyView[ VK_FRAMES_IN_FLIGHT ];
	VkSampler                  lastSkySampler[ VK_FRAMES_IN_FLIGHT ];
	VkSampler                  fallbackSampler;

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
	vkRTBuffer_t               frameUboBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               tlasInstanceBufs[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               shadowDrawUboBufs[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   shadowDrawCursor[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   shadowDrawFlushedCursor[ VK_FRAMES_IN_FLIGHT ];
	uint32_t                   shadowDrawAlign;
	bool                       preparedInSlot[ VK_FRAMES_IN_FLIGHT ];

	// Reusable AS scratch buffer
	vkRTBuffer_t               scratchBuf;

	// Per-slot TLAS
	VkAccelerationStructureKHR tlas[ VK_FRAMES_IN_FLIGHT ];
	vkRTBuffer_t               tlasBufs[ VK_FRAMES_IN_FLIGHT ];
	VkAccelerationStructureKHR lastBoundTlas[ VK_FRAMES_IN_FLIGHT ];

	// Static BLAS cache & async compaction queries
	std::unordered_map<vkRTStaticGeoKey_t, vkRTStaticBlasEntry_t *, vkRTStaticGeoKeyHash_t> staticBlasMap;
	VkQueryPool                compactQueryPools[ VK_FRAMES_IN_FLIGHT ];
	vkRTStaticBlasEntry_t *    compactPendingEntries[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_COMPACT_QUERIES ];
	uint32_t                   compactPendingCount[ VK_FRAMES_IN_FLIGHT ];

	// Dynamic BLAS pool per frame slot
	vkRTDynamicBlasSlot_t      dynamicBlas[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_DYNAMIC_BLAS_PER_SLOT ];
	uint32_t                   dynamicBlasUsed[ VK_FRAMES_IN_FLIGHT ];

	// Cached material surface classification (glass/water/metal) & reusable per-frame scratch buffers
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

	// Deferred AS destruction queues
	std::vector<vkRTDeferredAS_t> deferredAS[ VK_FRAMES_IN_FLIGHT ];

	// Cached last-view frame params & telemetry
	vkRTFrameParams_t          lastFrameParams;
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
	uint64_t                   staticBlasBytes;
	uint64_t                   staticBlasUncompactedBytes;
	uint64_t                   dynamicBlasBytes;
	uint64_t                   tlasBytes;
};

static vkRTState_t vkRT;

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

static VkDeviceSize AlignUp( VkDeviceSize value, VkDeviceSize alignment ) {
	if ( alignment <= 1 ) return value;
	return ( value + alignment - 1 ) & ~( alignment - 1 );
}

static bool VK_RT_CreateBuffer( vkRTBuffer_t &out, VkDeviceSize size, VkBufferUsageFlags usage,
		bool hostVisible, bool needBDA ) {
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
	if ( vmaCreateBuffer( vkCtx.allocator, &bci, &aci, &out.buffer, &out.allocation, &allocInfo ) != VK_SUCCESS ) {
		memset( &out, 0, sizeof( out ) );
		return false;
	}
	out.size = size;
	out.mapped = hostVisible ? allocInfo.pMappedData : NULL;
	out.hostCoherent = false;
	if ( hostVisible ) {
		VkMemoryPropertyFlags memFlags = 0;
		vmaGetAllocationMemoryProperties( vkCtx.allocator, out.allocation, &memFlags );
		out.hostCoherent = ( memFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ) != 0;
	}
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

static void VK_RT_DeferDestroyAS( int slot, VkAccelerationStructureKHR as, vkRTBuffer_t &buf ) {
	if ( as == VK_NULL_HANDLE && buf.buffer == VK_NULL_HANDLE ) {
		return;
	}
	vkRTDeferredAS_t item = { as, buf.buffer, buf.allocation };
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
	}
	list.clear();
}

static void VK_RT_LatchFault( const char *reason ) {
	if ( !vkRT.runtimeFaultLatched ) {
		vkRT.runtimeFaultLatched = true;
		idStr::Copynz( vkRT.faultReason, reason != NULL ? reason : "runtime RT allocation failure", sizeof( vkRT.faultReason ) );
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
	const bool available = hwReady && !forcedOff && !vkRT.runtimeFaultLatched;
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
	return vkCtx.initialized && vkCtx.rayTracingSupported && !r_rtForceFallback.GetBool() && !vkRT.runtimeFaultLatched;
}

int VK_RayTracing_ActiveMode( void ) {
	const int req = r_rayTracing.GetInteger();
	if ( req <= 0 ) {
		return 0;
	}
	if ( !VK_RayTracing_IsAvailable() ) {
		if ( !vkRT.fallbackWarned ) {
			vkRT.fallbackWarned = true;
			const char *why = r_rtForceFallback.GetBool() ? "r_rtForceFallback 1"
				: ( vkRT.runtimeFaultLatched ? vkRT.faultReason : vkCtx.rayTracingUnavailableReason );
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

	// Descriptor set layout for unified RT Scene Set (Set 0 in compute, Set 7 in hybrid shadow)
	VkDescriptorSetLayoutBinding bindings[ 13 ];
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

	VkDescriptorBindingFlags bindingFlags[ 13 ];
	memset( bindingFlags, 0, sizeof( bindingFlags ) );
	// Note: omit UPDATE_AFTER_BIND_BIT so binding 12 (UNIFORM_BUFFER_DYNAMIC) stays
	// 100% valid per VUID-VkDescriptorSetLayoutCreateInfo-descriptorType-03001.
	// Per-slot sceneSets[slot] are only updated after their frame fence has completed
	// and before any RT command in that frame binds them.
	bindingFlags[ 10 ] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;

	VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {};
	flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
	flagsInfo.bindingCount = 13;
	flagsInfo.pBindingFlags = bindingFlags;

	VkDescriptorSetLayoutCreateInfo dslci = {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.pNext = &flagsInfo;
	dslci.bindingCount = 13;
	dslci.pBindings = bindings;
	if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkRT.sceneSetLayout ) != VK_SUCCESS ) {
		return failInit( "failed to create RT scene descriptor set layout" );
	}

	VkDescriptorPoolSize poolSizes[ 5 ] = {};
	poolSizes[ 0 ] = { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, (uint32_t)VK_FRAMES_IN_FLIGHT };
	poolSizes[ 1 ] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (uint32_t)VK_FRAMES_IN_FLIGHT * 8u };
	poolSizes[ 2 ] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, (uint32_t)VK_FRAMES_IN_FLIGHT };
	poolSizes[ 3 ] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (uint32_t)VK_FRAMES_IN_FLIGHT * ( vkRT.bindlessCapacity + 1u ) };
	poolSizes[ 4 ] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, (uint32_t)VK_FRAMES_IN_FLIGHT };

	VkDescriptorPoolCreateInfo dpci = {};
	dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
	dpci.maxSets = (uint32_t)VK_FRAMES_IN_FLIGHT;
	dpci.poolSizeCount = 5;
	dpci.pPoolSizes = poolSizes;
	if ( vkCreateDescriptorPool( vkCtx.device, &dpci, NULL, &vkRT.descriptorPool ) != VK_SUCCESS ) {
		return failInit( "failed to create RT descriptor pool" );
	}

	VkDescriptorSetLayout layouts[ VK_FRAMES_IN_FLIGHT ];
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; ++i ) {
		layouts[ i ] = vkRT.sceneSetLayout;
	}
	VkDescriptorSetAllocateInfo dsai = {};
	dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
	dsai.descriptorPool = vkRT.descriptorPool;
	dsai.descriptorSetCount = (uint32_t)VK_FRAMES_IN_FLIGHT;
	dsai.pSetLayouts = layouts;
	if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, vkRT.sceneSets ) != VK_SUCCESS ) {
		return failInit( "failed to allocate RT scene descriptor sets" );
	}

	// Persistent static vertex & index pools (device-local + BDA + AS input + SSBO)
	const VkBufferUsageFlags staticGeoUsage =
		VK_BUFFER_USAGE_TRANSFER_DST_BIT
		| VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
		| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
	if ( !VK_RT_CreateBuffer( vkRT.staticVertPool, RT_STATIC_VERT_POOL_BYTES, staticGeoUsage, false, true )
			|| !VK_RT_CreateBuffer( vkRT.staticIndexPool, RT_STATIC_INDEX_POOL_BYTES, staticGeoUsage, false, true ) ) {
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

	// Reusable AS build scratch buffer
	if ( !VK_RT_CreateBuffer( vkRT.scratchBuf, RT_SCRATCH_BUFFER_BYTES,
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, true ) ) {
		return failInit( "failed to allocate RT scratch buffer" );
	}

	vkRT.shadowDrawAlign = static_cast<uint32_t>( AlignUp( sizeof( vkRTShadowDrawBlock_t ),
		Max( (VkDeviceSize)64, vkCtx.deviceProperties.limits.minUniformBufferOffsetAlignment ) ) );

	// Per-frame-slot rings & tables
	const VkBufferUsageFlags dynGeoUsage =
		VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
		| VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
	for ( int slot = 0; slot < VK_FRAMES_IN_FLIGHT; ++slot ) {
		if ( !VK_RT_CreateBuffer( vkRT.stagingRings[ slot ], RT_STAGING_RING_BYTES, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.dynVertBufs[ slot ], RT_DYNAMIC_VERT_POOL_BYTES, dynGeoUsage, true, true )
				|| !VK_RT_CreateBuffer( vkRT.dynIndexBufs[ slot ], RT_DYNAMIC_INDEX_POOL_BYTES, dynGeoUsage, true, true )
				|| !VK_RT_CreateBuffer( vkRT.instanceBufs[ slot ], RT_MAX_INSTANCES * sizeof( vkRTInstanceDesc_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.materialBufs[ slot ], RT_MAX_MATERIALS * sizeof( vkRTMaterial_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.lightBufs[ slot ], RT_MAX_LIGHTS * sizeof( vkRTLight_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.emissiveBufs[ slot ], RT_MAX_EMISSIVE_TRIS * sizeof( vkRTEmissiveTri_t ), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.frameUboBufs[ slot ], sizeof( vkRTFrameParams_t ), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, false )
				|| !VK_RT_CreateBuffer( vkRT.tlasInstanceBufs[ slot ], RT_MAX_INSTANCES * sizeof( VkAccelerationStructureInstanceKHR ),
					VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true, true )
				|| !VK_RT_CreateBuffer( vkRT.shadowDrawUboBufs[ slot ], RT_SHADOW_DRAW_RING_BYTES, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, false ) ) {
			return failInit( "failed to allocate per-frame RT buffers" );
		}

		VkQueryPoolCreateInfo qpci = {};
		qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
		qpci.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
		qpci.queryCount = RT_MAX_COMPACT_QUERIES;
		if ( vkCreateQueryPool( vkCtx.device, &qpci, NULL, &vkRT.compactQueryPools[ slot ] ) != VK_SUCCESS ) {
			return failInit( "failed to create RT compaction query pool" );
		}

		// Write static buffer bindings once per slot (bindings 1..9 & 12)
		VkDescriptorBufferInfo bufInfos[ 10 ] = {};
		bufInfos[ 0 ] = { vkRT.staticVertPool.buffer, 0, vkRT.staticVertPool.size };
		bufInfos[ 1 ] = { vkRT.staticIndexPool.buffer, 0, vkRT.staticIndexPool.size };
		bufInfos[ 2 ] = { vkRT.dynVertBufs[ slot ].buffer, 0, vkRT.dynVertBufs[ slot ].size };
		bufInfos[ 3 ] = { vkRT.dynIndexBufs[ slot ].buffer, 0, vkRT.dynIndexBufs[ slot ].size };
		bufInfos[ 4 ] = { vkRT.instanceBufs[ slot ].buffer, 0, vkRT.instanceBufs[ slot ].size };
		bufInfos[ 5 ] = { vkRT.materialBufs[ slot ].buffer, 0, vkRT.materialBufs[ slot ].size };
		bufInfos[ 6 ] = { vkRT.lightBufs[ slot ].buffer, 0, vkRT.lightBufs[ slot ].size };
		bufInfos[ 7 ] = { vkRT.emissiveBufs[ slot ].buffer, 0, vkRT.emissiveBufs[ slot ].size };
		bufInfos[ 8 ] = { vkRT.frameUboBufs[ slot ].buffer, 0, sizeof( vkRTFrameParams_t ) };
		bufInfos[ 9 ] = { vkRT.shadowDrawUboBufs[ slot ].buffer, 0, sizeof( vkRTShadowDrawBlock_t ) };

		VkWriteDescriptorSet writes[ 10 ];
		memset( writes, 0, sizeof( writes ) );
		for ( int i = 0; i < 8; ++i ) {
			writes[ i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[ i ].dstSet = vkRT.sceneSets[ slot ];
			writes[ i ].dstBinding = (uint32_t)( i + 1 );
			writes[ i ].descriptorCount = 1;
			writes[ i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[ i ].pBufferInfo = &bufInfos[ i ];
		}
		writes[ 8 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ 8 ].dstSet = vkRT.sceneSets[ slot ];
		writes[ 8 ].dstBinding = 9;
		writes[ 8 ].descriptorCount = 1;
		writes[ 8 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		writes[ 8 ].pBufferInfo = &bufInfos[ 8 ];

		writes[ 9 ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ 9 ].dstSet = vkRT.sceneSets[ slot ];
		writes[ 9 ].dstBinding = 12;
		writes[ 9 ].descriptorCount = 1;
		writes[ 9 ].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		writes[ 9 ].pBufferInfo = &bufInfos[ 9 ];

		vkUpdateDescriptorSets( vkCtx.device, 10, writes, 0, NULL );
	}

	vkRT.gpuInitialized = true;
	VK_RT_InitPasses();
	common->Printf( "Vulkan RT: initialized GPU subsystem (bindless=%u, staticPool=%uMiB, budget=%dMiB)\n",
			vkRT.bindlessCapacity,
			( RT_STATIC_VERT_POOL_BYTES + RT_STATIC_INDEX_POOL_BYTES ) / ( 1024u * 1024u ),
			r_rtMemoryBudgetMB.GetInteger() );
	return true;
}

void VK_RayTracing_Init( void ) {
	// Value-initialize cleanly (never memset vkRT: it holds std::unordered_map / std::vector!)
	vkRT = vkRTState_t{};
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
		VK_RT_DestroyBuffer( vkRT.frameUboBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.tlasInstanceBufs[ s ] );
		VK_RT_DestroyBuffer( vkRT.shadowDrawUboBufs[ s ] );
		vkRT.sceneSets[ s ] = VK_NULL_HANDLE;
	}

	VK_RT_DestroyBuffer( vkRT.scratchBuf );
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
	vkRT.preparedView = NULL;
	vkRT.viewReady = false;
	vkRT.hasPrevViewProj = false;
	vkRT.accumFrame = 0;
	vkRT.tlasBytes = 0;
	vkRT.dynamicBlasBytes = 0;
	memset( vkRT.lastBoundTlas, 0, sizeof( vkRT.lastBoundTlas ) );
}

void VK_RayTracing_Shutdown( void ) {
	if ( vkCtx.device != VK_NULL_HANDLE && vkRT.gpuInitialized ) {
		vkDeviceWaitIdle( vkCtx.device );
	}
	VK_RT_DestroyGpuResources();
	vkRT.runtimeFaultLatched = false;
	vkRT.fallbackWarned = false;
	vkRT.materialClassCache.clear();
	vkRT.scratchMatDedupTable.clear();
	vkRT.scratchMatDedupGen = 0u;
	VK_RayTracing_PublishAvailabilityCVars();
}

void VK_RayTracing_OnWorldChanged( void ) {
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
		vkRT.dynamicBlasUsed[ s ] = 0;
	}
	vkRT.dynamicBlasBytes = 0;
	vkRT.lastDynamicBlasCount = 0;
	vkRT.materialClassCache.clear();
	memset( vkRT.bindlessGenerations, 0, sizeof( vkRT.bindlessGenerations ) );
	memset( vkRT.lastSkyView, 0, sizeof( vkRT.lastSkyView ) );
	memset( vkRT.lastSkySampler, 0, sizeof( vkRT.lastSkySampler ) );
	vkRT.hasPrevViewProj = false;
	vkRT.accumFrame = 0;
	VK_RT_ResetPassHistory();
}

void VK_RayTracing_ResetAccumulation( void ) {
	vkRT.accumFrame = 0;
	vkRT.hasPrevViewProj = false;
	VK_RT_ResetPassHistory();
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
	vkRT.activeSlot = slot;
	vkRT.preparedView = NULL;
	vkRT.viewReady = false;
	vkRT.portalSkyDrawnThisFrame = false;
	VK_RayTracing_PublishAvailabilityCVars();

	// Keep r_rayTracing 0 completely zero-cost
	if ( r_rayTracing.GetInteger() <= 0 ) {
		vkRT.fallbackWarned = false;
		return;
	}
	if ( !vkRT.gpuInitialized ) {
		return;
	}
	VK_RT_FlushDeferredAS( slot );
	// Reclaim idle dynamic BLAS slots (e.g. after map-load bursts or combat spikes)
	for ( uint32_t d = vkRT.dynamicBlasUsed[ slot ]; d < RT_MAX_DYNAMIC_BLAS_PER_SLOT; ++d ) {
		auto &db = vkRT.dynamicBlas[ slot ][ d ];
		if ( db.blas != VK_NULL_HANDLE && vkRT.frameCounter > db.lastUsedFrame + RT_DYNAMIC_BLAS_IDLE_FRAMES ) {
			if ( vkRT.dynamicBlasBytes >= db.blasBuf.size ) {
				vkRT.dynamicBlasBytes -= db.blasBuf.size;
			}
			if ( vkDestroyAccelerationStructureKHR != NULL && vkCtx.device != VK_NULL_HANDLE ) {
				vkDestroyAccelerationStructureKHR( vkCtx.device, db.blas, NULL );
			}
			VK_RT_DestroyBuffer( db.blasBuf );
			memset( &db, 0, sizeof( db ) );
		}
	}
	vkRT.stagingCursor[ slot ] = 0;
	vkRT.dynVertCursor[ slot ] = 0;
	vkRT.dynIndexCursor[ slot ] = 0;
	vkRT.shadowDrawCursor[ slot ] = 0;
	vkRT.shadowDrawFlushedCursor[ slot ] = 0;
	vkRT.preparedInSlot[ slot ] = false;
	vkRT.dynamicBlasUsed[ slot ] = 0;
	vkRT.frameCounter++;
}

static void VK_RT_EnforceMemoryBudget( int slot ) {
	const uint64_t budgetBytes = static_cast<uint64_t>( Max( 32, r_rtMemoryBudgetMB.GetInteger() ) ) << 20;
	uint64_t passImgBytes = 0, passResBytes = 0;
	VK_RT_GetPassMemoryBytes( passImgBytes, passResBytes );
	const uint64_t totalUsed = vkRT.staticBlasBytes + vkRT.dynamicBlasBytes + vkRT.tlasBytes
		+ RT_STATIC_VERT_POOL_BYTES + RT_STATIC_INDEX_POOL_BYTES + passImgBytes + passResBytes;
	if ( totalUsed <= budgetBytes || vkRT.staticBlasMap.size() < 32 ) {
		return;
	}
	std::vector<vkRTStaticBlasEntry_t *> candidates;
	candidates.reserve( vkRT.staticBlasMap.size() );
	for ( auto &kv : vkRT.staticBlasMap ) {
		vkRTStaticBlasEntry_t *e = kv.second;
		if ( e != NULL && !e->compactPending && vkRT.frameCounter > e->lastUsedFrame + 4 ) {
			candidates.push_back( e );
		}
	}
	std::sort( candidates.begin(), candidates.end(), []( const vkRTStaticBlasEntry_t *a, const vkRTStaticBlasEntry_t *b ) {
		return a->lastUsedFrame < b->lastUsedFrame;
	} );
	uint64_t reclaimed = 0;
	const uint64_t targetReclaim = totalUsed - ( budgetBytes * 7 / 8 );
	for ( vkRTStaticBlasEntry_t *e : candidates ) {
		if ( reclaimed >= targetReclaim ) break;
		vkRT.staticBlasMap.erase( e->key );
		if ( e->vertAlloc != VK_NULL_HANDLE ) vmaVirtualFree( vkRT.staticVertBlock, e->vertAlloc );
		if ( e->indexAlloc != VK_NULL_HANDLE ) vmaVirtualFree( vkRT.staticIndexBlock, e->indexAlloc );
		vkRT.staticBlasBytes -= e->currentBytes;
		vkRT.staticBlasUncompactedBytes -= e->uncompactedBytes;
		if ( e->compacted && vkRT.lastCompactedBlasCount > 0 ) vkRT.lastCompactedBlasCount--;
		reclaimed += e->currentBytes;
		VK_RT_DeferDestroyAS( slot, e->blas, e->blasBuf );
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
	if ( vkRT.bindlessGenerations[ slot ][ texnum ] != entry->generation ) {
		VkDescriptorImageInfo imgInfo = {};
		imgInfo.sampler = entry->sampler != VK_NULL_HANDLE ? entry->sampler : vkRT.fallbackSampler;
		imgInfo.imageView = entry->view;
		imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		vkRT.scratchBindlessSlots.push_back( texnum );
		vkRT.scratchBindlessInfos.push_back( imgInfo );
		vkRT.bindlessGenerations[ slot ][ texnum ] = entry->generation;
	}
	return texnum;
}

static void VK_RT_FlushBindlessUpdates( int slot ) {
	const size_t count = vkRT.scratchBindlessInfos.size();
	if ( count == 0 ) {
		return;
	}
	vkRT.scratchBindlessWrites.resize( count );
	for ( size_t i = 0; i < count; ++i ) {
		VkWriteDescriptorSet &w = vkRT.scratchBindlessWrites[ i ];
		memset( &w, 0, sizeof( w ) );
		w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		w.dstSet = vkRT.sceneSets[ slot ];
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

static void VK_RT_UpdateSkyCubeDescriptor( idImage *skyImg ) {
	const int slot = ( vkRT.activeSlot >= 0 && vkRT.activeSlot < VK_FRAMES_IN_FLIGHT ) ? vkRT.activeSlot : 0;
	vkImageEntry_t *entry = NULL;
	if ( skyImg != NULL && skyImg->IsLoaded() ) {
		vkImageEntry_t *e = VK_Image_GetEntry( skyImg->GetDeviceHandle() );
		if ( e != NULL && e->inUse && e->isCube && e->view != VK_NULL_HANDLE ) {
			entry = e;
			if ( e->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) {
				VK_Exec_TransitionImageForSampling( skyImg );
			}
		}
	}
	if ( entry == NULL && globalImages->ambientNormalMap != NULL ) {
		// Guaranteed valid cube image fallback so descriptor binding 11 is always valid
		vkImageEntry_t *e = VK_Image_GetEntry( globalImages->ambientNormalMap->GetDeviceHandle() );
		if ( e != NULL && e->inUse && e->isCube && e->view != VK_NULL_HANDLE ) {
			entry = e;
		}
	}
	if ( entry == NULL ) {
		return;
	}
	VkSampler samp = entry->sampler != VK_NULL_HANDLE ? entry->sampler : vkRT.fallbackSampler;
	if ( entry->view == vkRT.lastSkyView[ slot ] && samp == vkRT.lastSkySampler[ slot ] ) {
		return;
	}
	VkDescriptorImageInfo info = {};
	info.sampler = samp;
	info.imageView = entry->view;
	info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	VkWriteDescriptorSet write = {};
	write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	write.dstSet = vkRT.sceneSets[ slot ];
	write.dstBinding = 11;
	write.descriptorCount = 1;
	write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	write.pImageInfo = &info;
	vkUpdateDescriptorSets( vkCtx.device, 1, &write, 0, NULL );
	vkRT.lastSkyView[ slot ] = entry->view;
	vkRT.lastSkySampler[ slot ] = samp;
}

// Pack idDrawVert into 64-byte RTVertex (with optional previous positions)
static void VK_RT_PackVertices( vkRTVertex_t *dst, const idDrawVert *src, int count, const idVec3 *prevPos ) {
	for ( int i = 0; i < count; ++i ) {
		const idDrawVert &v = src[ i ];
		vkRTVertex_t &o = dst[ i ];
		o.posU[ 0 ] = v.xyz.x;
		o.posU[ 1 ] = v.xyz.y;
		o.posU[ 2 ] = v.xyz.z;
		o.posU[ 3 ] = v.st.x;
		o.normV[ 0 ] = v.normal.x;
		o.normV[ 1 ] = v.normal.y;
		o.normV[ 2 ] = v.normal.z;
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

// Evaluate texture matrix from stage (mirrors R_GetShaderTextureMatrix)
static void VK_RT_EvalTexMatrix( const shaderStage_t *stage, const float *regs, float outS[ 4 ], float outT[ 4 ] ) {
	outS[ 0 ] = 1.0f; outS[ 1 ] = 0.0f; outS[ 2 ] = 0.0f; outS[ 3 ] = 0.0f;
	outT[ 0 ] = 0.0f; outT[ 1 ] = 1.0f; outT[ 2 ] = 0.0f; outT[ 3 ] = 0.0f;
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
	if ( vkRT.materialClassCache.size() < 8192 ) {
		vkRT.materialClassCache[ material ] = cls;
	}
	return cls;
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
	const bool nameGlass = ( matCls & RT_CLASS_GLASS ) != 0u;
	const bool nameWater = ( matCls & RT_CLASS_WATER ) != 0u;
	const bool nameMetal = ( matCls & RT_CLASS_METAL ) != 0u;

	if ( material->Coverage() == MC_TRANSLUCENT || nameGlass || nameWater ) {
		outTranslucent = true;
		matFlags |= RT_MAT_TRANSLUCENT;
	}
	if ( nameGlass ) {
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
		// Classic (non-PBR) stock metal textures author full diffuse albedo;
		// cap derived metallic so (1 - metallic) does not crush lit walls
		// by 1.5-2 EV in Path Traced mode (RT-07). Authored PBR keeps its own.
		outMat.emissiveColor[ 3 ] = 0.24f;
		matFlags |= RT_MAT_REFLECTIVE;
	}

	// Authored PBR material path (preserves exact authored maps & scalars)
	if ( material->HasPBR() ) {
		const pbrMaterialInfo_t &pbr = material->GetPBRInfo();
		matFlags |= RT_MAT_PBR;
		if ( pbr.normalFormat == PBR_NORMAL_TANGENT_XYZ ) matFlags |= RT_MAT_NORMAL_XYZ;
		else if ( pbr.normalFormat == PBR_NORMAL_TANGENT_RG ) matFlags |= RT_MAT_NORMAL_RG;

		if ( pbr.albedo.present && pbr.albedo.image != NULL ) {
			outMat.texIndices[ 0 ] = VK_RT_RegisterBindlessImage( pbr.albedo.image );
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

	// Stock Quake 4 multi-stage translation
	bool hasDiffuseStage = ( outMat.texIndices[ 0 ] != RT_TEX_INVALID );
	bool hasBumpStage = ( outMat.texIndices[ 1 ] != RT_TEX_INVALID );
	bool hasSpecStage = ( outMat.texIndices[ 2 ] != RT_TEX_INVALID );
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

		idImage *stageImg = st->texture.image;
		if ( st->texture.cinematic != NULL && stageImg == NULL ) {
			stageImg = globalImages->cinematicImage;
		}

		if ( st->lighting == SL_DIFFUSE && !hasDiffuseStage ) {
			outMat.texIndices[ 0 ] = VK_RT_RegisterBindlessImage( stageImg, true );
			outMat.diffuseColor[ 0 ] = col[ 0 ];
			outMat.diffuseColor[ 1 ] = col[ 1 ];
			outMat.diffuseColor[ 2 ] = col[ 2 ];
			VK_RT_EvalTexMatrix( st, regs, outMat.uvMatrixS, outMat.uvMatrixT );
			if ( st->hasAlphaTest ) {
				outMat.diffuseColor[ 3 ] = ( regs != NULL ) ? idMath::ClampFloat( 0.01f, 0.99f, regs[ st->alphaTestRegister ] ) : 0.5f;
				outAlphaTest = true;
				matFlags |= RT_MAT_ALPHA_TEST;
			}
			hasDiffuseStage = true;
		} else if ( st->lighting == SL_BUMP && !hasBumpStage ) {
			outMat.texIndices[ 1 ] = VK_RT_RegisterBindlessImage( stageImg );
			VK_RT_EvalTexMatrix( st, regs, outMat.bumpUvS, outMat.bumpUvT );
			hasBumpStage = true;
		} else if ( st->lighting == SL_SPECULAR && !hasSpecStage ) {
			outMat.texIndices[ 2 ] = VK_RT_RegisterBindlessImage( stageImg );
			outMat.specularColor[ 0 ] = col[ 0 ];
			outMat.specularColor[ 1 ] = col[ 1 ];
			outMat.specularColor[ 2 ] = col[ 2 ];
			const float specLum = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
			if ( !nameGlass && !nameWater ) {
				if ( nameMetal ) {
					outMat.specularColor[ 3 ] = idMath::ClampFloat( 0.16f, 0.65f, 0.58f - specLum * 0.35f );
					outMat.emissiveColor[ 3 ] = idMath::ClampFloat( 0.12f, 0.30f, 0.12f + specLum * 0.18f );
				} else {
					outMat.specularColor[ 3 ] = idMath::ClampFloat( 0.24f, 0.88f, 0.82f - specLum * 0.38f );
				}
				if ( ( 1.0f - outMat.specularColor[ 3 ] ) >= 0.25f || outMat.emissiveColor[ 3 ] >= 0.25f ) {
					matFlags |= RT_MAT_REFLECTIVE;
				}
			}
			hasSpecStage = true;
		} else if ( st->lighting == SL_AMBIENT ) {
			const int srcB = st->drawStateBits & GLS_SRCBLEND_BITS;
			const int dstB = st->drawStateBits & GLS_DSTBLEND_BITS;
			const bool isAdditive = ( dstB == GLS_DSTBLEND_ONE )
				&& ( srcB == GLS_SRCBLEND_ONE || srcB == GLS_SRCBLEND_SRC_ALPHA );
			const bool isOpaqueUnlit = ( srcB == GLS_SRCBLEND_ONE && dstB == GLS_DSTBLEND_ZERO );
			if ( st->hasAlphaTest && !outAlphaTest ) {
				outMat.diffuseColor[ 3 ] = ( regs != NULL ) ? idMath::ClampFloat( 0.01f, 0.99f, regs[ st->alphaTestRegister ] ) : 0.5f;
				outAlphaTest = true;
				matFlags |= RT_MAT_ALPHA_TEST;
				if ( !hasDiffuseStage && stageImg != NULL ) {
					outMat.texIndices[ 0 ] = VK_RT_RegisterBindlessImage( stageImg, true );
					VK_RT_EvalTexMatrix( st, regs, outMat.uvMatrixS, outMat.uvMatrixT );
				}
			}
			// A `maskcolor` stage writes only destination alpha, and its makealpha()
			// image has white RGB; ambient stages precede the diffuse stage, so it
			// would otherwise pass as an unlit emitter (RT-07).
			const bool writesColor = ( st->drawStateBits & GLS_COLORMASK ) == 0;
			if ( writesColor
					&& ( isAdditive || isSurfaceGui || ( isOpaqueUnlit && !hasDiffuseStage ) || st->texture.cinematic != NULL ) ) {
				const float eLum = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
				if ( eLum > 0.02f || isSurfaceGui ) {
					outMat.texIndices[ 3 ] = VK_RT_RegisterBindlessImage( stageImg, true );
					// Convert sRGB stage color to linear radiance
					outMat.emissiveColor[ 0 ] = powf( Max( col[ 0 ], 0.0f ), 2.2f );
					outMat.emissiveColor[ 1 ] = powf( Max( col[ 1 ], 0.0f ), 2.2f );
					outMat.emissiveColor[ 2 ] = powf( Max( col[ 2 ], 0.0f ), 2.2f );
					if ( isSurfaceGui && eLum <= 0.02f ) {
						outMat.emissiveColor[ 0 ] = outMat.emissiveColor[ 1 ] = outMat.emissiveColor[ 2 ] = 0.85f;
					}
					if ( !hasDiffuseStage ) {
						outMat.texIndices[ 0 ] = outMat.texIndices[ 3 ];
						outMat.diffuseColor[ 0 ] = outMat.diffuseColor[ 1 ] = outMat.diffuseColor[ 2 ] = 0.05f;
					}
					outEmissive = true;
					matFlags |= RT_MAT_EMISSIVE;
				}
			}
		}
	}

	// Preserve packed matFlags in uvMatrixS[3]
	outMat.uvMatrixS[ 3 ] = BitsToFloat( matFlags );
}

static vkRTStaticBlasEntry_t *VK_RT_GetOrQueueStaticBlas( const srfTriangles_t *tri, bool alphaTest,
		std::vector<VkBufferCopy> &vertCopies, std::vector<VkBufferCopy> &indexCopies,
		std::vector<vkRTStaticBlasEntry_t *> &newBuilds, int slot ) {
	vkRTStaticGeoKey_t key;
	key.ptr = reinterpret_cast<uint64_t>( tri );
	key.cacheSerial = ( tri->ambientCache != NULL ) ? static_cast<uint64_t>( tri->ambientCache->serial ) : 0ull;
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
		return NULL;
	}
	vaci.size = indexBytes;
	vaci.alignment = sizeof( uint32_t );
	if ( vmaVirtualAllocate( vkRT.staticIndexBlock, &vaci, &indexAlloc, &indexPoolOffset ) != VK_SUCCESS ) {
		vmaVirtualFree( vkRT.staticVertBlock, vertAlloc );
		return NULL;
	}

	// Stage packed RTVertex + uint32 indices into per-slot staging ring
	byte *stagingBase = static_cast<byte *>( vkRT.stagingRings[ slot ].mapped );
	const VkDeviceSize vStageOff = AlignUp( vkRT.stagingCursor[ slot ], 64 );
	VK_RT_PackVertices( reinterpret_cast<vkRTVertex_t *>( stagingBase + vStageOff ), srcVerts, tri->numVerts, NULL );
	const VkDeviceSize iStageOff = AlignUp( vStageOff + vertBytes, 64 );
	uint32_t *dstIdx = reinterpret_cast<uint32_t *>( stagingBase + iStageOff );
	for ( int i = 0; i < tri->numIndexes; ++i ) {
		dstIdx[ i ] = static_cast<uint32_t>( srcIndices[ i ] );
	}
	vkRT.stagingCursor[ slot ] = static_cast<uint32_t>( AlignUp( iStageOff + indexBytes, 64 ) );

	VkBufferCopy vc = { vStageOff, vertPoolOffset, vertBytes };
	VkBufferCopy ic = { iStageOff, indexPoolOffset, indexBytes };
	vertCopies.push_back( vc );
	indexCopies.push_back( ic );

	vkRTStaticBlasEntry_t *entry = new vkRTStaticBlasEntry_t();
	memset( entry, 0, sizeof( *entry ) );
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

static bool VK_RT_BuildDynamicBlas( VkCommandBuffer cmd, int slot, uint32_t dynIdx,
		const srfTriangles_t *tri, bool alphaTest, uint64_t entitySurfKey,
		uint32_t &outVertOffsetElem, uint32_t &outIndexOffsetElem,
		VkDeviceAddress &outBlasAddress, VkDeviceSize &scratchCursor ) {
	if ( dynIdx >= RT_MAX_DYNAMIC_BLAS_PER_SLOT ) {
		return false;
	}
	const idDrawVert *srcVerts = VK_RT_GetTriVerts( tri );
	const glIndex_t *srcIndices = VK_RT_GetTriIndexes( tri );
	if ( srcVerts == NULL || srcIndices == NULL || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
		return false;
	}
	const uint32_t vertBytes = static_cast<uint32_t>( tri->numVerts ) * sizeof( vkRTVertex_t );
	const uint32_t indexBytes = static_cast<uint32_t>( tri->numIndexes ) * sizeof( uint32_t );
	const uint32_t vOff = static_cast<uint32_t>( AlignUp( vkRT.dynVertCursor[ slot ], sizeof( vkRTVertex_t ) ) );
	const uint32_t iOff = static_cast<uint32_t>( AlignUp( vkRT.dynIndexCursor[ slot ], sizeof( uint32_t ) ) );
	if ( vOff + vertBytes > RT_DYNAMIC_VERT_POOL_BYTES || iOff + indexBytes > RT_DYNAMIC_INDEX_POOL_BYTES ) {
		return false;
	}

	VK_RT_PackVertices( reinterpret_cast<vkRTVertex_t *>( static_cast<byte *>( vkRT.dynVertBufs[ slot ].mapped ) + vOff ),
			srcVerts, tri->numVerts, NULL );

	uint32_t *dstIdx = reinterpret_cast<uint32_t *>( static_cast<byte *>( vkRT.dynIndexBufs[ slot ].mapped ) + iOff );
	for ( int i = 0; i < tri->numIndexes; ++i ) {
		dstIdx[ i ] = static_cast<uint32_t>( srcIndices[ i ] );
	}
	vkRT.dynVertCursor[ slot ] = vOff + vertBytes;
	vkRT.dynIndexCursor[ slot ] = iOff + indexBytes;

	const uint32_t primCount = static_cast<uint32_t>( tri->numIndexes / 3 );
	VkAccelerationStructureGeometryKHR geom = {};
	geom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
	geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
	geom.flags = alphaTest ? 0u : VK_GEOMETRY_OPAQUE_BIT_KHR;
	geom.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
	geom.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
	geom.geometry.triangles.vertexData.deviceAddress = vkRT.dynVertBufs[ slot ].address + vOff;
	geom.geometry.triangles.vertexStride = sizeof( vkRTVertex_t );
	geom.geometry.triangles.maxVertex = static_cast<uint32_t>( tri->numVerts - 1 );
	geom.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
	geom.geometry.triangles.indexData.deviceAddress = vkRT.dynIndexBufs[ slot ].address + iOff;

	vkRTDynamicBlasSlot_t &db = vkRT.dynamicBlas[ slot ][ dynIdx ];
	const uint32_t numVertsU = static_cast<uint32_t>( tri->numVerts );
	const bool canUpdate = db.valid && db.blas != VK_NULL_HANDLE
		&& db.entitySurfKey == entitySurfKey
		&& db.maxPrimitives == primCount && db.maxVerts == numVertsU && db.alphaTest == alphaTest;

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
	scratchCursor = AlignUp( scratchCursor, vkCtx.rtMinScratchAlignment );
	if ( scratchCursor + scratchNeed > vkRT.scratchBuf.size ) {
		// Barrier so scratch can safely wrap from 0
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
		scratchCursor = 0;
		if ( scratchNeed > vkRT.scratchBuf.size ) {
			return false;
		}
	}

	if ( !canUpdate ) {
		if ( db.blas != VK_NULL_HANDLE ) {
			vkRT.dynamicBlasBytes -= db.blasBuf.size;
			VK_RT_DeferDestroyAS( slot, db.blas, db.blasBuf );
			db.blas = VK_NULL_HANDLE;
		}
		if ( !VK_RT_CreateBuffer( db.blasBuf, sizes.accelerationStructureSize,
				VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
			db.valid = false;
			return false;
		}
		VkAccelerationStructureCreateInfoKHR asci = {};
		asci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
		asci.buffer = db.blasBuf.buffer;
		asci.size = sizes.accelerationStructureSize;
		asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
		if ( vkCreateAccelerationStructureKHR( vkCtx.device, &asci, NULL, &db.blas ) != VK_SUCCESS ) {
			VK_RT_DestroyBuffer( db.blasBuf );
			db.valid = false;
			return false;
		}
		VkAccelerationStructureDeviceAddressInfoKHR dai = {};
		dai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
		dai.accelerationStructure = db.blas;
		db.blasAddress = vkGetAccelerationStructureDeviceAddressKHR( vkCtx.device, &dai );
		db.entitySurfKey = entitySurfKey;
		db.updateScratchSize = sizes.updateScratchSize;
		db.maxPrimitives = primCount;
		db.maxVerts = numVertsU;
		db.alphaTest = alphaTest;
		db.valid = true;
		vkRT.dynamicBlasBytes += db.blasBuf.size;
	}

	bgi.srcAccelerationStructure = canUpdate ? db.blas : VK_NULL_HANDLE;
	bgi.dstAccelerationStructure = db.blas;
	bgi.scratchData.deviceAddress = vkRT.scratchBuf.address + scratchCursor;
	scratchCursor += scratchNeed;

	VkAccelerationStructureBuildRangeInfoKHR range = {};
	range.primitiveCount = primCount;
	const VkAccelerationStructureBuildRangeInfoKHR *pRange = &range;
	vkCmdBuildAccelerationStructuresKHR( cmd, 1, &bgi, &pRange );

	db.lastUsedFrame = vkRT.frameCounter;
	outVertOffsetElem = vOff / sizeof( vkRTVertex_t );
	outIndexOffsetElem = iOff / sizeof( uint32_t );
	outBlasAddress = db.blasAddress;
	return true;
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

	const float lightScale = Max( 0.0f, r_lightScale.GetFloat() );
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
		const float effScale = ambient ? ( lightScale * ambientResponse ) : ( lightScale * 0.90f );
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
		if ( noShadows || !r_shadows.GetBool() ) lflags |= RT_LIGHT_NO_SHADOWS;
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

		idPlane stageProj[ 4 ];
		for ( int p = 0; p < 4; ++p ) stageProj[ p ] = lightProject[ p ];
		if ( st->texture.hasMatrix && regs != NULL ) {
			float tm[ 16 ];
			RB_GetShaderTextureMatrix( regs, &st->texture, tm );
			idPlane sP = stageProj[ 0 ], tP = stageProj[ 1 ], qP = stageProj[ 2 ];
			for ( int c = 0; c < 4; ++c ) {
				stageProj[ 0 ][ c ] = tm[ 0 ] * sP[ c ] + tm[ 4 ] * tP[ c ] + tm[ 12 ] * qP[ c ];
				stageProj[ 1 ][ c ] = tm[ 1 ] * sP[ c ] + tm[ 5 ] * tP[ c ] + tm[ 13 ] * qP[ c ];
			}
		}
		for ( int c = 0; c < 4; ++c ) {
			lr.lightProj0[ c ] = stageProj[ 0 ][ c ];
			lr.lightProj1[ c ] = stageProj[ 1 ][ c ];
			lr.lightProj2[ c ] = stageProj[ 2 ][ c ];
			lr.lightProj3[ c ] = stageProj[ 3 ][ c ];
		}
		outLights.push_back( lr );
	}
}

bool VK_RayTracing_PrepareView( const viewDef_t *viewDef ) {
	vkRT.preparedView = NULL;
	vkRT.viewReady = false;
	if ( viewDef == NULL || viewDef->viewEntitys == NULL ) {
		return false;
	}
	const int mode = VK_RayTracing_ActiveMode();
	if ( mode <= 0 ) {
		return false;
	}
	// Skip subviews (portal-sky backdrops, mirrors, security cameras) and
	// stereoscopic / VR eye views (which share one frame slot across both eyes
	// and use asymmetric frustums) so both eyes stay visually consistent.
	if ( viewDef->isSubview || ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0
			|| viewDef->renderView.asymmetricFov
			|| tr.desktopStereoLayout != 0 ) {
		return false;
	}
	if ( !VK_RT_EnsureGpuInitialized() ) {
		return false;
	}

	const auto prepStart = std::chrono::steady_clock::now();
	const int slot = VK_Exec_ActiveFrameSlot();
	if ( vkRT.preparedInSlot[ slot ] ) {
		// A prior view in this open command buffer already owns slot's RT
		// scene buffers/TLAS/descriptor set; fall back to raster cleanly.
		return false;
	}
	vkRT.activeSlot = slot;
	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return false;
	}
	vkRT.preparedInSlot[ slot ] = true;

	// Process any completed async BLAS compactions from the previous cycle of this slot
	VK_RT_ProcessPendingCompactions( cmd, slot );
	VK_RT_EnforceMemoryBudget( slot );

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

	for ( const viewLight_t *vl = viewDef->viewLights; vl != NULL; vl = vl->next ) {
		if ( vl->lightShader == NULL ) continue;
		const bool isAmbient = vl->lightShader->IsAmbientLight();
		// A viewLight with no visible interactions in this view is occluded/culled
		// for primary surfaces; keep it tagged offscreen for bounces/reflections only.
		const bool hasVisibleInteractions = ( vl->localInteractions != NULL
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

	const uint32_t numDirectLights = static_cast<uint32_t>( lights.size() );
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
	const uint32_t numTotalLights = static_cast<uint32_t>( lights.size() );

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
	bool scratchSynced = false;
	auto ensureScratchSynced = [&]() {
		if ( scratchSynced ) {
			return;
		}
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
		scratchSynced = true;
	};
	uint32_t dynBlasCount = 0;
	const int curViewId = viewDef->renderView.viewID;

	auto addSurfaceToScene = [&]( const srfTriangles_t *tri, const idMaterial *shader, const float *regs,
			const float modelMatrix[ 16 ], int entityId, int suppressViewId, int allowViewId,
			bool noShadows, bool noSelfShadow, bool weaponDepthHack, bool isDynamic, bool isSurfaceGui,
			bool isShadowOnly ) {
		if ( tri == NULL || shader == NULL || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
			return;
		}
		if ( instances.size() >= RT_MAX_INSTANCES ) {
			return;
		}
		// Skies stay out of the BLAS, cube-texgen domes included: a ray that leaves the
		// level misses and samples the sky (RT_SampleSky) instead of hitting a dark dome,
		// and shadow rays toward distant lights are not blocked by it.
		if ( shader->IsPortalSky() || VK_RayTracing_MaterialIsSky( shader ) || shader->GetSort() >= SS_POST_PROCESS ) {
			return;
		}
		// Skip decals & pure particle/beam/flare sprites from BLAS (they composite via raster)
		if ( !isShadowOnly && ( shader->GetSort() == SS_DECAL || shader->Deform() == DFRM_SPRITE || shader->Deform() == DFRM_PARTICLE || shader->Deform() == DFRM_PARTICLE2 || shader->Deform() == DFRM_FLARE ) ) {
			return;
		}
		if ( isShadowOnly && noShadows ) {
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

		// Determine instance mask honoring exact id Tech 4 shadow & per-view suppression rules
		uint32_t mask = 0u;
		uint32_t instFlags = 0u;
		if ( isDynamic ) instFlags |= RT_INST_DYNAMIC;
		if ( noSelfShadow ) instFlags |= RT_INST_NO_SELF_SHADOW;
		if ( shader->ShouldCreateBackSides() || shader->GetCullType() == CT_TWO_SIDED ) instFlags |= RT_INST_TWO_SIDED;
		if ( alphaTest ) instFlags |= RT_INST_ALPHA_TEST;
		if ( translucent ) instFlags |= RT_INST_TRANSLUCENT;
		if ( emissive ) instFlags |= RT_INST_EMISSIVE;

		const bool isPlayerBody = ( suppressViewId != 0 && suppressViewId == curViewId );
		const bool isViewWeapon = weaponDepthHack || ( allowViewId != 0 && allowViewId == curViewId );
		if ( isViewWeapon ) {
			mask = RT_MASK_VIEW_WEAPON;
			instFlags |= RT_INST_WEAPON;
		} else if ( isShadowOnly ) {
			mask = noSelfShadow ? RT_MASK_SHADOW_ONLY_NOSELF : RT_MASK_SHADOW_ONLY;
		} else if ( isPlayerBody ) {
			mask = RT_MASK_PLAYER_BODY;
			instFlags |= RT_INST_PLAYER_BODY;
		} else if ( translucent || noShadows ) {
			mask = RT_MASK_NO_SHADOW;
		} else if ( noSelfShadow ) {
			mask = RT_MASK_NOSELF_CASTER;
		} else {
			mask = RT_MASK_OPAQUE_CASTER;
		}
		if ( emissive && !isViewWeapon && !isShadowOnly ) {
			mask |= RT_MASK_EMISSIVE;
		}

		uint32_t vertOffsetElem = 0, indexOffsetElem = 0;
		VkDeviceAddress blasAddr = 0;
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
			vkRTStaticBlasEntry_t *entry = VK_RT_GetOrQueueStaticBlas( tri, nonOpaqueCandidate, vertCopies, indexCopies, newStaticBuilds, slot );
			if ( entry != NULL ) {
				vertOffsetElem = entry->vertOffsetElem;
				indexOffsetElem = entry->indexOffsetElem;
				// Note: for newly queued entries, blasAddress is filled right after static batch build below;
				// store a temporary tag in blasAddr (resolved before TLAS build!)
				blasAddr = entry->blasAddress;
				if ( blasAddr == 0 ) {
					if ( entry->pendingBuildIndex >= 0 ) {
						blasAddr = ( 1ull << 63 ) | static_cast<uint64_t>( entry->pendingBuildIndex );
					} else {
						useDynPool = true;
					}
				}
			} else {
				useDynPool = true;
			}
		}

		if ( useDynPool ) {
			ensureScratchSynced();
			instFlags |= RT_INST_DYNAMIC;
			const uint64_t dynKey = ( static_cast<uint64_t>( entityId & 0xFFFF ) << 32 ) ^ reinterpret_cast<uintptr_t>( tri );
			if ( !VK_RT_BuildDynamicBlas( cmd, slot, dynBlasCount, tri, nonOpaqueCandidate, dynKey,
					vertOffsetElem, indexOffsetElem, blasAddr, scratchCursor ) ) {
				return;
			}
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

		// Extract emissive triangles for ReSTIR-DI / path-traced emissive area lighting (RT-04/RT-05)
		if ( emissive && !isViewWeapon && emissiveTris.size() < RT_MAX_EMISSIVE_TRIS ) {
			const vkRTMaterial_t &matRef = materials[ matIdx ];
			const idDrawVert *ev = VK_RT_GetTriVerts( tri );
			const glIndex_t *ei = VK_RT_GetTriIndexes( tri );
			if ( ev != NULL && ei != NULL ) {
				const float eLum = 0.2126f * matRef.emissiveColor[ 0 ] + 0.7152f * matRef.emissiveColor[ 1 ] + 0.0722f * matRef.emissiveColor[ 2 ];
				if ( eLum > 0.02f ) {
					auto xform = [&]( const idVec3 &p ) -> idVec3 {
						return idVec3(
							desc.modelRow0[ 0 ] * p.x + desc.modelRow0[ 1 ] * p.y + desc.modelRow0[ 2 ] * p.z + desc.modelRow0[ 3 ],
							desc.modelRow1[ 0 ] * p.x + desc.modelRow1[ 1 ] * p.y + desc.modelRow1[ 2 ] * p.z + desc.modelRow1[ 3 ],
							desc.modelRow2[ 0 ] * p.x + desc.modelRow2[ 1 ] * p.y + desc.modelRow2[ 2 ] * p.z + desc.modelRow2[ 3 ] );
					};
					// Pre-filter directLightOrigins against this surface's world-space AABB
					// (+48 units) so per-triangle proximity checks only visit nearby lights.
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
					// Cap triangles per emissive surface so a huge decorative mesh doesn't flood the emitter table
					const int maxTrisForSurf = Min( tri->numIndexes / 3, 64 );
					const int triStep = Max( 1, ( tri->numIndexes / 3 ) / maxTrisForSurf );
					for ( int t = 0; t + 2 < tri->numIndexes && emissiveTris.size() < RT_MAX_EMISSIVE_TRIS; t += triStep * 3 ) {
						const idVec3 w0 = xform( ev[ ei[ t + 0 ] ].xyz );
						const idVec3 w1 = xform( ev[ ei[ t + 1 ] ].xyz );
						const idVec3 w2 = xform( ev[ ei[ t + 2 ] ].xyz );
						const float area = 0.5f * ( w1 - w0 ).Cross( w2 - w0 ).Length() * static_cast<float>( triStep );
						if ( area < 0.5f ) continue;
						const idVec3 centroid = ( w0 + w1 + w2 ) * ( 1.0f / 3.0f );

						// Rule 6 double-counting guard: attenuate indirect emission when
						// an authored point/projected light already sits right next to this fixture.
						float doubleCountAtten = 1.0f;
						for ( size_t li = 0; li < nearbyLightCount; ++li ) {
							if ( ( centroid - nearbyLights[ li ] ).LengthSqr() < 48.0f * 48.0f ) {
								doubleCountAtten = 0.25f;
								break;
							}
						}

						vkRTEmissiveTri_t et;
						et.v0Area[ 0 ] = w0.x; et.v0Area[ 1 ] = w0.y; et.v0Area[ 2 ] = w0.z; et.v0Area[ 3 ] = area;
						et.v1Weight[ 0 ] = w1.x; et.v1Weight[ 1 ] = w1.y; et.v1Weight[ 2 ] = w1.z; et.v1Weight[ 3 ] = area * eLum * doubleCountAtten;
						et.v2Cdf[ 0 ] = w2.x; et.v2Cdf[ 1 ] = w2.y; et.v2Cdf[ 2 ] = w2.z; et.v2Cdf[ 3 ] = 0.0f;
						et.radiance[ 0 ] = matRef.emissiveColor[ 0 ] * doubleCountAtten;
						et.radiance[ 1 ] = matRef.emissiveColor[ 1 ] * doubleCountAtten;
						et.radiance[ 2 ] = matRef.emissiveColor[ 2 ] * doubleCountAtten;
						et.radiance[ 3 ] = BitsToFloat( instIdx );
						emissiveTris.push_back( et );
						emissivePrimIds.push_back( static_cast<uint32_t>( t / 3 ) );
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
		const bool isDyn = ds->geo->deformedSurface
			|| ( ent != NULL && ent->parms.hModel != NULL && ent->parms.hModel->IsDynamicModel() != DM_STATIC )
			|| ds->space->surfaceGuiSpace;
		addSurfaceToScene(
			ds->geo, ds->material, ds->shaderRegisters, ds->space->modelMatrix,
			entId,
			ent != NULL ? ent->parms.suppressSurfaceInViewID : 0,
			ent != NULL ? ent->parms.allowSurfaceInViewID : 0,
			noShad, noSelf, ds->space->weaponDepthHack, isDyn, ds->space->surfaceGuiSpace, false );
	}

	// Off-screen beyond-view surfaces from RT-02 scene set
	if ( sceneSet != NULL ) {
		for ( int i = 0; i < sceneSet->numExtraSurfs; ++i ) {
			const rtSceneSurf_t &es = sceneSet->extraSurfs[ i ];
			addSurfaceToScene(
				es.tri, es.material, es.shaderRegisters, es.modelMatrix,
				es.entityIndex, es.suppressSurfaceInViewID, es.allowSurfaceInViewID,
				es.noShadows, es.noSelfShadow, es.weaponDepthHack, es.isDynamic, es.isSurfaceGui,
				es.isShadowOnly );
		}
	}

	vkRT.dynamicBlasUsed[ slot ] = dynBlasCount;

	if ( tlasInstances.empty() ) {
		VK_RT_FlushBindlessUpdates( slot );
		return false;
	}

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
		copyBar.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT;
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
		VkAccelerationStructureGeometryKHR batchGeoms[ RT_MAX_NEW_STATIC_PER_FRAME ];
		VkAccelerationStructureBuildGeometryInfoKHR batchBgis[ RT_MAX_NEW_STATIC_PER_FRAME ];
		VkAccelerationStructureBuildRangeInfoKHR batchRanges[ RT_MAX_NEW_STATIC_PER_FRAME ];
		const VkAccelerationStructureBuildRangeInfoKHR *batchRangePtrs[ RT_MAX_NEW_STATIC_PER_FRAME ];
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
			ensureScratchSynced();
			auto retireFailedEntry = [&]() {
				vkRT.staticBlasMap.erase( entry->key );
				if ( entry->vertAlloc != VK_NULL_HANDLE && vkRT.staticVertBlock != VK_NULL_HANDLE ) {
					vmaVirtualFree( vkRT.staticVertBlock, entry->vertAlloc );
				}
				if ( entry->indexAlloc != VK_NULL_HANDLE && vkRT.staticIndexBlock != VK_NULL_HANDLE ) {
					vmaVirtualFree( vkRT.staticIndexBlock, entry->indexAlloc );
				}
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

			scratchCursor = AlignUp( scratchCursor, vkCtx.rtMinScratchAlignment );
			if ( scratchCursor + sizes.buildScratchSize > vkRT.scratchBuf.size ) {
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
				scratchCursor = 0;
			}

			if ( sizes.buildScratchSize > vkRT.scratchBuf.size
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
			bgi.scratchData.deviceAddress = vkRT.scratchBuf.address + scratchCursor;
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

	// Resolve deferred new-static BLAS addresses into TLAS instances, pruning any failed builds
	size_t validCount = 0;
	for ( size_t i = 0; i < tlasInstances.size(); ++i ) {
		VkAccelerationStructureInstanceKHR &inst = tlasInstances[ i ];
		if ( ( inst.accelerationStructureReference & ( 1ull << 63 ) ) != 0 ) {
			const size_t newIdx = static_cast<size_t>( inst.accelerationStructureReference & ~( 1ull << 63 ) );
			inst.accelerationStructureReference = ( newIdx < newStaticBuilds.size() && newStaticBuilds[ newIdx ] != NULL )
				? newStaticBuilds[ newIdx ]->blasAddress : 0;
		}
		if ( inst.accelerationStructureReference != 0 ) {
			if ( validCount != i ) {
				tlasInstances[ validCount ] = inst;
			}
			validCount++;
		}
	}
	tlasInstances.resize( validCount );
	if ( tlasInstances.empty() ) {
		VK_RT_FlushBindlessUpdates( slot );
		return false;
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
	if ( vkRT.dynVertCursor[ slot ] > 0 ) {
		VK_RT_FlushBuffer( vkRT.dynVertBufs[ slot ], 0, vkRT.dynVertCursor[ slot ] );
	}
	if ( vkRT.dynIndexCursor[ slot ] > 0 ) {
		VK_RT_FlushBuffer( vkRT.dynIndexBufs[ slot ], 0, vkRT.dynIndexCursor[ slot ] );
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
		scratchSynced = true;
	}

	// 5. Build per-view TLAS
	const uint32_t instCount = static_cast<uint32_t>( tlasInstances.size() );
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

	if ( tlasSizes.buildScratchSize > vkRT.scratchBuf.size ) {
		VK_RT_FlushBindlessUpdates( slot );
		VK_RT_LatchFault( "TLAS scratch requirement exceeds scratch buffer" );
		return false;
	}
	if ( vkRT.tlas[ slot ] == VK_NULL_HANDLE || vkRT.tlasBufs[ slot ].size < tlasSizes.accelerationStructureSize ) {
		if ( vkRT.tlas[ slot ] != VK_NULL_HANDLE ) {
			vkRT.tlasBytes -= vkRT.tlasBufs[ slot ].size;
			VK_RT_DeferDestroyAS( slot, vkRT.tlas[ slot ], vkRT.tlasBufs[ slot ] );
			vkRT.tlas[ slot ] = VK_NULL_HANDLE;
			vkRT.lastBoundTlas[ slot ] = VK_NULL_HANDLE;
		}
		const VkDeviceSize allocSize = AlignUp( tlasSizes.accelerationStructureSize * 2, 4096 );
		if ( !VK_RT_CreateBuffer( vkRT.tlasBufs[ slot ], allocSize,
				VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, true ) ) {
			VK_RT_FlushBindlessUpdates( slot );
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
			VK_RT_FlushBindlessUpdates( slot );
			VK_RT_LatchFault( "failed to create TLAS" );
			return false;
		}
		vkRT.tlasBytes += allocSize;
	}

	tlasBgi.dstAccelerationStructure = vkRT.tlas[ slot ];
	tlasBgi.scratchData.deviceAddress = vkRT.scratchBuf.address;
	VkAccelerationStructureBuildRangeInfoKHR tlasRange = {};
	tlasRange.primitiveCount = instCount;
	const VkAccelerationStructureBuildRangeInfoKHR *pTlasRange = &tlasRange;
	vkCmdBuildAccelerationStructuresKHR( cmd, 1, &tlasBgi, &pTlasRange );

	// Flush all batched bindless texture writes in one call and update TLAS descriptor only on handle change
	VK_RT_FlushBindlessUpdates( slot );
	if ( vkRT.lastBoundTlas[ slot ] != vkRT.tlas[ slot ] ) {
		VkWriteDescriptorSetAccelerationStructureKHR asWrite = {};
		asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
		asWrite.accelerationStructureCount = 1;
		asWrite.pAccelerationStructures = &vkRT.tlas[ slot ];

		VkWriteDescriptorSet tlasDescWrite = {};
		tlasDescWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		tlasDescWrite.pNext = &asWrite;
		tlasDescWrite.dstSet = vkRT.sceneSets[ slot ];
		tlasDescWrite.dstBinding = 0;
		tlasDescWrite.descriptorCount = 1;
		tlasDescWrite.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
		vkUpdateDescriptorSets( vkCtx.device, 1, &tlasDescWrite, 0, NULL );
		vkRT.lastBoundTlas[ slot ] = vkRT.tlas[ slot ];
	}

	VK_RT_UpdateSkyCubeDescriptor( sceneSet != NULL ? sceneSet->skyCubeImage : NULL );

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

	// 6. Populate Frame UBO (camera, matrices, Rule 6 calibration, tuning)
	vkRTFrameParams_t fp;
	memset( &fp, 0, sizeof( fp ) );

	// OpenGL world-to-clip viewProj = projectionMatrix * worldSpace.modelViewMatrix
	myGlMultMatrix( viewDef->worldSpace.modelViewMatrix, viewDef->projectionMatrix, fp.viewProj );
	if ( !VK_RT_Invert4x4( fp.viewProj, fp.invViewProj ) ) {
		memcpy( fp.invViewProj, fp.viewProj, sizeof( fp.invViewProj ) );
	}
	memcpy( fp.viewMatrix, viewDef->worldSpace.modelViewMatrix, sizeof( fp.viewMatrix ) );

	// Track camera stability for converged reference accumulation & temporal reset
	const idVec3 camOrg = viewDef->renderView.vieworg;
	const idMat3 camAxis = viewDef->renderView.viewaxis;
	const bool camMoved = !vkRT.hasPrevViewProj
		|| ( camOrg - vkRT.prevCamOrigin ).LengthSqr() > 1e-4f
		|| fabs( camAxis[ 0 ] * vkRT.prevCamAxis[ 0 ] - 1.0f ) > 1e-5f
		|| fabs( camAxis[ 1 ] * vkRT.prevCamAxis[ 1 ] - 1.0f ) > 1e-5f;
	vkRT.cameraChanged = camMoved;
	if ( vkRT.hasPrevViewProj ) {
		memcpy( fp.prevViewProj, vkRT.prevViewProj, sizeof( fp.prevViewProj ) );
	} else {
		memcpy( fp.prevViewProj, fp.viewProj, sizeof( fp.prevViewProj ) );
	}
	if ( camMoved || !r_rtReferenceAccumulate.GetBool() ) {
		vkRT.accumFrame = 1;
	} else {
		vkRT.accumFrame++;
	}
	memcpy( vkRT.prevViewProj, fp.viewProj, sizeof( vkRT.prevViewProj ) );
	vkRT.prevCamOrigin = camOrg;
	vkRT.prevCamAxis = camAxis;
	vkRT.hasPrevViewProj = true;

	fp.cameraOrigin[ 0 ] = camOrg.x; fp.cameraOrigin[ 1 ] = camOrg.y; fp.cameraOrigin[ 2 ] = camOrg.z; fp.cameraOrigin[ 3 ] = r_znear.GetFloat();
	fp.cameraForward[ 0 ] = camAxis[ 0 ].x; fp.cameraForward[ 1 ] = camAxis[ 0 ].y; fp.cameraForward[ 2 ] = camAxis[ 0 ].z; fp.cameraForward[ 3 ] = 16384.0f;
	fp.cameraRight[ 0 ] = -camAxis[ 1 ].x; fp.cameraRight[ 1 ] = -camAxis[ 1 ].y; fp.cameraRight[ 2 ] = -camAxis[ 1 ].z; fp.cameraRight[ 3 ] = tanf( DEG2RAD( viewDef->renderView.fov_x * 0.5f ) );
	fp.cameraUp[ 0 ] = camAxis[ 2 ].x; fp.cameraUp[ 1 ] = camAxis[ 2 ].y; fp.cameraUp[ 2 ] = camAxis[ 2 ].z; fp.cameraUp[ 3 ] = tanf( DEG2RAD( viewDef->renderView.fov_y * 0.5f ) );

	const uint32_t vpW = static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
	const uint32_t vpH = static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
	fp.viewportInfo[ 0 ] = vpW;
	fp.viewportInfo[ 1 ] = vpH;
	// Always advance per-frame RNG deterministically via frameCounter (starts at 0 and
	// increments by 1 per frame) so SVGF & ReSTIR-DI converge cleanly even in deterministic mode.
	fp.viewportInfo[ 2 ] = static_cast<uint32_t>( vkRT.frameCounter );
	fp.viewportInfo[ 3 ] = vkRT.accumFrame;

	uint32_t frameFlags = 0u;
	if ( mode == 1 ) frameFlags |= RT_FLAG_HYBRID;
	if ( mode == 2 ) frameFlags |= RT_FLAG_PATHTRACE;
	if ( r_rtReSTIR.GetBool() ) frameFlags |= RT_FLAG_RESTIR;
	if ( r_rtDenoise.GetBool() ) frameFlags |= RT_FLAG_DENOISE;
	if ( r_rtPrimaryRays.GetBool() ) frameFlags |= RT_FLAG_PRIMARY_RAYS;
	if ( r_rtReferenceAccumulate.GetBool() ) frameFlags |= RT_FLAG_REFERENCE_ACC;
	if ( VK_Exec_ActiveLowerOrigin() ) frameFlags |= RT_FLAG_LOWER_ORIGIN;
	if ( r_rtShadows.GetBool() ) frameFlags |= RT_FLAG_SHADOWS;
	if ( r_rtAO.GetBool() ) frameFlags |= RT_FLAG_AO;
	if ( r_rtReflections.GetBool() ) frameFlags |= RT_FLAG_REFLECTIONS;

	// Pack direct light count in low 16 bits, total light count (direct + ambient) in high 16 bits.
	fp.counts[ 0 ] = ( numDirectLights & 0xFFFFu ) | ( ( numTotalLights & 0xFFFFu ) << 16u );
	fp.counts[ 1 ] = static_cast<uint32_t>( emissiveTris.size() );
	fp.counts[ 2 ] = static_cast<uint32_t>( instances.size() );
	fp.counts[ 3 ] = frameFlags;

	// Automatic Rule 6 calibration derived from this map's authored light distribution
	const float ambRatio = sceneSet != NULL ? sceneSet->ambientEnergyRatio : 0.0f;
	const float indirectGain = idMath::ClampFloat( 0.07f, 0.15f, 0.13f - ambRatio * 0.05f );
	const float emissiveGain = 0.08f;
	// Ambient lights carry in full in both modes: the traced bounce, scaled by
	// indirectGain, adds too little to double-count a fill light (RT-07).
	const float ambientCarry = 1.0f;
	fp.calibration[ 0 ] = indirectGain;
	fp.calibration[ 1 ] = emissiveGain;
	fp.calibration[ 2 ] = ambientCarry;
	fp.calibration[ 3 ] = idMath::ClampFloat( 0.0f, 4.0f, r_rtLightRadius.GetFloat() );

	const bool hasSkyCube = ( sceneSet != NULL && sceneSet->hasSky && sceneSet->skyCubeImage != NULL );
	if ( hasSkyCube ) {
		fp.skyInfo[ 0 ] = sceneSet->skyColor[ 0 ] * 0.14f;
		fp.skyInfo[ 1 ] = sceneSet->skyColor[ 1 ] * 0.14f;
		fp.skyInfo[ 2 ] = sceneSet->skyColor[ 2 ] * 0.14f;
		fp.skyInfo[ 3 ] = 1.0f;
	} else {
		fp.skyInfo[ 0 ] = 0.0f;
		fp.skyInfo[ 1 ] = 0.0f;
		fp.skyInfo[ 2 ] = 0.0f;
		fp.skyInfo[ 3 ] = 0.0f;
	}

	fp.tuning[ 0 ] = static_cast<float>( idMath::ClampInt( 1, 6, r_rtBounces.GetInteger() ) );
	fp.tuning[ 1 ] = static_cast<float>( idMath::ClampInt( 1, 16, r_rtSamplesPerPixel.GetInteger() ) );
	fp.tuning[ 2 ] = static_cast<float>( idMath::ClampInt( 0, 10, r_rtDebug.GetInteger() ) );
	fp.tuning[ 3 ] = r_rtDeterministic.GetBool() ? 42.0f : static_cast<float>( ( vkRT.frameCounter * 7919u ) & 0xFFFFu );

	fp.vpRect[ 0 ] = static_cast<float>( viewDef->viewport.x1 );
	fp.vpRect[ 1 ] = static_cast<float>( viewDef->viewport.y1 );
	fp.vpRect[ 2 ] = static_cast<float>( vpW );
	fp.vpRect[ 3 ] = static_cast<float>( vpH );

	memcpy( vkRT.frameUboBufs[ slot ].mapped, &fp, sizeof( fp ) );
	VK_RT_FlushBuffer( vkRT.frameUboBufs[ slot ], 0, sizeof( fp ) );
	vkRT.lastFrameParams = fp;

	vkRT.lastInstanceCount = instCount;
	vkRT.lastMaterialCount = static_cast<uint32_t>( materials.size() );
	vkRT.lastLightCount = numTotalLights;
	vkRT.lastEmissiveTriCount = static_cast<uint32_t>( emissiveTris.size() );
	vkRT.lastStaticBlasCount = static_cast<uint32_t>( vkRT.staticBlasMap.size() );
	vkRT.lastDynamicBlasCount = dynBlasCount;

	// 7. Render the 4-MRT RT G-buffer when needed (Mode 2 or Mode 1 with RTAO/RTR/debug)
	const bool needGBuffer = ( mode == 2 && !r_rtPrimaryRays.GetBool() )
		|| ( mode == 1 && ( r_rtAO.GetBool() || r_rtReflections.GetBool() || r_rtDebug.GetInteger() >= 2 ) );
	if ( needGBuffer ) {
		if ( !VK_RT_RenderGBuffer( viewDef ) ) {
			return false;
		}
	}

	const auto prepEnd = std::chrono::steady_clock::now();
	vkRT.lastPrepareMsec = static_cast<float>(
		std::chrono::duration_cast<std::chrono::microseconds>( prepEnd - prepStart ).count() ) * 0.001f;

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
	return vkRT.sceneSets[ slot ];
}

const vkRTFrameParams_t &VK_RT_GetLastFrameParams( void ) {
	return vkRT.lastFrameParams;
}

bool VK_RT_GetViewCameraChanged( void ) {
	return vkRT.cameraChanged;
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
	const uint32_t offset = static_cast<uint32_t>( AlignUp( vkRT.shadowDrawCursor[ slot ], vkRT.shadowDrawAlign ) );
	if ( offset + sizeof( vkRTShadowDrawBlock_t ) > RT_SHADOW_DRAW_RING_BYTES ) {
		return -1;
	}
	vkRT.shadowDrawCursor[ slot ] = offset + vkRT.shadowDrawAlign;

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
	// TerminateOnFirstHitEXT fast path; non-world entities still pass their entityId.
	const uint32_t excludeId = ( noSelf && !isWorldArea && ent != NULL && ent->index > 0 )
		? ( static_cast<uint32_t>( ent->index ) & 0xFFFFu ) : 0xFFFFu;
	const uint32_t rayMask = noSelf ? RT_SHADOW_MASK_SKIP_NOSELF : RT_SHADOW_MASK;

	blk.shadowFlags[ 0 ] = excludeId;
	blk.shadowFlags[ 1 ] = rayMask;
	// Point and parallel lights clip their shadow rays to their own box, as
	// classic shadows them only from casters inside it (RT_LightVolumeShadowTMax).
	const bool boxClip = vLight->pointLight || vLight->parallel;
	blk.shadowFlags[ 2 ] = ( vLight->parallel ? 1u : 0u ) | ( boxClip ? 2u : 0u );
	blk.shadowFlags[ 3 ] = ( r_rtLightRadius.GetFloat() > 0.01f ) ? 2u : 1u;

	blk.shadowBias[ 0 ] = 0.45f; // normal bias
	blk.shadowBias[ 1 ] = 0.25f; // tMin
	// A parallel ray ends where it leaves the light's box, however large the box.
	blk.shadowBias[ 2 ] = boxClip ? 65536.0f : Max( maxR * 2.0f, 4096.0f );
	blk.shadowBias[ 3 ] = static_cast<float>( r_rtDebug.GetInteger() );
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

void VK_RayTracing_PrintInfo( void ) {
	const double mib = 1.0 / ( 1024.0 * 1024.0 );
	uint64_t passImgBytes = 0, passResBytes = 0;
	VK_RT_GetPassMemoryBytes( passImgBytes, passResBytes );
	const double staticMib = static_cast<double>( vkRT.staticBlasBytes ) * mib;
	const double uncompMib = static_cast<double>( vkRT.staticBlasUncompactedBytes ) * mib;
	const double dynMib = static_cast<double>( vkRT.dynamicBlasBytes ) * mib;
	const double tlasMib = static_cast<double>( vkRT.tlasBytes ) * mib;
	const double passMib = static_cast<double>( passImgBytes + passResBytes ) * mib;
	const double poolMib = vkRT.gpuInitialized
		? static_cast<double>( RT_STATIC_VERT_POOL_BYTES + RT_STATIC_INDEX_POOL_BYTES ) * mib : 0.0;

	common->Printf( "Vulkan RT: available=%d requested=%d active=%d status=%s reason=\"%s\"\n",
			VK_RayTracing_IsAvailable() ? 1 : 0,
			r_rayTracing.GetInteger(),
			VK_RayTracing_ActiveMode(),
			r_rayTracingStatus.GetString(),
			vkRT.runtimeFaultLatched ? vkRT.faultReason : vkCtx.rayTracingUnavailableReason );
	if ( vkRT.gpuInitialized ) {
		common->Printf( "Vulkan RT: scene instances=%u materials=%u lights=%u emissiveTris=%u frontEnd=%.2fms prepare=%.2fms accumFrame=%u\n",
				vkRT.lastInstanceCount, vkRT.lastMaterialCount, vkRT.lastLightCount, vkRT.lastEmissiveTriCount,
				vkRT.lastFrontEndMsec, vkRT.lastPrepareMsec, vkRT.accumFrame );
		common->Printf( "Vulkan RT: BLAS static=%u (compacted=%u, %.2f/%.2f MiB) dynamic=%u (%.2f MiB) TLAS=%.2f MiB geoPools=%.1f MiB targets=%.2f MiB budget=%d MiB\n",
				vkRT.lastStaticBlasCount, vkRT.lastCompactedBlasCount, staticMib, uncompMib,
				vkRT.lastDynamicBlasCount, dynMib, tlasMib, poolMib, passMib, r_rtMemoryBudgetMB.GetInteger() );
	}
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
