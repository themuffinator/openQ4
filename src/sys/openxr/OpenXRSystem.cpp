// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//

/*
===============================================================================

	OpenXR virtual reality.

	One OpenXR session drives presentation, tracking and controller input:

	- The session binds to the renderer's OpenGL, OpenGL ES (Android) or
	  Vulkan device (idRenderSystem::GetVRGraphicsBinding). It opens after the renderer
	  reports a live device and closes before the device is destroyed, so a
	  vid_restart or renderer shutdown never pulls a context out from under
	  the runtime.
	- BeginFrame/EndFrame bracket every presented screen update. xrWaitFrame
	  paces the main loop; the eye and virtual-screen swapchain images are
	  acquired before the renderer's frame and released after it, and the
	  layers submitted to xrEndFrame describe exactly what the renderer drew
	  (GetVRFrameResult) with the poses it drew it from.
	- Controllers reach the engine the way a gamepad does: buttons become the
	  SDL gamepad JOY keys (so default.cfg binds and menu navigation apply),
	  sticks become locomotion and turning, and the aim pose becomes the
	  usercmd angles, which keeps multiplayer authoritative and unchanged.

	See docs/dev/archive/2026-10-18/plans/2026-10-02-openxr-vr.md.

===============================================================================
*/

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../../framework/VRSystemLocal.h"
#include "../../framework/VRMathCore.h"
#include "../../framework/VRPanelCore.h"
#include "../../framework/VRTouchCore.h"
#include "../../framework/PresentationClock.h"
#include "../../ui/RetainedUI.h"
#include "OpenXRRuntimeProbe.h"

#if defined( _WIN32 )
#include <windows.h>
#include <unknwn.h>		// openxr_platform.h's Win32 section names IUnknown
#define XR_USE_PLATFORM_WIN32
#endif
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#if defined( __ANDROID__ )
#include "../android/android_public.h"
#endif

// The Xlib OpenGL binding, declared without X11 or GLX headers. The layout is
// XrGraphicsBindingOpenGLXlibKHR's: Display *, VisualID (uint32_t),
// GLXFBConfig and GLXContext pointers and a GLXDrawable XID.
typedef struct vrXlibGraphicsBinding_s {
	XrStructureType			type;
	const void *			next;
	void *					xDisplay;
	uint32_t				visualid;
	void *					glxFBConfig;
	unsigned long			glxDrawable;
	void *					glxContext;
} vrXlibGraphicsBinding_t;

// XR_KHR_vulkan_enable2, declared without Vulkan headers like the Xlib binding
// above: the engine passes the renderer's Vulkan objects through without
// using them. Dispatchable handles (VkInstance, VkPhysicalDevice, VkDevice)
// are pointers and VkImage a 64-bit handle; VkResult is a 32-bit enum. The
// layouts are XrGraphicsBindingVulkanKHR's, XrSwapchainImageVulkanKHR's,
// XrGraphicsRequirementsVulkanKHR's, XrVulkanInstanceCreateInfoKHR's,
// XrVulkanDeviceCreateInfoKHR's and XrVulkanGraphicsDeviceGetInfoKHR's.
#define VR_VULKAN_ENABLE2_EXTENSION_NAME	"XR_KHR_vulkan_enable2"

typedef struct vrVulkanGraphicsBinding_s {
	XrStructureType			type;
	const void *			next;
	void *					instance;
	void *					physicalDevice;
	void *					device;
	uint32_t				queueFamilyIndex;
	uint32_t				queueIndex;
} vrVulkanGraphicsBinding_t;

typedef struct vrVulkanSwapchainImage_s {
	XrStructureType			type;
	void *					next;
	uint64_t				image;
} vrVulkanSwapchainImage_t;

typedef struct vrVulkanRequirements_s {
	XrStructureType			type;
	void *					next;
	XrVersion				minApiVersionSupported;
	XrVersion				maxApiVersionSupported;
} vrVulkanRequirements_t;

typedef struct vrVulkanInstanceCreateInfo_s {
	XrStructureType			type;
	const void *			next;
	XrSystemId				systemId;
	XrFlags64				createFlags;
	void *					pfnGetInstanceProcAddr;
	const void *			vulkanCreateInfo;
	const void *			vulkanAllocator;
} vrVulkanInstanceCreateInfo_t;

typedef struct vrVulkanDeviceCreateInfo_s {
	XrStructureType			type;
	const void *			next;
	XrSystemId				systemId;
	XrFlags64				createFlags;
	void *					pfnGetInstanceProcAddr;
	void *					vulkanPhysicalDevice;
	const void *			vulkanCreateInfo;
	const void *			vulkanAllocator;
} vrVulkanDeviceCreateInfo_t;

typedef struct vrVulkanDeviceGetInfo_s {
	XrStructureType			type;
	const void *			next;
	XrSystemId				systemId;
	void *					vulkanInstance;
} vrVulkanDeviceGetInfo_t;

typedef XrResult ( XRAPI_PTR *vrGetVulkanRequirements_t )( XrInstance instance, XrSystemId systemId, vrVulkanRequirements_t *requirements );
typedef XrResult ( XRAPI_PTR *vrCreateVulkanInstance_t )( XrInstance instance, const vrVulkanInstanceCreateInfo_t *createInfo,
	void **vulkanInstance, int32_t *vulkanResult );
typedef XrResult ( XRAPI_PTR *vrGetVulkanDevice_t )( XrInstance instance, const vrVulkanDeviceGetInfo_t *getInfo, void **vulkanPhysicalDevice );
typedef XrResult ( XRAPI_PTR *vrCreateVulkanDevice_t )( XrInstance instance, const vrVulkanDeviceCreateInfo_t *createInfo,
	void **vulkanDevice, int32_t *vulkanResult );

// XR_MNDX_egl_enable, declared without EGL headers: XrGraphicsBindingEGLMNDX's
// layout, PFN_xrEglGetProcAddressMNDX then EGLDisplay, EGLConfig and
// EGLContext pointers. It binds an OpenGL context on EGL (SDL on native
// Wayland) and uses XR_KHR_opengl_enable's requirements and images.
#define VR_EGL_ENABLE_EXTENSION_NAME		"XR_MNDX_egl_enable"

// XR_EXT_local_floor: LOCAL with its origin dropped to the floor, for standing
// play on a runtime without a STAGE space (vr_playSpace)
#define VR_LOCAL_FLOOR_EXTENSION_NAME		"XR_EXT_local_floor"
static const XrReferenceSpaceType VR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR = static_cast<XrReferenceSpaceType>( 1000426000 );

typedef struct vrEGLGraphicsBinding_s {
	XrStructureType			type;
	const void *			next;
	void *					getProcAddress;
	void *					display;
	void *					config;
	void *					context;
} vrEGLGraphicsBinding_t;

// Android (Meta Quest and other standalone headsets), declared without JNI or
// EGL headers. The Android loader finds runtimes through the application's
// Java context, so it is initialized first with the Java VM and the activity
// (XR_KHR_loader_init_android: XrLoaderInitInfoAndroidKHR's layout), and the
// instance names them again (XR_KHR_android_create_instance:
// XrInstanceCreateInfoAndroidKHR's layout, which is the same). The GLES
// renderer binds its EGL display, config and context through
// XR_KHR_opengl_es_enable (XrGraphicsBindingOpenGLESAndroidKHR's layout); its
// requirements and swapchain images have the OpenGL structures' layouts, so
// the OpenGL path serves both with the ES structure types.
#define VR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME	"XR_KHR_android_create_instance"
#define VR_OPENGL_ES_ENABLE_EXTENSION_NAME		"XR_KHR_opengl_es_enable"

typedef struct vrAndroidJavaHandles_s {
	XrStructureType			type;
	const void *			next;
	void *					applicationVM;
	void *					applicationActivity;
} vrAndroidJavaHandles_t;

typedef struct vrGLESAndroidGraphicsBinding_s {
	XrStructureType			type;
	const void *			next;
	void *					display;
	void *					config;
	void *					context;
} vrGLESAndroidGraphicsBinding_t;

#if defined( __ANDROID__ )
static const bool VR_GL_IS_ES = true;
#else
static const bool VR_GL_IS_ES = false;
#endif

// Optional runtime services, used when the runtime offers them (Meta Quest
// does, standalone and over Link): XR_FB_display_refresh_rate lets the
// player choose the headset's refresh rate (vr_refreshRate);
// XR_EXT_performance_settings sets the CPU and GPU levels the headset holds
// (vr_performanceLevel) and reports thermal limits. On a standalone headset
// XR_KHR_android_thread_settings tells the runtime which thread carries the
// frame, declared without JNI headers: XrAndroidThreadTypeKHR is a 32-bit enum.
#define VR_REFRESH_RATE_EXTENSION_NAME			"XR_FB_display_refresh_rate"
#define VR_PERFORMANCE_SETTINGS_EXTENSION_NAME	"XR_EXT_performance_settings"
#define VR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME	"XR_KHR_android_thread_settings"
// Steam Frame native controller interaction profile: exposes the full right
// A/B/X/Y cluster, left four-way D-pad, bumpers and View button directly.
#define VR_FRAME_CONTROLLER_EXTENSION_NAME		"XR_VALVE_frame_controller_interaction"
static const int32_t VR_ANDROID_THREAD_TYPE_APPLICATION_MAIN = 1;
static const int32_t VR_ANDROID_THREAD_TYPE_RENDERER_MAIN = 3;
typedef XrResult ( XRAPI_PTR *vrSetAndroidApplicationThread_t )( XrSession session, int32_t threadType, uint32_t threadId );
static const int VR_MAX_REFRESH_RATES = 32;

#if defined( __ANDROID__ )
#include <unistd.h>		// gettid
#endif

idCVar vr_refreshRate( "vr_refreshRate", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT,
	"headset refresh rate in Hz, on headsets that let a game choose it (Meta Quest): the fastest offered rate up to this; "
	"0 keeps the headset's own", 0.0f, 360.0f );
idCVar vr_performanceLevel( "vr_performanceLevel", "3", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER,
	"CPU and GPU clocks the headset holds, on headsets that let a game choose them (Meta Quest): 0 the headset decides, "
	"1 power savings, 2 sustained low, 3 sustained high (0 applies from the next vr_restart)", 0, 3 );

#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8		0x8C43
#endif
#ifndef GL_RGBA8
#define GL_RGBA8			0x8058
#endif

// VkFormat values for the swapchain, in order of preference: sRGB, so the
// compositor reads the engine's gamma-encoded bytes as they are
static const int64_t VR_VK_FORMAT_R8G8B8A8_UNORM	= 37;
static const int64_t VR_VK_FORMAT_R8G8B8A8_SRGB		= 43;
static const int64_t VR_VK_FORMAT_B8G8R8A8_UNORM	= 44;
static const int64_t VR_VK_FORMAT_B8G8R8A8_SRGB		= 50;

enum vrGraphicsApi_t {
	VR_GRAPHICS_NONE,
	VR_GRAPHICS_OPENGL,
	VR_GRAPHICS_VULKAN
};

static const int VR_SCREEN_WIDTH = 1920;
static const int VR_SCREEN_HEIGHT = 1080;
static const int VR_SYSTEM_RETRY_MSEC = 3000;
// Automatic VR Mode: how long after launch, or after the player chose
// Automatic, a headset that answers still starts VR by itself. A runtime
// started by the first instance (SteamVR) can take this long to find its
// headset; one that appears later is offered instead.
static const int VR_AUTO_DECIDE_MSEC = 20000;
// how long a queued renderer restart may wait behind a running script before
// the session retry counts it as failed
static const int VR_RESTART_PENDING_MSEC = 60000;
static const int VR_INPUT_CRITICAL_SECTION = CRITICAL_SECTION_TWO;
static const uint32_t VR_MAX_SWAPCHAIN_IMAGES = 64;
// One swapchain image wait is 100 ms. A compositor that stalls longer (a
// hitch, a runtime busy with another application) has not lost the session:
// the wait is repeated, up to a second in all, before VR returns to the desktop.
static const XrDuration VR_IMAGE_WAIT_NSEC = 100000000;
static const int VR_IMAGE_WAIT_ATTEMPTS = 10;

enum vrActionId_t {
	VR_ACTION_AIM_POSE,
	VR_ACTION_GRIP_POSE,
	VR_ACTION_TRIGGER,
	VR_ACTION_SQUEEZE,
	VR_ACTION_THUMBSTICK,
	VR_ACTION_THUMBSTICK_CLICK,
	VR_ACTION_PRIMARY,
	VR_ACTION_SECONDARY,
	VR_ACTION_MENU,
	VR_ACTION_HAPTIC,
	// a touchpad pressed by region (VR_TrackpadRegion): the buttons that
	// Vive wands and Windows Mixed Reality controllers lack
	VR_ACTION_TRACKPAD,
	VR_ACTION_TRACKPAD_CLICK,
	// extra controls on controllers with full gamepad layouts (Steam Frame)
	VR_ACTION_BUMPER,
	VR_ACTION_FACE_X,
	VR_ACTION_FACE_Y,
	VR_ACTION_DPAD_UP,
	VR_ACTION_DPAD_DOWN,
	VR_ACTION_DPAD_LEFT,
	VR_ACTION_DPAD_RIGHT,
	VR_ACTION_VIEW,
	VR_ACTION_COUNT
};

static const char *const vrActionNames[VR_ACTION_COUNT] = {
	"aim_pose", "grip_pose", "trigger", "squeeze", "thumbstick",
	"thumbstick_click", "primary", "secondary", "menu", "haptic",
	"trackpad", "trackpad_click", "bumper", "face_x", "face_y",
	"dpad_up", "dpad_down", "dpad_left", "dpad_right", "view"
};

// localized action names are shown by runtime binding editors
static const char *const vrActionLocalizedNames[VR_ACTION_COUNT] = {
	"#str_230100", "#str_230101", "#str_230102", "#str_230103", "#str_230104",
	"#str_230105", "#str_230106", "#str_230107", "#str_230108", "#str_230109",
	"#str_230111", "#str_230112", "#str_230113", "#str_230114", "#str_230115",
	"#str_230116", "#str_230117", "#str_230118", "#str_230119", "#str_234133"
};

static const XrActionType vrActionTypes[VR_ACTION_COUNT] = {
	XR_ACTION_TYPE_POSE_INPUT, XR_ACTION_TYPE_POSE_INPUT, XR_ACTION_TYPE_FLOAT_INPUT,
	XR_ACTION_TYPE_FLOAT_INPUT, XR_ACTION_TYPE_VECTOR2F_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
	XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
	XR_ACTION_TYPE_VIBRATION_OUTPUT, XR_ACTION_TYPE_VECTOR2F_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
	XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
	XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
	XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT
};

// One suggested binding: an action and the path under /user/hand/<hand>.
typedef struct vrBinding_s {
	int						action;
	int						hand;		// VR_HAND_LEFT / VR_HAND_RIGHT
	const char *			component;
} vrBinding_t;

typedef struct vrProfile_s {
	const char *			path;
	const vrBinding_t *		bindings;
	int						numBindings;
} vrProfile_t;

#define VR_BOTH_HANDS( action, component ) { action, VR_HAND_LEFT, component }, { action, VR_HAND_RIGHT, component }

static const vrBinding_t vrTouchBindings[] = {
	VR_BOTH_HANDS( VR_ACTION_AIM_POSE, "input/aim/pose" ),
	VR_BOTH_HANDS( VR_ACTION_GRIP_POSE, "input/grip/pose" ),
	VR_BOTH_HANDS( VR_ACTION_TRIGGER, "input/trigger/value" ),
	VR_BOTH_HANDS( VR_ACTION_SQUEEZE, "input/squeeze/value" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK, "input/thumbstick" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK_CLICK, "input/thumbstick/click" ),
	{ VR_ACTION_PRIMARY, VR_HAND_LEFT, "input/x/click" },
	{ VR_ACTION_PRIMARY, VR_HAND_RIGHT, "input/a/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_LEFT, "input/y/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_RIGHT, "input/b/click" },
	{ VR_ACTION_MENU, VR_HAND_LEFT, "input/menu/click" },
	VR_BOTH_HANDS( VR_ACTION_HAPTIC, "output/haptic" ),
};

// Index has no menu button outside the reserved system button, so the left
// B button opens the menu, and pressing hard on the left trackpad is the left
// controller's second button (the flashlight).
static const vrBinding_t vrIndexBindings[] = {
	VR_BOTH_HANDS( VR_ACTION_AIM_POSE, "input/aim/pose" ),
	VR_BOTH_HANDS( VR_ACTION_GRIP_POSE, "input/grip/pose" ),
	VR_BOTH_HANDS( VR_ACTION_TRIGGER, "input/trigger/value" ),
	// squeeze/value reads the fingers wrapped round the grip and is full before
	// anyone squeezes: merely holding the controllers would switch weapons and
	// hold the weapon wheel open. The force is the squeeze itself.
	VR_BOTH_HANDS( VR_ACTION_SQUEEZE, "input/squeeze/force" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK, "input/thumbstick" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK_CLICK, "input/thumbstick/click" ),
	VR_BOTH_HANDS( VR_ACTION_PRIMARY, "input/a/click" ),
	{ VR_ACTION_SECONDARY, VR_HAND_RIGHT, "input/b/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_LEFT, "input/trackpad/force" },
	{ VR_ACTION_MENU, VR_HAND_LEFT, "input/b/click" },
	VR_BOTH_HANDS( VR_ACTION_HAPTIC, "output/haptic" ),
};

// A wand has a trackpad, a menu button, a grip and a trigger. The pad is the
// stick, and pressed by region it is the buttons the wand lacks
// (ApplyTrackpadRegions): up crouches (right) or toggles the flashlight
// (left), down jumps (right) or reloads (left).
static const vrBinding_t vrViveBindings[] = {
	VR_BOTH_HANDS( VR_ACTION_AIM_POSE, "input/aim/pose" ),
	VR_BOTH_HANDS( VR_ACTION_GRIP_POSE, "input/grip/pose" ),
	VR_BOTH_HANDS( VR_ACTION_TRIGGER, "input/trigger/value" ),
	VR_BOTH_HANDS( VR_ACTION_SQUEEZE, "input/squeeze/click" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK, "input/trackpad" ),
	VR_BOTH_HANDS( VR_ACTION_TRACKPAD, "input/trackpad" ),
	VR_BOTH_HANDS( VR_ACTION_TRACKPAD_CLICK, "input/trackpad/click" ),
	{ VR_ACTION_MENU, VR_HAND_LEFT, "input/menu/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_RIGHT, "input/menu/click" },
	VR_BOTH_HANDS( VR_ACTION_HAPTIC, "output/haptic" ),
};

// The touchpad, pressed, is the face buttons Windows Mixed Reality controllers
// lack: its upper half the secondary button, the rest the primary.
static const vrBinding_t vrMotionControllerBindings[] = {
	VR_BOTH_HANDS( VR_ACTION_AIM_POSE, "input/aim/pose" ),
	VR_BOTH_HANDS( VR_ACTION_GRIP_POSE, "input/grip/pose" ),
	VR_BOTH_HANDS( VR_ACTION_TRIGGER, "input/trigger/value" ),
	VR_BOTH_HANDS( VR_ACTION_SQUEEZE, "input/squeeze/click" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK, "input/thumbstick" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK_CLICK, "input/thumbstick/click" ),
	VR_BOTH_HANDS( VR_ACTION_TRACKPAD, "input/trackpad" ),
	VR_BOTH_HANDS( VR_ACTION_TRACKPAD_CLICK, "input/trackpad/click" ),
	{ VR_ACTION_MENU, VR_HAND_LEFT, "input/menu/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_RIGHT, "input/menu/click" },
	VR_BOTH_HANDS( VR_ACTION_HAPTIC, "output/haptic" ),
};

static const vrBinding_t vrSimpleBindings[] = {
	VR_BOTH_HANDS( VR_ACTION_AIM_POSE, "input/aim/pose" ),
	VR_BOTH_HANDS( VR_ACTION_GRIP_POSE, "input/grip/pose" ),
	VR_BOTH_HANDS( VR_ACTION_TRIGGER, "input/select/click" ),
	{ VR_ACTION_MENU, VR_HAND_LEFT, "input/menu/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_RIGHT, "input/menu/click" },
	VR_BOTH_HANDS( VR_ACTION_HAPTIC, "output/haptic" ),
};

// Steam Frame controllers (XR_VALVE_frame_controller_interaction): full gamepad
// split across both hands, with A/B/X/Y + Menu on the right hand, a four-way
// D-pad + View on the left hand, and grips + bumpers on both.
static const vrBinding_t vrFrameControllerBindings[] = {
	VR_BOTH_HANDS( VR_ACTION_AIM_POSE, "input/aim/pose" ),
	VR_BOTH_HANDS( VR_ACTION_GRIP_POSE, "input/grip/pose" ),
	VR_BOTH_HANDS( VR_ACTION_TRIGGER, "input/trigger/value" ),
	VR_BOTH_HANDS( VR_ACTION_SQUEEZE, "input/squeeze/value" ),
	VR_BOTH_HANDS( VR_ACTION_BUMPER, "input/bumper/click" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK, "input/thumbstick" ),
	VR_BOTH_HANDS( VR_ACTION_THUMBSTICK_CLICK, "input/thumbstick/click" ),
	{ VR_ACTION_PRIMARY, VR_HAND_RIGHT, "input/a/click" },
	{ VR_ACTION_SECONDARY, VR_HAND_RIGHT, "input/b/click" },
	{ VR_ACTION_FACE_X, VR_HAND_RIGHT, "input/x/click" },
	{ VR_ACTION_FACE_Y, VR_HAND_RIGHT, "input/y/click" },
	{ VR_ACTION_MENU, VR_HAND_RIGHT, "input/menu/click" },
	{ VR_ACTION_DPAD_UP, VR_HAND_LEFT, "input/dpad_up/click" },
	{ VR_ACTION_DPAD_DOWN, VR_HAND_LEFT, "input/dpad_down/click" },
	{ VR_ACTION_DPAD_LEFT, VR_HAND_LEFT, "input/dpad_left/click" },
	{ VR_ACTION_DPAD_RIGHT, VR_HAND_LEFT, "input/dpad_right/click" },
	{ VR_ACTION_VIEW, VR_HAND_LEFT, "input/view/click" },
	VR_BOTH_HANDS( VR_ACTION_HAPTIC, "output/haptic" ),
};

static const vrProfile_t vrProfiles[] = {
	{ "/interaction_profiles/oculus/touch_controller", vrTouchBindings, sizeof( vrTouchBindings ) / sizeof( vrTouchBindings[0] ) },
	{ "/interaction_profiles/valve/index_controller", vrIndexBindings, sizeof( vrIndexBindings ) / sizeof( vrIndexBindings[0] ) },
	{ "/interaction_profiles/valve/frame_controller_valve", vrFrameControllerBindings, sizeof( vrFrameControllerBindings ) / sizeof( vrFrameControllerBindings[0] ) },
	{ "/interaction_profiles/htc/vive_controller", vrViveBindings, sizeof( vrViveBindings ) / sizeof( vrViveBindings[0] ) },
	{ "/interaction_profiles/microsoft/motion_controller", vrMotionControllerBindings, sizeof( vrMotionControllerBindings ) / sizeof( vrMotionControllerBindings[0] ) },
	{ "/interaction_profiles/khr/simple_controller", vrSimpleBindings, sizeof( vrSimpleBindings ) / sizeof( vrSimpleBindings[0] ) },
};

/*
===============================================================================

	idVRSystemOpenXR

===============================================================================
*/

class idVRSystemOpenXR : public idVRSystem {
public:
							idVRSystemOpenXR( void );

	virtual void			Init( void );
	virtual void			Shutdown( void );
	virtual void			RendererStarted( void );
	virtual void			RendererStopping( void );
	virtual void			BeginFrame( void );
	virtual void			EndFrame( void );
	virtual bool			IsPacing( void ) const;
	virtual bool			IsActive( void ) const;
	virtual void			GetFrameState( vrFrameState_t &state ) const;
	virtual bool			GetUsercmdInput( float otherYawDelta, float currentYaw, vrUsercmdInput_t &input );
	virtual void			DrawMenuPointer( void );
	virtual void			Vibrate( int hand, float amplitude, int durationMsec );
	virtual bool			ShiftTrackingOrigin( const idVec3 &trackingDelta );
	virtual void			TurnBody( float yawDegrees );

	void					RequestRestart( void ) { restartRequested = true; }
	// VR Mode and headset detection (VR-08)
	bool					BootDecide( void );
	bool					SessionWanted( void ) const;
	void					RequestDetect( void );
	bool					ConsumeHeadsetOffer( void ) { const bool offer = headsetOfferPending; headsetOfferPending = false; return offer; }
	int						ConsumeDetectResult( void ) { const int result = detectResult; detectResult = -1; return result; }
	bool					HeadsetOffered( void ) const { return headsetOffered && !autoEngaged && VR_Mode() == VR_MODE_AUTOMATIC; }
	bool					TakeHeadsetOffer( void );
	const openq4::xr::RuntimeProbe &RuntimeProbe( void ) const { return runtimeProbe; }
	void					RequestRecenter( void ) { recenterRequested = true; }
	void					RequestCalibrateHeight( void ) { calibrateRequested = true; }
	bool					ConsumeFocusLoss( void ) { const bool lost = focusLost; focusLost = false; return lost; }
	void					ResetBodyYaw( void );
	void					PrintStatus( void ) const;

	// OpenXR on Vulkan: the renderer's instance, physical device and device
	bool					CreateVulkanInstance( void *getInstanceProcAddr, const void *createInfo, void **outInstance, int *outResult );
	bool					GetVulkanPhysicalDevice( void *vulkanInstanceHandle, void **outPhysicalDevice );
	bool					CreateVulkanDevice( void *getInstanceProcAddr, void *physicalDevice, const void *createInfo, void **outDevice, int *outResult );

private:
	struct swapchain_t {
		XrSwapchain			handle;
		int					width;
		int					height;
		idList<uint64_t>	images;			// GL texture names or VkImage handles
		uint32_t			acquiredIndex;
		bool				acquired;
	};

	struct handInput_t {
		float				trigger;
		float				squeeze;
		float				stickX, stickY;
		bool				stickClick;
		bool				primary;
		bool				secondary;
		bool				menu;
		// a touchpad pressed by region (VR_ACTION_TRACKPAD); stickClickBound says
		// whether the profile has a stick click of its own, which a Vive wand,
		// whose pad is its stick, lacks
		bool				padActive;
		float				padX, padY;
		bool				padClick;
		bool				stickClickBound;
		bool				bumper;
		bool				faceX;
		bool				faceY;
		bool				dpadUp;
		bool				dpadDown;
		bool				dpadLeft;
		bool				dpadRight;
		bool				view;
	};

	// lifecycle
	enum recovery_t { RECOVERY_NONE, RECOVERY_SESSION, RECOVERY_INSTANCE };
	bool					InstanceWanted( void ) const;
	void					ProbeRuntime( void );
	void					ModeChanged( int mode );
	void					HeadsetAnswered( bool found );
	bool					Check( XrResult result, const char *what );
	bool					CheckOptional( XrResult result, const char *what );
	bool					CheckFrame( XrResult result, const char *what );
	bool					RecoverIfNeeded( void );
	bool					CreateInstance( void );
	void					DestroyInstance( void );
	bool					AcquireSystem( void );
	bool					CreateSession( void );
	void					DestroySession( void );
	bool					CreateSwapchain( swapchain_t &swapchain, int width, int height );
	void					DestroySwapchain( swapchain_t &swapchain );
	bool					CreateActions( void );
	void					DestroyActions( void );
	XrPath					Path( const char *text );
	void					StartIfRequested( void );
	void					PollEvents( void );
	void					HandleSessionState( XrSessionState state );
	bool					PrepareVulkanSystem( void );
	void					RequestVulkanRendererRestart( void );
	bool					SelectSwapchainFormat( int rendererVulkanFormat );
	bool					CreateBaseSpace( void );
	void					UpdateStageBounds( void );
	void					ReleaseRendererImages( void );
	void					ApplyRefreshRate( void );
	void					ApplyPerformanceLevel( void );
	void					RegisterFrameThread( void );

	// per frame
	void					LocateFrame( XrTime time );
	void					SyncInput( float frameSeconds );
	void					PostKey( int key, bool down );
	void					UpdateKey( int slot, int key, bool down );
	bool					MenuMode( void ) const;
	bool					OffHandCanGripGun( int weaponHand, bool &pistol ) const;
	void					ApplyTrackpadRegions( int weaponHand );
	void					ApplyTwoHandedAim( int weaponHand );
	void					UpdateMenuPointer( int weaponHand, bool menu );
	// The weapon hand's fingertip pressing the hand panel (VRTouchCore.h)
	void					TouchPanel( int hand, bool touching, float distance, float u, float v );
	void					AnchorScreen( void );
	bool					PlaceHandPanel( int offHand );
	void					ScreenQuadSize( float &width, float &height ) const;
	void					ScreenSizeForWindow( int &width, int &height ) const;
	bool					ResizeScreenSwapchain( void );
	bool					AcquireImages( void );
	void					ReleaseImages( void );
	vrPose_t				ToEnginePose( const XrPosef &pose, bool valid ) const;
	XrPosef					RecenteredLocalPose( const XrPosef &pose ) const;

	// instance and session
	XrInstance				instance;
	XrSystemId				systemId;
	XrSession				session;
	XrSessionState			sessionState;
	// the base space every pose and layer is tracked in: LOCAL for seated
	// play, STAGE or LOCAL_FLOOR for standing play (vr_playSpace)
	XrSpace					localSpace;
	XrSpace					viewSpace;
	XrReferenceSpaceType	baseSpaceType;
	bool					haveLocalFloor;		// XR_EXT_local_floor is enabled
	bool					haveFrameController;	// XR_VALVE_frame_controller_interaction is enabled
	bool					standingPlay;		// heights are measured from the base space's floor
	bool					playSpaceFallback;	// standing play was asked for and the runtime knows no floor
	bool					stageBoundsValid;
	XrExtent2Df				stageBounds;		// the STAGE play area, metres
	XrEnvironmentBlendMode	blendMode;
	PFN_xrGetOpenGLGraphicsRequirementsKHR getGLRequirements;
	bool					haveEGL;			// XR_MNDX_egl_enable is enabled
	vrGetVulkanRequirements_t getVulkanRequirements;	// XR_KHR_vulkan_enable2, when the runtime has it
	vrCreateVulkanInstance_t createVulkanInstance;
	vrGetVulkanDevice_t		getVulkanDevice;
	vrCreateVulkanDevice_t	createVulkanDevice;
	// optional runtime services; NULL when the runtime does not offer them
	PFN_xrEnumerateDisplayRefreshRatesFB enumerateRefreshRates;	// XR_FB_display_refresh_rate
	PFN_xrGetDisplayRefreshRateFB getRefreshRate;
	PFN_xrRequestDisplayRefreshRateFB requestRefreshRate;
	PFN_xrPerfSettingsSetPerformanceLevelEXT setPerformanceLevel;	// XR_EXT_performance_settings
	vrSetAndroidApplicationThread_t setAndroidThread;	// XR_KHR_android_thread_settings
	float					refreshRate;		// the headset's refresh rate as last reported, Hz; 0 unknown
	bool					refreshRateRequested;	// this session asked for a rate (vr_refreshRate)
	int						thermalLevel[2];	// last XrPerfSettingsNotificationLevelEXT, CPU then GPU
	int						graphicsApi;		// vrGraphicsApi_t of the session
	// the Vulkan objects this instance's runtime created for the renderer; a
	// session binds only to a device the runtime made
	void *					vulkanInstance;
	void *					vulkanPhysicalDevice;
	void *					vulkanDevice;
	XrInstance				vulkanCreator;		// the XR instance that made them
	XrSystemId				vulkanSystemId;		// the XR system that made them
	XrInstance				vulkanRestartFor;	// renderer restart already asked for this XR instance
	int						vulkanRestartQueued;	// when it was queued, until the renderer stops; 0 none
	bool					sessionRunning;
	bool					sessionFocused;
	bool					focusLost;			// a focused session lost the controllers (ConsumeFocusLoss)
	bool					rendererReady;
	bool					restartRequested;
	bool					recenterRequested;
	bool					calibrateRequested;	// vr_calibrateHeight: measure the standing eye height now
	bool					systemUnavailableLogged;
	bool					startFailureLogged;	// "no runtime" style warnings print once per start
	bool					runtimeStopped;		// the runtime ended VR: wait for vr_restart
	recovery_t				recovery;			// consumed only at a frame boundary
	int						nextInstanceRetryTime;	// no runtime answered: when to ask for one again
	int						nextSystemRetryTime;
	int						nextSessionRetryTime;
	// the runtime moves a reference space (the headset's own recentre, a redrawn
	// play area) from spaceChangeTime on; the origin follows from that frame
	bool					spaceChangePending;
	XrTime					spaceChangeTime;
	idStr					runtimeName;
	idStr					systemName;
	idStr					interactionProfile;

	// VR Mode (vr_enable) and detection, VR-08: stage one's answer, read at
	// boot and by vr_detect; what Automatic decided; and the queries that
	// asked the runtime for a headset
	openq4::xr::RuntimeProbe runtimeProbe;
	bool					runtimeProbed;
	int						lastMode;			// VR_Mode() as StartIfRequested last applied it
	bool					autoEngaged;		// Automatic: this session plays in VR
	int						autoDecideUntil;	// Automatic: a headset answering before then starts VR; 0 = decided
	bool					headsetOffered;		// Automatic settled on the desktop and a headset turned up since
	bool					headsetOfferPending;	// that offer, until the session's notice takes it
	bool					detectRequested;	// vr_detect: one look for a headset, VR Mode off or not
	int						detectResult;		// its answer for the session's notice (VR_DETECT_*), -1 none new
	int						systemQueries;		// xrGetSystem answers, a headset or none
	float					appliedRenderScale;	// vr_renderScale the instance was set up with

	swapchain_t				eyeSwapchains[VR_NUM_EYES];
	swapchain_t				screenSwapchain;
	int64_t					swapchainFormat;
	int						recommendedEyeWidth;
	int						recommendedEyeHeight;

	// actions
	XrActionSet				actionSet;
	XrAction				actions[VR_ACTION_COUNT];
	XrPath					handPaths[VR_NUM_HANDS];
	XrSpace					aimSpaces[VR_NUM_HANDS];
	XrSpace					gripSpaces[VR_NUM_HANDS];
	bool					actionsAttached;

	// frame
	bool					frameOpen;
	bool					frameShouldRender;
	XrTime					frameDisplayTime;
	XrDuration				frameDisplayPeriod;	// the headset's refresh interval, as the runtime last predicted it
	XrView					views[VR_NUM_EYES];
	bool					viewsValid;
	openq4::PresentationFrameDelta frameDelta;
	vrFrameState_t			frame;
	// tracking origin in the base space (yaw only); its height is the head's
	// at the recentre in seated play and the standing eye height above the
	// floor in standing play
	XrPosef					recenterPose;
	XrPosef					screenAnchor;		// virtual screen centre in the base space
	bool					screenAnchored;
	bool					lastFrameHud;
	int						screenResizeFailedWidth;
	int						screenResizeFailedHeight;
	XrPosef					aimLocalPoses[VR_NUM_HANDS];	// raw LOCAL space, for the menu pointer
	bool					aimLocalValid[VR_NUM_HANDS];
	XrPosef					gripLocalPoses[VR_NUM_HANDS];	// the same for the grips: the hand panel
	bool					gripLocalValid[VR_NUM_HANDS];
	XrPosef					headLocalPose;		// the head this frame, in the base space
	bool					headLocalValid;
	// The menu panel that grows out of the off hand (vr_menuAnchor 1, VR-09);
	// while it shows, screenAnchor is its drawn pose and panelWidth its drawn width
	vrHandPanel_t			handPanel;
	bool					panelActive;
	float					panelWidth;
	int						panelMsec;			// when it last stepped
	unsigned int			hoverGeneration;	// RetainedUI_HoverGeneration as the pointer last ticked for it
	bool					pointerOnScreen;	// a menu took the pointer at ( pointerU, pointerV )
	bool					fingerOnPanel;		// the weapon hand's fingertip, not its beam, holds the pointer
	vrTouch_t				panelTouch;			// that fingertip's press on the hand panel
	XrVector3f				pointerHitLocal;	// where the weapon hand's ray meets the menu, base space
	float					pointerU;
	float					pointerV;
	idUserInterface *		lastPointerGui;		// active stock menu GUI last updated by UpdateMenuPointer

	// input (shared with the async usercmd thread under VR_INPUT_CRITICAL_SECTION)
	static const int		VR_MAX_KEY_SLOTS = 24;
	handInput_t				hands[VR_NUM_HANDS];
	bool					inputValid;
	bool					bodyYawValid;
	// The next usercmd takes the body's yaw afresh. From a view that was not
	// tracked (a new map, a loaded save, the mouse) the head takes its facing;
	// after a recentre nothing moved, so the aim keeps its own.
	bool					bodyYawFromHead;
	bool					bodyYawResetPending;	// a recentre: taken up with the poses it changed (SyncInput)
	float					bodyYaw;
	float					headLocalYaw;
	float					aimLocalYaw;
	float					aimLocalPitch;
	float					moveForward;
	float					moveRight;
	vrSnapTurnState_t		snapTurn;
	int						heldKeys[VR_MAX_KEY_SLOTS];
	bool					weaponSqueezeHeld;	// weapon-hand grip hysteresis state
	bool					offSqueezeHeld;		// off-hand grip hysteresis state
	bool					twoHanded;		// the off hand steadies the gun (vr_twoHanded)
	bool					twoHandedPistol;	// two-handed grip is cupping a pistol grip (e.g. Blaster)
	vrQuat_t				pistolGripOffset;	// initial off-hand orientation relative to weapon aim on grab
	bool					roomScaleStickIdle;	// the locomotion stick rests (multiplayer room scale)
	int						roomScaleWalkMsec;	// when the head last walked the body through the usercmd
	bool					roomScaleWalking;	// a usercmd walk is under way (VR_RoomScaleWalkInput)
	bool					physicalCrouch;		// the tracked head crouched (VR_PhysicalCrouch)
	int						recenterHoldMsec;	// when the weapon-hand stick was pressed in, 0 while it is up
	bool					recenterHeld;		// that press already recentred
	int						trackpadRegion[VR_NUM_HANDS];	// vrPadRegion_t of a pressed touchpad, taken as the press began
	bool					focusedOnce;		// this session has had the controllers
	XrVector3f				lastHeadPosition;	// where the head last was, for a runtime that loses its position
	bool					lastHeadPositionValid;

	void					ReleaseInput( void );
	void					ShiftOrigin( const idVec3 &horizontal );
};

static idVRSystemOpenXR *	vrOpenXR = NULL;

idVRSystem *VR_GetOpenXRSystem( void ) {
	static idVRSystemOpenXR system;
	vrOpenXR = &system;
	return &system;
}

static XrPosef VR_IdentityPose( void ) {
	XrPosef pose;
	pose.orientation.x = pose.orientation.y = pose.orientation.z = 0.0f;
	pose.orientation.w = 1.0f;
	pose.position.x = pose.position.y = pose.position.z = 0.0f;
	return pose;
}

static vrQuat_t VR_FromXrQuat( const XrQuaternionf &q ) {
	vrQuat_t r = { q.x, q.y, q.z, q.w };
	return r;
}

static XrQuaternionf VR_ToXrQuat( const vrQuat_t &q ) {
	XrQuaternionf r;
	r.x = q.x;
	r.y = q.y;
	r.z = q.z;
	r.w = q.w;
	return r;
}

static vrVec3_t VR_FromXrVec( const XrVector3f &v ) {
	return VR_Vec3( v.x, v.y, v.z );
}

static XrVector3f VR_ToXrVec( const vrVec3_t &v ) {
	XrVector3f r;
	r.x = v.x;
	r.y = v.y;
	r.z = v.z;
	return r;
}

// a * b: b expressed in a's frame
static XrPosef VR_PoseMultiply( const XrPosef &a, const XrPosef &b ) {
	const vrQuat_t qa = VR_FromXrQuat( a.orientation );
	XrPosef r;
	r.orientation = VR_ToXrQuat( VR_QuatNormalize( VR_QuatMultiply( qa, VR_FromXrQuat( b.orientation ) ) ) );
	r.position = VR_ToXrVec( VR_Add( VR_FromXrVec( a.position ), VR_RotateVector( qa, VR_FromXrVec( b.position ) ) ) );
	return r;
}

static XrPosef VR_PoseInverse( const XrPosef &a ) {
	const vrQuat_t inverse = VR_QuatConjugate( VR_QuatNormalize( VR_FromXrQuat( a.orientation ) ) );
	XrPosef r;
	r.orientation = VR_ToXrQuat( inverse );
	r.position = VR_ToXrVec( VR_Scale( VR_RotateVector( inverse, VR_FromXrVec( a.position ) ), -1.0f ) );
	return r;
}

// The heading of an OpenXR orientation as a rotation about +Y only.
static XrQuaternionf VR_YawOnly( const XrQuaternionf &orientation ) {
	vrVec3_t axis[3];
	VR_QuatToAxis( VR_XrToEngineOrientation( VR_FromXrQuat( orientation ) ), axis );
	const float yaw = VR_HeadingDegrees( axis[0], axis[2] ) * VR_DEG2RAD;
	XrQuaternionf q;
	q.x = 0.0f;
	q.y = std::sin( yaw * 0.5f );
	q.z = 0.0f;
	q.w = std::cos( yaw * 0.5f );
	return q;
}

idVRSystemOpenXR::idVRSystemOpenXR( void ) {
	runtimeProbed = false;
	lastMode = VR_MODE_OFF;
	autoEngaged = false;
	autoDecideUntil = 0;
	headsetOffered = false;
	headsetOfferPending = false;
	detectRequested = false;
	detectResult = -1;
	systemQueries = 0;
	appliedRenderScale = 1.0f;
	instance = XR_NULL_HANDLE;
	systemId = XR_NULL_SYSTEM_ID;
	session = XR_NULL_HANDLE;
	sessionState = XR_SESSION_STATE_UNKNOWN;
	localSpace = XR_NULL_HANDLE;
	viewSpace = XR_NULL_HANDLE;
	blendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
	getGLRequirements = NULL;
	haveEGL = false;
	getVulkanRequirements = NULL;
	createVulkanInstance = NULL;
	getVulkanDevice = NULL;
	createVulkanDevice = NULL;
	enumerateRefreshRates = NULL;
	getRefreshRate = NULL;
	requestRefreshRate = NULL;
	setPerformanceLevel = NULL;
	setAndroidThread = NULL;
	refreshRate = 0.0f;
	refreshRateRequested = false;
	thermalLevel[0] = thermalLevel[1] = XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT;
	graphicsApi = VR_GRAPHICS_NONE;
	vulkanInstance = NULL;
	vulkanPhysicalDevice = NULL;
	vulkanDevice = NULL;
	vulkanCreator = XR_NULL_HANDLE;
	vulkanSystemId = XR_NULL_SYSTEM_ID;
	vulkanRestartFor = XR_NULL_HANDLE;
	vulkanRestartQueued = 0;
	sessionRunning = false;
	sessionFocused = false;
	focusLost = false;
	rendererReady = false;
	restartRequested = false;
	recenterRequested = true;
	systemUnavailableLogged = false;
	startFailureLogged = false;
	runtimeStopped = false;
	recovery = RECOVERY_NONE;
	nextInstanceRetryTime = 0;
	nextSystemRetryTime = 0;
	nextSessionRetryTime = 0;
	spaceChangePending = false;
	spaceChangeTime = 0;
	swapchain_t *chains[3] = { &eyeSwapchains[0], &eyeSwapchains[1], &screenSwapchain };
	for ( int i = 0; i < 3; i++ ) {
		chains[i]->handle = XR_NULL_HANDLE;
		chains[i]->width = chains[i]->height = 0;
		chains[i]->acquiredIndex = 0;
		chains[i]->acquired = false;
	}
	swapchainFormat = 0;
	recommendedEyeWidth = recommendedEyeHeight = 0;
	actionSet = XR_NULL_HANDLE;
	for ( int i = 0; i < VR_ACTION_COUNT; i++ ) {
		actions[i] = XR_NULL_HANDLE;
	}
	for ( int i = 0; i < VR_NUM_HANDS; i++ ) {
		handPaths[i] = XR_NULL_PATH;
		aimSpaces[i] = XR_NULL_HANDLE;
		gripSpaces[i] = XR_NULL_HANDLE;
	}
	actionsAttached = false;
	frameOpen = false;
	frameShouldRender = false;
	frameDisplayTime = 0;
	frameDisplayPeriod = 0;
	memset( views, 0, sizeof( views ) );
	viewsValid = false;
	frameDelta.Reset();
	memset( &frame, 0, sizeof( frame ) );
	recenterPose = VR_IdentityPose();
	baseSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
	haveLocalFloor = false;
	haveFrameController = false;
	standingPlay = false;
	playSpaceFallback = false;
	stageBoundsValid = false;
	stageBounds.width = stageBounds.height = 0.0f;
	calibrateRequested = false;
	screenAnchor = VR_IdentityPose();
	screenAnchored = false;
	lastFrameHud = false;
	headLocalPose = VR_IdentityPose();
	headLocalValid = false;
	memset( &handPanel, 0, sizeof( handPanel ) );
	panelActive = false;
	panelWidth = 0.0f;
	panelMsec = 0;
	hoverGeneration = 0;
	fingerOnPanel = false;
	VR_TouchReset( panelTouch );
	pointerHitLocal.x = pointerHitLocal.y = pointerHitLocal.z = 0.0f;
	screenResizeFailedWidth = screenResizeFailedHeight = 0;
	for ( int i = 0; i < VR_NUM_HANDS; i++ ) {
		aimLocalPoses[i] = VR_IdentityPose();
		aimLocalValid[i] = false;
		gripLocalPoses[i] = VR_IdentityPose();
		gripLocalValid[i] = false;
	}
	pointerOnScreen = false;
	pointerU = pointerV = 0.0f;
	lastPointerGui = NULL;
	memset( hands, 0, sizeof( hands ) );
	inputValid = false;
	bodyYawValid = false;
	bodyYawFromHead = true;
	bodyYawResetPending = false;
	bodyYaw = 0.0f;
	headLocalYaw = 0.0f;
	aimLocalYaw = aimLocalPitch = 0.0f;
	recenterHoldMsec = 0;
	recenterHeld = false;
	trackpadRegion[VR_HAND_LEFT] = trackpadRegion[VR_HAND_RIGHT] = VR_PAD_NONE;
	focusedOnce = false;
	memset( &lastHeadPosition, 0, sizeof( lastHeadPosition ) );
	lastHeadPositionValid = false;
	moveForward = moveRight = 0.0f;
	snapTurn.latched = false;
	memset( heldKeys, 0, sizeof( heldKeys ) );
	weaponSqueezeHeld = false;
	offSqueezeHeld = false;
	twoHanded = false;
	twoHandedPistol = false;
	pistolGripOffset = VR_QuatIdentity();
	roomScaleStickIdle = true;
	roomScaleWalkMsec = -1000;
	roomScaleWalking = false;
	physicalCrouch = false;
}

/*
====================
Commands
====================
*/
static void VR_Restart_f( const idCmdArgs &args ) {
	(void)args;
	if ( vrOpenXR != NULL ) {
		vrOpenXR->RequestRestart();
	}
}

static void VR_Recenter_f( const idCmdArgs &args ) {
	(void)args;
	if ( vrOpenXR != NULL ) {
		vrOpenXR->RequestRecenter();
	}
}

static void VR_CalibrateHeight_f( const idCmdArgs &args ) {
	(void)args;
	if ( vrOpenXR != NULL ) {
		vrOpenXR->RequestCalibrateHeight();
	}
}

static void VR_Status_f( const idCmdArgs &args ) {
	(void)args;
	if ( vrOpenXR != NULL ) {
		vrOpenXR->PrintStatus();
	}
}

static void VR_Detect_f( const idCmdArgs &args ) {
	(void)args;
	if ( vrOpenXR != NULL ) {
		vrOpenXR->RequestDetect();
	}
}

static void VR_Start_f( const idCmdArgs &args ) {
	(void)args;
	if ( vrOpenXR == NULL ) {
		return;
	}
	if ( VR_Mode() == VR_MODE_OFF ) {
		common->Printf( "vr_start: VR Mode is off; set vr_enable 1 (on) or 2 (automatic)\n" );
	} else if ( !vrOpenXR->TakeHeadsetOffer() ) {
		common->Printf( "vr_start: no headset is waiting to be taken (%s)\n", VR_Mode() == VR_MODE_ON ? "VR Mode on plays in VR whenever one is there"
			: "Automatic VR Mode offers a headset that turns up after launch" );
	}
}

void idVRSystemOpenXR::Init( void ) {
	cmdSystem->AddCommand( "vr_restart", VR_Restart_f, CMD_FL_SYSTEM, "restarts the OpenXR session, applying vr_enable and vr_renderScale" );
	cmdSystem->AddCommand( "vr_recenter", VR_Recenter_f, CMD_FL_SYSTEM, "makes the current head position and heading the VR origin" );
	cmdSystem->AddCommand( "vr_calibrateHeight", VR_CalibrateHeight_f, CMD_FL_SYSTEM,
		"standing play: stand up straight; your eye height becomes vr_standingHeight and the VR origin is recentred" );
	cmdSystem->AddCommand( "vr_status", VR_Status_f, CMD_FL_SYSTEM, "prints the OpenXR runtime, session and tracking state" );
	cmdSystem->AddCommand( "vr_detect", VR_Detect_f, CMD_FL_SYSTEM,
		"looks for a VR headset now, whatever VR Mode is (this asks the OpenXR runtime, which can start it), and reports it" );
	cmdSystem->AddCommand( "vr_start", VR_Start_f, CMD_FL_SYSTEM,
		"Automatic VR Mode: plays in VR now on the headset it offered (the notice's Play in VR)" );
	vr_enable.ClearModified();
	appliedRenderScale = vr_renderScale.GetFloat();
}

void idVRSystemOpenXR::Shutdown( void ) {
	DestroySession();
	DestroyInstance();
	recovery = RECOVERY_NONE;
	cmdSystem->RemoveCommand( "vr_restart" );
	cmdSystem->RemoveCommand( "vr_recenter" );
	cmdSystem->RemoveCommand( "vr_calibrateHeight" );
	cmdSystem->RemoveCommand( "vr_status" );
	cmdSystem->RemoveCommand( "vr_detect" );
	cmdSystem->RemoveCommand( "vr_start" );
}

void idVRSystemOpenXR::RendererStarted( void ) {
	rendererReady = true;
}

void idVRSystemOpenXR::RendererStopping( void ) {
	// the swapchain images live in this context's share group
	DestroySession();
	vulkanInstance = NULL;
	vulkanPhysicalDevice = NULL;
	vulkanDevice = NULL;
	vulkanCreator = XR_NULL_HANDLE;
	vulkanSystemId = XR_NULL_SYSTEM_ID;
	rendererReady = false;
	// a queued restart is under way
	vulkanRestartQueued = 0;
}

bool idVRSystemOpenXR::IsPacing( void ) const {
	return sessionRunning && recovery == RECOVERY_NONE;
}

bool idVRSystemOpenXR::IsActive( void ) const {
	return sessionRunning && recovery == RECOVERY_NONE && frame.active;
}

void idVRSystemOpenXR::PrintStatus( void ) const {
	static const char *const modes[3] = { "off", "on", "automatic" };
	const int mode = VR_Mode();
	common->Printf( "VR Mode: %s%s\n", modes[mode], mode != VR_MODE_AUTOMATIC ? "" : autoEngaged ? ", playing in VR"
		: autoDecideUntil != 0 ? ", waiting for a headset to answer" : headsetOffered ? ", a headset is offered (vr_start)" : ", on the desktop" );
	if ( runtimeProbe.source == openq4::xr::RuntimeSource::None ) {
		common->Printf( "  runtime probe: none (%s)\n", runtimeProbe.note.c_str() );
	} else {
		common->Printf( "  runtime probe: %s from %s (%s)\n", runtimeProbe.name.c_str(), openq4::xr::RuntimeSourceName( runtimeProbe.source ),
			runtimeProbe.manifest.c_str() );
	}
	common->Printf( "OpenXR: %s\n", instance != XR_NULL_HANDLE ? "instance created" : "no instance" );
	if ( runtimeStopped ) {
		common->Printf( "  the runtime ended VR; vr_restart starts it again\n" );
	}
	if ( instance != XR_NULL_HANDLE ) {
		common->Printf( "  runtime: %s\n", runtimeName.c_str() );
		common->Printf( "  system: %s\n", systemId != XR_NULL_SYSTEM_ID ? systemName.c_str() : "<no headset>" );
	}
	common->Printf( "  session: %s, state %d, %s\n", session != XR_NULL_HANDLE ? "created" : "none",
		static_cast<int>( sessionState ), sessionRunning ? ( sessionFocused ? "running, focused" : "running" ) : "not running" );
	if ( session != XR_NULL_HANDLE ) {
		common->Printf( "  graphics: %s\n", graphicsApi == VR_GRAPHICS_VULKAN ? "Vulkan" : "OpenGL" );
		common->Printf( "  eyes: %dx%d (recommended %dx%d), virtual screen %dx%d, format 0x%llx\n",
			eyeSwapchains[0].width, eyeSwapchains[0].height, recommendedEyeWidth, recommendedEyeHeight,
			screenSwapchain.width, screenSwapchain.height, static_cast<unsigned long long>( swapchainFormat ) );
		if ( frameDisplayPeriod > 0 ) {
			const double periodMsec = static_cast<double>( frameDisplayPeriod ) * 1.0e-6;
			common->Printf( "  refresh: %.1f Hz (a frame every %.2f ms)\n", 1000.0 / periodMsec, periodMsec );
		} else {
			common->Printf( "  refresh: not reported yet\n" );
		}
		if ( requestRefreshRate != NULL ) {
			common->Printf( "  refresh rate choice: vr_refreshRate %g, headset reports %.0f Hz%s\n", vr_refreshRate.GetFloat(),
				refreshRate, refreshRateRequested ? "" : " (its own choice)" );
		}
		if ( setPerformanceLevel != NULL ) {
			const char *const levels[3] = { "normal", "warning", "impaired" };
			const int cpu = thermalLevel[0] >= XR_PERF_SETTINGS_NOTIF_LEVEL_IMPAIRED_EXT ? 2 : thermalLevel[0] >= XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT ? 1 : 0;
			const int gpu = thermalLevel[1] >= XR_PERF_SETTINGS_NOTIF_LEVEL_IMPAIRED_EXT ? 2 : thermalLevel[1] >= XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT ? 1 : 0;
			common->Printf( "  performance: vr_performanceLevel %d, CPU %s, GPU %s\n", vr_performanceLevel.GetInteger(), levels[cpu], levels[gpu] );
		}
		common->Printf( "  interaction profile: %s\n", interactionProfile.Length() ? interactionProfile.c_str() : "<none>" );
		const char *const baseName = baseSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? "STAGE"
			: baseSpaceType == VR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR ? "LOCAL_FLOOR" : "LOCAL";
		if ( standingPlay ) {
			common->Printf( "  play space: standing on %s, standing eye height %.2f m%s\n", baseName, recenterPose.position.y,
				stageBoundsValid ? va( ", play area %.2f x %.2f m", stageBounds.width, stageBounds.height ) : "" );
		} else {
			common->Printf( "  play space: seated on %s, origin %.2f m%s\n", baseName, recenterPose.position.y,
				playSpaceFallback ? " (standing asked for; the runtime knows no floor)" : "" );
		}
		common->Printf( "  frame %d, head %s ( %.1f %.1f %.1f ), body yaw %.2f%s\n", frame.frameNumber, frame.head.valid ? "tracked" : "lost",
			frame.head.origin.x, frame.head.origin.y, frame.head.origin.z, bodyYaw, bodyYawValid ? "" : " (not yet driving input)" );
	}
}

/*
====================
idVRSystemOpenXR::Check

Record loss without destroying resources underneath the caller. A temporary
swapchain, an acquired image or a partially created action set must unwind
before RecoverIfNeeded consumes the request at a frame boundary.
====================
*/
bool idVRSystemOpenXR::Check( XrResult result, const char *what ) {
	if ( XR_SUCCEEDED( result ) && result != XR_SESSION_LOSS_PENDING && result != XR_TIMEOUT_EXPIRED ) {
		return true;
	}
	char name[XR_MAX_RESULT_STRING_SIZE];
	name[0] = '\0';
	if ( instance == XR_NULL_HANDLE || xrResultToString( instance, result, name ) != XR_SUCCESS ) {
		idStr::snPrintf( name, sizeof( name ), "%d", static_cast<int>( result ) );
	}
	common->Warning( "OpenXR: %s failed: %s", what, name );
	if ( result == XR_ERROR_SESSION_LOST || result == XR_SESSION_LOSS_PENDING ) {
		if ( recovery == RECOVERY_NONE ) {
			recovery = RECOVERY_SESSION;
		}
	} else if ( result == XR_ERROR_INSTANCE_LOST || result == XR_ERROR_RUNTIME_FAILURE ) {
		recovery = RECOVERY_INSTANCE;
		runtimeStopped = true;
	}
	if ( recovery != RECOVERY_NONE ) {
		Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
		inputValid = false;
		frame.active = frame.stereo = false;
		Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	}
	return false;
}

/*
====================
idVRSystemOpenXR::CheckOptional

A call VR can play without: haptics, the controller profile's name, a
headset's refresh rate or performance levels, thread hints. Its failure is
reported and the call's service goes without, but only a lost session or
instance retires anything: XR_ERROR_RUNTIME_FAILURE from such a call ended VR
until vr_restart.
====================
*/
bool idVRSystemOpenXR::CheckOptional( XrResult result, const char *what ) {
	if ( result == XR_ERROR_SESSION_LOST || result == XR_SESSION_LOSS_PENDING || result == XR_ERROR_INSTANCE_LOST ) {
		return Check( result, what );
	}
	if ( XR_SUCCEEDED( result ) ) {
		return true;
	}
	// haptics fail on every shot when they fail at all: say so a few times
	static int reported = 0;
	if ( reported < 8 ) {
		char name[XR_MAX_RESULT_STRING_SIZE];
		name[0] = '\0';
		if ( instance == XR_NULL_HANDLE || xrResultToString( instance, result, name ) != XR_SUCCESS ) {
			idStr::snPrintf( name, sizeof( name ), "%d", static_cast<int>( result ) );
		}
		common->Warning( "OpenXR: %s failed: %s (VR goes on without it)%s", what, name,
			++reported == 8 ? "; further failures of optional calls go unreported" : "" );
	}
	return false;
}

bool idVRSystemOpenXR::CheckFrame( XrResult result, const char *what ) {
	if ( Check( result, what ) ) {
		return true;
	}
	// A frame call that failed cannot establish valid image, pose or input
	// ownership. Retire the session even for a non-loss error, preserving a
	// stronger instance-loss request from Check.
	if ( recovery == RECOVERY_NONE ) {
		recovery = RECOVERY_SESSION;
	}
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	inputValid = false;
	frame.active = frame.stereo = false;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	return false;
}

bool idVRSystemOpenXR::RecoverIfNeeded( void ) {
	if ( recovery == RECOVERY_NONE ) {
		return false;
	}
	const recovery_t requested = recovery;
	recovery = RECOVERY_NONE;
	// the headset is gone from under a player who was using it
	focusLost = focusLost || sessionFocused;
	DestroySession();
	// a lost session may come back with a new headset systemId
	systemId = XR_NULL_SYSTEM_ID;
	systemName.Clear();
	systemUnavailableLogged = false;
	if ( requested == RECOVERY_INSTANCE ) {
		DestroyInstance();
	}
	// A persistent runtime fault must not create/destroy a session every frame.
	nextSessionRetryTime = Sys_Milliseconds() + VR_SYSTEM_RETRY_MSEC;
	return true;
}

XrPath idVRSystemOpenXR::Path( const char *text ) {
	XrPath path = XR_NULL_PATH;
	if ( recovery != RECOVERY_NONE || !Check( xrStringToPath( instance, text, &path ), "xrStringToPath" ) ) {
		return XR_NULL_PATH;
	}
	return path;
}

#if defined( __ANDROID__ )
idCVar vr_runtimeJson( "vr_runtimeJson", "", CVAR_SYSTEM,
	"development: an OpenXR runtime manifest the Android loader uses instead of the system's runtime (set before VR first starts)" );

/*
====================
VR_InitializeAndroidLoader

The Android loader finds the runtime through the application's Java context,
so it is initialized before any other OpenXR call. vr_runtimeJson hands it a
runtime manifest instead (the headset-free test runtime): Android has no
environment for XR_RUNTIME_JSON, so it travels as a loader property.
====================
*/
static bool VR_InitializeAndroidLoader( void ) {
	// initialized again when vr_runtimeJson changes: a config can set it after
	// the command line's vr_enable already started VR once without a runtime
	static bool initialized = false;
	static idStr initializedWith;
	static bool warned = false;
	if ( initialized && initializedWith == vr_runtimeJson.GetString() ) {
		return true;
	}
	vrAndroidJavaHandles_t loaderInfo;
	memset( &loaderInfo, 0, sizeof( loaderInfo ) );
	loaderInfo.type = XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR;
	PFN_xrVoidFunction function = NULL;
	if ( !Sys_AndroidJavaHandles( &loaderInfo.applicationVM, &loaderInfo.applicationActivity )
			|| XR_FAILED( xrGetInstanceProcAddr( XR_NULL_HANDLE, "xrInitializeLoaderKHR", &function ) ) || function == NULL ) {
		if ( !warned ) {
			common->Warning( "OpenXR: the Android loader cannot be initialized; VR stays off" );
			warned = true;
		}
		return false;
	}
	const idStr runtimeJson = vr_runtimeJson.GetString();
	XrLoaderInitPropertyValueEXT property;
	property.name = "XR_RUNTIME_JSON";
	property.value = runtimeJson.c_str();
	XrLoaderInitInfoPropertiesEXT properties;
	memset( &properties, 0, sizeof( properties ) );
	properties.type = XR_TYPE_LOADER_INIT_INFO_PROPERTIES_EXT;
	properties.propertyValueCount = 1;
	properties.propertyValues = &property;
	if ( runtimeJson.Length() > 0 ) {
		loaderInfo.next = &properties;
		common->Printf( "OpenXR: the loader uses the runtime manifest %s\n", runtimeJson.c_str() );
	} else if ( initialized && initializedWith.Length() > 0 ) {
		// clearing vr_runtimeJson back to empty must clear the previously set loader property
		properties.propertyValueCount = 0;
		properties.propertyValues = NULL;
		loaderInfo.next = &properties;
		common->Printf( "OpenXR: the loader returns to the system OpenXR runtime\n" );
	}
	const XrResult result = reinterpret_cast<PFN_xrInitializeLoaderKHR>( function )(
		reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR *>( &loaderInfo ) );
	if ( XR_FAILED( result ) ) {
		if ( !warned ) {
			common->Warning( "OpenXR: xrInitializeLoaderKHR failed (%d); VR stays off", static_cast<int>( result ) );
			warned = true;
		}
		return false;
	}
	initialized = true;
	initializedWith = runtimeJson;
	return true;
}
#endif

/*
====================
idVRSystemOpenXR::CreateInstance
====================
*/
bool idVRSystemOpenXR::CreateInstance( void ) {
#if defined( __ANDROID__ )
	if ( !VR_InitializeAndroidLoader() ) {
		return false;
	}
#endif
	uint32_t extensionCount = 0;
	XrResult result = xrEnumerateInstanceExtensionProperties( NULL, 0, &extensionCount, NULL );
	if ( XR_FAILED( result ) || extensionCount == 0 || extensionCount > 4096 ) {
		if ( !startFailureLogged ) {
#if defined( __ANDROID__ )
			common->Warning( "OpenXR: this device has no OpenXR runtime (%d); VR needs a standalone headset such as Meta Quest", static_cast<int>( result ) );
#else
			common->Warning( "OpenXR: no runtime is available (%d); install and activate one (SteamVR, Meta Quest Link, Monado...)", static_cast<int>( result ) );
#endif
			startFailureLogged = true;
		}
		return false;
	}
	idList<XrExtensionProperties> extensions;
	extensions.SetNum( static_cast<int>( extensionCount ) );
	for ( int i = 0; i < extensions.Num(); i++ ) {
		extensions[i].type = XR_TYPE_EXTENSION_PROPERTIES;
		extensions[i].next = NULL;
	}
	result = xrEnumerateInstanceExtensionProperties( NULL, extensionCount, &extensionCount, extensions.Ptr() );
	if ( XR_FAILED( result ) || extensionCount != static_cast<uint32_t>( extensions.Num() ) ) {
		return false;
	}
	// every graphics API the runtime and the renderers share: the renderer
	// running when the session opens picks its binding
	bool haveOpenGL = false;
	bool haveVulkan = false;
	bool haveEGLBinding = false;
	bool haveLocalFloorExtension = false;
	bool haveAndroidInstance = false;
	bool haveRefreshRate = false;
	bool havePerformanceSettings = false;
	bool haveAndroidThreads = false;
	bool haveFrameControllerExtension = false;
	// on Android the OpenGL path is OpenGL ES, the GLES renderer's, and the
	// only renderer: Android builds have neither a Vulkan renderer nor a
	// desktop OpenGL context on EGL
	const char *const openGLExtension = VR_GL_IS_ES ? VR_OPENGL_ES_ENABLE_EXTENSION_NAME : XR_KHR_OPENGL_ENABLE_EXTENSION_NAME;
	for ( int i = 0; XR_SUCCEEDED( result ) && i < extensions.Num(); i++ ) {
		const char *const name = extensions[i].extensionName;
		if ( idStr::Cmp( name, VR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME ) == 0 ) {
			haveAndroidInstance = true;
		} else if ( idStr::Cmp( name, openGLExtension ) == 0 ) {
			haveOpenGL = true;
		} else if ( idStr::Cmp( name, VR_VULKAN_ENABLE2_EXTENSION_NAME ) == 0 ) {
			haveVulkan = !VR_GL_IS_ES;
		} else if ( idStr::Cmp( name, VR_EGL_ENABLE_EXTENSION_NAME ) == 0 ) {
			haveEGLBinding = !VR_GL_IS_ES;
		} else if ( idStr::Cmp( name, VR_LOCAL_FLOOR_EXTENSION_NAME ) == 0 ) {
			haveLocalFloorExtension = true;
		} else if ( idStr::Cmp( name, VR_REFRESH_RATE_EXTENSION_NAME ) == 0 ) {
			haveRefreshRate = true;
		} else if ( idStr::Cmp( name, VR_PERFORMANCE_SETTINGS_EXTENSION_NAME ) == 0 ) {
			havePerformanceSettings = true;
		} else if ( idStr::Cmp( name, VR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME ) == 0 ) {
			haveAndroidThreads = VR_GL_IS_ES;
		} else if ( idStr::Cmp( name, VR_FRAME_CONTROLLER_EXTENSION_NAME ) == 0 ) {
			haveFrameControllerExtension = true;
		}
	}
	if ( !haveOpenGL && !haveVulkan ) {
		if ( !startFailureLogged ) {
			common->Warning( "OpenXR: the active runtime supports neither OpenGL (%s) nor Vulkan (%s); VR stays off",
				openGLExtension, VR_VULKAN_ENABLE2_EXTENSION_NAME );
			startFailureLogged = true;
		}
		return false;
	}
	if ( VR_GL_IS_ES && !haveAndroidInstance ) {
		if ( !startFailureLogged ) {
			common->Warning( "OpenXR: the active runtime lacks %s; VR stays off", VR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME );
			startFailureLogged = true;
		}
		return false;
	}

	const char *enabledExtensions[12];
	uint32_t enabledCount = 0;
	if ( VR_GL_IS_ES ) {
		enabledExtensions[enabledCount++] = VR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME;
	}
	if ( haveOpenGL ) {
		enabledExtensions[enabledCount++] = openGLExtension;
		// an OpenGL context on EGL (native Wayland) binds through it
		if ( haveEGLBinding ) {
			enabledExtensions[enabledCount++] = VR_EGL_ENABLE_EXTENSION_NAME;
		}
	}
	if ( haveVulkan ) {
		enabledExtensions[enabledCount++] = VR_VULKAN_ENABLE2_EXTENSION_NAME;
	}
	// standing play's floor where the runtime has no STAGE
	if ( haveLocalFloorExtension ) {
		enabledExtensions[enabledCount++] = VR_LOCAL_FLOOR_EXTENSION_NAME;
	}
	if ( haveRefreshRate ) {
		enabledExtensions[enabledCount++] = VR_REFRESH_RATE_EXTENSION_NAME;
	}
	if ( havePerformanceSettings ) {
		enabledExtensions[enabledCount++] = VR_PERFORMANCE_SETTINGS_EXTENSION_NAME;
	}
	if ( haveAndroidThreads ) {
		enabledExtensions[enabledCount++] = VR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME;
	}
	if ( haveFrameControllerExtension ) {
		enabledExtensions[enabledCount++] = VR_FRAME_CONTROLLER_EXTENSION_NAME;
	}
	XrInstanceCreateInfo createInfo;
	memset( &createInfo, 0, sizeof( createInfo ) );
	createInfo.type = XR_TYPE_INSTANCE_CREATE_INFO;
	idStr::Copynz( createInfo.applicationInfo.applicationName, "openQ4", sizeof( createInfo.applicationInfo.applicationName ) );
	createInfo.applicationInfo.applicationVersion = 1;
	idStr::Copynz( createInfo.applicationInfo.engineName, "openQ4", sizeof( createInfo.applicationInfo.engineName ) );
	createInfo.applicationInfo.engineVersion = 1;
	createInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;
	createInfo.enabledExtensionCount = enabledCount;
	createInfo.enabledExtensionNames = enabledExtensions;
#if defined( __ANDROID__ )
	vrAndroidJavaHandles_t androidInfo;
	memset( &androidInfo, 0, sizeof( androidInfo ) );
	androidInfo.type = XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR;
	if ( !Sys_AndroidJavaHandles( &androidInfo.applicationVM, &androidInfo.applicationActivity ) ) {
		return false;
	}
	createInfo.next = &androidInfo;
#endif
	if ( !Check( xrCreateInstance( &createInfo, &instance ), "xrCreateInstance" ) ) {
		instance = XR_NULL_HANDLE;
		return false;
	}
	haveLocalFloor = haveLocalFloorExtension;
	haveFrameController = haveFrameControllerExtension;

	XrInstanceProperties properties;
	memset( &properties, 0, sizeof( properties ) );
	properties.type = XR_TYPE_INSTANCE_PROPERTIES;
	if ( Check( xrGetInstanceProperties( instance, &properties ), "xrGetInstanceProperties" ) ) {
		runtimeName = va( "%s %u.%u.%u", properties.runtimeName,
			static_cast<unsigned>( XR_VERSION_MAJOR( properties.runtimeVersion ) ),
			static_cast<unsigned>( XR_VERSION_MINOR( properties.runtimeVersion ) ),
			static_cast<unsigned>( XR_VERSION_PATCH( properties.runtimeVersion ) ) );
	} else {
		runtimeName = "unknown";
		if ( recovery != RECOVERY_NONE ) {
			DestroyInstance();
			return false;
		}
	}

	PFN_xrVoidFunction function = NULL;
	if ( haveOpenGL ) {
		// xrGetOpenGLESGraphicsRequirementsKHR fills a structure of the same layout
		const char *const requirementsName = VR_GL_IS_ES ? "xrGetOpenGLESGraphicsRequirementsKHR" : "xrGetOpenGLGraphicsRequirementsKHR";
		if ( !Check( xrGetInstanceProcAddr( instance, requirementsName, &function ), requirementsName ) ) {
			DestroyInstance();
			return false;
		}
		getGLRequirements = reinterpret_cast<PFN_xrGetOpenGLGraphicsRequirementsKHR>( function );
		haveEGL = haveEGLBinding;
	}
	if ( haveVulkan ) {
		PFN_xrVoidFunction functions[4] = { NULL, NULL, NULL, NULL };
		const char *const names[4] = { "xrGetVulkanGraphicsRequirements2KHR", "xrCreateVulkanInstanceKHR",
			"xrGetVulkanGraphicsDevice2KHR", "xrCreateVulkanDeviceKHR" };
		bool resolved = true;
		for ( int i = 0; i < 4; i++ ) {
			resolved = resolved && Check( xrGetInstanceProcAddr( instance, names[i], &functions[i] ), names[i] ) && functions[i] != NULL;
		}
		if ( resolved ) {
			getVulkanRequirements = reinterpret_cast<vrGetVulkanRequirements_t>( functions[0] );
			createVulkanInstance = reinterpret_cast<vrCreateVulkanInstance_t>( functions[1] );
			getVulkanDevice = reinterpret_cast<vrGetVulkanDevice_t>( functions[2] );
			createVulkanDevice = reinterpret_cast<vrCreateVulkanDevice_t>( functions[3] );
		} else if ( !haveOpenGL || instance == XR_NULL_HANDLE || recovery != RECOVERY_NONE ) {
			DestroyInstance();
			return false;
		}
	}
	// optional services: a runtime that lists one and cannot resolve its
	// functions simply goes without it
	if ( instance != XR_NULL_HANDLE && recovery == RECOVERY_NONE ) {
		if ( haveRefreshRate ) {
			PFN_xrVoidFunction enumerate = NULL, get = NULL, request = NULL;
			if ( CheckOptional( xrGetInstanceProcAddr( instance, "xrEnumerateDisplayRefreshRatesFB", &enumerate ), "xrEnumerateDisplayRefreshRatesFB" )
					&& CheckOptional( xrGetInstanceProcAddr( instance, "xrGetDisplayRefreshRateFB", &get ), "xrGetDisplayRefreshRateFB" )
					&& CheckOptional( xrGetInstanceProcAddr( instance, "xrRequestDisplayRefreshRateFB", &request ), "xrRequestDisplayRefreshRateFB" )
					&& enumerate != NULL && get != NULL && request != NULL ) {
				enumerateRefreshRates = reinterpret_cast<PFN_xrEnumerateDisplayRefreshRatesFB>( enumerate );
				getRefreshRate = reinterpret_cast<PFN_xrGetDisplayRefreshRateFB>( get );
				requestRefreshRate = reinterpret_cast<PFN_xrRequestDisplayRefreshRateFB>( request );
			}
		}
		if ( havePerformanceSettings ) {
			function = NULL;
			if ( CheckOptional( xrGetInstanceProcAddr( instance, "xrPerfSettingsSetPerformanceLevelEXT", &function ), "xrPerfSettingsSetPerformanceLevelEXT" ) ) {
				setPerformanceLevel = reinterpret_cast<PFN_xrPerfSettingsSetPerformanceLevelEXT>( function );
			}
		}
		if ( haveAndroidThreads ) {
			function = NULL;
			if ( CheckOptional( xrGetInstanceProcAddr( instance, "xrSetAndroidApplicationThreadKHR", &function ), "xrSetAndroidApplicationThreadKHR" ) ) {
				setAndroidThread = reinterpret_cast<vrSetAndroidApplicationThread_t>( function );
			}
		}
	}
	if ( recovery != RECOVERY_NONE ) {
		DestroyInstance();
		return false;
	}
	common->Printf( "OpenXR: runtime %s (%s%s%s%s)%s%s%s\n", runtimeName.c_str(), getGLRequirements != NULL ? ( VR_GL_IS_ES ? "OpenGL ES" : "OpenGL" ) : "",
		haveEGL ? " on GLX or EGL" : "",
		getGLRequirements != NULL && getVulkanRequirements != NULL ? ", " : "", getVulkanRequirements != NULL ? "Vulkan" : "",
		requestRefreshRate != NULL ? ", refresh rate choice" : "", setPerformanceLevel != NULL ? ", performance levels" : "",
		setAndroidThread != NULL ? ", thread hints" : "" );
	systemUnavailableLogged = false;
	nextSystemRetryTime = 0;
	return true;
}

void idVRSystemOpenXR::DestroyInstance( void ) {
	DestroySession();
	const XrInstance oldInstance = instance;
	instance = XR_NULL_HANDLE;
	if ( oldInstance != XR_NULL_HANDLE ) {
		xrDestroyInstance( oldInstance );
	}
	systemId = XR_NULL_SYSTEM_ID;
	systemName.Clear();
	systemUnavailableLogged = false;
	getGLRequirements = NULL;
	haveEGL = false;
	haveLocalFloor = false;
	haveFrameController = false;
	getVulkanRequirements = NULL;
	createVulkanInstance = NULL;
	getVulkanDevice = NULL;
	createVulkanDevice = NULL;
	enumerateRefreshRates = NULL;
	getRefreshRate = NULL;
	requestRefreshRate = NULL;
	setPerformanceLevel = NULL;
	setAndroidThread = NULL;
	// the renderer keeps its Vulkan objects; they belong to no runtime now
	vulkanCreator = XR_NULL_HANDLE;
	vulkanSystemId = XR_NULL_SYSTEM_ID;
	vulkanRestartFor = XR_NULL_HANDLE;
	for ( int i = 0; i < VR_NUM_HANDS; i++ ) {
		handPaths[i] = XR_NULL_PATH;
	}
}

/*
====================
idVRSystemOpenXR::AcquireSystem

A headset that is switched off or unplugged is not an error: the system is
asked for again every few seconds while VR stays enabled.
====================
*/
bool idVRSystemOpenXR::AcquireSystem( void ) {
	if ( systemId != XR_NULL_SYSTEM_ID ) {
		return true;
	}
	if ( Sys_Milliseconds() < nextSystemRetryTime ) {
		return false;
	}
	XrSystemGetInfo getInfo;
	memset( &getInfo, 0, sizeof( getInfo ) );
	getInfo.type = XR_TYPE_SYSTEM_GET_INFO;
	getInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	const XrResult result = xrGetSystem( instance, &getInfo, &systemId );
	systemQueries++;
	if ( result == XR_ERROR_FORM_FACTOR_UNAVAILABLE ) {
		systemId = XR_NULL_SYSTEM_ID;
		nextSystemRetryTime = Sys_Milliseconds() + VR_SYSTEM_RETRY_MSEC;
		// a look the player asked for reports itself (HeadsetAnswered)
		if ( !systemUnavailableLogged && SessionWanted() ) {
			common->Printf( "OpenXR: no headset is connected yet; waiting for one\n" );
			systemUnavailableLogged = true;
		} else if ( !systemUnavailableLogged && VR_Mode() == VR_MODE_AUTOMATIC ) {
			common->Printf( "OpenXR: no headset answered yet; Automatic VR Mode watches for one\n" );
			systemUnavailableLogged = true;
		}
		return false;
	}
	if ( !Check( result, "xrGetSystem" ) ) {
		systemId = XR_NULL_SYSTEM_ID;
		nextSystemRetryTime = Sys_Milliseconds() + VR_SYSTEM_RETRY_MSEC;
		return false;
	}

	XrSystemProperties properties;
	memset( &properties, 0, sizeof( properties ) );
	properties.type = XR_TYPE_SYSTEM_PROPERTIES;
	if ( Check( xrGetSystemProperties( instance, systemId, &properties ), "xrGetSystemProperties" ) ) {
		systemName = properties.systemName;
	}
	if ( recovery != RECOVERY_NONE ) {
		return false;
	}
	common->Printf( "OpenXR: headset %s\n", systemName.c_str() );
	return true;
}

/*
===============================================================================

	OpenXR on Vulkan

	XR_KHR_vulkan_enable2 has the runtime create the renderer's instance and
	device: it adds the extensions it needs and picks the GPU the headset is
	attached to. The Vulkan renderer offers both creations here while it
	starts (renderModuleServices_t, render API 32). When VR is enabled and a
	headset is there they go through the runtime, and the session later binds
	to that device. A device made before the headset appeared, or for an
	earlier runtime instance, cannot be bound: the renderer is restarted once
	so the runtime can make it.

===============================================================================
*/

/*
====================
idVRSystemOpenXR::PrepareVulkanSystem

An instance whose runtime supports Vulkan, and its headset. Runs while the
renderer starts, before the per-frame start, so it creates both on the spot.
====================
*/
bool idVRSystemOpenXR::PrepareVulkanSystem( void ) {
	// Automatic on the desktop leaves the device to the renderer: a headset
	// taken later restarts the renderer once, so the runtime can make it
	if ( !SessionWanted() || runtimeStopped ) {
		return false;
	}
	if ( instance == XR_NULL_HANDLE && !CreateInstance() ) {
		return false;
	}
	if ( createVulkanInstance == NULL ) {
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "OpenXR: the active runtime does not support Vulkan (%s); VR needs r_renderApi gl with it",
				VR_VULKAN_ENABLE2_EXTENSION_NAME );
			warned = true;
		}
		return false;
	}
	// a headset that is not there yet is asked for again by the frame loop
	nextSystemRetryTime = 0;
	return AcquireSystem();
}

bool idVRSystemOpenXR::CreateVulkanInstance( void *getInstanceProcAddr, const void *createInfo, void **outInstance, int *outResult ) {
	if ( getInstanceProcAddr == NULL || createInfo == NULL || outInstance == NULL || outResult == NULL || !PrepareVulkanSystem() ) {
		return false;
	}
	vrVulkanRequirements_t requirements;
	memset( &requirements, 0, sizeof( requirements ) );
	requirements.type = XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR;
	if ( !Check( getVulkanRequirements( instance, systemId, &requirements ), "xrGetVulkanGraphicsRequirements2KHR" ) ) {
		return false;
	}
	common->Printf( "OpenXR: the runtime creates the Vulkan renderer's instance (it supports Vulkan %u.%u to %u.%u)\n",
		static_cast<unsigned>( XR_VERSION_MAJOR( requirements.minApiVersionSupported ) ),
		static_cast<unsigned>( XR_VERSION_MINOR( requirements.minApiVersionSupported ) ),
		static_cast<unsigned>( XR_VERSION_MAJOR( requirements.maxApiVersionSupported ) ),
		static_cast<unsigned>( XR_VERSION_MINOR( requirements.maxApiVersionSupported ) ) );

	vrVulkanInstanceCreateInfo_t info;
	memset( &info, 0, sizeof( info ) );
	info.type = XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR;
	info.systemId = systemId;
	info.pfnGetInstanceProcAddr = getInstanceProcAddr;
	info.vulkanCreateInfo = createInfo;
	void *created = NULL;
	int32_t vulkanResult = 0;
	if ( !Check( createVulkanInstance( instance, &info, &created, &vulkanResult ), "xrCreateVulkanInstanceKHR" ) ) {
		// the renderer makes its own instance; VR then stays off on it
		return false;
	}
	*outInstance = created;
	*outResult = static_cast<int>( vulkanResult );
	if ( vulkanResult == 0 && created != NULL ) {
		vulkanInstance = created;
		vulkanPhysicalDevice = NULL;
		vulkanDevice = NULL;
		vulkanCreator = instance;
		vulkanSystemId = systemId;
	}
	return true;
}

bool idVRSystemOpenXR::GetVulkanPhysicalDevice( void *vulkanInstanceHandle, void **outPhysicalDevice ) {
	if ( vulkanInstanceHandle == NULL || outPhysicalDevice == NULL || vulkanInstanceHandle != vulkanInstance
			|| vulkanCreator == XR_NULL_HANDLE || vulkanCreator != instance || getVulkanDevice == NULL ) {
		return false;
	}
	vrVulkanDeviceGetInfo_t getInfo;
	memset( &getInfo, 0, sizeof( getInfo ) );
	getInfo.type = XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR;
	getInfo.systemId = systemId;
	getInfo.vulkanInstance = vulkanInstanceHandle;
	void *physicalDevice = NULL;
	if ( !Check( getVulkanDevice( instance, &getInfo, &physicalDevice ), "xrGetVulkanGraphicsDevice2KHR" ) || physicalDevice == NULL ) {
		return false;
	}
	vulkanPhysicalDevice = physicalDevice;
	*outPhysicalDevice = physicalDevice;
	return true;
}

bool idVRSystemOpenXR::CreateVulkanDevice( void *getInstanceProcAddr, void *physicalDevice, const void *createInfo, void **outDevice, int *outResult ) {
	if ( getInstanceProcAddr == NULL || physicalDevice == NULL || createInfo == NULL || outDevice == NULL || outResult == NULL
			|| physicalDevice != vulkanPhysicalDevice || vulkanCreator == XR_NULL_HANDLE || vulkanCreator != instance
			|| createVulkanDevice == NULL ) {
		return false;
	}
	vrVulkanDeviceCreateInfo_t info;
	memset( &info, 0, sizeof( info ) );
	info.type = XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR;
	info.systemId = systemId;
	info.pfnGetInstanceProcAddr = getInstanceProcAddr;
	info.vulkanPhysicalDevice = physicalDevice;
	info.vulkanCreateInfo = createInfo;
	void *created = NULL;
	int32_t vulkanResult = 0;
	if ( !Check( createVulkanDevice( instance, &info, &created, &vulkanResult ), "xrCreateVulkanDeviceKHR" ) ) {
		return false;
	}
	*outDevice = created;
	*outResult = static_cast<int>( vulkanResult );
	if ( vulkanResult == 0 && created != NULL ) {
		vulkanDevice = created;
		common->Printf( "OpenXR: the runtime created the Vulkan renderer's device\n" );
	}
	return true;
}

/*
====================
idVRSystemOpenXR::RequestVulkanRendererRestart

Once per runtime instance: a renderer whose device a restart cannot route
through the runtime (the runtime refused it) must not restart forever. The
restart goes ahead of whatever the command buffer holds, but a script that
is waiting holds the buffer, so until the renderer stops the session retry
leaves it alone.
====================
*/
void idVRSystemOpenXR::RequestVulkanRendererRestart( void ) {
	if ( vulkanRestartQueued != 0 && Sys_Milliseconds() - vulkanRestartQueued < VR_RESTART_PENDING_MSEC ) {
		return;
	}
	vulkanRestartQueued = 0;
	if ( vulkanRestartFor == instance ) {
		static XrInstance warnedFor = XR_NULL_HANDLE;
		if ( warnedFor != instance ) {
			common->Warning( "OpenXR: the runtime did not create the Vulkan renderer's device; VR stays off (vr_restart tries again)" );
			warnedFor = instance;
		}
		return;
	}
	vulkanRestartFor = instance;
	vulkanRestartQueued = Max( 1, Sys_Milliseconds() );
	common->Printf( "OpenXR: restarting the Vulkan renderer so the runtime can create its device for the headset\n" );
	cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "vid_restart\n" );
}

bool VR_ConsumeFocusLoss( void ) {
	return vrOpenXR != NULL && vrOpenXR->ConsumeFocusLoss();
}

void VR_UsercmdAnglesCleared( void ) {
	if ( vrOpenXR != NULL ) {
		vrOpenXR->ResetBodyYaw();
	}
}

bool VR_CreateVulkanInstance( void *getInstanceProcAddr, const void *createInfo, void **outInstance, int *outResult ) {
	return vrOpenXR != NULL && vrOpenXR->CreateVulkanInstance( getInstanceProcAddr, createInfo, outInstance, outResult );
}

bool VR_GetVulkanPhysicalDevice( void *instance, void **outPhysicalDevice ) {
	return vrOpenXR != NULL && vrOpenXR->GetVulkanPhysicalDevice( instance, outPhysicalDevice );
}

bool VR_CreateVulkanDevice( void *getInstanceProcAddr, void *physicalDevice, const void *createInfo, void **outDevice, int *outResult ) {
	return vrOpenXR != NULL && vrOpenXR->CreateVulkanDevice( getInstanceProcAddr, physicalDevice, createInfo, outDevice, outResult );
}

/*
====================
idVRSystemOpenXR::CreateSession
====================
*/
bool idVRSystemOpenXR::CreateSession( void ) {
	renderVRGraphicsBinding_t binding;
	if ( !renderSystem->GetVRGraphicsBinding( binding ) ) {
		static bool warned = false;
		if ( !warned ) {
#if defined( __ANDROID__ )
			common->Warning( "OpenXR: the OpenGL ES renderer has no EGL context to share with the runtime; VR stays off" );
#else
			common->Warning( "OpenXR: VR needs the OpenGL or the Vulkan renderer (r_renderApi gl or vulkan); VR stays off" );
#endif
			warned = true;
		}
		return false;
	}

	XrSessionCreateInfo createInfo;
	memset( &createInfo, 0, sizeof( createInfo ) );
	createInfo.type = XR_TYPE_SESSION_CREATE_INFO;
	createInfo.systemId = systemId;
#if defined( _WIN32 )
	XrGraphicsBindingOpenGLWin32KHR win32Binding;
#elif defined( __ANDROID__ )
	vrGLESAndroidGraphicsBinding_t glesBinding;
#else
	vrXlibGraphicsBinding_t xlibBinding;
	vrEGLGraphicsBinding_t eglBinding;
#endif
	vrVulkanGraphicsBinding_t vulkanBinding;

	if ( binding.kind == RENDER_VR_BINDING_VULKAN ) {
		if ( getVulkanRequirements == NULL ) {
			static bool warned = false;
			if ( !warned ) {
				common->Warning( "OpenXR: the active runtime does not support Vulkan (%s); VR needs r_renderApi gl with it",
					VR_VULKAN_ENABLE2_EXTENSION_NAME );
				warned = true;
			}
			return false;
		}
		if ( binding.vkDevice == NULL || binding.vkDevice != vulkanDevice || vulkanCreator != instance ) {
			// the renderer made its device before VR asked for one, or for an
			// earlier runtime instance; only a device the runtime creates binds
			RequestVulkanRendererRestart();
			return false;
		}
		if ( vulkanSystemId != systemId ) {
			// the headset system changed since this Vulkan device was created
			vulkanRestartFor = XR_NULL_HANDLE;
			RequestVulkanRendererRestart();
			return false;
		}
		// the requirements call must precede the session on this instance
		vrVulkanRequirements_t requirements;
		memset( &requirements, 0, sizeof( requirements ) );
		requirements.type = XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR;
		if ( !Check( getVulkanRequirements( instance, systemId, &requirements ), "xrGetVulkanGraphicsRequirements2KHR" ) ) {
			return false;
		}
		memset( &vulkanBinding, 0, sizeof( vulkanBinding ) );
		vulkanBinding.type = XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR;
		vulkanBinding.instance = binding.vkInstance;
		vulkanBinding.physicalDevice = binding.vkPhysicalDevice;
		vulkanBinding.device = binding.vkDevice;
		vulkanBinding.queueFamilyIndex = binding.vkQueueFamilyIndex;
		vulkanBinding.queueIndex = binding.vkQueueIndex;
		createInfo.next = &vulkanBinding;
		graphicsApi = VR_GRAPHICS_VULKAN;
	} else {
		XrGraphicsRequirementsOpenGLKHR requirements;
		memset( &requirements, 0, sizeof( requirements ) );
		requirements.type = VR_GL_IS_ES ? XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR : XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR;
		if ( getGLRequirements == NULL ) {
			static bool warned = false;
			if ( !warned ) {
				common->Warning( "OpenXR: the active runtime does not support OpenGL (%s); VR needs r_renderApi vulkan with it",
					XR_KHR_OPENGL_ENABLE_EXTENSION_NAME );
				warned = true;
			}
			return false;
		}
		if ( binding.kind == RENDER_VR_BINDING_EGL && !haveEGL && !VR_GL_IS_ES ) {
			static bool warned = false;
			if ( !warned ) {
				common->Warning( "OpenXR: the OpenGL renderer runs on EGL (native Wayland) and the active runtime cannot bind it (%s); "
					"use r_renderApi vulkan, or start openQ4 with OPENQ4_FORCE_X11=1", VR_EGL_ENABLE_EXTENSION_NAME );
				warned = true;
			}
			return false;
		}
		if ( !Check( getGLRequirements( instance, systemId, &requirements ), "xrGetOpenGLGraphicsRequirementsKHR" ) ) {
			return false;
		}
		const XrVersion contextVersion = XR_MAKE_VERSION( binding.glMajor, binding.glMinor, 0 );
		if ( contextVersion < requirements.minApiVersionSupported ) {
			common->Warning( "OpenXR: the runtime needs OpenGL%s %u.%u, the renderer's context is %d.%d; VR stays off", VR_GL_IS_ES ? " ES" : "",
				static_cast<unsigned>( XR_VERSION_MAJOR( requirements.minApiVersionSupported ) ),
				static_cast<unsigned>( XR_VERSION_MINOR( requirements.minApiVersionSupported ) ),
				binding.glMajor, binding.glMinor );
			return false;
		}
#if defined( _WIN32 )
		memset( &win32Binding, 0, sizeof( win32Binding ) );
		win32Binding.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR;
		win32Binding.hDC = static_cast<HDC>( binding.wglDC );
		win32Binding.hGLRC = static_cast<HGLRC>( binding.wglContext );
		createInfo.next = &win32Binding;
#elif defined( __ANDROID__ )
		if ( binding.kind != RENDER_VR_BINDING_EGL ) {
			return false;
		}
		memset( &glesBinding, 0, sizeof( glesBinding ) );
		glesBinding.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR;
		glesBinding.display = binding.eglDisplay;
		glesBinding.config = binding.eglConfig;
		glesBinding.context = binding.eglContext;
		createInfo.next = &glesBinding;
#else
		if ( binding.kind == RENDER_VR_BINDING_EGL ) {
			memset( &eglBinding, 0, sizeof( eglBinding ) );
			eglBinding.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX;
			eglBinding.getProcAddress = binding.eglGetProcAddress;
			eglBinding.display = binding.eglDisplay;
			eglBinding.config = binding.eglConfig;
			eglBinding.context = binding.eglContext;
			createInfo.next = &eglBinding;
		} else {
			memset( &xlibBinding, 0, sizeof( xlibBinding ) );
			xlibBinding.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR;
			xlibBinding.xDisplay = binding.glxDisplay;
			xlibBinding.visualid = binding.glxVisualId;
			xlibBinding.glxFBConfig = binding.glxFBConfig;
			xlibBinding.glxDrawable = binding.glxDrawable;
			xlibBinding.glxContext = binding.glxContext;
			createInfo.next = &xlibBinding;
		}
#endif
		graphicsApi = VR_GRAPHICS_OPENGL;
	}
	if ( !Check( xrCreateSession( instance, &createInfo, &session ), "xrCreateSession" ) ) {
		session = XR_NULL_HANDLE;
		graphicsApi = VR_GRAPHICS_NONE;
		return false;
	}
	sessionState = XR_SESSION_STATE_UNKNOWN;

	// spaces: the base space (vr_playSpace) carries tracking, projection and
	// the virtual screen; VIEW the HUD
	if ( !CreateBaseSpace() ) {
		DestroySession();
		return false;
	}
	XrReferenceSpaceCreateInfo spaceInfo;
	memset( &spaceInfo, 0, sizeof( spaceInfo ) );
	spaceInfo.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO;
	spaceInfo.poseInReferenceSpace = VR_IdentityPose();
	spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
	if ( !Check( xrCreateReferenceSpace( session, &spaceInfo, &viewSpace ), "xrCreateReferenceSpace( VIEW )" ) ) {
		DestroySession();
		return false;
	}

	// views
	uint32_t viewCount = 0;
	if ( !Check( xrEnumerateViewConfigurationViews( instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &viewCount, NULL ), "xrEnumerateViewConfigurationViews" )
			|| viewCount != VR_NUM_EYES ) {
		common->Warning( "OpenXR: the headset does not offer a two-view stereo configuration" );
		DestroySession();
		return false;
	}
	XrViewConfigurationView configViews[VR_NUM_EYES];
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		memset( &configViews[i], 0, sizeof( configViews[i] ) );
		configViews[i].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
	}
	if ( !Check( xrEnumerateViewConfigurationViews( instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, VR_NUM_EYES, &viewCount, configViews ), "xrEnumerateViewConfigurationViews" ) || viewCount != VR_NUM_EYES ) {
		DestroySession();
		return false;
	}
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		if ( configViews[i].recommendedImageRectWidth == 0 || configViews[i].recommendedImageRectHeight == 0
				|| configViews[i].maxImageRectWidth < 64 || configViews[i].maxImageRectHeight < 64
				|| configViews[i].recommendedImageRectWidth > configViews[i].maxImageRectWidth
				|| configViews[i].recommendedImageRectHeight > configViews[i].maxImageRectHeight ) {
			common->Warning( "OpenXR: invalid or unsupported eye image dimensions" );
			DestroySession();
			return false;
		}
	}
	recommendedEyeWidth = static_cast<int>( configViews[0].recommendedImageRectWidth );
	recommendedEyeHeight = static_cast<int>( configViews[0].recommendedImageRectHeight );
	const float scale = idMath::ClampFloat( 0.5f, 2.0f, vr_renderScale.GetFloat() );
	const int maxWidth = static_cast<int>( Min( Min( configViews[0].maxImageRectWidth, configViews[1].maxImageRectWidth ), static_cast<uint32_t>( 8192 ) ) );
	const int maxHeight = static_cast<int>( Min( Min( configViews[0].maxImageRectHeight, configViews[1].maxImageRectHeight ), static_cast<uint32_t>( 8192 ) ) );
	const int eyeWidth = idMath::ClampInt( 64, Max( 64, maxWidth ), static_cast<int>( recommendedEyeWidth * scale + 0.5f ) );
	const int eyeHeight = idMath::ClampInt( 64, Max( 64, maxHeight ), static_cast<int>( recommendedEyeHeight * scale + 0.5f ) );

	// blend mode: an opaque display; anything else blends with the real world
	uint32_t blendCount = 0;
	blendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
	if ( Check( xrEnumerateEnvironmentBlendModes( instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &blendCount, NULL ), "xrEnumerateEnvironmentBlendModes" ) && blendCount > 0 && blendCount <= 16 ) {
		idList<XrEnvironmentBlendMode> modes;
		modes.SetNum( static_cast<int>( blendCount ) );
		if ( Check( xrEnumerateEnvironmentBlendModes( instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, blendCount, &blendCount, modes.Ptr() ), "xrEnumerateEnvironmentBlendModes" ) && blendCount == static_cast<uint32_t>( modes.Num() ) ) {
			blendMode = modes[0];
			for ( int i = 0; i < modes.Num(); i++ ) {
				if ( modes[i] == XR_ENVIRONMENT_BLEND_MODE_OPAQUE ) {
					blendMode = modes[i];
				}
			}
		}
	}
	if ( recovery != RECOVERY_NONE ) {
		return false;
	}

	if ( !SelectSwapchainFormat( binding.vkColorFormat ) ) {
		common->Warning( "OpenXR: the runtime offers no usable 8-bit colour swapchain format" );
		DestroySession();
		return false;
	}

	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		if ( !CreateSwapchain( eyeSwapchains[i], eyeWidth, eyeHeight ) ) {
			DestroySession();
			return false;
		}
	}
	int screenWidth = VR_SCREEN_WIDTH, screenHeight = VR_SCREEN_HEIGHT;
	ScreenSizeForWindow( screenWidth, screenHeight );
	if ( !CreateSwapchain( screenSwapchain, screenWidth, screenHeight ) ) {
		DestroySession();
		return false;
	}
	screenResizeFailedWidth = screenResizeFailedHeight = 0;

	if ( !CreateActions() ) {
		// tracking and presentation still work without controllers
		common->Warning( "OpenXR: controller input is unavailable" );
		DestroyActions();
		if ( recovery != RECOVERY_NONE ) {
			return false;
		}
	}

	// the headset's refresh rate, clocks and frame thread, where the runtime
	// lets a game choose them
	refreshRate = 0.0f;
	refreshRateRequested = false;
	thermalLevel[0] = thermalLevel[1] = XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT;
	RegisterFrameThread();
	ApplyPerformanceLevel();
	ApplyRefreshRate();
	if ( recovery != RECOVERY_NONE ) {
		return false;
	}

	recenterRequested = true;
	screenAnchored = false;
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	bodyYawValid = false;
	bodyYawFromHead = true;
	bodyYawResetPending = false;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	focusedOnce = false;
	lastHeadPositionValid = false;
	common->Printf( "OpenXR: session created, eyes %dx%d (recommended %dx%d), virtual screen %dx%d\n",
		eyeWidth, eyeHeight, recommendedEyeWidth, recommendedEyeHeight, screenWidth, screenHeight );
	return true;
}

void idVRSystemOpenXR::DestroySession( void ) {
	// Session destruction abandons any outstanding frame and images. Do not
	// release here: a failed wait never granted permission to release, and a
	// release failure must not recursively enter teardown.
	frameOpen = false;
	frameShouldRender = false;
	ReleaseInput();
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	bodyYawValid = false;
	bodyYawFromHead = true;
	bodyYawResetPending = false;
	memset( &frame, 0, sizeof( frame ) );
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	memset( aimLocalValid, 0, sizeof( aimLocalValid ) );
	memset( gripLocalValid, 0, sizeof( gripLocalValid ) );
	headLocalValid = false;
	handPanel.valid = false;
	panelActive = false;
	panelMsec = 0;
	lastFrameHud = false;
	ReleaseRendererImages();
	DestroyActions();
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		DestroySwapchain( eyeSwapchains[i] );
	}
	DestroySwapchain( screenSwapchain );
	if ( localSpace != XR_NULL_HANDLE ) {
		xrDestroySpace( localSpace );
		localSpace = XR_NULL_HANDLE;
	}
	if ( viewSpace != XR_NULL_HANDLE ) {
		xrDestroySpace( viewSpace );
		viewSpace = XR_NULL_HANDLE;
	}
	const XrSession oldSession = session;
	session = XR_NULL_HANDLE;
	if ( oldSession != XR_NULL_HANDLE ) {
		xrDestroySession( oldSession );
		common->Printf( "OpenXR: session closed\n" );
	}
	sessionRunning = false;
	sessionFocused = false;
	sessionState = XR_SESSION_STATE_UNKNOWN;
	graphicsApi = VR_GRAPHICS_NONE;
	viewsValid = false;
	frameDisplayPeriod = 0;
	spaceChangePending = false;
	interactionProfile.Clear();
	refreshRate = 0.0f;
	refreshRateRequested = false;
	thermalLevel[0] = thermalLevel[1] = XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT;
}

/*
====================
idVRSystemOpenXR::ReleaseInput

The controllers no longer drive anything: the stick's movement stops, every
key they hold is released and the menu pointer goes. A session that ends, or
that the runtime stops, must not leave the player running and firing.
====================
*/
void idVRSystemOpenXR::ReleaseInput( void ) {
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	inputValid = false;
	moveForward = moveRight = 0.0f;
	physicalCrouch = false;
	roomScaleWalking = false;
	roomScaleStickIdle = true;
	memset( hands, 0, sizeof( hands ) );
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	if ( pointerOnScreen ) {
		pointerOnScreen = false;
		Sys_PostVRPointer( false, 0.0f, 0.0f );
	}
	lastPointerGui = NULL;
	fingerOnPanel = false;
	VR_TouchReset( panelTouch );
	for ( int i = 0; i < VR_MAX_KEY_SLOTS; i++ ) {
		UpdateKey( i, heldKeys[i], false );
	}
	weaponSqueezeHeld = false;
	offSqueezeHeld = false;
	twoHanded = false;
	twoHandedPistol = false;
	pistolGripOffset = VR_QuatIdentity();
	recenterHoldMsec = 0;
	recenterHeld = false;
}

/*
====================
idVRSystemOpenXR::CreateBaseSpace

The reference space vr_playSpace asks for (VR_ChoosePlaySpace): seated play
on LOCAL, standing play on STAGE, else LOCAL_FLOOR, else head-relative LOCAL
with a warning. Replaces the current base space, so it runs only between
frames, and recentres: the new origin starts under the head, so the body
neither jumps nor walks the difference a second time.
====================
*/
bool idVRSystemOpenXR::CreateBaseSpace( void ) {
	vr_playSpace.ClearModified();
	bool haveStage = false;
	bool haveFloor = false;
	uint32_t count = 0;
	if ( Check( xrEnumerateReferenceSpaces( session, 0, &count, NULL ), "xrEnumerateReferenceSpaces" ) && count > 0 && count <= 64 ) {
		XrReferenceSpaceType types[64];
		if ( Check( xrEnumerateReferenceSpaces( session, count, &count, types ), "xrEnumerateReferenceSpaces" ) && count <= 64 ) {
			for ( uint32_t i = 0; i < count; i++ ) {
				haveStage = haveStage || types[i] == XR_REFERENCE_SPACE_TYPE_STAGE;
				haveFloor = haveFloor || ( haveLocalFloor && types[i] == VR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR );
			}
		}
	}
	if ( recovery != RECOVERY_NONE ) {
		return false;
	}
	const vrPlaySpaceChoice_t choice = VR_ChoosePlaySpace( vr_playSpace.GetInteger(), haveStage, haveFloor );
	XrReferenceSpaceType type = choice.space == VR_BASE_SPACE_STAGE ? XR_REFERENCE_SPACE_TYPE_STAGE
		: choice.space == VR_BASE_SPACE_LOCAL_FLOOR ? VR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR : XR_REFERENCE_SPACE_TYPE_LOCAL;
	bool standing = choice.standing;
	XrReferenceSpaceCreateInfo spaceInfo;
	memset( &spaceInfo, 0, sizeof( spaceInfo ) );
	spaceInfo.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO;
	spaceInfo.poseInReferenceSpace = VR_IdentityPose();
	spaceInfo.referenceSpaceType = type;
	XrSpace created = XR_NULL_HANDLE;
	if ( !Check( xrCreateReferenceSpace( session, &spaceInfo, &created ), "xrCreateReferenceSpace( base )" ) ) {
		if ( recovery != RECOVERY_NONE || type == XR_REFERENCE_SPACE_TYPE_LOCAL ) {
			return false;
		}
		// a floor-level space the runtime listed and would not make
		type = XR_REFERENCE_SPACE_TYPE_LOCAL;
		standing = false;
		spaceInfo.referenceSpaceType = type;
		created = XR_NULL_HANDLE;
		if ( !Check( xrCreateReferenceSpace( session, &spaceInfo, &created ), "xrCreateReferenceSpace( LOCAL )" ) ) {
			return false;
		}
	}
	if ( localSpace != XR_NULL_HANDLE ) {
		xrDestroySpace( localSpace );
	}
	localSpace = created;
	baseSpaceType = type;
	standingPlay = standing;
	playSpaceFallback = choice.fallback || ( choice.standing && !standing );
	UpdateStageBounds();
	// the new space starts from its own recentre; a move the runtime announced
	// for the old one no longer applies
	spaceChangePending = false;
	recenterRequested = true;
	screenAnchored = false;
	handPanel.valid = false;
	panelActive = false;
	panelMsec = 0;
	lastFrameHud = false;
	const char *const baseName = type == XR_REFERENCE_SPACE_TYPE_STAGE ? "STAGE"
		: type == VR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR ? "LOCAL_FLOOR" : "LOCAL";
	common->Printf( "OpenXR: play space %s on %s\n", standingPlay ? "standing" : "seated", baseName );
	if ( playSpaceFallback ) {
		common->Warning( "OpenXR: the runtime offers no floor-level space (STAGE or %s); standing play measures your height "
			"from where you recentre, as seated play does", VR_LOCAL_FLOOR_EXTENSION_NAME );
	}
	return true;
}

// The play area of standing play on STAGE; the runtime may redraw it mid-session.
void idVRSystemOpenXR::UpdateStageBounds( void ) {
	stageBoundsValid = false;
	if ( session == XR_NULL_HANDLE || baseSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE ) {
		return;
	}
	XrExtent2Df bounds;
	bounds.width = bounds.height = 0.0f;
	if ( xrGetReferenceSpaceBoundsRect( session, XR_REFERENCE_SPACE_TYPE_STAGE, &bounds ) == XR_SUCCESS
			&& bounds.width > 0.0f && bounds.height > 0.0f ) {
		stageBounds = bounds;
		stageBoundsValid = true;
	}
}

/*
====================
idVRSystemOpenXR::ApplyRefreshRate

XR_FB_display_refresh_rate: the fastest rate the headset offers up to
vr_refreshRate (VR_ChooseRefreshRate). Setting 0 again after a request
returns the headset to its own rate. The runtime confirms a change with an
event, which updates refreshRate.
====================
*/
void idVRSystemOpenXR::ApplyRefreshRate( void ) {
	vr_refreshRate.ClearModified();
	if ( session == XR_NULL_HANDLE || enumerateRefreshRates == NULL || requestRefreshRate == NULL ) {
		return;
	}
	if ( refreshRate <= 0.0f && getRefreshRate != NULL ) {
		float current = 0.0f;
		if ( CheckOptional( getRefreshRate( session, &current ), "xrGetDisplayRefreshRateFB" ) && current > 0.0f ) {
			refreshRate = current;
		}
	}
	uint32_t count = 0;
	float rates[VR_MAX_REFRESH_RATES];
	if ( !CheckOptional( enumerateRefreshRates( session, 0, &count, NULL ), "xrEnumerateDisplayRefreshRatesFB" )
			|| count == 0 || count > static_cast<uint32_t>( VR_MAX_REFRESH_RATES )
			|| !CheckOptional( enumerateRefreshRates( session, count, &count, rates ), "xrEnumerateDisplayRefreshRatesFB" )
			|| count == 0 || count > static_cast<uint32_t>( VR_MAX_REFRESH_RATES ) ) {
		return;
	}
	const float chosen = VR_ChooseRefreshRate( vr_refreshRate.GetFloat(), rates, static_cast<int>( count ) );
	if ( chosen <= 0.0f && !refreshRateRequested ) {
		return;		// the headset keeps its own rate
	}
	// 0 asks the runtime to choose again
	if ( CheckOptional( requestRefreshRate( session, chosen ), "xrRequestDisplayRefreshRateFB" ) ) {
		refreshRateRequested = chosen > 0.0f;
		if ( chosen > 0.0f ) {
			common->Printf( "OpenXR: asked the headset for %.0f Hz\n", chosen );
		} else {
			common->Printf( "OpenXR: the headset chooses its refresh rate again\n" );
		}
	}
}

/*
====================
idVRSystemOpenXR::ApplyPerformanceLevel

XR_EXT_performance_settings: the clocks vr_performanceLevel asks for, for
the CPU and the GPU. 0 asks for nothing, which leaves a level set earlier in
the session until the next one.
====================
*/
void idVRSystemOpenXR::ApplyPerformanceLevel( void ) {
	vr_performanceLevel.ClearModified();
	const int level = VR_PerformanceSettingsLevel( vr_performanceLevel.GetInteger() );
	if ( session == XR_NULL_HANDLE || setPerformanceLevel == NULL || level < 0 ) {
		return;
	}
	const XrPerfSettingsDomainEXT domains[2] = { XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_DOMAIN_GPU_EXT };
	bool applied = true;
	for ( int i = 0; i < 2; i++ ) {
		applied = CheckOptional( setPerformanceLevel( session, domains[i], static_cast<XrPerfSettingsLevelEXT>( level ) ),
			"xrPerfSettingsSetPerformanceLevelEXT" ) && applied;
	}
	if ( applied ) {
		common->Printf( "OpenXR: headset CPU and GPU held at %s\n",
			level == XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT ? "sustained high"
			: level == XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT ? "sustained low" : "power savings" );
	}
}

/*
====================
idVRSystemOpenXR::RegisterFrameThread

XR_KHR_android_thread_settings: on a standalone headset the thread that
creates the session runs the game and submits every GLES frame, so the
runtime schedules it as both the application's and the renderer's main
thread.
====================
*/
void idVRSystemOpenXR::RegisterFrameThread( void ) {
#if defined( __ANDROID__ )
	if ( session == XR_NULL_HANDLE || setAndroidThread == NULL ) {
		return;
	}
	const uint32_t thread = static_cast<uint32_t>( gettid() );
	if ( CheckOptional( setAndroidThread( session, VR_ANDROID_THREAD_TYPE_APPLICATION_MAIN, thread ), "xrSetAndroidApplicationThreadKHR" )
			&& CheckOptional( setAndroidThread( session, VR_ANDROID_THREAD_TYPE_RENDERER_MAIN, thread ), "xrSetAndroidApplicationThreadKHR" ) ) {
		common->Printf( "OpenXR: thread %u carries the frame\n", thread );
	}
#endif
}

/*
====================
idVRSystemOpenXR::ReleaseRendererImages

Before swapchains are destroyed: OpenXR requires every submitted graphics
command that uses their images to have completed. A Vulkan renderer may
still have frames in flight, so it waits for them; the frame it presents
is cleared as SetVRFrame( NULL ) would.
====================
*/
void idVRSystemOpenXR::ReleaseRendererImages( void ) {
	if ( !rendererReady || renderSystem == NULL ) {
		return;
	}
	renderVRFrame_t release;
	memset( &release, 0, sizeof( release ) );
	release.releaseImages = true;
	renderSystem->SetVRFrame( &release );
}

bool idVRSystemOpenXR::CreateSwapchain( swapchain_t &swapchain, int width, int height ) {
	XrSwapchainCreateInfo createInfo;
	memset( &createInfo, 0, sizeof( createInfo ) );
	createInfo.type = XR_TYPE_SWAPCHAIN_CREATE_INFO;
	createInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
	createInfo.format = swapchainFormat;
	createInfo.sampleCount = 1;
	createInfo.width = static_cast<uint32_t>( width );
	createInfo.height = static_cast<uint32_t>( height );
	createInfo.faceCount = 1;
	createInfo.arraySize = 1;
	createInfo.mipCount = 1;
	swapchain.handle = XR_NULL_HANDLE;
	swapchain.acquired = false;
	swapchain.acquiredIndex = 0;
	swapchain.images.Clear();
	if ( !Check( xrCreateSwapchain( session, &createInfo, &swapchain.handle ), "xrCreateSwapchain" ) ) {
		swapchain.handle = XR_NULL_HANDLE;
		return false;
	}
	uint32_t imageCount = 0;
	if ( !Check( xrEnumerateSwapchainImages( swapchain.handle, 0, &imageCount, NULL ), "xrEnumerateSwapchainImages" )
			|| imageCount == 0 || imageCount > VR_MAX_SWAPCHAIN_IMAGES ) {
		DestroySwapchain( swapchain );
		return false;
	}
	// a bounded count was checked above; each image must be filled and real
	const uint32_t capacity = imageCount;
	if ( graphicsApi == VR_GRAPHICS_VULKAN ) {
		idList<vrVulkanSwapchainImage_t> images;
		images.SetNum( static_cast<int>( imageCount ) );
		for ( int i = 0; i < images.Num(); i++ ) {
			images[i].type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
			images[i].next = NULL;
			images[i].image = 0;
		}
		if ( !Check( xrEnumerateSwapchainImages( swapchain.handle, capacity, &imageCount,
				reinterpret_cast<XrSwapchainImageBaseHeader *>( images.Ptr() ) ), "xrEnumerateSwapchainImages" ) || imageCount != capacity ) {
			DestroySwapchain( swapchain );
			return false;
		}
		for ( int i = 0; i < images.Num(); i++ ) {
			if ( images[i].image == 0 ) {
				DestroySwapchain( swapchain );
				return false;
			}
			swapchain.images.Append( images[i].image );
		}
	} else {
		idList<XrSwapchainImageOpenGLKHR> images;
		images.SetNum( static_cast<int>( imageCount ) );
		for ( int i = 0; i < images.Num(); i++ ) {
			// XrSwapchainImageOpenGLESKHR has the same layout
			images[i].type = VR_GL_IS_ES ? XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR : XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR;
			images[i].next = NULL;
			images[i].image = 0;
		}
		if ( !Check( xrEnumerateSwapchainImages( swapchain.handle, capacity, &imageCount,
				reinterpret_cast<XrSwapchainImageBaseHeader *>( images.Ptr() ) ), "xrEnumerateSwapchainImages" ) || imageCount != capacity ) {
			DestroySwapchain( swapchain );
			return false;
		}
		for ( int i = 0; i < images.Num(); i++ ) {
			if ( images[i].image == 0 ) {
				DestroySwapchain( swapchain );
				return false;
			}
			swapchain.images.Append( images[i].image );
		}
	}
	swapchain.width = width;
	swapchain.height = height;
	return true;
}

/*
====================
idVRSystemOpenXR::SelectSwapchainFormat

sRGB, so the compositor reads the engine's gamma-encoded bytes as they are:
the renderer copies its targets into the images without converting them.
A Vulkan renderer's eyes share its window's pipelines when the images have the
window's channel order.
====================
*/
bool idVRSystemOpenXR::SelectSwapchainFormat( int rendererVulkanFormat ) {
	swapchainFormat = 0;
	uint32_t formatCount = 0;
	if ( !Check( xrEnumerateSwapchainFormats( session, 0, &formatCount, NULL ), "xrEnumerateSwapchainFormats" )
			|| formatCount == 0 || formatCount > 256 ) {
		return false;
	}
	idList<int64_t> formats;
	formats.SetNum( static_cast<int>( formatCount ) );
	if ( !Check( xrEnumerateSwapchainFormats( session, formatCount, &formatCount, formats.Ptr() ), "xrEnumerateSwapchainFormats" )
			|| formatCount != static_cast<uint32_t>( formats.Num() ) ) {
		return false;
	}
	const int64_t glPreferred[] = { GL_SRGB8_ALPHA8, GL_RGBA8 };
	const bool windowBGRA = rendererVulkanFormat == VR_VK_FORMAT_B8G8R8A8_UNORM || rendererVulkanFormat == VR_VK_FORMAT_B8G8R8A8_SRGB;
	const int64_t vulkanPreferred[] = {
		windowBGRA ? VR_VK_FORMAT_B8G8R8A8_SRGB : VR_VK_FORMAT_R8G8B8A8_SRGB,
		windowBGRA ? VR_VK_FORMAT_R8G8B8A8_SRGB : VR_VK_FORMAT_B8G8R8A8_SRGB,
		windowBGRA ? VR_VK_FORMAT_B8G8R8A8_UNORM : VR_VK_FORMAT_R8G8B8A8_UNORM,
		windowBGRA ? VR_VK_FORMAT_R8G8B8A8_UNORM : VR_VK_FORMAT_B8G8R8A8_UNORM };
	const bool vulkan = graphicsApi == VR_GRAPHICS_VULKAN;
	const int64_t *preferred = vulkan ? vulkanPreferred : glPreferred;
	const int numPreferred = vulkan ? 4 : 2;
	const int numSRGB = vulkan ? 2 : 1;
	for ( int p = 0; p < numPreferred && swapchainFormat == 0; p++ ) {
		for ( int i = 0; i < formats.Num(); i++ ) {
			if ( formats[i] == preferred[p] ) {
				swapchainFormat = formats[i];
				if ( p >= numSRGB ) {
					common->Warning( "OpenXR: the runtime offers no sRGB swapchain format; colours may look washed out" );
				}
				break;
			}
		}
	}
	return swapchainFormat != 0;
}

void idVRSystemOpenXR::DestroySwapchain( swapchain_t &swapchain ) {
	const XrSwapchain handle = swapchain.handle;
	swapchain.handle = XR_NULL_HANDLE;
	swapchain.images.Clear();
	swapchain.acquired = false;
	swapchain.acquiredIndex = 0;
	swapchain.width = swapchain.height = 0;
	if ( handle != XR_NULL_HANDLE ) {
		xrDestroySwapchain( handle );
	}
}

/*
====================
idVRSystemOpenXR::CreateActions
====================
*/
bool idVRSystemOpenXR::CreateActions( void ) {
	handPaths[VR_HAND_LEFT] = Path( "/user/hand/left" );
	handPaths[VR_HAND_RIGHT] = Path( "/user/hand/right" );
	if ( handPaths[VR_HAND_LEFT] == XR_NULL_PATH || handPaths[VR_HAND_RIGHT] == XR_NULL_PATH ) {
		return false;
	}

	const idLangDict *strings = common->GetLanguageDict();
	XrActionSetCreateInfo setInfo;
	memset( &setInfo, 0, sizeof( setInfo ) );
	setInfo.type = XR_TYPE_ACTION_SET_CREATE_INFO;
	idStr::Copynz( setInfo.actionSetName, "gameplay", sizeof( setInfo.actionSetName ) );
	idStr::Copynz( setInfo.localizedActionSetName, strings->GetString( "#str_230110" ), sizeof( setInfo.localizedActionSetName ) );
	if ( !Check( xrCreateActionSet( instance, &setInfo, &actionSet ), "xrCreateActionSet" ) ) {
		actionSet = XR_NULL_HANDLE;
		return false;
	}

	for ( int i = 0; i < VR_ACTION_COUNT; i++ ) {
		XrActionCreateInfo actionInfo;
		memset( &actionInfo, 0, sizeof( actionInfo ) );
		actionInfo.type = XR_TYPE_ACTION_CREATE_INFO;
		actionInfo.actionType = vrActionTypes[i];
		idStr::Copynz( actionInfo.actionName, vrActionNames[i], sizeof( actionInfo.actionName ) );
		idStr::Copynz( actionInfo.localizedActionName, strings->GetString( vrActionLocalizedNames[i] ), sizeof( actionInfo.localizedActionName ) );
		actionInfo.countSubactionPaths = VR_NUM_HANDS;
		actionInfo.subactionPaths = handPaths;
		if ( !Check( xrCreateAction( actionSet, &actionInfo, &actions[i] ), "xrCreateAction" ) ) {
			DestroyActions();
			return false;
		}
	}

	// every profile the runtime knows gets the same layout; a profile it
	// rejects (an extension profile on an older runtime) is simply skipped
	for ( size_t p = 0; p < sizeof( vrProfiles ) / sizeof( vrProfiles[0] ); p++ ) {
		const vrProfile_t &profile = vrProfiles[p];
		if ( !haveFrameController && idStr::Cmp( profile.path, "/interaction_profiles/valve/frame_controller_valve" ) == 0 ) {
			continue;
		}
		idList<XrActionSuggestedBinding> suggested;
		for ( int b = 0; b < profile.numBindings; b++ ) {
			const vrBinding_t &binding = profile.bindings[b];
			XrActionSuggestedBinding entry;
			entry.action = actions[binding.action];
			entry.binding = Path( va( "/user/hand/%s/%s", binding.hand == VR_HAND_LEFT ? "left" : "right", binding.component ) );
			if ( entry.binding != XR_NULL_PATH ) {
				suggested.Append( entry );
			}
		}
		XrInteractionProfileSuggestedBinding suggestion;
		memset( &suggestion, 0, sizeof( suggestion ) );
		suggestion.type = XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING;
		suggestion.interactionProfile = Path( profile.path );
		if ( recovery != RECOVERY_NONE ) {
			return false;
		}
		suggestion.countSuggestedBindings = static_cast<uint32_t>( suggested.Num() );
		suggestion.suggestedBindings = suggested.Ptr();
		const XrResult result = xrSuggestInteractionProfileBindings( instance, &suggestion );
		if ( result == XR_ERROR_INSTANCE_LOST || result == XR_ERROR_RUNTIME_FAILURE ) {
			Check( result, "xrSuggestInteractionProfileBindings" );
			return false;
		}
		if ( XR_FAILED( result ) && vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: runtime declined bindings for %s (%d)\n", profile.path, static_cast<int>( result ) );
		}
	}

	for ( int hand = 0; hand < VR_NUM_HANDS; hand++ ) {
		XrActionSpaceCreateInfo spaceInfo;
		memset( &spaceInfo, 0, sizeof( spaceInfo ) );
		spaceInfo.type = XR_TYPE_ACTION_SPACE_CREATE_INFO;
		spaceInfo.subactionPath = handPaths[hand];
		spaceInfo.poseInActionSpace = VR_IdentityPose();
		spaceInfo.action = actions[VR_ACTION_AIM_POSE];
		if ( !Check( xrCreateActionSpace( session, &spaceInfo, &aimSpaces[hand] ), "xrCreateActionSpace( aim )" ) ) {
			return false;
		}
		spaceInfo.action = actions[VR_ACTION_GRIP_POSE];
		if ( !Check( xrCreateActionSpace( session, &spaceInfo, &gripSpaces[hand] ), "xrCreateActionSpace( grip )" ) ) {
			return false;
		}
	}

	XrSessionActionSetsAttachInfo attachInfo;
	memset( &attachInfo, 0, sizeof( attachInfo ) );
	attachInfo.type = XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO;
	attachInfo.countActionSets = 1;
	attachInfo.actionSets = &actionSet;
	actionsAttached = Check( xrAttachSessionActionSets( session, &attachInfo ), "xrAttachSessionActionSets" );
	return actionsAttached;
}

void idVRSystemOpenXR::DestroyActions( void ) {
	for ( int hand = 0; hand < VR_NUM_HANDS; hand++ ) {
		if ( aimSpaces[hand] != XR_NULL_HANDLE ) {
			xrDestroySpace( aimSpaces[hand] );
			aimSpaces[hand] = XR_NULL_HANDLE;
		}
		if ( gripSpaces[hand] != XR_NULL_HANDLE ) {
			xrDestroySpace( gripSpaces[hand] );
			gripSpaces[hand] = XR_NULL_HANDLE;
		}
	}
	if ( actionSet != XR_NULL_HANDLE ) {
		// destroying the set destroys its actions
		xrDestroyActionSet( actionSet );
		actionSet = XR_NULL_HANDLE;
	}
	for ( int i = 0; i < VR_ACTION_COUNT; i++ ) {
		actions[i] = XR_NULL_HANDLE;
	}
	actionsAttached = false;
}

/*
====================
idVRSystemOpenXR::StartIfRequested
====================
*/
void idVRSystemOpenXR::StartIfRequested( void ) {
	if ( restartRequested || vr_enable.IsModified() || vr_renderScale.IsModified() ) {
		// The config restates the archived scale as it runs ("1" for "1.0"):
		// only a new value restarts an active session, so launch asks the runtime once.
		const bool explicitRestart = restartRequested;
		const bool scaleChanged = vr_renderScale.IsModified() && vr_renderScale.GetFloat() != appliedRenderScale;
		const bool restartSession = explicitRestart || ( scaleChanged && session != XR_NULL_HANDLE );
		appliedRenderScale = vr_renderScale.GetFloat();
		restartRequested = false;
		vr_enable.ClearModified();
		vr_renderScale.ClearModified();
		if ( VR_Mode() != lastMode ) {
			ModeChanged( VR_Mode() );
		}
		if ( !SessionWanted() || restartSession ) {
			DestroySession();
			// the instance whose runtime made the Vulkan renderer's device stays
			// for a restart: a new one could bind only after a renderer restart
			const bool keepForVulkan = SessionWanted() && !runtimeStopped && vulkanDevice != NULL
				&& vulkanCreator != XR_NULL_HANDLE && vulkanCreator == instance;
			// Automatic on the desktop keeps the instance it watches for a headset with,
			// and a render-scale resize only needs a new session
			const bool keepForWatch = !explicitRestart && InstanceWanted();
			if ( !keepForVulkan && !keepForWatch ) {
				DestroyInstance();
			}
		}
		runtimeStopped = false;
		startFailureLogged = false;
		// the player asked: look for the runtime and the headset now, not when a
		// retry that an earlier failure scheduled comes round
		nextInstanceRetryTime = 0;
		nextSystemRetryTime = 0;
		nextSessionRetryTime = 0;
	}
	// Automatic's window for a headset to start VR by itself closes: a headset
	// that answers after it is offered, not switched to
	if ( autoDecideUntil != 0 && Sys_Milliseconds() - autoDecideUntil > 0 ) {
		autoDecideUntil = 0;
		if ( VR_Mode() == VR_MODE_AUTOMATIC && !autoEngaged ) {
			common->Printf( "VR_MODE decision=desktop reason=no-headset (Automatic: no headset answered within %d s; "
				"one that turns up later is offered)\n", VR_AUTO_DECIDE_MSEC / 1000 );
		}
	}
	// A finished look (vr_detect) with VR Mode off leaves no instance behind.
	if ( !InstanceWanted() && instance != XR_NULL_HANDLE && session == XR_NULL_HANDLE ) {
		DestroyInstance();
	}
	// Once the runtime has ended VR, creating an instance could relaunch it
	// (SteamVR starts with its first client), so only vr_restart resumes.
	if ( runtimeStopped || !InstanceWanted() || !rendererReady || !renderSystem->IsOpenGLRunning() ) {
		return;
	}
	if ( instance == XR_NULL_HANDLE ) {
		if ( Sys_Milliseconds() < nextInstanceRetryTime ) {
			return;
		}
		if ( !CreateInstance() ) {
			// no runtime: try again later rather than every frame
			nextInstanceRetryTime = Sys_Milliseconds() + VR_SYSTEM_RETRY_MSEC * 3;
			if ( detectRequested ) {
				detectRequested = false;
				detectResult = VR_DETECT_NO_RUNTIME;
				common->Printf( "VR_DETECT runtime=none headset=no (the OpenXR loader found no runtime to ask)\n" );
			}
			return;
		}
	}
	const int queries = systemQueries;
	const bool hadSystem = systemId != XR_NULL_SYSTEM_ID;
	const bool found = AcquireSystem();
	if ( found ? ( !hadSystem || detectRequested ) : systemQueries != queries ) {
		HeadsetAnswered( found );
	}
	if ( !found || !SessionWanted() ) {
		return;
	}
	if ( session == XR_NULL_HANDLE ) {
		if ( Sys_Milliseconds() < nextSessionRetryTime ) {
			return;
		}
		if ( !CreateSession() ) {
			nextSessionRetryTime = Sys_Milliseconds() + VR_SYSTEM_RETRY_MSEC;
		}
	}
}

/*
====================
VR Mode and headset detection (VR-08)

Off never asks a runtime for anything. On plays in VR whenever a headset is
there. Automatic asks at launch (VR_BootDecide, before the renderer is
chosen) and keeps a short window open for a runtime that is still finding
its headset: a headset that answers inside it starts VR, one that answers
later is offered (the session's notice, vr_start) rather than switched to
in the middle of play. Choosing Automatic in the menus opens the window
again. vr_detect asks once, whatever the mode.
====================
*/
bool idVRSystemOpenXR::SessionWanted( void ) const {
	const int mode = VR_Mode();
	return mode == VR_MODE_ON || ( mode == VR_MODE_AUTOMATIC && autoEngaged );
}

bool idVRSystemOpenXR::InstanceWanted( void ) const {
	const int mode = VR_Mode();
	// Automatic asks only a runtime stage one found: with none installed, the
	// loader could only fail (vr_detect asks the loader regardless)
	return detectRequested || mode == VR_MODE_ON
		|| ( mode == VR_MODE_AUTOMATIC && ( autoEngaged || runtimeProbe.source != openq4::xr::RuntimeSource::None ) );
}

void idVRSystemOpenXR::ProbeRuntime( void ) {
	runtimeProbe = openq4::xr::ProbeRuntime();
	runtimeProbed = true;
	if ( runtimeProbe.source == openq4::xr::RuntimeSource::None ) {
		common->Printf( "VR_RUNTIME source=none (%s)\n", runtimeProbe.note.c_str() );
		return;
	}
	common->Printf( "VR_RUNTIME source=%s name=\"%s\" manifest=\"%s\"%s\n", openq4::xr::RuntimeSourceName( runtimeProbe.source ),
		runtimeProbe.name.c_str(), runtimeProbe.manifest.c_str(),
		runtimeProbe.available > 1 ? va( " installed=%d", runtimeProbe.available ) : "" );
}

bool idVRSystemOpenXR::BootDecide( void ) {
	static const char *const modes[3] = { "off", "on", "automatic" };
	ProbeRuntime();
	const int mode = VR_Mode();
	lastMode = mode;
	common->Printf( "VR_MODE boot mode=%s\n", modes[mode] );
	if ( mode != VR_MODE_AUTOMATIC ) {
		return SessionWanted();
	}
	if ( runtimeProbe.source == openq4::xr::RuntimeSource::None ) {
		common->Printf( "VR_MODE decision=desktop reason=no-runtime (Automatic: no OpenXR runtime is installed)\n" );
		return false;
	}
	// The player chose Automatic, so asking the runtime (which may start it,
	// as SteamVR starts with its first client) is theirs to have asked for.
	autoDecideUntil = Max( 1, Sys_Milliseconds() + VR_AUTO_DECIDE_MSEC );
	if ( !CreateInstance() ) {
		nextInstanceRetryTime = Sys_Milliseconds() + VR_SYSTEM_RETRY_MSEC * 3;
		return false;
	}
	nextSystemRetryTime = 0;
	const int queries = systemQueries;
	if ( AcquireSystem() ) {
		HeadsetAnswered( true );
	} else if ( systemQueries != queries ) {
		HeadsetAnswered( false );
	}
	if ( recovery != RECOVERY_NONE ) {
		RecoverIfNeeded();
	}
	return SessionWanted();
}

void idVRSystemOpenXR::ModeChanged( int mode ) {
	static const char *const modes[3] = { "off", "on", "automatic" };
	lastMode = mode;
	headsetOffered = headsetOfferPending = false;
	autoDecideUntil = 0;
	// a headset already in use stays in use when Automatic is chosen in VR
	autoEngaged = mode == VR_MODE_AUTOMATIC && session != XR_NULL_HANDLE && systemId != XR_NULL_SYSTEM_ID;
	if ( mode == VR_MODE_AUTOMATIC && !autoEngaged ) {
		// chosen now, in the menus: a headset that answers soon plays at once
		if ( !runtimeProbed ) {
			ProbeRuntime();
		}
		autoDecideUntil = Max( 1, Sys_Milliseconds() + VR_AUTO_DECIDE_MSEC );
	}
	systemUnavailableLogged = false;
	common->Printf( "VR_MODE mode=%s%s\n", modes[mode], autoEngaged ? " (keeps the headset in use)" : "" );
}

void idVRSystemOpenXR::HeadsetAnswered( bool found ) {
	if ( detectRequested ) {
		detectRequested = false;
		detectResult = found ? VR_DETECT_HEADSET : VR_DETECT_NO_HEADSET;
		common->Printf( "VR_DETECT runtime=\"%s\" headset=%s%s\n", runtimeName.c_str(), found ? "yes" : "no",
			found ? va( " name=\"%s\"", systemName.c_str() ) : "" );
	}
	if ( !found ) {
		headsetOffered = headsetOfferPending = false;
		return;
	}
	if ( VR_Mode() != VR_MODE_AUTOMATIC || autoEngaged ) {
		return;
	}
	if ( autoDecideUntil != 0 ) {
		autoEngaged = true;
		autoDecideUntil = 0;
		nextSessionRetryTime = 0;
		common->Printf( "VR_MODE decision=vr headset=\"%s\" (Automatic: a headset answered; playing in VR)\n", systemName.c_str() );
	} else if ( !headsetOffered ) {
		headsetOffered = headsetOfferPending = true;
		common->Printf( "VR_MODE offer headset=\"%s\" (Automatic: a headset turned up after launch; Play in VR or vr_start takes it)\n",
			systemName.c_str() );
	}
}

void idVRSystemOpenXR::RequestDetect( void ) {
	// stage one again: a runtime installed or switched since launch counts
	ProbeRuntime();
	detectRequested = true;
	runtimeStopped = false;
	if ( session == XR_NULL_HANDLE ) {
		systemId = XR_NULL_SYSTEM_ID;
		systemName.Clear();
	}
	nextInstanceRetryTime = 0;
	nextSystemRetryTime = 0;
}

bool idVRSystemOpenXR::TakeHeadsetOffer( void ) {
	if ( !HeadsetOffered() ) {
		return false;
	}
	autoEngaged = true;
	headsetOffered = headsetOfferPending = false;
	nextSessionRetryTime = 0;
	common->Printf( "VR_MODE decision=vr reason=offer-taken headset=\"%s\" (Automatic: playing in VR)\n", systemName.c_str() );
	return true;
}

bool VR_RuntimeInstalled( void ) {
	return vrOpenXR != NULL && vrOpenXR->RuntimeProbe().source != openq4::xr::RuntimeSource::None;
}

const char *VR_RuntimeName( void ) {
	return vrOpenXR != NULL ? vrOpenXR->RuntimeProbe().name.c_str() : "";
}

bool VR_BootDecide( void ) {
	VR_GetOpenXRSystem();
	return vrOpenXR->BootDecide();
}

bool VR_WantsRenderer( void ) {
	return vrOpenXR != NULL && vrOpenXR->SessionWanted();
}

bool VR_ConsumeHeadsetOffer( void ) {
	return vrOpenXR != NULL && vrOpenXR->ConsumeHeadsetOffer();
}

bool VR_HeadsetOffered( void ) {
	return vrOpenXR != NULL && vrOpenXR->HeadsetOffered();
}

bool VR_TakeHeadsetOffer( void ) {
	return vrOpenXR != NULL && vrOpenXR->TakeHeadsetOffer();
}

int VR_ConsumeDetectResult( void ) {
	return vrOpenXR != NULL ? vrOpenXR->ConsumeDetectResult() : -1;
}

/*
====================
idVRSystemOpenXR::PollEvents
====================
*/
void idVRSystemOpenXR::PollEvents( void ) {
	for ( int guard = 0; guard < 64 && instance != XR_NULL_HANDLE && recovery == RECOVERY_NONE; guard++ ) {
		XrEventDataBuffer event;
		event.type = XR_TYPE_EVENT_DATA_BUFFER;
		event.next = NULL;
		const XrResult result = xrPollEvent( instance, &event );
		if ( result != XR_SUCCESS ) {
			if ( XR_FAILED( result ) ) {
				Check( result, "xrPollEvent" );
			}
			return;
		}
		switch ( event.type ) {
			case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
				const XrEventDataSessionStateChanged *changed = reinterpret_cast<const XrEventDataSessionStateChanged *>( &event );
				if ( changed->session == session ) {
					HandleSessionState( changed->state );
				}
				break;
			}
			case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
				common->Warning( "OpenXR: the runtime is going away; vr_restart starts VR again once it is back" );
				recovery = RECOVERY_INSTANCE;
				runtimeStopped = true;
				return;
			case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED: {
				const XrEventDataInteractionProfileChanged *changed = reinterpret_cast<const XrEventDataInteractionProfileChanged *>( &event );
				if ( changed->session != session || !actionsAttached ) {
					break;
				}
				interactionProfile.Clear();
				const int weaponHand = vr_leftHanded.GetBool() ? VR_HAND_LEFT : VR_HAND_RIGHT;
				const XrPath handsToQuery[2] = { handPaths[weaponHand], handPaths[1 - weaponHand] };
				for ( int h = 0; h < 2 && interactionProfile.Length() == 0; h++ ) {
					XrInteractionProfileState state;
					memset( &state, 0, sizeof( state ) );
					state.type = XR_TYPE_INTERACTION_PROFILE_STATE;
					if ( session != XR_NULL_HANDLE && handsToQuery[h] != XR_NULL_PATH
							&& CheckOptional( xrGetCurrentInteractionProfile( session, handsToQuery[h], &state ), "xrGetCurrentInteractionProfile" )
							&& state.interactionProfile != XR_NULL_PATH ) {
						char path[XR_MAX_PATH_LENGTH];
						uint32_t length = 0;
						if ( CheckOptional( xrPathToString( instance, state.interactionProfile, sizeof( path ), &length, path ), "xrPathToString" ) ) {
							interactionProfile = path;
						}
					}
				}
				common->Printf( "OpenXR: controllers %s\n", interactionProfile.Length() ? interactionProfile.c_str() : "disconnected" );
				break;
			}
			case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING: {
				// The user recentred in the runtime, or it redrew the play area:
				// follow it. The space only moves for frames displayed from
				// changeTime on, so a recentre taken before then would measure the
				// head in the old space and jump when the new one arrived.
				const XrEventDataReferenceSpaceChangePending *pending = reinterpret_cast<const XrEventDataReferenceSpaceChangePending *>( &event );
				if ( pending->session == session && pending->referenceSpaceType == baseSpaceType ) {
					spaceChangeTime = spaceChangePending ? Max( spaceChangeTime, pending->changeTime ) : pending->changeTime;
					spaceChangePending = true;
					if ( vr_debug.GetInteger() > 0 ) {
						common->Printf( "OpenXR: the runtime moves reference space %d in %.0f ms; the VR origin follows it then\n",
							static_cast<int>( pending->referenceSpaceType ),
							frameDisplayTime > 0 ? static_cast<double>( pending->changeTime - frameDisplayTime ) * 1.0e-6 : 0.0 );
					}
				}
				break;
			}
			case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB: {
				const XrEventDataDisplayRefreshRateChangedFB *changed = reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB *>( &event );
				refreshRate = changed->toDisplayRefreshRate;
				common->Printf( "OpenXR: the headset refreshes at %.0f Hz (was %.0f)\n", changed->toDisplayRefreshRate, changed->fromDisplayRefreshRate );
				break;
			}
			case XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT: {
				// the headset's thermal limits: a warning means the runtime may soon
				// lower the clocks, impaired that it already has
				const XrEventDataPerfSettingsEXT *perf = reinterpret_cast<const XrEventDataPerfSettingsEXT *>( &event );
				const int domain = perf->domain == XR_PERF_SETTINGS_DOMAIN_GPU_EXT ? 1 : 0;
				if ( perf->subDomain == XR_PERF_SETTINGS_SUB_DOMAIN_THERMAL_EXT ) {
					thermalLevel[domain] = static_cast<int>( perf->toLevel );
				}
				const char *const levelName = perf->toLevel >= XR_PERF_SETTINGS_NOTIF_LEVEL_IMPAIRED_EXT ? "impaired"
					: perf->toLevel >= XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT ? "warning" : "normal";
				const char *const subName = perf->subDomain == XR_PERF_SETTINGS_SUB_DOMAIN_THERMAL_EXT ? "thermal"
					: perf->subDomain == XR_PERF_SETTINGS_SUB_DOMAIN_RENDERING_EXT ? "rendering" : "compositing";
				common->Printf( "OpenXR: headset %s %s level %s\n", domain == 1 ? "GPU" : "CPU", subName, levelName );
				break;
			}
			default:
				break;
		}
	}
}

void idVRSystemOpenXR::HandleSessionState( XrSessionState state ) {
	sessionState = state;
	if ( vr_debug.GetInteger() > 0 ) {
		common->Printf( "OpenXR: session state %d\n", static_cast<int>( state ) );
	}
	switch ( state ) {
		case XR_SESSION_STATE_READY: {
			XrSessionBeginInfo beginInfo;
			memset( &beginInfo, 0, sizeof( beginInfo ) );
			beginInfo.type = XR_TYPE_SESSION_BEGIN_INFO;
			beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
			if ( Check( xrBeginSession( session, &beginInfo ), "xrBeginSession" ) ) {
				sessionRunning = true;
				frameDelta.Reset();
				common->Printf( "OpenXR: presenting to the headset\n" );
			} else if ( recovery == RECOVERY_NONE ) {
				// READY is announced once: a session that would not begin never
				// presents, so open a new one after the usual pause
				recovery = RECOVERY_SESSION;
			}
			break;
		}
		case XR_SESSION_STATE_FOCUSED:
			sessionFocused = true;
			// The session's first recentre is taken from the first tracked frame,
			// which a headset still lying on a desk can supply. The first time the
			// runtime hands over the controllers, recentre again.
			if ( !focusedOnce ) {
				focusedOnce = true;
				recenterRequested = true;
			}
			break;
		case XR_SESSION_STATE_VISIBLE:
		case XR_SESSION_STATE_SYNCHRONIZED:
			// the runtime's own menu took the controllers, or the headset came off
			focusLost = focusLost || sessionFocused;
			sessionFocused = false;
			break;
		case XR_SESSION_STATE_STOPPING:
			focusLost = focusLost || sessionFocused;
			sessionFocused = false;
			// no frame follows to release what the controllers hold: a runtime
			// that takes focus and stops in one batch left it all held
			ReleaseInput();
			if ( sessionRunning ) {
				Check( xrEndSession( session ), "xrEndSession" );
				sessionRunning = false;
				common->Printf( "OpenXR: stopped presenting to the headset\n" );
			}
			break;
		case XR_SESSION_STATE_LOSS_PENDING:
			common->Warning( "OpenXR: the headset session was lost; it reopens when the headset returns" );
			recovery = RECOVERY_SESSION;
			break;
		case XR_SESSION_STATE_EXITING:
			// the runtime asked us to leave VR; the game keeps running on the
			// desktop and vr_enable keeps the player's choice for the next launch
			common->Printf( "OpenXR: the runtime ended the VR session; vr_restart starts it again\n" );
			recovery = RECOVERY_INSTANCE;
			runtimeStopped = true;
			break;
		default:
			break;
	}
}

/*
====================
Pose conversion

Poses arrive in the runtime's LOCAL space. The recentre pose (a heading and
a position) becomes the origin the game sees.
====================
*/
XrPosef idVRSystemOpenXR::RecenteredLocalPose( const XrPosef &pose ) const {
	return VR_PoseMultiply( VR_PoseInverse( recenterPose ), pose );
}

vrPose_t idVRSystemOpenXR::ToEnginePose( const XrPosef &localPose, bool valid ) const {
	vrPose_t out;
	memset( &out, 0, sizeof( out ) );
	out.axis.Identity();
	if ( !valid ) {
		return out;
	}
	const XrPosef pose = RecenteredLocalPose( localPose );
	const float unitsPerMetre = vr_worldScale.GetFloat();
	const vrVec3_t origin = VR_XrToEnginePosition( VR_FromXrVec( pose.position ), unitsPerMetre );
	vrVec3_t axis[3];
	VR_QuatToAxis( VR_XrToEngineOrientation( VR_FromXrQuat( pose.orientation ) ), axis );
	if ( !VR_IsFinite( origin ) || !VR_IsFinite( axis[0] ) ) {
		return out;
	}
	out.valid = true;
	out.origin.Set( origin.x, origin.y, origin.z );
	for ( int i = 0; i < 3; i++ ) {
		out.axis[i].Set( axis[i].x, axis[i].y, axis[i].z );
	}
	return out;
}

/*
====================
idVRSystemOpenXR::LocateFrame
====================
*/
void idVRSystemOpenXR::LocateFrame( XrTime time ) {
	viewsValid = false;
	if ( spaceChangePending && time >= spaceChangeTime ) {
		// the first frame located in the space the runtime moved
		spaceChangePending = false;
		recenterRequested = true;
		screenAnchored = false;
		handPanel.valid = false;
		panelActive = false;
		panelMsec = 0;
		UpdateStageBounds();
	}
	XrViewLocateInfo locateInfo;
	memset( &locateInfo, 0, sizeof( locateInfo ) );
	locateInfo.type = XR_TYPE_VIEW_LOCATE_INFO;
	locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
	locateInfo.displayTime = time;
	locateInfo.space = localSpace;
	XrViewState viewState;
	memset( &viewState, 0, sizeof( viewState ) );
	viewState.type = XR_TYPE_VIEW_STATE;
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		memset( &views[i], 0, sizeof( views[i] ) );
		views[i].type = XR_TYPE_VIEW;
		views[i].pose = VR_IdentityPose();
	}
	uint32_t viewCount = 0;
	if ( !CheckFrame( xrLocateViews( session, &locateInfo, &viewState, VR_NUM_EYES, &viewCount, views ), "xrLocateViews" ) ) {
		return;
	}
	if ( viewCount == VR_NUM_EYES && ( viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT ) != 0 ) {
		viewsValid = true;
		if ( ( viewState.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT ) == 0 ) {
			// Orientation-only tracking: the eyes stay where the head last was,
			// half an eye distance to either side of it along the head's own
			// right. Along the play space's, the eyes swapped as the head turned
			// round, and a head placed at the space's origin stood on the floor.
			const XrVector3f centre = lastHeadPositionValid ? lastHeadPosition : recenterPose.position;
			for ( int i = 0; i < VR_NUM_EYES; i++ ) {
				const vrVec3_t side = VR_RotateVector( VR_QuatNormalize( VR_FromXrQuat( views[i].pose.orientation ) ),
					VR_Vec3( i == 0 ? -0.032f : 0.032f, 0.0f, 0.0f ) );
				views[i].pose.position = VR_ToXrVec( VR_Add( VR_FromXrVec( centre ), side ) );
			}
		}
	}

	XrSpaceLocation head;
	memset( &head, 0, sizeof( head ) );
	head.type = XR_TYPE_SPACE_LOCATION;
	if ( !CheckFrame( xrLocateSpace( viewSpace, localSpace, time, &head ), "xrLocateSpace( head )" ) ) {
		return;
	}
	const bool headValid = ( head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT ) != 0;
	const bool headPosValid = headValid && ( head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT ) != 0
		&& VR_IsFinite( VR_FromXrVec( head.pose.position ) );
	if ( headValid && !headPosValid ) {
		head.pose.position = lastHeadPositionValid ? lastHeadPosition : recenterPose.position;
	} else if ( headValid ) {
		lastHeadPosition = head.pose.position;
		lastHeadPositionValid = true;
	}

	if ( ( recenterRequested || calibrateRequested ) && headValid ) {
		recenterPose.orientation = VR_YawOnly( head.pose.orientation );
		recenterPose.position = head.pose.position;
		// standing play keeps the floor: the origin stands at the standing eye
		// height wherever the head is, so a recentre while crouched or seated
		// does not lift the floor
		if ( calibrateRequested ) {
			if ( !standingPlay ) {
				common->Printf( "OpenXR: seated play takes your height from the recentre\n" );
			} else if ( headPosValid ) {
				vr_standingHeight.SetFloat( idMath::ClampFloat( VR_STANDING_HEIGHT_MIN, VR_STANDING_HEIGHT_MAX, head.pose.position.y ) );
				common->Printf( "OpenXR: standing eye height calibrated to %.2f m\n", vr_standingHeight.GetFloat() );
			} else {
				common->Warning( "OpenXR: headset position is not tracked; cannot calibrate standing eye height" );
			}
		}
		bool learned = false;
		recenterPose.position.y = VR_StandingReference( standingPlay, head.pose.position.y, vr_standingHeight.GetFloat(), learned );
		if ( learned && headPosValid ) {
			vr_standingHeight.SetFloat( recenterPose.position.y );
			common->Printf( "OpenXR: standing eye height learned as %.2f m (vr_calibrateHeight measures it again)\n",
				recenterPose.position.y );
		}
		vr_standingHeight.ClearModified();
		recenterRequested = false;
		calibrateRequested = false;
		screenAnchored = false;
		// The body's yaw is taken again so that the aim stays where it was, but
		// only once this frame's aim is known in the recentred space: a usercmd
		// built in between would take it from the old aim and turn the world by
		// the recentre (SyncInput).
		bodyYawResetPending = true;
		if ( vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: recentred at ( %.2f %.2f %.2f ), origin height %.2f m\n", head.pose.position.x, head.pose.position.y,
				head.pose.position.z, recenterPose.position.y );
		}
	}

	const vrPose_t headPose = ToEnginePose( head.pose, headValid );
	vrEyeView_t eyeViews[VR_NUM_EYES];
	headLocalPose = head.pose;
	headLocalValid = headValid;
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		eyeViews[i].pose = ToEnginePose( views[i].pose, viewsValid );
		const vrFovTangents_t fov = VR_FovTangentsFromAngles( views[i].fov.angleLeft, views[i].fov.angleRight, views[i].fov.angleUp, views[i].fov.angleDown );
		eyeViews[i].tanLeft = fov.left;
		eyeViews[i].tanRight = fov.right;
		eyeViews[i].tanUp = fov.up;
		eyeViews[i].tanDown = fov.down;
		if ( !eyeViews[i].pose.valid || !VR_FovTangentsValid( fov ) ) {
			viewsValid = false;
		}
	}
	if ( !viewsValid ) {
		for ( int i = 0; i < VR_NUM_EYES; i++ ) {
			eyeViews[i].pose.valid = false;
		}
	}
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	frame.head = headPose;
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		frame.eyes[i] = eyeViews[i];
	}
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );

	for ( int hand = 0; hand < VR_NUM_HANDS; hand++ ) {
		XrSpaceLocation location;
		memset( &location, 0, sizeof( location ) );
		location.type = XR_TYPE_SPACE_LOCATION;
		const XrSpaceLocationFlags required = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
		if ( aimSpaces[hand] != XR_NULL_HANDLE && !CheckFrame( xrLocateSpace( aimSpaces[hand], localSpace, time, &location ), "xrLocateSpace( aim )" ) ) {
			return;
		}
		bool valid = aimSpaces[hand] != XR_NULL_HANDLE && ( location.locationFlags & required ) == required;
		const vrPose_t aimPose = ToEnginePose( location.pose, valid );
		aimLocalPoses[hand] = valid ? location.pose : VR_IdentityPose();
		aimLocalValid[hand] = valid;
		memset( &location, 0, sizeof( location ) );
		location.type = XR_TYPE_SPACE_LOCATION;
		if ( gripSpaces[hand] != XR_NULL_HANDLE && !CheckFrame( xrLocateSpace( gripSpaces[hand], localSpace, time, &location ), "xrLocateSpace( grip )" ) ) {
			return;
		}
		valid = gripSpaces[hand] != XR_NULL_HANDLE && ( location.locationFlags & required ) == required;
		const vrPose_t gripPose = ToEnginePose( location.pose, valid );
		gripLocalPoses[hand] = valid ? location.pose : VR_IdentityPose();
		gripLocalValid[hand] = valid;
		Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
		frame.aim[hand] = aimPose;
		frame.grip[hand] = gripPose;
		Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	}
}

/*
====================
Input
====================
*/
bool idVRSystemOpenXR::MenuMode( void ) const {
	return ( console != NULL && console->Active() ) || ( ::session != NULL && ::session->IsGUIActive() ) || RetainedUI_IsOpen();
}

// The off hand is placed to steady the gun: on a pistol-grip weapon (the
// Blaster, vr_weaponPistolGrip) cupping the weapon hand's grip; on a rifle or
// heavy weapon, ahead of the weapon hand's palm along the barrel (foregrip).
bool idVRSystemOpenXR::OffHandCanGripGun( int weaponHand, bool &pistol ) const {
	pistol = false;
	const int offHand = 1 - weaponHand;
	const vrPose_t &aim = frame.aim[weaponHand];
	const vrPose_t &rear = frame.grip[weaponHand];
	const vrPose_t &front = frame.grip[offHand];
	if ( !aim.valid || !rear.valid || !front.valid ) {
		return false;
	}
	if ( vr_weaponPistolGrip.GetBool() ) {
		pistol = true;
		return VR_OffHandOnPistolGrip( VR_Vec3( rear.origin.x, rear.origin.y, rear.origin.z ),
			VR_Vec3( front.origin.x, front.origin.y, front.origin.z ), vr_worldScale.GetFloat() );
	}
	return VR_OffHandOnForegrip( VR_Vec3( rear.origin.x, rear.origin.y, rear.origin.z ),
		VR_Vec3( aim.axis[0].x, aim.axis[0].y, aim.axis[0].z ),
		VR_Vec3( front.origin.x, front.origin.y, front.origin.z ), vr_worldScale.GetFloat() );
}

/*
====================
idVRSystemOpenXR::ApplyTrackpadRegions

Vive wands and Windows Mixed Reality controllers have a touchpad where other
controllers have buttons. Pressed, the pad is a button by where the thumb is
(VR_TrackpadRegion), taken when the press starts and kept until it ends: up is
the secondary button, down the primary. On a Windows Mixed Reality controller
every other place is the primary as well. A Vive wand's pad is also its stick:
there the centre is the stick's click, the weapon hand's pad turns only while
pressed left or right (a thumb resting on it would page weapons and turn the
player), and the off hand's touch walks as a stick does.
====================
*/
void idVRSystemOpenXR::ApplyTrackpadRegions( int weaponHand ) {
	for ( int hand = 0; hand < VR_NUM_HANDS; hand++ ) {
		handInput_t &input = hands[hand];
		const bool padIsStick = input.padActive && !input.stickClickBound;
		if ( padIsStick && hand == weaponHand ) {
			input.stickX = input.stickY = 0.0f;
		}
		if ( !input.padActive || !input.padClick ) {
			trackpadRegion[hand] = VR_PAD_NONE;
			continue;
		}
		if ( trackpadRegion[hand] == VR_PAD_NONE ) {
			trackpadRegion[hand] = VR_TrackpadRegion( input.padX, input.padY, padIsStick ? 0.5f : 0.0f );
			if ( vr_debug.GetInteger() > 0 ) {
				common->Printf( "OpenXR: %s touchpad pressed, region %d\n", hand == VR_HAND_LEFT ? "left" : "right", trackpadRegion[hand] );
			}
		}
		switch ( trackpadRegion[hand] ) {
			case VR_PAD_UP:
				input.secondary = true;
				break;
			case VR_PAD_DOWN:
				input.primary = true;
				break;
			case VR_PAD_LEFT:
			case VR_PAD_RIGHT:
				if ( padIsStick && hand == weaponHand ) {
					input.stickX = trackpadRegion[hand] == VR_PAD_RIGHT ? 1.0f : -1.0f;
				} else if ( padIsStick ) {
					input.stickClick = true;
				} else {
					input.primary = true;
				}
				break;
			default:
				if ( padIsStick ) {
					input.stickClick = true;
				} else {
					input.primary = true;
				}
				break;
		}
	}
}

// Two hands on the gun: for a rifle, the aim keeps its origin and roll and
// points from the rear palm through the front one; for a pistol grip (Blaster),
// both hands' orientations blend around the grip offset captured on grab so
// shots, the drawn gun and the laser follow the steadier two-handed hold.
void idVRSystemOpenXR::ApplyTwoHandedAim( int weaponHand ) {
	const int offHand = 1 - weaponHand;
	const vrPose_t &aim = frame.aim[weaponHand];
	const vrPose_t &rear = frame.grip[weaponHand];
	const vrPose_t &front = frame.grip[offHand];
	if ( !aim.valid || !rear.valid || !front.valid ) {
		return;
	}
	vrVec3_t rows[3];
	if ( twoHandedPistol ) {
		vrVec3_t weaponAxis[3], offAxis[3];
		for ( int i = 0; i < 3; i++ ) {
			weaponAxis[i] = VR_Vec3( aim.axis[i].x, aim.axis[i].y, aim.axis[i].z );
			offAxis[i] = VR_Vec3( front.axis[i].x, front.axis[i].y, front.axis[i].z );
		}
		if ( !VR_PistolTwoHandedAxis( weaponAxis, offAxis, pistolGripOffset, rows, 0.5f ) ) {
			return;
		}
	} else if ( !VR_TwoHandedAxis( VR_Vec3( rear.origin.x, rear.origin.y, rear.origin.z ),
			VR_Vec3( front.origin.x, front.origin.y, front.origin.z ),
			VR_Vec3( aim.axis[2].x, aim.axis[2].y, aim.axis[2].z ), rows ) ) {
		return;
	}
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	for ( int i = 0; i < 3; i++ ) {
		frame.aim[weaponHand].axis[i].Set( rows[i].x, rows[i].y, rows[i].z );
	}
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
}

void idVRSystemOpenXR::PostKey( int key, bool down ) {
	if ( key > 0 ) {
		if ( vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: %s %s\n", idKeyInput::KeyNumToString( key, false ), down ? "down" : "up" );
		}
		Sys_PostVRControllerKey( key, down );
	}
}

// A key slot remembers which key it pressed, so a release always matches its
// press even if the menu state changed the mapping in between.
void idVRSystemOpenXR::UpdateKey( int slot, int key, bool down ) {
	if ( slot < 0 || slot >= VR_MAX_KEY_SLOTS ) {
		return;
	}
	if ( down ) {
		if ( heldKeys[slot] == key ) {
			return;
		}
		if ( heldKeys[slot] != 0 ) {
			PostKey( heldKeys[slot], false );
		}
		heldKeys[slot] = key;
		PostKey( key, true );
	} else if ( heldKeys[slot] != 0 ) {
		PostKey( heldKeys[slot], false );
		heldKeys[slot] = 0;
	}
}

enum vrKeySlot_t {
	VR_SLOT_WEAPON_TRIGGER,
	VR_SLOT_OFF_TRIGGER,
	VR_SLOT_WHEEL,
	VR_SLOT_LAST_WEAPON,
	VR_SLOT_RIGHT_PRIMARY,
	VR_SLOT_RIGHT_SECONDARY,
	VR_SLOT_LEFT_PRIMARY,
	VR_SLOT_LEFT_SECONDARY,
	VR_SLOT_MENU,
	VR_SLOT_VIEW,
	VR_SLOT_DPAD_UP,
	VR_SLOT_DPAD_DOWN,
	VR_SLOT_DPAD_RIGHT,
	VR_SLOT_DPAD_LEFT,
	VR_SLOT_WEAPON_STICK_CLICK,
	VR_SLOT_OFF_STICK_CLICK,
	VR_SLOT_WEAPON_STICK_Y,
	VR_SLOT_MENU_STICK_X,
	VR_SLOT_MENU_STICK_Y,
	VR_SLOT_FINGER_PRESS		// the weapon hand's fingertip on the hand panel (TouchPanel)
};

void idVRSystemOpenXR::SyncInput( float frameSeconds ) {
	bool synced = false;
	if ( actionsAttached && sessionFocused ) {
		XrActiveActionSet active;
		active.actionSet = actionSet;
		active.subactionPath = XR_NULL_PATH;
		XrActionsSyncInfo syncInfo;
		memset( &syncInfo, 0, sizeof( syncInfo ) );
		syncInfo.type = XR_TYPE_ACTIONS_SYNC_INFO;
		syncInfo.countActiveActionSets = 1;
		syncInfo.activeActionSets = &active;
		const XrResult result = xrSyncActions( session, &syncInfo );
		synced = result == XR_SUCCESS;
		if ( result != XR_SUCCESS && result != XR_SESSION_NOT_FOCUSED ) {
			CheckFrame( result, "xrSyncActions" );
		}
	}
	if ( recovery != RECOVERY_NONE ) {
		return;
	}

	handInput_t nextHands[VR_NUM_HANDS];
	memset( nextHands, 0, sizeof( nextHands ) );
	if ( synced ) {
		for ( int hand = 0; hand < VR_NUM_HANDS; hand++ ) {
			XrActionStateGetInfo getInfo;
			memset( &getInfo, 0, sizeof( getInfo ) );
			getInfo.type = XR_TYPE_ACTION_STATE_GET_INFO;
			getInfo.subactionPath = handPaths[hand];

			XrActionStateFloat floatState;
			memset( &floatState, 0, sizeof( floatState ) );
			floatState.type = XR_TYPE_ACTION_STATE_FLOAT;
			getInfo.action = actions[VR_ACTION_TRIGGER];
			if ( !CheckFrame( xrGetActionStateFloat( session, &getInfo, &floatState ), "xrGetActionStateFloat( trigger )" ) ) {
				return;
			}
			if ( floatState.isActive ) {
				nextHands[hand].trigger = floatState.currentState;
			}
			getInfo.action = actions[VR_ACTION_SQUEEZE];
			if ( !CheckFrame( xrGetActionStateFloat( session, &getInfo, &floatState ), "xrGetActionStateFloat( squeeze )" ) ) {
				return;
			}
			if ( floatState.isActive ) {
				nextHands[hand].squeeze = floatState.currentState;
			}

			XrActionStateVector2f vectorState;
			memset( &vectorState, 0, sizeof( vectorState ) );
			vectorState.type = XR_TYPE_ACTION_STATE_VECTOR2F;
			getInfo.action = actions[VR_ACTION_THUMBSTICK];
			if ( !CheckFrame( xrGetActionStateVector2f( session, &getInfo, &vectorState ), "xrGetActionStateVector2f" ) ) {
				return;
			}
			if ( vectorState.isActive ) {
				nextHands[hand].stickX = vectorState.currentState.x;
				nextHands[hand].stickY = vectorState.currentState.y;
			}

			XrActionStateBoolean boolState;
			memset( &boolState, 0, sizeof( boolState ) );
			boolState.type = XR_TYPE_ACTION_STATE_BOOLEAN;
			getInfo.action = actions[VR_ACTION_THUMBSTICK_CLICK];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( stick )" ) ) {
				return;
			}
			nextHands[hand].stickClick = boolState.isActive && boolState.currentState;
			nextHands[hand].stickClickBound = boolState.isActive != XR_FALSE;
			getInfo.action = actions[VR_ACTION_PRIMARY];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( primary )" ) ) {
				return;
			}
			nextHands[hand].primary = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_SECONDARY];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( secondary )" ) ) {
				return;
			}
			nextHands[hand].secondary = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_MENU];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( menu )" ) ) {
				return;
			}
			nextHands[hand].menu = boolState.isActive && boolState.currentState;

			getInfo.action = actions[VR_ACTION_TRACKPAD];
			if ( !CheckFrame( xrGetActionStateVector2f( session, &getInfo, &vectorState ), "xrGetActionStateVector2f( trackpad )" ) ) {
				return;
			}
			nextHands[hand].padActive = vectorState.isActive != XR_FALSE;
			if ( vectorState.isActive ) {
				nextHands[hand].padX = vectorState.currentState.x;
				nextHands[hand].padY = vectorState.currentState.y;
			}
			getInfo.action = actions[VR_ACTION_TRACKPAD_CLICK];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( trackpad )" ) ) {
				return;
			}
			nextHands[hand].padClick = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_BUMPER];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( bumper )" ) ) {
				return;
			}
			nextHands[hand].bumper = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_FACE_X];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( face_x )" ) ) {
				return;
			}
			nextHands[hand].faceX = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_FACE_Y];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( face_y )" ) ) {
				return;
			}
			nextHands[hand].faceY = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_DPAD_UP];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( dpad_up )" ) ) {
				return;
			}
			nextHands[hand].dpadUp = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_DPAD_DOWN];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( dpad_down )" ) ) {
				return;
			}
			nextHands[hand].dpadDown = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_DPAD_LEFT];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( dpad_left )" ) ) {
				return;
			}
			nextHands[hand].dpadLeft = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_DPAD_RIGHT];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( dpad_right )" ) ) {
				return;
			}
			nextHands[hand].dpadRight = boolState.isActive && boolState.currentState;
			getInfo.action = actions[VR_ACTION_VIEW];
			if ( !CheckFrame( xrGetActionStateBoolean( session, &getInfo, &boolState ), "xrGetActionStateBoolean( view )" ) ) {
				return;
			}
			nextHands[hand].view = boolState.isActive && boolState.currentState;
		}
	}
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	memcpy( hands, nextHands, sizeof( hands ) );
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );

	const int weaponHand = vr_leftHanded.GetBool() ? VR_HAND_LEFT : VR_HAND_RIGHT;
	const int offHand = 1 - weaponHand;
	// Apply the player's ergonomic weapon aim pitch and yaw to the weapon hand's
	// aim basis before pointer raycasting, foregrip checks, two-handed aim, and
	// usercmd aim extraction so shots, laser sight, world GUIs and the held gun
	// all stay aligned.
	const float weaponPitch = idMath::ClampFloat( -45.0f, 45.0f, vr_weaponPitch.GetFloat() );
	const float weaponYaw = idMath::ClampFloat( -30.0f, 30.0f, vr_weaponYaw.GetFloat() );
	if ( frame.aim[weaponHand].valid && ( weaponPitch != 0.0f || weaponYaw != 0.0f ) ) {
		vrVec3_t src[3], tilted[3];
		for ( int i = 0; i < 3; i++ ) {
			src[i] = VR_Vec3( frame.aim[weaponHand].axis[i].x, frame.aim[weaponHand].axis[i].y, frame.aim[weaponHand].axis[i].z );
		}
		VR_ApplyAimAngles( src, weaponPitch, weaponYaw, tilted );
		Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
		for ( int i = 0; i < 3; i++ ) {
			frame.aim[weaponHand].axis[i].Set( tilted[i].x, tilted[i].y, tilted[i].z );
		}
		Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	}

	ApplyTrackpadRegions( weaponHand );
	const handInput_t &weapon = hands[weaponHand];
	const handInput_t &off = hands[offHand];
	const bool menu = MenuMode();
	const float deadzone = idMath::ClampFloat( 0.0f, 0.9f, vr_stickDeadzone.GetFloat() );
	UpdateMenuPointer( weaponHand, menu );
	if ( recovery != RECOVERY_NONE ) {
		return;
	}

	// Buttons are the SDL gamepad's JOY keys (content/baseoq4/pak0/default.cfg):
	// RT attack, LT zoom, A jump, B crouch, X reload, Y flashlight, LB weapon
	// wheel, RB last weapon, Start menu, View objectives, D-pad up/down/right/left,
	// L3 run, R3 centre view. Menus navigate with the same keys and the sticks.
	// A trigger pulled while the pointer rests on a menu clicks there instead,
	// and stays a click until it is released.
	const int heldTrigger = heldKeys[VR_SLOT_WEAPON_TRIGGER];
	const bool fingerClicks = heldKeys[VR_SLOT_FINGER_PRESS] == K_MOUSE1;
	const bool triggerPressed = weapon.trigger > ( heldTrigger != 0 ? 0.55f : 0.75f );
	if ( heldTrigger != 0 || !pointerOnScreen || !fingerClicks ) {
		UpdateKey( VR_SLOT_WEAPON_TRIGGER, heldTrigger != 0 ? heldTrigger : ( pointerOnScreen ? K_MOUSE1 : K_JOY15 ), triggerPressed );
	}
	// a click on a menu ticks the hand more firmly than a hover does
	if ( heldTrigger != K_MOUSE1 && heldKeys[VR_SLOT_WEAPON_TRIGGER] == K_MOUSE1 && vr_menuHaptics.GetBool() ) {
		Vibrate( weaponHand, 0.5f, 25 );
		if ( recovery != RECOVERY_NONE ) {
			return;
		}
	}
	UpdateKey( VR_SLOT_OFF_TRIGGER, K_JOY16, off.trigger > ( heldKeys[VR_SLOT_OFF_TRIGGER] ? 0.55f : 0.75f ) );
	weaponSqueezeHeld = weapon.squeeze > ( weaponSqueezeHeld ? 0.55f : 0.75f );
	offSqueezeHeld = off.squeeze > ( offSqueezeHeld ? 0.55f : 0.75f );
	// In gameplay, weapon-hand grip (and off-hand bumper on Steam Frame) opens
	// the weapon wheel (tap = last weapon), keeping off-hand grip dedicated to
	// two-handed weapon stabilization (rifle foregrip or Blaster pistol grip)
	// whenever vr_twoHanded is on so gripping the weapon never accidentally opens
	// the wheel. With vr_twoHanded off, off-hand grip switches to last weapon.
	// In menus, off-hand grip/bumper steps to the previous tab (JOY1) and
	// weapon-hand grip/bumper steps to the next tab (JOY2).
	const bool twoHandAllowed = vr_twoHanded.GetBool() && vr_aimMode.GetInteger() == VR_AIM_HAND;
	const bool pistolGripWeapon = vr_weaponPistolGrip.GetBool();
	if ( !offSqueezeHeld || !twoHandAllowed || menu || ( twoHanded && twoHandedPistol != pistolGripWeapon ) ) {
		if ( twoHanded && vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: two-handed aim released\n" );
		}
		twoHanded = false;
		twoHandedPistol = false;
	}
	bool grabPistol = false;
	if ( offSqueezeHeld && twoHandAllowed && !twoHanded && !menu && OffHandCanGripGun( weaponHand, grabPistol ) ) {
		twoHanded = true;
		twoHandedPistol = grabPistol;
		if ( twoHandedPistol ) {
			vrVec3_t weaponAxis[3], offAxis[3];
			for ( int i = 0; i < 3; i++ ) {
				weaponAxis[i] = VR_Vec3( frame.aim[weaponHand].axis[i].x, frame.aim[weaponHand].axis[i].y, frame.aim[weaponHand].axis[i].z );
				offAxis[i] = VR_Vec3( frame.grip[offHand].axis[i].x, frame.grip[offHand].axis[i].y, frame.grip[offHand].axis[i].z );
			}
			pistolGripOffset = VR_PistolGripOffset( weaponAxis, offAxis );
		}
		Vibrate( offHand, 0.35f, 20 );
		if ( recovery != RECOVERY_NONE ) {
			return;
		}
		if ( vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: two-handed aim held%s\n", twoHandedPistol ? " (pistol grip)" : "" );
		}
	}
	UpdateKey( VR_SLOT_WHEEL, K_JOY1, menu ? ( offSqueezeHeld || off.bumper ) : ( weaponSqueezeHeld || off.bumper ) );
	UpdateKey( VR_SLOT_LAST_WEAPON, K_JOY2, menu ? ( weaponSqueezeHeld || weapon.bumper ) : ( weapon.bumper || ( offSqueezeHeld && !twoHandAllowed ) ) );
	UpdateKey( VR_SLOT_RIGHT_PRIMARY, K_JOY3, hands[VR_HAND_RIGHT].primary );
	UpdateKey( VR_SLOT_RIGHT_SECONDARY, K_JOY4, hands[VR_HAND_RIGHT].secondary );
	UpdateKey( VR_SLOT_LEFT_PRIMARY, K_JOY6, hands[VR_HAND_LEFT].primary || hands[VR_HAND_RIGHT].faceX || hands[VR_HAND_LEFT].faceX );
	UpdateKey( VR_SLOT_LEFT_SECONDARY, K_JOY5, hands[VR_HAND_LEFT].secondary || hands[VR_HAND_RIGHT].faceY || hands[VR_HAND_LEFT].faceY );
	UpdateKey( VR_SLOT_MENU, K_JOY7, hands[VR_HAND_LEFT].menu || hands[VR_HAND_RIGHT].menu );
	UpdateKey( VR_SLOT_VIEW, K_JOY8, hands[VR_HAND_LEFT].view || hands[VR_HAND_RIGHT].view );
	UpdateKey( VR_SLOT_DPAD_UP, K_JOY9, hands[VR_HAND_LEFT].dpadUp || hands[VR_HAND_RIGHT].dpadUp );
	UpdateKey( VR_SLOT_DPAD_DOWN, K_JOY10, hands[VR_HAND_LEFT].dpadDown || hands[VR_HAND_RIGHT].dpadDown );
	UpdateKey( VR_SLOT_DPAD_RIGHT, K_JOY11, hands[VR_HAND_LEFT].dpadRight || hands[VR_HAND_RIGHT].dpadRight );
	UpdateKey( VR_SLOT_DPAD_LEFT, K_JOY12, hands[VR_HAND_LEFT].dpadLeft || hands[VR_HAND_RIGHT].dpadLeft );
	UpdateKey( VR_SLOT_WEAPON_STICK_CLICK, K_JOY14, weapon.stickClick );
	// The weapon-hand stick held in for a second recentres: the only way to do
	// it without a keyboard, which a player in a headset cannot see.
	if ( !weapon.stickClick || menu ) {
		recenterHoldMsec = 0;
		recenterHeld = false;
	} else if ( recenterHoldMsec == 0 ) {
		recenterHoldMsec = Sys_Milliseconds();
		if ( recenterHoldMsec == 0 ) {
			recenterHoldMsec = -1;
		}
	} else if ( !recenterHeld && ( static_cast<unsigned int>( Sys_Milliseconds() ) - static_cast<unsigned int>( recenterHoldMsec ) ) >= 1000u ) {
		recenterHeld = true;
		recenterRequested = true;
		Vibrate( VR_HAND_LEFT, 0.5f, 60 );
		Vibrate( VR_HAND_RIGHT, 0.5f, 60 );
		if ( recovery != RECOVERY_NONE ) {
			return;
		}
		common->Printf( "OpenXR: recentred from the controller\n" );
	}
	UpdateKey( VR_SLOT_OFF_STICK_CLICK, K_JOY13, off.stickClick );

	float turn = 0.0f;
	if ( menu ) {
		// either stick is a D-pad: up, down, right, left
		const float stickX = idMath::Fabs( weapon.stickX ) > idMath::Fabs( off.stickX ) ? weapon.stickX : off.stickX;
		const float stickY = idMath::Fabs( weapon.stickY ) > idMath::Fabs( off.stickY ) ? weapon.stickY : off.stickY;
		UpdateKey( VR_SLOT_WEAPON_STICK_Y, 0, false );
		const int heldY = heldKeys[VR_SLOT_MENU_STICK_Y];
		const int heldX = heldKeys[VR_SLOT_MENU_STICK_X];
		UpdateKey( VR_SLOT_MENU_STICK_Y, stickY > 0.0f ? K_JOY9 : K_JOY10, idMath::Fabs( stickY ) > ( heldY ? 0.35f : 0.75f ) );
		UpdateKey( VR_SLOT_MENU_STICK_X, stickX > 0.0f ? K_JOY11 : K_JOY12, idMath::Fabs( stickX ) > ( heldX ? 0.35f : 0.75f ) );
		snapTurn.latched = true;
		if ( vr_wheelStickX.GetFloat() != 0.0f || vr_wheelStickY.GetFloat() != 0.0f ) {
			vr_wheelStickX.SetFloat( 0.0f );
			vr_wheelStickY.SetFloat( 0.0f );
		}
	} else {
		UpdateKey( VR_SLOT_MENU_STICK_X, 0, false );
		UpdateKey( VR_SLOT_MENU_STICK_Y, 0, false );
		// While the weapon wheel (or multiplayer's quick chat) is open, the
		// weapon-hand stick points at a slot, as a gamepad's stick does, so a
		// weapon can be picked without swinging the gun off its target. It
		// neither turns nor pages weapons meanwhile, and a snap turn waits for
		// the stick to come back to the middle after the wheel closes.
		const bool radialOpen = cvarSystem->GetCVarInteger( "ui_radialOwner" ) != 0;
		const bool weaponPadStick = weapon.padActive && !weapon.stickClickBound;
		float rawWheelX = weaponPadStick ? weapon.padX : weapon.stickX;
		float rawWheelY = weaponPadStick ? weapon.padY : weapon.stickY;
		// In single player the weapon wheel suppresses locomotion anyway, so
		// accept whichever thumbstick is pushed further; multiplayer leaves the
		// off-hand stick free for movement.
		if ( radialOpen && !idAsyncNetwork::IsActive() ) {
			const bool offPadStick = off.padActive && !off.stickClickBound;
			const float offWheelX = offPadStick ? off.padX : off.stickX;
			const float offWheelY = offPadStick ? off.padY : off.stickY;
			if ( offWheelX * offWheelX + offWheelY * offWheelY > rawWheelX * rawWheelX + rawWheelY * rawWheelY ) {
				rawWheelX = offWheelX;
				rawWheelY = offWheelY;
			}
		}
		const float wheelX = radialOpen ? idMath::ClampFloat( -1.0f, 1.0f, rawWheelX ) : 0.0f;
		const float wheelY = radialOpen ? idMath::ClampFloat( -1.0f, 1.0f, -rawWheelY ) : 0.0f;
		if ( vr_wheelStickX.GetFloat() != wheelX ) {
			vr_wheelStickX.SetFloat( wheelX );
		}
		if ( vr_wheelStickY.GetFloat() != wheelY ) {
			vr_wheelStickY.SetFloat( wheelY );
		}
		if ( radialOpen ) {
			UpdateKey( VR_SLOT_WEAPON_STICK_Y, 0, false );
			snapTurn.latched = true;
		} else {
			// weapon stick up / down pages weapons by the D-pad's keys: up is
			// whichever of them holds next weapon. A fresh profile has it on
			// D-pad right (JOY11); profiles from before the swap keep it on
			// D-pad left (JOY12), and up still pages forward for them.
			const int held = heldKeys[VR_SLOT_WEAPON_STICK_Y];
			const bool leftIsNext = idStr::Icmp( idKeyInput::GetBinding( K_JOY12 ), "_impulse14" ) == 0;
			const int nextKey = leftIsNext ? K_JOY12 : K_JOY11;
			const int prevKey = leftIsNext ? K_JOY11 : K_JOY12;
			UpdateKey( VR_SLOT_WEAPON_STICK_Y, weapon.stickY > 0.0f ? nextKey : prevKey, idMath::Fabs( weapon.stickY ) > ( held ? 0.35f : 0.75f )
				&& idMath::Fabs( weapon.stickY ) > idMath::Fabs( weapon.stickX ) );
			if ( vr_turnMode.GetInteger() == 1 ) {
				turn = VR_SmoothTurn( weapon.stickX, vr_smoothTurnSpeed.GetFloat(), frameSeconds, deadzone );
			} else {
				turn = VR_SnapTurn( snapTurn, weapon.stickX, vr_snapTurnAngle.GetFloat() );
			}
		}
	}

	// two hands on the gun: it points from the rear palm through the front one
	if ( twoHanded && !menu ) {
		ApplyTwoHandedAim( weaponHand );
	}

	// aim: the weapon hand's pointing ray, or the head
	const vrPose_t &aimPose = ( vr_aimMode.GetInteger() == VR_AIM_HAND && frame.aim[weaponHand].valid ) ? frame.aim[weaponHand] : frame.head;
	float localYaw = aimLocalYaw;
	float localPitch = aimLocalPitch;
	if ( aimPose.valid ) {
		const vrVec3_t forward = VR_Vec3( aimPose.axis[0].x, aimPose.axis[0].y, aimPose.axis[0].z );
		localYaw = VR_YawDegrees( forward );
		localPitch = idMath::ClampFloat( -89.0f, 89.0f, VR_PitchDegrees( forward ) );
	}

	// locomotion: the off-hand stick, relative to the head or the off-hand
	// controller, expressed in the aim frame the usercmd moves along
	float forwardMove = 0.0f, rightMove = 0.0f;
	if ( !menu ) {
		const float stickX = VR_ApplyDeadzone( off.stickX, deadzone );
		const float stickY = VR_ApplyDeadzone( off.stickY, deadzone );
		if ( stickX != 0.0f || stickY != 0.0f ) {
			const vrPose_t &reference = ( vr_moveDirection.GetInteger() == 1 && frame.aim[offHand].valid ) ? frame.aim[offHand] : frame.head;
			const float referenceYaw = reference.valid ? VR_PoseHeading( reference ) : localYaw;
			const float delta = DEG2RAD( referenceYaw - localYaw );
			const float c = idMath::Cos( delta ), s = idMath::Sin( delta );
			// stick +Y forward, +X right; the engine's left is -right
			const float forwardRef = stickY, leftRef = -stickX;
			const float forwardAim = c * forwardRef - s * leftRef;
			const float leftAim = s * forwardRef + c * leftRef;
			forwardMove = idMath::ClampFloat( -1.0f, 1.0f, forwardAim );
			rightMove = idMath::ClampFloat( -1.0f, 1.0f, -leftAim );
		}
	}

	// Multiplayer room scale: a server moves bodies only from usercmds, so
	// while the stick rests a head beyond the free radius walks the body after
	// it the way the stick would, and ShiftTrackingOrigin then takes the
	// body's predicted progress. Single player walks the body directly.
	const bool stickIdle = forwardMove == 0.0f && rightMove == 0.0f;
	if ( !menu && stickIdle && vr_roomScale.GetBool() && idAsyncNetwork::IsActive() && frame.head.valid ) {
		float walkForward, walkRight;
		if ( VR_RoomScaleWalkInput( frame.head.origin.x, frame.head.origin.y, localYaw, roomScaleWalking, walkForward, walkRight ) ) {
			forwardMove = walkForward;
			rightMove = walkRight;
			roomScaleWalkMsec = Max( 1, Sys_Milliseconds() );
		}
	} else {
		roomScaleWalking = false;
	}
	roomScaleStickIdle = stickIdle;

	// physical crouch: the head well below where it was recentred crouches the body
	const float unitsPerMetre = vr_worldScale.GetFloat();
	const bool crouching = !menu && vr_physicalCrouch.GetBool() && frame.head.valid && unitsPerMetre > 0.0f
		&& VR_PhysicalCrouch( -frame.head.origin.z / unitsPerMetre, physicalCrouch );

	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	inputValid = recovery == RECOVERY_NONE && sessionRunning && sessionFocused;
	physicalCrouch = crouching;
	if ( bodyYawResetPending ) {
		bodyYawResetPending = false;
		// a yaw still waiting to be taken from the head (a new level, which
		// recentres too) keeps waiting for the head; an active session keeps
		// the world aim fixed right away so this frame's body and eyes do not
		// jump by the recentre angle for a frame
		if ( bodyYawValid ) {
			bodyYaw = VR_NormalizeDegrees180( bodyYaw + aimLocalYaw - localYaw );
			bodyYawFromHead = false;
		}
	}
	const bool turned = bodyYawValid && turn != 0.0f;
	if ( bodyYawValid ) {
		bodyYaw = VR_NormalizeDegrees180( bodyYaw + turn );
	}
	headLocalYaw = frame.head.valid ? VR_PoseHeading( frame.head ) : localYaw;
	aimLocalYaw = localYaw;
	aimLocalPitch = localPitch;
	moveForward = forwardMove;
	moveRight = rightMove;
	frame.bodyYaw = bodyYaw;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );

	// A turn of the stick turns the tracking space, and the space turns about
	// its origin, the body. A head that stands off it (a lean, a step the body
	// has not followed) swung round that origin with every turn: a 45 degree
	// snap moved the view sideways by three quarters of the offset. Move the
	// origin with the turn so that the head is the pivot.
	if ( turned && frame.head.valid ) {
		const idVec3 head( frame.head.origin.x, frame.head.origin.y, 0.0f );
		ShiftOrigin( head - head * idAngles( 0.0f, -turn, 0.0f ).ToMat3() );
	}
}

bool idVRSystemOpenXR::GetUsercmdInput( float otherYawDelta, float currentYaw, vrUsercmdInput_t &input ) {
	memset( &input, 0, sizeof( input ) );
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	if ( !inputValid ) {
		Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
		return false;
	}
	if ( !bodyYawValid ) {
		// When VR takes over a view that was not tracked, that view is where the
		// player was facing, and the head takes it: taken by the aim, a gun
		// hanging at the player's side started the level pointing down the
		// corridor with the player facing the wall. After a recentre nothing
		// in the world moved, and the aim keeps its own yaw.
		bodyYaw = VR_NormalizeDegrees180( currentYaw - ( bodyYawFromHead ? headLocalYaw : aimLocalYaw ) );
		bodyYawFromHead = false;
		bodyYawValid = true;
	} else {
		// the mouse, keys or a gamepad turned this tic: that turns the body
		bodyYaw = VR_NormalizeDegrees180( bodyYaw + otherYawDelta );
	}
	input.aimYaw = bodyYaw + aimLocalYaw;
	input.aimPitch = aimLocalPitch;
	input.forward = moveForward;
	input.right = moveRight;
	input.crouch = physicalCrouch;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	return true;
}

/*
====================
idVRSystemOpenXR::ResetBodyYaw

The body's yaw is absolute usercmd yaw, and a new map zeroes the generator's
angles and spawns the player against a zeroed usercmd. Left as it was, every
snap turn of the level before turned the next level's start. The next usercmd
takes the yaw again from the zeroed angles, as when VR first took over input.
====================
*/
void idVRSystemOpenXR::ResetBodyYaw( void ) {
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	bodyYawValid = false;
	bodyYawFromHead = true;
	bodyYawResetPending = false;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	// A level starts from where the player stands and faces now: the front
	// they recentred to a level ago, and the steps they have taken since,
	// are the last level's.
	recenterRequested = true;
}

/*
====================
idVRSystemOpenXR::GetFrameState
====================
*/
void idVRSystemOpenXR::GetFrameState( vrFrameState_t &state ) const {
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	state = frame;
	state.bodyYaw = bodyYaw;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
}

/*
====================
Frame loop
====================
*/
bool idVRSystemOpenXR::AcquireImages( void ) {
	swapchain_t *chains[3] = { &screenSwapchain, &eyeSwapchains[0], &eyeSwapchains[1] };
	const int count = viewsValid ? 3 : 1;
	for ( int i = 0; i < count; i++ ) {
		swapchain_t &chain = *chains[i];
		if ( recovery != RECOVERY_NONE ) {
			return false;
		}
		if ( chain.handle == XR_NULL_HANDLE || chain.acquired ) {
			recovery = RECOVERY_SESSION;
			return false;
		}
		XrSwapchainImageAcquireInfo acquireInfo;
		memset( &acquireInfo, 0, sizeof( acquireInfo ) );
		acquireInfo.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO;
		uint32_t index = 0;
		if ( !CheckFrame( xrAcquireSwapchainImage( chain.handle, &acquireInfo, &index ), "xrAcquireSwapchainImage" ) ) {
			return false;
		}
		if ( index >= static_cast<uint32_t>( chain.images.Num() ) ) {
			common->Warning( "OpenXR: acquired image index %u exceeds %d images", index, chain.images.Num() );
			recovery = RECOVERY_SESSION;
			return false;
		}
		XrSwapchainImageWaitInfo waitInfo;
		memset( &waitInfo, 0, sizeof( waitInfo ) );
		waitInfo.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO;
		waitInfo.timeout = VR_IMAGE_WAIT_NSEC;
		// A timeout leaves the image acquired and still to be waited for, so
		// the wait may simply be made again: a compositor's hitch costs a
		// frame, not the session.
		XrResult waited = xrWaitSwapchainImage( chain.handle, &waitInfo );
		for ( int attempt = 1; waited == XR_TIMEOUT_EXPIRED && attempt < VR_IMAGE_WAIT_ATTEMPTS; attempt++ ) {
			if ( attempt == 1 ) {
				common->Printf( "OpenXR: swapchain image not ready after 100 ms; waiting again\n" );
			}
			waited = xrWaitSwapchainImage( chain.handle, &waitInfo );
		}
		if ( !CheckFrame( waited, "xrWaitSwapchainImage" ) ) {
			// A timeout is a positive OpenXR status, but never grants image
			// access. Past the last attempt, cancel through session destruction
			// instead of releasing an image that has not completed its wait.
			return false;
		}
		chain.acquiredIndex = index;
		chain.acquired = true;
	}
	return true;
}

void idVRSystemOpenXR::ReleaseImages( void ) {
	swapchain_t *chains[3] = { &screenSwapchain, &eyeSwapchains[0], &eyeSwapchains[1] };
	for ( int i = 0; i < 3; i++ ) {
		if ( recovery != RECOVERY_NONE ) {
			return;
		}
		swapchain_t &chain = *chains[i];
		if ( !chain.acquired || chain.handle == XR_NULL_HANDLE ) {
			chain.acquired = false;
			continue;
		}
		XrSwapchainImageReleaseInfo releaseInfo;
		memset( &releaseInfo, 0, sizeof( releaseInfo ) );
		releaseInfo.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO;
		chain.acquired = false;
		if ( !CheckFrame( xrReleaseSwapchainImage( chain.handle, &releaseInfo ), "xrReleaseSwapchainImage" ) ) {
			return;
		}
	}
}

/*
====================
Virtual screen

Menus, the HUD and their pointer all lay out for the window's 2D viewport, so
the virtual screen takes its aspect (4:3 through 32:9) at a fixed width;
another shape would stretch them.
====================
*/
void idVRSystemOpenXR::ScreenSizeForWindow( int &width, int &height ) const {
	width = VR_SCREEN_WIDTH;
	height = VR_SCREEN_HEIGHT;
	if ( engineWindowState.uiViewportWidth > 0 && engineWindowState.uiViewportHeight > 0 ) {
		const float aspect = static_cast<float>( engineWindowState.uiViewportWidth ) / static_cast<float>( engineWindowState.uiViewportHeight );
		height = idMath::Ftoi( static_cast<float>( VR_SCREEN_WIDTH ) / idMath::ClampFloat( 4.0f / 3.0f, 32.0f / 9.0f, aspect ) ) & ~1;
	}
}

// Follows a window resize between frames; a failed size is not retried until
// the window changes again.
bool idVRSystemOpenXR::ResizeScreenSwapchain( void ) {
	int width = 0, height = 0;
	ScreenSizeForWindow( width, height );
	if ( screenSwapchain.handle != XR_NULL_HANDLE && width == screenSwapchain.width && height == screenSwapchain.height ) {
		return true;
	}
	if ( width == screenResizeFailedWidth && height == screenResizeFailedHeight ) {
		return screenSwapchain.handle != XR_NULL_HANDLE;
	}
	swapchain_t resized;
	resized.handle = XR_NULL_HANDLE;
	resized.width = resized.height = 0;
	resized.acquiredIndex = 0;
	resized.acquired = false;
	if ( !CreateSwapchain( resized, width, height ) ) {
		screenResizeFailedWidth = width;
		screenResizeFailedHeight = height;
		return recovery == RECOVERY_NONE && screenSwapchain.handle != XR_NULL_HANDLE;
	}
	ReleaseRendererImages();
	DestroySwapchain( screenSwapchain );
	screenSwapchain.handle = resized.handle;
	screenSwapchain.width = resized.width;
	screenSwapchain.height = resized.height;
	screenSwapchain.images = resized.images;
	screenSwapchain.acquiredIndex = 0;
	screenSwapchain.acquired = false;
	screenResizeFailedWidth = screenResizeFailedHeight = 0;
	if ( vr_debug.GetInteger() > 0 ) {
		common->Printf( "OpenXR: virtual screen %dx%d\n", width, height );
	}
	return true;
}

void idVRSystemOpenXR::ScreenQuadSize( float &width, float &height ) const {
	width = panelActive ? panelWidth : idMath::ClampFloat( 0.5f, 12.0f, vr_screenWidth.GetFloat() );
	height = width * static_cast<float>( screenSwapchain.height ) / static_cast<float>( Max( 1, screenSwapchain.width ) );
}

/*
====================
idVRSystemOpenXR::UpdateMenuPointer

In menus the weapon hand points at the virtual screen like a mouse. A small
dead band keeps hand tremor from re-hovering the menu every frame, which
would also take focus from stick navigation.
====================
*/
void idVRSystemOpenXR::UpdateMenuPointer( int weaponHand, bool menu ) {
	const bool wasOnScreen = pointerOnScreen;
	pointerOnScreen = false;
	fingerOnPanel = false;
	// the screen re-anchors on the first menu frame: point from the next one
	if ( !menu || ( console != NULL && console->Active() ) || !screenAnchored || lastFrameHud || !aimLocalValid[weaponHand] ) {
		if ( wasOnScreen && menu ) {
			Sys_PostVRPointer( false, 0.0f, 0.0f );
		}
		lastPointerGui = NULL;
		TouchPanel( weaponHand, false, 0.0f, 0.0f, 0.0f );
		return;
	}
	float width = 0.0f, height = 0.0f;
	ScreenQuadSize( width, height );
	const XrPosef &aim = aimLocalPoses[weaponHand];
	vrQuat_t rayOrientation = VR_FromXrQuat( aim.orientation );
	const float weaponPitch = idMath::ClampFloat( -45.0f, 45.0f, vr_weaponPitch.GetFloat() );
	const float weaponYaw = idMath::ClampFloat( -30.0f, 30.0f, vr_weaponYaw.GetFloat() );
	if ( weaponPitch != 0.0f || weaponYaw != 0.0f ) {
		rayOrientation = VR_QuatNormalize( VR_QuatMultiply( rayOrientation,
			VR_EngineToXrOrientation( VR_AimAngleQuat( weaponPitch, weaponYaw ) ) ) );
	}
	const vrVec3_t direction = VR_RotateVector( rayOrientation, VR_Vec3( 0.0f, 0.0f, -1.0f ) );
	// The weapon hand's fingertip near the hand panel takes the pointer from
	// its beam and presses the panel like a touch screen (VRTouchCore.h), once
	// the panel has grown into place
	vrQuadTouch_t touch = { false, 0.0f, 0.0f, 0.0f };
	if ( panelActive && handPanel.open >= 1.0f && gripLocalValid[weaponHand] ) {
		const vrVec3_t tip = VR_FingertipPoint( VR_FromXrVec( gripLocalPoses[weaponHand].position ), VR_FromXrQuat( aim.orientation ) );
		touch = VR_QuadTouch( tip, VR_FromXrVec( screenAnchor.position ), VR_FromXrQuat( screenAnchor.orientation ), width, height );
	}
	vrQuadHit_t hit = { false, 0.0f, 0.0f, 0.0f };
	if ( touch.inReach ) {
		hit.hit = true;
		hit.u = touch.u;
		hit.v = touch.v;
		fingerOnPanel = true;
		// the pointer sits on the face, under the fingertip
		const vrVec3_t onFace = VR_Vec3( ( touch.u - 0.5f ) * width, ( 0.5f - touch.v ) * height, 0.0f );
		pointerHitLocal = VR_ToXrVec( VR_Add( VR_FromXrVec( screenAnchor.position ),
			VR_RotateVector( VR_QuatNormalize( VR_FromXrQuat( screenAnchor.orientation ) ), onFace ) ) );
	} else {
		hit = VR_RayQuadIntersect( VR_FromXrVec( aim.position ), direction,
			VR_FromXrVec( screenAnchor.position ), VR_FromXrQuat( screenAnchor.orientation ), width, height );
		if ( hit.hit ) {
			pointerHitLocal = VR_ToXrVec( VR_Add( VR_FromXrVec( aim.position ), VR_Scale( direction, hit.distance ) ) );
		}
	}
	if ( !hit.hit ) {
		if ( wasOnScreen ) {
			Sys_PostVRPointer( false, 0.0f, 0.0f );
		}
		lastPointerGui = NULL;
		TouchPanel( weaponHand, false, 0.0f, 0.0f, 0.0f );
		return;
	}
	idUserInterface *const activeGui = RetainedUI_IsOpen() ? NULL : Session_MenuInputGUI();
	const bool guiChanged = activeGui != lastPointerGui;
	const float deadBand = 0.0015f;
	if ( wasOnScreen && !guiChanged && idMath::Fabs( hit.u - pointerU ) < deadBand && idMath::Fabs( hit.v - pointerV ) < deadBand ) {
		pointerOnScreen = true;
	} else if ( Sys_PostVRPointer( true, hit.u, hit.v ) ) {
		pointerOnScreen = true;
		pointerU = hit.u;
		pointerV = hit.v;
		lastPointerGui = activeGui;
	}
	// the pointer moves before the button goes down, so the press lands under the fingertip
	TouchPanel( weaponHand, fingerOnPanel && pointerOnScreen, touch.distance, hit.u, hit.v );
	// A light tick in the pointing hand as the pointer moves onto another
	// control: the controls also grow and light up under it (VR-09). The menu
	// finds the control a frame after the pointer moves, while the hand holds
	// still inside the dead band, so this looks every frame.
	const unsigned int hover = RetainedUI_HoverGeneration();
	if ( hover != hoverGeneration ) {
		hoverGeneration = hover;
		if ( pointerOnScreen && vr_menuHaptics.GetBool() ) {
			Vibrate( weaponHand, 0.15f, 12 );
		}
	}
}

/*
====================
idVRSystemOpenXR::TouchPanel

One poke of the weapon hand's fingertip on the hand panel is one click
(VR_TouchStep), a mouse button pressed on contact and released as the finger
draws back, with a firmer tick than a hover's. While the trigger already
holds a click there, the fingertip leaves it alone.
====================
*/
void idVRSystemOpenXR::TouchPanel( int hand, bool touching, float distance, float u, float v ) {
	const bool triggerClicks = heldKeys[VR_SLOT_WEAPON_TRIGGER] == K_MOUSE1;
	const vrTouchEvent_t event = VR_TouchStep( panelTouch, touching && !triggerClicks, distance, Sys_Milliseconds() );
	if ( event == VR_TOUCH_DOWN ) {
		UpdateKey( VR_SLOT_FINGER_PRESS, K_MOUSE1, true );
		if ( vr_menuHaptics.GetBool() ) {
			Vibrate( hand, 0.5f, 25 );
		}
		if ( vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: fingertip press on the hand panel at %.3f %.3f, %.1f mm\n", u, v, distance * 1000.0f );
		}
	} else if ( event == VR_TOUCH_UP ) {
		UpdateKey( VR_SLOT_FINGER_PRESS, 0, false );
		if ( vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: fingertip release on the hand panel\n" );
		}
	}
}

/*
====================
idVRSystemOpenXR::ShiftTrackingOrigin

The recentre pose (a heading and a position in LOCAL space) moves by the
distance the body walked, horizontally only, and the poses already handed
out for this frame move with it, so the camera stays on the head. Returns
whether it moved, which the game needs to know: the eye it draws is a tic
behind the body, and has to carry the part of a taken step it has not
covered yet.
====================
*/
bool idVRSystemOpenXR::ShiftTrackingOrigin( const idVec3 &trackingDelta ) {
	const float unitsPerMetre = vr_worldScale.GetFloat();
	if ( !sessionRunning || unitsPerMetre <= 0.0f || !VR_IsFinite( VR_Vec3( trackingDelta.x, trackingDelta.y, trackingDelta.z ) ) ) {
		return false;
	}
	// In multiplayer the local player reports every tic's movement; only a
	// room-scale walk's, or its coast to a stop, belongs to the tracking space.
	if ( idAsyncNetwork::IsActive() && ( !roomScaleStickIdle || roomScaleWalkMsec <= 0 || Sys_Milliseconds() - roomScaleWalkMsec > 400 ) ) {
		return false;
	}
	ShiftOrigin( idVec3( trackingDelta.x, trackingDelta.y, 0.0f ) );
	return true;
}

/*
====================
idVRSystemOpenXR::TurnBody

Turns the tracking space by yawDegrees, about the head, as a turn of the
stick does. A multiplayer server sets the player's facing from the weapon
hand's usercmd yaw; the client turns the body by the angle between hand and
head, so the head faces where the server meant (idPlayer::ReadFromSnapshot).
====================
*/
void idVRSystemOpenXR::TurnBody( float yawDegrees ) {
	if ( !sessionRunning || !( yawDegrees > -360.0f && yawDegrees < 360.0f ) || yawDegrees == 0.0f ) {
		return;
	}
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	// a yaw still to be taken from the head will face the head anyway
	const bool turned = bodyYawValid;
	if ( turned ) {
		bodyYaw = VR_NormalizeDegrees180( bodyYaw + yawDegrees );
		frame.bodyYaw = bodyYaw;
	}
	const bool headValid = frame.head.valid;
	const idVec3 head( frame.head.origin.x, frame.head.origin.y, 0.0f );
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
	if ( turned && headValid ) {
		ShiftOrigin( head - head * idAngles( 0.0f, -yawDegrees, 0.0f ).ToMat3() );
	}
	if ( vr_debug.GetInteger() > 0 ) {
		common->Printf( "OpenXR: body turned %.1f degrees%s\n", yawDegrees, turned ? "" : " (facing still to come from the head)" );
	}
}

// The tracking origin moves by this much of the tracking space (engine axes,
// game units), and every pose already located this frame with it.
void idVRSystemOpenXR::ShiftOrigin( const idVec3 &horizontal ) {
	const float unitsPerMetre = vr_worldScale.GetFloat();
	if ( unitsPerMetre <= 0.0f || !VR_IsFinite( VR_Vec3( horizontal.x, horizontal.y, 0.0f ) ) ) {
		return;
	}
	const vrVec3_t xr = VR_Scale( VR_EngineToXrDirection( VR_Vec3( horizontal.x, horizontal.y, 0.0f ) ), 1.0f / unitsPerMetre );
	const vrVec3_t local = VR_RotateVector( VR_QuatNormalize( VR_FromXrQuat( recenterPose.orientation ) ), xr );
	recenterPose.position.x += local.x;
	recenterPose.position.y += local.y;
	recenterPose.position.z += local.z;
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	frame.head.origin -= horizontal;
	for ( int i = 0; i < VR_NUM_EYES; i++ ) {
		frame.eyes[i].pose.origin -= horizontal;
	}
	for ( int i = 0; i < VR_NUM_HANDS; i++ ) {
		frame.grip[i].origin -= horizontal;
		frame.aim[i].origin -= horizontal;
	}
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
}

/*
====================
idVRSystemOpenXR::Vibrate
====================
*/
void idVRSystemOpenXR::Vibrate( int hand, float amplitude, int durationMsec ) {
	if ( recovery != RECOVERY_NONE || !sessionRunning || !sessionFocused || !actionsAttached || hand < 0 || hand >= VR_NUM_HANDS || durationMsec <= 0 ) {
		return;
	}
	const float strength = idMath::ClampFloat( 0.0f, 1.0f, amplitude ) * idMath::ClampFloat( 0.0f, 1.0f, vr_hapticStrength.GetFloat() );
	if ( !( strength > 0.0f ) ) {
		return;
	}
	XrHapticActionInfo info;
	memset( &info, 0, sizeof( info ) );
	info.type = XR_TYPE_HAPTIC_ACTION_INFO;
	info.action = actions[VR_ACTION_HAPTIC];
	info.subactionPath = handPaths[hand];
	XrHapticVibration vibration;
	memset( &vibration, 0, sizeof( vibration ) );
	vibration.type = XR_TYPE_HAPTIC_VIBRATION;
	vibration.duration = static_cast<XrDuration>( Min( durationMsec, 2000 ) ) * 1000000;
	vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
	vibration.amplitude = strength;
	CheckOptional( xrApplyHapticFeedback( session, &info, reinterpret_cast<const XrHapticBaseHeader *>( &vibration ) ), "xrApplyHapticFeedback" );
}

/*
====================
idVRSystemOpenXR::DrawMenuPointer

A ringed dot over everything else in the 2D pass; stock menus also move their
own cursor to it.
====================
*/
void idVRSystemOpenXR::DrawMenuPointer( void ) {
	if ( !frame.active || !pointerOnScreen || screenSwapchain.width <= 0 || screenSwapchain.height <= 0 ) {
		return;
	}
	const bool useAA = cvarSystem == NULL || cvarSystem->GetCVarBool( "ui_antialias" );
	const idMaterial *const retainedSolid = useAA ? declManager->FindMaterial( "_retainedSolid" ) : NULL;
	const idMaterial *const material = retainedSolid != NULL ? retainedSolid : declManager->FindMaterial( "_white" );
	if ( material == NULL ) {
		return;
	}
	// the 640x480 canvas stretches over the screen: keep the dot round
	const float aspect = static_cast<float>( screenSwapchain.width ) / static_cast<float>( screenSwapchain.height );
	const float radiusY = 7.0f;
	const float radiusX = radiusY * ( 4.0f / 3.0f ) / aspect;
	const float x = pointerU * static_cast<float>( SCREEN_WIDTH );
	const float y = pointerV * static_cast<float>( SCREEN_HEIGHT );
	// a dark ring around a white dot, with 1-pixel analytic radial antialiasing via _retainedSolid
	const int segments = 32;
	static bool unitCircleReady = false;
	static float unitCos[segments + 1];
	static float unitSin[segments + 1];
	if ( !unitCircleReady ) {
		for ( int i = 0; i <= segments; i++ ) {
			idMath::SinCos( idMath::TWO_PI * static_cast<float>( i ) / static_cast<float>( segments ), unitSin[i], unitCos[i] );
		}
		unitCircleReady = true;
	}
	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( false );
	const float rings[2] = { 1.0f, 0.5f };
	const float shades[2][4] = { { 0.0f, 0.0f, 0.0f, 0.8f }, { 1.0f, 1.0f, 1.0f, 1.0f } };
	if ( retainedSolid != NULL ) {
		const float halfPixX = 0.55f * static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( screenSwapchain.width );
		const float halfPixY = 0.55f * static_cast<float>( SCREEN_HEIGHT ) / static_cast<float>( screenSwapchain.height );
		idDrawVert verts[( 1 + 2 * ( segments + 1 ) ) * 2];
		glIndex_t indices[( segments * 9 ) * 2];
		int vCount = 0;
		int iCount = 0;
		auto setVert = [&]( float vx, float vy, float r, float g, float b, float a ) -> int {
			const int idx = vCount++;
			idDrawVert &v = verts[idx];
			v.Clear();
			v.xyz.Set( vx, vy, 0.0f );
			v.normal.Set( 0.0f, 0.0f, 1.0f );
			v.tangents[0].Set( 1.0f, 0.0f, 0.0f );
			v.tangents[1].Set( 0.0f, 1.0f, 0.0f );
			const float ca = idMath::ClampFloat( 0.0f, 1.0f, a );
			v.color[0] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, r * ca ) * 255.0f + 0.5f );
			v.color[1] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, g * ca ) * 255.0f + 0.5f );
			v.color[2] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, b * ca ) * 255.0f + 0.5f );
			v.color[3] = static_cast<byte>( ca * 255.0f + 0.5f );
			v.color2[0] = v.color2[1] = v.color2[2] = v.color2[3] = 255;
			return idx;
		};
		for ( int ring = 0; ring < 2; ring++ ) {
			const float rx = radiusX * rings[ring];
			const float ry = radiusY * rings[ring];
			const float inRx = Max( 0.0f, rx - halfPixX );
			const float inRy = Max( 0.0f, ry - halfPixY );
			const float outRx = rx + halfPixX;
			const float outRy = ry + halfPixY;
			const float r = shades[ring][0], g = shades[ring][1], b = shades[ring][2], a = shades[ring][3];
			const int cIdx = setVert( x, y, r, g, b, a );
			const int baseIn = vCount;
			for ( int i = 0; i <= segments; i++ ) {
				setVert( x + inRx * unitCos[i], y - inRy * unitSin[i], r, g, b, a );
			}
			const int baseOut = vCount;
			for ( int i = 0; i <= segments; i++ ) {
				setVert( x + outRx * unitCos[i], y - outRy * unitSin[i], r, g, b, 0.0f );
			}
			for ( int i = 0; i < segments; i++ ) {
				indices[iCount++] = static_cast<glIndex_t>( cIdx );
				indices[iCount++] = static_cast<glIndex_t>( baseIn + i );
				indices[iCount++] = static_cast<glIndex_t>( baseIn + i + 1 );
				indices[iCount++] = static_cast<glIndex_t>( baseIn + i );
				indices[iCount++] = static_cast<glIndex_t>( baseOut + i );
				indices[iCount++] = static_cast<glIndex_t>( baseOut + i + 1 );
				indices[iCount++] = static_cast<glIndex_t>( baseIn + i );
				indices[iCount++] = static_cast<glIndex_t>( baseOut + i + 1 );
				indices[iCount++] = static_cast<glIndex_t>( baseIn + i + 1 );
			}
		}
		renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
		renderSystem->DrawStretchPic( verts, indices, vCount, iCount, retainedSolid, false );
		renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
		return;
	}
	const idVec2 centre( x, y );
	for ( int ring = 0; ring < 2; ring++ ) {
		const float rx = radiusX * rings[ring];
		const float ry = radiusY * rings[ring];
		renderSystem->SetColor4( shades[ring][0], shades[ring][1], shades[ring][2], shades[ring][3] );
		idVec2 previous( x + rx, y );
		for ( int i = 1; i <= segments; i++ ) {
			// the canvas runs down the screen: going round the other way in it
			// keeps the winding the 2D pass draws (as VR_DrawEyeDisc does)
			const idVec2 next( x + rx * unitCos[i], y - ry * unitSin[i] );
			renderSystem->DrawStretchTri( centre, previous, next, vec2_origin, vec2_origin, vec2_origin, material );
			previous = next;
		}
	}
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

/*
====================
idVRSystemOpenXR::PlaceHandPanel

A menu during play grows out of the off hand on a panel it holds
(vr_menuAnchor 1, VRPanelCore.h): the world stays in view around it, and
the weapon hand points at it. False when the off hand or the head is not
tracked, and the screen hangs in front instead.
====================
*/
bool idVRSystemOpenXR::PlaceHandPanel( int offHand ) {
	if ( !gripLocalValid[offHand] || !headLocalValid ) {
		return false;
	}
	const int now = Sys_Milliseconds();
	const float seconds = panelMsec != 0 ? static_cast<float>( now - panelMsec ) * 0.001f : 0.0f;
	panelMsec = now;
	const float width = idMath::ClampFloat( 0.3f, 1.2f, vr_menuWidth.GetFloat() );
	const float height = width * static_cast<float>( screenSwapchain.height ) / static_cast<float>( Max( 1, screenSwapchain.width ) );
	const vrVec3_t hand = VR_FromXrVec( gripLocalPoses[offHand].position );
	if ( VR_HandPanelStep( handPanel, hand, VR_FromXrVec( headLocalPose.position ), height, seconds ) ) {
		if ( vr_menuHaptics.GetBool() ) {
			Vibrate( offHand, 0.25f, 30 );
		}
		if ( vr_debug.GetInteger() > 0 ) {
			common->Printf( "OpenXR: the menu panel grows out of the %s hand\n", offHand == VR_HAND_LEFT ? "left" : "right" );
		}
	}
	screenAnchor.position = VR_ToXrVec( VR_HandPanelDrawnCentre( handPanel, hand ) );
	screenAnchor.orientation = VR_ToXrQuat( handPanel.orientation );
	panelWidth = width * VR_HandPanelDrawnScale( handPanel );
	screenAnchored = true;
	panelActive = true;
	return true;
}

// The virtual screen hangs straight ahead of the head's current heading, at
// eye height, whenever the view leaves gameplay.
void idVRSystemOpenXR::AnchorScreen( void ) {
	XrPosef base = recenterPose;
	if ( headLocalValid ) {
		base.orientation = VR_YawOnly( headLocalPose.orientation );
		base.position = headLocalPose.position;
	} else if ( frameDisplayTime > 0 ) {
		XrSpaceLocation head;
		memset( &head, 0, sizeof( head ) );
		head.type = XR_TYPE_SPACE_LOCATION;
		if ( !CheckFrame( xrLocateSpace( viewSpace, localSpace, frameDisplayTime, &head ), "xrLocateSpace( screen )" ) ) {
			return;
		}
		if ( ( head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT ) != 0 ) {
			base.orientation = VR_YawOnly( head.pose.orientation );
			if ( ( head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT ) != 0 ) {
				base.position = head.pose.position;
			}
		}
	}
	XrPosef offset = VR_IdentityPose();
	offset.position.z = -idMath::ClampFloat( 0.8f, 10.0f, vr_screenDistance.GetFloat() );
	screenAnchor = VR_PoseMultiply( base, offset );
	screenAnchored = true;
}

void idVRSystemOpenXR::BeginFrame( void ) {
	renderSystem->SetVRFrame( NULL );
	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	frame.active = false;
	frame.stereo = false;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );

	if ( RecoverIfNeeded() ) {
		return;
	}
	StartIfRequested();
	if ( RecoverIfNeeded() ) {
		return;
	}
	if ( instance != XR_NULL_HANDLE ) {
		PollEvents();
	}
	if ( RecoverIfNeeded() || session == XR_NULL_HANDLE || !sessionRunning ) {
		return;
	}
	// a changed play space takes effect between frames, recentred
	if ( vr_playSpace.IsModified() && !CreateBaseSpace() ) {
		RecoverIfNeeded();
		return;
	}
	if ( vr_standingHeight.IsModified() ) {
		vr_standingHeight.ClearModified();
		recenterRequested = true;
	}
	// the headset's refresh rate and clocks follow the settings between frames
	if ( vr_refreshRate.IsModified() ) {
		ApplyRefreshRate();
	}
	if ( vr_performanceLevel.IsModified() ) {
		ApplyPerformanceLevel();
	}
	if ( RecoverIfNeeded() ) {
		return;
	}

	XrFrameWaitInfo waitInfo;
	memset( &waitInfo, 0, sizeof( waitInfo ) );
	waitInfo.type = XR_TYPE_FRAME_WAIT_INFO;
	XrFrameState frameState;
	memset( &frameState, 0, sizeof( frameState ) );
	frameState.type = XR_TYPE_FRAME_STATE;
	if ( !CheckFrame( xrWaitFrame( session, &waitInfo, &frameState ), "xrWaitFrame" ) ) {
		RecoverIfNeeded();
		return;
	}
	XrFrameBeginInfo beginInfo;
	memset( &beginInfo, 0, sizeof( beginInfo ) );
	beginInfo.type = XR_TYPE_FRAME_BEGIN_INFO;
	if ( !CheckFrame( xrBeginFrame( session, &beginInfo ), "xrBeginFrame" ) ) {
		RecoverIfNeeded();
		return;
	}
	frameOpen = true;
	frameShouldRender = frameState.shouldRender == XR_TRUE;
	frameDisplayTime = frameState.predictedDisplayTime;
	if ( frameState.predictedDisplayPeriod > 0 ) {
		frameDisplayPeriod = frameState.predictedDisplayPeriod;
	}

	const float frameSeconds = frameDelta.Sample( Sys_GetClockTicks(), Sys_ClockTicksPerSecond() );

	LocateFrame( frameDisplayTime );
	if ( RecoverIfNeeded() ) {
		return;
	}
	SyncInput( frameSeconds );
	if ( RecoverIfNeeded() ) {
		return;
	}

	// the menu's pointer beam, for the eyes to draw from the weapon hand (VR-09)
	const int weaponHand = vr_leftHanded.GetBool() ? VR_HAND_LEFT : VR_HAND_RIGHT;
	const bool consoleOpen = console != NULL && console->Active();
	const bool menuUp = ::session != NULL && ::session->IsGUIActive();
	const bool menuPointer = MenuMode() && !consoleOpen && screenAnchored && !lastFrameHud && aimLocalValid[weaponHand];
	const bool menuPointerHit = menuPointer && pointerOnScreen;
	idVec3 menuPointerEnd = vec3_origin;
	if ( menuPointerHit ) {
		XrPosef end = VR_IdentityPose();
		end.position = pointerHitLocal;
		menuPointerEnd = ToEnginePose( end, true ).origin;
	}
	const int aimModeVal = vr_aimMode.GetInteger();
	const float unitsPerMetreVal = vr_worldScale.GetFloat();
	const float headOffsetLimitVal = vr_headOffsetLimit.GetFloat();
	const idVec3 weaponOffsetVal( vr_weaponOffsetX.GetFloat(), vr_weaponOffsetY.GetFloat(), vr_weaponOffsetZ.GetFloat() );
	// vr_weaponPitch and vr_weaponYaw are applied directly to frame.aim[weaponHand]
	// in SyncInput so the drawn weapon, shots, laser sight and menu pointer stay
	// aligned; leave frame.weaponPitch at 0 so VR_WeaponTransform does not apply it twice.
	const float weaponPitchVal = 0.0f;
	const int aimLaserVal = idMath::ClampInt( VR_AIM_LASER_OFF, VR_AIM_LASER_BEAM, vr_aimLaser.GetInteger() );
	const bool roomScaleVal = vr_roomScale.GetBool();

	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	frame.menuUp = menuUp;
	frame.menuPointer = menuPointer;
	frame.menuPointerHit = menuPointerHit;
	frame.menuPointerEnd = menuPointerEnd;
	frame.frameNumber++;
	frame.focused = sessionFocused;
	frame.aimMode = aimModeVal;
	frame.weaponHand = weaponHand;
	frame.unitsPerMetre = unitsPerMetreVal;
	frame.headOffsetLimit = headOffsetLimitVal;
	frame.weaponOffset = weaponOffsetVal;
	frame.weaponPitch = weaponPitchVal;
	frame.aimLaser = aimLaserVal;
	frame.roomScale = roomScaleVal;
	frame.twoHanded = twoHanded;
	frame.body = idMath::ClampInt( VR_BODY_OFF, VR_BODY_FULL, vr_body.GetInteger() );
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );

	if ( !frameShouldRender || !ResizeScreenSwapchain() || !AcquireImages() ) {
		RecoverIfNeeded();
		return;
	}

	renderVRFrame_t renderFrame;
	memset( &renderFrame, 0, sizeof( renderFrame ) );
	renderFrame.active = true;
	renderFrame.stereo = viewsValid;
	renderFrame.eyeWidth = eyeSwapchains[0].width;
	renderFrame.eyeHeight = eyeSwapchains[0].height;
	const uint64_t screenImage = screenSwapchain.images[ static_cast<int>( screenSwapchain.acquiredIndex ) ];
	renderFrame.screenWidth = screenSwapchain.width;
	renderFrame.screenHeight = screenSwapchain.height;
	if ( graphicsApi == VR_GRAPHICS_VULKAN ) {
		if ( viewsValid ) {
			for ( int i = 0; i < VR_NUM_EYES; i++ ) {
				renderFrame.vkEyeImages[i] = eyeSwapchains[i].images[ static_cast<int>( eyeSwapchains[i].acquiredIndex ) ];
			}
		}
		renderFrame.vkScreenImage = screenImage;
		renderFrame.vkImageFormat = static_cast<int>( swapchainFormat );
	} else {
		if ( viewsValid ) {
			for ( int i = 0; i < VR_NUM_EYES; i++ ) {
				renderFrame.eyeImages[i] = static_cast<unsigned int>( eyeSwapchains[i].images[ static_cast<int>( eyeSwapchains[i].acquiredIndex ) ] );
			}
		}
		renderFrame.screenImage = static_cast<unsigned int>( screenImage );
	}
	renderFrame.mirror = idMath::ClampInt( RENDER_VR_MIRROR_NONE, RENDER_VR_MIRROR_SCREEN, vr_mirror.GetInteger() );
	// The runtime composites a menu's screen over the eyes, so the left eye's
	// image has no menu in it: while one is up, the desktop shows what the
	// headset does by mirroring the screen (VR-09).
	if ( renderFrame.mirror == RENDER_VR_MIRROR_EYE && MenuMode() ) {
		renderFrame.mirror = RENDER_VR_MIRROR_SCREEN;
	}
	renderSystem->SetVRFrame( &renderFrame );

	Sys_EnterCriticalSection( VR_INPUT_CRITICAL_SECTION );
	frame.active = true;
	frame.stereo = viewsValid;
	Sys_LeaveCriticalSection( VR_INPUT_CRITICAL_SECTION );
}

void idVRSystemOpenXR::EndFrame( void ) {
	if ( RecoverIfNeeded() || !frameOpen ) {
		return;
	}
	frameOpen = false;
	renderSystem->SetVRFrame( NULL );
	ReleaseImages();
	if ( RecoverIfNeeded() ) {
		return;
	}

	renderVRFrameResult_t result;
	memset( &result, 0, sizeof( result ) );
	if ( frame.active ) {
		renderSystem->GetVRFrameResult( result );
	}

	XrCompositionLayerProjectionView projectionViews[VR_NUM_EYES];
	XrCompositionLayerProjection projection;
	XrCompositionLayerQuad quad;
	const XrCompositionLayerBaseHeader *layers[2];
	uint32_t layerCount = 0;

	const bool stereo = result.presented && result.eyeRendered[0] && result.eyeRendered[1] && viewsValid;
	if ( stereo ) {
		for ( int i = 0; i < VR_NUM_EYES; i++ ) {
			memset( &projectionViews[i], 0, sizeof( projectionViews[i] ) );
			projectionViews[i].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
			projectionViews[i].pose = views[i].pose;
			projectionViews[i].fov = views[i].fov;
			projectionViews[i].subImage.swapchain = eyeSwapchains[i].handle;
			projectionViews[i].subImage.imageRect.offset.x = 0;
			projectionViews[i].subImage.imageRect.offset.y = 0;
			projectionViews[i].subImage.imageRect.extent.width = eyeSwapchains[i].width;
			projectionViews[i].subImage.imageRect.extent.height = eyeSwapchains[i].height;
		}
		memset( &projection, 0, sizeof( projection ) );
		projection.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
		projection.space = localSpace;
		projection.viewCount = VR_NUM_EYES;
		projection.views = projectionViews;
		layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader *>( &projection );
	}

	if ( result.presented ) {
		// gameplay keeps the HUD in view; menus during play grow out of the off
		// hand (vr_menuAnchor 1); the title, loading and cinematics get a screen
		// that stays where it was hung
		const bool hud = stereo && !MenuMode();
		const int offHand = vr_leftHanded.GetBool() ? VR_HAND_RIGHT : VR_HAND_LEFT;
		const bool handMenu = !hud && stereo && vr_menuAnchor.GetInteger() == 1 && PlaceHandPanel( offHand );
		if ( RecoverIfNeeded() ) {
			return;
		}
		if ( !handMenu ) {
			// the next panel grows out of the hand again; a screen hung in front
			// is hung afresh rather than where the panel was
			handPanel.valid = false;
			panelMsec = 0;
			if ( panelActive ) {
				panelActive = false;
				screenAnchored = false;
			}
		}
		float screenWidth = 0.0f, screenHeight = 0.0f;
		ScreenQuadSize( screenWidth, screenHeight );
		memset( &quad, 0, sizeof( quad ) );
		quad.type = XR_TYPE_COMPOSITION_LAYER_QUAD;
		quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
		quad.subImage.swapchain = screenSwapchain.handle;
		quad.subImage.imageRect.extent.width = screenSwapchain.width;
		quad.subImage.imageRect.extent.height = screenSwapchain.height;
		if ( hud ) {
			quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
			quad.space = viewSpace;
			quad.pose = VR_IdentityPose();
			// head aim draws the HUD crosshair, and so do the sights of a
			// vehicle whose turret follows the head: keep them on the line of sight
			quad.pose.position.y = ( vr_aimMode.GetInteger() == VR_AIM_HAND && !vr_hudOnSight.GetBool() ) ? vr_hudHeightOffset.GetFloat() : 0.0f;
			quad.pose.position.z = -idMath::ClampFloat( 0.5f, 5.0f, vr_hudDistance.GetFloat() );
			quad.size.width = idMath::ClampFloat( 0.3f, 4.0f, vr_hudWidth.GetFloat() );
			quad.size.height = quad.size.width * screenHeight / screenWidth;
			// With the status on the wrists (vr_hudMode 1) the game draws the
			// wrist displays in the eyes and leaves on this layer only what
			// must be seen without looking down: captions, the weapon wheel, a
			// vehicle's HUD, the multiplayer overlay (VR-09).
		} else {
			if ( !screenAnchored || lastFrameHud ) {
				AnchorScreen();
				if ( RecoverIfNeeded() ) {
					return;
				}
			}
			quad.space = localSpace;
			quad.pose = screenAnchor;
			quad.size.width = screenWidth;
			quad.size.height = screenHeight;
			// the panel in the hand lets the world show round what the menu draws
			if ( handMenu ) {
				quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
			}
		}
		layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader *>( &quad );
		lastFrameHud = hud;
	}

	XrFrameEndInfo endInfo;
	memset( &endInfo, 0, sizeof( endInfo ) );
	endInfo.type = XR_TYPE_FRAME_END_INFO;
	endInfo.displayTime = frameDisplayTime;
	endInfo.environmentBlendMode = blendMode;
	endInfo.layerCount = layerCount;
	endInfo.layers = layerCount > 0 ? layers : NULL;
	if ( !CheckFrame( xrEndFrame( session, &endInfo ), "xrEndFrame" ) ) {
		RecoverIfNeeded();
		return;
	}
	if ( vr_debug.GetInteger() > 1 ) {
		common->Printf( "OpenXR: frame %d submitted %u layers (stereo %d)\n", frame.frameNumber, layerCount, stereo ? 1 : 0 );
	}
}
