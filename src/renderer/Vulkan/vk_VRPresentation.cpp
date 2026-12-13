// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//

/*
===============================================================================

	OpenXR presentation, Vulkan backend.

	The runtime creates this renderer's instance and device
	(XR_KHR_vulkan_enable2; VulkanDevice.cpp offers both through the module
	services), so the session binds to the device the renderer draws with and
	the swapchain images are VkImages on it.

	While a VR frame presents, an eye or the virtual screen stands in for the
	window: the executor's default output (VK_Exec_SetDefaultOutput) points at
	targets this file owns. They are top-down like the window, in its depth
	format, and in the UNORM twin of the runtime's colour format, so the
	gamma-encoded bytes the engine writes reach the runtime's sRGB images
	unconverted. A target gets the window's back-buffer passes (CRT, then
	the executor's r_brightness/r_gamma display mapping) when the frame
	leaves it, so the window mirror of finished targets is not mapped again. At the swap each finished
	target is copied into the swapchain image the engine acquired for it, one
	of them is mirrored into the window, and the images return to the
	colour-attachment layout the runtime expects at release; the frame's
	submission follows before the engine releases them.
	See docs/dev/archive/2026-10-18/plans/2026-10-02-openxr-vr.md.

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"
#include "../TemporalPresentation.h"
#include "volk.h"
#include "vk_mem_alloc.h"
#include "VulkanDevice.h"
#include "VulkanStereoPanel.h"
#include "vk_ExecutorHooks.h"
#if defined( __APPLE__ )
#include <TargetConditionals.h>
#if TARGET_OS_VISION
// MoltenVK exports vkGetMTLTextureMVK directly in the xros-arm64 static slice.
extern "C" void vkGetMTLTextureMVK( VkImage image, void **pMTLTexture );
#endif
#endif

void VK_PostProcess_ApplyBackBuffer( void );
bool VK_QueueSavePreviewFromImage( VkCommandBuffer cmd, VkImage image, VkFormat format, int width, int height );
bool VK_PostProcess_DesktopStereoComposite( const vkExecDefaultOutput_t *const sources[ 3 ], int layout, int eyeHeight );

// The window's back-buffer passes for the VR target the frame is leaving.
static void VK_VR_FinishTarget( void ) {
	VK_PostProcess_ApplyBackBuffer();
	(void)VK_Exec_MapDefaultOutputColor();
}

typedef struct vkVRTarget_s {
	VkImage				color;
	VkImageView			colorView;
	VmaAllocation		colorAllocation;
	VkImage				depth;
	VkImageView			depthView;
	VmaAllocation		depthAllocation;
	int					width;
	int					height;
	VkFormat			format;
} vkVRTarget_t;

static vkVRTarget_t		vkVRTargets[3];				// virtual screen, left eye, right eye
static int				rb_vrTarget = -2;			// -2 none, -1 virtual screen, 0/1 eye
static int				rb_vrFrameCount = -1;		// renderer frame the backend VR state belongs to
static bool				rb_vrCleared[3];			// target index cleared this frame
static openq4::vk::StereoPanelPublisher vkStereoPanelPublisher;

static uintptr_t VK_VR_ExportExternalTextureHandle( VkImage image ) {
	if ( image == VK_NULL_HANDLE ) {
		return 0;
	}
#if defined( __APPLE__ ) && TARGET_OS_VISION
	void *mtlTexture = nullptr;
	vkGetMTLTextureMVK( image, &mtlTexture );
	return reinterpret_cast<uintptr_t>( mtlTexture );
#else
	return reinterpret_cast<uintptr_t>( image );
#endif
}

extern "C" bool OpenQ4_VK_StereoPanelSnapshot( openq4::vk::StereoPanelSnapshot *out ) {
	if ( out == nullptr ) {
		return false;
	}
	return vkStereoPanelPublisher.AcquireLatest( *out );
}

// The visionOS host calls this from its main queue while the engine thread may
// be publishing; the publisher makes the two writers take turns.
extern "C" void OpenQ4_VK_StereoPanelInvalidate( void ) {
	vkStereoPanelPublisher.BeginResizeOrShutdown();
}

// The colour format the targets render in: the runtime's format without its
// sRGB encoding, which a byte copy then supplies.
static VkFormat VK_VR_TargetFormat( int swapchainFormat ) {
	switch ( swapchainFormat ) {
		case VK_FORMAT_R8G8B8A8_SRGB:
		case VK_FORMAT_R8G8B8A8_UNORM:
			return VK_FORMAT_R8G8B8A8_UNORM;
		case VK_FORMAT_B8G8R8A8_SRGB:
		case VK_FORMAT_B8G8R8A8_UNORM:
			return VK_FORMAT_B8G8R8A8_UNORM;
		default:
			return VK_FORMAT_UNDEFINED;
	}
}

static bool VK_VR_DeviceUsable( void ) {
	return vkCtx.initialized && vkCtx.device != VK_NULL_HANDLE && !vkCtx.presentationBlocked;
}

/*
====================
R_VR_BackendCanPresent
====================
*/
bool R_VR_BackendCanPresent( void ) {
	return glConfig.isInitialized && VK_VR_DeviceUsable() && vkCtx.depthFormat != VK_FORMAT_UNDEFINED;
}

/*
====================
R_VR_BackendCanPresentDesktopStereo

The eye targets take the window's 8-bit format and the composite writes the
window: an HDR window (VK-08) keeps its flat presentation.
====================
*/
bool R_VR_BackendCanPresentDesktopStereo( void ) {
	return VK_VR_TargetFormat( (int)vkCtx.swapchainFormat ) != VK_FORMAT_UNDEFINED;
}

bool R_VR_BackendCanPresentExternalStereoPanel( void ) {
	return VK_VR_TargetFormat( (int)vkCtx.swapchainFormat ) != VK_FORMAT_UNDEFINED;
}

/*
====================
R_VR_QueryGraphicsBinding

The engine binds the session to this device only when its runtime created
it; a device made before VR asked has it restart the renderer.
====================
*/
bool R_VR_QueryGraphicsBinding( renderVRGraphicsBinding_t &binding ) {
	memset( &binding, 0, sizeof( binding ) );
	if ( !R_VR_BackendCanPresent() ) {
		return false;
	}
	binding.kind = RENDER_VR_BINDING_VULKAN;
	binding.vkInstance = (void *)vkCtx.instance;
	binding.vkPhysicalDevice = (void *)vkCtx.physicalDevice;
	binding.vkDevice = (void *)vkCtx.device;
	binding.vkQueueFamilyIndex = vkCtx.graphicsQueueFamily;
	binding.vkQueueIndex = 0;
	binding.vkColorFormat = (int)vkCtx.swapchainFormat;
	return true;
}

/*
===============================================================================

	Targets

===============================================================================
*/

static void VK_VR_DestroyTarget( vkVRTarget_t &target ) {
	if ( vkCtx.initialized && vkCtx.device != VK_NULL_HANDLE ) {
		// the last frames that drew into them may still be in flight
		VK_Device_DeferDestroy( target.color, target.colorView, VK_NULL_HANDLE, target.colorAllocation );
		VK_Device_DeferDestroy( target.depth, target.depthView, VK_NULL_HANDLE, target.depthAllocation );
	}
	memset( &target, 0, sizeof( target ) );
}

static bool VK_VR_CreateImage( VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, int width, int height,
		VkImage &image, VkImageView &view, VmaAllocation &allocation ) {
	VkImageCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = format;
	ici.extent.width = (uint32_t)width;
	ici.extent.height = (uint32_t)height;
	ici.extent.depth = 1;
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = usage;
	VmaAllocationCreateInfo vaci;
	memset( &vaci, 0, sizeof( vaci ) );
	vaci.usage = VMA_MEMORY_USAGE_AUTO;
	if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &image, &allocation, NULL ) != VK_SUCCESS ) {
		image = VK_NULL_HANDLE;
		allocation = NULL;
		return false;
	}
	VkImageViewCreateInfo ivci;
	memset( &ivci, 0, sizeof( ivci ) );
	ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	ivci.image = image;
	ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ivci.format = format;
	ivci.subresourceRange.aspectMask = aspect;
	ivci.subresourceRange.levelCount = 1;
	ivci.subresourceRange.layerCount = 1;
	if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &view ) != VK_SUCCESS ) {
		view = VK_NULL_HANDLE;
		return false;
	}
	return true;
}

static const char *const vkVRTargetLabels[3] = { "virtual screen", "left eye", "right eye" };

// Created once and recreated when the runtime's sizes or format change.
static VkImageAspectFlags VK_VR_DepthAspect( VkFormat format ) {
	switch ( format ) {
		case VK_FORMAT_D16_UNORM_S8_UINT:
		case VK_FORMAT_D24_UNORM_S8_UINT:
		case VK_FORMAT_D32_SFLOAT_S8_UINT:
			return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		default:
			return VK_IMAGE_ASPECT_DEPTH_BIT;
	}
}

static bool VK_VR_EnsureTarget( int index, int width, int height, VkFormat format ) {
	vkVRTarget_t &target = vkVRTargets[index];
	if ( target.color != VK_NULL_HANDLE && target.width == width && target.height == height && target.format == format ) {
		return true;
	}
	// Invalidate external stereo readers before defer-destroying any eye or screen target.
	vkStereoPanelPublisher.BeginResizeOrShutdown();
	VK_VR_DestroyTarget( target );
	// Like the window's depth images, a copy source only where the format offers TRANSFER_SRC.
	const VkImageUsageFlags depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
		| ( vkCtx.depthTransferSrc ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0 );
	const bool created =
		VK_VR_CreateImage( format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
				| VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
			width, height, target.color, target.colorView, target.colorAllocation )
		&& VK_VR_CreateImage( vkCtx.depthFormat, depthUsage,
			VK_VR_DepthAspect( vkCtx.depthFormat ),
			width, height, target.depth, target.depthView, target.depthAllocation );
	if ( !created ) {
		VK_VR_DestroyTarget( target );
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "Vulkan: the VR %s target (%dx%d) could not be created", vkVRTargetLabels[index], width, height );
			warned = true;
		}
		return false;
	}
	target.width = width;
	target.height = height;
	target.format = format;
	rb_vrCleared[index] = false;
	if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
		common->Printf( "Vulkan: VR %s target %dx%d, format %d\n", vkVRTargetLabels[index], width, height, (int)format );
	}
	return true;
}

bool R_VR_BackendOwnsTargets( void ) {
	return true;
}

idCVar r_vkVRWindowlessTest( "r_vkVRWindowlessTest", "0", CVAR_RENDERER | CVAR_BOOL,
	"diagnostic: Vulkan VR frames open without the window's swapchain image, as a minimized or occluded window makes them" );

/*
====================
VK_VR_FrameMayOpenWithoutWindow

The executor opens a frame on the window's swapchain image. A VR frame
renders into its own targets and the headset paces it, so when the window
cannot present (minimized, occluded, out of date) it goes on without the
image and loses only the mirror.
====================
*/
bool VK_VR_FrameMayOpenWithoutWindow( bool *forced ) {
	// a desktop stereo frame presents nowhere but the window; an external panel
	// (visionOS) decouples from the parked 2D window just like an OpenXR headset.
	const bool decoupled = tr.desktopStereoLayout == STEREO3D_OFF || tr.desktopStereoLayout == STEREO3D_EXTERNAL_PANEL;
	const bool vrFrame = tr.vrFrame.active && decoupled && glConfig.isInitialized;
	if ( forced != NULL ) {
		*forced = vrFrame && r_vkVRWindowlessTest.GetBool();
	}
	return vrFrame;
}

/*
====================
R_VR_BackendPrepareTargets
====================
*/
bool R_VR_BackendPrepareTargets( renderVRFrame_t &frame ) {
	if ( tr.desktopStereoLayout != STEREO3D_OFF ) {
		// desktop stereoscopic 3D: no swapchains, the targets take the window's format
		const VkFormat windowFormat = VK_VR_TargetFormat( (int)vkCtx.swapchainFormat );
		frame.stereo = windowFormat != VK_FORMAT_UNDEFINED
			&& VK_VR_EnsureTarget( 0, frame.screenWidth, frame.screenHeight, windowFormat )
			&& VK_VR_EnsureTarget( 1, frame.eyeWidth, frame.eyeHeight, windowFormat )
			&& VK_VR_EnsureTarget( 2, frame.eyeWidth, frame.eyeHeight, windowFormat );
		return frame.stereo;
	}
	const VkFormat format = VK_VR_TargetFormat( frame.vkImageFormat );
	if ( format == VK_FORMAT_UNDEFINED || frame.vkScreenImage == 0 ) {
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "Vulkan: VR swapchain format %d cannot be presented", frame.vkImageFormat );
			warned = true;
		}
		return false;
	}
	if ( !VK_VR_EnsureTarget( 0, frame.screenWidth, frame.screenHeight, format ) ) {
		return false;
	}
	if ( frame.stereo ) {
		const bool usable = frame.vkEyeImages[0] != 0 && frame.vkEyeImages[1] != 0
			&& VK_VR_EnsureTarget( 1, frame.eyeWidth, frame.eyeHeight, format )
			&& VK_VR_EnsureTarget( 2, frame.eyeWidth, frame.eyeHeight, format );
		if ( !usable ) {
			frame.stereo = false;
		}
	}
	return true;
}

/*
====================
R_VR_BackendReleaseImages

OpenXR may only destroy a swapchain once every submitted command that uses
its images has completed.
====================
*/
void R_VR_BackendReleaseImages( void ) {
	if ( VK_VR_DeviceUsable() ) {
		const VkResult result = vkQueueWaitIdle( vkCtx.graphicsQueue );
		if ( result != VK_SUCCESS ) {
			common->Warning( "Vulkan: waiting for the VR swapchain images failed (%d)", (int)result );
		}
	}
}

void R_VR_ShutdownTargets( void ) {
	vkStereoPanelPublisher.BeginResizeOrShutdown();
	for ( int i = 0; i < 3; i++ ) {
		VK_VR_DestroyTarget( vkVRTargets[i] );
	}
	rb_vrTarget = -2;
	memset( rb_vrCleared, 0, sizeof( rb_vrCleared ) );
}

/*
===============================================================================

	Backend

===============================================================================
*/

static vkExecDefaultOutput_t VK_VR_Output( int index ) {
	const vkVRTarget_t &target = vkVRTargets[index];
	vkExecDefaultOutput_t output;
	memset( &output, 0, sizeof( output ) );
	output.color = target.color;
	output.colorView = target.colorView;
	output.colorFormat = target.format;
	output.depth = target.depth;
	output.depthView = target.depthView;
	output.extent.width = (uint32_t)target.width;
	output.extent.height = (uint32_t)target.height;
	// the virtual screen is a layer over the world, composited with premultiplied alpha
	output.premultipliedAlpha = index == 0;
	output.vrTarget = index;
	return output;
}

static void VK_VR_ImageBarrier( VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
		VkImageLayout oldLayout, VkImageLayout newLayout,
		VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
		VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess ) {
	VkImageMemoryBarrier2 barrier;
	memset( &barrier, 0, sizeof( barrier ) );
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	barrier.srcStageMask = srcStage;
	barrier.srcAccessMask = srcAccess;
	barrier.dstStageMask = dstStage;
	barrier.dstAccessMask = dstAccess;
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = aspect;
	barrier.subresourceRange.levelCount = 1;
	barrier.subresourceRange.layerCount = 1;
	VkDependencyInfo dependency;
	memset( &dependency, 0, sizeof( dependency ) );
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.imageMemoryBarrierCount = 1;
	dependency.pImageMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2( cmd, &dependency );
}

// A target's first use in a frame discards what the last frame left (it is
// cleared next), and orders its writes after that frame's copies out of it.
static void VK_VR_StartTarget( VkCommandBuffer cmd, const vkVRTarget_t &target ) {
	VkImageMemoryBarrier2 barriers[2];
	memset( barriers, 0, sizeof( barriers ) );
	barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	barriers[0].srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barriers[0].srcAccessMask = 0;
	barriers[0].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	barriers[0].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
	barriers[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	barriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	barriers[0].srcQueueFamilyIndex = barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barriers[0].image = target.color;
	barriers[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	barriers[0].subresourceRange.levelCount = 1;
	barriers[0].subresourceRange.layerCount = 1;

	barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
	barriers[1].srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
	barriers[1].srcAccessMask = 0;
	barriers[1].dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
	barriers[1].dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	barriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	barriers[1].srcQueueFamilyIndex = barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barriers[1].image = target.depth;
	barriers[1].subresourceRange.aspectMask = VK_VR_DepthAspect( vkCtx.depthFormat );
	barriers[1].subresourceRange.levelCount = 1;
	barriers[1].subresourceRange.layerCount = 1;

	VkDependencyInfo dependency;
	memset( &dependency, 0, sizeof( dependency ) );
	dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dependency.imageMemoryBarrierCount = 2;
	dependency.pImageMemoryBarriers = barriers;
	vkCmdPipelineBarrier2( cmd, &dependency );
}

/*
====================
RB_VR_BeginBackEnd

Every frame starts on the window; RC_VR_TARGET moves a VR frame onto its
targets. A synchronous flush that splits this frame's commands keeps the
target it was on: the executor's frame, and its output, stay open across it.
====================
*/
void RB_VR_BeginBackEnd( void ) {
	if ( tr.vrFrame.active && rb_vrTarget != -2 && rb_vrFrameCount == tr.frameCount ) {
		return;
	}
	rb_vrTarget = -2;
	rb_vrFrameCount = tr.frameCount;
	memset( rb_vrCleared, 0, sizeof( rb_vrCleared ) );
}

/*
====================
RB_VR_SetTarget
====================
*/
void RB_VR_SetTarget( const void *data ) {
	const vrTargetCommand_t *cmd = (const vrTargetCommand_t *)data;
	const int index = cmd->target + 1;
	if ( !tr.vrFrame.active || index < 0 || index > 2 || cmd->width <= 0 || cmd->height <= 0 ) {
		return;
	}
	const vkVRTarget_t &target = vkVRTargets[index];
	if ( target.color == VK_NULL_HANDLE || target.width != cmd->width || target.height != cmd->height
			|| !VK_GuiExecutor_BeginFrame() ) {
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "VR: render target %d is unusable; the frame stays on the previous target", cmd->target );
			warned = true;
		}
		return;
	}

	// an eye is finished when the frame leaves it (once: a capture's revisit is not)
	if ( rb_vrTarget >= 0 && rb_vrTarget != cmd->target && !cmd->revisit ) {
		VK_VR_FinishTarget();
	}

	const bool first = !rb_vrCleared[index];
	if ( first ) {
		// barriers record outside the rendering scope; the output switch resumes it
		VkCommandBuffer commands = VK_Exec_SuspendRendering();
		if ( commands == VK_NULL_HANDLE ) {
			return;
		}
		VK_VR_StartTarget( commands, target );
	}
	const vkExecDefaultOutput_t output = VK_VR_Output( index );
	if ( !VK_Exec_SetDefaultOutput( &output ) ) {
		return;
	}

	rb_vrTarget = cmd->target;
	glConfig.vidWidth = cmd->width;
	glConfig.vidHeight = cmd->height;
	R_TemporalPresentation_SetVRTargetState( cmd->width, cmd->height, cmd->temporalAA );
	backEnd.renderTexture = NULL;
	backEnd.feedbackRenderTexture = NULL;

	if ( first ) {
		// the virtual screen is a transparent layer over the world; an eye is opaque
		const float clearColor[4] = { 0.0f, 0.0f, 0.0f, index == 0 ? 0.0f : 1.0f };
		VK_Exec_ClearRenderTarget( true, true, 1.0f, clearColor );
		rb_vrCleared[index] = true;
	}
}

/*
====================
VK_VR_BindWindowStandIn

A windowless VR frame opens here. Work queued between frames runs ahead of
the frame's first RC_VR_TARGET, on the window: a wipe draws the screen and
captures it there (idSessionLocal::StartWipe), as it does under OpenGL. The
virtual screen stands in for the missing window, cleared as a fresh window
image is; the frame's own switch to the screen discards and clears it again,
so nothing drawn here reaches the headset.
====================
*/
bool VK_VR_BindWindowStandIn( void ) {
	const vkVRTarget_t &screen = vkVRTargets[0];
	if ( !tr.vrFrame.active || screen.color == VK_NULL_HANDLE ) {
		return false;
	}
	VkCommandBuffer commands = VK_Exec_SuspendRendering();
	if ( commands == VK_NULL_HANDLE ) {
		return false;
	}
	VK_VR_StartTarget( commands, screen );
	const vkExecDefaultOutput_t output = VK_VR_Output( 0 );
	if ( !VK_Exec_SetDefaultOutput( &output ) ) {
		return false;
	}
	const float opaqueBlack[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	VK_Exec_ClearRenderTarget( true, true, 1.0f, opaqueBlack );
	rb_vrCleared[0] = false;
	return true;
}

// Copies a finished target, byte for byte, into the runtime's image, which
// waits in COLOR_ATTACHMENT_OPTIMAL and is handed back in it.
static void VK_VR_CopyToImage( VkCommandBuffer cmd, const vkVRTarget_t &target, VkImage image ) {
	VK_VR_ImageBarrier( cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
		VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
		VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT );
	VkImageCopy region;
	memset( &region, 0, sizeof( region ) );
	region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.srcSubresource.layerCount = 1;
	region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	region.dstSubresource.layerCount = 1;
	region.extent.width = (uint32_t)target.width;
	region.extent.height = (uint32_t)target.height;
	region.extent.depth = 1;
	vkCmdCopyImage( cmd, target.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region );
	VK_VR_ImageBarrier( cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
		VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT );
}

// Draws the left eye or the virtual screen into the window, cropped to the
// window's aspect so nothing is stretched. The source is a transfer source.
static void VK_VR_DrawMirror( VkCommandBuffer cmd, const vkVRTarget_t *source ) {
	const VkImage window = VK_Exec_SwapchainImage();
	const VkExtent2D extent = vkCtx.swapchainExtent;
	if ( window == VK_NULL_HANDLE || extent.width == 0 || extent.height == 0 ) {
		return;
	}
	if ( !vkCtx.offscreenFrames && !vkCtx.hdrOutput && !vkCtx.swapchainTransferDst ) {
		return;
	}
	VK_VR_ImageBarrier( cmd, window, VK_IMAGE_ASPECT_COLOR_BIT,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
		VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT );

	// Cache format feature queries per physical device and format so mirroring
	// avoids a driver query every frame.
	static VkPhysicalDevice cachedDevice = VK_NULL_HANDLE;
	static VkFormat cachedDstFormat = VK_FORMAT_UNDEFINED;
	static VkFormatFeatureFlags cachedDstFeatures = 0;
	static VkFormat cachedSrcFormat = VK_FORMAT_UNDEFINED;
	static VkFormatFeatureFlags cachedSrcFeatures = 0;
	if ( cachedDevice != vkCtx.physicalDevice || cachedDstFormat != vkCtx.swapchainFormat ) {
		VkFormatProperties props;
		memset( &props, 0, sizeof( props ) );
		vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, vkCtx.swapchainFormat, &props );
		cachedDevice = vkCtx.physicalDevice;
		cachedDstFormat = vkCtx.swapchainFormat;
		cachedDstFeatures = props.optimalTilingFeatures;
		cachedSrcFormat = VK_FORMAT_UNDEFINED;
		cachedSrcFeatures = 0;
	}
	bool canBlit = false;
	VkFilter filter = VK_FILTER_NEAREST;
	if ( source != NULL && source->color != VK_NULL_HANDLE && source->width > 0 && source->height > 0
			&& ( cachedDstFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT ) != 0 ) {
		if ( cachedSrcFormat != source->format ) {
			VkFormatProperties srcProps;
			memset( &srcProps, 0, sizeof( srcProps ) );
			vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, source->format, &srcProps );
			cachedSrcFormat = source->format;
			cachedSrcFeatures = srcProps.optimalTilingFeatures;
		}
		if ( ( cachedSrcFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT ) != 0 ) {
			canBlit = true;
			if ( ( cachedSrcFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ) != 0 ) {
				filter = VK_FILTER_LINEAR;
			}
		}
	}

	if ( canBlit ) {
		// Blit covers the full window extent: skip a preceding clear to avoid
		// both a transfer-write/transfer-write hazard and redundant bandwidth.
		float s0 = 0.0f, t0 = 0.0f, s1 = 1.0f, t1 = 1.0f;
		const float windowAspect = (float)extent.width / (float)extent.height;
		const float sourceAspect = (float)source->width / (float)source->height;
		if ( sourceAspect > windowAspect ) {
			const float keep = windowAspect / sourceAspect;
			s0 = 0.5f - 0.5f * keep;
			s1 = 0.5f + 0.5f * keep;
		} else if ( sourceAspect < windowAspect ) {
			const float keep = sourceAspect / windowAspect;
			t0 = 0.5f - 0.5f * keep;
			t1 = 0.5f + 0.5f * keep;
		}
		VkImageBlit blit;
		memset( &blit, 0, sizeof( blit ) );
		blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		blit.srcSubresource.layerCount = 1;
		blit.srcOffsets[0].x = (int32_t)( s0 * source->width );
		blit.srcOffsets[0].y = (int32_t)( t0 * source->height );
		blit.srcOffsets[1].x = Max( blit.srcOffsets[0].x + 1, (int32_t)( s1 * source->width ) );
		blit.srcOffsets[1].y = Max( blit.srcOffsets[0].y + 1, (int32_t)( t1 * source->height ) );
		blit.srcOffsets[1].z = 1;
		blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		blit.dstSubresource.layerCount = 1;
		blit.dstOffsets[1].x = (int32_t)extent.width;
		blit.dstOffsets[1].y = (int32_t)extent.height;
		blit.dstOffsets[1].z = 1;
		vkCmdBlitImage( cmd, source->color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			window, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter );
	} else {
		VkClearColorValue black;
		memset( &black, 0, sizeof( black ) );
		black.float32[3] = 1.0f;
		VkImageSubresourceRange range;
		memset( &range, 0, sizeof( range ) );
		range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		range.levelCount = 1;
		range.layerCount = 1;
		vkCmdClearColorImage( cmd, window, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range );
	}
	VK_VR_ImageBarrier( cmd, window, VK_IMAGE_ASPECT_COLOR_BIT,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
		VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
		VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT );
}

/*
====================
VK_VR_PresentDesktopStereo

The swap of a desktop stereo frame (r_stereo3D): each finished target gets
the window's back-buffer passes as a headset's do, then the composite draws
the eyes and the screen layer into the window, which presents as usual and
is not mapped again. An eye the frame did not draw (a menu with no game
view) is black under the layer.
====================
*/
static bool VK_VR_PresentDesktopStereo( void ) {
	if ( rb_vrTarget != -1 ) {
		if ( rb_vrTarget >= 0 && rb_vrCleared[rb_vrTarget + 1] ) {
			VK_VR_FinishTarget();
		}
		if ( rb_vrCleared[0] ) {
			const vkExecDefaultOutput_t screen = VK_VR_Output( 0 );
			if ( VK_Exec_SetDefaultOutput( &screen ) ) {
				rb_vrTarget = -1;
			}
		}
	}
	if ( rb_vrTarget == -1 && rb_vrCleared[0] ) {
		VK_VR_FinishTarget();
	}
	rb_vrTarget = -2;

	const bool eyesDrawn = tr.vrFrameResult.eyeRendered[0] && tr.vrFrameResult.eyeRendered[1]
		&& rb_vrCleared[1] && rb_vrCleared[2];
	const vkExecDefaultOutput_t outputs[3] = { VK_VR_Output( 1 ), VK_VR_Output( 2 ), VK_VR_Output( 0 ) };
	const int left = tr.desktopStereoSwapEyes ? 1 : 0;
	const int right = tr.desktopStereoSwapEyes ? 0 : 1;
	const vkExecDefaultOutput_t *sources[3] = {
		eyesDrawn ? &outputs[left] : NULL,
		eyesDrawn ? &outputs[right] : NULL,
		rb_vrCleared[0] ? &outputs[2] : NULL
	};
	const bool composited = VK_PostProcess_DesktopStereoComposite( sources, tr.desktopStereoLayout, tr.vrFrame.eyeHeight );
	VK_Exec_SetDefaultOutput( NULL );
	if ( !composited ) {
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "r_stereo3D: the Vulkan stereo composite could not run" );
			warned = true;
		}
	}
	// the eyes and the layer were mapped as they finished
	VK_Exec_MarkWindowColorMapped();
	glConfig.vidWidth = tr.vrWindowWidth;
	glConfig.vidHeight = tr.vrWindowHeight;
	backEnd.renderTexture = NULL;
	backEnd.feedbackRenderTexture = NULL;

	// a checkpoint's preview is the left eye, as in a headset
	if ( tr.vrFrameResult.eyeRendered[0] && rb_vrCleared[1] ) {
		VkCommandBuffer cmd = VK_Exec_SuspendRendering();
		const vkVRTarget_t &leftEye = vkVRTargets[1];
		if ( cmd != VK_NULL_HANDLE && leftEye.color != VK_NULL_HANDLE ) {
			VK_VR_ImageBarrier( cmd, leftEye.color, VK_IMAGE_ASPECT_COLOR_BIT,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT,
				VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT );
			VK_QueueSavePreviewFromImage( cmd, leftEye.color, leftEye.format, leftEye.width, leftEye.height );
			VK_VR_ImageBarrier( cmd, leftEye.color, VK_IMAGE_ASPECT_COLOR_BIT,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
				VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
				VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT );
		}
	}
	return true;
}

/*
====================
RB_VR_PresentFrame

Runs in place of the window's back-buffer passes at swap time. False when
the frame was not a VR frame.
====================
*/
static bool VK_VR_PresentExternalStereoPanel( void ) {
	if ( rb_vrTarget != -1 ) {
		if ( rb_vrTarget >= 0 && rb_vrCleared[rb_vrTarget + 1] ) {
			VK_VR_FinishTarget();
		}
		if ( rb_vrCleared[0] ) {
			const vkExecDefaultOutput_t screen = VK_VR_Output( 0 );
			if ( VK_Exec_SetDefaultOutput( &screen ) ) {
				rb_vrTarget = -1;
			}
		}
	}
	if ( rb_vrTarget == -1 && rb_vrCleared[0] ) {
		VK_VR_FinishTarget();
	}
	VK_Exec_SetDefaultOutput( NULL );
	VK_Exec_MarkWindowColorMapped();
	rb_vrTarget = -2;
	glConfig.vidWidth = tr.vrWindowWidth;
	glConfig.vidHeight = tr.vrWindowHeight;
	backEnd.renderTexture = NULL;
	backEnd.feedbackRenderTexture = NULL;

	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		return true;
	}

	const bool eyesDrawn = tr.vrFrameResult.eyeRendered[0] && tr.vrFrameResult.eyeRendered[1]
		&& rb_vrCleared[1] && rb_vrCleared[2];
	const bool screenDrawn = rb_vrCleared[0] && vkVRTargets[0].color != VK_NULL_HANDLE;

	// Transition rendered targets to SHADER_READ_ONLY_OPTIMAL so an external
	// Metal/Vulkan compositor can sample or blit them directly.
	VkImageMemoryBarrier2 barriers[3];
	uint32_t barrierCount = 0;
	const bool used[3] = { screenDrawn, eyesDrawn, eyesDrawn };
	for ( int i = 0; i < 3; ++i ) {
		if ( used[i] && vkVRTargets[i].color != VK_NULL_HANDLE ) {
			VkImageMemoryBarrier2 &b = barriers[barrierCount++];
			memset( &b, 0, sizeof( b ) );
			b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
			b.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			b.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
			b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b.image = vkVRTargets[i].color;
			b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			b.subresourceRange.levelCount = 1;
			b.subresourceRange.layerCount = 1;
		}
	}
	if ( barrierCount > 0 ) {
		VkDependencyInfo dep;
		memset( &dep, 0, sizeof( dep ) );
		dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dep.imageMemoryBarrierCount = barrierCount;
		dep.pImageMemoryBarriers = barriers;
		vkCmdPipelineBarrier2( cmd, &dep );
	}

	if ( eyesDrawn ) {
		vkStereoPanelPublisher.PublishCompletedPair(
			vkVRTargets[1].width,
			vkVRTargets[1].height,
			VK_VR_ExportExternalTextureHandle( vkVRTargets[1].color ),
			VK_VR_ExportExternalTextureHandle( vkVRTargets[2].color ),
			screenDrawn ? VK_VR_ExportExternalTextureHandle( vkVRTargets[0].color ) : 0,
			screenDrawn,
			tr.desktopStereoSwapEyes );
	} else if ( screenDrawn ) {
		// Menus and load screens without active 3D eyes publish mono screen to both eyes.
		const uintptr_t screenHandle = VK_VR_ExportExternalTextureHandle( vkVRTargets[0].color );
		vkStereoPanelPublisher.PublishCompletedPair(
			vkVRTargets[0].width,
			vkVRTargets[0].height,
			screenHandle,
			screenHandle,
			screenHandle,
			true,
			false );
	}
	return true;
}

bool RB_VR_PresentFrame( void ) {
	if ( !tr.vrFrame.active ) {
		return false;
	}
	if ( rb_vrTarget == -2 ) {
		// nothing reached the targets (no frame could open): submit no layers
		tr.vrFrameResult.presented = false;
		tr.vrFrameResult.eyeRendered[0] = tr.vrFrameResult.eyeRendered[1] = false;
		return false;
	}
	if ( tr.desktopStereoLayout == STEREO3D_EXTERNAL_PANEL ) {
		return VK_VR_PresentExternalStereoPanel();
	}
	const bool desktopStereo = tr.desktopStereoLayout != STEREO3D_OFF;
	if ( tr.takingScreenshot && !( desktopStereo && tr.tiledViewport[0] ) ) {
		// a capture flush that is not presented: the frame goes on drawing into
		// its targets and presents at its own swap (a window-sized screenshot
		// of a desktop stereo frame reads its composite back instead)
		return true;
	}
	if ( desktopStereo ) {
		return VK_VR_PresentDesktopStereo();
	}

	// EndFrame returned the frame to the virtual screen; finish it like a back buffer
	if ( rb_vrTarget != -1 ) {
		if ( rb_vrTarget >= 0 && rb_vrCleared[rb_vrTarget + 1] ) {
			VK_VR_FinishTarget();
		}
		if ( rb_vrCleared[0] ) {
			const vkExecDefaultOutput_t screen = VK_VR_Output( 0 );
			if ( VK_Exec_SetDefaultOutput( &screen ) ) {
				rb_vrTarget = -1;
			}
		}
	}
	if ( rb_vrTarget == -1 && rb_vrCleared[0] ) {
		VK_VR_FinishTarget();
	}
	VK_Exec_SetDefaultOutput( NULL );
	// the mirror below shows finished targets: no second mapping at present
	VK_Exec_MarkWindowColorMapped();
	rb_vrTarget = -2;
	glConfig.vidWidth = tr.vrWindowWidth;
	glConfig.vidHeight = tr.vrWindowHeight;
	backEnd.renderTexture = NULL;
	backEnd.feedbackRenderTexture = NULL;

	VkCommandBuffer cmd = VK_Exec_SuspendRendering();
	if ( cmd == VK_NULL_HANDLE ) {
		tr.vrFrameResult.presented = false;
		tr.vrFrameResult.eyeRendered[0] = tr.vrFrameResult.eyeRendered[1] = false;
		return true;
	}

	// every target the frame drew becomes a transfer source in one batched barrier
	bool used[3];
	used[0] = rb_vrCleared[0];
	for ( int eye = 0; eye < 2; eye++ ) {
		used[eye + 1] = tr.vrFrameResult.eyeRendered[eye] && rb_vrCleared[eye + 1];
	}
	VkImageMemoryBarrier2 targetBarriers[3];
	uint32_t targetBarrierCount = 0;
	for ( int i = 0; i < 3; i++ ) {
		if ( used[i] ) {
			VkImageMemoryBarrier2 &b = targetBarriers[targetBarrierCount++];
			memset( &b, 0, sizeof( b ) );
			b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
			b.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			b.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			b.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
			b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b.image = vkVRTargets[i].color;
			b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			b.subresourceRange.levelCount = 1;
			b.subresourceRange.layerCount = 1;
		}
	}
	if ( targetBarrierCount > 0 ) {
		VkDependencyInfo dependency;
		memset( &dependency, 0, sizeof( dependency ) );
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dependency.imageMemoryBarrierCount = targetBarrierCount;
		dependency.pImageMemoryBarriers = targetBarriers;
		vkCmdPipelineBarrier2( cmd, &dependency );
	}

	if ( used[0] ) {
		VK_VR_CopyToImage( cmd, vkVRTargets[0], (VkImage)(uintptr_t)tr.vrFrame.vkScreenImage );
	} else {
		tr.vrFrameResult.presented = false;
	}
	for ( int eye = 0; eye < 2; eye++ ) {
		if ( used[eye + 1] ) {
			VK_VR_CopyToImage( cmd, vkVRTargets[eye + 1], (VkImage)(uintptr_t)tr.vrFrame.vkEyeImages[eye] );
		} else {
			tr.vrFrameResult.eyeRendered[eye] = false;
		}
	}

	// a checkpoint's preview is the left eye, whatever the mirror shows; a
	// frame without one (a menu) leaves it to the window's readback
	if ( used[1] ) {
		const vkVRTarget_t &left = vkVRTargets[1];
		VK_QueueSavePreviewFromImage( cmd, left.color, left.format, left.width, left.height );
	}

	const vkVRTarget_t *mirror = NULL;
	if ( tr.vrFrame.mirror == RENDER_VR_MIRROR_EYE && used[1] ) {
		mirror = &vkVRTargets[1];
	} else if ( tr.vrFrame.mirror != RENDER_VR_MIRROR_NONE && used[0] ) {
		mirror = &vkVRTargets[0];
	}
	VK_VR_DrawMirror( cmd, mirror );

	// back to the layout every later use of the targets starts from, in one batched barrier
	if ( targetBarrierCount > 0 ) {
		for ( uint32_t i = 0; i < targetBarrierCount; i++ ) {
			VkImageMemoryBarrier2 &b = targetBarriers[i];
			b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
			b.srcAccessMask = 0;
			b.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
			b.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
			b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}
		VkDependencyInfo dependency;
		memset( &dependency, 0, sizeof( dependency ) );
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
		dependency.imageMemoryBarrierCount = targetBarrierCount;
		dependency.pImageMemoryBarriers = targetBarriers;
		vkCmdPipelineBarrier2( cmd, &dependency );
	}
	return true;
}

/*
====================
GL default-target seam

The shared front end and the GL backend name the window through these; the
Vulkan executor redirects its own default output instead (above).
====================
*/
void R_SetDefaultRenderTarget( idRenderTexture *target ) {
	(void)target;
}

idRenderTexture *R_GetDefaultRenderTarget( void ) {
	return NULL;
}

unsigned int R_DefaultFramebufferHandle( void ) {
	return 0;
}

int R_DefaultRenderTargetSamples( void ) {
	return 0;
}

unsigned int R_DefaultColorBuffer( void ) {
	return GL_BACK;
}

void R_SetDefaultDrawAndReadBuffers( void ) {
}

void R_SetDefaultRenderTargetPremultiplied( bool premultiplied ) {
	(void)premultiplied;
}

bool R_PremultipliedDefaultTargetBound( void ) {
	return false;
}

#endif // OPENQ4_RENDERER_VK_MODULE
