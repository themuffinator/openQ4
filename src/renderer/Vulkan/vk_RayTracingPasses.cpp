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
	uint32_t        gen;
	uint64_t        bytes;
};

struct vkRTBindView_t {
	VkImageView     view;
	uint32_t        gen;
	vkRTBindView_t() : view( VK_NULL_HANDLE ), gen( 0u ) {}
	vkRTBindView_t( VkImageView v, uint32_t g ) : view( v ), gen( g ) {}
	vkRTBindView_t( const vkRTImage_t &img ) : view( img.view ), gen( img.gen ) {}
};

struct vkRTBindBuf_t {
	VkBuffer        buf;
	uint32_t        gen;
	vkRTBindBuf_t() : buf( VK_NULL_HANDLE ), gen( 0u ) {}
	vkRTBindBuf_t( VkBuffer b, uint32_t g ) : buf( b ), gen( g ) {}
};

static uint32_t vkRTNextImageGen = 1u;
static uint32_t vkRTNextBufGen   = 1u;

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
	float motionInfo[ 4 ]; // x=hasPrev, y=weaponDepthHack, z=blendMode (0=none,1=mod0/inv1,2=inv0/mod1), w=layer1NormalFmt
	float jitterNdc[ 4 ];  // xy=(+2*jx/vpW, -2*jy/vpH) sub-pixel TAAU clip-space jitter (0 when TAAU off), z=TAAU G-buffer mip bias log2(traceScale) clamped [-1.25,0] (0 when off/native), w=0
};

static_assert( sizeof( vkRTPassPush_t ) == 32, "vkRTPassPush_t must match 32-byte compute push constant block" );
static_assert( sizeof( vkRTGBufPush_t ) == 128, "vkRTGBufPush_t must match 128-byte graphics push constant block" );
static_assert( sizeof( vkRTGBufUbo_t ) == 240, "vkRTGBufUbo_t must match 240-byte GLSL layout and fit in 256-byte set-6 slice" );

struct vkRTDeferredPassImg_t {
	VkImage       image;
	VkImageView   view;
	VmaAllocation allocation;
	uint32_t      retireCountdown;
};
struct vkRTDeferredPassBuf_t {
	VkBuffer      buffer;
	VmaAllocation allocation;
	uint32_t      retireCountdown;
};
static std::vector<vkRTDeferredPassImg_t> vkRTDeferredPassImgs;
static std::vector<vkRTDeferredPassBuf_t> vkRTDeferredPassBufs;

struct vkRTEntityMotionHistory_t {
	int                  entityIndex;
	const idRenderModel *model;
	float                modelMatrix[ 16 ];
};

// RT-13: Per-eye entity motion histories (kept outside POD vkRTPassState_t)
static std::vector<vkRTEntityMotionHistory_t> vkRTPrevEntityHistory[ 2 ];
static std::vector<vkRTEntityMotionHistory_t> vkRTNextEntityHistory[ 2 ];

// 48 pass sets per frame slot supports both stereo/VR eyes in a single open command buffer (24 max/eye).
static const int RT_MAX_PASS_SETS_PER_SLOT = 48;

// RT-13: Per-eye temporal history, ReSTIR reservoirs, and camera motion state.
// Eye 1 GPU targets are lazily allocated ONLY when stereo/VR eye 1 actually executes
// (zero extra VRAM for monoscopic desktop rendering!).
struct vkRTEyeHistory_t {
	bool          allocated;
	int           historyIdx; // ping-pong 0/1 across frames
	bool          historyValid;
	bool          svgfHistoryValid;
	bool          extraHistoryValid;
	bool          aoHistoryValid;
	bool          reflHistoryValid;
	bool          reservoirsInitialized;
	int           lastMode;
	bool          lastPrimaryRays;
	bool          lastReSTIR;
	uint64_t      lastUsedFrame;

	// Previous-frame view matrices for exact rigid/skinned/weapon motion vectors (RT-08)
	float         prevWorldModelView[ 16 ];
	float         prevProjection[ 16 ];
	const idRenderWorld *prevRenderWorld;
	uint32_t      prevViewW;
	uint32_t      prevViewH;
	bool          hasPrevViewMats;

	// Per-eye ping-pong temporal targets & ReSTIR reservoirs
	vkRTImage_t   gNormalRough[ 2 ];
	vkRTImage_t   tempDiff[ 2 ];
	vkRTImage_t   tempSpec[ 2 ];
	vkRTImage_t   tempSH1[ 2 ];   // Lazy: SVGF temporal history for SH1 / Hybrid GI (RT-10)
	vkRTImage_t   moments[ 2 ];
	vkRTImage_t   accumRef;       // Lazy: RGBA32F converged reference
	VkBuffer      reservoirBufs[ 2 ];
	VmaAllocation reservoirAllocs[ 2 ];
	uint32_t      reservoirGen[ 2 ];

	// Per-eye native-resolution Halton-jittered TAAU ping-pong history (lazy: allocated only when TAAU runs)
	vkRTImage_t   taauHistory[ 2 ];
	int           taauHistIdx;
	bool          taauHistoryValid;
	uint32_t      taauPhase;
	float         curJitterPx[ 2 ];
	float         prevJitterPx[ 2 ];

	// Last failed lazy allocations (extent and RT frame), retried every RT_ALLOC_RETRY_FRAMES
	uint32_t      taauFailW;
	uint32_t      taauFailH;
	uint64_t      taauFailFrame;
	uint32_t      reservoirFailW;
	uint32_t      reservoirFailH;
	uint64_t      reservoirFailFrame;

	// Camera of the previous prepared view, for the camera-cut history reset
	float         cutCamOrigin[ 3 ];
	float         cutCamAxis[ 9 ];
	bool          hasCutCamera;
	int           cutCamTime;		// renderView.time of that view
};

struct vkRTPassState_t {
	bool                  initialized;
	uint32_t              width;
	uint32_t              height;
	uint32_t              gradWidth;
	uint32_t              gradHeight;

	// RT-13: Per-eye temporal histories (index 0 = mono/left eye, index 1 = right eye)
	vkRTEyeHistory_t      eyes[ 2 ];

	// Samplers
	VkSampler             pointSampler;
	VkSampler             linearSampler;

	// Shader modules
	VkShaderModule        gbufVertMod;
	VkShaderModule        gbufPrevVertMod;
	VkShaderModule        gbufFragMod;
	VkShaderModule        shadowVertMod;
	VkShaderModule        shadowFragMod;
	VkShaderModule        shadowHdrFragMod;
	VkShaderModule        shadowBlendFragMod;
	VkShaderModule        shadowBlendHdrFragMod;
	VkShaderModule        volumetricRtFragMod;
	VkShaderModule        softParticleRtVertMod;
	VkShaderModule        softParticleRtFragMod;
	VkShaderModule        presentCasFragMod;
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

	// Hybrid shadow interaction & RT volumetric pipeline layouts (classic + 2-layer PBR blend)
	VkPipelineLayout      shadowInterLayout;
	VkPipelineLayout      shadowBlendInterLayout;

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
		uint32_t    sampledGen[ 12 ];
		VkImageView storage[ 5 ];
		uint32_t    storageGen[ 5 ];
		VkBuffer    resBuf[ 2 ];
		uint32_t    resGen[ 2 ];
		uint32_t    linearMask;
		bool        valid;
	}                     passSetCache[ VK_FRAMES_IN_FLIGHT ][ RT_MAX_PASS_SETS_PER_SLOT ];
	VkCommandBuffer       activeCompCmd;
	VkPipeline            lastCompPipe;
	VkDescriptorSet       lastCompSceneSet;
	// Single-image descriptor set per slot x 2 eyes for presenting final RT output via VK_Exec_DrawFullViewTexture
	VkDescriptorPool      presentPool;
	VkDescriptorSet       presentSets[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	VkImageView           lastPresentView[ VK_FRAMES_IN_FLIGHT ][ 2 ];
	uint32_t              lastPresentGen[ VK_FRAMES_IN_FLIGHT ][ 2 ];

	// Dedicated GPU skinning -> RTVertex pack pipeline (RT-11, independent of passSetCursor)
	VkDescriptorSetLayout skinPackSetLayout;
	VkPipelineLayout      skinPackPipeLayout;
	VkDescriptorPool      skinPackPool;
	VkDescriptorSet       skinPackSets[ VK_FRAMES_IN_FLIGHT ];
	VkBuffer              lastSkinPackSrc[ VK_FRAMES_IN_FLIGHT ];
	uint32_t              lastSkinPackSrcGen[ VK_FRAMES_IN_FLIGHT ];
	VkBuffer              lastSkinPackDst[ VK_FRAMES_IN_FLIGHT ];
	VkPipeline            skinPackPipe;

	// Compute pipelines (P3: specialized variants cut VGPRs and dead branches)
	VkPipeline            lightGridPipe;
	VkPipeline            irradCachePipe;
	VkPipeline            aoPipeOnly;
	VkPipeline            aoPipeWithGI;
	VkPipeline            reflPipe;
	VkPipeline            restirPipeStage0;
	VkPipeline            restirPipeStage1;
	VkPipeline            pathtracePipeFast1SppReSTIR;
	VkPipeline            pathtracePipeFast1Spp;
	VkPipeline            pathtracePipeFastMulti;
	VkPipeline            pathtracePipeGeneral;
	VkPipeline            temporalGradPipe;
	VkPipeline            temporalPipe;
	VkPipeline            atrousPipeStep1;
	VkPipeline            atrousPipeStep2;
	VkPipeline            atrousPipeStepN;
	VkPipeline            compositePipe;
	VkPipeline            upscalePipe;

	// Shared transient G-buffer & per-eye scratch targets (overwritten sequentially per eye)
	vkRTImage_t           gAlbedoMetal;
	vkRTImage_t           gEmissiveFlags;
	vkRTImage_t           gWorldPosFlags;
	vkRTImage_t           gMotionGeoN;
	vkRTImage_t           gDepth;

	vkRTImage_t           rawDiff;
	vkRTImage_t           rawSpec;
	vkRTImage_t           rawIndirect;
	vkRTImage_t           rawSH1;         // Lazy: Mode 2 SH1 or Mode 1 Hybrid GI (RT-10)
	vkRTImage_t           tempGrad[ 2 ];  // 1/3-res bidirectional lighting-gradient anti-lag (RT-08)
	vkRTImage_t           compositeOut;
	vkRTImage_t           upscaleOut;
	vkRTImage_t           dummyRead;    // 1x1 RGBA16F always SHADER_READ_ONLY_OPTIMAL
	vkRTImage_t           dummyStorage; // 1x1 RGBA16F always GENERAL
	vkRTImage_t           dummyAccum;   // 1x1 RGBA32F always GENERAL

	VkBuffer              dummyReservoirBuf;
	VmaAllocation         dummyReservoirAlloc;
	uint32_t              dummyReservoirGen;
	uint64_t              reservoirBytes;
	uint64_t              totalImageBytes;
	bool                  gbufClearedForPrimaryRays;

	// Trace extent whose shared targets last failed to allocate, failures in a row, and the RT frame
	uint32_t              targetFailW;
	uint32_t              targetFailH;
	uint32_t              targetFailStreak;
	uint64_t              targetFailFrame;
};

static vkRTPassState_t vkRTPass;

// RT frames between attempts to allocate pass targets that failed at the same extent
static const uint32_t RT_ALLOC_RETRY_FRAMES = 120u;

static uint32_t VK_RT_FormatBytes( VkFormat fmt ) {
	switch ( fmt ) {
		case VK_FORMAT_R32G32B32A32_SFLOAT: return 16u;
		case VK_FORMAT_R16G16B16A16_SFLOAT: return 8u;
		case VK_FORMAT_D32_SFLOAT:          return 4u;
		case VK_FORMAT_R8G8B8A8_UNORM:      return 4u;
		case VK_FORMAT_R8G8_UNORM:          return 2u;
		case VK_FORMAT_R8_UNORM:            return 1u;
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
	out.gen = ++vkRTNextImageGen;
	out.bytes = static_cast<uint64_t>( w ) * static_cast<uint64_t>( h ) * VK_RT_FormatBytes( fmt );
	vkRTPass.totalImageBytes += out.bytes;
	return true;
}

static VkImageAspectFlags VK_RT_DepthBarrierAspect( VkFormat fmt ) {
	if ( fmt == VK_FORMAT_D24_UNORM_S8_UINT
			|| fmt == VK_FORMAT_D32_SFLOAT_S8_UINT
			|| fmt == VK_FORMAT_D16_UNORM_S8_UINT ) {
		return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
	}
	return VK_IMAGE_ASPECT_DEPTH_BIT;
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
		case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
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
			mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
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

static void VK_RT_FlushDeferredPassResources( bool forceAll ) {
	size_t keepImg = 0u;
	for ( size_t i = 0u; i < vkRTDeferredPassImgs.size(); ++i ) {
		auto &di = vkRTDeferredPassImgs[ i ];
		if ( !forceAll && di.retireCountdown > 1u ) {
			di.retireCountdown--;
			vkRTDeferredPassImgs[ keepImg++ ] = di;
			continue;
		}
		if ( di.view != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, di.view, NULL );
		}
		if ( di.image != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, di.image, di.allocation );
		}
	}
	vkRTDeferredPassImgs.resize( keepImg );

	size_t keepBuf = 0u;
	for ( size_t i = 0u; i < vkRTDeferredPassBufs.size(); ++i ) {
		auto &db = vkRTDeferredPassBufs[ i ];
		if ( !forceAll && db.retireCountdown > 1u ) {
			db.retireCountdown--;
			vkRTDeferredPassBufs[ keepBuf++ ] = db;
			continue;
		}
		if ( db.buffer != VK_NULL_HANDLE && vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, db.buffer, db.allocation );
		}
	}
	vkRTDeferredPassBufs.resize( keepBuf );
}

static void VK_RT_RetireImage( vkRTImage_t &img, bool defer ) {
	if ( img.image != VK_NULL_HANDLE ) {
		if ( vkRTPass.totalImageBytes >= img.bytes ) {
			vkRTPass.totalImageBytes -= img.bytes;
		} else {
			vkRTPass.totalImageBytes = 0;
		}
		if ( defer ) {
			vkRTDeferredPassImgs.push_back( { img.image, img.view, img.allocation, (uint32_t)VK_FRAMES_IN_FLIGHT + 1u } );
		} else {
			if ( img.view != VK_NULL_HANDLE && vkCtx.device != VK_NULL_HANDLE ) {
				vkDestroyImageView( vkCtx.device, img.view, NULL );
			}
			if ( vkCtx.allocator != VK_NULL_HANDLE ) {
				vmaDestroyImage( vkCtx.allocator, img.image, img.allocation );
			}
		}
	}
	memset( &img, 0, sizeof( img ) );
}

static void VK_RT_DestroyEyeTargets( vkRTEyeHistory_t &eye, int eyeIdx, bool defer = false ) {
	VK_RT_RetireImage( eye.gNormalRough[ 0 ], defer );
	VK_RT_RetireImage( eye.gNormalRough[ 1 ], defer );
	VK_RT_RetireImage( eye.tempDiff[ 0 ], defer );
	VK_RT_RetireImage( eye.tempDiff[ 1 ], defer );
	VK_RT_RetireImage( eye.tempSpec[ 0 ], defer );
	VK_RT_RetireImage( eye.tempSpec[ 1 ], defer );
	VK_RT_RetireImage( eye.tempSH1[ 0 ], defer );
	VK_RT_RetireImage( eye.tempSH1[ 1 ], defer );
	VK_RT_RetireImage( eye.moments[ 0 ], defer );
	VK_RT_RetireImage( eye.moments[ 1 ], defer );
	VK_RT_RetireImage( eye.accumRef, defer );
	VK_RT_RetireImage( eye.taauHistory[ 0 ], defer );
	VK_RT_RetireImage( eye.taauHistory[ 1 ], defer );
	for ( int i = 0; i < 2; ++i ) {
		if ( eye.reservoirBufs[ i ] != VK_NULL_HANDLE ) {
			if ( defer ) {
				vkRTDeferredPassBufs.push_back( { eye.reservoirBufs[ i ], eye.reservoirAllocs[ i ], (uint32_t)VK_FRAMES_IN_FLIGHT + 1u } );
			} else if ( vkCtx.allocator != VK_NULL_HANDLE ) {
				vmaDestroyBuffer( vkCtx.allocator, eye.reservoirBufs[ i ], eye.reservoirAllocs[ i ] );
			}
		}
		eye.reservoirBufs[ i ] = VK_NULL_HANDLE;
		eye.reservoirAllocs[ i ] = VK_NULL_HANDLE;
		eye.reservoirGen[ i ] = 0u;
	}
	eye.allocated = false;
	eye.historyIdx = 0;
	eye.historyValid = false;
	eye.svgfHistoryValid = false;
	eye.extraHistoryValid = false;
	eye.aoHistoryValid = false;
	eye.reflHistoryValid = false;
	eye.reservoirsInitialized = false;
	eye.hasPrevViewMats = false;
	eye.lastUsedFrame = 0;
	eye.taauHistIdx = 0;
	eye.taauHistoryValid = false;
	eye.taauPhase = 0u;
	eye.curJitterPx[ 0 ] = eye.curJitterPx[ 1 ] = 0.0f;
	eye.prevJitterPx[ 0 ] = eye.prevJitterPx[ 1 ] = 0.0f;
	// Freed targets leave room, so lazy allocations that failed may try again at once
	eye.taauFailW = eye.taauFailH = 0u;
	eye.taauFailFrame = 0u;
	eye.reservoirFailW = eye.reservoirFailH = 0u;
	eye.reservoirFailFrame = 0u;
	vkRTPrevEntityHistory[ eyeIdx ].clear();
	vkRTNextEntityHistory[ eyeIdx ].clear();
}

static void VK_RT_DestroyTargets( bool defer = false ) {
	if ( !defer && vkCtx.device != VK_NULL_HANDLE
			&& ( vkRTPass.width > 0 || !vkRTDeferredPassImgs.empty() || !vkRTDeferredPassBufs.empty() ) ) {
		vkDeviceWaitIdle( vkCtx.device );
	}
	VK_RT_DestroyEyeTargets( vkRTPass.eyes[ 0 ], 0, defer );
	VK_RT_DestroyEyeTargets( vkRTPass.eyes[ 1 ], 1, defer );
	VK_RT_RetireImage( vkRTPass.gAlbedoMetal, defer );
	VK_RT_RetireImage( vkRTPass.gEmissiveFlags, defer );
	VK_RT_RetireImage( vkRTPass.gWorldPosFlags, defer );
	VK_RT_RetireImage( vkRTPass.gMotionGeoN, defer );
	VK_RT_RetireImage( vkRTPass.gDepth, defer );
	VK_RT_RetireImage( vkRTPass.rawDiff, defer );
	VK_RT_RetireImage( vkRTPass.rawSpec, defer );
	VK_RT_RetireImage( vkRTPass.rawIndirect, defer );
	VK_RT_RetireImage( vkRTPass.rawSH1, defer );
	VK_RT_RetireImage( vkRTPass.tempGrad[ 0 ], defer );
	VK_RT_RetireImage( vkRTPass.tempGrad[ 1 ], defer );
	VK_RT_RetireImage( vkRTPass.compositeOut, defer );
	VK_RT_RetireImage( vkRTPass.upscaleOut, defer );
	VK_RT_RetireImage( vkRTPass.dummyRead, defer );
	VK_RT_RetireImage( vkRTPass.dummyStorage, defer );
	VK_RT_RetireImage( vkRTPass.dummyAccum, defer );

	if ( vkRTPass.dummyReservoirBuf != VK_NULL_HANDLE ) {
		if ( defer ) {
			vkRTDeferredPassBufs.push_back( { vkRTPass.dummyReservoirBuf, vkRTPass.dummyReservoirAlloc, (uint32_t)VK_FRAMES_IN_FLIGHT + 1u } );
		} else if ( vkCtx.allocator != VK_NULL_HANDLE ) {
			vmaDestroyBuffer( vkCtx.allocator, vkRTPass.dummyReservoirBuf, vkRTPass.dummyReservoirAlloc );
		}
	}
	if ( !defer ) {
		VK_RT_FlushDeferredPassResources( true );
	}
	vkRTPass.dummyReservoirBuf = VK_NULL_HANDLE;
	vkRTPass.dummyReservoirAlloc = VK_NULL_HANDLE;
	vkRTPass.dummyReservoirGen = 0u;
	vkRTPass.width = 0;
	vkRTPass.height = 0;
	vkRTPass.gradWidth = 0;
	vkRTPass.gradHeight = 0;
	vkRTPass.totalImageBytes = 0;
	vkRTPass.reservoirBytes = 0;
	vkRTPass.gbufClearedForPrimaryRays = false;
	memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
	memset( vkRTPass.lastPresentGen, 0, sizeof( vkRTPass.lastPresentGen ) );
	memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
	vkRTPass.activeCompCmd = VK_NULL_HANDLE;
	vkRTPass.lastCompPipe = VK_NULL_HANDLE;
	vkRTPass.lastCompSceneSet = VK_NULL_HANDLE;
}

static bool VK_RT_EnsureEyeTargets( int eyeIdx ) {
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	if ( eye.allocated ) {
		return true;
	}
	if ( vkRTPass.width == 0 || vkRTPass.height == 0 ) {
		return false;
	}
	const uint32_t w = vkRTPass.width;
	const uint32_t h = vkRTPass.height;
	const VkImageUsageFlags gbufUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	const VkImageUsageFlags rwUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	bool ok = true;
	ok = ok && VK_RT_CreateImage( eye.gNormalRough[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( eye.gNormalRough[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( eye.tempDiff[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( eye.tempDiff[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( eye.tempSpec[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( eye.tempSpec[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	const VkImageUsageFlags momentsUsage = rwUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ok = ok && VK_RT_CreateImage( eye.moments[ 0 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, momentsUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( eye.moments[ 1 ], w, h, VK_FORMAT_R16G16B16A16_SFLOAT, momentsUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	if ( !ok ) {
		VK_RT_DestroyEyeTargets( eye, eyeIdx );
		return false;
	}
	eye.allocated = true;
	eye.historyIdx = 0;
	eye.historyValid = false;
	eye.svgfHistoryValid = false;
	eye.extraHistoryValid = false;
	eye.aoHistoryValid = false;
	eye.reflHistoryValid = false;
	eye.hasPrevViewMats = false;
	return true;
}

static bool VK_RT_EnsureReservoirs( int eyeIdx ) {
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	if ( eye.reservoirBufs[ 0 ] != VK_NULL_HANDLE ) {
		return true;
	}
	const uint32_t w = vkRTPass.width;
	const uint32_t h = vkRTPass.height;
	if ( w == 0 || h == 0 ) {
		return false;
	}
	// Without reservoirs the path tracer samples lights directly. An extent that failed is retried
	// every RT_ALLOC_RETRY_FRAMES and reported once.
	const bool knownFailure = ( w == eye.reservoirFailW && h == eye.reservoirFailH );
	if ( knownFailure && VK_RT_FrameCounter() < eye.reservoirFailFrame + RT_ALLOC_RETRY_FRAMES ) {
		return false;
	}
	const VkDeviceSize resSize = static_cast<VkDeviceSize>( w ) * static_cast<VkDeviceSize>( h ) * 32ull;
	// Respect device maxStorageBufferRange (VUID-VkDescriptorBufferInfo-range-00342 at 4K+ on 128 MiB drivers).
	if ( vkCtx.rtMaxStorageBufferRange > 0u && resSize > static_cast<VkDeviceSize>( vkCtx.rtMaxStorageBufferRange ) ) {
		if ( !knownFailure ) {
			common->Warning( "Vulkan RT: a %ux%u ReSTIR reservoir buffer needs %u MiB, over the device's %u MiB storage buffer range; ReSTIR is off at this size",
				w, h, static_cast<unsigned int>( resSize >> 20 ), static_cast<unsigned int>( vkCtx.rtMaxStorageBufferRange >> 20 ) );
		}
		eye.reservoirFailW = w;
		eye.reservoirFailH = h;
		eye.reservoirFailFrame = VK_RT_FrameCounter();
		return false;
	}
	for ( int i = 0; i < 2; ++i ) {
		VkBufferCreateInfo bci = {};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = resSize;
		bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VmaAllocationCreateInfo aci = {};
		aci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		if ( vmaCreateBuffer( vkCtx.allocator, &bci, &aci, &eye.reservoirBufs[ i ], &eye.reservoirAllocs[ i ], NULL ) != VK_SUCCESS ) {
			for ( int j = 0; j < i; ++j ) {
				vmaDestroyBuffer( vkCtx.allocator, eye.reservoirBufs[ j ], eye.reservoirAllocs[ j ] );
				eye.reservoirBufs[ j ] = VK_NULL_HANDLE;
				eye.reservoirAllocs[ j ] = VK_NULL_HANDLE;
				eye.reservoirGen[ j ] = 0u;
				if ( vkRTPass.reservoirBytes >= resSize ) {
					vkRTPass.reservoirBytes -= resSize;
				}
			}
			if ( !knownFailure ) {
				common->Warning( "Vulkan RT: could not allocate the %ux%u ReSTIR reservoirs (2 x %u MiB); ReSTIR is off, retrying every %u frames",
					w, h, static_cast<unsigned int>( resSize >> 20 ), RT_ALLOC_RETRY_FRAMES );
			}
			eye.reservoirFailW = w;
			eye.reservoirFailH = h;
			eye.reservoirFailFrame = VK_RT_FrameCounter();
			return false;
		}
		eye.reservoirGen[ i ] = ++vkRTNextBufGen;
		vkRTPass.reservoirBytes += resSize;
	}
	eye.reservoirFailW = eye.reservoirFailH = 0u;
	eye.reservoirsInitialized = false;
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
	if ( img.image != VK_NULL_HANDLE ) {
		// Defer destruction behind the active slot's fence so handles already referenced in the
		// currently recording command buffer are never destroyed mid-command-buffer.
		VK_RT_RetireImage( img, true );
		memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
		memset( vkRTPass.lastPresentGen, 0, sizeof( vkRTPass.lastPresentGen ) );
		memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
	}
	return VK_RT_CreateImage( img, nativeW, nativeH, fmt,
			VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT );
}

// True while a TAAU history allocation that failed at this native extent waits for its retry.
// The view then takes the spatial upscaler, which does not undo the Halton jitter, so
// VK_RT_BeginViewJitter leaves the trace unjittered too.
static bool VK_RT_TaauBlocked( const vkRTEyeHistory_t &eye, uint32_t nativeW, uint32_t nativeH ) {
	return eye.taauFailW != 0u && eye.taauFailW == nativeW && eye.taauFailH == nativeH
		&& VK_RT_FrameCounter() < eye.taauFailFrame + RT_ALLOC_RETRY_FRAMES;
}

// Lazy-allocate per-eye native-res RGBA16F TAAU ping-pong history ONLY when TAAU is active.
// Replaces shared spatial upscaleOut so 1440p r_rtScale 0.50 stays strictly within the 256 MiB VRAM budget.
static bool VK_RT_EnsureTaauTargets( int eyeIdx, uint32_t nativeW, uint32_t nativeH ) {
	if ( nativeW == 0u || nativeH == 0u ) {
		return false;
	}
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	if ( eye.taauHistory[ 0 ].image != VK_NULL_HANDLE && eye.taauHistory[ 1 ].image != VK_NULL_HANDLE
			&& eye.taauHistory[ 0 ].width == nativeW && eye.taauHistory[ 0 ].height == nativeH ) {
		return true;
	}
	if ( eye.taauHistory[ 0 ].image != VK_NULL_HANDLE || eye.taauHistory[ 1 ].image != VK_NULL_HANDLE ) {
		VK_RT_RetireImage( eye.taauHistory[ 0 ], true );
		VK_RT_RetireImage( eye.taauHistory[ 1 ], true );
		memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
		memset( vkRTPass.lastPresentGen, 0, sizeof( vkRTPass.lastPresentGen ) );
		memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
	}
	const VkImageUsageFlags rwUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	bool ok = VK_RT_CreateImage( eye.taauHistory[ 0 ], nativeW, nativeH, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT )
		&& VK_RT_CreateImage( eye.taauHistory[ 1 ], nativeW, nativeH, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	if ( !ok ) {
		// Created in this call and never recorded, so they can go at once.
		VK_RT_RetireImage( eye.taauHistory[ 0 ], false );
		VK_RT_RetireImage( eye.taauHistory[ 1 ], false );
		eye.taauHistoryValid = false;
		if ( eye.taauFailW != nativeW || eye.taauFailH != nativeH ) {
			common->Warning( "Vulkan RT: could not allocate the %ux%u TAAU history; using the spatial upscaler, retrying every %u frames",
				nativeW, nativeH, RT_ALLOC_RETRY_FRAMES );
		}
		eye.taauFailW = nativeW;
		eye.taauFailH = nativeH;
		eye.taauFailFrame = VK_RT_FrameCounter();
		return false;
	}
	eye.taauFailW = eye.taauFailH = 0u;
	// The histories replace the shared spatial output. Free it only once they exist: after a
	// failed allocation the spatial path still draws through it.
	if ( vkRTPass.upscaleOut.image != VK_NULL_HANDLE ) {
		VK_RT_RetireImage( vkRTPass.upscaleOut, true );
		memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
		memset( vkRTPass.lastPresentGen, 0, sizeof( vkRTPass.lastPresentGen ) );
		memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
	}
	eye.taauHistIdx = 0;
	eye.taauHistoryValid = false;
	return true;
}

// Lazy-allocate the shared rawSH1 + per-eye tempSH1[2] targets only when active (RT-10 / RT-13)
static bool VK_RT_EnsureExtraTargets( int eyeIdx ) {
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	if ( vkRTPass.rawSH1.image != VK_NULL_HANDLE && eye.tempSH1[ 0 ].image != VK_NULL_HANDLE
			&& eye.tempSH1[ 1 ].image != VK_NULL_HANDLE ) {
		return true;
	}
	bool ok = VK_RT_EnsureLazyImage( vkRTPass.rawSH1, VK_FORMAT_R16G16B16A16_SFLOAT )
		&& VK_RT_EnsureLazyImage( eye.tempSH1[ 0 ], VK_FORMAT_R16G16B16A16_SFLOAT )
		&& VK_RT_EnsureLazyImage( eye.tempSH1[ 1 ], VK_FORMAT_R16G16B16A16_SFLOAT );
	if ( ok ) {
		eye.extraHistoryValid = false;
	}
	return ok;
}

// Releases a failed shared-target allocation at w x h and counts the failures in a row there;
// the second one warns once. The release stays deferred: a forced flush would also free the
// previous extent's targets, which the open command buffer may still reference.
static void VK_RT_NoteTargetFailure( uint32_t w, uint32_t h ) {
	VK_RT_DestroyTargets( true );
	if ( w != vkRTPass.targetFailW || h != vkRTPass.targetFailH ) {
		vkRTPass.targetFailStreak = 0u;
	}
	vkRTPass.targetFailW = w;
	vkRTPass.targetFailH = h;
	vkRTPass.targetFailFrame = VK_RT_FrameCounter();
	if ( ++vkRTPass.targetFailStreak == 2u ) {
		common->Warning( "Vulkan RT: could not allocate the %ux%u ray-tracing targets; drawing rasterized, retrying every %u frames",
			w, h, RT_ALLOC_RETRY_FRAMES );
	}
}

static bool VK_RT_EnsureTargets( uint32_t w, uint32_t h, int eyeIdx ) {
	if ( w == 0 || h == 0 ) {
		return false;
	}
	if ( vkRTPass.width == w && vkRTPass.height == h ) {
		return VK_RT_EnsureEyeTargets( eyeIdx );
	}
	// After two failures in a row at this extent, try again only every RT_ALLOC_RETRY_FRAMES: each
	// attempt can wait for the device to go idle and makes over 20 allocations.
	if ( vkRTPass.targetFailStreak >= 2u && w == vkRTPass.targetFailW && h == vkRTPass.targetFailH
			&& VK_RT_FrameCounter() < vkRTPass.targetFailFrame + RT_ALLOC_RETRY_FRAMES ) {
		return false;
	}
	// Defer retirement of old-size targets until the active slot fence completes so resizing
	// never destroys VkImage/VkBuffer handles referenced earlier in an open command buffer.
	VK_RT_DestroyTargets( vkRTPass.width != 0 || vkRTPass.height != 0 );

	const VkImageUsageFlags gbufUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	const VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	const VkImageUsageFlags rwUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	const VkFormat depthFmt = ( vkCtx.rtDepthFormat != VK_FORMAT_UNDEFINED ) ? vkCtx.rtDepthFormat : VK_FORMAT_D32_SFLOAT;

	const uint32_t gW = Max( 1u, ( w + 2u ) / 3u );
	const uint32_t gH = Max( 1u, ( h + 2u ) / 3u );

	bool ok = true;
	ok = ok && VK_RT_CreateImage( vkRTPass.gAlbedoMetal, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gEmissiveFlags, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gWorldPosFlags, w, h, VK_FORMAT_R32G32B32A32_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gMotionGeoN, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, gbufUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.gDepth, w, h, depthFmt, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT );

	ok = ok && VK_RT_CreateImage( vkRTPass.rawDiff, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.rawSpec, w, h, VK_FORMAT_R16G16B16A16_SFLOAT, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempGrad[ 0 ], gW, gH, VK_FORMAT_R8G8B8A8_UNORM, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
	ok = ok && VK_RT_CreateImage( vkRTPass.tempGrad[ 1 ], gW, gH, VK_FORMAT_R8G8B8A8_UNORM, rwUsage, VK_IMAGE_ASPECT_COLOR_BIT );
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
		} else {
			vkRTPass.dummyReservoirGen = ++vkRTNextBufGen;
		}
	}

	if ( !ok ) {
		VK_RT_NoteTargetFailure( w, h );
		return false;
	}
	vkRTPass.width = w;
	vkRTPass.height = h;
	vkRTPass.gradWidth = gW;
	vkRTPass.gradHeight = gH;
	if ( !VK_RT_EnsureEyeTargets( eyeIdx ) ) {
		VK_RT_NoteTargetFailure( w, h );
		return false;
	}
	vkRTPass.targetFailStreak = 0u;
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

static VkPipeline VK_RT_CreateComputePipeline( VkShaderModule mod, const uint32_t *specVal = NULL,
		const uint32_t *specVal1 = NULL, const uint32_t *specVal2 = NULL ) {
	if ( mod == VK_NULL_HANDLE || vkRTPass.compPipelineLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	VkSpecializationMapEntry specEntries[ 3 ] = {
		{ 0u, 0u, sizeof( uint32_t ) },
		{ 1u, sizeof( uint32_t ), sizeof( uint32_t ) },
		{ 2u, 2u * sizeof( uint32_t ), sizeof( uint32_t ) }
	};
	uint32_t specData[ 3 ] = {
		specVal != NULL ? *specVal : 0u,
		specVal1 != NULL ? *specVal1 : 0u,
		specVal2 != NULL ? *specVal2 : 0u
	};
	VkSpecializationInfo specInfo = {};
	specInfo.mapEntryCount = ( specVal != NULL )
		? ( specVal1 != NULL ? ( specVal2 != NULL ? 3u : 2u ) : 1u ) : 0u;
	specInfo.pMapEntries = specEntries;
	specInfo.dataSize = specInfo.mapEntryCount * sizeof( uint32_t );
	specInfo.pData = specData;

	VkComputePipelineCreateInfo ci = {};
	ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
	ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	ci.stage.module = mod;
	ci.stage.pName = "main";
	ci.stage.pSpecializationInfo = specInfo.mapEntryCount > 0u ? &specInfo : NULL;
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
	attrs[ 0 ] = { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, DRAWVERT_XYZ_OFFSET };
	attrs[ 1 ] = { 1, 0, VK_FORMAT_R8G8B8A8_UNORM,   DRAWVERT_COLOR_OFFSET };
	attrs[ 2 ] = { 2, 0, VK_FORMAT_R32G32B32_SFLOAT, DRAWVERT_NORMAL_OFFSET };
	attrs[ 3 ] = { 3, 0, VK_FORMAT_R32G32B32_SFLOAT, DRAWVERT_TANGENT0_OFFSET };
	attrs[ 4 ] = { 4, 0, VK_FORMAT_R32G32B32_SFLOAT, DRAWVERT_TANGENT1_OFFSET };
	attrs[ 5 ] = { 5, 0, VK_FORMAT_R32G32_SFLOAT,    DRAWVERT_ST_OFFSET };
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
		VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,
		VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE, VK_DYNAMIC_STATE_DEPTH_BIAS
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
	rend.depthAttachmentFormat = ( vkCtx.rtDepthFormat != VK_FORMAT_UNDEFINED ) ? vkCtx.rtDepthFormat : VK_FORMAT_D32_SFLOAT;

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

bool VK_RT_InitPasses( void ) {
	if ( vkRTPass.initialized ) {
		return true;
	}
	if ( vkCtx.device == VK_NULL_HANDLE ) {
		return false;
	}
	memset( &vkRTPass, 0, sizeof( vkRTPass ) );

	auto failPasses = []( const char *reason ) -> bool {
		common->Warning( "Vulkan RT: %s", reason );
		VK_RT_ShutdownPasses();
		return false;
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
		return failPasses( "failed to create RT pass point sampler" );
	}

	sci.magFilter = VK_FILTER_LINEAR;
	sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	if ( vkCreateSampler( vkCtx.device, &sci, NULL, &vkRTPass.linearSampler ) != VK_SUCCESS ) {
		return failPasses( "failed to create RT pass linear sampler" );
	}

	// Load all compiled SPIR-V RT shader modules
	vkRTPass.gbufVertMod           = VK_RT_CreateShaderModule( vk_rt_gbuffer_vert_spv, vk_rt_gbuffer_vert_spv_size );
	vkRTPass.gbufPrevVertMod       = VK_RT_CreateShaderModule( vk_rt_gbuffer_prev_vert_spv, vk_rt_gbuffer_prev_vert_spv_size );
	vkRTPass.gbufFragMod           = VK_RT_CreateShaderModule( vk_rt_gbuffer_frag_spv, vk_rt_gbuffer_frag_spv_size );
	vkRTPass.shadowVertMod         = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_vert_spv, vk_interaction_rt_shadow_vert_spv_size );
	vkRTPass.shadowFragMod         = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_frag_spv, vk_interaction_rt_shadow_frag_spv_size );
	vkRTPass.shadowHdrFragMod      = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_hdr_frag_spv, vk_interaction_rt_shadow_hdr_frag_spv_size );
	vkRTPass.shadowBlendFragMod    = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_blend_frag_spv, vk_interaction_rt_shadow_blend_frag_spv_size );
	vkRTPass.shadowBlendHdrFragMod = VK_RT_CreateShaderModule( vk_interaction_rt_shadow_blend_hdr_frag_spv, vk_interaction_rt_shadow_blend_hdr_frag_spv_size );
	vkRTPass.volumetricRtFragMod   = VK_RT_CreateShaderModule( vk_volumetric_inject_rt_frag_spv, vk_volumetric_inject_rt_frag_spv_size );
	vkRTPass.softParticleRtVertMod = VK_RT_CreateShaderModule( vk_soft_particle_rt_vert_spv, vk_soft_particle_rt_vert_spv_size );
	vkRTPass.softParticleRtFragMod = VK_RT_CreateShaderModule( vk_soft_particle_rt_frag_spv, vk_soft_particle_rt_frag_spv_size );
	vkRTPass.presentCasFragMod     = VK_RT_CreateShaderModule( vk_rt_present_cas_frag_spv, vk_rt_present_cas_frag_spv_size );
	vkRTPass.skinPackCompMod       = VK_RT_CreateShaderModule( vk_rt_skin_pack_comp_spv, vk_rt_skin_pack_comp_spv_size );
	if ( vkCtx.rtSubgroupBallotSupported ) {
		vkRTPass.lightGridCompMod  = VK_RT_CreateShaderModule( vk_rt_light_grid_comp_spv, vk_rt_light_grid_comp_spv_size );
	}
	vkRTPass.irradCacheCompMod     = VK_RT_CreateShaderModule( vk_rt_irradiance_cache_comp_spv, vk_rt_irradiance_cache_comp_spv_size );
	vkRTPass.aoCompMod             = VK_RT_CreateShaderModule( vk_rt_ao_comp_spv, vk_rt_ao_comp_spv_size );
	vkRTPass.reflCompMod           = VK_RT_CreateShaderModule( vk_rt_reflections_comp_spv, vk_rt_reflections_comp_spv_size );
	vkRTPass.restirCompMod         = VK_RT_CreateShaderModule( vk_rt_restir_di_comp_spv, vk_rt_restir_di_comp_spv_size );
	vkRTPass.pathtraceCompMod      = VK_RT_CreateShaderModule( vk_rt_pathtrace_comp_spv, vk_rt_pathtrace_comp_spv_size );
	vkRTPass.temporalGradCompMod   = VK_RT_CreateShaderModule( vk_rt_temporal_grad_comp_spv, vk_rt_temporal_grad_comp_spv_size );
	vkRTPass.temporalCompMod       = VK_RT_CreateShaderModule( vk_rt_denoise_temporal_comp_spv, vk_rt_denoise_temporal_comp_spv_size );
	vkRTPass.atrousCompMod         = VK_RT_CreateShaderModule( vk_rt_denoise_atrous_comp_spv, vk_rt_denoise_atrous_comp_spv_size );
	vkRTPass.compositeCompMod      = VK_RT_CreateShaderModule( vk_rt_composite_comp_spv, vk_rt_composite_comp_spv_size );
	vkRTPass.upscaleCompMod        = VK_RT_CreateShaderModule( vk_rt_upscale_comp_spv, vk_rt_upscale_comp_spv_size );

	// Only the core passes are required here; the optional ones are checked after the pipelines.
	if ( vkRTPass.gbufVertMod == VK_NULL_HANDLE || vkRTPass.gbufPrevVertMod == VK_NULL_HANDLE
			|| vkRTPass.gbufFragMod == VK_NULL_HANDLE
			|| vkRTPass.shadowVertMod == VK_NULL_HANDLE || vkRTPass.shadowFragMod == VK_NULL_HANDLE
			|| vkRTPass.shadowHdrFragMod == VK_NULL_HANDLE || vkRTPass.shadowBlendFragMod == VK_NULL_HANDLE
			|| vkRTPass.shadowBlendHdrFragMod == VK_NULL_HANDLE
			|| vkRTPass.skinPackCompMod == VK_NULL_HANDLE
			|| vkRTPass.aoCompMod == VK_NULL_HANDLE || vkRTPass.reflCompMod == VK_NULL_HANDLE
			|| vkRTPass.restirCompMod == VK_NULL_HANDLE || vkRTPass.pathtraceCompMod == VK_NULL_HANDLE
			|| vkRTPass.temporalCompMod == VK_NULL_HANDLE || vkRTPass.atrousCompMod == VK_NULL_HANDLE
			|| vkRTPass.compositeCompMod == VK_NULL_HANDLE || vkRTPass.upscaleCompMod == VK_NULL_HANDLE ) {
		return failPasses( "failed to create one or more RT shader modules" );
	}

	// Hybrid shadow interaction & RT volumetric pipeline layouts:
	//   classic: sets 0..5 single image, set 6 interUBO, set 7 rtSceneSetLayout
	//   blend:   set 0 PBR blend (4 images), sets 1..5 single image, set 6 interUBO, set 7 rtSceneSetLayout
	{
		VkDescriptorSetLayout imgLayout   = VK_Exec_SingleImageSetLayout();
		VkDescriptorSetLayout blendLayout = VK_Exec_PBRBlendSetLayout();
		VkDescriptorSetLayout uboLayout   = VK_Exec_InteractionUniformSetLayout();
		VkDescriptorSetLayout rtLayout    = VK_RT_GetSceneSetLayout();
		if ( imgLayout == VK_NULL_HANDLE || uboLayout == VK_NULL_HANDLE || rtLayout == VK_NULL_HANDLE ) {
			return failPasses( "missing descriptor set layouts for RT hybrid shadow pipeline layout" );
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
			return failPasses( "failed to create RT hybrid shadow pipeline layout" );
		}
		if ( blendLayout != VK_NULL_HANDLE ) {
			VkDescriptorSetLayout blendSets[ 8 ] = {
				blendLayout, imgLayout, imgLayout, imgLayout, imgLayout, imgLayout,
				uboLayout, rtLayout
			};
			plci.pSetLayouts = blendSets;
			if ( vkCreatePipelineLayout( vkCtx.device, &plci, NULL, &vkRTPass.shadowBlendInterLayout ) != VK_SUCCESS ) {
				return failPasses( "failed to create RT hybrid PBR-blend shadow pipeline layout" );
			}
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
			return failPasses( "failed to create RT pass descriptor set layout" );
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
			return failPasses( "failed to create RT compute pipeline layout" );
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
				return failPasses( "failed to create RT pass descriptor pool" );
			}
			VkDescriptorSetLayout layouts[ RT_MAX_PASS_SETS_PER_SLOT ];
			for ( int i = 0; i < RT_MAX_PASS_SETS_PER_SLOT; ++i ) layouts[ i ] = vkRTPass.passSetLayout;
			VkDescriptorSetAllocateInfo dsai = {};
			dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			dsai.descriptorPool = vkRTPass.passPools[ s ];
			dsai.descriptorSetCount = RT_MAX_PASS_SETS_PER_SLOT;
			dsai.pSetLayouts = layouts;
			if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, vkRTPass.passSets[ s ] ) != VK_SUCCESS ) {
				return failPasses( "failed to allocate RT pass descriptor sets" );
			}
		}

		// Present single-image descriptor sets (Set 0 of gui pipeline, per slot x 2 stereo eyes)
		const uint32_t presentCount = (uint32_t)VK_FRAMES_IN_FLIGHT * 2u;
		VkDescriptorPoolSize pSize = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, presentCount };
		VkDescriptorPoolCreateInfo ppci = {};
		ppci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		ppci.maxSets = presentCount;
		ppci.poolSizeCount = 1;
		ppci.pPoolSizes = &pSize;
		if ( vkCreateDescriptorPool( vkCtx.device, &ppci, NULL, &vkRTPass.presentPool ) != VK_SUCCESS ) {
			return failPasses( "failed to create RT present descriptor pool" );
		}
		VkDescriptorSetLayout imgLayout = VK_Exec_SingleImageSetLayout();
		if ( imgLayout == VK_NULL_HANDLE ) {
			return failPasses( "missing single-image descriptor set layout for RT present" );
		}
		VkDescriptorSetLayout pLayouts[ VK_FRAMES_IN_FLIGHT * 2 ];
		for ( uint32_t s = 0; s < presentCount; ++s ) pLayouts[ s ] = imgLayout;
		VkDescriptorSet flatPresentSets[ VK_FRAMES_IN_FLIGHT * 2 ];
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkRTPass.presentPool;
		dsai.descriptorSetCount = presentCount;
		dsai.pSetLayouts = pLayouts;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, flatPresentSets ) != VK_SUCCESS ) {
			return failPasses( "failed to allocate RT present descriptor sets" );
		}
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) {
			vkRTPass.presentSets[ s ][ 0 ] = flatPresentSets[ s * 2 + 0 ];
			vkRTPass.presentSets[ s ][ 1 ] = flatPresentSets[ s * 2 + 1 ];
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
			return failPasses( "failed to create RT skin pack descriptor set layout" );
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
			return failPasses( "failed to create RT skin pack pipeline layout" );
		}
		VkDescriptorPoolSize spSize = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, (uint32_t)VK_FRAMES_IN_FLIGHT * 2u };
		VkDescriptorPoolCreateInfo dpci = {};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.maxSets = (uint32_t)VK_FRAMES_IN_FLIGHT;
		dpci.poolSizeCount = 1;
		dpci.pPoolSizes = &spSize;
		if ( vkCreateDescriptorPool( vkCtx.device, &dpci, NULL, &vkRTPass.skinPackPool ) != VK_SUCCESS ) {
			return failPasses( "failed to create RT skin pack descriptor pool" );
		}
		VkDescriptorSetLayout spLayouts[ VK_FRAMES_IN_FLIGHT ];
		for ( int s = 0; s < VK_FRAMES_IN_FLIGHT; ++s ) spLayouts[ s ] = vkRTPass.skinPackSetLayout;
		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = vkRTPass.skinPackPool;
		dsai.descriptorSetCount = (uint32_t)VK_FRAMES_IN_FLIGHT;
		dsai.pSetLayouts = spLayouts;
		if ( vkAllocateDescriptorSets( vkCtx.device, &dsai, vkRTPass.skinPackSets ) != VK_SUCCESS ) {
			return failPasses( "failed to allocate RT skin pack descriptor sets" );
		}
		VkComputePipelineCreateInfo cpci = {};
		cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cpci.stage.module = vkRTPass.skinPackCompMod;
		cpci.stage.pName = "main";
		cpci.layout = vkRTPass.skinPackPipeLayout;
		const auto skinPackStart = std::chrono::steady_clock::now();
		const VkResult skinPackRes = vkCreateComputePipelines( vkCtx.device, vkCtx.pipelineCache, 1, &cpci, NULL, &vkRTPass.skinPackPipe );
		VK_Device_RecordPipelineCreation( static_cast<uint64>(
			std::chrono::duration_cast<std::chrono::microseconds>( std::chrono::steady_clock::now() - skinPackStart ).count() ) );
		if ( skinPackRes != VK_SUCCESS ) {
			return failPasses( "failed to create RT skin pack compute pipeline" );
		}
	}

	// Build compute pipelines & G-buffer pipelines (with P3 specialization splits)
	const uint32_t spec0 = 0u;
	const uint32_t spec1 = 1u;
	const uint32_t spec2 = 2u;
	vkRTPass.gbufPipeline           = VK_RT_CreateGBufferPipeline( false );
	vkRTPass.gbufPrevPipeline       = VK_RT_CreateGBufferPipeline( true );
	vkRTPass.lightGridPipe          = ( vkRTPass.lightGridCompMod != VK_NULL_HANDLE )
		? VK_RT_CreateComputePipeline( vkRTPass.lightGridCompMod ) : VK_NULL_HANDLE;
	vkRTPass.irradCachePipe         = VK_RT_CreateComputePipeline( vkRTPass.irradCacheCompMod );
	vkRTPass.aoPipeOnly             = VK_RT_CreateComputePipeline( vkRTPass.aoCompMod, &spec0 );
	vkRTPass.aoPipeWithGI           = VK_RT_CreateComputePipeline( vkRTPass.aoCompMod, &spec1 );
	vkRTPass.reflPipe               = VK_RT_CreateComputePipeline( vkRTPass.reflCompMod );
	vkRTPass.restirPipeStage0            = VK_RT_CreateComputePipeline( vkRTPass.restirCompMod, &spec0 );
	vkRTPass.restirPipeStage1            = VK_RT_CreateComputePipeline( vkRTPass.restirCompMod, &spec1 );
	vkRTPass.pathtracePipeFast1SppReSTIR = VK_RT_CreateComputePipeline( vkRTPass.pathtraceCompMod, &spec0, &spec1, &spec1 );
	vkRTPass.pathtracePipeFast1Spp       = VK_RT_CreateComputePipeline( vkRTPass.pathtraceCompMod, &spec0, &spec1, &spec0 );
	vkRTPass.pathtracePipeFastMulti      = VK_RT_CreateComputePipeline( vkRTPass.pathtraceCompMod, &spec0, &spec0, &spec0 );
	vkRTPass.pathtracePipeGeneral        = VK_RT_CreateComputePipeline( vkRTPass.pathtraceCompMod, &spec1, &spec0, &spec0 );
	vkRTPass.temporalGradPipe            = VK_RT_CreateComputePipeline( vkRTPass.temporalGradCompMod );
	vkRTPass.temporalPipe                = VK_RT_CreateComputePipeline( vkRTPass.temporalCompMod );
	vkRTPass.atrousPipeStep1             = VK_RT_CreateComputePipeline( vkRTPass.atrousCompMod, &spec0 );
	vkRTPass.atrousPipeStep2             = VK_RT_CreateComputePipeline( vkRTPass.atrousCompMod, &spec1 );
	vkRTPass.atrousPipeStepN             = VK_RT_CreateComputePipeline( vkRTPass.atrousCompMod, &spec2 );
	vkRTPass.compositePipe               = VK_RT_CreateComputePipeline( vkRTPass.compositeCompMod );
	vkRTPass.upscalePipe                 = VK_RT_CreateComputePipeline( vkRTPass.upscaleCompMod );

	if ( vkRTPass.gbufPipeline == VK_NULL_HANDLE || vkRTPass.gbufPrevPipeline == VK_NULL_HANDLE
			|| vkRTPass.aoPipeOnly == VK_NULL_HANDLE || vkRTPass.aoPipeWithGI == VK_NULL_HANDLE
			|| vkRTPass.reflPipe == VK_NULL_HANDLE
			|| vkRTPass.restirPipeStage0 == VK_NULL_HANDLE || vkRTPass.restirPipeStage1 == VK_NULL_HANDLE
			|| vkRTPass.pathtracePipeGeneral == VK_NULL_HANDLE
			|| vkRTPass.temporalPipe == VK_NULL_HANDLE
			|| vkRTPass.atrousPipeStep1 == VK_NULL_HANDLE || vkRTPass.atrousPipeStep2 == VK_NULL_HANDLE
			|| vkRTPass.atrousPipeStepN == VK_NULL_HANDLE
			|| vkRTPass.compositePipe == VK_NULL_HANDLE
			|| vkRTPass.upscalePipe == VK_NULL_HANDLE ) {
		return failPasses( "failed to create one or more RT pipelines" );
	}

	// Optional pieces fail soft: their callers check the handle and fall back, so one of them
	// failing does not turn ray tracing off for the session. The light grid and the irradiance
	// cache also gate their frame flags (VK_RT_LightGridAvailable, VK_RT_IrradianceCacheAvailable).
	auto warnMissing = []( bool missing, const char *what ) {
		if ( missing ) {
			common->Warning( "Vulkan RT: %s", what );
		}
	};
	warnMissing( vkRTPass.presentCasFragMod == VK_NULL_HANDLE,
		"present sharpening shader unavailable; presenting without CAS" );
	warnMissing( vkRTPass.softParticleRtVertMod == VK_NULL_HANDLE || vkRTPass.softParticleRtFragMod == VK_NULL_HANDLE,
		"RT-lit particle shaders unavailable; particles keep their raster lighting" );
	warnMissing( vkRTPass.volumetricRtFragMod == VK_NULL_HANDLE,
		"RT volumetric shader unavailable; volumetric light uses the non-RT path" );
	warnMissing( vkCtx.rtSubgroupBallotSupported && vkRTPass.lightGridPipe == VK_NULL_HANDLE,
		"light grid pipeline unavailable; lights are sampled without the grid" );
	warnMissing( vkRTPass.irradCachePipe == VK_NULL_HANDLE,
		"irradiance cache pipeline unavailable; running without the cache" );
	warnMissing( vkRTPass.temporalGradPipe == VK_NULL_HANDLE,
		"anti-lag gradient pipeline unavailable; the denoiser runs without it" );
	warnMissing( vkRTPass.pathtracePipeFast1SppReSTIR == VK_NULL_HANDLE || vkRTPass.pathtracePipeFast1Spp == VK_NULL_HANDLE
			|| vkRTPass.pathtracePipeFastMulti == VK_NULL_HANDLE,
		"a specialized path-trace pipeline is unavailable; the general one stands in" );

	vkRTPass.initialized = true;
	return true;
}

void VK_RT_InvalidateShadowPipelines( void ) {
	// Shadow interaction & RT volumetric pipelines are cached inside vk_GuiExecutor's
	// special pipeline cache and invalidated automatically on format/target changes.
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
		destroyPipe( vkRTPass.aoPipeOnly );
		destroyPipe( vkRTPass.aoPipeWithGI );
		destroyPipe( vkRTPass.reflPipe );
		destroyPipe( vkRTPass.restirPipeStage0 );
		destroyPipe( vkRTPass.restirPipeStage1 );
		destroyPipe( vkRTPass.pathtracePipeFast1SppReSTIR );
		destroyPipe( vkRTPass.pathtracePipeFast1Spp );
		destroyPipe( vkRTPass.pathtracePipeFastMulti );
		destroyPipe( vkRTPass.pathtracePipeGeneral );
		destroyPipe( vkRTPass.temporalGradPipe );
		destroyPipe( vkRTPass.temporalPipe );
		destroyPipe( vkRTPass.atrousPipeStep1 );
		destroyPipe( vkRTPass.atrousPipeStep2 );
		destroyPipe( vkRTPass.atrousPipeStepN );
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
		if ( vkRTPass.shadowBlendInterLayout != VK_NULL_HANDLE ) {
			vkDestroyPipelineLayout( vkCtx.device, vkRTPass.shadowBlendInterLayout, NULL );
			vkRTPass.shadowBlendInterLayout = VK_NULL_HANDLE;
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
		destroyMod( vkRTPass.shadowHdrFragMod );
		destroyMod( vkRTPass.shadowBlendFragMod );
		destroyMod( vkRTPass.shadowBlendHdrFragMod );
		destroyMod( vkRTPass.volumetricRtFragMod );
		destroyMod( vkRTPass.softParticleRtVertMod );
		destroyMod( vkRTPass.softParticleRtFragMod );
		destroyMod( vkRTPass.presentCasFragMod );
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

void VK_RT_BeginPassFrame( int slot ) {
	if ( slot >= 0 && slot < VK_FRAMES_IN_FLIGHT ) {
		vkRTPass.passSetCursor[ slot ] = 0;
	}
	VK_RT_FlushDeferredPassResources( false );
}

void VK_RT_ResetPassHistory( void ) {
	for ( int e = 0; e < 2; ++e ) {
		vkRTPass.eyes[ e ].historyValid = false;
		vkRTPass.eyes[ e ].svgfHistoryValid = false;
		vkRTPass.eyes[ e ].extraHistoryValid = false;
		vkRTPass.eyes[ e ].aoHistoryValid = false;
		vkRTPass.eyes[ e ].reflHistoryValid = false;
		vkRTPass.eyes[ e ].reservoirsInitialized = false;
		vkRTPass.eyes[ e ].hasPrevViewMats = false;
		vkRTPass.eyes[ e ].taauHistoryValid = false;
		vkRTPass.eyes[ e ].taauPhase = 0u;
		vkRTPass.eyes[ e ].curJitterPx[ 0 ] = vkRTPass.eyes[ e ].curJitterPx[ 1 ] = 0.0f;
		vkRTPass.eyes[ e ].prevJitterPx[ 0 ] = vkRTPass.eyes[ e ].prevJitterPx[ 1 ] = 0.0f;
		vkRTPrevEntityHistory[ e ].clear();
		vkRTNextEntityHistory[ e ].clear();
	}
}

bool VK_RT_HasPendingPassRetirements( void ) {
	return !vkRTDeferredPassImgs.empty() || !vkRTDeferredPassBufs.empty();
}

void VK_RT_GetTraceExtent( const viewDef_t *viewDef, uint32_t &outW, uint32_t &outH, float &outScale ) {
	const uint32_t vpW = viewDef != NULL ? static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) ) : 1u;
	const uint32_t vpH = viewDef != NULL ? static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) ) : 1u;
	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	const int mode = VK_RayTracing_ActiveMode();
	float scale = idMath::ClampFloat( 0.5f, 1.0f, snap.scale );
	if ( mode == 2 && snap.referenceAccumulate && !snap.tiledScreenshot ) {
		scale = 1.0f;
	} else if ( mode == 1 && snap.halfResEffects ) {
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

// 16-phase low-discrepancy Halton (2, 3) sub-pixel jitter sequence in [-0.5, +0.5) trace pixels
static const float kRtHalton16[ 16 ][ 2 ] = {
	{  0.000000f, -0.166667f },
	{ -0.250000f,  0.166667f },
	{  0.250000f, -0.388889f },
	{ -0.375000f, -0.055556f },
	{  0.125000f,  0.277778f },
	{ -0.125000f, -0.277778f },
	{  0.375000f,  0.055556f },
	{ -0.437500f,  0.388889f },
	{  0.062500f, -0.462963f },
	{ -0.187500f, -0.129630f },
	{  0.312500f,  0.203704f },
	{ -0.312500f, -0.351852f },
	{  0.187500f, -0.018519f },
	{ -0.062500f,  0.314815f },
	{  0.437500f, -0.240741f },
	{ -0.468750f,  0.092593f }
};

bool VK_RT_WantTaau( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->isSubview || VK_RayTracing_ActiveMode() != 2 ) {
		return false;
	}
	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	if ( snap.taau <= 0 || snap.primaryRays || snap.referenceAccumulate
			|| snap.tiledScreenshot || snap.debug != 0 ) {
		return false;
	}
	const uint32_t nativeW = static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
	const uint32_t nativeH = static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
	uint32_t traceW = nativeW, traceH = nativeH;
	float traceScale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, traceW, traceH, traceScale );
	const bool subNative = ( traceW != nativeW || traceH != nativeH );
	return subNative || ( snap.taau >= 2 );
}

// Drops an eye's temporal history (SVGF, ReSTIR temporal reuse, TAAU) on a camera cut, as raster
// TAA does: renderView.forceUpdate outside screenshot frames, or a jump past the TemporalHistoryCore
// translation or rotation limit. The fov is not compared, so a weapon zoom keeps its history.
static void VK_RT_ResetHistoryOnCameraCut( const viewDef_t *viewDef, vkRTEyeHistory_t &eye ) {
	if ( viewDef == NULL ) {
		return;
	}
	const idVec3 &org = viewDef->renderView.vieworg;
	const idMat3 &axis = viewDef->renderView.viewaxis;
	if ( eye.hasCutCamera && !VK_RT_FrameSnapshot().tiledScreenshot ) {
		const temporalCameraPolicy_t policy = TemporalHistoryCore_DefaultCameraPolicy();
		const idVec3 prevOrg( eye.cutCamOrigin[ 0 ], eye.cutCamOrigin[ 1 ], eye.cutCamOrigin[ 2 ] );
		const float distSq = ( org - prevOrg ).LengthSqr();
		// A paused demo redraws its cut tic every frame: honour the cut once per scene time.
		bool cut = ( viewDef->renderView.forceUpdate && !viewDef->temporalCaptureFrame
				&& viewDef->renderView.time != eye.cutCamTime )
			|| !( distSq <= policy.maximumTranslation * policy.maximumTranslation );
		for ( int i = 0; i < 3 && !cut; ++i ) {
			const idVec3 prevAxis( eye.cutCamAxis[ i * 3 + 0 ], eye.cutCamAxis[ i * 3 + 1 ], eye.cutCamAxis[ i * 3 + 2 ] );
			cut = !( axis[ i ] * prevAxis >= policy.minimumAxisDot );
		}
		if ( cut ) {
			// Reservoirs stay initialized: with historyValid clear, ReSTIR skips temporal reuse.
			eye.historyValid = false;
			eye.svgfHistoryValid = false;
			eye.extraHistoryValid = false;
			eye.aoHistoryValid = false;
			eye.reflHistoryValid = false;
			eye.taauHistoryValid = false;
		}
	}
	for ( int i = 0; i < 3; ++i ) {
		eye.cutCamOrigin[ i ] = org[ i ];
		eye.cutCamAxis[ i * 3 + 0 ] = axis[ i ].x;
		eye.cutCamAxis[ i * 3 + 1 ] = axis[ i ].y;
		eye.cutCamAxis[ i * 3 + 2 ] = axis[ i ].z;
	}
	eye.cutCamTime = viewDef->renderView.time;
	eye.hasCutCamera = true;
}

// Runs once per prepared view and eye: the camera-cut history test, then this frame's TAAU jitter.
void VK_RT_BeginViewJitter( const viewDef_t *viewDef, int eyeIdx ) {
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	VK_RT_ResetHistoryOnCameraCut( viewDef, eye );
	eye.prevJitterPx[ 0 ] = eye.curJitterPx[ 0 ];
	eye.prevJitterPx[ 1 ] = eye.curJitterPx[ 1 ];
	bool jitter = VK_RT_WantTaau( viewDef );
	if ( jitter ) {
		const uint32_t nativeW = static_cast<uint32_t>( Max( 1, viewDef->viewport.x2 - viewDef->viewport.x1 + 1 ) );
		const uint32_t nativeH = static_cast<uint32_t>( Max( 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1 ) );
		jitter = !VK_RT_TaauBlocked( eye, nativeW, nativeH );
	}
	if ( !jitter ) {
		eye.curJitterPx[ 0 ] = 0.0f;
		eye.curJitterPx[ 1 ] = 0.0f;
		eye.taauHistoryValid = false;
		return;
	}
	const uint32_t p = eye.taauPhase & 15u;
	eye.curJitterPx[ 0 ] = kRtHalton16[ p ][ 0 ];
	eye.curJitterPx[ 1 ] = kRtHalton16[ p ][ 1 ];
}

void VK_RT_GetJitterPx( int eyeIdx, float outCur[ 2 ], float outPrev[ 2 ] ) {
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	const vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	if ( outCur != NULL ) {
		outCur[ 0 ] = eye.curJitterPx[ 0 ];
		outCur[ 1 ] = eye.curJitterPx[ 1 ];
	}
	if ( outPrev != NULL ) {
		outPrev[ 0 ] = eye.prevJitterPx[ 0 ];
		outPrev[ 1 ] = eye.prevJitterPx[ 1 ];
	}
}

void VK_RT_RunSkinPackJobs( VkCommandBuffer cmd, int slot, VkBuffer srcVertexRing,
		uint32_t srcRingGen, VkBuffer dstDynVertBuf, const vkRTGpuPackJob_t *jobs, uint32_t count ) {
	if ( !vkRTPass.initialized || vkRTPass.skinPackPipe == VK_NULL_HANDLE
			|| cmd == VK_NULL_HANDLE || srcVertexRing == VK_NULL_HANDLE || dstDynVertBuf == VK_NULL_HANDLE
			|| jobs == NULL || count == 0u || slot < 0 || slot >= VK_FRAMES_IN_FLIGHT ) {
		return;
	}
	VkDescriptorSet set = vkRTPass.skinPackSets[ slot ];
	if ( vkRTPass.lastSkinPackSrc[ slot ] != srcVertexRing
			|| vkRTPass.lastSkinPackSrcGen[ slot ] != srcRingGen
			|| vkRTPass.lastSkinPackDst[ slot ] != dstDynVertBuf ) {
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
		vkRTPass.lastSkinPackSrcGen[ slot ] = srcRingGen;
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
	const int eyeIdx = VK_RT_ActiveEye();
	const vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	if ( !eye.hasPrevViewMats || viewDef == NULL ) {
		return false;
	}
	uint32_t traceW = 0, traceH = 0;
	float scale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, traceW, traceH, scale );
	return viewDef->renderWorld == eye.prevRenderWorld
		&& traceW == eye.prevViewW && traceH == eye.prevViewH;
}

void VK_RT_RunLightGridBuild( VkCommandBuffer cmd, int slot, bool emitBarrier ) {
	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	if ( !vkRTPass.initialized || vkRTPass.lightGridPipe == VK_NULL_HANDLE
			|| cmd == VK_NULL_HANDLE || !snap.lightGrid ) {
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
	if ( emitBarrier ) {
		VK_RT_ComputeBarrier( cmd );
	}
}

void VK_RT_RunIrradianceCacheResolve( VkCommandBuffer cmd, int slot, bool emitTrailingBarrier, bool emitLeadingBarrier ) {
	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	if ( !vkRTPass.initialized || vkRTPass.irradCachePipe == VK_NULL_HANDLE
			|| cmd == VK_NULL_HANDLE || !snap.irradianceCache ) {
		return;
	}
	VkDescriptorSet sceneSet = VK_RayTracing_SceneDescriptorSet( slot );
	if ( sceneSet == VK_NULL_HANDLE ) {
		return;
	}
	vkGpuPhaseScope irradPhase( cmd, VK_GPU_PHASE_RT_IRRAD_RESOLVE );
	if ( emitLeadingBarrier ) {
		// Ensure all atomic deposits from pathtrace / Hybrid GI are visible before resolve
		VK_RT_ComputeBarrier( cmd );
	}
	vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.irradCachePipe );
	const uint32_t zeroDynOff = 0u;
	vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vkRTPass.compPipelineLayout,
			0, 1, &sceneSet, 1, &zeroDynOff );
	vkCmdDispatch( cmd, ( RT_IRRAD_CACHE_ENTRIES + 63u ) / 64u, 1u, 1u );
	vkRTPass.activeCompCmd = cmd;
	vkRTPass.lastCompPipe = vkRTPass.irradCachePipe;
	vkRTPass.lastCompSceneSet = sceneSet;
	if ( emitTrailingBarrier ) {
		VK_RT_ComputeBarrier( cmd );
	}
}

// The light grid and irradiance cache pipelines are optional; without them the frame flags
// must stay clear, or the shaders read a grid or cache that is never built.
bool VK_RT_LightGridAvailable( void ) {
	return vkRTPass.initialized && vkRTPass.lightGridPipe != VK_NULL_HANDLE;
}

bool VK_RT_IrradianceCacheAvailable( void ) {
	return vkRTPass.initialized && vkRTPass.irradCachePipe != VK_NULL_HANDLE;
}

void VK_RT_GetPassMemoryBytes( uint64_t &outImageBytes, uint64_t &outReservoirBytes ) {
	outImageBytes = vkRTPass.totalImageBytes;
	outReservoirBytes = vkRTPass.reservoirBytes;
}

// ---------------------------------------------------------------------------
// RT-03 Hybrid Shadow Interaction & RT-13 Volumetric Hooks
// ---------------------------------------------------------------------------

bool VK_RayTracing_HybridShadowsActive( const viewDef_t *viewDef ) {
	return VK_RayTracing_ActiveMode() == 1
		&& VK_RT_FrameSnapshot().shadows
		&& VK_RayTracing_ViewReady( viewDef )
		&& vkRTPass.initialized
		&& vkRTPass.shadowInterLayout != VK_NULL_HANDLE;
}

VkPipelineLayout VK_RayTracing_ShadowInteractionPipelineLayout( bool pbrBlend ) {
	if ( pbrBlend ) {
		return vkRTPass.shadowBlendInterLayout;
	}
	return vkRTPass.shadowInterLayout;
}

VkPipeline VK_RayTracing_ShadowInteractionPipeline( bool transparent, bool pbrBlend ) {
	VkPipelineLayout layout = VK_RayTracing_ShadowInteractionPipelineLayout( pbrBlend );
	VkShaderModule fragMod = pbrBlend ? vkRTPass.shadowBlendFragMod : vkRTPass.shadowFragMod;
	VkShaderModule hdrFragMod = pbrBlend ? vkRTPass.shadowBlendHdrFragMod : vkRTPass.shadowHdrFragMod;
	if ( !vkRTPass.initialized || vkRTPass.shadowVertMod == VK_NULL_HANDLE
			|| fragMod == VK_NULL_HANDLE || hdrFragMod == VK_NULL_HANDLE || layout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	// Delegate pipeline target matching (format, MSAA, HDR MRT, negativeOneToOne) to executor
	return VK_Exec_CreateRTShadowInteractionPipeline(
		vkRTPass.shadowVertMod, fragMod, hdrFragMod, layout, transparent, pbrBlend );
}

bool VK_RayTracing_VolumetricReady( void ) {
	return vkRTPass.initialized
		&& vkRTPass.volumetricRtFragMod != VK_NULL_HANDLE
		&& vkRTPass.shadowInterLayout != VK_NULL_HANDLE;
}

VkPipeline VK_RayTracing_VolumetricPipeline( VkShaderModule vertModule ) {
	if ( !vkRTPass.initialized || vertModule == VK_NULL_HANDLE
			|| vkRTPass.volumetricRtFragMod == VK_NULL_HANDLE
			|| vkRTPass.shadowInterLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	return VK_Exec_CreateRTVolumetricPipeline( vertModule, vkRTPass.volumetricRtFragMod, vkRTPass.shadowInterLayout );
}

bool VK_RayTracing_LitParticlesActive( const viewDef_t *viewDef ) {
	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	return VK_RayTracing_ActiveMode() > 0
		&& snap.litParticles
		&& snap.debug == 0
		&& VK_RayTracing_ViewReady( viewDef )
		&& vkRTPass.initialized
		&& vkRTPass.softParticleRtVertMod != VK_NULL_HANDLE
		&& vkRTPass.softParticleRtFragMod != VK_NULL_HANDLE
		&& vkRTPass.shadowInterLayout != VK_NULL_HANDLE;
}

VkPipeline VK_RayTracing_LitParticlePipeline( int stateBits ) {
	if ( !vkRTPass.initialized
			|| vkRTPass.softParticleRtVertMod == VK_NULL_HANDLE
			|| vkRTPass.softParticleRtFragMod == VK_NULL_HANDLE
			|| vkRTPass.shadowInterLayout == VK_NULL_HANDLE ) {
		return VK_NULL_HANDLE;
	}
	return VK_Exec_CreateRTLitParticlePipeline(
		vkRTPass.softParticleRtVertMod, vkRTPass.softParticleRtFragMod,
		vkRTPass.shadowInterLayout, stateBits );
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

static bool VK_RT_FindPrevEntityMatrix( int eyeIdx, const idRenderEntityLocal *ent, float outPrevModel[ 16 ] ) {
	const auto &hist = vkRTPrevEntityHistory[ eyeIdx ];
	if ( ent == NULL || ent->index < 0 || hist.empty() ) {
		return false;
	}
	int lo = 0;
	int hi = static_cast<int>( hist.size() ) - 1;
	while ( lo <= hi ) {
		const int mid = ( lo + hi ) >> 1;
		const int key = hist[ mid ].entityIndex;
		if ( key == ent->index ) {
			if ( hist[ mid ].model != ent->parms.hModel ) {
				return false;
			}
			memcpy( outPrevModel, hist[ mid ].modelMatrix, sizeof( float ) * 16 );
			return true;
		}
		if ( key < ent->index ) lo = mid + 1;
		else hi = mid - 1;
	}
	return false;
}

struct vkRTGBufMatCacheEntry_t {
	uint32_t          gen;
	const idMaterial *mat;
	const float *     regs;
	bool              isSurfaceGui;
	bool              weaponDepthHack;
	bool              isDecal;
	idImage *         diffImg;
	idImage *         bumpImg;
	idImage *         specImg;
	idImage *         emisImg;
	idImage *         blendDiffImg;
	idImage *         blendBumpImg;
	VkDescriptorSet   sets[ 6 ];
	float             diffCol[ 3 ];
	float             specCol[ 3 ];
	float             emisCol[ 3 ];
	float             diffMatS[ 4 ];
	float             diffMatT[ 4 ];
	float             bumpMatS[ 4 ];
	float             bumpMatT[ 4 ];
	float             alphaTest;
	float             roughness;
	float             metallic;
	float             normalFmt;
	float             blendMode;
	float             layer1NormalFmt;
	float             ior;
	int               vertColorMod;
	bool              ormPacked;
	bool              hasEmissive;
	uint32_t          matFlags;
};

static void VK_RT_ExtractGBufMaterial( const drawSurf_t *ds, const idMaterial *mat, bool isDecal,
		vkRTGBufMatCacheEntry_t &out ) {
	const float *regs = ds->shaderRegisters;
	out.mat = mat;
	out.regs = regs;
	out.isSurfaceGui = ds->space->surfaceGuiSpace;
	out.weaponDepthHack = ds->space->weaponDepthHack;
	out.isDecal = isDecal;
	out.diffImg = globalImages->whiteImage;
	out.bumpImg = globalImages->flatNormalMap;
	out.specImg = globalImages->blackImage;
	out.emisImg = globalImages->blackImage;
	out.blendDiffImg = globalImages->whiteImage;
	out.blendBumpImg = globalImages->flatNormalMap;
	out.diffCol[ 0 ] = out.diffCol[ 1 ] = out.diffCol[ 2 ] = 1.0f;
	out.specCol[ 0 ] = out.specCol[ 1 ] = out.specCol[ 2 ] = 0.25f;
	out.emisCol[ 0 ] = out.emisCol[ 1 ] = out.emisCol[ 2 ] = 0.0f;
	memset( out.diffMatS, 0, sizeof( out.diffMatS ) );
	memset( out.diffMatT, 0, sizeof( out.diffMatT ) );
	memset( out.bumpMatS, 0, sizeof( out.bumpMatS ) );
	memset( out.bumpMatT, 0, sizeof( out.bumpMatT ) );
	out.diffMatS[ 0 ] = 1.0f; out.diffMatT[ 1 ] = 1.0f;
	out.bumpMatS[ 0 ] = 1.0f; out.bumpMatT[ 1 ] = 1.0f;
	out.alphaTest = -1.0f;
	out.roughness = 0.72f;
	out.metallic = 0.0f;
	out.normalFmt = 0.0f;
	out.blendMode = 0.0f;
	out.layer1NormalFmt = 0.0f;
	out.ior = 1.0f;
	out.vertColorMod = 0;
	out.ormPacked = false;
	out.hasEmissive = false;
	out.matFlags = 0u;

	const uint8_t matCls = VK_RT_ClassifyMaterial( mat );
	const bool isTranslucentCov = ( mat->Coverage() == MC_TRANSLUCENT );
	// P1-7: Gate glass/water strictly on MC_TRANSLUCENT so solid window frames stay opaque!
	const bool isGlass = isTranslucentCov && ( ( matCls & RT_CLASS_GLASS ) != 0u );
	const bool isWater = isTranslucentCov && ( ( matCls & RT_CLASS_WATER ) != 0u );
	const bool isMirror = ( matCls & RT_CLASS_MIRROR ) != 0u;
	const bool isMetal = ( matCls & RT_CLASS_METAL ) != 0u;

	if ( isTranslucentCov ) {
		out.matFlags |= RT_MAT_TRANSLUCENT;
	}
	if ( isMirror ) {
		out.matFlags |= RT_MAT_MIRROR | RT_MAT_REFLECTIVE;
		out.diffCol[ 0 ] = out.diffCol[ 1 ] = out.diffCol[ 2 ] = 0.92f;
		out.roughness = 0.045f;
		out.metallic = 1.0f;
	} else if ( isGlass ) {
		out.matFlags |= RT_MAT_GLASS | RT_MAT_REFLECTIVE;
		out.roughness = 0.06f;
		out.ior = 1.48f;
	} else if ( isWater ) {
		out.matFlags |= RT_MAT_WATER | RT_MAT_REFLECTIVE;
		out.roughness = 0.05f;
		out.ior = 1.333f;
	} else if ( isMetal ) {
		// P1-4: Match vk_RayTracing.cpp's subtle classic metallic (0.12) so raster-primary
		// and primary-ray bounce paths share identical diffuse energy conservation.
		out.roughness = 0.34f;
		out.metallic = 0.12f;
	}
	if ( VK_RayTracing_MaterialIsSky( mat ) ) {
		out.matFlags |= RT_MAT_SKY;
	}

	// P1-2: Track image binding separately from stage properties so PBR materials still
	// extract alphaTest, vertexColor, diffuse tint, and UV matrices from SL_DIFFUSE/SL_BUMP!
	bool gotDiffImg = false, gotAmbientAlphaImg = false, gotBumpImg = false, gotSpecImg = false;
	bool gotDiffProps = false, gotBumpProps = false, gotSpecProps = false;
	bool gotBlendDiff = false, gotBlendBump = false;
	int layer0VertexColor = SVC_IGNORE;

	const bool isPBR = VK_RT_FrameSnapshot().pbrMaterials && mat->HasPBR()
		&& mat->GetPBRInfo().workflow == PBR_WORKFLOW_METALLIC_ROUGHNESS;
	if ( isPBR ) {
		const pbrMaterialInfo_t &pbr = mat->GetPBRInfo();
		out.matFlags |= RT_MAT_PBR;
		if ( pbr.normalFormat == PBR_NORMAL_TANGENT_XYZ ) out.normalFmt = 1.0f;
		else if ( pbr.normalFormat == PBR_NORMAL_TANGENT_RG ) out.normalFmt = 2.0f;
		if ( pbr.albedo.present && pbr.albedo.image != NULL ) { out.diffImg = pbr.albedo.image; gotDiffImg = true; }
		if ( pbr.normal.present && pbr.normal.image != NULL ) { out.bumpImg = pbr.normal.image; gotBumpImg = true; }
		if ( pbr.orm.present && pbr.orm.image != NULL ) { out.specImg = pbr.orm.image; out.ormPacked = true; gotSpecImg = true; }
		const float pbrRough = ( regs != NULL && pbr.roughnessRegister >= 0 ) ? regs[ pbr.roughnessRegister ] : 0.5f;
		const float pbrMetal = ( regs != NULL && pbr.metallicRegister >= 0 ) ? regs[ pbr.metallicRegister ] : 0.0f;
		out.roughness = idMath::ClampFloat( 0.045f, 1.0f, pbrRough );
		out.metallic = idMath::ClampFloat( 0.0f, 1.0f, pbrMetal );
		gotSpecProps = true;
		if ( pbr.emissive.present && pbr.emissive.image != NULL ) {
			out.emisImg = pbr.emissive.image;
			for ( int c = 0; c < 3; ++c ) {
				const int r = pbr.emissiveColorRegisters[ c ];
				out.emisCol[ c ] = ( regs != NULL && r >= 0 ) ? Max( 0.0f, regs[ r ] ) : 1.0f;
			}
			out.hasEmissive = true;
		}
		// RT-12: Native PBR 2-layer vertex-color blend (primary=vertexColor.r, blendLayer=1-vertexColor.r)
		if ( pbr.blendLayer.enabled ) {
			out.blendMode = 1.0f;
			if ( pbr.blendLayer.normalFormat == PBR_NORMAL_TANGENT_XYZ ) out.layer1NormalFmt = 1.0f;
			else if ( pbr.blendLayer.normalFormat == PBR_NORMAL_TANGENT_RG ) out.layer1NormalFmt = 2.0f;
			else out.layer1NormalFmt = out.normalFmt;
			if ( pbr.blendLayer.albedo.present && pbr.blendLayer.albedo.image != NULL ) {
				out.blendDiffImg = pbr.blendLayer.albedo.image;
				gotBlendDiff = true;
			}
			if ( pbr.blendLayer.normal.present && pbr.blendLayer.normal.image != NULL ) {
				out.blendBumpImg = pbr.blendLayer.normal.image;
				gotBlendBump = true;
			}
		}
	}

	const bool isGuiMat = ds->space->surfaceGuiSpace
		|| mat->GetEntityGui() != 0 || mat->GlobalGui() != NULL;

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

		// RT-12: Live remote security cameras (DI_REMOTE_RENDER) and video maps (cinematic)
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
			if ( !gotDiffProps ) {
				if ( ( !gotDiffImg || gotAmbientAlphaImg ) && stageImg != NULL ) {
					out.diffImg = stageImg;
					gotDiffImg = true;
					gotAmbientAlphaImg = false;
				}
				if ( isMirror ) {
					const float tintLum = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
					if ( tintLum > 0.05f ) {
						out.diffCol[ 0 ] = idMath::ClampFloat( 0.0f, 1.0f, col[ 0 ] ) * 0.92f;
						out.diffCol[ 1 ] = idMath::ClampFloat( 0.0f, 1.0f, col[ 1 ] ) * 0.92f;
						out.diffCol[ 2 ] = idMath::ClampFloat( 0.0f, 1.0f, col[ 2 ] ) * 0.92f;
					}
				} else if ( !isPBR ) {
					out.diffCol[ 0 ] = col[ 0 ]; out.diffCol[ 1 ] = col[ 1 ]; out.diffCol[ 2 ] = col[ 2 ];
				}
				layer0VertexColor = st->vertexColor;
				if ( out.blendMode < 0.5f ) {
					if ( st->vertexColor == SVC_MODULATE ) out.vertColorMod = 1;
					else if ( st->vertexColor == SVC_INVERSE_MODULATE ) out.vertColorMod = 2;
				} else if ( st->vertexColor == SVC_INVERSE_MODULATE ) {
					out.blendMode = 2.0f;
				}
				if ( st->hasAlphaTest ) {
					out.alphaTest = regs != NULL ? idMath::ClampFloat( 0.0f, 1.01f, regs[ st->alphaTestRegister ] ) : 0.5f;
				}
				if ( st->texture.hasMatrix && regs != NULL ) {
					float tm[ 16 ];
					RB_GetShaderTextureMatrix( regs, &st->texture, tm );
					out.diffMatS[ 0 ] = tm[ 0 ]; out.diffMatS[ 1 ] = tm[ 4 ]; out.diffMatS[ 3 ] = tm[ 12 ];
					out.diffMatT[ 0 ] = tm[ 1 ]; out.diffMatT[ 1 ] = tm[ 5 ]; out.diffMatT[ 3 ] = tm[ 13 ];
				}
				gotDiffProps = true;
			} else if ( !gotBlendDiff && stageImg != NULL
					&& ( ( layer0VertexColor == SVC_MODULATE && st->vertexColor == SVC_INVERSE_MODULATE )
						|| ( layer0VertexColor == SVC_INVERSE_MODULATE && st->vertexColor == SVC_MODULATE ) ) ) {
				// RT-12: Stock 2-layer vertex-blended terrain/material
				out.blendDiffImg = stageImg;
				out.blendMode = ( layer0VertexColor == SVC_MODULATE ) ? 1.0f : 2.0f;
				out.layer1NormalFmt = out.normalFmt;
				out.vertColorMod = 0; // Handled directly by blend mix in rt_gbuffer.frag
				gotBlendDiff = true;
			}
		} else if ( st->lighting == SL_BUMP ) {
			if ( !gotBumpProps ) {
				if ( !gotBumpImg && stageImg != NULL ) {
					out.bumpImg = stageImg;
					gotBumpImg = true;
				}
				if ( st->texture.hasMatrix && regs != NULL ) {
					float tm[ 16 ];
					RB_GetShaderTextureMatrix( regs, &st->texture, tm );
					out.bumpMatS[ 0 ] = tm[ 0 ]; out.bumpMatS[ 1 ] = tm[ 4 ]; out.bumpMatS[ 3 ] = tm[ 12 ];
					out.bumpMatT[ 0 ] = tm[ 1 ]; out.bumpMatT[ 1 ] = tm[ 5 ]; out.bumpMatT[ 3 ] = tm[ 13 ];
				}
				gotBumpProps = true;
			} else if ( !gotBlendBump && stageImg != NULL
					&& ( ( layer0VertexColor == SVC_MODULATE && st->vertexColor == SVC_INVERSE_MODULATE )
						|| ( layer0VertexColor == SVC_INVERSE_MODULATE && st->vertexColor == SVC_MODULATE )
						|| ( layer0VertexColor == SVC_IGNORE && ( st->vertexColor == SVC_MODULATE || st->vertexColor == SVC_INVERSE_MODULATE ) ) ) ) {
				out.blendBumpImg = stageImg;
				gotBlendBump = true;
			}
		} else if ( st->lighting == SL_SPECULAR && !gotSpecProps ) {
			if ( !gotSpecImg && stageImg != NULL ) {
				out.specImg = stageImg;
				gotSpecImg = true;
			}
			out.specCol[ 0 ] = col[ 0 ]; out.specCol[ 1 ] = col[ 1 ]; out.specCol[ 2 ] = col[ 2 ];
			const float sl = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
			if ( !isGlass && !isWater && !isMirror ) {
				if ( isMetal ) {
					out.roughness = idMath::ClampFloat( 0.16f, 0.65f, 0.58f - sl * 0.35f );
					out.metallic = idMath::ClampFloat( 0.08f, 0.16f, 0.08f + sl * 0.08f );
				} else {
					out.roughness = idMath::ClampFloat( 0.24f, 0.88f, 0.82f - sl * 0.38f );
				}
			}
			gotSpecProps = true;
		} else if ( st->lighting == SL_AMBIENT ) {
			const int srcB = st->drawStateBits & GLS_SRCBLEND_BITS;
			const int dstB = st->drawStateBits & GLS_DSTBLEND_BITS;
			const bool isAdd = ( dstB == GLS_DSTBLEND_ONE ) && ( srcB == GLS_SRCBLEND_ONE || srcB == GLS_SRCBLEND_SRC_ALPHA );
			const bool isUnlit = ( srcB == GLS_SRCBLEND_ONE && dstB == GLS_DSTBLEND_ZERO );
			if ( st->hasAlphaTest && out.alphaTest < 0.0f ) {
				out.alphaTest = regs != NULL ? idMath::ClampFloat( 0.0f, 1.01f, regs[ st->alphaTestRegister ] ) : 0.5f;
				if ( !gotDiffImg && stageImg != NULL ) {
					out.diffImg = stageImg;
					gotDiffImg = true;
					gotAmbientAlphaImg = true;
					if ( st->texture.hasMatrix && regs != NULL ) {
						float tm[ 16 ];
						RB_GetShaderTextureMatrix( regs, &st->texture, tm );
						out.diffMatS[ 0 ] = tm[ 0 ]; out.diffMatS[ 1 ] = tm[ 4 ]; out.diffMatS[ 3 ] = tm[ 12 ];
						out.diffMatT[ 0 ] = tm[ 1 ]; out.diffMatT[ 1 ] = tm[ 5 ]; out.diffMatT[ 3 ] = tm[ 13 ];
					}
				}
			}
			const bool writesColor = ( st->drawStateBits & GLS_COLORMASK ) == 0;
			const bool is2DExplicit = isLiveScreen
				|| ( st->texture.texgen == TG_EXPLICIT
					&& ( stageImg == NULL || stageImg->GetOpts().textureType == TT_2D ) );
			if ( !isGuiMat && !isMirror && !out.hasEmissive && writesColor && is2DExplicit
					&& ( isAdd || isLiveScreen || ( isUnlit && !gotDiffImg && !ds->space->weaponDepthHack ) ) ) {
				const float eLum = 0.2126f * col[ 0 ] + 0.7152f * col[ 1 ] + 0.0722f * col[ 2 ];
				// Match VK_RT_TranslateMaterial: allow solid _white emissives when eLum > 0.02f.
				if ( stageImg != NULL && ( eLum > 0.02f || isLiveScreen ) ) {
					out.emisImg = stageImg;
					out.emisCol[ 0 ] = powf( Max( col[ 0 ], 0.0f ), 2.2f );
					out.emisCol[ 1 ] = powf( Max( col[ 1 ], 0.0f ), 2.2f );
					out.emisCol[ 2 ] = powf( Max( col[ 2 ], 0.0f ), 2.2f );
					if ( isLiveScreen && eLum <= 0.02f ) {
						out.emisCol[ 0 ] = out.emisCol[ 1 ] = out.emisCol[ 2 ] = 0.85f;
					}
					if ( !gotDiffImg ) {
						out.diffImg = out.emisImg;
						out.diffCol[ 0 ] = out.diffCol[ 1 ] = out.diffCol[ 2 ] = 0.02f;
						if ( st->texture.hasMatrix && regs != NULL ) {
							float tm[ 16 ];
							RB_GetShaderTextureMatrix( regs, &st->texture, tm );
							out.diffMatS[ 0 ] = tm[ 0 ]; out.diffMatS[ 1 ] = tm[ 4 ]; out.diffMatS[ 3 ] = tm[ 12 ];
							out.diffMatT[ 0 ] = tm[ 1 ]; out.diffMatT[ 1 ] = tm[ 5 ]; out.diffMatT[ 3 ] = tm[ 13 ];
						}
					}
					out.hasEmissive = true;
				}
			}
		}
	}

	// Hardware sRGB images (TD_PBR_COLOR / FMT_SRGBA8) are decoded to linear by Vulkan samplers;
	// tag Layer 0, Layer 1 (blend), and emissive independently so rt_gbuffer.frag never double-applies pow(..., 2.2).
	if ( out.diffImg != NULL && ( out.diffImg->GetOpts().format == FMT_SRGBA8 || out.diffImg->GetUsage() == TD_PBR_COLOR ) ) {
		out.matFlags |= RT_MAT_ALBEDO_LINEAR_TEX;
	}
	if ( out.blendDiffImg != NULL
			&& ( out.blendDiffImg->GetOpts().format == FMT_SRGBA8 || out.blendDiffImg->GetUsage() == TD_PBR_COLOR ) ) {
		out.matFlags |= RT_MAT_BLEND_ALBEDO_LINEAR_TEX;
	}
	if ( out.hasEmissive && out.emisImg != NULL
			&& ( out.emisImg->GetOpts().format == FMT_SRGBA8 || out.emisImg->GetUsage() == TD_PBR_COLOR ) ) {
		out.matFlags |= RT_MAT_EMIS_LINEAR_TEX;
	}
}

bool VK_RT_RenderGBuffer( const viewDef_t *viewDef ) {
	if ( !vkRTPass.initialized || vkRTPass.gbufPipeline == VK_NULL_HANDLE || viewDef == NULL ) {
		return false;
	}
	uint32_t vpW = 1u, vpH = 1u;
	float traceScale = 1.0f;
	VK_RT_GetTraceExtent( viewDef, vpW, vpH, traceScale );
	const int eyeIdx = VK_RT_ActiveEye();
	if ( !VK_RT_EnsureTargets( vpW, vpH, eyeIdx ) ) {
		return false;
	}

	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return false;
	}
	vkGpuPhaseScope gbufPhase( cmd, VK_GPU_PHASE_RT_GBUFFER );
	vkRTPass.gbufClearedForPrimaryRays = false;
	const int slot = VK_Exec_ActiveFrameSlot();
	const int rtMode = VK_RayTracing_ActiveMode();
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];
	const int curH = eye.historyIdx;
	const bool viewHasPrev = eye.hasPrevViewMats
		&& viewDef->renderWorld == eye.prevRenderWorld
		&& eye.prevViewW == vpW && eye.prevViewH == vpH;

	const VkImageAspectFlags gDepthAspect = VK_RT_DepthBarrierAspect( vkRTPass.gDepth.format );
	VK_RT_InitDummyImages( cmd );
	{
		vkRTBarrierBatch_t batch;
		batch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( eye.gNormalRough[ curH ], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
		batch.Add( vkRTPass.gDepth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, gDepthAspect );
		batch.Flush( cmd, false );
	}

	VkRenderingAttachmentInfo colorAtts[ 5 ];
	memset( colorAtts, 0, sizeof( colorAtts ) );
	const VkImageView views[ 5 ] = {
		vkRTPass.gAlbedoMetal.view,
		eye.gNormalRough[ curH ].view,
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
	// Clear gMotionGeoN.zw to out-of-domain sentinel (2.0, 2.0) so OctEncode(0, 0, +1) == (0, 0)
	// on horizontal Quake 4 floors is never mistaken for cleared/missing geoN (P0-1).
	colorAtts[ 4 ].clearValue.color.float32[ 2 ] = 2.0f;
	colorAtts[ 4 ].clearValue.color.float32[ 3 ] = 2.0f;
	VkRenderingAttachmentInfo depthAtt = {};
	depthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	depthAtt.imageView = vkRTPass.gDepth.view;
	depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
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
	vkCmdSetDepthBiasEnable( cmd, VK_FALSE );
	vkCmdSetDepthBias( cmd, 0.0f, 0.0f, 0.0f );
	vkCmdSetFrontFace( cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE );

	const VkPipelineLayout layout = VK_Exec_InteractionPipelineLayout();
	const VkDescriptorSet whiteSet = VK_Exec_ImageDescriptor( globalImages->whiteImage->GetDeviceHandle(), true );
	const VkDescriptorSet flatNormSet = VK_Exec_ImageDescriptor( globalImages->flatNormalMap->GetDeviceHandle(), true );
	const VkDescriptorSet blackSet = VK_Exec_ImageDescriptor( globalImages->blackImage->GetDeviceHandle(), true );
	const VkDescriptorSet uboSet = VK_Exec_InteractionUniformSet();
	vkRTNextEntityHistory[ eyeIdx ].clear();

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
		VkBool32 lastDepthWrite = VK_TRUE;
		VkBool32 lastDepthBias = VK_FALSE;
		float lastBiasConst = 0.0f;
		float lastBiasSlope = 0.0f;
		VkDescriptorSet lastImgSets[ 6 ] = {
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
			VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE
		};

		// P3 CPU: generation-stamped 256-entry material + descriptor cache avoids
		// per-frame memset AND redundant VK_Exec_ImageDescriptor lookups across surfaces.
		static vkRTGBufMatCacheEntry_t matCache[ 256 ];
		static uint32_t s_matCacheGen = 0u;
		if ( ++s_matCacheGen == 0u ) {
			memset( matCache, 0, sizeof( matCache ) );
			s_matCacheGen = 1u;
		}
		const uint32_t curMatGen = s_matCacheGen;
		const vkRTFrameSnapshot_t &gbufSnap = VK_RT_FrameSnapshot();
		const viewEntity_t *lastUboSpace = NULL;
		const vkRTGBufMatCacheEntry_t *lastUboMc = NULL;
		bool lastUboHasPrev = false;
		int lastUboOff = -1;

		// RT-12: Ordered secondary G-buffer buckets for Mode 2 (lit decals after opaques, translucent glass/water last)
		static std::vector<int> s_decalBucket;
		static std::vector<int> s_glassWaterBucket;
		s_decalBucket.clear();
		s_glassWaterBucket.clear();

		auto drawOneSurf = [&]( const drawSurf_t *ds, bool isDecalDraw, bool forceDepthWriteOff ) {
			const idMaterial *mat = ds->material;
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
					} else if ( VK_RT_FindPrevEntityMatrix( eyeIdx, spaceEnt, prevModel ) ) {
						curSpaceHasPrev = true;
					}
					if ( curSpaceHasPrev ) {
						float prevProj[ 16 ];
						memcpy( prevProj, eye.prevProjection, sizeof( prevProj ) );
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
						myGlMultMatrix( prevModel, eye.prevWorldModelView, prevMV );
						myGlMultMatrix( prevMV, prevProj, curSpacePrevMvp );
					}
				}
				if ( !isWorldStatic && spaceEnt != NULL && spaceEnt->index >= 0 ) {
					vkRTEntityMotionHistory_t hist;
					hist.entityIndex = spaceEnt->index;
					hist.model = spaceEnt->parms.hModel;
					memcpy( hist.modelMatrix, curSpace->modelMatrix, sizeof( hist.modelMatrix ) );
					vkRTNextEntityHistory[ eyeIdx ].push_back( hist );
				}
			}

			const size_t cacheSlot = ( ( reinterpret_cast<uintptr_t>( mat ) >> 6 ) ^ ( reinterpret_cast<uintptr_t>( ds->shaderRegisters ) >> 5 ) ) & 255u;
			vkRTGBufMatCacheEntry_t &mc = matCache[ cacheSlot ];
			if ( mc.gen != curMatGen || mc.mat != mat || mc.regs != ds->shaderRegisters
					|| mc.isSurfaceGui != ds->space->surfaceGuiSpace
					|| mc.weaponDepthHack != ds->space->weaponDepthHack
					|| mc.isDecal != isDecalDraw ) {
				VK_RT_ExtractGBufMaterial( ds, mat, isDecalDraw, mc );
				mc.sets[ 0 ] = ( mc.diffImg == globalImages->whiteImage ) ? whiteSet
					: VK_Exec_ImageDescriptor( mc.diffImg->GetDeviceHandle(), true );
				mc.sets[ 1 ] = ( mc.bumpImg == globalImages->flatNormalMap ) ? flatNormSet
					: VK_Exec_ImageDescriptor( mc.bumpImg->GetDeviceHandle(), true );
				mc.sets[ 2 ] = ( mc.specImg == globalImages->blackImage ) ? blackSet
					: VK_Exec_ImageDescriptor( mc.specImg->GetDeviceHandle(), true );
				mc.sets[ 3 ] = ( mc.emisImg == globalImages->blackImage ) ? blackSet
					: VK_Exec_ImageDescriptor( mc.emisImg->GetDeviceHandle(), true );
				mc.sets[ 4 ] = ( mc.blendDiffImg == globalImages->whiteImage ) ? whiteSet
					: VK_Exec_ImageDescriptor( mc.blendDiffImg->GetDeviceHandle(), true );
				mc.sets[ 5 ] = ( mc.blendBumpImg == globalImages->flatNormalMap ) ? flatNormSet
					: VK_Exec_ImageDescriptor( mc.blendBumpImg->GetDeviceHandle(), true );
				if ( mc.sets[ 0 ] == VK_NULL_HANDLE ) mc.sets[ 0 ] = whiteSet;
				if ( mc.sets[ 1 ] == VK_NULL_HANDLE ) mc.sets[ 1 ] = flatNormSet;
				if ( mc.sets[ 2 ] == VK_NULL_HANDLE ) mc.sets[ 2 ] = blackSet;
				if ( mc.sets[ 3 ] == VK_NULL_HANDLE ) mc.sets[ 3 ] = blackSet;
				if ( mc.sets[ 4 ] == VK_NULL_HANDLE ) mc.sets[ 4 ] = whiteSet;
				if ( mc.sets[ 5 ] == VK_NULL_HANDLE ) mc.sets[ 5 ] = flatNormSet;
				mc.gen = curMatGen;
				if ( lastUboMc == &mc ) {
					lastUboMc = NULL;
				}
			}

			bool surfHasPrev = curSpaceHasPrev;
			bool usePrevVerts = false;
			if ( surfHasPrev && ds->previousPositionCache != NULL && vkRTPass.gbufPrevPipeline != VK_NULL_HANDLE ) {
				usePrevVerts = true;
			}
			int uboOff = lastUboOff;
			const bool reuseUbo = ( lastUboOff >= 0 && lastUboSpace == ds->space
				&& lastUboMc == &mc && lastUboHasPrev == surfHasPrev );
			if ( !reuseUbo ) {
				vkRTGBufUbo_t ubo;
				memset( &ubo, 0, sizeof( ubo ) );
				const float *mm = ds->space->modelMatrix;
				ubo.modelRow0[ 0 ] = mm[ 0 ]; ubo.modelRow0[ 1 ] = mm[ 4 ]; ubo.modelRow0[ 2 ] = mm[ 8 ];  ubo.modelRow0[ 3 ] = mm[ 12 ];
				ubo.modelRow1[ 0 ] = mm[ 1 ]; ubo.modelRow1[ 1 ] = mm[ 5 ]; ubo.modelRow1[ 2 ] = mm[ 9 ];  ubo.modelRow1[ 3 ] = mm[ 13 ];
				ubo.modelRow2[ 0 ] = mm[ 2 ]; ubo.modelRow2[ 1 ] = mm[ 6 ]; ubo.modelRow2[ 2 ] = mm[ 10 ]; ubo.modelRow2[ 3 ] = mm[ 14 ];
				memcpy( ubo.diffuseMatrixS, mc.diffMatS, sizeof( ubo.diffuseMatrixS ) );
				memcpy( ubo.diffuseMatrixT, mc.diffMatT, sizeof( ubo.diffuseMatrixT ) );
				memcpy( ubo.bumpMatrixS, mc.bumpMatS, sizeof( ubo.bumpMatrixS ) );
				memcpy( ubo.bumpMatrixT, mc.bumpMatT, sizeof( ubo.bumpMatrixT ) );
				ubo.specularColor[ 0 ] = mc.specCol[ 0 ];
				ubo.specularColor[ 1 ] = mc.specCol[ 1 ];
				ubo.specularColor[ 2 ] = mc.specCol[ 2 ];
				ubo.specularColor[ 3 ] = mc.normalFmt;
				ubo.cameraOrigin[ 0 ] = viewDef->renderView.vieworg.x;
				ubo.cameraOrigin[ 1 ] = viewDef->renderView.vieworg.y;
				ubo.cameraOrigin[ 2 ] = viewDef->renderView.vieworg.z;
				ubo.cameraOrigin[ 3 ] = 1.0f;
				if ( surfHasPrev ) {
					memcpy( ubo.prevMvp, curSpacePrevMvp, sizeof( ubo.prevMvp ) );
				} else {
					memcpy( ubo.prevMvp, mvp, sizeof( ubo.prevMvp ) );
				}
				ubo.motionInfo[ 0 ] = surfHasPrev ? 1.0f : 0.0f;
				ubo.motionInfo[ 1 ] = ds->space->weaponDepthHack ? 1.0f : 0.0f;
				ubo.motionInfo[ 2 ] = mc.blendMode;
				ubo.motionInfo[ 3 ] = mc.layer1NormalFmt;
				// Negative-height Vulkan viewport: (+jx, +jy) top-down trace px -> (+2*jx/w, -2*jy/h) NDC.
				// Negative texture mip bias log2(traceScale) when TAAU is active unlocks native-res
				// mip-0 texels for Halton sub-pixel supersampling instead of blurry trace-res mips!
				const bool taauMipBias = ( eye.curJitterPx[ 0 ] != 0.0f || eye.curJitterPx[ 1 ] != 0.0f )
					&& traceScale < 0.995f;
				ubo.jitterNdc[ 0 ] = ( 2.0f * eye.curJitterPx[ 0 ] ) / static_cast<float>( vpW );
				ubo.jitterNdc[ 1 ] = ( -2.0f * eye.curJitterPx[ 1 ] ) / static_cast<float>( vpH );
				ubo.jitterNdc[ 2 ] = taauMipBias
					? idMath::ClampFloat( -1.25f, 0.0f, log2f( Max( traceScale, 0.25f ) ) )
					: 0.0f;
				ubo.jitterNdc[ 3 ] = 0.0f;

				uboOff = VK_Exec_InteractionUniformAlloc( &ubo, sizeof( ubo ) );
				if ( uboOff < 0 ) return;
			}
			if ( !VK_Exec_BindTriGeometry( cmd, slot, ds->geo ) ) return;
			if ( usePrevVerts && !VK_Exec_BindPreviousPositions( cmd, slot, ds ) ) {
				usePrevVerts = false;
			}
			VkPipeline wantPipe = usePrevVerts ? vkRTPass.gbufPrevPipeline : vkRTPass.gbufPipeline;
			if ( wantPipe != boundPipe ) {
				vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wantPipe );
				boundPipe = wantPipe;
			}

			if ( mc.sets[ 0 ] != lastImgSets[ 0 ] || mc.sets[ 1 ] != lastImgSets[ 1 ] || mc.sets[ 2 ] != lastImgSets[ 2 ]
					|| mc.sets[ 3 ] != lastImgSets[ 3 ] || mc.sets[ 4 ] != lastImgSets[ 4 ] || mc.sets[ 5 ] != lastImgSets[ 5 ] ) {
				vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 6, mc.sets, 0, NULL );
				memcpy( lastImgSets, mc.sets, sizeof( lastImgSets ) );
			}
			if ( !reuseUbo ) {
				const uint32_t dynOff = static_cast<uint32_t>( uboOff );
				vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 6, 1, &uboSet, 1, &dynOff );
				lastUboSpace = ds->space;
				lastUboMc = &mc;
				lastUboHasPrev = surfHasPrev;
				lastUboOff = uboOff;
			}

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
			const VkBool32 wantDepthWrite = forceDepthWriteOff ? VK_FALSE : VK_TRUE;
			if ( wantDepthWrite != lastDepthWrite ) {
				vkCmdSetDepthWriteEnable( cmd, wantDepthWrite );
				lastDepthWrite = wantDepthWrite;
			}
			// P2-9: Honor MF_POLYGONOFFSET & decal depth bias so coplanar trim/decals never Z-fight
			const bool wantBias = mat->TestMaterialFlag( MF_POLYGONOFFSET ) || isDecalDraw;
			const VkBool32 wantBiasVk = wantBias ? VK_TRUE : VK_FALSE;
			if ( wantBiasVk != lastDepthBias ) {
				vkCmdSetDepthBiasEnable( cmd, wantBiasVk );
				lastDepthBias = wantBiasVk;
			}
			if ( wantBias ) {
				const float polyOff = mat->TestMaterialFlag( MF_POLYGONOFFSET ) ? mat->GetPolygonOffset() : -1.0f;
				const float cBias = gbufSnap.offsetUnits * polyOff;
				const float sBias = gbufSnap.offsetFactor;
				if ( cBias != lastBiasConst || sBias != lastBiasSlope ) {
					vkCmdSetDepthBias( cmd, cBias, 0.0f, sBias );
					lastBiasConst = cBias;
					lastBiasSlope = sBias;
				}
			}

			vkRTGBufPush_t push;
			memcpy( push.mvp, mvp, sizeof( push.mvp ) );
			push.a[ 0 ] = ( mc.vertColorMod == 1 ) ? 1.0f : ( mc.vertColorMod == 2 ? -1.0f : 0.0f );
			push.a[ 1 ] = ( mc.vertColorMod == 1 ) ? 0.0f : 1.0f;
			push.a[ 2 ] = mc.alphaTest;
			push.a[ 3 ] = mc.roughness;
			const idRenderEntityLocal *ent = ds->space->entityDef;
			const int entId = ent != NULL ? ent->index : 0;
			const bool isWorldArea = curSpaceIsWorldArea;
			const bool noSelf = ( ent != NULL && ent->parms.noSelfShadow ) || mat->TestMaterialFlag( MF_NOSELFSHADOW );
			// Pack entityMode (2 bits: 0=normal, 1=worldNoSelf, 2=entNoSelf, 3=weapon) + entityId16
			// into exact 18-bit integer for RGBA32F gWorldPosFlags.w (eliminates FP16 >2048 corruption!).
			const uint32_t entityMode = ds->space->weaponDepthHack ? 3u
				: ( noSelf ? ( ( !isWorldArea && entId > 0 ) ? 2u : 1u ) : 0u );
			// The id only excludes the receiver's own instances from its shadow rays. A noSelfShadow
			// entity has no instance in the receiver shadow mask, so it is left out: a nonzero id sends
			// every shadow ray down the slower closest-hit path.
			const uint32_t entityId16 = ( !isWorldArea && entId > 0 && !ent->parms.noSelfShadow )
				? ( static_cast<uint32_t>( entId ) & 0xFFFFu ) : 0u;
			push.b[ 0 ] = mc.metallic;
			push.b[ 1 ] = static_cast<float>( ( entityId16 << 2u ) | entityMode );
			push.b[ 2 ] = static_cast<float>( mc.matFlags );
			push.b[ 3 ] = mc.ior;
			push.c[ 0 ] = mc.diffCol[ 0 ]; push.c[ 1 ] = mc.diffCol[ 1 ]; push.c[ 2 ] = mc.diffCol[ 2 ];
			push.c[ 3 ] = mc.hasEmissive ? 1.0f : 0.0f;
			push.d[ 0 ] = mc.emisCol[ 0 ]; push.d[ 1 ] = mc.emisCol[ 1 ]; push.d[ 2 ] = mc.emisCol[ 2 ];
			push.d[ 3 ] = mc.ormPacked ? 1.0f : 0.0f;

			vkCmdPushConstants( cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof( push ), &push );
			vkCmdDrawIndexed( cmd, static_cast<uint32_t>( ds->geo->numIndexes ), 1, 0, 0, 0 );
		};

		// Bucket 0: Opaque & perforated surfaces (+ RT-12 mirrors in Mode 2)
		for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
			const drawSurf_t *ds = viewDef->drawSurfs[ i ];
			if ( ds == NULL || ds->geo == NULL || ds->space == NULL || ds->material == NULL ) continue;
			const idMaterial *mat = ds->material;
			if ( !mat->IsDrawn() || mat->IsPortalSky() || mat->GetSort() >= SS_POST_PROCESS ) continue;
			const deform_t deform = mat->Deform();
			if ( deform == DFRM_SPRITE || deform == DFRM_RECTSPRITE || deform == DFRM_TUBE
					|| deform == DFRM_PARTICLE || deform == DFRM_PARTICLE2 || deform == DFRM_FLARE ) continue;

			const uint8_t cls = VK_RT_ClassifyMaterial( mat );
			const bool isFadingDecal = ( ds->decalColorCache != NULL );
			const bool isDecal = isFadingDecal
				|| ( mat->GetSort() >= SS_DECAL && mat->GetSort() < SS_FAR );

			if ( rtMode == 2 ) {
				// RT-12: Route mirrors (even translucent ones) before decal/translucent checks so
				// they stay 100% in sync with VK_RayTracing_SurfaceOwnedByPathTracer.
				if ( ( cls & RT_CLASS_MIRROR ) != 0u && !mat->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
					if ( mat->Coverage() == MC_TRANSLUCENT ) {
						s_glassWaterBucket.push_back( i );
						continue;
					}
				} else if ( isDecal ) {
					// Fading lit decals stay on the raster post-composite overlay pass.
					if ( !isFadingDecal && !gbufSnap.skipDecals && ( cls & RT_CLASS_LIT_DECAL ) != 0u ) {
						s_decalBucket.push_back( i );
					}
					continue;
				} else if ( mat->Coverage() == MC_TRANSLUCENT ) {
					if ( ( cls & ( RT_CLASS_GLASS | RT_CLASS_WATER ) ) != 0u
							&& !mat->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
						s_glassWaterBucket.push_back( i );
					}
					continue;
				} else if ( mat->GetSort() >= SS_MEDIUM ) {
					continue;
				}
			} else {
				// Mode 1: keep raster mirror subviews out of the RT G-buffer so RTR never
				// double-exposes over active rasterized planar mirror reflections.
				if ( ( cls & RT_CLASS_MIRROR ) != 0u
						|| mat->GetSort() >= SS_MEDIUM || mat->Coverage() == MC_TRANSLUCENT ) {
					continue;
				}
				if ( isDecal ) {
					continue;
				}
			}
			drawOneSurf( ds, false, false );
		}

		// Bucket 1 (Mode 2): Lit/perforated SS_DECAL surfaces with depthWrite=FALSE and polygon offset
		for ( int idx : s_decalBucket ) {
			drawOneSurf( viewDef->drawSurfs[ idx ], true, true );
		}

		// Bucket 2 (Mode 2): Translucent glass & water (refracted/reflected directly by rt_pathtrace)
		for ( int idx : s_glassWaterBucket ) {
			drawOneSurf( viewDef->drawSurfs[ idx ], false, false );
		}
	}

	vkCmdEndRendering( cmd );

	// Commit current view matrices & deduplicated dynamic entity transforms for next frame's motion vectors (per-eye!)
	auto &nextHist = vkRTNextEntityHistory[ eyeIdx ];
	if ( nextHist.size() > 1u ) {
		std::sort( nextHist.begin(), nextHist.end(),
			[]( const vkRTEntityMotionHistory_t &a, const vkRTEntityMotionHistory_t &b ) {
				return a.entityIndex < b.entityIndex;
			} );
		size_t unique = 1u;
		for ( size_t idx = 1u; idx < nextHist.size(); ++idx ) {
			if ( nextHist[ idx ].entityIndex != nextHist[ unique - 1u ].entityIndex ) {
				nextHist[ unique++ ] = nextHist[ idx ];
			}
		}
		nextHist.resize( unique );
	}
	vkRTPrevEntityHistory[ eyeIdx ].swap( nextHist );
	nextHist.clear();
	memcpy( eye.prevWorldModelView, viewDef->worldSpace.modelViewMatrix, sizeof( eye.prevWorldModelView ) );
	memcpy( eye.prevProjection, viewDef->projectionMatrix, sizeof( eye.prevProjection ) );
	eye.prevRenderWorld = viewDef->renderWorld;
	eye.prevViewW = vpW;
	eye.prevViewH = vpH;
	eye.hasPrevViewMats = true;

	{
		vkRTBarrierBatch_t batch;
		batch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( eye.gNormalRough[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		batch.Add( vkRTPass.gDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, gDepthAspect );
		batch.Flush( cmd, false );
	}
	return true;
}

// ---------------------------------------------------------------------------
// Helper to allocate & write one Set 1 pass descriptor set for a compute pass
// ---------------------------------------------------------------------------

static VkDescriptorSet VK_RT_BindPassSet( int slot,
		const vkRTBindView_t sampledViews[ 12 ],
		const vkRTBindView_t storageViews[ 5 ],
		const vkRTBindBuf_t &resBuf0, const vkRTBindBuf_t &resBuf1,
		uint32_t linearSamplerMask = 0u ) {
	const int setIdx = vkRTPass.passSetCursor[ slot ];
	if ( setIdx >= RT_MAX_PASS_SETS_PER_SLOT ) {
		return VK_NULL_HANDLE;
	}
	vkRTPass.passSetCursor[ slot ] = setIdx + 1;
	VkDescriptorSet set = vkRTPass.passSets[ slot ][ setIdx ];

	const vkRTBindView_t fallbackColor( vkRTPass.dummyRead );
	const vkRTBindView_t fallbackStorage( vkRTPass.dummyStorage );
	const vkRTBindView_t fallbackAccum( vkRTPass.dummyAccum );
	const vkRTBindBuf_t  fallbackBuf( vkRTPass.dummyReservoirBuf, vkRTPass.dummyReservoirGen );

	VkImageView resolvedSamp[ 12 ];
	uint32_t    resolvedSampGen[ 12 ];
	VkImageView resolvedStor[ 5 ];
	uint32_t    resolvedStorGen[ 5 ];
	VkBuffer    resolvedBuf[ 2 ];
	uint32_t    resolvedBufGen[ 2 ];
	for ( int i = 0; i < 12; ++i ) {
		const vkRTBindView_t &src = sampledViews[ i ].view != VK_NULL_HANDLE ? sampledViews[ i ] : fallbackColor;
		resolvedSamp[ i ] = src.view;
		resolvedSampGen[ i ] = src.gen;
	}
	for ( int i = 0; i < 5; ++i ) {
		const vkRTBindView_t &defView = ( i == 4 ) ? fallbackAccum : fallbackStorage;
		const vkRTBindView_t &src = storageViews[ i ].view != VK_NULL_HANDLE ? storageViews[ i ] : defView;
		resolvedStor[ i ] = src.view;
		resolvedStorGen[ i ] = src.gen;
	}
	const vkRTBindBuf_t &b0 = resBuf0.buf != VK_NULL_HANDLE ? resBuf0 : fallbackBuf;
	const vkRTBindBuf_t &b1 = resBuf1.buf != VK_NULL_HANDLE ? resBuf1 : fallbackBuf;
	resolvedBuf[ 0 ] = b0.buf; resolvedBufGen[ 0 ] = b0.gen;
	resolvedBuf[ 1 ] = b1.buf; resolvedBufGen[ 1 ] = b1.gen;

	auto &cache = vkRTPass.passSetCache[ slot ][ setIdx ];
	if ( cache.valid
			&& cache.linearMask == linearSamplerMask
			&& memcmp( cache.sampled, resolvedSamp, sizeof( resolvedSamp ) ) == 0
			&& memcmp( cache.sampledGen, resolvedSampGen, sizeof( resolvedSampGen ) ) == 0
			&& memcmp( cache.storage, resolvedStor, sizeof( resolvedStor ) ) == 0
			&& memcmp( cache.storageGen, resolvedStorGen, sizeof( resolvedStorGen ) ) == 0
			&& cache.resBuf[ 0 ] == resolvedBuf[ 0 ] && cache.resGen[ 0 ] == resolvedBufGen[ 0 ]
			&& cache.resBuf[ 1 ] == resolvedBuf[ 1 ] && cache.resGen[ 1 ] == resolvedBufGen[ 1 ] ) {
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
	memcpy( cache.sampledGen, resolvedSampGen, sizeof( resolvedSampGen ) );
	memcpy( cache.storage, resolvedStor, sizeof( resolvedStor ) );
	memcpy( cache.storageGen, resolvedStorGen, sizeof( resolvedStorGen ) );
	cache.resBuf[ 0 ] = resolvedBuf[ 0 ]; cache.resGen[ 0 ] = resolvedBufGen[ 0 ];
	cache.resBuf[ 1 ] = resolvedBuf[ 1 ]; cache.resGen[ 1 ] = resolvedBufGen[ 1 ];
	cache.linearMask = linearSamplerMask;
	cache.valid = true;
	return set;
}

static void VK_RT_BeginComputeChain( VkCommandBuffer cmd, int slot ) {
	// NOTE: passSetCursor[slot] is reset ONCE per frame in VK_RT_BeginPassFrame(slot),
	// NOT here, so Stereo 3D / OpenXR VR Eye 1 uses disjoint descriptor sets from Eye 0!
	(void)slot;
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

static bool VK_RT_PresentOutputToActiveTarget( const viewDef_t *viewDef, int slot, int eyeIdx, vkRTImage_t &img,
		float casSharpness = 0.0f, bool linearInput = false ) {
	eyeIdx = ( eyeIdx == 1 ) ? 1 : 0;
	if ( vkRTPass.presentSets[ slot ][ eyeIdx ] == VK_NULL_HANDLE || img.view == VK_NULL_HANDLE ) {
		return false;
	}
	if ( vkRTPass.lastPresentView[ slot ][ eyeIdx ] != img.view
			|| vkRTPass.lastPresentGen[ slot ][ eyeIdx ] != img.gen ) {
		VkDescriptorImageInfo dii = {};
		dii.sampler = vkRTPass.linearSampler;
		dii.imageView = img.view;
		dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		VkWriteDescriptorSet w = {};
		w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		w.dstSet = vkRTPass.presentSets[ slot ][ eyeIdx ];
		w.dstBinding = 0;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		w.pImageInfo = &dii;
		vkUpdateDescriptorSets( vkCtx.device, 1, &w, 0, NULL );
		vkRTPass.lastPresentView[ slot ][ eyeIdx ] = img.view;
		vkRTPass.lastPresentGen[ slot ][ eyeIdx ] = img.gen;
	}

	if ( casSharpness > 0.001f && !VK_HDRScene_Accumulating() && vkRTPass.presentCasFragMod != VK_NULL_HANDLE ) {
		return VK_Exec_DrawFullViewTextureCAS(
			viewDef, vkRTPass.presentSets[ slot ][ eyeIdx ],
			vkRTPass.presentCasFragMod, casSharpness, linearInput );
	}
	return VK_Exec_DrawFullViewTexture( viewDef, vkRTPass.presentSets[ slot ][ eyeIdx ] );
}

// Shared SVGF temporal + anti-lag gradient + 3x a-trous wavelet denoise sequence.
// Supports selective channel enabling (bits 1/2/3 = doDiff/doSpec/doExtra) and
// per-channel history reset (bits 4/5/6 = resetDiff/resetSpec/resetExtra) so Mode 1
// single-effect runs never touch unwritten targets (P0-5).
// outRanGrad, when given, reports whether this call wrote tempGrad[ 1 ] (left shader-readable).
static void VK_RT_RunSVGF( VkCommandBuffer cmd, int slot, vkRTEyeHistory_t &eye, uint32_t w, uint32_t h,
		int curH, int prevH, bool resetHistory, uint32_t atrousFlags,
		vkRTImage_t *&outFinalDiff, vkRTImage_t *&outFinalSpec, vkRTImage_t *&outFinalExtra,
		bool *outRanGrad = NULL ) {
	if ( outRanGrad != NULL ) {
		*outRanGrad = false;
	}
	const bool isHybrid = ( atrousFlags & 1u ) != 0u;
	const bool doDiff   = ( atrousFlags & 2u ) != 0u;
	const bool doSpec   = ( atrousFlags & 4u ) != 0u;
	const bool doExtra  = ( ( atrousFlags & 8u ) != 0u ) && vkRTPass.rawSH1.view != VK_NULL_HANDLE
		&& eye.tempSH1[ 0 ].view != VK_NULL_HANDLE && eye.tempSH1[ 1 ].view != VK_NULL_HANDLE;
	if ( !doDiff && !doSpec && !doExtra ) {
		outFinalDiff = &vkRTPass.dummyRead;
		outFinalSpec = &vkRTPass.dummyRead;
		outFinalExtra = NULL;
		return;
	}
	const bool resetDiff  = resetHistory || ( ( atrousFlags & 16u ) != 0u );
	const bool resetSpec  = resetHistory || ( ( atrousFlags & 32u ) != 0u );
	const bool resetExtra = resetHistory || ( doExtra && ( !eye.extraHistoryValid || ( ( atrousFlags & 64u ) != 0u ) ) );
	const bool effResetAll = resetHistory || ( !isHybrid && resetDiff );
	const uint32_t temporalFlags = ( atrousFlags & 0x7u )
		| ( doExtra ? 8u : 0u )
		| ( resetDiff ? 16u : 0u )
		| ( resetSpec ? 32u : 0u )
		| ( resetExtra ? 64u : 0u );
	const uint32_t effAtrousFlags = ( atrousFlags & 0x7u ) | ( doExtra ? 8u : 0u );
	const vkRTBindBuf_t noBuf;
	outFinalExtra = NULL;

	// 0. Bidirectional lighting-gradient anti-lag pass at 1/3 resolution (RT-08, Mode 2)
	// P3: Skip both dispatches entirely on reset frames (gradient is unused when history resets).
	{
	vkGpuPhaseScope tempPhase( cmd, VK_GPU_PHASE_RT_SVGF_TEMPORAL );
	const bool runGrad = !isHybrid && doDiff && !effResetAll
		&& vkRTPass.temporalGradPipe != VK_NULL_HANDLE
		&& vkRTPass.gradWidth > 0u && vkRTPass.gradHeight > 0u;
	if ( outRanGrad != NULL ) {
		*outRanGrad = runGrad;
	}
	if ( runGrad ) {
		{
			vkRTBarrierBatch_t batch;
			if ( eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( eye.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			if ( eye.tempDiff[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( eye.tempDiff[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			if ( eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( eye.moments[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.tempGrad[ 0 ], VK_IMAGE_LAYOUT_GENERAL );
			batch.Flush( cmd, false );
		}
		{
			const vkRTBindView_t samp[ 12 ] = {
				vkRTPass.rawDiff,
				eye.tempDiff[ prevH ],
				eye.gNormalRough[ curH ],
				eye.gNormalRough[ prevH ],
				vkRTPass.gWorldPosFlags,
				eye.moments[ prevH ],
				vkRTPass.gMotionGeoN,
				{}, {}, {}, {}, {}
			};
			const vkRTBindView_t stor[ 5 ] = { vkRTPass.tempGrad[ 0 ], {}, {}, {}, {} };
			VkDescriptorSet ps0 = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf );
			vkRTPassPush_t push0 = {
				{ 0u, vkRTPass.gradWidth, vkRTPass.gradHeight, 0u },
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
			const vkRTBindView_t samp[ 12 ] = {
				{}, {}, {}, {}, {}, {}, {}, vkRTPass.tempGrad[ 0 ], {}, {}, {}, {}
			};
			const vkRTBindView_t stor[ 5 ] = { vkRTPass.tempGrad[ 1 ], {}, {}, {}, {} };
			VkDescriptorSet ps1 = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf );
			vkRTPassPush_t push1 = {
				{ 1u, vkRTPass.gradWidth, vkRTPass.gradHeight, 0u },
				{ static_cast<float>( w ), static_cast<float>( h ), 1.85f, 1.15f }
			};
			VK_RT_Dispatch( cmd, slot, vkRTPass.temporalGradPipe, ps1, push1, vkRTPass.gradWidth, vkRTPass.gradHeight );
		}
	}

	// 1. Batched transition for temporal reprojection & variance accumulation
	{
		vkRTBarrierBatch_t batch;
		if ( resetHistory || eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( eye.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( resetHistory || eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
			batch.Add( eye.moments[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( runGrad ) {
			batch.Add( vkRTPass.tempGrad[ 1 ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( doDiff ) {
			if ( resetDiff || eye.tempDiff[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( eye.tempDiff[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( eye.tempDiff[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( doSpec ) {
			if ( resetSpec || eye.tempSpec[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( eye.tempSpec[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( vkRTPass.rawSpec, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( eye.tempSpec[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		}
		batch.Add( eye.moments[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		if ( doExtra ) {
			if ( resetExtra || eye.tempSH1[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				batch.Add( eye.tempSH1[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			batch.Add( vkRTPass.rawSH1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( eye.tempSH1[ curH ], VK_IMAGE_LAYOUT_GENERAL );
		}
		batch.Flush( cmd, false );
	}
	{
		const vkRTBindView_t samp[ 12 ] = {
			doDiff ? vkRTBindView_t( vkRTPass.rawDiff ) : vkRTBindView_t(),
			doSpec ? vkRTBindView_t( vkRTPass.rawSpec ) : vkRTBindView_t(),
			doDiff ? vkRTBindView_t( eye.tempDiff[ prevH ] ) : vkRTBindView_t(),
			doSpec ? vkRTBindView_t( eye.tempSpec[ prevH ] ) : vkRTBindView_t(),
			eye.gNormalRough[ curH ],
			eye.gNormalRough[ prevH ],
			vkRTPass.gWorldPosFlags,
			eye.moments[ prevH ],
			vkRTPass.gMotionGeoN,
			runGrad ? vkRTBindView_t( vkRTPass.tempGrad[ 1 ] ) : vkRTBindView_t(),
			doExtra ? vkRTBindView_t( vkRTPass.rawSH1 ) : vkRTBindView_t(),
			doExtra ? vkRTBindView_t( eye.tempSH1[ prevH ] ) : vkRTBindView_t()
		};
		const vkRTBindView_t stor[ 5 ] = {
			doDiff ? vkRTBindView_t( eye.tempDiff[ curH ] ) : vkRTBindView_t(),
			doSpec ? vkRTBindView_t( eye.tempSpec[ curH ] ) : vkRTBindView_t(),
			eye.moments[ curH ],
			doExtra ? vkRTBindView_t( eye.tempSH1[ curH ] ) : vkRTBindView_t(),
			{}
		};
		// Use linear filtering on binding 9 (1/3-res temporalGradTex) for smooth anti-lag transitions
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf, runGrad ? ( 1u << 9u ) : 0u );
		vkRTPassPush_t push = {
			{ resetHistory ? 1u : 0u, w, h, temporalFlags },
			{ 0.08f, 0.12f, 0.88f, 0.015f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.temporalPipe, ps, push, w, h );
	}
	} // end VK_GPU_PHASE_RT_SVGF_TEMPORAL

	// 2. Three edge-stopping 3x3 a-trous wavelet iterations (step = 1, 2, 4).
	vkGpuPhaseScope atrousPhase( cmd, VK_GPU_PHASE_RT_SVGF_ATROUS );
	vkRTImage_t *srcD = doDiff ? &eye.tempDiff[ curH ] : &vkRTPass.dummyRead;
	vkRTImage_t *srcS = doSpec ? &eye.tempSpec[ curH ] : &vkRTPass.dummyRead;
	vkRTImage_t *srcE = doExtra ? &eye.tempSH1[ curH ] : NULL;
	vkRTImage_t *dstD = doDiff ? &vkRTPass.rawDiff : &vkRTPass.dummyStorage;
	vkRTImage_t *dstS = doSpec ? &vkRTPass.rawSpec : &vkRTPass.dummyStorage;
	vkRTImage_t *dstE = doExtra ? &vkRTPass.rawSH1 : NULL;
	vkRTImage_t *pingD[ 2 ] = { &vkRTPass.rawDiff, &eye.tempDiff[ prevH ] };
	vkRTImage_t *pingS[ 2 ] = { &vkRTPass.rawSpec, &eye.tempSpec[ prevH ] };
	vkRTImage_t *pingE[ 2 ] = { &vkRTPass.rawSH1, &eye.tempSH1[ prevH ] };
	const uint32_t steps[ 3 ] = { 1u, 2u, 4u };

	for ( int it = 0; it < 3; ++it ) {
		if ( doDiff ) dstD = pingD[ it & 1 ];
		if ( doSpec ) dstS = pingS[ it & 1 ];
		if ( doExtra ) dstE = pingE[ it & 1 ];
		{
			vkRTBarrierBatch_t batch;
			if ( it == 0 ) {
				batch.Add( eye.moments[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			}
			if ( doDiff ) {
				batch.Add( *srcD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				batch.Add( *dstD, VK_IMAGE_LAYOUT_GENERAL );
			}
			if ( doSpec ) {
				batch.Add( *srcS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				batch.Add( *dstS, VK_IMAGE_LAYOUT_GENERAL );
			}
			if ( doExtra ) {
				batch.Add( *srcE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				batch.Add( *dstE, VK_IMAGE_LAYOUT_GENERAL );
			}
			batch.Flush( cmd, false );
		}

		const vkRTBindView_t samp[ 12 ] = {
			doDiff ? vkRTBindView_t( *srcD ) : vkRTBindView_t(),
			doSpec ? vkRTBindView_t( *srcS ) : vkRTBindView_t(),
			eye.gNormalRough[ curH ],
			eye.moments[ curH ],
			vkRTPass.gMotionGeoN,
			{}, {}, {}, {}, {},
			doExtra ? vkRTBindView_t( *srcE ) : vkRTBindView_t(),
			{}
		};
		const vkRTBindView_t stor[ 5 ] = {
			doDiff ? vkRTBindView_t( *dstD ) : vkRTBindView_t(),
			doSpec ? vkRTBindView_t( *dstS ) : vkRTBindView_t(),
			{},
			doExtra ? vkRTBindView_t( *dstE ) : vkRTBindView_t(),
			{}
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf );
		vkRTPassPush_t push = {
			{ steps[ it ], w, h, effAtrousFlags },
			{ 4.0f, 64.0f, 120.0f, 2.5f }
		};
		VkPipeline atrousPipe = ( it == 0 ) ? vkRTPass.atrousPipeStep1
			: ( it == 1 ? vkRTPass.atrousPipeStep2 : vkRTPass.atrousPipeStepN );
		VK_RT_Dispatch( cmd, slot, atrousPipe, ps, push, w, h );

		if ( doDiff ) srcD = dstD;
		if ( doSpec ) srcS = dstS;
		if ( doExtra ) srcE = dstE;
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
	const int eyeIdx = VK_RT_ActiveEye();
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];

	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	const bool doAO = snap.ao;
	const bool doRefl = snap.reflections;
	const bool doGI = snap.gi;
	const int debugMode = snap.debug;
	if ( !doAO && !doRefl && !doGI && debugMode < 2 ) {
		// P1-5: Invalidate temporal history while all hybrid post effects are disabled
		// so re-enabling them never blends against stale frames from earlier camera poses.
		eye.svgfHistoryValid = false;
		eye.aoHistoryValid = false;
		eye.reflHistoryValid = false;
		eye.extraHistoryValid = false;
		return false;
	}

	const uint32_t w = vkRTPass.width;
	const uint32_t h = vkRTPass.height;
	if ( w == 0 || h == 0 || !VK_RT_EnsureEyeTargets( eyeIdx ) ) {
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
	const uint64_t curFrame = VK_RT_FrameCounter();
	if ( eye.lastMode != 1 || ( eye.lastUsedFrame > 0 && curFrame > eye.lastUsedFrame + 2ull ) ) {
		if ( eye.lastMode == 2 && doGI ) {
			VK_RT_RequestIrradCacheClear();
		}
		eye.historyValid = false;
		eye.svgfHistoryValid = false;
		eye.extraHistoryValid = false;
		eye.aoHistoryValid = false;
		eye.reflHistoryValid = false;
		if ( eye.taauHistory[ 0 ].image != VK_NULL_HANDLE || eye.taauHistory[ 1 ].image != VK_NULL_HANDLE ) {
			VK_RT_RetireImage( eye.taauHistory[ 0 ], true );
			VK_RT_RetireImage( eye.taauHistory[ 1 ], true );
			memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
			memset( vkRTPass.lastPresentGen, 0, sizeof( vkRTPass.lastPresentGen ) );
			memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
		}
		eye.taauHistoryValid = false;
		eye.lastMode = 1;
	}
	eye.lastUsedFrame = curFrame;
	const int curH = eye.historyIdx;
	const int prevH = curH ^ 1;
	const vkRTBindBuf_t noBuf;

	// 1. RTAO + opt-in Hybrid GI (r_rtGI 1) pass -> rawDiff (+ rawSH1)
	const bool runAO = doAO || debugMode == 2;
	const bool runGI = doGI && VK_RT_EnsureExtraTargets( eyeIdx );
	// 2. RTR pass -> rawSpec
	const bool runRefl = doRefl || debugMode == 3;
	const bool runDenoise = snap.denoise;

	// Build cascaded spatial light grid if not already overlapped with G-buffer in PrepareView
	if ( ( runRefl || runGI ) && snap.lightGrid && !VK_RT_EyeReusedSharedScene() && !VK_RT_LightGridBuiltInPrepare() ) {
		VK_RT_RunLightGridBuild( cmd, slot, false );
	}

	// Batch rawDiff + rawSpec (+ rawSH1) transitions along with _currentRender visibility and
	// cross-frame/eye compute visibility (lightGridBufs + single-buffered irradiance cache).
	{
		vkRTBarrierBatch_t batch;
		if ( runAO ) {
			batch.Add( vkRTPass.rawDiff, VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( runRefl ) {
			batch.Add( vkRTPass.rawSpec, VK_IMAGE_LAYOUT_GENERAL );
		}
		if ( runGI ) {
			batch.Add( vkRTPass.rawSH1, VK_IMAGE_LAYOUT_GENERAL );
		}
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT
			| VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT
			| VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT
			| VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_2_SHADER_STORAGE_READ_BIT
			| VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
			| VK_ACCESS_2_SHADER_STORAGE_READ_BIT
			| VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		dep.imageMemoryBarrierCount = batch.count;
		dep.pImageMemoryBarriers = batch.count > 0 ? batch.bars : NULL;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	// P3: Dispatch aoPipe and reflPipe back-to-back with no intermediate barrier so they
	// overlap on the GPU; defer irradiance cache resolve until after the SVGF->composite barrier!
	if ( runAO || runGI ) {
		vkGpuPhaseScope aoPhase( cmd, VK_GPU_PHASE_RT_AO_GI );
		const vkRTBindView_t samp[ 12 ] = {
			vkRTPass.gAlbedoMetal, eye.gNormalRough[ curH ],
			vkRTPass.gEmissiveFlags, vkRTPass.gWorldPosFlags,
			vkRTPass.gDepth, vkRTPass.gMotionGeoN,
			{}, {}, {}, {}, {}, {}
		};
		const vkRTBindView_t stor[ 5 ] = {
			runAO ? vkRTBindView_t( vkRTPass.rawDiff ) : vkRTBindView_t(),
			{}, {},
			runGI ? vkRTBindView_t( vkRTPass.rawSH1 ) : vkRTBindView_t(),
			{}
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf );
		// 1-SPP blue-noise + Roberts R2 RTAO denoised by SVGF halves Mode 1 AO ray cost
		vkRTPassPush_t push = {
			{ 1u, w, h, ( runAO ? 1u : 0u ) | ( runGI ? 2u : 0u ) },
			{ 64.0f, 1.15f, runAO ? 0.85f : 0.0f, 0.25f }
		};
		VK_RT_Dispatch( cmd, slot, runGI ? vkRTPass.aoPipeWithGI : vkRTPass.aoPipeOnly, ps, push, w, h );
	}

	if ( runRefl ) {
		vkGpuPhaseScope reflPhase( cmd, VK_GPU_PHASE_RT_REFL );
		const vkRTBindView_t samp[ 12 ] = {
			vkRTPass.gAlbedoMetal, eye.gNormalRough[ curH ],
			vkRTPass.gEmissiveFlags, vkRTPass.gWorldPosFlags,
			vkRTPass.gDepth, vkRTPass.gMotionGeoN,
			{}, {}, {}, {}, {}, {}
		};
		const vkRTBindView_t stor[ 5 ] = { vkRTPass.rawSpec, {}, {}, {}, {} };
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf );
		vkRTPassPush_t push = { { 12u, w, h, 0u }, { 0.58f, 2048.0f, 0.55f, 0.25f } };
		VK_RT_Dispatch( cmd, slot, vkRTPass.reflPipe, ps, push, w, h );
	}

	const bool runIrradResolve = runGI && snap.irradianceCache && !VK_RT_EyeReusedSharedScene();

	// 3. SVGF spatiotemporal denoising on active channels only (P0-5)
	const uint32_t atrousFlags = 1u
		| ( runAO ? 2u : 0u )
		| ( runRefl ? 4u : 0u )
		| ( runGI ? 8u : 0u )
		| ( ( runAO && !eye.aoHistoryValid ) ? 16u : 0u )
		| ( ( runRefl && !eye.reflHistoryValid ) ? 32u : 0u )
		| ( ( runGI && !eye.extraHistoryValid ) ? 64u : 0u );
	vkRTImage_t *denD = runAO ? &vkRTPass.rawDiff : &vkRTPass.dummyRead;
	vkRTImage_t *denS = runRefl ? &vkRTPass.rawSpec : &vkRTPass.dummyRead;
	vkRTImage_t *denE = runGI ? &vkRTPass.rawSH1 : NULL;
	const bool ranSVGF = runDenoise && ( runAO || runRefl || runGI );
	if ( ranSVGF ) {
		VK_RT_RunSVGF( cmd, slot, eye, w, h, curH, prevH, !eye.svgfHistoryValid, atrousFlags, denD, denS, denE );
	}

	// 4. Composite RTAO + RTR (+ opt-in Hybrid GI) over native-res rasterized scene.
	// P2-7: When sub-native, rt_composite performs a 2x2 normal/depth bilateral gather using
	// point-sampled G-buffer & RT channels to prevent foreground/background silhouette bleed.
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
	{
		vkRTBarrierBatch_t batch;
		if ( runAO ) {
			batch.Add( *denD, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( runRefl ) {
			batch.Add( *denS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( runGI && denE != NULL ) {
			batch.Add( *denE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( ranSVGF ) {
			batch.Add( eye.moments[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Add( *compTarget, VK_IMAGE_LAYOUT_GENERAL );
		batch.Flush( cmd, runIrradResolve );
	}
	{
		vkGpuPhaseScope compPhase( cmd, VK_GPU_PHASE_RT_COMPOSITE_UPSCALE );
		const vkRTBindView_t sceneBind( sceneEntry->view, sceneEntry->generation );
		const vkRTBindView_t samp[ 12 ] = {
			vkRTPass.gAlbedoMetal, eye.gNormalRough[ curH ],
			vkRTPass.gEmissiveFlags, runAO ? vkRTBindView_t( *denD ) : vkRTBindView_t(),
			runRefl ? vkRTBindView_t( *denS ) : vkRTBindView_t(), sceneBind,
			ranSVGF ? vkRTBindView_t( eye.moments[ curH ] ) : vkRTBindView_t(), {},
			( runGI && denE != NULL ) ? vkRTBindView_t( *denE ) : vkRTBindView_t(),
			vkRTPass.gMotionGeoN, vkRTPass.gWorldPosFlags, vkRTPass.gDepth
		};
		const vkRTBindView_t stor[ 5 ] = { *compTarget, {}, {}, {}, {} };
		// Point-sample RT channels for 2x2 bilateral gather; linear-filter only sceneColorTex (binding 5)
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf, 1u << 5u );
		// P0-4 / P0-HDR-10: Separate linearSceneIn (bit 16), unclampedDisplayHDR (bit 17 when
		// FMT_RGBA16F HDR scene post-process/bloom/tonemap is active), and linearOut (pc1.w).
		const bool linearOut = !VK_HDRScene_DisplayReferredTarget();
		const bool linearSceneIn = VK_HDRScene_LinearActive();
		const bool unclampedDisplayHDR = !linearOut && VK_PostProcess_HDRSceneRequested();
		const uint32_t compDebugAndFlags = static_cast<uint32_t>( Max( 0, debugMode ) )
			| ( linearSceneIn ? 0x10000u : 0u )
			| ( unclampedDisplayHDR ? 0x20000u : 0u );
		vkRTPassPush_t push = {
			{ 1u, compW, compH, compDebugAndFlags },
			{ doAO ? 1.0f : 0.0f, doRefl ? 1.0f : 0.0f, 1.0f, linearOut ? 1.0f : 0.0f }
		};
		VK_RT_Dispatch( cmd, slot, vkRTPass.compositePipe, ps, push, compW, compH );
	}
	// Resolve world-space irradiance cache right after composite (emit trailing barrier when
	// r_rtLitParticles reads rtIrradResolved in the translucent pass later this frame).
	if ( runIrradResolve ) {
		VK_RT_RunIrradianceCacheResolve( cmd, slot, snap.litParticles, false );
	}

	VK_RT_TransitionImage( cmd, *compTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );

	// Advance per-eye temporal history ping-pong
	eye.historyIdx = prevH;
	eye.historyValid = true;
	eye.svgfHistoryValid = ranSVGF;
	eye.aoHistoryValid = ranSVGF && runAO;
	eye.reflHistoryValid = ranSVGF && runRefl;
	eye.extraHistoryValid = ranSVGF && runGI;

	return VK_RT_PresentOutputToActiveTarget( viewDef, slot, eyeIdx, *compTarget );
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
	const int eyeIdx = VK_RT_ActiveEye();
	if ( !VK_RT_EnsureTargets( traceW, traceH, eyeIdx ) ) {
		return false;
	}
	const uint32_t w = vkRTPass.width;
	const uint32_t h = vkRTPass.height;
	vkRTEyeHistory_t &eye = vkRTPass.eyes[ eyeIdx ];

	// Capture active target color ONLY when the view actually contains a portal-sky backdrop
	// rendered prior to the main view; indoor & arena maps skip this full-screen blit completely.
	const bool capturePortalSky = VK_RT_ViewHasPortalSky();
	vkRTBindView_t sceneColorBind( vkRTPass.dummyRead );
	if ( capturePortalSky ) {
		if ( !VK_Exec_CaptureViewColor( viewDef ) || globalImages->currentRenderImage == NULL ) {
			return false;
		}
		vkImageEntry_t *sceneEntry = VK_Image_GetEntry( globalImages->currentRenderImage->GetDeviceHandle() );
		if ( sceneEntry == NULL || sceneEntry->view == VK_NULL_HANDLE ) {
			return false;
		}
		sceneColorBind = vkRTBindView_t( sceneEntry->view, sceneEntry->generation );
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

	const vkRTFrameSnapshot_t &snap = VK_RT_FrameSnapshot();
	const int slot = VK_Exec_ActiveFrameSlot();
	VK_RT_BeginComputeChain( cmd, slot );
	const int curH = eye.historyIdx;
	const int prevH = curH ^ 1;
	const vkRTBindBuf_t noBuf;
	const bool refAccum = snap.referenceAccumulate && !snap.tiledScreenshot
		&& VK_RT_EnsureLazyImage( eye.accumRef, VK_FORMAT_R32G32B32A32_SFLOAT );
	const bool primaryRays = snap.primaryRays;
	const bool wantReSTIR = snap.restir && !snap.tiledScreenshot && !refAccum && !primaryRays;
	const uint64_t curFrame = VK_RT_FrameCounter();
	if ( eye.lastMode != 2 || eye.lastPrimaryRays != primaryRays || eye.lastReSTIR != wantReSTIR
			|| ( eye.lastUsedFrame > 0 && curFrame > eye.lastUsedFrame + 2ull ) ) {
		if ( eye.lastMode == 1 ) {
			VK_RT_RequestIrradCacheClear();
		}
		eye.historyValid = false;
		eye.svgfHistoryValid = false;
		eye.extraHistoryValid = false;
		eye.aoHistoryValid = false;
		eye.reflHistoryValid = false;
		eye.reservoirsInitialized = false;
		eye.taauHistoryValid = false;
		eye.lastMode = 2;
		eye.lastPrimaryRays = primaryRays;
		eye.lastReSTIR = wantReSTIR;
	}
	eye.lastUsedFrame = curFrame;
	const bool useReSTIR = wantReSTIR && VK_RT_EnsureReservoirs( eyeIdx );
	const bool useSH1 = snap.sh1Detail && !refAccum && !primaryRays && VK_RT_EnsureExtraTargets( eyeIdx );
	const int debugMode = snap.debug;
	const bool wantIndirectImg = ( debugMode == 9 )
		&& VK_RT_EnsureLazyImage( vkRTPass.rawIndirect, VK_FORMAT_R16G16B16A16_SFLOAT );
	const VkImageAspectFlags gDepthAspect = VK_RT_DepthBarrierAspect( vkRTPass.gDepth.format );

	// Ensure dummy, previous-frame, and primary-rays-skipped G-buffer images have defined contents & layouts
	VK_RT_InitDummyImages( cmd );
	if ( primaryRays ) {
		const bool needClearGBuf = !vkRTPass.gbufClearedForPrimaryRays
			|| vkRTPass.gAlbedoMetal.layout == VK_IMAGE_LAYOUT_UNDEFINED
			|| eye.gNormalRough[ curH ].layout == VK_IMAGE_LAYOUT_UNDEFINED
			|| eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED
			|| eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED
			|| vkRTPass.gEmissiveFlags.layout == VK_IMAGE_LAYOUT_UNDEFINED
			|| vkRTPass.gWorldPosFlags.layout == VK_IMAGE_LAYOUT_UNDEFINED
			|| vkRTPass.gMotionGeoN.layout == VK_IMAGE_LAYOUT_UNDEFINED;
		if ( needClearGBuf ) {
			vkRTBarrierBatch_t clrBatch;
			clrBatch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			clrBatch.Add( eye.gNormalRough[ curH ], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			if ( eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				clrBatch.Add( eye.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			}
			if ( eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED ) {
				clrBatch.Add( eye.moments[ prevH ], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			}
			clrBatch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			clrBatch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			clrBatch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
			clrBatch.Flush( cmd, false );
			VkClearColorValue zeroClr = {};
			VkClearColorValue geoSentinel = {};
			geoSentinel.float32[ 2 ] = 2.0f;
			geoSentinel.float32[ 3 ] = 2.0f;
			VkImageSubresourceRange rng = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			vkCmdClearColorImage( cmd, vkRTPass.gAlbedoMetal.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClr, 1, &rng );
			vkCmdClearColorImage( cmd, eye.gNormalRough[ curH ].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClr, 1, &rng );
			if ( eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ) {
				vkCmdClearColorImage( cmd, eye.gNormalRough[ prevH ].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClr, 1, &rng );
			}
			if ( eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ) {
				vkCmdClearColorImage( cmd, eye.moments[ prevH ].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClr, 1, &rng );
			}
			vkCmdClearColorImage( cmd, vkRTPass.gEmissiveFlags.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClr, 1, &rng );
			vkCmdClearColorImage( cmd, vkRTPass.gWorldPosFlags.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zeroClr, 1, &rng );
			vkCmdClearColorImage( cmd, vkRTPass.gMotionGeoN.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &geoSentinel, 1, &rng );
			vkRTPass.gbufClearedForPrimaryRays = true;
		}
	}
	{
		vkRTBarrierBatch_t batch;
		if ( primaryRays ) {
			batch.Add( vkRTPass.gAlbedoMetal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( eye.gNormalRough[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gEmissiveFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gWorldPosFlags, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gMotionGeoN, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
			batch.Add( vkRTPass.gDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, gDepthAspect );
		}
		if ( !eye.historyValid || eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED
				|| eye.gNormalRough[ prevH ].layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ) {
			batch.Add( eye.gNormalRough[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( !eye.historyValid || eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_UNDEFINED
				|| eye.moments[ prevH ].layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ) {
			batch.Add( eye.moments[ prevH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Flush( cmd, false );
	}
	// 0. Build cascaded GPU spatial light grid if not already overlapped with G-buffer in PrepareView
	if ( snap.lightGrid && !VK_RT_EyeReusedSharedScene() && !VK_RT_LightGridBuiltInPrepare() ) {
		VK_RT_RunLightGridBuild( cmd, slot, false );
	}
	if ( useReSTIR && !eye.reservoirsInitialized ) {
		// Synchronize prior in-flight compute accesses on single-buffered reservoirs before vkCmdFillBuffer.
		{
			VkMemoryBarrier2 pre = {};
			pre.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
			pre.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
			pre.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
			pre.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			pre.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
			VkDependencyInfo preDep = {};
			preDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
			preDep.memoryBarrierCount = 1;
			preDep.pMemoryBarriers = &pre;
			vkCmdPipelineBarrier2( cmd, &preDep );
		}
		vkCmdFillBuffer( cmd, eye.reservoirBufs[ prevH ], 0, VK_WHOLE_SIZE, 0 );
		vkCmdFillBuffer( cmd, eye.reservoirBufs[ curH ], 0, VK_WHOLE_SIZE, 0 );
		VkMemoryBarrier2 mb = {};
		mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
		mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
		mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT
			| VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
		mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
		VkDependencyInfo dep = {};
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.memoryBarrierCount = 1;
		dep.pMemoryBarriers = &mb;
		vkCmdPipelineBarrier2( cmd, &dep );
		eye.reservoirsInitialized = true;
	} else {
		// Synchronize cross-frame/eye compute RAW/WAR on lightGridBufs, reservoirs, and
		// single-buffered irradiance cache (covers Stereo Eye 0 -> Eye 1 -> Next Frame Eye 0).
		VK_RT_ComputeBarrier( cmd );
	}

	// 1. ReSTIR-DI light importance sampling (P3: specialized Stage 0 & Stage 1 pipelines!)
	vkRTBindBuf_t finalReservoirBind;
	if ( useReSTIR ) {
		const vkRTBindView_t samp[ 12 ] = {
			vkRTPass.gAlbedoMetal, eye.gNormalRough[ curH ],
			vkRTPass.gEmissiveFlags, vkRTPass.gWorldPosFlags,
			vkRTPass.gDepth, vkRTPass.gMotionGeoN,
			eye.gNormalRough[ prevH ], eye.moments[ prevH ],
			{}, {}, {}, {}
		};
		const vkRTBindView_t noStor[ 5 ] = {};
		// P1-5: Require svgfHistoryValid before temporal ReSTIR reads moments[prevH]
		const bool restirResetHist = !eye.historyValid || !eye.svgfHistoryValid || !snap.denoise;
		const uint32_t candAndFlags = 8u | ( restirResetHist ? 0x10000u : 0u );
		const float emissiveScale = idMath::ClampFloat( 0.0f, 3.0f, snap.emissiveScale );

		const vkRTBindBuf_t resCur( eye.reservoirBufs[ curH ], eye.reservoirGen[ curH ] );
		const vkRTBindBuf_t resPrev( eye.reservoirBufs[ prevH ], eye.reservoirGen[ prevH ] );

		// Stage 0 -> writes into reservoirBufs[curH], reads reservoirBufs[prevH]
		{
			vkGpuPhaseScope r0Phase( cmd, VK_GPU_PHASE_RT_RESTIR0 );
			VkDescriptorSet ps0 = VK_RT_BindPassSet( slot, samp, noStor, resCur, resPrev );
			vkRTPassPush_t push0 = { { 0u, w, h, candAndFlags }, { 12.0f, 14.0f, 0.25f, emissiveScale } };
			VK_RT_Dispatch( cmd, slot, vkRTPass.restirPipeStage0, ps0, push0, w, h );
		}
		VK_RT_ComputeBarrier( cmd );

		// Stage 1 (Spatial reuse) -> reads reservoirBufs[curH], writes dead reservoirBufs[prevH]
		{
			vkGpuPhaseScope r1Phase( cmd, VK_GPU_PHASE_RT_RESTIR1 );
			VkDescriptorSet ps1 = VK_RT_BindPassSet( slot, samp, noStor, resPrev, resCur );
			vkRTPassPush_t push1 = { { 1u, w, h, candAndFlags }, { 12.0f, 14.0f, 0.25f, emissiveScale } };
			VK_RT_Dispatch( cmd, slot, vkRTPass.restirPipeStage1, ps1, push1, w, h );
		}
		finalReservoirBind = resPrev;
	}

	// 2. Multi-bounce GPU Path Tracer (RT-04 + RT-10 + P3 specialized 1-SPP ReSTIR / 1-SPP / multi / general variants)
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
			batch.Add( eye.accumRef, VK_IMAGE_LAYOUT_GENERAL );
		}
		batch.Flush( cmd, useReSTIR || refAccum );
	}
	{
		vkGpuPhaseScope ptPhase( cmd, VK_GPU_PHASE_RT_PATHTRACE );
		const vkRTBindView_t samp[ 12 ] = {
			vkRTPass.gAlbedoMetal, eye.gNormalRough[ curH ],
			vkRTPass.gEmissiveFlags, vkRTPass.gWorldPosFlags,
			vkRTPass.gDepth, vkRTPass.gMotionGeoN,
			{}, {}, {}, {}, {}, {}
		};
		const vkRTBindView_t stor[ 5 ] = {
			vkRTPass.rawDiff, vkRTPass.rawSpec,
			wantIndirectImg ? vkRTBindView_t( vkRTPass.rawIndirect ) : vkRTBindView_t(),
			useSH1 ? vkRTBindView_t( vkRTPass.rawSH1 ) : vkRTBindView_t(),
			refAccum ? vkRTBindView_t( eye.accumRef ) : vkRTBindView_t()
		};
		VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, finalReservoirBind, noBuf );
		const uint32_t spp = static_cast<uint32_t>( idMath::ClampInt( 1, 16, snap.samplesPerPixel ) );
		const uint32_t bounces = static_cast<uint32_t>( idMath::ClampInt( 1, 6, snap.bounces ) );
		// P0-SPEC-2: pass actual runtime useReSTIR (bit 16) and refAccum (bit 17) so shader
		// never reads past dummyReservoirBuf if reservoir or accumRef allocation failed/declined.
		const uint32_t ptBouncesAndFlags = bounces
			| ( useReSTIR ? 0x10000u : 0u )
			| ( refAccum ? 0x20000u : 0u );
		vkRTPassPush_t push = {
			{ spp, w, h, ptBouncesAndFlags },
			{ idMath::ClampFloat( 0.0f, 3.0f, snap.indirectScale ),
			  idMath::ClampFloat( 0.0f, 3.0f, snap.emissiveScale ),
			  12.0f, 0.25f }
		};
		VkPipeline ptPipe = ( primaryRays || refAccum ) ? vkRTPass.pathtracePipeGeneral
			: ( spp == 1u ? ( useReSTIR ? vkRTPass.pathtracePipeFast1SppReSTIR : vkRTPass.pathtracePipeFast1Spp )
			              : vkRTPass.pathtracePipeFastMulti );
		if ( ptPipe == VK_NULL_HANDLE ) {
			// The general variant reads spp and the ReSTIR bit from the push constants, so it gives
			// the same result as a specialized pipeline that failed to build.
			ptPipe = vkRTPass.pathtracePipeGeneral;
		}
		VK_RT_Dispatch( cmd, slot, ptPipe, ps, push, w, h );
	}

	const bool runIrradResolve = !refAccum && snap.irradianceCache && !VK_RT_EyeReusedSharedScene();

	// 3. SVGF Spatiotemporal Denoiser (skipped in converged reference, primary-rays, or r_rtDenoise 0)
	vkRTImage_t *denD = &vkRTPass.rawDiff;
	vkRTImage_t *denS = &vkRTPass.rawSpec;
	vkRTImage_t *denE = useSH1 ? &vkRTPass.rawSH1 : NULL;
	const bool ranSVGF = snap.denoise && !refAccum && !primaryRays;
	bool ranGrad = false;
	if ( ranSVGF ) {
		VK_RT_RunSVGF( cmd, slot, eye, w, h, curH, prevH, !eye.svgfHistoryValid,
			6u | ( useSH1 ? 8u : 0u ), denD, denS, denE, &ranGrad );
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
			batch.Add( eye.moments[ curH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		if ( wantIndirectImg ) {
			batch.Add( vkRTPass.rawIndirect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
		}
		batch.Add( vkRTPass.compositeOut, VK_IMAGE_LAYOUT_GENERAL );
		batch.Flush( cmd, refAccum || runIrradResolve );
	}
	const bool linearOut = !VK_HDRScene_DisplayReferredTarget();
	vkRTImage_t *finalImg = &vkRTPass.compositeOut;
	{
		vkGpuPhaseScope compPhase( cmd, VK_GPU_PHASE_RT_COMPOSITE_UPSCALE );
		{
			const vkRTBindView_t samp[ 12 ] = {
				vkRTPass.gAlbedoMetal, eye.gNormalRough[ curH ],
				vkRTPass.gEmissiveFlags, *denD,
				*denS, sceneColorBind,
				ranSVGF ? vkRTBindView_t( eye.moments[ curH ] ) : vkRTBindView_t(),
				wantIndirectImg ? vkRTBindView_t( vkRTPass.rawIndirect ) : vkRTBindView_t(),
				( useSH1 && denE != NULL ) ? vkRTBindView_t( *denE ) : vkRTBindView_t(),
				vkRTPass.gMotionGeoN, vkRTPass.gWorldPosFlags, {}
			};
			const vkRTBindView_t stor[ 5 ] = {
				vkRTPass.compositeOut, {}, {}, {},
				refAccum ? vkRTBindView_t( eye.accumRef ) : vkRTBindView_t()
			};
			VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf, capturePortalSky ? ( 1u << 5u ) : 0u );
			// P0-4 / P0-HDR-10: Separate linearSceneIn (bit 16), unclampedDisplayHDR (bit 17 when
			// FMT_RGBA16F HDR scene post-process/bloom/tonemap is active), and linearOut (pc1.w).
			const bool linearSceneIn = VK_HDRScene_LinearActive();
			const bool unclampedDisplayHDR = !linearOut && VK_PostProcess_HDRSceneRequested();
			const uint32_t compDebugAndFlags = static_cast<uint32_t>( Max( 0, debugMode ) )
				| ( linearSceneIn ? 0x10000u : 0u )
				| ( unclampedDisplayHDR ? 0x20000u : 0u );
			vkRTPassPush_t push = {
				{ 2u, w, h, compDebugAndFlags },
				{ capturePortalSky ? 1.0f : 0.0f, 0.0f, 1.0f, linearOut ? 1.0f : 0.0f }
			};
			VK_RT_Dispatch( cmd, slot, vkRTPass.compositePipe, ps, push, w, h );
		}

		// 5. Sub-pixel Halton-jittered Temporal Anti-Aliasing Upscaling (TAAU, r_rtTAAU > 0)
		//    or fallback joint-bilateral Lanczos-2 / native CAS spatial sharpener (r_rtTAAU 0)
		const bool subNative = ( w != nativeW || h != nativeH );
		const bool runTaau = VK_RT_WantTaau( viewDef ) && !VK_RT_TaauBlocked( eye, nativeW, nativeH )
			&& VK_RT_EnsureTaauTargets( eyeIdx, nativeW, nativeH );
		if ( runTaau ) {
			const int curTH = eye.taauHistIdx;
			const int prevTH = curTH ^ 1;
			const bool resetTaau = !eye.taauHistoryValid || !eye.historyValid
				|| eye.taauHistory[ prevTH ].layout == VK_IMAGE_LAYOUT_UNDEFINED;
			{
				vkRTBarrierBatch_t batch;
				batch.Add( vkRTPass.compositeOut, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				if ( !resetTaau ) {
					batch.Add( eye.taauHistory[ prevTH ], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
				}
				batch.Add( eye.taauHistory[ curTH ], VK_IMAGE_LAYOUT_GENERAL );
				batch.Flush( cmd, false );
			}
			// Only a gradient written by this view's SVGF pass: tempGrad is shared by both eyes and
			// keeps an older one when the pass skips it (history reset, no anti-lag pipeline).
			const bool hasTempGrad = ranGrad && !resetTaau
				&& vkRTPass.tempGrad[ 1 ].view != VK_NULL_HANDLE
				&& vkRTPass.tempGrad[ 1 ].layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			const vkRTBindView_t samp[ 12 ] = {
				vkRTPass.compositeOut,
				eye.gNormalRough[ curH ],
				vkRTPass.gDepth,
				vkRTPass.gMotionGeoN,
				resetTaau ? vkRTBindView_t() : vkRTBindView_t( eye.taauHistory[ prevTH ] ),
				vkRTPass.gEmissiveFlags,
				ranSVGF ? vkRTBindView_t( eye.moments[ curH ] ) : vkRTBindView_t(),
				hasTempGrad ? vkRTBindView_t( vkRTPass.tempGrad[ 1 ] ) : vkRTBindView_t(),
				{}, {}, {}, {}
			};
			const vkRTBindView_t stor[ 5 ] = { eye.taauHistory[ curTH ], {}, {}, {}, {} };
			const uint32_t linMask = ( 1u << 4u ) | ( hasTempGrad ? ( 1u << 7u ) : 0u );
			VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf, linMask );
			vkRTPassPush_t push = {
				{ w, h, nativeW, nativeH },
				{ 0.0f, 1.0f, linearOut ? 1.0f : 0.0f, resetTaau ? 2.0f : 1.0f }
			};
			VK_RT_Dispatch( cmd, slot, vkRTPass.upscalePipe, ps, push, nativeW, nativeH );
			finalImg = &eye.taauHistory[ curTH ];
			eye.taauHistIdx = prevTH;
			eye.taauHistoryValid = true;
			eye.taauPhase++;
		} else {
			if ( eye.taauHistory[ 0 ].image != VK_NULL_HANDLE || eye.taauHistory[ 1 ].image != VK_NULL_HANDLE ) {
				VK_RT_RetireImage( eye.taauHistory[ 0 ], true );
				VK_RT_RetireImage( eye.taauHistory[ 1 ], true );
				memset( vkRTPass.lastPresentView, 0, sizeof( vkRTPass.lastPresentView ) );
				memset( vkRTPass.lastPresentGen, 0, sizeof( vkRTPass.lastPresentGen ) );
				memset( vkRTPass.passSetCache, 0, sizeof( vkRTPass.passSetCache ) );
			}
			eye.taauHistoryValid = false;
			const bool runUpscale = subNative || ( snap.upscale && debugMode == 0 && !refAccum );
			if ( runUpscale && VK_RT_EnsureNativeImage( vkRTPass.upscaleOut, nativeW, nativeH, VK_FORMAT_R16G16B16A16_SFLOAT ) ) {
				{
					vkRTBarrierBatch_t batch;
					batch.Add( vkRTPass.compositeOut, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
					batch.Add( vkRTPass.upscaleOut, VK_IMAGE_LAYOUT_GENERAL );
					batch.Flush( cmd, false );
				}
				const bool bilateral = subNative && !primaryRays && debugMode == 0;
				const vkRTBindView_t samp[ 12 ] = {
					vkRTPass.compositeOut,
					bilateral ? vkRTBindView_t( eye.gNormalRough[ curH ] ) : vkRTBindView_t(),
					bilateral ? vkRTBindView_t( vkRTPass.gDepth ) : vkRTBindView_t(),
					{}, {}, {}, {}, {}, {}, {}, {}, {}
				};
				const vkRTBindView_t stor[ 5 ] = { vkRTPass.upscaleOut, {}, {}, {}, {} };
				VkDescriptorSet ps = VK_RT_BindPassSet( slot, samp, stor, noBuf, noBuf );
				const float sharp = ( debugMode == 0 && !refAccum && ( snap.upscale || subNative ) ) ? 0.35f : 0.0f;
				vkRTPassPush_t push = { { w, h, nativeW, nativeH }, { sharp, bilateral ? 1.0f : 0.0f, linearOut ? 1.0f : 0.0f, 0.0f } };
				VK_RT_Dispatch( cmd, slot, vkRTPass.upscalePipe, ps, push, nativeW, nativeH );
				finalImg = &vkRTPass.upscaleOut;
			}
		}
	}

	// Resolve world-space irradiance cache deposits right after composite/upscale (emit trailing
	// barrier when r_rtLitParticles reads rtIrradResolved in the translucent pass later this frame).
	if ( runIrradResolve ) {
		VK_RT_RunIrradianceCacheResolve( cmd, slot, snap.litParticles, false );
	}

	VK_RT_TransitionImage( cmd, *finalImg, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );

	// Advance per-eye temporal history ping-pong
	eye.historyIdx = prevH;
	eye.historyValid = !primaryRays;
	eye.svgfHistoryValid = ranSVGF;
	eye.extraHistoryValid = ranSVGF && useSH1;

	const float presentCasSharp = ( eye.taauHistoryValid && snap.upscale && debugMode == 0 && !refAccum ) ? 0.55f : 0.0f;
	return VK_RT_PresentOutputToActiveTarget( viewDef, slot, eyeIdx, *finalImg, presentCasSharp, linearOut );
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
