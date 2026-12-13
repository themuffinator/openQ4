// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VULKANDEVICE_H__
#define __VULKANDEVICE_H__

/*
===============================================================================

	Persistent Vulkan device + swapchain context (Phase C,
	docs/dev/archive/2026-10-18/plans/2026-07-17-vulkan-phase-c.md).

	Owns the instance, surface (created through the engine's window
	services), physical/logical device, queues, VMA allocator, swapchain,
	and the frames-in-flight synchronization. Phase C drives it to an
	animated clear; later phases attach the real draw path.

===============================================================================
*/

#include "volk.h"
#include "VulkanDeviceSelection.h"
#include "VulkanRecreateAccounting.h"
#include "../DisplayPresentation.h"

// VMA handles as opaque forward declarations; TUs that call VMA include
// vk_mem_alloc.h themselves (with the PCH-poison compensations)
struct VmaAllocator_T;
typedef struct VmaAllocator_T *VmaAllocator;
struct VmaAllocation_T;
typedef struct VmaAllocation_T *VmaAllocation;

struct renderWindowServices_s;

// per-slot frame synchronization (frames in flight)
static const int VK_FRAMES_IN_FLIGHT = 2;

// vkCmdSetScissor for view-derived rectangles. A tiled capture shifts its
// views by tr.viewportOffset, as OpenGL does, so their rectangles can start
// left of or above the attachment; Vulkan forbids negative scissor offsets,
// so the part outside is cut off, which rasterizes exactly the same pixels.
static inline void vkCmdSetScissorClamped( VkCommandBuffer cmd, uint32_t firstScissor,
		uint32_t scissorCount, const VkRect2D *scissors ) {
	VkRect2D clamped[ 4 ];
	if ( scissorCount == 0 || scissorCount > 4 ) {
		vkCmdSetScissor( cmd, firstScissor, scissorCount, scissors );
		return;
	}
	for ( uint32_t i = 0; i < scissorCount; ++i ) {
		VkRect2D rect = scissors[ i ];
		if ( rect.offset.x < 0 ) {
			const uint32_t cut = static_cast<uint32_t>( -static_cast<int64_t>( rect.offset.x ) );
			rect.extent.width = rect.extent.width > cut ? rect.extent.width - cut : 0;
			rect.offset.x = 0;
		}
		if ( rect.offset.y < 0 ) {
			const uint32_t cut = static_cast<uint32_t>( -static_cast<int64_t>( rect.offset.y ) );
			rect.extent.height = rect.extent.height > cut ? rect.extent.height - cut : 0;
			rect.offset.y = 0;
		}
		clamped[ i ] = rect;
	}
	vkCmdSetScissor( cmd, firstScissor, scissorCount, clamped );
}

// Explicit startup fault injection, inactive during normal rendering.
bool VK_Device_InjectStartupFailure( int stage );

// deferred GPU-object destruction: resources retired while their frame may
// still be in flight are queued per slot and destroyed once that slot's
// fence has been waited on
typedef struct vkDeferredDestroy_s {
	VkImage				image;
	VkImageView			view;
	VkImageView			secondaryView;
	VkBuffer			buffer;
	VmaAllocation		allocation;
} vkDeferredDestroy_t;

static const int VK_MAX_DEFERRED_DESTROYS = 512;

// staging buffers a single upload batch may own before it is force-flushed
static const int VK_MAX_UPLOAD_BATCH_STAGING = 1024;
// double-buffered persistently mapped staging ring (2 x 32 MiB)
static const int VK_UPLOAD_RING_SLOTS = 2;
static const VkDeviceSize VK_UPLOAD_RING_SLOT_BYTES = 32u << 20;

typedef struct vkUploadSlot_s {
	VkCommandBuffer		commandBuffer;
	VkFence				fence;
	VkCommandBuffer		transferCommandBuffer;
	VkFence				transferFence;
	VkSemaphore			transferDoneSemaphore;
	bool				transferUsed;
	VkBuffer			ringBuffer;
	VmaAllocation		ringAllocation;
	void *				ringMapped;
	VkDeviceSize		ringCapacity;
	VkDeviceSize		ringUsed;
	int					ringAllocs;
	uint64_t			serial;
	bool				open;
	bool				inFlight;
	int					numOverflow;
	VkDeviceSize		overflowBytes;
	VkBuffer			overflowBuffers[ VK_MAX_UPLOAD_BATCH_STAGING ];
	VmaAllocation		overflowAllocations[ VK_MAX_UPLOAD_BATCH_STAGING ];
} vkUploadSlot_t;

// Per-image objects are indexed by the acquired image index. A swapchain the
// driver creates with more images than this fails closed instead.
static const uint32_t VK_MAX_SWAPCHAIN_IMAGES = 16;

typedef struct vkDeviceContext_s {
	bool				initialized;
	// A failed post-acquire operation may leave semaphores signaled or queue
	// state unknown. Never reuse them or wait an unsubmitted frame fence;
	// only a new full device lifetime releases this latch.
	bool				presentationBlocked;
	// The automatic renderer restart for a latched device has been queued.
	bool				presentationRecoveryQueued;
	// The surface reported a zero extent (minimized); swapchain recreation
	// waits for a real size instead of idling the device every attempt.
	bool				surfaceExtentZero;
	// The surface takes its size from the swapchain (currentExtent 0xFFFFFFFF,
	// as on Wayland): no OUT_OF_DATE follows a resize, so the swap-time window
	// poll has to rebuild the swapchain (VulkanWindowReconcile.h).
	bool				surfaceExtentWindowDriven;
	// A surface query or swapchain create reported VK_ERROR_SURFACE_LOST_KHR;
	// the next recreation rebuilds the surface first.
	bool				surfaceLost;

	VkInstance			instance;
	// OpenXR's runtime created the instance and the device (render API 32
	// module services), on the GPU the headset renders with
	bool				instanceFromVR;
	bool				deviceFromVR;
	bool				debugUtilsEnabled;
	VkDebugUtilsMessengerEXT debugMessenger;
	VkSurfaceKHR		surface;
	VkPhysicalDevice	physicalDevice;
	// enumeration index of the admitted device (r_vkDevice uses the same order)
	uint32_t			physicalDeviceIndex;
	char				physicalDeviceId[33];
	VkPhysicalDeviceProperties deviceProperties;
	// VkDriverId of the selected device (0 until its driver properties are read)
	int					driverID;
	// Fixed for the device lifetime. Zero retains the driver's native pattern.
	// All multisample pipelines and depth-image transitions use the same pattern.
	VkSampleCountFlags sampleLocationCounts;
	bool				depthClampSupported;
	bool				shaderViewportIndexLayer;	// a vertex shader may write gl_Layer
	// Clip-space z follows OpenGL's [-w, w] in hardware
	// (VK_EXT_depth_clip_control negativeOneToOne on every graphics pipeline):
	// projections are then used unmodified, and window depth rounds exactly as
	// glDepthRange(0, 1) does. Fixed for the device lifetime.
	bool				depthClipNegativeOneToOne;
	bool				depthBoundsSupported;
	// Opt-in diagnostic feature, fixed for the device lifetime.
	bool				pipelineStatisticsEnabled;
	// line widths and point sizes other than 1, for the debug tools
	// (glLineWidth / glPointSize); both optional, 1 when missing
	bool				wideLinesSupported;
	// polygonMode LINE: only the r_showShadows wireframe uses it.
	bool				fillModeNonSolidSupported;
	bool				largePointsSupported;
	// Vulkan Portability (MoltenVK on macOS): the device is a portability
	// implementation whose optional subset features must be honored instead of
	// assumed. False on native drivers, where the whole subset reads as
	// supported.
	bool				portabilitySubset;
	bool				portabilityImageViewFormatSwizzle;
	bool				portabilityMutableComparisonSamplers;
	bool				portabilitySamplerMipLodBias;
	bool				samplerAnisotropySupported;
	bool				textureCompressionBCSupported;
	// VK_EXT_memory_budget is enabled and VMA reads the driver's heap budgets
	// (the texture video-memory budget in vk_Image.cpp); otherwise VMA
	// estimates 80% of each heap against its own allocations.
	bool				memoryBudgetEnabled;
	// Windows: VK_KHR_get_surface_capabilities2 is enabled on the instance, and
	// VK_EXT_full_screen_exclusive on the device, so each swapchain refuses
	// driver-chosen exclusive control outside Exclusive Fullscreen.
	bool				surfaceCapabilities2;
	bool				fullScreenExclusiveControl;
	// VK_FORMAT_R5G6B5_UNORM_PACK16 backs the light projection/falloff cookies.
	// Metal only exposes the packed 16-bit formats on Apple GPUs, so this is
	// probed and the image path widens to RGBA8 when it is missing.
	bool				packed565Supported;
	// --- Vulkan ray tracing (RT-01 / RT-02) ---
	bool				bufferDeviceAddressEnabled;
	bool				descriptorIndexingEnabled;
	bool				scalarBlockLayoutEnabled;
	bool				rayTracingSupported;
	bool				rayTracingPipelineSupported;
	bool				rayTracingMaintenance1Supported;
	bool				rayTracingPositionFetchSupported;
	bool				rtSubgroupBallotSupported;
	VkFormat			rtBlueNoiseFormat;
	VkFormat			rtDepthFormat;
	uint32_t			rtMinScratchAlignment;
	uint64_t			rtMaxInstanceCount;
	uint64_t			rtMaxPrimitiveCount;
	uint64_t			rtMaxGeometryCount;
	uint32_t			rtMaxBindlessImages;
	uint32_t			rtMaxStorageBufferRange;
	char				rayTracingUnavailableReason[ 128 ];
	VkDevice			device;
	uint32_t			graphicsQueueFamily;	// also the present family (required)
	uint32_t			graphicsTimestampValidBits;
	VkQueue				graphicsQueue;
	uint32_t			transferQueueFamily;
	VkQueue				transferQueue;
	VkCommandPool		transferCommandPool;
	bool				dedicatedTransferQueueActive;

	VkSwapchainKHR		swapchain;
	// The format every frame is composed in: display-referred SDR, whatever is
	// presented. Pipelines, captures and the VR mirror are built for it.
	VkFormat			swapchainFormat;
	VkExtent2D			swapchainExtent;
	VkPresentModeKHR	presentMode;
	uint32_t			swapchainImageCount;
	VkImage				swapchainImages[ VK_MAX_SWAPCHAIN_IMAGES ];
	VkImageView			swapchainViews[ VK_MAX_SWAPCHAIN_IMAGES ];
	bool				swapchainTransferSrc;
	bool				swapchainTransferDst;
	// True when the device exposes a HOST_VISIBLE | DEVICE_LOCAL heap large
	// enough (>512 MiB, i.e. ReBAR or UMA) for direct host-mapped geometry
	// rings and resident static geometry without starving a 256 MiB PCIe BAR.
	bool				largeHostVisibleDeviceLocal;
	// Throttle repeated VK_SUBOPTIMAL_KHR extent-query IPC round-trips when a
	// surface stays persistently suboptimal at an unchanged extent (X11/Win32).
	int					suboptimalUnchangedCheckMs;
	// A hidden window (r_hiddenWindow) is never displayed, so its frames skip
	// the presentation engine: each renders into its frame slot's offscreen
	// image, which screenshots read as they read a swapchain image, and is
	// neither acquired nor presented. With the display off (modern standby, a
	// sleeping monitor) a hidden window's engine handed images back only every
	// quarter to whole second, and an acquire often waited out its timeout.
	// The swapchain is still created and recreated, unused, so present-mode
	// requests and reports behave as before. These images live and die with
	// it; r_vkHiddenWindowPresent 1 presents hidden frames again.
	bool				offscreenFrames;
	VkImage				offscreenImages[ VK_FRAMES_IN_FLIGHT ];
	VkImageView			offscreenViews[ VK_FRAMES_IN_FLIGHT ];
	VmaAllocation		offscreenAllocations[ VK_FRAMES_IN_FLIGHT ];

	// --- HDR display output (VK-08) ---
	// VK_EXT_swapchain_colorspace is enabled on the instance, so the surface
	// lists its HDR10 and scRGB formats; VK_EXT_hdr_metadata on the device.
	bool				swapchainColorspace;
	bool				hdrMetadata;
	// The swapchain's own format and colour space. They differ from
	// swapchainFormat only while hdrOutput is set: frames then compose into
	// this slot's SDR composition image exactly as they compose into an SDR
	// swapchain image, and the output pass (VK_HDROutput_Encode) writes the
	// presented image from it. Screenshots, save previews and video frames keep
	// reading the composition, so captures are the SDR presentation.
	bool				hdrOutput;
	VkFormat			presentFormat;
	VkColorSpaceKHR		presentColorSpace;
	// r_hdrOutput 2 in a hidden window whose surface lists no HDR colour space:
	// nothing is presented there, so the output pass still runs, for the
	// requested encoding, into the stand-in images, while the unused swapchain
	// stays SDR. It lets the whole path run on a machine without an HDR display.
	bool				hdrStandIn;
	VkImage				compositionImages[ VK_FRAMES_IN_FLIGHT ];
	VkImageView			compositionViews[ VK_FRAMES_IN_FLIGHT ];
	VmaAllocation		compositionAllocations[ VK_FRAMES_IN_FLIGHT ];
	// Advances with every new set of composition images: a recreated view can
	// reuse a destroyed one's handle, so whoever caches a view compares this.
	unsigned int		compositionGeneration;
	// A hidden window presents nothing; its output pass writes these stand-ins
	// for the presented image, which rendererVulkanHDROutputCapture reads.
	VkImage				hdrProbeImages[ VK_FRAMES_IN_FLIGHT ];
	VkImageView			hdrProbeViews[ VK_FRAMES_IN_FLIGHT ];
	VmaAllocation		hdrProbeAllocations[ VK_FRAMES_IN_FLIGHT ];
	// What the swapchain was created for; a difference recreates it.
	int					hdrRequest;				// r_hdrOutput
	int					hdrFormatRequest;		// r_hdrOutputFormat
	unsigned int		hdrDisplayGeneration;	// renderDisplayHDRState_t::generation
	bool				hdrSurfaceHDR10, hdrSurfaceScRGB;
	bool				hdrDisplayOn;
	float				hdrDisplayWhiteNits;	// the operating system's SDR white; 0 = unknown
	float				hdrDisplayPeakNits;		// the display's reported peak; 0 = unknown
	float				hdrMetadataPeakNits;	// peak last sent with VK_EXT_hdr_metadata
	float				hdrMetadataPaperWhiteNits; // paper white last sent with VK_EXT_hdr_metadata
	const char *		hdrReason;				// why the output is SDR, or "active"

	VkCommandPool		commandPool;
	VkCommandBuffer		commandBuffers[ VK_FRAMES_IN_FLIGHT ];
	VkSemaphore			acquireSemaphores[ VK_FRAMES_IN_FLIGHT ];
	// one render-finished semaphore per swapchain image: present may still
	// read the semaphore of an image the acquire slot has already recycled
	VkSemaphore			renderFinishedSemaphores[ VK_MAX_SWAPCHAIN_IMAGES ];
	VkFence				frameFences[ VK_FRAMES_IN_FLIGHT ];
	int					frameSlot;
	// Slot whose command buffer is currently recording. frameSlot advances
	// when a slot is claimed, so mid-frame resource retirement must use
	// this value to remain behind the recording frame's fence.
	int					recordingSlot;

	// requested swap interval the swapchain was created with; a change
	// triggers recreation at the next present
	int					swapInterval;
	// A typed device request owns its interval until the configured CVar value
	// changes. Loading-screen invalidation is not an explicit configuration edit.
	bool				strictSwapInterval;
	int					strictSwapIntervalValue;
	int					strictSwapIntervalCvar;

	// Driver-owned pipeline blob, seeded from and written back to a
	// disposable fs_savepath cache so a session does not re-compile every
	// pipeline the last one already built.
	VkPipelineCache		pipelineCache;
	// Creation cost since the blob was last written, and for the whole device.
	int					pipelineCreationsSincePersist;
	uint64				pipelineCreateMicrosecondsSincePersist;
	uint64				pipelineCreateMaxMicrosecondsSincePersist;
	int					pipelineSlowCreationsSincePersist;
	int					pipelineCreations;
	uint64				pipelineCreateMicroseconds;
	uint64				pipelineCreateMaxMicroseconds;
	int					pipelineSlowCreations;
	size_t				pipelineCacheBytes;	// size of the blob last read or written
	int					lastPipelineCreationMs;		// Sys_Milliseconds of the newest creation
	int					lastPipelineCachePersistMs;	// Sys_Milliseconds of the last blob write

	// --- Phase D ---
	VmaAllocator		allocator;

	// --- Phase E ---
	// per-frame-slot depth/stencil attachment (two frames can overlap on the
	// GPU, so a single shared depth image would race); recreated with the
	// swapchain, transient contents (cleared per 3D view, never stored)
	VkFormat			depthFormat;			// probed D24S8 or D32S8
	// depthFormat supports TRANSFER_SRC, so the depth images (and the VR depth
	// targets, which share the format) may be copy sources. False only when
	// neither candidate offers it together with attachment use.
	bool				depthTransferSrc;
	// Shadow maps need attachment + sampled-image + tile-transfer support.
	// Keep their format independent from the main depth/stencil attachment so
	// depth-only fallbacks remain available on devices with narrower support.
	VkFormat			shadowDepthFormat;
	bool				shadowDepthHasStencil;
	bool				shadowDepthFilterLinear;
	VkImage				depthImages[ VK_FRAMES_IN_FLIGHT ];
	VkImageView			depthViews[ VK_FRAMES_IN_FLIGHT ];
	VmaAllocation		depthAllocations[ VK_FRAMES_IN_FLIGHT ];

	// double-buffered batched upload path: uploads record into the active slot's
	// command buffer using its persistently mapped 32 MiB staging ring (with
	// overflow transient buffers for oversized or legacy callers). Flushing
	// submits the active slot without blocking and rotates to the alternate slot.
	vkUploadSlot_t		uploadSlots[ VK_UPLOAD_RING_SLOTS ];
	int					uploadActiveSlot;
	uint64_t            uploadBatchSerial, uploadBatchCompletedSerial;
	bool				uploadBatchOpen;		// active slot has commands recorded, not yet submitted
	bool				uploadBatchInFlight;	// any slot is submitted and not yet retired
	int					numUploadBatchPending;
	VkDeviceSize		uploadBatchPendingBytes;
	int					numUploadBatchInFlight;

	vkDeferredDestroy_t	deferredDestroys[ VK_FRAMES_IN_FLIGHT ][ VK_MAX_DEFERRED_DESTROYS ];
	int					numDeferredDestroys[ VK_FRAMES_IN_FLIGHT ];
} vkDeviceContext_t;

// the module-wide device context; valid while initialized is true
extern vkDeviceContext_t vkCtx;

bool VK_Device_SampleLocations( VkSampleCountFlagBits samples, VkSampleLocationsInfoEXT &info );

// resolves the Vulkan library into volk exactly the way SDL will for the
// surface (SDL_VULKAN_LIBRARY, the bundled MoltenVK, then the system loader);
// the bring-up probe shares it so both load the same image
bool	VK_Device_InitLoader( void );

// What one VK_Device_Init attempt reached. A failure after admission belongs
// to that adapter, so automatic selection may resume after it; a failure before
// admission (loader, instance, surface, no candidate) is not specific to a GPU.
typedef struct vkDeviceAttempt_s {
	bool				admitted;
	bool				automatic;		// no diagnostic index or explicit UUID preference
	uint32_t			index;
	char				deviceName[ VK_MAX_PHYSICAL_DEVICE_NAME_SIZE ];
} vkDeviceAttempt_t;

// full bring-up through the window services: instance (+validation when
// r_vkValidation), surface, device selection honoring r_vkDevice, queues,
// swapchain, per-frame sync. firstCandidate is a high-performance preference rank.
// Returns false with everything torn down on any failure so the loader's
// fail-closed ladder stays reachable; attempt says how far it got.
bool	VK_Device_Init( const renderWindowServices_s *windowServices, uint32_t firstCandidate,
			vkDeviceAttempt_t &attempt );
void	VK_Device_Shutdown( void );
// Startup only: tears down an adapter that failed after admission without
// writing its pipeline cache, so the next candidate starts from a clean slate.
void	VK_Device_AbandonAdapter( void );

// recreates the swapchain (resize / OUT_OF_DATE / swap-interval change);
// reads the current window pixel size through the services
bool	VK_Device_RecreateSwapchainForReason( vkRecreateReason_t reason );
bool	VK_Device_RecreateSwapchain( void );
void	VK_Device_PrintSwapchainInfo( void );
uint64_t VK_Device_TakeRecreateCounts( uint64_t outCounts[ VK_RECREATE_REASON_COUNT ] );
// VK_ERROR_SURFACE_LOST_KHR: rebuild the surface and swapchain in place;
// latches presentation when the window can no longer provide a surface.
bool	VK_Device_RecoverSurface( void );
// Once per frame: queue the automatic renderer restart a latched device
// needs, within a per-session budget (see VK_Device_BlockPresentation).
void	VK_Device_ServicePresentationRecovery( void );
// The surface's current extent differs from the swapchain's.
bool	VK_Device_SurfaceExtentChanged( void );
int		VK_Device_RequestedSwapInterval( void );
// HDR display output: the request (r_hdrOutput, r_hdrOutputFormat) or the
// display's HDR state differs from what the swapchain was created for.
bool	VK_Device_HDROutputChanged( void );
// SDR white and the display peak the output pass targets, in nits, from the
// player's settings or else the display; live, no swapchain recreation.
void	VK_Device_HDROutputLevels( float &paperWhiteNits, float &peakNits );
// Sends the mastering metadata again when the targeted peak has changed.
void	VK_Device_UpdateHDRMetadata( void );
void	VK_Device_PrintHDROutputInfo( void );
void	VK_Device_BlockPresentation( renderDisplayOutcome_t outcome, VkResult error, const char *operation );

// Accounts one ordinary indexed draw the way the OpenGL backend's
// RB_DrawElementsWithCounters does, so both backends report the same
// workload. Shadow-volume draws keep their own c_shadow* counters, which
// is also what GL does, so they must not be passed here.
void	VK_Device_CountDrawIndexed( int indexCount, int vertexCount );
// The index count a surface's draw submits: all of it, or one triangle under
// r_singleTriangle, as RB_DrawElementsWithCounters draws on OpenGL (the
// benchmark command's "single tri" row measures the frame without its fill).
uint32_t	VK_Device_DrawIndexCount( int numIndexes );

// per-heap VMA usage, budget and live allocations (gfxInfo,
// rendererVulkanMemoryInfo)
void	VK_Device_PrintMemoryInfo( void );

// Pipelines are created synchronously at first use, so their creation time is
// time the frame that first draws a state combination waits. Every
// vkCreate*Pipelines call reports its duration here.
void	VK_Device_RecordPipelineCreation( uint64 microseconds );
// Writes the pipeline cache blob back to fs_savepath through a staged file and
// an atomic replace (a crash mid-write never leaves a truncated blob), and logs
// what was created since the last write. Called at shutdown and before each
// level load, so a session that does not exit cleanly keeps what earlier maps
// compiled.
void	VK_Device_PersistPipelineCache( const char *reason );
// Main thread, render thread joined, once per frame: persists new pipelines
// once creation has been quiet for a few seconds, at most every half minute.
// Android and iOS end an app by killing it, which skips the shutdown write.
void	VK_Device_CheckpointPipelineCache( void );
void	VK_Device_PrintPipelineInfo( void );

// Presented-frame timing (r_vkPresentTiming, VK_KHR_present_wait): the id to
// chain on the next present (0 = none, timing is off or between swapchains),
// and the report that the present carrying it was queued.
uint64_t	VK_PresentTiming_NextId( void );
void		VK_PresentTiming_Presented( uint64_t id );

// Called before each frame's acquisition. r_vkPresentationFailureTest 3 takes
// every swapchain image the presentation engine would hand out, as a display
// that is off withholds them; clearing the drill rebuilds the swapchain to
// return them. False when that rebuild fails.
bool	VK_Device_ServiceWithheldImages( void );
// Main thread, after joining a frame: service window/surface recovery that the
// worker requested. A failed acquire never calls SDL from the render thread.
void	VK_Device_CompleteThreadedRecovery( void );

typedef void ( *vkImmediateRecord_t )( VkCommandBuffer cmd, void *user );
// true when the upload ring/command buffers are ready to accept commands
bool	VK_Device_UploadReady( void );
// allocates an aligned slice from the active persistently mapped upload ring
// slot (rotating slots without blocking when full). Returns false if bytes
// exceeds the ring slot capacity or no persistent ring is available.
bool	VK_Device_AllocUploadStaging( VkDeviceSize bytes, VkDeviceSize alignment,
			VkBuffer &outBuffer, VkDeviceSize &outOffset, void *&outMapped );
// records upload commands into the open upload batch (opening one if needed)
// for callers that staged data into the persistent upload ring.
bool	VK_Device_RecordUpload( vkImmediateRecord_t record, void *user,
			uint64_t *acceptedBatch = nullptr );
// records a dedicated transfer-queue upload paired with a graphics-queue
// ownership-acquire barrier in the same double-buffered ring slot.
bool	VK_Device_RecordTransferUpload( vkImmediateRecord_t recordTransfer,
			vkImmediateRecord_t recordAcquire, void *user, uint64_t *acceptedBatch = nullptr );
// records upload commands into the shared upload command buffer, opening a
// batch if none is open (recycling any in-flight batch first). On true the
// batch takes ownership of the staging buffer/allocation; the commands reach
// the GPU before the next frame or clear-frame submission. Returns false
// without recording when no device/upload command buffer exists.
bool	VK_Device_BatchedUpload( vkImmediateRecord_t record, void *user,
			VkBuffer staging, VmaAllocation stagingAllocation, VkDeviceSize stagingBytes, uint64_t* acceptedBatch = nullptr );
bool	VK_Device_BatchedTransferUpload( vkImmediateRecord_t recordTransfer,
			vkImmediateRecord_t recordAcquire, void *user,
			VkBuffer staging, VmaAllocation stagingAllocation, VkDeviceSize stagingBytes, uint64_t* acceptedBatch = nullptr );
// submits the open upload batch (if any) without a CPU wait; must run before
// every queue submission so consuming work executes after its uploads
void	VK_Device_FlushUploadBatch( void );
// waits out all submitted upload batches in FIFO order and releases their
// transient staging buffers; must run before deferred destroys and teardown
void	VK_Device_WaitUploadBatch( void );
// non-blocking poll: retires finished upload batches in FIFO order without
// stalling the CPU when an upload slot is still executing on the GPU
void	VK_Device_PollUploadBatch( void );
// returns true once the specified upload batch serial has retired on the GPU
bool	VK_Device_IsUploadBatchComplete( uint64_t batch );
// flushes if open and waits until the specified upload batch serial retires
bool	VK_Device_WaitUploadBatchSerial( uint64_t batch );

// queues GPU objects for destruction once the current frame slot's fence
// has cycled; any handle may be VK_NULL_HANDLE
void	VK_Device_DeferDestroy( VkImage image, VkImageView view, VkBuffer buffer, VmaAllocation allocation,
			VkImageView secondaryView = VK_NULL_HANDLE );

// drains the destroy queue for a slot whose fence has just been waited on
void	VK_Device_FlushDeferredDestroys( int slot );

// VK_EXT_debug_utils object naming and command-buffer region labels (VK-07).
// Safe no-ops whenever the extension is unavailable.
void	VK_Debug_SetObjectName( VkObjectType type, uint64_t handle, const char *name );
bool	VK_Debug_BeginLabel( VkCommandBuffer cmd, const char *name,
			float r = 0.25f, float g = 0.55f, float b = 0.85f, float a = 1.0f );
void	VK_Debug_EndLabel( VkCommandBuffer cmd );
void	VK_Debug_InsertLabel( VkCommandBuffer cmd, const char *name,
			float r = 0.55f, float g = 0.55f, float b = 0.55f, float a = 1.0f );
void	VK_Debug_CloseOpenLabels( VkCommandBuffer cmd );

class vkDebugLabelScope {
public:
	vkDebugLabelScope( VkCommandBuffer cmd, const char *name,
			float r = 0.25f, float g = 0.55f, float b = 0.85f, float a = 1.0f )
		: buffer( cmd ), active( vkCtx.debugUtilsEnabled && VK_Debug_BeginLabel( cmd, name, r, g, b, a ) ) {}
	~vkDebugLabelScope() { End(); }
	void End() {
		if ( active ) {
			VK_Debug_EndLabel( buffer );
			active = false;
		}
	}
	vkDebugLabelScope( const vkDebugLabelScope & ) = delete;
	vkDebugLabelScope &operator=( const vkDebugLabelScope & ) = delete;
private:
	VkCommandBuffer buffer;
	bool active;
};

#endif /* !__VULKANDEVICE_H__ */
