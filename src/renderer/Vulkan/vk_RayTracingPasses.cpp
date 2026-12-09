// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Vulkan Ray Tracing Rendering Passes (RT-03, RT-04, RT-05):
	- 4-MRT RT G-Buffer (albedo/metal, normal/rough, emissive/entity, worldPos/flags + D32 depth)
	- RT-03 Hybrid RT Shadow Interaction Pipeline (set 7 = RT Scene Set)
	- RT-03 Hybrid RTAO & RTR compute passes
	- RT-04 Multi-bounce Path Tracer & Converged Reference Accumulation
	- RT-05 ReSTIR-DI light sampling, SVGF temporal + 3x a-trous denoiser,
	        Composite, and GPLv3 edge-directed spatial upscaler

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"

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
#include <vector>

#include "volk.h"
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "VulkanGpuFrameTiming.h"
#include "vk_Image.h"
#include "vk_ExecutorHooks.h"
#include "vk_HDRScene.h"
#include "vk_RayTracing.h"
#include "shaders/rt_shaders_spv.h"

struct vkRTImage_t {
	VkImage         image;
	VkImageView     view;
	VmaAllocation   allocation;
	VkFormat        format;
	VkImageLayout   layout;
	uint32_t        width;
	uint32_t        height;
	uint64_t        bytes;
};

struct vkRTPassPush_t {
	uint32_t pc0[ 4 ];
	float    pc1[ 4 ];
};

struct vkRTGBufPush_t {
	float mvp[ 16 ];
	float a[ 4 ];
	float b[ 4 ];
	float c[ 4 ];
	float d[ 4 ];
};

struct vkRTGBufUbo_t {
	float modelRow0[ 4 ];
	float modelRow1[ 4 ];
	float modelRow2[ 4 ];
	float diffuseMatrixS[ 4 ];
	float diffuseMatrixT[ 4 ];
	float bumpMatrixS[ 4 ];
	float bumpMatrixT[ 4 ];
	float specularColor[ 4 ];
	float cameraOrigin[ 4 ];
	float prevMvp[ 16 ];
	float motionInfo[ 4 ];
};

static_assert( sizeof( vkRTGBufUbo_t ) <= 256, "vkRTGBufUbo_t must fit in 256-byte set-6 dynamic UBO slice" );

struct vkRTEntityMotionHistory_t {
	int                  entityIndex;
	const idRenderModel *model;
	float                modelMatrix[ 16 ];
};

static std::vector<vkRTEntityMotionHistory_t> vkRTPrevEntityHistory;
static std::vector<vkRTEntityMotionHistory_t> vkRTNextEntityHistory;

static const int RT_MAX_PASS_SETS_PER_SLOT = 24;

struct vkRTPassState_t {
	bool                  initialized;
	uint32_t              width;
	uint32_t              height;
	uint32_t              gradWidth;
	uint32_t              gradHeight;
	int                   historyIdx; // ping-pong 0/1 across frames
	bool                  historyValid;
	bool                  svgfHistoryValid;
	bool                  extraHistoryValid;
	int                   lastMode;
	bool                  lastPrimaryRays;

	// Previous-frame view matrices for exact rigid/skinned/weapon motion vectors (RT-08)
	float                 prevWorldModelView[ 16 ];
	float                 prevProjection[ 16 ];
	const idRenderWorld * prevRenderWorld;
	uint32_t              prevViewW;
	uint32_t              prevViewH;
	bool                  hasPrevViewMats;

	// Samplers
	VkSampler             pointSampler;
	VkSampler             linearSampler;

	// Shader modules
	VkShaderModule        gbufVertMod;
	VkShaderModule        gbufPrevVertMod;
	VkShaderModule        gbufFragMod;
	VkShaderModule        shadowVertMod;
	VkShaderModule        shadowFragMod;
	VkShaderModule        skinPackCompMod;
	VkShaderModule        lightGridCompMod;
	VkShaderModule        irradCacheCompMod;
	VkShaderModule        aoCompMod;
	VkShaderModule        reflCompMod;
	VkShaderModule        restirCompMod;
	VkShaderModule        pathtraceCompMod;
	VkShaderModule        temporalGradCompMod;
	VkShaderModule        temporalCompMod;
	VkShaderModule        atrousCompMod;
	VkShaderModule        compositeCompMod;
	VkShaderModule        upscaleCompMod;

	// Hybrid shadow interaction layout & cached pipelines (opaque / transparent)
	VkPipelineLayout      shadowInterLayout;
	VkPipeline            shadowInterPipelineOpaque;
	VkPipeline            shadowInterPipelineTrans;

	// G-buffer graphics pipelines (static/rigid & posed previous-position stream)
	VkPipeline            gbufPipeline;
	VkPipeline            gbufPrevPipeline;

	// Shared compute descriptor layout, pool & pipeline layout
	VkDescriptorSetLayout passSetLayout;
	VkPipelineLayout      compPipelineLayout;
	VkDescriptorPool      passPools[ VK_FRAMES_IN_FLIGHT ];
	VkDescriptorSet       passSets[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_PASS_SETS_PER_SLOT ];
	int                   passSetCursor[ VK_FRAMES_IN_FLIGHT ];
	struct passSetCacheEntry_t {
		VkImageView sampled[ 12 ];
		VkImageView storage[ 5 ];
		VkBuffer    resBuf[ 2 ];
		uint32_t    linearMask;
		bool        valid;
	}                     passSetCache[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_PASS_SETS_PER_SLOT ];
	VkCommandBuffer       activeCompCmd;
	VkPipeline            lastCompPipe;
	VkDescriptorSet       lastCompSceneSet;
	// Single-image descriptor set per slot for presenting final RT output via VK_Exec_DrawFullViewTexture
	VkDescriptorPool      presentPool;
	VkDescriptorSet       presentSets[ VK_FRAMES_IN_FLIGHT ];
	VkImageView           lastPresentView[ VK_FRAMES_IN_FLIGHT ];

	// Dedicated GPU skinning -> RTVertex pack pipeline (RT-11, independent of passSetCursor)
	VkDescriptorSetLayout skinPackSetLayout;
	VkPipelineLayout      skinPackPipeLayout;
	VkDescriptorPool      skinPackPool;
	VkDescriptorSet       skinPackSets[ VK_FRAMES_IN_FLIGHT ];
	VkBuffer              lastSkinPackSrc[ VK_FRAMES_IN_FLIGHT ];
	VkBuffer              lastSkinPackDst[ VK_FRAMES_IN_FLIGHT ];
	VkPipeline            skinPackPipe;

	// Compute pipelines
	VkPipeline            lightGridPipe;
	VkPipeline            irradCachePipe;
	VkPipeline            aoPipe;
	VkPipeline            reflPipe;
	VkPipeline            restirPipe;
	VkPipeline            pathtracePipe;
	VkPipeline            temporalGradPipe;
	VkPipeline            temporalPipe;
	VkPipeline            atrousPipe;
	VkPipeline            compositePipe;
	VkPipeline            upscalePipe;

	// G-buffer targets (5 MRTs: albedo/metal, ping-pong normal/rough, emissive/ent, worldPos/flags, motion/octGeoN + D32 depth)
	vkRTImage_t           gAlbedoMetal;
	vkRTImage_t           gNormalRough[ 2 ];
	vkRTImage_t           gEmissiveFlags;
	vkRTImage_t           gWorldPosFlags;
	vkRTImage_t           gMotionGeoN;
	vkRTImage_t           gDepth;

	// Intermediate & denoiser ping-pong targets (RGBA16F)
	vkRTImage_t           rawDiff;
	vkRTImage_t           rawSpec;
	vkRTImage_t           rawIndirect;
	vkRTImage_t           rawSH1;         // Lazy: Mode 2 SH1 or Mode 1 Hybrid GI (RT-10)
	vkRTImage_t           tempGrad[ 2 ];  // 1/3-res bidirectional lighting-gradient anti-lag (RT-08)
	vkRTImage_t           tempDiff[ 2 ];
	vkRTImage_t           tempSpec[ 2 ];
	vkRTImage_t           tempSH1[ 2 ];   // Lazy: SVGF temporal history for SH1 / Hybrid GI (RT-10)
	vkRTImage_t           moments[ 2 ];
	vkRTImage_t           compositeOut;
	vkRTImage_t           upscaleOut;
	vkRTImage_t           accumRef; // RGBA32F converged reference
	vkRTImage_t           dummyRead;    // 1x1 RGBA16F always SHADER_READ_ONLY_OPTIMAL
	vkRTImage_t           dummyStorage; // 1x1 RGBA16F always GENERAL
	vkRTImage_t           dummyAccum;   // 1x1 RGBA32F always GENERAL

	// ReSTIR-DI reservoir buffers (2 ping-pong buffers; Stage 1 reuses dead prevH buffer, saving 33% VRAM!)
	VkBuffer              reservoirBufs[ 2 ];
	VmaAllocation         reservoirAllocs[ 2 ];
	VkBuffer              dummyReservoirBuf;
	VmaAllocation         dummyReservoirAlloc;
	bool                  reservoirsInitialized;
	uint64_t              reservoirBytes;
	uint64_t              totalImageBytes;
};

static vkRTPassState_t vkRTPass;

static uint32_t VK_RT_FormatBytes( VkFormat fmt ) {
	switch ( fmt ) {
		case VK_FORMAT_R32G32B32A32_SFLOAT: return 16u;
		case VK_FORMAT_R16G16B16A16_SFLOAT: return 8u;
		case VK_FORMAT_D32_SFLOAT:          return 4u;
		default:                            return 4u;
	}
}

static bool VK_RT_CreateImage( vkRTImage_t &out, uint32_t w, uint32_t h, VkFormat fmt,
		VkImageUsageFlags usage, VkImageAspectFlags aspect ) {
	memset( &out, 0, sizeof( out ) );
	VkImageCreateInfo ici = {};
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = fmt;
	ici.extent = { w, h, 1 };
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = usage;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VmaAllocationCreateInfo aci = {};
	aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &aci, &out.image, &out.allocation, NULL ) != VK_SUCCESS ) {
		memset( &out, 0, sizeof( out ) );
		return false;
	}

	VkImageViewCreateInfo ivci = {};
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = out.image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = fmt;
	ivci.subresourceRange.aspectMask = aspect;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &out.view ) != VK_SUCCESS ) {
		vmaDestroyImage( vkCtx.allocator, out.image, out.allocation );
		memset( &out, 0, sizeof( out ) );
		return false;
	}
	out.format = fmt;
	out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
	out.width = w;
	out.height = h;
	out.bytes = static_cast<uint64_t>( w ) * static_cast<uint64_t>( h ) * VK_RT_FormatBytes( fmt );
	vkRTPass.totalImageBytes += out.bytes;
	return true;
}

static void VK_RT_DestroyImage( vkRTImage_t &img ) {
	if ( img.bytes > 0 && vkRTPass.totalImageBytes >= img.bytes ) {
		vkRTPass.totalImageBytes -= img.bytes;
	}
	if ( img.view != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
		vkDestroyImageView( vkCtx.device, img.view, NULL );
	}
	if ( img.image != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
		vmaDestroyImage( vkCtx.allocator, img.image, img.allocation );
	}
	memset( &img, 0, sizeof( img ) );
}

static void VK_RT_LayoutStageAccess( VkImageLayout layout, bool isSrc,
		VkPipelineStageFlags2 &outStage, VkAccessFlags2 &outAccess ) {
	switch ( layout ) {
		case VK_IMAGE_LAYOUT_UNDEFINED:
			outStage = isSrc ? VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
			outAccess = VK_ACCESS_2_NONE;
			break;
		case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			outAccess = isSrc ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
				: ( VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT );
			break;
		case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
			outAccess = isSrc ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
				: ( VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT );
			break;
		case VK_IMAGE_LAYOUT_GENERAL:
			outStage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			outAccess = isSrc ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
				: ( VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT );
			break;
		case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			outAccess = isSrc ? VK_ACCESS_2_NONE : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
			break;
		case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
			outStage = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
			outAccess = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			break;
		default:
			outStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
			outAccess = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
			break;
	}
}

struct vkRTBarrierBatch_t {
	VkImageMemoryBarrier2 bars[ 16 ];
	uint32_t              count;

	vkRTBarrierBatch_t() : count( 0 ) {}

	void Add( vkRTImage_t &img, VkImageLayout newLayout, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT ) {
		if ( img.image == VK_NULL_HANDLE || img.layout == newLayout || count >= 16u ) {
			return;
		}
		VkImageMemoryBarrier2 &bar = bars[ count++ ];
		memset( &bar, 0, sizeof( bar ) );
		bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
		VK_RT_LayoutStageAccess( img.layout, true, bar.srcStageMask, bar.srcAccessMask );
		VK_RT_LayoutStageAccess( newLayout, false, bar.dstStageMask, bar.dstAccessMask );
		bar.oldLayout = img.layout;
		bar.newLayout = newLayout;
		bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		bar.image = img.image;
		bar.subresourceRange.aspectMask = aspect;
		bar.subresourceRange.levelCount = 1;
		bar.subresourceRange.layerCount = 1;
		img.layout = newLayout;
	}

	void Flush( VkCommandBuffer cmd, bool includeComputeMemBarrier = false ) {
		VkMemoryBarrier2 mb = {};
		if ( includeComputeMemBarrier ) {
			mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
			mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
			mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
			mb.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		}
		if ( count == 0 && !includeComputeMemBarrier ) {
			return;
		}
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = includeComputeMemBarrier ? 1u : 0u;
		dep.pMemoryBarriers = includeComputeMemBarrier ? &mb : NULL;
		dep.imageMemoryBarrierCount = count;
		dep.pImageMemoryBarriers = count > 0 ? bars : NULL;
		vkCmdPipelineBarrier2( cmd, &dep );
		count = 0;
	}
};

static void VK_RT_TransitionImage( VkCommandBuffer cmd, vkRTImage_t &img, VkImageLayout newLayout,
		VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT ) {
	vkRTBarrierBatch_t b;
	b.Add( img, newLayout, aspect );
	b.Flush( cmd, false );
}

// Moves the 1x1 fallback images out of UNDEFINED, clearing them to zero on the
// way. Passes sample them in place of inputs they do not have, so they must
// read as defined black: left uncleared, they held whatever memory the
// allocator handed back, which the Path Traced sky showed as solid colour.
// Must be recorded outside rendering.
static void VK_RT_InitDummyImages( VkCommandBuffer cmd ) {
	if ( vkRTPass.dummyRead.layout != VK_IMAGE_LAYOUT_UNDEFINED ) {
		return;
	}
	vkRTBarrierBatch_t batch;
	batch.Add( vkRTPass.dummyRead, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	batch.Add( vkRTPass.dummyStorage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	batch.Add( vkRTPass.dummyAccum, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
	batch.Flush( cmd, false );

	VkClearColorValue zero;
	memset( &zero, 0, sizeof( zero ) );
	VkImageSubresourceRange range = {};
	range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	range.levelCount = 1;
	range.layerCount = 1;
	vkRTImage_t *const dummies[ 3 ] = { &vkRTPass.dummyRead, &vkRTPass.dummyStorage, &vkRTPass.dummyAccum };
	for ( int i = 0; i < 3; i++ ) {
		if ( dummies[ i ]->image != VK_NULL_HANDLE ) {
			vkCmdClearColorImage( cmd, dummies[ i ]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range );
		}
	}

	batch.Add( vkRTPass.dummyRead, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
	batch.Add( vkRTPass.dummyStorage, VK_IMAGE_LAYOUT_GENERAL );
	batch.Add( vkRTPass.dummyAccum, VK_IMAGE_LAYOUT_GENERAL );
	batch.Flush( cmd, false );
}

static void VK_RT_ComputeBarrier( VkCommandBuffer cmd ) {
	vkRTBarrierBatch_t b;
	b.Flush( cmd, true );
}

static void VK_RT_DestroyTargets( void ) {
	if ( vkCtx.device != VK_NULL_HANDLE && vkRTPass.width > 0 ) {
		vkDeviceWaitIdle( vkCtx.device );
	}
	VK_RT_DestroyImage( vkRTPass.gAlbedoMetal );
	VK_RT_DestroyImage( vkRTPass.gNormalRough[ 0 ] );
	VK_RT_DestroyImage( vkRTPass.gNormalRough[ 1 ] );
	VK_RT_DestroyImage( vkRTPass.gEmissiveFlags );
	VK_RT_DestroyImage( vkRTPass.gWorldPosFlags );
	VK_RT_DestroyImage( vkRTPass.gMotionGeoN );
	VK_RT_DestroyImage( vkRTPass.gDepth );
	VK_RT_DestroyImage( vkRTPass.rawDiff );
	VK_RT_DestroyImage( vkRTPass.rawSpec );
	VK_RT_DestroyImage( vkRTPass.rawIndirect );
	VK_RT_DestroyImage( vkRTPass.rawSH1 );
	VK_RT_DestroyImage( vkRTPass.tempGrad[ 0 ] );
	VK_RT_DestroyImage( vkRTPass.tempGrad[ 1 ] );
	VK_RT_DestroyImage( vkRTPass.tempDiff[ 0 ] );
	VK_RT_DestroyImage( vkRTPass.tempDiff[ 1 ] );
	VK_RT_DestroyImage( vkRTPass.tempSpec[ 0 ] );
	VK_RT_DestroyImage( vkRTPass.tempSpec[ 1 ] );
	VK_RT_DestroyImage( vkRTPass.tempSH1[ 0 ] );
	VK_RT_DestroyImage( vkRTPass.tempSH1[ 1 ] );
	VK_RT_DestroyImage( vkRTPass.moments[ 0 ] );
	VK_RT_DestroyImage( vkRTPass.moments[ 1 ] );
	VK_RT_DestroyImage( vkRTPass.compositeOut );
	VK_RT_DestroyImage( vkRTPass.upscaleOut );
	VK_RT_DestroyImage( vkRTPass.accumRef );
	VK_RT_DestroyImage( vkRTPass.dummyRead );
	VK_RT_DestroyImage( vkRTPass.dummyStorage );
	VK_RT_DestroyImage( vkRTPass.dummyAccum );

	for ( int i = 0; i < 2; ++i ) {
		if ( vkRTPass.reservoirBufs[ i ] != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkRTPass.reservoirBufs[ i ], vkRTPass.reservoirAllocs[ i ] );
		}
		vkRTPass.reservoirBufs[ i ] = VK_NULL_HANDLE;
		vkRTPass.reservoirAllocs[ i ] = VK_NULL_HANDLE;
	}
	if ( vkRTPass.dummyReservoirBuf != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
		vmaDestroyBuffer( vkCtx.allocator, vkRTPass.dummyReservoirBuf, vkRTPass.dummyReservoirAlloc );
	}
	vkRTPass.dummyReservoirBuf = VK_NULL_HANDLE;
	vkRTPass.dummyReservoirAlloc = VK_NULL_HANDLE;
	vkRTPass.reservoirsInitialized = false;
	vkRTPass.width = 0;
	vkRTPass.height = 0;
	vkRTPass.gradWidth = 0;
	vkRTPass.gradHeight = 0;
	vkRTPass.totalImageBytes = 0;
	vkRTPass.reservoirBytes = 0;
	vkRTPass.historyValid = false;
	vkRTPass.svgfHistoryValid = false;
	vkRTPass.extraHistoryValid = false;
	vkRTPass.hasPrevViewMats = false;
	vkRTPrevEntityHistory.clear();
	vkRTNextEntityHistory.clear();
	memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
	memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
	vkRTPass.activeCompCmd = VK_NULL_HANDLE;
	vkRTPass.lastCompPipe = VK_NULL_HANDLE;
	vkRTPass.lastCompSceneSet = VK_NULL_HANDLE;
}

static bool VK_RT_EnsureReservoirs( void ) {
	if ( vkRTPass.reservoirBufs[ 0 ] != VK_NULL_HANDLE ) {
		return true;
	}
	if ( vkRTPass.width == 0 || vkRTPass.height == 0 ) {
		return false;
	}
	const VkDeviceSize resSize = static_cast<VkDeviceSize>( vkRTPass.width ) * static_cast<VkDeviceSize>( vkRTPass.height ) * 32ull;
	for ( int i = 0; i < 2; ++i ) {
		VkBufferCreateInfo bci = {};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = resSize;
		bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VmaAllocationCreateInfo aci = {};
		aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if ( vmaCreateBuffer( vkCtx.allocator, &bci, &aci, &vkRTPass.reservoirBufs[ i ], &vkRTPass.reservoirAllocs[ i ], NULL ) != VK_SUCCESS ) {
			for ( int j = 0; j < i; ++j ) {
				vmaDestroyBuffer( vkCtx.allocator, vkRTPass.reservoirBufs[ j ], vkRTPass.reservoirAllocs[ j ] );
				vkRTPass.reservoirBufs[ j ] = VK_NULL_HANDLE;
				vkRTPass.reservoirAllocs[ j ] = VK_NULL_HANDLE;
			}
			vkRTPass.reservoirBytes = 0;
			return false;
		}
		vkRTPass.reservoirBytes += resSize;
	}
	vkRTPass.reservoirsInitialized = false;
	return true;
}

static bool VK_RT_EnsureLazyImage( vkRTImage_t &img, VkFormat fmt ) {
	if ( img.image != VK_NULL_HANDLE ) {
		return true;
	}
	if ( vkRTPass.width == 0 || vkRTPass.height == 0 ) {
		return false;
	}
	return VK_RT_CreateImage( img, vkRTPass.width, vkRTPass.height, fmt,
			VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT );
}

// Allocate/resize native-resolution output image (for sub-native upscale or Mode 1 half-res composite, RT-11)
static bool VK_RT_EnsureNativeImage( vkRTImage_t &img, uint32_t nativeW, uint32_t nativeH, VkFormat fmt ) {
	if ( nativeW == 0u || nativeH == 0u ) {
		return false;
	}
	if ( img.image != VK_NULL_HANDLE && img.width == nativeW && img.height == nativeH ) {
		return true;
	}
	if ( img.image != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
		vkDeviceWaitIdle( vkCtx.device );
		VK_RT_DestroyImage( img );
		memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
		memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
	}
	return VK_RT_CreateImage( img, nativeW, nativeH, fmt,
			VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT );
}

// Lazy-allocate the 3 RGBA16F SH1 / Hybrid-GI SVGF targets only when active (RT-10; a-trous aliases rawSH1/tempSH1[prevH])
static bool VK_RT_EnsureExtraTargets( void ) {
	if ( vkRTPass.rawSH1.image != VK_NULL_HANDLE && vkRTPass.tempSH1[ 0 ].image != VK_NULL_HANDLE
			&& vkRTPass.tempSH1[ 1 ].image != VK_NULL_HANDLE ) {
		return true;
	}
	bool ok = VK_RT_EnsureLazyImage( vkRTPass.rawSH1, VK_FORMAT_R16G16B16A16_SFLOAT )
		&& VK_RT_EnsureLazyImage( vkRTPass.tempSH1[ 0 ], VK_FORMAT_R16G16B16A16_SFLOAT )
		&& VK_RT_EnsureLazyImage( vkRTPass.tempSH1[ 1 ], VK_FORMAT_R16G16B16A16_SFLOAT );
	if ( ok ) {
		vkRTPass.extraHistoryValid = false;
	}
	return ok;
}

static bool VK_RT_EnsureTargets( uint32_t w, uint32_t h ) {
	if ( w == 0 || h == 0 ) {
		return false;
	}
	if ( vkRTPass.width == w && vkRTPass.height == h ) {
		return true;
	}
	if ( ( vkRTPass.width != 0 || vkRTPass.height != 0 ) && vkCtx.device != VK_NULL_HANDLE ) {
		// Wait for any in-flight command buffers referencing the old-size RT
		// images and reservoir buffers before destroying them.
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "ray tracing target resize idle wait" );
			return false;
		}
	}
	VK_RT_DestroyTargets();

	const VkImageUsageFlags gbufUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	const VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	const VkImageUsageFlags rwUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

	const uint32_t gW = Max( 1u, ( w + 2u ) / 3u );
	const uint32_t gH = Max( 1u, ( h + 2u ) / 3u );

	bool ok = true;
	ok = ok && VK_RT_CreateImage( vkRTPass.gAlbedoMetal, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gNormalRough[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gNormalRough[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gEmissiveFlags, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gWorldPosFlags, w, h, VK_FORMAT_R32G32B32A32_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gMotionGeoN, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gDepth, w, h, VK_FORMAT_D32_SFLOAT, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT );

	ok = ok && VK_RT_CreateImage( vkRTPass.rawDiff, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.rawSpec, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempGrad[ 0 ], gW, gH, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempGrad[ 1 ], gW, gH, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempDiff[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempDiff[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempSpec[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempSpec[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.moments[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.moments[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.compositeOut, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	// The 1x1 fallbacks are cleared to zero before their first use (VK_RT_InitDummyImages).
	const VkImageUsageFlags dummyUsage = rwUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ok = ok && VK_RT_CreateImage( vkRTPass.dummyRead, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT, dummyUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.dummyStorage, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT, dummyUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.dummyAccum, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, dummyUsage, VK_IMAGE_ASPECT_COLOR_BIT );

	// 64-byte dummy reservoir SSBO used when ReSTIR-DI is inactive (saves 84-190 MiB in Hybrid mode)
	if ( ok ) {
		VkBufferCreateInfo bci = {};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = 64ull;
		bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VmaAllocationCreateInfo aci = {};
		aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if ( vmaCreateBuffer( vkCtx.allocator, &bci, &aci, &vkRTPass.dummyReservoirBuf, &vkRTPass.dummyReservoirAlloc, NULL ) != VK_SUCCESS ) {
			ok = false;
		}
	}

	if ( !ok ) {
		VK_RT_DestroyTargets();
		return false;
	}
	vkRTPass.width = w;
	vkRTPass.height = h;
	vkRTPass.gradWidth = gW;
	vkRTPass.gradHeight = gH;
	vkRTPass.historyIdx = 0;
	vkRTPass.historyValid = false;
	vkRTPass.svgfHistoryValid = false;
	vkRTPass.hasPrevViewMats = false;
	return true;
}

static VkShaderModule VK_RT_CreateShaderModule( const unsigned char *spv, unsigned int size ) {
	VkShaderModuleCreateInfo ci = {};
	ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	ci.codeSize = size;
	ci.pCode = reinterpret_cast<const uint32_t *>( spv );
	VkShaderModule mod = VK_NULL_HANDLE;
	if ( vkCreateShaderModule( vkCtx.device, &ci, NULL, &mod ) != VK_SUCCESS ) {
		return VK_NULL_HANDLE;
	}
	return mod;
}

static VkPipeline VK_RT_CreateComputePipeline( VkShaderModule mod ) {
	if ( mod == VK_NULL_HANDLE || vkRTPass.compPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkComputePipelineCreateInfo ci = {};
	ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
	ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	ci.stage.module = mod;
	ci.stage.pName = "main";
	ci.layout = vkRTPass.compPipelineLayout;
	VkPipeline pipe = VK_NULL_HANDLE;
	const auto t0 = std::chrono::steady_clock::now();
	const VkResult r = vkCreateComputePipelines( vkCtx.device, vkCtx.pipelineCache, 1, &ci, NULL, &pipe );
	VK_Device_RecordPipelineCreation( static_cast<uint64>(
		std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - t0 ).count() ) );
	return r == VK_SUCCESS ? pipe : VK_NULL_HANDLE;
}

static VkPipeline VK_RT_CreateGBufferPipeline( bool withPrevPos ) {
	VkShaderModule vMod = withPrevPos ? vkRTPass.gbufPrevVertMod : vkRTPass.gbufVertMod;
	if ( vMod == VK_NULL_HANDLE || vkRTPass.gbufFragMod == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkPipelineShaderStageCreateInfo stages[ 2 ] = {};
	stages[ 0 ].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[ 0 ].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[ 0 ].module = vMod;
	stages[ 0 ].pName = "main";
	stages[ 1 ].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[ 1 ].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[ 1 ].module = vkRTPass.gbufFragMod;
	stages[ 1 ].pName = "main";

	// Standard idDrawVert vertex input (binding 0), plus optional idVec3 previous position stream (binding 1)
	VkVertexInputBindingDescription bindings[ 2 ] = {};
	bindings[ 0 ].binding = 0;
	bindings[ 0 ].stride = sizeof( idDrawVert );
	bindings[ 0 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	bindings[ 1 ].binding = 1;
	bindings[ 1 ].stride = sizeof( idVec3 );
	bindings[ 1 ].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	VkVertexInputAttributeDescription attrs[ 7 ] = {};
	attrs[ 0 ] = { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof( idDrawVert, xyz ) };
	attrs[ 1 ] = { 1, 0, VK_FORMAT_R8G8B8A8_UNORM,   offsetof( idDrawVert, color ) };
	attrs[ 2 ] = { 2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof( idDrawVert, normal ) };
	attrs[ 3 ] = { 3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof( idDrawVert, tangents[ 0 ] ) };
	attrs[ 4 ] = { 4, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof( idDrawVert, tangents[ 1 ] ) };
	attrs[ 5 ] = { 5, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof( idDrawVert, st ) };
	attrs[ 6 ] = { 6, 1, VK_FORMAT_R32G32B32_SFLOAT, 0 };

	VkPipelineVertexInputStateCreateInfo vi = {};
	vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vi.vertexBindingDescriptionCount = withPrevPos ? 2u : 1u;
	vi.pVertexBindingDescriptions = bindings;
	vi.vertexAttributeDescriptionCount = withPrevPos ? 7u : 6u;
	vi.pVertexAttributeDescriptions = attrs;

	VkPipelineInputAssemblyStateCreateInfo ia = {};
	ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

	VkPipelineViewportStateCreateInfo vp = {};
	vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	vp.viewportCount = 1;
	vp.scissorCount = 1;
	VkPipelineViewportDepthClipControlCreateInfoEXT dcc = {};
	dcc.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT;
	dcc.negativeOneToOne = VK_TRUE;
	if ( vkCtx.depthClipNegativeOneToOne ) {
		vp.pNext = &dcc;
	}

	VkPipelineRasterizationStateCreateInfo ras = {};
	ras.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	ras.polygonMode = VK_POLYGON_MODE_FILL;
	ras.cullMode = VK_CULL_MODE_NONE;
	ras.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	ras.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo ms = {};
	ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo ds = {};
	ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	ds.depthTestEnable = VK_TRUE;
	ds.depthWriteEnable = VK_TRUE;
	ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

	VkPipelineColorBlendAttachmentState blends[ 5 ];
	memset( blends, 0, sizeof( blends ) );
	for ( int i = 0; i < 5; ++i ) {
		blends[ i ].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	}
	VkPipelineColorBlendStateCreateInfo cb = {};
	cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	cb.attachmentCount = 5;
	cb.pAttachments = blends;

	const VkDynamicState dynStates[] = {
		VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
		VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
		VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
		VK_DYNAMIC_STATE_DEPTH_COMPARE_OP
	};
	VkPipelineDynamicStateCreateInfo dyn = {};
	dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dyn.dynamicStateCount = static_cast<uint32_t>( sizeof( dynStates ) / sizeof( dynStates[ 0 ] ) );
	dyn.pDynamicStates = dynStates;

	const VkFormat colorFmts[ 5 ] = {
		VK_FORMAT_R16G16B16A16_SFLOAT,
		VK_FORMAT_R16G16B16A16_SFLOAT,
		VK_FORMAT_R16G16B16A16_SFLOAT,
		VK_FORMAT_R32G32B32A32_SFLOAT,
		VK_FORMAT_R16G16B16A16_SFLOAT
	};
	VkPipelineRenderingCreateInfo rend = {};
	rend.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
	rend.colorAttachmentCount = 5;
	rend.pColorAttachmentFormats = colorFmts;
	rend.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

	VkGraphicsPipelineCreateInfo gpci = {};
	gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	gpci.pNext = &rend;
	gpci.stageCount = 2;
	gpci.pStages = stages;
	gpci.pVertexInputState = &vi;
	gpci.pInputAssemblyState = &ia;
	gpci.pViewportState = &vp;
	gpci.pRasterizationState = &ras;
	gpci.pMultisampleState = &ms;
	gpci.pDepthStencilState = &ds;
	gpci.pColorBlendState = &cb;
	gpci.pDynamicState = &dyn;
	gpci.layout = VK_Exec_InteractionPipelineLayout();

	VkPipeline pipe = VK_NULL_HANDLE;
	const auto t0 = std::chrono::steady_clock::now();
	const VkResult r = vkCreateGraphicsPipelines( vkCtx.device, vkCtx.pipelineCache, 1, &gpci, NULL, &pipe );
	VK_Device_RecordPipelineCreation( static_cast<uint64>(
		std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - t0 ).count() ) );
	return r == VK_SUCCESS ? pipe : VK_NULL_HANDLE;
}

void VK_RT_InitPasses( void ) {
	if ( vkRTPass.initialized || vkCtx.device == VK_NULL_HANDLE ) {
		return;
	}
	memset( &vkRTPass, 0, sizeof( vkRTPass ) );

	auto failPasses = []( const char *reason ) {
		common->Warning( "Vulkan RT: %s", reason );
		VK_RT_ShutdownPasses();
	};

	VkSamplerCreateInfo sci = {};
	sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
	sci.magFilter = VK_FILTER_NEAREST;
	sci.minFilter = VK_FILTER_NEAREST;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkRTPass.pointSampler ) != VK_SUCCESS ) {
		failPasses( "failed to create RT pass point sampler" );
		return;
	}

	sci.magFilter = VK_FILTER_LINEAR;
	sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkRTPass.linearSampler ) != VK_SUCCESS ) {
		failPasses( "failed to create RT pass linear sampler" );
		return;
	}

	// Load all compiled SPIR-V RT shader modules
	vkRTPass.gbufVertMod         = VK_RT_CreateShaderModule( vk_rt_gbuffer_vert_spv, vk_rt_gbuffer_vert_spv_size );
	vkRTPass.gbufPrevVertMod     = VK_RT_CreateShaderModule( vk_rt_gbuffer_prev_vert_spv, vk_rt_gbuffer_prev_vert_spv_size );
	vkRTPass.gbufFragMod         = VK_RT_CreateShaderModule( vk_rt_gbuffer_frag_spv, vk_rt_gbuffer_frag_spv_size );
	vkRTPass.shadowVertMod       = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_vert_spv, vk_interaction_rt_shadow_vert_spv_size );
	vkRTPass.shadowFragMod       = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_frag_spv, vk_interaction_rt_shadow_frag_spv_size );
	vkRTPass.skinPackCompMod     = VK_RT_CreateShaderModule( vk_rt_skin_pack_comp_spv, vk_rt_skin_pack_comp_spv_size );
	vkRTPass.lightGridCompMod    = VK_RT_CreateShaderModule( vk_rt_light_grid_comp_spv, vk_rt_light_grid_comp_spv_size );
	vkRTPass.irradCacheCompMod   = VK_RT_CreateShaderModule( vk_rt_irradiance_cache_comp_spv, vk_rt_irradiance_cache_comp_spv_size );
	vkRTPass.aoCompMod           = VK_RT_CreateShaderModule( vk_rt_ao_comp_spv, vk_rt_ao_comp_spv_size );
	vkRTPass.reflCompMod         = VK_RT_CreateShaderModule( vk_rt_reflections_comp_spv, vk_rt_reflections_comp_spv_size );
	vkRTPass.restirCompMod       = VK_RT_CreateShaderModule( vk_rt_restir_di_comp_spv, vk_rt_restir_di_comp_spv_size );
	vkRTPass.pathtraceCompMod    = VK_RT_CreateShaderModule( vk_rt_pathtrace_comp_spv, vk_rt_pathtrace_comp_spv_size );
	vkRTPass.temporalGradCompMod = VK_RT_CreateShaderModule( vk_rt_temporal_grad_comp_spv, vk_rt_temporal_grad_comp_spv_size );
	vkRTPass.temporalCompMod     = VK_RT_CreateShaderModule( vk_rt_denoise_temporal_comp_spv, vk_rt_denoise_temporal_comp_spv_size );
	vkRTPass.atrousCompMod       = VK_RT_CreateShaderModule( vk_rt_denoise_atrous_comp_spv, vk_rt_denoise_atrous_comp_spv_size );
	vkRTPass.compositeCompMod    = VK_RT_CreateShaderModule( vk_rt_composite_comp_spv, vk_rt_composite_comp_spv_size );
	vkRTPass.upscaleCompMod      = VK_RT_CreateShaderModule( vk_rt_upscale_comp_spv, vk_rt_upscale_comp_spv_size );

	if ( vkRTPass.gbufVertMod == VK_NULL_HANDLE || vkRTPass.gbufPrevVertMod == VK_NULL_HANDLE
			|| vkRTPass.gbufFragMod == VK_NULL_HANDLE
			|| vkRTPass.shadowVertMod == VK_NULL_HANDLE || vkRTPass.shadowFragMod == VK_NULL_HANDLE
			|| vkRTPass.skinPackCompMod == VK_NULL_HANDLE
			|| vkRTPass.lightGridCompMod == VK_NULL_HANDLE || vkRTPass.irradCacheCompMod == VK_NULL_HANDLE
			|| vkRTPass.aoCompMod == VK_NULL_HANDLE || vkRTPass.reflCompMod == VK_NULL_HANDLE
			|| vkRTPass.restirCompMod == VK_NULL_HANDLE || vkRTPass.pathtraceCompMod == VK_NULL_HANDLE
			|| vkRTPass.temporalGradCompMod == VK_NULL_HANDLE
			|| vkRTPass.temporalCompMod == VK_NULL_HANDLE || vkRTPass.atrousCompMod == VK_NULL_HANDLE
			|| vkRTPass.compositeCompMod == VK_NULL_HANDLE || vkRTPass.upscaleCompMod == VK_NULL_HANDLE ) {
		failPasses( "failed to create one or more RT shader modules" );
		return;
	}

	// Hybrid shadow interaction pipeline layout: sets 0..5 single image, set 6 interUBO, set 7 rtSceneSetLayout
	{
		VkDescriptorSetLayout imgLayout = VK_Exec_SingleImageSetLayout();
		VkDescriptorSetLayout uboLayout = VK_Exec_InteractionUniformSetLayout();
		VkDescriptorSetLayout rtLayout  = VK_RT_GetSceneSetLayout();
		if ( imgLayout == VK_NULL_HANDLE || uboLayout == VK_NULL_HANDLE || rtLayout == VK_NULL_HANDLE ) {
			failPasses( "missing descriptor set layouts for RT hybrid shadow pipeline layout" );
			return;
		}
		VkDescriptorSetLayout sets[ 8 ] = {
			imgLayout, imgLayout, imgLayout, imgLayout, imgLayout, imgLayout,
			uboLayout, rtLayout
		};
		VkPushConstantRange push = {};
		push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		push.size = 128;
		VkPipelineLayoutCreateInfo plci = {};
		plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		plci.setLayoutCount = 8;
		plci.pSetLayouts = sets;
		plci.pushConstantRangeCount = 1;
		plci.pPushConstantRanges = &push;
		if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkRTPass.shadowInterLayout ) != VK_SUCCESS ) {
			failPasses( "failed to create RT hybrid shadow pipeline layout" );
			return;
		}
	}

	// Shared compute pass Set 1 layout (bindings 0..11 sampled, 12..16 storage images, 17..18 SSBOs)
	{
		VkDescriptorSetLayoutBinding bindings[ 19 ];
		memset( bindings, 0, sizeof( bindings ) );
		for ( uint32_t i = 0; i < 12; ++i ) {
			bindings[ i ].binding = i;
			bindings[ i ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			bindings[ i ].descriptorCount = 1;
			bindings[ i ].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		}
		for ( uint32_t i = 12; i < 17; ++i ) {
			bindings[ i ].binding = i;
			bindings[ i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			bindings[ i ].descriptorCount = 1;
			bindings[ i ].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		}
		for ( uint32_t i = 17; i < 19; ++i ) {
			bindings[ i ].binding = i;
			bindings[ i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			bindings[ i ].descriptorCount = 1;
			bindings[ i ].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		}
		VkDescriptorSetLayoutCreateInfo dslci = {};
		dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		dslci.bindingCount = 19;
		dslci.pBindings = bindings;
		if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkRTPass.passSetLayout ) != VK_SUCCESS ) {
			failPasses( "failed to create RT pass descriptor set layout" );
			return;
		}

		VkDescriptorSetLayout compSets[ 2 ] = { VK_RT_GetSceneSetLayout(), vkRTPass.passSetLayout };
		VkPushConstantRange push = {};
		push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		push.size = sizeof( vkRTPassPush_t );
		VkPipelineLayoutCreateInfo plci = {};
		plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		plci.setLayoutCount = 2;
		plci.pSetLayouts = compSets;
		plci.pushConstantRangeCount = 1;
		plci.pPushConstantRanges = &push;
		if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkRTPass.compPipelineLayout ) != VK_SUCCESS ) {
			failPasses( "failed to create RT compute pipeline layout" );
			return;
		}

		VkDescriptorPoolSize sizes[ 3 ] = {
			{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (uint32_t)RT_MAX_PASS_SETS_PER_SLOT * 12u },
			{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          (uint32_t)RT_MAX_PASS_SETS_PER_SLOT * 5u },
			{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         (uint32_t)RT_MAX_PASS_SETS_PER_SLOT * 2u }
		};
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
			VkDescriptorPoolCreateInfo dpci = {};
			dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			dpci.maxSets = RT_MAX_PASS_SETS_PER_SLOT;
			dpci.poolSizeCount = 3;
			dpci.pPoolSizes = sizes;
			if ( vkCreateDescriptorPool( vkCtx.device, &dpci, NULL, &vkRTPass.passPools[ s ] ) != VK_SUCCESS ) {
				failPasses( "failed to create RT pass descriptor pool" );
				return;
			}
			VkDescriptorSetLayout layouts[ RT_MAX_PASS_SETS_PER_SLOT ];
			for ( int i = 0; i < RT_MAX_PASS_SETS_PER_SLOT; ++i ) layouts[ i ] = vkRTPass.passSetLayout;
			VkDescriptorSetAllocateInfo dsai = {};
			dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			dsai.descriptorPool = vkRTPass.passPools[ s ];
			dsai.descriptorSetCount = RT_MAX_PASS_SETS_PER_SLOT;
			dsai.pSetLayouts = layouts;
			if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, vkRTPass.passSets[ s ] ) != VK_SUCCESS ) {
				failPasses( "failed to allocate RT pass descriptor sets" );
				return;
			}
		}

		// Present single-image descriptor sets (Set 0 of gui pipeline)
		VkDescriptorPoolSize pSize = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, (uint32_t)VK_FRAMES_IN_FLIGHT };
		VkDescriptorPoolCreateInfo ppci = {};
		ppci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		ppci.maxSets = (uint32_t)VK_FRAMES_IN_FLIGHT;
		ppci.poolSizeCount = 1;
		ppci.pPoolSizes = &pSize;
		if ( vkCreateDescriptorPool( vkCtx.device, &ppci, NULL, &vkRTPass.presentPool ) != VK_SUCCESS ) {
			failPasses( "failed to create RT present descriptor pool" );
			return;
		}
		VkDescriptorSetLayout imgLayout = VK_Exec_SingleImageSetLayout();
		if ( imgLayout == VK_NULL_HANDLE ) {
			failPasses( "missing single-image descriptor set layout for RT present" );
			return;
		}
		VkDescriptorSetLayout pLayouts[ VK_FRAMES_IN_FLIGHT ];
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) pLayouts[ s ] = imgLayout;
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkRTPass.presentPool;
		dsai.descriptorSetCount = (uint32_t)VK_FRAMES_IN_FLIGHT;
		dsai.pSetLayouts = pLayouts;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, vkRTPass.presentSets ) != VK_SUCCESS ) {
			failPasses( "failed to allocate RT present descriptor sets" );
			return;
		}
	}

	// Dedicated 2-SSBO GPU skinning -> RTVertex pack pipeline (RT-11)
	{
		VkDescriptorSetLayoutBinding sb[ 2 ] = {};
		sb[ 0 ].binding = 0;
		sb[ 0 ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		sb[ 0 ].descriptorCount = 1;
		sb[ 0 ].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		sb[ 1 ].binding = 1;
		sb[ 1 ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		sb[ 1 ].descriptorCount = 1;
		sb[ 1 ].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		VkDescriptorSetLayoutCreateInfo dslci = {};
		dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		dslci.bindingCount = 2;
		dslci.pBindings = sb;
		if ( vkCreateDescriptorSetLayout( vkCtx.device, &dslci, NULL, &vkRTPass.skinPackSetLayout ) != VK_SUCCESS ) {
			failPasses( "failed to create RT skin pack descriptor set layout" );
			return;
		}
		VkPushConstantRange push = {};
		push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
		push.size = 16;
		VkPipelineLayoutCreateInfo plci = {};
		plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		plci.setLayoutCount = 1;
		plci.pSetLayouts = &vkRTPass.skinPackSetLayout;
		plci.pushConstantRangeCount = 1;
		plci.pPushConstantRanges = &push;
		if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkRTPass.skinPackPipeLayout ) != VK_SUCCESS ) {
			failPasses( "failed to create RT skin pack pipeline layout" );
			return;
		}
		VkDescriptorPoolSize spSize = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (uint32_t)VK_FRAMES_IN_FLIGHT * 2u };
		VkDescriptorPoolCreateInfo dpci = {};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.maxSets = (uint32_t)VK_FRAMES_IN_FLIGHT;
		dpci.poolSizeCount = 1;
		dpci.pPoolSizes = &spSize;
		if ( vkCreateDescriptorPool( vkCtx.device, &dpci, NULL, &vkRTPass.skinPackPool ) != VK_SUCCESS ) {
			failPasses( "failed to create RT skin pack descriptor pool" );
			return;
		}
		VkDescriptorSetLayout spLayouts[ VK_FRAMES_IN_FLIGHT ];
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) spLayouts[ s ] = vkRTPass.skinPackSetLayout;
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkRTPass.skinPackPool;
		dsai.descriptorSetCount = (uint32_t)VK_FRAMES_IN_FLIGHT;
		dsai.pSetLayouts = spLayouts;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, vkRTPass.skinPackSets ) != VK_SUCCESS ) {
			failPasses( "failed to allocate RT skin pack descriptor sets" );
			return;
		}
		VkComputePipelineCreateInfo cpci = {};
		cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cpci.stage.module = vkRTPass.skinPackCompMod;
		cpci.stage.pName = "main";
		cpci.layout = vkRTPass.skinPackPipeLayout;
		if ( vkCreateComputePipelines( vkCtx.device, vkCtx.pipelineCache, 1, &cpci, NULL, &vkRTPass.skinPackPipe ) != VK_SUCCESS ) {
			failPasses( "failed to create RT skin pack compute pipeline" );
			return;
		}
	}

	// Build compute pipelines & G-buffer pipelines
	vkRTPass.gbufPipeline     = VK_RT_CreateGBufferPipeline( false );
	vkRTPass.gbufPrevPipeline = VK_RT_CreateGBufferPipeline( true );
	vkRTPass.lightGridPipe    = VK_RT_CreateComputePipeline( vkRTPass.lightGridCompMod );
	vkRTPass.irradCachePipe   = VK_RT_CreateComputePipeline( vkRTPass.irradCacheCompMod );
	vkRTPass.aoPipe           = VK_RT_CreateComputePipeline( vkRTPass.aoCompMod );
	vkRTPass.reflPipe         = VK_RT_CreateComputePipeline( vkRTPass.reflCompMod );
	vkRTPass.restirPipe       = VK_RT_CreateComputePipeline( vkRTPass.restirCompMod );
	vkRTPass.pathtracePipe    = VK_RT_CreateComputePipeline( vkRTPass.pathtraceCompMod );
	vkRTPass.temporalGradPipe = VK_RT_CreateComputePipeline( vkRTPass.temporalGradCompMod );
	vkRTPass.temporalPipe     = VK_RT_CreateComputePipeline( vkRTPass.temporalCompMod );
	vkRTPass.atrousPipe       = VK_RT_CreateComputePipeline( vkRTPass.atrousCompMod );
	vkRTPass.compositePipe    = VK_RT_CreateComputePipeline( vkRTPass.compositeCompMod );
	vkRTPass.upscalePipe      = VK_RT_CreateComputePipeline( vkRTPass.upscaleCompMod );

	if ( vkRTPass.gbufPipeline == VK_NULL_HANDLE || vkRTPass.gbufPrevPipeline == VK_NULL_HANDLE
			|| vkRTPass.lightGridPipe == VK_NULL_HANDLE || vkRTPass.irradCachePipe == VK_NULL_HANDLE
			|| vkRTPass.aoPipe == VK_NULL_HANDLE
			|| vkRTPass.reflPipe == VK_NULL_HANDLE || vkRTPass.restirPipe == VK_NULL_HANDLE
			|| vkRTPass.pathtracePipe == VK_NULL_HANDLE || vkRTPass.temporalGradPipe == VK_NULL_HANDLE
			|| vkRTPass.temporalPipe == VK_NULL_HANDLE
			|| vkRTPass.atrousPipe == VK_NULL_HANDLE || vkRTPass.compositePipe == VK_NULL_HANDLE
			|| vkRTPass.upscalePipe == VK_NULL_HANDLE ) {
		failPasses( "failed to create one or more RT pipelines" );
		return;
	}

	vkRTPass.initialized = true;
}

void VK_RT_InvalidateShadowPipelines( void ) {
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		vkRTPass.shadowInterPipelineOpaque = VK_NULL_HANDLE;
		vkRTPass.shadowInterPipelineTrans = VK_NULL_HANDLE;
		return;
	}
	if ( vkRTPass.shadowInterPipelineOpaque != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkRTPass.shadowInterPipelineOpaque, NULL );
		vkRTPass.shadowInterPipelineOpaque = VK_NULL_HANDLE;
	}
	if ( vkRTPass.shadowInterPipelineTrans != VK_NULL_HANDLE ) {
		vkDestroyPipeline( vkCtx.device, vkRTPass.shadowInterPipelineTrans, NULL );
		vkRTPass.shadowInterPipelineTrans = VK_NULL_HANDLE;
	}
}

void VK_RT_ShutdownPasses( void ) {
	VK_RT_DestroyTargets();
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		VK_RT_InvalidateShadowPipelines();
		auto destroyPipe = []( VkPipeline &p ) {
			if ( p != VK_NULL_HANDLE ) { vkDestroyPipeline( vkCtx.device, p, NULL ); p = VK_NULL_HANDLE; }
		};
		auto destroyMod = []( VkShaderModule &m ) {
			if ( m != VK_NULL_HANDLE ) { vkDestroyShaderModule( vkCtx.device, m, NULL ); m = VK_NULL_HANDLE; }
		};
		destroyPipe( vkRTPass.gbufPipeline );
		destroyPipe( vkRTPass.gbufPrevPipeline );
		destroyPipe( vkRTPass.skinPackPipe );
		destroyPipe( vkRTPass.lightGridPipe );
		destroyPipe( vkRTPass.irradCachePipe );
		destroyPipe( vkRTPass.aoPipe );
		destroyPipe( vkRTPass.reflPipe );
		destroyPipe( vkRTPass.restirPipe );
		destroyPipe( vkRTPass.pathtracePipe );
		destroyPipe( vkRTPass.temporalGradPipe );
		destroyPipe( vkRTPass.temporalPipe );
		destroyPipe( vkRTPass.atrousPipe );
		destroyPipe( vkRTPass.compositePipe );
		destroyPipe( vkRTPass.upscalePipe );

		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
			if ( vkRTPass.passPools[ s ] != VK_NULL_HANDLE ) {
				vkDestroyDescriptorPool( vkCtx.device, vkRTPass.passPools[ s ], NULL );
				vkRTPass.passPools[ s ] = VK_NULL_HANDLE;
			}
		}
		if ( vkRTPass.presentPool != VK_NULL_HANDLE ) {
			vkDestroyDescriptorPool( vkCtx.device, vkRTPass.presentPool, NULL );
			vkRTPass.presentPool = VK_NULL_HANDLE;
		}
		if ( vkRTPass.skinPackPool != VK_NULL_HANDLE ) {
			vkDestroyDescriptorPool( vkCtx.device, vkRTPass.skinPackPool, NULL );
			vkRTPass.skinPackPool = VK_NULL_HANDLE;
		}
		if ( vkRTPass.skinPackPipeLayout != VK_NULL_HANDLE ) {
			vkDestroyPipelineLayout( vkCtx.device, vkRTPass.skinPackPipeLayout, NULL );
			vkRTPass.skinPackPipeLayout = VK_NULL_HANDLE;
		}
		if ( vkRTPass.skinPackSetLayout != VK_NULL_HANDLE ) {
			vkDestroyDescriptorSetLayout( vkCtx.device, vkRTPass.skinPackSetLayout, NULL );
			vkRTPass.skinPackSetLayout = VK_NULL_HANDLE;
		}
		if ( vkRTPass.compPipelineLayout != VK_NULL_HANDLE ) {
			vkDestroyPipelineLayout( vkCtx.device, vkRTPass.compPipelineLayout, NULL );
			vkRTPass.compPipelineLayout = VK_NULL_HANDLE;
		}
		if ( vkRTPass.passSetLayout != VK_NULL_HANDLE ) {
			vkDestroyDescriptorSetLayout( vkCtx.device, vkRTPass.passSetLayout, NULL );
			vkRTPass.passSetLayout = VK_NULL_HANDLE;
		}
		if ( vkRTPass.shadowInterLayout != VK_NULL_HANDLE ) {
			vkDestroyPipelineLayout( vkCtx.device, vkRTPass.shadowInterLayout, NULL );
			vkRTPass.shadowInterLayout = VK_NULL_HANDLE;
		}
		destroyMod( vkRTPass.gbufVertMod );
		destroyMod( vkRTPass.gbufPrevVertMod );
		destroyMod( vkRTPass.gbufFragMod );
		destroyMod( vkRTPass.shadowVertMod );
		destroyMod( vkRTPass.shadowFragMod );
		destroyMod( vkRTPass.skinPackCompMod );
		destroyMod( vkRTPass.lightGridCompMod );
		destroyMod( vkRTPass.irradCacheCompMod );
		destroyMod( vkRTPass.aoCompMod );
		destroyMod( vkRTPass.reflCompMod );
		destroyMod( vkRTPass.restirCompMod );
		destroyMod( vkRTPass.pathtraceCompMod );
		destroyMod( vkRTPass.temporalGradCompMod );
		destroyMod( vkRTPass.temporalCompMod );
		destroyMod( vkRTPass.atrousCompMod );
		destroyMod( vkRTPass.compositeCompMod );
		destroyMod( vkRTPass.upscaleCompMod );

		if ( vkRTPass.pointSampler != VK_NULL_HANDLE ) {
			vkDestroySampler( vkCtx.device, vkRTPass.pointSampler, NULL );
			vkRTPass.pointSampler = VK_NULL_HANDLE;
		}
		if ( vkRTPass.linearSampler != VK_NULL_HANDLE ) {
			vkDestroySampler( vkCtx.device, vkRTPass.linearSampler, NULL );
			vkRTPass.linearSampler = VK_NULL_HANDLE;
		}
	}
	memset( &vkRTPass, 0, sizeof( vkRTPass ) );
}

void VK_RT_ResetPassHistory( void ) {
	vkRTPass.historyValid = false;
	vkRTPass.svgfHistoryValid = false;
	vkRTPass.extraHistoryValid = false;
	vkRTPass.hasPrevViewMats = false;
	vkRTPrevEntityHistory.clear();
	vkRTNextEntityHistory.clear();
}

void VK_RT_GetTraceExtent( const viewDef_t *viewDef, uint32_t &outW, uint32_t &outH, float &outScale ) {
	const uint32_t vpW = viewDef != NULL ? static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) ) : 1u;
	const uint32_t vpH = viewDef != NULL ? static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) ) : 1u;
	const int mode = VK_RayTracing_ActiveMode();
	float scale = idMath::ClampFloat( 0.5f, 1.0f, r_rtScale.GetFloat() );
	if ( mode == 2 && r_rtReferenceAccumulate.GetBool() ) {
		scale = 1.0f;
	} else if ( mode == 1 && r_rtHalfResEffects.GetBool() ) {
		scale = Min( scale, 0.5f );
	}
	if ( scale >= 0.995f || vpW <= 64u || vpH <= 64u ) {
		outW = vpW;
		outH = vpH;
		outScale = 1.0f;
		return;
	}
	uint32_t tw = static_cast<uint32_t>( static_cast<float>( vpW ) * scale + 0.5f );
	uint32_t th = static_cast<uint32_t>( static_cast<float>( vpH ) * scale + 0.5f );
	tw = Min( vpW, Max( 64u, ( tw + 1u ) & ~1u ) );
	th = Min( vpH, Max( 64u, ( th + 1u ) & ~1u ) );
	outW = tw;
	outH = th;
	outScale = static_cast<float>( tw ) / static_cast<float>( vpW );
}

void VK_RT_RunSkinPackJobs( VkCommandBuffer cmd, int slot, VkBuffer srcVertexRing,
		VkBuffer dstDynVertBuf, const vkRTGpuPackJob_t *jobs, uint32_t count ) {
	if ( !vkRTPass.initialized || vkRTPass.skinPackPipe == VK_NULL_HANDLE
			|| cmd == VK_NULL_HANDLE || srcVertexRing == VK_NULL_HANDLE || dstDynVertBuf == VK_NULL_HANDLE
			|| jobs == NULL || count == 0u || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return;
	}
	VkDescriptorSet set = vkRTPass.skinPackSets[ slot ];
	if ( vkRTPass.lastSkinPackSrc[ slot ] != srcVertexRing || vkRTPass.lastSkinPackDst[ slot ] != dstDynVertBuf ) {
		VkDescriptorBufferInfo bi[ 2 ] = {
			{ srcVertexRing, 0, VK_WHOLE_SIZE },
			{ dstDynVertBuf, 0, VK_WHOLE_SIZE }
		};
		VkWriteDescriptorSet w[ 2 ] = {};
		for ( int i = 0; i < 2; ++i ) {
			w[ i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			w[ i ].dstSet = set;
			w[ i ].dstBinding = static_cast<uint32_t>( i );
			w[ i ].descriptorCount = 1;
			w[ i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			w[ i ].pBufferInfo = &bi[ i ];
		}
		vkUpdateDescriptorSets( vkCtx.device, 2, w, 0, NULL );
		vkRTPass.lastSkinPackSrc[ slot ] = srcVertexRing;
		vkRTPass.lastSkinPackDst[ slot ] = dstDynVertBuf;
	}

	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.skinPackPipe );
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.skinPackPipeLayout,
			0, 1, &set, 0, NULL );
	for ( uint32_t i = 0u; i < count; ++i ) {
		const uint32_t pc[ 4 ] = { jobs[ i ].srcWordOffset, jobs[ i ].dstVertOffset, jobs[ i ].numVerts, 0u };
		vkCmdPushConstants( cmd, vkRTPass.skinPackPipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( pc ), pc );
		vkCmdDispatch( cmd, ( jobs[ i ].numVerts + 63u ) / 64u, 1u, 1u );
	}
	vkRTPass.activeCompCmd = cmd;
	vkRTPass.lastCompPipe = VK_NULL_HANDLE;
}

bool VK_RT_HasMotionHistory( const viewDef_t *viewDef ) {
	if ( !vkRTPass.hasPrevViewMats || viewDef == NULL ) {
		return false;
	}
	uint32_t traceW = 0, traceH = 0;
	float scale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, traceW, traceH, scale );
	return viewDef->renderWorld == vkRTPass.prevRenderWorld
		&& traceW == vkRTPass.prevViewW && traceH == vkRTPass.prevViewH;
}

void VK_RT_RunLightGridBuild( VkCommandBuffer cmd, int slot ) {
	if ( !vkRTPass.initialized || vkRTPass.lightGridPipe == VK_NULL_HANDLE
			|| cmd == VK_NULL_HANDLE || !r_rtLightGrid.GetBool() ) {
		return;
	}
	VkDescriptorSet sceneSet = VK_RayTracing_SceneDescriptorSet( slot );
	if ( sceneSet == VK_NULL_HANDLE ) {
		return;
	}
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.lightGridPipe );
	const uint32_t zeroDynOff = 0u;
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.compPipelineLayout,
			0, 1, &sceneSet, 1, &zeroDynOff );
	// 3 cascades x (16/4) x (16/4) x (8/4) = (4, 4, 6) = 96 macro-brick workgroups (6,144 cells)
	vkCmdDispatch( cmd,
		RT_LIGHT_GRID_DIM_X / 4u,
		RT_LIGHT_GRID_DIM_Y / 4u,
		( RT_LIGHT_GRID_DIM_Z / 4u ) * RT_LIGHT_GRID_CASCADES );
	vkRTPass.activeCompCmd = cmd;
	vkRTPass.lastCompPipe = vkRTPass.lightGridPipe;
	vkRTPass.lastCompSceneSet = sceneSet;
	VK_RT_ComputeBarrier( cmd );
}

void VK_RT_RunIrradianceCacheResolve( VkCommandBuffer cmd, int slot ) {
	if ( !vkRTPass.initialized || vkRTPass.irradCachePipe == VK_NULL_HANDLE
			|| cmd == VK_NULL_HANDLE || !r_rtIrradianceCache.GetBool() ) {
		return;
	}
	VkDescriptorSet sceneSet = VK_RayTracing_SceneDescriptorSet( slot );
	if ( sceneSet == VK_NULL_HANDLE ) {
		return;
	}
	// Ensure all atomic deposits from pathtrace / Hybrid GI are visible before resolve
	VK_RT_ComputeBarrier( cmd );
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.irradCachePipe );
	const uint32_t zeroDynOff = 0u;
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.compPipelineLayout,
			0, 1, &sceneSet, 1, &zeroDynOff );
	vkCmdDispatch( cmd, ( RT_IRRAD_CACHE_ENTRIES + 63u ) / 64u, 1u, 1u );
	vkRTPass.activeCompCmd = cmd;
	vkRTPass.lastCompPipe = vkRTPass.irradCachePipe;
	vkRTPass.lastCompSceneSet = sceneSet;
	VK_RT_ComputeBarrier( cmd );
}

void VK_RT_GetPassMemoryBytes( uint64_t &outImageBytes, uint64_t &outReservoirBytes ) {
	outImageBytes = vkRTPass.totalImageBytes;
	outReservoirBytes = vkRTPass.reservoirBytes;
}

// ---------------------------------------------------------------------------
// RT-03 Hybrid Shadow Interaction Hooks
// ---------------------------------------------------------------------------

bool VK_RayTracing_HybridShadowsActive( const viewDef_t *viewDef ) {
	return VK_RayTracing_ActiveMode() == 1
		&& r_rtShadows.GetBool()
		&& VK_RayTracing_ViewReady( viewDef )
		&& vkRTPass.initialized
		&& vkRTPass.shadowInterLayout != VK_NULL_HANDLE;
}

VkPipelineLayout VK_RayTracing_ShadowInteractionPipelineLayout( void ) {
	return vkRTPass.shadowInterLayout;
}

VkPipeline VK_RayTracing_ShadowInteractionPipeline( bool transparent ) {
	if ( !vkRTPass.initialized || vkRTPass.shadowVertMod == VK_NULL_HANDLE
			|| vkRTPass.shadowFragMod == VK_NULL_HANDLE || vkRTPass.shadowInterLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	// Delegate pipeline target matching (format, MSAA, HDR, negativeOneToOne) to executor
	return VK_Exec_CreateRTShadowInteractionPipeline(
		vkRTPass.shadowVertMod, vkRTPass.shadowFragMod, vkRTPass.shadowInterLayout, transparent );
}

// ---------------------------------------------------------------------------
// RT G-Buffer Rasterization Pass (used by Hybrid RTR/RTAO & Path Tracing)
// ---------------------------------------------------------------------------

bool VK_RayTracing_MaterialIsSky( const idMaterial *material ) {
	if ( material == NULL ) {
		return false;
	}
	if ( material->TestMaterialFlag( MF_SKY ) ) {
		return true;
	}
	const texgen_t texgen = material->Texgen();
	return texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE;
}

static bool VK_RT_FindPrevEntityMatrix( const idRenderEntityLocal *ent, float outPrevModel[ 16 ] ) {
	if ( ent == NULL || ent->index < 0 || vkRTPrevEntityHistory.empty() ) {
		return false;
	}
	int lo = 0;
	int hi = static_cast<int>( vkRTPrevEntityHistory.size() ) - 1;
	while ( lo <= hi ) {
		const int mid = ( lo + hi ) >> 1;
		const int key = vkRTPrevEntityHistory[ mid ].entityIndex;
		if ( key == ent->index ) {
			if ( vkRTPrevEntityHistory[ mid ].model != ent->parms.hModel ) {
				return false;
			}
			memcpy( outPrevModel, vkRTPrevEntityHistory[ mid ].modelMatrix, sizeof( float ) * 16 );
			return true;
		}
		if ( key < ent->index ) lo = mid + 1;
		else hi = mid - 1;
	}
	return false;
}

bool VK_RT_RenderGBuffer( const viewDef_t *viewDef ) {
	if ( !vkRTPass.initialized || vkRTPass.gbufPipeline == VK_NULL_HANDLE || viewDef == NULL ) {
		return false;
	}
	uint32_t vpW = 1u, vpH = 1u;
	float traceScale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, vpW, vpH, traceScale );
	if ( !VK_RT_EnsureTargets( vpW, vpH ) ) {
		return false;
	}

	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return false;
	}
	const int slot = VK_Exec_ActiveFrameSlot();
	const int curH = vkRTPass.historyIdx;
	const bool viewHasPrev = vkRTPass.hasPrevViewMats
		&& viewDef->renderWorld == vkRTPass.prevRenderWorld
		&& vkRTPass.prevViewW == vpW && vkRTPass.prevViewH == vpH;

	VK_RT_InitDummyImages( cmd );
	{
		vkRTBarrierBatch_t batch;
		batch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gNormalRough[ curH ], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT );
		batch.Flush( cmd, false );
	}

	VkRenderingAttachmentInfo colorAtts[ 5 ];
	memset( colorAtts, 0, sizeof( colorAtts ) );
	const VkImageView views[ 5 ] = {
		vkRTPass.gAlbedoMetal.view,
		vkRTPass.gNormalRough[ curH ].view,
		vkRTPass.gEmissiveFlags.view,
		vkRTPass.gWorldPosFlags.view,
		vkRTPass.gMotionGeoN.view
	};
	for ( int i = 0; i < 5; ++i ) {
		colorAtts[ i ].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
		colorAtts[ i ].imageView = views[ i ];
		colorAtts[ i ].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		colorAtts[ i ].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		colorAtts[ i ].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	}
	VkRenderingAttachmentInfo depthAtt = {};
	depthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	depthAtt.imageView = vkRTPass.gDepth.view;
	depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
	depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depthAtt.clearValue.depthStencil.depth = 1.0f;

	VkRenderingInfo ri = {};
	ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	ri.renderArea.extent = { vpW, vpH };
	ri.layerCount = 1;
	ri.colorAttachmentCount = 5;
	ri.pColorAttachments = colorAtts;
	ri.pDepthAttachment = &depthAtt;

	vkCmdBeginRendering( cmd, &ri );

	// Negative-height Vulkan viewport matching OpenGL NDC y=+1 at top (row 0)
	VkViewport vp = {};
	vp.x = 0.0f;
	vp.y = static_cast<float>( vpH );
	vp.width = static_cast<float>( vpW );
	vp.height = -static_cast<float>( vpH );
	vp.minDepth = 0.0f;
	vp.maxDepth = 1.0f;
	VkRect2D sc = { { 0, 0 }, { vpW, vpH } };
	vkCmdSetViewport( cmd, 0, 1, &vp );
	vkCmdSetScissor( cmd, 0, 1, &sc );

	VkPipeline boundPipe = vkRTPass.gbufPipeline;
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, boundPipe );
	vkCmdSetDepthTestEnable( cmd, VK_TRUE );
	vkCmdSetDepthWriteEnable( cmd, VK_TRUE );
	vkCmdSetDepthCompareOp( cmd, VK_COMPARE_OP_LESS_OR_EQUAL );
	vkCmdSetFrontFace( cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );

	const VkPipelineLayout layout = VK_Exec_InteractionPipelineLayout();
	const VkDescriptorSet whiteSet = VK_Exec_ImageDescriptor( globalImages->whiteImage->GetDeviceHandle(), true );
	const VkDescriptorSet flatNormSet = VK_Exec_ImageDescriptor( globalImages->flatNormalMap->GetDeviceHandle(), true );
	const VkDescriptorSet blackSet = VK_Exec_ImageDescriptor( globalImages->blackImage->GetDeviceHandle(), true );
	const VkDescriptorSet uboSet = VK_Exec_InteractionUniformSet();
	vkRTNextEntityHistory.clear();

	if ( whiteSet != VK_NULL_HANDLE && flatNormSet != VK_NULL_HANDLE && blackSet != VK_NULL_HANDLE && uboSet != VK_NULL_HANDLE ) {
		const viewEntity_t *curSpace = NULL;
		bool curSpaceIsWorldArea = false;
		bool curSpaceHasPrev = false;
		float curSpacePrevMvp[ 16 ];
		memset( curSpacePrevMvp, 0, sizeof( curSpacePrevMvp ) );
		bool weaponRange = false;
		float mvp[ 16 ];
		VkCullModeFlags lastCullMode = static_cast<VkCullModeFlags>( ~0u );
		VkFrontFace lastFrontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
		VkDescriptorSet lastImgSets[ 4 ] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };

		for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
			const drawSurf_t *ds = viewDef->drawSurfs[ i ];
			if ( ds == NULL || ds->geo == NULL || ds->space == NULL || ds->material == NULL ) continue;
			const idMaterial *mat = ds->material;
			if ( !mat->IsDrawn() || mat->IsPortalSky() || mat->GetSort() >= SS_MEDIUM ) continue;
			if ( mat->GetSort() == SS_DECAL || mat->Coverage() == MC_TRANSLUCENT ) {
				continue;
			}
			if ( mat->Deform() == DFRM_SPRITE || mat->Deform() == DFRM_PARTICLE || mat->Deform() == DFRM_PARTICLE2 || mat->Deform() == DFRM_FLARE ) continue;

			if ( ds->space != curSpace ) {
				curSpace = ds->space;
				const idRenderEntityLocal *spaceEnt = curSpace->entityDef;
				curSpaceIsWorldArea = spaceEnt != NULL && spaceEnt->parms.hModel != NULL
					&& idStr::Icmpn( spaceEnt->parms.hModel->Name(), "_area", 5 ) == 0;
				const bool isWorldStatic = spaceEnt == NULL || curSpaceIsWorldArea
					|| ( spaceEnt->parms.hModel != NULL && spaceEnt->parms.hModel->IsStaticWorldModel() );
				VK_BuildSurfMVP( viewDef, ds, mvp );
				if ( curSpace->weaponDepthHack != weaponRange ) {
					weaponRange = curSpace->weaponDepthHack;
					vp.maxDepth = weaponRange ? 0.5f : 1.0f;
					vkCmdSetViewport( cmd, 0, 1, &vp );
				}

				// Compute exact previous-frame MVP for rigid/skinned/weapon motion vectors (RT-08)
				curSpaceHasPrev = false;
				if ( viewHasPrev ) {
					float prevModel[ 16 ];
					if ( isWorldStatic ) {
						memcpy( prevModel, curSpace->modelMatrix, sizeof( prevModel ) );
						curSpaceHasPrev = true;
					} else if ( VK_RT_FindPrevEntityMatrix( spaceEnt, prevModel ) ) {
						curSpaceHasPrev = true;
					}
					if ( curSpaceHasPrev ) {
						float prevProj[ 16 ];
						memcpy( prevProj, vkRTPass.prevProjection, sizeof( prevProj ) );
						if ( curSpace->weaponDepthHack ) {
							float weaponProj[ 16 ];
							R_GetDepthHackProjectionMatrix( viewDef, true, 0.0f, weaponProj );
							if ( weaponProj[ 0 ] != viewDef->projectionMatrix[ 0 ]
									|| weaponProj[ 5 ] != viewDef->projectionMatrix[ 5 ] ) {
								prevProj[ 0 ] = weaponProj[ 0 ];
								prevProj[ 5 ] = weaponProj[ 5 ];
							}
						}
						float prevMV[ 16 ];
						myGlMultMatrix( prevModel, vkRTPass.prevWorldModelView, prevMV );
						myGlMultMatrix( prevMV, prevProj, curSpacePrevMvp );
					}
				}
				if ( !isWorldStatic && spaceEnt != NULL && spaceEnt->index >= 0 ) {
					vkRTEntityMotionHistory_t hist;
					hist.entityIndex = spaceEnt->index;
					hist.model = spaceEnt->parms.hModel;
					memcpy( hist.modelMatrix, curSpace->modelMatrix, sizeof( hist.modelMatrix ) );
					vkRTNextEntityHistory.push_back( hist );
				}
			}

			// Extract material stages cleanly
			idImage *diffImg = globalImages->whiteImage;
			idImage *bumpImg = globalImages->flatNormalMap;
			idImage *specImg = globalImages->blackImage;
			idImage *emisImg = globalImages->blackImage;
			float diffCol[ 3 ] = { 1.0f, 1.0f, 1.0f };
			float specCol[ 3 ] = { 0.25f, 0.25f, 0.25f };
			float emisCol[ 3 ] = { 0.0f, 0.0f, 0.0f };
			float alphaTest = -1.0f;
			float roughness = 0.72f;
			float metallic = 0.0f;
			float normalFmt = 0.0f;
			bool ormPacked = false;
			bool hasEmissive = false;
			uint32_t matFlags = 0u;
			const float *regs = ds->shaderRegisters;

			const uint8_t matCls = VK_RT_ClassifyMaterial( mat );
			const bool isGlass = ( matCls & RT_CLASS_GLASS ) != 0u;
			const bool isWater = ( matCls & RT_CLASS_WATER ) != 0u;
			const bool isMetal = ( matCls & RT_CLASS_METAL ) != 0u;
			if ( isGlass ) { matFlags |= RT_MAT_GLASS; roughness = 0.06f; }
			else if ( isWater ) { matFlags |= RT_MAT_WATER; roughness = 0.05f; }
			else if ( isMetal ) { roughness = 0.34f; metallic = 0.24f; }
			// A sky is backdrop: rt_gbuffer.frag writes it as no surface (zero normal),
			// while its depth still hides what lies behind it, as the raster depth fill
			// does. The raster draws the sky itself.
			if ( VK_RayTracing_MaterialIsSky( mat ) ) { matFlags |= RT_MAT_SKY; }

			vkRTGBufUbo_t ubo;
			memset( &ubo, 0, sizeof( ubo ) );
			const float *mm = ds->space->modelMatrix;
			ubo.modelRow0[ 0 ] = mm[ 0 ]; ubo.modelRow0[ 1 ] = mm[ 4 ]; ubo.modelRow0[ 2 ] = mm[ 8 ];  ubo.modelRow0[ 3 ] = mm[ 12 ];
			ubo.modelRow1[ 0 ] = mm[ 1 ]; ubo.modelRow1[ 1 ] = mm[ 5 ]; ubo.modelRow1[ 2 ] = mm[ 9 ];  ubo.modelRow1[ 3 ] = mm[ 13 ];
			ubo.modelRow2[ 0 ] = mm[ 2 ]; ubo.modelRow2[ 1 ] = mm[ 6 ]; ubo.modelRow2[ 2 ] = mm[ 10 ]; ubo.modelRow2[ 3 ] = mm[ 14 ];
			ubo.diffuseMatrixS[ 0 ] = 1.0f; ubo.diffuseMatrixT[ 1 ] = 1.0f;
			ubo.bumpMatrixS[ 0 ] = 1.0f; ubo.bumpMatrixT[ 1 ] = 1.0f;

			bool gotDiff = false, gotBump = false, gotSpec = false;
			if ( mat->HasPBR() ) {
				const pbrMaterialInfo_t &pbr = mat->GetPBRInfo();
				if ( pbr.normalFormat == PBR_NORMAL_TANGENT_XYZ ) normalFmt = 1.0f;
				else if ( pbr.normalFormat == PBR_NORMAL_TANGENT_RG ) normalFmt = 2.0f;
				if ( pbr.albedo.present && pbr.albedo.image != NULL ) { diffImg = pbr.albedo.image; gotDiff = true; }
				if ( pbr.normal.present && pbr.normal.image != NULL ) { bumpImg = pbr.normal.image; gotBump = true; }
				if ( pbr.orm.present && pbr.orm.image != NULL ) { specImg = pbr.orm.image; ormPacked = true; gotSpec = true; }
				const float pbrRough = ( regs != NULL && pbr.roughnessRegister >= 0 ) ? regs[ pbr.roughnessRegister ] : 0.5f;
				const float pbrMetal = ( regs != NULL && pbr.metallicRegister >= 0 ) ? regs[ pbr.metallicRegister ] : 0.0f;
				roughness = idMath::ClampFloat( 0.045f, 1.0f, pbrRough );
				metallic = idMath::ClampFloat( 0.0f, 1.0f, pbrMetal );
				if ( pbr.emissive.present && pbr.emissive.image != NULL ) {
					emisImg = pbr.emissive.image;
					for ( int c = 0; c < 3; ++c ) {
						const int r = pbr.emissiveColorRegisters[ c ];
						emisCol[ c ] = ( regs != NULL && r >= 0 ) ? Max( 0.0f, regs[ r ] ) : 1.0f;
					}
					hasEmissive = true;
				}
			}

			int vertColorMod = 0; // 0=ignore, 1=modulate, 2=inverse
			for ( int s = 0; s < mat->GetNumStages(); ++s ) {
				const shaderStage_t *st = mat->GetStage( s );
				if ( st == NULL ) continue;
				if ( regs != NULL && regs[ st->conditionRegister ] == 0.0f ) continue;
				float col[ 3 ] = { 1.0f, 1.0f, 1.0f };
				if ( regs != NULL ) {
					col[ 0 ] = Max( 0.0f, regs[ st->color.registers[ 0 ] ] );
					col[ 1 ] = Max( 0.0f, regs[ st->color.registers[ 1 ] ] );
					col[ 2 ] = Max( 0.0f, regs[ st->color.registers[ 2 ] ] );
				}
				if ( st->lighting == SL_DIFFUSE && !gotDiff ) {
					if ( st->texture.image != NULL ) diffImg = st->texture.image;
					diffCol[ 0 ] = col[ 0 ]; diffCol[ 1 ] = col[ 1 ]; diffCol[ 2 ] = col[ 2 ];
					if ( st->vertexColor == SVC_MODULATE ) vertColorMod = 1;
					else if ( st->vertexColor == SVC_INVERSE_MODULATE ) vertColorMod = 2;
					if ( st->hasAlphaTest ) alphaTest = regs != NULL ? idMath::ClampFloat( 0.01f, 0.99f, regs[ st->alphaTestRegister ] ) : 0.5f;
					if ( st->texture.hasMatrix && regs != NULL ) {
						float tm[ 16 ];
						RB_GetShaderTextureMatrix( regs, &st->texture, tm );
						ubo.diffuseMatrixS[ 0 ] = tm[ 0 ]; ubo.diffuseMatrixS[ 1 ] = tm[ 4 ]; ubo.diffuseMatrixS[ 3 ] = tm[ 12 ];
						ubo.diffuseMatrixT[ 0 ] = tm[ 1 ]; ubo.diffuseMatrixT[ 1 ] = tm[ 5 ]; ubo.diffuseMatrixT[ 3 ] = tm[ 13 ];
					}
					gotDiff = true;
				} else if ( st->lighting == SL_BUMP && !gotBump ) {
					if ( st->texture.image != NULL ) bumpImg = st->texture.image;
					if ( st->texture.hasMatrix && regs != NULL ) {
						float tm[ 16 ];
						RB_GetShaderTextureMatrix( regs, &st->texture, tm );
						ubo.bumpMatrixS[ 0 ] = tm[ 0 ]; ubo.bumpMatrixS[ 1 ] = tm[ 4 ]; ubo.bumpMatrixS[ 3 ] = tm[ 12 ];
						ubo.bumpMatrixT[ 0 ] = tm[ 1 ]; ubo.bumpMatrixT[ 1 ] = tm[ 5 ]; ubo.bumpMatrixT[ 3 ] = tm[ 13 ];
					}
					gotBump = true;
				} else if ( st->lighting == SL_SPECULAR && !gotSpec ) {
					if ( st->texture.image != NULL ) specImg = st->texture.image;
					specCol[ 0 ] = col[ 0 ]; specCol[ 1 ] = col[ 1 ]; specCol[ 2 ] = col[ 2 ];
					const float sl = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
					if ( !isGlass && !isWater ) {
						if ( isMetal ) {
							roughness = idMath::ClampFloat( 0.16f, 0.65f, 0.58f - sl * 0.35f );
							metallic = idMath::ClampFloat( 0.12f, 0.30f, 0.12f + sl * 0.18f );
						} else {
							roughness = idMath::ClampFloat( 0.24f, 0.88f, 0.82f - sl * 0.38f );
						}
					}
					gotSpec = true;
				} else if ( st->lighting == SL_AMBIENT ) {
					const int srcB = st->drawStateBits & GLS_SRCBLEND_BITS;
					const int dstB = st->drawStateBits & GLS_DSTBLEND_BITS;
					const bool isAdd = ( dstB == GLS_DSTBLEND_ONE ) && ( srcB == GLS_SRCBLEND_ONE || srcB == GLS_SRCBLEND_SRC_ALPHA );
					const bool isUnlit = ( srcB == GLS_SRCBLEND_ONE && dstB == GLS_DSTBLEND_ZERO );
					const bool isGuiMat = ds->space->surfaceGuiSpace
							|| mat->GetEntityGui() != 0 || mat->GlobalGui() != NULL;
					// A `maskcolor` stage writes only destination alpha for a later
					// GL_DST_ALPHA stage. Ambient stages come before the diffuse stage,
					// so it would pass as an unlit stage, and its makealpha() image has
					// white RGB: the `_to_smolder` blends glowed white (RT-07).
					const bool writesColor = ( st->drawStateBits & GLS_COLORMASK ) == 0;
					// Never force white emissive on dynamic in-world GUIs or view-weapon unlit placeholders
					if ( !isGuiMat && !hasEmissive && writesColor
							&& ( isAdd || ( isUnlit && !gotDiff && !ds->space->weaponDepthHack ) ) ) {
						if ( st->texture.image != NULL && st->texture.image != globalImages->whiteImage ) {
							emisImg = st->texture.image;
							emisCol[ 0 ] = powf( Max( col[ 0 ], 0.0f ), 2.2f );
							emisCol[ 1 ] = powf( Max( col[ 1 ], 0.0f ), 2.2f );
							emisCol[ 2 ] = powf( Max( col[ 2 ], 0.0f ), 2.2f );
							if ( !gotDiff ) {
								diffImg = emisImg;
								diffCol[ 0 ] = diffCol[ 1 ] = diffCol[ 2 ] = 0.02f;
							}
							hasEmissive = true;
						}
					}
				}
			}

			ubo.specularColor[ 0 ] = specCol[ 0 ];
			ubo.specularColor[ 1 ] = specCol[ 1 ];
			ubo.specularColor[ 2 ] = specCol[ 2 ];
			ubo.specularColor[ 3 ] = normalFmt;
			ubo.cameraOrigin[ 0 ] = viewDef->renderView.vieworg.x;
			ubo.cameraOrigin[ 1 ] = viewDef->renderView.vieworg.y;
			ubo.cameraOrigin[ 2 ] = viewDef->renderView.vieworg.z;
			ubo.cameraOrigin[ 3 ] = 1.0f;

			// Determine whether this posed/skinned surface has exact previous-frame vertex positions
			bool surfHasPrev = curSpaceHasPrev;
			bool usePrevVerts = false;
			if ( surfHasPrev && ds->previousPositionCache != NULL && vkRTPass.gbufPrevPipeline != VK_NULL_HANDLE ) {
				usePrevVerts = true;
			}
			if ( surfHasPrev ) {
				memcpy( ubo.prevMvp, curSpacePrevMvp, sizeof( ubo.prevMvp ) );
			} else {
				memcpy( ubo.prevMvp, mvp, sizeof( ubo.prevMvp ) );
			}
			ubo.motionInfo[ 0 ] = surfHasPrev ? 1.0f : 0.0f;
			ubo.motionInfo[ 1 ] = ds->space->weaponDepthHack ? 1.0f : 0.0f;
			ubo.motionInfo[ 2 ] = 0.0f;
			ubo.motionInfo[ 3 ] = 0.0f;

			const int uboOff = VK_Exec_InteractionUniformAlloc( &ubo, sizeof( ubo ) );
			if ( uboOff < 0 ) continue;
			if ( !VK_Exec_BindTriGeometry( cmd, slot, ds->geo ) ) continue;
			if ( usePrevVerts && !VK_Exec_BindPreviousPositions( cmd, slot, ds ) ) {
				usePrevVerts = false;
			}
			VkPipeline wantPipe = usePrevVerts ? vkRTPass.gbufPrevPipeline : vkRTPass.gbufPipeline;
			if ( wantPipe != boundPipe ) {
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wantPipe );
				boundPipe = wantPipe;
			}

			VkDescriptorSet s0 = ( diffImg == globalImages->whiteImage ) ? whiteSet
				: VK_Exec_ImageDescriptor( diffImg->GetDeviceHandle(), true );
			VkDescriptorSet s1 = ( bumpImg == globalImages->flatNormalMap ) ? flatNormSet
				: VK_Exec_ImageDescriptor( bumpImg->GetDeviceHandle(), true );
			VkDescriptorSet s2 = ( specImg == globalImages->blackImage ) ? blackSet
				: VK_Exec_ImageDescriptor( specImg->GetDeviceHandle(), true );
			VkDescriptorSet s3 = ( emisImg == globalImages->blackImage ) ? blackSet
				: VK_Exec_ImageDescriptor( emisImg->GetDeviceHandle(), true );
			if ( s0 == VK_NULL_HANDLE ) s0 = whiteSet;
			if ( s1 == VK_NULL_HANDLE ) s1 = flatNormSet;
			if ( s2 == VK_NULL_HANDLE ) s2 = blackSet;
			if ( s3 == VK_NULL_HANDLE ) s3 = blackSet;

			if ( s0 != lastImgSets[ 0 ] || s1 != lastImgSets[ 1 ] || s2 != lastImgSets[ 2 ] || s3 != lastImgSets[ 3 ] ) {
				VkDescriptorSet sets[ 4 ] = { s0, s1, s2, s3 };
				vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 4, sets, 0, NULL );
				lastImgSets[ 0 ] = s0; lastImgSets[ 1 ] = s1; lastImgSets[ 2 ] = s2; lastImgSets[ 3 ] = s3;
			}
			const uint32_t dynOff = static_cast<uint32_t>( uboOff );
			vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 6, 1, &uboSet, 1, &dynOff );

			const cullType_t ct = mat->GetCullType();
			VkCullModeFlags wantCull;
			if ( ct == CT_TWO_SIDED || mat->ShouldCreateBackSides() ) {
				wantCull = VK_CULL_MODE_NONE;
			} else {
				const bool flip = viewDef->isMirror ^ ( ct == CT_BACK_SIDED );
				wantCull = flip ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT;
			}
			if ( wantCull != lastCullMode ) {
				vkCmdSetCullMode( cmd, wantCull );
				lastCullMode = wantCull;
			}
			const VkFrontFace wantFrontFace = VK_Exec_SurfaceMirrored( ds )
				? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
			if ( wantFrontFace != lastFrontFace ) {
				vkCmdSetFrontFace( cmd, wantFrontFace );
				lastFrontFace = wantFrontFace;
			}

			vkRTGBufPush_t push;
			memcpy( push.mvp, mvp, sizeof( push.mvp ) );
			push.a[ 0 ] = ( vertColorMod == 1 ) ? 1.0f : ( vertColorMod == 2 ? -1.0f : 0.0f );
			push.a[ 1 ] = ( vertColorMod == 1 ) ? 0.0f : 1.0f;
			push.a[ 2 ] = alphaTest;
			push.a[ 3 ] = roughness;
			const idRenderEntityLocal *ent = ds->space->entityDef;
			const int entId = ent != NULL ? ent->index : 0;
			const bool isWorldArea = curSpaceIsWorldArea;
			const bool noSelf = ( ent != NULL && ent->parms.noSelfShadow ) || mat->TestMaterialFlag( MF_NOSELFSHADOW );
			push.b[ 0 ] = metallic;
			// -2.0 = view weapon (skip RTAO), -1.0 = normal receiver,
			//  0.0 = noSelfShadow world area (skip noSelfShadow casters only),
			// >=1.0 = noSelfShadow non-world entityId (skip noSelfShadow casters + self)
			push.b[ 1 ] = ds->space->weaponDepthHack ? -2.0f
					: ( noSelf ? ( ( !isWorldArea && entId > 0 ) ? static_cast<float>( entId & 0xFFFF ) : 0.0f ) : -1.0f );
			push.b[ 2 ] = static_cast<float>( matFlags );
			push.b[ 3 ] = isGlass ? 1.48f : ( isWater ? 1.333f : 1.0f );
			push.c[ 0 ] = diffCol[ 0 ]; push.c[ 1 ] = diffCol[ 1 ]; push.c[ 2 ] = diffCol[ 2 ];
			push.c[ 3 ] = hasEmissive ? 1.0f : 0.0f;
			push.d[ 0 ] = emisCol[ 0 ]; push.d[ 1 ] = emisCol[ 1 ]; push.d[ 2 ] = emisCol[ 2 ];
			push.d[ 3 ] = ormPacked ? 1.0f : 0.0f;

			vkCmdPushConstants( cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
			vkCmdDrawIndexed( cmd, static_cast<uint32_t>( ds->geo->numIndexes ), 1, 0, 0, 0 );
		}
	}

	vkCmdEndRendering( cmd );

	// Commit current view matrices & deduplicated dynamic entity transforms for next frame's motion vectors
	if ( vkRTNextEntityHistory.size() > 1u ) {
		std::sort( vkRTNextEntityHistory.begin(), vkRTNextEntityHistory.end(),
			[]( const vkRTEntityMotionHistory_t &a, const vkRTEntityMotionHistory_t &b ) {
				return a.entityIndex < b.entityIndex;
			} );
		size_t unique = 1u;
		for ( size_t idx = 1u; idx < vkRTNextEntityHistory.size(); ++idx ) {
			if ( vkRTNextEntityHistory[ idx ].entityIndex != vkRTNextEntityHistory[ unique - 1u ].entityIndex ) {
				vkRTNextEntityHistory[ unique++ ] = vkRTNextEntityHistory[ idx ];
			}
		}
		vkRTNextEntityHistory.resize( unique );
	}
	vkRTPrevEntityHistory.swap( vkRTNextEntityHistory );
	vkRTNextEntityHistory.clear();
	memcpy( vkRTPass.prevWorldModelView, viewDef->worldSpace.modelViewMatrix, sizeof( vkRTPass.prevWorldModelView ) );
	memcpy( vkRTPass.prevProjection, viewDef->projectionMatrix, sizeof( vkRTPass.prevProjection ) );
	vkRTPass.prevRenderWorld = viewDef->renderWorld;
	vkRTPass.prevViewW = vpW;
	vkRTPass.prevViewH = vpH;
	vkRTPass.hasPrevViewMats = true;

	{
		vkRTBarrierBatch_t batch;
		batch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gNormalRough[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT );
		batch.Flush( cmd, false );
	}
	return true;
}

// ---------------------------------------------------------------------------
// Helper to allocate & write one Set 1 pass descriptor set for a compute pass
// ---------------------------------------------------------------------------

static VkDescriptorSet VK_RT_BindPassSet( int slot,
		const VkImageView sampledViews[ 12 ],
		const VkImageView storageViews[ 5 ],
		VkBuffer resBuf0, VkBuffer resBuf1,
		uint32_t linearSamplerMask = 0u ) {
	const int setIdx = vkRTPass.passSetCursor[ slot ];
	if ( setIdx >= RT_MAX_PASS_SETS_PER_SLOT ) {
		return VK_NULL_HANDLE;
	}
	vkRTPass.passSetCursor[ slot ] = setIdx + 1;
	VkDescriptorSet set = vkRTPass.passSets[ slot ][ setIdx ];

	const VkImageView fallbackColor = vkRTPass.dummyRead.view;
	const VkImageView fallbackStorage = vkRTPass.dummyStorage.view;
	const VkImageView fallbackAccum = vkRTPass.dummyAccum.view;
	const VkBuffer fallbackBuf = vkRTPass.dummyReservoirBuf;

	VkImageView resolvedSamp[ 12 ];
	VkImageView resolvedStor[ 5 ];
	VkBuffer resolvedBuf[ 2 ];
	for ( int i = 0; i < 12; ++i ) {
		resolvedSamp[ i ] = sampledViews[ i ] != VK_NULL_HANDLE ? sampledViews[ i ] : fallbackColor;
	}
	for ( int i = 0; i < 5; ++i ) {
		const VkImageView defView = ( i == 4 ) ? fallbackAccum : fallbackStorage;
		resolvedStor[ i ] = storageViews[ i ] != VK_NULL_HANDLE ? storageViews[ i ] : defView;
	}
	resolvedBuf[ 0 ] = resBuf0 != VK_NULL_HANDLE ? resBuf0 : fallbackBuf;
	resolvedBuf[ 1 ] = resBuf1 != VK_NULL_HANDLE ? resBuf1 : fallbackBuf;

	auto &cache = vkRTPass.passSetCache[ slot ][ setIdx ];
	if ( cache.valid
			&& cache.linearMask == linearSamplerMask
			&& memcmp( cache.sampled, resolvedSamp, sizeof( resolvedSamp ) ) == 0
			&& memcmp( cache.storage, resolvedStor, sizeof( resolvedStor ) ) == 0
			&& cache.resBuf[ 0 ] == resolvedBuf[ 0 ]
			&& cache.resBuf[ 1 ] == resolvedBuf[ 1 ] ) {
		return set;
	}

	VkDescriptorImageInfo sampInfos[ 12 ] = {};
	VkDescriptorImageInfo storInfos[ 5 ] = {};
	VkDescriptorBufferInfo bufInfos[ 2 ] = {};
	VkWriteDescriptorSet writes[ 19 ];
	memset( writes, 0, sizeof( writes ) );

	for ( int i = 0; i < 12; ++i ) {
		sampInfos[ i ].sampler = ( ( linearSamplerMask & ( 1u << i ) ) != 0u )
			? vkRTPass.linearSampler : vkRTPass.pointSampler;
		sampInfos[ i ].imageView = resolvedSamp[ i ];
		sampInfos[ i ].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		writes[ i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ i ].dstSet = set;
		writes[ i ].dstBinding = (uint32_t)i;
		writes[ i ].descriptorCount = 1;
		writes[ i ].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[ i ].pImageInfo = &sampInfos[ i ];
	}
	for ( int i = 0; i < 5; ++i ) {
		storInfos[ i ].imageView = resolvedStor[ i ];
		storInfos[ i ].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		writes[ 12 + i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ 12 + i ].dstSet = set;
		writes[ 12 + i ].dstBinding = (uint32_t)( 12 + i );
		writes[ 12 + i ].descriptorCount = 1;
		writes[ 12 + i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		writes[ 12 + i ].pImageInfo = &storInfos[ i ];
	}
	bufInfos[ 0 ] = { resolvedBuf[ 0 ], 0, VK_WHOLE_SIZE };
	bufInfos[ 1 ] = { resolvedBuf[ 1 ], 0, VK_WHOLE_SIZE };
	for ( int i = 0; i < 2; ++i ) {
		writes[ 17 + i ].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[ 17 + i ].dstSet = set;
		writes[ 17 + i ].dstBinding = (uint32_t)( 17 + i );
		writes[ 17 + i ].descriptorCount = 1;
		writes[ 17 + i ].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[ 17 + i ].pBufferInfo = &bufInfos[ i ];
	}
	vkUpdateDescriptorSets( vkCtx.device, 19, writes, 0, NULL );
	memcpy( cache.sampled, resolvedSamp, sizeof( resolvedSamp ) );
	memcpy( cache.storage, resolvedStor, sizeof( resolvedStor ) );
	cache.resBuf[ 0 ] = resolvedBuf[ 0 ];
	cache.resBuf[ 1 ] = resolvedBuf[ 1 ];
	cache.linearMask = linearSamplerMask;
	cache.valid = true;
	return set;
}

static void VK_RT_BeginComputeChain( VkCommandBuffer cmd, int slot ) {
	vkRTPass.passSetCursor[ slot ] = 0;
	vkRTPass.activeCompCmd = cmd;
	vkRTPass.lastCompPipe = VK_NULL_HANDLE;
	vkRTPass.lastCompSceneSet = VK_NULL_HANDLE;
}

static void VK_RT_Dispatch( VkCommandBuffer cmd, int slot, VkPipeline pipe, VkDescriptorSet passSet,
		const vkRTPassPush_t &push, uint32_t w, uint32_t h ) {
	if ( pipe == VK_NULL_HANDLE || passSet == VK_NULL_HANDLE ) {
		return;
	}
	if ( vkRTPass.activeCompCmd != cmd ) {
		vkRTPass.activeCompCmd = cmd;
		vkRTPass.lastCompPipe = VK_NULL_HANDLE;
		vkRTPass.lastCompSceneSet = VK_NULL_HANDLE;
	}
	if ( vkRTPass.lastCompPipe != pipe ) {
		vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe );
		vkRTPass.lastCompPipe = pipe;
	}
	VkDescriptorSet sceneSet = VK_RayTracing_SceneDescriptorSet( slot );
	if ( vkRTPass.lastCompSceneSet != sceneSet ) {
		const uint32_t zeroDynOff = 0u;
		vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.compPipelineLayout,
				0, 1, &sceneSet, 1, &zeroDynOff );
		vkRTPass.lastCompSceneSet = sceneSet;
	}
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.compPipelineLayout,
			1, 1, &passSet, 0, NULL );
	vkCmdPushConstants( cmd, vkRTPass.compPipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof( push ), &push );
	vkCmdDispatch( cmd, ( w + 7u ) / 8u, ( h + 7u ) / 8u, 1u );
}

static bool VK_RT_PresentOutputToActiveTarget( const viewDef_t *viewDef, int slot, vkRTImage_t &img ) {
	if ( vkRTPass.presentSets[ slot ] == VK_NULL_HANDLE || img.view == VK_NULL_HANDLE ) {
		return false;
	}
	if ( vkRTPass.lastPresentView[ slot ] != img.view ) {
		VkDescriptorImageInfo dii = {};
		dii.sampler = vkRTPass.linearSampler;
		dii.imageView = img.view;
		dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		VkWriteDescriptorSet w = {};
		w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		w.dstSet = vkRTPass.presentSets[ slot ];
		w.dstBinding = 0;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		w.pImageInfo = &dii;
		vkUpdateDescriptorSets( vkCtx.device, 1, &w, 0, NULL );
		vkRTPass.lastPresentView[ slot ] = img.view;
	}

	return VK_Exec_DrawFullViewTexture( viewDef, vkRTPass.presentSets[ slot ] );
}

// Shared SVGF temporal + anti-lag gradient + 3x a-trous wavelet denoise sequence
// Supports optional 3rd extra channel (bit 3 = 8u: Mode 2 SH1 directional irradiance or Mode 1 Hybrid GI).
static void VK_RT_RunSVGF( VkCommandBuffer cmd, int slot, uint32_t w, uint32_t h,
		int curH, int prevH, bool resetHistory, uint32_t atrousFlags,
		vkRTImage_t *&outFinalDiff, vkRTImage_t *&outFinalSpec, vkRTImage_t *&outFinalExtra ) {
	const bool isHybrid = ( atrousFlags & 1u ) != 0u;
	const bool doExtra = ( ( atrousFlags & 8u ) != 0u ) && vkRTPass.rawSH1.view != VK_NULL_HANDLE;
	const bool effReset = resetHistory || ( doExtra && !vkRTPass.extraHistoryValid );
	outFinalExtra = NULL;

	// 0. Bidirectional lighting-gradient anti-lag pass at 1/3 resolution (RT-08, Mode 2)
	if ( !isHybrid && vkRTPass.temporalGradPipe != VK_NULL_HANDLE
			&& vkRTPass.gradWidth > 0u && vkRTPass.gradHeight > 0u ) {
		{
			vkRTBarrierBatch_t batch;
			if ( effReset || vkRTPass.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( vkRTPass.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			if ( effReset || vkRTPass.tempDiff[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( vkRTPass.tempDiff[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			if ( effReset || vkRTPass.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( vkRTPass.moments[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.tempGrad[ 0 ], VK_IMAGE_LAYOUT_GENERAL );
			batch.Flush( cmd, false );
		}
		{
			const VkImageView samp[ 12 ] = {
				vkRTPass.rawDiff.view,
				vkRTPass.tempDiff[ prevH ].view,
				vkRTPass.gNormalRough[ curH ].view,
				vkRTPass.gNormalRough[ prevH ].view,
				vkRTPass.gWorldPosFlags.view,
				vkRTPass.moments[ prevH ].view,
				vkRTPass.gMotionGeoN.view,
				VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
			};
			const VkImageView stor[ 5 ] = {
				vkRTPass.tempGrad[ 0 ].view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
			};
			VkDescriptorSet ps0 = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
			vkRTPassPush_t push0 = {
				{ 0u, vkRTPass.gradWidth, vkRTPass.gradHeight, effReset ? 1u : 0u },
				{ static_cast<float>( w ), static_cast<float>( h ), 1.85f, 1.15f }
			};
			VK_RT_Dispatch( cmd, slot, vkRTPass.temporalGradPipe, ps0, push0, vkRTPass.gradWidth, vkRTPass.gradHeight );
		}
		{
			vkRTBarrierBatch_t batch;
			batch.Add( vkRTPass.tempGrad[ 0 ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.tempGrad[ 1 ], VK_IMAGE_LAYOUT_GENERAL );
			batch.Flush( cmd, false );
		}
		{
			const VkImageView samp[ 12 ] = {
				VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
				VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, vkRTPass.tempGrad[ 0 ].view,
				VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
			};
			const VkImageView stor[ 5 ] = {
				vkRTPass.tempGrad[ 1 ].view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
			};
			VkDescriptorSet ps1 = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
			vkRTPassPush_t push1 = {
				{ 1u, vkRTPass.gradWidth, vkRTPass.gradHeight, effReset ? 1u : 0u },
				{ static_cast<float>( w ), static_cast<float>( h ), 1.85f, 1.15f }
			};
			VK_RT_Dispatch( cmd, slot, vkRTPass.temporalGradPipe, ps1, push1, vkRTPass.gradWidth, vkRTPass.gradHeight );
		}
	}

	// 1. Batched transition for temporal reprojection & variance accumulation
	{
		vkRTBarrierBatch_t batch;
		if ( effReset || vkRTPass.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( vkRTPass.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( effReset || vkRTPass.tempDiff[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( vkRTPass.tempDiff[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( effReset || vkRTPass.tempSpec[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( vkRTPass.tempSpec[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( effReset || vkRTPass.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( vkRTPass.moments[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( !isHybrid ) {
			batch.Add( vkRTPass.tempGrad[ 1 ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.rawSpec, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.tempDiff[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		batch.Add( vkRTPass.tempSpec[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		batch.Add( vkRTPass.moments[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		if ( doExtra ) {
			if ( effReset || vkRTPass.tempSH1[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( vkRTPass.tempSH1[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( vkRTPass.rawSH1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.tempSH1[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		}
		batch.Flush( cmd, false );
	}
	{
		const VkImageView samp[ 12 ] = {
			vkRTPass.rawDiff.view,
			vkRTPass.rawSpec.view,
			vkRTPass.tempDiff[ prevH ].view,
			vkRTPass.tempSpec[ prevH ].view,
			vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gNormalRough[ prevH ].view,
			vkRTPass.gWorldPosFlags.view,
			vkRTPass.moments[ prevH ].view,
			vkRTPass.gMotionGeoN.view,
			!isHybrid ? vkRTPass.tempGrad[ 1 ].view : VK_NULL_HANDLE,
			doExtra ? vkRTPass.rawSH1.view : VK_NULL_HANDLE,
			doExtra ? vkRTPass.tempSH1[ prevH ].view : VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = {
			vkRTPass.tempDiff[ curH ].view,
			vkRTPass.tempSpec[ curH ].view,
			vkRTPass.moments[ curH ].view,
			doExtra ? vkRTPass.tempSH1[ curH ].view : VK_NULL_HANDLE,
			VK_NULL_HANDLE
		};
		// Use linear filtering on binding 9 (1/3-res temporalGradTex) for smooth anti-lag transitions
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE, 1u << 9u );
		vkRTPassPush_t push = {
			{ effReset ? 1u : 0u, w, h, doExtra ? ( atrousFlags | 8u ) : ( atrousFlags & ~8u ) },
			{ 0.08f, 0.12f, 0.88f, 0.015f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.temporalPipe, ps, push, w, h );
	}

	// 2. Three edge-stopping 3x3 a-trous wavelet iterations (step = 1, 2, 4).
	// Ping-pong across dead raw* and temp*[prevH] images so temp*[curH] stays intact
	// as next frame's temporal history while eliminating 3 full-res ping-pong targets (-21 MiB @ 720p).
	vkRTImage_t *srcD = &vkRTPass.tempDiff[ curH ];
	vkRTImage_t *srcS = &vkRTPass.tempSpec[ curH ];
	vkRTImage_t *srcE = doExtra ? &vkRTPass.tempSH1[ curH ] : NULL;
	vkRTImage_t *dstD = &vkRTPass.rawDiff;
	vkRTImage_t *dstS = &vkRTPass.rawSpec;
	vkRTImage_t *dstE = doExtra ? &vkRTPass.rawSH1 : NULL;
	vkRTImage_t *pingD[ 2 ] = { &vkRTPass.rawDiff, &vkRTPass.tempDiff[ prevH ] };
	vkRTImage_t *pingS[ 2 ] = { &vkRTPass.rawSpec, &vkRTPass.tempSpec[ prevH ] };
	vkRTImage_t *pingE[ 2 ] = { &vkRTPass.rawSH1, &vkRTPass.tempSH1[ prevH ] };
	const uint32_t steps[ 3 ] = { 1u, 2u, 4u };
	const uint32_t effAtrousFlags = doExtra ? ( atrousFlags | 8u ) : ( atrousFlags & ~8u );

	for ( int it = 0; it < 3; ++it ) {
		dstD = pingD[ it & 1 ];
		dstS = pingS[ it & 1 ];
		if ( doExtra ) {
			dstE = pingE[ it & 1 ];
		}
		{
			vkRTBarrierBatch_t batch;
			if ( it == 0 ) {
				batch.Add( vkRTPass.moments[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( *srcD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( *srcS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( *dstD, VK_IMAGE_LAYOUT_GENERAL );
			batch.Add( *dstS, VK_IMAGE_LAYOUT_GENERAL );
			if ( doExtra ) {
				batch.Add( *srcE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				batch.Add( *dstE, VK_IMAGE_LAYOUT_GENERAL );
			}
			batch.Flush( cmd, false );
		}

		const VkImageView samp[ 12 ] = {
			srcD->view, srcS->view, vkRTPass.gNormalRough[ curH ].view, vkRTPass.moments[ curH ].view,
			vkRTPass.gMotionGeoN.view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, doExtra ? srcE->view : VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = {
			dstD->view, dstS->view, VK_NULL_HANDLE,
			doExtra ? dstE->view : VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
		vkRTPassPush_t push = {
			{ steps[ it ], w, h, effAtrousFlags },
			{ 4.0f, 64.0f, 120.0f, 2.5f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.atrousPipe, ps, push, w, h );

		srcD = dstD;
		srcS = dstS;
		if ( doExtra ) {
			srcE = dstE;
		}
	}

	outFinalDiff = srcD;
	outFinalSpec = srcS;
	outFinalExtra = doExtra ? srcE : NULL;
}

// ---------------------------------------------------------------------------
// RT-03 Hybrid Effects Orchestrator (RTAO + RTR + SVGF + Composite)
// ---------------------------------------------------------------------------

bool VK_RayTracing_RunHybridEffects( const viewDef_t *viewDef ) {
	if ( VK_RayTracing_ActiveMode() != 1 || !VK_RayTracing_ViewReady( viewDef ) || !vkRTPass.initialized ) {
		return false;
	}
	const bool doAO = r_rtAO.GetBool();
	const bool doRefl = r_rtReflections.GetBool();
	const bool doGI = r_rtGI.GetBool();
	const int debugMode = r_rtDebug.GetInteger();
	if ( !doAO && !doRefl && !doGI && debugMode < 2 ) {
		return false;
	}

	const uint32_t w = vkRTPass.width;
	const uint32_t h = vkRTPass.height;
	if ( w == 0 || h == 0 ) {
		return false;
	}

	// Capture rasterized scene (which already includes RT shadows + ambient + fog)
	if ( !VK_Exec_CaptureViewColor( viewDef ) || globalImages->currentRenderImage == NULL ) {
		return false;
	}
	vkImageEntry_t *sceneEntry = VK_Image_GetEntry( globalImages->currentRenderImage->GetDeviceHandle() );
	if ( sceneEntry == NULL || sceneEntry->view == VK_NULL_HANDLE ) {
		return false;
	}

	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return false;
	}
	VK_Exec_TransitionImageForSampling( globalImages->currentRenderImage );

	const int slot = VK_Exec_ActiveFrameSlot();
	VK_RT_BeginComputeChain( cmd, slot );
	if ( vkRTPass.lastMode != 1 ) {
		vkRTPass.historyValid = false;
		vkRTPass.svgfHistoryValid = false;
		vkRTPass.extraHistoryValid = false;
		vkRTPass.lastMode = 1;
	}
	const int curH = vkRTPass.historyIdx;
	const int prevH = curH ^ 1;

	// 1. RTAO + opt-in Hybrid GI (r_rtGI 1) pass -> rawDiff (+ rawSH1)
	const bool runAO = doAO || debugMode == 2;
	const bool runGI = doGI && VK_RT_EnsureExtraTargets();
	// 2. RTR pass -> rawSpec
	const bool runRefl = doRefl || debugMode == 3;
	const bool runDenoise = r_rtDenoise.GetBool();

	// Build cascaded spatial light grid once for Hybrid RTR / Hybrid GI
	if ( ( runRefl || runGI ) && r_rtLightGrid.GetBool() ) {
		VK_RT_RunLightGridBuild( cmd, slot );
	}

	// Batch rawDiff + rawSpec (+ rawSH1) transitions along with _currentRender visibility barrier
	{
		vkRTBarrierBatch_t batch;
		if ( runAO || runGI || runDenoise ) {
			batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( runRefl || runDenoise ) {
			batch.Add( vkRTPass.rawSpec, VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( runGI ) {
			batch.Add( vkRTPass.rawSH1, VK_IMAGE_LAYOUT_GENERAL );
		}
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		dep.imageMemoryBarrierCount = batch.count;
		dep.pImageMemoryBarriers = batch.count > 0 ? batch.bars : NULL;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	if ( runAO || runGI ) {
		const VkImageView samp[ 12 ] = {
			vkRTPass.gAlbedoMetal.view, vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gEmissiveFlags.view, vkRTPass.gWorldPosFlags.view,
			vkRTPass.gDepth.view, vkRTPass.gMotionGeoN.view, VK_NULL_HANDLE, VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = {
			vkRTPass.rawDiff.view, VK_NULL_HANDLE, VK_NULL_HANDLE,
			runGI ? vkRTPass.rawSH1.view : VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
		vkRTPassPush_t push = {
			{ runGI ? 1u : 2u, w, h, ( runAO ? 1u : 0u ) | ( runGI ? 2u : 0u ) },
			{ 64.0f, 1.15f, runAO ? 0.85f : 0.0f, 0.25f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.aoPipe, ps, push, w, h );
		if ( runGI && r_rtIrradianceCache.GetBool() ) {
			VK_RT_RunIrradianceCacheResolve( cmd, slot );
		}
	}

	if ( runRefl ) {
		const VkImageView samp[ 12 ] = {
			vkRTPass.gAlbedoMetal.view, vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gEmissiveFlags.view, vkRTPass.gWorldPosFlags.view,
			vkRTPass.gDepth.view, vkRTPass.gMotionGeoN.view, VK_NULL_HANDLE, VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = { vkRTPass.rawSpec.view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
		vkRTPassPush_t push = { { 12u, w, h, 0u }, { 0.58f, 2048.0f, 0.55f, 0.25f } };
		VK_RT_Dispatch( cmd, slot, vkRTPass.reflPipe, ps, push, w, h );
	}

	// 3. SVGF spatiotemporal denoising on RTAO + RTR (+ opt-in Hybrid GI)
	const uint32_t atrousFlags = 1u | ( runAO ? 2u : 0u ) | ( runRefl ? 4u : 0u ) | ( runGI ? 8u : 0u );
	vkRTImage_t *denD = &vkRTPass.rawDiff;
	vkRTImage_t *denS = &vkRTPass.rawSpec;
	vkRTImage_t *denE = runGI ? &vkRTPass.rawSH1 : NULL;
	if ( runDenoise ) {
		VK_RT_RunSVGF( cmd, slot, w, h, curH, prevH, !vkRTPass.svgfHistoryValid, atrousFlags, denD, denS, denE );
	}

	// 4. Composite RTAO + RTR (+ opt-in Hybrid GI) over native-res rasterized scene.
	// When r_rtHalfResEffects / r_rtScale traces sub-native, composite directly at native
	// resolution into upscaleOut using linear filtering on denoised RT channels so raster
	// geometry & RT shadows stay 100% native-sharp (RT-11).
	const uint32_t nativeW = static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
	const uint32_t nativeH = static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
	const bool subNative = ( w != nativeW || h != nativeH );
	vkRTImage_t *compTarget = &vkRTPass.compositeOut;
	uint32_t compW = w;
	uint32_t compH = h;
	if ( subNative && VK_RT_EnsureNativeImage( vkRTPass.upscaleOut, nativeW, nativeH, VK_FORMAT_R16G16B16A16_SFLOAT ) ) {
		compTarget = &vkRTPass.upscaleOut;
		compW = nativeW;
		compH = nativeH;
	}
	const bool hasDiff = runAO || runDenoise;
	const bool hasSpec = runRefl || runDenoise;
	{
		vkRTBarrierBatch_t batch;
		if ( hasDiff ) {
			batch.Add( *denD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( hasSpec ) {
			batch.Add( *denS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( runGI && denE != NULL ) {
			batch.Add( *denE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( runDenoise ) {
			batch.Add( vkRTPass.moments[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Add( *compTarget, VK_IMAGE_LAYOUT_GENERAL );
		batch.Flush( cmd, false );
	}
	{
		const VkImageView samp[ 12 ] = {
			vkRTPass.gAlbedoMetal.view, vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gEmissiveFlags.view, hasDiff ? denD->view : vkRTPass.dummyRead.view,
			hasSpec ? denS->view : vkRTPass.dummyRead.view, sceneEntry->view,
			runDenoise ? vkRTPass.moments[ curH ].view : vkRTPass.dummyRead.view, VK_NULL_HANDLE,
			( runGI && denE != NULL ) ? denE->view : vkRTPass.dummyRead.view,
			vkRTPass.gMotionGeoN.view, vkRTPass.gWorldPosFlags.view, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = { compTarget->view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
		const uint32_t linearMask = subNative ? ( ( 1u << 3u ) | ( 1u << 4u ) | ( 1u << 5u ) | ( 1u << 8u ) ) : ( 1u << 5u );
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE, linearMask );
		const bool linearOut = VK_HDRScene_LinearActive();
		vkRTPassPush_t push = {
			{ 1u, compW, compH, static_cast<uint32_t>( Max( 0, debugMode ) ) },
			{ doAO ? 1.0f : 0.0f, doRefl ? 1.0f : 0.0f, 1.0f, linearOut ? 1.0f : 0.0f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.compositePipe, ps, push, compW, compH );
	}

	VK_RT_TransitionImage( cmd, *compTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );

	// Advance temporal history ping-pong
	vkRTPass.historyIdx = prevH;
	vkRTPass.historyValid = true;
	vkRTPass.svgfHistoryValid = runDenoise;
	vkRTPass.extraHistoryValid = runDenoise && runGI;

	return VK_RT_PresentOutputToActiveTarget( viewDef, slot, *compTarget );
}

// ---------------------------------------------------------------------------
// RT-04 + RT-05 Full Multi-Bounce Path Tracer Orchestrator
// ---------------------------------------------------------------------------

bool VK_RayTracing_RunPathTracedView( const viewDef_t *viewDef ) {
	if ( VK_RayTracing_ActiveMode() != 2 || !VK_RayTracing_ViewReady( viewDef ) || !vkRTPass.initialized ) {
		return false;
	}
	const uint32_t nativeW = static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
	const uint32_t nativeH = static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
	uint32_t traceW = nativeW, traceH = nativeH;
	float traceScale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, traceW, traceH, traceScale );
	if ( !VK_RT_EnsureTargets( traceW, traceH ) ) {
		return false;
	}
	const uint32_t w = vkRTPass.width;
	const uint32_t h = vkRTPass.height;

	// Capture active target color ONLY when the view actually contains a portal-sky backdrop
	// rendered prior to the main view; indoor & arena maps skip this full-screen blit completely.
	const bool capturePortalSky = VK_RT_ViewHasPortalSky();
	VkImageView sceneColorView = vkRTPass.dummyRead.view;
	if ( capturePortalSky ) {
		if ( !VK_Exec_CaptureViewColor( viewDef ) || globalImages->currentRenderImage == NULL ) {
			return false;
		}
		vkImageEntry_t *sceneEntry = VK_Image_GetEntry( globalImages->currentRenderImage->GetDeviceHandle() );
		if ( sceneEntry == NULL || sceneEntry->view == VK_NULL_HANDLE ) {
			return false;
		}
		sceneColorView = sceneEntry->view;
	}

	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return false;
	}
	if ( capturePortalSky ) {
		VK_Exec_TransitionImageForSampling( globalImages->currentRenderImage );
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	const int slot = VK_Exec_ActiveFrameSlot();
	VK_RT_BeginComputeChain( cmd, slot );
	const int curH = vkRTPass.historyIdx;
	const int prevH = curH ^ 1;
	const bool refAccum = r_rtReferenceAccumulate.GetBool()
		&& VK_RT_EnsureLazyImage( vkRTPass.accumRef, VK_FORMAT_R32G32B32A32_SFLOAT );
	const bool primaryRays = r_rtPrimaryRays.GetBool();
	if ( vkRTPass.lastMode != 2 || vkRTPass.lastPrimaryRays != primaryRays ) {
		vkRTPass.historyValid = false;
		vkRTPass.svgfHistoryValid = false;
		vkRTPass.extraHistoryValid = false;
		vkRTPass.reservoirsInitialized = false;
		vkRTPass.lastMode = 2;
		vkRTPass.lastPrimaryRays = primaryRays;
	}
	const bool useReSTIR = r_rtReSTIR.GetBool() && !refAccum && !primaryRays && VK_RT_EnsureReservoirs();
	const bool useSH1 = r_rtSH1Detail.GetBool() && !refAccum && !primaryRays && VK_RT_EnsureExtraTargets();
	const int debugMode = r_rtDebug.GetInteger();
	const bool wantIndirectImg = ( debugMode == 9 )
		&& VK_RT_EnsureLazyImage( vkRTPass.rawIndirect, VK_FORMAT_R16G16B16A16_SFLOAT );

	// Ensure dummy, previous-frame, and primary-rays-skipped G-buffer images have valid layouts
	VK_RT_InitDummyImages( cmd );
	{
		vkRTBarrierBatch_t batch;
		if ( primaryRays ) {
			batch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gNormalRough[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT );
		}
		if ( !vkRTPass.historyValid || vkRTPass.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( vkRTPass.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( !vkRTPass.historyValid || vkRTPass.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( vkRTPass.moments[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Flush( cmd, false );
	}
	if ( useReSTIR && !vkRTPass.reservoirsInitialized ) {
		vkCmdFillBuffer( cmd, vkRTPass.reservoirBufs[ prevH ], 0, VK_WHOLE_SIZE, 0 );
		vkCmdFillBuffer( cmd, vkRTPass.reservoirBufs[ curH ], 0, VK_WHOLE_SIZE, 0 );
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
		vkRTPass.reservoirsInitialized = true;
	} else if ( useReSTIR ) {
		// Synchronize cross-frame compute RAW/WAR on ping-ponged reservoir SSBOs.
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	// 0. Build cascaded GPU spatial light grid (RT-09) before ReSTIR-DI / path tracing
	if ( r_rtLightGrid.GetBool() ) {
		VK_RT_RunLightGridBuild( cmd, slot );
	}

	// 1. ReSTIR-DI light importance sampling (Stage 0: RIS + Temporal, Stage 1: Spatial)
	VkBuffer finalReservoirBuf = VK_NULL_HANDLE;
	if ( useReSTIR ) {
		const VkImageView samp[ 12 ] = {
			vkRTPass.gAlbedoMetal.view, vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gEmissiveFlags.view, vkRTPass.gWorldPosFlags.view,
			vkRTPass.gDepth.view, vkRTPass.gMotionGeoN.view,
			vkRTPass.gNormalRough[ prevH ].view, vkRTPass.moments[ prevH ].view,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		const VkImageView noStor[ 5 ] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
		const bool restirResetHist = !vkRTPass.historyValid || !r_rtDenoise.GetBool();
		const uint32_t candAndFlags = 8u | ( restirResetHist ? 0x10000u : 0u );
		const float emissiveScale = idMath::ClampFloat( 0.0f, 3.0f, r_rtEmissiveScale.GetFloat() );

		// Stage 0 -> writes into reservoirBufs[curH], reads reservoirBufs[prevH]
		VkDescriptorSet ps0 = VK_RT_BindPassSet( slot, samp, noStor, vkRTPass.reservoirBufs[ curH ], vkRTPass.reservoirBufs[ prevH ] );
		vkRTPassPush_t push0 = { { 0u, w, h, candAndFlags }, { 20.0f, 14.0f, 0.25f, emissiveScale } };
		VK_RT_Dispatch( cmd, slot, vkRTPass.restirPipe, ps0, push0, w, h );
		VK_RT_ComputeBarrier( cmd );

		// Stage 1 (Spatial reuse) -> reads reservoirBufs[curH], writes dead reservoirBufs[prevH]
		// (next frame Stage 0 reads untouched reservoirBufs[curH], eliminating reservoirBufs[2] = -33% VRAM!)
		VkDescriptorSet ps1 = VK_RT_BindPassSet( slot, samp, noStor, vkRTPass.reservoirBufs[ prevH ], vkRTPass.reservoirBufs[ curH ] );
		vkRTPassPush_t push1 = { { 1u, w, h, candAndFlags }, { 20.0f, 14.0f, 0.25f, emissiveScale } };
		VK_RT_Dispatch( cmd, slot, vkRTPass.restirPipe, ps1, push1, w, h );
		finalReservoirBuf = vkRTPass.reservoirBufs[ prevH ];
	}

	// 2. Multi-bounce GPU Path Tracer (RT-04 + RT-10 Irradiance Cache & SH1) — batch target transitions + ReSTIR/accumRef barrier
	{
		vkRTBarrierBatch_t batch;
		batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_GENERAL );
		batch.Add( vkRTPass.rawSpec, VK_IMAGE_LAYOUT_GENERAL );
		if ( wantIndirectImg ) {
			batch.Add( vkRTPass.rawIndirect, VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( useSH1 ) {
			batch.Add( vkRTPass.rawSH1, VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( refAccum ) {
			batch.Add( vkRTPass.accumRef, VK_IMAGE_LAYOUT_GENERAL );
		}
		batch.Flush( cmd, useReSTIR || refAccum );
	}
	{
		const VkImageView samp[ 12 ] = {
			vkRTPass.gAlbedoMetal.view, vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gEmissiveFlags.view, vkRTPass.gWorldPosFlags.view,
			vkRTPass.gDepth.view, vkRTPass.gMotionGeoN.view, VK_NULL_HANDLE, VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = {
			vkRTPass.rawDiff.view, vkRTPass.rawSpec.view,
			wantIndirectImg ? vkRTPass.rawIndirect.view : VK_NULL_HANDLE,
			useSH1 ? vkRTPass.rawSH1.view : VK_NULL_HANDLE,
			refAccum ? vkRTPass.accumRef.view : VK_NULL_HANDLE
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, finalReservoirBuf, VK_NULL_HANDLE );
		const uint32_t spp = static_cast<uint32_t>( idMath::ClampInt( 1, 16, r_rtSamplesPerPixel.GetInteger() ) );
		const uint32_t bounces = static_cast<uint32_t>( idMath::ClampInt( 1, 6, r_rtBounces.GetInteger() ) );
		vkRTPassPush_t push = {
			{ spp, w, h, bounces },
			{ idMath::ClampFloat( 0.0f, 3.0f, r_rtIndirectScale.GetFloat() ),
			  idMath::ClampFloat( 0.0f, 3.0f, r_rtEmissiveScale.GetFloat() ),
			  12.0f, 0.25f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.pathtracePipe, ps, push, w, h );
	}

	// 2B. Resolve world-space irradiance cache deposits for next-frame multi-bounce tail serve (RT-10)
	if ( !refAccum && r_rtIrradianceCache.GetBool() ) {
		VK_RT_RunIrradianceCacheResolve( cmd, slot );
	}

	// 3. SVGF Spatiotemporal Denoiser (skipped in converged reference, primary-rays, or r_rtDenoise 0)
	vkRTImage_t *denD = &vkRTPass.rawDiff;
	vkRTImage_t *denS = &vkRTPass.rawSpec;
	vkRTImage_t *denE = useSH1 ? &vkRTPass.rawSH1 : NULL;
	const bool ranSVGF = r_rtDenoise.GetBool() && !refAccum && !primaryRays;
	if ( ranSVGF ) {
		VK_RT_RunSVGF( cmd, slot, w, h, curH, prevH, !vkRTPass.svgfHistoryValid,
			6u | ( useSH1 ? 8u : 0u ), denD, denS, denE );
	}

	// 4. Composite demodulated diffuse + specular + emissive + full-res SH1 bump-ratio & GGX reshading
	{
		vkRTBarrierBatch_t batch;
		batch.Add( *denD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( *denS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		if ( useSH1 && denE != NULL ) {
			batch.Add( *denE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( ranSVGF ) {
			batch.Add( vkRTPass.moments[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( wantIndirectImg ) {
			batch.Add( vkRTPass.rawIndirect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Add( vkRTPass.compositeOut, VK_IMAGE_LAYOUT_GENERAL );
		// Need compute memory barrier when accumRef stays in GENERAL between pathtrace and composite
		batch.Flush( cmd, refAccum );
	}
	{
		const VkImageView samp[ 12 ] = {
			vkRTPass.gAlbedoMetal.view, vkRTPass.gNormalRough[ curH ].view,
			vkRTPass.gEmissiveFlags.view, denD->view,
			denS->view, sceneColorView,
			ranSVGF ? vkRTPass.moments[ curH ].view : vkRTPass.dummyRead.view,
			wantIndirectImg ? vkRTPass.rawIndirect.view : VK_NULL_HANDLE,
			( useSH1 && denE != NULL ) ? denE->view : vkRTPass.dummyRead.view,
			vkRTPass.gMotionGeoN.view, vkRTPass.gWorldPosFlags.view, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = {
			vkRTPass.compositeOut.view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
			refAccum ? vkRTPass.accumRef.view : VK_NULL_HANDLE
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
		const bool linearOut = VK_HDRScene_LinearActive();
		vkRTPassPush_t push = {
			{ 2u, w, h, static_cast<uint32_t>( Max( 0, debugMode ) ) },
			{ capturePortalSky ? 1.0f : 0.0f, 0.0f, 1.0f, linearOut ? 1.0f : 0.0f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.compositePipe, ps, push, w, h );
	}

	vkRTImage_t *finalImg = &vkRTPass.compositeOut;
	// 5. Joint-bilateral Lanczos-2 sub-native reconstruction (when r_rtScale < 1.0, RT-11)
	//    or optional native-res 5-tap CAS sharpener (r_rtUpscale 1, RT-05)
	const bool subNative = ( w != nativeW || h != nativeH );
	const bool runUpscale = subNative || ( r_rtUpscale.GetBool() && debugMode == 0 && !refAccum );
	if ( runUpscale && VK_RT_EnsureNativeImage( vkRTPass.upscaleOut, nativeW, nativeH, VK_FORMAT_R16G16B16A16_SFLOAT ) ) {
		{
			vkRTBarrierBatch_t batch;
			batch.Add( vkRTPass.compositeOut, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.upscaleOut, VK_IMAGE_LAYOUT_GENERAL );
			batch.Flush( cmd, false );
		}
		const bool bilateral = subNative && !primaryRays && debugMode == 0;
		const VkImageView samp[ 12 ] = {
			vkRTPass.compositeOut.view,
			bilateral ? vkRTPass.gNormalRough[ curH ].view : VK_NULL_HANDLE,
			bilateral ? vkRTPass.gDepth.view : VK_NULL_HANDLE,
			VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
		};
		const VkImageView stor[ 5 ] = { vkRTPass.upscaleOut.view, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, VK_NULL_HANDLE, VK_NULL_HANDLE );
		const float sharp = ( debugMode == 0 && !refAccum && ( r_rtUpscale.GetBool() || subNative ) ) ? 0.35f : 0.0f;
		vkRTPassPush_t push = { { w, h, nativeW, nativeH }, { sharp, bilateral ? 1.0f : 0.0f, 0.0f, 0.0f } };
		VK_RT_Dispatch( cmd, slot, vkRTPass.upscalePipe, ps, push, nativeW, nativeH );
		finalImg = &vkRTPass.upscaleOut;
	}

	VK_RT_TransitionImage( cmd, *finalImg, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );

	// Advance temporal history ping-pong
	vkRTPass.historyIdx = prevH;
	vkRTPass.historyValid = !primaryRays;
	vkRTPass.svgfHistoryValid = ranSVGF;
	vkRTPass.extraHistoryValid = ranSVGF && useSH1;

	return VK_RT_PresentOutputToActiveTarget( viewDef, slot, *finalImg );
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
