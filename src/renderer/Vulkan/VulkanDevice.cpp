// Copyright (C) 2026 DarkMatter Productions
//

/*
===============================================================================

	Persistent Vulkan device + swapchain context (Phase C).

	See VulkanDevice.h. All window/surface operations cross the engine's
	renderWindowServices_t; the module never links the windowing library.

===============================================================================
*/

#ifdef OPENQ4_RENDERER_VK_MODULE

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../tr_local.h"
#include "../RenderModuleAPI.h"
#include "../../framework/RenderDoc.h"

// VMA consumption needs the CRT declarations the engine PCH poisons/undefs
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
#include <cstdio>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#if defined( MACOS_X )
#include <dlfcn.h>
#endif
#include "volk.h"
#include "vk_mem_alloc.h"

#include "VulkanDevice.h"
#include "vk_ExecutorHooks.h"
#include "../RendererMetrics.h"
#include "../RendererModule.h"
#include "../RendererDeviceCatalog.h"
#include "VulkanBringup.h"

vkDeviceContext_t vkCtx;

bool VK_Device_QueryCatalog(renderDeviceCatalog_t* catalog) {
	if (!catalog) return false;
	*catalog = {};
	// Never create another instance or repoint volk on the live renderer.
	if (!vkCtx.initialized) return VK_Bringup_QueryCatalog(catalog);
	vkDeviceSelectionApi_t api = {};
	api.enumeratePhysicalDevices = vkEnumeratePhysicalDevices;
	api.getProperties = vkGetPhysicalDeviceProperties;
	api.getFeatures2 = vkGetPhysicalDeviceFeatures2;
	api.enumerateExtensions = vkEnumerateDeviceExtensionProperties;
	api.getQueueFamilies = vkGetPhysicalDeviceQueueFamilyProperties;
	api.getMemoryProperties = vkGetPhysicalDeviceMemoryProperties;
	api.getProperties2 = vkGetPhysicalDeviceProperties2;
	if (VK_QueryDeviceCatalog(api,vkCtx.instance,*catalog)!=VK_SUCCESS) return false;
	// The active identity belongs to the device we created, even if a later
	// driver enumeration changes order (for example after attaching an eGPU).
	idStr::Copynz(catalog->activeId,vkCtx.physicalDeviceId,sizeof(catalog->activeId));
	return true;
}

static idCVar r_vkGpuPipelineStatistics( "r_vkGpuPipelineStatistics", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_INIT,
	"enable optional projected-shadow pipeline counters in r_vkGpuPhaseProfile; set before renderer startup" );
static idCVar r_vkDedicatedTransferQueue( "r_vkDedicatedTransferQueue", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE,
	"opt-in: submit Vulkan whole-texture uploads on a dedicated DMA transfer queue when the GPU exposes one (0 uses the graphics queue, faster during idle-GPU level loads; applies on renderer restart)" );

// Keep overflow outside the memset-reset device context. Resources referenced
// by the command buffer still being recorded cannot be retired by wait-idle.
static idList<vkDeferredDestroy_t> vkDeferredDestroyOverflow[ VK_FRAMES_IN_FLIGHT ];
static int vkDeferredDestroyPeakSlot = 0;
static uint64_t vkDeferredDestroyFlushedTotal = 0;

static const renderWindowServices_t *vkWindowServices = NULL;

void VK_Device_BlockPresentation( renderDisplayOutcome_t outcome, VkResult error, const char *operation ) {
	if ( vkCtx.presentationBlocked ) return;
	vkCtx.presentationBlocked = true;
	R_DisplayPresentationFailed( outcome, static_cast<int32_t>( error ) );
	R_DisplayPresentationShutdown();
	common->Warning( "Vulkan: %s failed (%d); presentation requires a full device restart", operation, (int)error );
}

// A latched device (device loss, or a submit/present/record failure that
// leaves semaphores and queue state unknown) cannot draw another frame. The
// full renderer restart vid_restart performs releases the whole device and
// builds a new one, so it is queued automatically. A device that keeps
// failing ends in the same next-launch OpenGL recovery a failed restart uses,
// instead of a frozen window. The budget is per process: the module, and
// this counter, survive renderer restarts.
static idCVar r_vkPresentationRecoveries( "r_vkPresentationRecoveries", "3", CVAR_RENDERER | CVAR_INTEGER,
	"automatic renderer restarts allowed per session when Vulkan presentation fails (device loss); 0 disables", 0, 16 );
static idCVar r_vkPresentationFailureTest( "r_vkPresentationFailureTest", "0", CVAR_RENDERER | CVAR_INTEGER,
	"diagnostic: 1 latches the next frame as a lost device, 2 reports the surface lost, 3 withholds every swapchain "
	"image until set back to 0 (as a display that is off does), to exercise Vulkan recovery", 0, 3 );
static idCVar r_vkHiddenWindowPresent( "r_vkHiddenWindowPresent", "0", CVAR_RENDERER | CVAR_BOOL,
	"diagnostic: 1 acquires and presents a hidden window's frames through its swapchain instead of rendering them "
	"offscreen; applies when the swapchain is next created (vid_restart)" );
static int vkPresentationRecoveries = 0;

/*
===============================================================================

	Presented-frame timing (HF-07/HF-08, r_vkPresentTiming)

	With VK_KHR_present_id and VK_KHR_present_wait every present carries an id,
	and a waiter thread blocks in vkWaitForPresentKHR until the presentation
	engine reports that id presented, then stamps the time. That is the cadence
	frames reach the display, and how long each waited after vkQueuePresentKHR
	returned, rather than when the engine drew them; it is what the frame-pacing
	budget is really about. Off by default (a diagnostic for reference runs).

	The waiter never touches a retired or destroyed swapchain: every swapchain
	transition first quiesces it (dropping pending ids and waiting out its
	current, short wait) and resumes it on the new swapchain. A wait that
	completes after a later id was presented (a replaced mailbox image) shares
	that later present's time and counts as replaced.

===============================================================================
*/

static idCVar r_vkPresentTiming( "r_vkPresentTiming", "0", CVAR_RENDERER | CVAR_BOOL,
	"diagnostic: measure when each frame reaches the display (VK_KHR_present_wait) for rendererPresentTiming; "
	"applies when the Vulkan device starts (vid_restart)" );

static const int VK_PRESENT_TIMING_PENDING = 64;
static const int VK_PRESENT_TIMING_HISTORY = 4096;
// one bounded wait; a swapchain transition waits at most this long for the waiter
static const uint64_t VK_PRESENT_TIMING_WAIT_NS = 4000000ull;

typedef struct vkPresentTimingPending_s {
	uint64_t	id;
	double		submittedMsec;		// when vkQueuePresentKHR returned
} vkPresentTimingPending_t;

static std::mutex vkPresentTimingMutex;
static std::condition_variable vkPresentTimingWake;
static std::thread vkPresentTimingThread;
static bool vkPresentTimingRunning = false;		// the device enabled both extensions
static bool vkPresentTimingStop = false;
static bool vkPresentTimingPaused = true;		// no swapchain the waiter may use
static bool vkPresentTimingWaiting = false;		// the waiter is inside vkWaitForPresentKHR
static VkDevice vkPresentTimingDevice = VK_NULL_HANDLE;
static VkSwapchainKHR vkPresentTimingSwapchain = VK_NULL_HANDLE;
static uint64_t vkPresentTimingNextId = 1;
static vkPresentTimingPending_t vkPresentTimingPending[ VK_PRESENT_TIMING_PENDING ];
static int vkPresentTimingPendingFirst = 0;
static int vkPresentTimingPendingCount = 0;
// results since rendererPresentTiming reset: presented-to-presented interval
// and submitted-to-presented wait, in ms
static float vkPresentTimingInterval[ VK_PRESENT_TIMING_HISTORY ];
static float vkPresentTimingQueueWait[ VK_PRESENT_TIMING_HISTORY ];
static int vkPresentTimingCount = 0;
static int vkPresentTimingNext = 0;
static int vkPresentTimingReplaced = 0;
static int vkPresentTimingDropped = 0;
static double vkPresentTimingLastPresentedMsec = -1.0;

static double VK_PresentTiming_NowMsec( void ) {
	return std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

// called with the mutex held
static void VK_PresentTiming_DropPending( void ) {
	vkPresentTimingDropped += vkPresentTimingPendingCount;
	vkPresentTimingPendingFirst = 0;
	vkPresentTimingPendingCount = 0;
	vkPresentTimingLastPresentedMsec = -1.0;
}

static void VK_PresentTiming_Waiter( void ) {
	std::unique_lock<std::mutex> lock( vkPresentTimingMutex );
	while ( true ) {
		vkPresentTimingWake.wait( lock, [] {
			return vkPresentTimingStop || ( !vkPresentTimingPaused && vkPresentTimingPendingCount > 0 );
		} );
		if ( vkPresentTimingStop ) {
			return;
		}
		const vkPresentTimingPending_t pending = vkPresentTimingPending[ vkPresentTimingPendingFirst ];
		const VkDevice device = vkPresentTimingDevice;
		const VkSwapchainKHR swapchain = vkPresentTimingSwapchain;
		vkPresentTimingWaiting = true;
		lock.unlock();
		const VkResult result = vkWaitForPresentKHR( device, swapchain, pending.id, VK_PRESENT_TIMING_WAIT_NS );
		const double presentedMsec = VK_PresentTiming_NowMsec();
		lock.lock();
		vkPresentTimingWaiting = false;
		vkPresentTimingWake.notify_all();
		// a transition dropped this id while the wait ran; nothing to record
		if ( vkPresentTimingPaused || vkPresentTimingPendingCount == 0
				|| vkPresentTimingPending[ vkPresentTimingPendingFirst ].id != pending.id ) {
			continue;
		}
		if ( result == VK_TIMEOUT ) {
			continue;
		}
		vkPresentTimingPendingFirst = ( vkPresentTimingPendingFirst + 1 ) % VK_PRESENT_TIMING_PENDING;
		--vkPresentTimingPendingCount;
		if ( result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR ) {
			// out of date, surface or device lost: the frames will not be presented
			++vkPresentTimingDropped;
			VK_PresentTiming_DropPending();
			continue;
		}
		const double interval = vkPresentTimingLastPresentedMsec >= 0.0 ? presentedMsec - vkPresentTimingLastPresentedMsec : -1.0;
		vkPresentTimingLastPresentedMsec = presentedMsec;
		if ( interval < 0.0 ) {
			continue;
		}
		if ( interval < 0.05 ) {
			++vkPresentTimingReplaced;
		}
		vkPresentTimingInterval[ vkPresentTimingNext ] = static_cast<float>( interval );
		vkPresentTimingQueueWait[ vkPresentTimingNext ] = static_cast<float>( Max( 0.0, presentedMsec - pending.submittedMsec ) );
		vkPresentTimingNext = ( vkPresentTimingNext + 1 ) % VK_PRESENT_TIMING_HISTORY;
		vkPresentTimingCount = Min( vkPresentTimingCount + 1, VK_PRESENT_TIMING_HISTORY );
	}
}

static void VK_PresentTiming_Start( VkDevice device ) {
	std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
	vkPresentTimingDevice = device;
	vkPresentTimingSwapchain = VK_NULL_HANDLE;
	vkPresentTimingStop = false;
	vkPresentTimingPaused = true;
	vkPresentTimingWaiting = false;
	vkPresentTimingNextId = 1;
	vkPresentTimingPendingFirst = 0;
	vkPresentTimingPendingCount = 0;
	vkPresentTimingLastPresentedMsec = -1.0;
	vkPresentTimingThread = std::thread( VK_PresentTiming_Waiter );
	vkPresentTimingRunning = true;
}

static void VK_PresentTiming_Stop( void ) {
	{
		std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
		if ( !vkPresentTimingRunning ) {
			return;
		}
		vkPresentTimingStop = true;
		vkPresentTimingRunning = false;
	}
	vkPresentTimingWake.notify_all();
	if ( vkPresentTimingThread.joinable() ) {
		vkPresentTimingThread.join();
	}
	std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
	VK_PresentTiming_DropPending();
	vkPresentTimingDevice = VK_NULL_HANDLE;
	vkPresentTimingSwapchain = VK_NULL_HANDLE;
}

// Before a swapchain is retired or destroyed: the waiter lets go of it.
static void VK_PresentTiming_Quiesce( void ) {
	std::unique_lock<std::mutex> lock( vkPresentTimingMutex );
	if ( !vkPresentTimingRunning ) {
		return;
	}
	vkPresentTimingPaused = true;
	VK_PresentTiming_DropPending();
	vkPresentTimingWake.wait( lock, [] { return !vkPresentTimingWaiting; } );
	vkPresentTimingSwapchain = VK_NULL_HANDLE;
}

static void VK_PresentTiming_Resume( VkSwapchainKHR swapchain ) {
	std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
	if ( !vkPresentTimingRunning ) {
		return;
	}
	vkPresentTimingSwapchain = swapchain;
	vkPresentTimingPaused = swapchain == VK_NULL_HANDLE;
}

uint64_t VK_PresentTiming_NextId( void ) {
	std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
	if ( !vkPresentTimingRunning || vkPresentTimingPaused ) {
		return 0;
	}
	return vkPresentTimingNextId++;
}

void VK_PresentTiming_Presented( uint64_t id ) {
	if ( id == 0 ) {
		return;
	}
	const double submittedMsec = VK_PresentTiming_NowMsec();
	{
		std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
		if ( !vkPresentTimingRunning || vkPresentTimingPaused ) {
			return;
		}
		if ( vkPresentTimingPendingCount == VK_PRESENT_TIMING_PENDING ) {
			// the waiter fell a whole ring behind; start its timeline again
			VK_PresentTiming_DropPending();
		}
		vkPresentTimingPending_t &pending =
			vkPresentTimingPending[ ( vkPresentTimingPendingFirst + vkPresentTimingPendingCount ) % VK_PRESENT_TIMING_PENDING ];
		pending.id = id;
		pending.submittedMsec = submittedMsec;
		++vkPresentTimingPendingCount;
	}
	vkPresentTimingWake.notify_all();
}

static idStr VK_PresentTiming_Percentiles( const float *values, int count ) {
	if ( count <= 0 ) {
		return "none";
	}
	idList<float> sorted;
	sorted.SetNum( count );
	for ( int i = 0; i < count; i++ ) {
		sorted[ i ] = values[ i ];
	}
	std::sort( sorted.Ptr(), sorted.Ptr() + count );
	const auto at = [&]( float fraction ) { return sorted[ Min( count - 1, static_cast<int>( fraction * ( count - 1 ) + 0.5f ) ) ]; };
	return va( "p50=%.3f p95=%.3f p99=%.3f max=%.3f ms", at( 0.5f ), at( 0.95f ), at( 0.99f ), sorted[ count - 1 ] );
}

/*
====================
R_RendererVulkanPresentTiming_f

rendererPresentTiming [reset | <reason>]: when frames reached the display since
the last reset, from VK_KHR_present_wait (r_vkPresentTiming 1).
====================
*/
void R_RendererVulkanPresentTiming_f( const idCmdArgs &args ) {
	idStr reason = args.Argc() > 1 ? args.Args( 1, -1 ) : "";
	std::lock_guard<std::mutex> lock( vkPresentTimingMutex );
	if ( reason.Icmp( "reset" ) == 0 ) {
		vkPresentTimingCount = 0;
		vkPresentTimingNext = 0;
		vkPresentTimingReplaced = 0;
		vkPresentTimingDropped = 0;
		common->Printf( "Presented frames reset\n" );
		return;
	}
	if ( !vkPresentTimingRunning ) {
		common->Printf( "Presented frames%s%s: unavailable (%s)\n", reason.Length() ? " " : "", reason.c_str(),
			r_vkPresentTiming.GetBool() ? "VK_KHR_present_wait unsupported by this device" : "r_vkPresentTiming 0" );
		return;
	}
	const int count = vkPresentTimingCount;
	common->Printf( "Presented frames%s%s: frames=%d interval %s; queue %s; replaced=%d dropped=%d\n",
		reason.Length() ? " " : "", reason.c_str(), count,
		VK_PresentTiming_Percentiles( vkPresentTimingInterval, count ).c_str(),
		VK_PresentTiming_Percentiles( vkPresentTimingQueueWait, count ).c_str(),
		vkPresentTimingReplaced, vkPresentTimingDropped );
}

void VK_Device_ServicePresentationRecovery( void ) {
	if ( !vkCtx.initialized ) {
		return;
	}
	// Drill 3 is not one-shot; VK_Device_ServiceWithheldImages serves it.
	const int drill = r_vkPresentationFailureTest.GetInteger();
	if ( ( drill == 1 || drill == 2 ) && !vkCtx.presentationBlocked ) {
		r_vkPresentationFailureTest.SetInteger( 0 );
		if ( drill == 1 ) {
			VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, VK_ERROR_DEVICE_LOST, "simulated device loss" );
		} else {
			// Serviced where a real loss is: before the next acquire.
			common->Printf( "Vulkan: simulated surface loss\n" );
			vkCtx.surfaceLost = true;
		}
	}
	if ( !vkCtx.presentationBlocked || vkCtx.presentationRecoveryQueued ) {
		return;
	}
	vkCtx.presentationRecoveryQueued = true;
	const int budget = r_vkPresentationRecoveries.GetInteger();
	if ( vkPresentationRecoveries < budget ) {
		++vkPresentationRecoveries;
		common->Warning( "Vulkan: restarting the renderer to recover presentation (%d of %d this session)",
			vkPresentationRecoveries, budget );
		// Ahead of anything already queued (a running script, a quit), so
		// rendering returns before the next queued command needs it.
		cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "vid_restart\n" );
		return;
	}
	if ( budget <= 0 ) {
		common->Warning( "Vulkan: automatic presentation recovery is disabled (r_vkPresentationRecoveries 0); use vid_restart" );
		return;
	}
	const bool nextLaunchUsesGL = R_RendererModule_ResetApiAfterDeviceFailure();
	common->FatalError( "Vulkan presentation failed again after %d renderer restarts; %s", vkPresentationRecoveries,
		nextLaunchUsesGL ? "r_renderApi has been reset to gl, so the next launch uses OpenGL"
			: "launch with +set r_renderApi gl to use OpenGL" );
}

extern idCVar r_vkValidation;
extern idCVar r_vkDevice;
extern idCVar r_vkSampleLocations;
static idCVar r_vkDepthClipControl( "r_vkDepthClipControl", "1", CVAR_RENDERER | CVAR_BOOL,
	"clip-space depth in OpenGL's [-1, 1] convention through VK_EXT_depth_clip_control, so window depth rounds "
	"as OpenGL's does; 0 remaps every projection's depth row instead. Applies when the device is created." );
static idCVar r_vkDebugUtils( "r_vkDebugUtils", "-1", CVAR_RENDERER | CVAR_INTEGER,
	"enable VK_EXT_debug_utils object names and pass labels (-1=auto when validation or a GPU capture tool is active, 0=off, 1=force on). Applies when the device is created." );
extern idCVar r_swapInterval;

static bool VK_Device_WantDebugUtils( bool wantValidation ) {
	const int mode = r_vkDebugUtils.GetInteger();
	if ( mode == 0 ) {
		return false;
	}
	if ( mode > 0 || wantValidation || RenderDoc_IsInjected() ) {
		return true;
	}
	const char *explicitLayers = getenv( "VK_INSTANCE_LAYERS" );
	if ( explicitLayers != NULL && explicitLayers[ 0 ] != '\0' ) {
		return true;
	}
#if defined( _WIN32 )
	if ( GetModuleHandleA( "Nvda.Graphics.Interception.dll" ) != NULL
			|| GetModuleHandleA( "WinPixGpuCapturer.dll" ) != NULL
			|| GetModuleHandleA( "renderdoc.dll" ) != NULL ) {
		return true;
	}
#endif
	return false;
}

// Multisampled image attachments use GL window coordinates and a positive
// viewport height. Keep the standard sample indices in that same convention;
// barriers and depth resolves use these exact locations as well.
bool VK_Device_SampleLocations( VkSampleCountFlagBits samples, VkSampleLocationsInfoEXT &info ) {
	static const VkSampleLocationEXT locations2[] = { { .75f, .75f }, { .25f, .25f } };
	static const VkSampleLocationEXT locations4[] = {
		{ .375f, .125f }, { .875f, .375f }, { .125f, .625f }, { .625f, .875f }
	};
	static const VkSampleLocationEXT locations8[] = {
		{ .5625f, .3125f }, { .4375f, .6875f }, { .8125f, .5625f }, { .3125f, .1875f },
		{ .1875f, .8125f }, { .0625f, .4375f }, { .6875f, .9375f }, { .9375f, .0625f }
	};
	memset( &info, 0, sizeof( info ) );
	if ( ( vkCtx.sampleLocationCounts & samples ) == 0 ) { return false; }
	switch ( samples ) {
		case VK_SAMPLE_COUNT_2_BIT: info.pSampleLocations = locations2; break;
		case VK_SAMPLE_COUNT_4_BIT: info.pSampleLocations = locations4; break;
		case VK_SAMPLE_COUNT_8_BIT: info.pSampleLocations = locations8; break;
		default: return false;
	}
	info.sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT;
	info.sampleLocationsPerPixel = samples;
	info.sampleLocationGridSize.width = info.sampleLocationGridSize.height = 1;
	info.sampleLocationsCount = (uint32_t)samples;
	return true;
}

static void VK_Device_RestrictSampleLocationDepthFormats( void ) {
	// Only enable counts for which every public depth format can preserve these
	// locations. Color and depth must never select different raster patterns.
	const VkFormat formats[] = { VK_FORMAT_D32_SFLOAT, vkCtx.depthFormat };
	for ( int i = 0; i < 2 && vkCtx.sampleLocationCounts != 0; ++i ) {
		VkFormatProperties properties;
		vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, formats[ i ], &properties );
		VkPhysicalDeviceImageFormatInfo2 query = {};
		query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
		query.format = formats[ i ];
		query.type = VK_IMAGE_TYPE_2D;
		query.tiling = VK_IMAGE_TILING_OPTIMAL;
		query.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
			| VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		if ( ( properties.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT ) != 0 ) {
			query.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		}
		query.flags = VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT;
		VkImageFormatProperties2 result = {};
		result.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
		if ( vkGetPhysicalDeviceImageFormatProperties2( vkCtx.physicalDevice, &query, &result ) != VK_SUCCESS ) {
			vkCtx.sampleLocationCounts = 0;
		} else {
			vkCtx.sampleLocationCounts &= result.imageFormatProperties.sampleCounts;
		}
	}
	common->Printf( "Vulkan: MSAA sample locations lower-left-standard counts=0x%x native-standard=%d\n",
		(unsigned int)vkCtx.sampleLocationCounts, vkCtx.deviceProperties.limits.standardSampleLocations ? 1 : 0 );
}

int VK_Device_RequestedSwapInterval( void ) {
	if ( R_IsRecoverableRendererRestart() ) {
		const auto *request = R_GetRecoverableWindowRequest();
		if ( request != NULL ) return request->swapInterval;
	}
	// Compare source values, not IsModified: loading-screen bypass toggles the
	// modified flag without changing the player's setting. Same-value writes
	// are idCVar no-ops and do not relinquish a typed request's ownership.
	if ( vkCtx.strictSwapInterval && r_swapInterval.GetInteger() != vkCtx.strictSwapIntervalCvar ) {
		vkCtx.strictSwapInterval = false;
	}
	return vkCtx.strictSwapInterval ? vkCtx.strictSwapIntervalValue : R_GetEffectiveSwapInterval();
}

static void VK_Device_RecordSwapInterval( int interval ) {
	vkCtx.swapInterval = interval;
	if ( R_IsRecoverableRendererRestart() ) {
		vkCtx.strictSwapInterval = true;
		vkCtx.strictSwapIntervalValue = interval;
		vkCtx.strictSwapIntervalCvar = r_swapInterval.GetInteger();
	}
}

/*
====================
VK_DebugMessengerCallback
====================
*/
static VKAPI_ATTR VkBool32 VKAPI_CALL VK_DebugMessengerCallback(
		VkDebugUtilsMessageSeverityFlagBitsEXT severity,
		VkDebugUtilsMessageTypeFlagsEXT types,
		const VkDebugUtilsMessengerCallbackDataEXT *callbackData,
		void *userData ) {
	(void)types;
	(void)userData;
	if ( callbackData == NULL || callbackData->pMessage == NULL ) {
		return VK_FALSE;
	}
	if ( severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ) {
		common->Warning( "Vulkan validation: %s", callbackData->pMessage );
	} else if ( severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT ) {
		common->Warning( "Vulkan validation: %s", callbackData->pMessage );
	} else {
		common->DPrintf( "Vulkan validation: %s\n", callbackData->pMessage );
	}
	return VK_FALSE;
}

/*
====================
VK_Device_InitLoader

volk resolves the loader itself on Windows and Linux. On macOS its Apple branch
dlopens bare leaf names (libvulkan.dylib, libMoltenVK.dylib, ...), which dyld
resolves against DYLD paths and /usr/local/lib but never against the app
bundle -- so a MoltenVK shipped in openQ4.app/Contents/Frameworks is invisible
to it, while SDL binds that same bundled copy because its own search list starts
at @executable_path/../Frameworks/libMoltenVK.dylib.

The engine creates the surface through SDL and the module creates the instance
through volk, so the two MUST resolve to the same image; two libraries behind
one VkInstance is undefined behavior. This mirrors SDL's precedence exactly:

  1. SDL_VULKAN_LIBRARY (the environment backing of SDL_HINT_VULKAN_LIBRARY)
  2. the bundled MoltenVK in an app bundle, a loose Frameworks directory,
     then beside the executable
  3. whatever volk finds on its own (a system Vulkan loader)

so every case lands on one library. Developers who want validation layers point
SDL_VULKAN_LIBRARY at an SDK loader and both halves follow.

The bring-up probe resolves its library through this function too, because the
engine runs that probe to decide whether to activate this module at all; a probe
that looked only where volk looks would find no MoltenVK inside the app bundle
and send every packaged Mac back to OpenGL.
====================
*/
#if defined( MACOS_X )
static bool VK_Device_AdoptLoaderAt( const char *path ) {
	void *handle = dlopen( path, RTLD_NOW | RTLD_LOCAL );
	if ( handle == NULL ) {
		return false;
	}
	PFN_vkGetInstanceProcAddr getInstanceProcAddr =
			(PFN_vkGetInstanceProcAddr)dlsym( handle, "vkGetInstanceProcAddr" );
	if ( getInstanceProcAddr == NULL ) {
		dlclose( handle );
		return false;
	}
	volkInitializeCustom( getInstanceProcAddr );
	common->Printf( "Vulkan: loader %s\n", path );
	return true;
}
#endif

bool VK_Device_InitLoader( void ) {
#if defined( MACOS_X )
	const char *pinned = getenv( "SDL_VULKAN_LIBRARY" );
	if ( pinned != NULL && pinned[ 0 ] != '\0' && VK_Device_AdoptLoaderAt( pinned ) ) {
		return true;
	}

	idStr exeDir = Sys_EXEPath();
	exeDir.StripFilename();

	// openQ4.app/Contents/MacOS/openQ4 -> openQ4.app/Contents/Frameworks, then
	// either supported loose package layout: Frameworks/ or executable-adjacent.
	const idStr bundled = exeDir + "/../Frameworks/libMoltenVK.dylib";
	if ( VK_Device_AdoptLoaderAt( bundled.c_str() ) ) {
		return true;
	}
	const idStr looseFramework = exeDir + "/Frameworks/libMoltenVK.dylib";
	if ( VK_Device_AdoptLoaderAt( looseFramework.c_str() ) ) {
		return true;
	}
	const idStr adjacent = exeDir + "/libMoltenVK.dylib";
	if ( VK_Device_AdoptLoaderAt( adjacent.c_str() ) ) {
		return true;
	}
#endif
	return volkInitialize() == VK_SUCCESS;
}

/*
====================
VK_Device_CreateInstance / VK_Device_CreateLogicalDevice

OpenXR on Vulkan (XR_KHR_vulkan_enable2): while VR wants this renderer, the
runtime creates the instance and the device from the renderer's create
infos, adding the extensions it needs, so the session can bind to them
(vk_VRPresentation.cpp). Otherwise the renderer creates them itself.
====================
*/
static VkResult VK_Device_CreateInstance( const VkInstanceCreateInfo &ici ) {
	void *created = NULL;
	int result = VK_SUCCESS;
	if ( R_RendererModule_CreateVulkanInstanceForVR( (void *)vkGetInstanceProcAddr, &ici, &created, &result ) ) {
		vkCtx.instance = (VkInstance)created;
		vkCtx.instanceFromVR = result == VK_SUCCESS && created != NULL;
		return (VkResult)result;
	}
	vkCtx.instanceFromVR = false;
	return vkCreateInstance( &ici, NULL, &vkCtx.instance );
}

static VkResult VK_Device_CreateLogicalDevice( const VkDeviceCreateInfo &dci, bool forVR ) {
	if ( forVR ) {
		void *created = NULL;
		int result = VK_SUCCESS;
		if ( R_RendererModule_CreateVulkanDeviceForVR( (void *)vkGetInstanceProcAddr, (void *)vkCtx.physicalDevice,
				&dci, &created, &result ) ) {
			vkCtx.device = (VkDevice)created;
			vkCtx.deviceFromVR = result == VK_SUCCESS && created != NULL;
			return (VkResult)result;
		}
	}
	vkCtx.deviceFromVR = false;
	return vkCreateDevice( vkCtx.physicalDevice, &dci, NULL, &vkCtx.device );
}

// The enumeration index of a physical device, -1 when it is not listed.
static int VK_Device_PhysicalDeviceIndex( VkPhysicalDevice physicalDevice ) {
	uint32_t count = 0;
	if ( vkEnumeratePhysicalDevices( vkCtx.instance, &count, NULL ) != VK_SUCCESS || count == 0 || count > 64 ) {
		return -1;
	}
	VkPhysicalDevice devices[64];
	if ( vkEnumeratePhysicalDevices( vkCtx.instance, &count, devices ) != VK_SUCCESS ) {
		return -1;
	}
	for ( uint32_t i = 0; i < count; i++ ) {
		if ( devices[i] == physicalDevice ) {
			return (int)i;
		}
	}
	return -1;
}

/*
====================
VK_Device_FindInstanceExtensions

Vulkan Portability negotiation. VK_KHR_portability_enumeration is a *loader*
extension: the Khronos loader advertises it and REQUIRES both the extension and
VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR before it will enumerate a
portability ICD such as MoltenVK (otherwise vkCreateInstance fails with
VK_ERROR_INCOMPATIBLE_DRIVER). A directly loaded libMoltenVK.dylib does NOT
advertise it, and requesting it there fails with VK_ERROR_EXTENSION_NOT_PRESENT.
Probing instead of hardcoding keeps one code path correct for both, and is a
no-op on native Windows/Linux drivers.

The inventory is complete or the start fails: a failed or still-changing list
must not read as "absent", which would hide a portability ICD.

VK_KHR_portability_subset, the device half, must be enabled whenever the device
advertises it (VUID-VkDeviceCreateInfo-pProperties-04451), and must NOT be
requested when it does not -- MoltenVK's advertiseExtensions configuration can
suppress it. Admission reads it from the same complete device-extension list it
checks the swapchain extension in (vkDeviceSelection_t::hasPortabilitySubset).
====================
*/
static bool VK_Device_FindInstanceExtensions( const char *layer, const char *const *names, uint32_t count, bool *found ) {
	const VkResult result = VK_FindInstanceExtensions( vkEnumerateInstanceExtensionProperties, layer, names, count, found );
	if ( result != VK_SUCCESS && layer == NULL ) {
		common->Warning( "Vulkan: instance-extension enumeration failed (%d)", (int)result );
	}
	return result == VK_SUCCESS;
}

/*
====================
VK_Device_DepthFormatHasStencil
====================
*/
static bool VK_Device_DepthFormatHasStencil( VkFormat format ) {
	switch ( format ) {
		case VK_FORMAT_D16_UNORM_S8_UINT:
		case VK_FORMAT_D24_UNORM_S8_UINT:
		case VK_FORMAT_D32_SFLOAT_S8_UINT:
			return true;
		default:
			return false;
	}
}

/*
====================
VK_Device_SelectShadowDepthFormat

Shadow maps are depth attachments and sampled compare images; projected-cache
reuse also copies depth tiles to and from the live atlas. Probe that combined
usage independently from the main depth/stencil attachment so a depth-only
format remains a valid fallback. Vulkan 1.3's comparison feature bit prevents
selecting a generally sampleable format that sampler*Shadow cannot use.
Preserve candidate priority within each tier, but prefer a linearly filterable
format before accepting the nearest-filter fallback.

Nothing reads a shadow map's stencil (VK_ShadowMap_UseStencilAttachment), so
a device without packed 24-bit depth (AMD, Apple) takes plain 32-bit float
depth before the stencil-carrying form of it: the same depth values in half
the memory, four bytes a texel instead of eight, which also restores the
point cache's full slot count under r_shadowMapPointCacheMegs.
====================
*/
static idCVar r_vkShadowDepthFormatTest( "r_vkShadowDepthFormatTest", "0", CVAR_RENDERER | CVAR_INTEGER,
	"qualification drill: 1 = choose the shadow depth format as a device without packed 24-bit depth does "
	"(AMD, Apple), 2 = that device's former stencil-carrying choice. Applies when the device is created.",
	0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );

static void VK_Device_SelectShadowDepthFormat( void ) {
	vkCtx.shadowDepthFormat = VK_FORMAT_UNDEFINED;
	vkCtx.shadowDepthHasStencil = false;
	vkCtx.shadowDepthFilterLinear = false;

	static const VkFormat candidates[] = {
		VK_FORMAT_D24_UNORM_S8_UINT,
		VK_FORMAT_D32_SFLOAT,
		VK_FORMAT_D32_SFLOAT_S8_UINT,
		VK_FORMAT_X8_D24_UNORM_PACK32,
		VK_FORMAT_D16_UNORM,
		VK_FORMAT_D16_UNORM_S8_UINT
	};
	const int formatTest = r_vkShadowDepthFormatTest.GetInteger();
	const VkFormatFeatureFlags2 requiredFeatures =
			VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT |
			VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT |
			VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT |
			VK_FORMAT_FEATURE_2_TRANSFER_SRC_BIT |
			VK_FORMAT_FEATURE_2_TRANSFER_DST_BIT;
	VkFormat nearestFallback = VK_FORMAT_UNDEFINED;
	bool nearestFallbackHasStencil = false;

	for ( int i = 0; i < (int)( sizeof( candidates ) / sizeof( candidates[ 0 ] ) ); i++ ) {
		// The drill hides what such a device lacks; 2 also hides the format
		// it now prefers, which leaves its former choice.
		if ( formatTest != 0 && ( candidates[ i ] == VK_FORMAT_D24_UNORM_S8_UINT
				|| candidates[ i ] == VK_FORMAT_X8_D24_UNORM_PACK32
				|| ( formatTest == 2 && candidates[ i ] == VK_FORMAT_D32_SFLOAT ) ) ) {
			continue;
		}
		VkFormatProperties3 props3;
		memset( &props3, 0, sizeof( props3 ) );
		props3.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3;
		VkFormatProperties2 props2;
		memset( &props2, 0, sizeof( props2 ) );
		props2.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
		props2.pNext = &props3;
		vkGetPhysicalDeviceFormatProperties2( vkCtx.physicalDevice, candidates[ i ], &props2 );

		// VkFormatProperties3 is core 1.3 and every conformant implementation at
		// this renderer's API floor populates it (MoltenVK included, since 1.2.7).
		// If one ever leaves it zeroed, fall back to the 1.0 flags rather than
		// silently rejecting every candidate and disabling shadows: the depth
		// comparison bit has no 1.0 equivalent, so it is approximated by the
		// sampled-image + depth-attachment pair that implies it in practice.
		VkFormatFeatureFlags2 optimalFeatures = props3.optimalTilingFeatures;
		if ( optimalFeatures == 0 ) {
			const VkFormatFeatureFlags legacy = props2.formatProperties.optimalTilingFeatures;
			optimalFeatures = (VkFormatFeatureFlags2)legacy;
			const VkFormatFeatureFlags legacyCompareProxy =
					VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
			if ( ( legacy & legacyCompareProxy ) == legacyCompareProxy ) {
				optimalFeatures |= VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
			}
		}

		if ( ( optimalFeatures & requiredFeatures ) != requiredFeatures ) {
			continue;
		}

		const bool linearFilter =
				( optimalFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_FILTER_LINEAR_BIT ) != 0;
		if ( !linearFilter ) {
			if ( nearestFallback == VK_FORMAT_UNDEFINED ) {
				nearestFallback = candidates[ i ];
				nearestFallbackHasStencil = VK_Device_DepthFormatHasStencil( candidates[ i ] );
			}
			continue;
		}

		vkCtx.shadowDepthFormat = candidates[ i ];
		vkCtx.shadowDepthHasStencil = VK_Device_DepthFormatHasStencil( candidates[ i ] );
		vkCtx.shadowDepthFilterLinear = true;
		break;
	}

	if ( vkCtx.shadowDepthFormat == VK_FORMAT_UNDEFINED && nearestFallback != VK_FORMAT_UNDEFINED ) {
		vkCtx.shadowDepthFormat = nearestFallback;
		vkCtx.shadowDepthHasStencil = nearestFallbackHasStencil;
	}

	if ( vkCtx.shadowDepthFormat == VK_FORMAT_UNDEFINED ) {
		common->Warning( "Vulkan: no attachment+sampled+transfer compare-capable depth format available; shadow maps disabled" );
		return;
	}

	common->Printf( "Vulkan: shadow depth format=%d, compare filtering=%s\n",
			(int)vkCtx.shadowDepthFormat, vkCtx.shadowDepthFilterLinear ? "linear" : "nearest" );
}

// Swapchain images r_vkPresentationFailureTest 3 holds, one acquisition fence
// each. They return to the presentation engine with their swapchain.
static VkFence vkWithheldImageFences[ VK_MAX_SWAPCHAIN_IMAGES ];
static uint32_t vkNumWithheldImages = 0;

static void VK_Device_ReleaseWithheldImages( void ) {
	for ( uint32_t i = 0; i < vkNumWithheldImages; i++ ) {
		// Each fence signals once the engine has finished with its image.
		(void)vkWaitForFences( vkCtx.device, 1, &vkWithheldImageFences[ i ], VK_TRUE, 1000000000ull );
		vkDestroyFence( vkCtx.device, vkWithheldImageFences[ i ], NULL );
		vkWithheldImageFences[ i ] = VK_NULL_HANDLE;
	}
	vkNumWithheldImages = 0;
}

/*
====================
VK_Device_DestroySwapchainObjects
====================
*/
static void VK_Device_DestroySwapchainObjects( void ) {
	VK_PresentTiming_Quiesce();
	VK_Device_ReleaseWithheldImages();
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( vkCtx.offscreenViews[ i ] != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkCtx.offscreenViews[ i ], NULL );
			vkCtx.offscreenViews[ i ] = VK_NULL_HANDLE;
		}
		if ( vkCtx.offscreenImages[ i ] != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkCtx.offscreenImages[ i ], vkCtx.offscreenAllocations[ i ] );
			vkCtx.offscreenImages[ i ] = VK_NULL_HANDLE;
			vkCtx.offscreenAllocations[ i ] = NULL;
		}
	}
	vkCtx.offscreenFrames = false;
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( vkCtx.compositionViews[ i ] != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkCtx.compositionViews[ i ], NULL );
			vkCtx.compositionViews[ i ] = VK_NULL_HANDLE;
		}
		if ( vkCtx.compositionImages[ i ] != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkCtx.compositionImages[ i ], vkCtx.compositionAllocations[ i ] );
			vkCtx.compositionImages[ i ] = VK_NULL_HANDLE;
			vkCtx.compositionAllocations[ i ] = NULL;
		}
		if ( vkCtx.hdrProbeViews[ i ] != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkCtx.hdrProbeViews[ i ], NULL );
			vkCtx.hdrProbeViews[ i ] = VK_NULL_HANDLE;
		}
		if ( vkCtx.hdrProbeImages[ i ] != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkCtx.hdrProbeImages[ i ], vkCtx.hdrProbeAllocations[ i ] );
			vkCtx.hdrProbeImages[ i ] = VK_NULL_HANDLE;
			vkCtx.hdrProbeAllocations[ i ] = NULL;
		}
	}
	vkCtx.hdrOutput = false;
	for ( uint32_t i = 0; i < vkCtx.swapchainImageCount; i++ ) {
		if ( vkCtx.swapchainViews[ i ] != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkCtx.swapchainViews[ i ], NULL );
			vkCtx.swapchainViews[ i ] = VK_NULL_HANDLE;
		}
		if ( vkCtx.renderFinishedSemaphores[ i ] != VK_NULL_HANDLE ) {
			vkDestroySemaphore( vkCtx.device, vkCtx.renderFinishedSemaphores[ i ], NULL );
			vkCtx.renderFinishedSemaphores[ i ] = VK_NULL_HANDLE;
		}
	}
	if ( vkCtx.swapchain != VK_NULL_HANDLE ) {
		vkDestroySwapchainKHR( vkCtx.device, vkCtx.swapchain, NULL );
		vkCtx.swapchain = VK_NULL_HANDLE;
	}
	vkCtx.swapchainImageCount = 0;
	vkCtx.swapchainTransferSrc = false;
	vkCtx.swapchainTransferDst = false;
	vkCtx.suboptimalUnchangedCheckMs = 0;

	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		if ( vkCtx.depthViews[ i ] != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, vkCtx.depthViews[ i ], NULL );
			vkCtx.depthViews[ i ] = VK_NULL_HANDLE;
		}
		if ( vkCtx.depthImages[ i ] != VK_NULL_HANDLE ) {
			vmaDestroyImage( vkCtx.allocator, vkCtx.depthImages[ i ], vkCtx.depthAllocations[ i ] );
			vkCtx.depthImages[ i ] = VK_NULL_HANDLE;
			vkCtx.depthAllocations[ i ] = NULL;
		}
	}
}

/*
====================
VK_Device_CreateDepthImages

Per-frame-slot depth/stencil attachments sized to the swapchain. Stencil is
carried now so the Phase G stencil-shadow work needs no format churn.
====================
*/
static bool VK_Device_CreateDepthImages( void ) {
	// The format and its copy support are probed together, once per device
	// (VK_Device_Init clears both); swapchain recreation keeps them.
	if ( vkCtx.depthFormat == VK_FORMAT_UNDEFINED ) {
		vkCtx.depthTransferSrc = false;
		const VkFormat candidates[ 2 ] = { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT };
		for ( int i = 0; i < 2; i++ ) {
			VkFormatProperties props;
			vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, candidates[ i ], &props );
			if ( ( props.optimalTilingFeatures & ( VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT ) )
					== ( VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT ) ) {
				vkCtx.depthFormat = candidates[ i ];
				vkCtx.depthTransferSrc = true;
				break;
			}
		}
		if ( vkCtx.depthFormat == VK_FORMAT_UNDEFINED ) {
			for ( int i = 0; i < 2; i++ ) {
				VkFormatProperties props;
				vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, candidates[ i ], &props );
				if ( props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ) {
					vkCtx.depthFormat = candidates[ i ];
					vkCtx.depthTransferSrc = ( props.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT ) != 0;
					break;
				}
			}
		}
		if ( vkCtx.depthFormat == VK_FORMAT_UNDEFINED ) {
			common->Warning( "Vulkan: no depth/stencil attachment format available" );
			return false;
		}
	}

	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VkImageCreateInfo ici;
		memset( &ici, 0, sizeof( ici ) );
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = vkCtx.depthFormat;
		ici.extent.width = vkCtx.swapchainExtent.width;
		ici.extent.height = vkCtx.swapchainExtent.height;
		ici.extent.depth = 1;
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
			| ( vkCtx.depthTransferSrc ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0 );

		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO;

		if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &vkCtx.depthImages[ i ],
				&vkCtx.depthAllocations[ i ], NULL ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: depth image creation failed (%ux%u)",
					vkCtx.swapchainExtent.width, vkCtx.swapchainExtent.height );
			return false;
		}

		VkImageViewCreateInfo ivci;
		memset( &ivci, 0, sizeof( ivci ) );
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = vkCtx.depthImages[ i ];
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = vkCtx.depthFormat;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkCtx.depthViews[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: depth image view creation failed" );
			return false;
		}
		if ( vkCtx.debugUtilsEnabled ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)vkCtx.depthImages[ i ], va( "vk.depthImage[%d]", i ) );
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)vkCtx.depthViews[ i ], va( "vk.depthView[%d]", i ) );
		}
	}
	return true;
}

/*
====================
VK_Device_CreateOffscreenImages

A hidden window's per-frame-slot color images (vkDeviceContext_t::
offscreenFrames), standing in for swapchain images with the same format,
extent and usage. One per slot, like the depth images, so a frame never writes
an image the previous frame may still be rendering.
====================
*/
static bool VK_Device_CreateOffscreenImages( void ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VkImageCreateInfo ici;
		memset( &ici, 0, sizeof( ici ) );
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = vkCtx.swapchainFormat;
		ici.extent.width = vkCtx.swapchainExtent.width;
		ici.extent.height = vkCtx.swapchainExtent.height;
		ici.extent.depth = 1;
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO;

		if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &vkCtx.offscreenImages[ i ],
				&vkCtx.offscreenAllocations[ i ], NULL ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: hidden-window frame image creation failed (%ux%u)",
					vkCtx.swapchainExtent.width, vkCtx.swapchainExtent.height );
			return false;
		}

		VkImageViewCreateInfo ivci;
		memset( &ivci, 0, sizeof( ivci ) );
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = vkCtx.offscreenImages[ i ];
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = vkCtx.swapchainFormat;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkCtx.offscreenViews[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: hidden-window frame image view creation failed" );
			return false;
		}
		if ( vkCtx.debugUtilsEnabled ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)vkCtx.offscreenImages[ i ], va( "vk.offscreenImage[%d]", i ) );
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)vkCtx.offscreenViews[ i ], va( "vk.offscreenView[%d]", i ) );
		}
	}
	return true;
}

/*
===============================================================================

	HDR display output (VK-08)

	The frame is composed exactly as for an SDR swapchain: display-referred
	values in the SDR format, HUD and menus included. With HDR output the
	composition lands in a per-slot image instead of the swapchain image, and
	the executor's output pass (VK_HDROutput_Encode, vk_GuiExecutor.cpp) writes
	the presented image from it: SDR white at the paper-white level, tone-mapped
	scene highlights above it, encoded as HDR10 or scRGB. Nothing upstream of
	that pass changes, so r_hdrOutput 0 presents the unchanged SDR path and
	captures, which read the composition, are the SDR presentation.

===============================================================================
*/

static const float VK_HDR_DEFAULT_PAPER_WHITE_NITS = 200.0f;
static const float VK_HDR_DEFAULT_PEAK_NITS = 1000.0f;

// The surface listed an HDR format and the device could not provide the
// swapchain or its composition images. The request then presents SDR, with
// this reason, until it changes; vkHDRRetrySDR asks VK_Device_CreateSwapchain
// for the one immediate SDR attempt that keeps a start or a frame from failing.
static const char *vkHDRRefused = NULL;
static bool vkHDRRetrySDR = false;
// Diagnostic, off during normal rendering: 1 fails the composition images of an
// HDR swapchain, the way an allocation failure would.
static idCVar r_vkHDROutputFailure( "r_vkHDROutputFailure", "0", CVAR_RENDERER | CVAR_INTEGER,
	"fault injection for HDR output: 1 = the composition images of an HDR swapchain cannot be created, so output falls back to SDR", 0, 1 );

static bool VK_Device_QueryDisplayHDR( renderDisplayHDRState_t &state ) {
	memset( &state, 0, sizeof( state ) );
	return vkWindowServices != NULL && vkWindowServices->QueryDisplayHDRState != NULL
		&& vkWindowServices->QueryDisplayHDRState( &state );
}

// One image per frame slot in the given format, for the composition (the SDR
// format, sampled by the output pass) or the hidden window's stand-in for the
// presented image.
static bool VK_Device_CreateOutputImages( VkFormat format, VkImage *images, VkImageView *views,
		VmaAllocation *allocations ) {
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VkImageCreateInfo ici;
		memset( &ici, 0, sizeof( ici ) );
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = format;
		ici.extent.width = vkCtx.swapchainExtent.width;
		ici.extent.height = vkCtx.swapchainExtent.height;
		ici.extent.depth = 1;
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
			| VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

		VmaAllocationCreateInfo vaci;
		memset( &vaci, 0, sizeof( vaci ) );
		vaci.usage = VMA_MEMORY_USAGE_AUTO;
		if ( vmaCreateImage( vkCtx.allocator, &ici, &vaci, &images[ i ], &allocations[ i ], NULL ) != VK_SUCCESS ) {
			return false;
		}

		VkImageViewCreateInfo ivci;
		memset( &ivci, 0, sizeof( ivci ) );
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = images[ i ];
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = format;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &views[ i ] ) != VK_SUCCESS ) {
			return false;
		}
		if ( vkCtx.debugUtilsEnabled ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)images[ i ], va( "vk.hdrOutputImage[%d]", i ) );
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)views[ i ], va( "vk.hdrOutputView[%d]", i ) );
		}
	}
	return true;
}

/*
====================
VK_Device_SelectHDROutput

Decides what the next swapchain presents and records why. False keeps the SDR
swapchain: the request is off, the surface lists no HDR colour space, the
display is not in HDR mode (automatic), or VR owns the device, whose headset
and mirror are SDR.
====================
*/
static bool VK_Device_SelectHDROutput( VkSurfaceFormatKHR &present, bool offscreenFrames ) {
	if ( vkCtx.hdrRequest != r_hdrOutput.GetInteger() || vkCtx.hdrFormatRequest != r_hdrOutputFormat.GetInteger() ) {
		// a changed request is tried afresh
		vkHDRRefused = NULL;
	}
	vkCtx.hdrRequest = r_hdrOutput.GetInteger();
	vkCtx.hdrFormatRequest = r_hdrOutputFormat.GetInteger();
	vkCtx.hdrSurfaceHDR10 = vkCtx.hdrSurfaceScRGB = false;
	vkCtx.hdrStandIn = false;
	renderDisplayHDRState_t display;
	const bool displayKnown = VK_Device_QueryDisplayHDR( display );
	vkCtx.hdrDisplayGeneration = display.generation;
	vkCtx.hdrDisplayOn = displayKnown && display.hdrEnabled;
	vkCtx.hdrDisplayWhiteNits = vkCtx.hdrDisplayOn ? display.sdrWhiteLevel * 80.0f : 0.0f;
	vkCtx.hdrDisplayPeakNits = vkCtx.hdrDisplayOn && display.hdrHeadroom > 1.0f
		? display.sdrWhiteLevel * 80.0f * display.hdrHeadroom : 0.0f;

	if ( vkCtx.instanceFromVR || vkCtx.deviceFromVR ) {
		vkCtx.hdrReason = "VR presents SDR";
		return false;
	}
	if ( !vkCtx.swapchainColorspace && !( vkCtx.hdrRequest == 2 && offscreenFrames ) ) {
		vkCtx.hdrReason = "no VK_EXT_swapchain_colorspace";
		return false;
	}
	// The complete list: an HDR format beyond a fixed array must not read as absent.
	uint32_t count = 0;
	idList<VkSurfaceFormatKHR> formats;
	VkResult result = VK_INCOMPLETE;
	for ( int attempt = 0; attempt < 4 && result == VK_INCOMPLETE; attempt++ ) {
		result = vkGetPhysicalDeviceSurfaceFormatsKHR( vkCtx.physicalDevice, vkCtx.surface, &count, NULL );
		if ( result != VK_SUCCESS || count == 0 ) { break; }
		formats.SetNum( (int)count );
		result = vkGetPhysicalDeviceSurfaceFormatsKHR( vkCtx.physicalDevice, vkCtx.surface, &count, formats.Ptr() );
	}
	if ( result != VK_SUCCESS ) {
		vkCtx.hdrReason = "surface formats unavailable";
		return false;
	}
	VkSurfaceFormatKHR hdr10 = {}, scRGB = {};
	for ( int i = 0; i < (int)count; i++ ) {
		const VkSurfaceFormatKHR &format = formats[ i ];
		if ( format.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT && !vkCtx.hdrSurfaceHDR10
				&& ( format.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32
					|| format.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ) ) {
			hdr10 = format;
			vkCtx.hdrSurfaceHDR10 = true;
		}
		if ( format.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && !vkCtx.hdrSurfaceScRGB
				&& format.format == VK_FORMAT_R16G16B16A16_SFLOAT ) {
			scRGB = format;
			vkCtx.hdrSurfaceScRGB = true;
		}
	}
	if ( vkCtx.hdrRequest == 0 ) {
		vkCtx.hdrReason = "off (r_hdrOutput 0)";
		return false;
	}
	// this request was already refused by the device: SDR until it changes
	if ( vkHDRRefused != NULL ) {
		vkCtx.hdrReason = vkHDRRefused;
		return false;
	}
	const bool wantHDR10 = vkCtx.hdrFormatRequest != 2 && vkCtx.hdrSurfaceHDR10;
	const bool wantScRGB = vkCtx.hdrFormatRequest != 1 && vkCtx.hdrSurfaceScRGB;
	if ( !wantHDR10 && !wantScRGB ) {
		if ( vkCtx.hdrRequest == 2 && offscreenFrames ) {
			// Nothing of a hidden window is presented: encode for the requested
			// format into the stand-in images and leave the swapchain SDR.
			if ( vkCtx.hdrFormatRequest == 2 ) {
				present.format = VK_FORMAT_R16G16B16A16_SFLOAT;
				present.colorSpace = VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
			} else {
				present.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
				present.colorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT;
			}
			vkCtx.hdrStandIn = true;
			vkCtx.hdrReason = "active (hidden-window stand-in: the surface offers no such colour space)";
			return true;
		}
		vkCtx.hdrReason = !vkCtx.hdrSurfaceHDR10 && !vkCtx.hdrSurfaceScRGB
			? "the surface offers no HDR colour space"
			: "the surface does not offer the requested encoding (r_hdrOutputFormat)";
		return false;
	}
	if ( vkCtx.hdrRequest == 1 && !vkCtx.hdrDisplayOn ) {
		vkCtx.hdrReason = displayKnown ? "the display is not in HDR mode" : "the display's HDR state is unknown";
		return false;
	}
	present = wantHDR10 ? hdr10 : scRGB;
	vkCtx.hdrReason = "active";
	return true;
}

bool VK_Device_HDROutputChanged( void ) {
	if ( !vkCtx.initialized || vkCtx.swapchain == VK_NULL_HANDLE ) {
		return false;
	}
	if ( r_hdrOutput.GetInteger() != vkCtx.hdrRequest || r_hdrOutputFormat.GetInteger() != vkCtx.hdrFormatRequest ) {
		return true;
	}
	// A display change matters to a request that follows the display and to the
	// levels read from it; the next swapchain reads both again.
	renderDisplayHDRState_t display;
	if ( !VK_Device_QueryDisplayHDR( display ) || display.generation == vkCtx.hdrDisplayGeneration ) {
		return false;
	}
	if ( vkCtx.hdrRequest == 0 && !vkCtx.hdrOutput ) {
		// SDR output stays SDR regardless of display HDR toggles or monitor moves;
		// refresh the cached display state in place without recreating the swapchain.
		vkCtx.hdrDisplayGeneration = display.generation;
		vkCtx.hdrDisplayOn = display.hdrEnabled;
		vkCtx.hdrDisplayWhiteNits = vkCtx.hdrDisplayOn ? display.sdrWhiteLevel * 80.0f : 0.0f;
		vkCtx.hdrDisplayPeakNits = vkCtx.hdrDisplayOn && display.hdrHeadroom > 1.0f
			? display.sdrWhiteLevel * 80.0f * display.hdrHeadroom : 0.0f;
		return false;
	}
	return true;
}

void VK_Device_HDROutputLevels( float &paperWhiteNits, float &peakNits ) {
	const float paperSetting = r_hdrOutputPaperWhite.GetFloat();
	const float peakSetting = r_hdrOutputPeak.GetFloat();
	paperWhiteNits = paperSetting > 0.0f ? paperSetting
		: vkCtx.hdrDisplayWhiteNits > 0.0f ? vkCtx.hdrDisplayWhiteNits : VK_HDR_DEFAULT_PAPER_WHITE_NITS;
	paperWhiteNits = idMath::ClampFloat( 40.0f, 1000.0f, paperWhiteNits );
	peakNits = peakSetting > 0.0f ? peakSetting
		: vkCtx.hdrDisplayPeakNits > 0.0f ? vkCtx.hdrDisplayPeakNits : VK_HDR_DEFAULT_PEAK_NITS;
	// A peak below SDR white leaves no range above it; the output is then SDR
	// white at the display's peak.
	peakNits = idMath::ClampFloat( paperWhiteNits, 10000.0f, peakNits );
}

static const char *VK_Device_HDREncodingName( void ) {
	if ( !vkCtx.hdrOutput ) { return "SDR"; }
	return vkCtx.presentColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? "HDR10" : "scRGB";
}

void VK_Device_UpdateHDRMetadata( void ) {
	if ( !vkCtx.hdrOutput || vkCtx.hdrStandIn || !vkCtx.hdrMetadata || vkSetHdrMetadataEXT == NULL
			|| vkCtx.swapchain == VK_NULL_HANDLE ) {
		return;
	}
	float paperWhite, peak;
	VK_Device_HDROutputLevels( paperWhite, peak );
	if ( idMath::Fabs( peak - vkCtx.hdrMetadataPeakNits ) < 0.5f
			&& idMath::Fabs( paperWhite - vkCtx.hdrMetadataPaperWhiteNits ) < 0.5f ) {
		return;
	}
	// Rec. 2020 primaries and D65 for HDR10, Rec. 709 for scRGB; the levels
	// are what the output pass never exceeds.
	const bool hdr10 = vkCtx.presentColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT;
	VkHdrMetadataEXT metadata;
	memset( &metadata, 0, sizeof( metadata ) );
	metadata.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
	metadata.displayPrimaryRed.x = hdr10 ? 0.708f : 0.640f;
	metadata.displayPrimaryRed.y = hdr10 ? 0.292f : 0.330f;
	metadata.displayPrimaryGreen.x = hdr10 ? 0.170f : 0.300f;
	metadata.displayPrimaryGreen.y = hdr10 ? 0.797f : 0.600f;
	metadata.displayPrimaryBlue.x = hdr10 ? 0.131f : 0.150f;
	metadata.displayPrimaryBlue.y = hdr10 ? 0.046f : 0.060f;
	metadata.whitePoint.x = 0.3127f;
	metadata.whitePoint.y = 0.3290f;
	metadata.maxLuminance = peak;
	metadata.minLuminance = 0.0f;
	metadata.maxContentLightLevel = peak;
	metadata.maxFrameAverageLightLevel = paperWhite;
	vkSetHdrMetadataEXT( vkCtx.device, 1, &vkCtx.swapchain, &metadata );
	vkCtx.hdrMetadataPeakNits = peak;
	vkCtx.hdrMetadataPaperWhiteNits = paperWhite;
}

void VK_Device_PrintHDROutputInfo( void ) {
	float paperWhite, peak;
	VK_Device_HDROutputLevels( paperWhite, peak );
	common->Printf( "Vulkan HDR output: requested=%d active=%d encoding=%s reason=%s format=%d colorSpace=%d surfaceHDR10=%d surfaceScRGB=%d displayHDR=%d standIn=%d\n",
		r_hdrOutput.GetInteger(), vkCtx.hdrOutput ? 1 : 0, VK_Device_HDREncodingName(),
		vkCtx.hdrReason != NULL ? vkCtx.hdrReason : "no swapchain",
		(int)vkCtx.presentFormat, (int)vkCtx.presentColorSpace,
		vkCtx.hdrSurfaceHDR10 ? 1 : 0, vkCtx.hdrSurfaceScRGB ? 1 : 0, vkCtx.hdrDisplayOn ? 1 : 0,
		vkCtx.hdrStandIn ? 1 : 0 );
	common->Printf( "Vulkan HDR output levels: paperWhite=%.0f nits (%s) peak=%.0f nits (%s) displayWhite=%.0f displayPeak=%.0f metadata=%d\n",
		paperWhite, r_hdrOutputPaperWhite.GetFloat() > 0.0f ? "setting" : vkCtx.hdrDisplayWhiteNits > 0.0f ? "display" : "default",
		peak, r_hdrOutputPeak.GetFloat() > 0.0f ? "setting" : vkCtx.hdrDisplayPeakNits > 0.0f ? "display" : "default",
		vkCtx.hdrDisplayWhiteNits, vkCtx.hdrDisplayPeakNits, vkCtx.hdrMetadata ? 1 : 0 );
}

// The window's visibility comes from the request that placed it: a strict
// restart's own request, otherwise r_hiddenWindow, which window creation and
// every vid_restart hand to the window services. The window itself is
// created hidden and only shown afterwards, so its flags cannot tell.
static bool VK_Device_WindowHidden( void ) {
	if ( R_IsRecoverableRendererRestart() ) {
		const auto *request = R_GetRecoverableWindowRequest();
		if ( request != NULL ) return request->parms.hiddenWindow;
	}
	return r_hiddenWindow.GetBool();
}

/*
====================
VK_Device_CreateSwapchain
====================
*/
static bool VK_Device_SelectPresentMode( int requestedInterval, bool strict, VkPresentModeKHR &selected ) {
	VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
	if ( requestedInterval == 0 || requestedInterval == -1 ) {
		// The complete list, never a truncated or partial one: a mode beyond a
		// fixed array must not read as unsupported.
		uint32_t modes = 0;
		const VkResult modeResult = VK_QuerySurfacePresentModes( vkGetPhysicalDeviceSurfacePresentModesKHR,
				vkCtx.physicalDevice, vkCtx.surface, modes );
		if ( modeResult != VK_SUCCESS ) { R_DisplayPresentationFailed( RDP_RECREATE_FAILED, (int32_t)modeResult ); return false; }
		const auto supported = [modes]( VkPresentModeKHR mode ) { return ( modes & ( 1u << (uint32_t)mode ) ) != 0; };
		if ( requestedInterval == -1 ) {
			if ( supported( VK_PRESENT_MODE_FIFO_RELAXED_KHR ) ) presentMode = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
		} else if ( supported( VK_PRESENT_MODE_IMMEDIATE_KHR ) ) {
			presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
		} else if ( supported( VK_PRESENT_MODE_MAILBOX_KHR ) ) {
			presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
		}
	}
	if ( strict && requestedInterval != 1 && presentMode == VK_PRESENT_MODE_FIFO_KHR ) {
		common->Warning( "Vulkan: requested swap interval %d has no supported present mode", requestedInterval );
		return false;
	}
	selected = presentMode;
	return true;
}

static bool VK_Device_CreateSwapchainOnce( void );

// An HDR swapchain the device refuses must not cost the frame, or the start:
// the same call then creates the SDR swapchain.
static bool VK_Device_CreateSwapchain( void ) {
	vkHDRRetrySDR = false;
	if ( VK_Device_CreateSwapchainOnce() ) {
		return true;
	}
	if ( !vkHDRRetrySDR ) {
		return false;
	}
	vkHDRRetrySDR = false;
	common->Warning( "Vulkan: HDR output is unavailable (%s); presenting SDR", vkHDRRefused );
	return VK_Device_CreateSwapchainOnce();
}

static bool VK_Device_CreateSwapchainOnce( void ) {
	VkSurfaceCapabilitiesKHR caps;
	const VkResult capsResult = vkGetPhysicalDeviceSurfaceCapabilitiesKHR( vkCtx.physicalDevice, vkCtx.surface, &caps );
	if ( capsResult != VK_SUCCESS ) {
		common->Warning( "Vulkan: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (%d)", (int)capsResult );
		if ( capsResult == VK_ERROR_SURFACE_LOST_KHR ) {
			vkCtx.surfaceLost = true;
		}
		return false;
	}

	// The legacy renderer already produces display-coded SDR values.  Use a
	// non-sRGB UNORM attachment with the standard nonlinear presentation colour
	// space so attachment writes do not encode those values a second time.
	VkSurfaceFormatKHR chosen = {};
	const VkResult formatResult = VK_SelectSurfaceFormat( vkGetPhysicalDeviceSurfaceFormatsKHR,
			vkCtx.physicalDevice, vkCtx.surface, chosen );
	if ( formatResult != VK_SUCCESS ) {
		if ( formatResult == VK_ERROR_FORMAT_NOT_SUPPORTED ) {
			common->Warning( "Vulkan: surface has no compatible legacy SDR UNORM + SRGB_NONLINEAR format" );
		} else {
			common->Warning( "Vulkan: surface-format enumeration failed (%d)", (int)formatResult );
		}
		return false;
	}
	// What is presented: the SDR format above, or an HDR format the output pass
	// encodes into while frames keep composing in the SDR format.
	// A hidden window's frames never reach the presentation engine
	// (vkDeviceContext_t::offscreenFrames).
	const bool offscreenFrames = VK_Device_WindowHidden() && !r_vkHiddenWindowPresent.GetBool();
	VkSurfaceFormatKHR present = chosen;
	const bool hdrOutput = VK_Device_SelectHDROutput( present, offscreenFrames );
	// what the swapchain itself is created with
	const VkSurfaceFormatKHR surfaceFormat = vkCtx.hdrStandIn ? chosen : present;

	// Keep the applied typed interval across resize/out-of-date recreation.
	// Legacy configuration resumes only when its source CVar value changes.
	const auto* strictRequest = R_GetRecoverableWindowRequest();
	if ( R_IsRecoverableRendererRestart() && ( strictRequest == NULL || strictRequest->swapInterval < -1 || strictRequest->swapInterval > 1 ) ) return false;
	const int requestedInterval = VK_Device_RequestedSwapInterval();
	const bool strict = R_IsRecoverableRendererRestart() || vkCtx.strictSwapInterval;
	VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
	if ( !VK_Device_SelectPresentMode( requestedInterval, strict, presentMode ) ) {
		// An explicit device request reports its unsupported interval. A typed
		// interval that a later display or surface change can no longer
		// provide must not stop every frame: present with FIFO, which every
		// surface supports. The request keeps ownership, so a later recreation
		// that finds its mode again resumes it.
		if ( R_IsRecoverableRendererRestart() || !vkCtx.strictSwapInterval ) return false;
		common->Warning( "Vulkan: swap interval %d is not available on this surface; presenting with vertical sync until it is", requestedInterval );
		presentMode = VK_PRESENT_MODE_FIFO_KHR;
	}

	VkExtent2D extent = caps.currentExtent;
	vkCtx.surfaceExtentWindowDriven = extent.width == 0xFFFFFFFFu;
	if ( extent.width == 0xFFFFFFFFu ) {
		// surface size is window-driven; poll the engine window
		renderModuleWindowInfo_t info;
		memset( &info, 0, sizeof( info ) );
		if ( vkWindowServices != NULL && vkWindowServices->RefreshNativeWindowHandles != NULL ) {
			vkWindowServices->RefreshNativeWindowHandles( &info );
		}
		extent.width = info.pixelWidth > 0 ? (uint32_t)info.pixelWidth : 640u;
		extent.height = info.pixelHeight > 0 ? (uint32_t)info.pixelHeight : 480u;
	}
	if ( extent.width < caps.minImageExtent.width ) {
		extent.width = caps.minImageExtent.width;
	}
	if ( extent.height < caps.minImageExtent.height ) {
		extent.height = caps.minImageExtent.height;
	}
	if ( caps.maxImageExtent.width > 0 && extent.width > caps.maxImageExtent.width ) {
		extent.width = caps.maxImageExtent.width;
	}
	if ( caps.maxImageExtent.height > 0 && extent.height > caps.maxImageExtent.height ) {
		extent.height = caps.maxImageExtent.height;
	}
	if ( extent.width == 0 || extent.height == 0 ) {
		// minimized window; keep the old swapchain until a real size shows up
		vkCtx.surfaceExtentZero = true;
		return false;
	}
	vkCtx.surfaceExtentZero = false;

	uint32_t imageCount = caps.minImageCount + 1;
	if ( caps.maxImageCount > 0 && imageCount > caps.maxImageCount ) {
		imageCount = caps.maxImageCount;
	}
	if ( imageCount > VK_MAX_SWAPCHAIN_IMAGES ) {
		imageCount = VK_MAX_SWAPCHAIN_IMAGES;
	}

	VkSwapchainCreateInfoKHR sci;
	memset( &sci, 0, sizeof( sci ) );
	sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	sci.surface = vkCtx.surface;
	sci.minImageCount = imageCount;
	sci.imageFormat = surfaceFormat.format;
	sci.imageColorSpace = surfaceFormat.colorSpace;
	sci.imageExtent = extent;
	sci.imageArrayLayers = 1;
	sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	const bool transferDstSupported = ( caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) != 0;
	if ( transferDstSupported ) {
		sci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	}
	const bool transferSrcSupported = ( caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT ) != 0;
	if ( transferSrcSupported ) {
		sci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	}
	sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	sci.preTransform = caps.currentTransform;
	// Wayland and embedded compositors may not advertise OPAQUE; pick the first
	// supported mode in preference order to satisfy VUID-VkSwapchainCreateInfoKHR-compositeAlpha-01280.
	VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	static const VkCompositeAlphaFlagBitsKHR compositeAlphaOrder[] = {
		VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
		VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
		VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
		VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR
	};
	for ( VkCompositeAlphaFlagBitsKHR candidate : compositeAlphaOrder ) {
		if ( ( caps.supportedCompositeAlpha & candidate ) != 0 ) {
			compositeAlpha = candidate;
			break;
		}
	}
	sci.compositeAlpha = compositeAlpha;
	sci.presentMode = presentMode;
	sci.clipped = VK_TRUE;
	sci.oldSwapchain = vkCtx.swapchain;
#if defined( VK_USE_PLATFORM_WIN32_KHR )
	// Exclusive Fullscreen leaves the choice to the driver as before; every
	// other mode, a window that merely covers the display included, refuses
	// exclusive control so switching away stays instant. Read from the window
	// itself: the swapchain is rebuilt after every window-mode change.
	VkSurfaceFullScreenExclusiveInfoEXT fullScreenExclusive;
	memset( &fullScreenExclusive, 0, sizeof( fullScreenExclusive ) );
	if ( vkCtx.fullScreenExclusiveControl ) {
		renderWindowState_t windowState;
		memset( &windowState, 0, sizeof( windowState ) );
		const bool exclusiveWindow = vkWindowServices != NULL && vkWindowServices->QueryWindowState != NULL
				&& vkWindowServices->QueryWindowState( &windowState )
				&& windowState.fullscreen && !windowState.fullscreenDesktop;
		fullScreenExclusive.sType = VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT;
		fullScreenExclusive.fullScreenExclusive = exclusiveWindow
				? VK_FULL_SCREEN_EXCLUSIVE_DEFAULT_EXT : VK_FULL_SCREEN_EXCLUSIVE_DISALLOWED_EXT;
		sci.pNext = &fullScreenExclusive;
	}
#endif

	VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
	// creating with oldSwapchain retires it: the present-timing waiter lets go first
	VK_PresentTiming_Quiesce();
	const VkResult res = vkCreateSwapchainKHR( vkCtx.device, &sci, NULL, &newSwapchain );
	if ( res != VK_SUCCESS ) {
		common->Warning( "Vulkan: vkCreateSwapchainKHR failed (%d)", (int)res );
		R_DisplayPresentationFailed( RDP_RECREATE_FAILED, (int32_t)res );
		// The old swapchain is retired even when the create fails, so it can
		// neither present nor be passed as oldSwapchain again. Callers only get
		// here with an idle device and no open frame; the next frame rebuilds.
		VK_Device_DestroySwapchainObjects();
		if ( res == VK_ERROR_SURFACE_LOST_KHR ) {
			vkCtx.surfaceLost = true;
		} else if ( hdrOutput && !vkCtx.hdrStandIn && res != VK_ERROR_DEVICE_LOST ) {
			vkHDRRefused = "the driver refused the HDR swapchain";
			vkHDRRetrySDR = true;
		}
		return false;
	}

	// the old swapchain (if any) is retired by the create; destroy our
	// per-image objects and the old handle
	VK_Device_DestroySwapchainObjects();
	vkCtx.swapchain = newSwapchain;
	vkCtx.swapchainFormat = chosen.format;
	vkCtx.presentFormat = present.format;
	vkCtx.presentColorSpace = present.colorSpace;
	vkCtx.hdrMetadataPeakNits = 0.0f;
	vkCtx.hdrMetadataPaperWhiteNits = 0.0f;
	vkCtx.swapchainExtent = extent;
	VK_PresentTiming_Resume( newSwapchain );
	vkCtx.presentMode = presentMode;
	vkCtx.swapchainTransferSrc = transferSrcSupported;
	vkCtx.swapchainTransferDst = transferDstSupported;
	vkCtx.suboptimalUnchangedCheckMs = 0;

	uint32_t count = 0;
	if ( vkGetSwapchainImagesKHR( vkCtx.device, vkCtx.swapchain, &count, NULL ) != VK_SUCCESS || count == 0 ) {
		common->Warning( "Vulkan: swapchain image count query failed" );
		VK_Device_DestroySwapchainObjects();
		return false;
	}
	if ( count > VK_MAX_SWAPCHAIN_IMAGES ) {
		// swapchainImages/Views/renderFinishedSemaphores are fixed arrays indexed
		// by the image index vkAcquireNextImageKHR returns, which can be any value
		// below the actual image count. An implementation that creates more than
		// requested would index them out of bounds, so fail closed rather than
		// clamp the count while the driver still owns more images.
		common->Warning( "Vulkan: swapchain created %u images, exceeding the supported maximum of %u", count,
				VK_MAX_SWAPCHAIN_IMAGES );
		VK_Device_DestroySwapchainObjects();
		return false;
	}
	if ( vkGetSwapchainImagesKHR( vkCtx.device, vkCtx.swapchain, &count, vkCtx.swapchainImages ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: swapchain image retrieval failed" );
		VK_Device_DestroySwapchainObjects();
		return false;
	}
	vkCtx.swapchainImageCount = count;
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_SWAPCHAIN_KHR, (uint64_t)vkCtx.swapchain, "vk.swapchain" );

	for ( uint32_t i = 0; i < count; i++ ) {
		VkImageViewCreateInfo ivci;
		memset( &ivci, 0, sizeof( ivci ) );
		ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ivci.image = vkCtx.swapchainImages[ i ];
		ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ivci.format = surfaceFormat.format;
		ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		ivci.subresourceRange.levelCount = 1;
		ivci.subresourceRange.layerCount = 1;
		if ( vkCreateImageView( vkCtx.device, &ivci, NULL, &vkCtx.swapchainViews[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: swapchain image view creation failed" );
			// no half-built swapchain may survive: the frame path uses the
			// per-image objects and depth images unconditionally
			VK_Device_DestroySwapchainObjects();
			return false;
		}

		VkSemaphoreCreateInfo semci;
		memset( &semci, 0, sizeof( semci ) );
		semci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
		if ( vkCreateSemaphore( vkCtx.device, &semci, NULL, &vkCtx.renderFinishedSemaphores[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: render-finished semaphore creation failed" );
			VK_Device_DestroySwapchainObjects();
			return false;
		}
		if ( vkCtx.debugUtilsEnabled ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE, (uint64_t)vkCtx.swapchainImages[ i ], va( "vk.swapchainImage[%u]", i ) );
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_IMAGE_VIEW, (uint64_t)vkCtx.swapchainViews[ i ], va( "vk.swapchainView[%u]", i ) );
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_SEMAPHORE, (uint64_t)vkCtx.renderFinishedSemaphores[ i ], va( "vk.renderFinishedSem[%u]", i ) );
		}
	}

	if ( !VK_Device_CreateDepthImages() ) {
		VK_Device_DestroySwapchainObjects();
		return false;
	}
	// with HDR output the composition images take the offscreen images' place
	if ( offscreenFrames && !hdrOutput && !VK_Device_CreateOffscreenImages() ) {
		VK_Device_DestroySwapchainObjects();
		return false;
	}
	vkCtx.offscreenFrames = offscreenFrames;
	if ( hdrOutput ) {
		// Without these nothing can compose for the HDR swapchain: the creation
		// fails, and is tried again at once for SDR.
		if ( r_vkHDROutputFailure.GetInteger() == 1
				|| !VK_Device_CreateOutputImages( vkCtx.swapchainFormat, vkCtx.compositionImages,
					vkCtx.compositionViews, vkCtx.compositionAllocations )
				|| ( offscreenFrames && !VK_Device_CreateOutputImages( vkCtx.presentFormat, vkCtx.hdrProbeImages,
					vkCtx.hdrProbeViews, vkCtx.hdrProbeAllocations ) ) ) {
			common->Warning( "Vulkan: HDR output composition images could not be created (%ux%u)",
					extent.width, extent.height );
			VK_Device_DestroySwapchainObjects();
			vkHDRRefused = "the composition images could not be created";
			vkHDRRetrySDR = true;
			return false;
		}
		vkCtx.compositionGeneration++;
		vkCtx.hdrOutput = true;
		VK_Device_UpdateHDRMetadata();
	}

	common->Printf( "Vulkan: created swapchain %ux%u format=%d colorSpace=%d images=%u presentMode=%d\n",
			extent.width, extent.height, (int)surfaceFormat.format, (int)surfaceFormat.colorSpace,
			count, (int)presentMode );
	{
		float paperWhite, peak;
		VK_Device_HDROutputLevels( paperWhite, peak );
		if ( hdrOutput ) {
			common->Printf( "Vulkan: HDR output %s, SDR white %.0f nits, peak %.0f nits\n",
					VK_Device_HDREncodingName(), paperWhite, peak );
		} else if ( vkCtx.hdrRequest != 0 ) {
			common->Printf( "Vulkan: HDR output requested but presenting SDR: %s\n", vkCtx.hdrReason );
		}
	}
	if ( offscreenFrames ) {
		common->Printf( "Vulkan: hidden window renders offscreen and does not present (r_vkHiddenWindowPresent 0)\n" );
	}
	if ( !vkCtx.swapchainTransferSrc ) {
		common->Warning( "Vulkan: swapchain does not support transfer-source captures; screenshots and backbuffer feedback are unavailable" );
	}
	// Acquire/present recreation after a live resize happens inside the
	// executor; the front end sizes its views from glConfig, so publish the
	// new drawable size here for every recreation path.
	glConfig.vidWidth = (int)extent.width;
	glConfig.vidHeight = (int)extent.height;
	// a VR frame restores the window's extent when it finishes: keep that current
	R_VR_PublishWindowSize( (int)extent.width, (int)extent.height );
	const int actualInterval = presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? -1 :
		presentMode == VK_PRESENT_MODE_FIFO_KHR ? 1 : 0;
	VK_Device_RecordSwapInterval( requestedInterval );
	R_DisplayPresentationParameters( 0, actualInterval, (int32_t)presentMode,
		RDP_PARAMETER_SAMPLES | RDP_PARAMETER_SWAP_INTERVAL | RDP_PARAMETER_PRESENT_MODE );
	return true;
}

/*
====================
VK_Device_CountDrawIndexed
====================
*/
void VK_Device_CountDrawIndexed( int indexCount, int vertexCount ) {
	backEnd.pc.c_drawElements++;
	backEnd.pc.c_drawIndexes += indexCount;
	backEnd.pc.c_drawVertexes += vertexCount;
}

uint32_t VK_Device_DrawIndexCount( int numIndexes ) {
	return static_cast<uint32_t>( r_singleTriangle.GetBool() && numIndexes > 3 ? 3 : numIndexes );
}

/*
====================
VK_Device_PrintMemoryInfo

gfxInfo and rendererVulkanMemoryInfo: VMA's view of every memory heap, the
usage against the driver's budget plus the live allocation count and bytes.
A long session that keeps growing allocations is leaking GPU resources.
====================
*/
void VK_Device_PrintMemoryInfo( void ) {
	if ( vkCtx.allocator == VK_NULL_HANDLE ) {
		common->Printf( "Vulkan memory: unavailable (no allocator)\n" );
		return;
	}
	const VkPhysicalDeviceMemoryProperties *properties = NULL;
	vmaGetMemoryProperties( vkCtx.allocator, &properties );
	if ( properties == NULL ) {
		return;
	}
	VmaBudget budgets[ VK_MAX_MEMORY_HEAPS ];
	memset( budgets, 0, sizeof( budgets ) );
	vmaGetHeapBudgets( vkCtx.allocator, budgets );
	const double mib = 1.0 / ( 1024.0 * 1024.0 );
	for ( uint32_t heap = 0 ; heap < properties->memoryHeapCount && heap < VK_MAX_MEMORY_HEAPS ; heap++ ) {
		const VmaBudget &budget = budgets[ heap ];
		common->Printf( "Vulkan memory: heap %u %s used=%.1f MiB budget=%.1f MiB blocks=%u (%.1f MiB) allocations=%u (%.1f MiB)\n",
			heap, ( properties->memoryHeaps[ heap ].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) != 0 ? "device-local" : "host",
			(double)budget.usage * mib, (double)budget.budget * mib,
			budget.statistics.blockCount, (double)budget.statistics.blockBytes * mib,
			budget.statistics.allocationCount, (double)budget.statistics.allocationBytes * mib );
	}
	common->Printf( "Vulkan memory: heap budgets %s\n", vkCtx.memoryBudgetEnabled
			? "from the driver (VK_EXT_memory_budget)" : "estimated as 80% of each heap" );
	extern void VK_Image_PrintTextureBudget( void );
	VK_Image_PrintTextureBudget();
	int deferredPending = 0;
	int deferredOverflow = 0;
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		deferredPending += vkCtx.numDeferredDestroys[ i ] + vkDeferredDestroyOverflow[ i ].Num();
		deferredOverflow += vkDeferredDestroyOverflow[ i ].Num();
	}
	common->Printf( "Vulkan deferred destroys: pending=%d overflow=%d peakSlot=%d flushed=%llu slotCapacity=%d\n",
			deferredPending, deferredOverflow, vkDeferredDestroyPeakSlot,
			(unsigned long long)vkDeferredDestroyFlushedTotal, VK_MAX_DEFERRED_DESTROYS );
}

/*
====================
Pipeline cache

The driver keeps its compiled pipelines in an opaque blob. Without one, every
session re-compiles every pipeline the moment its material/state combination is
first drawn, which shows up as first-encounter hitching rather than as a lower
average frame rate. The blob is a disposable generated cache under fs_savepath:
it is read from the savepath only, never from a PK4, and a blob that does not
match this device is discarded rather than handed to the driver. It is written
back at shutdown and before every level load, through a staged file and an
atomic replace. Measured 2026-10-06 (Intel Xe, airdefense1 plus a full camera
sweep): the whole session creates 33 pipelines, 49 ms in total with a slowest
creation of 11 ms from an empty cache, and 4 ms in total (slowest 0.5 ms) from
a restored one, so stock content needs no background or prewarmed compilation.
====================
*/
static const char *VK_PIPELINE_CACHE_FILE = "generated/vulkan/pipeline.cache";
static const char *VK_PIPELINE_CACHE_STAGED_FILE = "generated/vulkan/pipeline.cache.partial";
// a creation this slow is a visible hitch at any refresh rate
static const uint64 VK_PIPELINE_SLOW_CREATE_US = 4000;

// VkPipelineCacheHeaderVersionOne: 32 bytes, little-endian.
static const int VK_PIPELINE_CACHE_HEADER_BYTES = 32;

static bool VK_Device_PipelineCacheBlobMatchesDevice( const byte *blob, int blobBytes ) {
	if ( blob == NULL || blobBytes < VK_PIPELINE_CACHE_HEADER_BYTES ) {
		return false;
	}
	uint32_t headerSize = 0;
	uint32_t headerVersion = 0;
	uint32_t vendorID = 0;
	uint32_t deviceID = 0;
	memcpy( &headerSize, blob + 0, sizeof( headerSize ) );
	memcpy( &headerVersion, blob + 4, sizeof( headerVersion ) );
	memcpy( &vendorID, blob + 8, sizeof( vendorID ) );
	memcpy( &deviceID, blob + 12, sizeof( deviceID ) );
	if ( headerSize != (uint32_t)VK_PIPELINE_CACHE_HEADER_BYTES ||
			headerVersion != (uint32_t)VK_PIPELINE_CACHE_HEADER_VERSION_ONE ) {
		return false;
	}
	if ( vendorID != vkCtx.deviceProperties.vendorID ||
			deviceID != vkCtx.deviceProperties.deviceID ) {
		return false;
	}
	return memcmp( blob + 16, vkCtx.deviceProperties.pipelineCacheUUID, VK_UUID_SIZE ) == 0;
}

static bool VK_Device_CreatePipelineCache( void ) {
	VkPipelineCacheCreateInfo pcci;
	memset( &pcci, 0, sizeof( pcci ) );
	pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;

	byte *blob = NULL;
	int blobBytes = 0;
	const char *osPath = fileSystem->RelativePathToOSPath( VK_PIPELINE_CACHE_FILE, "fs_savepath" );
	idFile *file = osPath != NULL ? fileSystem->OpenExplicitFileRead( osPath ) : NULL;
	if ( file != NULL ) {
		const int length = file->Length();
		if ( length >= VK_PIPELINE_CACHE_HEADER_BYTES && length < ( 256 << 20 ) ) {
			blob = (byte *)Mem_Alloc( length );
			if ( file->Read( blob, length ) == length ) {
				blobBytes = length;
			} else {
				Mem_Free( blob );
				blob = NULL;
			}
		}
		fileSystem->CloseFile( file );
	}

	if ( blob != NULL && !VK_Device_PipelineCacheBlobMatchesDevice( blob, blobBytes ) ) {
		// a blob from another GPU or driver build: start empty rather than hand
		// the driver data the spec does not require it to reject
		common->Printf( "Vulkan: discarding pipeline cache written by a different device/driver\n" );
		Mem_Free( blob );
		blob = NULL;
		blobBytes = 0;
	}
	if ( blob != NULL ) {
		pcci.initialDataSize = (size_t)blobBytes;
		pcci.pInitialData = blob;
	}

	const VkResult res = vkCreatePipelineCache( vkCtx.device, &pcci, NULL, &vkCtx.pipelineCache );
	if ( blob != NULL ) {
		Mem_Free( blob );
	}
	if ( res != VK_SUCCESS ) {
		// not fatal: pipeline creation accepts VK_NULL_HANDLE
		vkCtx.pipelineCache = VK_NULL_HANDLE;
		common->Warning( "Vulkan: pipeline cache creation failed (%d); pipelines will not be cached",
				static_cast<int>( res ) );
		return false;
	}
	vkCtx.pipelineCacheBytes = blobBytes > 0 ? static_cast<size_t>( blobBytes ) : 0;
	common->Printf( "Vulkan: pipeline cache %s\n", blobBytes > 0 ? "restored" : "created empty" );
	return true;
}

static void VK_Device_SavePipelineCache( void ) {
	if ( vkCtx.device == VK_NULL_HANDLE || vkCtx.pipelineCache == VK_NULL_HANDLE ) {
		return;
	}
	size_t blobBytes = 0;
	if ( vkGetPipelineCacheData( vkCtx.device, vkCtx.pipelineCache, &blobBytes, NULL ) != VK_SUCCESS
			|| blobBytes < (size_t)VK_PIPELINE_CACHE_HEADER_BYTES ) {
		return;
	}
	if ( blobBytes >= static_cast<size_t>( 256 << 20 ) ) {
		return;	// the loader would refuse it anyway
	}
	byte *blob = (byte *)Mem_Alloc( (int)blobBytes );
	if ( vkGetPipelineCacheData( vkCtx.device, vkCtx.pipelineCache, &blobBytes, blob ) != VK_SUCCESS ) {
		Mem_Free( blob );
		return;
	}
	// Stage, then replace atomically: the loader only checks the header, and a
	// blob truncated by a crash mid-write would reach the driver behind a
	// valid one.
	if ( fileSystem->WriteFile( VK_PIPELINE_CACHE_STAGED_FILE, blob, (int)blobBytes, "fs_savepath" )
				== (int)blobBytes
			&& fileSystem->PromoteFile( VK_PIPELINE_CACHE_STAGED_FILE, VK_PIPELINE_CACHE_FILE,
				"fs_savepath" ) ) {
		vkCtx.pipelineCacheBytes = blobBytes;
	} else {
		fileSystem->RemoveFileChecked( VK_PIPELINE_CACHE_STAGED_FILE, "fs_savepath" );
		common->Warning( "Vulkan: could not write the pipeline cache" );
	}
	Mem_Free( blob );
}

void VK_Device_RecordPipelineCreation( uint64 microseconds ) {
	vkCtx.lastPipelineCreationMs = Sys_Milliseconds();
	vkCtx.pipelineCreationsSincePersist++;
	vkCtx.pipelineCreateMicrosecondsSincePersist += microseconds;
	vkCtx.pipelineCreateMaxMicrosecondsSincePersist =
			Max( vkCtx.pipelineCreateMaxMicrosecondsSincePersist, microseconds );
	vkCtx.pipelineCreations++;
	vkCtx.pipelineCreateMicroseconds += microseconds;
	vkCtx.pipelineCreateMaxMicroseconds = Max( vkCtx.pipelineCreateMaxMicroseconds, microseconds );
	if ( microseconds >= VK_PIPELINE_SLOW_CREATE_US ) {
		vkCtx.pipelineSlowCreationsSincePersist++;
		vkCtx.pipelineSlowCreations++;
	}
}

void VK_Device_PersistPipelineCache( const char *reason ) {
	if ( vkCtx.device == VK_NULL_HANDLE || vkCtx.pipelineCache == VK_NULL_HANDLE
			|| vkCtx.pipelineCreationsSincePersist <= 0 ) {
		return;	// nothing new to keep
	}
	common->Printf( "Vulkan: %d pipelines created %s (%.1f ms total, slowest %.1f ms, %d over %.0f ms)\n",
		vkCtx.pipelineCreationsSincePersist, reason != NULL ? reason : "",
		static_cast<double>( vkCtx.pipelineCreateMicrosecondsSincePersist ) / 1000.0,
		static_cast<double>( vkCtx.pipelineCreateMaxMicrosecondsSincePersist ) / 1000.0,
		vkCtx.pipelineSlowCreationsSincePersist,
		static_cast<double>( VK_PIPELINE_SLOW_CREATE_US ) / 1000.0 );
	VK_Device_SavePipelineCache();
	vkCtx.lastPipelineCachePersistMs = Sys_Milliseconds();
	vkCtx.pipelineCreationsSincePersist = 0;
	vkCtx.pipelineCreateMicrosecondsSincePersist = 0;
	vkCtx.pipelineCreateMaxMicrosecondsSincePersist = 0;
	vkCtx.pipelineSlowCreationsSincePersist = 0;
}

/*
====================
VK_Device_CheckpointPipelineCache

The blob used to be written only at shutdown and before a level load, so a
session that was killed (how Android and iOS end an app) lost every pipeline
its last map compiled, and the next launch compiled them again mid-play. Wait
for a few quiet seconds so a burst of compiles is written once, not once per
pipeline. From openQ4-ios, which checkpointed every 600 frames on the render
thread; this runs on the main thread with the render thread joined.
====================
*/
static const int VK_PIPELINE_CACHE_QUIET_MS = 3000;
static const int VK_PIPELINE_CACHE_CHECKPOINT_MS = 30000;

void VK_Device_CheckpointPipelineCache( void ) {
	extern void VK_GuiExecutor_PollAsyncPipelineWarmup( void );
	VK_GuiExecutor_PollAsyncPipelineWarmup();
	if ( vkCtx.pipelineCreationsSincePersist <= 0 ) {
		return;
	}
	const int now = Sys_Milliseconds();
	if ( now - vkCtx.lastPipelineCreationMs < VK_PIPELINE_CACHE_QUIET_MS
			|| now - vkCtx.lastPipelineCachePersistMs < VK_PIPELINE_CACHE_CHECKPOINT_MS ) {
		return;
	}
	VK_Device_PersistPipelineCache( "since the last checkpoint" );
}

void VK_Device_PrintPipelineInfo( void ) {
	common->Printf( "Vulkan pipelines: created=%d totalMs=%.1f maxMs=%.1f slow=%d sincePersist=%d cache=%s (%llu KiB)\n",
		vkCtx.pipelineCreations,
		static_cast<double>( vkCtx.pipelineCreateMicroseconds ) / 1000.0,
		static_cast<double>( vkCtx.pipelineCreateMaxMicroseconds ) / 1000.0,
		vkCtx.pipelineSlowCreations, vkCtx.pipelineCreationsSincePersist,
		vkCtx.pipelineCache != VK_NULL_HANDLE ? "active" : "unavailable",
		static_cast<unsigned long long>( vkCtx.pipelineCacheBytes / 1024 ) );
}

static vkRecreateAccounting_t vkRecreateAccounting;
static vkRecreateReason_t vkPendingRecreateReason = VK_RECREATE_OTHER;

void VK_Device_PrintSwapchainInfo( void ) {
	const uint64_t total = VK_RecreateAccounting_LifetimeTotal( vkRecreateAccounting );
	common->Printf( "Vulkan swapchain: extent=%ux%u recreates=%llu (poll=%llu acquire=%llu presentSuboptimal=%llu presentOutOfDate=%llu swapInterval=%llu hdr=%llu other=%llu) surfaceRecoveries=%llu lastReason=%s\n",
		vkCtx.swapchainExtent.width, vkCtx.swapchainExtent.height,
		static_cast<unsigned long long>( total ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_POLL ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_ACQUIRE ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_PRESENT_SUBOPTIMAL ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_PRESENT_OUT_OF_DATE ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_SWAP_INTERVAL ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_HDR_OUTPUT ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.lifetimeCounts[ VK_RECREATE_OTHER ] ),
		static_cast<unsigned long long>( vkRecreateAccounting.surfaceRecoveries ),
		vkRecreateAccounting.hasLast ? VK_RecreateAccounting_ReasonName( vkRecreateAccounting.lastReason ) : "none" );
}

uint64_t VK_Device_TakeRecreateCounts( uint64_t outCounts[ VK_RECREATE_REASON_COUNT ] ) {
	return VK_RecreateAccounting_TakeWindow( vkRecreateAccounting, outCounts );
}

void VK_Device_WaitIdleForTiming( void ) {
	R_RenderThread_Sync( "device" );
	if ( vkCtx.initialized && vkCtx.device != VK_NULL_HANDLE && !vkCtx.presentationBlocked ) {
		const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
		if ( waited != VK_SUCCESS ) {
			VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "timing idle wait" );
		}
	}
}

// The swapchain's extent, the size every recreation publishes to glConfig.
bool VK_Device_DrawableSize( int &width, int &height ) {
	if ( !vkCtx.initialized || vkCtx.swapchainExtent.width == 0 || vkCtx.swapchainExtent.height == 0 ) {
		return false;
	}
	width = (int)vkCtx.swapchainExtent.width;
	height = (int)vkCtx.swapchainExtent.height;
	return true;
}

bool VK_Device_SurfaceExtentChanged( void ) {
	if ( !vkCtx.initialized || vkCtx.surface == VK_NULL_HANDLE ) return false;
	// Wayland surfaces report currentExtent 0xFFFFFFFF and are reconciled by the
	// swap-time window poll (VulkanWindowReconcile.h). Skip the synchronous WSI
	// capability query on every VK_SUBOPTIMAL_KHR present (e.g. fractional scaling).
	if ( vkCtx.surfaceExtentWindowDriven ) return false;
	const int nowMs = Sys_Milliseconds();
	if ( vkCtx.suboptimalUnchangedCheckMs != 0 && ( nowMs - vkCtx.suboptimalUnchangedCheckMs ) < 250 ) {
		return false;
	}
	VkSurfaceCapabilitiesKHR caps;
	if ( vkGetPhysicalDeviceSurfaceCapabilitiesKHR( vkCtx.physicalDevice, vkCtx.surface, &caps ) != VK_SUCCESS ) return true;
	if ( caps.currentExtent.width == 0xFFFFFFFFu ) {
		vkCtx.surfaceExtentWindowDriven = true;
		return false;	// window-driven; the swap-time poll owns it
	}
	const bool changed = caps.currentExtent.width != vkCtx.swapchainExtent.width
		|| caps.currentExtent.height != vkCtx.swapchainExtent.height;
	vkCtx.suboptimalUnchangedCheckMs = changed ? 0 : ( nowMs != 0 ? nowMs : 1 );
	return changed;
}

/*
====================
VK_Device_RecreateSwapchain
====================
*/
// The worker may discover out-of-date/surface-loss during acquire or present.
// Window extent queries and surface creation belong to the main thread on
// SDL/Wayland/macOS. The unfinished frame is skipped and recovery runs after
// the main thread collects it, never by waiting back on that thread.
static bool vkThreadedRecreatePending = false;

bool VK_Device_RecreateSwapchainForReason( vkRecreateReason_t reason ) {
	// Collect the worker before naming the reason: a recreate it deferred
	// then records its own reason, and neither thread overwrites the other's.
	R_RenderThread_Sync( "device" );
	vkPendingRecreateReason = reason;
	return VK_Device_RecreateSwapchain();
}

bool VK_Device_RecreateSwapchain( void ) {
	R_RenderThread_Sync( "device" );
	if ( R_RenderThread_OnRenderThread() ) {
		// the reason stays pending for VK_Device_CompleteThreadedRecovery
		vkThreadedRecreatePending = true;
		return false;
	}
	const vkRecreateReason_t reason = vkPendingRecreateReason;
	vkPendingRecreateReason = VK_RECREATE_OTHER;
	if ( !vkCtx.initialized || vkCtx.presentationBlocked ) {
		return false;
	}
	if ( vkCtx.surfaceLost ) {
		return VK_Device_RecoverSurface();
	}
	// A minimized window keeps reporting a zero extent. Check that cheaply
	// before idling the device; each frame (and each view) would otherwise
	// repeat a full device wait for nothing.
	if ( vkCtx.surfaceExtentZero ) {
		VkSurfaceCapabilitiesKHR caps;
		if ( vkGetPhysicalDeviceSurfaceCapabilitiesKHR( vkCtx.physicalDevice, vkCtx.surface, &caps ) == VK_SUCCESS
				&& ( caps.currentExtent.width == 0 || caps.currentExtent.height == 0 ) ) {
			return false;
		}
	}
	// Waiting for the device only covers submitted work. Retiring attachment
	// views while an executor scope is still recording invalidates that
	// command buffer even when every queue is idle.
	if ( VK_GuiExecutor_FrameIsOpen() ) {
		common->Warning( "Vulkan: swapchain recreation requires a submitted frame" );
		return false;
	}
	renderDisplayChangeScope_t presentation( RDP_RECREATE_FAILED );
	const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
	if ( waited != VK_SUCCESS ) { VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "swapchain idle wait" ); return false; }
	R_RendererMetrics_ResetGpuFrameTiming( "Vulkan swapchain recreation" );
	if ( !VK_Device_CreateSwapchain() ) return false;
	VK_RecreateAccounting_Record( vkRecreateAccounting, reason, vkCtx.swapchainExtent.width, vkCtx.swapchainExtent.height );
	presentation.Succeeded(); return true;
}

/*
====================
VK_Device_RecoverSurface

VK_ERROR_SURFACE_LOST_KHR leaves the window but not its surface. The swapchain
belongs to the surface, so both are rebuilt; the device, its resources and
the game state survive. A window that cannot provide a new surface latches
presentation, which queues the full renderer restart.
====================
*/
bool VK_Device_RecoverSurface( void ) {
	R_RenderThread_Sync( "device" );
	if ( R_RenderThread_OnRenderThread() ) {
		vkCtx.surfaceLost = true;
		vkThreadedRecreatePending = true;
		return false;
	}
	if ( !vkCtx.initialized || vkCtx.presentationBlocked ) return false;
	if ( VK_GuiExecutor_FrameIsOpen() ) return false;
	if ( vkWindowServices == NULL || vkWindowServices->CreateVulkanSurface == NULL ) {
		VK_Device_BlockPresentation( RDP_RECREATE_FAILED, VK_ERROR_SURFACE_LOST_KHR, "surface recovery" );
		return false;
	}
	const VkResult waited = vkDeviceWaitIdle( vkCtx.device );
	if ( waited != VK_SUCCESS ) { VK_Device_BlockPresentation( RDP_WAIT_FAILED, waited, "surface recovery idle wait" ); return false; }
	VK_Device_DestroySwapchainObjects();
	if ( vkCtx.surface != VK_NULL_HANDLE ) {
		vkDestroySurfaceKHR( vkCtx.instance, vkCtx.surface, NULL );
		vkCtx.surface = VK_NULL_HANDLE;
	}
	unsigned long long surfaceHandle = 0;
	VkBool32 presentable = VK_FALSE;
	if ( !vkWindowServices->CreateVulkanSurface( (void *)vkCtx.instance, &surfaceHandle ) || surfaceHandle == 0 ) {
		VK_Device_BlockPresentation( RDP_RECREATE_FAILED, VK_ERROR_SURFACE_LOST_KHR, "surface recreation" );
		return false;
	}
	vkCtx.surface = (VkSurfaceKHR)surfaceHandle;
	if ( vkGetPhysicalDeviceSurfaceSupportKHR( vkCtx.physicalDevice, vkCtx.graphicsQueueFamily, vkCtx.surface, &presentable ) != VK_SUCCESS
			|| !presentable ) {
		VK_Device_BlockPresentation( RDP_RECREATE_FAILED, VK_ERROR_SURFACE_LOST_KHR, "recreated surface presentation support" );
		return false;
	}
	vkCtx.surfaceExtentZero = false;
	vkCtx.surfaceLost = false;
	VK_RecreateAccounting_RecordSurfaceRecovery( vkRecreateAccounting );
	common->Printf( "Vulkan: surface recreated after surface loss\n" );
	// A zero extent here is a minimized window; the next frame retries.
	return VK_Device_CreateSwapchain();
}

void VK_Device_CompleteThreadedRecovery( void ) {
	if ( !vkThreadedRecreatePending ) {
		return;
	}
	vkThreadedRecreatePending = false;
	(void)VK_Device_RecreateSwapchain();
}

/*
====================
VK_Device_ServiceWithheldImages

r_vkPresentationFailureTest 3 reproduces a presentation engine that hands out
no images, as one does while the display is off, without turning anything off:
before each acquisition it takes every image the engine will give, so the
frame's own acquisition finds none. Presenting is the only other way to hand
an acquired image back, and these were never rendered, so clearing the drill
returns them with a swapchain rebuild.
====================
*/
bool VK_Device_ServiceWithheldImages( void ) {
	if ( r_vkPresentationFailureTest.GetInteger() != 3 ) {
		return vkNumWithheldImages == 0 || VK_Device_RecreateSwapchain();
	}
	if ( vkCtx.swapchain == VK_NULL_HANDLE ) {
		return true;
	}
	if ( vkNumWithheldImages == 0 ) {
		common->Printf( "Vulkan: withholding swapchain images (r_vkPresentationFailureTest 3)\n" );
	}
	VkFenceCreateInfo fci;
	memset( &fci, 0, sizeof( fci ) );
	fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	while ( vkNumWithheldImages < vkCtx.swapchainImageCount ) {
		VkFence fence = VK_NULL_HANDLE;
		if ( vkCreateFence( vkCtx.device, &fci, NULL, &fence ) != VK_SUCCESS ) {
			break;
		}
		// A zero timeout only takes images that are free now; more than the
		// engine can spare is legal to request when the wait is bounded.
		uint32_t imageIndex = 0;
		const VkResult res = vkAcquireNextImageKHR( vkCtx.device, vkCtx.swapchain, 0,
				VK_NULL_HANDLE, fence, &imageIndex );
		if ( res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR ) {
			vkDestroyFence( vkCtx.device, fence, NULL );
			break;
		}
		vkWithheldImageFences[ vkNumWithheldImages++ ] = fence;
	}
	return true;
}

/*
====================
VK_Device_Init
====================
*/
bool VK_Device_InjectStartupFailure( int stage ) {
	extern idCVar r_vkStartupFailure;
	extern idCVar r_vkStartupFailureDevice;
	static const char *names[] = { "off", "window", "surface", "swapchain", "renderer resources" };
	if ( stage <= 0 || stage >= (int)( sizeof( names ) / sizeof( names[ 0 ] ) )
			|| r_vkStartupFailure.GetInteger() != stage ) {
		return false;
	}
	// A device-specific drill fires only on the admitted device it names, so an
	// automatic start can be shown to resume on the next compatible adapter.
	// Window and surface failures precede admission and belong to no device.
	const int device = r_vkStartupFailureDevice.GetInteger();
	if ( device >= 0 ) {
		if ( stage < 3 || vkCtx.physicalDevice == VK_NULL_HANDLE || vkCtx.physicalDeviceIndex != (uint32_t)device ) {
			return false;
		}
		common->Printf( "Vulkan startup failure injected: %s on device %d\n", names[ stage ], device );
		return true;
	}
	common->Printf( "Vulkan startup failure injected: %s\n", names[ stage ] );
	return true;
}

bool VK_Device_Init( const renderWindowServices_s *windowServices, uint32_t firstCandidate,
		vkDeviceAttempt_t &attempt ) {
	renderDisplayChangeScope_t presentation( RDP_INIT_FAILED );
	memset( &vkCtx, 0, sizeof( vkCtx ) );
	VK_RecreateAccounting_Reset( vkRecreateAccounting );
	vkPendingRecreateReason = VK_RECREATE_OTHER;
	memset( &attempt, 0, sizeof( attempt ) );
	vkWindowServices = windowServices;

	if ( windowServices == NULL || windowServices->CreateVulkanSurface == NULL
			|| windowServices->GetVulkanInstanceExtensions == NULL ) {
		common->Warning( "Vulkan: window services carry no Vulkan surface support" );
		return false;
	}

	if ( !VK_Device_InitLoader() ) {
		common->Warning( "Vulkan: no Vulkan loader available (volkInitialize failed)" );
		return false;
	}

	// instance extensions: the window system's complete requirement list, read
	// at the size it reports, plus debug utils when validation is requested
	int windowExtensionCount = 0;
	if ( !windowServices->GetVulkanInstanceExtensions( NULL, 0, &windowExtensionCount ) || windowExtensionCount <= 0 ) {
		common->Warning( "Vulkan: window system reports no instance extensions" );
		return false;
	}
	idList<const char *> extensions;
	extensions.SetNum( windowExtensionCount );
	int reportedExtensionCount = 0;
	if ( !windowServices->GetVulkanInstanceExtensions( extensions.Ptr(), windowExtensionCount, &reportedExtensionCount )
			|| reportedExtensionCount != windowExtensionCount ) {
		common->Warning( "Vulkan: window-system instance extensions changed while being read (%d, then %d)",
				windowExtensionCount, reportedExtensionCount );
		return false;
	}

	// portability enumeration: required by the Khronos loader before it will
	// surface MoltenVK, rejected by a directly loaded MoltenVK, absent-but-
	// harmless nowhere -- so it is strictly presence-gated. The flag bit is
	// only ever set together with the extension
	// (VUID-VkInstanceCreateInfo-flags-06559).
	// VK_KHR_get_surface_capabilities2 is what VK_EXT_full_screen_exclusive
	// builds on; it is only wanted where that extension exists (Windows).
	static const char *const optionalInstanceExtensions[] = {
		VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME, VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
		VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME
	};
	bool loaderExtensions[ 4 ] = { false, false, false, false };
	if ( !VK_Device_FindInstanceExtensions( NULL, optionalInstanceExtensions, 4, loaderExtensions ) ) {
		return false;
	}
	const bool portabilityEnumeration = loaderExtensions[ 0 ];
	// HDR display output (VK-08): without this extension a surface lists only
	// its SDR colour space, and the swapchain stays SDR.
	if ( loaderExtensions[ 3 ] ) {
		bool listed = false;
		for ( int i = 0; i < extensions.Num(); i++ ) {
			if ( idStr::Cmp( extensions[ i ], VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME ) == 0 ) { listed = true; }
		}
		if ( !listed ) {
			extensions.Append( VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME );
		}
		vkCtx.swapchainColorspace = true;
	}
#if defined( VK_USE_PLATFORM_WIN32_KHR )
	if ( loaderExtensions[ 2 ] ) {
		bool listed = false;
		for ( int i = 0; i < extensions.Num(); i++ ) {
			if ( idStr::Cmp( extensions[ i ], VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME ) == 0 ) { listed = true; }
		}
		if ( !listed ) {
			extensions.Append( VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME );
		}
		vkCtx.surfaceCapabilities2 = true;
	}
#endif

	const char *validationLayer = "VK_LAYER_KHRONOS_validation";
	const bool wantValidation = r_vkValidation.GetBool();
	// Only enable VK_EXT_debug_utils when explicitly requested or when validation
	// / a GPU capture tool (RenderDoc, Nsight, PIX, VK_INSTANCE_LAYERS) is active,
	// avoiding per-frame debug-label dispatch through implicit Vulkan layers during
	// ordinary gameplay.
	const bool wantDebugUtils = VK_Device_WantDebugUtils( wantValidation );
	bool layerDebugUtils = false;
	if ( wantDebugUtils && wantValidation && !loaderExtensions[ 1 ] ) {
		const char *debugUtils = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
		VK_Device_FindInstanceExtensions( validationLayer, &debugUtils, 1, &layerDebugUtils );
	}
	int debugUtilsIndex = -1;
	if ( wantDebugUtils && ( loaderExtensions[ 1 ] || ( wantValidation && layerDebugUtils ) ) ) {
		debugUtilsIndex = extensions.Append( VK_EXT_DEBUG_UTILS_EXTENSION_NAME );
	}
	if ( portabilityEnumeration ) {
		extensions.Append( VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME );
	}

	VkApplicationInfo appInfo;
	memset( &appInfo, 0, sizeof( appInfo ) );
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "openQ4";
	appInfo.pEngineName = "openQ4";
	appInfo.apiVersion = VK_API_VERSION_1_3;

	VkInstanceCreateInfo ici;
	memset( &ici, 0, sizeof( ici ) );
	ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	ici.pApplicationInfo = &appInfo;
	ici.enabledExtensionCount = (uint32_t)extensions.Num();
	ici.ppEnabledExtensionNames = extensions.Ptr();
	if ( portabilityEnumeration ) {
		ici.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
	}
	if ( wantValidation ) {
		ici.enabledLayerCount = 1;
		ici.ppEnabledLayerNames = &validationLayer;
	}

	VkResult res = VK_Device_CreateInstance( ici );
	if ( res != VK_SUCCESS && wantValidation ) {
		common->Warning( "Vulkan: instance creation with validation failed (%d); retrying without", (int)res );
		ici.enabledLayerCount = 0;
		ici.ppEnabledLayerNames = NULL;
		if ( layerDebugUtils && debugUtilsIndex >= 0 ) {
			extensions.RemoveIndex( debugUtilsIndex );
			debugUtilsIndex = -1;
			ici.enabledExtensionCount = (uint32_t)extensions.Num();
			ici.ppEnabledExtensionNames = extensions.Ptr();
		}
		res = VK_Device_CreateInstance( ici );
	}
	if ( res != VK_SUCCESS ) {
		common->Warning( "Vulkan: vkCreateInstance failed (%d)", (int)res );
		return false;
	}
	volkLoadInstance( vkCtx.instance );
	vkCtx.debugUtilsEnabled = ( debugUtilsIndex >= 0 );

	if ( wantValidation && debugUtilsIndex >= 0 && vkCreateDebugUtilsMessengerEXT != NULL ) {
		VkDebugUtilsMessengerCreateInfoEXT dmci;
		memset( &dmci, 0, sizeof( dmci ) );
		dmci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		dmci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		dmci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
				| VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
		dmci.pfnUserCallback = VK_DebugMessengerCallback;
		const VkResult debugResult = vkCreateDebugUtilsMessengerEXT( vkCtx.instance, &dmci, NULL, &vkCtx.debugMessenger );
		if ( debugResult != VK_SUCCESS ) {
			common->Warning( "Vulkan: validation debug messenger creation failed (%d)", (int)debugResult );
		}
	}
	if ( wantValidation ) {
		if ( ici.enabledLayerCount > 0 && vkCtx.debugMessenger != VK_NULL_HANDLE ) {
			common->Printf( "Vulkan: validation enabled (VK_LAYER_KHRONOS_validation, debug messenger active)\n" );
		} else {
			common->Warning( "Vulkan: requested validation is not active" );
		}
	}

	// surface through the engine's window services
	unsigned long long surfaceHandle = 0;
	if ( VK_Device_InjectStartupFailure( 2 )
			|| !windowServices->CreateVulkanSurface( (void *)vkCtx.instance, &surfaceHandle ) || surfaceHandle == 0 ) {
		common->Warning( "Vulkan: surface creation through the window services failed" );
		VK_Device_Shutdown();
		return false;
	}
	vkCtx.surface = (VkSurfaceKHR)surfaceHandle;

	// Admit each candidate before publishing it. A graphics/present queue alone
	// is insufficient: an earlier 1.2 or feature-limited adapter must not hide a
	// later usable one. An explicit r_vkDevice selection never substitutes GPUs.
	const vkDeviceSelectionApi_t selectionApi = {
		vkEnumeratePhysicalDevices, vkGetPhysicalDeviceProperties,
		vkGetPhysicalDeviceFeatures2, vkEnumerateDeviceExtensionProperties,
		vkGetPhysicalDeviceQueueFamilyProperties, vkGetPhysicalDeviceSurfaceSupportKHR,
		vkGetPhysicalDeviceSurfaceCapabilitiesKHR, vkGetPhysicalDeviceSurfaceFormatsKHR,
		vkGetPhysicalDeviceFormatProperties, vkGetPhysicalDeviceMemoryProperties, vkGetPhysicalDeviceProperties2
	};
	vkDeviceSelection_t selected = {};
	const vkDeviceRejection_t reportSkipped = []( uint32_t index, const VkPhysicalDeviceProperties &properties,
			const char *reason, VkResult result, void * ) {
		common->Printf( "Vulkan: skipping device %u '%s' (API %u.%u.%u, descriptor sets %u): %s (%d)\n",
				index, properties.deviceName, VK_API_VERSION_MAJOR( properties.apiVersion ),
				VK_API_VERSION_MINOR( properties.apiVersion ), VK_API_VERSION_PATCH( properties.apiVersion ),
				properties.limits.maxBoundDescriptorSets, reason, (int)result );
	};
	int forcedDevice = r_vkDevice.GetInteger();
	const char *preferredDevice = cvarSystem->GetCVarString("r_bootRenderDevice");
	// OpenXR: the headset renders with the GPU its runtime names
	int vrDevice = -1;
	if ( vkCtx.instanceFromVR ) {
		void *physical = NULL;
		if ( R_RendererModule_GetVulkanPhysicalDeviceForVR( (void *)vkCtx.instance, &physical ) && physical != NULL ) {
			vrDevice = VK_Device_PhysicalDeviceIndex( (VkPhysicalDevice)physical );
		}
		if ( vrDevice >= 0 ) {
			if ( forcedDevice >= 0 && forcedDevice != vrDevice ) {
				common->Printf( "Vulkan: r_vkDevice %d is ignored while VR runs on the headset's device %d\n", forcedDevice, vrDevice );
			}
			forcedDevice = vrDevice;
		} else {
			common->Warning( "Vulkan: the VR runtime named no usable device; VR stays off on the device chosen instead" );
		}
	}
	attempt.automatic = forcedDevice < 0 && idStr::Cmp(preferredDevice,"auto")==0;
	res = VK_SelectPhysicalDevice( selectionApi, vkCtx.instance, vkCtx.surface,
			forcedDevice, selected, reportSkipped, NULL, firstCandidate, preferredDevice );
	if ( res != VK_SUCCESS && vrDevice >= 0 ) {
		common->Warning( "Vulkan: the headset's device %d cannot run the renderer; VR stays off on the device chosen instead", vrDevice );
		vrDevice = -1;
		forcedDevice = r_vkDevice.GetInteger();
		attempt.automatic = forcedDevice < 0 && idStr::Cmp(preferredDevice,"auto")==0;
		res = VK_SelectPhysicalDevice( selectionApi, vkCtx.instance, vkCtx.surface,
				forcedDevice, selected, reportSkipped, NULL, firstCandidate, preferredDevice );
	}
	if ( res != VK_SUCCESS ) {
		if ( firstCandidate > 0 ) {
			common->Warning( "Vulkan: no further compatible physical device after rank %u (result=%d)",
					firstCandidate - 1, (int)res );
		} else {
			common->Warning( "Vulkan: no compatible physical device (r_vkDevice=%d, result=%d)", forcedDevice, (int)res );
		}
		VK_Device_Shutdown();
		return false;
	}
	vkCtx.physicalDevice = selected.device;
	vkCtx.physicalDeviceIndex = selected.index;
	idStr::Copynz(vkCtx.physicalDeviceId,selected.id,sizeof(vkCtx.physicalDeviceId));
	attempt.admitted = true;
	attempt.index = selected.index;
	idStr::Copynz( attempt.deviceName, selected.properties.deviceName, sizeof( attempt.deviceName ) );
	vkCtx.graphicsQueueFamily = selected.queueFamily;
	vkCtx.graphicsTimestampValidBits = selected.timestampValidBits;
	vkCtx.deviceProperties = selected.properties;
	{
		VkPhysicalDeviceMemoryProperties memProps;
		vkGetPhysicalDeviceMemoryProperties( vkCtx.physicalDevice, &memProps );
		VkDeviceSize maxHostVisibleDeviceLocal = 0;
		for ( uint32_t i = 0; i < memProps.memoryTypeCount; ++i ) {
			const VkMemoryPropertyFlags flags = memProps.memoryTypes[ i ].propertyFlags;
			if ( ( flags & ( VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ) )
					== ( VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ) ) {
				const uint32_t heapIndex = memProps.memoryTypes[ i ].heapIndex;
				if ( heapIndex < memProps.memoryHeapCount
						&& memProps.memoryHeaps[ heapIndex ].size > maxHostVisibleDeviceLocal ) {
					maxHostVisibleDeviceLocal = memProps.memoryHeaps[ heapIndex ].size;
				}
			}
		}
		// Discrete GPUs without Resizable BAR expose at most a ~214-256 MiB
		// host-visible VRAM window; UMA / ReBAR GPUs expose > 512 MiB.
		vkCtx.largeHostVisibleDeviceLocal =
				vkCtx.deviceProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
				|| maxHostVisibleDeviceLocal > ( 512ull << 20 );
		common->Printf( "Vulkan: host-visible device-local heap %.0f MiB (%s)\n",
				(double)maxHostVisibleDeviceLocal / ( 1024.0 * 1024.0 ),
				vkCtx.largeHostVisibleDeviceLocal ? "large/ReBAR/UMA" : "small-BAR/staged" );
	}
	common->Printf( "Vulkan: device %u '%s' (queue family %u, timestampValidBits=%u, timestampPeriod=%.6fns)\n",
			selected.index, vkCtx.deviceProperties.deviceName, selected.queueFamily,
			selected.timestampValidBits, vkCtx.deviceProperties.limits.timestampPeriod );

	// Qualification evidence names the exact driver a run used
	// (tools/tests/renderer_vulkan_qualification.py reads this line). Driver
	// properties are core in Vulkan 1.2, below the 1.3 floor checked above.
	{
		VkPhysicalDeviceDriverProperties driver = {};
		driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
		VkPhysicalDeviceProperties2 query = {};
		query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		query.pNext = &driver;
		vkGetPhysicalDeviceProperties2( vkCtx.physicalDevice, &query );
		driver.driverName[ VK_MAX_DRIVER_NAME_SIZE - 1 ] = '\0';
		driver.driverInfo[ VK_MAX_DRIVER_INFO_SIZE - 1 ] = '\0';
		vkCtx.driverID = (int)driver.driverID;
		common->Printf( "Vulkan: driver '%s' '%s' (driverID %d, driverVersion 0x%08x, vendorID 0x%04x, deviceID 0x%04x, deviceType %d, api %u.%u.%u)\n",
				driver.driverName, driver.driverInfo, (int)driver.driverID,
				(unsigned int)vkCtx.deviceProperties.driverVersion,
				(unsigned int)vkCtx.deviceProperties.vendorID,
				(unsigned int)vkCtx.deviceProperties.deviceID,
				(int)vkCtx.deviceProperties.deviceType,
				VK_API_VERSION_MAJOR( vkCtx.deviceProperties.apiVersion ),
				VK_API_VERSION_MINOR( vkCtx.deviceProperties.apiVersion ),
				VK_API_VERSION_PATCH( vkCtx.deviceProperties.apiVersion ) );
	}

	// light cookies are the only packed-16-bit users; widen them when the
	// implementation has no R5G6B5 (Metal exposes it on Apple GPUs only)
	{
		VkFormatProperties packedProps;
		memset( &packedProps, 0, sizeof( packedProps ) );
		vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice,
				VK_FORMAT_R5G6B5_UNORM_PACK16, &packedProps );
		const VkFormatFeatureFlags needed =
				VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
				| VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT
				| VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
		vkCtx.packed565Supported = ( packedProps.optimalTilingFeatures & needed ) == needed;
		if ( !vkCtx.packed565Supported ) {
			common->Printf( "Vulkan: R5G6B5 unsupported; light cookies expand to RGBA8\n" );
		}
	}

	VK_Device_SelectShadowDepthFormat();

	// logical device: swapchain + the VK 1.3 dynamic-rendering/sync2 floor
	const float queuePriority = 1.0f;
	const bool wantDedicatedTransfer = r_vkDedicatedTransferQueue.GetBool()
			&& selected.hasDedicatedTransferQueue
			&& vrDevice < 0
			&& selected.transferQueueFamily != vkCtx.graphicsQueueFamily;
	VkDeviceQueueCreateInfo qci[ 2 ];
	memset( qci, 0, sizeof( qci ) );
	uint32_t queueInfoCount = 0;
	qci[ queueInfoCount ].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	qci[ queueInfoCount ].queueFamilyIndex = vkCtx.graphicsQueueFamily;
	qci[ queueInfoCount ].queueCount = 1;
	qci[ queueInfoCount ].pQueuePriorities = &queuePriority;
	queueInfoCount++;
	if ( wantDedicatedTransfer ) {
		qci[ queueInfoCount ].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		qci[ queueInfoCount ].queueFamilyIndex = selected.transferQueueFamily;
		qci[ queueInfoCount ].queueCount = 1;
		qci[ queueInfoCount ].pQueuePriorities = &queuePriority;
		queueInfoCount++;
	}

	// Portability implementations (MoltenVK) must have VK_KHR_portability_subset
	// enabled when they advertise it, and their optional subset features read
	// back through the chained feature struct. Native drivers advertise neither,
	// and every portability capability then stays at its permissive default.
	const char *deviceExtensions[ 24 ];
	uint32_t deviceExtensionCount = 0;
	deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
#if defined( VK_USE_PLATFORM_WIN32_KHR )
	// A borderless or desktop-fullscreen window covers the display, and some
	// drivers then take exclusive control of it on their own: Alt+Tab has to
	// give that back, which is slow and blanks the screen. With the extension
	// every swapchain says which kind of window it is (VK_Device_CreateSwapchain).
	vkCtx.fullScreenExclusiveControl = vkCtx.surfaceCapabilities2 && selected.hasFullScreenExclusive;
	if ( vkCtx.fullScreenExclusiveControl ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME;
	}
	common->Printf( "Vulkan: exclusive fullscreen %s\n", vkCtx.fullScreenExclusiveControl
			? "only in Exclusive Fullscreen (VK_EXT_full_screen_exclusive)"
			: "left to the driver (no VK_EXT_full_screen_exclusive)" );
#endif
	// A point shadow cube is drawn as one six-layer target where the caster
	// vertex shader may name the layer (r_shadowMapPointLayered). Prefer the
	// extension when present, and also accept Vulkan 1.2 core shaderOutputLayer
	// for drivers (Linux Mesa/portability) that expose core 1.2 without the EXT.
	vkCtx.shaderViewportIndexLayer = selected.hasShaderViewportIndexLayer;
	if ( vkCtx.shaderViewportIndexLayer ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME;
	}
	const bool enableCoreShaderOutputLayer = !vkCtx.shaderViewportIndexLayer && selected.hasShaderOutputLayer;
	if ( enableCoreShaderOutputLayer ) {
		vkCtx.shaderViewportIndexLayer = true;
	}
	common->Printf( "Vulkan: point shadow cubes %s\n",
			selected.hasShaderViewportIndexLayer
				? "draw as one layered target (VK_EXT_shader_viewport_index_layer)"
				: enableCoreShaderOutputLayer
					? "draw as one layered target (Vulkan 1.2 shaderOutputLayer)"
					: "draw one face at a time (no shaderOutputLayer)" );
	// HDR10 mastering metadata for an HDR swapchain (VK-08); optional, the
	// colour space alone already selects the display's HDR mode.
	vkCtx.hdrMetadata = vkCtx.swapchainColorspace && selected.hasHdrMetadata;
	if ( vkCtx.hdrMetadata ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_HDR_METADATA_EXTENSION_NAME;
	}
	// The driver's real heap budgets, so textures are reduced before video
	// memory runs out rather than after (vk_Image.cpp, #217/#231).
	vkCtx.memoryBudgetEnabled = selected.hasMemoryBudget;
	if ( vkCtx.memoryBudgetEnabled ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
	}
	if ( r_vkSampleLocations.GetBool() && vkGetPhysicalDeviceMultisamplePropertiesEXT != NULL
			&& selected.hasSampleLocations ) {
		VkPhysicalDeviceSampleLocationsPropertiesEXT locations = {};
		locations.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT;
		VkPhysicalDeviceProperties2 query = {};
		query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		query.pNext = &locations;
		vkGetPhysicalDeviceProperties2( vkCtx.physicalDevice, &query );
		// Without variable sample locations, pipeline locations must match the
		// ones a render pass declared at begin (VUID 01525). Dynamic rendering
		// has no such declaration, so those devices keep their native pattern.
		const int maxShift = locations.variableSampleLocations == VK_TRUE ? 3 : 0;
		if ( maxShift == 0 ) {
			common->Printf( "Vulkan: MSAA sample locations stay native (no variableSampleLocations for dynamic rendering)\n" );
		}
		for ( int shift = 1; shift <= maxShift; ++shift ) {
			const VkSampleCountFlagBits samples = (VkSampleCountFlagBits)( 1u << shift );
			const unsigned int precision = shift + 1;
			const float minimum = 1.0f / (float)( 1u << precision );
			if ( ( locations.sampleLocationSampleCounts & samples ) == 0
					|| locations.sampleLocationSubPixelBits < precision
					|| locations.sampleLocationCoordinateRange[ 0 ] > minimum
					|| locations.sampleLocationCoordinateRange[ 1 ] < 1.0f - minimum ) { continue; }
			VkMultisamplePropertiesEXT grid = {};
			grid.sType = VK_STRUCTURE_TYPE_MULTISAMPLE_PROPERTIES_EXT;
			vkGetPhysicalDeviceMultisamplePropertiesEXT( vkCtx.physicalDevice, samples, &grid );
			if ( grid.maxSampleLocationGridSize.width > 0 && grid.maxSampleLocationGridSize.height > 0 ) {
				vkCtx.sampleLocationCounts |= samples;
			}
		}
		if ( vkCtx.sampleLocationCounts != 0 ) {
			deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME;
		}
	}

	vkCtx.portabilitySubset = selected.hasPortabilitySubset;
	vkCtx.portabilityImageViewFormatSwizzle = true;
	vkCtx.portabilityMutableComparisonSamplers = true;

	VkPhysicalDevicePortabilitySubsetFeaturesKHR portabilityFeatures;
	memset( &portabilityFeatures, 0, sizeof( portabilityFeatures ) );
	portabilityFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR;
	if ( vkCtx.portabilitySubset ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME;

		VkPhysicalDeviceFeatures2 portabilityQuery;
		memset( &portabilityQuery, 0, sizeof( portabilityQuery ) );
		portabilityQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		portabilityQuery.pNext = &portabilityFeatures;
		vkGetPhysicalDeviceFeatures2( vkCtx.physicalDevice, &portabilityQuery );

		vkCtx.portabilityImageViewFormatSwizzle =
				portabilityFeatures.imageViewFormatSwizzle == VK_TRUE;
		vkCtx.portabilityMutableComparisonSamplers =
				portabilityFeatures.mutableComparisonSamplers == VK_TRUE;
		vkCtx.portabilitySamplerMipLodBias =
				portabilityFeatures.samplerMipLodBias == VK_TRUE;
		common->Printf( "Vulkan: portability subset active (imageViewFormatSwizzle=%d mutableComparisonSamplers=%d samplerMipLodBias=%d)\n",
				vkCtx.portabilityImageViewFormatSwizzle ? 1 : 0,
				vkCtx.portabilityMutableComparisonSamplers ? 1 : 0,
				vkCtx.portabilitySamplerMipLodBias ? 1 : 0 );
	}

	VkPhysicalDeviceVulkan12Features features12;
	memset( &features12, 0, sizeof( features12 ) );
	features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
	features12.shaderOutputLayer = enableCoreShaderOutputLayer ? VK_TRUE : VK_FALSE;

	// Vulkan ray tracing (RT-01 / RT-02): strictly optional at logical device
	// creation; devices without these extensions stay unaffected.
	VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeatures;
	memset( &accelFeatures, 0, sizeof( accelFeatures ) );
	accelFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
	VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures;
	memset( &rayQueryFeatures, 0, sizeof( rayQueryFeatures ) );
	rayQueryFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
	bool enableRayTracing = false;
	vkCtx.rtSubgroupBallotSupported = false;
	vkCtx.rtBlueNoiseFormat = VK_FORMAT_UNDEFINED;
	vkCtx.rtDepthFormat = VK_FORMAT_UNDEFINED;
	vkCtx.rtMaxGeometryCount = 0;
	vkCtx.rtMaxStorageBufferRange = vkCtx.deviceProperties.limits.maxStorageBufferRange;
	idStr::Copynz( vkCtx.rayTracingUnavailableReason, "not probed", sizeof( vkCtx.rayTracingUnavailableReason ) );
	if ( !selected.hasBufferDeviceAddress ) {
		idStr::Copynz( vkCtx.rayTracingUnavailableReason, "GPU lacks Vulkan 1.2 bufferDeviceAddress", sizeof( vkCtx.rayTracingUnavailableReason ) );
	} else if ( !selected.hasDescriptorIndexing ) {
		idStr::Copynz( vkCtx.rayTracingUnavailableReason, "GPU lacks Vulkan 1.2 descriptorIndexing update-after-bind", sizeof( vkCtx.rayTracingUnavailableReason ) );
	} else if ( !selected.hasAccelerationStructure || !selected.hasDeferredHostOperations || !selected.hasRayQuery ) {
		idStr::Copynz( vkCtx.rayTracingUnavailableReason, "GPU lacks VK_KHR_acceleration_structure / VK_KHR_ray_query", sizeof( vkCtx.rayTracingUnavailableReason ) );
	} else {
		accelFeatures.pNext = &rayQueryFeatures;
		VkPhysicalDeviceFeatures2 rtQuery;
		memset( &rtQuery, 0, sizeof( rtQuery ) );
		rtQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		rtQuery.pNext = &accelFeatures;
		vkGetPhysicalDeviceFeatures2( vkCtx.physicalDevice, &rtQuery );
		accelFeatures.pNext = NULL;
		rayQueryFeatures.pNext = NULL;
		if ( accelFeatures.accelerationStructure == VK_TRUE && rayQueryFeatures.rayQuery == VK_TRUE ) {
			VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps;
			memset( &asProps, 0, sizeof( asProps ) );
			asProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
			VkPhysicalDeviceDescriptorIndexingProperties diProps;
			memset( &diProps, 0, sizeof( diProps ) );
			diProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES;
			VkPhysicalDeviceSubgroupProperties sgProps;
			memset( &sgProps, 0, sizeof( sgProps ) );
			sgProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
			asProps.pNext = &diProps;
			diProps.pNext = &sgProps;
			VkPhysicalDeviceProperties2 rtPropsQuery;
			memset( &rtPropsQuery, 0, sizeof( rtPropsQuery ) );
			rtPropsQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
			rtPropsQuery.pNext = &asProps;
			vkGetPhysicalDeviceProperties2( vkCtx.physicalDevice, &rtPropsQuery );

			vkCtx.rtMinScratchAlignment = Max( 16u, asProps.minAccelerationStructureScratchOffsetAlignment );
			vkCtx.rtMaxInstanceCount = asProps.maxInstanceCount;
			vkCtx.rtMaxPrimitiveCount = asProps.maxPrimitiveCount;
			vkCtx.rtMaxGeometryCount = asProps.maxGeometryCount;
			vkCtx.rtSubgroupBallotSupported =
				( ( sgProps.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT ) != 0u ) &&
				( ( sgProps.supportedOperations & ( VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT ) )
					== ( VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT ) );

			// Probe optimal-tiling format capabilities required by RT passes (Vulkan 1.3 spec compliance).
			auto probeOptFormat = [&]( VkFormat fmt, VkFormatFeatureFlags req ) -> bool {
				VkFormatProperties fp;
				vkGetPhysicalDeviceFormatProperties( vkCtx.physicalDevice, fmt, &fp );
				return ( fp.optimalTilingFeatures & req ) == req;
			};
			const VkFormatFeatureFlags bnReq = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
			const VkFormat bnCandidates[] = {
				VK_FORMAT_R16G16B16A16_UNORM,
				VK_FORMAT_R16G16B16A16_SFLOAT,
				VK_FORMAT_R8G8B8A8_UNORM
			};
			for ( VkFormat cand : bnCandidates ) {
				if ( probeOptFormat( cand, bnReq ) ) {
					vkCtx.rtBlueNoiseFormat = cand;
					break;
				}
			}
			const VkFormatFeatureFlags depthReq = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
			const VkFormat depthCandidates[] = {
				VK_FORMAT_D32_SFLOAT,
				VK_FORMAT_X8_D24_UNORM_PACK32,
				VK_FORMAT_D24_UNORM_S8_UINT,
				VK_FORMAT_D32_SFLOAT_S8_UINT
			};
			for ( VkFormat cand : depthCandidates ) {
				if ( probeOptFormat( cand, depthReq ) ) {
					vkCtx.rtDepthFormat = cand;
					break;
				}
			}
			const bool hasRgba16f = probeOptFormat( VK_FORMAT_R16G16B16A16_SFLOAT,
				VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
				| VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT
				| VK_FORMAT_FEATURE_TRANSFER_DST_BIT );
			const bool hasRgba32f = probeOptFormat( VK_FORMAT_R32G32B32A32_SFLOAT,
				VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
				| VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT );

			const VkPhysicalDeviceLimits &lim = vkCtx.deviceProperties.limits;
			const bool limitsOk =
				lim.maxColorAttachments >= 5u &&
				lim.maxPerStageDescriptorStorageImages >= 5u &&
				lim.maxDescriptorSetStorageImages >= 5u &&
				lim.maxPerStageDescriptorStorageBuffers >= 13u &&
				lim.maxDescriptorSetStorageBuffers >= 13u &&
				lim.maxComputeWorkGroupInvocations >= 64u &&
				lim.maxComputeWorkGroupSize[ 0 ] >= 64u &&
				lim.maxComputeWorkGroupSize[ 1 ] >= 8u &&
				lim.maxComputeWorkGroupSize[ 2 ] >= 4u &&
				lim.maxComputeSharedMemorySize >= 12288u &&
				asProps.maxGeometryCount >= 1u &&
				asProps.maxPerStageDescriptorAccelerationStructures >= 1u &&
				asProps.maxDescriptorSetAccelerationStructures >= 1u;

			uint32_t maxBindless = Min( (uint32_t)4096u, diProps.maxDescriptorSetUpdateAfterBindSampledImages );
			maxBindless = Min( maxBindless, diProps.maxDescriptorSetUpdateAfterBindSamplers );
			maxBindless = Min( maxBindless, diProps.maxPerStageDescriptorUpdateAfterBindSampledImages );
			maxBindless = Min( maxBindless, diProps.maxPerStageDescriptorUpdateAfterBindSamplers );
			const uint32_t uabCap = maxBindless;
			// The RT scene descriptor set currently shares binding 10 (combined
			// image sampler array) with a dynamic UBO without UPDATE_AFTER_BIND,
			// so honor non-UAB per-stage, per-set, and total-resource limits too.
			const uint32_t reservedSamplers = 16u;
			const uint32_t reservedStageResources = 40u;
			const uint32_t nonUabCap = Min(
				Min( lim.maxPerStageDescriptorSamplers, lim.maxPerStageDescriptorSampledImages ),
				Min( lim.maxDescriptorSetSamplers, lim.maxDescriptorSetSampledImages ) );
			if ( nonUabCap > reservedSamplers ) {
				maxBindless = Min( maxBindless, nonUabCap - reservedSamplers );
			} else {
				maxBindless = 0u;
			}
			if ( lim.maxPerStageResources > reservedStageResources ) {
				maxBindless = Min( maxBindless, lim.maxPerStageResources - reservedStageResources );
			} else {
				maxBindless = 0u;
			}
			vkCtx.rtMaxBindlessImages = maxBindless;
			if ( !hasRgba16f || !hasRgba32f || vkCtx.rtDepthFormat == VK_FORMAT_UNDEFINED || vkCtx.rtBlueNoiseFormat == VK_FORMAT_UNDEFINED ) {
				idStr::Copynz( vkCtx.rayTracingUnavailableReason, "GPU lacks required RT image format features", sizeof( vkCtx.rayTracingUnavailableReason ) );
			} else if ( !limitsOk ) {
				idStr::Copynz( vkCtx.rayTracingUnavailableReason, "GPU descriptor, attachment, or compute limits below RT requirements", sizeof( vkCtx.rayTracingUnavailableReason ) );
			} else if ( vkCtx.rtMaxBindlessImages >= 512u ) {
				enableRayTracing = true;
				accelFeatures.accelerationStructureCaptureReplay = VK_FALSE;
				accelFeatures.accelerationStructureIndirectBuild = VK_FALSE;
				accelFeatures.accelerationStructureHostCommands = VK_FALSE;
				accelFeatures.descriptorBindingAccelerationStructureUpdateAfterBind = VK_FALSE;
				features12.bufferDeviceAddress = VK_TRUE;
				features12.descriptorIndexing = VK_TRUE;
				features12.runtimeDescriptorArray = VK_TRUE;
				features12.descriptorBindingPartiallyBound = VK_TRUE;
				features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
				features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
				if ( selected.hasScalarBlockLayout ) {
					features12.scalarBlockLayout = VK_TRUE;
				}
				deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
				deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;
				deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_RAY_QUERY_EXTENSION_NAME;
				vkCtx.rayTracingPipelineSupported = false;
				vkCtx.rayTracingMaintenance1Supported = false;
				vkCtx.rayTracingPositionFetchSupported = false;
				idStr::Copynz( vkCtx.rayTracingUnavailableReason, "available", sizeof( vkCtx.rayTracingUnavailableReason ) );
			} else {
				// report every cap: a reservation can bind on a device with 512+ images
				idStr::snPrintf( vkCtx.rayTracingUnavailableReason, sizeof( vkCtx.rayTracingUnavailableReason ),
					"GPU bindless image cap %u below 512 (UAB %u, non-UAB %u-%u, per-stage resources %u-%u)",
					maxBindless, uabCap, nonUabCap, reservedSamplers, lim.maxPerStageResources, reservedStageResources );
			}
		} else {
			idStr::Copynz( vkCtx.rayTracingUnavailableReason, "GPU reported accelerationStructure/rayQuery feature disabled", sizeof( vkCtx.rayTracingUnavailableReason ) );
		}
	}
	const bool enableFeatures12 = enableCoreShaderOutputLayer || enableRayTracing;
	if ( enableFeatures12 && selected.hasShaderViewportIndexLayer ) {
		// VUID-VkDeviceCreateInfo-ppEnabledExtensionNames-02835: when
		// VK_EXT_shader_viewport_index_layer is enabled alongside Vulkan12Features,
		// both Vulkan 1.2 feature bits must also be VK_TRUE.
		features12.shaderOutputViewportIndex = VK_TRUE;
		features12.shaderOutputLayer = VK_TRUE;
	}

	VkPhysicalDeviceVulkan13Features features13;
	memset( &features13, 0, sizeof( features13 ) );
	features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
	features13.dynamicRendering = VK_TRUE;
	features13.synchronization2 = VK_TRUE;
	if ( enableFeatures12 ) {
		features12.pNext = &features13;
	}
	void *tailPNext = NULL;
	if ( enableRayTracing ) {
		accelFeatures.pNext = &rayQueryFeatures;
		rayQueryFeatures.pNext = NULL;
		tailPNext = &accelFeatures;
	}

	// r_vkPresentTiming: present ids and waits, chained after the 1.3 features
	VkPhysicalDevicePresentIdFeaturesKHR presentIdFeatures;
	memset( &presentIdFeatures, 0, sizeof( presentIdFeatures ) );
	presentIdFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR;
	VkPhysicalDevicePresentWaitFeaturesKHR presentWaitFeatures;
	memset( &presentWaitFeatures, 0, sizeof( presentWaitFeatures ) );
	presentWaitFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR;
	bool presentTiming = false;
	if ( r_vkPresentTiming.GetBool() ) {
		if ( selected.hasPresentId && selected.hasPresentWait ) {
			presentIdFeatures.pNext = &presentWaitFeatures;
			VkPhysicalDeviceFeatures2 presentQuery;
			memset( &presentQuery, 0, sizeof( presentQuery ) );
			presentQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
			presentQuery.pNext = &presentIdFeatures;
			vkGetPhysicalDeviceFeatures2( vkCtx.physicalDevice, &presentQuery );
			presentTiming = presentIdFeatures.presentId == VK_TRUE && presentWaitFeatures.presentWait == VK_TRUE;
		}
		if ( presentTiming ) {
			deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
			deviceExtensions[ deviceExtensionCount++ ] = VK_KHR_PRESENT_WAIT_EXTENSION_NAME;
			presentWaitFeatures.pNext = tailPNext;
			tailPNext = &presentIdFeatures;
		}
		common->Printf( "Vulkan: presented-frame timing %s\n", presentTiming ? "enabled (VK_KHR_present_wait)" : "unavailable on this device" );
	}
	features13.pNext = tailPNext;
	void *coreFeaturesChain = enableFeatures12 ? (void *)&features12 : (void *)&features13;
	if ( vkCtx.portabilitySubset ) {
		// the subset feature struct must stay chained on device creation so the
		// implementation sees which optional behaviors the app relies on
		portabilityFeatures.pNext = coreFeaturesChain;
	}

	// Base features: anisotropic filtering for the sampler cache, depth clamp
	// for point-shadow casters, and depth bounds for stencil-volume fill
	// reduction. Every optional feature remains disabled when unsupported.
	VkPhysicalDeviceFeatures supported;
	vkGetPhysicalDeviceFeatures( vkCtx.physicalDevice, &supported );
	VkPhysicalDeviceFeatures2 features2;
	memset( &features2, 0, sizeof( features2 ) );
	features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
	// With VK_KHR_portability_subset enabled, an omitted subset feature struct
	// leaves every optional portability behavior DISABLED, so the queried struct
	// (which already carries what the implementation supports) is chained ahead
	// of the 1.3 features to enable them back.
	features2.pNext = vkCtx.portabilitySubset ? (void *)&portabilityFeatures : coreFeaturesChain;
	features2.features.samplerAnisotropy = supported.samplerAnisotropy;
	vkCtx.samplerAnisotropySupported = supported.samplerAnisotropy == VK_TRUE;
	features2.features.depthClamp = supported.depthClamp;
	features2.features.depthBounds = supported.depthBounds;
	features2.features.pipelineStatisticsQuery = supported.pipelineStatisticsQuery && r_vkGpuPipelineStatistics.GetBool();
	vkCtx.pipelineStatisticsEnabled = features2.features.pipelineStatisticsQuery == VK_TRUE;
	if ( r_vkGpuPipelineStatistics.GetBool() ) {
		common->Printf( "Vulkan pipeline statistics: requested=1 enabled=%d\n", vkCtx.pipelineStatisticsEnabled ? 1 : 0 );
	}
	// Stock Quake 4 ships BC1/BC3/BC7 art and R_BinaryImageHeaderSupportedByRenderer
	// rejects generated .bimage files when the renderer denies compression, so the
	// feature is enabled whenever the device has it and reported honestly downstream.
	features2.features.textureCompressionBC = supported.textureCompressionBC;
	// the debug tools' glLineWidth / glPointSize; they draw at 1 without these
	features2.features.wideLines = supported.wideLines;
	features2.features.largePoints = supported.largePoints;
	// r_showShadows 1/3 draws the volumes as wireframe, like GLS_POLYMODE_LINE
	features2.features.fillModeNonSolid = supported.fillModeNonSolid;
	vkCtx.depthClampSupported = supported.depthClamp == VK_TRUE;

	// OpenGL-convention clip depth in hardware. Remapping each projection's
	// depth row reaches the same window depth but rounds differently, which
	// flipped single shadow-boundary and depth-equal pixels against OpenGL.
	VkPhysicalDeviceDepthClipControlFeaturesEXT depthClipFeatures;
	memset( &depthClipFeatures, 0, sizeof( depthClipFeatures ) );
	depthClipFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT;
	bool depthClipControl = false;
	if ( r_vkDepthClipControl.GetBool() && selected.hasDepthClipControl ) {
		VkPhysicalDeviceFeatures2 depthClipQuery;
		memset( &depthClipQuery, 0, sizeof( depthClipQuery ) );
		depthClipQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		depthClipQuery.pNext = &depthClipFeatures;
		vkGetPhysicalDeviceFeatures2( vkCtx.physicalDevice, &depthClipQuery );
		depthClipFeatures.pNext = NULL;
		depthClipControl = depthClipFeatures.depthClipControl == VK_TRUE;
	}
	if ( depthClipControl ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME;
		depthClipFeatures.pNext = features2.pNext;
		features2.pNext = &depthClipFeatures;
	}
	common->Printf( "Vulkan: clip-space depth %s\n", depthClipControl
			? "[-1, 1] (VK_EXT_depth_clip_control)" : "[0, 1] (remapped projections)" );

	// Every pipeline takes depth test enable, depth write enable, compare op,
	// cull mode, front face and stencil op as core 1.3 dynamic state, which
	// needs no feature. RADV still compiles a fragment shader that writes
	// gl_FragDepth under a dynamic depth test with a separate epilog (the
	// portal-sky mask and both shadow casters), but it creates the device's
	// epilog cache only when extendedDynamicState (or graphics pipeline
	// libraries, shader objects, some EDS3 features) is enabled. Without it
	// the first such draw dereferences a NULL cache (Mesa 26.3.1, #267).
	// Enabling the feature changes nothing else: the same core entry points
	// are called either way.
	VkPhysicalDeviceExtendedDynamicStateFeaturesEXT extendedDynamicStateFeatures;
	memset( &extendedDynamicStateFeatures, 0, sizeof( extendedDynamicStateFeatures ) );
	extendedDynamicStateFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT;
	bool extendedDynamicState = false;
	if ( selected.hasExtendedDynamicState ) {
		VkPhysicalDeviceFeatures2 extendedDynamicStateQuery;
		memset( &extendedDynamicStateQuery, 0, sizeof( extendedDynamicStateQuery ) );
		extendedDynamicStateQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		extendedDynamicStateQuery.pNext = &extendedDynamicStateFeatures;
		vkGetPhysicalDeviceFeatures2( vkCtx.physicalDevice, &extendedDynamicStateQuery );
		extendedDynamicStateFeatures.pNext = NULL;
		extendedDynamicState = extendedDynamicStateFeatures.extendedDynamicState == VK_TRUE;
	}
	if ( extendedDynamicState ) {
		deviceExtensions[ deviceExtensionCount++ ] = VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME;
		extendedDynamicStateFeatures.pNext = features2.pNext;
		features2.pNext = &extendedDynamicStateFeatures;
	}
	common->Printf( "Vulkan: extended dynamic state feature %s\n", extendedDynamicState
			? "enabled (VK_EXT_extended_dynamic_state)" : "unavailable (core 1.3 dynamic state only)" );
	vkCtx.depthBoundsSupported = supported.depthBounds == VK_TRUE;
	vkCtx.textureCompressionBCSupported = supported.textureCompressionBC == VK_TRUE;
	vkCtx.wideLinesSupported = supported.wideLines == VK_TRUE;
	vkCtx.fillModeNonSolidSupported = supported.fillModeNonSolid == VK_TRUE;
	vkCtx.largePointsSupported = supported.largePoints == VK_TRUE;
	common->Printf( "Vulkan: optional depth features clamp=%d bounds=%d, BC texture compression=%d\n",
			vkCtx.depthClampSupported ? 1 : 0,
			vkCtx.depthBoundsSupported ? 1 : 0,
			vkCtx.textureCompressionBCSupported ? 1 : 0 );

	VkDeviceCreateInfo dci;
	memset( &dci, 0, sizeof( dci ) );
	dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dci.pNext = &features2;
	dci.queueCreateInfoCount = queueInfoCount;
	dci.pQueueCreateInfos = qci;
	dci.enabledExtensionCount = deviceExtensionCount;
	dci.ppEnabledExtensionNames = deviceExtensions;

	res = VK_Device_CreateLogicalDevice( dci, vrDevice >= 0 );
	if ( res != VK_SUCCESS ) {
		common->Warning( "Vulkan: vkCreateDevice failed (%d)", (int)res );
		VK_Device_Shutdown();
		return false;
	}
	volkLoadDevice( vkCtx.device );
	vkCtx.depthClipNegativeOneToOne = depthClipControl;
	vkCtx.bufferDeviceAddressEnabled = enableRayTracing;
	vkCtx.descriptorIndexingEnabled = enableRayTracing;
	vkCtx.scalarBlockLayoutEnabled = enableRayTracing && selected.hasScalarBlockLayout;
	vkCtx.rayTracingSupported = enableRayTracing
			&& vkCreateAccelerationStructureKHR != NULL
			&& vkDestroyAccelerationStructureKHR != NULL
			&& vkGetAccelerationStructureBuildSizesKHR != NULL
			&& vkGetAccelerationStructureDeviceAddressKHR != NULL
			&& vkCmdBuildAccelerationStructuresKHR != NULL
			&& vkCmdCopyAccelerationStructureKHR != NULL
			&& vkCmdWriteAccelerationStructuresPropertiesKHR != NULL;
	if ( enableRayTracing && !vkCtx.rayTracingSupported ) {
		idStr::Copynz( vkCtx.rayTracingUnavailableReason, "Vulkan loader did not resolve acceleration-structure entry points", sizeof( vkCtx.rayTracingUnavailableReason ) );
	}
	if ( vkCtx.rayTracingSupported ) {
		common->Printf( "Vulkan: ray tracing ready (VK_KHR_acceleration_structure, VK_KHR_ray_query, scratchAlign=%u, maxInstances=%llu, bindless=%u, rtPipeline=%d)\n",
				vkCtx.rtMinScratchAlignment,
				static_cast<unsigned long long>( vkCtx.rtMaxInstanceCount ),
				vkCtx.rtMaxBindlessImages,
				vkCtx.rayTracingPipelineSupported ? 1 : 0 );
	} else {
		common->Printf( "Vulkan: ray tracing unavailable (%s)\n", vkCtx.rayTracingUnavailableReason );
	}
	if ( presentTiming && vkWaitForPresentKHR != NULL ) {
		VK_PresentTiming_Start( vkCtx.device );
	}
	vkGetDeviceQueue( vkCtx.device, vkCtx.graphicsQueueFamily, 0, &vkCtx.graphicsQueue );
	vkCtx.transferQueueFamily = wantDedicatedTransfer ? selected.transferQueueFamily : vkCtx.graphicsQueueFamily;
	vkCtx.transferQueue = VK_NULL_HANDLE;
	vkCtx.transferCommandPool = VK_NULL_HANDLE;
	vkCtx.dedicatedTransferQueueActive = false;
	if ( wantDedicatedTransfer ) {
		vkGetDeviceQueue( vkCtx.device, vkCtx.transferQueueFamily, 0, &vkCtx.transferQueue );
		if ( vkCtx.transferQueue != VK_NULL_HANDLE ) {
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_QUEUE, (uint64_t)vkCtx.transferQueue, "openQ4.transferQueue" );
		}
	}
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_DEVICE, (uint64_t)vkCtx.device, "openQ4.device" );
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_QUEUE, (uint64_t)vkCtx.graphicsQueue, "openQ4.graphicsQueue" );

	// command pool + per-slot sync
	VkCommandPoolCreateInfo cpci;
	memset( &cpci, 0, sizeof( cpci ) );
	cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cpci.queueFamilyIndex = vkCtx.graphicsQueueFamily;
	if ( vkCreateCommandPool( vkCtx.device, &cpci, NULL, &vkCtx.commandPool ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: command pool creation failed" );
		VK_Device_Shutdown();
		return false;
	}
	VK_Debug_SetObjectName( VK_OBJECT_TYPE_COMMAND_POOL, (uint64_t)vkCtx.commandPool, "openQ4.frameCommandPool" );

	VkCommandBufferAllocateInfo cbai;
	memset( &cbai, 0, sizeof( cbai ) );
	cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	cbai.commandPool = vkCtx.commandPool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = VK_FRAMES_IN_FLIGHT;
	if ( vkAllocateCommandBuffers( vkCtx.device, &cbai, vkCtx.commandBuffers ) != VK_SUCCESS ) {
		common->Warning( "Vulkan: command buffer allocation failed" );
		VK_Device_Shutdown();
		return false;
	}
	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_COMMAND_BUFFER, (uint64_t)vkCtx.commandBuffers[ i ], va( "openQ4.frameCmd[%d]", i ) );
	}

	// VMA allocator over the volk-loaded entry points
	{
		VmaVulkanFunctions vmaFunctions;
		memset( &vmaFunctions, 0, sizeof( vmaFunctions ) );
		vmaFunctions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
		vmaFunctions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

		VmaAllocatorCreateInfo aci;
		memset( &aci, 0, sizeof( aci ) );
		aci.physicalDevice = vkCtx.physicalDevice;
		aci.device = vkCtx.device;
		aci.instance = vkCtx.instance;
		aci.pVulkanFunctions = &vmaFunctions;
		aci.vulkanApiVersion = VK_API_VERSION_1_3;
		if ( vkCtx.memoryBudgetEnabled ) {
			aci.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
		}
		if ( vkCtx.bufferDeviceAddressEnabled ) {
			aci.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
		}
		if ( vmaCreateAllocator( &aci, &vkCtx.allocator ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: VMA allocator creation failed" );
			VK_Device_Shutdown();
			return false;
		}
	}

	// double-buffered persistently mapped upload path (2 x 32 MiB)
	{
		VkCommandBuffer uploadCmds[ VK_UPLOAD_RING_SLOTS ];
		VkCommandBufferAllocateInfo ucbai;
		memset( &ucbai, 0, sizeof( ucbai ) );
		ucbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		ucbai.commandPool = vkCtx.commandPool;
		ucbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		ucbai.commandBufferCount = VK_UPLOAD_RING_SLOTS;
		if ( vkAllocateCommandBuffers( vkCtx.device, &ucbai, uploadCmds ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: upload command buffer allocation failed" );
			VK_Device_Shutdown();
			return false;
		}
		VkFenceCreateInfo ufci;
		memset( &ufci, 0, sizeof( ufci ) );
		ufci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
			vkUploadSlot_t &slot = vkCtx.uploadSlots[ s ];
			slot.commandBuffer = uploadCmds[ s ];
			if ( vkCreateFence( vkCtx.device, &ufci, NULL, &slot.fence ) != VK_SUCCESS ) {
				common->Warning( "Vulkan: upload fence creation failed" );
				VK_Device_Shutdown();
				return false;
			}
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_COMMAND_BUFFER, (uint64_t)slot.commandBuffer, va( "openQ4.uploadCmd[%d]", s ) );
			VK_Debug_SetObjectName( VK_OBJECT_TYPE_FENCE, (uint64_t)slot.fence, va( "openQ4.uploadFence[%d]", s ) );

			VkBufferCreateInfo bci;
			memset( &bci, 0, sizeof( bci ) );
			bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
			bci.size = VK_UPLOAD_RING_SLOT_BYTES;
			bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
			VmaAllocationCreateInfo vaci;
			memset( &vaci, 0, sizeof( vaci ) );
			vaci.usage = VMA_MEMORY_USAGE_AUTO;
			vaci.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
			VmaAllocationInfo allocInfo;
			memset( &allocInfo, 0, sizeof( allocInfo ) );
			if ( vmaCreateBuffer( vkCtx.allocator, &bci, &vaci, &slot.ringBuffer, &slot.ringAllocation, &allocInfo ) == VK_SUCCESS
					&& allocInfo.pMappedData != NULL ) {
				slot.ringMapped = allocInfo.pMappedData;
				slot.ringCapacity = VK_UPLOAD_RING_SLOT_BYTES;
				VK_Debug_SetObjectName( VK_OBJECT_TYPE_BUFFER, (uint64_t)slot.ringBuffer, va( "openQ4.uploadRing[%d]", s ) );
			} else {
				if ( slot.ringBuffer != VK_NULL_HANDLE ) {
					vmaDestroyBuffer( vkCtx.allocator, slot.ringBuffer, slot.ringAllocation );
				}
				slot.ringBuffer = VK_NULL_HANDLE;
				slot.ringAllocation = NULL;
				slot.ringMapped = NULL;
				slot.ringCapacity = 0;
			}
		}
		vkCtx.uploadActiveSlot = 0;

		if ( wantDedicatedTransfer && vkCtx.transferQueue != VK_NULL_HANDLE ) {
			VkCommandPoolCreateInfo tcpci;
			memset( &tcpci, 0, sizeof( tcpci ) );
			tcpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
			tcpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			tcpci.queueFamilyIndex = vkCtx.transferQueueFamily;
			if ( vkCreateCommandPool( vkCtx.device, &tcpci, NULL, &vkCtx.transferCommandPool ) == VK_SUCCESS ) {
				VK_Debug_SetObjectName( VK_OBJECT_TYPE_COMMAND_POOL, (uint64_t)vkCtx.transferCommandPool, "openQ4.transferCommandPool" );
				VkCommandBuffer transferCmds[ VK_UPLOAD_RING_SLOTS ];
				VkCommandBufferAllocateInfo tcbai;
				memset( &tcbai, 0, sizeof( tcbai ) );
				tcbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
				tcbai.commandPool = vkCtx.transferCommandPool;
				tcbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				tcbai.commandBufferCount = VK_UPLOAD_RING_SLOTS;
				bool transferSlotsOk = ( vkAllocateCommandBuffers( vkCtx.device, &tcbai, transferCmds ) == VK_SUCCESS );
				VkSemaphoreCreateInfo tsci;
				memset( &tsci, 0, sizeof( tsci ) );
				tsci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
				for ( int s = 0; transferSlotsOk && s < VK_UPLOAD_RING_SLOTS; s++ ) {
					vkUploadSlot_t &slot = vkCtx.uploadSlots[ s ];
					slot.transferCommandBuffer = transferCmds[ s ];
					if ( vkCreateFence( vkCtx.device, &ufci, NULL, &slot.transferFence ) != VK_SUCCESS
							|| vkCreateSemaphore( vkCtx.device, &tsci, NULL, &slot.transferDoneSemaphore ) != VK_SUCCESS ) {
						transferSlotsOk = false;
						break;
					}
					VK_Debug_SetObjectName( VK_OBJECT_TYPE_COMMAND_BUFFER, (uint64_t)slot.transferCommandBuffer, va( "openQ4.transferCmd[%d]", s ) );
					VK_Debug_SetObjectName( VK_OBJECT_TYPE_FENCE, (uint64_t)slot.transferFence, va( "openQ4.transferFence[%d]", s ) );
					VK_Debug_SetObjectName( VK_OBJECT_TYPE_SEMAPHORE, (uint64_t)slot.transferDoneSemaphore, va( "openQ4.transferDoneSem[%d]", s ) );
				}
				if ( transferSlotsOk ) {
					vkCtx.dedicatedTransferQueueActive = true;
					common->Printf( "Vulkan: dedicated transfer queue active (family %u -> graphics family %u)\n",
							vkCtx.transferQueueFamily, vkCtx.graphicsQueueFamily );
				} else {
					common->Warning( "Vulkan: dedicated transfer queue sync setup failed; falling back to graphics queue" );
				}
			}
		} else {
			common->Printf( "Vulkan: texture uploads using graphics queue (family %u, dedicatedTransfer=%d, r_vkDedicatedTransferQueue=%d)\n",
					vkCtx.graphicsQueueFamily, selected.hasDedicatedTransferQueue ? 1 : 0,
					r_vkDedicatedTransferQueue.GetBool() ? 1 : 0 );
		}
	}

	for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
		VkSemaphoreCreateInfo semci;
		memset( &semci, 0, sizeof( semci ) );
		semci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
		VkFenceCreateInfo fci;
		memset( &fci, 0, sizeof( fci ) );
		fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
		if ( vkCreateSemaphore( vkCtx.device, &semci, NULL, &vkCtx.acquireSemaphores[ i ] ) != VK_SUCCESS
				|| vkCreateFence( vkCtx.device, &fci, NULL, &vkCtx.frameFences[ i ] ) != VK_SUCCESS ) {
			common->Warning( "Vulkan: frame sync object creation failed" );
			VK_Device_Shutdown();
			return false;
		}
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_SEMAPHORE, (uint64_t)vkCtx.acquireSemaphores[ i ], va( "openQ4.acquireSem[%d]", i ) );
		VK_Debug_SetObjectName( VK_OBJECT_TYPE_FENCE, (uint64_t)vkCtx.frameFences[ i ], va( "openQ4.frameFence[%d]", i ) );
	}

	if ( vkCtx.debugUtilsEnabled && vkSetDebugUtilsObjectNameEXT != NULL && vkCmdBeginDebugUtilsLabelEXT != NULL ) {
		common->Printf( "Vulkan: VK_EXT_debug_utils active (object names and command-buffer labels enabled)\n" );
	}

	// not fatal if it fails: pipeline creation accepts VK_NULL_HANDLE
	VK_Device_CreatePipelineCache();

	if ( VK_Device_InjectStartupFailure( 3 ) || !VK_Device_CreateSwapchain() ) {
		VK_Device_Shutdown();
		return false;
	}

	VK_Device_RestrictSampleLocationDepthFormats();
	vkCtx.initialized = true;
	presentation.Succeeded();
	return true;
}

/*
====================
VK_Device_Shutdown
====================
*/
void VK_Device_Shutdown( void ) {
	VK_Debug_CloseOpenLabels( VK_NULL_HANDLE );
	vkThreadedRecreatePending = false;
	R_DisplayPresentationShutdown();
	// before the swapchain and device it waits on go away
	VK_PresentTiming_Stop();
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		extern void VK_GuiExecutor_StopAsyncPipelineWarmup( bool mergeBeforeStop );
		VK_GuiExecutor_StopAsyncPipelineWarmup( true );
		vkDeviceWaitIdle( vkCtx.device );
		extern void VK_GpuFrameTiming_Shutdown( void );
		VK_GpuFrameTiming_Shutdown();
	}
	if ( vkCtx.pipelineCache != VK_NULL_HANDLE ) {
		VK_Device_PersistPipelineCache( "this session" );
		vkDestroyPipelineCache( vkCtx.device, vkCtx.pipelineCache, NULL );
		vkCtx.pipelineCache = VK_NULL_HANDLE;
	}
	if ( vkCtx.device != VK_NULL_HANDLE && vkCtx.allocator != NULL ) {
		// the wait-idle above already retired any submitted upload slots; open
		// slots are abandoned because the images they target are destroyed below
		for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
			vkUploadSlot_t &slot = vkCtx.uploadSlots[ s ];
			for ( int i = 0; i < slot.numOverflow; i++ ) {
				vmaDestroyBuffer( vkCtx.allocator, slot.overflowBuffers[ i ], slot.overflowAllocations[ i ] );
			}
			slot.numOverflow = 0;
			slot.overflowBytes = 0;
			slot.ringUsed = 0;
			slot.ringAllocs = 0;
			slot.open = false;
			slot.inFlight = false;
			if ( slot.ringBuffer != VK_NULL_HANDLE ) {
				vmaDestroyBuffer( vkCtx.allocator, slot.ringBuffer, slot.ringAllocation );
				slot.ringBuffer = VK_NULL_HANDLE;
				slot.ringAllocation = NULL;
				slot.ringMapped = NULL;
				slot.ringCapacity = 0;
			}
		}
		vkCtx.numUploadBatchPending = 0;
		vkCtx.uploadBatchPendingBytes = 0;
		vkCtx.numUploadBatchInFlight = 0;
		vkCtx.uploadBatchOpen = false;
		vkCtx.uploadBatchInFlight = false;
	}
	if ( vkCtx.device != VK_NULL_HANDLE ) {
		// release the D-layer consumers first (images, executor, buffers)
		{
			extern void VK_Image_ShutdownAll( void );
			extern void VK_GuiExecutor_Shutdown( void );
			extern void VK_VertexCache_Shutdown( void );
			VK_GuiExecutor_Shutdown();
			VK_Image_ShutdownAll();
			VK_VertexCache_Shutdown();
		}
		for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
			VK_Device_FlushDeferredDestroys( i );
		}
		vkDeferredDestroyPeakSlot = 0;
		vkDeferredDestroyFlushedTotal = 0;
		VK_Device_DestroySwapchainObjects();
		for ( int i = 0; i < VK_FRAMES_IN_FLIGHT; i++ ) {
			if ( vkCtx.acquireSemaphores[ i ] != VK_NULL_HANDLE ) {
				vkDestroySemaphore( vkCtx.device, vkCtx.acquireSemaphores[ i ], NULL );
			}
			if ( vkCtx.frameFences[ i ] != VK_NULL_HANDLE ) {
				vkDestroyFence( vkCtx.device, vkCtx.frameFences[ i ], NULL );
			}
		}
		for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
			if ( vkCtx.uploadSlots[ s ].fence != VK_NULL_HANDLE ) {
				vkDestroyFence( vkCtx.device, vkCtx.uploadSlots[ s ].fence, NULL );
				vkCtx.uploadSlots[ s ].fence = VK_NULL_HANDLE;
			}
			if ( vkCtx.uploadSlots[ s ].transferFence != VK_NULL_HANDLE ) {
				vkDestroyFence( vkCtx.device, vkCtx.uploadSlots[ s ].transferFence, NULL );
				vkCtx.uploadSlots[ s ].transferFence = VK_NULL_HANDLE;
			}
			if ( vkCtx.uploadSlots[ s ].transferDoneSemaphore != VK_NULL_HANDLE ) {
				vkDestroySemaphore( vkCtx.device, vkCtx.uploadSlots[ s ].transferDoneSemaphore, NULL );
				vkCtx.uploadSlots[ s ].transferDoneSemaphore = VK_NULL_HANDLE;
			}
		}
		if ( vkCtx.allocator != NULL ) {
			vmaDestroyAllocator( vkCtx.allocator );
		}
		if ( vkCtx.transferCommandPool != VK_NULL_HANDLE ) {
			vkDestroyCommandPool( vkCtx.device, vkCtx.transferCommandPool, NULL );
			vkCtx.transferCommandPool = VK_NULL_HANDLE;
		}
		if ( vkCtx.commandPool != VK_NULL_HANDLE ) {
			vkDestroyCommandPool( vkCtx.device, vkCtx.commandPool, NULL );
		}
		vkDestroyDevice( vkCtx.device, NULL );
	}
	if ( vkCtx.instance != VK_NULL_HANDLE ) {
		if ( vkCtx.surface != VK_NULL_HANDLE ) {
			vkDestroySurfaceKHR( vkCtx.instance, vkCtx.surface, NULL );
		}
		if ( vkCtx.debugMessenger != VK_NULL_HANDLE && vkDestroyDebugUtilsMessengerEXT != NULL ) {
			vkDestroyDebugUtilsMessengerEXT( vkCtx.instance, vkCtx.debugMessenger, NULL );
		}
		vkDestroyInstance( vkCtx.instance, NULL );
	}
	memset( &vkCtx, 0, sizeof( vkCtx ) );
}

/*
====================
VK_Device_AbandonAdapter

Startup's adapter retry. Pipelines a failed adapter compiled are not worth
keeping, and writing them would replace the one cache file with a blob that
the adapter about to be tried discards as foreign.
====================
*/
void VK_Device_AbandonAdapter( void ) {
	vkCtx.pipelineCreationsSincePersist = 0;
	VK_Device_Shutdown();
}

/*
====================
VK_Device_WaitUploadBatch / VK_Device_FlushUploadBatch / VK_Device_BatchedUpload
====================
*/

// staging bytes a single upload batch may own before it is force-flushed
static const VkDeviceSize VK_UPLOAD_BATCH_BYTE_BUDGET = 64u << 20;

static ID_INLINE VkDeviceSize VK_AlignUpSize( VkDeviceSize value, VkDeviceSize align ) {
	if ( align <= 1 ) {
		return value;
	}
	return ( ( value + align - 1 ) / align ) * align;
}

static void VK_Device_SyncUploadSummary( void ) {
	const vkUploadSlot_t &active = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	vkCtx.uploadBatchOpen = active.open;
	vkCtx.numUploadBatchPending = active.open ? ( active.numOverflow + active.ringAllocs ) : 0;
	vkCtx.uploadBatchPendingBytes = active.open ? ( active.overflowBytes + active.ringUsed ) : 0;

	bool anyInFlight = false;
	int inFlightOverflow = 0;
	for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
		if ( vkCtx.uploadSlots[ s ].inFlight ) {
			anyInFlight = true;
			inFlightOverflow += vkCtx.uploadSlots[ s ].numOverflow;
		}
	}
	vkCtx.uploadBatchInFlight = anyInFlight;
	vkCtx.numUploadBatchInFlight = inFlightOverflow;
}

static int VK_Device_FindOldestInFlightSlot( void ) {
	int oldest = -1;
	for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
		if ( !vkCtx.uploadSlots[ s ].inFlight ) {
			continue;
		}
		if ( oldest < 0 || vkCtx.uploadSlots[ s ].serial < vkCtx.uploadSlots[ oldest ].serial ) {
			oldest = s;
		}
	}
	return oldest;
}

static bool VK_Device_RetireUploadSlot( int slotIdx ) {
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ slotIdx ];
	if ( !slot.inFlight || vkCtx.presentationBlocked ) {
		return !vkCtx.presentationBlocked;
	}
	const uint64_t completedBatch = slot.serial;
	const VkDevice completedDevice = vkCtx.device;
	VkFence waitFences[ 2 ];
	uint32_t waitFenceCount = 0;
	waitFences[ waitFenceCount++ ] = slot.fence;
	if ( slot.transferUsed && slot.transferFence != VK_NULL_HANDLE ) {
		waitFences[ waitFenceCount++ ] = slot.transferFence;
	}
	VkResult res = vkWaitForFences( vkCtx.device, waitFenceCount, waitFences, VK_TRUE, UINT64_MAX );
	if ( res != VK_SUCCESS ) { VK_Device_BlockPresentation( RDP_WAIT_FAILED, res, "upload fence wait" ); return false; }
	if ( !completedBatch || slot.serial != completedBatch || vkCtx.device != completedDevice
			|| !slot.inFlight || vkCtx.presentationBlocked ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, VK_ERROR_UNKNOWN, "upload completion identity changed" );
		return false;
	}
	res = vkResetFences( vkCtx.device, waitFenceCount, waitFences );
	if ( res != VK_SUCCESS ) { VK_Device_BlockPresentation( RDP_WAIT_FAILED, res, "upload fence reset" ); return false; }
	if ( !completedBatch || slot.serial != completedBatch || vkCtx.device != completedDevice
			|| !slot.inFlight || vkCtx.presentationBlocked ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, VK_ERROR_UNKNOWN, "upload completion identity changed" );
		return false;
	}
	for ( int i = 0; i < slot.numOverflow; i++ ) {
		vmaDestroyBuffer( vkCtx.allocator, slot.overflowBuffers[ i ], slot.overflowAllocations[ i ] );
	}
	if ( !completedBatch || slot.serial != completedBatch || vkCtx.device != completedDevice
			|| !slot.inFlight || vkCtx.presentationBlocked ) {
		VK_Device_BlockPresentation( RDP_WAIT_FAILED, VK_ERROR_UNKNOWN, "upload completion identity changed" );
		return false;
	}
	slot.numOverflow = 0;
	slot.overflowBytes = 0;
	slot.ringUsed = 0;
	slot.ringAllocs = 0;
	slot.transferUsed = false;
	slot.inFlight = false;
	if ( completedBatch > vkCtx.uploadBatchCompletedSerial ) {
		vkCtx.uploadBatchCompletedSerial = completedBatch;
	}
	VK_Device_SyncUploadSummary();
	return true;
}

static bool VK_Device_EnsureOpenUploadSlot( void ) {
	if ( vkCtx.device == VK_NULL_HANDLE || vkCtx.presentationBlocked ) {
		return false;
	}
	vkUploadSlot_t &cur = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	if ( cur.commandBuffer == VK_NULL_HANDLE ) {
		return false;
	}
	if ( cur.open ) {
		return true;
	}
	if ( cur.inFlight ) {
		// Prefer switching to a free alternate slot without blocking.
		int target = -1;
		for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
			if ( !vkCtx.uploadSlots[ s ].inFlight && !vkCtx.uploadSlots[ s ].open
					&& vkCtx.uploadSlots[ s ].commandBuffer != VK_NULL_HANDLE ) {
				target = s;
				break;
			}
		}
		if ( target >= 0 ) {
			vkCtx.uploadActiveSlot = target;
		} else {
			// All slots are in flight: retire the oldest one in FIFO order so
			// uploadBatchCompletedSerial advances monotonically.
			const int oldest = VK_Device_FindOldestInFlightSlot();
			if ( oldest < 0 || !VK_Device_RetireUploadSlot( oldest ) ) {
				return false;
			}
			vkCtx.uploadActiveSlot = oldest;
		}
	}

	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	const uint64_t nextBatch = R_ImagePolicyNewResourceIdentity();
	if ( !nextBatch ) {
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, VK_ERROR_UNKNOWN, "upload observation serial exhausted" );
		return false;
	}
	VkResult res = vkResetCommandBuffer( slot.commandBuffer, 0 );
	if ( res != VK_SUCCESS ) { VK_Device_BlockPresentation( RDP_RECORD_FAILED, res, "upload command reset" ); return false; }
	VkCommandBufferBeginInfo cbbi;
	memset( &cbbi, 0, sizeof( cbbi ) );
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	res = vkBeginCommandBuffer( slot.commandBuffer, &cbbi );
	if ( res != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, res, "upload command begin" );
		return false;
	}
	slot.serial = nextBatch;
	slot.ringUsed = 0;
	slot.ringAllocs = 0;
	slot.numOverflow = 0;
	slot.overflowBytes = 0;
	slot.transferUsed = false;
	slot.open = true;
	vkCtx.uploadBatchSerial = nextBatch;
	VK_Device_SyncUploadSummary();
	return true;
}

bool VK_Device_UploadReady( void ) {
	return vkCtx.device != VK_NULL_HANDLE && !vkCtx.presentationBlocked
		&& vkCtx.uploadSlots[ 0 ].commandBuffer != VK_NULL_HANDLE;
}

void VK_Device_WaitUploadBatch( void ) {
	// the queue and upload command buffers belong to the render thread while a frame is in flight
	R_RenderThread_Sync( "device" );
	if ( !vkCtx.uploadBatchInFlight || vkCtx.presentationBlocked ) {
		return;
	}
	while ( !vkCtx.presentationBlocked ) {
		const int oldest = VK_Device_FindOldestInFlightSlot();
		if ( oldest < 0 ) {
			break;
		}
		if ( !VK_Device_RetireUploadSlot( oldest ) ) {
			break;
		}
	}
}

void VK_Device_PollUploadBatch( void ) {
	R_RenderThread_Sync( "device" );
	if ( !vkCtx.uploadBatchInFlight || vkCtx.presentationBlocked ) {
		return;
	}
	// Retire completed slots strictly in FIFO serial order so uploadBatchCompletedSerial
	// never skips an older unretired batch.
	for ( int iter = 0; iter < VK_UPLOAD_RING_SLOTS && !vkCtx.presentationBlocked; iter++ ) {
		const int oldest = VK_Device_FindOldestInFlightSlot();
		if ( oldest < 0 ) {
			break;
		}
		const VkResult status = vkGetFenceStatus( vkCtx.device, vkCtx.uploadSlots[ oldest ].fence );
		if ( status == VK_NOT_READY ) {
			break;
		}
		if ( status == VK_SUCCESS && vkCtx.uploadSlots[ oldest ].transferUsed
				&& vkCtx.uploadSlots[ oldest ].transferFence != VK_NULL_HANDLE ) {
			const VkResult tStatus = vkGetFenceStatus( vkCtx.device, vkCtx.uploadSlots[ oldest ].transferFence );
			if ( tStatus == VK_NOT_READY ) {
				break;
			}
		}
		// Signaled (VK_SUCCESS) or error (e.g. VK_ERROR_DEVICE_LOST): hand off to
		// RetireUploadSlot so retirement or presentation latching runs in one place.
		if ( !VK_Device_RetireUploadSlot( oldest ) ) {
			break;
		}
	}
}

bool VK_Device_IsUploadBatchComplete( uint64_t batch ) {
	if ( batch == 0 ) {
		return true;
	}
	for ( int s = 0; s < VK_UPLOAD_RING_SLOTS; s++ ) {
		const vkUploadSlot_t &slot = vkCtx.uploadSlots[ s ];
		if ( slot.serial == batch && ( slot.open || slot.inFlight ) ) {
			return false;
		}
	}
	return batch <= vkCtx.uploadBatchCompletedSerial;
}

bool VK_Device_WaitUploadBatchSerial( uint64_t batch ) {
	R_RenderThread_Sync( "device" );
	if ( vkCtx.presentationBlocked ) {
		return false;
	}
	if ( VK_Device_IsUploadBatchComplete( batch ) ) {
		return true;
	}
	// If this batch is still open in the active slot, submit it first.
	if ( vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ].open
			&& vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ].serial == batch ) {
		VK_Device_FlushUploadBatch();
		if ( vkCtx.presentationBlocked ) {
			return false;
		}
	}
	while ( !vkCtx.presentationBlocked && !VK_Device_IsUploadBatchComplete( batch ) ) {
		const int oldest = VK_Device_FindOldestInFlightSlot();
		if ( oldest < 0 ) {
			break;
		}
		if ( !VK_Device_RetireUploadSlot( oldest ) ) {
			return false;
		}
	}
	return !vkCtx.presentationBlocked && VK_Device_IsUploadBatchComplete( batch );
}

void VK_Device_FlushUploadBatch( void ) {
	R_RenderThread_Sync( "device" );
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	if ( !slot.open || vkCtx.presentationBlocked ) {
		return;
	}
	if ( slot.ringUsed > 0 && slot.ringAllocation != NULL ) {
		const VkResult flushRes = vmaFlushAllocation( vkCtx.allocator, slot.ringAllocation, 0, slot.ringUsed );
		if ( flushRes != VK_SUCCESS ) {
			slot.open = false;
			VK_Device_SyncUploadSummary();
			VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, flushRes, "upload ring flush" );
			return;
		}
	}
	VkResult res = vkEndCommandBuffer( slot.commandBuffer );
	if ( res == VK_SUCCESS && slot.transferUsed ) {
		res = vkEndCommandBuffer( slot.transferCommandBuffer );
	}
	slot.open = false;
	if ( res != VK_SUCCESS ) {
		VK_Device_SyncUploadSummary();
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, res, "upload command end" );
		return;
	}

	if ( slot.transferUsed ) {
		VkSubmitInfo tsi;
		memset( &tsi, 0, sizeof( tsi ) );
		tsi.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		tsi.commandBufferCount = 1;
		tsi.pCommandBuffers = &slot.transferCommandBuffer;
		tsi.signalSemaphoreCount = 1;
		tsi.pSignalSemaphores = &slot.transferDoneSemaphore;
		res = vkQueueSubmit( vkCtx.transferQueue, 1, &tsi, slot.transferFence );
		if ( res != VK_SUCCESS ) {
			VK_Device_SyncUploadSummary();
			VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, res, "transfer upload batch submit" );
			return;
		}
	}

	const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT
			| VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
			| VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
			| VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
	VkSubmitInfo si;
	memset( &si, 0, sizeof( si ) );
	si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &slot.commandBuffer;
	if ( slot.transferUsed ) {
		si.waitSemaphoreCount = 1;
		si.pWaitSemaphores = &slot.transferDoneSemaphore;
		si.pWaitDstStageMask = &waitStage;
	}
	res = vkQueueSubmit( vkCtx.graphicsQueue, 1, &si, slot.fence );
	if ( res != VK_SUCCESS ) {
		// Device loss does not prove no work was enqueued. Keep staging owned
		// until full shutdown has retired the device instead of freeing it here.
		VK_Device_SyncUploadSummary();
		VK_Device_BlockPresentation( RDP_SUBMIT_FAILED, res, "upload batch submit" );
		return;
	}
	slot.inFlight = true;
	vkCtx.uploadActiveSlot = ( vkCtx.uploadActiveSlot + 1 ) % VK_UPLOAD_RING_SLOTS;
	VK_Device_SyncUploadSummary();
}

bool VK_Device_AllocUploadStaging( VkDeviceSize bytes, VkDeviceSize alignment,
		VkBuffer &outBuffer, VkDeviceSize &outOffset, void *&outMapped ) {
	outBuffer = VK_NULL_HANDLE;
	outOffset = 0;
	outMapped = NULL;
	R_RenderThread_Sync( "device" );
	if ( !VK_Device_UploadReady() || bytes == 0 ) {
		return false;
	}
	const VkDeviceSize align = Max( alignment, (VkDeviceSize)16 );
	vkUploadSlot_t &cur = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	if ( cur.open ) {
		if ( cur.ringCapacity > 0 && cur.ringBuffer != VK_NULL_HANDLE ) {
			const VkDeviceSize off = VK_AlignUpSize( cur.ringUsed, align );
			if ( off + bytes <= cur.ringCapacity ) {
				cur.ringUsed = off + bytes;
				cur.ringAllocs++;
				outBuffer = cur.ringBuffer;
				outOffset = off;
				outMapped = static_cast<byte *>( cur.ringMapped ) + off;
				VK_Device_SyncUploadSummary();
				return true;
			}
			// Flush the full active slot without waiting and rotate to the alternate slot.
			if ( bytes <= cur.ringCapacity ) {
				VK_Device_FlushUploadBatch();
				if ( vkCtx.presentationBlocked ) {
					return false;
				}
			} else {
				return false;
			}
		} else {
			return false;
		}
	}
	if ( !VK_Device_EnsureOpenUploadSlot() ) {
		return false;
	}
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	if ( slot.ringBuffer == VK_NULL_HANDLE || slot.ringMapped == NULL || bytes > slot.ringCapacity ) {
		return false;
	}
	const VkDeviceSize off = VK_AlignUpSize( slot.ringUsed, align );
	if ( off + bytes > slot.ringCapacity ) {
		return false;
	}
	slot.ringUsed = off + bytes;
	slot.ringAllocs++;
	outBuffer = slot.ringBuffer;
	outOffset = off;
	outMapped = static_cast<byte *>( slot.ringMapped ) + off;
	VK_Device_SyncUploadSummary();
	return true;
}

static bool VK_Device_EnsureOpenTransferCmd( vkUploadSlot_t &slot ) {
	if ( slot.transferUsed ) {
		return true;
	}
	if ( !vkCtx.dedicatedTransferQueueActive || slot.transferCommandBuffer == VK_NULL_HANDLE ) {
		return false;
	}
	VkResult res = vkResetCommandBuffer( slot.transferCommandBuffer, 0 );
	if ( res != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, res, "transfer command reset" );
		return false;
	}
	VkCommandBufferBeginInfo cbbi;
	memset( &cbbi, 0, sizeof( cbbi ) );
	cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	res = vkBeginCommandBuffer( slot.transferCommandBuffer, &cbbi );
	if ( res != VK_SUCCESS ) {
		VK_Device_BlockPresentation( RDP_RECORD_FAILED, res, "transfer command begin" );
		return false;
	}
	slot.transferUsed = true;
	return true;
}

bool VK_Device_RecordTransferUpload( vkImmediateRecord_t recordTransfer,
		vkImmediateRecord_t recordAcquire, void *user, uint64_t *acceptedBatch ) {
	R_RenderThread_Sync( "device" );
	if ( !VK_Device_EnsureOpenUploadSlot() ) {
		return false;
	}
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	if ( !VK_Device_EnsureOpenTransferCmd( slot ) ) {
		return false;
	}
	recordTransfer( slot.transferCommandBuffer, user );
	recordAcquire( slot.commandBuffer, user );
	if ( acceptedBatch ) {
		*acceptedBatch = slot.serial;
	}
	if ( slot.ringUsed >= slot.ringCapacity
			|| slot.numOverflow >= VK_MAX_UPLOAD_BATCH_STAGING
			|| ( slot.ringUsed + slot.overflowBytes ) >= VK_UPLOAD_BATCH_BYTE_BUDGET ) {
		VK_Device_FlushUploadBatch();
	}
	return true;
}

bool VK_Device_BatchedTransferUpload( vkImmediateRecord_t recordTransfer,
		vkImmediateRecord_t recordAcquire, void *user,
		VkBuffer staging, VmaAllocation stagingAllocation, VkDeviceSize stagingBytes, uint64_t* acceptedBatch ) {
	R_RenderThread_Sync( "device" );
	if ( !VK_Device_EnsureOpenUploadSlot() ) {
		return false;
	}
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	if ( !VK_Device_EnsureOpenTransferCmd( slot ) ) {
		return false;
	}
	recordTransfer( slot.transferCommandBuffer, user );
	recordAcquire( slot.commandBuffer, user );
	if ( acceptedBatch ) {
		*acceptedBatch = slot.serial;
	}
	if ( staging != VK_NULL_HANDLE ) {
		slot.overflowBuffers[ slot.numOverflow ] = staging;
		slot.overflowAllocations[ slot.numOverflow ] = stagingAllocation;
		slot.numOverflow++;
		slot.overflowBytes += stagingBytes;
		VK_Device_SyncUploadSummary();
	}
	if ( slot.numOverflow >= VK_MAX_UPLOAD_BATCH_STAGING
			|| ( slot.ringUsed + slot.overflowBytes ) >= VK_UPLOAD_BATCH_BYTE_BUDGET ) {
		VK_Device_FlushUploadBatch();
	}
	return true;
}

bool VK_Device_RecordUpload( vkImmediateRecord_t record, void *user, uint64_t *acceptedBatch ) {
	R_RenderThread_Sync( "device" );
	if ( !VK_Device_EnsureOpenUploadSlot() ) {
		return false;
	}
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	record( slot.commandBuffer, user );
	if ( acceptedBatch ) {
		*acceptedBatch = slot.serial;
	}
	if ( slot.ringUsed >= slot.ringCapacity
			|| slot.numOverflow >= VK_MAX_UPLOAD_BATCH_STAGING
			|| ( slot.ringUsed + slot.overflowBytes ) >= VK_UPLOAD_BATCH_BYTE_BUDGET ) {
		VK_Device_FlushUploadBatch();
	}
	return true;
}

bool VK_Device_BatchedUpload( vkImmediateRecord_t record, void *user,
		VkBuffer staging, VmaAllocation stagingAllocation, VkDeviceSize stagingBytes, uint64_t* acceptedBatch ) {
	R_RenderThread_Sync( "device" );
	if ( !VK_Device_EnsureOpenUploadSlot() ) {
		return false;
	}
	vkUploadSlot_t &slot = vkCtx.uploadSlots[ vkCtx.uploadActiveSlot ];
	record( slot.commandBuffer, user );
	if ( acceptedBatch ) {
		*acceptedBatch = slot.serial;
	}

	if ( staging != VK_NULL_HANDLE ) {
		slot.overflowBuffers[ slot.numOverflow ] = staging;
		slot.overflowAllocations[ slot.numOverflow ] = stagingAllocation;
		slot.numOverflow++;
		slot.overflowBytes += stagingBytes;
		VK_Device_SyncUploadSummary();
	}
	if ( slot.numOverflow >= VK_MAX_UPLOAD_BATCH_STAGING
			|| ( slot.ringUsed + slot.overflowBytes ) >= VK_UPLOAD_BATCH_BYTE_BUDGET ) {
		VK_Device_FlushUploadBatch();
	}
	return true;
}

/*
====================
VK_Device_DeferDestroy / VK_Device_FlushDeferredDestroys
====================
*/
void VK_Device_DeferDestroy( VkImage image, VkImageView view, VkBuffer buffer, VmaAllocation allocation,
		VkImageView secondaryView ) {
	R_RenderThread_Sync( "device" );
	if ( image == VK_NULL_HANDLE && view == VK_NULL_HANDLE && secondaryView == VK_NULL_HANDLE
			&& buffer == VK_NULL_HANDLE && allocation == NULL ) {
		return;
	}
	const int slot = vkCtx.recordingSlot;
	vkDeferredDestroy_t entry;
	entry.image = image;
	entry.view = view;
	entry.secondaryView = secondaryView;
	entry.buffer = buffer;
	entry.allocation = allocation;
	if ( vkCtx.numDeferredDestroys[ slot ] < VK_MAX_DEFERRED_DESTROYS ) {
		vkCtx.deferredDestroys[ slot ][ vkCtx.numDeferredDestroys[ slot ]++ ] = entry;
	} else {
		// Overflow follows the same slot fence as the fixed queue. Waiting for
		// the device here would not submit or protect the current frame.
		vkDeferredDestroyOverflow[ slot ].Append( entry );
	}
	const int slotTotal = vkCtx.numDeferredDestroys[ slot ] + vkDeferredDestroyOverflow[ slot ].Num();
	if ( slotTotal > vkDeferredDestroyPeakSlot ) {
		vkDeferredDestroyPeakSlot = slotTotal;
	}
}

void VK_Device_FlushDeferredDestroys( int slot ) {
	// An open or still-in-flight upload batch may reference images this slot
	// is about to release; the slot fence does not cover it, because an open
	// batch is not submitted yet and a polled in-flight batch may still be
	// executing on the GPU. Submit and retire it before destroying anything.
	if ( vkCtx.numDeferredDestroys[ slot ] > 0
			|| vkDeferredDestroyOverflow[ slot ].Num() > 0 ) {
		if ( vkCtx.uploadBatchOpen ) {
			VK_Device_FlushUploadBatch();
		}
		if ( vkCtx.uploadBatchInFlight ) {
			VK_Device_WaitUploadBatch();
		}
	}
	const int fixedCount = vkCtx.numDeferredDestroys[ slot ];
	const int totalCount = fixedCount + vkDeferredDestroyOverflow[ slot ].Num();
	for ( int i = 0; i < totalCount; i++ ) {
		const vkDeferredDestroy_t &entry = i < fixedCount
				? vkCtx.deferredDestroys[ slot ][ i ] : vkDeferredDestroyOverflow[ slot ][ i - fixedCount ];
		if ( entry.view != VK_NULL_HANDLE ) {
			vkDestroyImageView( vkCtx.device, entry.view, NULL );
		}
		if ( entry.secondaryView != VK_NULL_HANDLE && entry.secondaryView != entry.view ) {
			vkDestroyImageView( vkCtx.device, entry.secondaryView, NULL );
		}
		if ( entry.image != VK_NULL_HANDLE && vkCtx.allocator != NULL ) {
			vmaDestroyImage( vkCtx.allocator, entry.image, entry.allocation );
		} else if ( entry.buffer != VK_NULL_HANDLE && vkCtx.allocator != NULL ) {
			vmaDestroyBuffer( vkCtx.allocator, entry.buffer, entry.allocation );
		}
	}
	vkDeferredDestroyFlushedTotal += (uint64_t)totalCount;
	vkCtx.numDeferredDestroys[ slot ] = 0;
	vkDeferredDestroyOverflow[ slot ].Clear();
}

static int vkDebugLabelDepth = 0;

void VK_Debug_SetObjectName( VkObjectType type, uint64_t handle, const char *name ) {
	if ( !vkCtx.debugUtilsEnabled || vkCtx.device == VK_NULL_HANDLE || handle == 0
			|| name == NULL || name[ 0 ] == '\0' || vkSetDebugUtilsObjectNameEXT == NULL ) {
		return;
	}
	VkDebugUtilsObjectNameInfoEXT info;
	memset( &info, 0, sizeof( info ) );
	info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
	info.objectType = type;
	info.objectHandle = handle;
	info.pObjectName = name;
	vkSetDebugUtilsObjectNameEXT( vkCtx.device, &info );
}

bool VK_Debug_BeginLabel( VkCommandBuffer cmd, const char *name, float r, float g, float b, float a ) {
	if ( !vkCtx.debugUtilsEnabled || cmd == VK_NULL_HANDLE || name == NULL || name[ 0 ] == '\0'
			|| vkCmdBeginDebugUtilsLabelEXT == NULL || vkCmdEndDebugUtilsLabelEXT == NULL ) {
		return false;
	}
	VkDebugUtilsLabelEXT label;
	memset( &label, 0, sizeof( label ) );
	label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
	label.pLabelName = name;
	label.color[ 0 ] = r;
	label.color[ 1 ] = g;
	label.color[ 2 ] = b;
	label.color[ 3 ] = a;
	vkCmdBeginDebugUtilsLabelEXT( cmd, &label );
	++vkDebugLabelDepth;
	return true;
}

void VK_Debug_EndLabel( VkCommandBuffer cmd ) {
	if ( vkDebugLabelDepth <= 0 || !vkCtx.debugUtilsEnabled || cmd == VK_NULL_HANDLE
			|| vkCmdEndDebugUtilsLabelEXT == NULL ) {
		return;
	}
	vkCmdEndDebugUtilsLabelEXT( cmd );
	--vkDebugLabelDepth;
}

void VK_Debug_InsertLabel( VkCommandBuffer cmd, const char *name, float r, float g, float b, float a ) {
	if ( !vkCtx.debugUtilsEnabled || cmd == VK_NULL_HANDLE || name == NULL || name[ 0 ] == '\0'
			|| vkCmdInsertDebugUtilsLabelEXT == NULL ) {
		return;
	}
	VkDebugUtilsLabelEXT label;
	memset( &label, 0, sizeof( label ) );
	label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
	label.pLabelName = name;
	label.color[ 0 ] = r;
	label.color[ 1 ] = g;
	label.color[ 2 ] = b;
	label.color[ 3 ] = a;
	vkCmdInsertDebugUtilsLabelEXT( cmd, &label );
}

void VK_Debug_CloseOpenLabels( VkCommandBuffer cmd ) {
	if ( !vkCtx.debugUtilsEnabled || cmd == VK_NULL_HANDLE || vkCmdEndDebugUtilsLabelEXT == NULL ) {
		vkDebugLabelDepth = 0;
		return;
	}
	while ( vkDebugLabelDepth > 0 ) {
		vkCmdEndDebugUtilsLabelEXT( cmd );
		--vkDebugLabelDepth;
	}
}

#endif /* OPENQ4_RENDERER_VK_MODULE */
